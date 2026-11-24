#ifndef CTRL_EXPORT_VIDEOSINK_H
#define CTRL_EXPORT_VIDEOSINK_H

#include <QCoreApplication>
#include "ctrl/export/EncoderSink.h"
#include "media/VideoEncoder.h"

namespace ctrl {
namespace exporting {

// One muxed video file, written by media::VideoEncoder.
//
// The encoder is opened at open() and closed at finish(); a write error is a
// real error and stops the job, never an end-of-stream signal. The audio is
// attached with setAudio() before finish(), and a rate/channel mismatch is
// reported instead of silently dropping the soundtrack.
class VideoSink : public IEncoderSink {
    // Strings filed under this class, not under the enclosing namespace.
    Q_DECLARE_TR_FUNCTIONS(VideoSink)

public:
    VideoSink();
    ~VideoSink() override;

    bool open(const SinkConfig& aConfig, ExportError* aError) override;
    bool write(const QImage& aImage, ExportError* aError) override;
    bool setAudio(const QVector<float>& aSamples, int aChannels, int aSampleRate,
                  ExportError* aError) override;
    bool finish(ExportResult& aResult, ExportError* aError) override;
    void abort() override;
    QString logNote() const override { return mLogNote; }

private:
    media::VideoEncoder mEncoder;
    SinkConfig mConfig;
    QString mLogNote;
    int mWrittenFrames = 0;
    bool mOpened = false;
    bool mFinished = false;
    bool mHasAudio = false;
};

} // namespace exporting
} // namespace ctrl

#endif // CTRL_EXPORT_VIDEOSINK_H
