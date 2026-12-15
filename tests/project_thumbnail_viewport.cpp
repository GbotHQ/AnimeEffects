// Saving a project through the real viewport context must embed its thumbnail.
//
// project_thumbnail.cpp covers the THMB format and the renderer with an
// offscreen context. This small display gate pins the other half: ctrl::System
// saves a project while the registered context is a QOpenGLWidget (the shape
// the application's viewport uses), and the saved file carries a decoded PNG of
// the first frame. It fails if makeCurrentIfReady() or the save-time render path
// only works for offscreen contexts.
//
// harness: Qt Test (QApplication + a shown QOpenGLWidget; display class).
#include <QApplication>
#include <QColor>
#include <QFile>
#include <QImage>
#include <QOpenGLVersionFunctionsFactory>
#include <QOpenGLWidget>
#include <QSize>
#include <QSurfaceFormat>
#include <QTemporaryDir>
#include <QTest>
#include <cstdlib>

#include "XCAssert.h"
#include "core/Project.h"
#include "ctrl/ProjectLoader.h"
#include "ctrl/ProjectSaver.h"
#include "ctrl/System.h"
#include "filter_frame_fixture.h"
#include "gl/DeviceInfo.h"
#include "gl/Global.h"
#include "util/IProgressReporter.h"
#include "anie_thumbnail.h"

namespace {

class HarnessAssertHandler: public XCAssertHandler {
public:
    void failure() const override { std::abort(); }
};
class HarnessErrorHandler: public XCErrorHandler {
public:
    void critical(const QString&, const QString&, const QString&) const override { std::abort(); }
};
HarnessAssertHandler gAssertHandler;
HarnessErrorHandler gErrorHandler;

class NullAnimator: public core::Animator {
public:
    core::Frame currentFrame() const override { return core::Frame(); }
    void stop() override {}
    void suspend() override {}
    void resume() override {}
    bool isSuspended() const override { return false; }
};

class NullReporter: public util::IProgressReporter {
public:
    void setSection(const QString&) override {}
    void setMaximum(int) override {}
    void setProgress(int) override {}
    bool wasCanceled() const override { return false; }
};

std::uint32_t readLe32(const QByteArray& aBytes, int aAt) {
    const auto* p = reinterpret_cast<const unsigned char*>(aBytes.constData() + aAt);
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) |
           (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
}

} // namespace

XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

class TestProjectThumbnailViewport: public QObject {
    Q_OBJECT

    QTemporaryDir mDir;
    QOpenGLWidget* mWidget = nullptr;
    gl::DeviceInfo mDevice;

private slots:
    void initTestCase() {
        QVERIFY2(mDir.isValid(), "a temporary directory exists");
        QSurfaceFormat format;
        format.setProfile(QSurfaceFormat::CoreProfile);
        format.setVersion(gl::Global::kVersion.first, gl::Global::kVersion.second);
        format.setSamples(4);
        QSurfaceFormat::setDefaultFormat(format);
        mWidget = new QOpenGLWidget;
        mWidget->resize(64, 64);
        mWidget->show();
        mWidget->makeCurrent();
        QVERIFY2(mWidget->context(), "the viewport context exists");
        auto* funcs = QOpenGLVersionFunctionsFactory::get<gl::Global::Functions>(mWidget->context());
        QVERIFY2(funcs && funcs->initializeOpenGLFunctions(), "the GL functions initialize");
        gl::Global::setContext(*mWidget);
        gl::Global::setFunctions(*funcs);
        mDevice.vender = QStringLiteral("test").toStdString();
        mDevice.renderer = QStringLiteral("test").toStdString();
        mDevice.version = QStringLiteral("5").toStdString();
        mDevice.maxTextureSize = 16384;
        mDevice.maxRenderBufferSize = 16384;
        gl::DeviceInfo::setInstance(&mDevice);
    }

    void cleanupTestCase() {
        mWidget->makeCurrent();
        gl::Global::clearContext();
        gl::Global::clearFunctions();
        mWidget->doneCurrent();
        delete mWidget;
        mWidget = nullptr;
    }

    void systemSaveThroughViewportEmbedsFirstFrame() {
        const QString path = mDir.filePath(QStringLiteral("viewport.anie"));
        const int saveFrameRange = 5;
        {
            filter_frame::Scene scene(QSize(160, 90), QSize(160, 90), 1);
            scene.layer(0)->setDefaultPosture(QVector2D(80, 45));
            scene.project().attribute().setFrameRange(util::Range(saveFrameRange, 8));
            ctrl::ProjectSaver saver;
            QVERIFY2(saver.save(path, scene.project()), qPrintable(saver.log()));
        }

        NullAnimator animator;
        ctrl::System system(mDir.filePath(QStringLiteral("cache")));
        system.setAnimator(animator);
        NullReporter reporter;
        auto opened = system.openProject(path, nullptr, reporter, false);
        QVERIFY2(opened, "the project opens through System");
        const auto saved = system.saveProject(*opened.project, false);
        QVERIFY2(saved, qPrintable(saved.message));

        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray bytes = file.readAll();
        const int at = bytes.indexOf(QByteArrayLiteral("THMB"));
        QVERIFY(at >= 0);
        QCOMPARE(readLe32(bytes, at + 8), std::uint32_t(1));
        QCOMPARE(readLe32(bytes, at + 12), std::uint32_t(160));
        QCOMPARE(readLe32(bytes, at + 16), std::uint32_t(90));
        anie::EmbeddedThumbnail embedded;
        QVERIFY(anie::ExtractEmbeddedThumbnail(
            reinterpret_cast<const std::uint8_t*>(bytes.constData()),
            std::size_t(bytes.size()), embedded));
        const QImage image = QImage::fromData(
            QByteArray(reinterpret_cast<const char*>(embedded.png.data()),
                       int(embedded.png.size())), "PNG");
        QCOMPARE(image.size(), QSize(160, 90));
        const QColor center = image.pixelColor(80, 45);
        QVERIFY2(center.alpha() >= 250 && center.red() >= 250 && center.green() >= 250 &&
                     center.blue() >= 250,
                 "the saved thumbnail is the rendered white frame");
        system.closeProject(*opened.project);
    }
};

QTEST_MAIN(TestProjectThumbnailViewport)

#include "project_thumbnail_viewport.moc"
