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
// least one image frame (VP8 / VP8L / ANMF); each frame's subchunks and header
// are validated, and the frame count is reported so the verifier can compare it
// with what was planned. It still does not decode pixels.
bool probeWebpContainer(const QString& aPath, QSize* aSize, int* aFrames) {
    QFile file(aPath);
    if (!file.open(QIODevice::ReadOnly)) return false;
    const QByteArray data = file.readAll();
    if (data.size() < 20) return false;
    if (data.mid(0, 4) != QByteArrayLiteral("RIFF")
        || data.mid(8, 4) != QByteArrayLiteral("WEBP")) {
        return false;
    }
    const auto u16 = [](const char* p) -> int {
        return int(quint8(p[0])) | (int(quint8(p[1])) << 8);
    };
    const auto u24 = [](const char* p) -> int {
        return int(quint8(p[0])) | (int(quint8(p[1])) << 8) | (int(quint8(p[2])) << 16);
    };
    const auto u32 = [](const char* p) -> quint32 {
        return quint32(quint8(p[0])) | (quint32(quint8(p[1])) << 8)
               | (quint32(quint8(p[2])) << 16) | (quint32(quint8(p[3])) << 24);
    };
    const quint32 riffSize = u32(data.constData() + 4);
    if (riffSize < 4 || qint64(riffSize) + 8 > qint64(data.size())) return false;
    const int dataEnd = int(qint64(riffSize) + 8);

    const auto checkVp8 = [&](const char* p, quint32 size, int* oW, int* oH) -> bool {
        if (size < 10) return false;
        // Bit 0 of the frame tag is the keyframe flag (0 = keyframe).
        if ((quint8(p[0]) & 1u) != 0) return false;
        if (quint8(p[3]) != 0x9du || quint8(p[4]) != 0x01u || quint8(p[5]) != 0x2au) {
            return false;
        }
        const int w = u16(p + 6) & 0x3fff;
        const int h = u16(p + 8) & 0x3fff;
        if (w <= 0 || h <= 0) return false;
        if (oW) *oW = w;
        if (oH) *oH = h;
        return true;
    };
    const auto checkVp8L = [&](const char* p, quint32 size, int* oW, int* oH) -> bool {
        if (size < 5 || quint8(p[0]) != 0x2fu) return false;
        const quint32 bits = u32(p + 1);
        if ((bits >> 29) != 0) return false; // reserved/version bits must be zero
        const int w = int(bits & 0x3fffu) + 1;
        const int h = int((bits >> 14) & 0x3fffu) + 1;
        if (w <= 0 || h <= 0) return false;
        if (oW) *oW = w;
        if (oH) *oH = h;
        return true;
    };

    int width = 0;
    int height = 0;
    int frames = 0;
    bool sawImage = false;
    int pos = 12;
    while (pos + 8 <= dataEnd) {
        const QByteArray fourcc = data.mid(pos, 4);
        const quint32 size = u32(data.constData() + pos + 4);
        const int payload = pos + 8;
        if (qint64(payload) + qint64(size) > dataEnd) return false;
        if (fourcc == QByteArrayLiteral("VP8X")) {
            if (size < 10) return false;
            width = u24(data.constData() + payload + 4) + 1;
            height = u24(data.constData() + payload + 7) + 1;
        } else if (fourcc == QByteArrayLiteral("VP8 ")) {
            int w = 0, h = 0;
            if (!checkVp8(data.constData() + payload, size, &w, &h)) return false;
            if (width > 0 && height > 0 && (w != width || h != height)) return false;
            if (width <= 0 || height <= 0) { width = w; height = h; }
            sawImage = true;
            ++frames;
        } else if (fourcc == QByteArrayLiteral("VP8L")) {
            int w = 0, h = 0;
            if (!checkVp8L(data.constData() + payload, size, &w, &h)) return false;
            if (width > 0 && height > 0 && (w != width || h != height)) return false;
            if (width <= 0 || height <= 0) { width = w; height = h; }
            sawImage = true;
            ++frames;
        } else if (fourcc == QByteArrayLiteral("ANMF")) {
            // ANMF: 16-byte frame header, then ALPH? + VP8/VP8L subchunks.
            if (size < 16 + 8) return false;
            const int x = u24(data.constData() + payload) * 2;
            const int y = u24(data.constData() + payload + 3) * 2;
            const int frameW = u24(data.constData() + payload + 6) + 1;
            const int frameH = u24(data.constData() + payload + 9) + 1;
            if (frameW <= 0 || frameH <= 0) return false;
            if (width > 0 && height > 0
                && (x + frameW > width || y + frameH > height)) return false;
            int sub = payload + 16;
            const qint64 subEnd = qint64(payload) + qint64(size);
            bool frameHasImage = false;
            while (sub + 8 <= subEnd) {
                const QByteArray subFourcc = data.mid(sub, 4);
                const quint32 subSize = u32(data.constData() + sub + 4);
                const int subPayload = sub + 8;
                if (qint64(subPayload) + qint64(subSize) > subEnd) return false;
                if (subFourcc == QByteArrayLiteral("VP8 ")) {
                    int w = 0, h = 0;
                    if (!checkVp8(data.constData() + subPayload, subSize, &w, &h))
                        return false;
                    if (w != frameW || h != frameH) return false;
                    frameHasImage = true;
                } else if (subFourcc == QByteArrayLiteral("VP8L")) {
                    int w = 0, h = 0;
                    if (!checkVp8L(data.constData() + subPayload, subSize, &w, &h))
                        return false;
                    if (w != frameW || h != frameH) return false;
                    frameHasImage = true;
                } else if (subFourcc == QByteArrayLiteral("ALPH")) {
                    if (subSize == 0) return false;
                } else {
                    return false;
                }
                const qint64 nextSub = qint64(subPayload) + qint64(subSize) + (subSize & 1u);
                if (nextSub > subEnd) return false;
                sub = int(nextSub);
            }
            if (sub != subEnd || !frameHasImage) return false;
            sawImage = true;
            ++frames;
        }
        const qint64 next = qint64(payload) + qint64(size) + (size & 1u);
        if (next > qint64(dataEnd)) return false;
        pos = int(next);
    }
    if (pos != dataEnd || !sawImage || frames <= 0 || width <= 0 || height <= 0) return false;
    if (aSize) *aSize = QSize(width, height);
    if (aFrames) *aFrames = frames;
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

    int videoIndex = -1;
    for (unsigned i = 0; i < fmt->nb_streams; ++i) {
        const AVStream* s = fmt->streams[i];
        if (s->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
            if (videoIndex < 0) videoIndex = int(i);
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

    if (videoIndex >= 0) {
        const AVStream* video = fmt->streams[videoIndex];
        if (video->nb_frames > 0) {
            out.videoFrames = int(video->nb_frames);
        } else if (AVPacket* pkt = ::av_packet_alloc()) {
            while (::av_read_frame(fmt, pkt) >= 0) {
                if (pkt->stream_index == videoIndex) ++out.videoFrames;
                ::av_packet_unref(pkt);
            }
            ::av_packet_free(&pkt);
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
    bool isWebp = false;
    {
        QFile header(aPath);
        if (header.open(QIODevice::ReadOnly)) {
            const QByteArray head = header.read(12);
            isWebp = head.size() == 12 && head.mid(0, 4) == QByteArrayLiteral("RIFF")
                     && head.mid(8, 4) == QByteArrayLiteral("WEBP");
        }
    }
    QSize webpSize;
    int webpFrames = 0;
    const bool webpProbe = isWebp
        && probeWebpContainer(aPath, &webpSize, &webpFrames);
    QImageReader reader(aPath);
    out.format = QString::fromLatin1(reader.format()).toLower();
    out.size = reader.size();
    const int readerFrames = reader.imageCount();
    if (readerFrames > 0) out.frames = readerFrames;
    QImage image;
    if (!reader.read(&image) || image.isNull()) {
        if (webpProbe) {
            out.format = QStringLiteral("webp");
            out.size = webpSize;
            out.frames = webpFrames;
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
    if (isWebp && !webpProbe) {
        // A Qt WebP plugin may decode frame 1 of a malformed animation. The
        // container structure is authoritative for verification; do not let
        // the plugin bypass a failed structural check.
        out.ok = false;
        out.error = tr("the WebP container is malformed or truncated");
        return out;
    }
    if (webpProbe) {
        // Some Qt builds read only the first frame of an animated WebP (or
        // report one frame). The container probe is the authoritative frame
        // count and validates the animation structure.
        out.format = QStringLiteral("webp");
        out.size = webpSize;
        out.frames = webpFrames;
    }
    out.ok = true;
    return out;
}

} // namespace media
