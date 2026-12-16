#ifndef CTRL_EXPORT_EXPORTVERIFIER_H
#define CTRL_EXPORT_EXPORTVERIFIER_H

#include <QSize>
#include <QString>

#include "ctrl/export/ExportTypes.h"

namespace ctrl {
namespace exporting {

// What the temporary artifact is expected to be. Everything here comes from
// the plan and the job's own winning attempt/produced frame count, never from
// re-reading the file: a check that reads its expectation out of the thing it
// checks proves nothing.
struct VerifyExpectation {
    ctrl::ArtifactKind artifact = ctrl::ArtifactKind::Video;
    QSize size;
    int outputFrames = 0;
    int fps = 0;
    double durationSeconds = 0;
    bool hasAudio = false;
    QString container;
    QString imageSuffix;
    // Resolved loop contract for an animated container (-1 play once, 0
    // infinite, >0 loop count); compared with the container's raw field.
    int loopCount = 0;
    // The temporary files produced (one for video/still/GIF, one per frame for
    // a sequence).
    QList<ExportFile> produced;
};

// Reopen the temporary artifact and check the structural facts that decide
// whether it is a file or a partial: a readable video stream at the expected
// size, an audio stream exactly when the plan says so, a duration within a
// frame, every expected sequence frame readable at one size. A failure is a
// Failed result with the reason, and the caller deletes the temporary output.
bool verifyArtifact(const QString& aTempPath, const VerifyExpectation& aExpected,
                    ExportError* aError);

} // namespace exporting
} // namespace ctrl

#endif // CTRL_EXPORT_EXPORTVERIFIER_H
