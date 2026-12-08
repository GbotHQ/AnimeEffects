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

} // namespace

XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

class TestFfdSelection : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void targetSetFromSelection() { testTargetSet(); }
    void oneCommandAcrossTwoLayers() { testMultiTargetStroke(); }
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
