// Timeline ruler scrubbing at the frame range's ends.
//
// The timeline lets the playhead and keys live outside the project's frame
// range, so scrubbing is free rather than clamped. At zoomed-out rates
// (pixelsPerFrame() < 1) the frame axis packs several frames into one pixel:
// the drawn tick of frameRange.min()/max() then rounds forward from a frame
// while the inverse rounds back to a neighbouring frame. Clicking or dragging
// the playhead onto those boundary ticks therefore missed the exact endpoint.
// These cases drive the real ctrl::TimeLineEditor cursor gesture and pin:
//   * a ruler press/drag on either boundary tick lands on the exact first/last
//     frame at a zoomed-out rate, and a little overshoot outside stays easy to
//     snap back to the boundary;
//   * dragging well past the boundary still leaves the range (free navigation);
//   * the drawn tick pixels agree with the reachable frames.
//
// harness: Qt Test (QApplication, offscreen; no GL, no widgets). One binary,
// three cases: the timeline gesture, the graph ruler's seek delegate and the
// pure mapping rule.
#include <QApplication>
#include <QMouseEvent>
#include <QTest>
#include <cmath>
#include "XCAssert.h"
#include "core/AbstractCursor.h"
#include "core/Animator.h"
#include "core/CameraInfo.h"
#include "core/Project.h"
#include "ctrl/GraphEditor.h"
#include "ctrl/TimeLineEditor.h"
#include "gui/AudioPlaybackWidget.h"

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

#define CHECK(cond) QVERIFY(cond)

class NullLogger: public ctrl::UILogger {
public:
    void pushLog(const QString&, ctrl::UILogType) override {}
};

class NullAnimator: public core::Animator {
public:
    core::Frame currentFrame() const override { return core::Frame(); }
    void stop() override {}
    void suspend() override {}
    void resume() override {}
    bool isSuspended() const override { return false; }
};

void pressAt(ctrl::TimeLineEditor& aEditor, const QPoint& aPos) {
    core::CameraInfo camera;
    core::AbstractCursor cursor;
    QMouseEvent press(
        QEvent::MouseButtonPress, aPos, aPos, aPos, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier
    );
    if (cursor.setMousePress(&press, camera))
        aEditor.updateCursor(cursor, Qt::NoModifier);
}

void dragTo(ctrl::TimeLineEditor& aEditor, const QPoint& aPos) {
    core::CameraInfo camera;
    core::AbstractCursor cursor;
    QMouseEvent press(
        QEvent::MouseButtonPress, aPos, aPos, aPos, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier
    );
    (void)cursor.setMousePress(&press, camera);
    QMouseEvent move(
        QEvent::MouseMove, aPos, aPos, aPos, Qt::NoButton, Qt::LeftButton, Qt::NoModifier
    );
    if (cursor.setMouseMove(&move, camera))
        aEditor.updateCursor(cursor, Qt::NoModifier);
}

// Press and drag in one stream, the way a mouse scrub reaches the editor.
void scrubTo(ctrl::TimeLineEditor& aEditor, const QPoint& aPress, const QPoint& aDrag) {
    core::CameraInfo camera;
    core::AbstractCursor cursor;
    QMouseEvent press(
        QEvent::MouseButtonPress, aPress, aPress, aPress, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier
    );
    if (cursor.setMousePress(&press, camera))
        aEditor.updateCursor(cursor, Qt::NoModifier);
    QMouseEvent move(
        QEvent::MouseMove, aDrag, aDrag, aDrag, Qt::NoButton, Qt::LeftButton, Qt::NoModifier
    );
    if (cursor.setMouseMove(&move, camera))
        aEditor.updateCursor(cursor, Qt::NoModifier);
    QMouseEvent release(
        QEvent::MouseButtonRelease, aDrag, aDrag, aDrag, Qt::LeftButton, Qt::NoButton, Qt::NoModifier
    );
    if (cursor.setMouseRelease(&release, camera))
        aEditor.updateCursor(cursor, Qt::NoModifier);
}

} // namespace

XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

class TestTimelineScrub: public QObject {
    Q_OBJECT

private slots:
    void rangeEndsAreReachableWhenZoomedOut() {
        NullAnimator animator;
        core::Project project(QStringLiteral("timeline_scrub.anie"), animator, nullptr);
        project.attribute().setFrameRange(util::Range(1, 600));
        project.attribute().setFps(60);
        ctrl::TimeLineEditor editor;
        editor.setProject(&project);
        // Zoom out until the axis is sub-pixel (index -5, ~0.62 px/frame):
        // at this rung the forward pixel of both range ends rounds off the
        // frame the inverse returns.
        for (int i = 0; i < 6; ++i)
            CHECK(editor.updateWheel(-120, false));
        CHECK(editor.timeScale().index() == -5);
        CHECK(editor.timeScale().pixelsPerFrame() < 1.0);

        const int margin = ctrl::TimeLineEditor::kTimeLineMargin;
        const int rulerY = 4;
        const int firstX = margin + editor.timeScale().pixelWidth(1);
        const int lastX = margin + editor.timeScale().pixelWidth(600);
        CHECK(editor.timeScale().frame(firstX - margin) != 1);
        CHECK(editor.timeScale().frame(lastX - margin) != 600);

        // A click on the drawn first-frame tick lands on frame 1, from anywhere
        // else on the timeline.
        editor.setFrame(core::Frame(300));
        pressAt(editor, QPoint(firstX, rulerY));
        QCOMPARE(editor.currentFrame().get(), 1);

        // Dragging to the drawn last-frame tick lands on frame 600.
        scrubTo(editor, QPoint(firstX, rulerY), QPoint(lastX, rulerY));
        QCOMPARE(editor.currentFrame().get(), 600);

        // A small overshoot just outside the last boundary still snaps back
        // to it, so the endpoint is easy to hit at this zoom.
        scrubTo(editor, QPoint(firstX, rulerY), QPoint(lastX + 2, rulerY));
        QCOMPARE(editor.currentFrame().get(), 600);

        // Far outside the range the playhead is still free: the range is not
        // a clamp, and a deliberate drag past the end goes there.
        dragTo(editor, QPoint(lastX + 30, rulerY));
        CHECK(editor.currentFrame().get() > 600);
        scrubTo(editor, QPoint(firstX, rulerY), QPoint(lastX + 30, rulerY));
        CHECK(editor.currentFrame().get() > 600);
    }

    void graphRulerUsesSameRangeEndSnap() {
        NullAnimator animator;
        core::Project project(QStringLiteral("timeline_scrub.ani"), animator, nullptr);
        project.attribute().setFrameRange(util::Range(1, 600));
        NullLogger logger;
        ctrl::GraphEditor editor(project, logger);

        // The graph panel shares the timeline's frame window (a zoomed-out one
        // here: ~0.614 px/frame), so its ruler has the same rounded boundary
        // ticks.
        const QSize viewport(800, 600);
        const QRect panel = ctrl::GraphEditor::panelRect(viewport);
        editor.scale().setRect(panel);
        editor.setFrameWindow(0.0, 1302.0);
        const int rulerY = 5; // inside the 22px ruler band at the panel top
        const int firstX = editor.scale().pixelX(core::Frame(1));
        const int lastX = editor.scale().pixelX(core::Frame(600));
        CHECK(editor.scale().framePpf() < 1.0);
        CHECK(editor.scale().frameAt(firstX).get() != 1);
        CHECK(editor.scale().frameAt(lastX).get() != 600);

        int sought = -9999;
        editor.setFrameSeekDelegate([&sought](core::Frame aFrame) { sought = aFrame.get(); });

        core::CameraInfo camera;
        camera.setScreenSize(viewport);
        for (const auto& pair : { qMakePair(firstX, 1), qMakePair(lastX, 600) }) {
            core::AbstractCursor cursor;
            const QPoint pos(pair.first, rulerY);
            QMouseEvent press(
                QEvent::MouseButtonPress, pos, pos, pos, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier
            );
            CHECK(cursor.setMousePress(&press, camera));
            editor.updateCursor(camera, cursor);
            QCOMPARE(sought, pair.second);
            QMouseEvent release(
                QEvent::MouseButtonRelease, pos, pos, pos, Qt::LeftButton, Qt::NoButton, Qt::NoModifier
            );
            CHECK(cursor.setMouseRelease(&release, camera));
            editor.updateCursor(camera, cursor);
        }
    }

    void mappingRuleKeepsInteriorFrames() {
        // Direct rule check at a sub-pixel rate: the boundary tick pixel names
        // the boundary, while an adjacent inside pixel whose own frame has a
        // distinct tick still names that interior frame.
        ctrl::time::Scaler scale;
        scale.setFps(60);
        scale.setFrameEnd(600);
        scale.setIndex(-5);
        const int margin = ctrl::TimeLineEditor::kTimeLineMargin;
        const util::Range range(1, 600);
        const int firstX = margin + scale.pixelWidth(range.min());
        const int lastX = margin + scale.pixelWidth(range.max());
        const double ppf = scale.pixelsPerFrame();

        const auto map = [&](int aX) {
            const core::Frame raw(scale.frame(aX - margin));
            return ctrl::TimeLineEditor::snapScrubFrame(
                range, raw, aX, firstX, lastX, ppf
            ).get();
        };
        CHECK(map(firstX) == 1);
        CHECK(map(lastX) == 600);
        // The pixel one step inside the last tick belongs to its own tick and
        // is not swallowed by the boundary magnet.
        const int inside = lastX - 1;
        CHECK(inside > firstX);
        const core::Frame insideRaw(scale.frame(inside - margin));
        if (insideRaw.get() < 600 && margin + scale.pixelWidth(insideRaw.get()) == inside)
            CHECK(map(inside) == insideRaw.get());
    }
};

QTEST_MAIN(TestTimelineScrub)
#include "timeline_scrub.moc"
