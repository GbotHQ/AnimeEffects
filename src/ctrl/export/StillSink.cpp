#include "ctrl/export/StillSink.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>

#include "media/VideoEncoder.h" // fitImage

namespace ctrl {
namespace exporting {
namespace {

} // namespace

bool StillSink::open(const SinkConfig& aConfig, ExportError* aError) {
    mConfig = aConfig;
    mFill = aConfig.background;
    mWritten = false;
    mBytes = 0;
    if (aConfig.plan.artifact != ctrl::ArtifactKind::Still) {
        if (aError) {
            *aError = ExportError{ExportError::Internal,
                                  tr("The still writer was given a non-still export."), QString()};
        }
        return false;
    }
    if (aConfig.tempPath.isEmpty()) {
        if (aError) {
            *aError = ExportError{ExportError::InvalidOutput, tr("No output file was given."),
                                  QString()};
        }
        return false;
    }
    mOpened = true;
    return true;
}

bool StillSink::write(const QImage& aImage, ExportError* aError) {
    if (!mOpened) {
        if (aError) {
            *aError = ExportError{ExportError::Internal, tr("The still writer is not open."),
                                  QString()};
        }
        return false;
    }
    // A still is one file, and planExport already reduced the selection to the
    // playhead frame. A second write is not a second file.
    if (mWritten) return true;

    const QImage fitted = sinkFit(aImage, mConfig.plan, mFill);
    const QString suffix = mConfig.plan.imageSuffix.toLower();
    bool wrote = false;
    QString writeError;
    if (suffix == QLatin1String("webp")) {
        wrote = media::saveWebpStill(fitted, mConfig.tempPath,
                                     mConfig.spec.output.imageQuality, &writeError);
    } else {
        wrote = fitted.save(mConfig.tempPath, nullptr, mConfig.spec.output.imageQuality);
    }
    if (!wrote) {
        if (aError) {
            *aError = ExportError{ExportError::WriteFailed,
                                  tr("The image could not be written."),
                                  writeError.isEmpty() ? mConfig.tempPath
                                                       : mConfig.tempPath + QLatin1String(": ")
                                                             + writeError};
        }
        return false;
    }
    mBytes = QFileInfo(mConfig.tempPath).size();
    mWritten = true;
    return true;
}

bool StillSink::finish(ExportResult& aResult, ExportError* aError) {
    if (!mWritten) {
        if (aError) {
            *aError = ExportError{ExportError::WriteFailed, tr("No image was written."),
                                  mConfig.tempPath};
        }
        return false;
    }
    ExportFile file;
    file.path = mConfig.tempPath;
    file.bytes = mBytes;
    file.frames = 1;
    aResult.files.append(file);
    mOpened = false;
    return true;
}

void StillSink::abort() {
    if (!mConfig.tempPath.isEmpty()) QFile::remove(mConfig.tempPath);
    mOpened = false;
    mWritten = false;
}

} // namespace exporting
} // namespace ctrl
