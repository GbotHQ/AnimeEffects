#include "ctrl/export/SequenceSink.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include "media/VideoEncoder.h" // fitImage

namespace ctrl {
namespace exporting {
namespace {

} // namespace

bool SequenceSink::open(const SinkConfig& aConfig, ExportError* aError) {
    mConfig = aConfig;
    mFill = aConfig.background;
    mWritten.clear();
    mBytes.clear();
    mIndex = 0;
    mOpened = false;

    if (aConfig.plan.artifact != ctrl::ArtifactKind::Sequence) {
        if (aError) {
            *aError = ExportError{ExportError::Internal,
                                  tr("The sequence writer was given a non-sequence export."),
                                  QString()};
        }
        return false;
    }
    if (aConfig.tempPath.isEmpty()) {
        if (aError) {
            *aError = ExportError{ExportError::InvalidOutput, tr("No output folder was given."),
                                  QString()};
        }
        return false;
    }
    if (!QDir().mkpath(aConfig.tempPath)) {
        if (aError) {
            *aError = ExportError{ExportError::InvalidOutput,
                                  tr("The temporary output folder could not be created."),
                                  aConfig.tempPath};
        }
        return false;
    }
    mOpened = true;
    return true;
}

bool SequenceSink::write(const QImage& aImage, ExportError* aError) {
    if (!mOpened) {
        if (aError) {
            *aError = ExportError{ExportError::Internal, tr("The sequence writer is not open."),
                                  QString()};
        }
        return false;
    }
    const QImage fitted = sinkFit(aImage, mConfig.plan, mFill);

    const QString stem = mConfig.imageStem.isEmpty()
                             ? QStringLiteral("export")
                             : mConfig.imageStem;
    const QString suffix = mConfig.plan.imageSuffix.isEmpty()
                               ? QStringLiteral("png")
                               : mConfig.plan.imageSuffix;
    const int number = mConfig.spec.output.startNumber + mIndex;
    const QString path =
        mConfig.tempPath + QLatin1Char('/') + stem
        + QStringLiteral("%1").arg(number, std::max(1, mConfig.spec.output.digits), 10,
                                   QChar(QLatin1Char('0')))
        + QLatin1Char('.') + suffix;

    const QString suffixLower = suffix.toLower();
    bool wrote = false;
    QString writeError;
    if (suffixLower == QLatin1String("webp")) {
        wrote = media::saveWebpStill(fitted, path, mConfig.spec.output.imageQuality,
                                     &writeError);
    } else {
        wrote = fitted.save(path, nullptr, mConfig.spec.output.imageQuality);
    }
    if (!wrote) {
        if (aError) {
            *aError = ExportError{ExportError::WriteFailed,
                                  tr("Frame %1 could not be written.").arg(number),
                                  writeError.isEmpty() ? path
                                                       : path + QLatin1String(": ") + writeError};
        }
        return false;
    }
    mWritten.append(path);
    mBytes.append(QFileInfo(path).size());
    ++mIndex;
    return true;
}

bool SequenceSink::finish(ExportResult& aResult, ExportError* aError) {
    if (mIndex <= 0) {
        if (aError) {
            *aError = ExportError{ExportError::WriteFailed, tr("No frames were written."),
                                  mConfig.tempPath};
        }
        return false;
    }
    for (int i = 0; i < mWritten.size(); ++i) {
        ExportFile file;
        file.path = mWritten[i];
        file.bytes = mBytes.value(i, 0);
        file.frames = 1;
        aResult.files.append(file);
    }
    mOpened = false;
    return true;
}

void SequenceSink::abort() {
    for (const QString& path : mWritten) QFile::remove(path);
    mWritten.clear();
    mBytes.clear();
    mIndex = 0;
    mOpened = false;
}

} // namespace exporting
} // namespace ctrl
