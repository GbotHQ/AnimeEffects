#ifndef CTRL_EXPORT_AUDIOTIMELINE_H
#define CTRL_EXPORT_AUDIOTIMELINE_H

#include <QCoreApplication>
#include <QVector>

#include "ctrl/export/ExportTypes.h"
#include "media/AudioMixer.h"

namespace ctrl {
namespace exporting {

// The mapping between project frames, output frames and samples, in one place.
//
// A selection is a list of ranges packed back to back, so output frame i is not
// project frame i. Audio is mixed against the same mapping as the picture:
// each range contributes one window, placed in project time (a track that
// begins before the window is clipped into it, not dropped), and the windows
// are laid into one buffer at the output positions the picture gives them. The
// buffer's length is the video's length — not one range's, and not the
// project's rate — which is what keeps sound and picture together across an fps
// change and across a gapped selection.
class AudioTimeline {
    // Strings filed under this class, not under the enclosing namespace.
    Q_DECLARE_TR_FUNCTIONS(AudioTimeline)

public:
    AudioTimeline(const ctrl::FrameSelection& aSelection, int aSourceFps, int aOutputFps);

    int selectedFrameCount() const { return int(mIndices.size()); }
    int outputFrameCount() const;
    double outputDurationSeconds() const;

    // The (possibly fractional) project frame output frame `aOutputFrame` is
    // rendered from. Exposed for the probe/tests that compare sound and picture
    // placement; the renderer uses the same formula.
    double projectPositionAt(int aOutputFrame) const;

    // Mix the whole export into one interleaved float buffer. `aWarnings`
    // receives one entry per track that could not be decoded (and one when no
    // track produced any sound); a bad track is a warning, never a failed
    // export. A configuration error is a failed mix.
    bool mix(const QVector<media::AudioMixer::Track>& aTracks, int aSampleRate, int aChannels,
             QVector<float>* aOut, QStringList* aWarnings, ExportError* aError) const;

    // The sample positions each range contributes, for the duration checks.
    struct Window {
        int projectFirst = 0;
        int projectCount = 0;
        int outputFirst = 0;
        int outputCount = 0;
    };
    QList<Window> windows() const { return mWindows; }

private:
    ctrl::FrameSelection mSelection;
    QList<int> mIndices;
    int mSourceFps = 24;
    int mOutputFps = 24;
    QList<Window> mWindows;
};

} // namespace exporting
} // namespace ctrl

#endif // CTRL_EXPORT_AUDIOTIMELINE_H
