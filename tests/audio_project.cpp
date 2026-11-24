// Format 0.26: the project carries its AUDIO TRACKS.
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
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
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
#include "gui/AudioPlaybackWidget.h"

// Project.cpp references this GUI entry point. The .aemus sidecar path is one of
// the behaviours under test, so the stub reads the same envelope the real one
// writes (a count under "Tracks" and one object per index); the project block
// itself is parsed by the production loader.
bool AudioPlaybackWidget::deserialize(const QJsonObject& aJson,
                                      std::vector<audioConfig>* aOut) {
    if (aJson.isEmpty()) return false;
    std::vector<audioConfig> tracks;
    for (int i = 0; i < aJson[QStringLiteral("Tracks")].toInt(); ++i) {
        const QJsonObject row = aJson[QString::number(i)].toObject();
        audioConfig track;
        track.audioName = row[QStringLiteral("Name")].toString();
        track.audioPath = QFileInfo(row[QStringLiteral("Path")].toString());
        track.playbackEnable = row[QStringLiteral("Playback")].toBool();
        track.exportEnable = row[QStringLiteral("Export")].toBool(true);
        track.volume = row[QStringLiteral("Volume")].toInt(100);
        track.startFrame = row[QStringLiteral("StartFrame")].toInt();
        track.endFrame = row[QStringLiteral("EndFrame")].toInt(500);
        tracks.push_back(track);
    }
    aOut->clear();
    for (const audioConfig& track : tracks) aOut->push_back(track);
    return true;
}

namespace {

int failures = 0;

void check(bool aCondition, const char* aWhat) {
    std::printf("%s  %s\n", aCondition ? "PASS" : "FAIL", aWhat);
    if (!aCondition) ++failures;
}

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

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QTemporaryDir dir;
    check(dir.isValid(), "a temporary directory exists");
    const QString projectPath = dir.path() + "/audio.anie";
    const gl::DeviceInfo device = makeDeviceInfo();
    NullAnimator animator;

    {
        core::Project project(QString(), animator, nullptr);
        project.pConf->clear();
        project.pConf->push_back(makeTrack(QStringLiteral("voice"),
                                           dir.path() + "/voice.wav", true, true, 80, 10, 120));
        project.pConf->push_back(makeTrack(QStringLiteral("music"),
                                           dir.path() + "/music.ogg", true, false, 45, 0, 300));
        check(saveProject(project, projectPath), "the project with audio tracks saves");

        QFile file(projectPath);
        check(file.open(QIODevice::ReadOnly), "the saved file opens");
        const QByteArray bytes = file.readAll();
        check(bytes.contains(QByteArrayLiteral("AUDI")),
              "the file carries the AUDI block");
    }

    {
        bool ok = false;
        auto loaded = loadProject(projectPath, device, animator, &ok);
        check(ok, "the project with audio tracks loads");
        if (ok) {
            check(loaded->pConf != nullptr && loaded->pConf->size() == 2,
                  QStringLiteral("both tracks survive (%1)")
                      .arg(loaded->pConf ? loaded->pConf->size() : 0)
                      .toUtf8()
                      .constData());
            if (loaded->pConf && loaded->pConf->size() == 2) {
                const audioConfig& voice = loaded->pConf->at(0);
                const audioConfig& music = loaded->pConf->at(1);
                check(voice.audioName == QStringLiteral("voice")
                          && voice.audioPath.absoluteFilePath()
                                 == QFileInfo(dir.path() + "/voice.wav").absoluteFilePath(),
                      "the first track keeps its name and file");
                check(voice.playbackEnable && voice.exportEnable && voice.volume == 80
                          && voice.startFrame == 10 && voice.endFrame == 120,
                      "and its switches, volume and frame span");
                check(music.audioName == QStringLiteral("music") && !music.exportEnable
                          && music.volume == 45 && music.startFrame == 0 && music.endFrame == 300,
                      "the second track keeps the export switch OFF");
            }
            check(loaded->mediaRefresh && loaded->uiRefresh,
                  "the load asks the playback dock to rebuild its tracks");
        }
    }

    {
        // A corrupt count: the reader must refuse the block. The payload starts
        // eight bytes after the 'AUDI' tag (tag + length).
        QFile file(projectPath);
        check(file.open(QIODevice::ReadOnly), "the saved file reopens for the corruption case");
        QByteArray bytes = file.readAll();
        file.close();
        const int at = bytes.indexOf(QByteArrayLiteral("AUDI"));
        check(at >= 0, "the AUDI tag is findable");
        if (at >= 0) {
            const int countOffset = at + 8;
            const quint32 badCount = 0x7fffffffu;
            std::memcpy(bytes.data() + countOffset, &badCount, sizeof(badCount));
            const QString badPath = dir.path() + "/bad-audio.anie";
            QFile bad(badPath);
            check(bad.open(QIODevice::WriteOnly | QIODevice::Truncate), "a damaged copy is written");
            bad.write(bytes);
            bad.close();

            bool ok = false;
            loadProject(badPath, device, animator, &ok);
            check(!ok, "a corrupt track count fails the load instead of reading garbage");
        }
    }

    {
        // The pre-0.26 sidecar: a project file with NO audio block, plus the
        // legacy .aemus next to it, still gets its tracks. The saved project is
        // truncated back to the first non-audio stream is not a format we can
        // produce, so this checks the constructor path directly.
        const QString legacyBase = dir.path() + "/legacy";
        const QString legacyProject = legacyBase + ".anie";
        QFile empty(legacyProject);
        check(empty.open(QIODevice::WriteOnly | QIODevice::Truncate), "an empty legacy project exists");
        empty.close();
        QJsonObject json;
        json["Tracks"] = 1;
        QJsonObject track;
        track["Name"] = "legacy";
        track["Path"] = dir.path() + "/legacy.wav";
        track["Playback"] = true;
        track["Export"] = false;
        track["Volume"] = 33;
        track["StartFrame"] = 4;
        track["EndFrame"] = 44;
        json["0"] = track;
        QFile sidecar(legacyBase + ".aemus");
        check(sidecar.open(QIODevice::WriteOnly | QIODevice::Truncate), "the .aemus sidecar is written");
        sidecar.write(QJsonDocument(json).toJson());
        sidecar.close();

        // The constructor's sidecar read keys off the FILE NAME it was built
        // with, so give it the real path and read the tracks it filled.
        core::Project withPath(legacyProject, animator, nullptr);
        check(withPath.pConf && withPath.pConf->size() == 1
                  && withPath.pConf->at(0).audioName == QStringLiteral("legacy"),
              "a .aemus sidecar still fills the tracks for a pre-0.26 project");
    }

    std::printf("=== result === %s\n",
                failures == 0 ? "all checks passed"
                              : (QStringLiteral("%1 FAILED").arg(failures).toUtf8().constData()));
    return failures == 0 ? 0 : 1;
}
