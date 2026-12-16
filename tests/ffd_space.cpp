// WorldSpace is the content -> world mapping FFD Edit points uses for the
// cage, nearest picking, and inverse-mapped deltas. It must match the renderer
// (LayerNode::transformShape / MeshTransformer::callGL) for every target kind:
//
//   * SRT (nested parents, non-uniform scale, rotation -> shear);
//   * a rigid bone binding (outer * identity * inner, no per-vertex skinning);
//   * a skinned target whose pose carries a scale, which switches the renderer
//     to the matrix (linear-blend) variation: the accumulator starts at ZERO
//     (QMatrix4x4() is identity, not zero).
//
// harness: Qt Test (QTEST_MAIN with its own offscreen GL context: the grid mesh
// buffers need a current context; no visible window is shown).
#include <QApplication>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLVersionFunctionsFactory>
#include <QSurfaceFormat>
#include <QTest>
#include <cmath>
#include <cstdio>

#include "XCAssert.h"
#include "core/Bone2.h"
#include "core/BoneInfluenceMap.h"
#include "core/BoneShape.h"
#include "core/FolderNode.h"
#include "core/ImageKey.h"
#include "core/LayerMesh.h"
#include "core/PosePalette.h"
#include "core/Project.h"
#include "core/Skeleton.h"
#include "core/TimeKeyExpans.h"
#include "core/TimeLine.h"
#include "ctrl/Driver.h"
#include "ctrl/DriverResources.h"
#include "ctrl/GraphicStyle.h"
#include "ctrl/UILogger.h"
#include "ctrl/ffd/ffd_Space.h"
#include "gl/Global.h"
#include "gui/AudioPlaybackWidget.h"
#include "img/ResourceNode.h"

namespace {

void check(bool aOk, const char* aWhat) {
    QTest::qVerify(aOk, aWhat, "", __FILE__, __LINE__);
}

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

class NullStyle: public ctrl::GraphicStyle {
public:
    QFont font() const override { return QFont(); }
    QRect boundingRect(const QString&) const override { return QRect(0, 0, 10, 10); }
    QIcon icon(const QString&) const override { return QIcon(); }
};

class NullLogger: public ctrl::UILogger {
public:
    void pushLog(const QString&, ctrl::UILogType) override {}
};

void fillSolidResource(img::ResourceNode& aResource, const QSize& aSize) {
    const size_t bytes = size_t(aSize.width()) * aSize.height() * 4;
    uint8* pixels = new uint8[bytes];
    std::fill(pixels, pixels + bytes, uint8(255));
    aResource.updateHandle(XCMemBlock(pixels, bytes), QRect(QPoint(0, 0), aSize));
}

void addImage(core::ObjectNode& aNode, img::ResourceNode& aResource, int aCell) {
    auto* image = new core::ImageKey();
    image->setImage(aResource.handle());
    image->resetGridMesh(aCell);
    aNode.timeLine()->adoptKey(core::TimeKeyType_Image, 0, image);
}

core::BoneShape makeShape(const QVector2D& aStart, const QVector2D& aDir) {
    core::BoneShape shape;
    shape.setSegment(util::Segment2D(aStart, aDir));
    shape.setRadius(QVector2D(100.0f, 100.0f), QVector2D(100.0f, 100.0f));
    QPolygonF polygon;
    polygon << QPointF(-8, -8) << QPointF(72, -8) << QPointF(72, 72) << QPointF(-8, 72);
    shape.setPolygon(polygon);
    return shape;
}

bool nearVec(const QVector2D& aActual, const QVector3D& aExpected, float aEps = 0.05f) {
    return (aActual - aExpected.toVector2D()).length() <= aEps;
}

const core::LayerMesh* ffdMesh(core::ObjectNode& aNode) {
    return aNode.timeLine() ? aNode.timeLine()->current().ffdMesh() : nullptr;
}

} // namespace

XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

class TestFfdSpace: public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void srtMatchesRenderer();
    void rigidBindingUsesOuterInner();
    void scaledSkeletonUsesMatrixSkinning();
    void cleanupTestCase();
private:
    QScopedPointer<QOffscreenSurface> mSurface;
    QScopedPointer<QOpenGLContext> mContext;
};

void TestFfdSpace::initTestCase() {
    QSurfaceFormat format = QSurfaceFormat::defaultFormat();
    format.setProfile(QSurfaceFormat::CoreProfile);
    format.setVersion(gl::Global::kVersion.first, gl::Global::kVersion.second);
    QSurfaceFormat::setDefaultFormat(format);
    mSurface.reset(new QOffscreenSurface);
    mSurface->setFormat(format);
    mSurface->create();
    QVERIFY2(mSurface->isValid(), "an offscreen surface exists");
    mContext.reset(new QOpenGLContext);
    mContext->setFormat(format);
    QVERIFY2(mContext->create() && mContext->makeCurrent(mSurface.data()),
             "a GL context exists for the grid mesh buffers");
    auto* funcs = QOpenGLVersionFunctionsFactory::get<gl::Global::Functions>(mContext.data());
    QVERIFY2(funcs && funcs->initializeOpenGLFunctions(), "core-profile functions initialise");
    gl::Global::setContext(*mContext, *mSurface);
    gl::Global::setFunctions(*funcs);
}

void TestFfdSpace::cleanupTestCase() {
    if (mContext) {
        mContext->doneCurrent();
        mContext.reset();
    }
    mSurface.reset();
}

void TestFfdSpace::srtMatchesRenderer() {
    NullAnimator animator;
    core::Project project(QString(), animator, nullptr);
    img::ResourceNode resource(QStringLiteral("ffd-space-srt"));
    fillSolidResource(resource, QSize(64, 64));
    auto* root = new core::FolderNode(QStringLiteral("root"));
    project.objectTree().grabTopNode(root);
    auto* group = new core::FolderNode(QStringLiteral("group"));
    root->children().pushBack(group);
    auto* layer = new core::FolderNode(QStringLiteral("layer"));
    group->children().pushBack(layer);
    addImage(*layer, resource, 16);

    // Parent rotation + non-uniform scale; child rotation/scale creates shear.
    group->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 0, 4.0f);
    group->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 1, -2.0f);
    group->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, 0.56f);
    group->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 1.7f);
    group->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 0.6f);
    layer->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, -0.37f);
    layer->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 0, 1.2f);
    layer->timeLine()->setChannelBaseValue(core::TimeKeyType_Scale, 1, 0.8f);

    NullStyle style;
    NullLogger logger;
    ctrl::DriverResources resources;
    ctrl::Driver driver(project, resources, style, logger);
    driver.updateFrame();

    const core::LayerMesh* mesh = ffdMesh(*layer);
    check(mesh != nullptr && mesh->vertexCount() > 0, "the SRT fixture has a grid mesh");
    if (!mesh)
        return;
    const int count = mesh->vertexCount();
    ctrl::ffd::WorldSpace space(*layer, *mesh, count);
    check(space.isValid() && !space.skinned(), "a plain SRT target is valid and unskinned");

    const core::TimeKeyExpans& expans = layer->timeLine()->current();
    QMatrix4x4 expected = expans.srt().worldCSRTMatrix();
    expected.translate(mesh->originOffset().x(), mesh->originOffset().y());
    const gl::Vector3* pos = expans.ffd().positions();
    for (int i = 0; i < count; ++i) {
        const QVector3D p = expected.map(QVector3D(pos[i].x, pos[i].y, pos[i].z));
        check(nearVec(space.worldPoint(i, pos[i]), p, 0.02f),
              "WorldSpace matches the renderer SRT chain (including shear)");
        if (!nearVec(space.worldPoint(i, pos[i]), p, 0.02f))
            break;
    }
}

void TestFfdSpace::rigidBindingUsesOuterInner() {
    NullAnimator animator;
    core::Project project(QString(), animator, nullptr);
    img::ResourceNode resource(QStringLiteral("ffd-space-binding"));
    fillSolidResource(resource, QSize(64, 64));
    auto* root = new core::FolderNode(QStringLiteral("root"));
    project.objectTree().grabTopNode(root);
    auto* owner = new core::FolderNode(QStringLiteral("rig"));
    root->children().pushBack(owner);
    auto* prop = new core::FolderNode(QStringLiteral("prop"));
    root->children().pushBack(prop);
    addImage(*prop, resource, 16);
    prop->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 0, 120.0f);
    prop->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 1, 50.0f);

    core::Skeleton& skeleton = owner->timeLine()->ensureSkeleton();
    skeleton.setBindFrame(0);
    auto* rootBone = new core::Bone2();
    rootBone->setWorldPos(QVector2D(0.0f, 0.0f), nullptr);
    skeleton.topBones().push_back(rootBone);
    rootBone->updateWorldTransform();
    auto* bone = new core::Bone2();
    bone->setWorldPos(QVector2D(64.0f, 0.0f), rootBone);
    rootBone->children().pushBack(bone);
    rootBone->updateWorldTransform();
    const int boneId = bone->boneId();

    skeleton.ensureTrack(boneId, core::Skeleton::Channel_Rotate).insertKey(0, 0.5f);
    skeleton.touch();
    bone->bindingNodes().push_back(prop);
    skeleton.resetCaches(project, *owner, project.currentTimeInfo());

    NullStyle style;
    NullLogger logger;
    ctrl::DriverResources resources;
    ctrl::Driver driver(project, resources, style, logger);
    driver.updateFrame();

    const core::TimeKeyExpans& expans = prop->timeLine()->current();
    check(expans.bone().isAffectedByBinding(), "the bound prop reports a bone binding");
    const core::LayerMesh* mesh = ffdMesh(*prop);
    check(mesh != nullptr && mesh->vertexCount() > 0, "the bound prop has a grid mesh");
    if (!mesh)
        return;
    const int count = mesh->vertexCount();
    ctrl::ffd::WorldSpace space(*prop, *mesh, count);
    check(space.isValid() && !space.skinned(), "a rigid binding is not per-vertex skinned");

    QMatrix4x4 expected = expans.bone().outerMatrix() * expans.bone().innerMatrix();
    expected.translate(mesh->originOffset().x(), mesh->originOffset().y());
    check(std::abs(expected(0, 3)) + std::abs(expected(1, 3)) > 1.0f
              || std::abs(expected(0, 0) - 1.0f) + std::abs(expected(1, 1) - 1.0f) > 0.01f,
          "the binding outer is not the identity");
    const gl::Vector3* pos = expans.ffd().positions();
    for (int i = 0; i < count; ++i) {
        const QVector3D p = expected.map(QVector3D(pos[i].x, pos[i].y, pos[i].z));
        check(nearVec(space.worldPoint(i, pos[i]), p, 0.02f),
              "a rigidly bound target maps through outer * inner, not identity");
        if (!nearVec(space.worldPoint(i, pos[i]), p, 0.02f))
            break;
    }
}

void TestFfdSpace::scaledSkeletonUsesMatrixSkinning() {
    NullAnimator animator;
    core::Project project(QString(), animator, nullptr);
    img::ResourceNode resource(QStringLiteral("ffd-space-skinned"));
    fillSolidResource(resource, QSize(64, 64));
    auto* root = new core::FolderNode(QStringLiteral("root"));
    project.objectTree().grabTopNode(root);
    auto* owner = new core::FolderNode(QStringLiteral("owner"));
    root->children().pushBack(owner);
    auto* layer = new core::FolderNode(QStringLiteral("layer"));
    owner->children().pushBack(layer);
    addImage(*layer, resource, 16);

    core::Skeleton& skeleton = owner->timeLine()->ensureSkeleton();
    skeleton.setBindFrame(0);
    auto* rootBone = new core::Bone2();
    rootBone->setWorldPos(QVector2D(0.0f, 0.0f), nullptr);
    skeleton.topBones().push_back(rootBone);
    rootBone->updateWorldTransform();
    auto* bone = new core::Bone2();
    bone->setWorldPos(QVector2D(64.0f, 0.0f), rootBone);
    rootBone->children().pushBack(bone);
    bone->setRange(0, QVector2D(100.0f, 100.0f));
    bone->setRange(1, QVector2D(100.0f, 100.0f));
    bone->setShape(makeShape(QVector2D(0.0f, 0.0f), QVector2D(64.0f, 0.0f)));
    bone->updateWorldTransform();
    skeleton.resetCaches(project, *owner, project.currentTimeInfo());

    // A scale channel switches the renderer from dual quaternions to the
    // matrix (linear blend) skinning variation.
    skeleton.ensureTrack(bone->boneId(), core::Skeleton::Channel_ScaleX).insertKey(0, 2.0f);
    skeleton.touch();

    NullStyle style;
    NullLogger logger;
    ctrl::DriverResources resources;
    ctrl::Driver driver(project, resources, style, logger);
    driver.updateFrame();

    const core::TimeKeyExpans& expans = layer->timeLine()->current();
    check(expans.bone().targetMesh() == expans.ffdMesh(), "the layer is a skeleton influence target");
    check(expans.posePalette().hasScale(), "the scaled pose selects the matrix skinning path");
    const core::BoneInfluenceMap* map = expans.bone().influenceMap();
    check(map != nullptr, "the influence map was built");
    const core::LayerMesh* mesh = expans.ffdMesh();
    if (!map || !mesh || mesh->vertexCount() <= 0)
        return;
    const int count = mesh->vertexCount();
    ctrl::ffd::WorldSpace space(*layer, *mesh, count);
    check(space.isValid() && space.skinned(), "the skinned target takes the per-vertex path");

    const core::BoneInfluenceMap::Accessor accessor = map->accessor();
    check(accessor.slotCount() == 1, "the one-envelope fixture stores one influence slot");
    const auto* indices = accessor.indices(0);
    const auto mats = expans.posePalette().matrices();
    QMatrix4x4 inner = expans.bone().innerMatrix();
    inner.translate(mesh->originOffset().x(), mesh->originOffset().y());
    const QMatrix4x4 outer = expans.bone().outerMatrix();
    const gl::Vector3* pos = expans.ffd().positions();
    for (int i = 0; i < count; ++i) {
        const int idx = indices ? int(indices[i]) : 0;
        const QMatrix4x4 skin = idx >= 0 && idx < mats.count() ? mats.array()[idx] : QMatrix4x4();
        const QMatrix4x4 expected = outer * skin * inner;
        const QVector3D p = expected.map(QVector3D(pos[i].x, pos[i].y, pos[i].z));
        check(nearVec(space.worldPoint(i, pos[i]), p, 0.05f),
              "matrix skinning blends only the weighted bone matrices (no implicit identity)");
        if (!nearVec(space.worldPoint(i, pos[i]), p, 0.05f))
            break;
    }
}

QTEST_MAIN(TestFfdSpace)
#include "ffd_space.moc"
