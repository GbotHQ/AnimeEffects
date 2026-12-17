// Phase 3's scoped authored-weight actions, headless:
//
//   * the paint target set follows the object tree's selection: the owner means
//     the whole rig, descendants narrow it to their subtrees, an out-of-rig
//     selection names no subject, and the set keeps the influence walk's order;
//   * the Envelope/Baked/Mixed state is computed over the SAME set the actions
//     write, so a panel readout cannot claim a wider scope than the brush has;
//   * Bake, Rebake, Revert and Clear each honour the set in one undo step and
//     leave unselected layers untouched;
//   * one stroke command across several selected layers is one undo step;
//   * a partial out-of-rig selection still edits the in-rig layers and reports
//     the ignored count.
//
// The live selection plumbing (Driver target retention, the panel, the canvas)
// is the GUI probe's job; this gate is the document state and its undo.
// harness: Qt Test (a QApplication and an OpenGL context; initTestCase creates
// the context once for the class), one slot per section. The `--save-fixture`
// developer mode survives as a custom-main option, because it must run before
// Qt Test and it needs the same context.
#include <QTest>

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QMouseEvent>
#include <QOpenGLWidget>
#include <QOpenGLVersionFunctionsFactory>
#include <QVector>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>
#include "XC.h"
#include "XCAssert.h"
#include "cmnd/Stack.h"
#include "core/AbstractCursor.h"
#include "core/Bone2.h"
#include "core/BoneKey.h"
#include "core/CameraInfo.h"
#include "core/FolderNode.h"
#include "core/LayerNode.h"
#include "core/ImageKey.h"
#include "core/Project.h"
#include "core/SkinWeights.h"
#include "core/TimeKeyBlender.h"
#include "ctrl/BoneParam.h"
#include "ctrl/Driver.h"
#include "ctrl/DriverResources.h"
#include "ctrl/GraphicStyle.h"
#include "ctrl/ProjectSaver.h"
#include "ctrl/UILogger.h"
#include "ctrl/bone/bone_BakeWeights.h"
#include "ctrl/bone/bone_PaintWeightsMode.h"
#include "ctrl/bone/bone_WeightCommands.h"
#include "ctrl/bone/bone_WeightState.h"
#include "ctrl/bone/bone_WeightTargets.h"
#include "gl/Global.h"
#include "img/ResourceNode.h"
#include "gui/AudioPlaybackWidget.h"

// Project.cpp references this GUI entry point; this gate never loads a .aemus.

namespace {

[[maybe_unused]] QByteArray aeCheckText(const char* aText) { return QByteArray(aText); }
[[maybe_unused]] QByteArray aeCheckText(const QString& aText) { return aText.toUtf8(); }

#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckText(what).constData(), __FILE__, __LINE__)

// GridMesh/ImageKey carry GL buffers; the fixture builds them, so the class needs
// a live core-profile context. Both Qt Test's initTestCase and the --save-fixture
// path in main go through this one setup, which is the old main's context stanza.
QOpenGLWidget* gGlWidget = nullptr;

bool setUpTestGl() {
    if (gGlWidget)
        return true;
    QSurfaceFormat format = QSurfaceFormat::defaultFormat();
    format.setProfile(QSurfaceFormat::CoreProfile);
    format.setVersion(gl::Global::kVersion.first, gl::Global::kVersion.second);
    QSurfaceFormat::setDefaultFormat(format);
    gGlWidget = new QOpenGLWidget();
    gGlWidget->resize(4, 4);
    gGlWidget->show();
    gGlWidget->makeCurrent();
    if (!gGlWidget->context())
        return false;
    auto* funcs = QOpenGLVersionFunctionsFactory::get<gl::Global::Functions>(
        gGlWidget->context());
    if (!funcs || !funcs->initializeOpenGLFunctions())
        return false;
    gl::Global::setContext(*gGlWidget);
    gl::Global::setFunctions(*funcs);
    return true;
}

bool near(float aLhs, float aRhs) { return std::fabs(aLhs - aRhs) <= 1.0e-5f; }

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

void fillSolidResource(img::ResourceNode& aResource, const QSize& aSize) {
    const size_t bytes = size_t(aSize.width()) * aSize.height() * 4;
    uint8* pixels = new uint8[bytes];
    std::fill(pixels, pixels + bytes, uint8(255));
    aResource.updateHandle(XCMemBlock(pixels, bytes), QRect(QPoint(0, 0), aSize));
}

core::BoneShape makeShape(const QVector2D& aStart, const QVector2D& aDir) {
    core::BoneShape shape;
    shape.setSegment(util::Segment2D(aStart, aDir));
    // A wide envelope over the 64x64 fixture grids: the polygon bounds the field
    // and the radius guarantees a non-zero nearness at every grid vertex, so the
    // gate is about the SELECTION rather than an envelope's rim.
    shape.setRadius(QVector2D(100.0f, 100.0f), QVector2D(100.0f, 100.0f));
    QPolygonF polygon;
    polygon << QPointF(-8, -8) << QPointF(72, -8) << QPointF(72, 72) << QPointF(-8, 72);
    shape.setPolygon(polygon);
    return shape;
}

// One rig owner with three skinned layers (a inside a folder, b and c direct
// children) and a fourth layer outside the rig. ImageKey grid meshes keep the
// gate headless: no MeshKey GL buffers are involved.
struct Fixture {
    NullAnimator animator;
    core::Project project;
    img::ResourceNode resource;
    core::FolderNode* root = nullptr;
    core::FolderNode* owner = nullptr;
    core::FolderNode* group = nullptr;
    core::FolderNode* a = nullptr;
    core::FolderNode* b = nullptr;
    core::FolderNode* c = nullptr;
    core::FolderNode* outside = nullptr;
    core::FolderNode* nestedOwner = nullptr;
    core::FolderNode* d = nullptr;
    core::BoneKey* key = nullptr;
    core::Bone2* rootBone = nullptr;
    core::Bone2* bone = nullptr;

    Fixture(): project(QString(), animator, nullptr), resource(QStringLiteral("selection-art")) {
        // A document root with the rig and an unrelated sibling: the object tree's
        // selection can name a node outside the rig, which is the case the panel
        // must explain rather than paint.
        root = new core::FolderNode(QStringLiteral("root"));
        project.objectTree().grabTopNode(root);
        owner = new core::FolderNode(QStringLiteral("owner"));
        root->children().pushBack(owner);

        group = new core::FolderNode(QStringLiteral("group"));
        owner->children().pushBack(group);
        a = new core::FolderNode(QStringLiteral("a"));
        group->children().pushBack(a);
        b = new core::FolderNode(QStringLiteral("b"));
        owner->children().pushBack(b);
        c = new core::FolderNode(QStringLiteral("c"));
        owner->children().pushBack(c);

        outside = new core::FolderNode(QStringLiteral("outside"));
        root->children().pushBack(outside);

        key = new core::BoneKey();
        rootBone = new core::Bone2();
        key->data().topBones().push_back(rootBone);
        rootBone->updateWorldTransform();
        bone = new core::Bone2();
        rootBone->children().pushBack(bone);
        bone->setWorldPos(QVector2D(0.0f, 1.0f), rootBone);
        bone->setRange(0, QVector2D(1.0f, 1.0f));
        bone->setRange(1, QVector2D(1.0f, 1.0f));
        bone->setShape(makeShape(QVector2D(0.0f, 0.0f), QVector2D(64.0f, 64.0f)));
        bone->updateWorldTransform();
        owner->timeLine()->adoptKey(core::TimeKeyType_Bone, 0, key);

        fillSolidResource(resource, QSize(64, 64));
        addImage(*a);
        addImage(*b);
        addImage(*c);

        // A NESTED RIG inside the outer owner: its key intercepts the outer
        // influence walk, so a selected layer under it must resolve there.
        nestedOwner = new core::FolderNode(QStringLiteral("nested"));
        owner->children().pushBack(nestedOwner);
        d = new core::FolderNode(QStringLiteral("d"));
        nestedOwner->children().pushBack(d);
        addImage(*d);
        auto* nestedKey = new core::BoneKey();
        auto* nestedRoot = new core::Bone2();
        nestedKey->data().topBones().push_back(nestedRoot);
        nestedRoot->updateWorldTransform();
        nestedOwner->timeLine()->adoptKey(core::TimeKeyType_Bone, 0, nestedKey);
    }

    void addImage(core::ObjectNode& aNode) {
        auto* image = new core::ImageKey();
        image->setImage(resource.handle());
        image->resetGridMesh(16);
        aNode.timeLine()->adoptKey(core::TimeKeyType_Image, 0, image);
    }

    core::TimeInfo time() const { return project.currentTimeInfo(); }

    ctrl::bone::PaintTargetSet targets(const QVector<core::ObjectNode*>& aSelection) {
        return ctrl::bone::paintTargetSet(*key, *owner, time(), aSelection);
    }

    ctrl::bone::WeightState state(const QVector<core::ObjectNode*>& aSelection = {}) {
        return ctrl::bone::computeWeightState(project, *owner, *key, bone, aSelection);
    }

    const core::SkinWeights::NodeWeights* record(core::ObjectNode& aNode) const {
        return owner->skinWeights().find(aNode);
    }
};

bool hasBaked(const Fixture& aFixture, core::ObjectNode& aNode, int aBoneId) {
    const auto* record = aFixture.record(aNode);
    return record && record->isBaked(aBoneId);
}

int bakedVertexCount(const Fixture& aFixture, core::ObjectNode& aNode, int aBoneId) {
    const auto* record = aFixture.record(aNode);
    const auto* baked = record ? record->bakedFor(aBoneId) : nullptr;
    return baked ? int(baked->entries.size()) : -1;
}

void testTargetSet() {
    Fixture fixture;
    const int boneId = fixture.bone->boneId();

    {
        const auto set = fixture.targets({});
        check(set.all.size() == 3, "the rig skins the three image layers");
        check(set.targets.size() == 3 && !set.scoped && set.outsideNodes == 0,
              "no selection means the whole rig, not a scope");
    }
    {
        const auto set = fixture.targets({fixture.owner});
        check(set.targets.size() == 3 && !set.scoped,
              "the owner alone means the whole rig (the gesture that enters it)");
    }
    {
        const auto set = fixture.targets({fixture.a});
        check(set.targets.size() == 1 && set.targets.first() == fixture.a && set.scoped,
              "one selected layer names one paint target");
    }
    {
        const auto set = fixture.targets({fixture.group});
        check(set.targets.size() == 1 && set.targets.first() == fixture.a,
              "a selected folder stands for the layers under it");
    }
    {
        const auto set = fixture.targets({fixture.a, fixture.b});
        check(set.targets.size() == 2 && set.targets[0] == fixture.a && set.targets[1] == fixture.b,
              "two selected layers name both, in the influence walk's order");
    }
    {
        const auto set = fixture.targets({fixture.owner, fixture.a});
        check(set.targets.size() == 1 && set.targets.first() == fixture.a,
              "an explicit descendant narrows the set even when the owner is selected too");
    }
    {
        const auto set = fixture.targets({fixture.outside});
        check(set.targets.isEmpty() && set.outsideNodes == 1 && set.scoped,
              "an out-of-rig selection has no subject and is counted");
    }
    {
        const auto set = fixture.targets({fixture.a, fixture.outside});
        check(set.targets.size() == 1 && set.targets.first() == fixture.a
                  && set.outsideNodes == 1,
              "a partial out-of-rig selection keeps the in-rig target and counts the rest");
    }
    {
        // The order is the influence walk's, never the click order: a command must
        // not change its record order with the selection.
        const auto set = fixture.targets({fixture.c, fixture.a});
        check(set.targets.size() == 2 && set.targets[0] == fixture.a && set.targets[1] == fixture.c,
              "the target order is the walk's, not the selection order");
    }
    {
        const auto set = fixture.targets({fixture.b, fixture.d});
        check(set.targets.size() == 1 && set.targets.first() == fixture.b
                  && set.outsideNodes == 1,
              "a layer under a nested BoneKey is outside the outer set, not silently dropped");
    }
    {
        const auto state = fixture.state({fixture.outside});
        check(state.kind == ctrl::bone::WeightState::Kind_OutsideSelection,
              "the panel distinguishes an out-of-rig selection from 'no mesh'");
        check(state.outsideNodes == 1 && state.bakedNodes == 0 && state.liveNodes == 0,
              "and it carries the ignored count and no target counts");
    }
    (void)boneId;
}

void testScopedBake() {
    Fixture fixture;
    const int boneId = fixture.bone->boneId();

    {
        const auto state = fixture.state({fixture.a, fixture.b});
        check(state.kind == ctrl::bone::WeightState::Kind_Envelope && state.liveNodes == 2
                  && state.scoped,
              "the state reports the selected layers, not the whole rig");
    }

    QString error;
    check(
        ctrl::bone::bakeBoneWeights(
            fixture.project, *fixture.owner, *fixture.key, *fixture.bone, false,
            {fixture.a, fixture.b}, &error
        ),
        "Bake scoped to two layers succeeds"
    );
    check(error.isEmpty(), "the scoped bake has no error");
    check(hasBaked(fixture, *fixture.a, boneId), "the first selected layer is baked");
    check(hasBaked(fixture, *fixture.b, boneId), "the second selected layer is baked");
    check(!hasBaked(fixture, *fixture.c, boneId), "the unselected layer stays live");
    {
        const auto state = fixture.state({fixture.a, fixture.b});
        check(state.kind == ctrl::bone::WeightState::Kind_Baked && state.bakedNodes == 2,
              "the selected scope reads Baked");
    }
    {
        const auto state = fixture.state({});
        check(state.kind == ctrl::bone::WeightState::Kind_Mixed && state.bakedNodes == 2
                  && state.liveNodes == 1,
              "the whole rig reads Mixed (a layer was not selected for the bake)");
    }
    {
        const auto state = fixture.state({fixture.c});
        check(state.kind == ctrl::bone::WeightState::Kind_Envelope && state.liveNodes == 1,
              "the unselected layer reads Envelope on its own");
    }

    // ONE command across the two records: one undo removes both, one redo
    // restores both. `c` never gains a record.
    fixture.project.commandStack().undo();
    check(
        !hasBaked(fixture, *fixture.a, boneId) && !hasBaked(fixture, *fixture.b, boneId)
            && !hasBaked(fixture, *fixture.c, boneId),
        "one undo removes both scoped records and leaves the unselected layer alone"
    );
    fixture.project.commandStack().redo();
    check(
        hasBaked(fixture, *fixture.a, boneId) && hasBaked(fixture, *fixture.b, boneId)
            && !hasBaked(fixture, *fixture.c, boneId),
        "one redo restores exactly the scoped records"
    );

    // Bake the remaining layer, then check the whole rig is Baked.
    check(
        ctrl::bone::bakeBoneWeights(
            fixture.project, *fixture.owner, *fixture.key, *fixture.bone, false, {fixture.c},
            &error
        ),
        "Bake scoped to the remaining layer succeeds"
    );
    check(
        fixture.state({}).kind == ctrl::bone::WeightState::Kind_Baked,
        "after the second scoped bake the whole rig is Baked"
    );
    check(
        !ctrl::bone::bakeBoneWeights(
            fixture.project, *fixture.owner, *fixture.key, *fixture.bone, false, {fixture.c},
            &error
        ),
        "a second Bake of the same scoped layer refuses"
    );
    check(
        error.contains(QStringLiteral("selected layer")),
        "the refusal names the selected scope, not the whole rig"
    );
}

void testScopedFieldActions() {
    Fixture fixture;
    const int boneId = fixture.bone->boneId();
    QString error;

    check(
        ctrl::bone::bakeBoneWeights(
            fixture.project, *fixture.owner, *fixture.key, *fixture.bone, false, &error
        ),
        "the full-rig bake succeeds"
    );
    const int aEntries = bakedVertexCount(fixture, *fixture.a, boneId);
    const int bEntries = bakedVertexCount(fixture, *fixture.b, boneId);
    const int cEntries = bakedVertexCount(fixture, *fixture.c, boneId);
    check(aEntries > 0 && bEntries > 0 && cEntries > 0, "every layer has entries");

    // Revert only `a`: its record goes back to Envelope, the others keep their
    // field, and one undo restores it.
    check(
        ctrl::bone::revertBoneWeights(
            fixture.project, *fixture.owner, *fixture.bone, {fixture.a}, &error
        ),
        "Revert scoped to one layer succeeds"
    );
    check(!hasBaked(fixture, *fixture.a, boneId), "the selected layer returns to Envelope");
    check(
        hasBaked(fixture, *fixture.b, boneId) && hasBaked(fixture, *fixture.c, boneId),
        "the unselected layers keep their field"
    );
    check(
        bakedVertexCount(fixture, *fixture.b, boneId) == bEntries
            && bakedVertexCount(fixture, *fixture.c, boneId) == cEntries,
        "and their exact entries"
    );
    fixture.project.commandStack().undo();
    check(
        hasBaked(fixture, *fixture.a, boneId)
            && bakedVertexCount(fixture, *fixture.a, boneId) == aEntries,
        "one undo restores the reverted field exactly"
    );

    // Clear only `b`: presence stays (Baked), entries empty; `a`/`c` untouched.
    check(
        ctrl::bone::clearBoneWeights(
            fixture.project, *fixture.owner, *fixture.bone, {fixture.b}, &error
        ),
        "Clear scoped to one layer succeeds"
    );
    check(
        hasBaked(fixture, *fixture.b, boneId) && bakedVertexCount(fixture, *fixture.b, boneId) == 0,
        "the selected layer stays Baked with an empty field"
    );
    check(
        bakedVertexCount(fixture, *fixture.a, boneId) == aEntries
            && bakedVertexCount(fixture, *fixture.c, boneId) == cEntries,
        "the unselected layers keep their entries"
    );
    {
        const auto state = fixture.state({fixture.b});
        check(state.kind == ctrl::bone::WeightState::Kind_Baked && state.bakedVertices == 0,
              "the selected scope reads Baked, empty");
    }
    fixture.project.commandStack().undo();
    check(
        bakedVertexCount(fixture, *fixture.b, boneId) == bEntries,
        "one undo restores the cleared entries"
    );

    // Rebake only `a`: plant a value the envelope does not produce, then check
    // the scoped rebake replaces `a` and leaves `c` byte-for-byte.
    {
        core::SkinWeights::NodeWeights* stored = fixture.owner->skinWeights().find(*fixture.a);
        check(stored != nullptr && stored->bakedFor(boneId) != nullptr,
              "the layer to rebake is readable");
        if (stored && stored->bakedFor(boneId)) {
            stored->bakedFor(boneId)->setWeight(0, 1.0f);
        }
    }
    check(
        ctrl::bone::bakeBoneWeights(
            fixture.project, *fixture.owner, *fixture.key, *fixture.bone, true, {fixture.a},
            &error
        ),
        "Rebake scoped to one layer succeeds"
    );
    {
        QVector<core::SkinWeights::NodeWeights> expected;
        check(
            ctrl::bone::bakeBoneFields(
                fixture.project, *fixture.owner, *fixture.key, *fixture.bone,
                {fixture.a}, expected, &error
            ),
            "the envelope of the scoped layer can be evaluated"
        );
        const auto* stored = fixture.record(*fixture.a);
        check(
            stored && expected.size() == 1 && stored->sameWeightsAs(expected[0]),
            "the selected layer is the current envelope field"
        );
        check(
            bakedVertexCount(fixture, *fixture.c, boneId) == cEntries,
            "the unselected layer is not touched by the rebake"
        );
    }

    // A partial out-of-rig selection edits `c` and reports the ignored node.
    core::FolderNode* stranger = new core::FolderNode(QStringLiteral("stranger"));
    fixture.root->children().pushBack(stranger);
    {
        const auto state = fixture.state({fixture.c, stranger});
        check(state.outsideNodes == 1 && state.bakedNodes == 1,
              "a partial selection reports its ignored node");
    }
    check(
        ctrl::bone::revertBoneWeights(
            fixture.project, *fixture.owner, *fixture.bone, {fixture.c, stranger}, &error
        ),
        "an action with a partial out-of-rig selection edits the in-rig layer"
    );
    check(!hasBaked(fixture, *fixture.c, boneId), "the in-rig layer was reverted");
    check(hasBaked(fixture, *fixture.a, boneId), "the other in-rig layers were not");
    fixture.project.commandStack().undo();

    // A mismatch is a property of a selected record, not of the whole rig.
    {
        core::SkinWeights::NodeWeights* stored = fixture.owner->skinWeights().find(*fixture.a);
        const quint64 signature = stored ? stored->meshSignature : 0;
        if (stored) {
            stored->meshSignature ^= 1ULL;
        }
        check(fixture.state({fixture.a}).meshMismatch, "the selected layer reports its mismatch");
        check(!fixture.state({fixture.b}).meshMismatch, "an unselected mismatch is not reported");
        if (stored) {
            stored->meshSignature = signature;
        }
    }
}

class TestLogger: public ctrl::UILogger {
public:
    QStringList logs;
    void pushLog(const QString& aMessage, ctrl::UILogType) override { logs.push_back(aMessage); }
};

class NullStyle: public ctrl::GraphicStyle {
public:
    QFont font() const override { return QFont(); }
    QRect boundingRect(const QString&) const override { return QRect(0, 0, 10, 10); }
    QIcon icon(const QString&) const override { return QIcon(); }
};

// The Driver's selection rule, without a window: a selected descendant enters
// its ancestor's rig, a multi-selection keeps the rig the editor was already on,
// and switching away from Bone edits the layer the tree actually selected (not
// the resolved rig anchor).
void testSelectionPlumbing() {
    Fixture fixture;
    TestLogger logger;
    NullStyle style;
    ctrl::DriverResources resources;
    ctrl::Driver driver(fixture.project, resources, style, logger);

    driver.setTool(ctrl::ToolType_Bone);
    check(driver.boneEditor() != nullptr, "the Bone tool owns a Bone editor");

    driver.setSelection(fixture.a, {fixture.a});
    check(
        driver.currentTarget() == fixture.owner,
        "selecting one child layer resolves the rig owner as the Bone target"
    );
    check(
        driver.boneEditor()->retainsTargetFor({fixture.a}),
        "and the editor reports the selection is inside that rig"
    );

    driver.setSelection(nullptr, {fixture.a, fixture.b});
    check(
        driver.currentTarget() == fixture.owner,
        "a multi-selection inside the rig keeps the same target"
    );
    check(
        driver.boneEditor()->retainsTargetFor({fixture.a, fixture.b}),
        "the rig is retained for the pair"
    );

    driver.setSelection(fixture.outside, {fixture.outside});
    check(
        driver.currentTarget() == fixture.outside,
        "a layer outside the rig becomes the target (its own transient rig)"
    );

    driver.setSelection(nullptr, {fixture.a, fixture.outside});
    check(driver.currentTarget() == nullptr, "a selection with no common rig refuses a target");
    check(
        !logger.logs.isEmpty()
            && logger.logs.back().contains(QStringLiteral("do not share a bone rig")),
        "and the refusal says why"
    );

    // The tree's primary node, not the Bone tool's anchor, is what a non-Bone
    // tool edits.
    driver.setSelection(fixture.a, {fixture.a});
    check(driver.currentTarget() == fixture.owner, "Bone is back on the rig");

    driver.setTool(ctrl::ToolType_SRT);
    check(driver.currentTarget() == fixture.a, "switching to SRT targets the selected child, not the rig owner");

    driver.setSelection(fixture.b, {fixture.b});
    check(driver.currentTarget() == fixture.b, "a new tree selection moves the SRT target");

    driver.setTool(ctrl::ToolType_Bone);
    check(
        driver.currentTarget() == fixture.owner,
        "switching back to Bone resolves the new layer's rig"
    );

    // A nested BoneKey is its own rig: the outer editor must let go, not keep
    // the outer target merely because the layer is in its subtree.
    check(
        ctrl::bone::rigOwnerOf(*fixture.d, fixture.time()) == fixture.nestedOwner,
        "the shared resolver finds the nested rig owner"
    );
    check(
        fixture.nestedOwner->timeLine()->map(core::TimeKeyType_Bone).size() == 1,
        "the nested owner carries one BoneKey"
    );
    const bool outerRetainsNested = driver.boneEditor()->retainsTargetFor({fixture.d});
    check(!outerRetainsNested, "the outer rig does not claim the nested layer");
    driver.setSelection(fixture.d, {fixture.d});
    check(
        driver.currentTarget() == fixture.nestedOwner,
        "a layer under a nested BoneKey resolves to the nested rig"
    );
    check(
        driver.boneEditor()->retainsTargetFor({fixture.d}),
        "and the now-current nested rig does claim it"
    );

    driver.setSelection(nullptr, {fixture.b, fixture.d});
    check(
        driver.currentTarget() == fixture.nestedOwner,
        "a mixed outer/nested selection keeps the rig that owns one of its layers"
    );
}

void testScopedStroke() {
    // Drive the real mode with a synthetic left press/release: the brush must
    // write BOTH selected layers in ONE command, leave the unselected layer
    // untouched, and one undo must restore both. The mode caches the set from
    // setPaintSelection, which is the same call the Driver makes on a tree
    // selection change.
    Fixture fixture;
    QString error;
    check(
        ctrl::bone::bakeBoneWeights(
            fixture.project, *fixture.owner, *fixture.key, *fixture.bone, false, &error
        ),
        "the stroke fixture starts fully baked"
    );

    const core::SkinWeights::NodeWeights beforeA = *fixture.record(*fixture.a);
    const core::SkinWeights::NodeWeights beforeB = *fixture.record(*fixture.b);
    const core::SkinWeights::NodeWeights beforeC = *fixture.record(*fixture.c);

    ctrl::bone::Target target;
    target.node = fixture.owner;
    target.mtx = QMatrix4x4();
    target.invMtx = QMatrix4x4();
    ctrl::bone::KeyOwner keyOwner;
    keyOwner.key = fixture.key;
    keyOwner.ownsKey = false;

    TestLogger logger;
    ctrl::bone::PaintWeightsMode mode(
        fixture.project, target, keyOwner, logger, []() {}
    );
    ctrl::BoneParam param;
    param.mode = ctrl::BoneEditMode_PaintWeights;
    param.weightMode = ctrl::WeightPaint_Subtract;
    param.brush.radius = 100.0f;
    param.brush.hardness = 0.25f;
    param.brush.flow = 1.0f;
    mode.updateParam(param);
    mode.setPaintSelection({fixture.a, fixture.b});
    check(
        mode.weightState().kind == ctrl::bone::WeightState::Kind_SelectBone,
        "the mode asks for a bone before a canvas press"
    );

    core::CameraInfo camera;
    camera.reset(QSize(64, 64), 1.0, QSize(64, 64), QPoint(0, 0));
    core::AbstractCursor cursor;
    // Away from the skeleton (the bone runs along the diagonal here) but well
    // inside the 64x64 mesh; the 100px brush covers every vertex from here.
    const QPointF center(10.0, 50.0);
    QMouseEvent press(
        QEvent::MouseButtonPress, center, center, center, Qt::LeftButton, Qt::LeftButton,
        Qt::NoModifier
    );
    cursor.setMousePress(&press, camera);
    check(mode.updateCursor(camera, cursor), "the press reaches the weight mode");
    check(
        mode.weightState().kind == ctrl::bone::WeightState::Kind_Baked,
        "the press selects a bone and the mode reads the selected scope as Baked"
    );
    mode.flushPendingWork();

    QMouseEvent release(
        QEvent::MouseButtonRelease, center, center, center, Qt::LeftButton, Qt::NoButton,
        Qt::NoModifier
    );
    cursor.setMouseRelease(&release, camera);
    mode.updateCursor(camera, cursor);

    const auto* afterA = fixture.record(*fixture.a);
    const auto* afterB = fixture.record(*fixture.b);
    const auto* afterC = fixture.record(*fixture.c);
    check(afterA && !afterA->sameWeightsAs(beforeA), "the stroke changes the first selected layer");
    check(afterB && !afterB->sameWeightsAs(beforeB), "the stroke changes the second selected layer");
    check(afterC && afterC->sameWeightsAs(beforeC), "the stroke leaves the unselected layer alone");
    check(logger.logs.isEmpty(), "a legal stroke logs no refusal");
    const core::SkinWeights::NodeWeights paintedA = afterA ? *afterA : core::SkinWeights::NodeWeights();
    const core::SkinWeights::NodeWeights paintedB = afterB ? *afterB : core::SkinWeights::NodeWeights();

    fixture.project.commandStack().undo();
    check(
        fixture.record(*fixture.a)->sameWeightsAs(beforeA)
            && fixture.record(*fixture.b)->sameWeightsAs(beforeB)
            && fixture.record(*fixture.c)->sameWeightsAs(beforeC),
        "ONE undo restores both painted layers and leaves the rest alone"
    );
    fixture.project.commandStack().redo();
    check(
        fixture.record(*fixture.a)->sameWeightsAs(paintedA)
            && fixture.record(*fixture.b)->sameWeightsAs(paintedB),
        "redo reapplies the one stroke command"
    );
}

void testStrokeCommandAcrossLayers() {    Fixture fixture;
    const int boneId = fixture.bone->boneId();
    QString error;
    check(
        ctrl::bone::bakeBoneWeights(
            fixture.project, *fixture.owner, *fixture.key, *fixture.bone, false, &error
        ),
        "the stroke fixture is baked"
    );

    core::SkinWeights::NodeWeights beforeA = *fixture.record(*fixture.a);
    core::SkinWeights::NodeWeights beforeB = *fixture.record(*fixture.b);
    const core::SkinWeights::NodeWeights beforeC = *fixture.record(*fixture.c);
    core::SkinWeights::NodeWeights afterA = beforeA;
    core::SkinWeights::NodeWeights afterB = beforeB;
    afterA.bakedFor(boneId)->setWeight(0, 0.9f);
    afterB.bakedFor(boneId)->setWeight(1, 0.1f);

    auto* command = new ctrl::bone::AssignSkinWeightsCommand(
        fixture.project, *fixture.owner, {beforeA, beforeB}, {afterA, afterB},
        QStringLiteral("Paint bone weights")
    );
    fixture.project.commandStack().push(command);
    check(
        near(fixture.record(*fixture.a)->bakedFor(boneId)->weightAt(0), 0.9f)
            && near(fixture.record(*fixture.b)->bakedFor(boneId)->weightAt(1), 0.1f),
        "one command writes both selected layers"
    );

    fixture.project.commandStack().undo();
    check(
        fixture.record(*fixture.a)->sameWeightsAs(beforeA)
            && fixture.record(*fixture.b)->sameWeightsAs(beforeB),
        "one undo restores both layers"
    );
    fixture.project.commandStack().redo();
    check(
        near(fixture.record(*fixture.a)->bakedFor(boneId)->weightAt(0), 0.9f)
            && near(fixture.record(*fixture.b)->bakedFor(boneId)->weightAt(1), 0.1f),
        "one redo applies both layers again"
    );
    check(
        fixture.record(*fixture.c) && fixture.record(*fixture.c)->sameWeightsAs(beforeC),
        "the unselected layer is not touched by the stroke command"
    );
}

// A deliberately tiny live fixture for the multi-selection GUI probe: one rig
// owner with exactly two visible skinned children. The gate's own Fixture is
// richer (a nested rig, an outside sibling), which is right for the rules but
// makes the object tree long enough to navigate badly in AT-SPI.
bool saveLiveFixture(const QString& aPath) {
    NullAnimator animator;
    core::Project project(QString(), animator, nullptr);
    project.attribute().setImageSize(QSize(64, 64));
    project.attribute().setFrameRange(util::Range(0, 0));
    project.attribute().setFps(24);
    // The resource holder OWNS its top node (destroy() deletes it), so this one
    // must be heap-allocated; a stack node aborts the process at project teardown.
    auto* resource = new img::ResourceNode(QStringLiteral("weight-multiselect-art"));

    auto* root = new core::FolderNode(QStringLiteral("root"));
    project.objectTree().grabTopNode(root);
    auto* owner = new core::FolderNode(QStringLiteral("owner"));
    root->children().pushBack(owner);
    // LAYERS, not folders: a folder's ImageKey is an area mesh the influence
    // build sees but the renderer does not draw, which makes the live probe a
    // black canvas with no bone to select.
    auto* a = new core::LayerNode(QStringLiteral("a"), project.objectTree().shaderHolder());
    owner->children().pushBack(a);
    auto* b = new core::LayerNode(QStringLiteral("b"), project.objectTree().shaderHolder());
    owner->children().pushBack(b);

    auto* key = new core::BoneKey();
    auto* rootBone = new core::Bone2();
    key->data().topBones().push_back(rootBone);
    rootBone->updateWorldTransform();
    auto* bone = new core::Bone2();
    rootBone->children().pushBack(bone);
    bone->setWorldPos(QVector2D(0.0f, 1.0f), rootBone);
    bone->setRange(0, QVector2D(1.0f, 1.0f));
    bone->setRange(1, QVector2D(1.0f, 1.0f));
    bone->setShape(makeShape(QVector2D(0.0f, 0.0f), QVector2D(64.0f, 64.0f)));
    bone->updateWorldTransform();
    owner->timeLine()->adoptKey(core::TimeKeyType_Bone, 0, key);

    fillSolidResource(*resource, QSize(64, 64));
    project.resourceHolder().pushImageTree(*resource, QStringLiteral("weight_multiselect.png"));
    for (core::ObjectNode* node : {a, b}) {
        auto* image = new core::ImageKey();
        image->setImage(resource->handle());
        image->resetGridMesh(16);
        node->timeLine()->adoptKey(core::TimeKeyType_Image, 0, image);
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

} // namespace

XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

// THE FIRST STROKE ON A LIVE BONE BAKES IT. The researched tools do not prompt:
// Blender creates the vertex group when the first weight is painted and 3ds Max's
// Skin paints explicit weights over the envelope. This drives the real mode with no
// explicit Bake: the press must select its bone, bake the SCOPED set, and paint -
// as two visible edits (the paint on top of the bake), never a refusal.
void testAutoBakeOnStroke() {
    Fixture fixture;
    check(
        fixture.state().kind == ctrl::bone::WeightState::Kind_Envelope,
        "the auto-bake fixture starts on the live envelope"
    );
    check(!fixture.record(*fixture.a) && !fixture.record(*fixture.b),
          "and has no authored records yet");

    ctrl::bone::Target target;
    target.node = fixture.owner;
    target.mtx = QMatrix4x4();
    target.invMtx = QMatrix4x4();
    ctrl::bone::KeyOwner keyOwner;
    keyOwner.key = fixture.key;
    keyOwner.ownsKey = false;

    TestLogger logger;
    ctrl::bone::PaintWeightsMode mode(
        fixture.project, target, keyOwner, logger, []() {}
    );
    ctrl::BoneParam param;
    param.mode = ctrl::BoneEditMode_PaintWeights;
    param.weightMode = ctrl::WeightPaint_Subtract;
    param.brush.radius = 100.0f;
    param.brush.hardness = 0.25f;
    param.brush.flow = 1.0f;
    mode.updateParam(param);
    mode.setPaintSelection({fixture.a, fixture.b});

    core::CameraInfo camera;
    camera.reset(QSize(64, 64), 1.0, QSize(64, 64), QPoint(0, 0));
    core::AbstractCursor cursor;
    const QPointF center(10.0, 50.0);
    QMouseEvent press(
        QEvent::MouseButtonPress, center, center, center, Qt::LeftButton, Qt::LeftButton,
        Qt::NoModifier
    );
    cursor.setMousePress(&press, camera);
    check(mode.updateCursor(camera, cursor), "the press reaches the weight mode");
    check(
        mode.weightState().kind == ctrl::bone::WeightState::Kind_Baked,
        "the press bakes the selected layers instead of refusing the stroke"
    );
    check(
        fixture.record(*fixture.a) && fixture.record(*fixture.b) && !fixture.record(*fixture.c),
        "the automatic bake writes the selected scope and leaves the unselected layer live"
    );
    check(logger.logs.isEmpty(), "the automatic bake logs no refusal");
    mode.flushPendingWork();

    QMouseEvent release(
        QEvent::MouseButtonRelease, center, center, center, Qt::LeftButton, Qt::NoButton,
        Qt::NoModifier
    );
    cursor.setMouseRelease(&release, camera);
    mode.updateCursor(camera, cursor);

    const core::SkinWeights::NodeWeights paintedA = *fixture.record(*fixture.a);
    const core::SkinWeights::NodeWeights paintedB = *fixture.record(*fixture.b);

    // The stack: the paint on top, the bake under it. One undo takes the paint
    // off but the baked field stays; the next removes the bake itself.
    fixture.project.commandStack().undo();
    const auto* bakedA = fixture.record(*fixture.a);
    const auto* bakedB = fixture.record(*fixture.b);
    check(bakedA && bakedB,
          "one undo takes the paint off and leaves the baked field in place");
    check(bakedA && !bakedA->sameWeightsAs(paintedA)
              && bakedB && !bakedB->sameWeightsAs(paintedB),
          "and the field it leaves is the envelope's, not the painted one");
    check(
        mode.weightState().kind == ctrl::bone::WeightState::Kind_Baked,
        "the selected scope still reads Baked after the paint is undone"
    );
    fixture.project.commandStack().undo();
    check(
        !fixture.record(*fixture.a) && !fixture.record(*fixture.b) && !fixture.record(*fixture.c),
        "the second undo removes the bake and returns the layers to Envelope"
    );
    check(
        mode.weightState().kind == ctrl::bone::WeightState::Kind_Envelope,
        "and the selected scope reads Envelope again"
    );
    fixture.project.commandStack().redo();
    fixture.project.commandStack().redo();
    check(
        fixture.record(*fixture.a) && fixture.record(*fixture.a)->sameWeightsAs(paintedA)
            && fixture.record(*fixture.b) && fixture.record(*fixture.b)->sameWeightsAs(paintedB),
        "redo restores the bake and the paint exactly"
    );
}

class TestWeightSelection : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        if (!setUpTestGl())
            QFAIL("no GL context could be created");
    }

    void targetSet() { testTargetSet(); }
    void scopedBake() { testScopedBake(); }
    void scopedFieldActions() { testScopedFieldActions(); }
    void selectionPlumbing() { testSelectionPlumbing(); }
    void scopedStroke() { testScopedStroke(); }
    void strokeCommandAcrossLayers() { testStrokeCommandAcrossLayers(); }
    void autoBakeOnStroke() { testAutoBakeOnStroke(); }
};

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    // The developer fixture writer is a tool mode, not a case: keep its old
    // meaning (and its GL context) and hand every other argument to Qt Test.
    for (int i = 1; i + 1 < argc; ++i) {
        if (QString::fromLocal8Bit(argv[i]) != QStringLiteral("--save-fixture"))
            continue;
        if (!setUpTestGl())
            return 1;
        return saveLiveFixture(QString::fromLocal8Bit(argv[i + 1])) ? 0 : 1;
    }
    TestWeightSelection test;
    return QTest::qExec(&test, argc, argv);
}
#include "weight_selection.moc"
