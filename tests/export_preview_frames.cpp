// The preview's sampling policy, headless.
//
// The strip shows up to three output frames. This gate exists because a probe
// screenshot (a full 0..200 range, labelled Frame 0/100/200) looked exactly
// like hardcoded project frames. The samples are positions in the plan's OUTPUT;
// the caption is the SELECTED project frame at that position. The cases below
// are the ones that prove it: a subrange, a shifted range, two ranges with a gap,
// an fps conversion, a still and a sequence. Every caption must belong to the
// plan's own selection.
//
// harness: Qt Test (QApplication: the plan types are Qt Gui application code),
// one slot per sampling contract; the helpers are pure functions.
#include <QApplication>
#include <QTest>
#include <QList>
#include <QTextStream>

#include <algorithm>

#include "ctrl/ExportTarget.h"
#include "ctrl/export/ExportPreviewFrames.h"
#include "ctrl/export/ExportTypes.h"

using namespace ctrl;
using namespace ctrl::exporting;

static QByteArray aeCheckMessage(const QString& aText) { return aText.toUtf8(); }

#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckMessage(what).constData(), __FILE__, __LINE__)

static ExportPlan makePlan(ArtifactKind aArtifact, const QList<FrameRange>& aRanges, int aFps) {
    ExportPlan plan;
    plan.artifact = aArtifact;
    plan.fps = aFps;
    plan.selection.ranges = aRanges;
    return plan;
}

static QString framesText(const QList<int>& aFrames) {
    QStringList parts;
    for (int frame : aFrames) parts << QString::number(frame);
    return parts.join(QLatin1Char(','));
}

static bool withinSelection(const FrameSelection& aSelection, int aFrame) {
    for (const FrameRange& range : aSelection.ranges) {
        if (aFrame >= range.first && aFrame <= range.last) return true;
    }
    return false;
}

class TestExportPreviewFrames : public QObject {
    Q_OBJECT

private slots:
    void countToPositions() {
        // ---- the count -> positions rule --------------------------------------
        check(previewOutputFrames(0).isEmpty(), QStringLiteral("no output frames, no samples"));
        check(previewOutputFrames(1) == QList<int>{0}, QStringLiteral("a one-frame artifact is one sample"));
        check(previewOutputFrames(2) == (QList<int>{0, 1}), QStringLiteral("two frames are two samples"));
        check(previewOutputFrames(3) == (QList<int>{0, 1, 2}),
              QStringLiteral("three frames are all three, not the same frame twice"));
        check(previewOutputFrames(11) == (QList<int>{0, 5, 10}),
              QStringLiteral("eleven output frames sample 0, 5, 10"));
        check(previewOutputFrames(201) == (QList<int>{0, 100, 200}),
              QStringLiteral("a full 201-frame range samples 0, 100, 200 (the screenshot's case)"));
    }

    void subrangeSamplesMove() {
        // ---- a subrange: the samples move WITH it ------------------------------
        {
            const ExportPlan plan = makePlan(ArtifactKind::Video, {FrameRange{50, 60}}, 24);
            const QList<int> samples = previewOutputFrames(plan.selection.total());
            check(framesText(samples) == QLatin1String("0,5,10"),
                  QStringLiteral("a 50..60 export still samples output 0/5/10 (%1)")
                      .arg(framesText(samples)));
            const QList<int> project = {previewProjectFrame(plan, 24, samples.at(0)),
                                        previewProjectFrame(plan, 24, samples.at(1)),
                                        previewProjectFrame(plan, 24, samples.at(2))};
            check(project == (QList<int>{50, 55, 60}),
                  QStringLiteral("and the captions are 50/55/60, not 0/100/200 (%1)")
                      .arg(framesText(project)));
        }
    }

    void shiftedRange() {
        // ---- a shifted range: 300..400 ----------------------------------------
        {
            const ExportPlan plan = makePlan(ArtifactKind::Video, {FrameRange{300, 400}}, 24);
            const QList<int> samples = previewOutputFrames(plan.selection.total());
            const QList<int> project = {previewProjectFrame(plan, 24, samples.at(0)),
                                        previewProjectFrame(plan, 24, samples.at(1)),
                                        previewProjectFrame(plan, 24, samples.at(2))};
            check(project == (QList<int>{300, 350, 400}),
                  QStringLiteral("a 300..400 export captions 300/350/400 (%1)")
                      .arg(framesText(project)));
        }
    }

    void twoRangesWithAGap() {
        // ---- two ranges with a gap --------------------------------------------
        {
            const ExportPlan plan =
                makePlan(ArtifactKind::Video, {FrameRange{10, 20}, FrameRange{100, 110}}, 24);
            const QList<int> samples = previewOutputFrames(plan.selection.total());
            check(plan.selection.total() == 22, QStringLiteral("two 11-frame ranges total 22"));
            check(samples == (QList<int>{0, 11, 21}),
                  QStringLiteral("the samples are 0/11/21 of the OUTPUT (%1)")
                      .arg(framesText(samples)));
            int outside = 0;
            for (int index : samples) {
                const int frame = previewProjectFrame(plan, 24, index);
                if (!withinSelection(plan.selection, frame)) ++outside;
            }
            check(outside == 0,
                  QStringLiteral("every caption belongs to one of the selected ranges (no excluded frame)"));
            const QList<int> project = {previewProjectFrame(plan, 24, samples.at(0)),
                                        previewProjectFrame(plan, 24, samples.at(1)),
                                        previewProjectFrame(plan, 24, samples.at(2))};
            check(project == (QList<int>{10, 100, 110}),
                  QStringLiteral("the captions are the selected frames at those positions (%1)")
                      .arg(framesText(project)));
        }
    }

    void fpsConversion() {
        // ---- an fps conversion: 60 -> 24 --------------------------------------
        {
            const ExportPlan plan = makePlan(ArtifactKind::Video, {FrameRange{0, 200}}, 24);
            const int count = resampledFrameCount(plan.selection, 60, 24);
            const QList<int> samples = previewOutputFrames(count);
            check(count > 1 && samples.size() == 3,
                  QStringLiteral("a 60->24 export has %1 output frames").arg(count));
            int outside = 0;
            int previous = -1;
            for (int index : samples) {
                const int frame = previewProjectFrame(plan, 60, index);
                if (!withinSelection(plan.selection, frame)) ++outside;
                if (frame < previous) ++outside;
                previous = frame;
            }
            check(outside == 0,
                  QStringLiteral("the resampled samples stay inside the selected frames and in order"));
            check(previewProjectFrame(plan, 60, 0) == 0,
                  QStringLiteral("the first output frame is project frame 0"));
            check(previewProjectFrame(plan, 60, count - 1) <= 200,
                  QStringLiteral("the last output frame is not past the selected range"));
        }
    }

    void stillIsThePlayhead() {
        // ---- a still is one frame, the playhead's ------------------------------
        {
            const ExportPlan plan = makePlan(ArtifactKind::Still, {FrameRange{42, 42}}, 24);
            check(previewOutputFrames(1) == QList<int>{0}, QStringLiteral("a still is one output frame"));
            check(previewProjectFrame(plan, 24, 0) == 42,
                  QStringLiteral("and its caption is the selected still frame, not 0"));
        }
    }

    void sequenceMapsOutputToSelected() {
        // ---- a sequence maps output N to selected N ---------------------------
        {
            const ExportPlan plan =
                makePlan(ArtifactKind::Sequence, {FrameRange{5, 7}, FrameRange{20, 21}}, 24);
            const QList<int> samples = previewOutputFrames(plan.selection.total());
            check(samples == (QList<int>{0, 2, 4}), QStringLiteral("five selected frames sample 0/2/4"));
            const QList<int> project = {previewProjectFrame(plan, 24, 0),
                                        previewProjectFrame(plan, 24, 2),
                                        previewProjectFrame(plan, 24, 4)};
            check(project == (QList<int>{5, 7, 21}),
                  QStringLiteral("a sequence captions the selected project frames (%1)")
                      .arg(framesText(project)));
        }
    }

    void outOfRangeClamps() {
        // ---- an out-of-range index clamps, never escapes the selection --------
        {
            const ExportPlan plan = makePlan(ArtifactKind::Video, {FrameRange{50, 60}}, 24);
            check(previewProjectFrame(plan, 24, -1) == 50, QStringLiteral("a negative index clamps to the first frame"));
            check(previewProjectFrame(plan, 24, 999) == 60, QStringLiteral("an index past the end clamps to the last"));
        }
    }
};

QTEST_GUILESS_MAIN(TestExportPreviewFrames)
#include "export_preview_frames.moc"
