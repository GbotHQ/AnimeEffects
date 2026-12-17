// The audio timeline: one mapping for project frames, output frames and samples.
//
// The defects this gate exists for: a range that does not start at 0 used to
// lose every track that began before it (D5), and an fps change made the audio
// and the video different lengths because the mixer was given the output rate
// with a project frame count (D6). Both are measured here on real decoded
// sound, not on the shape of a call.
// harness: Catch2 v3 (QCoreApplication; a real decoded WAV is the oracle), one
// TEST_CASE per independent mapping/defect contract. Each case writes its own
// temporary WAV, so no case depends on another.
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTextStream>
#include <QtMath>
#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

#include "ctrl/export/AudioTimeline.h"
#include "temp_util.h"

// The core library references two globals the application's main() provides and
// one GUI-side audio-loader stub (core/Project.cpp's .aemus sidecar path). These
// gates never render a project, but the linker needs the symbols.
#include "XCAssert.h"
#include "gui/AudioPlaybackWidget.h"

XCAssertHandler* gXCAssertHandler = nullptr;
XCErrorHandler* gXCErrorHandler = nullptr;

using ctrl::exporting::AudioTimeline;
using ctrl::exporting::ExportError;

static std::string aeCheckMessage(const char* aText) { return aText; }
static std::string aeCheckMessage(const QString& aText) { return aText.toStdString(); }

#define check(ok, what)               \
    do {                              \
        INFO(aeCheckMessage(what));    \
        CHECK(static_cast<bool>(ok));  \
    } while (false)

static QString tempPath(const QString& aName) { return aeTestTempPath(aName); }

// A 16-bit mono PCM WAV with `aSeconds` of a 440 Hz tone at `aAmplitude`, or
// silence when the amplitude is 0.
static QString writeWav(const QString& aName, int aRate, double aSeconds, double aAmplitude) {
    const QString path = tempPath(aName);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return QString();
    const int samples = int(aRate * aSeconds);
    const int dataBytes = samples * 2;
    QByteArray h;
    auto put32 = [&](quint32 v) {
        h.append(char(v & 0xff));
        h.append(char((v >> 8) & 0xff));
        h.append(char((v >> 16) & 0xff));
        h.append(char((v >> 24) & 0xff));
    };
    auto put16 = [&](quint16 v) {
        h.append(char(v & 0xff));
        h.append(char((v >> 8) & 0xff));
    };
    h.append("RIFF");
    put32(quint32(36 + dataBytes));
    h.append("WAVE");
    h.append("fmt ");
    put32(16);
    put16(1);
    put16(1);
    put32(quint32(aRate));
    put32(quint32(aRate * 2));
    put16(2);
    put16(16);
    h.append("data");
    put32(quint32(dataBytes));
    file.write(h);
    QByteArray pcm(dataBytes, '\0');
    for (int i = 0; i < samples; ++i) {
        const qint16 v = qint16(20000.0 * aAmplitude * std::sin(2.0 * M_PI * 440.0 * i / aRate));
        pcm[2 * i] = char(v & 0xff);
        pcm[2 * i + 1] = char((v >> 8) & 0xff);
    }
    file.write(pcm);
    file.close();
    return path;
}

static float peak(const QVector<float>& aSamples, int aFrom, int aTo) {
    float out = 0.0f;
    const int end = std::min<int>(aTo, int(aSamples.size()));
    for (int i = std::max(0, aFrom); i < end; ++i) {
        out = std::max(out, std::fabs(aSamples[i]));
    }
    return out;
}

static media::AudioMixer::Track track(const QString& aPath, int aStart = 0) {
    media::AudioMixer::Track t;
    t.path = aPath;
    t.startFrame = aStart;
    t.volume = 1.0f;
    t.enabled = true;
    return t;
}

TEST_CASE("the project/output/sample mapping") {
        // ---- the mapping -------------------------------------------------------
        {
            const AudioTimeline same(ctrl::FrameSelection::fromRange(0, 23), 24, 24);
            check(same.outputFrameCount() == 24, "same rate keeps every selected frame");
            check(qAbs(same.projectPositionAt(5) - 5.0) < 1e-9,
                  "output frame 5 is project frame 5 at the same rate");
            check(qAbs(same.outputDurationSeconds() - 1.0) < 1e-9, "24 frames at 24fps is 1s");

            const AudioTimeline up(ctrl::FrameSelection::fromRange(0, 23), 24, 30);
            check(up.outputFrameCount() == 30, "24 -> 30fps yields 30 output frames");
            check(qAbs(up.outputDurationSeconds() - 1.0) < 1e-9,
                  "and the duration is still the selection's, not the frame count's");
            check(qAbs(up.projectPositionAt(28) - 22.4) < 1e-6,
                  "output frame 28 samples project time 22.4");
            check(qAbs(up.projectPositionAt(29) - 23.0) < 1e-6,
                  "and the last output frame holds the last selected frame");

            const AudioTimeline down(ctrl::FrameSelection::fromRange(0, 23), 24, 12);
            check(down.outputFrameCount() == 12, "24 -> 12fps yields 12 output frames");
            check(qAbs(down.outputDurationSeconds() - 1.0) < 1e-9,
                  "and the duration is unchanged");

            ctrl::FrameSelection gapped;
            gapped.ranges.append(ctrl::FrameRange{0, 1});
            gapped.ranges.append(ctrl::FrameRange{10, 11});
            const AudioTimeline timeline(gapped, 24, 24);
            check(timeline.outputFrameCount() == 4, "a gapped selection stays four frames");
            check(qAbs(timeline.projectPositionAt(2) - 10.0) < 1e-9,
                  "output frame 2 is the SECOND range's first frame, not frame 2");
            check(timeline.windows().size() == 2, "the timeline reports the two windows");
        }
}

TEST_CASE("a track that began before the window is audible in it") {
        // ---- a track that began before the window is audible in it (D5) -------
        {
            const QString wav = writeWav(QStringLiteral("audio_before.wav"), 48000, 2.0, 1.0);
            check(!wav.isEmpty(), "a two-second tone was written");
            const AudioTimeline timeline(ctrl::FrameSelection::fromRange(10, 57), 24, 24);
            QVector<float> samples;
            QStringList warnings;
            ExportError error;
            check(timeline.mix({track(wav, 0)}, 48000, 1, &samples, &warnings, &error),
                  "the mix succeeds for a range that starts at frame 10");
            check(warnings.isEmpty(), "and has no warning to give");
            check(samples.size() == 48 * 48000 / 24, "the mix is 48 frames long");
            const float startPeak = peak(samples, 0, 2000);
            fprintf(stderr, "    window start peak: %.3f\n", startPeak);
            check(startPeak > 0.1f,
                  "a track starting at project frame 0 is heard at the window's start");
            QFile::remove(wav);
        }
}

TEST_CASE("a gapped selection's audio follows the selected frames") {
        // ---- a gapped selection's audio follows the selected frames -----------
        {
            const QString wav = writeWav(QStringLiteral("audio_gap.wav"), 48000, 2.0, 1.0);
            ctrl::FrameSelection gapped;
            gapped.ranges.append(ctrl::FrameRange{0, 1});
            gapped.ranges.append(ctrl::FrameRange{10, 11});
            const AudioTimeline timeline(gapped, 24, 24);
            QVector<float> samples;
            QStringList warnings;
            ExportError error;
            check(timeline.mix({track(wav, 0)}, 48000, 1, &samples, &warnings, &error),
                  "the gapped mix succeeds");
            const int secondStart = int(2.0 / 24.0 * 48000.0);
            check(peak(samples, 0, 1000) > 0.1f, "the first range is audible");
            check(peak(samples, secondStart, secondStart + 1000) > 0.1f,
                  "the second range is audible at its own output position");
            check(samples.size() == 4 * 48000 / 24,
                  "the buffer is four frames long, not the twelve-frame span");
            QFile::remove(wav);
        }
}

TEST_CASE("fps conversion keeps audio and video the same length") {
        // ---- fps conversion keeps audio and video the same length (D6) --------
        {
            const QString wav = writeWav(QStringLiteral("audio_fps.wav"), 48000, 1.0, 1.0);
            {
                const AudioTimeline timeline(ctrl::FrameSelection::fromRange(0, 23), 24, 30);
                QVector<float> samples;
                QStringList warnings;
                ExportError error;
                check(timeline.mix({track(wav, 0)}, 48000, 1, &samples, &warnings, &error),
                      "24 -> 30fps mix succeeds");
                const double seconds = double(samples.size()) / 48000.0;
                check(qAbs(seconds - 1.0) < 0.001,
                      QStringLiteral("24 -> 30fps audio is %.4fs, the video's 1.0s").arg(seconds));
            }
            {
                const AudioTimeline timeline(ctrl::FrameSelection::fromRange(0, 29), 30, 24);
                QVector<float> samples;
                QStringList warnings;
                ExportError error;
                check(timeline.mix({track(wav, 0)}, 48000, 1, &samples, &warnings, &error),
                      "30 -> 24fps mix succeeds");
                const double seconds = double(samples.size()) / 48000.0;
                check(qAbs(seconds - 1.0) < 0.001,
                      QStringLiteral("30 -> 24fps audio is %.4fs, the video's 1.0s").arg(seconds));
            }
            QFile::remove(wav);
        }
}

TEST_CASE("a bad track is a warning, never a failed export") {
        // ---- a bad track is a warning, never a failed export ------------------
        {
            const QString corrupt = tempPath(QStringLiteral("audio_corrupt.bin"));
            QFile bad(corrupt);
            if (bad.open(QIODevice::WriteOnly)) {
                bad.write("this is not a sound file");
                bad.close();
            }
            const QString silent = writeWav(QStringLiteral("audio_silent.wav"), 48000, 1.0, 0.0);
            const AudioTimeline timeline(ctrl::FrameSelection::fromRange(0, 23), 24, 24);
            QVector<float> samples;
            QStringList warnings;
            ExportError error;
            check(timeline.mix({track(corrupt), track(silent)}, 48000, 1, &samples, &warnings,
                               &error),
                  "a corrupt track does not fail the mix");
            check(warnings.join(QLatin1Char(' ')).contains(QLatin1String("audio_corrupt.bin")),
                  "and the warning names the file that was left out");
            check(samples.size() == 48000, "the export still has its full-length buffer");
            QFile::remove(corrupt);
            QFile::remove(silent);
        }
}

TEST_CASE("a disabled track is not heard") {
        // ---- a disabled track is not heard ------------------------------------
        {
            const QString loud = writeWav(QStringLiteral("audio_loud.wav"), 48000, 1.0, 1.0);
            const QString silent = writeWav(QStringLiteral("audio_quiet.wav"), 48000, 1.0, 0.0);
            media::AudioMixer::Track off = track(loud);
            off.enabled = false;
            const AudioTimeline timeline(ctrl::FrameSelection::fromRange(0, 23), 24, 24);
            QVector<float> samples;
            QStringList warnings;
            ExportError error;
            check(timeline.mix({track(silent), off}, 48000, 1, &samples, &warnings, &error),
                  "the disabled track is accepted and skipped");
            check(peak(samples, 0, int(samples.size())) == 0.0f,
                  "and contributes no sound");
            QFile::remove(loud);
            QFile::remove(silent);
        }
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    return Catch::Session().run(argc, argv);
}

