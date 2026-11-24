#ifndef ANIMEEFFECTS_SRC_MEDIA_AUDIOMIXER_H
#define ANIMEEFFECTS_SRC_MEDIA_AUDIOMIXER_H

#include <QVector>
#include <QString>

// In-process multi-track audio mixer over the linked libav* (avformat +
// avcodec + swresample). This is the library-side replacement for the removed
// per-track `ffmpeg` CLI remux chain: it decodes each enabled track, resamples
// it to a common rate/channel layout, offsets it by the track's start frame,
// applies its volume, and SUMS all tracks into one interleaved float buffer.
//
// GL-free and QCoreApplication-free, so it is unit-testable headless.
namespace media {

class AudioMixer {
public:
    struct Track {
        QString path;       // audio file (any format libav can demux/decode)
        int startFrame = 0; // offset, in project frames (clamp to 0 if negative)
        int endFrame = 0;   // 0 = to the end of the export range; else clamp
        float volume = 1.0f; // linear gain applied before mixing
        bool enabled = true;

        // The settings an editor UI collects, mapped onto a mixer track. It lives
        // here so the mapping is unit-testable without the GUI, and because the
        // per-track export switch is the one field that keeps getting lost on the
        // way: it was hardcoded true in the GUI's own converter, so a track the user
        // had marked "reference only" was still mixed into the exported file while
        // the plan counted it as excluded.
        //
        // aVolume is 0..1: the UI owns its own percentage curve.
        static Track fromSettings(const QString& aPath, float aVolume, int aStartFrame,
                                  int aEndFrame, bool aExportEnabled) {
            Track t;
            t.path = aPath;
            t.startFrame = aStartFrame;
            t.endFrame = aEndFrame;
            t.volume = aVolume;
            t.enabled = aExportEnabled;
            return t;
        }
    };

    struct Config {
        // The OUTPUT frame rate: the mixed buffer lasts totalFrames / fps.
        int fps = 24;
        // The PROJECT frame rate, i.e. the timebase of Track::startFrame and
        // Track::endFrame. 0 = the same as fps (the historical behaviour, and
        // what a caller with no fps conversion wants). They differ only when an
        // export resamples time; keeping them separate is what stops an audio
        // track's placement from drifting with the output rate (D6).
        int sourceFps = 0;
        // The project frame at output time 0. A track that starts before it is
        // mixed from the window's start (its first samples are skipped), not
        // dropped: exporting range 100-200 must keep a music bed that started
        // at frame 0 (D5).
        int firstFrame = 0;
        int totalFrames = 0; // output duration in frames; tracks clamp to this
        int sampleRate = 48000;
        int channels = 2;    // output channel count
    };

    AudioMixer();
    ~AudioMixer();
    AudioMixer(const AudioMixer&) = delete;
    AudioMixer& operator=(const AudioMixer&) = delete;

    // Mix all enabled tracks into the internal interleaved float buffer.
    // Returns false (with error()) if any field is invalid. Tracks that fail to
    // decode are skipped and named in `aFailedTracks`, so the caller can report
    // WHICH file was dropped instead of a count.
    bool mix(const QVector<Track>& aTracks, const Config& aConfig,
             QStringList* aFailedTracks = nullptr);

    // Interleaved float samples (channels interleaved). Ownership stays here.
    const float* samples() const { return mSamples.constData(); }
    int sampleCount() const { return mSampleCount; } // per channel
    int channels() const { return mChannels; }
    int sampleRate() const { return mSampleRate; }
    bool isSilent() const { return mSampleCount <= 0; }

    QString error() const { return mError; }

    // Convert a project frame to an output sample index (frame * sampleRate / fps).
    static qint64 frameToSamples(int aFrame, int aFps, int aSampleRate);

private:
    bool decodeTrackToFloats(const QString& aPath, int aOutRate, int aOutChannels,
                             QVector<float>& aOut, qint64& aOutCount,
                             QString* aErr) const;

    QVector<float> mSamples; // interleaved
    int mSampleCount = 0;
    int mChannels = 0;
    int mSampleRate = 0;
    QString mError;
};

} // namespace media

#endif
