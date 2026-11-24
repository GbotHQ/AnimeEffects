#include "media/FileVerifier.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QImageReader>

#include <algorithm>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
}

namespace media {
namespace {

QString tr(const char* aText) {
    return QCoreApplication::translate("media::FileVerifier", aText);
}

} // namespace

VideoProbe probeVideo(const QString& aPath) {
    VideoProbe out;
    if (aPath.isEmpty()) {
        out.error = tr("no file");
        return out;
    }
    AVFormatContext* fmt = nullptr;
    if (::avformat_open_input(&fmt, aPath.toUtf8().constData(), nullptr, nullptr) < 0) {
        out.error = tr("libav could not open the file");
        return out;
    }
    if (::avformat_find_stream_info(fmt, nullptr) < 0) {
        ::avformat_close_input(&fmt);
        out.error = tr("libav found no stream information in the file");
        return out;
    }

    for (unsigned i = 0; i < fmt->nb_streams; ++i) {
        const AVStream* s = fmt->streams[i];
        if (s->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
            ++out.videoStreams;
            if (out.width <= 0) {
                out.width = s->codecpar->width;
                out.height = s->codecpar->height;
                const AVCodecDescriptor* desc =
                    ::avcodec_descriptor_get(s->codecpar->codec_id);
                out.codec = desc ? QString::fromUtf8(desc->name) : QString();
            }
        } else if (s->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
            ++out.audioStreams;
        }
    }

    // Container duration first: it is the one that includes the muxer's own
    // rounding. A container that does not know falls back to the longest
    // stream duration; a file with neither reports -1 rather than a made-up 0.
    if (fmt->duration != AV_NOPTS_VALUE && fmt->duration > 0) {
        out.durationSeconds = double(fmt->duration) / double(AV_TIME_BASE);
    } else {
        for (unsigned i = 0; i < fmt->nb_streams; ++i) {
            const AVStream* s = fmt->streams[i];
            if (s->duration == AV_NOPTS_VALUE || s->duration <= 0) continue;
            const double seconds = double(s->duration) * av_q2d(s->time_base);
            out.durationSeconds = std::max(out.durationSeconds, seconds);
        }
    }

    ::avformat_close_input(&fmt);

    if (out.videoStreams <= 0 || out.width <= 0 || out.height <= 0) {
        out.error = tr("the file has no readable video stream");
        return out;
    }
    out.ok = true;
    return out;
}

ImageProbe probeImage(const QString& aPath) {
    ImageProbe out;
    if (aPath.isEmpty()) {
        out.error = tr("no file");
        return out;
    }
    if (!QFileInfo(aPath).isFile()) {
        out.error = tr("the file was not written");
        return out;
    }
    QImageReader reader(aPath);
    out.format = QString::fromLatin1(reader.format()).toLower();
    out.size = reader.size();
    QImage image;
    if (!reader.read(&image) || image.isNull()) {
        out.error = reader.errorString().isEmpty()
                        ? tr("the image could not be read")
                        : reader.errorString();
        return out;
    }
    out.size = image.size();
    if (out.format.isEmpty()) {
        out.format = QString::fromLatin1(reader.format()).toLower();
    }
    out.ok = true;
    return out;
}

} // namespace media
