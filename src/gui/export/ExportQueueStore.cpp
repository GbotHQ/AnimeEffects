#include "gui/export/ExportQueueStore.h"

#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRgba64>
#include <QSize>

#include "core/FormatVersion.h"
#include "ctrl/ProjectSaver.h"

namespace gui {
namespace exportstore {

namespace {

QString trStore(const char* aText) {
    return QCoreApplication::translate("gui::ExportQueueStore", aText);
}

QJsonObject sizeToJson(const QSize& aSize) {
    QJsonObject object;
    object.insert(QStringLiteral("w"), aSize.width());
    object.insert(QStringLiteral("h"), aSize.height());
    return object;
}

QSize sizeFromJson(const QJsonValue& aValue) {
    const QJsonObject object = aValue.toObject();
    return QSize(object.value(QStringLiteral("w")).toInt(-1),
                 object.value(QStringLiteral("h")).toInt(-1));
}

QJsonObject colorToJson(const QColor& aColor) {
    QJsonObject object;
    object.insert(QStringLiteral("valid"), aColor.isValid());
    if (aColor.isValid()) {
        const QRgba64 rgba = aColor.rgba64();
        object.insert(QStringLiteral("r"), int(rgba.red()));
        object.insert(QStringLiteral("g"), int(rgba.green()));
        object.insert(QStringLiteral("b"), int(rgba.blue()));
        object.insert(QStringLiteral("a"), int(rgba.alpha()));
    }
    return object;
}

QColor colorFromJson(const QJsonValue& aValue) {
    const QJsonObject object = aValue.toObject();
    if (!object.value(QStringLiteral("valid")).toBool()) return QColor();
    const quint16 r = quint16(object.value(QStringLiteral("r")).toInt(0) & 0xffff);
    const quint16 g = quint16(object.value(QStringLiteral("g")).toInt(0) & 0xffff);
    const quint16 b = quint16(object.value(QStringLiteral("b")).toInt(0) & 0xffff);
    const quint16 a = quint16(object.value(QStringLiteral("a")).toInt(0) & 0xffff);
    return QColor::fromRgba64(QRgba64::fromRgba64(r, g, b, a));
}

QJsonObject stringMapToJson(const QMap<QString, QString>& aMap) {
    QJsonObject object;
    for (auto it = aMap.constBegin(); it != aMap.constEnd(); ++it) {
        object.insert(it.key(), it.value());
    }
    return object;
}

QMap<QString, QString> stringMapFromJson(const QJsonValue& aValue) {
    QMap<QString, QString> map;
    const QJsonObject object = aValue.toObject();
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        map.insert(it.key(), it.value().toString());
    }
    return map;
}

QJsonArray stringListToJson(const QStringList& aList) {
    QJsonArray array;
    for (const QString& value : aList) array.append(value);
    return array;
}

QStringList stringListFromJson(const QJsonValue& aValue) {
    QStringList list;
    const QJsonArray array = aValue.toArray();
    for (const QJsonValue& value : array) list.append(value.toString());
    return list;
}

QJsonObject audioSpecToJson(const ctrl::AudioSpec& aSpec) {
    QJsonObject object;
    object.insert(QStringLiteral("codec"), aSpec.codec);
    object.insert(QStringLiteral("bitrate"), aSpec.bitrate);
    object.insert(QStringLiteral("channels"), aSpec.channels);
    object.insert(QStringLiteral("sampleRate"), aSpec.sampleRate);
    return object;
}

ctrl::AudioSpec audioSpecFromJson(const QJsonValue& aValue) {
    const QJsonObject object = aValue.toObject();
    ctrl::AudioSpec spec;
    spec.codec = object.value(QStringLiteral("codec")).toString();
    spec.bitrate = object.value(QStringLiteral("bitrate")).toInt(0);
    spec.channels = object.value(QStringLiteral("channels")).toInt(0);
    spec.sampleRate = object.value(QStringLiteral("sampleRate")).toInt(0);
    return spec;
}

QJsonObject sizeRuleToJson(const ctrl::SizeRule& aRule) {
    QJsonObject object;
    object.insert(QStringLiteral("mode"), int(aRule.mode));
    object.insert(QStringLiteral("w"), aRule.w);
    object.insert(QStringLiteral("h"), aRule.h);
    object.insert(QStringLiteral("side"), aRule.side);
    object.insert(QStringLiteral("minWidth"), aRule.minWidth);
    object.insert(QStringLiteral("minAspect"), aRule.minAspect);
    object.insert(QStringLiteral("maxAspect"), aRule.maxAspect);
    object.insert(QStringLiteral("fit"), int(aRule.fit));
    return object;
}

ctrl::SizeRule sizeRuleFromJson(const QJsonValue& aValue) {
    const QJsonObject object = aValue.toObject();
    ctrl::SizeRule rule;
    rule.mode = ctrl::SizeMode(object.value(QStringLiteral("mode")).toInt(0));
    rule.w = object.value(QStringLiteral("w")).toInt(0);
    rule.h = object.value(QStringLiteral("h")).toInt(0);
    rule.side = object.value(QStringLiteral("side")).toInt(0);
    rule.minWidth = object.value(QStringLiteral("minWidth")).toInt(0);
    rule.minAspect = object.value(QStringLiteral("minAspect")).toDouble(0.0);
    rule.maxAspect = object.value(QStringLiteral("maxAspect")).toDouble(0.0);
    rule.fit = ctrl::FitMode(object.value(QStringLiteral("fit")).toInt(0));
    return rule;
}

QJsonObject capsToJson(const ctrl::Caps& aCaps) {
    QJsonObject object;
    object.insert(QStringLiteral("maxBytes"), QString::number(aCaps.maxBytes));
    object.insert(QStringLiteral("maxDurationSec"), aCaps.maxDurationSec);
    object.insert(QStringLiteral("minDurationSec"), aCaps.minDurationSec);
    object.insert(QStringLiteral("maxFps"), aCaps.maxFps);
    object.insert(QStringLiteral("minFrames"), aCaps.minFrames);
    object.insert(QStringLiteral("maxFrames"), aCaps.maxFrames);
    return object;
}

ctrl::Caps capsFromJson(const QJsonValue& aValue) {
    const QJsonObject object = aValue.toObject();
    ctrl::Caps caps;
    caps.maxBytes = object.value(QStringLiteral("maxBytes")).toString().toLongLong();
    caps.maxDurationSec = object.value(QStringLiteral("maxDurationSec")).toDouble(0.0);
    caps.minDurationSec = object.value(QStringLiteral("minDurationSec")).toDouble(0.0);
    caps.maxFps = object.value(QStringLiteral("maxFps")).toInt(0);
    caps.minFrames = object.value(QStringLiteral("minFrames")).toInt(0);
    caps.maxFrames = object.value(QStringLiteral("maxFrames")).toInt(0);
    return caps;
}

QJsonObject targetToJson(const ctrl::ExportTarget& aTarget) {
    QJsonObject object;
    object.insert(QStringLiteral("id"), aTarget.id);
    object.insert(QStringLiteral("label"), aTarget.label);
    object.insert(QStringLiteral("icon"), aTarget.icon);
    object.insert(QStringLiteral("group"), aTarget.group);
    object.insert(QStringLiteral("popular"), aTarget.popular);
    object.insert(QStringLiteral("order"), aTarget.order);
    object.insert(QStringLiteral("family"), aTarget.family);
    object.insert(QStringLiteral("klass"), int(aTarget.klass));
    object.insert(QStringLiteral("codecs"), stringListToJson(aTarget.codecs));
    object.insert(QStringLiteral("defaultCodec"), aTarget.defaultCodec);
    object.insert(QStringLiteral("container"), aTarget.container);
    object.insert(QStringLiteral("codec"), aTarget.codec);
    object.insert(QStringLiteral("pixFmt"), aTarget.pixFmt);
    object.insert(QStringLiteral("artifact"), int(aTarget.artifact));
    object.insert(QStringLiteral("fpsIgnored"), aTarget.fpsIgnored);
    object.insert(QStringLiteral("alpha"), int(aTarget.alpha));
    object.insert(QStringLiteral("audio"), int(aTarget.audio));
    object.insert(QStringLiteral("loop"), int(aTarget.loop));
    object.insert(QStringLiteral("loopMin"), aTarget.loopMin);
    object.insert(QStringLiteral("loopMax"), aTarget.loopMax);
    object.insert(QStringLiteral("size"), sizeRuleToJson(aTarget.size));
    object.insert(QStringLiteral("caps"), capsToJson(aTarget.caps));
    object.insert(QStringLiteral("encOptions"), stringMapToJson(aTarget.encOptions));
    object.insert(QStringLiteral("muxerOptions"), stringMapToJson(aTarget.muxerOptions));
    object.insert(QStringLiteral("codecTag"), aTarget.codecTag);
    object.insert(QStringLiteral("codecTagCodec"), aTarget.codecTagCodec);
    object.insert(QStringLiteral("audioSpec"), audioSpecToJson(aTarget.audioSpec));
    object.insert(QStringLiteral("minScalePct"), aTarget.minScalePct);
    object.insert(QStringLiteral("degradeOrder"), stringListToJson(aTarget.degradeOrder));
    object.insert(QStringLiteral("note"), aTarget.note);
    object.insert(QStringLiteral("checked"), aTarget.checked);
    object.insert(QStringLiteral("source"), aTarget.source);
    object.insert(QStringLiteral("verified"), aTarget.verified);
    object.insert(QStringLiteral("curated"), aTarget.curated);
    object.insert(QStringLiteral("platform"), aTarget.platform);
    return object;
}

ctrl::ExportTarget targetFromJson(const QJsonValue& aValue) {
    const QJsonObject object = aValue.toObject();
    ctrl::ExportTarget target;
    target.id = object.value(QStringLiteral("id")).toString();
    target.label = object.value(QStringLiteral("label")).toString();
    target.icon = object.value(QStringLiteral("icon")).toString();
    target.group = object.value(QStringLiteral("group")).toString();
    target.popular = object.value(QStringLiteral("popular")).toBool(false);
    target.order = object.value(QStringLiteral("order")).toInt(0);
    target.family = object.value(QStringLiteral("family")).toString();
    target.klass = ctrl::DestClass(object.value(QStringLiteral("klass")).toInt(0));
    target.codecs = stringListFromJson(object.value(QStringLiteral("codecs")));
    target.defaultCodec = object.value(QStringLiteral("defaultCodec")).toString();
    target.container = object.value(QStringLiteral("container")).toString();
    target.codec = object.value(QStringLiteral("codec")).toString();
    target.pixFmt = object.value(QStringLiteral("pixFmt")).toString();
    target.artifact = ctrl::ArtifactKind(object.value(QStringLiteral("artifact")).toInt(0));
    target.fpsIgnored = object.value(QStringLiteral("fpsIgnored")).toBool(false);
    target.alpha = ctrl::Capability(object.value(QStringLiteral("alpha")).toInt(0));
    target.audio = ctrl::Capability(object.value(QStringLiteral("audio")).toInt(0));
    target.loop = ctrl::Capability(object.value(QStringLiteral("loop")).toInt(0));
    target.loopMin = object.value(QStringLiteral("loopMin")).toInt(0);
    target.loopMax = object.value(QStringLiteral("loopMax")).toInt(0);
    target.size = sizeRuleFromJson(object.value(QStringLiteral("size")));
    target.caps = capsFromJson(object.value(QStringLiteral("caps")));
    target.encOptions = stringMapFromJson(object.value(QStringLiteral("encOptions")));
    target.muxerOptions = stringMapFromJson(object.value(QStringLiteral("muxerOptions")));
    target.codecTag = object.value(QStringLiteral("codecTag")).toString();
    target.codecTagCodec = object.value(QStringLiteral("codecTagCodec")).toString();
    target.audioSpec = audioSpecFromJson(object.value(QStringLiteral("audioSpec")));
    target.minScalePct = object.value(QStringLiteral("minScalePct")).toInt(25);
    target.degradeOrder = stringListFromJson(object.value(QStringLiteral("degradeOrder")));
    target.note = object.value(QStringLiteral("note")).toString();
    target.checked = object.value(QStringLiteral("checked")).toString();
    target.source = object.value(QStringLiteral("source")).toString();
    target.verified = object.value(QStringLiteral("verified")).toBool(false);
    target.curated = object.value(QStringLiteral("curated")).toBool(false);
    target.platform = object.value(QStringLiteral("platform")).toString();
    return target;
}

QJsonArray selectionToJson(const ctrl::FrameSelection& aSelection) {
    QJsonArray array;
    for (const ctrl::FrameRange& range : aSelection.ranges) {
        QJsonObject object;
        object.insert(QStringLiteral("first"), range.first);
        object.insert(QStringLiteral("last"), range.last);
        array.append(object);
    }
    return array;
}

ctrl::FrameSelection selectionFromJson(const QJsonValue& aValue) {
    ctrl::FrameSelection selection;
    const QJsonArray array = aValue.toArray();
    for (const QJsonValue& value : array) {
        const QJsonObject object = value.toObject();
        ctrl::FrameRange range;
        range.first = object.value(QStringLiteral("first")).toInt(0);
        range.last = object.value(QStringLiteral("last")).toInt(0);
        selection.ranges.append(range);
    }
    return selection;
}

QJsonObject requestToJson(const ctrl::ExportRequest& aRequest) {
    QJsonObject object;
    object.insert(QStringLiteral("outputPath"), aRequest.outputPath);
    object.insert(QStringLiteral("sourceSize"), sizeToJson(aRequest.sourceSize));
    object.insert(QStringLiteral("requestedSize"), sizeToJson(aRequest.requestedSize));
    object.insert(QStringLiteral("fps"), aRequest.fps);
    object.insert(QStringLiteral("sourceFps"), aRequest.sourceFps);
    object.insert(QStringLiteral("selection"), selectionToJson(aRequest.selection));
    object.insert(QStringLiteral("imageStem"), aRequest.imageStem);
    object.insert(QStringLiteral("playhead"), aRequest.playhead);
    object.insert(QStringLiteral("codec"), aRequest.codec);
    object.insert(QStringLiteral("allowTransparency"), aRequest.allowTransparency);
    object.insert(QStringLiteral("viewportBackground"), colorToJson(aRequest.viewportBackground));
    object.insert(QStringLiteral("exportableAudioTracks"), aRequest.exportableAudioTracks);
    object.insert(QStringLiteral("mute"), aRequest.mute);
    object.insert(QStringLiteral("audioChannels"), aRequest.audioChannels);
    object.insert(QStringLiteral("audioSampleRate"), aRequest.audioSampleRate);
    object.insert(QStringLiteral("audioBitrateKbps"), aRequest.audioBitrateKbps);
    object.insert(QStringLiteral("audioChannelsOverride"), aRequest.audioChannelsOverride);
    object.insert(QStringLiteral("audioSampleRateOverride"),
                  aRequest.audioSampleRateOverride);
    object.insert(QStringLiteral("gifPalettePath"), aRequest.gifPalettePath);
    object.insert(QStringLiteral("loopCount"), aRequest.loopCount);
    object.insert(QStringLiteral("gifDither"), aRequest.gifDither);
    object.insert(QStringLiteral("gifPaletteMode"), aRequest.gifPaletteMode);
    object.insert(QStringLiteral("videoProfile"), aRequest.videoProfile);
    object.insert(QStringLiteral("videoLevel"), aRequest.videoLevel);
    object.insert(QStringLiteral("keyframeInterval"), aRequest.keyframeInterval);
    object.insert(QStringLiteral("twoPass"), aRequest.twoPass);
    object.insert(QStringLiteral("colorSpace"), aRequest.colorSpace);
    object.insert(QStringLiteral("colorRange"), aRequest.colorRange);
    object.insert(QStringLiteral("rateControl"), aRequest.rateControl);
    object.insert(QStringLiteral("videoBitrateKbps"), aRequest.videoBitrateKbps);
    object.insert(QStringLiteral("videoMaxBitrateKbps"), aRequest.videoMaxBitrateKbps);
    return object;
}

ctrl::ExportRequest requestFromJson(const QJsonValue& aValue) {
    const QJsonObject object = aValue.toObject();
    ctrl::ExportRequest request;
    request.outputPath = object.value(QStringLiteral("outputPath")).toString();
    request.sourceSize = sizeFromJson(object.value(QStringLiteral("sourceSize")));
    request.requestedSize = sizeFromJson(object.value(QStringLiteral("requestedSize")));
    request.fps = object.value(QStringLiteral("fps")).toInt(24);
    request.sourceFps = object.value(QStringLiteral("sourceFps")).toInt(0);
    request.selection = selectionFromJson(object.value(QStringLiteral("selection")));
    request.imageStem = object.value(QStringLiteral("imageStem")).toString();
    request.playhead = object.value(QStringLiteral("playhead")).toInt(0);
    request.codec = object.value(QStringLiteral("codec")).toString();
    request.allowTransparency =
        object.value(QStringLiteral("allowTransparency")).toBool(true);
    request.viewportBackground =
        colorFromJson(object.value(QStringLiteral("viewportBackground")));
    request.exportableAudioTracks =
        object.value(QStringLiteral("exportableAudioTracks")).toInt(0);
    request.mute = object.value(QStringLiteral("mute")).toBool(false);
    request.audioChannels = object.value(QStringLiteral("audioChannels")).toInt(2);
    request.audioSampleRate = object.value(QStringLiteral("audioSampleRate")).toInt(48000);
    request.audioBitrateKbps = object.value(QStringLiteral("audioBitrateKbps")).toInt(0);
    request.audioChannelsOverride =
        object.value(QStringLiteral("audioChannelsOverride")).toInt(0);
    request.audioSampleRateOverride =
        object.value(QStringLiteral("audioSampleRateOverride")).toInt(0);
    request.gifPalettePath = object.value(QStringLiteral("gifPalettePath")).toString();
    request.loopCount = object.contains(QStringLiteral("loopCount"))
                            ? object.value(QStringLiteral("loopCount")).toInt(0)
                            : object.value(QStringLiteral("gifLoop")).toInt(0);
    request.gifDither = object.value(QStringLiteral("gifDither")).toInt(1);
    request.gifPaletteMode = object.value(QStringLiteral("gifPaletteMode")).toInt(0);
    request.videoProfile = object.value(QStringLiteral("videoProfile")).toInt(0);
    request.videoLevel = object.value(QStringLiteral("videoLevel")).toInt(0);
    request.keyframeInterval = object.value(QStringLiteral("keyframeInterval")).toInt(0);
    request.twoPass = object.value(QStringLiteral("twoPass")).toBool(false);
    request.colorSpace = object.value(QStringLiteral("colorSpace")).toInt(0);
    request.colorRange = object.value(QStringLiteral("colorRange")).toInt(0);
    request.rateControl = object.value(QStringLiteral("rateControl")).toInt(0);
    request.videoBitrateKbps = object.value(QStringLiteral("videoBitrateKbps")).toInt(0);
    request.videoMaxBitrateKbps =
        object.value(QStringLiteral("videoMaxBitrateKbps")).toInt(0);
    return request;
}

QJsonObject outputToJson(const ctrl::exporting::OutputSpec& aOutput) {
    QJsonObject object;
    object.insert(QStringLiteral("path"), aOutput.path);
    object.insert(QStringLiteral("imageStem"), aOutput.imageStem);
    object.insert(QStringLiteral("overwrite"), int(aOutput.overwrite));
    object.insert(QStringLiteral("verify"), aOutput.verify);
    object.insert(QStringLiteral("startNumber"), aOutput.startNumber);
    object.insert(QStringLiteral("digits"), aOutput.digits);
    object.insert(QStringLiteral("capture"), int(aOutput.capture));
    object.insert(QStringLiteral("imageQuality"), aOutput.imageQuality);
    return object;
}

ctrl::exporting::OutputSpec outputFromJson(const QJsonValue& aValue) {
    const QJsonObject object = aValue.toObject();
    ctrl::exporting::OutputSpec output;
    output.path = object.value(QStringLiteral("path")).toString();
    output.imageStem = object.value(QStringLiteral("imageStem")).toString();
    output.overwrite = ctrl::exporting::OverwritePolicy(
        object.value(QStringLiteral("overwrite")).toInt(0));
    output.verify = object.value(QStringLiteral("verify")).toBool(true);
    output.startNumber = object.value(QStringLiteral("startNumber")).toInt(1);
    output.digits = object.value(QStringLiteral("digits")).toInt(4);
    output.capture = ctrl::exporting::CapturePolicy(
        object.value(QStringLiteral("capture")).toInt(0));
    output.imageQuality = object.value(QStringLiteral("imageQuality")).toInt(-1);
    return output;
}

} // namespace

QJsonObject specToJson(const ctrl::exporting::ExportSpec& aSpec) {
    QJsonObject object;
    object.insert(QStringLiteral("target"), targetToJson(aSpec.target));
    object.insert(QStringLiteral("manualContainer"), aSpec.manualContainer);
    object.insert(QStringLiteral("manualCodec"), aSpec.manualCodec);
    object.insert(QStringLiteral("manualPixFmt"), aSpec.manualPixFmt);
    object.insert(QStringLiteral("manualEncOptions"),
                  stringMapToJson(aSpec.manualEncOptions));
    object.insert(QStringLiteral("manualCodecTag"), aSpec.manualCodecTag);
    object.insert(QStringLiteral("manualAudioSpec"), audioSpecToJson(aSpec.manualAudioSpec));
    object.insert(QStringLiteral("manualBitrateKbps"), aSpec.manualBitrateKbps);
    object.insert(QStringLiteral("request"), requestToJson(aSpec.request));
    object.insert(QStringLiteral("quality"), int(aSpec.quality));
    object.insert(QStringLiteral("output"), outputToJson(aSpec.output));
    object.insert(QStringLiteral("mute"), aSpec.mute);
    object.insert(QStringLiteral("sizeCapBytes"), QString::number(aSpec.sizeCapBytes));
    object.insert(QStringLiteral("fitUnderLimit"), aSpec.fitUnderLimit);
    object.insert(QStringLiteral("fitQuality"), aSpec.fitQuality);
    object.insert(QStringLiteral("fitScale"), aSpec.fitScale);
    object.insert(QStringLiteral("fitFrames"), aSpec.fitFrames);
    object.insert(QStringLiteral("logPath"), aSpec.logPath);
    return object;
}

bool specFromJson(const QJsonObject& aObject, ctrl::exporting::ExportSpec& aSpec,
                  QString* oError) {
    if (!aObject.contains(QStringLiteral("target"))
        || !aObject.contains(QStringLiteral("request"))
        || !aObject.contains(QStringLiteral("output"))) {
        if (oError) *oError = trStore("The queued export settings are malformed.");
        return false;
    }
    ctrl::exporting::ExportSpec spec;
    spec.target = targetFromJson(aObject.value(QStringLiteral("target")));
    spec.manualContainer = aObject.value(QStringLiteral("manualContainer")).toString();
    spec.manualCodec = aObject.value(QStringLiteral("manualCodec")).toString();
    spec.manualPixFmt = aObject.value(QStringLiteral("manualPixFmt")).toString();
    spec.manualEncOptions =
        stringMapFromJson(aObject.value(QStringLiteral("manualEncOptions")));
    spec.manualCodecTag = aObject.value(QStringLiteral("manualCodecTag")).toString();
    spec.manualAudioSpec = audioSpecFromJson(aObject.value(QStringLiteral("manualAudioSpec")));
    spec.manualBitrateKbps = aObject.value(QStringLiteral("manualBitrateKbps")).toInt(0);
    spec.request = requestFromJson(aObject.value(QStringLiteral("request")));
    spec.quality = ctrl::QualityBucket(aObject.value(QStringLiteral("quality")).toInt(1));
    spec.output = outputFromJson(aObject.value(QStringLiteral("output")));
    spec.mute = aObject.value(QStringLiteral("mute")).toBool(false);
    bool capOk = true;
    const QString capText = aObject.value(QStringLiteral("sizeCapBytes")).toString();
    const qint64 cap = capText.toLongLong(&capOk);
    spec.sizeCapBytes = capOk ? cap : 0;
    // Queued before the fit options were persisted: keep the engine defaults
    // (quality may fit, composition and timing may not).
    spec.fitUnderLimit = aObject.value(QStringLiteral("fitUnderLimit")).toBool(true);
    spec.fitQuality = aObject.value(QStringLiteral("fitQuality")).toBool(true);
    spec.fitScale = aObject.value(QStringLiteral("fitScale")).toBool(false);
    spec.fitFrames = aObject.value(QStringLiteral("fitFrames")).toBool(false);
    spec.logPath = aObject.value(QStringLiteral("logPath")).toString();
    aSpec = spec;
    return true;
}

QJsonArray tracksToJson(const QVector<media::AudioMixer::Track>& aTracks) {
    QJsonArray array;
    for (const media::AudioMixer::Track& track : aTracks) {
        QJsonObject object;
        object.insert(QStringLiteral("path"), track.path);
        object.insert(QStringLiteral("startFrame"), track.startFrame);
        object.insert(QStringLiteral("endFrame"), track.endFrame);
        // Decimal text keeps every float bit across a JSON double round trip.
        object.insert(QStringLiteral("volume"),
                      QString::number(double(track.volume), 'g', 17));
        object.insert(QStringLiteral("enabled"), track.enabled);
        array.append(object);
    }
    return array;
}

bool tracksFromJson(const QJsonArray& aArray, QVector<media::AudioMixer::Track>& aTracks,
                    QString* oError) {
    QVector<media::AudioMixer::Track> tracks;
    tracks.reserve(aArray.size());
    for (const QJsonValue& value : aArray) {
        if (!value.isObject()) {
            if (oError) *oError = trStore("The queued audio tracks are malformed.");
            return false;
        }
        const QJsonObject object = value.toObject();
        media::AudioMixer::Track track;
        track.path = object.value(QStringLiteral("path")).toString();
        track.startFrame = object.value(QStringLiteral("startFrame")).toInt(0);
        track.endFrame = object.value(QStringLiteral("endFrame")).toInt(0);
        bool volumeOk = true;
        const double volume =
            object.value(QStringLiteral("volume")).toString().toDouble(&volumeOk);
        track.volume = volumeOk ? float(volume) : 1.0f;
        track.enabled = object.value(QStringLiteral("enabled")).toBool(true);
        tracks.append(track);
    }
    aTracks = tracks;
    return true;
}

bool saveProjectSnapshot(const QString& aPath, const core::Project& aProject,
                         QString* oError) {
    if (aPath.isEmpty()) {
        if (oError) *oError = trStore("The export snapshot path is empty.");
        return false;
    }
    const QFileInfo info(aPath);
    const QString directory = info.absolutePath();
    if (!directory.isEmpty() && !QDir().mkpath(directory)) {
        if (oError) *oError = trStore("The export snapshot folder could not be created.");
        return false;
    }
    const QString tempPath = aPath + QStringLiteral(".tmp");
    QFile::remove(tempPath);
    ctrl::ProjectSaver saver;
    if (!saver.save(tempPath, aProject, QImage())) {
        QFile::remove(tempPath);
        if (oError) {
            const QString detail = saver.log();
            *oError = detail.isEmpty()
                          ? trStore("The export snapshot could not be saved.")
                          : trStore("The export snapshot could not be saved. (%1)").arg(detail);
        }
        return false;
    }
    if (!QFileInfo::exists(tempPath)) {
        if (oError) *oError = trStore("The export snapshot was not written.");
        return false;
    }
    if (QFile::exists(aPath)) QFile::remove(aPath);
    if (!QFile::rename(tempPath, aPath)) {
        QFile::remove(tempPath);
        if (oError) *oError = trStore("The export snapshot could not be finalized.");
        return false;
    }
    return true;
}

bool validateProjectSnapshot(const QString& aPath, QString* oError) {
    QFile file(aPath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (oError) *oError = trStore("The export's document snapshot is missing.");
        return false;
    }
    const QByteArray header = file.read(36);
    if (header.size() < 36 || header.left(6) != QByteArrayLiteral("ANIMFX")
        || uchar(header.at(6)) != 0xff || uchar(header.at(7)) != 0x00) {
        if (oError) *oError = trStore("The export's document snapshot is damaged.");
        return false;
    }
    auto readUInt32 = [&header](int aOffset) {
        const uchar* p = reinterpret_cast<const uchar*>(header.constData() + aOffset);
        return quint32(p[0]) | (quint32(p[1]) << 8) | (quint32(p[2]) << 16)
               | (quint32(p[3]) << 24);
    };
    const quint32 major = readUInt32(8);
    const quint32 minor = readUInt32(12);
    if (major < AE_PROJECT_FORMAT_OLDEST_MAJOR_VERSION
        || (major == AE_PROJECT_FORMAT_OLDEST_MAJOR_VERSION
            && minor < AE_PROJECT_FORMAT_OLDEST_MINOR_VERSION)
        || major > AE_PROJECT_FORMAT_MAJOR_VERSION
        || (major == AE_PROJECT_FORMAT_MAJOR_VERSION
            && minor > AE_PROJECT_FORMAT_MINOR_VERSION)) {
        if (oError) *oError = trStore("The export's document snapshot has an unsupported version.");
        return false;
    }
    return true;
}

} // namespace exportstore
} // namespace gui
