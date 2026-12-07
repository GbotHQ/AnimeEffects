#include <QJsonArray>
#include "core/AudioConfig.h"

// The .aemus playback configuration: a JSON object whose "Tracks" count indexes
// one object per track. This was AudioPlaybackWidget::deserialize; the parse is
// project data, so it lives in core (see AudioConfig.h for why the move matters
// to the link graph).
bool deserializeAudioConfig(const QJsonObject &pConf,
                            std::vector<audioConfig> *playbackConfig) {
    if (pConf.isEmpty()) { return false; }
    try {
        auto deserialized = std::vector<audioConfig>();
        for (int x = 0; x < pConf["Tracks"].toInt(); x++) {
            deserialized.emplace_back();
            deserialized.at(x).audioName = pConf[QString::number(x)].toObject()["Name"].toString();
            deserialized.at(x).audioPath = QFileInfo(pConf[QString::number(x)].toObject()["Path"].toString());
            deserialized.at(x).playbackEnable = pConf[QString::number(x)].toObject()["Playback"].toBool();
            // Older projects predate per-track export control; default to on so
            // behaviour is unchanged for them.
            const QJsonValue exp = pConf[QString::number(x)].toObject()["Export"];
            deserialized.at(x).exportEnable = exp.isBool() ? exp.toBool() : true;
            deserialized.at(x).volume = pConf[QString::number(x)].toObject()["Volume"].toInt();
            deserialized.at(x).startFrame = pConf[QString::number(x)].toObject()["StartFrame"].toInt();
            deserialized.at(x).endFrame = pConf[QString::number(x)].toObject()["EndFrame"].toInt();
        }
        playbackConfig->clear();
        for (const auto &config : deserialized) {
            playbackConfig->emplace_back(config);
        }
    }
    catch (...) { return false; }
    return true;
}
