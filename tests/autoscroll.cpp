// The edge-autoscroll rule both views share (ctrl/AutoScroll.h).
// harness: Qt Test APPLESS - the rule is a pure function of QPoint/QRect and a
// caller-supplied timestamp, so no application object exists at all.
//
// The timeline and the graph panel must scroll at the same distance, the same
// speed and in the same direction while a marquee is dragged, so the rule is one
// pure function. This gate pins its sign convention and its acceleration; the
// two hosts only apply the returned delta.
#include <QPoint>
#include <QRect>
#include <QTest>
#include <cstdio>
#include "ctrl/AutoScroll.h"

class TestAutoScroll: public QObject {
    Q_OBJECT

    // Positive reveals RIGHT and BELOW, negative LEFT and ABOVE.
    static const QRect& viewport() {
        static const QRect rect(100, 50, 800, 600);
        return rect;
    }

private slots:
    void initTestCase() {
        // The old harness reported the rule's own constants; they are setup, not a
        // contract, so the report stays here rather than becoming a case.
        std::printf(
            "autoscroll: shared edge rule: margin=%d max=%d interval=%dms dwell=%dms, signs "
            "(+right/+down), monotone acceleration, direction-aware dwell/re-entry\n",
            ctrl::autoscroll::kEdgeMargin, ctrl::autoscroll::kMaxStep,
            ctrl::autoscroll::kIntervalMs, ctrl::autoscroll::kDwellMs
        );
    }

    void middleOfTheViewIsNotAnEdge() {
        const QRect& view = viewport();
        QVERIFY(ctrl::autoscroll::edgeStep(QPoint(500, 350), view).isNull());
    }

    void signConvention() {
        using namespace ctrl::autoscroll;
        const QRect& view = viewport();
        const Step right = edgeStep(QPoint(view.right() - 1, 350), view);
        QVERIFY(right.x > 0);
        QCOMPARE(right.y, 0);
        const Step left = edgeStep(QPoint(view.left() + 1, 350), view);
        QVERIFY(left.x < 0);
        QCOMPARE(left.y, 0);
        const Step bottom = edgeStep(QPoint(500, view.bottom() - 1), view);
        QVERIFY(bottom.y > 0);
        QCOMPARE(bottom.x, 0);
        const Step top = edgeStep(QPoint(500, view.top() + 1), view);
        QVERIFY(top.y < 0);
        QCOMPARE(top.x, 0);
    }

    void cornerScrollsBothAxesAtTheFastestStep() {
        using namespace ctrl::autoscroll;
        const QRect& view = viewport();
        const Step corner = edgeStep(QPoint(view.right(), view.bottom()), view);
        QCOMPARE(corner.x, kMaxStep);
        QCOMPARE(corner.y, kMaxStep);
    }

    void accelerationIsMonotone() {
        using namespace ctrl::autoscroll;
        // Moving deeper into the margin speeds up, and the margin's inner
        // boundary is the slowest step, not zero (zero would make the first
        // pixel of the band dead).
        int previous = 0;
        for (int distance = kEdgeMargin; distance >= 0; --distance) {
            const int speed = speedForDistance(distance);
            QVERIFY2(speed >= kMinStep, qPrintable(QStringLiteral("distance %1: %2").arg(distance).arg(speed)));
            QVERIFY2(speed <= kMaxStep, qPrintable(QStringLiteral("distance %1: %2").arg(distance).arg(speed)));
            if (distance < kEdgeMargin)
                QVERIFY2(speed >= previous,
                         qPrintable(QStringLiteral("distance %1: %2 after %3").arg(distance).arg(speed).arg(previous)));
            previous = speed;
        }
    }

    void marginBoundariesAreTheEndpoints() {
        using namespace ctrl::autoscroll;
        QCOMPARE(speedForDistance(kEdgeMargin), kMinStep);
        QCOMPARE(speedForDistance(0), kMaxStep);
    }

    void outsideTheViewportKeepsTheMaximumStep() {
        using namespace ctrl::autoscroll;
        const QRect& view = viewport();
        // Dragging past the edge must not stick: a marquee can leave the widget.
        const Step outside = edgeStep(QPoint(view.right() + 100, view.bottom() + 100), view);
        QCOMPARE(outside.x, kMaxStep);
        QCOMPARE(outside.y, kMaxStep);
    }

    void aDegenerateViewportHasNoBand() {
        QVERIFY(ctrl::autoscroll::edgeStep(QPoint(0, 0), QRect()).isNull());
    }

    void dwellIsDirectionAware() {
        using namespace ctrl::autoscroll;
        // A drag along the top edge must not scroll up.
        const QRect& view = viewport();
        EdgeDwell horizontal;
        const QPoint topEdge(view.center().x(), view.top() + 2);
        horizontal.observe(topEdge, view, 1000); // press baseline
        horizontal.observe(QPoint(topEdge.x() + 40, topEdge.y()), view, 1016);
        QVERIFY(!horizontal.inEdge());
        QVERIFY(horizontal.update(QPoint(topEdge.x() + 40, topEdge.y()), view, 2000).isNull());
    }

    void dwellArmsOnApproachAndWaits() {
        using namespace ctrl::autoscroll;
        // Moving toward an edge arms it and waits kDwellMs.
        const QRect& view = viewport();
        EdgeDwell approach;
        const QPoint rightNear(view.right() - 6, view.center().y());
        const QPoint rightEdge(view.right() - 1, view.center().y());
        approach.observe(rightNear, view, 1000); // baseline, in the band but not armed
        QVERIFY(!approach.inEdge());
        approach.observe(rightEdge, view, 1016); // moved toward the right edge
        QVERIFY(approach.inEdge());
        QVERIFY(approach.update(rightEdge, view, 1016 + kDwellMs - 1).isNull());
        QVERIFY(!approach.update(rightEdge, view, 1016 + kDwellMs).isNull());
    }

    void movingBackInwardDisarmsTheAxis() {
        using namespace ctrl::autoscroll;
        const QRect& view = viewport();
        EdgeDwell approach;
        const QPoint rightNear(view.right() - 6, view.center().y());
        const QPoint rightEdge(view.right() - 1, view.center().y());
        approach.observe(rightNear, view, 1000);
        approach.observe(rightEdge, view, 1016);
        // Still inside the band, but no longer pressing toward the edge.
        approach.observe(QPoint(rightEdge.x() - 4, rightEdge.y()), view, 1200);
        QVERIFY(!approach.inEdge());
        QVERIFY(approach.update(QPoint(rightEdge.x() - 4, rightEdge.y()), view, 2000).isNull());
    }

    void reEnteringWaitsTheDwellAgain() {
        using namespace ctrl::autoscroll;
        const QRect& view = viewport();
        const QPoint rightEdge(view.right() - 1, view.center().y());
        EdgeDwell approach;
        approach.observe(QPoint(rightEdge.x() - 4, rightEdge.y()), view, 2000);
        approach.observe(rightEdge, view, 2200);
        QVERIFY(approach.inEdge());
        QVERIFY(approach.update(rightEdge, view, 2200 + kDwellMs - 1).isNull());
        QVERIFY(!approach.update(rightEdge, view, 2200 + kDwellMs).isNull());
    }

    void outsideTheViewCountsAsPushingPastTheEdge() {
        using namespace ctrl::autoscroll;
        const QRect& view = viewport();
        EdgeDwell outsideGate;
        const QPoint pastRight(view.right() + 8, view.center().y());
        outsideGate.observe(pastRight, view, 3000);
        QVERIFY(outsideGate.inEdge());
        QVERIFY(outsideGate.update(pastRight, view, 3000 + kDwellMs - 1).isNull());
        QCOMPARE(outsideGate.update(pastRight, view, 3000 + kDwellMs).x, kMaxStep);
    }
};

QTEST_APPLESS_MAIN(TestAutoScroll)

#include "autoscroll.moc"
