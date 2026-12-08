// The Transform tool's key policy, headless.
//
// The tool used to own a key for every channel missing at the playhead and push it
// on the first drag: a static object grew a Move key for no reason, and unchecking
// all three "Create ... key" boxes changed nothing. The policy now matches the
// inspector's model-2: a channel with an explicit key elsewhere auto-keys at the
// playhead, a static channel edits the base value, and a checked box forces an
// explicit key. This gate drives the real SRTEditor/MoveMode with a synthetic
// cursor, so it pins the actual key maps and the undo command.
//
// harness: Qt Test (QApplication, no window). One slot per policy case: the file's
// testX() functions were the old main's whole table.
// harness: Qt Test (QTEST_MAIN, a QApplication: the editor is a QWidget and the
// cursor contract reads QCursor/QPixmap through the widget path).
#include <QApplication>
#include <QMouseEvent>
#include <QTest>
#include <QTextStream>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>

#include "cmnd/BasicCommands.h"
#include "core/AbstractCursor.h"
#include "core/CameraInfo.h"
#include "core/FolderNode.h"
#include "core/MoveKey.h"
#include "core/Project.h"
#include "core/TimeKeyExpans.h"
#include "core/TimeKeyBlender.h"
#include "core/TimeInfo.h"
#include "core/ChannelKey.h"
#include "core/RotateKey.h"
#include "core/Animator.h"
#include "ctrl/SRTEditor.h"
#include "ctrl/srt/srt_Symbol.h"
#include "ctrl/TimeLineUtil.h"
#include "ctrl/UILogger.h"
#include "XCAssert.h"
#include "XCReport.h"

// Project.cpp references this GUI symbol only for the optional .aemus sidecar.
#include "gui/AudioPlaybackWidget.h"

class HarnessAssertHandler : public XCAssertHandler {
public:
    void failure() const override { std::abort(); }
};
class HarnessErrorHandler : public XCErrorHandler {
public:
    void critical(const QString&, const QString&, const QString&) const override { std::abort(); }
};
HarnessAssertHandler gAssertHandler;
HarnessErrorHandler gErrorHandler;
XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

namespace {

#define check(ok, what) \
    QTest::qVerify((ok), #ok, (what), __FILE__, __LINE__)

class TestAnimator : public core::Animator {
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

class TestLogger : public ctrl::UILogger {
public:
    void pushLog(const QString&, ctrl::UILogType) override {}
};

struct Fixture {
    TestAnimator animator;
    core::Project project;
    core::FolderNode* folder = nullptr;
    ctrl::SRTEditor* editor = nullptr;
    TestLogger logger;
    core::CameraInfo camera;
    core::AbstractCursor cursor;

    explicit Fixture(int aFrame = 10): project(QStringLiteral("srt_keys.anie"), animator, nullptr) {
        animator.setFrame(aFrame);
        camera.reset(QSize(800, 600), 1.0, QSize(800, 600), QPoint(0, 0));
        folder = new core::FolderNode(QStringLiteral("folder"));
        folder->setInitialRect(QRect(-100, -100, 200, 200));
        folder->setDefaultPosture(QVector2D(100.0f, 200.0f));
        editor = new ctrl::SRTEditor(project, logger);
    }
    ~Fixture() {
        delete editor;
        delete folder;
    }

    ctrl::SRTParam param(bool aMove = false, bool aRotate = false, bool aScale = false) {
        ctrl::SRTParam p;
        p.necessarilyMove = aMove;
        p.necessarilyRotate = aRotate;
        p.necessarilyScale = aScale;
        return p;
    }

    void target(const ctrl::SRTParam& aParam) {
        editor->updateParam(aParam);
        editor->setTarget(folder);
    }

    // The symbol's translation handle is the node's own origin. A press on it
    // focuses Translation; each move is one sample of the same gesture.
    void dragTranslationSteps(
        const QVector<float>& aSteps, const QVector2D& aWorldCenter = QVector2D(100.0f, 200.0f)
    ) {
        const QPointF c = camera.toScreenPos(aWorldCenter).toPointF();
        QPointF p = c;
        QMouseEvent press(QEvent::MouseButtonPress, p, p, p, Qt::LeftButton, Qt::LeftButton,
                          Qt::NoModifier);
        cursor.setMousePress(&press, camera);
        editor->updateCursor(camera, cursor);

        for (float dx : aSteps) {
            p += QPointF(dx, 0.0);
            QMouseEvent move(QEvent::MouseMove, p, p, p, Qt::NoButton, Qt::LeftButton,
                             Qt::NoModifier);
            cursor.setMouseMove(&move, camera);
            editor->updateCursor(camera, cursor);
        }

        QMouseEvent release(QEvent::MouseButtonRelease, p, p, p, Qt::LeftButton,
                            Qt::NoButton, Qt::NoModifier);
        cursor.setMouseRelease(&release, camera);
        editor->updateCursor(camera, cursor);
    }

    void dragTranslation(float aDx, const QVector2D& aWorldCenter = QVector2D(100.0f, 200.0f)) {
        dragTranslationSteps({ aDx }, aWorldCenter);
    }

    // The same drag, with the editor told about the drag's OWN TimeKey event after
    // the first sample - what the driver does for every command announcement.
    // Without the editor's isEditing() guard the target resets, the press anchor
    // is lost and the remaining samples do nothing (the reported rubber-band).
    void dragTranslationWithOwnEvent(const QVector<float>& aSteps,
                                     const QVector2D& aWorldCenter = QVector2D(100.0f, 200.0f)) {
        const QPointF c = camera.toScreenPos(aWorldCenter).toPointF();
        QPointF p = c;
        QMouseEvent press(QEvent::MouseButtonPress, p, p, p, Qt::LeftButton, Qt::LeftButton,
                          Qt::NoModifier);
        cursor.setMousePress(&press, camera);
        editor->updateCursor(camera, cursor);

        bool first = true;
        for (float dx : aSteps) {
            p += QPointF(dx, 0.0);
            QMouseEvent move(QEvent::MouseMove, p, p, p, Qt::NoButton, Qt::LeftButton,
                             Qt::NoModifier);
            cursor.setMouseMove(&move, camera);
            editor->updateCursor(camera, cursor);
            if (first) {
                editor->updateEvent(ctrl::IEditor::EventType_TimeKey);
                first = false;
            }
        }

        QMouseEvent release(QEvent::MouseButtonRelease, p, p, p, Qt::LeftButton,
                            Qt::NoButton, Qt::NoModifier);
        cursor.setMouseRelease(&release, camera);
        editor->updateCursor(camera, cursor);
    }

    // The rotation handle sits outside the screen-top edge, scaled by the
    // camera's symbol size. Press there and drag the point around the centre;
    // the mode turns each step into part of the same press-to-current angle.
    void dragRotationSteps(const QVector<float>& aDegreeSteps) {
        const float symbolScale = ctrl::srt::getSymbolScale(camera);
        const float half = 100.0f * symbolScale;
        const QPointF center = camera.toScreenPos(QPointF(100.0f, 200.0f));
        const QPointF handle = center + QPointF(0.0, -(half + 18.0));
        QPointF moved = handle;

        QMouseEvent press(QEvent::MouseButtonPress, handle, handle, handle,
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        cursor.setMousePress(&press, camera);
        editor->updateCursor(camera, cursor);

        for (float degrees : aDegreeSteps) {
            const float radians = degrees * 3.14159265f / 180.0f;
            const QPointF offset = moved - center;
            moved = center + QPointF(
                offset.x() * std::cos(radians) - offset.y() * std::sin(radians),
                offset.x() * std::sin(radians) + offset.y() * std::cos(radians)
            );
            QMouseEvent move(QEvent::MouseMove, moved, moved, moved,
                             Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            cursor.setMouseMove(&move, camera);
            editor->updateCursor(camera, cursor);
        }

        QMouseEvent release(QEvent::MouseButtonRelease, moved, moved, moved,
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        cursor.setMouseRelease(&release, camera);
        editor->updateCursor(camera, cursor);
    }

    void dragRotation(float aDegrees) { dragRotationSteps({ aDegrees }); }

    void hover(const QPointF& aPoint,
               Qt::KeyboardModifiers aModifiers = Qt::NoModifier) {
        QMouseEvent move(QEvent::MouseMove, aPoint, aPoint, aPoint,
                         Qt::NoButton, Qt::NoButton, aModifiers);
        cursor.setMouseMove(&move, camera);
        editor->updateCursor(camera, cursor);
    }

    void dragScreen(const QPointF& aStart, const QVector<float>& aSteps) {
        QPointF p = aStart;
        QMouseEvent press(QEvent::MouseButtonPress, p, p, p, Qt::LeftButton, Qt::LeftButton,
                          Qt::NoModifier);
        cursor.setMousePress(&press, camera);
        editor->updateCursor(camera, cursor);
        for (float dx : aSteps) {
            p += QPointF(dx, 0.0);
            QMouseEvent move(QEvent::MouseMove, p, p, p, Qt::NoButton, Qt::LeftButton,
                             Qt::NoModifier);
            cursor.setMouseMove(&move, camera);
            editor->updateCursor(camera, cursor);
        }
        QMouseEvent release(QEvent::MouseButtonRelease, p, p, p, Qt::LeftButton,
                            Qt::NoButton, Qt::NoModifier);
        cursor.setMouseRelease(&release, camera);
        editor->updateCursor(camera, cursor);
    }

    void dragHandleRotationSteps(const QVector<float>& aDegreeSteps) {
        ctrl::SRTParam param;
        target(param);
        const float half = 100.0f * ctrl::srt::getSymbolScale(camera);
        const QPointF center = camera.toScreenPos(QPointF(100.0f, 200.0f));
        QPointF moved = center + QPointF(0.0, -(half + 18.0f));

        QMouseEvent press(QEvent::MouseButtonPress, moved, moved, moved,
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        cursor.setMousePress(&press, camera);
        editor->updateCursor(camera, cursor);
        for (float degrees : aDegreeSteps) {
            const float radians = degrees * 3.14159265f / 180.0f;
            const QPointF offset = moved - center;
            moved = center + QPointF(
                offset.x() * std::cos(radians) - offset.y() * std::sin(radians),
                offset.x() * std::sin(radians) + offset.y() * std::cos(radians)
            );
            QMouseEvent move(QEvent::MouseMove, moved, moved, moved,
                             Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            cursor.setMouseMove(&move, camera);
            editor->updateCursor(camera, cursor);
        }
        QMouseEvent release(QEvent::MouseButtonRelease, moved, moved, moved,
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        cursor.setMouseRelease(&release, camera);
        editor->updateCursor(camera, cursor);
    }

    void dragPivotSteps(const QVector<float>& aSteps, bool aAutoKey = false,
                        bool aRetarget = true) {
        ctrl::SRTParam param;
        param.autoKey = aAutoKey;
        if (aRetarget) {
            target(param);
        }
        QPointF moved = camera.toScreenPos(moveBasePos()).toPointF();
        QMouseEvent press(QEvent::MouseButtonPress, moved, moved, moved,
                          Qt::LeftButton, Qt::LeftButton, Qt::AltModifier);
        cursor.setMousePress(&press, camera);
        editor->updateCursor(camera, cursor);
        for (float dx : aSteps) {
            moved += QPointF(dx, 0.0);
            QMouseEvent move(QEvent::MouseMove, moved, moved, moved,
                             Qt::NoButton, Qt::LeftButton, Qt::AltModifier);
            cursor.setMouseMove(&move, camera);
            editor->updateCursor(camera, cursor);
        }
        QMouseEvent release(QEvent::MouseButtonRelease, moved, moved, moved,
                            Qt::LeftButton, Qt::NoButton, Qt::AltModifier);
        cursor.setMouseRelease(&release, camera);
        editor->updateCursor(camera, cursor);
    }

    // Centroid mode's cross sits at the live SRT origin (the Move position).
    void dragCentroidSteps(const QVector<float>& aSteps) {
        const QPointF c = camera.toScreenPos(moveBasePos()).toPointF();
        QPointF p = c;
        QMouseEvent press(QEvent::MouseButtonPress, p, p, p, Qt::LeftButton, Qt::LeftButton,
                          Qt::NoModifier);
        cursor.setMousePress(&press, camera);
        editor->updateCursor(camera, cursor);

        for (float dx : aSteps) {
            p += QPointF(dx, 0.0);
            QMouseEvent move(QEvent::MouseMove, p, p, p, Qt::NoButton, Qt::LeftButton,
                             Qt::NoModifier);
            cursor.setMouseMove(&move, camera);
            editor->updateCursor(camera, cursor);
        }

        QMouseEvent release(QEvent::MouseButtonRelease, p, p, p, Qt::LeftButton,
                            Qt::NoButton, Qt::NoModifier);
        cursor.setMouseRelease(&release, camera);
        editor->updateCursor(camera, cursor);
    }

    QVector2D moveBasePos() const {
        return QVector2D(
            folder->timeLine()->channelBaseValue(core::TimeKeyType_Move, 0),
            folder->timeLine()->channelBaseValue(core::TimeKeyType_Move, 1)
        );
    }
    float rotateBase() const {
        return folder->timeLine()->channelBaseValue(core::TimeKeyType_Rotate, 0);
    }
    QVector2D moveBaseCentroid() const {
        return QVector2D(
            folder->timeLine()->channelBaseValue(core::TimeKeyType_Move, 2),
            folder->timeLine()->channelBaseValue(core::TimeKeyType_Move, 3)
        );
    }
    QVector2D movePosAt(int aFrame) const {
        const auto* x = folder->timeLine()->channelKey(core::TimeKeyType_Move, 0, aFrame);
        const auto* y = folder->timeLine()->channelKey(core::TimeKeyType_Move, 1, aFrame);
        return QVector2D(x ? x->value() : 0.0f, y ? y->value() : 0.0f);
    }
    int moveKeyCount() const {
        const auto* track = folder->timeLine()->channelTrack(core::TimeKeyType_Move, 0);
        return track ? track->keyCount() : 0;
    }
    void pushMove(int aFrame, const QVector2D& aPos, const QVector2D& aCentroid = QVector2D()) {
        const float values[4] = { aPos.x(), aPos.y(), aCentroid.x(), aCentroid.y() };
        for (int c = 0; c < 4; ++c) {
            auto* key = new core::ChannelKey(core::TimeKeyType_Move, c);
            key->setFrame(aFrame);
            key->setValue(values[c]);
            project.commandStack().push(new cmnd::GrabNewObject<core::ChannelKey>(key));
            project.commandStack().push(
                folder->timeLine()->createChannelPusher(core::TimeKeyType_Move, c, aFrame, key)
            );
        }
    }

    core::TimeLine& line() { return *folder->timeLine(); }
};

void testStaticEditsDefault() {
    Fixture f;
    f.target(f.param());
    const QVector2D before = f.moveBasePos();
    f.dragTranslation(40.0f);
    check(f.moveKeyCount() == 0, "static: drag creates no explicit Move key");
    const QVector2D after = f.moveBasePos();
    check(after != before, "static: the base Move value is what the drag edits");
    f.project.commandStack().undo();
    const QVector2D undone = f.moveBasePos();
    check(undone == before, "static: one undo restores the base value");
    f.project.commandStack().redo();
}

// A drag's end state must be the press-to-current displacement, not the sum of
// however many samples the frame loop happened to deliver. The old translation
// added each sample's velocity INTO the edited key; a track-backed base value is
// written through a proxy, so only the last sample survived and the layer
// snapped back to its start.
void testDragSurvivesItsOwnEvent() {
    Fixture f;
    f.target(f.param());
    const QVector2D before = f.moveBasePos();
    f.dragTranslationWithOwnEvent({ 10.0f, 10.0f, 10.0f, 10.0f });
    check((f.moveBasePos() - before - QVector2D(40.0f, 0.0f)).length() < 0.01f,
          "a drag's own key event does not reset the mode (the rubber-band)");
    check(f.moveKeyCount() == 0, "and the drag still edits the base value, not a key");
    f.project.commandStack().undo();
    check((f.moveBasePos() - before).length() < 0.0001f,
          "one undo restores the pre-drag value");
}

void testStaticTranslationSampleCount() {
    Fixture one;
    one.target(one.param());
    const QVector2D oneBefore = one.moveBasePos();
    one.dragTranslationSteps({ 40.0f });

    Fixture many;
    many.target(many.param());
    const QVector2D manyBefore = many.moveBasePos();
    many.dragTranslationSteps({ 10.0f, 10.0f, 10.0f, 10.0f });

    check(one.moveBasePos() != oneBefore && many.moveBasePos() != manyBefore,
          "static multi-sample: the drag edits the base value");
    check((one.moveBasePos() - many.moveBasePos()).length() < 0.01f,
          "static multi-sample: one sample and four reach the same end state");
    check((many.moveBasePos() - manyBefore - QVector2D(40.0f, 0.0f)).length() < 0.01f,
          "static multi-sample: the end state is the whole 40 px displacement");
    check(many.moveKeyCount() == 0,
          "static multi-sample: still creates no explicit Move key");
    many.project.commandStack().undo();
    check((many.moveBasePos() - manyBefore).length() < 0.0001f,
          "static multi-sample: one undo restores the base value");
    many.project.commandStack().redo();

    core::TimeInfo time;
    time.frame = core::Frame(10);
    time.frameRange = util::Range(0, 24);
    time.fps = 24;
    core::TimeKeyBlender blender(*many.folder, false);
    blender.updateCurrents(many.folder, time);
    check((many.line().current().srt().pos() - many.moveBasePos()).length() < 0.01f,
          "static multi-sample: the renderer's expansion carries the base value");
}

// The same rule for rotation: the angle is press-to-current (plus a gesture-local
// unwrap), so the sample count cannot change it.
void testStaticRotationSampleCount() {
    Fixture one;
    one.target(one.param());
    const float oneBefore = one.rotateBase();
    one.dragRotationSteps({ 30.0f });

    Fixture many;
    many.target(many.param());
    const float manyBefore = many.rotateBase();
    many.dragRotationSteps({ 10.0f, 10.0f, 10.0f });

    const float degrees = 3.14159265f / 6.0f; // 30
    check(std::abs(one.rotateBase() - many.rotateBase()) < 0.02f,
          "static rotate multi-sample: one sample and three reach the same angle");
    check(std::abs((one.rotateBase() - oneBefore) - degrees) < 0.02f,
          "static rotate multi-sample: the end state is the whole 30 degrees");
    check(!many.line().hasChannelKeys(core::TimeKeyType_Rotate, 0),
          "static rotate multi-sample: still creates no explicit Rotate key");
    many.project.commandStack().undo();
    check(std::abs(many.rotateBase() - manyBefore) < 0.0001f,
          "static rotate multi-sample: one undo restores the base rotation");
}

// Centroid mode is a separate command (position + centroid together). It must
// follow the same rule: every sample rewrites the one command's value, and the
// result does not depend on the sample count.
void testStaticCentroidSampleCount() {
    ctrl::SRTParam oneParam;
    oneParam.mode = 1;
    Fixture one;
    one.target(oneParam);
    one.dragCentroidSteps({ 40.0f });

    Fixture many;
    many.target(oneParam);
    const QVector2D manyBeforePos = many.moveBasePos();
    const QVector2D manyBeforeCentroid = many.moveBaseCentroid();
    many.dragCentroidSteps({ 10.0f, 10.0f, 10.0f, 10.0f });

    check((one.moveBasePos() - many.moveBasePos()).length() < 0.01f,
          "static centroid multi-sample: one sample and four reach the same position");
    check((one.moveBaseCentroid() - many.moveBaseCentroid()).length() < 0.01f,
          "static centroid multi-sample: one sample and four reach the same centroid");
    check((many.moveBasePos() - manyBeforePos).length() > 39.9f,
          "static centroid multi-sample: the whole 40 px move lands");
    check(many.moveKeyCount() == 0,
          "static centroid multi-sample: still creates no explicit Move key");
    many.project.commandStack().undo();
    check((many.moveBasePos() - manyBeforePos).length() < 0.0001f
              && (many.moveBaseCentroid() - manyBeforeCentroid).length() < 0.0001f,
          "static centroid multi-sample: one undo restores position and centroid");
}

void testAltPivotGesture() {
    Fixture f;
    const QVector2D beforePos = f.moveBasePos();
    const QVector2D beforeCentroid = f.moveBaseCentroid();
    f.dragPivotSteps({40.0f});
    check((f.moveBasePos() - beforePos).length() > 39.9f,
          "Alt-drag moves the authored pivot");
    check(std::abs((f.moveBaseCentroid() - beforeCentroid).length() - 40.0f) < 0.01f,
          "Alt-drag compensates the content offset");
    check((f.moveBasePos() + f.moveBaseCentroid()
           - beforePos - beforeCentroid).length() < 0.01f,
          "Keep artwork still preserves the content origin");
    check(f.editor->cursorShape() == Qt::ArrowCursor,
          "Alt pivot editing is a gesture, not a persistent mode");
    f.project.commandStack().undo();
    check((f.moveBasePos() - beforePos).length() < 0.0001f
              && (f.moveBaseCentroid() - beforeCentroid).length() < 0.0001f,
          "one undo restores pivot and compensating position");
}

void testCursorFeedback() {
    Fixture f;
    f.target(f.param());
    const QPointF center = f.camera.toScreenPos(QPointF(100.0f, 200.0f));
    const float half = 100.0f * ctrl::srt::getSymbolScale(f.camera);
    f.hover(center);
    check(f.editor->cursorShape() == Qt::SizeAllCursor,
          "Move hover exposes the move cursor");
    f.hover(center + QPointF(0.0, -(half + 18.0f)));
    check(f.editor->cursor().shape() == Qt::BitmapCursor,
          "the rotation knob uses the curved-arrow cursor");
    f.hover(center, Qt::AltModifier);
    check(f.editor->cursor().shape() == Qt::CrossCursor,
          "Alt over the origin exposes the pivot cursor");

    f.hover(center + QPointF(-half, -half));
    check(f.editor->cursorShape() == Qt::SizeFDiagCursor,
          "the top-left corner uses the \\ resize cursor");
    f.hover(center + QPointF(half, -half));
    check(f.editor->cursorShape() == Qt::SizeBDiagCursor,
          "the top-right corner uses the / resize cursor");
    f.hover(center + QPointF(-half, half));
    check(f.editor->cursorShape() == Qt::SizeBDiagCursor,
          "the bottom-left corner uses the / resize cursor");
    f.hover(center + QPointF(half, half));
    check(f.editor->cursorShape() == Qt::SizeFDiagCursor,
          "the bottom-right corner uses the \\ resize cursor");

    f.hover(center + QPointF(half + 6.0f, -half * 0.5f));
    check(f.editor->cursorShape() == Qt::SizeHorCursor,
          "the edge resize band reaches outside the frame");
}

void testRotationHandle() {
    Fixture f;
    const float before = f.rotateBase();
    f.dragHandleRotationSteps({30.0f});
    check(std::abs((f.rotateBase() - before) - 3.14159265f / 6.0f) < 0.02f,
          "the explicit rotation knob turns by the whole pointer angle");
}

void testOutsideIsNotRotation() {
    Fixture f;
    const float rotationBefore = f.rotateBase();
    const QVector2D positionBefore = f.moveBasePos();
    const float half = 100.0f * ctrl::srt::getSymbolScale(f.camera);
    const QPointF center = f.camera.toScreenPos(QPointF(100.0f, 200.0f));
    f.dragScreen(center + QPointF(half + 40.0f, 0.0f), { 25.0f });
    check(f.rotateBase() == rotationBefore && f.moveBasePos() == positionBefore,
          "dragging outside the bounds away from the knob does nothing");
}

void testAltPivotAfterRotation() {
    Fixture f;
    f.target(f.param());
    f.dragRotation(30.0f);

    const QVector2D beforePos = f.moveBasePos();
    const QVector2D beforeCentroid = f.moveBaseCentroid();
    const float angle = f.rotateBase();
    QMatrix4x4 sr;
    sr.rotate(angle * 180.0f / 3.14159265f, 0.0f, 0.0f, 1.0f);
    const auto contentOrigin = [&sr](const QVector2D& aPos, const QVector2D& aCentroid) {
        return aPos + (sr * QVector3D(aCentroid)).toVector2D();
    };
    const QVector2D beforeOrigin = contentOrigin(beforePos, beforeCentroid);

    f.dragPivotSteps({ 35.0f }, false, false);
    check((f.moveBasePos() - beforePos).length() > 34.0f,
          "pivot drag after a live rotation moves the pivot");
    check((contentOrigin(f.moveBasePos(), f.moveBaseCentroid()) - beforeOrigin).length() < 0.01f,
          "pivot drag after a live rotation keeps the content origin fixed");

    f.project.commandStack().undo();
    check((f.moveBasePos() - beforePos).length() < 0.0001f
              && (f.moveBaseCentroid() - beforeCentroid).length() < 0.0001f,
          "one undo restores a pivot edit made after rotation");
}

void testPivotAutoKeyTransaction() {
    Fixture f;
    const QVector2D beforePos = f.moveBasePos();
    const QVector2D beforeCentroid = f.moveBaseCentroid();
    f.dragPivotSteps({25.0f}, true);
    check(f.moveKeyCount() == 1, "auto-key pivot edit creates one Move key");
    check((f.movePosAt(10) - beforePos).length() > 24.9f,
          "the pivot key carries the compensated position");
    f.project.commandStack().undo();
    check(f.moveKeyCount() == 0
              && (f.moveBasePos() - beforePos).length() < 0.0001f
              && (f.moveBaseCentroid() - beforeCentroid).length() < 0.0001f,
          "one undo removes the pivot key and restores the base values");
}

void testExistingPivotKeyEditsInPlace() {
    Fixture f;
    f.pushMove(10, QVector2D(100.0f, 200.0f));
    const QVector2D beforeBase = f.moveBasePos();
    const QVector2D beforeKey = f.movePosAt(10);
    f.dragPivotSteps({25.0f});
    check(f.moveKeyCount() == 1, "pivot editing keeps the existing Move key");
    check((f.movePosAt(10) - beforeKey).length() > 24.9f,
          "pivot editing writes the compensated position to the existing key");
    check((f.moveBasePos() - beforeBase).length() < 0.0001f,
          "pivot editing does not rewrite the static base");
}

void testExistingKeyEditsInPlace() {
    Fixture f;
    f.pushMove(10, QVector2D(100.0f, 200.0f));
    const int sizeBefore = f.moveKeyCount();
    f.editor->updateParam(f.param());
    f.editor->setTarget(f.folder);
    const QVector2D before = f.movePosAt(10);
    f.dragTranslation(30.0f);
    check(f.moveKeyCount() == sizeBefore,
          "existing key: drag does not add a second key");
    const QVector2D after = f.movePosAt(10);
    check(after != before, "existing key: the key at the playhead is edited");
}

// The same sample-count rule as the base value: a typed key must not depend on
// how many drag samples the frame loop delivered either.
void testExistingKeyMultiSample() {
    Fixture f(10);
    f.pushMove(10, QVector2D(100.0f, 200.0f));
    f.editor->updateParam(f.param());
    f.editor->setTarget(f.folder);
    f.dragTranslationSteps({ 10.0f, 10.0f, 10.0f, 10.0f });
    check((f.movePosAt(10) - QVector2D(140.0f, 200.0f)).length() < 0.01f,
          "existing key multi-sample: the key holds the whole 40 px displacement");
    check(f.moveKeyCount() == 1,
          "existing key multi-sample: still one key");
}

void testAnimatedChannelMultiSample() {
    Fixture f(10);
    f.pushMove(20, QVector2D(300.0f, 200.0f));
    f.editor->updateParam(f.param());
    f.editor->setTarget(f.folder);
    const QVector2D start = f.line().current().srt().pos();
    f.dragTranslationSteps({ 10.0f, 10.0f, 10.0f }, start);
    check(f.moveKeyCount() == 2,
          "animated multi-sample: one key at the playhead plus the authored one");
    check((f.movePosAt(10) - (start + QVector2D(30.0f, 0.0f))).length() < 0.01f,
          "animated multi-sample: the new key holds the whole 30 px displacement");
}

void testAnimatedChannelAutoKeys() {
    Fixture f(10);
    f.pushMove(20, QVector2D(300.0f, 200.0f));
    f.editor->updateParam(f.param());
    f.editor->setTarget(f.folder);
    f.dragTranslation(30.0f, f.line().current().srt().pos());
    check(f.moveKeyCount() == 2,
          "animated: a drag at another frame creates a key there");
    check(f.line().hasChannelKey(core::TimeKeyType_Move, 0, 10),
          "animated: and the new key is at the playhead");
}

void testGlobalAutoKeyCreatesValueKey() {
    Fixture f;
    ctrl::SRTParam param = f.param();
    param.autoKey = true;
    f.target(param);
    const QVector2D before = f.moveBasePos();
    f.dragTranslation(30.0f);
    check(f.moveKeyCount() == 1,
          "global auto-key: a static Move edit creates one property key");
    check((f.movePosAt(10) - before - QVector2D(30.0f, 0.0f)).length() < 0.01f,
          "global auto-key: the new key carries the edited value");
    check(f.moveBasePos() == before,
          "global auto-key: the static base is not rewritten");
    check(!f.line().hasChannelKeys(core::TimeKeyType_Rotate, 0)
              && !f.line().hasChannelKeys(core::TimeKeyType_Scale, 0),
          "global auto-key: moving does not create unedited Rotate or Scale keys");
    f.project.commandStack().undo();
    check(f.moveKeyCount() == 0 && f.moveBasePos() == before,
          "global auto-key: one undo removes the key and restores the prior state");
    f.project.commandStack().redo();
    check(f.moveKeyCount() == 1
              && (f.movePosAt(10) - before - QVector2D(30.0f, 0.0f)).length() < 0.01f,
          "global auto-key: redo restores the key and its value");
}

void testGlobalAutoKeyRotation() {
    Fixture f;
    ctrl::SRTParam param = f.param();
    param.autoKey = true;
    f.target(param);
    const float before = f.rotateBase();
    f.dragRotation(30.0f);
    check(f.line().hasChannelKey(core::TimeKeyType_Rotate, 0, 10),
          "global auto-key: a static Rotation edit creates a key");
    const core::ChannelKey* key = f.line().channelKey(core::TimeKeyType_Rotate, 0, 10);
    check(key && std::abs(key->value() - before - 3.14159265f / 6.0f) < 0.02f,
          "global auto-key: the Rotation key carries the edited angle");
    check(f.rotateBase() == before,
          "global auto-key: Rotation leaves its static base untouched");
}

void testCheckboxForcesAKey() {
    Fixture f;
    f.target(f.param(true));
    f.dragTranslation(30.0f);
    check(f.moveKeyCount() == 1,
          "checked Move: the drag creates the explicit key");
    check(f.line().hasChannelKey(core::TimeKeyType_Move, 0, 10),
          "checked Move: at the playhead");
}

void testOtherChannelCheckboxCreatesOnlyThatKey() {
    Fixture f;
    f.target(f.param(false, true));
    f.dragTranslation(30.0f);
    check(f.moveKeyCount() == 0,
          "checked Rotate: the move stays static");
    check(f.line().map(core::TimeKeyType_Rotate).isEmpty(),
          "checked Rotate: the legacy bundle map stays empty");
    check(f.line().hasChannelKey(core::TimeKeyType_Rotate, 0, 10),
          "checked Rotate: a Rotate channel key is created");
    check(f.line().channelKey(core::TimeKeyType_Rotate, 0, 10) != nullptr,
          "checked Rotate: at the playhead");
}

void testStaticRotateEditsBase() {
    Fixture f;
    f.target(f.param());
    const float before = f.line().channelBaseValue(core::TimeKeyType_Rotate, 0);
    f.dragRotation(30.0f);
    check(f.line().channelTrack(core::TimeKeyType_Rotate, 0)->keyCount() == 0,
          "static Rotate: a drag creates no explicit key");
    const float after = f.line().channelBaseValue(core::TimeKeyType_Rotate, 0);
    check(after != before, "static Rotate: the base rotation is what the drag edits");
    f.project.commandStack().undo();
    check(f.line().channelBaseValue(core::TimeKeyType_Rotate, 0) == before,
          "static Rotate: one undo restores the base value");
}

void testExistingRotateKeyEditsInPlace() {
    Fixture f;
    {
        auto* key = new core::ChannelKey(core::TimeKeyType_Rotate, 0);
        key->setFrame(10);
        key->setValue(0.0f);
        f.project.commandStack().push(new cmnd::GrabNewObject<core::ChannelKey>(key));
        f.project.commandStack().push(
            f.line().createChannelPusher(core::TimeKeyType_Rotate, 0, 10, key)
        );
    }
    f.target(f.param(false, true));
    const float before = f.line().channelKey(core::TimeKeyType_Rotate, 0, 10)->value();
    f.dragRotation(30.0f);
    check(f.line().channelTrack(core::TimeKeyType_Rotate, 0)->keyCount() == 1,
          "existing Rotate key: the drag does not add a second key");
    check(f.line().channelKey(core::TimeKeyType_Rotate, 0, 10)->value() != before,
          "existing Rotate key: the key at the playhead is edited");
}

} // namespace

class TestSrtKeys : public QObject {
    Q_OBJECT

private slots:
    void staticEditsDefault() { testStaticEditsDefault(); }
    void staticTranslationSampleCount() { testStaticTranslationSampleCount(); }
    void dragSurvivesItsOwnEvent() { testDragSurvivesItsOwnEvent(); }
    void staticRotationSampleCount() { testStaticRotationSampleCount(); }
    void staticCentroidSampleCount() { testStaticCentroidSampleCount(); }
    void altPivotGesture() { testAltPivotGesture(); }
    void cursorFeedback() { testCursorFeedback(); }
    void rotationHandle() { testRotationHandle(); }
    void outsideIsNotRotation() { testOutsideIsNotRotation(); }
    void altPivotAfterRotation() { testAltPivotAfterRotation(); }
    void pivotAutoKeyTransaction() { testPivotAutoKeyTransaction(); }
    void existingPivotKeyEditsInPlace() { testExistingPivotKeyEditsInPlace(); }
    void existingKeyEditsInPlace() { testExistingKeyEditsInPlace(); }
    void existingKeyMultiSample() { testExistingKeyMultiSample(); }
    void animatedChannelAutoKeys() { testAnimatedChannelAutoKeys(); }
    void animatedChannelMultiSample() { testAnimatedChannelMultiSample(); }
    void globalAutoKeyCreatesValueKey() { testGlobalAutoKeyCreatesValueKey(); }
    void globalAutoKeyRotation() { testGlobalAutoKeyRotation(); }
    void checkboxForcesAKey() { testCheckboxForcesAKey(); }
    void otherChannelCheckboxCreatesOnlyThatKey() { testOtherChannelCheckboxCreatesOnlyThatKey(); }
    void staticRotateEditsBase() { testStaticRotateEditsBase(); }
    void existingRotateKeyEditsInPlace() { testExistingRotateKeyEditsInPlace(); }
};

QTEST_MAIN(TestSrtKeys)

#include "srt_keys.moc"
