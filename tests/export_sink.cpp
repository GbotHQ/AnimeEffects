// The four artifact writers, each on its own.
//
// What this pins: a sink writes only to the temporary path it is given; a
// failed image save is a failure (not "the directory exists"); a sequence's
// names come from one policy; the GIF's palette size reaches the encoder; and
// a video's audio mismatch is reported rather than silently dropped.
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QTest>
#include <QImage>
#include <QMovie>
#include <QPainter>
#include <QSet>
#include <QTextStream>

#include "ctrl/export/EncoderSink.h"
#include "ctrl/export/GifSink.h"
#include "ctrl/export/SequenceSink.h"
#include "ctrl/export/StillSink.h"
#include "ctrl/export/VideoSink.h"
#include "media/FFmpegHelpers.h"
#include "media/FileVerifier.h"
#include "temp_util.h"

// The core library references two globals the application's main() provides and
// one GUI-side audio-loader stub (core/Project.cpp's .aemus sidecar path). These
// gates never render a project, but the linker needs the symbols.
#include "XCAssert.h"
#include "gui/AudioPlaybackWidget.h"

XCAssertHandler* gXCAssertHandler = nullptr;
XCErrorHandler* gXCErrorHandler = nullptr;

// harness: Qt Test (QGuiApplication: the sinks write real PNG/GIF/MP4 files), one
// slot per independent writer contract; each slot gets its own temporary dir.

using namespace ctrl::exporting;

static QByteArray aeCheckMessage(const char* aText) { return QByteArray(aText); }

#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckMessage(what).constData(), __FILE__, __LINE__)

static QString freshDir(const QString& aName) {
    const QString path = aeTestTempPath(aName);
    QDir(path).removeRecursively();
    QDir().mkpath(path);
    return path;
}

static QImage frame(const QSize& aSize, const QColor& aColor) {
    QImage image(aSize, QImage::Format_ARGB32);
    image.fill(aColor);
    return image;
}

static SinkConfig stillConfig(const QString& aPath) {
    SinkConfig sc;
    sc.plan.artifact = ctrl::ArtifactKind::Still;
    sc.plan.size = QSize(16, 12);
    sc.plan.imageSuffix = QStringLiteral("png");
    sc.plan.selection = ctrl::FrameSelection::fromCount(1);
    sc.plan.fps = 24;
    sc.tempPath = aPath;
    return sc;
}

class TestExportSink : public QObject {
    Q_OBJECT

private slots:
    void stillWritesAndFits() {
        const QString dir = freshDir(QStringLiteral("sink"));

        // ---- StillSink ---------------------------------------------------------
        {
            const QString path = dir + QStringLiteral("/still.png");
            StillSink sink;
            ExportError error;
            SinkConfig sc = stillConfig(path);
            check(sink.open(sc, &error), "still sink opens");
            check(sink.write(frame(QSize(32, 24), Qt::red), &error),
                  "still writes one fitted image");
            ExportResult result;
            check(sink.finish(result, &error), "still finishes");
            check(QFileInfo::exists(path) && QFileInfo(path).size() > 0,
                  "the still file exists and is not empty");
            check(result.files.size() == 1 && result.files.first().frames == 1,
                  "the result is one file, one frame");
            const QImage loaded(path);
            check(loaded.size() == QSize(16, 12),
                  "the still was fitted to the plan's output size");
        }
    }

    void stillWriteFailureIsReported() {
        const QString dir = freshDir(QStringLiteral("sink"));

        // A save that cannot happen is a failure, not a silent success.
        {
            StillSink sink;
            ExportError error;
            SinkConfig sc = stillConfig(dir + QStringLiteral("/missing/sub/still.png"));
            check(sink.open(sc, &error), "still sink accepts the temporary name");
            check(!sink.write(frame(QSize(16, 12), Qt::red), &error),
                  "a still that cannot be written fails");
            check(error.code == ExportError::WriteFailed,
                  "and the failure is a write error");
        }
    }

    void sequenceNamesAndAbort() {
        // ---- SequenceSink ------------------------------------------------------
        {
            const QString seqDir = freshDir(QStringLiteral("sink_seq"));
            SinkConfig sc = stillConfig(seqDir);
            sc.plan.artifact = ctrl::ArtifactKind::Sequence;
            sc.plan.selection = ctrl::FrameSelection::fromCount(2);
            sc.spec.output.startNumber = 3;
            sc.spec.output.digits = 4;
            sc.imageStem = QStringLiteral("frame");
            SequenceSink sink;
            ExportError error;
            check(sink.open(sc, &error), "sequence sink opens");
            check(sink.write(frame(QSize(16, 12), Qt::red), &error)
                      && sink.write(frame(QSize(16, 12), Qt::blue), &error),
                  "sequence writes two frames");
            ExportResult result;
            check(sink.finish(result, &error), "sequence finishes");
            check(QFileInfo::exists(seqDir + QStringLiteral("/frame0003.png"))
                      && QFileInfo::exists(seqDir + QStringLiteral("/frame0004.png")),
                  "the sequence numbers from the spec's start number, at its digit count");
            check(result.files.size() == 2, "the result has one file per frame");

            SequenceSink aborted;
            SinkConfig other = sc;
            other.spec.output.startNumber = 10;
            check(aborted.open(other, &error), "a second sequence sink opens");
            check(aborted.write(frame(QSize(16, 12), Qt::green), &error), "and writes");
            aborted.abort();
            check(QFileInfo::exists(seqDir + QStringLiteral("/frame0003.png"))
                      && QFileInfo::exists(seqDir + QStringLiteral("/frame0004.png")),
                  "abort leaves the already-finished set alone");
            check(!QFileInfo::exists(seqDir + QStringLiteral("/frame0010.png")),
                  "abort removes the frame it did write");
        }
    }

    void gifEncodesEveryFrame() {
        const QString dir = freshDir(QStringLiteral("sink"));

        // ---- GifSink -----------------------------------------------------------
        {
            const QString path = dir + QStringLiteral("/anim.gif");
            SinkConfig sc = stillConfig(path);
            sc.plan.artifact = ctrl::ArtifactKind::Video;
            sc.plan.gifPath = true;
            sc.plan.size = QSize(32, 24);
            sc.plan.fps = 10;
            sc.spec.request.loopCount = 0;
            sc.gifMaxColours = 16;
            GifSink sink;
            ExportError error;
            check(sink.open(sc, &error), "gif sink opens");
            check(sink.write(frame(QSize(32, 24), Qt::red), &error)
                      && sink.write(frame(QSize(32, 24), Qt::blue), &error),
                  "gif sink accumulates frames");
            ExportResult result;
            check(sink.finish(result, &error), "gif sink encodes");
            check(QFileInfo::exists(path) && QFileInfo(path).size() > 0,
                  "the gif exists and is not empty");
            const media::VideoProbe probe = media::probeVideo(path);
            check(probe.ok && probe.width == 32 && probe.height == 24,
                  "the gif reopens at the planned size");
            check(result.files.size() == 1 && result.files.first().frames == 2,
                  "the result says two frames");

            // THE PALETTE IS BUILT FROM ALL FRAMES, NOT THE FIRST. The old exporter
            // palettised once; a red-first animation then mapped its blue frames to
            // red. The adaptive palette here sees both frames, so the second decoded
            // frame must still be blue (allowing for GIF quantisation).
            QMovie movie(path);
            movie.start();
            const bool jumped = movie.jumpToFrame(1);
            const QImage second = jumped ? movie.currentImage() : QImage();
            check(jumped && !second.isNull(), "the gif's second frame decodes");
            if (!second.isNull()) {
                const QColor color = second.pixelColor(second.width() / 2, second.height() / 2);
                const QByteArray what =
                    QStringLiteral("the second frame keeps its blue (r=%1 g=%2 b=%3), so the "
                                   "palette covers every frame")
                        .arg(color.red()).arg(color.green()).arg(color.blue()).toUtf8();
                check(color.blue() > 128 && color.red() < 96, what.constData());
            }
        }
    }

    void gifPaletteSizeReachesEncoder() {
        const QString dir = freshDir(QStringLiteral("sink"));

        {
            // THE PLAN'S PALETTE SIZE REACHES THE ENCODER. The form writes the GIF's
            // Advanced "Colours" number into the plan's `palette` option; this is the
            // seam that must READ it (the fit loop's own override is a different
            // field, gifMaxColours, covered above). Twelve distinct stripes mapped
            // through a 4-colour table can decode to at most four colours, where the
            // default 256-entry table would keep all twelve.
            const QString path = dir + QStringLiteral("/four-colours.gif");
            SinkConfig sc = stillConfig(path);
            sc.plan.artifact = ctrl::ArtifactKind::Video;
            sc.plan.gifPath = true;
            sc.plan.size = QSize(24, 12);
            sc.plan.fps = 10;
            sc.plan.config.encOptions.insert(QStringLiteral("palette"), QStringLiteral("4"));
            GifSink sink;
            ExportError error;
            check(sink.open(sc, &error), "gif sink opens with a named palette size");
            QImage stripes(24, 12, QImage::Format_ARGB32);
            stripes.fill(Qt::black);
            {
                QPainter painter(&stripes);
                for (int i = 0; i < 12; ++i) {
                    // Twelve well-separated hues, two pixels each.
                    painter.fillRect(QRect(i * 2, 0, 2, 12),
                                     QColor::fromHsv((i * 30) % 360, 255, 255));
                }
            }
            check(sink.write(stripes, &error), "gif sink writes the striped frame");
            ExportResult result;
            check(sink.finish(result, &error), "gif sink encodes with the named palette");
            QMovie movie(path);
            movie.start();
            const QImage decoded = movie.jumpToFrame(0) ? movie.currentImage() : QImage();
            check(!decoded.isNull(), "the named-palette gif decodes");
            if (!decoded.isNull()) {
                QSet<QRgb> colours;
                for (int y = 0; y < decoded.height(); ++y) {
                    for (int x = 0; x < decoded.width(); ++x) {
                        colours.insert(decoded.pixel(x, y) & 0x00ffffff);
                    }
                }
                check(colours.size() >= 2 && colours.size() <= 4,
                      QStringLiteral("the plan's palette=4 reaches the encoder (%1 colours, "
                                     "the default table would keep 12)")
                          .arg(colours.size())
                          .toUtf8()
                          .constData());
            }
        }
    }

    void videoWritesAndReopens() {
        const QString dir = freshDir(QStringLiteral("sink"));

        // ---- VideoSink ---------------------------------------------------------
        if (!media::ffmpeg::encoderAvailable("libx264")) {
            check(false, "precondition: libx264 is available in this build");
        } else {
            const QString path = dir + QStringLiteral("/clip.mp4");
            SinkConfig sc = stillConfig(path);
            sc.plan.artifact = ctrl::ArtifactKind::Video;
            sc.plan.size = QSize(32, 32);
            sc.plan.fps = 10;
            sc.plan.config = media::VideoEncoder::makeConfig(
                QStringLiteral("mp4"), QStringLiteral("libx264"), QStringLiteral("yuv420p"), false, 32, 32, 10, 0, nullptr);
            check(!sc.plan.config.codec.isEmpty(), "video config builds");

            {
                VideoSink sink;
                ExportError error;
                check(sink.open(sc, &error), "video sink opens");
                check(sink.write(frame(QSize(32, 32), Qt::red), &error)
                          && sink.write(frame(QSize(32, 32), Qt::blue), &error),
                      "video sink writes two frames");
                ExportResult result;
                check(sink.finish(result, &error), "video sink closes the file");
                check(QFileInfo::exists(path) && QFileInfo(path).size() > 0,
                      "the video file exists and is not empty");
                check(result.files.size() == 1 && result.files.first().frames == 2,
                      "the result says two frames");
                const media::VideoProbe probe = media::probeVideo(path);
                check(probe.ok && probe.videoStreams == 1 && probe.width == 32,
                      "the video reopens with one video stream at the expected size");
            }

            // A write after the sink was aborted is an error, not the end of the
            // stream. This is the D2 shape: "no more frames" and "the encoder
            // refused this frame" must not be the same answer. Aborting an
            // in-progress file must also close the output handle and remove the
            // temporary file while the sink object is still alive (Windows).
            {
                const QString abortedPath = dir + QStringLiteral("/aborted.mp4");
                SinkConfig aborted = sc;
                aborted.tempPath = abortedPath;
                VideoSink sink;
                ExportError error;
                check(sink.open(aborted, &error), "a second video sink opens");
                check(sink.write(frame(QSize(32, 32), Qt::red), &error),
                      "and writes a partial frame");
                sink.abort();
                check(!QFileInfo::exists(abortedPath),
                      "abort removes the temporary file while its sink is alive");
                QFile reuse(abortedPath);
                check(reuse.open(QIODevice::WriteOnly),
                      "and releases the output handle so the path can be reused");
                reuse.close();
                QFile::remove(abortedPath);
                check(!sink.write(frame(QSize(32, 32), Qt::red), &error),
                      "writing after abort fails");
                check(error.code == ExportError::Internal, "and is reported as a writer error");
            }

            // A rate/channel mismatch is a failure (D11), not a dropped soundtrack.
            {
                SinkConfig audio = sc;
                audio.plan.audioEnabled = true;
                audio.plan.config.audioCodec = QStringLiteral("aac");
                audio.plan.config.audioChannels = 2;
                audio.plan.config.audioSampleRate = 48000;
                VideoSink sink;
                ExportError error;
                check(sink.open(audio, &error), "an audio-configured video sink opens");
                QVector<float> samples(480, 0.0f);
                check(!sink.setAudio(samples, 1, 48000, &error),
                      "a one-channel mix into a stereo stream is refused");
                check(error.code == ExportError::AudioFailed,
                      "and the refusal is an audio error");
                sink.abort();
            }

            // An unknown private option must reach the encoder open and fail there.
            {
                SinkConfig bad = sc;
                bad.plan.config.encOptions.insert(QLatin1String("definitely-not-an-option"), QStringLiteral("1"));
                VideoSink sink;
                ExportError error;
                check(!sink.open(bad, &error), "an unknown encoder option fails the open");
                check(error.code == ExportError::EncoderOpenFailed,
                      "and is reported as an encoder-open failure");
            }
        }

    }
};

QTEST_MAIN(TestExportSink)
#include "export_sink.moc"
