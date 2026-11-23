#include "ctrl/export/AudioTimeline.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QSet>

#include <algorithm>
#include <cmath>

namespace ctrl {
namespace exporting {
namespace {

} // namespace

AudioTimeline::AudioTimeline(const ctrl::FrameSelection& aSelection, int aSourceFps,
                             int aOutputFps)
    : mSelection(aSelection),
      mIndices(aSelection.indices()),
      mSourceFps(aSourceFps > 0 ? aSourceFps : 24),
      mOutputFps(aOutputFps > 0 ? aOutputFps : mSourceFps) {
    // The output-frame span of each range. Cumulative counts, rounded to the
    // same mapping the renderer uses, so a range boundary lands on the same
    // frame in both.
    int cumulative = 0;
    for (const ctrl::FrameRange& range : aSelection.ranges) {
        const int count = range.valid() ? range.count() : 0;
        Window window;
        window.projectFirst = range.first;
        window.projectCount = count;
        window.outputFirst = resampledFrameCountFor(cumulative, mSourceFps, mOutputFps);
        window.outputCount =
            resampledFrameCountFor(cumulative + count, mSourceFps, mOutputFps)
            - window.outputFirst;
        cumulative += count;
        if (count > 0) mWindows.append(window);
    }
}

int AudioTimeline::outputFrameCount() const {
    return resampledFrameCount(mSelection, mSourceFps, mOutputFps);
}

double AudioTimeline::outputDurationSeconds() const {
    return mOutputFps > 0 ? double(outputFrameCount()) / double(mOutputFps) : 0.0;
}

double AudioTimeline::projectPositionAt(int aOutputFrame) const {
    const int count = int(mIndices.size());
    if (count <= 0) return 0.0;
    const double position =
        double(aOutputFrame) * double(mSourceFps) / double(std::max(1, mOutputFps));
    int base = (int)std::floor(position);
    base = std::clamp(base, 0, count - 1);
    const int next = std::min(base + 1, count - 1);
    const double frac = std::max(0.0, position - base);
    return double(mIndices[base]) + frac * double(mIndices[next] - mIndices[base]);
}

bool AudioTimeline::mix(const QVector<media::AudioMixer::Track>& aTracks, int aSampleRate,
                        int aChannels, QVector<float>* aOut, QStringList* aWarnings,
                        ExportError* aError) const {
    if (!aOut) {
        if (aError) {
            *aError = ExportError{ExportError::Internal, tr("No audio buffer was given."),
                                  QString()};
        }
        return false;
    }
    aOut->clear();
    if (aSampleRate <= 0 || aChannels <= 0) {
        if (aError) {
            *aError = ExportError{ExportError::AudioFailed,
                                  tr("The soundtrack has no usable sample rate or channel count."),
                                  QStringLiteral("rate=%1 channels=%2")
                                      .arg(aSampleRate)
                                      .arg(aChannels)};
        }
        return false;
    }
    const int outputFrames = outputFrameCount();
    if (outputFrames <= 0 || mIndices.isEmpty()) {
        if (aError) {
            *aError = ExportError{ExportError::InvalidSpec,
                                  tr("No frames selected for export."), QString()};
        }
        return false;
    }

    const qint64 totalSamples = qint64(outputFrames) * aSampleRate / std::max(1, mOutputFps);
    if (totalSamples <= 0) {
        if (aError) {
            *aError = ExportError{ExportError::AudioFailed, tr("The export has no duration."),
                                  QString()};
        }
        return false;
    }
    aOut->fill(0.0f, totalSamples * aChannels);

    QSet<QString> failedTracks;
    int enabledTracks = 0;
    for (const media::AudioMixer::Track& track : aTracks) {
        if (track.enabled && !track.path.isEmpty()) ++enabledTracks;
    }

    for (const Window& window : mWindows) {
        if (window.outputCount <= 0) continue;
        media::AudioMixer::Config cfg;
        cfg.fps = mOutputFps;
        cfg.sourceFps = mSourceFps;
        cfg.firstFrame = window.projectFirst;
        cfg.totalFrames = window.outputCount;
        cfg.sampleRate = aSampleRate;
        cfg.channels = aChannels;

        media::AudioMixer mixer;
        QStringList failed;
        if (!mixer.mix(aTracks, cfg, &failed)) {
            if (aError) {
                *aError = ExportError{ExportError::AudioFailed,
                                      tr("The soundtrack could not be mixed."), mixer.error()};
            }
            return false;
        }
        for (const QString& path : failed) failedTracks.insert(path);

        // The window starts on the output frame the picture gives it. The
        // chunk's own sample count is its duration, so a rounded boundary
        // leaves at most a few samples of silence rather than shifting every
        // later range.
        const qint64 destination = qint64(window.outputFirst) * aSampleRate / std::max(1, mOutputFps);
        const qint64 available = totalSamples - destination;
        if (available <= 0) continue;
        const qint64 count = std::min<qint64>(mixer.sampleCount(), available);
        const float* src = mixer.samples();
        float* dst = aOut->data() + destination * aChannels;
        for (qint64 i = 0; i < count * aChannels; ++i) dst[i] += src[i];
    }

    if (aWarnings) {
        for (const QString& path : failedTracks) {
            *aWarnings << tr("The soundtrack \"%1\" could not be read and was left out.")
                              .arg(QFileInfo(path).fileName());
        }
        if (enabledTracks > 0 && failedTracks.size() >= enabledTracks) {
            *aWarnings << tr("No audible track: every soundtrack could not be read.");
        }
    }

    // A mix can overshoot if overlapping tracks sum above full scale; clamp
    // once at the end, so the encoder never sees an out-of-range sample.
    for (float& sample : *aOut) {
        if (sample > 1.0f) sample = 1.0f;
        else if (sample < -1.0f) sample = -1.0f;
    }
    return true;
}

} // namespace exporting
} // namespace ctrl
