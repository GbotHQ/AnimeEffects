#ifndef CTRL_EXPORT_EXPORTTYPES_H
#define CTRL_EXPORT_EXPORTTYPES_H

#include <QColor>
#include <QList>
#include <QMap>
#include <QMetaType>
#include <QSize>
#include <QString>
#include <QStringList>

#include "ctrl/ExportTarget.h" // ExportRequest, ExportTarget, ArtifactKind, QualityBucket
#include "util/Range.h"

// The value types the export engine passes around.
//
// The namespace is `exporting`, not `export`: `export` is a C++ keyword, so
// `ctrl::export::ExportJob` cannot be spelled. The directory is still
// `src/ctrl/export/`; only the namespace differs from the plan's shorthand.
namespace ctrl {
namespace exporting {

// What to do when the destination name already exists.
//
// Ask is NOT answered here: the engine has no dialog. A job started with Ask
// and an existing target fails with ExportError::OutputExists and the UI
// resolves the question before starting again. That keeps the prompt out of
// the engine and keeps a headless run deterministic.
enum class OverwritePolicy { Ask, Replace, KeepBoth };

// How the frames are held while an encoder runs. Stream writes each rendered
// frame straight into the sink (no copy is kept); Memory and Disk capture the
// frames so a byte cap can re-encode them. A capped export cannot stream: the
// fit loop needs the frames again after it has measured the first file.
enum class CapturePolicy { Stream, Memory, Disk };

struct OutputSpec {
    // A FILE for video and still, a DIRECTORY for a sequence. The extension is
    // an OUTPUT of the artifact, not an input: OutputTransaction reconciles the
    // typed name to the artifact's own extension before anything is written.
    QString path;
    // The sequence's file stem. Empty = the destination directory's base name.
    QString imageStem;
    OverwritePolicy overwrite = OverwritePolicy::KeepBoth;
    // Reopen the temporary artifact and check it structurally before it is
    // committed. On by default: "the file exists" is not a result.
    bool verify = true;
    // Sequence numbering. The defaults are the ones the exporter has always
    // written (0001, four digits); Advanced exposes them.
    int startNumber = 1;
    int digits = 4;
    CapturePolicy capture = CapturePolicy::Stream;
    // The image writers' quality (0-100, -1 = the writer's default). PNG ignores
    // it, JPEG and WebP do not; it is a technical encoder setting, so it lives
    // beside the other output policy rather than in the UI.
    int imageQuality = -1;
};

// One export, completely described. Destination mode fills `target`; manual
// mode leaves it empty and names a container/codec instead. Both are unified by
// ExportPlanner, so the job has exactly one path.
struct ExportSpec {
    ctrl::ExportTarget target;
    // Manual mode only, and only read when `target.id` is empty:
    //   "mp4", "webm", "gif", "apng", "webp", ...  a muxed video/anim container
    //   "image/png", "image/jpg"                   a numbered image sequence
    // The image/ prefix is the same marker the old form used: it names the
    // artifact (Qt image writers) rather than a container to mux.
    QString manualContainer;
    QString manualCodec;
    // Manual mode's explicit encoder settings. A value here is the user's own
    // answer, not a default, so it wins over the quality intent (which fills a
    // knob only when the user did not).
    QString manualPixFmt;
    QMap<QString, QString> manualEncOptions;
    QString manualCodecTag;
    ctrl::AudioSpec manualAudioSpec;
    int manualBitrateKbps = 0;
    ctrl::ExportRequest request;
    ctrl::QualityBucket quality = ctrl::QualityBucket::Balanced;
    OutputSpec output;
    // The only audio restriction there is. Whether a soundtrack is INCLUDED is
    // derived by the plan (the project has tracks, the destination accepts
    // them, the user did not mute); there is no "want audio" field that could
    // contradict it.
    bool mute = false;
    // A user-chosen file-size ceiling, in bytes. 0 = the destination's stated
    // cap is a fact only, and the export is written once. A positive value
    // enables the fit loop, which re-encodes from a captured frame store.
    qint64 sizeCapBytes = 0;
    // Explicit fit options. When a byte limit applies (the user's sizeCapBytes
    // or the destination's caps.maxBytes with fitUnderLimit on), the job fits by
    // these levers only: quality/bitrate is allowed by default (it changes
    // neither composition nor timing), while scaling and dropping frames require
    // explicit consent. Defaults keep an old caller safe: no silent scale/stride.
    bool fitUnderLimit = true;
    bool fitQuality = true;
    bool fitScale = false;
    bool fitFrames = false;
    // Where the technical log is written, when the caller wants one. The engine
    // never chooses an app-data location: that is the GUI's policy.
    QString logPath;
};

// The facts the engine needs about the document but not the document itself.
// A test can supply these without constructing a core::Project (which needs a
// GL context for an imported image).
struct ProjectFacts {
    QSize imageSize;
    int fps = 24;
    util::Range frameRange;
};

enum class ExportStatus { Ok, Canceled, Failed };

struct ExportFile {
    QString path;
    qint64 bytes = 0;
    int frames = 0;
};

// A typed failure with a user-facing sentence and a technical detail. The
// engine returns values; the UI decides how to show them.
struct ExportError {
    enum Code {
        None,
        InvalidSpec,      // the spec cannot be planned (no frames, no target, ...)
        InvalidOutput,    // the destination is unusable (missing dir, not writable, ...)
        OutputExists,     // Ask policy and the target exists: the UI must resolve it
        EncoderOpenFailed,
        EncodeFailed,     // a frame was refused / the muxer failed mid-export
        WriteFailed,      // a still/sequence image could not be written
        VerifyFailed,     // the temporary artifact did not reopen correctly
        AudioFailed,      // the mixer or the audio stream refused the data
        Canceled,
        Internal
    };

    Code code = None;
    QString message; // one sentence, user-facing
    QString detail;  // what to do, or the technical reason

    bool isEmpty() const { return code == None; }
    explicit operator bool() const { return code != None; }
};

struct ExportResult {
    ExportStatus status = ExportStatus::Failed;
    QList<ExportFile> files;
    double durationSeconds = 0;
    QStringList warnings;
    ExportError error;
    int attempts = 0; // fit re-encodes
    // What the committed artifact actually holds, filled by the job from the
    // winning attempt / stream plan (result page and log report these).
    QSize outputSize;
    int outputFps = 0;
    int outputFrames = 0;
    int outputStride = 1;
    QString qualityText;
    qint64 fitLimitBytes = 0;      // limit the job fitted against (0 = none)
    bool fitLimitIsDestination = false;
    bool fitRan = false;
    QStringList fitLevers;         // which levers changed: quality/scale/frames/dither
    QString logPath;
    QString log;

    bool ok() const { return status == ExportStatus::Ok; }
    QString outputPath() const { return files.isEmpty() ? QString() : files.first().path; }
    qint64 totalBytes() const {
        qint64 total = 0;
        for (const ExportFile& f : files) total += f.bytes;
        return total;
    }
};

enum class ValidationSeverity { Info, Warning, Error };

// One thing the form can point at. `fieldId` names the control to mark
// ("output.path", "size.width", "audio"), never a sentence fragment: the view
// owns the words, the model owns the mapping.
struct ValidationIssue {
    QString fieldId;
    QString message;
    QString detail;
    ValidationSeverity severity = ValidationSeverity::Error;
};

enum class ExportStage {
    Preparing,
    Rendering,
    Encoding,
    Fitting,
    Finalizing,
    Done,
    Canceled,
    Failed
};

struct ExportProgress {
    ExportStage stage = ExportStage::Preparing;
    int framesDone = 0;
    int framesTotal = 0;
    int attempt = 0;
    int attempts = 0;
    // A two-pass encode's pass index (1-based) and total; 0/0 = not a pass
    // encode. The progress page names the pass so a doubled encode time has a
    // visible reason.
    int pass = 0;
    int passes = 0;
    qint64 elapsedMs = 0;
    qint64 etaMs = -1; // -1 = unknown, and the UI says so
};

QString exportStageName(ExportStage aStage);

// The number of OUTPUT frames a selection yields when the export's rate differs
// from the project's. The selection's frames are packed back to back, so the
// duration is frames/sourceFps and the output count is that duration times the
// output rate. This one formula is used by the renderer, the audio timeline and
// the result's duration; two of them drifting apart is how sound and picture
// came out different lengths.
inline int resampledFrameCountFor(int aSelected, int aSourceFps, int aOutputFps) {
    if (aSelected <= 0) return 0;
    const int source = aSourceFps > 0 ? aSourceFps : 24;
    const int output = aOutputFps > 0 ? aOutputFps : source;
    if (source == output) return aSelected;
    const double exact = (double)aSelected * (double)output / (double)source;
    const int count = (int)(exact + 0.5);
    return count < 1 ? 1 : count;
}

inline int resampledFrameCount(const ctrl::FrameSelection& aSelection, int aSourceFps,
                               int aOutputFps) {
    return resampledFrameCountFor(aSelection.total(), aSourceFps, aOutputFps);
}

} // namespace exporting
} // namespace ctrl

Q_DECLARE_METATYPE(ctrl::exporting::ExportProgress)
Q_DECLARE_METATYPE(ctrl::exporting::ExportResult)

#endif // CTRL_EXPORT_EXPORTTYPES_H
