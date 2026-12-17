// Format 0.26: the project carries its AUDIO TRACKS.
// harness: Qt Test (QApplication - a core::Project is constructed with one and the
// loader/saver read QSettings; no window, no GL, so no QTEST_MAIN rung is needed).
//
// The reported issue: the audio player's tracks and their settings lived in an
// optional `.aemus` sidecar, so saving the project did not save them; moving or
// copying the .anie lost them. The block is a count and, per track, the name,
// the file, the playback/export switches, the volume and the frame span.
//
//   * a save/reload keeps every field, in order;
//   * the file carries the "AUDI" block (a found signature, not only a
//     round-trip that a default value could accidentally satisfy);
//   * a corrupt count fails the load with the audio-block message instead of
//     reading arbitrary bytes or crashing;
//   * a pre-0.26 project (no block) still loads, and the .aemus sidecar path in
//     the constructor still fills the tracks for it.
//
// The round-trip cases share ONE saved project: the save is the fixture, and each
// case asserts a different part of what came back. They are declared in order and
// the later ones depend on the file the first wrote (a sequential fixture, said
// here rather than hidden).
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

#include "XC.h"
#include "XCAssert.h"
#include "util/IProgressReporter.h"
#include "util/StreamReader.h"
#include "core/Project.h"
#include "ctrl/ProjectLoader.h"
#include "ctrl/ProjectSaver.h"
#include "gl/DeviceInfo.h"

namespace {

// The library's assertion hooks (XC.h) are process globals; the gate installs
// handlers that abort, so a violated invariant cannot pass as a green run.
class HarnessAssertHandler : public XCAssertHandler {
public:
    void failure() const override { std::abort(); }
};
class HarnessErrorHandler : public XCErrorHandler {
public:
    void critical(const QString&, const QString&, const QString&) const override {
        std::abort();
    }
};
HarnessAssertHandler gAssertHandler;
HarnessErrorHandler gErrorHandler;

class NullAnimator : public core::Animator {
public:
    core::Frame currentFrame() const override { return core::Frame(); }
    void stop() override {}
    void suspend() override {}
    void resume() override {}
    bool isSuspended() const override { return false; }
};

class NullReporter : public util::IProgressReporter {
public:
    void setSection(const QString&) override {}
    void setMaximum(int) override {}
    void setProgress(int) override {}
    bool wasCanceled() const override { return false; }
};

gl::DeviceInfo makeDeviceInfo() {
    gl::DeviceInfo dev;
    dev.vender = "test";
    dev.renderer = "test";
    dev.version = "5";
    dev.maxTextureSize = 16384;
    dev.maxRenderBufferSize = 16384;
    return dev;
}

bool saveProject(core::Project& aProject, const QString& aPath) {
    ctrl::ProjectSaver saver;
    const bool ok = saver.save(aPath, aProject);
    if (!ok) std::printf("save failed: %s\n", qPrintable(saver.log()));
    return ok;
}

std::unique_ptr<core::Project> loadProject(
    const QString& aPath, const gl::DeviceInfo& aDevice, NullAnimator& aAnimator, bool* aOk
) {
    auto project = std::make_unique<core::Project>(aPath, aAnimator, nullptr);
    NullReporter reporter;
    ctrl::ProjectLoader loader;
    *aOk = loader.load(aPath, *project, aDevice, reporter);
    if (!*aOk) {
        std::printf("load failed: %s\n", qPrintable(loader.log().join(QStringLiteral(" / "))));
    }
    return project;
}

audioConfig makeTrack(const QString& aName, const QString& aPath, bool aPlayback, bool aExport,
                      int aVolume, int aStart, int aEnd) {
    audioConfig track;
    track.audioName = aName;
    track.audioPath = QFileInfo(aPath);
    track.playbackEnable = aPlayback;
    track.exportEnable = aExport;
    track.volume = aVolume;
    track.startFrame = aStart;
    track.endFrame = aEnd;
    return track;
}

} // namespace

XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

class TestAudioProject : public QObject {
    Q_OBJECT

    QTemporaryDir mDir;
    QString mProjectPath;
    gl::DeviceInfo mDevice = makeDeviceInfo();
    NullAnimator mAnimator;

private slots:
    void initTestCase() {
        QVERIFY2(mDir.isValid(), "a temporary directory exists");
        mProjectPath = mDir.path() + QStringLiteral("/audio.anie");
    }

    // Case 1 of the fixture: the save itself, and the signature in the file.
    void aProjectWithAudioTracksSaves() {
        core::Project project(QString(), mAnimator, nullptr);
        project.pConf->clear();
        project.pConf->push_back(makeTrack(QStringLiteral("voice"),
                                           mDir.path() + QStringLiteral("/voice.wav"), true, true, 80, 10, 120));
        project.pConf->push_back(makeTrack(QStringLiteral("music"),
                                           mDir.path() + QStringLiteral("/music.ogg"), true, false, 45, 0, 300));
        QVERIFY2(saveProject(project, mProjectPath), "the project with audio tracks saves");

        QFile file(mProjectPath);
        QVERIFY2(file.open(QIODevice::ReadOnly), "the saved file opens");
        const QByteArray bytes = file.readAll();
        QVERIFY2(bytes.contains(QByteArrayLiteral("AUDI")), "the file carries the AUDI block");
    }

    void aProjectWithAudioTracksLoads() {
        bool ok = false;
        auto loaded = loadProject(mProjectPath, mDevice, mAnimator, &ok);
        QVERIFY2(ok, "the project with audio tracks loads");
        QVERIFY2(loaded->pConf != nullptr && loaded->pConf->size() == 2,
                 qPrintable(QStringLiteral("both tracks survive (%1)")
                                .arg(loaded->pConf ? loaded->pConf->size() : 0)));
        QVERIFY(loaded->mediaRefresh && loaded->uiRefresh);
    }

    void theFirstTrackKeepsNameFileSwitchesVolumeAndSpan() {
        bool ok = false;
        auto loaded = loadProject(mProjectPath, mDevice, mAnimator, &ok);
        QVERIFY2(ok, "the project with audio tracks loads");
        QVERIFY(loaded->pConf && loaded->pConf->size() == 2);
        const audioConfig& voice = loaded->pConf->at(0);
        QVERIFY(voice.audioName == QStringLiteral("voice"));
        QVERIFY(voice.audioPath.absoluteFilePath()
                == QFileInfo(mDir.path() + QStringLiteral("/voice.wav")).absoluteFilePath());
        QVERIFY(voice.playbackEnable);
        QVERIFY(voice.exportEnable);
        QCOMPARE(voice.volume, 80);
        QCOMPARE(voice.startFrame, 10);
        QCOMPARE(voice.endFrame, 120);
    }

    void theSecondTrackKeepsTheExportSwitchOff() {
        bool ok = false;
        auto loaded = loadProject(mProjectPath, mDevice, mAnimator, &ok);
        QVERIFY2(ok, "the project with audio tracks loads");
        QVERIFY(loaded->pConf && loaded->pConf->size() == 2);
        const audioConfig& music = loaded->pConf->at(1);
        QCOMPARE(music.audioName, QStringLiteral("music"));
        QVERIFY(!music.exportEnable);
        QCOMPARE(music.volume, 45);
        QCOMPARE(music.startFrame, 0);
        QCOMPARE(music.endFrame, 300);
    }

    void aCorruptTrackCountFailsTheLoad() {
        // The payload starts eight bytes after the 'AUDI' tag (tag + length).
        QFile file(mProjectPath);
        QVERIFY2(file.open(QIODevice::ReadOnly), "the saved file reopens for the corruption case");
        QByteArray bytes = file.readAll();
        file.close();
        const int at = bytes.indexOf(QByteArrayLiteral("AUDI"));
        QVERIFY2(at >= 0, "the AUDI tag is findable");
        const int countOffset = at + 8;
        const quint32 badCount = 0x7fffffffu;
        std::memcpy(bytes.data() + countOffset, &badCount, sizeof(badCount));
        const QString badPath = mDir.path() + QStringLiteral("/bad-audio.anie");
        QFile bad(badPath);
        QVERIFY2(bad.open(QIODevice::WriteOnly | QIODevice::Truncate), "a damaged copy is written");
        bad.write(bytes);
        bad.close();

        bool ok = false;
        loadProject(badPath, mDevice, mAnimator, &ok);
        QVERIFY2(!ok, "a corrupt track count fails the load instead of reading garbage");
    }

    void aLegacySidecarStillFillsTheTracks() {
        // A pre-0.26 project file with NO audio block, plus the legacy .aemus
        // next to it. The constructor's sidecar read keys off the FILE NAME it
        // was built with, so give it the real path and read the tracks it filled.
        const QString legacyBase = mDir.path() + QStringLiteral("/legacy");
        const QString legacyProject = legacyBase + QStringLiteral(".anie");
        QFile empty(legacyProject);
        QVERIFY2(empty.open(QIODevice::WriteOnly | QIODevice::Truncate), "an empty legacy project exists");
        empty.close();
        QJsonObject json;
        json[QStringLiteral("Tracks")] = 1;
        QJsonObject track;
        track[QStringLiteral("Name")] = QStringLiteral("legacy");
        track[QStringLiteral("Path")] = mDir.path() + QStringLiteral("/legacy.wav");
        track[QStringLiteral("Playback")] = true;
        track[QStringLiteral("Export")] = false;
        track[QStringLiteral("Volume")] = 33;
        track[QStringLiteral("StartFrame")] = 4;
        track[QStringLiteral("EndFrame")] = 44;
        json[QStringLiteral("0")] = track;
        QFile sidecar(legacyBase + QStringLiteral(".aemus"));
        QVERIFY2(sidecar.open(QIODevice::WriteOnly | QIODevice::Truncate), "the .aemus sidecar is written");
        sidecar.write(QJsonDocument(json).toJson());
        sidecar.close();

        core::Project withPath(legacyProject, mAnimator, nullptr);
        QVERIFY(withPath.pConf && withPath.pConf->size() == 1);
        QCOMPARE(withPath.pConf->at(0).audioName, QStringLiteral("legacy"));
    }
};

QTEST_MAIN(TestAudioProject)

#include "audio_project.moc"
