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

// ----- strict animated-container parsers -----------------------------------
// Shared byte readers. Every parser validates chunk boundaries before reading;
// a truncated or malformed container is a verification failure, never a pass on
// the strength of the first frame.

quint16 readLe16At(const QByteArray& aData, int aPos) {
    return quint16(quint8(aData[aPos])) | (quint16(quint8(aData[aPos + 1])) << 8);
}
quint32 readLe32At(const QByteArray& aData, int aPos) {
    return quint32(quint8(aData[aPos])) | (quint32(quint8(aData[aPos + 1])) << 8)
           | (quint32(quint8(aData[aPos + 2])) << 16)
           | (quint32(quint8(aData[aPos + 3])) << 24);
}
quint32 readBe32At(const QByteArray& aData, int aPos) {
    return (quint32(quint8(aData[aPos])) << 24)
           | (quint32(quint8(aData[aPos + 1])) << 16)
           | (quint32(quint8(aData[aPos + 2])) << 8) | quint32(quint8(aData[aPos + 3]));
}
int readU24LeAt(const QByteArray& aData, int aPos) {
    return int(quint8(aData[aPos])) | (int(quint8(aData[aPos + 1])) << 8)
           | (int(quint8(aData[aPos + 2])) << 16);
}

bool probeApngData(const QByteArray& aData, AnimationProbe* aOut) {
    AnimationProbe out;
    out.format = QStringLiteral("apng");
    if (aData.size() < 8 || aData.mid(0, 8) != QByteArrayLiteral("\x89PNG\r\n\x1a\n")) {
        out.error = tr("not a PNG file");
        if (aOut) *aOut = out;
        return false;
    }
    int pos = 8;
    bool sawIhdr = false, sawActa = false, sawIdat = false, sawIend = false;
    int width = 0, height = 0;
    int numFrames = 0, numPlays = 0, fcTLCount = 0;
    int nextSeq = 0;
    QList<double> durations;
    while (pos + 8 <= aData.size()) {
        const quint32 size = readBe32At(aData, pos);
        const QByteArray inType = aData.mid(pos + 4, 4);
        const QByteArray type = inType.toLower();
        const int payload = pos + 8;
        if (qint64(payload) + qint64(size) + 4 > aData.size()) {
            out.error = tr("a PNG chunk is truncated");
            if (aOut) *aOut = out;
            return false;
        }
        if (type == QByteArrayLiteral("ihdr")) {
            if (sawIhdr || pos != 8 || size < 13) {
                out.error = tr("the PNG IHDR is malformed");
                if (aOut) *aOut = out;
                return false;
            }
            width = int(readBe32At(aData, payload));
            height = int(readBe32At(aData, payload + 4));
            sawIhdr = true;
        } else if (type == QByteArrayLiteral("actl")) {
            if (sawIdat || sawActa || size < 8) {
                out.error = tr("the APNG acTL is missing, duplicated, or after IDAT");
                if (aOut) *aOut = out;
                return false;
            }
            numFrames = int(readBe32At(aData, payload));
            numPlays = int(readBe32At(aData, payload + 4));
            sawActa = true;
        } else if (type == QByteArrayLiteral("idat")) {
            sawIdat = true;
        } else if (type == QByteArrayLiteral("fctl")) {
            if (!sawActa || size < 26) {
                out.error = tr("the APNG fcTL is invalid or precedes acTL");
                if (aOut) *aOut = out;
                return false;
            }
            const int seq = int(readBe32At(aData, payload));
            const int w = int(readBe32At(aData, payload + 4));
            const int h = int(readBe32At(aData, payload + 8));
            const int x = int(readBe32At(aData, payload + 12));
            const int y = int(readBe32At(aData, payload + 16));
            const int delayNum = int(quint16(quint8(aData[payload + 20]))
                                     | (quint16(quint8(aData[payload + 21])) << 8));
            const int delayDen = int(quint16(quint8(aData[payload + 22]))
                                     | (quint16(quint8(aData[payload + 23])) << 8));
            const int dispose = quint8(aData[payload + 24]);
            const int blend = quint8(aData[payload + 25]);
            if (seq != nextSeq) {
                out.error = tr("the APNG frame sequence numbers are not contiguous");
                if (aOut) *aOut = out;
                return false;
            }
            ++nextSeq;
            if (w <= 0 || h <= 0 || x < 0 || y < 0 || x + w > width || y + h > height
                || dispose > 2 || blend > 1) {
                out.error = tr("the APNG fcTL geometry or options are invalid");
                if (aOut) *aOut = out;
                return false;
            }
            const double den = delayDen == 0 ? 100.0 : double(delayDen);
            durations.append(double(delayNum) / den * 1000.0);
            ++fcTLCount;
        } else if (type == QByteArrayLiteral("fdat")) {
            if (!sawActa || size < 4) {
                out.error = tr("the APNG fdAT is invalid or precedes acTL");
                if (aOut) *aOut = out;
                return false;
            }
            const int seq = int(readBe32At(aData, payload));
            if (seq != nextSeq) {
                out.error = tr("the APNG frame sequence numbers are not contiguous");
                if (aOut) *aOut = out;
                return false;
            }
            ++nextSeq;
        } else if (type == QByteArrayLiteral("iend")) {
            sawIend = true;
            pos = payload + int(size) + 4;
            break;
        }
        pos = payload + int(size) + 4;
    }
    if (!sawIhdr || !sawActa || !sawIend || fcTLCount <= 0 || numFrames != fcTLCount
        || width <= 0 || height <= 0 || pos != aData.size()) {
        out.error = tr("the APNG structure is incomplete or inconsistent");
        if (aOut) *aOut = out;
        return false;
    }
    out.ok = true;
    out.animated = true;
    out.size = QSize(width, height);
    out.frames = fcTLCount;
    out.loopCount = numPlays;
    out.frameDurationsMs = durations;
    for (double ms : durations) out.durationMs += ms;
    if (aOut) *aOut = out;
    return true;
}

bool probeGifData(const QByteArray& aData, AnimationProbe* aOut) {
    AnimationProbe out;
    out.format = QStringLiteral("gif");
    if (aData.size() < 13
        || (aData.mid(0, 6) != QByteArrayLiteral("GIF87a")
            && aData.mid(0, 6) != QByteArrayLiteral("GIF89a"))) {
        out.error = tr("not a GIF file");
        if (aOut) *aOut = out;
        return false;
    }
    const int width = int(readLe16At(aData, 6));
    const int height = int(readLe16At(aData, 8));
    const quint8 packed = quint8(aData[10]);
    int pos = 13;
    if (packed & 0x80) {
        const int tableBytes = 3 * (2 << (packed & 0x07));
        if (pos + tableBytes > aData.size()) {
            out.error = tr("the GIF colour table is truncated");
            if (aOut) *aOut = out;
            return false;
        }
        pos += tableBytes;
    }
    int loop = -1;
    int pendingDelayCs = 0;
    int frames = 0;
    QList<double> durations;
    bool sawTrailer = false;
    const auto skipSubBlocks = [&]() -> bool {
        while (pos < aData.size()) {
            const int n = quint8(aData[pos++]);
            if (n == 0) return true;
            if (pos + n > aData.size()) return false;
            pos += n;
        }
        return false;
    };
    while (pos < aData.size()) {
        const quint8 block = quint8(aData[pos++]);
        if (block == 0x3B) {
            sawTrailer = true;
            break;
        }
        if (block == 0x21) {
            if (pos >= aData.size()) break;
            const quint8 label = quint8(aData[pos++]);
            if (label == 0xF9) {
                if (pos >= aData.size()) break;
                const int size = quint8(aData[pos++]);
                if (size < 4 || pos + size > aData.size()) break;
                pendingDelayCs = int(readLe16At(aData, pos + 1));
                pos += size;
                if (!skipSubBlocks()) break;
            } else if (label == 0xFF) {
                if (pos >= aData.size()) break;
                const int firstSize = quint8(aData[pos++]);
                if (firstSize == 11 && pos + 11 <= aData.size()) {
                    const QByteArray appId = aData.mid(pos, 11);
                    pos += 11;
                    if (appId == QByteArrayLiteral("NETSCAPE2.0")
                        || appId == QByteArrayLiteral("ANIMEXTS1.0")) {
                        if (pos >= aData.size()) break;
                        const int subSize = quint8(aData[pos++]);
                        if (subSize >= 3 && pos + subSize <= aData.size()) {
                            if (quint8(aData[pos]) == 1) loop = int(readLe16At(aData, pos + 1));
                            pos += subSize;
                        } else {
                            break;
                        }
                    }
                } else if (firstSize > 0) {
                    if (pos + firstSize > aData.size()) break;
                    pos += firstSize;
                } else {
                    continue;
                }
                if (!skipSubBlocks()) break;
            } else {
                if (!skipSubBlocks()) break;
            }
            continue;
        }
        if (block == 0x2C) {
            if (pos + 9 > aData.size()) break;
            const quint8 imgPacked = quint8(aData[pos + 8]);
            pos += 9;
            if (imgPacked & 0x80) {
                const int tableBytes = 3 * (2 << (imgPacked & 0x07));
                if (pos + tableBytes > aData.size()) break;
                pos += tableBytes;
            }
            if (pos >= aData.size()) break;
            ++pos; // LZW minimum code size
            if (!skipSubBlocks()) break;
            durations.append(double(pendingDelayCs) * 10.0);
            pendingDelayCs = 0;
            ++frames;
            continue;
        }
        break;
    }
    if (!sawTrailer || pos != aData.size() || frames <= 0 || width <= 0 || height <= 0) {
        out.error = tr("the GIF structure is incomplete or inconsistent");
        if (aOut) *aOut = out;
        return false;
    }
    out.ok = true;
    out.animated = frames > 1 || loop >= 0;
    out.size = QSize(width, height);
    out.frames = frames;
    out.loopCount = loop;
    out.frameDurationsMs = durations;
    for (double ms : durations) out.durationMs += ms;
    if (aOut) *aOut = out;
    return true;
}

bool probeWebpData(const QByteArray& aData, AnimationProbe* aOut) {
    AnimationProbe out;
    out.format = QStringLiteral("webp");
    if (aData.size() < 16 || aData.mid(0, 4) != QByteArrayLiteral("RIFF")
        || aData.mid(8, 4) != QByteArrayLiteral("WEBP")) {
        out.error = tr("not a WebP file");
        if (aOut) *aOut = out;
        return false;
    }
    const quint32 riffSize = readLe32At(aData, 4);
    if (riffSize < 4 || qint64(riffSize) + 8 != qint64(aData.size())) {
        out.error = tr("the WebP RIFF size does not match the file");
        if (aOut) *aOut = out;
        return false;
    }
    const int dataEnd = int(qint64(riffSize) + 8);
    const auto checkVp8 = [&](int aPos, quint32 aSize, int* oW, int* oH) -> bool {
        if (aSize < 10 || qint64(aPos) + qint64(aSize) > dataEnd) return false;
        if ((quint8(aData[aPos]) & 1u) != 0) return false;
        if (quint8(aData[aPos + 3]) != 0x9d || quint8(aData[aPos + 4]) != 0x01
            || quint8(aData[aPos + 5]) != 0x2a)
            return false;
        const int w = int(readLe16At(aData, aPos + 6)) & 0x3fff;
        const int h = int(readLe16At(aData, aPos + 8)) & 0x3fff;
        if (w <= 0 || h <= 0) return false;
        if (oW) *oW = w;
        if (oH) *oH = h;
        return true;
    };
    const auto checkVp8L = [&](int aPos, quint32 aSize, int* oW, int* oH) -> bool {
        if (aSize < 5 || qint64(aPos) + qint64(aSize) > dataEnd) return false;
        if (quint8(aData[aPos]) != 0x2f) return false;
        const quint32 bits = readLe32At(aData, aPos + 1);
        if ((bits >> 29) != 0) return false;
        const int w = int(bits & 0x3fffu) + 1;
        const int h = int((bits >> 14) & 0x3fffu) + 1;
        if (w <= 0 || h <= 0) return false;
        if (oW) *oW = w;
        if (oH) *oH = h;
        return true;
    };
    int width = 0, height = 0;
    bool sawVp8x = false, sawAnim = false, sawFrame = false;
    bool animationFlag = false;
    int loop = -1;
    int frames = 0;
    QList<double> durations;
    int pos = 12;
    while (pos + 8 <= dataEnd) {
        const QByteArray fourcc = aData.mid(pos, 4);
        const quint32 size = readLe32At(aData, pos + 4);
        const int payload = pos + 8;
        if (qint64(payload) + qint64(size) > dataEnd) {
            out.error = tr("a WebP chunk is truncated");
            if (aOut) *aOut = out;
            return false;
        }
        if (fourcc == QByteArrayLiteral("VP8X")) {
            if (sawVp8x || size < 10) {
                out.error = tr("the WebP VP8X is malformed");
                if (aOut) *aOut = out;
                return false;
            }
            const quint8 flags = quint8(aData[payload]);
            if ((flags & 0xC1) != 0) {
                out.error = tr("the WebP VP8X reserved bits are nonzero");
                if (aOut) *aOut = out;
                return false;
            }
            animationFlag = (flags & 0x02) != 0;
            if (aData.mid(payload + 1, 3) != QByteArrayLiteral("\0\0\0")) {
                out.error = tr("the WebP VP8X reserved bytes are nonzero");
                if (aOut) *aOut = out;
                return false;
            }
            width = readU24LeAt(aData, payload + 4) + 1;
            height = readU24LeAt(aData, payload + 7) + 1;
            sawVp8x = true;
        } else if (fourcc == QByteArrayLiteral("ANIM")) {
            if (!animationFlag || sawAnim || size < 6) {
                out.error = tr("the WebP ANIM chunk is invalid");
                if (aOut) *aOut = out;
                return false;
            }
            loop = int(readLe16At(aData, payload + 4));
            sawAnim = true;
        } else if (fourcc == QByteArrayLiteral("ANMF")) {
            if (!animationFlag || !sawAnim || size < 16 + 8) {
                out.error = tr("the WebP ANMF chunk is invalid");
                if (aOut) *aOut = out;
                return false;
            }
            const int x = readU24LeAt(aData, payload) * 2;
            const int y = readU24LeAt(aData, payload + 3) * 2;
            const int frameW = readU24LeAt(aData, payload + 6) + 1;
            const int frameH = readU24LeAt(aData, payload + 9) + 1;
            const int durationMs = readU24LeAt(aData, payload + 12);
            const quint8 flags = quint8(aData[payload + 15]);
            if ((flags & 0xFC) != 0) {
                out.error = tr("the WebP ANMF reserved bits are nonzero");
                if (aOut) *aOut = out;
                return false;
            }
            if (frameW <= 0 || frameH <= 0 || x + frameW > width || y + frameH > height) {
                out.error = tr("the WebP ANMF rectangle is outside the canvas");
                if (aOut) *aOut = out;
                return false;
            }
            int sub = payload + 16;
            const qint64 subEnd = qint64(payload) + qint64(size);
            bool hasImage = false;
            bool hasAlpha = false;
            bool imageIsLossless = false;
            while (sub + 8 <= subEnd) {
                const QByteArray subFourcc = aData.mid(sub, 4);
                const quint32 subSize = readLe32At(aData, sub + 4);
                const int subPayload = sub + 8;
                if (qint64(subPayload) + qint64(subSize) > subEnd) {
                    out.error = tr("a WebP ANMF subchunk is truncated");
                    if (aOut) *aOut = out;
                    return false;
                }
                if (subFourcc == QByteArrayLiteral("ALPH")) {
                    if (hasAlpha || subSize == 0) {
                        out.error = tr("the WebP ALPH chunk is invalid");
                        if (aOut) *aOut = out;
                        return false;
                    }
                    hasAlpha = true;
                } else if (subFourcc == QByteArrayLiteral("VP8 ")) {
                    int w = 0, h = 0;
                    if (hasImage || !checkVp8(subPayload, subSize, &w, &h) || w != frameW
                        || h != frameH) {
                        out.error = tr("the WebP VP8 frame is invalid");
                        if (aOut) *aOut = out;
                        return false;
                    }
                    hasImage = true;
                    imageIsLossless = false;
                } else if (subFourcc == QByteArrayLiteral("VP8L")) {
                    int w = 0, h = 0;
                    if (hasImage || !checkVp8L(subPayload, subSize, &w, &h) || w != frameW
                        || h != frameH) {
                        out.error = tr("the WebP VP8L frame is invalid");
                        if (aOut) *aOut = out;
                        return false;
                    }
                    hasImage = true;
                    imageIsLossless = true;
                } else {
                    out.error = tr("the WebP ANMF frame carries an unknown subchunk");
                    if (aOut) *aOut = out;
                    return false;
                }
                const qint64 nextSub = qint64(subPayload) + qint64(subSize) + (subSize & 1u);
                if (nextSub > subEnd) {
                    out.error = tr("a WebP ANMF subchunk overruns the frame");
                    if (aOut) *aOut = out;
                    return false;
                }
                sub = int(nextSub);
            }
            if (sub != subEnd || !hasImage || (hasAlpha && imageIsLossless)) {
                out.error = tr("the WebP ANMF frame payload is invalid");
                if (aOut) *aOut = out;
                return false;
            }
            durations.append(double(durationMs));
            ++frames;
            sawFrame = true;
        } else if (fourcc == QByteArrayLiteral("VP8 ") || fourcc == QByteArrayLiteral("VP8L")) {
            if (animationFlag) {
                out.error = tr("an animated WebP has a bare image chunk");
                if (aOut) *aOut = out;
                return false;
            }
            int w = 0, h = 0;
            const bool ok = fourcc == QByteArrayLiteral("VP8 ")
                                ? checkVp8(payload, size, &w, &h)
                                : checkVp8L(payload, size, &w, &h);
            if (!ok) {
                out.error = tr("the WebP image bitstream is invalid");
                if (aOut) *aOut = out;
                return false;
            }
            if (width <= 0 || height <= 0) { width = w; height = h; }
            else if (width != w || height != h) {
                out.error = tr("the WebP bitstream size disagrees with the canvas");
                if (aOut) *aOut = out;
                return false;
            }
            ++frames;
            sawFrame = true;
        }
        const qint64 next = qint64(payload) + qint64(size) + (size & 1u);
        if (next > qint64(dataEnd)) {
            out.error = tr("a WebP chunk padding byte is missing");
            if (aOut) *aOut = out;
            return false;
        }
        pos = int(next);
    }
    if (pos != dataEnd || !sawFrame || frames <= 0 || width <= 0 || height <= 0) {
        out.error = tr("the WebP structure is incomplete");
        if (aOut) *aOut = out;
        return false;
    }
    if (animationFlag && (!sawAnim || frames <= 0)) {
        out.error = tr("the animated WebP is missing its ANIM chunk");
        if (aOut) *aOut = out;
        return false;
    }
    out.ok = true;
    out.animated = animationFlag;
    out.size = QSize(width, height);
    out.frames = frames;
    out.loopCount = animationFlag ? loop : -1;
    out.frameDurationsMs = durations;
    for (double ms : durations) out.durationMs += ms;
    if (aOut) *aOut = out;
    return true;
}

bool probeWebpContainer(const QString& aPath, QSize* aSize, int* aFrames) {
    QFile file(aPath);
    if (!file.open(QIODevice::ReadOnly)) return false;
    const QByteArray data = file.readAll();
    AnimationProbe probe;
    if (!probeWebpData(data, &probe)) return false;
    if (aSize) *aSize = probe.size;
    if (aFrames) *aFrames = probe.frames;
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


AnimationProbe probeAnimation(const QString& aPath) {
    AnimationProbe out;
    if (aPath.isEmpty()) {
        out.error = tr("no file");
        return out;
    }
    QFile file(aPath);
    if (!file.open(QIODevice::ReadOnly)) {
        out.error = tr("the file could not be read");
        return out;
    }
    const QByteArray data = file.readAll();
    if (data.startsWith(QByteArrayLiteral("\x89PNG\r\n\x1a\n"))) {
        probeApngData(data, &out);
        return out;
    }
    if (data.startsWith(QByteArrayLiteral("GIF87a"))
        || data.startsWith(QByteArrayLiteral("GIF89a"))) {
        probeGifData(data, &out);
        return out;
    }
    if (data.size() >= 12 && data.mid(0, 4) == QByteArrayLiteral("RIFF")
        && data.mid(8, 4) == QByteArrayLiteral("WEBP")) {
        probeWebpData(data, &out);
        return out;
    }
    out.error = tr("not an animated image container");
    return out;
}

} // namespace media
