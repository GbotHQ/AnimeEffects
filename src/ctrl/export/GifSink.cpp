#include "ctrl/export/GifSink.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>

#include <algorithm>

#include "media/GifEncoder.h"
#include "media/VideoEncoder.h" // fitImage

namespace ctrl {
namespace exporting {
namespace {

// A GIF holds every frame in memory until the palette is built. The bound is
// deliberately generous enough for the destinations that use GIF (a Twitch
// emote is 112x112x60 frames = 3 MB) and small enough to refuse a feature-length
// export before the process dies.
constexpr qint64 kGifMemoryBudget = 1024LL * 1024 * 1024;

} // namespace

bool GifSink::open(const SinkConfig& aConfig, ExportError* aError) {
    mConfig = aConfig;
    mFrames.clear();
    mOpened = false;

    if (!aConfig.plan.gifPath) {
        if (aError) {
            *aError = ExportError{ExportError::Internal,
                                  tr("The GIF encoder was asked for a video export."), QString()};
        }
        return false;
    }
    mFill = aConfig.background;
    mFps = aConfig.plan.fps > 0 ? aConfig.plan.fps : 15;

    // D8: the quality control reaches the GIF palette. The plan applies the
    // user's intent to the "palette" option; the fit loop overrides it with its
    // own attempt value. A GIF has no CRF, so the palette size is the only
    // quality dimension it has.
    bool ok = false;
    int palette = aConfig.plan.config.encOptions.value(QStringLiteral("palette")).toInt(&ok);
    if (aConfig.gifMaxColours > 0) palette = aConfig.gifMaxColours;
    mMaxColours = (ok || aConfig.gifMaxColours > 0) ? std::clamp(palette, 2, 256) : 256;

    const qint64 estimated = qint64(std::max(1, aConfig.plan.size.width())) *
                             std::max(1, aConfig.plan.size.height()) * 4 *
                             std::max(1, aConfig.plan.frames());
    if (estimated > kGifMemoryBudget) {
        if (aError) {
            *aError = ExportError{
                ExportError::InvalidSpec,
                tr("This animation is too large for an animated image."),
                tr("%1 frames at %2x%3 need about %4 MB; the limit is %5 MB. Export a video, "
                   "or select fewer frames.")
                    .arg(aConfig.plan.frames())
                    .arg(aConfig.plan.size.width())
                    .arg(aConfig.plan.size.height())
                    .arg(estimated / (1024 * 1024))
                    .arg(kGifMemoryBudget / (1024 * 1024))};
        }
        return false;
    }

    mOpened = true;
    return true;
}

bool GifSink::write(const QImage& aImage, ExportError* aError) {
    if (!mOpened) {
        if (aError) {
            *aError = ExportError{ExportError::Internal, tr("The GIF encoder is not open."),
                                  QString()};
        }
        return false;
    }
    // Frames reach the sink at the render size; a GIF has no encoder to pad or
    // crop them, so the output size is reconciled here.
    mFrames.append(sinkFit(aImage, mConfig.plan, mFill));
    return true;
}

bool GifSink::finish(ExportResult& aResult, ExportError* aError) {
    if (!mOpened) {
        if (aError) {
            *aError = ExportError{ExportError::Internal, tr("The GIF encoder is not open."),
                                  QString()};
        }
        return false;
    }
    if (mFrames.isEmpty()) {
        if (aError) {
            *aError = ExportError{ExportError::EncodeFailed, tr("No frames were rendered."),
                                  QString()};
        }
        return false;
    }

    media::GifEncoder::Config cfg;
    cfg.outputPath = mConfig.tempPath;
    cfg.fps = mFps;
    cfg.transparent = mConfig.plan.alphaEnabled;
    cfg.loop = mConfig.spec.request.gifLoop;
    cfg.palettePath = mConfig.spec.request.gifPalettePath;
    cfg.maxColours = mMaxColours;
    cfg.paletteMode = mConfig.spec.request.gifPaletteMode == 1
                          ? media::GifEncoder::PaletteMode::Local
                          : media::GifEncoder::PaletteMode::Global;
    const int requestedDither =
        mConfig.gifDither >= 0 ? mConfig.gifDither : mConfig.spec.request.gifDither;
    cfg.dither = requestedDither == 0
                     ? media::GifEncoder::DitherMode::None
                     : (requestedDither == 2 ? media::GifEncoder::DitherMode::Ordered
                                             : media::GifEncoder::DitherMode::Diffusion);

    media::GifEncoder encoder;
    QString error;
    if (!encoder.encode(mFrames, cfg, &error)) {
        if (aError) {
            *aError = ExportError{ExportError::EncodeFailed,
                                  tr("The animated image could not be encoded."),
                                  error.isEmpty() ? encoder.error() : error};
        }
        return false;
    }
    const QFileInfo info(mConfig.tempPath);
    if (!info.isFile() || info.size() <= 0) {
        if (aError) {
            *aError = ExportError{ExportError::EncodeFailed,
                                  tr("The GIF encoder wrote no file."), mConfig.tempPath};
        }
        return false;
    }
    ExportFile file;
    file.path = mConfig.tempPath;
    file.bytes = info.size();
    file.frames = int(mFrames.size());
    aResult.files.append(file);
    mFrames.clear();
    mOpened = false;
    return true;
}

void GifSink::abort() {
    mFrames.clear();
    if (!mConfig.tempPath.isEmpty()) QFile::remove(mConfig.tempPath);
    mOpened = false;
}

} // namespace exporting
} // namespace ctrl
