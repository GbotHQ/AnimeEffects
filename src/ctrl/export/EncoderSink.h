#ifndef CTRL_EXPORT_ENCODERSINK_H
#define CTRL_EXPORT_ENCODERSINK_H

#include <QColor>
#include <QImage>
#include <QString>
#include <QVector>

#include "ctrl/export/ExportTypes.h"

namespace ctrl {
namespace exporting {

// Reconcile a rendered frame with the artifact's output size for the writers
// that have no encoder to do it. `media::fitImage` deliberately returns the
// image unchanged for FitMode::None (the encoder's own scaler stretches it);
// an image writer has no scaler after it, so None must stretch here or the
// file would keep the render size.
inline QImage sinkFit(const QImage& aImage, const ctrl::ExportPlan& aPlan,
                      const QColor& aBackground) {
    if (aImage.size() == aPlan.size) return aImage;
    if (aPlan.config.fit == media::FitMode::None) {
        return aImage.scaled(aPlan.size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    return media::fitImage(aImage, aPlan.size, aPlan.config.fit, aBackground);
}

struct SinkConfig {
    ExportSpec spec;
    ctrl::ExportPlan plan;
    // The transaction's temporary file (video/still/GIF) or directory
    // (sequence). A sink never sees the final path.
    QString tempPath;
    // The colour the pad/crop margins take, resolved by the job from the
    // plan's alpha state and the request's viewport colour.
    QColor background;
    // Sequence only: the stem after the transaction's collision policy. The
    // sink must write the names the transaction will commit, not a second
    // guess at them.
    QString imageStem;
    // GIF only: the fit loop's palette size for the current attempt. 0 = use
    // the plan's quality intent (or the encoder's default).
    int gifMaxColours = 0;
    // GIF only: the fit loop's dither for the current attempt. -1 = the request's
    // own choice; 0/1/2 = None/Diffusion/Ordered.
    int gifDither = -1;
};

// The encoder half of an export. One interface for video, GIF, a still and a
// numbered sequence, so the job's loop has no artifact branch in it.
//
// A sink writes only to its temporary path and never prompts: the transaction
// owns the final name and the UI owns overwrite questions.
class IEncoderSink {
public:
    virtual ~IEncoderSink() = default;

    virtual bool open(const SinkConfig& aConfig, ExportError* aError) = 0;
    virtual bool write(const QImage& aImage, ExportError* aError) = 0;

    // Video only. The mixed audio arrives after the frames, not at open(), so a
    // cancelled job never holds a full soundtrack. The default is "this sink
    // carries no audio", which is true for GIF, still and sequence.
    virtual bool setAudio(const QVector<float>& aSamples, int aChannels, int aSampleRate,
                          ExportError* aError) {
        Q_UNUSED(aSamples);
        Q_UNUSED(aChannels);
        Q_UNUSED(aSampleRate);
        Q_UNUSED(aError);
        return true;
    }

    // Finish the artifact and append it to `aResult.files` (temporary paths).
    virtual bool finish(ExportResult& aResult, ExportError* aError) = 0;

    // Remove whatever this sink wrote, without touching the final path.
    virtual void abort() = 0;

    // A line for the technical log (an encoder step-down, ...). Empty when
    // nothing happened worth recording.
    virtual QString logNote() const { return QString(); }
};

} // namespace exporting
} // namespace ctrl

#endif // CTRL_EXPORT_ENCODERSINK_H
