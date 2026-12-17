#if defined(_WIN32)
// Unix-only gate: the encoded file is probed with ffprobe through a POSIX
// shell, which has no cmd.exe equivalent worth maintaining. It still BUILDS on
// Windows so the target list does not change per OS.
#include <cstdio>
int main() {
    std::printf("SKIP  export_encoder_fallback: Unix-only (drives ffmpeg/ffprobe/magick through a POSIX shell)\n");
    return 0;
}
#else

// Fallback gate for the encoder OPEN, driven through the real ExportJob.
// harness: Qt Test QTEST_MAIN (a QOpenGLWidget context plus three real exports:
// the exporter renders every frame, so the device rung is required).
//
// What this pins (export-review-2026-10-09, MED item 3 / 2026-09-27 §5.3):
// The engine used to abort the moment avcodec_open2 refused the requested
// encoder. The codec had passed
// media::ffmpeg's capability probe — a 64x64 one-frame encode — and a hardware
// backend can pass that probe and still refuse the real resolution and option
// set (NVENC on a machine with no capable device, a QSV/VAAPI profile without
// the residency the resolution needs). Every such export aborted instead of
// stepping down to the family's software encoder.
//
// The three cases run one real export each over the committed 96x64 fixture,
// so what is asserted is what the app does, not what the media layer does:
//
//   1. HARDWARE codec whose open is made to fail -> the export retries ONCE with
//      the same family's software encoder (libx264 for h264_nvenc) and SUCCEEDS:
//      a real mp4 with a video stream at the requested size. Pre-fix this case
//      returned ResultCode_EncoderOpenFailed and wrote nothing.
//   2. SOFTWARE codec that cannot open -> no retry: the original failure and its
//      reason stand alone, with no second attempt recorded. Pre-fix this was the
//      only behaviour there was, so the assertion guards the retry logic itself
//      (a retry for an already-software codec would put a second attempt in the
//      log and try the same encoder again).
//   3. HARDWARE codec whose open fails AND whose software fallback also fails ->
//      ResultCode_EncoderOpenFailed is still returned, with a reason per
//      attempt. Pre-fix this was the same return code but with only the first
//      reason, and it never tried the second encoder at all.
//
// How the hardware open is made to fail: with an encoder option only the
// SOFTWARE encoder of the family understands ("x264opts", consumed by libx264
// and unknown to any hardware wrapper). That is device-independent, so the case
// does not turn green on a machine with a working NVENC and red on one without,
// and it models the defect exactly — an open that refuses the option set.
//
// Needs a live GL context: the exporter renders every frame (and its
// destructor binds GL), so a headless platform with no GL cannot run this gate
// (measured with the committed roundtrip harness: QT_QPA_PLATFORM=offscreen
// prints "GL context get failed"). Run it on a display, the way
// media_exporter_e2e is run: tests/support/headless-x.sh -- <test> (it forces
// QT_QPA_PLATFORM=xcb and refuses a software renderer).
#include <QApplication>
#include <QStandardPaths>
#include <QOpenGLWidget>
#include <QOpenGLVersionFunctionsFactory>
#include <QOpenGLFunctions_4_0_Core>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QSize>
#include <QStringList>
#include <QSurfaceFormat>
#include <QTest>
#include <QTextStream>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>

#include "XCAssert.h"
#include "process_util.h"
#include "temp_util.h"
#include "gl/Global.h"
#include "gl/DeviceInfo.h"
#include "core/Project.h"
#include "core/Animator.h"
#include "ctrl/export/ExportJob.h"
#include "ctrl/ImageFileLoader.h"
#include "ctrl/ProjectLoader.h"
#include "gui/AudioPlaybackWidget.h"
#include "media/FFmpegHelpers.h"
#include "util/IProgressReporter.h"

// a .aemus sidecar, which this harness never has). Provide a stub — same as
// media_exporter_e2e and bonekey_regression.

namespace {
[[maybe_unused]] QByteArray aeCheckText(const char* aText) { return QByteArray(aText); }
[[maybe_unused]] QByteArray aeCheckText(const QString& aText) { return aText.toUtf8(); }

// Non-fatal, like the old counter: one refused assertion still reports the rest.
#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckText(what).constData(), __FILE__, __LINE__)

// The old main took an optional project path as argv[1]. Qt Test owns argv, and
// ctest appends its loggers (-o -,txt -o <xml>,junitxml), so the framework's
// options are filtered out in main and the remaining positional argument keeps
// its old meaning.
QStringList gTestArgs;

// The private option that makes the hardware encoder's open fail and the
// software encoder's open succeed.
const QString kSoftwareOnlyOption = QStringLiteral("x264opts");
const QString kInertX264Value = QStringLiteral("no-mbtree");
// A key no encoder knows, so BOTH candidates refuse it. Same name
// media_exporter_e2e's 11a uses for "an unknown private option is rejected".
const QString kUnknownOption = QStringLiteral("definitely-not-an-option");

class NullAnimator : public core::Animator {
public:
    core::Frame currentFrame() const override { return core::Frame(); }
    void stop() override {}
    void suspend() override {}
    void resume() override {}
    bool isSuspended() const override { return false; }
};

class NullReporter : public util::IProgressReporter {
public:
    void setSection(const QString&) override {}
    void setMaximum(int) override {}
    void setProgress(int) override {}
    bool wasCanceled() const override { return false; }
};

class HarnessAssertHandler : public XCAssertHandler {
public:
    void failure() const override { std::abort(); }
};
class HarnessErrorHandler : public XCErrorHandler {
public:
    void critical(const QString& t, const QString&, const QString&) const override {
        std::fprintf(stderr, "XC_FATAL %s\n", qPrintable(t));
        std::abort();
    }
};

gl::DeviceInfo makeDeviceInfo() {
    gl::DeviceInfo dev;
    dev.vender = "harness";
    dev.renderer = "harness";
    dev.version = "5";
    dev.maxTextureSize = 16384;
    dev.maxRenderBufferSize = 16384;
    return dev;
}

// ffprobe a file's video stream: codec name and dimensions. False if there is
// no video stream (or no ffprobe), which is the only negative answer needed.
bool ffprobeVideo(const QString& aPath, int* oW, int* oH, QString* oCodec) {
    *oW = *oH = 0;
    oCodec->clear();
    const AeProcessResult run = aeRunProcess(QStringLiteral("ffprobe"), {
        QStringLiteral("-v"), QStringLiteral("error"),
        QStringLiteral("-select_streams"), QStringLiteral("v"),
        QStringLiteral("-show_entries"), QStringLiteral("stream=codec_name,width,height"),
        QStringLiteral("-of"), QStringLiteral("csv=p=0"), aPath});
    if (!run.finished) return false;
    const QString line = QString::fromUtf8(run.out).section(QLatin1Char('\n'), 0, 0).trimmed();
    const QStringList parts = line.split(QLatin1Char(','));
    if (parts.size() < 3) return false;
    *oCodec = parts[0];
    *oW = parts[1].toInt();
    *oH = parts[2].toInt();
    return *oW > 0 && *oH > 0;
}

struct ExportRun {
    bool success = false;
    bool encoderOpenFailed = false;
    QString log;
    QString detail;
};

// One export through the REAL engine. The spec names the manual format/codec and
// the private options, so the sink's open is the code path under test; a new job
// per case because each one owns a temporary output.
ExportRun runVideoExport(core::Project& aProject, util::IProgressReporter& aReporter,
                         const QString& aCodec, const QMap<QString, QString>& aEncOptions,
                         const QString& aContainer, const QString& aPath,
                         const QSize& aSize, int aFps, int aMinFrame, int aMaxFrame) {
    Q_UNUSED(aReporter);
    using namespace ctrl::exporting;
    ExportSpec spec;
    spec.manualContainer = aContainer;
    spec.manualCodec = aCodec;
    spec.manualPixFmt = QStringLiteral("yuv420p");
    spec.manualEncOptions = aEncOptions;
    // The spec's REQUEST carries the codec the user named; the planner validates
    // it against what the container accepts (a manual row's own choice is a
    // request, not a pin the planner may ignore).
    spec.request.codec = aCodec;
    spec.request.requestedSize = aSize;
    spec.request.selection = ctrl::FrameSelection::fromRange(aMinFrame, aMaxFrame);
    spec.request.fps = aFps;
    spec.request.allowTransparency = false;
    spec.quality = ctrl::QualityBucket::Balanced;
    spec.output.path = aPath;
    spec.output.overwrite = OverwritePolicy::Replace;
    spec.output.verify = true;

    // The plan is written directly: this gate is about the SINK's open and its
    // one-step fallback, and the planner is allowed to replace an encoder that
    // fails its usability probe (h264_nvenc with no capable device) before any
    // open is attempted - a good behaviour that would make this gate vacuous.
    ctrl::ExportPlan plan;
    plan.target.label = QStringLiteral("harness");
    plan.artifact = ctrl::ArtifactKind::Video;
    plan.config.container = aContainer;
    plan.config.codec = aCodec;
    plan.config.width = aSize.width();
    plan.config.height = aSize.height();
    plan.config.fps = aFps;
    plan.config.pixFmt = QStringLiteral("yuv420p");
    plan.config.encOptions = aEncOptions;
    plan.size = aSize;
    plan.renderSize = aSize;
    plan.fps = aFps;
    plan.selection = ctrl::FrameSelection::fromRange(aMinFrame, aMaxFrame);
    plan.alphaEnabled = false;
    plan.audioEnabled = false;
    ExportJob job(&aProject, spec);
    job.setPresetPlan(plan);
    job.start();
    const ExportResult& result = job.result();
    ExportRun run;
    run.success = result.status == ExportStatus::Ok;
    run.encoderOpenFailed = result.error.code == ExportError::EncoderOpenFailed;
    run.log = result.log;
    run.detail = result.error.detail;
    return run;
}
} // namespace

XCAssertHandler* gXCAssertHandler = nullptr;
XCErrorHandler* gXCErrorHandler = nullptr;
static HarnessAssertHandler gAssertH;
static HarnessErrorHandler gErrorH;

class TestExportEncoderFallback : public QObject {
    Q_OBJECT

    QOpenGLWidget* mWidget = nullptr;
    gl::DeviceInfo mDevice = makeDeviceInfo();
    NullAnimator mAnimator;
    NullReporter mReporter;
    std::unique_ptr<core::Project> mProject;
    QSize mSize;
    int mFps = 24;
    int mMinFrame = 0;
    int mMaxFrame = 0;
    QString mContainer = QStringLiteral("mp4");

private slots:
    void initTestCase() {
        gXCAssertHandler = &gAssertH;
        gXCErrorHandler = &gErrorH;

        // A real project, or the committed fixture when none is named: the tiny
        // synthetic stage the e2e harness runs against, so this gate does not depend
        // on artwork that happens to be on the machine.
        const QString src = gTestArgs.isEmpty() ? QStringLiteral("tests/fixtures/e2e_stage.png")
                                                : gTestArgs.first();

        // Live GL context (the same setup as media_exporter_e2e).
        QSurfaceFormat fmt = QSurfaceFormat::defaultFormat();
        fmt.setProfile(QSurfaceFormat::CoreProfile);
        fmt.setVersion(gl::Global::kVersion.first, gl::Global::kVersion.second);
        fmt.setSamples(4);
        QSurfaceFormat::setDefaultFormat(fmt);
        mWidget = new QOpenGLWidget;
        mWidget->resize(4, 4);
        mWidget->show();
        mWidget->makeCurrent();
        QVERIFY2(mWidget->context(),
                 "GL context (this gate renders, so it needs a display - see the header)");
        auto* funcs = QOpenGLVersionFunctionsFactory::get<gl::Global::Functions>(mWidget->context());
        QVERIFY2(funcs && funcs->initializeOpenGLFunctions(), "GL functions");
        gl::Global::setContext(*mWidget);
        gl::Global::setFunctions(*funcs);
        gl::DeviceInfo::setInstance(&mDevice);

        mProject = std::make_unique<core::Project>(src, mAnimator, nullptr);
        if (QFileInfo(src).suffix().toLower() == QLatin1String("anie")) {
            ctrl::ProjectLoader loader;
            QVERIFY2(loader.load(src, *mProject, mDevice, mReporter),
                     qPrintable(QStringLiteral("load: %1").arg(loader.log().join(QStringLiteral("\n")))));
        } else {
            ctrl::ImageFileLoader loader(mDevice);
            loader.setOraImportMode(ctrl::ImageFileLoader::OraImportMode::Layered);
            QVERIFY2(loader.load(src, *mProject, mReporter),
                     qPrintable(QStringLiteral("load: %1").arg(loader.log())));
        }

        mSize = mProject->attribute().imageSize();
        mFps = mProject->attribute().fps() > 0 ? mProject->attribute().fps() : 24;
        mMinFrame = mProject->attribute().frameRange().min();
        mMaxFrame = std::min(mProject->attribute().frameRange().max(), mMinFrame + 1);
        QTextStream(stdout) << "=== encoder fallback: " << src << " (" << mSize.width() << "x"
                            << mSize.height() << " @ " << mFps << "fps) ===\n";

        // The gate's premise: a hardware encoder the linked build COMPILES IN, so
        // the exporter reaches the open call (the only place the fallback can run),
        // and the software encoder of the same family it must step down to. Both are
        // registered-encoder questions, not device questions: the hardware one is
        // MEANT to fail to open below.
        QVERIFY2(media::ffmpeg::encoderAvailable("h264_nvenc"),
                 "precondition: no h264_nvenc in this build, so no hardware open can fail");
        QVERIFY2(media::ffmpeg::encoderAvailable("libx264"),
                 "precondition: no libx264 in this build, so the family has no software encoder");
    }

    void cleanupTestCase() {
        mProject.reset();
        delete mWidget;
        mWidget = nullptr;
    }

    void aHardwareOpenFailureStepsDownToSoftware() {
        const QString path = aeTestTempPath(QStringLiteral("ae_enc_fallback_hw.mp4"));
        QFile::remove(path);
        QMap<QString, QString> opts;
        opts.insert(kSoftwareOnlyOption, kInertX264Value);
        const ExportRun r = runVideoExport(*mProject, mReporter, QStringLiteral("h264_nvenc"),
                                           opts, mContainer, path, mSize, mFps, mMinFrame, mMaxFrame);

        check(r.success, QStringLiteral("case1: the hardware codec's open failing does not abort the export"));
        check(r.log.contains(QLatin1String("h264_nvenc")),
              QStringLiteral("case1: the log names the encoder that could not be opened"));
        check(r.log.contains(QLatin1String("libx264")),
              QStringLiteral("case1: the log names the software encoder it stepped down to"));

        int w = 0, h = 0;
        QString codec;
        const bool probed = ffprobeVideo(path, &w, &h, &codec);
        check(probed, QStringLiteral("case1: the retried export has a video stream (ffprobe)"));
        check(probed && codec == QLatin1String("h264"),
              QStringLiteral("case1: the retried export carries h264 (libx264)"));
        check(probed && w == mSize.width() && h == mSize.height(),
              QStringLiteral("case1: the retried export is at the requested size"));
        check(QFile::exists(path) && QFile(path).size() > 0,
              QStringLiteral("case1: the retried export wrote a file"));
        QFile::remove(path);
    }

    void aSoftwareOpenFailureIsNotRetried() {
        // The codec is already software, so a failure must NOT be retried: the
        // original reason stands and no second attempt is recorded. A retry would
        // put the fallback note in the log below.
        const QString path = aeTestTempPath(QStringLiteral("ae_enc_fallback_sw.mp4"));
        QFile::remove(path);
        QMap<QString, QString> opts;
        opts.insert(kUnknownOption, QStringLiteral("1"));
        const ExportRun r = runVideoExport(*mProject, mReporter, QStringLiteral("libx264"),
                                           opts, mContainer, path, mSize, mFps, mMinFrame, mMaxFrame);

        check(!r.success && r.encoderOpenFailed,
              QStringLiteral("case2: a software codec that cannot open still reports EncoderOpenFailed"));
        check(r.detail.contains(kUnknownOption) || r.log.contains(kUnknownOption),
              QStringLiteral("case2: the original failure reason is preserved"));
        check(!r.log.contains(QLatin1String("exported with the")) &&
                  !r.detail.contains(QLatin1String("could not be opened either")),
              QStringLiteral("case2: no second encoder was attempted (no fallback in the log)"));
        check(!QFile::exists(path), QStringLiteral("case2: no file was written"));
    }

    void bothCandidatesFailingKeepsEveryReason() {
        // Both the hardware codec and its software fallback fail, so the failure
        // must still be reported — with a reason for each attempt, not just the
        // first.
        const QString path = aeTestTempPath(QStringLiteral("ae_enc_fallback_both.mp4"));
        QFile::remove(path);
        QMap<QString, QString> opts;
        opts.insert(kUnknownOption, QStringLiteral("1"));
        const ExportRun r = runVideoExport(*mProject, mReporter, QStringLiteral("h264_nvenc"),
                                           opts, mContainer, path, mSize, mFps, mMinFrame, mMaxFrame);

        check(!r.success && r.encoderOpenFailed,
              QStringLiteral("case3: both candidates failing still reports EncoderOpenFailed"));
        check(r.detail.contains(kUnknownOption) || r.log.contains(kUnknownOption),
              QStringLiteral("case3: the failure keeps the reasons (the rejected option is named)"));
        check(r.detail.contains(QLatin1String("libx264"))
                  || r.log.contains(QLatin1String("libx264")),
              QStringLiteral("case3: the log names the software encoder that was also tried"));
        check(!QFile::exists(path), QStringLiteral("case3: no file was written"));
    }
};

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    // The old positional argument (a screenshot directory / a project path) has to
    // come OUT of the argv Qt Test sees: a positional argument is read as a
    // test-function NAME, so passing it through would run a function named
    // QStandardPaths::writableLocation(QStandardPaths::TempLocation) + QStringLiteral("/ae-shots") and write nothing. ctest's loggers (-o -,txt -o <file>,junitxml)
    // keep their values.
    std::vector<char*> qexecArgv;
    qexecArgv.push_back(argv[0]);
    bool wantValue = false;
    for (int i = 1; i < argc; ++i) {
        const QString argument = QString::fromLocal8Bit(argv[i]);
        if (wantValue) {
            qexecArgv.push_back(argv[i]);
            wantValue = false;
        } else if (argument.startsWith(QLatin1Char('-'))) {
            qexecArgv.push_back(argv[i]);
            wantValue = argument == QLatin1String("-o")
                || argument == QLatin1String("-maxwarnings")
                || argument == QLatin1String("-eventdelay")
                || argument == QLatin1String("-keydelay")
                || argument == QLatin1String("-mousedelay");
        } else {
            gTestArgs << argument;
        }
    }
    TestExportEncoderFallback test;
    return QTest::qExec(&test, int(qexecArgv.size()), qexecArgv.data());
}

#include "export_encoder_fallback.moc"
#endif // !_WIN32
