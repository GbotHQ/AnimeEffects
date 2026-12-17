// The video encoder's ADVANCED controls, verified against the FILE it writes:
// harness: Catch2 v3 (QCoreApplication; no window: ffprobe + decoded luma are the oracle).
// profile/level reach the bitstream, a colour space/range changes both the tags
// and the converted pixels, a keyframe interval changes the GOP, and a two-pass
// encode really writes and reads statistics.
//
// This is a real-encode gate, not an option-dictionary check: every assertion
// comes from ffprobe or from the decoded Y plane. Headless; needs ffmpeg/ffprobe
// on PATH, like the other media gates.

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QImage>
#include <QProcess>
#include <QTemporaryDir>
#include <QTextStream>

#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

#include "ctrl/export/EncoderOptions.h"
#include "media/VideoEncoder.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/log.h>
}

namespace {

std::string aeCheckMessage(const QString& aText) { return aText.toStdString(); }


QString ffprobe(const QString& aPath, const QStringList& aArgs) {
    QProcess p;
    p.start(QStringLiteral("ffprobe"), aArgs + QStringList{aPath});
    if (!p.waitForFinished(60000)) return QString();
    return QString::fromUtf8(p.readAllStandardOutput()).trimmed();
}

QHash<QString, QString> streamFields(const QString& aPath, const QString& aEntries) {
    QHash<QString, QString> out;
    const QString text = ffprobe(aPath, {QStringLiteral("-v"), QStringLiteral("error"),
                                         QStringLiteral("-select_streams"), QStringLiteral("v"),
                                         QStringLiteral("-show_entries"),
                                         QStringLiteral("stream=") + aEntries,
                                         QStringLiteral("-of"),
                                         QStringLiteral("default=noprint_wrappers=1")});
    for (const QString& line : text.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        const int eq = line.indexOf(QLatin1Char('='));
        if (eq > 0) out.insert(line.left(eq).trimmed(), line.mid(eq + 1).trimmed());
    }
    return out;
}

int countKeyFrames(const QString& aPath) {
    const QString text = ffprobe(aPath, {QStringLiteral("-v"), QStringLiteral("error"),
                                         QStringLiteral("-select_streams"), QStringLiteral("v"),
                                         QStringLiteral("-show_entries"),
                                         QStringLiteral("frame=key_frame"),
                                         QStringLiteral("-of"), QStringLiteral("csv=p=0")});
    int count = 0;
    for (const QString& line : text.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        // The first row can carry side data as extra CSV fields ("1,...").
        if (line.trimmed().section(QLatin1Char(','), 0, 0) == QLatin1String("1")) ++count;
    }
    return count;
}

// The first frame's luma plane, decoded back to 8-bit gray. swscale writes a
// limited-range YUV frame unless told otherwise, so this is the pixel-level
// witness that the range control reached the CONVERSION, not only the tag.
QByteArray firstLuma(const QString& aPath, int aW, int aH) {
    QProcess p;
    p.start(QStringLiteral("ffmpeg"),
            {QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-i"), aPath,
             QStringLiteral("-frames:v"), QStringLiteral("1"), QStringLiteral("-f"),
             // The Y plane RAW: decoding to gray would run the decoder's own
             // matrix/range conversion, which is exactly the thing under test.
             QStringLiteral("rawvideo"), QStringLiteral("-pix_fmt"),
             QStringLiteral("yuv420p"), QStringLiteral("-")});
    if (!p.waitForFinished(60000)) return QByteArray();
    const QByteArray out = p.readAllStandardOutput();
    if (out.size() < aW * aH) return QByteArray();
    return out.left(aW * aH);
}

// A deterministic per-frame noise image: high entropy that a CRF encode cannot
// compress away, which is what makes a bitrate ceiling measurable.
QImage noiseFrame(int aW, int aH, int aFrame) {
    QImage image(aW, aH, QImage::Format_RGBA8888);
    quint32 state = 0x9e3779b9u ^ (quint32(aFrame) * 0x85ebca6bu);
    for (int y = 0; y < aH; ++y) {
        uchar* line = image.scanLine(y);
        for (int x = 0; x < aW; ++x) {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            line[x * 4 + 0] = uchar(state & 0xff);
            line[x * 4 + 1] = uchar((state >> 8) & 0xff);
            line[x * 4 + 2] = uchar((state >> 16) & 0xff);
            line[x * 4 + 3] = 255;
        }
    }
    return image;
}

QImage solid(int aW, int aH, const QColor& aColour) {
    QImage image(aW, aH, QImage::Format_RGBA8888);
    image.fill(aColour);
    return image;
}

bool encodeFrames(media::VideoEncoder& aEncoder, const media::VideoEncoder::Config& aConfig,
                  int aCount, const QImage& aFrame) {
    if (!aEncoder.open(aConfig)) return false;
    for (int i = 0; i < aCount; ++i) {
        if (!aEncoder.write(aFrame)) return false;
    }
    return aEncoder.close();
}

QString statsPathFor(const QString& aOutput) {
    return QFileInfo(aOutput).absoluteFilePath() + QStringLiteral(".stats");
}

bool twoPassFile(const QString& aOutput, const QString& aCodec, int aBitrate,
                 const QImage& aFrame, int aFrames, QString* aStatsSize, QString* aError) {
    QFile::remove(aOutput);
    const QString stats = statsPathFor(aOutput);
    QFile::remove(stats);

    // Pass 1.
    {
        media::VideoEncoder encoder;
        media::VideoEncoder::Config cfg;
        cfg.outputPath = aOutput;
        cfg.container = QStringLiteral("matroska");
        cfg.codec = aCodec;
        cfg.width = aFrame.width();
        cfg.height = aFrame.height();
        cfg.fps = 24;
        cfg.pixFmt = QStringLiteral("yuv420p");
        cfg.bitrate = aBitrate;
        cfg.pass = 1;
        cfg.statsPath = stats;
        ctrl::exporting::applyTwoPassStats(aCodec, stats, cfg.pass, cfg.encOptions, nullptr);
        if (!encodeFrames(encoder, cfg, aFrames, aFrame)) {
            if (aError) *aError = QStringLiteral("pass 1: ") + encoder.error();
            return false;
        }
    }
    const QFileInfo statsInfo(stats);
    if (aStatsSize) *aStatsSize = QString::number(statsInfo.size());
    if (!statsInfo.isFile() || statsInfo.size() <= 0) {
        if (aError) *aError = QStringLiteral("pass 1 wrote no statistics");
        return false;
    }

    // Pass 2.
    {
        media::VideoEncoder encoder;
        media::VideoEncoder::Config cfg;
        cfg.outputPath = aOutput;
        cfg.container = QStringLiteral("matroska");
        cfg.codec = aCodec;
        cfg.width = aFrame.width();
        cfg.height = aFrame.height();
        cfg.fps = 24;
        cfg.pixFmt = QStringLiteral("yuv420p");
        cfg.bitrate = aBitrate;
        cfg.pass = 2;
        cfg.statsPath = stats;
        ctrl::exporting::applyTwoPassStats(aCodec, stats, cfg.pass, cfg.encOptions, nullptr);
        const bool ok = encodeFrames(encoder, cfg, aFrames, aFrame);
        QFile::remove(stats);
        if (!ok) {
            if (aError) *aError = QStringLiteral("pass 2: ") + encoder.error();
            return false;
        }
    }
    return true;
}

} // namespace

// Each encoding scenario is its own case (profile/level, colour, GOP, two-pass,
// max bitrate): the four small encodes share nothing, so a per-case directory is
// cheaper than the bookkeeping of one shared sequence, and a failure names the
// scenario. Catch2 runs every case in this one process: the binary start is
// 20-30 ms against a 2 s case, so one ctest entry per binary is enough.
struct VideoEncoderFixture {
    QTemporaryDir dir;
    const QImage white = solid(64, 64, QColor(255, 255, 255));
    const QImage red = solid(64, 64, QColor(255, 0, 0));
};

#define check(ok, what)               \
    do {                              \
        INFO(aeCheckMessage(what));    \
        CHECK(static_cast<bool>(ok));  \
    } while (false)

TEST_CASE_METHOD(VideoEncoderFixture, "profile and level reach the bitstream",
                 "[video_encoder_controls]") {
    REQUIRE(dir.isValid());
        const QString out = dir.filePath(QStringLiteral("profile.mp4"));
        media::VideoEncoder::Config cfg;
        cfg.outputPath = out;
        cfg.container = QStringLiteral("mp4");
        cfg.codec = QStringLiteral("libx264");
        cfg.width = 64;
        cfg.height = 64;
        cfg.fps = 24;
        cfg.pixFmt = QStringLiteral("yuv420p");
        cfg.gopSize = 10;
        QString error;
        check(ctrl::exporting::applyProfile(QStringLiteral("libx264"), AV_PROFILE_H264_HIGH,
                                            cfg.encOptions, &error),
              QStringLiteral("the High profile maps to x264's own option (%1)").arg(error));
        check(ctrl::exporting::applyLevel(QStringLiteral("libx264"), 41, cfg.encOptions, &error),
              QStringLiteral("level 4.1 maps to x264's level string (%1)").arg(error));
        cfg.profile = AV_PROFILE_H264_HIGH;
        cfg.level = 41;
        media::VideoEncoder encoder;
        check(encodeFrames(encoder, cfg, 30, white),
              QStringLiteral("the profile encode succeeds (%1)").arg(encoder.error()));
        const auto fields = streamFields(out, QStringLiteral("profile,level"));
        check(fields.value(QStringLiteral("profile")) == QLatin1String("High"),
              QStringLiteral("the file's profile is High (%1)")
                  .arg(fields.value(QStringLiteral("profile"))));
        check(fields.value(QStringLiteral("level")).toInt() == 41,
              QStringLiteral("the file's level is 4.1 / idc 41 (%1)")
                  .arg(fields.value(QStringLiteral("level"))));
        // Auto must NOT claim a profile: with no explicit one, x264 picks High
        // for 4:2:0 8-bit, so the control is only meaningful because the file
        // says the same thing the UI says.
        const int keys = countKeyFrames(out);
        check(keys == 3,
              QStringLiteral("a 30-frame file at a 10-frame interval has 3 keyframes (%1)")
                  .arg(keys));

        // An unsupported value for this family is refused by name, not silently
        // written as something else.
        QString badError;
        check(!ctrl::exporting::applyProfile(QStringLiteral("libx265"), AV_PROFILE_H264_HIGH,
                                             cfg.encOptions, &badError)
                  && !badError.isEmpty(),
              QStringLiteral("a profile the encoder does not offer is refused (%1)").arg(badError));
        QString badLevel;
        check(!ctrl::exporting::applyLevel(QStringLiteral("libx264"), 123, cfg.encOptions,
                                           &badLevel)
                  && !badLevel.isEmpty(),
              QStringLiteral("a level outside H.264's table is refused (%1)").arg(badLevel));
    }

TEST_CASE_METHOD(VideoEncoderFixture, "colour space and range change the tags and the pixels",
                 "[video_encoder_controls]") {
    REQUIRE(dir.isValid());
        const auto encodeColour = [&](const QString& aName, const QImage& aFrame, int aSpace,
                                      int aRange) {
            const QString out = dir.filePath(aName);
            media::VideoEncoder::Config cfg;
            cfg.outputPath = out;
            cfg.container = QStringLiteral("mp4");
            cfg.codec = QStringLiteral("libx264");
            cfg.width = 64;
            cfg.height = 64;
            cfg.fps = 24;
            cfg.pixFmt = QStringLiteral("yuv420p");
            cfg.colorSpace = aSpace;
            cfg.colorRange = aRange;
            media::VideoEncoder encoder;
            if (!encodeFrames(encoder, cfg, 3, aFrame)) return QString();
            return out;
        };

        const QString full = encodeColour(QStringLiteral("full709.mp4"), white, 1, 2);
        check(!full.isEmpty(), QStringLiteral("the full-range BT.709 encode succeeds"));
        auto fields = streamFields(full, QStringLiteral("color_range,color_space,"
                                                        "color_primaries,color_transfer"));
        check(fields.value(QStringLiteral("color_range")) == QLatin1String("pc"),
              QStringLiteral("the stream is tagged full range (%1)")
                  .arg(fields.value(QStringLiteral("color_range"))));
        check(fields.value(QStringLiteral("color_space")) == QLatin1String("bt709")
                  && fields.value(QStringLiteral("color_primaries")) == QLatin1String("bt709")
                  && fields.value(QStringLiteral("color_transfer")) == QLatin1String("bt709"),
              QStringLiteral("and tagged BT.709 (%1/%2/%3)")
                  .arg(fields.value(QStringLiteral("color_space")),
                       fields.value(QStringLiteral("color_primaries")),
                       fields.value(QStringLiteral("color_transfer"))));
        const QByteArray fullLuma = firstLuma(full, 64, 64);
        const int fullWhite = fullLuma.isEmpty() ? -1 : int(uchar(fullLuma.at(32 * 64 + 32)));
        check(fullWhite >= 250,
              QStringLiteral("a white frame converts to full-range luma (%1)").arg(fullWhite));

        const QString limited = encodeColour(QStringLiteral("limited709.mp4"), white, 1, 1);
        const QByteArray limLuma = firstLuma(limited, 64, 64);
        const int limWhite = limLuma.isEmpty() ? -1 : int(uchar(limLuma.at(32 * 64 + 32)));
        check(limWhite >= 232 && limWhite <= 238,
              QStringLiteral("and to limited-range luma 235 when told to (%1)").arg(limWhite));
        const auto limFields = streamFields(limited, QStringLiteral("color_range"));
        check(limFields.value(QStringLiteral("color_range")) == QLatin1String("tv"),
              QStringLiteral("the stream is TAGGED limited when chosen explicitly (%1)")
                  .arg(limFields.value(QStringLiteral("color_range"))));

        // BT.601 vs BT.709 differ in the RGB->YUV matrix, so a red frame's luma
        // is the direct witness that the CONVERSION changed with the tag.
        const QString red709 = encodeColour(QStringLiteral("red709.mp4"), red, 1, 1);
        const QByteArray r709 = firstLuma(red709, 64, 64);
        const int y709 = r709.isEmpty() ? -1 : int(uchar(r709.at(32 * 64 + 32)));
        const QString red601 = encodeColour(QStringLiteral("red601.mp4"), red, 2, 1);
        const QByteArray r601 = firstLuma(red601, 64, 64);
        const int y601 = r601.isEmpty() ? -1 : int(uchar(r601.at(32 * 64 + 32)));
        QTextStream(stdout) << "    red luma: BT.709 " << y709 << ", BT.601 " << y601 << '\n';
        check(y709 >= 58 && y709 <= 68,
              QStringLiteral("BT.709 red converts with its own coefficients (%1)").arg(y709));
        check(y601 >= 76 && y601 <= 86,
              QStringLiteral("BT.601 red converts with its own coefficients (%1)").arg(y601));
        auto sf = streamFields(red601, QStringLiteral("color_space,color_primaries,color_transfer"));
        check(sf.value(QStringLiteral("color_space")) == QLatin1String("smpte170m"),
              QStringLiteral("and the BT.601 file is tagged smpte170m (%1)")
                  .arg(sf.value(QStringLiteral("color_space"))));
    }

TEST_CASE_METHOD(VideoEncoderFixture, "a keyframe interval changes the GOP",
                 "[video_encoder_controls]") {
    REQUIRE(dir.isValid());
        const QString out = dir.filePath(QStringLiteral("gop.mp4"));
        media::VideoEncoder::Config cfg;
        cfg.outputPath = out;
        cfg.container = QStringLiteral("mp4");
        cfg.codec = QStringLiteral("libx264");
        cfg.width = 64;
        cfg.height = 64;
        cfg.fps = 24;
        cfg.pixFmt = QStringLiteral("yuv420p");
        cfg.gopSize = 25;
        media::VideoEncoder encoder;
        check(encodeFrames(encoder, cfg, 50, white), QStringLiteral("the keyframe-interval encode succeeds"));
        const int keys = countKeyFrames(out);
        check(keys == 2,
              QStringLiteral("50 frames at a 25-frame interval has 2 keyframes (%1)").arg(keys));
    }

TEST_CASE("x265 statistics path escapes the parameter separator",
          "[video_encoder_controls]") {
    QMap<QString, QString> options;
    QString error;
    REQUIRE(ctrl::exporting::applyTwoPassStats(
        QStringLiteral("libx265"), QStringLiteral("C:/Users/test/two-pass.stats"), 1, options, &error));
    CHECK(options.value(QStringLiteral("x265-params"))
          == QStringLiteral("pass=1:stats=C\\:/Users/test/two-pass.stats"));
}

TEST_CASE_METHOD(VideoEncoderFixture, "two-pass writes and reads statistics",
                 "[video_encoder_controls]") {
    REQUIRE(dir.isValid());
    for (const char* codec : {"libx264", "libx265", "libvpx-vp9"}) {
        INFO(codec);
        const QString name = QString::fromLatin1(codec);
        const QString out = dir.filePath(QStringLiteral("twopass_%1.mkv").arg(name));
        QString statsSize;
        QString error;
        const QImage frame = name == QLatin1String("libx265") ? solid(64, 64, QColor(40, 160, 90))
                                                             : red;
        const bool ok = twoPassFile(out, name, 400000, frame, 24, &statsSize, &error);
        check(ok, QStringLiteral("%1: the two-pass encode succeeds (%2)").arg(name, error));
        if (!ok) continue;
        QTextStream(stdout) << "    " << name << " statistics: " << statsSize << " bytes\n";
        const auto fields = streamFields(out, QStringLiteral("codec_name,nb_frames"));
        check(fields.value(QStringLiteral("codec_name")).size() > 0,
              QStringLiteral("%1: the pass-2 file has a video stream (%2)")
                  .arg(name, fields.value(QStringLiteral("codec_name"))));
        const QByteArray luma = firstLuma(out, 64, 64);
        check(!luma.isEmpty(), QStringLiteral("%1: and decodes a frame").arg(name));

        // A 1-pass file at the same rate must NOT be byte-identical: identical
        // bytes would mean the stats pass was ignored.
        const QString single = dir.filePath(QStringLiteral("onepass_%1.mkv").arg(name));
        QFile::remove(single);
        media::VideoEncoder encoder;
        media::VideoEncoder::Config cfg;
        cfg.outputPath = single;
        cfg.container = QStringLiteral("matroska");
        cfg.codec = name;
        cfg.width = 64;
        cfg.height = 64;
        cfg.fps = 24;
        cfg.pixFmt = QStringLiteral("yuv420p");
        cfg.bitrate = 400000;
        check(encodeFrames(encoder, cfg, 24, frame),
              QStringLiteral("%1: the one-pass control encodes (%2)").arg(name, encoder.error()));
        QFile a(out), b(single);
        const bool readA = a.open(QIODevice::ReadOnly);
        const bool readB = b.open(QIODevice::ReadOnly);
        const bool differ = readA && readB && a.readAll() != b.readAll();
        check(differ, QStringLiteral("%1: two-pass output differs from one-pass").arg(name));
    }
}

TEST_CASE_METHOD(VideoEncoderFixture, "a maximum bitrate caps a CRF encode",
                 "[video_encoder_controls]") {
    REQUIRE(dir.isValid());
        const int w = 128, h = 128, frames = 48, fps = 24;
        const QImage frame = noiseFrame(w, h, 0); // size only; the loop varies it

        const auto encodeNoise = [&](const QString& aName, int aMaxBitrate) {
            const QString out = dir.filePath(aName);
            media::VideoEncoder::Config cfg;
            cfg.outputPath = out;
            cfg.container = QStringLiteral("mkv");
            cfg.codec = QStringLiteral("libx264");
            cfg.width = w;
            cfg.height = h;
            cfg.fps = fps;
            cfg.pixFmt = QStringLiteral("yuv420p");
            cfg.encOptions.insert(QStringLiteral("crf"), QStringLiteral("18"));
            cfg.gopSize = 12;
            cfg.maxBitrate = aMaxBitrate;
            media::VideoEncoder encoder;
            if (!encoder.open(cfg)) return QString();
            for (int i = 0; i < frames; ++i) {
                if (!encoder.write(noiseFrame(w, h, i))) return QString();
            }
            if (!encoder.close()) return QString();
            return out;
        };

        const QString capped = encodeNoise(QStringLiteral("maxrate_capped.mkv"), 300000);
        const QString open = encodeNoise(QStringLiteral("maxrate_open.mkv"), 0);
        check(!capped.isEmpty() && !open.isEmpty(), QStringLiteral("both ceiling encodes succeed"));
        const auto averageKbps = [&](const QString& aPath) {
            const QFileInfo info(aPath);
            const double seconds = double(frames) / double(fps);
            return info.size() * 8.0 / seconds / 1000.0;
        };
        const double cappedKbps = averageKbps(capped);
        const double openKbps = averageKbps(open);
        QTextStream(stdout) << "    average kbps: capped " << cappedKbps << ", uncapped "
                            << openKbps << '\n';
        check(cappedKbps <= 300.0 * 1.35,
              QStringLiteral("a 300 kbps ceiling holds on high-entropy frames (%1 kbps)")
                  .arg(cappedKbps));
        check(openKbps > cappedKbps * 1.5,
              QStringLiteral("and the same CRF encode without it is far larger (%1 vs %2 kbps)")
                  .arg(openKbps)
                  .arg(cappedKbps));
    }

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    av_log_set_level(AV_LOG_ERROR);
    return Catch::Session().run(argc, argv);
}
