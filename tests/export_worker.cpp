// PORTABLE EXPORT WORKER GATE (Linux and Windows): drives the real ExportPreview
// and ExportQueue workers with an independent GL context, a pageable live project
// and a frozen in-memory clone. Unlike media_exporter_e2e (whose shell-driven
// ffprobe/ffmpeg checks are Unix-only), this gate uses no POSIX shell: it decodes
// the preview tiles and queued PNG with QImage, so it also exercises the Windows
// WGL worker/preview path.
//
// harness: Qt Test (QApplication + QOffscreenSurface/QOpenGLContext; display class).
#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLVersionFunctionsFactory>
#include <QScopedPointer>
#include <QSurfaceFormat>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QUrl>
#include <QVariantMap>
#include <memory>

#include "XCAssert.h"
#include "core/Frame.h"
#include "core/Project.h"
#include "ctrl/export/ExportPlanner.h"
#include "ctrl/export/ExportTypes.h"
#include "filter_frame_fixture.h"
#include "gl/DeviceInfo.h"
#include "gl/Global.h"
#include "gl/VertexArrayObject.h"
#include "gui/export/ExportPreview.h"
#include "gui/export/ExportQueue.h"

namespace {
class HarnessAssertHandler: public XCAssertHandler {
public:
    void failure() const override { std::abort(); }
};
class HarnessErrorHandler: public XCErrorHandler {
public:
    void critical(const QString& t, const QString&, const QString&) const override {
        std::fprintf(stderr, "XC_FATAL %s\n", qPrintable(t));
        std::abort();
    }
};
HarnessAssertHandler gAssertHandler;
HarnessErrorHandler gErrorHandler;

int inkPixels(const QImage& aImage) {
    if (aImage.isNull()) return 0;
    const QImage argb = aImage.convertToFormat(QImage::Format_ARGB32);
    int ink = 0;
    for (int y = 0; y < argb.height(); ++y) {
        for (int x = 0; x < argb.width(); ++x) {
            const QRgb p = argb.pixel(x, y);
            if (qAlpha(p) > 8 && (qRed(p) + qGreen(p) + qBlue(p)) > 24)
                ++ink;
        }
    }
    return ink;
}

ctrl::exporting::ExportSpec imageSpecFor(const QString& aDirectory, const QString& aStem,
                              const QString& aSuffix, const QSize& aSize,
                              const ctrl::FrameSelection& aSelection, int aFps) {
    ctrl::exporting::ExportSpec spec;
    spec.manualContainer = QStringLiteral("image/") + aSuffix;
    spec.request.requestedSize = aSize;
    spec.request.selection = aSelection;
    spec.request.fps = aFps;
    spec.request.allowTransparency = true;
    spec.quality = ctrl::QualityBucket::Balanced;
    spec.output.path = aDirectory;
    spec.output.imageStem = aStem;
    spec.output.overwrite = ctrl::exporting::OverwritePolicy::Replace;
    spec.output.verify = true;
    return spec;
}
} // namespace

XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

class TestExportWorker: public QObject {
    Q_OBJECT

    QOffscreenSurface mSurface;
    QOpenGLContext mContext;
    QScopedPointer<gl::VertexArrayObject> mDefaultVao;
    gl::DeviceInfo mDevice;

private slots:
    void initTestCase() {
        QSurfaceFormat format;
        format.setProfile(QSurfaceFormat::CoreProfile);
        format.setVersion(gl::Global::kVersion.first, gl::Global::kVersion.second);
        mSurface.setFormat(format);
        mSurface.create();
        mContext.setFormat(format);
        QVERIFY2(mSurface.isValid(), "the main offscreen surface is valid");
        QVERIFY2(mContext.create(), "the main GL context is created");
        QVERIFY2(mContext.makeCurrent(&mSurface), "the main GL context is current");
        auto* funcs = QOpenGLVersionFunctionsFactory::get<gl::Global::Functions>(&mContext);
        QVERIFY2(funcs && funcs->initializeOpenGLFunctions(), "the main GL functions initialize");
        gl::Global::setContext(mContext, mSurface);
        gl::Global::setFunctions(*funcs);
        mDefaultVao.reset(new gl::VertexArrayObject());
        mDefaultVao->bind();
        mDevice.vender = QStringLiteral("test").toStdString();
        mDevice.renderer = QStringLiteral("test").toStdString();
        mDevice.version = QStringLiteral("5").toStdString();
        mDevice.maxTextureSize = 16384;
        mDevice.maxRenderBufferSize = 16384;
        gl::DeviceInfo::setInstance(&mDevice);
    }

    void cleanupTestCase() {
        mDefaultVao.reset();
        gl::DeviceInfo::setInstance(nullptr);
        gl::Global::clearContext();
        gl::Global::clearFunctions();
        mContext.doneCurrent();
    }

    void previewAndQueueOnIndependentWorker() {
        const QSize canvas(640, 640);
        const QSize imageSize(600, 600); // pageable (> 512), so VirtualTexture is live
        filter_frame::Scene scene(canvas, imageSize, 1, filter_frame::Scene::Pattern::Stripes);
        const int fps = scene.project().attribute().fps() > 0
                            ? scene.project().attribute().fps() : 24;
        const ctrl::FrameSelection firstFrame =
            ctrl::FrameSelection::fromRange(0, 0);

        // --- settings preview through the real worker ------------------------------
        {
            ctrl::exporting::ExportSpec spec = imageSpecFor(QDir::tempPath(), QStringLiteral("unused"),
                                                 QStringLiteral("png"), canvas, firstFrame, fps);
            ctrl::exporting::ProjectFacts facts;
            facts.imageSize = scene.project().attribute().imageSize();
            facts.fps = fps;
            facts.frameRange = scene.project().attribute().frameRange();
            const ctrl::ExportPlan plan = ctrl::exporting::ExportPlanner::planFor(facts, &spec);
            QVERIFY2(plan.ok(), qPrintable(QStringLiteral("preview plan resolves: ") + plan.error));

            gui::ExportPreview preview;
            preview.setProject(&scene.project());
            preview.request(plan, spec.request);
            QElapsedTimer timer;
            timer.start();
            // R3-ok: predicate wait for the preview worker's result; deadline fails below.
            while ((preview.rendering() || preview.frames().isEmpty()) && timer.elapsed() < 30000) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            }
            QVERIFY2(preview.errorText().isEmpty(),
                     qPrintable(QStringLiteral("preview error: ") + preview.errorText()));
            QVERIFY2(!preview.rendering() && !preview.frames().isEmpty(),
                     "the preview worker delivered sample frames");
            const QVariantMap first = preview.frames().first().toMap();
            const QImage frame(first.value(QStringLiteral("url")).toUrl().toLocalFile());
            QVERIFY2(!frame.isNull(), "the preview frame decodes from its tile file");
            QVERIFY2(inkPixels(frame) > 0, "the preview frame contains artwork");
            preview.stopNow();
        }

        // --- export queue worker: clone + independent context + real PNG ----------
        {
            QTemporaryDir outDir;
            QVERIFY2(outDir.isValid(), "the output directory is valid");
            const ctrl::exporting::ExportSpec spec =
                imageSpecFor(outDir.path(), QStringLiteral("worker_shot"), QStringLiteral("png"),
                             canvas, firstFrame, fps);
            gui::ExportQueue queue;
            ctrl::exporting::ExportResult result;
            bool finished = false;
            QEventLoop loop;
            QObject::connect(&queue, &gui::ExportQueue::itemFinished, &loop, [&](int aIndex) {
                if (const auto* item = queue.itemAt(aIndex))
                    result = item->result;
                finished = true;
                loop.quit();
            });
            QTimer::singleShot(60000, &loop, &QEventLoop::quit);
            queue.enqueue(&scene.project(), spec, {}, QStringLiteral("worker_shot.png"));
            if (!finished)
                loop.exec();
            QVERIFY2(finished, "the export queue worker finishes");
            QVERIFY2(queue.usedWorker(),
                     "the export queue ran on its independent worker context");
            QVERIFY2(result.status == ctrl::exporting::ExportStatus::Ok,
                     qPrintable(QStringLiteral("the export succeeds: ") + result.error.message));
            QVERIFY2(result.files.size() == 1,
                     qPrintable(QStringLiteral("one output file (%1)").arg(result.files.size())));
            const QString produced = result.files.first().path;
            QVERIFY2(QFileInfo::exists(produced), "the output file exists");
            const QImage still(produced);
            QVERIFY2(!still.isNull() && still.size() == canvas,
                     "the exported PNG opens at the requested size");
            QVERIFY2(inkPixels(still) > 0, "the exported PNG contains artwork");
            queue.shutdown();
        }
    }
};

QTEST_MAIN(TestExportWorker)
#include "export_worker.moc"
