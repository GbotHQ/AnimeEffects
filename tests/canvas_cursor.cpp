// WHAT THE POINTER MEANS OVER THE CANVAS.
//
// The canvas rests on the ordinary ARROW. A pan is the open hand while armed and the closed
// hand while dragging; a toolkit affordance (the SRT gizmo's edges and rotation knob) keeps
// its own cursor. The arrow is not a defect here: it is the neutral resting state, and a
// tool must opt into a special shape only when the pointer is actually doing something.
//
// The decision is a pure function of three facts (gui/CanvasCursor.h), so this gate asserts
// it without a window, a driver or a GPU. The WIRING - that the viewport feeds it those
// facts and hands the arrow back when the pointer leaves - is MainDisplayWidget::applyPointerShape.
//
// harness: Qt Test QTEST_MAIN on the offscreen plugin. QCursor OWNS a QPixmap (Qt builds the
// arrow's mask in it), so constructing one needs a QGuiApplication - the APPLESS rung aborts
// with "Must construct a QGuiApplication before a QPixmap". No window and no GL.
//   ctest -R '^canvas_cursor$'
#include <QApplication>
#include <QCursor>
#include <QTest>
#include <cstdio>

#include "gui/CanvasCursor.h"

namespace {
[[maybe_unused]] QByteArray aeCheckText(const char* aText) { return QByteArray(aText); }
[[maybe_unused]] QByteArray aeCheckText(const QString& aText) { return aText.toUtf8(); }

#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckText(what).constData(), __FILE__, __LINE__)

gui::CanvasPointerShape rest() { return gui::CanvasPointerShape(); }
} // namespace

class TestCanvasCursor : public QObject {
    Q_OBJECT

private slots:
    void theRestingCanvasPointerIsTheArrow() {
        check(
            gui::canvasPointerCursor(rest()).shape() == Qt::ArrowCursor,
            QStringLiteral("over the canvas, with no pan and no tool opinion, the pointer is the"
                           " ordinary arrow")
        );
    }

    // A pan drag is in flight: the hand is what the pointer is doing next.
    void aLivePanIsTheClosedHand() {
        gui::CanvasPointerShape state;
        state.panning = true;
        check(
            gui::canvasPointerCursor(state).shape() == Qt::ClosedHandCursor,
            QStringLiteral("a pan drag shows the closed hand")
        );
    }

    // A pan armed but idle (the Cursor tool, or Space held) is the open hand.
    void anArmedPanIsTheOpenHand() {
        gui::CanvasPointerShape state;
        state.panArmed = true;
        check(
            gui::canvasPointerCursor(state).shape() == Qt::OpenHandCursor,
            QStringLiteral("an armed pan shows the open hand")
        );
    }

    // The pan outranks the tool: while a pan is live the pointer must not re-advertise a
    // gizmo handle that the drag is not going to use.
    void thePanOutranksTheToolAffordance() {
        gui::CanvasPointerShape state;
        state.panning = true;
        state.toolCursor = QCursor(Qt::SizeFDiagCursor);
        check(
            gui::canvasPointerCursor(state).shape() == Qt::ClosedHandCursor,
            QStringLiteral("a live pan wins over the gizmo's own cursor")
        );
        state.panning = false;
        state.panArmed = true;
        check(
            gui::canvasPointerCursor(state).shape() == Qt::OpenHandCursor,
            QStringLiteral("an armed pan wins over the gizmo's own cursor")
        );
    }

    // The tool's own cursor wins when it HAS one (the SRT gizmo's resize/rotate handles),
    // and the arrow means "no opinion", which keeps the neutral arrow.
    void aToolAffordanceKeepsItsOwnCursor() {
        gui::CanvasPointerShape state;
        state.toolCursor = QCursor(Qt::SizeHorCursor);
        check(
            gui::canvasPointerCursor(state).shape() == Qt::SizeHorCursor,
            QStringLiteral("a gizmo edge keeps the cursor that names it")
        );
    }

    // A tool that reports the arrow has no opinion, so the canvas stays on the arrow too.
    void aToolsArrowMeansNoOpinionAndStaysTheArrow() {
        gui::CanvasPointerShape state;
        state.toolCursor = QCursor(Qt::ArrowCursor);
        check(
            gui::canvasPointerCursor(state).shape() == Qt::ArrowCursor,
            QStringLiteral("a tool's arrow means 'no opinion', so the canvas's arrow applies")
        );
    }
};

QTEST_MAIN(TestCanvasCursor)
#include "canvas_cursor.moc"
