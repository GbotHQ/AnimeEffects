// The FFD tool's target set, headless:
//
//   * one selected layer keeps the old rule - a selected folder stands for every
//     layer under it;
//   * a multi-selection deforms the union of the selected subtrees, and a
//     selected node inside another selected node is not targeted twice;
//   * a selected layer without an FFD mesh is skipped, and a selection with no
//     mesh at all has no target;
//   * the set survives a frame and a key reset, and a tree restructure drops the
//     raw roots until the tree re-announces the surviving selection;
//   * a stroke across two selected layers is ONE command (one undo removes both
//     keys), and it keeps painting across a frame boundary and across the tree's
//     row rebuild re-announcing the SAME selection - neither the editor's own
//     key event nor an unchanged selection may restart the mode mid-stroke.
//
// The stroke is real: it goes through the FFD transform-feedback shaders and
// the same Driver path the window uses, not a second implementation.
//
// harness: Qt Test (QTEST_MAIN: an QOpenGLWidget supplies the GL context the FFD
// shaders and the transform-feedback draw need; the old main is initTestCase).
// Two slots, one per numbered contract group; each builds its own document.
#include <QApplication>
#include <QTest>
#include <QJsonObject>
#include <QMouseEvent>
#include <QOpenGLWidget>
#include <QOpenGLVersionFunctionsFactory>
#include <QOpenGLVertexArrayObject>
#include <QSurfaceFormat>
#include <QVector>
#include <cmath>
#include <cstdio>
#include <vector>
#include "XCAssert.h"
#include "cmnd/Stack.h"
#include "core/AbstractCursor.h"
#include "core/CameraInfo.h"
#include "core/FFDKey.h"
#include "core/FolderNode.h"
#include "core/ImageKey.h"
#include "core/ObjectTreeEvent.h"
#include "core/Project.h"
#include "core/TimeLine.h"
#include "ctrl/Driver.h"
#include "ctrl/DriverResources.h"
#include "ctrl/FFDParam.h"
#include "ctrl/GraphicStyle.h"
#include "ctrl/UILogger.h"
#include "gl/Global.h"
#include "img/ResourceNode.h"
#include "gui/AudioPlaybackWidget.h"

// Project.cpp references this GUI entry point; this gate never loads a .aemus.

namespace {

// Non-fatal, like the old reporter: a target-set check does not stop the next.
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

void fillSolidResource(img::ResourceNode& aResource, const QSize& aSize) {
    const size_t bytes = size_t(aSize.width()) * aSize.height() * 4;
    uint8* pixels = new uint8[bytes];
    std::fill(pixels, pixels + bytes, uint8(255));
    aResource.updateHandle(XCMemBlock(pixels, bytes), QRect(QPoint(0, 0), aSize));
}

// A document with one folder holding two mesh-bearing layers, a third layer
// outside the folder, and a layer with no area key at all.
struct Fixture {
    NullAnimator animator;
    core::Project project;
    img::ResourceNode resource;
    core::FolderNode* root = nullptr;
    core::FolderNode* group = nullptr;
    core::FolderNode* a = nullptr;
    core::FolderNode* b = nullptr;
    core::FolderNode* c = nullptr;
    core::FolderNode* noMesh = nullptr;

    Fixture(): project(QString(), animator, nullptr), resource(QStringLiteral("ffd-selection-art")) {
        root = new core::FolderNode(QStringLiteral("root"));
        project.objectTree().grabTopNode(root);

        group = new core::FolderNode(QStringLiteral("group"));
        root->children().pushBack(group);
        a = new core::FolderNode(QStringLiteral("a"));
        group->children().pushBack(a);
        b = new core::FolderNode(QStringLiteral("b"));
        group->children().pushBack(b);
        c = new core::FolderNode(QStringLiteral("c"));
        root->children().pushBack(c);
        noMesh = new core::FolderNode(QStringLiteral("no-mesh"));
        root->children().pushBack(noMesh);

        fillSolidResource(resource, QSize(64, 64));
        addImage(*a);
        addImage(*b);
        addImage(*c);
    }

    void addImage(core::ObjectNode& aNode) {
        auto* image = new core::ImageKey();
        image->setImage(resource.handle());
        image->resetGridMesh(16);
        aNode.timeLine()->adoptKey(core::TimeKeyType_Image, 0, image);
    }

    core::FFDKey* ffdKey(core::ObjectNode& aNode) const {
        const core::TimeLine::MapType& map = aNode.timeLine()->map(core::TimeKeyType_FFD);
        return map.contains(0) ? static_cast<core::FFDKey*>(map.value(0)) : nullptr;
    }

    // The positions the AREA mesh has at the current frame: the FFD key's
    // starting value. Captured before a stroke, so "did anything move" compares
    // against the real mesh, not against a second read of the key.
    QVector<gl::Vector3> areaPositions(core::ObjectNode& aNode) const {
        QVector<gl::Vector3> positions;
        const core::LayerMesh* mesh = aNode.timeLine()->current().ffdMesh();
        if (!mesh)
            return positions;
        for (int i = 0; i < mesh->vertexCount(); ++i)
            positions.push_back(mesh->positions()[i]);
        return positions;
    }
};

bool targetNodesAre(ctrl::Driver& aDriver, std::initializer_list<core::ObjectNode*> aExpected) {
    const QVector<core::ObjectNode*> actual = aDriver.ffdEditor()->targetNodes();
    if (actual.size() != int(aExpected.size()))
        return false;
    int i = 0;
    for (core::ObjectNode* node : aExpected) {
        if (actual[i++] != node)
            return false;
    }
    return true;
}

QPointF toPointF(const QVector2D& aPoint) { return QPointF(aPoint.x(), aPoint.y()); }

void sendPress(
    ctrl::Driver& aDriver, core::AbstractCursor& aCursor, const core::CameraInfo& aCamera,
    const QPointF& aPos, Qt::KeyboardModifiers aModifiers = Qt::NoModifier
) {
    QMouseEvent event(
        QEvent::MouseButtonPress, aPos, aPos, aPos, Qt::LeftButton, Qt::LeftButton, aModifiers
    );
    aCursor.setMousePress(&event, aCamera);
    aDriver.updateCursor(aCursor, aCamera);
}

void sendMove(
    ctrl::Driver& aDriver, core::AbstractCursor& aCursor, const core::CameraInfo& aCamera,
    const QPointF& aPos, Qt::KeyboardModifiers aModifiers = Qt::NoModifier
) {
    QMouseEvent event(
        QEvent::MouseMove, aPos, aPos, aPos, Qt::NoButton, Qt::LeftButton, aModifiers
    );
    aCursor.setMouseMove(&event, aCamera);
    aDriver.updateCursor(aCursor, aCamera);
}

void sendRelease(
    ctrl::Driver& aDriver, core::AbstractCursor& aCursor, const core::CameraInfo& aCamera,
    const QPointF& aPos, Qt::KeyboardModifiers aModifiers = Qt::NoModifier
) {
    QMouseEvent event(
        QEvent::MouseButtonRelease, aPos, aPos, aPos, Qt::LeftButton, Qt::NoButton, aModifiers
    );
    aCursor.setMouseRelease(&event, aCamera);
    aDriver.updateCursor(aCursor, aCamera);
    aDriver.frameTick();
}

void clickAt(
    ctrl::Driver& aDriver, core::AbstractCursor& aCursor, const core::CameraInfo& aCamera,
    const QPointF& aPos, Qt::KeyboardModifiers aModifiers = Qt::NoModifier
) {
    sendPress(aDriver, aCursor, aCamera, aPos, aModifiers);
    sendRelease(aDriver, aCursor, aCamera, aPos, aModifiers);
}

int seedSpike(
    Fixture& aFixture, core::ObjectNode& aNode, const QVector2D& aNear, float aOffsetX,
    QVector<gl::Vector3>& aSeeded
) {
    const QVector<gl::Vector3> rest = aFixture.areaPositions(aNode);
    XC_ASSERT(rest.size() > 4);
    int spike = -1;
    float best = 1.0e30f;
    for (int i = 0; i < rest.size(); ++i) {
        const float d = (rest[i].pos2D() - aNear).lengthSquared();
        if (d < best) {
            best = d;
            spike = i;
        }
    }
    aSeeded = rest;
    aSeeded[spike].x += aOffsetX;
    auto* key = new core::FFDKey();
    key->data().allocAndWrite(aSeeded.data(), aSeeded.size());
    key->data().easing(0) = util::Easing::defaultParam();
    // The key belongs to the layer's area key (as a real PushKey does); without the
    // parent link KeyOwner::getParentMesh warns with a modal dialog instead of using
    // the layer mesh.
    core::TimeKey* parent = aNode.timeLine()->current().ffdMeshParent();
    XC_PTR_ASSERT(parent);
    parent->children().pushBack(key);
    check(aNode.timeLine()->adoptKey(core::TimeKeyType_FFD, 0, key),
          "the fixture's seeded FFD key is adopted at frame 0");
    return spike;
}

int farthestVertex(const QVector<gl::Vector3>& aPositions, const QVector2D& aFrom) {
    int far = 0;
    float best = -1.0f;
    for (int i = 0; i < aPositions.size(); ++i) {
        const float d = (aPositions[i].pos2D() - aFrom).lengthSquared();
        if (d > best) {
            best = d;
            far = i;
        }
    }
    return far;
}

bool samePosition(const gl::Vector3& aLhs, const gl::Vector3& aRhs, float aEps = 1.0e-3f) {
    return (aLhs - aRhs).pos().length() <= aEps;
}

void testTargetSet() {
    Fixture fixture;
    TestLogger logger;
    NullStyle style;
    ctrl::DriverResources resources;
    ctrl::Driver driver(fixture.project, resources, style, logger);

    driver.setTool(ctrl::ToolType_FFD);
    check(driver.ffdEditor() != nullptr, "the FFD tool owns an FFD editor");
    // The area meshes reach the expansion through the blend; the editor's target
    // scan reads the CURRENT frame, exactly as the tool does in the window.
    driver.updateFrame();

    driver.setSelection(nullptr, {fixture.a});
    check(targetNodesAre(driver, {fixture.a}), "one selected layer is the target");

    driver.setSelection(fixture.group, {fixture.group});
    check(
        targetNodesAre(driver, {fixture.a, fixture.b}),
        "a selected folder stands for the layers under it"
    );

    driver.setSelection(nullptr, {fixture.a, fixture.b});
    check(
        targetNodesAre(driver, {fixture.a, fixture.b}),
        "a multi-selection targets every selected layer"
    );

    driver.setSelection(nullptr, {fixture.group, fixture.b});
    check(
        targetNodesAre(driver, {fixture.a, fixture.b}),
        "a selected node inside another selected node is not targeted twice"
    );

    driver.setSelection(nullptr, {fixture.a, fixture.c});
    check(
        targetNodesAre(driver, {fixture.a, fixture.c}),
        "layers from different folders are both targeted, in document order"
    );

    driver.setSelection(nullptr, {fixture.a, fixture.noMesh});
    check(
        targetNodesAre(driver, {fixture.a}),
        "a selected layer without a mesh is skipped, not fatal"
    );

    driver.setSelection(nullptr, {fixture.noMesh});
    check(
        driver.ffdEditor()->targetNodes().isEmpty(),
        "a selection with no mesh at all has no target"
    );
    check(!logger.logs.isEmpty(), "and the editor says why");

    driver.setSelection(nullptr, {fixture.a, fixture.b});
    check(targetNodesAre(driver, {fixture.a, fixture.b}), "the targets are back after a refusal");

    driver.updateFrame();
    check(
        targetNodesAre(driver, {fixture.a, fixture.b}),
        "a frame reset re-walks the same selection, it does not narrow it"
    );

    core::TimeLineEvent keyEvent;
    keyEvent.setType(core::TimeLineEvent::Type_ChangeKeyValue);
    driver.updateKey(keyEvent, false);
    check(
        targetNodesAre(driver, {fixture.a, fixture.b}),
        "a key reset keeps the multi-selection"
    );

    // A restructure may have deleted a root; the raw pointers must not be walked.
    // The tree re-announces the surviving selection after its rebuild.
    core::ObjectTreeEvent treeEvent(fixture.project);
    treeEvent.setType(core::ObjectTreeEvent::Type_Add);
    driver.updateTree(treeEvent, false);
    check(
        driver.ffdEditor()->targetNodes().isEmpty(),
        "a tree restructure drops the target set before it can walk stale roots"
    );
    driver.setSelection(nullptr, {fixture.a, fixture.b});
    check(
        targetNodesAre(driver, {fixture.a, fixture.b}),
        "the re-announced selection rebuilds the targets"
    );

    // THE COMMON ORDER: select the layers, THEN pick the tool. A tool switch must
    // read the stored selection, because a multi-selection's representative is
    // null and the old setTool path would have had no target at all.
    driver.setTool(ctrl::ToolType_SRT);
    driver.setSelection(nullptr, {fixture.a, fixture.b});
    driver.setTool(ctrl::ToolType_FFD);
    check(
        targetNodesAre(driver, {fixture.a, fixture.b}),
        "switching to FFD keeps a multi-selection made under another tool"
    );

    driver.setTool(ctrl::ToolType_SRT);
    driver.setSelection(fixture.a, {fixture.a});
    driver.setTool(ctrl::ToolType_FFD);
    check(
        targetNodesAre(driver, {fixture.a}),
        "switching to FFD with one selected layer targets that layer"
    );
}

void testMultiTargetStroke() {
    Fixture fixture;
    TestLogger logger;
    NullStyle style;
    ctrl::DriverResources resources;
    ctrl::Driver driver(fixture.project, resources, style, logger);

    // THE WINDOW'S WIRING, not a shortcut: DriverHolder forwards the project's
    // timeline events into Driver::updateKey, which is the path that can reset
    // the editing mode. Without this the gate would never exercise its own
    // command's event.
    auto timeKeySlot = fixture.project.onTimeLineModified.connect(
        [&driver](core::TimeLineEvent& aEvent, bool aUndo) { driver.updateKey(aEvent, aUndo); }
    );
    (void)timeKeySlot;

    driver.setTool(ctrl::ToolType_FFD);
    driver.updateFrame();

    ctrl::FFDParam param;
    param.type = ctrl::FFDParam::Type_Pencil;
    param.blur = 0.0f;
    param.brush.radius = 100.0f;
    param.brush.hardness = 0.5f;
    param.brush.flow = 1.0f;
    param.brush.spacing = 0.125f;
    param.brush.pressureFlow = false;
    driver.updateParam(param);

    driver.setSelection(nullptr, {fixture.a, fixture.b});
    check(
        targetNodesAre(driver, {fixture.a, fixture.b}),
        "the stroke starts on both selected layers"
    );

    const QVector<gl::Vector3> beforeA = fixture.areaPositions(*fixture.a);
    const QVector<gl::Vector3> beforeB = fixture.areaPositions(*fixture.b);
    check(beforeA.size() > 0 && beforeB.size() > 0, "the fixture layers have grid vertices");

    core::CameraInfo camera;
    camera.reset(QSize(64, 64), 1.0, QSize(64, 64), QPoint(0, 0));
    core::AbstractCursor cursor;

    const QPointF from(10.0, 50.0);
    QMouseEvent press(
        QEvent::MouseButtonPress, from, from, from, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier
    );
    cursor.setMousePress(&press, camera);
    driver.updateCursor(cursor, camera);
    // THE PRESS'S FRAME: the stamp becomes a command here, and its timeline event
    // must not recreate the editor that is draining the queue.
    driver.frameTick();

    // The key push rebuilt the tree's rows, so MainWindow re-announced the SAME
    // selection. An unchanged selection is not a new scope: restarting the
    // editor here would drop the stroke before the drag samples arrive.
    driver.setSelection(nullptr, {fixture.a, fixture.b});

    const QPointF mid(30.0, 50.0);
    QMouseEvent move1(
        QEvent::MouseMove, mid, mid, mid, Qt::NoButton, Qt::LeftButton, Qt::NoModifier
    );
    cursor.setMouseMove(&move1, camera);
    driver.updateCursor(cursor, camera);
    driver.frameTick();

    // A SECOND FRAME of the same stroke: a mode that was reset by its own key
    // event is Idle now and ignores this move, which is what the moved-vertex
    // checks below would catch.
    const QPointF to(50.0, 50.0);
    QMouseEvent move2(
        QEvent::MouseMove, to, to, to, Qt::NoButton, Qt::LeftButton, Qt::NoModifier
    );
    cursor.setMouseMove(&move2, camera);
    driver.updateCursor(cursor, camera);
    // NO FRAME HERE, on purpose: the last drag's stamps are still queued when the
    // release arrives (the live window paints on its own schedule). The release must
    // land them in the OPEN command; clearing it first gave them no command and the
    // next frame opened a second one (measured 2026-11-23: 48 stamps then 1, and one
    // undo reverted only the fragment). The frame below is the paint that follows the
    // release.

    QMouseEvent release(
        QEvent::MouseButtonRelease, to, to, to, Qt::LeftButton, Qt::NoButton, Qt::NoModifier
    );
    cursor.setMouseRelease(&release, camera);
    driver.updateCursor(cursor, camera);
    // AND THE FRAME AFTER THE RELEASE. The move above left stamps in the queue; if
    // the release clears the open command before the drain, this tick opens a SECOND
    // command with them and the ONE-undo check below fails. The live window always
    // paints after a release, so this line is the ordering the artist's hand produces
    // (measured 2026-11-23: every live brush stroke was two commands, and one undo
    // reverted only the queued fragment).
    driver.frameTick();

    core::FFDKey* keyA = fixture.ffdKey(*fixture.a);
    core::FFDKey* keyB = fixture.ffdKey(*fixture.b);
    check(keyA != nullptr && keyB != nullptr, "the stroke keys both selected layers");
    check(fixture.ffdKey(*fixture.c) == nullptr, "and leaves the unselected layer unkeyed");

    const auto moved = [](const QVector<gl::Vector3>& aBefore, const core::FFDKey* aKey) {
        if (!aKey || aKey->data().count() != aBefore.size())
            return false;
        for (int i = 0; i < aBefore.size(); ++i) {
            if ((aBefore[i] - aKey->data().positions()[i]).pos2D().lengthSquared() > 1.0e-6f)
                return true;
        }
        return false;
    };
    check(moved(beforeA, keyA), "the first selected layer's mesh is deformed");
    check(moved(beforeB, keyB), "the second selected layer's mesh is deformed");

    // ONE undo: the stroke is one macro with a PushKey per target. If the editor
    // was reset by its own first frame, the later stamp becomes a second
    // ChangeKeyValue command and this undo leaves the keys behind.
    fixture.project.commandStack().undo();
    check(
        fixture.ffdKey(*fixture.a) == nullptr && fixture.ffdKey(*fixture.b) == nullptr,
        "ONE undo removes both stroke keys"
    );
    check(
        driver.ffdEditor()->targetNodes().size() == 2,
        "the target set survives the stroke's undo"
    );

    fixture.project.commandStack().redo();
    check(
        fixture.ffdKey(*fixture.a) != nullptr && fixture.ffdKey(*fixture.b) != nullptr,
        "redo restores both keys"
    );
    check(
        moved(beforeA, fixture.ffdKey(*fixture.a))
            && moved(beforeB, fixture.ffdKey(*fixture.b)),
        "redo restores the deformed positions, not the starting mesh"
    );
}

// THE SMOOTH BRUSH: one neighbour-average relaxation pass per stamp over the deformation
// OFFSET field (not the rest positions), weighted by the shared brush falloff and the
// stamp's amount (shared Flow, labelled Strength). It must never create a new displacement
// or undo the deformation (that is Erase), and one undo must return the seeded key exactly.
void testSmoothBrush() {
    Fixture fixture;
    TestLogger logger;
    NullStyle style;
    ctrl::DriverResources resources;
    ctrl::Driver driver(fixture.project, resources, style, logger);
    auto timeKeySlot = fixture.project.onTimeLineModified.connect(
        [&driver](core::TimeLineEvent& aEvent, bool aUndo) { driver.updateKey(aEvent, aUndo); }
    );
    (void)timeKeySlot;

    driver.setTool(ctrl::ToolType_FFD);
    driver.updateFrame();
    driver.setSelection(nullptr, {fixture.a});

    QVector<gl::Vector3> seeded;
    const int spike = seedSpike(fixture, *fixture.a, QVector2D(32.0f, 32.0f), 10.0f, seeded);
    driver.updateFrame();

    const QVector<gl::Vector3> rest = fixture.areaPositions(*fixture.a);
    const QVector2D spikeWorld = seeded[spike].pos2D();
    const int far = farthestVertex(rest, spikeWorld);

    core::CameraInfo camera;
    camera.reset(QSize(64, 64), 1.0, QSize(64, 64), QPoint(0, 0));
    core::AbstractCursor cursor;

    ctrl::FFDParam param;
    param.type = ctrl::FFDParam::Type_Smooth;
    param.brush.radius = 30.0f;
    param.brush.hardness = 0.5f;
    param.brush.flow = 0.5f;
    param.brush.spacing = 0.125f;
    param.brush.pressureFlow = false;
    driver.updateParam(param);

    clickAt(driver, cursor, camera, toPointF(spikeWorld));

    core::FFDKey* key = fixture.ffdKey(*fixture.a);
    check(key != nullptr, "the smooth press keeps the key at frame 0");
    const auto offsetFromRest = [&](int aIndex) {
        const gl::Vector3 d = key->data().positions()[aIndex] - rest[aIndex];
        return QVector2D(d.x, d.y);
    };
    check(
        (offsetFromRest(spike) - QVector2D(5.0f, 0.0f)).length() < 1.0e-3f,
        QStringLiteral("one 50% Strength stamp halves the 10px spike (got %1, %2)")
            .arg(offsetFromRest(spike).x()).arg(offsetFromRest(spike).y())
            .toUtf8().constData()
    );

    // The neighbours receive part of the spike: this is a diffusion of the deformation
    // field, not an erase toward zero everywhere.
    float neighbourGain = 0.0f;
    for (int i = 0; i < rest.size(); ++i) {
        if (i == spike)
            continue;
        if ((seeded[i].pos2D() - spikeWorld).length() < param.brush.radius)
            neighbourGain = std::max(neighbourGain, offsetFromRest(i).x());
    }
    check(neighbourGain > 0.05f,
          QStringLiteral("neighbours receive deformation from the spike (max %1)").arg(neighbourGain)
              .toUtf8().constData());
    check(samePosition(key->data().positions()[far], seeded[far]),
          "vertices outside the brush are untouched");

    // ONE undo restores the seeded key exactly (this was an edit of an EXISTING key).
    fixture.project.commandStack().undo();
    key = fixture.ffdKey(*fixture.a);
    bool restored = key != nullptr && key->data().count() == seeded.size();
    if (restored) {
        for (int i = 0; i < seeded.size(); ++i) {
            if (!samePosition(key->data().positions()[i], seeded[i])) {
                restored = false;
                break;
            }
        }
    }
    check(restored, "one undo restores the seeded key vertex-for-vertex");

    fixture.project.commandStack().redo();
    key = fixture.ffdKey(*fixture.a);
    check(key != nullptr && (offsetFromRest(spike) - QVector2D(5.0f, 0.0f)).length() < 1.0e-3f,
          "redo brings the smoothed positions back");

    // Repeated stamps are the iterations: a second 50% pass at the new spike position
    // keeps relaxing the spike (not exactly half: its neighbours now carry some of
    // the diffused deformation too).
    const QVector2D spikeAfter = rest[spike].pos2D() + offsetFromRest(spike);
    clickAt(driver, cursor, camera, toPointF(spikeAfter));
    key = fixture.ffdKey(*fixture.a);
    check(
        offsetFromRest(spike).length() < 4.0f
            && offsetFromRest(spike).length() > 1.0f,
        QStringLiteral("a second pass relaxes the offset further (got %1,%2)")
            .arg(offsetFromRest(spike).x()).arg(offsetFromRest(spike).y())
            .toUtf8().constData()
    );
}

// Hardness must shape the smooth brush like every other brush: at 100% the flat core
// reaches the rim, at 0% the smoothstep band starts at the centre. Also pins the Shift
// override on Deform mesh (and its press-time latch).
void testSmoothFalloffAndShift() {
    core::CameraInfo camera;
    camera.reset(QSize(64, 64), 1.0, QSize(64, 64), QPoint(0, 0));

    const auto spikeAfterPress = [&](float aHardness) {
        Fixture fixture;
        TestLogger logger;
        NullStyle style;
        ctrl::DriverResources resources;
        ctrl::Driver driver(fixture.project, resources, style, logger);
        driver.setTool(ctrl::ToolType_FFD);
        driver.updateFrame();
        driver.setSelection(nullptr, {fixture.a});
        QVector<gl::Vector3> seeded;
        const int spike = seedSpike(fixture, *fixture.a, QVector2D(32.0f, 32.0f), 10.0f, seeded);
        driver.updateFrame();

        ctrl::FFDParam param;
        param.type = ctrl::FFDParam::Type_Smooth;
        param.brush.radius = 30.0f;
        param.brush.hardness = aHardness;
        param.brush.flow = 1.0f;
        param.brush.spacing = 0.125f;
        param.brush.pressureFlow = false;
        driver.updateParam(param);

        core::AbstractCursor cursor;
        const QVector2D center = seeded[spike].pos2D() + QVector2D(0.75f * 30.0f, 0.0f);
        clickAt(driver, cursor, camera, toPointF(center));
        core::FFDKey* key = fixture.ffdKey(*fixture.a);
        const QVector<gl::Vector3> rest = fixture.areaPositions(*fixture.a);
        if (!key || key->data().count() != seeded.size())
            return QVector2D(999.0f, 999.0f);
        const gl::Vector3 d = key->data().positions()[spike] - rest[spike];
        return QVector2D(d.x, d.y);
    };

    // At 0.75 * radius: hard edge (falloff 1) removes the whole 10px spike; a fully
    // feathered edge (hardness 0) has smoothstep(0.25) = 0.15625, so 8.4375px remains.
    const QVector2D hardAtEdge = spikeAfterPress(1.0f);
    const QVector2D softAtEdge = spikeAfterPress(0.0f);
    check(hardAtEdge.length() < 2.0e-3f,
          QStringLiteral("hardness 100% at 0.75r is full strength (offset %1)").arg(hardAtEdge.x())
              .toUtf8().constData());
    check((softAtEdge - QVector2D(8.4375f, 0.0f)).length() < 0.05f,
          QStringLiteral("hardness 0% at 0.75r leaves 8.4375px (offset %1)").arg(softAtEdge.x())
              .toUtf8().constData());

    // SHIFT OVERRIDE on Deform mesh (Pencil): the same single press smooths exactly like
    // Smooth mode, and releasing Shift on the later drag keeps the press-time decision.
    Fixture fixture;
    TestLogger logger;
    NullStyle style;
    ctrl::DriverResources resources;
    ctrl::Driver driver(fixture.project, resources, style, logger);
    auto timeKeySlot = fixture.project.onTimeLineModified.connect(
        [&driver](core::TimeLineEvent& aEvent, bool aUndo) { driver.updateKey(aEvent, aUndo); }
    );
    (void)timeKeySlot;
    driver.setTool(ctrl::ToolType_FFD);
    driver.updateFrame();
    driver.setSelection(nullptr, {fixture.a});
    QVector<gl::Vector3> seeded;
    const int spike = seedSpike(fixture, *fixture.a, QVector2D(32.0f, 32.0f), 10.0f, seeded);
    driver.updateFrame();
    const QVector<gl::Vector3> rest = fixture.areaPositions(*fixture.a);
    const QVector2D spikeWorld = seeded[spike].pos2D();
    const int far = farthestVertex(rest, spikeWorld);

    ctrl::FFDParam param;
    param.type = ctrl::FFDParam::Type_Pencil;
    param.blur = 0.0f;
    param.brush.radius = 30.0f;
    param.brush.hardness = 0.5f;
    param.brush.flow = 0.5f;
    param.brush.spacing = 0.125f;
    param.brush.pressureFlow = false;
    driver.updateParam(param);

    core::AbstractCursor cursor;
    clickAt(driver, cursor, camera, toPointF(spikeWorld), Qt::ShiftModifier);
    core::FFDKey* key = fixture.ffdKey(*fixture.a);
    const auto spikeOffset = [&]() {
        const gl::Vector3 d = key->data().positions()[spike] - rest[spike];
        return QVector2D(d.x, d.y);
    };
    check((spikeOffset() - QVector2D(5.0f, 0.0f)).length() < 1.0e-3f,
          QStringLiteral("Shift+press in Deform mesh runs the Smooth pass (offset %1)").arg(spikeOffset().x())
              .toUtf8().constData());

    // Undo back to the spike, then press with Shift and DRAG WITHOUT Shift. If the
    // decision was not latched at the press, the drag stamps would be Deform stamps and
    // would displace the far endpoint much more than the tiny diffusion the Smooth
    // pass can carry along the path. A plain drag on the same seeded key is the control.
    fixture.project.commandStack().undo();
    key = fixture.ffdKey(*fixture.a);
    const QPointF farPos = toPointF(rest[far].pos2D());
    sendPress(driver, cursor, camera, toPointF(spikeWorld), Qt::ShiftModifier);
    sendMove(driver, cursor, camera, farPos, Qt::NoModifier);
    sendRelease(driver, cursor, camera, farPos, Qt::NoModifier);
    key = fixture.ffdKey(*fixture.a);
    const gl::Vector3 farDelta = key->data().positions()[far] - rest[far];
    const float latchedFar = farDelta.pos().length();
    check(latchedFar < 1.0f,
          QStringLiteral("Shift latched at the press: the far endpoint is not deformed (delta %1,%2)")
              .arg(farDelta.x).arg(farDelta.y).toUtf8().constData());
    const gl::Vector3 spikeDelta = key->data().positions()[spike] - rest[spike];
    check(spikeDelta.x < 9.5f, "the latched drag still smooths the spike");

    fixture.project.commandStack().undo();
    key = fixture.ffdKey(*fixture.a);
    sendPress(driver, cursor, camera, toPointF(spikeWorld));
    sendMove(driver, cursor, camera, farPos);
    sendRelease(driver, cursor, camera, farPos);
    key = fixture.ffdKey(*fixture.a);
    const float plainFar = (key->data().positions()[far] - rest[far]).pos().length();
    check(plainFar > 5.0f && plainFar > latchedFar * 10.0f,
          QStringLiteral("the control drag without Shift deforms the endpoint (delta %1 vs latched %2)")
              .arg(plainFar).arg(latchedFar).toUtf8().constData());
}

} // namespace

XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

class TestFfdSelection : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void targetSetFromSelection() { testTargetSet(); }
    void oneCommandAcrossTwoLayers() { testMultiTargetStroke(); }
    void smoothBrush() { testSmoothBrush(); }
    void smoothFalloffAndShift() { testSmoothFalloffAndShift(); }
    void cleanupTestCase();

private:
    std::unique_ptr<QOpenGLWidget> mWidget;
    QOpenGLVertexArrayObject mDefaultVao;
};

void TestFfdSelection::initTestCase() {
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
    QVERIFY2(funcs && funcs->initializeOpenGLFunctions(), "the core-profile functions initialise");
    gl::Global::setContext(*mWidget);
    gl::Global::setFunctions(*funcs);

    // A core profile has no default vertex array object; the FFD task's
    // transform-feedback draw sets attribute arrays, which is invalid without
    // one. The application always draws inside QOpenGLWidget's own VAO, so this
    // is the harness restoring that context state, not a production path.
    mDefaultVao.create();
    mDefaultVao.bind();
}

void TestFfdSelection::cleanupTestCase() {
    mWidget->makeCurrent();
    mDefaultVao.destroy();
    mWidget.reset();
}

QTEST_MAIN(TestFfdSelection)
#include "ffd_selection.moc"
