#include "media/FileVerifier.h"

#include <QCoreApplication>
#include <QFile>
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

// The container-shape fallback for WebP. Qt's image plugin is not built on every
// installation (this machine's Qt ships no libqwebp), and FFmpeg's demuxer skips
// ANIM/ANMF on animated WebP, so neither reader can answer the size of a WebP
// the exporter itself wrote. The RIFF structure carries the canvas (VP8X) and at
// least one image frame (VP8 / VP8L / ANMF); that is the same structural fact
// the destination audit relies on. It does not claim the pixels decode.
bool probeWebpContainer(const QString& aPath, QSize* aSize) {
    QFile file(aPath);
    if (!file.open(QIODevice::ReadOnly)) return false;
    const QByteArray data = file.readAll();
    if (data.size() < 20) return false;
    if (data.mid(0, 4) != QByteArrayLiteral("RIFF")
        || data.mid(8, 4) != QByteArrayLiteral("WEBP")) {
        return false;
    }
    const auto u24 = [](const char* p) -> int {
        return int(quint8(p[0])) | (int(quint8(p[1])) << 8) | (int(quint8(p[2])) << 16);
    };
    int width = 0;
    int height = 0;
    bool sawImage = false;
    int pos = 12;
    while (pos + 8 <= data.size()) {
        const QByteArray fourcc = data.mid(pos, 4);
        const quint32 size = quint32(quint8(data[pos + 4]))
                             | (quint32(quint8(data[pos + 5])) << 8)
                             | (quint32(quint8(data[pos + 6])) << 16)
                             | (quint32(quint8(data[pos + 7])) << 24);
        const int payload = pos + 8;
        if (qint64(payload) + qint64(size) > data.size()) return false;
        if (fourcc == QByteArrayLiteral("VP8X") && size >= 10) {
            width = u24(data.constData() + payload + 4) + 1;
            height = u24(data.constData() + payload + 7) + 1;
        } else if (fourcc == QByteArrayLiteral("VP8 ") && size >= 10) {
            if (quint8(data[payload + 3]) == 0x9du && quint8(data[payload + 4]) == 0x01u
                && quint8(data[payload + 5]) == 0x2au) {
                const int w = (quint8(data[payload + 6])
                               | (int(quint8(data[payload + 7])) << 8)) & 0x3fff;
                const int h = (quint8(data[payload + 8])
                               | (int(quint8(data[payload + 9])) << 8)) & 0x3fff;
                if (w > 0 && h > 0) {
                    if (width <= 0 || height <= 0) { width = w; height = h; }
                    sawImage = true;
                }
            }
        } else if (fourcc == QByteArrayLiteral("VP8L") && size >= 5) {
            if (quint8(data[payload]) == 0x2fu) {
                const quint32 bits = quint32(quint8(data[payload + 1]))
                                     | (quint32(quint8(data[payload + 2])) << 8)
                                     | (quint32(quint8(data[payload + 3])) << 16)
                                     | (quint32(quint8(data[payload + 4])) << 24);
                const int w = int(bits & 0x3fffu) + 1;
                const int h = int((bits >> 14) & 0x3fffu) + 1;
                if (w > 0 && h > 0) {
                    if (width <= 0 || height <= 0) { width = w; height = h; }
                    sawImage = true;
                }
            }
        } else if (fourcc == QByteArrayLiteral("ANMF") && size > 0) {
            sawImage = true;
        }
        const qint64 next = qint64(payload) + qint64(size) + (size & 1u);
        if (next > qint64(data.size())) return false;
        pos = int(next);
    }
    if (!sawImage || width <= 0 || height <= 0) return false;
    if (aSize) *aSize = QSize(width, height);
    return true;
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
        QSize webpSize;
        if (probeWebpContainer(aPath, &webpSize)) {
            out.format = QStringLiteral("webp");
            out.size = webpSize;
            out.error.clear();
            out.ok = true;
            return out;
        }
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
