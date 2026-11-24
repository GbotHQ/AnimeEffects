#if defined(_WIN32)
// Unix-only gate. This harness drives ffmpeg/ffprobe through POSIX shell
// pipelines (`2>/dev/null | head -1`, `| grep`) and reads raw frames from a
// popen stream, none of which has a cmd.exe equivalent worth maintaining in a
// verification gate. It still BUILDS on Windows - so the target list does not
// change per OS and MSVC keeps compiling the Qt/GL half - and it reports the
// skip instead of pretending to have run.
#include <cstdio>
int main() {
    std::printf("SKIP  media_exporter_e2e: Unix-only (drives ffmpeg/ffprobe through a POSIX shell)\n");
    return 0;
}
#else

// Headless export harness (real path): loads a real .anie, renders frames
// offscreen (GL via a QOpenGLWidget, like the GUI), runs them through
// ctrl::exporting::ExportJob, and verifies the output with ffprobe / QImage.
//
// This is the end-to-end gate for the export engine on REAL project files: the
// unit suites drive the job with a fake renderer and a fake sink, and this one
// drives the real GL renderer, the real encoders, the real transaction and the
// real verifier. Links assets.qrc so the GL render can find :/shaders.
//
// Run: QT_QPA_PLATFORM=xcb ./build/tests/Debug/media_exporter_e2e <file.anie>
#include <QApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QOpenGLFunctions_4_0_Core>
#include <QOpenGLVersionFunctionsFactory>
#include <QOpenGLWidget>
#include <QTextStream>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>

#include "XCAssert.h"
#include "temp_util.h"
#include "core/Animator.h"
#include "core/Project.h"
#include "ctrl/ImageFileLoader.h"
#include "ctrl/ProjectLoader.h"
#include "ctrl/export/ExportJob.h"
#include "ctrl/export/ExportPlanner.h"
#include "ctrl/export/ExportRenderer.h"
#include "gl/DeviceInfo.h"
#include "gl/Global.h"
#include "gui/AudioPlaybackWidget.h"
#include "gui/export/ExportQueue.h"
#include "media/FFmpegHelpers.h"
#include "util/IProgressReporter.h"

// Project.cpp references the GUI AudioPlaybackWidget::deserialize (only to load a
// .aemus sidecar, which this harness never has). Provide a stub.
bool AudioPlaybackWidget::deserialize(const QJsonObject&, std::vector<audioConfig>*) {
    return false;
}

static int failures = 0;

static void check(bool aOk, const QString& aWhat) {
    QTextStream(stdout) << (aOk ? "PASS  " : "FAIL  ") << aWhat << "\n";
    if (!aOk) ++failures;
}

// Percentage of non-black pixels in the first frame of a file; -1 if it could not
// be decoded. The dimensions and stream types all hold for an empty frame, so
// this is the only check that the render actually drew something.
static double decodedInkPercent(const QString& aPath) {
    if (aPath.isEmpty()) return -1.0;
    const QString cmd = QStringLiteral(
        "ffmpeg -v error -i \"%1\" -frames:v 1 -f rawvideo -pix_fmt gray -").arg(aPath);
    FILE* p = popen(cmd.toUtf8().constData(), "r");
    if (!p) return -1.0;
    long ink = 0, total = 0;
    char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), p)) > 0) {
        for (size_t i = 0; i < n; ++i) {
            ++total;
            if ((unsigned char)buf[i] > 16) ++ink;
        }
    }
    pclose(p);
    return total > 0 ? (100.0 * ink / total) : -1.0;
}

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

namespace {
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
} // namespace

XCAssertHandler* gXCAssertHandler = nullptr;
XCErrorHandler* gXCErrorHandler = nullptr;
static HarnessAssertHandler gAssertH;
static HarnessErrorHandler gErrorH;

static gl::DeviceInfo makeDeviceInfo() {
    gl::DeviceInfo dev;
    dev.vender = "harness";
    dev.renderer = "harness";
    dev.version = "5";
    dev.maxTextureSize = 16384;
    dev.maxRenderBufferSize = 16384;
    return dev;
}

namespace {

using namespace ctrl;
using namespace ctrl::exporting;

// The manual-mode spec this harness uses for its synthetic scenarios: the format
// and codec are named, the plan is derived, the transaction owns the path.
ExportSpec videoSpecFor(const QString& aPath, const QString& aContainer,
                        const QString& aCodec, const QSize& aSize,
                        const FrameSelection& aSelection, int aFps,
                        const QString& aPixFmt, bool aTransparent) {
    ExportSpec spec;
    spec.manualContainer = aContainer;
    spec.manualCodec = aCodec;
    spec.manualPixFmt = aPixFmt;
    spec.request.requestedSize = aSize;
    spec.request.selection = aSelection;
    spec.request.fps = aFps;
    spec.request.allowTransparency = aTransparent;
    spec.quality = QualityBucket::Balanced;
    spec.output.path = aPath;
    spec.output.overwrite = OverwritePolicy::Replace;
    spec.output.verify = true;
    spec.output.capture = CapturePolicy::Stream;
    return spec;
}

ExportSpec imageSpecFor(const QString& aDirectory, const QString& aStem,
                        const QString& aSuffix, const QSize& aSize,
                        const FrameSelection& aSelection, int aFps,
                        bool aTransparent, qint64 aCap = 0) {
    ExportSpec spec;
    spec.manualContainer = QStringLiteral("image/") + aSuffix;
    spec.request.requestedSize = aSize;
    spec.request.selection = aSelection;
    spec.request.fps = aFps;
    spec.request.allowTransparency = aTransparent;
    spec.quality = QualityBucket::Balanced;
    spec.output.path = aDirectory;
    spec.output.imageStem = aStem;
    spec.output.overwrite = OverwritePolicy::Replace;
    spec.output.verify = true;
    spec.sizeCapBytes = aCap;
    return spec;
}

ExportResult runJob(core::Project& aProject, const ExportSpec& aSpec,
                    const QVector<media::AudioMixer::Track>& aTracks = {}) {
    ExportJob job(&aProject, aSpec);
    job.setAudioTracks(aTracks);
    job.start();
    return job.result();
}

bool ffprobeVideo(const QString& aPath, int* oW, int* oH) {
    *oW = *oH = 0;
    FILE* p = popen(QStringLiteral(
        "ffprobe -v error -select_streams v -show_entries stream=width,height "
        "-of csv=p=0 \"%1\" 2>/dev/null | head -1").arg(aPath).toUtf8().constData(), "r");
    if (!p) return false;
    char buf[128];
    bool ok = false;
    if (fgets(buf, sizeof(buf), p)) {
        int w = 0, h = 0;
        if (std::sscanf(buf, "%d,%d", &w, &h) == 2) {
            *oW = w;
            *oH = h;
            ok = true;
        }
    }
    pclose(p);
    return ok && *oW > 0 && *oH > 0;
}

QString ffprobeLine(const QString& aPath, const QString& aEntries) {
    const QString cmd = QStringLiteral(
        "ffprobe -v error -select_streams v -show_entries %1 -of default=noprint_wrappers=1 "
        "\"%2\" 2>/dev/null").arg(aEntries, aPath);
    FILE* p = popen(cmd.toUtf8().constData(), "r");
    if (!p) return QString();
    QString out;
    char buf[512];
    while (fgets(buf, sizeof(buf), p)) out += QString::fromUtf8(buf);
    pclose(p);
    return out;
}

bool ffprobeHasAudio(const QString& aPath) {
    FILE* p = popen(QStringLiteral(
        "ffprobe -v error -select_streams a -show_entries stream=codec_name "
        "-of csv=p=0 \"%1\" 2>/dev/null").arg(aPath).toUtf8().constData(), "r");
    if (!p) return false;
    char buf[256] = {0};
    const bool got = fgets(buf, sizeof(buf), p) != nullptr;
    pclose(p);
    return got && QString::fromUtf8(buf).trimmed().size() > 0;
}

double ffprobeAudioSeconds(const QString& aPath) {
    FILE* p = popen(QStringLiteral(
        "ffprobe -v error -select_streams a -show_entries stream=duration "
        "-of csv=p=0 \"%1\" 2>/dev/null").arg(aPath).toUtf8().constData(), "r");
    if (!p) return -1.0;
    char buf[128] = {0};
    const bool got = fgets(buf, sizeof(buf), p) != nullptr;
    pclose(p);
    return got ? QString::fromUtf8(buf).trimmed().toDouble() : -1.0;
}

// The audio stream's real rate and channel count, from the container. This is
// the only honest check that an override reached the FILE rather than the plan.
bool ffprobeAudioFormat(const QString& aPath, int* oRate, int* oChannels) {
    *oRate = *oChannels = 0;
    FILE* p = popen(QStringLiteral(
        "ffprobe -v error -select_streams a -show_entries stream=sample_rate,channels "
        "-of csv=p=0 \"%1\" 2>/dev/null").arg(aPath).toUtf8().constData(), "r");
    if (!p) return false;
    char buf[128] = {0};
    bool ok = false;
    if (fgets(buf, sizeof(buf), p)) {
        int rate = 0, channels = 0;
        if (std::sscanf(buf, "%d,%d", &rate, &channels) == 2) {
            *oRate = rate;
            *oChannels = channels;
            ok = true;
        }
    }
    pclose(p);
    return ok && *oRate > 0 && *oChannels > 0;
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    gXCAssertHandler = &gAssertH;
    gXCErrorHandler = &gErrorH;

    if (argc < 2) {
        QTextStream(stdout) << "usage: " << argv[0] << " <file.anie>\n";
        return 2;
    }
    const QString src = QString::fromLocal8Bit(argv[1]);

    // A live GL context, like the application's viewport.
    QSurfaceFormat fmt = QSurfaceFormat::defaultFormat();
    fmt.setProfile(QSurfaceFormat::CoreProfile);
    fmt.setVersion(gl::Global::kVersion.first, gl::Global::kVersion.second);
    fmt.setSamples(4);
    QSurfaceFormat::setDefaultFormat(fmt);
    QOpenGLWidget glWidget;
    glWidget.resize(4, 4);
    glWidget.show();
    glWidget.makeCurrent();
    if (!glWidget.context()) {
        QTextStream(stdout) << "FAIL  GL context\n";
        return 1;
    }
    auto funcs = QOpenGLVersionFunctionsFactory::get<gl::Global::Functions>(glWidget.context());
    if (!funcs || !funcs->initializeOpenGLFunctions()) {
        QTextStream(stdout) << "FAIL  GL funcs\n";
        return 1;
    }
    gl::Global::setContext(glWidget);
    gl::Global::setFunctions(*funcs);
    gl::DeviceInfo dev = makeDeviceInfo();
    gl::DeviceInfo::setInstance(&dev);
    { GLuint e = 0; do { e = funcs->glGetError(); } while (e != GL_NO_ERROR && e <= 0x1295); }
    QTextStream(stdout) << "INFO  GL renderer: "
                        << QString::fromUtf8(reinterpret_cast<const char*>(
                               funcs->glGetString(GL_RENDERER)))
                        << "\n";

    NullAnimator animator;
    NullReporter reporter;

    core::Project project(src, animator, nullptr);
    if (QFileInfo(src).suffix().toLower() == QLatin1String("anie")) {
        ctrl::ProjectLoader loader;
        if (!loader.load(src, project, dev, reporter)) {
            QTextStream(stdout) << "FAIL  load: " << loader.log().join("\n") << "\n";
            return 1;
        }
    } else {
        ctrl::ImageFileLoader loader(dev);
        loader.setOraImportMode(ctrl::ImageFileLoader::OraImportMode::Layered);
        if (!loader.load(src, project, reporter)) {
            QTextStream(stdout) << "FAIL  load: " << loader.log() << "\n";
            return 1;
        }
    }

    QTextStream(stdout) << "=== media exporter e2e: " << src << " ===\n";
    const int nativeW = project.attribute().imageSize().width();
    const int nativeH = project.attribute().imageSize().height();
    const int fps = project.attribute().fps() > 0 ? project.attribute().fps() : 24;
    const int minFrame = project.attribute().frameRange().min();
    const int maxFrame = std::min(project.attribute().frameRange().max(), minFrame + 1);
    QTextStream(stdout) << "  project " << nativeW << "x" << nativeH << " @ " << fps
                        << "fps, frames " << minFrame << ".." << maxFrame << "\n";

    const QSize small(320, 180);
    const QString mp4 = QStringLiteral("mp4");
    const QString x264 = QStringLiteral("libx264");
    const QString webm = QStringLiteral("webm");
    const QString vp9 = QStringLiteral("libvpx-vp9");
    const FrameSelection twoFrames = FrameSelection::fromRange(minFrame, maxFrame);

    // ---- 1. the native-size happy path --------------------------------
    {
        const QString out = aeTestTempPath("ae_e2e_native.mp4");
        QFile::remove(out);
        const ExportResult r =
            runJob(project, videoSpecFor(out, mp4, x264, QSize(nativeW, nativeH), twoFrames, fps,
                                         QStringLiteral("yuv420p"), false));
        check(r.status == ExportStatus::Ok,
              QStringLiteral("e2e native: export succeeds (%1)").arg(r.error.message).toUtf8());
        int w = 0, h = 0;
        check(ffprobeVideo(out, &w, &h) && w == nativeW && h == nativeH,
              "e2e native: ffprobe reports the project's dimensions");
        const double ink = decodedInkPercent(out);
        QTextStream(stdout) << "    native ink: " << ink << "%\n";
        check(ink > 0.5, "e2e native: the frame is not blank");
        QFile::remove(out);
    }

    // ---- 2. an odd size is rounded to even ----------------------------
    {
        const QString out = aeTestTempPath("ae_e2e_odd.mp4");
        QFile::remove(out);
        const ExportResult r =
            runJob(project, videoSpecFor(out, mp4, x264, QSize(321, 241), twoFrames, fps,
                                         QStringLiteral("yuv420p"), false));
        check(r.status == ExportStatus::Ok, "e2e odd-size: export succeeds");
        int w = 0, h = 0;
        check(ffprobeVideo(out, &w, &h) && w % 2 == 0 && h % 2 == 0,
              "e2e odd-size: output dimensions are even");
        QFile::remove(out);
    }

    // ---- 3. a single frame --------------------------------------------
    {
        const QString out = aeTestTempPath("ae_e2e_single.mp4");
        QFile::remove(out);
        const ExportResult r = runJob(
            project, videoSpecFor(out, mp4, x264, small,
                                  FrameSelection::fromRange(minFrame, minFrame), fps,
                                  QStringLiteral("yuv420p"), false));
        check(r.status == ExportStatus::Ok, "e2e single-frame: export succeeds");
        int w = 0, h = 0;
        check(ffprobeVideo(out, &w, &h) && w == small.width() && h == small.height(),
              "e2e single-frame: ffprobe reports the requested size");
        QFile::remove(out);
    }

    // ---- 4. transparency through WebM/VP9 -----------------------------
    {
        const QString out = aeTestTempPath("ae_e2e_alpha.webm");
        QFile::remove(out);
        const ExportResult r =
            runJob(project, videoSpecFor(out, webm, vp9, small, twoFrames, fps,
                                         QStringLiteral("yuva420p"), true));
        check(r.status == ExportStatus::Ok,
              QStringLiteral("e2e transparent: export succeeds (%1)").arg(r.error.message).toUtf8());
        const QString probe = ffprobeLine(out, QStringLiteral("stream=codec_name:stream_tags=alpha_mode"));
        check(probe.contains(QStringLiteral("codec_name=vp9")),
              "e2e transparent: ffprobe reports vp9");
        check(probe.contains(QStringLiteral("alpha_mode=1")),
              "e2e transparent: the alpha side data is present");
        QFile::remove(out);
    }

    // ---- 5. an unusable destination path fails cleanly ----------------
    {
        const QString bad = aeTestTempPath("ae_e2e_dir.mp4");
        QDir().mkpath(bad); // a DIRECTORY where the file should go
        const ExportResult r =
            runJob(project, videoSpecFor(bad, mp4, x264, small, twoFrames, fps,
                                         QStringLiteral("yuv420p"), false));
        check(r.status == ExportStatus::Failed, "e2e unwritable path: the export fails");
        check(!r.error.message.isEmpty(), "e2e unwritable path: the failure is stated");
        check(!QFileInfo::exists(bad) || !QFileInfo(bad).isFile(),
              "e2e unwritable path: no file was claimed");
        QDir(bad).removeRecursively();
    }

    // ---- 6. GIF -------------------------------------------------------
    {
        const QString out = aeTestTempPath("ae_e2e.gif");
        QFile::remove(out);
        ExportSpec spec = videoSpecFor(out, QStringLiteral("gif"), QStringLiteral("gif"), small,
                                       twoFrames, fps, QString(), true);
        const ExportResult r = runJob(project, spec);
        check(r.status == ExportStatus::Ok,
              QStringLiteral("e2e gif: export succeeds (%1)").arg(r.error.message).toUtf8());
        QFile f(out);
        check(f.open(QIODevice::ReadOnly) && f.read(6) == QByteArray("GIF89a"),
              "e2e gif: the file starts with the GIF89a signature");
        check(decodedInkPercent(out) > 0.5, "e2e gif: the frame is not blank");
        QFile::remove(out);
    }

    // ---- 7. a PNG sequence: numbered files ----------------------------
    {
        const QString dir = aeTestTempPath("ae_e2e_seq");
        QDir(dir).removeRecursively();
        QDir().mkpath(dir);
        const ExportResult r =
            runJob(project, imageSpecFor(dir, QStringLiteral("frame"), QStringLiteral("png"), small,
                                         twoFrames, fps, true));
        check(r.status == ExportStatus::Ok,
              QStringLiteral("e2e sequence: export succeeds (%1)").arg(r.error.message).toUtf8());
        const QStringList files =
            QDir(dir).entryList(QStringList{QStringLiteral("frame*.png")}, QDir::Files, QDir::Name);
        check(files.size() == 2,
              QStringLiteral("e2e sequence: two numbered files (%1)").arg(files.size()));
        check(files.value(0) == QStringLiteral("frame0001.png")
                  && files.value(1) == QStringLiteral("frame0002.png"),
              "e2e sequence: numbered from 0001 with four digits");
        if (!files.isEmpty()) {
            check(decodedInkPercent(QDir(dir).filePath(files.first())) > 0.5,
                  "e2e sequence: the frame is not blank");
        }
        QDir(dir).removeRecursively();
    }

    // ---- 8. a multi-range selection writes the selected frames --------
    {
        const QString dir = aeTestTempPath("ae_e2e_ranges");
        QDir(dir).removeRecursively();
        QDir().mkpath(dir);
        FrameSelection selection;
        selection.ranges = {FrameRange{minFrame, minFrame},
                            FrameRange{maxFrame, maxFrame}};
        const ExportResult r =
            runJob(project, imageSpecFor(dir, QStringLiteral("r"), QStringLiteral("png"), small,
                                         selection, fps, true));
        check(r.status == ExportStatus::Ok, "e2e multi-range: export succeeds");
        check(QDir(dir).entryList(QStringList{QStringLiteral("r*.png")}, QDir::Files).size() == 2,
              "e2e multi-range: one file per selected frame");
        QDir(dir).removeRecursively();
    }

    // ---- 9. an exact output size: the art is fitted and padded --------
    //
    // The plan is built here the way planExport() builds one for an exact-size
    // destination (render at the fitted aspect, then reconcile inside the box), so
    // the assertion is about the RENDERER and the sink, not about the table.
    {
        const QSize exact(std::min(nativeW, nativeH), std::min(nativeW, nativeH));
        if (nativeW == nativeH) {
            check(true, "e2e exact-size: skipped (the project is already square)");
        } else {
            const QString dir = aeTestTempPath("ae_e2e_fitpad");
            QDir(dir).removeRecursively();
            QDir().mkpath(dir);

            const double scale =
                std::min(exact.width() / double(nativeW), exact.height() / double(nativeH));
            const QSize render(int(nativeW * scale) & ~1, int(nativeH * scale) & ~1);

            ExportPlan plan;
            plan.target.label = QStringLiteral("harness");
            plan.artifact = ArtifactKind::Sequence;
            plan.imageSuffix = QStringLiteral("png");
            plan.size = exact;
            plan.renderSize = render;
            plan.selection = FrameSelection::fromRange(minFrame, minFrame);
            plan.fps = fps;
            plan.alphaEnabled = true;
            plan.config.fit = media::FitMode::Pad;

            ExportSpec spec = imageSpecFor(dir, QStringLiteral("fitpad"), QStringLiteral("png"),
                                           exact, plan.selection, fps, true);
            ExportJob job(&project, spec);
            job.setPresetPlan(plan);
            job.start();
            check(job.result().status == ExportStatus::Ok,
                  QStringLiteral("e2e exact-size: export succeeds (%1)")
                      .arg(job.result().error.message)
                      .toUtf8());
            const QString png = QDir(dir).filePath(QStringLiteral("fitpad0001.png"));
            const QImage image(png);
            check(image.size() == exact,
                  QStringLiteral("e2e exact-size: the image is exactly %1x%2 (got %3x%4)")
                      .arg(exact.width()).arg(exact.height())
                      .arg(image.width()).arg(image.height())
                      .toUtf8());
            if (!image.isNull()) {
                // The margin is on the axis the fitted art is shorter on.
                const bool horizontal = render.width() < exact.width();
                const int mx = horizontal ? 0 : exact.width() / 2;
                const int my = horizontal ? exact.height() / 2 : 0;
                check(image.hasAlphaChannel() && qAlpha(image.pixel(mx, my)) == 0,
                      "e2e exact-size: the margin is transparent (a stretch would not be)");
                const QImage rgb = image.convertToFormat(QImage::Format_ARGB32);
                long ink = 0;
                for (int y = 0; y < rgb.height(); ++y) {
                    for (int x = 0; x < rgb.width(); ++x) {
                        const QRgb p = rgb.pixel(x, y);
                        if (qAlpha(p) > 8 && (qRed(p) + qGreen(p) + qBlue(p)) > 24) ++ink;
                    }
                }
                check(ink > 0, "e2e exact-size: the art itself is in the image");
            }
            QDir(dir).removeRecursively();
        }
    }

    // ---- 10. an opaque export paints its background -------------------
    {
        const QString dir = aeTestTempPath("ae_e2e_bg");
        QDir(dir).removeRecursively();
        QDir().mkpath(dir);
        const QColor background(23, 23, 23); // the theme's recessed canvas token
        ExportSpec spec = imageSpecFor(dir, QStringLiteral("bg"), QStringLiteral("png"),
                                       QSize(96, 64), FrameSelection::fromRange(minFrame, minFrame),
                                       fps, false);
        // A STILL is one file, not a directory: its output path is the file.
        spec.output.path = QDir(dir).filePath(QStringLiteral("bg.png"));
        spec.request.viewportBackground = background;
        ExportPlan plan;
        plan.target.label = QStringLiteral("harness");
        plan.artifact = ArtifactKind::Still;
        plan.imageSuffix = QStringLiteral("png");
        plan.size = QSize(96, 64);
        plan.renderSize = QSize(96, 64);
        plan.selection = FrameSelection::fromRange(minFrame, minFrame);
        plan.fps = fps;
        plan.alphaEnabled = false;
        ExportJob job(&project, spec);
        job.setPresetPlan(plan);
        job.start();
        check(job.result().status == ExportStatus::Ok, "e2e background: the still export succeeds");
        const QImage image(QDir(dir).filePath(QStringLiteral("bg.png")));
        check(!image.isNull(), "e2e background: the file is a readable image");
        if (!image.isNull()) {
            const QRgb corner = image.pixel(0, 0);
            check(qAlpha(corner) == 255, "e2e background: the file is opaque");
            check(qRed(corner) == background.red() && qGreen(corner) == background.green()
                      && qBlue(corner) == background.blue(),
                  QStringLiteral("e2e background: the corner is the viewport colour (%1,%2,%3)")
                      .arg(qRed(corner)).arg(qGreen(corner)).arg(qBlue(corner))
                      .toUtf8());
        }
        QDir(dir).removeRecursively();
    }

    // ---- 11. audio is mixed, muxed and as long as the video ----------
    {
        // A 1 s 16-bit mono PCM WAV, so the mixer has something to decode.
        const QString wav = aeTestTempPath("ae_e2e_tone.wav");
        {
            QFile f(wav);
            if (f.open(QIODevice::WriteOnly)) {
                const int rate = 48000, samples = rate;
                const int dataBytes = samples * 2;
                QByteArray h;
                const auto put32 = [&](quint32 v) {
                    h.append(char(v & 0xff));
                    h.append(char((v >> 8) & 0xff));
                    h.append(char((v >> 16) & 0xff));
                    h.append(char((v >> 24) & 0xff));
                };
                const auto put16 = [&](quint16 v) {
                    h.append(char(v & 0xff));
                    h.append(char((v >> 8) & 0xff));
                };
                h.append("RIFF");
                put32(36 + dataBytes);
                h.append("WAVE");
                h.append("fmt ");
                put32(16);
                put16(1);
                put16(1);
                put32(rate);
                put32(rate * 2);
                put16(2);
                put16(16);
                h.append("data");
                put32(dataBytes);
                f.write(h);
                f.write(QByteArray(dataBytes, '\0'));
                f.close();
            }
        }
        media::AudioMixer::Track track;
        track.path = wav;
        track.startFrame = minFrame;
        track.endFrame = 0;
        track.volume = 1.0f;
        track.enabled = true;

        const QString out = aeTestTempPath("ae_e2e_audio.mp4");
        QFile::remove(out);
        const ExportResult r =
            runJob(project, videoSpecFor(out, mp4, x264, small, twoFrames, fps,
                                         QStringLiteral("yuv420p"), false),
                   QVector<media::AudioMixer::Track>{track});
        check(r.status == ExportStatus::Ok,
              QStringLiteral("e2e audio: export succeeds (%1)").arg(r.error.message).toUtf8());
        check(ffprobeHasAudio(out), "e2e audio: the output carries an audio stream");
        const double wantSeconds = double(maxFrame - minFrame + 1) / fps;
        const double gotSeconds = ffprobeAudioSeconds(out);
        QTextStream(stdout) << "    audio " << gotSeconds << "s, video " << wantSeconds << "s\n";
        check(gotSeconds > wantSeconds * 0.8 && gotSeconds < wantSeconds * 1.5,
              QStringLiteral("e2e audio: the audio lasts as long as the video (%1s vs %2s)")
                  .arg(gotSeconds, 0, 'f', 3)
                  .arg(wantSeconds, 0, 'f', 3)
                  .toUtf8());
        QFile::remove(out);
    }

    // ---- 11b. the audio layout override reaches the FILE ----------------
    {
        const QString wav = aeTestTempPath("ae_e2e_tone.wav");
        media::AudioMixer::Track track;
        track.path = wav;
        track.startFrame = minFrame;
        track.endFrame = 0;
        track.volume = 1.0f;
        track.enabled = true;

        ExportSpec spec = videoSpecFor(aeTestTempPath("ae_e2e_audio_layout.mp4"), mp4, x264,
                                       small, twoFrames, fps, QStringLiteral("yuv420p"), false);
        spec.request.audioSampleRateOverride = 44100;
        spec.request.audioChannelsOverride = 1;
        const QString out = spec.output.path;
        QFile::remove(out);
        const ExportResult r =
            runJob(project, spec, QVector<media::AudioMixer::Track>{track});
        check(r.status == ExportStatus::Ok,
              QStringLiteral("e2e audio layout: export succeeds (%1)").arg(r.error.message).toUtf8());
        int rate = 0, channels = 0;
        check(ffprobeAudioFormat(out, &rate, &channels),
              "e2e audio layout: the stream's format is readable");
        QTextStream(stdout) << "    audio " << rate << " Hz, " << channels << " ch\n";
        check(rate == 44100 && channels == 1,
              QStringLiteral("e2e audio layout: the file is 44100 Hz mono (%1 Hz, %2 ch)")
                  .arg(rate)
                  .arg(channels)
                  .toUtf8());
        QFile::remove(out);
    }

    // ---- 11c. a two-pass bitrate export runs both passes ---------------
    {
        ExportSpec spec = videoSpecFor(aeTestTempPath("ae_e2e_twopass.mp4"), mp4, x264, small,
                                       twoFrames, fps, QStringLiteral("yuv420p"), false);
        spec.request.rateControl = 1;
        spec.request.videoBitrateKbps = 600;
        spec.request.twoPass = true;
        spec.logPath = aeTestTempPath("ae_e2e_twopass.log");
        QFile::remove(spec.logPath);
        const QString out = spec.output.path;
        QFile::remove(out);
        ExportJob job(&project, spec);
        job.start();
        const ExportResult r = job.result();
        check(r.status == ExportStatus::Ok,
              QStringLiteral("e2e two-pass: the export succeeds (%1)").arg(r.error.message).toUtf8());
        QString logText;
        {
            QFile log(r.logPath);
            if (log.open(QIODevice::ReadOnly)) logText = QString::fromUtf8(log.readAll());
        }
        check(logText.contains(QStringLiteral("Two-pass statistics:")),
              QStringLiteral("e2e two-pass: the statistics pass is in the log (%1)")
                  .arg(r.logPath));
        int w = 0, h = 0;
        check(ffprobeVideo(out, &w, &h),
              QStringLiteral("e2e two-pass: the pass-2 file has a video stream (%1x%2)")
                  .arg(w)
                  .arg(h));
        // The statistics file is a temporary of the encode, not an artifact.
        const QDir dir = QFileInfo(out).absoluteDir();
        const QStringList leftovers =
            dir.entryList({QStringLiteral("*.pass*.stats")}, QDir::Files);
        check(leftovers.isEmpty(),
              QStringLiteral("e2e two-pass: no statistics file is left behind (%1)")
                  .arg(leftovers.join(QStringLiteral(", "))));
        QFile::remove(out);
        QFile::remove(spec.logPath);
    }

    // ---- 12. cancel leaves no file -----------------------------------
    {
        const QString out = aeTestTempPath("ae_e2e_cancel.mp4");
        QFile::remove(out);
        ExportJob job(&project, videoSpecFor(out, mp4, x264, small,
                                             FrameSelection::fromRange(minFrame, maxFrame), fps,
                                             QStringLiteral("yuv420p"), false));
        QObject::connect(&job, &ExportJob::progressChanged, &job,
                         [&job](const ExportProgress& aProgress) {
                             if (aProgress.stage == ExportStage::Rendering
                                 && aProgress.framesDone >= 1) {
                                 job.cancel();
                             }
                         });
        job.start();
        check(job.result().status == ExportStatus::Canceled, "e2e cancel: the result is Canceled");
        check(!QFileInfo::exists(out), "e2e cancel: no file was committed");
    }

    // ---- 13. the renderer alone: frames without a file ----------------
    {
        ExportSpec spec = videoSpecFor(QString(), mp4, x264, small, twoFrames, fps,
                                       QStringLiteral("yuv420p"), false);
        ctrl::exporting::ProjectFacts facts;
        facts.imageSize = project.attribute().imageSize();
        facts.fps = fps;
        facts.frameRange = project.attribute().frameRange();
        const ExportPlan plan = ExportPlanner::planFor(facts, &spec);
        check(plan.ok(), QStringLiteral("e2e render: the plan resolves (%1)").arg(plan.error).toUtf8());
        ExportRenderer renderer;
        ExportError error;
        check(renderer.begin(plan, spec.request, &project, &error),
              QStringLiteral("e2e render: the renderer starts (%1)").arg(error.message).toUtf8());
        check(renderer.frameCount() == 2,
              QStringLiteral("e2e render: two output frames (%1)").arg(renderer.frameCount()));
        int drawn = 0;
        for (int i = 0; i < renderer.frameCount(); ++i) {
            QImage frame;
            if (!renderer.render(i, &frame, &error) || frame.isNull()) continue;
            long ink = 0;
            const QImage gray = frame.convertToFormat(QImage::Format_ARGB32);
            for (int y = 0; y < gray.height(); ++y) {
                for (int x = 0; x < gray.width(); ++x) {
                    const QRgb p = gray.pixel(x, y);
                    if (qAlpha(p) > 8 && (qRed(p) + qGreen(p) + qBlue(p)) > 24) ++ink;
                }
            }
            if (ink > 0) ++drawn;
        }
        renderer.end();
        check(drawn == 2, QStringLiteral("e2e render: every frame has artwork (%1 of 2)").arg(drawn));
    }

    // ---- 13a. a named destination with an Advanced format override -----
    // The UI now lets a named destination's format be overridden (Media Encoder,
    // Resolve and HandBrake all do). This drives the real planner and the real
    // encoder, not just the form model: the destination's caps/notes stay, the
    // container becomes the chosen one, and the file really is WebM.
    if (media::ffmpeg::encoderAvailable("libvpx-vp9")) {
        const QString out = aeTestTempPath("ae_e2e_format_override.webm");
        QFile::remove(out);
        ExportSpec spec = videoSpecFor(out, QStringLiteral("webm"), QStringLiteral("libvpx-vp9"),
                                       small, twoFrames, fps, QStringLiteral("yuv420p"), false);
        spec.target.id = QStringLiteral("generic.video");
        spec.manualContainer = QStringLiteral("webm");

        ctrl::exporting::ProjectFacts facts;
        facts.imageSize = project.attribute().imageSize();
        facts.fps = fps;
        facts.frameRange = project.attribute().frameRange();
        ExportSpec planned = spec;
        const ExportPlan plan = ExportPlanner::planFor(facts, &planned);
        check(plan.ok(), QStringLiteral("e2e override: the plan resolves (%1)")
                             .arg(plan.error).toUtf8());
        check(plan.formatOverridden, "e2e override: the plan records the override");
        check(plan.formatExpected == QStringLiteral("mp4"),
              QStringLiteral("e2e override: the destination still expects MP4 (%1)")
                  .arg(plan.formatExpected).toUtf8());
        check(plan.config.container == QStringLiteral("webm"),
              QStringLiteral("e2e override: the plan writes WebM (%1)")
                  .arg(plan.config.container).toUtf8());

        const ExportResult result = runJob(project, spec);
        check(result.status == ExportStatus::Ok,
              QStringLiteral("e2e override: the file is written (%1)")
                  .arg(result.error.message).toUtf8());
        const QString format = ffprobeLine(out, QStringLiteral("format=format_name"));
        check(format.contains(QStringLiteral("webm")),
              QStringLiteral("e2e override: the file is really WebM (%1)").arg(format).toUtf8());
        QFile::remove(out);
    }

    // ---- 13b. the preview path: the same frame at thumbnail scale -------
    // The settings page samples the plan through beginPreview. It must not
    // allocate a project-sized target for a 48 px thumbnail, it must keep the
    // art's aspect, and it must draw the same content (mean colour) as the
    // full-size frame scaled down.
    {
        ExportSpec spec = videoSpecFor(QString(), mp4, x264, QSize(nativeW, nativeH), twoFrames,
                                       fps, QStringLiteral("yuv420p"), false);
        ctrl::exporting::ProjectFacts facts;
        facts.imageSize = project.attribute().imageSize();
        facts.fps = fps;
        facts.frameRange = project.attribute().frameRange();
        const ExportPlan plan = ExportPlanner::planFor(facts, &spec);
        check(plan.ok(), QStringLiteral("e2e preview: the plan resolves (%1)")
                             .arg(plan.error).toUtf8());

        // One renderer at a time: each owns a VAO and restores the binding it
        // found, so two live instances nest their saved state. The application
        // never nests them (the preview worker is stopped before an export), and
        // this gate must not invent a situation the product cannot reach.
        ExportError error;
        ExportRenderer full;
        check(full.begin(plan, spec.request, &project, &error),
              QStringLiteral("e2e preview: the full renderer starts (%1)")
                  .arg(error.message).toUtf8());
        const QSize fullSize = full.renderSize();
        check(std::max(fullSize.width(), fullSize.height()) ==
                  std::max(plan.renderSize.width(), plan.renderSize.height()),
              "e2e preview: the full render still leaves at the plan's render size");
        QImage fullFrame;
        const bool fullOk = full.render(0, &fullFrame, &error) && !fullFrame.isNull();
        full.end();

        ExportRenderer thumb;
        check(thumb.beginPreview(plan, spec.request, &project, 48, &error),
              QStringLiteral("e2e preview: the preview renderer starts (%1)")
                  .arg(error.message).toUtf8());
        const QSize thumbSize = thumb.renderSize();
        check(std::max(thumbSize.width(), thumbSize.height()) <= 48,
              QStringLiteral("e2e preview: the target is capped at 48 px (%1x%2)")
                  .arg(thumbSize.width()).arg(thumbSize.height()));
        const double wantAspect =
            double(plan.renderSize.width()) / std::max(1, plan.renderSize.height());
        const double gotAspect =
            double(thumbSize.width()) / std::max(1, thumbSize.height());
        check(std::abs(wantAspect - gotAspect) < 0.05,
              QStringLiteral("e2e preview: the thumbnail keeps the art's aspect (%1 vs %2)")
                  .arg(gotAspect, 0, 'f', 3)
                  .arg(wantAspect, 0, 'f', 3));

        QImage thumbFrame;
        const bool thumbOk = thumb.render(0, &thumbFrame, &error) && !thumbFrame.isNull();
        check(fullOk && thumbOk, "e2e preview: both renders draw the sample frame");
        if (thumbOk) check(thumbFrame.size() == thumbSize,
                           QStringLiteral("e2e preview: the image is the thumbnail size (%1x%2)")
                               .arg(thumbFrame.width()).arg(thumbFrame.height()));
        if (fullOk && thumbOk && !thumbSize.isEmpty()) {
            const QImage reference = fullFrame.scaled(thumbSize, Qt::IgnoreAspectRatio,
                                                      Qt::SmoothTransformation)
                                         .convertToFormat(QImage::Format_RGBA8888);
            const QImage sample =
                thumbFrame.convertToFormat(QImage::Format_RGBA8888);
            double sum = 0.0;
            qint64 count = 0;
            for (int y = 0; y < reference.height(); ++y) {
                const uchar* a = reference.constScanLine(y);
                const uchar* b = sample.constScanLine(y);
                for (int x = 0; x < reference.width(); ++x) {
                    for (int c = 0; c < 3; ++c) {
                        sum += std::abs(int(a[x * 4 + c]) - int(b[x * 4 + c]));
                        ++count;
                    }
                }
            }
            const double mean = count > 0 ? sum / double(count) : 0.0;
            check(mean < 16.0,
                  QStringLiteral("e2e preview: it shows the same picture (mean |d| %1)")
                      .arg(mean, 0, 'f', 2));
        }
        thumb.end();
    }

    // ---- 14. the GUI's own path: ExportQueue on a worker ----------------
    // The app's export window does not call ExportJob directly: it enqueues the
    // job, and the queue runs it on a worker with a context SHARING this
    // viewport's. That path (thread-local gl::Global, the shared textures, the
    // queued result) is what this section gates. The real window holds the
    // viewport's rendering lock; the harness disables its updates instead.
    {
        const QString out = aeTestTempPath("ae_e2e_queue_still.png");
        QFile::remove(out);
        // Manual image containers are sequences: one selected frame writes one
        // numbered file inside the output folder. The result names the file.
        ExportSpec spec = imageSpecFor(QFileInfo(out).absolutePath(),
                                       QStringLiteral("ae_e2e_queue_still"),
                                       QStringLiteral("png"),
                                       QSize(nativeW, nativeH),
                                       FrameSelection::fromRange(minFrame, minFrame), fps, false);
        gui::ExportQueue queue;
        queue.setShareContext(glWidget.context());
        ExportResult result;
        bool finished = false;
        QEventLoop loop;
        QObject::connect(&queue, &gui::ExportQueue::itemFinished, &loop,
                         [&](int aIndex) {
                             if (const auto* item = queue.itemAt(aIndex)) result = item->result;
                             finished = true;
                             loop.quit();
                         });
        glWidget.setUpdatesEnabled(false);
        queue.enqueue(&project, spec, {}, QStringLiteral("ae_e2e_queue_still.png"));
        QTimer::singleShot(180000, &loop, &QEventLoop::quit);
        loop.exec();
        glWidget.setUpdatesEnabled(true);

        check(finished, "e2e queue: the worker's result reaches the GUI thread");
        check(queue.usedWorker(),
              "e2e queue: a shared viewport context runs the job on a worker");
        check(result.status == ExportStatus::Ok,
              QStringLiteral("e2e queue: the export succeeds (%1)").arg(result.error.message).toUtf8());
        check(result.files.size() == 1,
              QStringLiteral("e2e queue: one numbered frame was written (%1)")
                  .arg(result.files.size()));
        const QString produced =
            result.files.isEmpty() ? QString() : result.files.first().path;
        QImage still(produced);
        long ink = 0;
        if (!still.isNull()) {
            const QImage argb = still.convertToFormat(QImage::Format_ARGB32);
            for (int y = 0; y < argb.height(); ++y) {
                for (int x = 0; x < argb.width(); ++x) {
                    const QRgb p = argb.pixel(x, y);
                    if (qAlpha(p) > 8 && (qRed(p) + qGreen(p) + qBlue(p)) > 24) ++ink;
                }
            }
        }
        check(!still.isNull() && still.size() == QSize(nativeW, nativeH),
              QStringLiteral("e2e queue: the file is the project's size (%1x%2)")
                  .arg(still.width())
                  .arg(still.height()));
        check(ink > 0, QStringLiteral("e2e queue: the worker rendered artwork (%1 px)").arg(ink));
    }

    QTextStream(stdout) << (failures == 0 ? "PASS" : "FAIL") << " media_exporter_e2e ("
                        << failures << " failures)\n";
    return failures == 0 ? 0 : 1;
}

#endif // !_WIN32
