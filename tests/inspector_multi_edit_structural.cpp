// The Inspector's GL-backed structural multi-edit paths: real ImageKeys and
// GridMesh buffers require a live OpenGL context, which the CPU-only
// inspector_multi_edit_values gate cannot create. This covers Image structural
// key creation/removal, asset replacement through ImageKeyUpdater, mesh-spacing
// changes through GridMeshUpdater (including FFD transition remapping), and
// Pose/FFD structural key dots across two targets in one undo step each.
//
// harness: Qt Test (QTEST_MAIN with QOpenGLWidget: ImageKey/GridMesh construct
// buffers on the current core-profile GL context; display class supplies the
// real display/Xwayland wrapper, no window-manager dependence).
#include <QApplication>
#include <QOpenGLVersionFunctionsFactory>
#include <QOpenGLWidget>
#include <QSurfaceFormat>
#include <QTest>
#include <algorithm>
#include <memory>

#include "XCAssert.h"
#include "XCReport.h"
#include "cmnd/Stack.h"
#include "core/Animator.h"
#include "core/Bone2.h"
#include "core/BoneKey.h"
#include "core/FFDKey.h"
#include "core/FolderNode.h"
#include "core/ImageKey.h"
#include "core/PoseKey.h"
#include "core/Project.h"
#include "core/TimeKeyBlender.h"
#include "core/TimeKeyExpans.h"
#include "core/TimeLine.h"
#include "ctrl/prop/PropertyDefinition.h"
#include "ctrl/prop/StructuralActions.h"
#include "gl/Global.h"
#include "gui/AudioPlaybackWidget.h"
#include "gui/ViaPoint.h"
#include "gui/qml/InspectorRowModel.h"
#include "gui/qml/InspectorViewModel.h"
#include "img/ResourceHandle.h"
#include "img/ResourceNode.h"
#include "util/Range.h"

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
XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

namespace gui {
img::ResourceNode* ViaPoint::requireOneResource() { return nullptr; }
}

namespace {

class TestAnimator: public core::Animator {
public:
    core::Frame currentFrame() const override { return mFrame; }
    void stop() override {}
    void suspend() override {}
    void resume() override {}
    bool isSuspended() const override { return false; }
    void setFrame(int aFrame) { mFrame = core::Frame(aFrame); }
private:
    core::Frame mFrame;
};

void fillResource(img::ResourceNode& aResource, const QSize& aSize) {
    const size_t bytes = size_t(aSize.width()) * size_t(aSize.height()) * 4;
    uint8* pixels = new uint8[bytes];
    std::fill(pixels, pixels + bytes, uint8(255));
    aResource.updateHandle(XCMemBlock(pixels, bytes), QRect(QPoint(0, 0), aSize));
}

class ImagedFolder: public core::FolderNode {
public:
    explicit ImagedFolder(const QString& aName): core::FolderNode(aName) {}
    bool hasAnyImage() const override { return true; }
    bool hasAnyMesh() const override { return true; }
};

struct Fixture {
    TestAnimator animator;
    core::Project project;
    img::ResourceNode resource64;
    img::ResourceNode resource32;
    core::FolderNode* root = nullptr;
    core::FolderNode* a = nullptr;
    core::FolderNode* b = nullptr;

    Fixture()
        : project(QString(), animator, nullptr),
          resource64(QStringLiteral("inspector-struct-64")),
          resource32(QStringLiteral("inspector-struct-32")) {
        animator.setFrame(10);
        project.attribute().setFrameRange(util::Range(0, 60));
        project.attribute().setFps(24);
        fillResource(resource64, QSize(64, 64));
        fillResource(resource32, QSize(32, 32));

        root = new core::FolderNode(QStringLiteral("root"));
        project.objectTree().grabTopNode(root);
        a = makeLayer(QStringLiteral("A"), resource64);
        b = makeLayer(QStringLiteral("B"), resource64);
    }

    core::FolderNode* makeLayer(const QString& aName, img::ResourceNode& aResource) {
        auto* layer = new ImagedFolder(aName);
        root->children().pushBack(layer);
        auto* image = new core::ImageKey();
        image->setImage(aResource.handle());
        image->resetGridMesh(16);
        image->setImageOffsetByCenter();
        layer->timeLine()->setBaseValue(core::TimeKeyType_Image, image);
        return layer;
    }

    bool addLegacyBone(core::FolderNode& aLayer) {
        auto* bone = new core::BoneKey();
        auto* rootBone = new core::Bone2();
        bone->data().topBones().push_back(rootBone);
        rootBone->updateWorldTransform();
        return aLayer.timeLine()->adoptKey(core::TimeKeyType_Bone, 0, bone);
    }

    void blend() {
        core::TimeKeyBlender blender(project.objectTree());
        blender.updateCurrents(project.objectTree().topNode(), project.currentTimeInfo());
    }
};

core::ImageKey* baseImage(core::ObjectNode& aNode) {
    return static_cast<core::ImageKey*>(aNode.timeLine()->baseValue(core::TimeKeyType_Image));
}

core::FFDKey* ffdAt(core::ObjectNode& aNode, int aFrame) {
    return static_cast<core::FFDKey*>(aNode.timeLine()->timeKey(core::TimeKeyType_FFD, aFrame));
}

core::PoseKey* poseAt(core::ObjectNode& aNode, int aFrame) {
    return static_cast<core::PoseKey*>(aNode.timeLine()->timeKey(core::TimeKeyType_Pose, aFrame));
}

} // namespace

class TestInspectorMultiEditStructural: public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QSurfaceFormat format = QSurfaceFormat::defaultFormat();
        format.setProfile(QSurfaceFormat::CoreProfile);
        format.setVersion(gl::Global::kVersion.first, gl::Global::kVersion.second);
        QSurfaceFormat::setDefaultFormat(format);
        mWidget = std::make_unique<QOpenGLWidget>();
        mWidget->resize(4, 4);
        mWidget->show();
        mWidget->makeCurrent();
        QVERIFY2(mWidget->context() != nullptr, "a GL context exists");
        auto* funcs = QOpenGLVersionFunctionsFactory::get<gl::Global::Functions>(mWidget->context());
        QVERIFY2(funcs && funcs->initializeOpenGLFunctions(),
                 "core-profile functions initialise");
        gl::Global::setContext(*mWidget);
        gl::Global::setFunctions(*funcs);
    }

    void cleanupTestCase() {
        if (mWidget) {
            mWidget->makeCurrent();
            mWidget.reset();
        }
    }

    void imageStructuralKeysAndRowToggle() {
        Fixture f;
        f.blend();
        QVERIFY(f.a->timeLine()->timeKey(core::TimeKeyType_Image, 10) == nullptr);

        QVERIFY(ctrl::prop::addImageStructuralKeys(
            f.project, {f.a, f.b}, 10, f.resource64.handle()
        ));
        auto* ka = static_cast<core::ImageKey*>(
            f.a->timeLine()->timeKey(core::TimeKeyType_Image, 10)
        );
        auto* kb = static_cast<core::ImageKey*>(
            f.b->timeLine()->timeKey(core::TimeKeyType_Image, 10)
        );
        QVERIFY(ka && kb);
        QVERIFY(ka->data().resource().get() == f.resource64.handle().get());
        QVERIFY(kb->data().resource().get() == f.resource64.handle().get());
        QVERIFY(ka->data().gridMesh().cellSize() == 16);
        QVERIFY(f.a->timeLine()->hasChannelKey(core::TimeKeyType_Image, 0, 10));
        QVERIFY(f.a->timeLine()->hasChannelKey(core::TimeKeyType_Image, 1, 10));
        QVERIFY(f.b->timeLine()->hasChannelKey(core::TimeKeyType_Image, 0, 10));
        QVERIFY(f.b->timeLine()->hasChannelKey(core::TimeKeyType_Image, 1, 10));
        QVERIFY(!ctrl::prop::addImageStructuralKeys(
            f.project, {f.a, f.b}, 10, f.resource64.handle()
        ));

        f.project.commandStack().undo();
        QVERIFY(f.a->timeLine()->timeKey(core::TimeKeyType_Image, 10) == nullptr);
        QVERIFY(f.b->timeLine()->timeKey(core::TimeKeyType_Image, 10) == nullptr);
        QVERIFY(!f.a->timeLine()->hasChannelKey(core::TimeKeyType_Image, 0, 10));
        f.project.commandStack().redo();
        QVERIFY(f.a->timeLine()->timeKey(core::TimeKeyType_Image, 10) != nullptr);
        QVERIFY(f.b->timeLine()->timeKey(core::TimeKeyType_Image, 10) != nullptr);

        gui::InspectorViewModel inspector(nullptr);
        inspector.setProject(&f.project);
        inspector.setSelection(nullptr, {f.a, f.b});
        inspector.refresh();
        QVERIFY(inspector.image()->visible());
        QVERIFY(inspector.image()->enabled());
        QVERIFY(inspector.image()->keyEnabled());
        QCOMPARE(inspector.image()->keyState(), QStringLiteral("keyed"));
        inspector.image()->toggleKey();
        QVERIFY(f.a->timeLine()->timeKey(core::TimeKeyType_Image, 10) == nullptr);
        QVERIFY(f.b->timeLine()->timeKey(core::TimeKeyType_Image, 10) == nullptr);
        f.project.commandStack().undo();
        QVERIFY(f.a->timeLine()->timeKey(core::TimeKeyType_Image, 10) != nullptr);
        QVERIFY(f.b->timeLine()->timeKey(core::TimeKeyType_Image, 10) != nullptr);
    }

    void imageAssetSwapAndFfdRemap() {
        Fixture f;
        f.blend();
        QVERIFY(ctrl::prop::addStructuralKey(
            f.project, {f.a, f.b}, 10, core::TimeKeyType_FFD
        ));
        core::FFDKey* fa = ffdAt(*f.a, 10);
        core::FFDKey* fb = ffdAt(*f.b, 10);
        QVERIFY(fa && fb);
        QVERIFY(fa->data().count() > 0 && fb->data().count() > 0);
        QVERIFY(fa->parent() == baseImage(*f.a));
        QVERIFY(fa->data().count() == baseImage(*f.a)->data().gridMesh().vertexCount());
        const int beforeCount = fa->data().count();

        gui::InspectorViewModel inspector(nullptr);
        inspector.setProject(&f.project);
        inspector.setSelection(nullptr, {f.a, f.b});
        inspector.refresh();
        QVERIFY(inspector.image()->visible());
        QVERIFY(inspector.image()->enabled());
        QVERIFY(inspector.image()->keyEnabled());
        QVERIFY(inspector.ffd()->visible());
        QVERIFY(inspector.ffd()->keyEnabled());
        QCOMPARE(inspector.ffd()->keyState(), QStringLiteral("keyed"));

        inspector.image()->setCellSize(8);
        QVERIFY(baseImage(*f.a)->data().gridMesh().cellSize() == 8);
        QVERIFY(baseImage(*f.b)->data().gridMesh().cellSize() == 8);
        const int denseCount = fa->data().count();
        QVERIFY(denseCount > beforeCount);
        QVERIFY(denseCount == baseImage(*f.a)->data().gridMesh().vertexCount());
        QVERIFY(fb->data().count() == denseCount);
        f.project.commandStack().undo();
        QVERIFY(baseImage(*f.a)->data().gridMesh().cellSize() == 16);
        QVERIFY(baseImage(*f.b)->data().gridMesh().cellSize() == 16);
        QVERIFY(fa->data().count() == beforeCount);
        f.project.commandStack().redo();
        QVERIFY(baseImage(*f.a)->data().gridMesh().cellSize() == 8);
        QVERIFY(fa->data().count() == denseCount);

        QVERIFY(ctrl::prop::assignImageResources(
            f.project, {f.a, f.b}, 10, f.resource32
        ));
        QVERIFY(baseImage(*f.a)->data().resource().get() == f.resource32.handle().get());
        QVERIFY(baseImage(*f.b)->data().resource().get() == f.resource32.handle().get());
        const int smallCount = baseImage(*f.a)->data().gridMesh().vertexCount();
        QVERIFY(smallCount > 0 && smallCount != denseCount);
        QVERIFY(fa->data().count() == smallCount);
        QVERIFY(fb->data().count() == smallCount);
        QVERIFY(baseImage(*f.a)->data().gridMesh().cellSize() == 8);
        f.project.commandStack().undo();
        QVERIFY(baseImage(*f.a)->data().resource().get() == f.resource64.handle().get());
        QVERIFY(baseImage(*f.b)->data().resource().get() == f.resource64.handle().get());
        QVERIFY(fa->data().count() == denseCount);
        f.project.commandStack().redo();
        QVERIFY(baseImage(*f.a)->data().resource().get() == f.resource32.handle().get());
        QVERIFY(fa->data().count() == smallCount);

        inspector.ffd()->toggleKey();
        QVERIFY(ffdAt(*f.a, 10) == nullptr);
        QVERIFY(ffdAt(*f.b, 10) == nullptr);
        f.project.commandStack().undo();
        QVERIFY(ffdAt(*f.a, 10) != nullptr);
        QVERIFY(ffdAt(*f.b, 10) != nullptr);
    }

    void poseStructuralDots() {
        Fixture f;
        QVERIFY(f.addLegacyBone(*f.a));
        QVERIFY(f.addLegacyBone(*f.b));
        f.blend();
        QVERIFY(ctrl::prop::addStructuralKey(
            f.project, {f.a, f.b}, 10, core::TimeKeyType_Pose
        ));
        core::PoseKey* pa = poseAt(*f.a, 10);
        core::PoseKey* pb = poseAt(*f.b, 10);
        QVERIFY(pa && pb);
        QVERIFY(!pa->data().isEmpty() && !pb->data().isEmpty());

        gui::InspectorViewModel inspector(nullptr);
        inspector.setProject(&f.project);
        inspector.setSelection(nullptr, {f.a, f.b});
        inspector.refresh();
        QVERIFY(inspector.pose()->visible());
        QVERIFY(inspector.pose()->keyEnabled());
        QCOMPARE(inspector.pose()->keyState(), QStringLiteral("keyed"));
        inspector.pose()->toggleKey();
        QVERIFY(poseAt(*f.a, 10) == nullptr);
        QVERIFY(poseAt(*f.b, 10) == nullptr);
        f.project.commandStack().undo();
        QVERIFY(poseAt(*f.a, 10) != nullptr);
        QVERIFY(poseAt(*f.b, 10) != nullptr);
    }

private:
    std::unique_ptr<QOpenGLWidget> mWidget;
};

QTEST_MAIN(TestInspectorMultiEditStructural)
#include "inspector_multi_edit_structural.moc"
