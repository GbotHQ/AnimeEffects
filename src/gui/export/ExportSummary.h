#ifndef GUI_EXPORT_EXPORTSUMMARY_H
#define GUI_EXPORT_EXPORTSUMMARY_H

#include <QSize>
#include <QString>
#include <QStringList>

#include "ctrl/ExportTarget.h"

namespace ctrl {
namespace exporting {
struct OutputSpec;
}
} // namespace ctrl::exporting

namespace gui {

// What the settings page says about the export, in plain language.
//
// This replaces the old label/value facts panel. The base view states the
// DELIVERABLE - how long, how many frames, what kind of file, how big, and
// whether it fits the destination - and never names a codec, a container option
// or a CRF. Those belong to Advanced, where they are controls rather than
// prose.
//
// One builder, used by the form model and by its test, so "the summary said it
// fits" and "the export fits" are answers about the same plan.
struct ExportSummary {
    // The headline pieces. Empty means "not applicable" and is omitted from the
    // joined line rather than printed as a dash.
    QString durationText; // "3.0 s"
    QString framesText;   // "72 frames" (numerus: "1 frame")
    QString artifactText; // "MP4 video", "PNG sequence", "GIF animation"
    QString estimateText; // "182 KB estimated" (only when the encoder's rate is known)

    // The one sentence under the rows: "3.0 s, 72 frames, MP4 video, 182 KB estimated".
    QString headline;
    // "Fits Telegram's 2 GB limit." / "Over Telegram's 2 GB limit." / "".
    QString capText;
    // The destination's own notes, for the Details disclosure.
    QStringList notes;
    // Caveats that belong beside the Export button (a dropped capability, an
    // UNVERIFIED destination). The form renders them inline.
    QStringList warnings;

    // The output's own numbers, for the Advanced section's stated size.
    QString sizeText; // "1920 × 1080"
    QString fpsText;  // "24 fps" (empty for an artifact that has no rate)
    // The destination's published pre-encode ceilings (resolution / fps /
    // duration / frames / bytes), always on the base view. Empty when the row
    // publishes none.
    QString limitsText;
    // The effective output after caps trimmed frames or lowered fps, with the
    // reason. Empty when the plan honors every requested value.
    QString effectiveText;
    // The loop contract for an animated image (GIF/APNG/WebP), e.g.
    // "Loops forever", "Loop count 4 (required)". Empty for other artifacts.
    QString loopText;
    // The resolved quality/bitrate statement for the base row ("CRF 23",
    // "WebP quality 68", "GIF palette 194 colours", "1500 kbps"), empty when
    // the format has no quality control.
    QString qualityText;
};

// Build the summary from the plan the form is about to execute. `aSourceFps` is
// the project's rate (duration is project time, not output time); `aSizeCap` is
// the user's byte ceiling (0 = none).
ExportSummary buildExportSummary(const ctrl::ExportPlan& aPlan, const ctrl::ExportTarget& aTarget,
                                 const ctrl::ExportRequest& aRequest, int aSourceFps,
                                 qint64 aSizeCap, bool aFitUnderLimit = true,
                                 bool aFitQuality = true, bool aFitScale = false,
                                 bool aFitFrames = false);

// The result page's size-against-the-limit line, as a pure function: what was
// written, the limit that applied (the user's cap or the destination's), and
// whether it was exceeded. Empty when no limit applied. `oOverCap` may be null.
QString exportCapText(qint64 aBytes, qint64 aCapBytes, bool aUserCap,
                      const QString& aDestinationLabel, bool* oOverCap);

// "Fitted in N attempts." only for a capped export that needed more than one;
// empty otherwise. A single attempt is not an achievement worth a line.
QString exportFitText(int aAttempts, qint64 aUserCapBytes);

// The winning attempt's facts: final bytes against the limit, resolution, fps
// (omitted for an artifact with no rate), frame count, duration, quality/
// bitrate, attempt count and which levers changed. Terse one-line copy, never
// only "Fitted in N attempts."
QString exportFitReport(bool aFitRan, int aAttempts, qint64 aBytes, qint64 aLimitBytes,
                        bool aLimitFromDestination, const QString& aDestinationLabel,
                        const QSize& aSize, int aFps, int aFrames, double aDurationSeconds,
                        const QString& aQualityText, const QStringList& aLevers);

} // namespace gui

#endif // GUI_EXPORT_EXPORTSUMMARY_H
