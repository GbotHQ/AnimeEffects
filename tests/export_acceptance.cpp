// Independent acceptance slice for the core export formats.
//
// This is NOT another assertion on the exporter's own planner/verifier: every
// produced file is decoded or inspected by tools outside the application
// (ffprobe, ffmpeg, ImageMagick), with a tiny deterministic synthetic renderer
// so no GL context or project file is needed. It covers the formats that are
// kept regardless of the pending product calls: MP4/H.264 with real audio,
// alpha WebM/VP9, GIF, a still PNG, a PNG sequence, and both animated-image
// containers (APNG and WebP).
//
// The external tools are prerequisites, not optional: a missing decoder makes
// this gate fail rather than passing vacuously. Tool versions and artifact
// SHA-256 digests are printed for the acceptance record.
//
// harness: QTEST_GUILESS_MAIN (QCoreApplication: real image writers and
// encoders; no widget, window, QPA platform or GL context).
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>
#include <QTextStream>

#include <algorithm>
#include <cmath>
#include <memory>

#include "XCAssert.h"
#include "ctrl/ExportTarget.h"
#include "ctrl/export/ExportJob.h"
#include "ctrl/export/ExportRenderer.h"
#include "gui/AudioPlaybackWidget.h"
#include "process_util.h"
#include "temp_util.h"

XCAssertHandler* gXCAssertHandler = nullptr;
XCErrorHandler* gXCErrorHandler = nullptr;

using namespace ctrl::exporting;

[[maybe_unused]] QByteArray aeCheckText(const char* aText) { return QByteArray(aText); }
[[maybe_unused]] QByteArray aeCheckText(const QString& aText) { return aText.toUtf8(); }
#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckText(what).constData(), __FILE__, __LINE__)

namespace {

constexpr int kWidth = 32;
constexpr int kHeight = 24;
constexpr int kFps = 12;
constexpr int kFrames = 3;
constexpr int kGifFps = 10;

QString freshDir(const QString& aName) {
    const QString path = aeTestTempPath(aName);
    QDir(path).removeRecursively();
    QDir().mkpath(path);
    return path;
}

QString sha256(const QString& aPath) {
    QFile file(aPath);
    if (!file.open(QIODevice::ReadOnly)) return QString();
    return QString::fromLatin1(
        QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256).toHex());
}

bool externalOk(const QString& aProgram, const QStringList& aArgs, QByteArray* aOut = nullptr,
                int aTimeoutMs = 30000) {
    const AeProcessResult run = aeRunProcess(aProgram, aArgs, aTimeoutMs);
    if (aOut) *aOut = run.out;
    return run.finished && run.exitCode == 0;
}

QString firstLine(const QByteArray& aText) {
    return QString::fromUtf8(aText.left(aText.indexOf('\n') >= 0 ? aText.indexOf('\n')
                                                                  : aText.size()));
}

void requireTools() {
    static const bool checked = [] {
        const AeProcessResult p = aeRunProcess(QStringLiteral("ffprobe"),
                                               {QStringLiteral("-version")}, 10000);
        const AeProcessResult m = aeRunProcess(QStringLiteral("ffmpeg"),
                                               {QStringLiteral("-version")}, 10000);
        const AeProcessResult g = aeRunProcess(QStringLiteral("magick"),
                                               {QStringLiteral("-version")}, 10000);
        QTextStream(stdout) << "INFO tools: " << firstLine(p.out) << " | " << firstLine(m.out)
                            << " | " << firstLine(g.out) << "\n";
        return p.finished && p.exitCode == 0 && m.finished && m.exitCode == 0
               && g.finished && g.exitCode == 0;
    }();
    check(checked,
          QStringLiteral("external verifiers (ffprobe, ffmpeg, magick) are installed"));
}

QJsonObject ffprobeJson(const QString& aPath) {
    const AeProcessResult run = aeRunProcess(
        QStringLiteral("ffprobe"),
        {QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-show_format"),
         QStringLiteral("-show_streams"), QStringLiteral("-count_frames"),
         QStringLiteral("-of"), QStringLiteral("json"), aPath},
        30000);
    if (!run.finished || run.exitCode != 0) {
        QTextStream(stderr) << "ffprobe failed on " << aPath << ": "
                            << QString::fromUtf8(run.err) << "\n";
        return QJsonObject();
    }
    return QJsonDocument::fromJson(run.out).object();
}

QJsonObject streamOfType(const QJsonObject& aProbe, const QString& aType) {
    const QJsonArray streams = aProbe.value(QStringLiteral("streams")).toArray();
    for (const QJsonValue& value : streams) {
        const QJsonObject stream = value.toObject();
        if (stream.value(QStringLiteral("codec_type")).toString() == aType) return stream;
    }
    return QJsonObject();
}

int streamFrames(const QJsonObject& aStream) {
    for (const QString& key :
         {QStringLiteral("nb_read_frames"), QStringLiteral("nb_frames")}) {
        const QJsonValue v = aStream.value(key);
        if (v.isString()) {
            bool ok = false;
            const int n = v.toString().toInt(&ok);
            if (ok && n > 0) return n;
        } else if (v.isDouble() && v.toInt() > 0) {
            return v.toInt();
        }
    }
    return 0;
}

double ratioText(const QJsonValue& aValue) {
    const QString text = aValue.toString();
    if (text.isEmpty()) return 0.0;
    const int slash = text.indexOf(QLatin1Char('/'));
    if (slash < 0) return text.toDouble();
    const double num = text.left(slash).toDouble();
    const double den = text.mid(slash + 1).toDouble();
    return den != 0.0 ? num / den : 0.0;
}

// A 2x2 block painted at (2 + frame*step, 2): every frame differs in a known
// place, so a decoder check can prove the frame order and not just one frame.
void fillRect(QImage& aImage, int aX, int aY, int aW, int aH, QRgb aPixel) {
    for (int y = aY; y < aY + aH; ++y) {
        if (y < 0 || y >= aImage.height()) continue;
        uchar* line = aImage.scanLine(y);
        for (int x = aX; x < aX + aW; ++x) {
            if (x < 0 || x >= aImage.width()) continue;
            uchar* p = line + x * 4;
            p[0] = uchar(qRed(aPixel));
            p[1] = uchar(qGreen(aPixel));
            p[2] = uchar(qBlue(aPixel));
            p[3] = uchar(qAlpha(aPixel));
        }
    }
}

QImage acceptanceFrame(const QSize& aSize, int aFrame, bool aAlpha) {
    QImage image(aSize, QImage::Format_RGBA8888);
    const int w = aSize.width();
    const int h = aSize.height();
    if (aAlpha) {
        // TL transparent, TR 50% red, BL opaque red, BR opaque blue; a green
        // marker moves across the transparent quadrant so frames differ.
        fillRect(image, 0, 0, w / 2, h / 2, qRgba(0, 0, 0, 0));
        fillRect(image, w / 2, 0, w - w / 2, h / 2, qRgba(255, 0, 0, 128));
        fillRect(image, 0, h / 2, w / 2, h - h / 2, qRgba(255, 0, 0, 255));
        fillRect(image, w / 2, h / 2, w - w / 2, h - h / 2, qRgba(0, 0, 255, 255));
        fillRect(image, 2 + aFrame * 3, 2, 2, 2, qRgba(0, 255, 0, 255));
    } else {
        // Four well-separated opaque quadrants, plus a moving yellow marker.
        fillRect(image, 0, 0, w / 2, h / 2, qRgba(32, 32, 32, 255));
        fillRect(image, w / 2, 0, w - w / 2, h / 2, qRgba(0, 200, 0, 255));
        fillRect(image, 0, h / 2, w / 2, h - h / 2, qRgba(220, 20, 20, 255));
        fillRect(image, w / 2, h / 2, w - w / 2, h - h / 2, qRgba(20, 20, 220, 255));
        fillRect(image, 2 + aFrame * 3, 2, 2, 2, qRgba(255, 255, 0, 255));
    }
    return image;
}

class AcceptanceRenderer : public IExportRenderer {
public:
    explicit AcceptanceRenderer(bool aAlpha) : mAlpha(aAlpha) {}

    bool begin(const ctrl::ExportPlan& aPlan, const ctrl::ExportRequest&, core::Project*,
               ExportError* aError) override {
        mSize = (aPlan.renderSize.isValid() && !aPlan.renderSize.isEmpty()) ? aPlan.renderSize
                                                                           : aPlan.size;
        if (!mSize.isValid() || mSize.isEmpty()) {
            if (aError) {
                *aError = ExportError{ExportError::Internal,
                                      QStringLiteral("the acceptance renderer has no size"),
                                      QString()};
            }
            return false;
        }
        return true;
    }
    bool render(int aFrame, QImage* aImage, ExportError* aError) override {
        if (!aImage || aFrame < 0) {
            if (aError) {
                *aError = ExportError{ExportError::Internal,
                                      QStringLiteral("the acceptance renderer rejected a frame"),
                                      QString()};
            }
            return false;
        }
        *aImage = acceptanceFrame(mSize, aFrame, mAlpha);
        return true;
    }
    int frameCount() const override { return 0; }
    void end() override {}

private:
    bool mAlpha = false;
    QSize mSize;
};

// A real 440 Hz stereo tone, so the muxed audio has content (a silent sample
// would prove only that an audio stream exists).
QString writeToneWav(const QString& aPath, int aRate = 48000, int aChannels = 2,
                     double aSeconds = 0.5, double aFreq = 440.0) {
    QFile file(aPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return QString();
    const int samples = int(aRate * aSeconds);
    const int dataBytes = samples * aChannels * 2;
    QByteArray bytes;
    bytes.reserve(44 + dataBytes);
    const auto put16 = [&bytes](quint16 v) {
        bytes.append(char(v & 0xff));
        bytes.append(char((v >> 8) & 0xff));
    };
    const auto put32 = [&bytes](quint32 v) {
        bytes.append(char(v & 0xff));
        bytes.append(char((v >> 8) & 0xff));
        bytes.append(char((v >> 16) & 0xff));
        bytes.append(char((v >> 24) & 0xff));
    };
    bytes.append(QByteArrayLiteral("RIFF"));
    put32(quint32(36 + dataBytes));
    bytes.append(QByteArrayLiteral("WAVE"));
    bytes.append(QByteArrayLiteral("fmt "));
    put32(16);
    put16(1);
    put16(quint16(aChannels));
    put32(quint32(aRate));
    put32(quint32(aRate * aChannels * 2));
    put16(quint16(aChannels * 2));
    put16(16);
    bytes.append(QByteArrayLiteral("data"));
    put32(quint32(dataBytes));
    for (int i = 0; i < samples; ++i) {
        const double t = double(i) / double(aRate);
        constexpr double kPi = 3.14159265358979323846;
        const double sample = 0.5 * std::sin(2.0 * kPi * aFreq * t);
        const qint16 pcm = qint16(std::lround(sample * 32767.0));
        for (int c = 0; c < aChannels; ++c) {
            bytes.append(char(pcm & 0xff));
            bytes.append(char((quint16(pcm) >> 8) & 0xff));
        }
    }
    file.write(bytes);
    file.close();
    return aPath;
}

ctrl::ExportTarget targetById(const QString& aId) {
    return ctrl::ExportTargets::find(ctrl::ExportTargets::load(), aId);
}

ctrl::ExportTarget syntheticTarget(const QString& aId, const QString& aLabel,
                                   const QString& aContainer, const QString& aCodec,
                                   const QString& aPixFmt, ctrl::Capability aAlpha) {
    ctrl::ExportTarget target;
    target.id = aId;
    target.label = aLabel;
    target.group = QStringLiteral("acceptance");
    target.family = QStringLiteral("file");
    target.klass = ctrl::DestClass::Direct;
    target.container = aContainer;
    target.codec = aCodec;
    target.codecs = QStringList{aCodec};
    target.defaultCodec = aCodec;
    target.pixFmt = aPixFmt;
    target.artifact = ctrl::ArtifactKind::Video;
    target.alpha = aAlpha;
    target.audio = ctrl::Capability::Forbidden;
    target.loop = ctrl::Capability::DefaultOn;
    target.size.mode = ctrl::SizeMode::Free;
    target.verified = true;
    return target;
}

ExportResult runExport(const ctrl::ExportTarget& aTarget, const QString& aOutputPath,
                       const ctrl::FrameSelection& aSelection, int aFps, bool aAlpha,
                       const QString& aImageStem = QString(), int aGifLoop = 0,
                       int aStartNumber = 1, int aDigits = 4, bool aFit = true,
                       OverwritePolicy aOverwrite = OverwritePolicy::Replace) {
    ExportSpec spec;
    spec.target = aTarget;
    spec.request.sourceSize = QSize(kWidth, kHeight);
    spec.request.sourceFps = aFps;
    spec.request.fps = aFps;
    spec.request.selection = aSelection;
    spec.request.playhead = aSelection.total() > 0 ? aSelection.indices().first() : 0;
    spec.request.allowTransparency = aAlpha;
    spec.request.loopCount = aGifLoop;
    spec.quality = ctrl::QualityBucket::Balanced;
    spec.output.path = aOutputPath;
    spec.output.imageStem = aImageStem;
    spec.output.startNumber = aStartNumber;
    spec.output.digits = aDigits;
    spec.output.overwrite = aOverwrite;
    spec.output.verify = true;
    spec.output.capture = CapturePolicy::Stream;
    spec.fitUnderLimit = aFit;
    spec.mute = true;

    ExportJob job(nullptr, spec);
    ProjectFacts facts;
    facts.imageSize = QSize(kWidth, kHeight);
    facts.fps = aFps;
    facts.frameRange = util::Range(0, 999);
    job.setProjectFacts(facts);
    job.setRendererFactory([aAlpha](const ctrl::ExportPlan&) {
        return std::unique_ptr<IExportRenderer>(new AcceptanceRenderer(aAlpha));
    });
    job.start();
    return job.result();
}

bool decodeRgba(const QString& aPath, int aFrames, QByteArray* aOut, bool aCoalesce = true) {
    QStringList args;
    args << aPath;
    if (aCoalesce) args << QStringLiteral("-coalesce");
    args << QStringLiteral("-depth") << QStringLiteral("8") << QStringLiteral("RGBA:-");
    QByteArray raw;
    if (!externalOk(QStringLiteral("magick"), args, &raw)) return false;
    aOut->swap(raw);
    const qint64 wanted = qint64(aFrames) * kWidth * kHeight * 4;
    if (aOut->size() != wanted) {
        QTextStream(stderr) << "magick decode of " << aPath << " gave " << aOut->size()
                            << " bytes, wanted " << wanted << "\n";
        return false;
    }
    return true;
}

const uchar* pixelAt(const QByteArray& aRgba, int aFrame, int aX, int aY) {
    const qint64 offset = (qint64(aFrame) * kWidth * kHeight + qint64(aY) * kWidth + aX) * 4;
    if (offset < 0 || offset + 4 > aRgba.size()) return nullptr;
    return reinterpret_cast<const uchar*>(aRgba.constData()) + offset;
}

void checkAlphaQuadrants(const QByteArray& aRgba, int aFrame, const QString& aWhat) {
    const uchar* tl = pixelAt(aRgba, aFrame, kWidth / 4, kHeight / 4);
    const uchar* tr = pixelAt(aRgba, aFrame, 3 * kWidth / 4, kHeight / 4);
    const uchar* bl = pixelAt(aRgba, aFrame, kWidth / 4, 3 * kHeight / 4);
    const uchar* br = pixelAt(aRgba, aFrame, 3 * kWidth / 4, 3 * kHeight / 4);
    check(tl && tl[3] <= 16, QStringLiteral("%1: transparent quadrant stays transparent (%2)")
                                 .arg(aWhat).arg(tl ? tl[3] : -1));
    check(tr && tr[3] >= 80 && tr[3] <= 180 && tr[0] > 160 && tr[2] < 100,
          QStringLiteral("%1: 50%% red stays semi-transparent (a=%2 r=%3)")
              .arg(aWhat).arg(tr ? tr[3] : -1).arg(tr ? tr[0] : -1));
    check(bl && bl[3] >= 230 && bl[0] > 170 && bl[2] < 100,
          QStringLiteral("%1: opaque red stays opaque red (a=%2 r=%3 b=%4)")
              .arg(aWhat).arg(bl ? bl[3] : -1).arg(bl ? bl[0] : -1).arg(bl ? bl[2] : -1));
    check(br && br[3] >= 230 && br[2] > 170 && br[0] < 100,
          QStringLiteral("%1: opaque blue stays opaque blue (a=%2 b=%3 r=%4)")
              .arg(aWhat).arg(br ? br[3] : -1).arg(br ? br[2] : -1).arg(br ? br[0] : -1));
}

QStringList magickLines(const QString& aPath, const QString& aFormat) {
    QByteArray out;
    if (!externalOk(QStringLiteral("magick"),
                    {QStringLiteral("identify"), QStringLiteral("-format"),
                     aFormat + QLatin1Char('\n'), aPath},
                    &out)) {
        return {};
    }
    QStringList lines = QString::fromUtf8(out).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    // ImageMagick on Windows writes CRLF; the format line must not carry the
    // trailing '\r' into equality checks or field parsers.
    for (QString& line : lines) {
        if (line.endsWith(QLatin1Char('\r')))
            line.chop(1);
    }
    return lines;
}

quint32 readLe32(const QByteArray& aData, int aPos) {
    return quint32(quint8(aData[aPos])) | (quint32(quint8(aData[aPos + 1])) << 8)
           | (quint32(quint8(aData[aPos + 2])) << 16)
           | (quint32(quint8(aData[aPos + 3])) << 24);
}

quint32 readBe32(const QByteArray& aData, int aPos) {
    return (quint32(quint8(aData[aPos])) << 24) | (quint32(quint8(aData[aPos + 1])) << 16)
           | (quint32(quint8(aData[aPos + 2])) << 8) | quint32(quint8(aData[aPos + 3]));
}

int gifLoopCount(const QByteArray& aData) {
    const int at = aData.indexOf(QByteArrayLiteral("NETSCAPE2.0"));
    if (at < 0) return -1; // no loop extension: plays once
    // ... 11-byte identifier, block size 3, sub-block 1, then the loop count.
    const int countAt = at + 11 + 1 + 1;
    if (countAt + 2 > aData.size()) return -1;
    return int(quint8(aData[countAt])) | (int(quint8(aData[countAt + 1])) << 8);
}

struct WebpFacts {
    bool valid = false;
    bool animated = false;
    bool alpha = false;
    int width = 0;
    int height = 0;
    int frames = 0;
    int loop = 0;
    qint64 durationMs = 0;
};

WebpFacts readWebp(const QByteArray& aData) {
    WebpFacts out;
    if (aData.size() < 16 || aData.mid(0, 4) != QByteArrayLiteral("RIFF")
        || aData.mid(8, 4) != QByteArrayLiteral("WEBP")) {
        return out;
    }
    out.valid = true;
    int pos = 12;
    while (pos + 8 <= aData.size()) {
        const QByteArray fourcc = aData.mid(pos, 4);
        const quint32 size = readLe32(aData, pos + 4);
        const int payload = pos + 8;
        if (qint64(payload) + qint64(size) > aData.size()) return WebpFacts();
        if (fourcc == QByteArrayLiteral("VP8X") && size >= 10) {
            const quint8 flags = quint8(aData[payload]);
            out.alpha = (flags & 0x10) != 0;
            out.animated = (flags & 0x02) != 0;
            const auto u24 = [&](int aAt) {
                return int(quint8(aData[aAt])) | (int(quint8(aData[aAt + 1])) << 8)
                       | (int(quint8(aData[aAt + 2])) << 16);
            };
            out.width = u24(payload + 4) + 1;
            out.height = u24(payload + 7) + 1;
        } else if (fourcc == QByteArrayLiteral("ANIM") && size >= 6) {
            out.loop = int(quint8(aData[payload + 4]))
                       | (int(quint8(aData[payload + 5])) << 8);
        } else if (fourcc == QByteArrayLiteral("ANMF") && size >= 16) {
            ++out.frames;
            const auto u24 = [&](int aAt) {
                return int(quint8(aData[aAt])) | (int(quint8(aData[aAt + 1])) << 8)
                       | (int(quint8(aData[aAt + 2])) << 16);
            };
            out.durationMs += u24(payload + 12);
        }
        pos = payload + int(size) + (int(size) & 1);
    }
    return out;
}

bool pngChunk(const QByteArray& aData, const QByteArray& aType, int* aPayload) {
    if (aData.size() < 8 || aData.mid(0, 8) != QByteArrayLiteral("\x89PNG\r\n\x1a\n")) return false;
    int pos = 8;
    while (pos + 8 <= aData.size()) {
        const quint32 size = readBe32(aData, pos);
        const QByteArray type = aData.mid(pos + 4, 4);
        const int payload = pos + 8;
        if (qint64(payload) + qint64(size) + 4 > aData.size()) return false;
        if (type == aType) {
            if (aPayload) *aPayload = payload;
            return true;
        }
        pos = payload + int(size) + 4;
    }
    return false;
}

int pngChunkPos(const QByteArray& aData, const QByteArray& aType) {
    if (aData.size() < 8 || aData.mid(0, 8) != QByteArrayLiteral("\x89PNG\r\n\x1a\n")) return -1;
    int pos = 8;
    while (pos + 8 <= aData.size()) {
        const quint32 size = readBe32(aData, pos);
        const QByteArray type = aData.mid(pos + 4, 4);
        const int payload = pos + 8;
        if (qint64(payload) + qint64(size) + 4 > aData.size()) return -1;
        if (type == aType) return pos;
        pos = payload + int(size) + 4;
    }
    return -1;
}

} // namespace

class TestExportAcceptance : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { requireTools(); }

    void mp4H264WithAudio() {
        requireTools();
        const QString dir = freshDir(QStringLiteral("acceptance_mp4"));
        const QString out = dir + QStringLiteral("/video.mp4");
        const QString wav = writeToneWav(dir + QStringLiteral("/tone.wav"));
        check(!wav.isEmpty(), QStringLiteral("the 440 Hz audio fixture was written"));
        ctrl::ExportTarget target = targetById(QStringLiteral("generic.video"));
        check(!target.id.isEmpty(), QStringLiteral("the generic video row loads"));

        ExportSpec spec;
        spec.target = target;
        spec.request.sourceSize = QSize(kWidth, kHeight);
        spec.request.sourceFps = kFps;
        spec.request.fps = kFps;
        spec.request.selection = ctrl::FrameSelection::fromCount(kFrames);
        spec.request.playhead = 0;
        spec.request.allowTransparency = false;
        spec.request.exportableAudioTracks = 1;
        spec.quality = ctrl::QualityBucket::Balanced;
        spec.output.path = out;
        spec.output.overwrite = OverwritePolicy::Replace;
        spec.output.verify = true;
        spec.mute = false;

        media::AudioMixer::Track track;
        track.path = wav;
        track.startFrame = 0;
        track.endFrame = 0;
        track.volume = 1.0f;
        track.enabled = true;

        ExportJob job(nullptr, spec);
        ProjectFacts facts;
        facts.imageSize = QSize(kWidth, kHeight);
        facts.fps = kFps;
        facts.frameRange = util::Range(0, 999);
        job.setProjectFacts(facts);
        job.setAudioTracks({track});
        job.setRendererFactory([](const ctrl::ExportPlan&) {
            return std::unique_ptr<IExportRenderer>(new AcceptanceRenderer(false));
        });
        job.start();
        const ExportResult r = job.result();
        check(r.status == ExportStatus::Ok,
              QStringLiteral("mp4/h264 with audio exports (%1; %2)")
                  .arg(r.error.message, r.error.detail));
        if (r.status != ExportStatus::Ok) return;
        QTextStream(stdout) << "INFO artifact " << QFileInfo(out).fileName() << " sha256="
                            << sha256(out) << " bytes=" << QFileInfo(out).size() << "\n";

        const QJsonObject probe = ffprobeJson(out);
        const QJsonObject format = probe.value(QStringLiteral("format")).toObject();
        const QJsonObject video = streamOfType(probe, QStringLiteral("video"));
        const QJsonObject audio = streamOfType(probe, QStringLiteral("audio"));
        check(format.value(QStringLiteral("format_name")).toString().contains(
                  QStringLiteral("mp4")),
              QStringLiteral("ffprobe: container is mp4 (%1)")
                  .arg(format.value(QStringLiteral("format_name")).toString()));
        check(video.value(QStringLiteral("codec_name")).toString() == QLatin1String("h264"),
              QStringLiteral("ffprobe: video codec is h264 (%1)")
                  .arg(video.value(QStringLiteral("codec_name")).toString()));
        check(video.value(QStringLiteral("width")).toInt() == kWidth
                  && video.value(QStringLiteral("height")).toInt() == kHeight,
              QStringLiteral("ffprobe: video is %1x%2 (%3x%4)")
                  .arg(kWidth).arg(kHeight)
                  .arg(video.value(QStringLiteral("width")).toInt())
                  .arg(video.value(QStringLiteral("height")).toInt()));
        check(video.value(QStringLiteral("pix_fmt")).toString() == QLatin1String("yuv420p"),
              QStringLiteral("ffprobe: pix_fmt yuv420p (%1)")
                  .arg(video.value(QStringLiteral("pix_fmt")).toString()));
        check(streamFrames(video) == kFrames,
              QStringLiteral("ffprobe: %1 video frames (%2)")
                  .arg(kFrames).arg(streamFrames(video)));
        check(std::abs(ratioText(video.value(QStringLiteral("avg_frame_rate"))) - kFps) < 0.05,
              QStringLiteral("ffprobe: %1 fps (%2)")
                  .arg(kFps).arg(ratioText(video.value(QStringLiteral("avg_frame_rate")))));
        const double duration =
            format.value(QStringLiteral("duration")).toString().toDouble();
        check(std::abs(duration - double(kFrames) / kFps) < 0.12,
              QStringLiteral("ffprobe: duration is about %1 s (%2)")
                  .arg(double(kFrames) / kFps).arg(duration));
        check(audio.value(QStringLiteral("codec_name")).toString() == QLatin1String("aac"),
              QStringLiteral("ffprobe: audio codec is aac (%1)")
                  .arg(audio.value(QStringLiteral("codec_name")).toString()));
        check(audio.value(QStringLiteral("sample_rate")).toString() == QLatin1String("48000")
                  && audio.value(QStringLiteral("channels")).toInt() == 2,
              QStringLiteral("ffprobe: audio is 48000 Hz stereo (%1 Hz, %2 ch)")
                  .arg(audio.value(QStringLiteral("sample_rate")).toString())
                  .arg(audio.value(QStringLiteral("channels")).toInt()));

        // The whole file decodes cleanly with ffmpeg.
        check(externalOk(QStringLiteral("ffmpeg"),
                         {QStringLiteral("-v"), QStringLiteral("error"),
                          QStringLiteral("-i"), out, QStringLiteral("-f"),
                          QStringLiteral("null"), QStringLiteral("-")}),
              QStringLiteral("ffmpeg decodes every video and audio packet"));

        // Video pixels: decoded RGBA frame 0 has the expected quadrants.
        QByteArray rgba;
        check(externalOk(QStringLiteral("ffmpeg"),
                         {QStringLiteral("-v"), QStringLiteral("error"),
                          QStringLiteral("-i"), out, QStringLiteral("-frames:v"),
                          QStringLiteral("1"), QStringLiteral("-f"), QStringLiteral("rawvideo"),
                          QStringLiteral("-pix_fmt"), QStringLiteral("rgba"),
                          QStringLiteral("-")},
                         &rgba),
              QStringLiteral("ffmpeg decodes the first video frame"));
        check(rgba.size() >= kWidth * kHeight * 4,
              QStringLiteral("decoded video frame has pixels (%1 bytes)").arg(rgba.size()));
        if (rgba.size() >= kWidth * kHeight * 4) {
            const auto pixel = [&](int aX, int aY) {
                return reinterpret_cast<const uchar*>(rgba.constData())
                       + (aY * kWidth + aX) * 4;
            };
            const uchar* bl = pixel(kWidth / 4, 3 * kHeight / 4);
            const uchar* br = pixel(3 * kWidth / 4, 3 * kHeight / 4);
            const uchar* tr = pixel(3 * kWidth / 4, kHeight / 4);
            check(bl[0] > bl[1] + 50 && bl[0] > bl[2] + 50,
                  QStringLiteral("decoded video: BL quadrant is red (%1,%2,%3)")
                      .arg(bl[0]).arg(bl[1]).arg(bl[2]));
            check(br[2] > br[0] + 50 && br[2] > br[1] + 50,
                  QStringLiteral("decoded video: BR quadrant is blue (%1,%2,%3)")
                      .arg(br[0]).arg(br[1]).arg(br[2]));
            check(tr[1] > tr[0] + 30 && tr[1] > tr[2] + 30,
                  QStringLiteral("decoded video: TR quadrant is green (%1,%2,%3)")
                      .arg(tr[0]).arg(tr[1]).arg(tr[2]));
        }

        // Audio content: decode PCM and prove a ~440 Hz tone is audible.
        QByteArray pcm;
        check(externalOk(QStringLiteral("ffmpeg"),
                         {QStringLiteral("-v"), QStringLiteral("error"),
                          QStringLiteral("-i"), out, QStringLiteral("-map"),
                          QStringLiteral("0:a:0"), QStringLiteral("-f"),
                          QStringLiteral("s16le"), QStringLiteral("-ac"),
                          QStringLiteral("1"), QStringLiteral("-ar"),
                          QStringLiteral("48000"), QStringLiteral("-")},
                         &pcm),
              QStringLiteral("ffmpeg decodes the audio stream"));
        const int samples = pcm.size() / 2;
        check(samples > 6000,
              QStringLiteral("decoded audio has a real duration (%1 samples)").arg(samples));
        if (samples > 6000) {
            const int first = 1024;
            const int last = samples - 1024;
            double sumSq = 0.0;
            int signChanges = 0;
            int previousSign = 0;
            for (int i = first; i < last; ++i) {
                const qint16 s = qint16(quint8(pcm[i * 2]))
                                 | qint16(qint16(quint8(pcm[i * 2 + 1])) << 8);
                const double v = double(s);
                sumSq += v * v;
                const int sign = v > 0 ? 1 : (v < 0 ? -1 : 0);
                if (sign != 0) {
                    if (previousSign != 0 && sign != previousSign) ++signChanges;
                    previousSign = sign;
                }
            }
            const double rms = std::sqrt(sumSq / double(last - first));
            const double seconds = double(last - first) / 48000.0;
            const double freq = double(signChanges) / 2.0 / seconds;
            check(rms > 2000.0, QStringLiteral("decoded audio is audible (rms %1)").arg(rms));
            check(freq > 350.0 && freq < 530.0,
                  QStringLiteral("decoded audio is the 440 Hz tone (%1 Hz)").arg(freq));
        }
    }

    void alphaWebm() {
        requireTools();
        const QString dir = freshDir(QStringLiteral("acceptance_webm"));
        const QString out = dir + QStringLiteral("/alpha.webm");
        ctrl::ExportTarget target = targetById(QStringLiteral("obs.overlay"));
        check(!target.id.isEmpty(), QStringLiteral("the OBS overlay row loads"));
        const ExportResult r =
            runExport(target, out, ctrl::FrameSelection::fromCount(kFrames), kFps, true);
        check(r.status == ExportStatus::Ok,
              QStringLiteral("alpha WebM exports (%1; %2)")
                  .arg(r.error.message, r.error.detail));
        if (r.status != ExportStatus::Ok) return;
        QTextStream(stdout) << "INFO artifact " << QFileInfo(out).fileName() << " sha256="
                            << sha256(out) << " bytes=" << QFileInfo(out).size() << "\n";

        const QJsonObject probe = ffprobeJson(out);
        const QJsonObject format = probe.value(QStringLiteral("format")).toObject();
        const QJsonObject video = streamOfType(probe, QStringLiteral("video"));
        check(format.value(QStringLiteral("format_name")).toString().contains(
                  QStringLiteral("webm")),
              QStringLiteral("ffprobe: container is webm (%1)")
                  .arg(format.value(QStringLiteral("format_name")).toString()));
        check(video.value(QStringLiteral("codec_name")).toString() == QLatin1String("vp9"),
              QStringLiteral("ffprobe: video codec is vp9 (%1)")
                  .arg(video.value(QStringLiteral("codec_name")).toString()));
        check(video.value(QStringLiteral("width")).toInt() == kWidth
                  && video.value(QStringLiteral("height")).toInt() == kHeight,
              QStringLiteral("ffprobe: WebM is %1x%2").arg(kWidth).arg(kHeight));
        check(streamFrames(video) == kFrames,
              QStringLiteral("ffprobe: %1 WebM frames (%2)")
                  .arg(kFrames).arg(streamFrames(video)));
        const QJsonObject tags = video.value(QStringLiteral("tags")).toObject();
        bool alphaTagged = tags.value(QStringLiteral("alpha_mode")).toString()
                           == QLatin1String("1");
        const QJsonArray sideData = video.value(QStringLiteral("side_data_list")).toArray();
        for (const QJsonValue& value : sideData) {
            const QJsonObject sd = value.toObject();
            if (sd.value(QStringLiteral("side_data_type")).toString().contains(
                    QStringLiteral("Alpha"))
                || sd.value(QStringLiteral("alpha_mode")).toString() == QLatin1String("1")) {
                alphaTagged = true;
            }
        }
        check(alphaTagged, QStringLiteral("ffprobe: the stream carries alpha_mode=1"));
        check(streamOfType(probe, QStringLiteral("audio")).isEmpty(),
              QStringLiteral("ffprobe: the WebM has no audio stream"));

        // Decode with the libvpx decoder (the native VP9 decoder drops alpha).
        QByteArray rgba;
        check(externalOk(QStringLiteral("ffmpeg"),
                         {QStringLiteral("-v"), QStringLiteral("error"),
                          QStringLiteral("-c:v"), QStringLiteral("libvpx-vp9"),
                          QStringLiteral("-i"), out, QStringLiteral("-frames:v"),
                          QStringLiteral("1"), QStringLiteral("-f"), QStringLiteral("rawvideo"),
                          QStringLiteral("-pix_fmt"), QStringLiteral("rgba"),
                          QStringLiteral("-")},
                         &rgba),
              QStringLiteral("ffmpeg/libvpx-vp9 decodes the alpha WebM"));
        check(rgba.size() >= kWidth * kHeight * 4,
              QStringLiteral("decoded WebM frame has pixels (%1 bytes)").arg(rgba.size()));
        if (rgba.size() >= kWidth * kHeight * 4) {
            checkAlphaQuadrants(rgba, 0, QStringLiteral("WebM"));
            const uchar* marker = pixelAt(rgba, 0, 3, 3);
            check(marker && marker[1] > 170 && marker[0] < 130 && marker[2] < 130,
                  QStringLiteral("WebM: the moving green marker survived (rgba %1,%2,%3,%4)")
                      .arg(marker ? marker[0] : -1).arg(marker ? marker[1] : -1)
                      .arg(marker ? marker[2] : -1).arg(marker ? marker[3] : -1));
        }
    }

    void gifAnimation() {
        requireTools();
        const QString dir = freshDir(QStringLiteral("acceptance_gif"));
        const QString out = dir + QStringLiteral("/anim.gif");
        const ctrl::ExportTarget target = syntheticTarget(
            QStringLiteral("acceptance.gif"), QStringLiteral("GIF acceptance"),
            QStringLiteral("gif"), QStringLiteral("gif"), QStringLiteral("pal8"),
            ctrl::Capability::Choice);
        const ExportResult r =
            runExport(target, out, ctrl::FrameSelection::fromCount(kFrames), kGifFps, false,
                      QString(), 0);
        check(r.status == ExportStatus::Ok,
              QStringLiteral("GIF exports (%1; %2)").arg(r.error.message, r.error.detail));
        if (r.status != ExportStatus::Ok) return;
        QTextStream(stdout) << "INFO artifact " << QFileInfo(out).fileName() << " sha256="
                            << sha256(out) << " bytes=" << QFileInfo(out).size() << "\n";

        const QJsonObject probe = ffprobeJson(out);
        const QJsonObject format = probe.value(QStringLiteral("format")).toObject();
        const QJsonObject video = streamOfType(probe, QStringLiteral("video"));
        check(format.value(QStringLiteral("format_name")).toString().contains(
                  QStringLiteral("gif")),
              QStringLiteral("ffprobe: container is gif (%1)")
                  .arg(format.value(QStringLiteral("format_name")).toString()));
        check(video.value(QStringLiteral("codec_name")).toString() == QLatin1String("gif"),
              QStringLiteral("ffprobe: video codec is gif (%1)")
                  .arg(video.value(QStringLiteral("codec_name")).toString()));
        check(video.value(QStringLiteral("width")).toInt() == kWidth
                  && video.value(QStringLiteral("height")).toInt() == kHeight,
              QStringLiteral("ffprobe: GIF is %1x%2 (%3x%4)")
                  .arg(kWidth).arg(kHeight)
                  .arg(video.value(QStringLiteral("width")).toInt())
                  .arg(video.value(QStringLiteral("height")).toInt()));
        check(streamFrames(video) == kFrames,
              QStringLiteral("ffprobe: %1 GIF frames (%2)")
                  .arg(kFrames).arg(streamFrames(video)));
        check(std::abs(ratioText(video.value(QStringLiteral("avg_frame_rate"))) - kGifFps) < 0.1,
              QStringLiteral("ffprobe: GIF rate is %1 fps (%2)")
                  .arg(kGifFps).arg(ratioText(video.value(QStringLiteral("avg_frame_rate")))));

        const QStringList identify =
            magickLines(out, QStringLiteral("%n|%W|%H|%T"));
        check(!identify.isEmpty(), QStringLiteral("magick identify reports the GIF"));
        if (!identify.isEmpty()) {
            const QStringList first = identify.first().split(QLatin1Char('|'));
            check(first.size() == 4 && first.at(0).toInt() == kFrames,
                  QStringLiteral("magick: %1 frames (%2)")
                      .arg(kFrames).arg(first.value(0)));
            check(first.value(1).toInt() == kWidth && first.value(2).toInt() == kHeight,
                  QStringLiteral("magick: canvas %1x%2 (%3x%4)")
                      .arg(kWidth).arg(kHeight).arg(first.value(1)).arg(first.value(2)));
            for (int i = 0; i < identify.size(); ++i) {
                const QStringList fields = identify.at(i).split(QLatin1Char('|'));
                check(fields.value(3).toInt() == 10,
                      QStringLiteral("magick: frame %1 delay is 10 cs (%2)")
                          .arg(i).arg(fields.value(3)));
            }
        }
        QFile file(out);
        check(file.open(QIODevice::ReadOnly), QStringLiteral("the GIF is readable"));
        const QByteArray bytes = file.readAll();
        check(gifLoopCount(bytes) == 0,
              QStringLiteral("the GIF loops forever (NETSCAPE loop=%1)").arg(gifLoopCount(bytes)));
        check(magickLines(out, QStringLiteral("%m")).value(0) == QLatin1String("GIF"),
              QStringLiteral("magick: format is GIF"));

        QByteArray rgba;
        check(decodeRgba(out, kFrames, &rgba, true),
              QStringLiteral("magick decodes all GIF frames (%1 bytes)").arg(rgba.size()));
        if (!rgba.isEmpty()) {
            for (int f = 0; f < kFrames && rgba.size() == kFrames * kWidth * kHeight * 4; ++f) {
                const uchar* marker = pixelAt(rgba, f, 3 + f * 3, 3);
                check(marker && marker[0] > 180 && marker[1] > 180 && marker[2] < 100,
                      QStringLiteral("GIF frame %1 has the yellow marker at its position (%2,%3,%4)")
                          .arg(f).arg(marker ? marker[0] : -1).arg(marker ? marker[1] : -1)
                          .arg(marker ? marker[2] : -1));
                const uchar* br = pixelAt(rgba, f, 3 * kWidth / 4, 3 * kHeight / 4);
                check(br && br[2] > 150 && br[0] < 100,
                      QStringLiteral("GIF frame %1 keeps the blue quadrant").arg(f));
            }
        }
    }

    void stillPng() {
        requireTools();
        const QString dir = freshDir(QStringLiteral("acceptance_still"));
        const QString out = dir + QStringLiteral("/still.png");
        ctrl::ExportTarget target = targetById(QStringLiteral("still.pixiv.illustration"));
        check(!target.id.isEmpty(), QStringLiteral("the still row loads"));
        const ExportResult r =
            runExport(target, out, ctrl::FrameSelection::fromCount(1), kFps, true);
        check(r.status == ExportStatus::Ok,
              QStringLiteral("still PNG exports (%1; %2)")
                  .arg(r.error.message, r.error.detail));
        if (r.status != ExportStatus::Ok) return;
        QTextStream(stdout) << "INFO artifact " << QFileInfo(out).fileName() << " sha256="
                            << sha256(out) << " bytes=" << QFileInfo(out).size() << "\n";
        check(r.files.size() == 1 && r.files.first().path == out,
              QStringLiteral("the result names the one still file"));
        check(QDir(dir).entryList(QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot).size() == 1,
              QStringLiteral("one file was written"));

        const QStringList lines = magickLines(out, QStringLiteral("%m|%w|%h"));
        check(lines.size() == 1, QStringLiteral("magick identifies one still frame"));
        if (!lines.isEmpty()) {
            const QStringList fields = lines.first().split(QLatin1Char('|'));
            check(fields.value(0) == QLatin1String("PNG"),
                  QStringLiteral("magick: format is PNG (%1)").arg(fields.value(0)));
            check(fields.value(1).toInt() == kWidth && fields.value(2).toInt() == kHeight,
                  QStringLiteral("magick: still is %1x%2 (%3x%4)")
                      .arg(kWidth).arg(kHeight).arg(fields.value(1)).arg(fields.value(2)));
        }
        QByteArray rgba;
        check(decodeRgba(out, 1, &rgba, false),
              QStringLiteral("magick decodes the still (%1 bytes)").arg(rgba.size()));
        if (!rgba.isEmpty()) checkAlphaQuadrants(rgba, 0, QStringLiteral("still PNG"));
    }

    void sequencePng() {
        requireTools();
        const QString dir = freshDir(QStringLiteral("acceptance_sequence"));
        ctrl::ExportTarget target = targetById(QStringLiteral("generic.sequence"));
        check(!target.id.isEmpty(), QStringLiteral("the sequence row loads"));
        const int frames = 5;
        const ExportResult r =
            runExport(target, dir, ctrl::FrameSelection::fromCount(frames), kFps, true,
                      QStringLiteral("shot"), 0, 9, 3);
        check(r.status == ExportStatus::Ok,
              QStringLiteral("PNG sequence exports (%1; %2)")
                  .arg(r.error.message, r.error.detail));
        if (r.status != ExportStatus::Ok) return;
        check(r.files.size() == frames,
              QStringLiteral("the result has one entry per frame (%1)").arg(r.files.size()));
        const QStringList entries =
            QDir(dir).entryList(QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot, QDir::Name);
        check(entries.size() == frames,
              QStringLiteral("the folder holds exactly %1 frames (%2)")
                  .arg(frames).arg(entries.join(QStringLiteral(", "))));
        for (int f = 0; f < frames; ++f) {
            const QString expected =
                QStringLiteral("shot%1.png").arg(9 + f, 3, 10, QLatin1Char('0'));
            check(entries.value(f) == expected,
                  QStringLiteral("frame %1 is named %2 (got %3)")
                      .arg(f).arg(expected, entries.value(f)));
            const QString path = dir + QLatin1Char('/') + expected;
            check(QFileInfo::exists(path), QStringLiteral("%1 exists").arg(expected));
            QTextStream(stdout) << "INFO artifact " << expected << " sha256=" << sha256(path)
                                << " bytes=" << QFileInfo(path).size() << "\n";
            const QStringList lines = magickLines(path, QStringLiteral("%m|%n|%w|%h"));
            const QStringList fields = lines.isEmpty()
                                           ? QStringList()
                                           : lines.first().split(QLatin1Char('|'));
            check(lines.size() == 1 && fields.value(0) == QLatin1String("PNG")
                      && fields.value(1).toInt() == 1
                      && fields.value(2).toInt() == kWidth
                      && fields.value(3).toInt() == kHeight,
                  QStringLiteral("magick: %1 is one PNG at %2x%3")
                      .arg(expected).arg(kWidth).arg(kHeight));
            QByteArray rgba;
            check(decodeRgba(path, 1, &rgba, false),
                  QStringLiteral("magick decodes %1").arg(expected));
            if (rgba.isEmpty()) continue;
            checkAlphaQuadrants(rgba, 0, expected);
            const uchar* marker = pixelAt(rgba, 0, 3 + f * 3, 3);
            check(marker && marker[1] > 170 && marker[0] < 130 && marker[2] < 100,
                  QStringLiteral("%1 carries its frame's green marker (rgba %2,%3,%4,%5)")
                      .arg(expected).arg(marker ? marker[0] : -1)
                      .arg(marker ? marker[1] : -1).arg(marker ? marker[2] : -1)
                      .arg(marker ? marker[3] : -1));
        }
    }

    void animatedApng() {
        requireTools();
        const QString dir = freshDir(QStringLiteral("acceptance_apng"));
        const QString out = dir + QStringLiteral("/anim.apng");
        const ctrl::ExportTarget target = syntheticTarget(
            QStringLiteral("acceptance.apng"), QStringLiteral("APNG acceptance"),
            QStringLiteral("apng"), QStringLiteral("apng"), QStringLiteral("rgba"),
            ctrl::Capability::Required);
        const ExportResult r =
            runExport(target, out, ctrl::FrameSelection::fromCount(kFrames), kFps, true);
        check(r.status == ExportStatus::Ok,
              QStringLiteral("APNG exports (%1; %2)").arg(r.error.message, r.error.detail));
        if (r.status != ExportStatus::Ok) return;
        QTextStream(stdout) << "INFO artifact " << QFileInfo(out).fileName() << " sha256="
                            << sha256(out) << " bytes=" << QFileInfo(out).size() << "\n";

        const QJsonObject probe = ffprobeJson(out);
        const QJsonObject format = probe.value(QStringLiteral("format")).toObject();
        const QJsonObject video = streamOfType(probe, QStringLiteral("video"));
        check(format.value(QStringLiteral("format_name")).toString().contains(
                  QStringLiteral("apng")),
              QStringLiteral("ffprobe: format is APNG (%1)")
                  .arg(format.value(QStringLiteral("format_name")).toString()));
        check(video.value(QStringLiteral("codec_name")).toString() == QLatin1String("apng"),
              QStringLiteral("ffprobe: codec is apng (%1)")
                  .arg(video.value(QStringLiteral("codec_name")).toString()));
        check(video.value(QStringLiteral("width")).toInt() == kWidth
                  && video.value(QStringLiteral("height")).toInt() == kHeight,
              QStringLiteral("ffprobe: APNG is %1x%2").arg(kWidth).arg(kHeight));
        check(streamFrames(video) == kFrames,
              QStringLiteral("ffprobe: %1 APNG frames (%2)")
                  .arg(kFrames).arg(streamFrames(video)));
        QFile file(out);
        check(file.open(QIODevice::ReadOnly), QStringLiteral("the APNG is readable"));
        const QByteArray bytes = file.readAll();
        int actl = 0;
        check(pngChunk(bytes, QByteArrayLiteral("acTL"), &actl),
              QStringLiteral("the APNG has an acTL animation control chunk"));
        if (actl > 0 && actl + 8 <= bytes.size()) {
            check(readBe32(bytes, actl) == quint32(kFrames),
                  QStringLiteral("acTL num_frames = %1 (%2)")
                      .arg(kFrames).arg(readBe32(bytes, actl)));
        }
        // ffmpeg's APNG decoder reads every frame (ImageMagick's reads only the first).
        QByteArray rgba;
        check(externalOk(QStringLiteral("ffmpeg"),
                         {QStringLiteral("-v"), QStringLiteral("error"),
                          QStringLiteral("-i"), out, QStringLiteral("-f"),
                          QStringLiteral("rawvideo"), QStringLiteral("-pix_fmt"),
                          QStringLiteral("rgba"), QStringLiteral("-")},
                         &rgba),
              QStringLiteral("ffmpeg decodes the APNG"));
        check(rgba.size() == kFrames * kWidth * kHeight * 4,
              QStringLiteral("APNG has %1 frames of RGBA (%2 bytes)")
                  .arg(kFrames).arg(rgba.size()));
        if (rgba.size() == kFrames * kWidth * kHeight * 4) {
            checkAlphaQuadrants(rgba, 0, QStringLiteral("APNG frame 0"));
            for (int f = 0; f < kFrames; ++f) {
                const uchar* marker = pixelAt(rgba, f, 3 + f * 3, 3);
                check(marker && marker[1] > 170 && marker[0] < 130 && marker[2] < 130,
                      QStringLiteral("APNG frame %1 has the green marker (%2,%3,%4)")
                          .arg(f).arg(marker ? marker[0] : -1)
                          .arg(marker ? marker[1] : -1).arg(marker ? marker[2] : -1));
            }
        }
    }

    void animatedWebp() {
        requireTools();
        const QString dir = freshDir(QStringLiteral("acceptance_webp"));
        const QString out = dir + QStringLiteral("/anim.webp");
        ctrl::ExportTarget target = targetById(QStringLiteral("generic.animation"));
        check(!target.id.isEmpty(), QStringLiteral("the animated image row loads"));
        const ExportResult r =
            runExport(target, out, ctrl::FrameSelection::fromCount(kFrames), kFps, true);
        check(r.status == ExportStatus::Ok,
              QStringLiteral("animated WebP exports (%1; %2)")
                  .arg(r.error.message, r.error.detail));
        if (r.status != ExportStatus::Ok) return;
        QTextStream(stdout) << "INFO artifact " << QFileInfo(out).fileName() << " sha256="
                            << sha256(out) << " bytes=" << QFileInfo(out).size() << "\n";

        const QStringList identify = magickLines(out, QStringLiteral("%n|%W|%H"));
        check(!identify.isEmpty(), QStringLiteral("magick identify reports the WebP"));
        if (!identify.isEmpty()) {
            const QStringList first = identify.first().split(QLatin1Char('|'));
            check(first.size() == 3 && first.at(0).toInt() == kFrames,
                  QStringLiteral("magick: %1 WebP frames (%2)")
                      .arg(kFrames).arg(first.value(0)));
            check(first.value(1).toInt() == kWidth && first.value(2).toInt() == kHeight,
                  QStringLiteral("magick: WebP canvas %1x%2 (%3x%4)")
                      .arg(kWidth).arg(kHeight).arg(first.value(1)).arg(first.value(2)));
        }
        QFile file(out);
        check(file.open(QIODevice::ReadOnly), QStringLiteral("the WebP is readable"));
        const QByteArray bytes = file.readAll();
        const WebpFacts w = readWebp(bytes);
        check(w.valid && w.animated && w.frames == kFrames,
              QStringLiteral("RIFF: animated WebP with %1 frames (%2)")
                  .arg(kFrames).arg(w.frames));
        check(w.alpha, QStringLiteral("RIFF: VP8X alpha flag is set"));
        check(w.width == kWidth && w.height == kHeight,
              QStringLiteral("RIFF: VP8X canvas is %1x%2 (%3x%4)")
                  .arg(kWidth).arg(kHeight).arg(w.width).arg(w.height));
        const double expectedMs = 1000.0 * kFrames / kFps;
        check(std::abs(double(w.durationMs) - expectedMs) < 60.0,
              QStringLiteral("RIFF: ANMF durations total %1 ms (%2)")
                  .arg(expectedMs).arg(w.durationMs));

        QByteArray rgba;
        check(decodeRgba(out, kFrames, &rgba, true),
              QStringLiteral("magick decodes all WebP frames (%1 bytes)").arg(rgba.size()));
        if (rgba.size() == kFrames * kWidth * kHeight * 4) {
            checkAlphaQuadrants(rgba, 0, QStringLiteral("WebP frame 0"));
            for (int f = 0; f < kFrames; ++f) {
                if (f > 0) {
                    // Lossy WebP animation frames decode through coalescing can
                    // carry a slightly different 50% alpha value; what must hold
                    // on EVERY frame is that the alpha plane exists: transparent
                    // stays transparent, semi stays partial, opaque stays opaque.
                    const uchar* tl = pixelAt(rgba, f, kWidth / 4, kHeight / 4);
                    const uchar* tr = pixelAt(rgba, f, 3 * kWidth / 4, kHeight / 4);
                    const uchar* bl = pixelAt(rgba, f, kWidth / 4, 3 * kHeight / 4);
                    const uchar* br = pixelAt(rgba, f, 3 * kWidth / 4, 3 * kHeight / 4);
                    check(tl && tl[3] <= 16,
                          QStringLiteral("WebP frame %1 keeps its transparent quadrant (a=%2)")
                              .arg(f).arg(tl ? tl[3] : -1));
                    check(tr && tr[3] >= 80 && tr[3] <= 250 && tr[0] > 160 && tr[2] < 100,
                          QStringLiteral("WebP frame %1 keeps partial alpha (a=%2 r=%3)")
                              .arg(f).arg(tr ? tr[3] : -1).arg(tr ? tr[0] : -1));
                    check(bl && bl[3] >= 230 && bl[0] > 170 && bl[2] < 100,
                          QStringLiteral("WebP frame %1 keeps opaque red (a=%2)")
                              .arg(f).arg(bl ? bl[3] : -1));
                    check(br && br[3] >= 230 && br[2] > 170 && br[0] < 100,
                          QStringLiteral("WebP frame %1 keeps opaque blue (a=%2)")
                              .arg(f).arg(br ? br[3] : -1));
                }
                const uchar* marker = pixelAt(rgba, f, 3 + f * 3, 3);
                check(marker && marker[1] > 140 && marker[0] < 150 && marker[2] < 150,
                      QStringLiteral("WebP frame %1 has the green marker (%2,%3,%4)")
                          .arg(f).arg(marker ? marker[0] : -1)
                          .arg(marker ? marker[1] : -1).arg(marker ? marker[2] : -1));
            }
        }
    }

    void destinationLoopRows() {
        // The shipped destination rows with a finite loop contract must write it
        // to the format's own field (LINE APNG plays=2, KakaoTalk WebP loop=4,
        // WeChat GIF forever), parsed here by container bytes + external tools.
        requireTools();
        {
            const QString dir = freshDir(QStringLiteral("acceptance_row_line"));
            const QString out = dir + QStringLiteral("/line.apng");
            const ctrl::ExportTarget target = targetById(QStringLiteral("line.sticker"));
            check(!target.id.isEmpty(), QStringLiteral("line.sticker row loads"));
            const ExportResult r =
                runExport(target, out, ctrl::FrameSelection::fromCount(5), 24, true,
                          QString(), 2, 1, 4, false);
            check(r.status == ExportStatus::Ok,
                  QStringLiteral("LINE APNG exports (%1; %2; %3)")
                      .arg(r.error.message, r.error.detail, r.log));
            if (r.status == ExportStatus::Ok) {
                QFile file(out);
                check(file.open(QIODevice::ReadOnly), QStringLiteral("LINE APNG readable"));
                const QByteArray bytes = file.readAll();
                int actl = 0;
                check(pngChunk(bytes, QByteArrayLiteral("acTL"), &actl) && actl + 8 <= bytes.size(),
                      QStringLiteral("LINE APNG has acTL"));
                if (actl > 0 && actl + 8 <= bytes.size()) {
                    check(readBe32(bytes, actl) == 5,
                          QStringLiteral("LINE APNG stores 5 frames (%1)")
                              .arg(readBe32(bytes, actl)));
                    check(readBe32(bytes, actl + 4) == 2,
                          QStringLiteral("LINE APNG stores 2 plays (%1)")
                              .arg(readBe32(bytes, actl + 4)));
                }
            }
        }
        {
            const QString dir = freshDir(QStringLiteral("acceptance_row_kakao"));
            const QString out = dir + QStringLiteral("/kakao.webp");
            const ctrl::ExportTarget target = targetById(QStringLiteral("kakaotalk.sticker"));
            check(!target.id.isEmpty(), QStringLiteral("kakaotalk.sticker row loads"));
            const ExportResult r =
                runExport(target, out, ctrl::FrameSelection::fromCount(2), 24, true,
                          QString(), 0, 1, 4, false);
            check(r.status == ExportStatus::Ok,
                  QStringLiteral("KakaoTalk WebP exports (%1; %2; %3)")
                      .arg(r.error.message, r.error.detail, r.log));
            if (r.status == ExportStatus::Ok) {
                QFile file(out);
                check(file.open(QIODevice::ReadOnly), QStringLiteral("KakaoTalk WebP readable"));
                const WebpFacts w = readWebp(file.readAll());
                check(w.valid && w.animated && w.frames == 2,
                      QStringLiteral("KakaoTalk WebP has 2 frames (%1)").arg(w.frames));
                check(w.loop == 4, QStringLiteral("KakaoTalk WebP loops 4 times (%1)").arg(w.loop));
            }
        }
        {
            const QString dir = freshDir(QStringLiteral("acceptance_row_wechat"));
            const QString out = dir + QStringLiteral("/wechat.gif");
            const ctrl::ExportTarget target = targetById(QStringLiteral("wechat.sticker"));
            check(!target.id.isEmpty(), QStringLiteral("wechat.sticker row loads"));
            const ExportResult r =
                runExport(target, out, ctrl::FrameSelection::fromCount(2), 24, false,
                          QString(), 5, 1, 4, false);
            check(r.status == ExportStatus::Ok,
                  QStringLiteral("WeChat GIF exports (%1; %2; %3)")
                      .arg(r.error.message, r.error.detail, r.log));
            if (r.status == ExportStatus::Ok) {
                QFile file(out);
                check(file.open(QIODevice::ReadOnly), QStringLiteral("WeChat GIF readable"));
                const QByteArray bytes = file.readAll();
                check(gifLoopCount(bytes) == 0,
                      QStringLiteral("WeChat GIF loops forever (%1)").arg(gifLoopCount(bytes)));
                const QStringList identify =
                    magickLines(out, QStringLiteral("%n|%W|%H"));
                const QStringList first = identify.isEmpty()
                                              ? QStringList()
                                              : identify.first().split(QLatin1Char('|'));
                check(first.value(0).toInt() == 2 && first.value(1).toInt() == 240
                          && first.value(2).toInt() == 240,
                      QStringLiteral("WeChat GIF is 2 frames 240x240 (%1)")
                          .arg(first.join(QLatin1Char('|'))));
            }
        }
    }

    void unicodeCollisionAndCancel() {
        // Real filesystem paths/failure path through ExportJob: Unicode + spaces
        // filename with KeepBoth leaves the first artifact byte-identical and
        // writes a numbered valid artifact; cancel mid-render leaves no output or
        // temporary file behind.
        requireTools();
        const QString dir = freshDir(QStringLiteral("acceptance_ünï code 名称"));
        const QString out = dir + QStringLiteral("/cát 图.png");
        const ctrl::ExportTarget still = targetById(QStringLiteral("still.pixiv.illustration"));
        check(!still.id.isEmpty(), QStringLiteral("the still row loads"));
        const ExportResult first = runExport(
            still, out, ctrl::FrameSelection::fromCount(1), kFps, true, QString(), 0, 1, 4,
            true, OverwritePolicy::KeepBoth);
        check(first.status == ExportStatus::Ok,
              QStringLiteral("Unicode path export succeeds (%1; %2; %3)")
                  .arg(first.error.message, first.error.detail, first.log));
        if (first.status == ExportStatus::Ok) {
            check(first.files.size() == 1 && QFileInfo::exists(out),
                  QStringLiteral("the first Unicode artifact is at the typed path"));
            const QString firstHash = sha256(out);
            const ExportResult second = runExport(
                still, out, ctrl::FrameSelection::fromCount(1), kFps, true, QString(), 0, 1, 4,
                true, OverwritePolicy::KeepBoth);
            check(second.status == ExportStatus::Ok,
                  QStringLiteral("second Unicode path export succeeds (%1; %2)")
                      .arg(second.error.message, second.error.detail));
            if (second.status == ExportStatus::Ok) {
                const QString secondPath =
                    second.files.isEmpty() ? QString() : second.files.first().path;
                check(secondPath != out && QFileInfo::exists(secondPath),
                      QStringLiteral("KeepBoth writes a numbered file (%1)").arg(secondPath));
                check(sha256(out) == firstHash,
                      QStringLiteral("KeepBoth leaves the first artifact byte-identical"));
                const QStringList lines = magickLines(secondPath, QStringLiteral("%m|%w|%h"));
                check(lines.size() == 1 && lines.first().startsWith(QStringLiteral("PNG|32|24")),
                      QStringLiteral("the numbered artifact decodes externally (%1)")
                          .arg(lines.join(QLatin1Char(';'))));
            }
        }

        // Cancel during rendering through the real job: no final file, no temp.
        const QString cancelDir = freshDir(QStringLiteral("acceptance_cancel"));
        const QString cancelOut = cancelDir + QStringLiteral("/canceled.mp4");
        ctrl::ExportTarget video = targetById(QStringLiteral("generic.video"));
        check(!video.id.isEmpty(), QStringLiteral("the generic video row loads"));
        ExportSpec spec;
        spec.target = video;
        spec.request.sourceSize = QSize(kWidth, kHeight);
        spec.request.sourceFps = kFps;
        spec.request.fps = kFps;
        spec.request.selection = ctrl::FrameSelection::fromCount(4);
        spec.request.playhead = 0;
        spec.request.allowTransparency = false;
        spec.quality = ctrl::QualityBucket::Balanced;
        spec.output.path = cancelOut;
        spec.output.overwrite = OverwritePolicy::Replace;
        spec.output.verify = true;
        spec.mute = true;
        ExportJob job(nullptr, spec);
        ProjectFacts facts;
        facts.imageSize = QSize(kWidth, kHeight);
        facts.fps = kFps;
        facts.frameRange = util::Range(0, 999);
        job.setProjectFacts(facts);
        job.setRendererFactory([](const ctrl::ExportPlan&) {
            return std::unique_ptr<IExportRenderer>(new AcceptanceRenderer(false));
        });
        bool requestedCancel = false;
        QObject::connect(&job, &ExportJob::progressChanged, &job,
                         [&](const ExportProgress& aProgress) {
                             if (!requestedCancel && aProgress.stage == ExportStage::Rendering
                                 && aProgress.framesDone >= 1) {
                                 requestedCancel = true;
                                 job.cancel();
                             }
                         });
        job.start();
        const ExportResult cr = job.result();
        check(requestedCancel, QStringLiteral("cancel was requested mid-render"));
        check(cr.status == ExportStatus::Canceled
                  && cr.error.code == ExportError::Canceled,
              QStringLiteral("cancelled export reports Canceled (%1)").arg(cr.error.message));
        check(!QFileInfo::exists(cancelOut),
              QStringLiteral("a cancelled export leaves no final file"));
        check(QDir(cancelDir).entryList(QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot).isEmpty(),
              QStringLiteral("and no temporary file in the destination folder"));
    }

    void animatedLoopContracts() {
        // A loop control is only real if the format's own loop field carries
        // the chosen count, not only GIF. Each animated format is exported
        // with the three contract states: forever (0), a fixed count, and once
        // (-1). Containers are parsed directly, independent of the exporter.
        requireTools();
        struct Case { int requested; const char* name; };
        const Case cases[] = {{0, "forever"}, {3, "three"}, {-1, "once"}};
        for (const Case& c : cases) {
            const QString tag = QString::fromLatin1(c.name);
            {
                const QString dir = freshDir(QStringLiteral("acceptance_loop_gif_") + tag);
                const QString out = dir + QStringLiteral("/anim.gif");
                const ctrl::ExportTarget target = syntheticTarget(
                    QStringLiteral("acceptance.loop.gif"), QStringLiteral("GIF loop"),
                    QStringLiteral("gif"), QStringLiteral("gif"), QStringLiteral("pal8"),
                    ctrl::Capability::Choice);
                const ExportResult r = runExport(
                    target, out, ctrl::FrameSelection::fromCount(kFrames), kGifFps, false,
                    QString(), c.requested);
                check(r.status == ExportStatus::Ok,
                      QStringLiteral("GIF loop=%1 exports (%2; %3)")
                          .arg(c.requested).arg(r.error.message, r.error.detail));
                if (r.status != ExportStatus::Ok) continue;
                QFile file(out);
                check(file.open(QIODevice::ReadOnly),
                      QStringLiteral("GIF loop=%1 is readable").arg(c.requested));
                const int got = gifLoopCount(file.readAll());
                const int want = c.requested < 0 ? -1 : c.requested;
                check(got == want,
                      QStringLiteral("GIF loop=%1 writes NETSCAPE count %2 (got %3)")
                          .arg(c.requested).arg(want).arg(got));
            }
            {
                const QString dir = freshDir(QStringLiteral("acceptance_loop_apng_") + tag);
                const QString out = dir + QStringLiteral("/anim.apng");
                const ctrl::ExportTarget target = syntheticTarget(
                    QStringLiteral("acceptance.loop.apng"), QStringLiteral("APNG loop"),
                    QStringLiteral("apng"), QStringLiteral("apng"), QStringLiteral("rgba"),
                    ctrl::Capability::Choice);
                const ExportResult r = runExport(
                    target, out, ctrl::FrameSelection::fromCount(kFrames), kFps, true,
                    QString(), c.requested);
                check(r.status == ExportStatus::Ok,
                      QStringLiteral("APNG loop=%1 exports (%2; %3)")
                          .arg(c.requested).arg(r.error.message, r.error.detail));
                if (r.status != ExportStatus::Ok) continue;
                QFile file(out);
                check(file.open(QIODevice::ReadOnly),
                      QStringLiteral("APNG loop=%1 is readable").arg(c.requested));
                const QByteArray bytes = file.readAll();
                int actl = 0;
                check(pngChunk(bytes, QByteArrayLiteral("acTL"), &actl) && actl + 8 <= bytes.size(),
                      QStringLiteral("APNG loop=%1 has acTL").arg(c.requested));
                if (actl > 0 && actl + 8 <= bytes.size()) {
                    check(readBe32(bytes, actl) == quint32(kFrames),
                          QStringLiteral("APNG loop=%1 num_frames=%2 (got %3)")
                              .arg(c.requested).arg(kFrames).arg(readBe32(bytes, actl)));
                    const int want = c.requested <= 0 ? (c.requested == 0 ? 0 : 1) : c.requested;
                    const quint32 got = readBe32(bytes, actl + 4);
                    check(got == quint32(want),
                          QStringLiteral("APNG loop=%1 num_plays=%2 (got %3)")
                              .arg(c.requested).arg(want).arg(got));
                }
                const int actlPos = pngChunkPos(bytes, QByteArrayLiteral("acTL"));
                const int idatPos = pngChunkPos(bytes, QByteArrayLiteral("IDAT"));
                check(actlPos >= 0 && idatPos >= 0 && actlPos < idatPos,
                      QStringLiteral("APNG loop=%1 acTL precedes IDAT (%2 < %3)")
                          .arg(c.requested).arg(actlPos).arg(idatPos));
            }
            {
                const QString dir = freshDir(QStringLiteral("acceptance_loop_webp_") + tag);
                const QString out = dir + QStringLiteral("/anim.webp");
                const ctrl::ExportTarget target =
                    targetById(QStringLiteral("generic.animation"));
                const ExportResult r = runExport(
                    target, out, ctrl::FrameSelection::fromCount(kFrames), kFps, true,
                    QString(), c.requested);
                check(r.status == ExportStatus::Ok,
                      QStringLiteral("WebP loop=%1 exports (%2; %3)")
                          .arg(c.requested).arg(r.error.message, r.error.detail));
                if (r.status != ExportStatus::Ok) continue;
                QFile file(out);
                check(file.open(QIODevice::ReadOnly),
                      QStringLiteral("WebP loop=%1 is readable").arg(c.requested));
                const WebpFacts w = readWebp(file.readAll());
                const int want = c.requested == 0 ? 0 : (c.requested < 0 ? 1 : c.requested);
                check(w.valid && w.animated && w.frames == kFrames,
                      QStringLiteral("WebP loop=%1 has %2 animated frames (got %3)")
                          .arg(c.requested).arg(kFrames).arg(w.frames));
                check(w.loop == want,
                      QStringLiteral("WebP loop=%1 ANIM loop=%2 (got %3)")
                          .arg(c.requested).arg(want).arg(w.loop));
            }
        }
    }
};

QTEST_GUILESS_MAIN(TestExportAcceptance)
#include "export_acceptance.moc"
