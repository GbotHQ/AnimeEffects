// The canvas pick (core::ScenePicker): "which layer is under this device pixel?"
//
// The pick is a RENDER, not a hit test: each candidate unit is drawn alone into a
// crop framebuffer centred on the click and the pixel's alpha decides. This gate
// therefore pins the properties that only the real renderer can have:
//
//   [1] topmost wins - two opaque layers over the same pixel resolve to the one the
//       scene draws last;
//   [2] the alpha chain - a transparent hole in the upper layer exposes the lower
//       one, and a HIDDEN layer is invisible to the pick even where its geometry is;
//   [3] the node's transform - a layer scaled to half size is picked at its scaled
//       extent and NOT inside the rest rect it no longer covers;
//   [4] the matte - a MaskKey with its left half hidden is picked on its visible
//       half and not through the hidden one;
//   [5] the clip group, PER MEMBER - the base's pixels select the base, the clipped
//       layer's own pixels select that layer, and the clipped-away part of the
//       clipped layer selects nothing (the scene's own renderClipper field decides);
//   [6] the composite folder - a blurred folder is picked as the folder, including
//       in the blur halo OUTSIDE its child's geometry, where an unblurred folder
//       would have no pixels;
//   [7] a rotated CAMERA - the click-to-world mapping is the crop camera's, so the
//       same world point is picked through a rotation (CameraInfo::croppedAt is
//       gated separately by tests/camera_pick);
//   [8] the empty canvas - no unit covers the point, so the answer is null;
//   [9] a MESH's own geometry - a layer whose mesh is one triangle is picked inside
//       that triangle and NOT inside the rest rect it no longer draws. This is the
//       case a CPU rectangle/alpha hit test gets wrong, and the reason the pick
//       renders with the renderer's mesh instead.
//
// Runs with an offscreen GL context, the same bootstrap render_probe uses.
#include <QApplication>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLVersionFunctionsFactory>
#include <QScopedPointer>
#include <QSurfaceFormat>
#include <QVector2D>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>

#include "XCAssert.h"
#include "core/FolderNode.h"
#include "core/ImageKey.h"
#include "core/LayerNode.h"
#include "core/MaskKey.h"
#include "core/MeshKey.h"
#include "core/Project.h"
#include "core/RenderInfo.h"
#include "core/ScenePicker.h"
#include "core/TimeKeyBlender.h"
#include "core/TimeKeyType.h"
#include "core/TimeLine.h"
#include "ctrl/ProjectSaver.h"
#include "gl/DeviceInfo.h"
#include "gl/Global.h"
#include "gl/VertexArrayObject.h"
#include "gui/AudioPlaybackWidget.h"
#include "img/ResourceNode.h"
#include <QDir>
#include <QFileInfo>
#include <QVector>

// core/Project.cpp references this GUI entry point; this gate loads no .aemus.
bool AudioPlaybackWidget::deserialize(const QJsonObject&, std::vector<audioConfig>*) { return false; }

namespace {

int checks = 0;
int failures = 0;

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

// The GL context, offscreen: the picker is a core class that expects a current GL
// context and the same gl::Global functions the viewport installs.
class ProbeGL {
public:
    bool init(QApplication& aApp) {
        QSurfaceFormat format;
        format.setVersion(gl::Global::kVersion.first, gl::Global::kVersion.second);
        format.setProfile(QSurfaceFormat::CoreProfile);
        mSurface.setFormat(format);
        mSurface.create();
        if (!mSurface.isValid()) {
            std::fprintf(stderr, "FATAL: offscreen surface could not be created\n");
            return false;
        }
        mContext.setFormat(format);
        if (!mContext.create()) {
            std::fprintf(stderr, "FATAL: OpenGL context could not be created offscreen\n");
            return false;
        }
        if (!mContext.makeCurrent(&mSurface)) {
            std::fprintf(stderr, "FATAL: offscreen context could not be made current\n");
            return false;
        }
        auto* functions = QOpenGLVersionFunctionsFactory::get<gl::Global::Functions>(&mContext);
        if (!functions || !functions->initializeOpenGLFunctions()) {
            std::fprintf(stderr, "FATAL: failed to get the core profile functions\n");
            return false;
        }
        gl::Global::setContext(mContext, mSurface);
        gl::Global::setFunctions(*functions);
        mDeviceInfo.load();
        gl::DeviceInfo::setInstance(&mDeviceInfo);
        mDefaultVao.reset(new gl::VertexArrayObject());
        mDefaultVao->bind();
        aApp.processEvents();
        return true;
    }

private:
    QOffscreenSurface mSurface;
    QOpenGLContext mContext;
    gl::DeviceInfo mDeviceInfo;
    QScopedPointer<gl::VertexArrayObject> mDefaultVao;
};

//-------------------------------------------------------------------------------------------------
// The scene. Everything is placed with the channel tracks' BASE values (an unkeyed
// position is a base value in this document, not a key at frame 0), so the fixture
// exercises the same blend path a loaded project takes.
//
// Draw order is the tree's: the FIRST child is drawn LAST (the top row is the top
// layer), so the fixture pushes its layers top-first.
class Fixture {
public:
    Fixture(): mAnimator(), mProject(QString(), mAnimator, nullptr) {
        mProject.attribute().setImageSize(QSize(256, 256));
        auto* top = new core::FolderNode(QStringLiteral("doc"));
        mProject.objectTree().grabTopNode(top);
        mRoot = top;

        // A LayerNode's material programs are normally reserved by setDefaultImage/awake;
        // this fixture builds its ImageKeys directly, so warm the same set here.
        auto& shaders = mProject.objectTree().shaderHolder();
        shaders.reserveShaders(img::BlendMode_Normal, false);
        shaders.reserveShaders(img::BlendMode_Normal, true);
        shaders.reserveClipperShaders();
        shaders.reserveGridShader();

        // [6] a composite folder: a 64x64 child at (160,64) with a 12px blur
        mFilterFolder = new core::FolderNode(QStringLiteral("filterFolder"));
        top->children().pushBack(mFilterFolder);
        addLayer(*mFilterFolder, QStringLiteral("filterChild"), solid(QSize(64, 64)), QVector2D(160, 64));
        mFilterFolder->timeLine()->channelTrack(core::TimeKeyType_Blur, 0)->insertKey(0, 12.0f);
        mFilterFolder->timeLine()->channelTrack(core::TimeKeyType_Blur, 1)->insertKey(0, 12.0f);

        // [4] a 64x64 layer at (128,128) whose matte hides its LEFT half in CONTENT
        // space (content x < 32, i.e. world x < 160): a matte is authored in the
        // layer's own content rectangle, not in canvas coordinates.
        mLayerMasked = addLayer(*top, QStringLiteral("masked"), solid(QSize(64, 64)), QVector2D(128, 128));
        {
            core::MaskKey::Data data;
            data.alloc(QSize(64, 64), QRectF(0, 0, 64, 64), core::MaskKey::kNeutral);
            QImage field = data.field();
            for (int y = 0; y < field.height(); ++y) {
                uchar* row = field.scanLine(y);
                for (int x = 0; x < 32; ++x)
                    row[x] = 0;
            }
            data.write(field, data.contentRect());
            auto* mask = new core::MaskKey();
            mask->data().assign(data);
            mLayerMasked->timeLine()->adoptKey(
                core::TimeKeyType_Mask, core::TimeKey::kBaseValueIndex, mask
            );
        }

        // [3] a 64x64 layer at (0,128), scaled to half: covers (0..32,128..160)
        mLayerMoved = addLayer(*top, QStringLiteral("moved"), solid(QSize(64, 64)), QVector2D(0, 128));
        mLayerMoved->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 0.5f);
        mLayerMoved->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 0.5f);

        // [5] the clip group: the clipped layer FIRST (top row), the base below it.
        // clipDetail covers (32..96,224..288), clipped to the base's (0..64,192..256).
        mLayerClipDetail = addLayer(*top, QStringLiteral("clipDetail"), solid(QSize(64, 64)), QVector2D(32, 224));
        mLayerClipDetail->setClipped(true);
        mLayerClipBase = addLayer(*top, QStringLiteral("clipBase"), solid(QSize(64, 64)), QVector2D(0, 192));

        // [9] a MESH layer at (192,128): its geometry is ONE triangle, the half below
        // the diagonal, so the rest rect's other half is empty. A CPU hit test against
        // the layer's rectangle would answer both points the same way; the pick follows
        // the renderer's mesh.
        mLayerMesh = addLayer(*top, QStringLiteral("mesh"), solid(QSize(64, 64)), QVector2D(192, 128));
        {
            auto* mesh = new core::MeshKey();
            mLayerMesh->timeLine()->adoptKey(core::TimeKeyType_Mesh, 0, mesh);
            QVector<QVector2D> triangle;
            triangle << QVector2D(0, 0) << QVector2D(64, 0) << QVector2D(64, 64);
            QVector<core::MeshVtx*> refs(3, nullptr);
            core::MeshFace* face = nullptr;
            mProject.commandStack().push(mesh->createTrianglePusher(triangle, refs, &face));
            mesh->updateVtxIndices();
            mesh->updateGLAttribute();
        }

        // [1]/[2] the overlap: bottom 128x128 at (0,0), top 64x64 at (64,0) with a
        // 16x16 transparent hole at its local (24,24) - world (88..104,24..40).
        mLayerTop = addLayer(*top, QStringLiteral("top"), holeImage(QSize(64, 64), QRect(24, 24, 16, 16)), QVector2D(64, 0));
        mLayerBottom = addLayer(*top, QStringLiteral("bottom"), solid(QSize(128, 128)), QVector2D(0, 0));

        // [2] a hidden layer covering (192..256,192..256)
        mLayerHidden = addLayer(*top, QStringLiteral("hidden"), solid(QSize(64, 64)), QVector2D(192, 192));
        mLayerHidden->setVisibility(false);

        // Build the time caches once, as a frame/pre-render would.
        core::TimeKeyBlender blender(mProject.objectTree());
        blender.updateCurrents(top, mProject.currentTimeInfo());
    }

    core::Project& project() { return mProject; }
    core::ObjectNode* topLayer() { return mLayerTop; }
    core::ObjectNode* bottomLayer() { return mLayerBottom; }
    core::ObjectNode* movedLayer() { return mLayerMoved; }
    core::ObjectNode* maskedLayer() { return mLayerMasked; }
    core::ObjectNode* clipBase() { return mLayerClipBase; }
    core::ObjectNode* clipDetail() { return mLayerClipDetail; }
    core::ObjectNode* meshLayer() { return mLayerMesh; }
    core::ObjectNode* filterFolder() { return mFilterFolder; }

private:
    img::ResourceNode* solid(const QSize& aSize) { return makeImage(aSize, QRect()); }
    img::ResourceNode* holeImage(const QSize& aSize, const QRect& aHole) { return makeImage(aSize, aHole); }

    img::ResourceNode* makeImage(const QSize& aSize, const QRect& aHole) {
        const int bytes = aSize.width() * aSize.height() * 4;
        auto* pixels = new uint8[size_t(bytes)];
        for (int y = 0; y < aSize.height(); ++y) {
            for (int x = 0; x < aSize.width(); ++x) {
                uint8* p = pixels + (y * aSize.width() + x) * 4;
                p[0] = 255;
                p[1] = 255;
                p[2] = 255;
                p[3] = aHole.contains(x, y) ? 0 : 255;
            }
        }
        mResources.emplace_back(
            new img::ResourceNode(QStringLiteral("art%1").arg(mResources.size()))
        );
        img::ResourceNode* resource = mResources.back().get();
        resource->updateHandle(XCMemBlock(pixels, bytes), QRect(QPoint(0, 0), aSize));
        return resource;
    }

    core::LayerNode* addLayer(
        core::FolderNode& aParent, const QString& aName, img::ResourceNode* aResource,
        const QVector2D& aPos
    ) {
        auto* node = new core::LayerNode(aName, mProject.objectTree().shaderHolder());
        aParent.children().pushBack(node);
        auto* image = new core::ImageKey();
        image->setImage(aResource->handle());
        image->resetGridMesh(16);
        node->timeLine()->adoptKey(core::TimeKeyType_Image, 0, image);
        node->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 0, aPos.x());
        node->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 1, aPos.y());
        return node;
    }

    NullAnimator mAnimator;
    core::Project mProject;
    core::FolderNode* mRoot = nullptr;
    core::FolderNode* mFilterFolder = nullptr;
    core::LayerNode* mLayerMasked = nullptr;
    core::LayerNode* mLayerMoved = nullptr;
    core::LayerNode* mLayerClipDetail = nullptr;
    core::LayerNode* mLayerClipBase = nullptr;
    core::LayerNode* mLayerTop = nullptr;
    core::LayerNode* mLayerBottom = nullptr;
    core::LayerNode* mLayerHidden = nullptr;
    core::LayerNode* mLayerMesh = nullptr;
    std::vector<std::unique_ptr<img::ResourceNode>> mResources;
};

void expectPick(
    core::ScenePicker& aPicker, Fixture& aFixture, core::RenderInfo& aInfo, int aX, int aY,
    core::ObjectNode* aExpected, const char* aWhat
) {
    core::ObjectNode* hit = aPicker.pick(aFixture.project(), aInfo, QPoint(aX, aY));
    ++checks;
    if (hit == aExpected) {
        std::printf("PASS  %s\n", aWhat);
        return;
    }
    ++failures;
    const QString got = hit ? hit->name() : QStringLiteral("(none)");
    const QString want = aExpected ? aExpected->name() : QStringLiteral("(none)");
    std::printf("FAIL  %s: got %s, expected %s\n", aWhat, qPrintable(got), qPrintable(want));
}

} // namespace

// The live probe's fixture (scripts/gui/probe_visual_select.sh): a 128x64 canvas with
// two 64x64 layers side by side, so a click on either half has exactly one right
// answer and the halves are far apart at any fit. Written with the production saver,
// so the file is the document a user could have saved.
bool savePickFixture(const QString& aPath) {
    NullAnimator animator;
    core::Project project(QString(), animator, nullptr);
    project.attribute().setImageSize(QSize(128, 64));
    project.attribute().setFrameRange(util::Range(0, 0));
    project.attribute().setFps(24);

    auto* root = new core::FolderNode(QStringLiteral("root"));
    project.objectTree().grabTopNode(root);

    auto* resource = new img::ResourceNode(QStringLiteral("visual-select-art"));
    const int bytes = 64 * 64 * 4;
    auto* pixels = new uint8[size_t(bytes)];
    for (int i = 0; i < bytes; i += 4) {
        pixels[i + 0] = 255;
        pixels[i + 1] = 255;
        pixels[i + 2] = 255;
        pixels[i + 3] = 255;
    }
    resource->updateHandle(XCMemBlock(pixels, bytes), QRect(0, 0, 64, 64));
    project.resourceHolder().pushImageTree(*resource, QStringLiteral("visual_select.png"));

    // top row first, as the tree draws it; the two halves do not overlap
    const struct {
        const char* name;
        float x;
    } layers[] = {{"right", 64.0f}, {"left", 0.0f}};
    auto& shaders = project.objectTree().shaderHolder();
    shaders.reserveShaders(img::BlendMode_Normal, false);
    shaders.reserveShaders(img::BlendMode_Normal, true);
    for (const auto& layer : layers) {
        auto* node = new core::LayerNode(QString::fromLatin1(layer.name), shaders);
        root->children().pushBack(node);
        auto* image = new core::ImageKey();
        image->setImage(resource->handle());
        image->resetGridMesh(16);
        node->timeLine()->adoptKey(core::TimeKeyType_Image, 0, image);
        node->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 0, layer.x);
        node->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 1, 0.0f);
    }

    // The fixture is the live probe's oracle, so check it before writing it: each
    // half must resolve to its own layer at the pick's own coordinates.
    {
        core::TimeKeyBlender blender(project.objectTree());
        blender.updateCurrents(root, project.currentTimeInfo());
        core::RenderInfo info;
        info.time = project.currentTimeInfo();
        info.camera.reset(QSize(128, 64), 1.0, QSize(128, 64), QPoint(0, 0));
        core::ScenePicker picker;
        const core::ObjectNode* leftHit = picker.pick(project, info, QPoint(32, 32));
        const core::ObjectNode* rightHit = picker.pick(project, info, QPoint(96, 32));
        std::printf(
            "fixture probe: (32,32) -> %s, (96,32) -> %s\n",
            leftHit ? qPrintable(leftHit->name()) : "(none)",
            rightHit ? qPrintable(rightHit->name()) : "(none)"
        );
        if (!leftHit || leftHit->name() != QStringLiteral("left") || !rightHit
            || rightHit->name() != QStringLiteral("right")) {
            std::fprintf(stderr, "FIXTURE SELF-CHECK FAILED\n");
            return false;
        }
    }

    QDir().mkpath(QFileInfo(aPath).absolutePath());
    ctrl::ProjectSaver saver;
    if (!saver.save(aPath, project)) {
        std::fprintf(stderr, "FIXTURE SAVE FAILED: %s\n", qPrintable(saver.log()));
        return false;
    }
    std::printf("saved %s\n", qPrintable(aPath));
    return true;
}

// file scope: libcore links these by name (see the other core-building gates)
XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    ProbeGL probe;
    if (!probe.init(app))
        return 2;

    if (argc >= 3 && QString::fromLocal8Bit(argv[1]) == QStringLiteral("--save-pick-fixture")) {
        return savePickFixture(QString::fromLocal8Bit(argv[2])) ? 0 : 1;
    }

    Fixture fixture;
    core::RenderInfo info;
    info.camera.reset(QSize(256, 256), 1.0, QSize(256, 256), QPoint(0, 0));
    info.time = fixture.project().currentTimeInfo();

    core::ScenePicker picker;

    // [1] the topmost layer wins where two opaque layers overlap
    expectPick(picker, fixture, info, 80, 32, fixture.topLayer(), "[1] the top layer wins the overlap");

    // [2] the alpha chain: the hole exposes the lower layer, and the hidden layer is
    // not there at all
    expectPick(picker, fixture, info, 96, 32, fixture.bottomLayer(), "[2] a transparent hole exposes the lower layer");
    expectPick(picker, fixture, info, 32, 32, fixture.bottomLayer(), "[2] the lower layer is picked outside the hole");
    expectPick(picker, fixture, info, 200, 200, nullptr, "[2] a hidden layer is invisible to the pick");
    expectPick(picker, fixture, info, 176, 96, fixture.filterFolder(), "[6] the composite folder is picked inside its child");
    expectPick(picker, fixture, info, 156, 96, fixture.filterFolder(), "[6] the blur halo belongs to the folder");
    expectPick(picker, fixture, info, 240, 32, nullptr, "[1] empty canvas answers null");

    // [3] the node's own transform
    expectPick(picker, fixture, info, 16, 144, fixture.movedLayer(), "[3] a scaled layer is picked at its scaled extent");
    expectPick(picker, fixture, info, 48, 144, nullptr, "[3] the rest rect it no longer covers is empty");

    // [9] a mesh's own geometry (one triangle of the rest rect)
    expectPick(picker, fixture, info, 240, 144, fixture.meshLayer(), "[9] the mesh is picked where it draws");
    expectPick(picker, fixture, info, 200, 150, nullptr, "[9] the rest rect the mesh no longer covers is empty");

    // [4] the matte
    expectPick(picker, fixture, info, 176, 160, fixture.maskedLayer(), "[4] the visible half of a masked layer");
    expectPick(picker, fixture, info, 140, 160, nullptr, "[4] the hidden half of a masked layer is not pickable");

    // [5] the clip group, resolved per member
    expectPick(picker, fixture, info, 16, 208, fixture.clipBase(), "[5] the clip base's own pixels select the base");
    expectPick(picker, fixture, info, 48, 240, fixture.clipDetail(), "[5] the clipped layer's pixels select that layer");
    expectPick(picker, fixture, info, 80, 240, nullptr, "[5] the clipped-away part of the clipped layer is empty");

    // [7] a rotated camera: world (96,32) is inside the hole, so the answer is the
    // lower layer at whatever screen point the camera maps it to
    {
        core::CameraInfo rotated = info.camera;
        rotated.setRotate(0.3f);
        info.camera = rotated;
        const QVector2D screen = rotated.toScreenPos(QVector2D(96.0f, 32.0f));
        std::printf(
            "MEASURED  rotated camera maps world (96,32) to screen (%s,%s)\n",
            qPrintable(QString::number(screen.x(), 'f', 1)),
            qPrintable(QString::number(screen.y(), 'f', 1))
        );
        expectPick(
            picker, fixture, info, qRound(screen.x()), qRound(screen.y()),
            fixture.bottomLayer(), "[7] the pick follows a rotated camera"
        );
        info.camera = core::CameraInfo();
        info.camera.reset(QSize(256, 256), 1.0, QSize(256, 256), QPoint(0, 0));
    }

    // [8] the same world point is empty from a camera that maps it off the artwork
    expectPick(picker, fixture, info, 250, 250, nullptr, "[8] the empty canvas is null");

    std::printf("=== result === %d checks, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
