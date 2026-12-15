// Format 0.30: projects carry a readable PNG thumbnail.
//
// The THMB block lives after AUDI and before the resource tree so the Windows
// shell provider can paint it from the file prefix. These cases pin:
//   * a save with an image writes a standard PNG that QImage and the portable
//     provider parser both read, with the exact pixels that went in;
//   * a save without an image writes the format-0 form and still reloads;
//   * a pre-0.30 file with no THMB block still loads (old projects use the
//     provider's load-and-render fallback);
//   * a corrupt thumbnail payload is ignored rather than failing the document,
//     while a corrupt framing length fails cleanly;
//   * renderProjectThumbnail renders the FIRST frame of the project range at
//     the thumbnail size, keeps alpha, and never changes the current frame.
//
// harness: Qt Test (QApplication + an offscreen core-profile context; the
// format cases need no window, the render cases use the same export renderer
// the app saves with). One binary, cases share the context and temp dir.
#include <QApplication>
#include <QBuffer>
#include <QColor>
#include <QFile>
#include <QImage>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLVersionFunctionsFactory>
#include <QScopedPointer>
#include <QSize>
#include <QSurfaceFormat>
#include <QTemporaryDir>
#include <QTest>
#include <cstring>
#include <memory>

#include "XCAssert.h"
#include "core/ChannelTrack.h"
#include "core/FormatVersion.h"
#include "core/Project.h"
#include "core/TimeLine.h"
#include "ctrl/ProjectLoader.h"
#include "ctrl/ProjectSaver.h"
#include "ctrl/ProjectThumbnail.h"
#include "ctrl/System.h"
#include "filter_frame_fixture.h"
#include "gl/DeviceInfo.h"
#include "gl/Global.h"
#include "gl/VertexArrayObject.h"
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

[[maybe_unused]] QByteArray aeCheckText(const char* aText) { return QByteArray(aText); }
[[maybe_unused]] QByteArray aeCheckText(const QString& aText) { return aText.toUtf8(); }

#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckText(what).constData(), __FILE__, __LINE__)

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

gl::DeviceInfo makeDeviceInfo() {
    gl::DeviceInfo dev;
    dev.vender = "test";
    dev.renderer = "test";
    dev.version = "5";
    dev.maxTextureSize = 16384;
    dev.maxRenderBufferSize = 16384;
    return dev;
}

std::uint32_t readLe32(const QByteArray& aBytes, int aAt) {
    const auto* p = reinterpret_cast<const unsigned char*>(aBytes.constData() + aAt);
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) |
           (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
}

void writeLe32(QByteArray& aBytes, int aAt, std::uint32_t aValue) {
    aBytes[aAt + 0] = char(aValue & 0xff);
    aBytes[aAt + 1] = char((aValue >> 8) & 0xff);
    aBytes[aAt + 2] = char((aValue >> 16) & 0xff);
    aBytes[aAt + 3] = char((aValue >> 24) & 0xff);
}

QByteArray encodePng(const QImage& aImage) {
    QByteArray out;
    QBuffer buffer(&out);
    if (buffer.open(QIODevice::WriteOnly)) aImage.save(&buffer, "PNG");
    return out;
}

QImage patternedImage() {
    QImage image(32, 16, QImage::Format_ARGB32);
    image.fill(QColor(0, 0, 0, 0));
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            image.setPixelColor(x, y, QColor((x * 8) & 255, (y * 16) & 255, (x + y) & 255,
                                             x < 4 ? 128 : 255));
        }
    }
    return image;
}

} // namespace

XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

class TestProjectThumbnail: public QObject {
    Q_OBJECT

    QTemporaryDir mDir;
    QOffscreenSurface mSurface;
    QOpenGLContext mContext;
    QScopedPointer<gl::VertexArrayObject> mDefaultVao;
    gl::DeviceInfo mDevice;

    bool saveRichFixture(const QString& aPath) {
        NullAnimator animator;
        core::Project project(QString(), animator, nullptr);
        project.attribute().setImageSize(QSize(64, 32));
        project.attribute().setFrameRange(util::Range(5, 50));
        project.attribute().setFps(12);
        ctrl::ProjectSaver saver;
        return saver.save(aPath, project, patternedImage());
    }

private slots:
    void initTestCase() {
        QVERIFY2(mDir.isValid(), "a temporary directory exists");
        QSurfaceFormat format;
        format.setProfile(QSurfaceFormat::CoreProfile);
        format.setVersion(gl::Global::kVersion.first, gl::Global::kVersion.second);
        QSurfaceFormat::setDefaultFormat(format);
        mSurface.setFormat(format);
        mSurface.create();
        mContext.setFormat(format);
        QVERIFY2(mSurface.isValid(), "the offscreen surface is valid");
        QVERIFY2(mContext.create(), "a GL context is created");
        QVERIFY2(mContext.makeCurrent(&mSurface), "the GL context is current");
        auto* funcs = QOpenGLVersionFunctionsFactory::get<gl::Global::Functions>(&mContext);
        QVERIFY2(funcs && funcs->initializeOpenGLFunctions(), "the GL functions initialize");
        gl::Global::setContext(mContext, mSurface);
        gl::Global::setFunctions(*funcs);
        mDevice = makeDeviceInfo();
        gl::DeviceInfo::setInstance(&mDevice);
        mDefaultVao.reset(new gl::VertexArrayObject());
        mDefaultVao->bind();
    }

    void cleanupTestCase() {
        mDefaultVao.reset();
        mContext.doneCurrent();
    }

    void savedFileCarriesReadablePngThumbnail() {
        const QString path = mDir.filePath(QStringLiteral("with-thumbnail.anie"));
        QVERIFY2(saveRichFixture(path), "the fixture project saves");
        NullAnimator animator;
        const QImage source = patternedImage();

        QFile file(path);
        QVERIFY2(file.open(QIODevice::ReadOnly), "the saved project opens");
        const QByteArray bytes = file.readAll();
        QCOMPARE(readLe32(bytes, 12), std::uint32_t(AE_PROJECT_FORMAT_MINOR_VERSION)); // format minor

        const int audioAt = bytes.indexOf(QByteArrayLiteral("AUDI"));
        const int thumbAt = bytes.indexOf(QByteArrayLiteral("THMB"));
        const int resourceAt = bytes.indexOf(QByteArrayLiteral("Resource"));
        check(audioAt >= 0, "the file carries its AUDI block");
        check(thumbAt > audioAt, "THMB follows AUDI");
        check(resourceAt > thumbAt, "THMB precedes the Resource tree");

        const std::uint32_t thumbLength = readLe32(bytes, thumbAt + 4);
        QCOMPARE(readLe32(bytes, thumbAt + 8), std::uint32_t(1)); // PNG
        QCOMPARE(readLe32(bytes, thumbAt + 12), std::uint32_t(32));
        QCOMPARE(readLe32(bytes, thumbAt + 16), std::uint32_t(16));
        QVERIFY(thumbLength > 12);
        const QByteArray png = bytes.mid(thumbAt + 20, int(thumbLength) - 12);
        QVERIFY(png.startsWith(QByteArrayLiteral("\x89PNG\r\n\x1a\n")));
        QImage decoded = QImage::fromData(png, "PNG");
        QCOMPARE(decoded.size(), source.size());
        decoded = decoded.convertToFormat(QImage::Format_ARGB32);
        for (int y = 0; y < source.height(); ++y)
            for (int x = 0; x < source.width(); ++x)
                QCOMPARE(decoded.pixel(x, y), source.pixel(x, y));

        anie::EmbeddedThumbnail embedded;
        QVERIFY2(anie::ExtractEmbeddedThumbnail(
                     reinterpret_cast<const std::uint8_t*>(bytes.constData()),
                     std::size_t(bytes.size()), embedded),
                 "the provider's portable parser reads the block");
        QCOMPARE(embedded.width, std::uint32_t(32));
        QCOMPARE(embedded.height, std::uint32_t(16));
        QCOMPARE(QByteArray(reinterpret_cast<const char*>(embedded.png.data()),
                            int(embedded.png.size())),
                 png);

        // The loader must step over the block and still read the document.
        core::Project loaded(path, animator, nullptr);
        NullReporter reporter;
        gl::DeviceInfo device = makeDeviceInfo();
        ctrl::ProjectLoader loader;
        QVERIFY2(loader.load(path, loaded, device, reporter),
                 qPrintable(loader.log().join(QStringLiteral(" / "))));
        QCOMPARE(loaded.attribute().imageSize(), QSize(64, 32));
        QCOMPARE(loaded.attribute().frameRange().min(), 5);
        QCOMPARE(loaded.attribute().frameRange().max(), 50);
        QCOMPARE(loaded.attribute().fps(), 12);
    }

    void savedFileWithoutThumbnailIsStillValid() {
        const QString path = mDir.filePath(QStringLiteral("no-thumbnail.anie"));
        NullAnimator animator;
        core::Project project(QString(), animator, nullptr);
        project.attribute().setImageSize(QSize(80, 40));
        ctrl::ProjectSaver saver;
        QVERIFY2(saver.save(path, project), qPrintable(saver.log()));

        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray bytes = file.readAll();
        const int thumbAt = bytes.indexOf(QByteArrayLiteral("THMB"));
        QVERIFY(thumbAt >= 0);
        QCOMPARE(readLe32(bytes, thumbAt + 4), std::uint32_t(12));
        QCOMPARE(readLe32(bytes, thumbAt + 8), std::uint32_t(0));
        anie::EmbeddedThumbnail embedded;
        check(!anie::ExtractEmbeddedThumbnail(
                  reinterpret_cast<const std::uint8_t*>(bytes.constData()),
                  std::size_t(bytes.size()), embedded),
              "format 0 is not a usable embedded thumbnail");

        core::Project loaded(path, animator, nullptr);
        NullReporter reporter;
        gl::DeviceInfo device = makeDeviceInfo();
        ctrl::ProjectLoader loader;
        QVERIFY2(loader.load(path, loaded, device, reporter),
                 qPrintable(loader.log().join(QStringLiteral(" / "))));
        QCOMPARE(loaded.attribute().imageSize(), QSize(80, 40));
    }

    void oldProjectWithoutThumbnailBlockLoads() {
        const QString path = mDir.filePath(QStringLiteral("old-source.anie"));
        QVERIFY2(saveRichFixture(path), "the fixture project saves");
        const QString oldPath = mDir.filePath(QStringLiteral("old.anie"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QByteArray bytes = file.readAll();
        const int thumbAt = bytes.indexOf(QByteArrayLiteral("THMB"));
        QVERIFY(thumbAt >= 0);
        const std::uint32_t thumbLength = readLe32(bytes, thumbAt + 4);
        bytes.remove(thumbAt, 8 + int(thumbLength));
        writeLe32(bytes, 12, std::uint32_t(29));
        QFile out(oldPath);
        QVERIFY(out.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QCOMPARE(out.write(bytes), bytes.size());
        out.close();

        anie::EmbeddedThumbnail embedded;
        check(!anie::ExtractEmbeddedThumbnail(
                  reinterpret_cast<const std::uint8_t*>(bytes.constData()),
                  std::size_t(bytes.size()), embedded),
              "an old file has no embedded thumbnail");

        NullAnimator animator;
        core::Project loaded(oldPath, animator, nullptr);
        NullReporter reporter;
        gl::DeviceInfo device = makeDeviceInfo();
        ctrl::ProjectLoader loader;
        QVERIFY2(loader.load(oldPath, loaded, device, reporter),
                 qPrintable(loader.log().join(QStringLiteral(" / "))));
        QCOMPARE(loaded.attribute().imageSize(), QSize(64, 32));
        QCOMPARE(loaded.attribute().frameRange().min(), 5);
        QCOMPARE(loaded.attribute().fps(), 12);
    }

    void corruptThumbnailPayloadIsIgnored() {
        const QString path = mDir.filePath(QStringLiteral("bad-payload-source.anie"));
        QVERIFY2(saveRichFixture(path), "the fixture project saves");
        const QString badPath = mDir.filePath(QStringLiteral("bad-payload.anie"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QByteArray bytes = file.readAll();
        const int thumbAt = bytes.indexOf(QByteArrayLiteral("THMB"));
        QVERIFY(thumbAt >= 0);
        const int pngAt = thumbAt + 20;
        QVERIFY(bytes.size() > pngAt + 4);
        for (int i = 0; i < 4; ++i) bytes[pngAt + i] = char(0x41);
        QFile out(badPath);
        QVERIFY(out.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QCOMPARE(out.write(bytes), bytes.size());
        out.close();

        NullAnimator animator;
        core::Project loaded(badPath, animator, nullptr);
        NullReporter reporter;
        gl::DeviceInfo device = makeDeviceInfo();
        ctrl::ProjectLoader loader;
        QVERIFY2(loader.load(badPath, loaded, device, reporter),
                 "a damaged thumbnail payload does not fail the document");
        QCOMPARE(loaded.attribute().imageSize(), QSize(64, 32));
    }

    void corruptThumbnailLengthFailsCleanly() {
        const QString path = mDir.filePath(QStringLiteral("bad-length-source.anie"));
        QVERIFY2(saveRichFixture(path), "the fixture project saves");
        const QString badPath = mDir.filePath(QStringLiteral("bad-length.anie"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QByteArray bytes = file.readAll();
        const int thumbAt = bytes.indexOf(QByteArrayLiteral("THMB"));
        QVERIFY(thumbAt >= 0);
        writeLe32(bytes, thumbAt + 4, std::uint32_t(0x7fffffffu));
        QFile out(badPath);
        QVERIFY(out.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QCOMPARE(out.write(bytes), bytes.size());
        out.close();

        NullAnimator animator;
        core::Project loaded(badPath, animator, nullptr);
        NullReporter reporter;
        gl::DeviceInfo device = makeDeviceInfo();
        ctrl::ProjectLoader loader;
        check(!loader.load(badPath, loaded, device, reporter),
              "a thumbnail framing length past the block limit fails the load");
    }

    void thumbnailPayloadValidation() {
        const QImage source = patternedImage();
        const QByteArray png = encodePng(source);
        QVERIFY(!png.isEmpty());
        QByteArray payload(12, '\0');
        writeLe32(payload, 0, std::uint32_t(1));
        writeLe32(payload, 4, 32);
        writeLe32(payload, 8, 16);
        payload += png;

        anie::EmbeddedThumbnail parsed;
        QVERIFY2(anie::ParseThumbnailPayload(
                     reinterpret_cast<const std::uint8_t*>(payload.constData()),
                     std::size_t(payload.size()), parsed),
                 "a valid PNG payload parses");
        QCOMPARE(parsed.width, std::uint32_t(32));
        QCOMPARE(parsed.height, std::uint32_t(16));
        QCOMPARE(int(parsed.png.size()), png.size());

        QByteArray badFormat = payload;
        writeLe32(badFormat, 0, std::uint32_t(2));
        check(!anie::ParseThumbnailPayload(
                  reinterpret_cast<const std::uint8_t*>(badFormat.constData()),
                  std::size_t(badFormat.size()), parsed),
              "an unknown format is refused");

        QByteArray badMagic = payload;
        badMagic[12] = 'X';
        check(!anie::ParseThumbnailPayload(
                  reinterpret_cast<const std::uint8_t*>(badMagic.constData()),
                  std::size_t(badMagic.size()), parsed),
              "a non-PNG payload is refused");

        check(!anie::ParseThumbnailPayload(
                  reinterpret_cast<const std::uint8_t*>(payload.constData()),
                  std::size_t(payload.size() - 1), parsed),
              "a truncated payload is refused");
    }

    void systemSaveEmbedsRenderedThumbnail() {
        const QString path = mDir.filePath(QStringLiteral("system-save.anie"));
        QVERIFY2(saveRichFixture(path), "the source project saves");
        NullAnimator animator;
        ctrl::System system(mDir.filePath(QStringLiteral("cache")));
        system.setAnimator(animator);
        NullReporter reporter;
        auto opened = system.openProject(path, nullptr, reporter, false);
        QVERIFY2(opened, "the project opens through ctrl::System");
        const auto saved = system.saveProject(*opened.project, false);
        QVERIFY2(saved, qPrintable(saved.message));
        system.closeProject(*opened.project);

        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray bytes = file.readAll();
        const int thumbAt = bytes.indexOf(QByteArrayLiteral("THMB"));
        QVERIFY(thumbAt >= 0);
        QCOMPARE(readLe32(bytes, thumbAt + 8), std::uint32_t(1)); // rendered PNG
        QCOMPARE(readLe32(bytes, thumbAt + 12), std::uint32_t(64));
        QCOMPARE(readLe32(bytes, thumbAt + 16), std::uint32_t(32));
        anie::EmbeddedThumbnail embedded;
        QVERIFY(anie::ExtractEmbeddedThumbnail(
            reinterpret_cast<const std::uint8_t*>(bytes.constData()),
            std::size_t(bytes.size()), embedded));
        const QImage decoded = QImage::fromData(
            QByteArray(reinterpret_cast<const char*>(embedded.png.data()),
                       int(embedded.png.size())), "PNG");
        QCOMPARE(decoded.size(), QSize(64, 32));
    }

    void rendererProducesFirstFrameThumbnail() {
        filter_frame::Scene scene(QSize(320, 180), QSize(320, 180), 1);
        scene.layer(0)->setDefaultPosture(QVector2D(160, 90));
        scene.project().attribute().setFrameRange(util::Range(5, 9));
        scene.project().attribute().setFps(24);
        auto* opacity = scene.layer(0)->timeLine()->channelTrack(core::TimeKeyType_Opacity, 0);
        QVERIFY2(opacity != nullptr, "the opacity channel track exists");
        opacity->insertKey(0, 0.0f);
        opacity->insertKey(5, 1.0f);
        QCOMPARE(scene.project().animator().currentFrame().get(), 0);

        const QImage thumb = ctrl::renderProjectThumbnail(scene.project(), 256);
        QVERIFY2(!thumb.isNull(), "the first frame renders a thumbnail");
        QCOMPARE(thumb.size(), QSize(256, 144));
        const QColor center = thumb.pixelColor(thumb.width() / 2, thumb.height() / 2);
        QVERIFY2(center.alpha() >= 250,
                 "the thumbnail is frame 5 of the range (opaque), not frame 0 (transparent)");
        QVERIFY2(center.red() >= 250 && center.green() >= 250 && center.blue() >= 250,
                 "the solid white layer is white in the thumbnail");
        QCOMPARE(scene.project().animator().currentFrame().get(), 0);
    }

    void smallCanvasKeepsNativeSizeAndAlpha() {
        filter_frame::Scene scene(QSize(64, 32), QSize(32, 32), 1);
        scene.layer(0)->setDefaultPosture(QVector2D(32, 16));
        const QImage thumb = ctrl::renderProjectThumbnail(scene.project(), 256);
        QVERIFY2(!thumb.isNull(), "a small canvas renders a thumbnail");
        QCOMPARE(thumb.size(), QSize(64, 32));
        QCOMPARE(thumb.pixelColor(0, 0).alpha(), 0);
        QVERIFY2(thumb.pixelColor(thumb.width() / 2, thumb.height() / 2).alpha() >= 250,
                 "the centered opaque layer is present");
    }
};

QTEST_MAIN(TestProjectThumbnail)

#include "project_thumbnail.moc"
