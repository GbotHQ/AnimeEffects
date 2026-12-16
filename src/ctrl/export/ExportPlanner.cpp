#include "ctrl/export/ExportPlanner.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QtGlobal>

#include <algorithm>

#include "ctrl/export/EncoderOptions.h"
#include "media/FFmpegHelpers.h"

namespace ctrl {
namespace exporting {
namespace {

// The container names libav uses that are not the extension a file carries.
QString extensionForContainer(const QString& aContainer) {
    const QString c = aContainer.toLower();
    if (c == QLatin1String("matroska") || c == QLatin1String("mkv")) return QStringLiteral("mkv");
    if (c == QLatin1String("quicktime")) return QStringLiteral("mov");
    return c;
}

} // namespace

ctrl::ExportTarget ExportPlanner::customTarget(const ExportSpec& aSpec) {
    ctrl::ExportTarget target;
    target.id = QStringLiteral("custom");
    target.label = tr("Custom format");
    target.group = QStringLiteral("custom");
    target.family = QStringLiteral("file");
    target.klass = ctrl::DestClass::Direct;
    target.size.mode = ctrl::SizeMode::Free;
    // A synthetic row makes no third-party claim, so there is nothing for the
    // table's UNVERIFIED warning to qualify. Printing it over the user's own
    // format was noise, not honesty.
    target.verified = true;

    const QString container = aSpec.manualContainer;
    if (container.startsWith(QLatin1String("image/"))) {
        // A numbered image sequence. The prefix is the form's own marker that
        // Qt's image writers own this artifact; the suffix after it is the
        // image format planExport hands to them.
        target.artifact = ctrl::ArtifactKind::Sequence;
        target.container = container.mid(int(qstrlen("image/")));
        if (target.container.isEmpty()) target.container = QStringLiteral("png");
        const QString suffix = target.container.toLower();
        target.alpha = (suffix == QLatin1String("jpg") || suffix == QLatin1String("jpeg"))
                           ? ctrl::Capability::Forbidden
                           : ctrl::Capability::Choice;
        target.audio = ctrl::Capability::Forbidden;
        target.loop = ctrl::Capability::Forbidden;
        return target;
    }

    target.artifact = ctrl::ArtifactKind::Video;
    target.container = container.isEmpty() ? QStringLiteral("mp4") : container;
    target.alpha = ctrl::Capability::Choice;
    target.audio = ctrl::Capability::DefaultOn;
    target.curated = true;
    // Only the animated image containers carry a loop field; every other custom
    // container has loop metadata nowhere to write, so the control is hidden.
    target.loop = (target.container.compare(QLatin1String("gif"), Qt::CaseInsensitive) == 0
                   || target.container.compare(QLatin1String("apng"), Qt::CaseInsensitive) == 0
                   || target.container.compare(QLatin1String("webp"), Qt::CaseInsensitive) == 0)
                      ? ctrl::Capability::Choice
                      : ctrl::Capability::Forbidden;
    target.pixFmt = aSpec.manualPixFmt.isEmpty()
                        ? (aSpec.request.allowTransparency ? QString() : QStringLiteral("yuv420p"))
                        : aSpec.manualPixFmt;
    target.encOptions = aSpec.manualEncOptions;
    target.codecTag = aSpec.manualCodecTag;
    target.audioSpec = aSpec.manualAudioSpec;

    if (target.container.compare(QLatin1String("gif"), Qt::CaseInsensitive) == 0) {
        // GIF is media::GifEncoder's artifact; planExport's own special case
        // keys off the container, and the accepted list has one entry.
        target.codecs = QStringList{QStringLiteral("gif")};
        target.defaultCodec = QStringLiteral("gif");
        target.codec = QStringLiteral("gif");
        return target;
    }

    // The formats this build can actually produce into this container, one
    // encoder each, in the build's own preference order. The accepted list is
    // therefore the truth about THIS machine, which is what manual mode means:
    // the user is choosing among what exists, not among what a schema lists.
    QStringList formats;
    for (const media::ffmpeg::CodecOption& c : media::ffmpeg::usableCodecsForContainer(target.container)) {
        const QString key = ctrl::formatKeyForEncoder(c.encoder);
        if (key.isEmpty() || formats.contains(key)) continue;
        formats.append(key);
    }
    target.codecs = formats;
    if (!formats.isEmpty()) target.defaultCodec = formats.first();

    if (!aSpec.manualCodec.isEmpty()) {
        const QString key = ctrl::formatKeyForEncoder(aSpec.manualCodec);
        if (!key.isEmpty() && !target.codecs.contains(key)) target.codecs.append(key);
        target.codec = aSpec.manualCodec;
        if (target.defaultCodec.isEmpty()) target.defaultCodec = key;
    }
    return target;
}

ctrl::ExportTarget ExportPlanner::resolveTarget(const ExportSpec& aSpec, QString* aError) {
    if (aSpec.target.id.isEmpty()) return customTarget(aSpec);
    if (!aSpec.target.label.isEmpty()) return aSpec.target;

    // A caller may carry only the id (the quick-export path). The table is the
    // authority for everything else.
    const ctrl::ExportTarget row =
        ctrl::ExportTargets::find(ctrl::ExportTargets::load(), aSpec.target.id);
    if (row.id.isEmpty()) {
        if (aError) {
            *aError = tr("Unknown export destination: %1").arg(aSpec.target.id);
        }
        return ctrl::ExportTarget();
    }
    return row;
}

void ExportPlanner::applyManualOverrides(const ExportSpec& aSpec, ctrl::ExportPlan* aPlan) {
    if (!aPlan) return;
    // The form's custom target carries an EMPTY id; the resolver's synthetic row
    // carries "custom". Both are custom. The old test only recognised the second,
    // so every manual override the form produced was silently dropped.
    const bool custom =
        aSpec.target.id.isEmpty() || aSpec.target.id == QLatin1String("custom");
    const ctrl::QualityControl control = ctrl::qualityControlForCodec(aPlan->config.codec);

    // RATE CONTROL is exclusive with the quality knob: a CRF written beside a
    // target bitrate is a different file than the one the UI showed (libx264
    // prefers CRF when both are set). The form clears its own override in bitrate
    // mode; an API caller gets the same rule here. The PLAN's own mode is the
    // authority: it already knows whether the encoder has a rate at all, so an
    // intra-only codec (APNG, ProRes, FFV1) cannot receive a rate it ignores.
    const bool bitrateMode = aPlan->bitrateMode;
    if (custom) {
        for (auto it = aSpec.manualEncOptions.cbegin(); it != aSpec.manualEncOptions.cend();
             ++it) {
            if (bitrateMode && it.key() == control.option) continue;
            aPlan->config.encOptions.insert(it.key(), it.value());
        }
        // The rate belongs to BITRATE mode. Writing a remembered rate beside a
        // quality setting is a contradictory instruction (libx264 prefers the
        // CRF) and it made the summary project a size for a CRF export - the one
        // number the panel deliberately does not invent. The form keeps the
        // typed rate so switching back restores it; the plan must not.
        if (bitrateMode && aSpec.manualBitrateKbps > 0) {
            aPlan->config.bitrate = aSpec.manualBitrateKbps * 1000;
        }
        if (!aSpec.manualCodecTag.isEmpty()) {
            aPlan->config.codecTag = aSpec.manualCodecTag;
        }
        return;
    }

    // A FIXED destination still honours the codec's own Advanced control. The
    // UI offers the CRF/quality field exactly where this codec has a knob, and
    // the bitrate field exactly where it has none (ExportFormModel's
    // rebuildArtifactRows); both were visible but inert before this. Structural
    // facts (container, codec, size) remain the destination's: only the codec's
    // own quality number can be overridden here.
    if (!bitrateMode) {
        const QString value = aSpec.manualEncOptions.value(control.option);
        if (!value.isEmpty()) {
            aPlan->config.encOptions.insert(control.option, value);
        }
    } else if (aSpec.manualBitrateKbps > 0) {
        aPlan->config.bitrate = aSpec.manualBitrateKbps * 1000;
    }
}

void ExportPlanner::applyEncoderControls(const ctrl::ExportRequest& aRequest,
                                         ctrl::ExportPlan* aPlan) {
    if (!aPlan || !aPlan->ok()) return;
    // The controls are VIDEO-encoder facts. A still, a sequence and a GIF have
    // no encoder options to speak of, and a stale value must not turn into an
    // error on those artifacts.
    if (aPlan->artifact != ctrl::ArtifactKind::Video || aPlan->gifPath) return;

    const QString codec = aPlan->config.codec;
    if (codec.isEmpty()) return;

    // A keyframe interval is a generic AVCodecContext field for codecs with
    // inter-frame prediction; 0 = Auto (libav's own 12). An intra-only codec
    // (APNG, WebP, FFV1, ProRes) has nothing for it to mean.
    aPlan->config.gopSize = ctrl::exporting::encoderIsIntraOnly(codec)
                               ? 0
                               : std::clamp(aRequest.keyframeInterval, 0, 10000);
    aPlan->config.pass = 0;
    aPlan->config.statsPath.clear();

    if (aRequest.videoProfile != 0) {
        if (!encoderHasProfile(codec)) {
            aPlan->notes << tr("The selected profile was not applied: %1 does not expose one.")
                                .arg(codec);
        } else {
            QString error;
            if (!applyProfile(codec, aRequest.videoProfile, aPlan->config.encOptions, &error)) {
                aPlan->error = error;
                aPlan->errorField = QStringLiteral("advanced.profile");
                return;
            }
            aPlan->config.profile = aRequest.videoProfile;
        }
    }

    if (aRequest.videoLevel != 0) {
        if (!encoderHasLevel(codec)) {
            aPlan->notes << tr("The selected level was not applied: %1 does not expose one.")
                                .arg(codec);
        } else {
            QString error;
            if (!applyLevel(codec, aRequest.videoLevel, aPlan->config.encOptions, &error)) {
                aPlan->error = error;
                aPlan->errorField = QStringLiteral("advanced.level");
                return;
            }
            aPlan->config.level = aRequest.videoLevel;
        }
    }

    // A CEILING for a quality encode (VBV). Offered only for the encoders whose
    // mapping is verified; a stale value elsewhere is named, not written as an
    // option nobody reads.
    aPlan->config.maxBitrate = 0;
    if (aRequest.videoMaxBitrateKbps > 0 && !aPlan->bitrateMode) {
        if (encoderSupportsMaxBitrate(codec)) {
            aPlan->config.maxBitrate = aRequest.videoMaxBitrateKbps * 1000;
        } else {
            aPlan->notes << tr("The maximum bitrate was not applied: %1 does not honour a "
                               "VBV ceiling here.")
                                .arg(codec);
        }
    }

    if (aRequest.colorSpace != 0 || aRequest.colorRange != 0) {
        if (!encoderHasColorDescription(codec)) {
            // Stale rather than invalid: the rows are hidden for this codec. Say
            // it once, in the summary, instead of failing a control the user
            // cannot see.
            aPlan->notes << tr("Colour space and range were not applied: %1 does not write "
                               "colour metadata here.")
                                .arg(codec);
        } else {
            aPlan->config.colorSpace = std::clamp(aRequest.colorSpace, 0, 2);
            aPlan->config.colorRange = std::clamp(aRequest.colorRange, 0, 2);
        }
    }

    // Two-pass is a real second encode, so it is scheduled only where the codec's
    // statistics plumbing is verified AND there is a rate to distribute. A
    // missing rate was already reported by planExport's rate-control block; do
    // not repeat it.
    aPlan->twoPass = false;
    if (aRequest.twoPass && aPlan->bitrateMode && aPlan->config.bitrate > 0) {
        if (encoderHasTwoPass(codec)) {
            aPlan->twoPass = true;
        } else {
            aPlan->notes << tr("Two-pass was not applied: %1 does not support it here.")
                                .arg(codec);
        }
    }
}

namespace {

// A FORMAT OVERRIDE on a named destination. The destination is a preset: its
// size rule, caps, capability classes and notes remain, but the user's format
// replaces its container. The artifact CLASS is preserved (a still stays a
// still, a video stays a video); a video destination cannot be turned into a
// numbered sequence, which would change the shape of the handover rather than
// its format.
bool applyFormatOverride(ctrl::ExportTarget& aTarget, const QString& aContainer,
                         const ctrl::exporting::ExportSpec& aSpec) {
    if (aContainer.isEmpty()) return false;

    if (aTarget.artifact == ctrl::ArtifactKind::Still
        || aTarget.artifact == ctrl::ArtifactKind::Sequence) {
        if (!aContainer.startsWith(QLatin1String("image/"))) return false;
        const QString suffix = aContainer.mid(int(qstrlen("image/"))).toLower();
        if (suffix.isEmpty()) return false;
        aTarget.container = suffix;
        aTarget.alpha = (suffix == QLatin1String("jpg") || suffix == QLatin1String("jpeg"))
                            ? ctrl::Capability::Forbidden
                            : ctrl::Capability::Choice;
        aTarget.audio = ctrl::Capability::Forbidden;
        aTarget.loop = ctrl::Capability::Forbidden;
        aTarget.audioSpec = ctrl::AudioSpec();
        aTarget.codecs.clear();
        aTarget.defaultCodec.clear();
        aTarget.codec.clear();
        return true;
    }

    if (aTarget.artifact != ctrl::ArtifactKind::Video) return false;
    if (aContainer.startsWith(QLatin1String("image/"))) return false;

    aTarget.container = aContainer;
    aTarget.pixFmt = aSpec.request.allowTransparency ? QString() : QStringLiteral("yuv420p");
    aTarget.encOptions.clear();
    // Muxer options and loop bounds are facts about the destination's OWN
    // container (Instagram's movflags, LINE's 1-4 loops). Carrying them into a
    // different container would either leak an unknown muxer option or force a
    // contract that no longer applies.
    aTarget.muxerOptions.clear();
    aTarget.loopMin = 0;
    aTarget.loopMax = 0;
    aTarget.loop = (aContainer.compare(QLatin1String("gif"), Qt::CaseInsensitive) == 0
                    || aContainer.compare(QLatin1String("apng"), Qt::CaseInsensitive) == 0
                    || aContainer.compare(QLatin1String("webp"), Qt::CaseInsensitive) == 0)
                       ? ctrl::Capability::Choice
                       : ctrl::Capability::Forbidden;
    aTarget.codecTag.clear();
    aTarget.codecs.clear();
    aTarget.defaultCodec.clear();
    aTarget.codec.clear();
    // The destination's <audio> spec is written for its OWN container. Once the
    // container changes, its pinned codec must not survive: MP4/AAC overridden to
    // WebM would try to mux AAC into WebM, and WebM/Opus overridden to MP4 kept a
    // codec the destination's contract never asked for. Re-derive the codec from
    // the new container (an empty codec means planExport derives it), and drop
    // audio altogether for containers that cannot carry a soundtrack.
    if (!media::ffmpeg::containerCarriesAudio(aContainer)
        || ctrl::audioCodecForContainer(aContainer).isEmpty()) {
        // Either the container cannot carry audio at all, or this exporter has
        // no audio codec mapping for it (AVI). Do not leave the form saying
        // "Include sound" while planExport silently drops the stream for lack of
        // a codec.
        aTarget.audio = ctrl::Capability::Forbidden;
        aTarget.audioSpec = ctrl::AudioSpec();
    } else {
        aTarget.audioSpec.codec.clear();
    }
    if (aContainer.compare(QLatin1String("gif"), Qt::CaseInsensitive) == 0) {
        aTarget.codecs = QStringList{QStringLiteral("gif")};
        aTarget.defaultCodec = QStringLiteral("gif");
        return true;
    }
    QStringList formats;
    for (const media::ffmpeg::CodecOption& c :
         media::ffmpeg::usableCodecsForContainer(aContainer)) {
        const QString key = ctrl::formatKeyForEncoder(c.encoder);
        if (key.isEmpty() || formats.contains(key)) continue;
        formats.append(key);
    }
    if (formats.isEmpty()) return false;
    aTarget.codecs = formats;
    aTarget.defaultCodec = formats.first();
    return true;
}

} // namespace

ctrl::ExportPlan ExportPlanner::planFor(const ProjectFacts& aFacts, ExportSpec* aSpec) {
    ctrl::ExportPlan plan;
    if (!aSpec) {
        plan.error = tr("No export spec.");
        return plan;
    }
    ExportSpec& spec = *aSpec;
    ctrl::ExportRequest& request = spec.request;

    // The project is authoritative about the art, never about the output.
    request.sourceSize = aFacts.imageSize;
    request.sourceFps = aFacts.fps > 0 ? aFacts.fps : 24;
    if (request.fps <= 0) request.fps = request.sourceFps;
    request.mute = spec.mute;
    if (aFacts.frameRange.min() <= aFacts.frameRange.max()) {
        request.playhead =
            std::clamp(request.playhead, aFacts.frameRange.min(), aFacts.frameRange.max());
    }

    QString targetError;
    ctrl::ExportTarget target = resolveTarget(spec, &targetError);
    if (target.id.isEmpty()) {
        plan.error = targetError.isEmpty() ? tr("No export destination.") : targetError;
        return plan;
    }

    // A named destination's Advanced format override. The destination's own
    // format is the default; the user may choose another compatible one, and the
    // summary says the destination's contract no longer holds.
    bool formatOverridden = false;
    QString formatExpected;
    const QString requested = spec.manualContainer;
    if (!spec.target.id.isEmpty() && !requested.isEmpty()
        && requested != target.container
        && requested != QStringLiteral("image/") + target.container) {
        formatExpected = target.container;
        if (!applyFormatOverride(target, requested, spec)) {
            plan.error = tr("%1 cannot write %2.")
                             .arg(target.label, requested);
            return plan;
        }
        formatOverridden = true;
    }

    plan = ctrl::planExport(target, request, spec.quality);
    plan.imageQuality = spec.output.imageQuality;
    applyManualOverrides(spec, &plan);
    applyEncoderControls(request, &plan);
    plan.formatOverridden = formatOverridden;
    plan.formatExpected = formatExpected;
    return plan;
}

bool ExportPlanner::prepare(const ProjectFacts& aFacts, ExportSpec* aSpec,
                            ctrl::ExportPlan* aPlan, ExportError* aError) {
    if (!aSpec || !aPlan) {
        if (aError) *aError = ExportError{ExportError::Internal, tr("No export spec."), QString()};
        return false;
    }
    if (!aFacts.imageSize.isValid() || aFacts.imageSize.isEmpty()) {
        if (aError) {
            *aError = ExportError{ExportError::InvalidSpec,
                                  tr("The project has no frame size."), QString()};
        }
        return false;
    }

    ExportSpec& spec = *aSpec;

    // A still exports the frame on screen and ignores the range; every other
    // artifact needs one. The range is clamped to the project by planFor, so a
    // spec may carry frame numbers the document no longer has.
    QString targetError;
    const ctrl::ExportTarget target = resolveTarget(spec, &targetError);
    if (target.id.isEmpty()) {
        if (aError) {
            *aError = ExportError{
                ExportError::InvalidSpec,
                targetError.isEmpty() ? tr("No export destination.") : targetError, QString()};
        }
        return false;
    }
    if (target.artifact != ctrl::ArtifactKind::Still && spec.request.selection.isEmpty()) {
        if (aError) {
            *aError = ExportError{ExportError::InvalidSpec,
                                  tr("No frames selected for export."), QString()};
        }
        return false;
    }

    const ctrl::ExportPlan plan = planFor(aFacts, aSpec);
    if (!plan.ok()) {
        if (aError) {
            *aError = ExportError{ExportError::InvalidSpec, plan.error, QString()};
        }
        return false;
    }
    *aPlan = plan;
    return true;
}

QString ExportPlanner::artifactExtension(const ctrl::ExportPlan& aPlan) {
    if (aPlan.artifact != ctrl::ArtifactKind::Video) {
        return aPlan.imageSuffix.isEmpty() ? QStringLiteral("png") : aPlan.imageSuffix;
    }
    if (aPlan.gifPath) return QStringLiteral("gif");
    return extensionForContainer(aPlan.config.container);
}

} // namespace exporting
} // namespace ctrl
