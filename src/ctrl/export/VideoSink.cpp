#include "ctrl/export/VideoSink.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QMap>

#include "media/FFmpegHelpers.h"

namespace ctrl {
namespace exporting {
namespace {

// The software encoder of the same family as a HARDWARE encoder name, or an
// empty string when aCodec is not a hardware encoder of a family we can step
// down to (which includes every software encoder: there is nothing to step down
// from).
//
// This is a RUNTIME AVAILABILITY fact — "the encoder this machine handed us
// cannot be opened here, so use the software one in the same family" — not a
// destination fact, so it does not live in the data table. The capability probe
// that offered the codec is a 64x64 one-frame encode, which a hardware backend
// can pass while avcodec_open2 still refuses the real resolution and option set:
// NVENC on a machine with no capable device, a QSV/VAAPI profile without the
// residency the resolution needs, an AMF driver that reports the codec and not
// the profile. Every one of those used to abort the export instead of encoding.
QString softwareEncoderForFamily(const QString& aCodec) {
    const QString name = aCodec.toLower();
    if (!name.contains(QLatin1String("nvenc")) && !name.contains(QLatin1String("qsv")) &&
        !name.contains(QLatin1String("vaapi")) && !name.contains(QLatin1String("amf")) &&
        !name.contains(QLatin1String("videotoolbox"))) {
        return QString();
    }
    if (name.startsWith(QLatin1String("h264"))) return QStringLiteral("libx264");
    if (name.startsWith(QLatin1String("hevc"))) return QStringLiteral("libx265");
    if (name.startsWith(QLatin1String("av1"))) return QStringLiteral("libsvtav1");
    if (name.startsWith(QLatin1String("vp9"))) return QStringLiteral("libvpx-vp9");
    return QString();
}

media::VideoEncoder::Config configFor(const ctrl::ExportPlan& aPlan, const QString& aPath,
                                      const QColor& aBackground) {
    media::VideoEncoder::Config cfg = aPlan.config;
    cfg.outputPath = aPath;
    cfg.width = aPlan.size.width();
    cfg.height = aPlan.size.height();
    cfg.fps = aPlan.fps > 0 ? aPlan.fps : 24;
    // The encoder pads or crops a rendered frame to the output size; those
    // margins take the export's background so an opaque padded export has no
    // black border.
    cfg.fill = aBackground;
    cfg.fit = aPlan.config.fit;
    if (!aPlan.audioEnabled) {
        cfg.audioCodec.clear();
        cfg.audioChannels = 0;
        cfg.audioSampleRate = 0;
        cfg.audioBitrate = 0;
    }
    return cfg;
}

} // namespace

VideoSink::VideoSink() = default;
VideoSink::~VideoSink() = default;

bool VideoSink::open(const SinkConfig& aConfig, ExportError* aError) {
    mConfig = aConfig;
    mLogNote.clear();
    mWrittenFrames = 0;
    mFinished = false;
    mHasAudio = false;

    media::VideoEncoder::Config cfg =
        configFor(aConfig.plan, aConfig.tempPath, aConfig.background);

    if (cfg.codec.isEmpty()) {
        if (aError) {
            *aError = ExportError{ExportError::EncoderOpenFailed,
                                  tr("No video encoder is available for this export."),
                                  aConfig.plan.error};
        }
        return false;
    }

    if (mEncoder.open(cfg)) {
        mOpened = true;
        return true;
    }

    const QString software = softwareEncoderForFamily(cfg.codec);
    if (software.isEmpty()) {
        if (aError) {
            *aError = ExportError{ExportError::EncoderOpenFailed,
                                  tr("The video encoder could not be opened."),
                                  mEncoder.error()};
        }
        return false;
    }

    // Step down ONCE, with the same document-level requirements on the same
    // family's software encoder. There is no second retry: it would repeat the
    // same failure and nothing else is known to work.
    const QString hardwareError = mEncoder.error();
    QString rebuildError;
    media::VideoEncoder::Config retry = media::VideoEncoder::makeConfig(
        cfg.container, software, cfg.pixFmt, cfg.transparent, cfg.width, cfg.height, cfg.fps,
        cfg.bitrate > 0 ? cfg.bitrate / 1000 : 0, &rebuildError);
    if (retry.codec.isEmpty()) {
        if (aError) {
            *aError = ExportError{ExportError::EncoderOpenFailed,
                                  tr("The video encoder could not be opened."),
                                  tr("%1\nThe %2 encoder could not be prepared either (%3).")
                                      .arg(hardwareError, software, rebuildError)};
        }
        return false;
    }
    // Everything encoder-independent carries over untouched, so the retry is
    // the same file with a different library: the private options (the plan's
    // quality knob among them), the muxer options, the codec tag, the fit mode
    // and the audio stream all survive the swap.
    retry.outputPath = cfg.outputPath;
    retry.encOptions = cfg.encOptions;
    retry.muxerOptions = cfg.muxerOptions;
    retry.codecTag = cfg.codecTag;
    retry.fit = cfg.fit;
    retry.fill = cfg.fill;
    retry.quality = cfg.quality;
    retry.profile = cfg.profile;
    retry.level = cfg.level;
    retry.gopSize = cfg.gopSize;
    retry.maxBitrate = cfg.maxBitrate;
    retry.pass = cfg.pass;
    retry.statsPath = cfg.statsPath;
    retry.colorSpace = cfg.colorSpace;
    retry.colorRange = cfg.colorRange;
    retry.audioCodec = cfg.audioCodec;
    retry.audioChannels = cfg.audioChannels;
    retry.audioSampleRate = cfg.audioSampleRate;
    retry.audioBitrate = cfg.audioBitrate;

    if (!mEncoder.open(retry)) {
        if (aError) {
            *aError = ExportError{
                ExportError::EncoderOpenFailed,
                tr("The video encoder could not be opened."),
                tr("%1\nThe %2 encoder could not be opened either (%3).")
                    .arg(hardwareError, software, mEncoder.error())};
        }
        return false;
    }

    mLogNote = tr("The %1 encoder could not be opened here (%2); exported with the %3 encoder "
                  "instead.")
                   .arg(cfg.codec, hardwareError, software);
    mOpened = true;
    return true;
}

bool VideoSink::write(const QImage& aImage, ExportError* aError) {
    if (!mOpened) {
        if (aError) {
            *aError = ExportError{ExportError::Internal, tr("The video encoder is not open."),
                                  QString()};
        }
        return false;
    }
    if (!mEncoder.write(aImage)) {
        if (aError) {
            *aError = ExportError{ExportError::EncodeFailed,
                                  tr("A frame could not be encoded."), mEncoder.error()};
        }
        return false;
    }
    ++mWrittenFrames;
    return true;
}

bool VideoSink::setAudio(const QVector<float>& aSamples, int aChannels, int aSampleRate,
                         ExportError* aError) {
    if (!mConfig.plan.audioEnabled || aSamples.isEmpty()) return true;
    if (!mOpened) {
        if (aError) {
            *aError = ExportError{ExportError::Internal, tr("The video encoder is not open."),
                                  QString()};
        }
        return false;
    }
    const media::VideoEncoder::Config configured = mConfig.plan.config;
    if (aChannels != configured.audioChannels || aSampleRate != configured.audioSampleRate) {
        if (aError) {
            *aError = ExportError{
                ExportError::AudioFailed,
                tr("The mixed sound does not match the audio stream this export was set up for."),
                tr("Mixer: %1 channel(s) at %2 Hz; stream: %3 at %4 Hz.")
                    .arg(aChannels)
                    .arg(aSampleRate)
                    .arg(configured.audioChannels)
                    .arg(configured.audioSampleRate)};
        }
        return false;
    }
    if (!mEncoder.setAudio(aSamples.constData(), aChannels, aSampleRate,
                           aSamples.size() / std::max(1, aChannels))) {
        if (aError) {
            *aError = ExportError{ExportError::AudioFailed,
                                  tr("The soundtrack could not be added to the video."),
                                  mEncoder.error()};
        }
        return false;
    }
    mHasAudio = true;
    return true;
}

bool VideoSink::finish(ExportResult& aResult, ExportError* aError) {
    if (mFinished) return true;
    if (!mOpened) {
        if (aError) {
            *aError = ExportError{ExportError::Internal, tr("The video encoder is not open."),
                                  QString()};
        }
        return false;
    }
    if (!mEncoder.close()) {
        if (aError) {
            *aError = ExportError{ExportError::EncodeFailed,
                                  tr("The video could not be finished."), mEncoder.error()};
        }
        return false;
    }
    const QFileInfo info(mConfig.tempPath);
    if (!info.isFile() || info.size() <= 0) {
        if (aError) {
            *aError = ExportError{ExportError::EncodeFailed,
                                  tr("The video encoder wrote no file."), mConfig.tempPath};
        }
        return false;
    }
    ExportFile file;
    file.path = mConfig.tempPath;
    file.bytes = info.size();
    file.frames = mWrittenFrames;
    aResult.files.append(file);
    mFinished = true;
    return true;
}

void VideoSink::abort() {
    // Release the encoder's output handle before deleting the partial file:
    // libav still holds it open on Windows, where removing an open file fails.
    mEncoder.abort();
    if (!mConfig.tempPath.isEmpty()) QFile::remove(mConfig.tempPath);
    mOpened = false;
    mFinished = false;
}

} // namespace exporting
} // namespace ctrl
