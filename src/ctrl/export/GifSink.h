#ifndef CTRL_EXPORT_GIFSINK_H
#define CTRL_EXPORT_GIFSINK_H

#include <QCoreApplication>
#include "ctrl/export/EncoderSink.h"

#include <QImage>
#include <QList>

namespace ctrl {
namespace exporting {

// An animated GIF, written by media::GifEncoder. The encoder builds an adaptive
// palette from the whole clip, so the frames are held until finish(); the
// memory bound is checked at open() rather than discovered by the OOM killer.
class GifSink : public IEncoderSink {
    // Strings filed under this class, not under the enclosing namespace.
    Q_DECLARE_TR_FUNCTIONS(GifSink)

public:
    bool open(const SinkConfig& aConfig, ExportError* aError) override;
    bool write(const QImage& aImage, ExportError* aError) override;
    bool finish(ExportResult& aResult, ExportError* aError) override;
    void abort() override;

private:
    QList<QImage> mFrames;
    SinkConfig mConfig;
    QColor mFill;
    int mMaxColours = 256;
    int mFps = 15;
    bool mOpened = false;
};

} // namespace exporting
} // namespace ctrl

#endif // CTRL_EXPORT_GIFSINK_H
