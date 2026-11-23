#ifndef CTRL_EXPORT_CAPCONTROLLER_H
#define CTRL_EXPORT_CAPCONTROLLER_H

#include <QCoreApplication>
#include <QImage>
#include <QList>
#include <QSize>
#include <QString>
#include <QStringList>

#include <functional>

#include "ctrl/ExportTarget.h"
#include "ctrl/export/ExportTypes.h"

namespace ctrl {
namespace exporting {

// One encode the fit loop asks for.
//
// The frames are NOT materialised here: an attempt is a count and a provider,
// so a long export can keep its capture on disk and hand the encoder one frame
// at a time. A list would have forced the whole set back into memory at the
// exact moment the disk store was chosen to avoid that.
struct FitAttempt {
    int frameCount = 0;
    // `aIndex` is 0..frameCount-1 within THIS attempt: already strided and at
    // the art size the attempt asks for.
    std::function<bool(int aIndex, QImage* aImage)> frameAt;
    QSize outputSize;
    QSize artSize; // empty = the art was not drawn at a reduced size
    int stride = 1;
    int fps = 0; // the surviving frames' rate (fps / stride)
    // The value of the knob in `quality` for this attempt. For a codec's own
    // knob it is that knob's unit (CRF, QP, palette size); for the synthetic
    // "bitrate" knob of a target-bitrate export it is KILOBITS PER SECOND.
    int qualityValue = -1;
    // GIF only: -1 = the spec's dither, 0/1/2 = the fit loop's reduction. A
    // hard cap may be met by dropping dithering before shrinking the art.
    int dither = -1;
    // The knob the attempt turns: the codec's own quality knob, or the synthetic
    // "bitrate" one whose option is `"bitrate"` (see CapController::run).
    const ctrl::QualityControl* quality = nullptr;
    QString phase; // "initial", "quality", "scale", "frames", "final"
};

// Fit an already-rendered set of frames under a destination's hard byte cap.
//
// The degradation order and the search are the ones the old exportWithFit()
// implemented and its tests pinned: quality first, then scale, then frames, and
// every step decided by a REAL encode rather than by a model of the curve. What
// changed is the boundary: the loop no longer knows how to write a file. It
// asks `aEncode` to write one attempt, which is what lets the job use the same
// sinks as an uncapped export and keeps encoder fallbacks in one place.
class CapController {
    // Strings filed under this class, not under the enclosing namespace.
    Q_DECLARE_TR_FUNCTIONS(CapController)

public:
    // Write one attempt. `aBytes` receives the produced size; a failure sets
    // `aError` (user-facing) and may set `aLogNote` (an encoder step-down).
    using EncodeFn = std::function<bool(const FitAttempt&, qint64* aBytes, QString* aError,
                                        QString* aLogNote)>;
    // The captured frame at `aIndex` (0..aFrameCount-1), at the render size.
    using FrameAtFn = std::function<bool(int aIndex, QImage* aImage)>;
    // The loop's own progress unit: the step's log line, the attempt just
    // completed, and the hard bound. An attempt's cost is not constant, so a
    // count is the honest progress (a time bar would be a guess).
    using StepFn = std::function<void(const QString& aStep, int aAttempt, int aMaxAttempts)>;

    // The search's hard bound, stated to the UI so "attempt 12 of 16" is true.
    static constexpr int kMaxAttempts = 16;
    using CancelFn = std::function<bool()>;
    using CleanupFn = std::function<void()>;

    // `aPlan` must already be planned for `aTarget` (the caller may have
    // replaced `aTarget.caps.maxBytes` with the user's own ceiling). Frames are
    // in output order and arrive at the plan's render size.
    static ctrl::FitResult run(const ctrl::ExportTarget& aTarget,
                               const ctrl::ExportPlan& aPlan,
                               const ctrl::ExportRequest& aRequest,
                               int aFrameCount, const FrameAtFn& aFrameAt,
                               const EncodeFn& aEncode,
                               const StepFn& aOnStep = StepFn(),
                               const CancelFn& aShouldCancel = CancelFn(),
                               const CleanupFn& aCleanup = CleanupFn());
};

} // namespace exporting
} // namespace ctrl

#endif // CTRL_EXPORT_CAPCONTROLLER_H
