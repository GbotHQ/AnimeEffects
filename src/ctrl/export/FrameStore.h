#ifndef CTRL_EXPORT_FRAMESTORE_H
#define CTRL_EXPORT_FRAMESTORE_H

#include <QCoreApplication>
#include <QImage>
#include <QList>
#include <QSize>
#include <QString>

#include "ctrl/export/ExportTypes.h"

namespace ctrl {
namespace exporting {

// Holds rendered frames for a second pass.
//
// A capped export cannot stream: the fit loop measures the first file and, if
// it is over the destination's ceiling, re-encodes the same frames at a lower
// setting. Memory is the fast store; disk is the one that survives a long
// animation, and the choice is made from the frame count and size rather than
// discovered by exhausting RAM.
class FrameStore {
    // Strings filed under this class, not under the enclosing namespace.
    Q_DECLARE_TR_FUNCTIONS(FrameStore)

public:
    // The budget the memory store checks against before it starts. The old path
    // checked the same number and refused with a reason instead of letting the
    // process die; those are the words the user reads.
    static constexpr qint64 kMemoryBudget = 512LL * 1024 * 1024;

    FrameStore();
    ~FrameStore();

    static qint64 bytesFor(const QSize& aFrameSize, int aFrames);

    // `aPolicy` is the caller's preference; Stream is invalid for a store and
    // is reported rather than silently treated as Memory.
    bool begin(CapturePolicy aPolicy, int aFrameCount, const QSize& aFrameSize,
               ExportError* aError);
    bool store(const QImage& aImage, ExportError* aError);
    int count() const { return mCount; }
    bool frameAt(int aIndex, QImage* aImage, ExportError* aError) const;
    void release();

    CapturePolicy policy() const { return mPolicy; }
    QString directory() const { return mDirectory; }

private:
    CapturePolicy mPolicy = CapturePolicy::Memory;
    QList<QImage> mMemory;
    QString mDirectory;
    int mCount = 0;
    int mCapacity = 0;
};

} // namespace exporting
} // namespace ctrl

#endif // CTRL_EXPORT_FRAMESTORE_H
