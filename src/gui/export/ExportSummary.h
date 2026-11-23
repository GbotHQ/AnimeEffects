#ifndef GUI_EXPORT_EXPORTSUMMARY_H
#define GUI_EXPORT_EXPORTSUMMARY_H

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
};

// Build the summary from the plan the form is about to execute. `aSourceFps` is
// the project's rate (duration is project time, not output time); `aSizeCap` is
// the user's byte ceiling (0 = none).
ExportSummary buildExportSummary(const ctrl::ExportPlan& aPlan, const ctrl::ExportTarget& aTarget,
                                 const ctrl::ExportRequest& aRequest, int aSourceFps,
                                 qint64 aSizeCap);

// The result page's size-against-the-limit line, as a pure function: what was
// written, the limit that applied (the user's cap or the destination's), and
// whether it was exceeded. Empty when no limit applied. `oOverCap` may be null.
QString exportCapText(qint64 aBytes, qint64 aCapBytes, bool aUserCap,
                      const QString& aDestinationLabel, bool* oOverCap);

// "Fitted in N attempts." only for a capped export that needed more than one;
// empty otherwise. A single attempt is not an achievement worth a line.
QString exportFitText(int aAttempts, qint64 aUserCapBytes);

} // namespace gui

#endif // GUI_EXPORT_EXPORTSUMMARY_H
