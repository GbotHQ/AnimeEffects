#ifndef CTRL_EXPORT_EXPORTPLANNER_H
#define CTRL_EXPORT_EXPORTPLANNER_H

#include <QCoreApplication>
#include "ctrl/export/ExportTypes.h"

namespace ctrl {
namespace exporting {

// The one place an ExportSpec becomes technical settings.
//
// Destination mode and manual mode both end in a ctrl::ExportTarget, because
// planExport() is the only planner: manual mode constructs a synthetic "custom"
// row from the container/codec instead of growing a second code path. The job,
// the fit loop and the UI then all read the same ctrl::ExportPlan.
class ExportPlanner {
    // Strings filed under this class, not under the enclosing namespace.
    Q_DECLARE_TR_FUNCTIONS(ExportPlanner)

public:
    // The synthetic row manual mode resolves to. Exposed so the form model can
    // state the same codecs/limits the planner will use.
    static ctrl::ExportTarget customTarget(const ExportSpec& aSpec);

    // The target a spec names: its own row, the table's row for its id, or the
    // custom row. A non-empty `aError` means the spec cannot be planned.
    static ctrl::ExportTarget resolveTarget(const ExportSpec& aSpec, QString* aError);

    // Fill the project-derived request fields (source size, source fps, the
    // playhead clamp, mute) and plan. On success `aSpec` holds the normalized
    // request the rest of the engine reads.
    static bool prepare(const ProjectFacts& aFacts, ExportSpec* aSpec,
                        ctrl::ExportPlan* aPlan, ExportError* aError);

    // The same normalization and planning, for a caller that wants the PLAN
    // rather than a pass/fail: the form computes its summary from a plan that may
    // carry an error, and shows that error inline instead of failing. The spec's
    // request fields are normalized exactly as prepare() normalizes them, so the
    // form's preview and the job's execution are one path.
    static ctrl::ExportPlan planFor(const ProjectFacts& aFacts, ExportSpec* aSpec);

    // A manual spec's explicit encoder answers (bitrate, codec tag, private
    // options) win over the quality intent, which must not silently replace
    // them. Shared with planFor so the form and the job cannot disagree.
    static void applyManualOverrides(const ExportSpec& aSpec, ctrl::ExportPlan* aPlan);

    // The codec's Advanced controls (profile, level, keyframe interval,
    // two-pass, colour description) applied to an already-planned export. Runs
    // AFTER applyManualOverrides so a manual bitrate is visible to the two-pass
    // decision, and is shared by planFor and the legacy exportWithFit path.
    // Every unsupported value is either an error (the control cannot be honoured
    // and the user can fix it) or a visible note (a stale value was dropped).
    static void applyEncoderControls(const ctrl::ExportRequest& aRequest,
                                     ctrl::ExportPlan* aPlan);

    // The output file extension an artifact writes. A video's extension comes
    // from the resolved container; an image artifact's from its suffix.
    static QString artifactExtension(const ctrl::ExportPlan& aPlan);

    static bool isImageArtifact(const ctrl::ExportPlan& aPlan) {
        return aPlan.artifact != ctrl::ArtifactKind::Video;
    }
};

} // namespace exporting
} // namespace ctrl

#endif // CTRL_EXPORT_EXPORTPLANNER_H
