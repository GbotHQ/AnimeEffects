#include "ctrl/export/FrameStore.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QUuid>

namespace ctrl {
namespace exporting {
namespace {

} // namespace

FrameStore::FrameStore() = default;

FrameStore::~FrameStore() { release(); }

qint64 FrameStore::bytesFor(const QSize& aFrameSize, int aFrames) {
    return qint64(std::max(0, aFrameSize.width())) *
           std::max(0, aFrameSize.height()) * 4LL * std::max(0, aFrames);
}

bool FrameStore::begin(CapturePolicy aPolicy, int aFrameCount, const QSize& aFrameSize,
                       ExportError* aError) {
    release();
    mPolicy = aPolicy;
    mCapacity = aFrameCount;
    if (aFrameCount <= 0) {
        if (aError) {
            *aError = ExportError{ExportError::InvalidSpec, tr("No frames were selected."),
                                  QString()};
        }
        return false;
    }

    if (aPolicy == CapturePolicy::Disk) {
        mDirectory = QDir::tempPath() + QStringLiteral("/animeeffects-capture-")
                     + QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (!QDir().mkpath(mDirectory)) {
            if (aError) {
                *aError = ExportError{ExportError::InvalidOutput,
                                      tr("A temporary folder for the frames could not be created."),
                                      mDirectory};
            }
            return false;
        }
        return true;
    }

    if (aPolicy != CapturePolicy::Memory) {
        if (aError) {
            *aError = ExportError{ExportError::Internal,
                                  tr("The frame store was started without a capture policy."),
                                  QString()};
        }
        return false;
    }

    const qint64 needed = bytesFor(aFrameSize, aFrameCount);
    if (needed > kMemoryBudget) {
        if (aError) {
            *aError = ExportError{
                ExportError::InvalidSpec,
                tr("This export needs all its frames in memory to meet a size limit."),
                tr("%1 frames at %2x%3 need about %4 MB; the limit is %5 MB. Export fewer "
                   "frames, or choose a destination without a size limit.")
                    .arg(aFrameCount)
                    .arg(aFrameSize.width())
                    .arg(aFrameSize.height())
                    .arg(needed / (1024 * 1024))
                    .arg(kMemoryBudget / (1024 * 1024))};
        }
        return false;
    }
    mMemory.reserve(aFrameCount);
    return true;
}

bool FrameStore::store(const QImage& aImage, ExportError* aError) {
    if (mCount >= mCapacity && mCapacity > 0) {
        if (aError) {
            *aError = ExportError{ExportError::Internal,
                                  tr("More frames were rendered than were planned."), QString()};
        }
        return false;
    }
    if (mPolicy == CapturePolicy::Disk) {
        const QString path =
            mDirectory + QStringLiteral("/frame") + QStringLiteral("%1").arg(mCount, 6, 10, QChar(QLatin1Char('0')))
            + QStringLiteral(".png");
        if (!aImage.save(path, "PNG")) {
            if (aError) {
                *aError = ExportError{ExportError::WriteFailed,
                                      tr("A captured frame could not be written."), path};
            }
            return false;
        }
    } else {
        mMemory.append(aImage);
    }
    ++mCount;
    return true;
}

bool FrameStore::frameAt(int aIndex, QImage* aImage, ExportError* aError) const {
    if (!aImage || aIndex < 0 || aIndex >= mCount) {
        if (aError) {
            *aError = ExportError{ExportError::Internal, tr("A captured frame is missing."),
                                  QStringLiteral("frame %1 of %2").arg(aIndex).arg(mCount)};
        }
        return false;
    }
    if (mPolicy == CapturePolicy::Disk) {
        const QString path =
            mDirectory + QStringLiteral("/frame") + QStringLiteral("%1").arg(aIndex, 6, 10, QChar(QLatin1Char('0')))
            + QStringLiteral(".png");
        if (!aImage->load(path)) {
            if (aError) {
                *aError = ExportError{ExportError::WriteFailed,
                                      tr("A captured frame could not be read back."), path};
            }
            return false;
        }
        return true;
    }
    *aImage = mMemory.at(aIndex);
    return true;
}

void FrameStore::release() {
    mMemory.clear();
    if (!mDirectory.isEmpty()) {
        QDir dir(mDirectory);
        if (dir.exists()) dir.removeRecursively();
        mDirectory.clear();
    }
    mCount = 0;
    mCapacity = 0;
}

} // namespace exporting
} // namespace ctrl
