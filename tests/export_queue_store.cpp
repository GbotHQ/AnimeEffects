// A queued export must survive an application restart with every setting and
// audio track intact. That contract is the lossless JSON form in
// gui/export/ExportQueueStore: every ExportSpec / ExportTarget / ExportRequest
// field and every AudioMixer::Track field must round-trip.
//
// Snapshot header validation is checked here without GL (signature, endian,
// version range, Unicode path). The actual ProjectSaver/ProjectLoader round trip
// is gated in export_queue.
//
// harness: Qt Test GUILESS (pure value serialization; no window, no GL).
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>
#include <QTemporaryDir>

#include "XCAssert.h"
#include "core/FormatVersion.h"
#include "gui/export/ExportQueueStore.h"

// The core library references the application's globals even though this gate
// never loads a project.
XCAssertHandler* gXCAssertHandler = nullptr;
XCErrorHandler* gXCErrorHandler = nullptr;

namespace {

using namespace ctrl;
using namespace ctrl::exporting;

QColor testColor() {
    return QColor::fromRgba64(QRgba64::fromRgba64(0x1234, 0xabcd, 0x4321, 0xfedc));
}

ExportSpec fullSpec() {
    ExportSpec spec;
    ExportTarget& target = spec.target;
    target.id = QStringLiteral("dest.ünicode");
    target.label = QStringLiteral("Destination label");
    target.icon = QStringLiteral("icon-name");
    target.group = QStringLiteral("group-id");
    target.popular = true;
    target.order = 7;
    target.family = QStringLiteral("family");
    target.klass = ctrl::DestClass::Reencode;
    target.codecs = {QStringLiteral("h264"), QStringLiteral("vp9")};
    target.defaultCodec = QStringLiteral("vp9");
    target.container = QStringLiteral("webm");
    target.codec = QStringLiteral("libvpx-vp9");
    target.pixFmt = QStringLiteral(" yuva420p ");
    target.artifact = ctrl::ArtifactKind::Sequence;
    target.fpsIgnored = true;
    target.alpha = ctrl::Capability::Required;
    target.audio = ctrl::Capability::Forbidden;
    target.loop = ctrl::Capability::Required;
    target.loopMin = 1;
    target.loopMax = 4;
    target.curated = true;
    target.size.mode = ctrl::SizeMode::Max;
    target.size.w = 641;
    target.size.h = 479;
    target.size.side = 512;
    target.size.minWidth = 320;
    target.size.minAspect = 0.8;
    target.size.maxAspect = 1.91;
    target.size.fit = ctrl::FitMode::Crop;
    target.caps.maxBytes = 1234567890123LL;
    target.caps.maxDurationSec = 12.5;
    target.caps.minDurationSec = 0.75;
    target.caps.maxFps = 60;
    target.caps.minFrames = 3;
    target.caps.maxFrames = 999;
    target.encOptions = {{QStringLiteral("crf"), QStringLiteral("23")},
                         {QStringLiteral("key=with=equals"), QStringLiteral("a,b\nc")}};
    target.muxerOptions = {{QStringLiteral("movflags"), QStringLiteral("+faststart")}};
    target.codecTag = QStringLiteral("hvc1");
    target.codecTagCodec = QStringLiteral("hevc");
    target.audioSpec.codec = QStringLiteral("libopus");
    target.audioSpec.bitrate = 96000;
    target.audioSpec.channels = 1;
    target.audioSpec.sampleRate = 44100;
    target.minScalePct = 17;
    target.degradeOrder = {QStringLiteral("quality"), QStringLiteral("scale")};
    target.note = QStringLiteral("note with space and 文字");
    target.checked = QStringLiteral("2026-12-12");
    target.source = QStringLiteral("https://example.invalid/spec");
    target.verified = true;
    target.platform = QStringLiteral("linux");

    spec.manualContainer = QStringLiteral("mp4");
    spec.manualCodec = QStringLiteral("libx265");
    spec.manualPixFmt = QStringLiteral("yuv420p10le");
    spec.manualEncOptions = {{QStringLiteral("preset"), QStringLiteral("slow")},
                             {QStringLiteral("x265-params"), QStringLiteral("level-idc=4.1")}};
    spec.manualCodecTag = QStringLiteral("hvc1");
    spec.manualAudioSpec.codec = QStringLiteral("aac");
    spec.manualAudioSpec.bitrate = 192000;
    spec.manualAudioSpec.channels = 2;
    spec.manualAudioSpec.sampleRate = 48000;
    spec.manualBitrateKbps = 4200;

    ExportRequest& request = spec.request;
    request.outputPath = QStringLiteral("/tëmp/out put/cat.mp4");
    request.sourceSize = QSize(1280, 720);
    request.requestedSize = QSize(640, 360);
    request.fps = 24;
    request.sourceFps = 30;
    request.selection.ranges = {ctrl::FrameRange{0, 5}, ctrl::FrameRange{-2, 2},
                                ctrl::FrameRange{10, 4}, ctrl::FrameRange{0, 5}};
    request.imageStem = QStringLiteral("cat ünicode");
    request.playhead = 11;
    request.codec = QStringLiteral("libx264");
    request.allowTransparency = false;
    request.viewportBackground = testColor();
    request.exportableAudioTracks = 3;
    request.mute = true;
    request.audioChannels = 1;
    request.audioSampleRate = 44100;
    request.audioBitrateKbps = 128;
    request.audioChannelsOverride = 2;
    request.audioSampleRateOverride = 96000;
    request.gifPalettePath = QStringLiteral("/tëmp/palette.png");
    request.loopCount = -1;
    request.gifDither = 2;
    request.gifPaletteMode = 1;
    request.videoProfile = 100;
    request.videoLevel = 42;
    request.keyframeInterval = 15;
    request.twoPass = true;
    request.colorSpace = 1;
    request.colorRange = 2;
    request.rateControl = 1;
    request.videoBitrateKbps = 2500;
    request.videoMaxBitrateKbps = 3200;

    spec.quality = ctrl::QualityBucket::Best;
    spec.output.path = QStringLiteral("/tëmp/out put/result file.mp4");
    spec.output.imageStem = QStringLiteral("frame stem");
    spec.output.overwrite = OverwritePolicy::Replace;
    spec.output.verify = false;
    spec.output.startNumber = 7;
    spec.output.digits = 6;
    spec.output.capture = CapturePolicy::Disk;
    spec.output.imageQuality = 91;
    spec.mute = true;
    spec.sizeCapBytes = 9876543210LL;
    spec.fitUnderLimit = false;
    spec.fitQuality = false;
    spec.fitScale = true;
    spec.fitFrames = true;
    spec.logPath = QStringLiteral("/tëmp/logs/export ünicode.log");
    return spec;
}

void checkSpec(const ExportSpec& spec, const ExportSpec& want) {
    const ExportTarget& t = spec.target;
    const ExportTarget& w = want.target;
    QCOMPARE(t.id, w.id);
    QCOMPARE(t.label, w.label);
    QCOMPARE(t.icon, w.icon);
    QCOMPARE(t.group, w.group);
    QCOMPARE(t.popular, w.popular);
    QCOMPARE(t.order, w.order);
    QCOMPARE(t.family, w.family);
    QCOMPARE(int(t.klass), int(w.klass));
    QCOMPARE(t.codecs, w.codecs);
    QCOMPARE(t.defaultCodec, w.defaultCodec);
    QCOMPARE(t.container, w.container);
    QCOMPARE(t.codec, w.codec);
    QCOMPARE(t.pixFmt, w.pixFmt);
    QCOMPARE(int(t.artifact), int(w.artifact));
    QCOMPARE(t.fpsIgnored, w.fpsIgnored);
    QCOMPARE(int(t.alpha), int(w.alpha));
    QCOMPARE(int(t.audio), int(w.audio));
    QCOMPARE(int(t.loop), int(w.loop));
    QCOMPARE(t.loopMin, w.loopMin);
    QCOMPARE(t.loopMax, w.loopMax);
    QCOMPARE(int(t.size.mode), int(w.size.mode));
    QCOMPARE(t.size.w, w.size.w);
    QCOMPARE(t.size.h, w.size.h);
    QCOMPARE(t.size.side, w.size.side);
    QCOMPARE(t.size.minWidth, w.size.minWidth);
    QCOMPARE(t.size.minAspect, w.size.minAspect);
    QCOMPARE(t.size.maxAspect, w.size.maxAspect);
    QCOMPARE(int(t.size.fit), int(w.size.fit));
    QCOMPARE(t.caps.maxBytes, w.caps.maxBytes);
    QCOMPARE(t.caps.maxDurationSec, w.caps.maxDurationSec);
    QCOMPARE(t.caps.minDurationSec, w.caps.minDurationSec);
    QCOMPARE(t.caps.maxFps, w.caps.maxFps);
    QCOMPARE(t.caps.minFrames, w.caps.minFrames);
    QCOMPARE(t.caps.maxFrames, w.caps.maxFrames);
    QCOMPARE(t.encOptions, w.encOptions);
    QCOMPARE(t.muxerOptions, w.muxerOptions);
    QCOMPARE(t.codecTag, w.codecTag);
    QCOMPARE(t.codecTagCodec, w.codecTagCodec);
    QCOMPARE(t.audioSpec.codec, w.audioSpec.codec);
    QCOMPARE(t.audioSpec.bitrate, w.audioSpec.bitrate);
    QCOMPARE(t.audioSpec.channels, w.audioSpec.channels);
    QCOMPARE(t.audioSpec.sampleRate, w.audioSpec.sampleRate);
    QCOMPARE(t.minScalePct, w.minScalePct);
    QCOMPARE(t.degradeOrder, w.degradeOrder);
    QCOMPARE(t.note, w.note);
    QCOMPARE(t.checked, w.checked);
    QCOMPARE(t.source, w.source);
    QCOMPARE(t.verified, w.verified);
    QCOMPARE(t.curated, w.curated);
    QCOMPARE(t.platform, w.platform);

    QCOMPARE(spec.manualContainer, want.manualContainer);
    QCOMPARE(spec.manualCodec, want.manualCodec);
    QCOMPARE(spec.manualPixFmt, want.manualPixFmt);
    QCOMPARE(spec.manualEncOptions, want.manualEncOptions);
    QCOMPARE(spec.manualCodecTag, want.manualCodecTag);
    QCOMPARE(spec.manualAudioSpec.codec, want.manualAudioSpec.codec);
    QCOMPARE(spec.manualAudioSpec.bitrate, want.manualAudioSpec.bitrate);
    QCOMPARE(spec.manualAudioSpec.channels, want.manualAudioSpec.channels);
    QCOMPARE(spec.manualAudioSpec.sampleRate, want.manualAudioSpec.sampleRate);
    QCOMPARE(spec.manualBitrateKbps, want.manualBitrateKbps);

    const ExportRequest& r = spec.request;
    const ExportRequest& rw = want.request;
    QCOMPARE(r.outputPath, rw.outputPath);
    QCOMPARE(r.sourceSize, rw.sourceSize);
    QCOMPARE(r.requestedSize, rw.requestedSize);
    QCOMPARE(r.fps, rw.fps);
    QCOMPARE(r.sourceFps, rw.sourceFps);
    QCOMPARE(r.selection.ranges.size(), rw.selection.ranges.size());
    for (int i = 0; i < r.selection.ranges.size() && i < rw.selection.ranges.size(); ++i) {
        QCOMPARE(r.selection.ranges.at(i).first, rw.selection.ranges.at(i).first);
        QCOMPARE(r.selection.ranges.at(i).last, rw.selection.ranges.at(i).last);
    }
    QCOMPARE(r.imageStem, rw.imageStem);
    QCOMPARE(r.playhead, rw.playhead);
    QCOMPARE(r.codec, rw.codec);
    QCOMPARE(r.allowTransparency, rw.allowTransparency);
    QCOMPARE(r.viewportBackground.isValid(), rw.viewportBackground.isValid());
    QCOMPARE(r.viewportBackground.rgba64(), rw.viewportBackground.rgba64());
    QCOMPARE(r.exportableAudioTracks, rw.exportableAudioTracks);
    QCOMPARE(r.mute, rw.mute);
    QCOMPARE(r.audioChannels, rw.audioChannels);
    QCOMPARE(r.audioSampleRate, rw.audioSampleRate);
    QCOMPARE(r.audioBitrateKbps, rw.audioBitrateKbps);
    QCOMPARE(r.audioChannelsOverride, rw.audioChannelsOverride);
    QCOMPARE(r.audioSampleRateOverride, rw.audioSampleRateOverride);
    QCOMPARE(r.gifPalettePath, rw.gifPalettePath);
    QCOMPARE(r.loopCount, rw.loopCount);
    QCOMPARE(r.gifDither, rw.gifDither);
    QCOMPARE(r.gifPaletteMode, rw.gifPaletteMode);
    QCOMPARE(r.videoProfile, rw.videoProfile);
    QCOMPARE(r.videoLevel, rw.videoLevel);
    QCOMPARE(r.keyframeInterval, rw.keyframeInterval);
    QCOMPARE(r.twoPass, rw.twoPass);
    QCOMPARE(r.colorSpace, rw.colorSpace);
    QCOMPARE(r.colorRange, rw.colorRange);
    QCOMPARE(r.rateControl, rw.rateControl);
    QCOMPARE(r.videoBitrateKbps, rw.videoBitrateKbps);
    QCOMPARE(r.videoMaxBitrateKbps, rw.videoMaxBitrateKbps);

    QCOMPARE(int(spec.quality), int(want.quality));
    QCOMPARE(spec.output.path, want.output.path);
    QCOMPARE(spec.output.imageStem, want.output.imageStem);
    QCOMPARE(int(spec.output.overwrite), int(want.output.overwrite));
    QCOMPARE(spec.output.verify, want.output.verify);
    QCOMPARE(spec.output.startNumber, want.output.startNumber);
    QCOMPARE(spec.output.digits, want.output.digits);
    QCOMPARE(int(spec.output.capture), int(want.output.capture));
    QCOMPARE(spec.output.imageQuality, want.output.imageQuality);
    QCOMPARE(spec.mute, want.mute);
    QCOMPARE(spec.sizeCapBytes, want.sizeCapBytes);
    QCOMPARE(spec.fitUnderLimit, want.fitUnderLimit);
    QCOMPARE(spec.fitQuality, want.fitQuality);
    QCOMPARE(spec.fitScale, want.fitScale);
    QCOMPARE(spec.fitFrames, want.fitFrames);
    QCOMPARE(spec.logPath, want.logPath);
}

QByteArray snapshotHeader(quint32 aMajor, quint32 aMinor) {
    QByteArray header;
    header.append("ANIMFX", 6);
    header.append(char(0xff));
    header.append(char(0x00));
    auto appendU32 = [&header](quint32 aValue) {
        header.append(char(aValue & 0xff));
        header.append(char((aValue >> 8) & 0xff));
        header.append(char((aValue >> 16) & 0xff));
        header.append(char((aValue >> 24) & 0xff));
    };
    appendU32(aMajor);
    appendU32(aMinor);
    header.append(QByteArray(16, '\0'));
    return header;
}

} // namespace

class TestExportQueueStore : public QObject {
    Q_OBJECT

private slots:
    void specRoundTripsEveryField() {
        const ExportSpec want = fullSpec();
        const QJsonObject json = gui::exportstore::specToJson(want);
        ExportSpec got;
        QString error;
        QVERIFY2(gui::exportstore::specFromJson(json, got, &error), qPrintable(error));
        checkSpec(got, want);
        // A second encode must be byte-for-byte the same manifest shape.
        QCOMPARE(gui::exportstore::specToJson(got), json);
    }

    void tracksRoundTripEveryField() {
        QVector<media::AudioMixer::Track> want;
        media::AudioMixer::Track first;
        first.path = QStringLiteral("/tëmp/voice track ünicode.wav");
        first.startFrame = -3;
        first.endFrame = 128;
        first.volume = 0.37f;
        first.enabled = false;
        want.append(first);
        media::AudioMixer::Track second;
        // R9-ok: round-tripped manifest data only; the test never opens this path.
        second.path = QStringLiteral("/tmp/music.flac");
        second.startFrame = 0;
        second.endFrame = 0;
        second.volume = 1.0f;
        second.enabled = true;
        want.append(second);

        const QJsonArray json = gui::exportstore::tracksToJson(want);
        QVector<media::AudioMixer::Track> got;
        QString error;
        QVERIFY2(gui::exportstore::tracksFromJson(json, got, &error), qPrintable(error));
        QCOMPARE(got.size(), want.size());
        for (int i = 0; i < got.size(); ++i) {
            QCOMPARE(got.at(i).path, want.at(i).path);
            QCOMPARE(got.at(i).startFrame, want.at(i).startFrame);
            QCOMPARE(got.at(i).endFrame, want.at(i).endFrame);
            QCOMPARE(got.at(i).volume, want.at(i).volume);
            QCOMPARE(got.at(i).enabled, want.at(i).enabled);
        }
        QCOMPARE(gui::exportstore::tracksToJson(got), json);
    }

    void malformedSerializationIsRefused() {
        ExportSpec spec;
        QString error;
        QVERIFY(!gui::exportstore::specFromJson(QJsonObject(), spec, &error));
        QVERIFY(!error.isEmpty());
        QVector<media::AudioMixer::Track> tracks;
        error.clear();
        QJsonArray bad;
        bad.append(QStringLiteral("not an object"));
        QVERIFY(!gui::exportstore::tracksFromJson(bad, tracks, &error));
        QVERIFY(!error.isEmpty());

        // Missing optional fields still decode to defaults (forward/older rows).
        const ExportSpec defaults;
        ExportSpec decoded;
        const QJsonObject minimal = gui::exportstore::specToJson(defaults);
        QVERIFY(gui::exportstore::specFromJson(minimal, decoded, &error));
        checkSpec(decoded, defaults);

        // A manifest written before the fit options existed keeps their safe
        // defaults: only a lossy video quality/bitrate lever may be used.
        QJsonObject legacy = minimal;
        for (const QString& key : {QStringLiteral("fitUnderLimit"),
                                   QStringLiteral("fitQuality"),
                                   QStringLiteral("fitScale"),
                                   QStringLiteral("fitFrames")}) {
            legacy.remove(key);
        }
        ExportSpec oldSpec;
        oldSpec.fitUnderLimit = false;
        oldSpec.fitQuality = false;
        oldSpec.fitScale = true;
        oldSpec.fitFrames = true;
        QVERIFY(gui::exportstore::specFromJson(legacy, oldSpec, &error));
        QVERIFY(oldSpec.fitUnderLimit);
        QVERIFY(oldSpec.fitQuality);
        QVERIFY(!oldSpec.fitScale);
        QVERIFY(!oldSpec.fitFrames);
    }

    void snapshotHeaderValidation() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString folder = dir.filePath(QStringLiteral("queue ünicode & spaces 長"));
        QVERIFY(QDir().mkpath(folder));
        const QString validPath = QDir(folder).filePath(QStringLiteral("snap 一.anie"));
        {
            QFile file(validPath);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(snapshotHeader(AE_PROJECT_FORMAT_MAJOR_VERSION,
                                      AE_PROJECT_FORMAT_MINOR_VERSION));
            file.write(QByteArray(32, '\0'));
        }
        QString error;
        QVERIFY2(gui::exportstore::validateProjectSnapshot(validPath, &error),
                 qPrintable(error));

        // Truncated header.
        const QString shortPath = QDir(folder).filePath(QStringLiteral("short.anie"));
        {
            QFile file(shortPath);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(QByteArrayLiteral("ANIMFX"));
        }
        QVERIFY(!gui::exportstore::validateProjectSnapshot(shortPath, &error));
        QVERIFY(!error.isEmpty());

        // Future version.
        const QString futurePath = QDir(folder).filePath(QStringLiteral("future.anie"));
        {
            QFile file(futurePath);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(snapshotHeader(AE_PROJECT_FORMAT_MAJOR_VERSION + 1, 0));
        }
        QVERIFY(!gui::exportstore::validateProjectSnapshot(futurePath, &error));
        QVERIFY(!error.isEmpty());

        // Missing file.
        QVERIFY(!gui::exportstore::validateProjectSnapshot(
            QDir(folder).filePath(QStringLiteral("missing.anie")), &error));
        QVERIFY(!error.isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestExportQueueStore)

#include "export_queue_store.moc"
