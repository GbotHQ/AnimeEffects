#include "gui/export/ExportSummary.h"

#include <QCoreApplication>

#include <algorithm>
#include <cmath>

#include "ctrl/export/ExportTypes.h"

namespace gui {

namespace {

// Every string is a full QCoreApplication::translate call with the context
// spelled out: lupdate extracts the calls it can SEE and does not expand a
// helper, so a helper would make the strings invisible to translators while the
// catalogs looked complete. (ExportTarget.cpp's parser documents the same trap.)
// The same measurement, in the unit a person reads. The table's caps are bytes,
// so KB below a megabyte, MB below a gigabyte, GB above.
QString bitrateText(qint64 aBitsPerSecond) {
    if (aBitsPerSecond >= 1000000) {
        return QCoreApplication::translate("gui::ExportSummary", "%1 Mbps")
            .arg(double(aBitsPerSecond) / 1000000.0, 0, 'g', 3);
    }
    return QCoreApplication::translate("gui::ExportSummary", "%1 kbps")
        .arg(double(aBitsPerSecond) / 1000.0, 0, 'g', 3);
}

QString sizeText(qint64 aBytes) {
    if (aBytes >= 1024LL * 1024 * 1024) {
        return QCoreApplication::translate("gui::ExportSummary", "%1 GB")
            .arg(QString::number(aBytes / (1024.0 * 1024 * 1024), 'g', 3));
    }
    if (aBytes >= 1024LL * 1024) {
        return QCoreApplication::translate("gui::ExportSummary", "%1 MB")
            .arg(QString::number(aBytes / (1024.0 * 1024), 'g', 3));
    }
    return QCoreApplication::translate("gui::ExportSummary", "%1 KB").arg(aBytes / 1024);
}

QString durationText(double aSeconds) {
    // One decimal is the resolution a person reads a clip length at; a
    // three-hour archive is not this audience. A one-frame 24 fps clip is
    // 0.04 s, which one decimal would round to the false "0.0 s".
    if (aSeconds > 0.0 && aSeconds < 0.05) {
        return QCoreApplication::translate("gui::ExportSummary", "<0.1 s");
    }
    if (aSeconds >= 3600.0) {
        return QCoreApplication::translate("gui::ExportSummary", "%1 h")
            .arg(QString::number(aSeconds / 3600.0, 'f', 1));
    }
    if (aSeconds >= 60.0) {
        return QCoreApplication::translate("gui::ExportSummary", "%1 min")
            .arg(QString::number(aSeconds / 60.0, 'f', 1));
    }
    return QCoreApplication::translate("gui::ExportSummary", "%1 s")
        .arg(QString::number(aSeconds, 'f', 1));
}

// What KIND of file this is, in the words of the deliverable rather than of the
// encoder. "MP4 video" is a fact the user can act on; "H.264 · MP4" is the
// encoder's name leaking onto the base view (review D16).
QString artifactText(const ctrl::ExportPlan& aPlan) {
    const QString suffix = aPlan.imageSuffix.toUpper();
    if (aPlan.artifact == ctrl::ArtifactKind::Still) {
        return QCoreApplication::translate("gui::ExportSummary", "%1 image").arg(suffix);
    }
    if (aPlan.artifact == ctrl::ArtifactKind::Sequence) {
        return QCoreApplication::translate("gui::ExportSummary", "%1 sequence").arg(suffix);
    }
    if (aPlan.gifPath) return QCoreApplication::translate("gui::ExportSummary", "GIF animation");
    const QString container = aPlan.target.container.isEmpty() ? aPlan.config.container
                                                               : aPlan.target.container;
    return QCoreApplication::translate("gui::ExportSummary", "%1 video")
        .arg(ctrl::containerDisplayName(container));
}

} // namespace

ExportSummary buildExportSummary(const ctrl::ExportPlan& aPlan, const ctrl::ExportTarget& aTarget,
                                 const ctrl::ExportRequest& aRequest, int aSourceFps,
                                 qint64 aSizeCap, bool aFitUnderLimit, bool aFitQuality,
                                 bool aFitScale, bool aFitFrames) {
    ExportSummary out;
    if (!aPlan.ok()) {
        out.warnings << QCoreApplication::translate("gui::ExportSummary",
                                                    "This destination cannot be exported: %1")
                            .arg(aPlan.error);
        return out;
    }

    const int sourceFps = aSourceFps > 0 ? aSourceFps : 24;
    const int outputFps = aPlan.fps > 0 ? aPlan.fps : sourceFps;
    const int selected = aPlan.frames();
    const int outputFrames =
        aPlan.artifact == ctrl::ArtifactKind::Video
            ? ctrl::exporting::resampledFrameCountFor(selected, sourceFps, outputFps)
            : selected;

    double seconds = 0.0;
    if (aPlan.artifact == ctrl::ArtifactKind::Still) {
        seconds = 0.0;
    } else {
        seconds = double(selected) / double(sourceFps);
    }

    out.artifactText = artifactText(aPlan);
    out.sizeText = QCoreApplication::translate("gui::ExportSummary", "%1 × %2")
                       .arg(aPlan.size.width())
                       .arg(aPlan.size.height());
    if (aPlan.artifact != ctrl::ArtifactKind::Still && !aTarget.fpsIgnored) {
        out.fpsText = QCoreApplication::translate("gui::ExportSummary", "%1 fps").arg(outputFps);
    }

    if (aPlan.artifact == ctrl::ArtifactKind::Still) {
        // One image has no duration and no frame count: the file is the frame on
        // the timeline, and saying "1 frame" would describe a timeline it does
        // not carry.
    } else if (aTarget.fpsIgnored) {
        // The timing is authored elsewhere, so the count is the fact that matters
        // and a duration would be a claim about playback this file does not make.
        out.framesText = QCoreApplication::translate("gui::ExportSummary", "%n frame(s)", nullptr, outputFrames);
    } else {
        out.durationText = durationText(seconds);
        out.framesText = QCoreApplication::translate("gui::ExportSummary", "%n frame(s)", nullptr, outputFrames);
    }

    // ---- the destination's published pre-encode ceilings -------------------
    {
        QStringList limits;
        switch (aTarget.size.mode) {
        case ctrl::SizeMode::Exact:
            limits << QCoreApplication::translate("gui::ExportSummary", "exactly %1 × %2")
                          .arg(aTarget.size.w)
                          .arg(aTarget.size.h);
            break;
        case ctrl::SizeMode::Max:
            limits << QCoreApplication::translate("gui::ExportSummary", "up to %1 × %2")
                          .arg(aTarget.size.w)
                          .arg(aTarget.size.h);
            break;
        case ctrl::SizeMode::MaxExactSide:
            limits << QCoreApplication::translate("gui::ExportSummary", "%1 px long side")
                          .arg(aTarget.size.side);
            break;
        case ctrl::SizeMode::MaxMinSide:
            limits << QCoreApplication::translate("gui::ExportSummary",
                                                  "fit %1 × %2, long side at least %3 px")
                          .arg(aTarget.size.w)
                          .arg(aTarget.size.h)
                          .arg(aTarget.size.side);
            break;
        case ctrl::SizeMode::Free:
            break;
        }
        if (aTarget.size.minWidth > 0) {
            limits << QCoreApplication::translate("gui::ExportSummary", "at least %1 px wide")
                          .arg(aTarget.size.minWidth);
        }
        if (aTarget.caps.maxDurationSec > 0.0) {
            limits << QCoreApplication::translate("gui::ExportSummary", "at most %1 s")
                          .arg(QString::number(aTarget.caps.maxDurationSec, 'f', 1));
        }
        if (aTarget.caps.minDurationSec > 0.0) {
            limits << QCoreApplication::translate("gui::ExportSummary", "at least %1 s")
                          .arg(QString::number(aTarget.caps.minDurationSec, 'f', 1));
        }
        if (aTarget.caps.maxFps > 0) {
            limits << QCoreApplication::translate("gui::ExportSummary", "at most %1 fps")
                          .arg(aTarget.caps.maxFps);
        }
        if (aTarget.caps.maxFrames > 0) {
            limits << QCoreApplication::translate("gui::ExportSummary", "at most %1 frames")
                          .arg(aTarget.caps.maxFrames);
        }
        if (aTarget.caps.minFrames > 0) {
            limits << QCoreApplication::translate("gui::ExportSummary", "at least %1 frames")
                          .arg(aTarget.caps.minFrames);
        }
        if (aTarget.caps.maxBytes > 0) {
            limits << QCoreApplication::translate("gui::ExportSummary", "at most %1")
                          .arg(sizeText(aTarget.caps.maxBytes));
        }
        if (!limits.isEmpty()) {
            out.limitsText = QCoreApplication::translate("gui::ExportSummary",
                                                         "Destination limits: %1.")
                                 .arg(limits.join(QStringLiteral(", ")));
        }
    }

    // ---- what the caps actually did to this selection ----------------------
    {
        const int requestedFps = aRequest.fps > 0 ? aRequest.fps : sourceFps;
        const int requestedSelected = aRequest.selection.total();
        QStringList reasons;
        if (aPlan.artifact != ctrl::ArtifactKind::Still
            && outputFps < requestedFps) {
            reasons << QCoreApplication::translate(
                           "gui::ExportSummary", "frame rate lowered from %1 to %2 fps")
                           .arg(requestedFps)
                           .arg(outputFps);
        }
        if (aPlan.artifact != ctrl::ArtifactKind::Still
            && requestedSelected > 0 && aPlan.frames() < requestedSelected) {
            const bool byDuration =
                aTarget.caps.maxDurationSec > 0.0 && sourceFps > 0
                && double(requestedSelected) / double(sourceFps)
                       > aTarget.caps.maxDurationSec + 1e-9;
            reasons << (byDuration
                            ? QCoreApplication::translate(
                                  "gui::ExportSummary", "frames trimmed from %1 to %2 by the %3 s limit")
                                  .arg(requestedSelected)
                                  .arg(aPlan.frames())
                                  .arg(QString::number(aTarget.caps.maxDurationSec, 'f', 1))
                            : QCoreApplication::translate(
                                  "gui::ExportSummary", "frames trimmed from %1 to %2 by the %3-frame limit")
                                  .arg(requestedSelected)
                                  .arg(aPlan.frames())
                                  .arg(aTarget.caps.maxFrames));
        }
        const QSize requestedSize = aRequest.requestedSize;
        if (requestedSize.isValid() && !requestedSize.isEmpty()
            && aPlan.size != requestedSize
            && (aTarget.size.mode == ctrl::SizeMode::Max
                || aTarget.size.mode == ctrl::SizeMode::Exact)) {
            reasons << QCoreApplication::translate("gui::ExportSummary",
                                                   "size limited to %1 × %2")
                           .arg(aPlan.size.width())
                           .arg(aPlan.size.height());
        }
        if (!reasons.isEmpty()) {
            const QString output = aPlan.artifact == ctrl::ArtifactKind::Still
                                       ? QCoreApplication::translate(
                                             "gui::ExportSummary", "%1 × %2")
                                             .arg(aPlan.size.width())
                                             .arg(aPlan.size.height())
                                       : (aTarget.fpsIgnored
                                              ? QCoreApplication::translate(
                                                    "gui::ExportSummary", "%n frame(s)",
                                                    nullptr, outputFrames)
                                              : QCoreApplication::translate(
                                                    "gui::ExportSummary",
                                                    "%1 frames at %2 fps, %3 × %4")
                                                    .arg(outputFrames)
                                                    .arg(outputFps)
                                                    .arg(aPlan.size.width())
                                                    .arg(aPlan.size.height()));
            out.effectiveText = QCoreApplication::translate(
                                    "gui::ExportSummary", "Effective output: %1 (%2).")
                                    .arg(output, reasons.join(QStringLiteral("; ")));
        }
    }

    // ---- loop contract (animated images only) ------------------------------
    {
        const QString container = aPlan.target.container.toLower();
        const bool animated = aPlan.gifPath
                              || (aPlan.artifact == ctrl::ArtifactKind::Video
                                  && (container == QLatin1String("apng")
                                      || container == QLatin1String("webp")));
        if (animated && aPlan.loopCount >= -1) {
            QString loop;
            if (aPlan.loopCount < 0) {
                loop = QCoreApplication::translate("gui::ExportSummary", "Plays once");
            } else if (aPlan.loopCount == 0) {
                loop = QCoreApplication::translate("gui::ExportSummary", "Loops forever");
            } else {
                loop = QCoreApplication::translate("gui::ExportSummary", "Loop count %1")
                           .arg(aPlan.loopCount);
            }
            if (aTarget.loop == ctrl::Capability::Required) {
                loop = QCoreApplication::translate("gui::ExportSummary", "%1 (required)").arg(loop);
            }
            out.loopText = loop;
        }
    }

    // ---- resolved quality/bitrate knob -------------------------------------
    {
        if (aPlan.gifPath) {
            bool ok = false;
            const int palette =
                aPlan.config.encOptions.value(QStringLiteral("palette")).toInt(&ok);
            out.qualityText = QCoreApplication::translate(
                                  "gui::ExportSummary", "GIF palette %1 colours")
                                  .arg(ok ? palette : 256);
        } else if (aPlan.artifact == ctrl::ArtifactKind::Still
                   || aPlan.artifact == ctrl::ArtifactKind::Sequence) {
            const QString suffix = aPlan.imageSuffix.toLower();
            if (suffix == QLatin1String("jpg") || suffix == QLatin1String("jpeg")) {
                out.qualityText =
                    aPlan.imageQuality >= 0
                        ? QCoreApplication::translate("gui::ExportSummary", "JPEG quality %1")
                              .arg(aPlan.imageQuality)
                        : QCoreApplication::translate("gui::ExportSummary", "JPEG quality auto");
            } else if (suffix == QLatin1String("webp")) {
                out.qualityText =
                    aPlan.imageQuality >= 0
                        ? QCoreApplication::translate("gui::ExportSummary", "WebP quality %1")
                              .arg(aPlan.imageQuality)
                        : QCoreApplication::translate("gui::ExportSummary", "WebP quality auto");
            } else if (suffix == QLatin1String("png")) {
                out.qualityText =
                    QCoreApplication::translate("gui::ExportSummary", "PNG is lossless");
            }
        } else if (aPlan.bitrateMode) {
            out.qualityText =
                aPlan.config.bitrate > 0
                    ? QCoreApplication::translate("gui::ExportSummary", "%1 kbps")
                          .arg(aPlan.config.bitrate / 1000)
                    : QCoreApplication::translate("gui::ExportSummary", "Target bitrate auto");
        } else {
            const QString knob = ctrl::qualityKnobFor(aPlan.config.codec);
            bool ok = false;
            const int value = aPlan.config.encOptions.value(knob).toInt(&ok);
            if (!knob.isEmpty() && ok) {
                if (knob == QLatin1String("crf")) {
                    out.qualityText = QCoreApplication::translate("gui::ExportSummary", "CRF %1")
                                          .arg(value);
                } else if (knob == QLatin1String("quality")) {
                    out.qualityText =
                        QCoreApplication::translate("gui::ExportSummary", "WebP quality %1")
                            .arg(value);
                } else if (knob == QLatin1String("palette")) {
                    out.qualityText = QCoreApplication::translate(
                                          "gui::ExportSummary", "GIF palette %1 colours")
                                          .arg(value);
                }
            }
        }
    }

    // An estimate only where the encoder was given a rate it must honour. A CRF
    // encode has no rate to project from, and a made-up number would be exactly
    // the kind of false precision this panel exists to remove.
    qint64 estimatedBytes = -1;
    // The rate must be the MODE the plan is in, not merely a number left in the
    // config: a remembered bitrate that quality mode does not use cannot project
    // a size, and the panel's rule is that a CRF export states none.
    if (aPlan.artifact == ctrl::ArtifactKind::Video && aPlan.bitrateMode
        && aPlan.config.bitrate > 0 && seconds > 0.0) {
        // The DURATION is a double; rounding it to whole seconds first made a
        // 0.25 s clip estimate 0 KB. Multiply the rate by the real duration.
        qint64 bits = qint64(std::llround(double(aPlan.config.bitrate) * seconds));
        if (aPlan.audioEnabled && aPlan.config.audioBitrate > 0) {
            bits += qint64(std::llround(double(aPlan.config.audioBitrate) * seconds));
        }
        estimatedBytes = std::max<qint64>(1, bits / 8);
        out.estimateText = QCoreApplication::translate("gui::ExportSummary", "%1 estimated")
                               .arg(sizeText(estimatedBytes));
    }

    QStringList headline;
    if (!out.durationText.isEmpty()) headline << out.durationText;
    if (!out.framesText.isEmpty()) headline << out.framesText;
    headline << out.artifactText;
    if (!out.estimateText.isEmpty()) headline << out.estimateText;
    if (!out.loopText.isEmpty()) headline << out.loopText;
    // The rate-control mode is part of what the file will be: a two-pass encode
    // takes twice as long as the same settings without it, and the summary is
    // where a person checks the instruction they are about to give.
    if (aPlan.twoPass) headline << QCoreApplication::translate("gui::ExportSummary", "2-pass");
    // A ceiling the encoder was told to honour is part of what the file is.
    if (aPlan.artifact == ctrl::ArtifactKind::Video && aPlan.config.maxBitrate > 0) {
        headline << QCoreApplication::translate("gui::ExportSummary", "max %1")
                        .arg(bitrateText(aPlan.config.maxBitrate));
    }
    out.headline = headline.join(QStringLiteral(", "));

    // ---- the byte limit and the explicit fit contract -----------------------
    {
        qint64 limit = 0;
        bool fromDestination = false;
        const qint64 destinationCap = aTarget.caps.maxBytes > 0 ? aTarget.caps.maxBytes : 0;
        if (aSizeCap > 0 && destinationCap > 0) {
            limit = std::min(aSizeCap, destinationCap);
            fromDestination = destinationCap <= aSizeCap;
        } else if (aSizeCap > 0) {
            limit = aSizeCap;
        } else if (destinationCap > 0) {
            limit = destinationCap;
            fromDestination = true;
        }
        if (limit > 0) {
            const bool losslessNoKnob =
                !(aPlan.gifPath)
                && ((aPlan.artifact != ctrl::ArtifactKind::Video
                     && (aPlan.imageSuffix.compare(QLatin1String("png"), Qt::CaseInsensitive) == 0
                         || aPlan.imageSuffix.compare(QLatin1String("webp"), Qt::CaseInsensitive) == 0))
                    || (aPlan.artifact == ctrl::ArtifactKind::Video
                        && (aPlan.config.container.compare(QLatin1String("apng"), Qt::CaseInsensitive) == 0
                            || aPlan.config.codec.contains(QLatin1String("ffv1")))));
            const QString cap = sizeText(limit);
            if (!aFitUnderLimit) {
                out.capText = QCoreApplication::translate(
                                  "gui::ExportSummary", "Limit %1; fitting is off.")
                                  .arg(cap);
                out.warnings << QCoreApplication::translate(
                                    "gui::ExportSummary",
                                    "Fitting is off; the file may exceed the %1 limit.")
                                    .arg(cap);
            } else if (losslessNoKnob && !aFitScale && !aFitFrames) {
                out.capText = QCoreApplication::translate(
                                  "gui::ExportSummary", "Fits under %1 only with size consent.")
                                  .arg(cap);
                out.warnings << QCoreApplication::translate(
                                    "gui::ExportSummary",
                                    "This format is lossless and has no quality setting; enable "
                                    "Reduce resolution or Drop frames to fit under %1, or turn "
                                    "Fit off.")
                                    .arg(cap);
            } else {
                QStringList levers;
                if (aFitQuality && !losslessNoKnob) {
                    levers << QCoreApplication::translate("gui::ExportSummary", "quality");
                }
                if (aFitScale) levers << QCoreApplication::translate("gui::ExportSummary", "resolution");
                if (aFitFrames) levers << QCoreApplication::translate("gui::ExportSummary", "frames");
                out.capText = levers.isEmpty()
                                  ? QCoreApplication::translate(
                                        "gui::ExportSummary", "Fitted under %1.")
                                        .arg(cap)
                                  : QCoreApplication::translate(
                                        "gui::ExportSummary", "Fitted under %1 (%2).")
                                        .arg(cap, levers.join(QStringLiteral(", ")));
                if (estimatedBytes >= 0 && estimatedBytes > limit) {
                    out.warnings << QCoreApplication::translate(
                                        "gui::ExportSummary",
                                        "This export is estimated over %1's limit and will be "
                                        "fitted.")
                                        .arg(aTarget.label);
                }
            }
            Q_UNUSED(fromDestination);
        }
    }

    // A LOCAL palette is a real trade, not a synonym: each frame's own table
    // follows that frame's colours and costs size, and colours can jump where the
    // table changes. The research (pro-export-research.md) measured the trade;
    // this is where the person who chose it is told.
    if (aPlan.gifPath && aRequest.gifPaletteMode == 1) {
        out.notes << QCoreApplication::translate(
                         "gui::ExportSummary",
                         "Each frame carries its own palette: the file is larger and colours can "
                         "jump where the table changes.");
    }

    // ---- the destination's own words --------------------------------------
    // The destination's catalogue note is shown on the BASE view as "About X"
    // (the preset Comments equivalent); the rest of the plan's notes stay in the
    // Advanced list. Copying it in both places read as two different statements.
    for (const QString& note : aPlan.notes) {
        if (!aTarget.note.isEmpty() && note == aTarget.note) {
            // Shown on the base view as "About X". Its UNVERIFIED prefix is still
            // a warning (the catalogue's own admission), even though the sentence
            // itself is not repeated in the Advanced list.
            if (note.contains(QLatin1String("UNVERIFIED"))) out.warnings << note;
            continue;
        }
        out.notes << note;
        if (note.contains(QLatin1String("UNVERIFIED"))) out.warnings << note;
    }

    // A format override is a professional option, but it is also a broken
    // destination contract. Say both: what the file will be, and what the
    // destination expects. Hiding this under Advanced would make the override
    // look like a guarantee.
    if (aPlan.formatOverridden) {
        out.warnings << QCoreApplication::translate(
                            "gui::ExportSummary",
                            "This export writes %1, but %2 expects %3. The destination may "
                            "reject it.")
                            .arg(aPlan.target.container.toUpper(),
                                 aTarget.label,
                                 aPlan.formatExpected.toUpper());
    }

    // An audio layout override is the same kind of contract break as a format
    // override, and gets the same sentence. Only a value the destination PINS
    // can be contradicted; an unpinned layout has nothing to warn about.
    if (aPlan.audioSampleRateOverridden) {
        out.warnings << QCoreApplication::translate(
                            "gui::ExportSummary",
                            "This export writes %1 Hz audio, but %2 expects %3 Hz. The "
                            "destination may reject it.")
                            .arg(aPlan.config.audioSampleRate)
                            .arg(aTarget.label)
                            .arg(aPlan.audioSampleRateExpected);
    }
    if (aPlan.audioChannelsOverridden) {
        out.warnings << QCoreApplication::translate(
                            "gui::ExportSummary",
                            "This export writes %n-channel audio, but %1 expects %2-channel. "
                            "The destination may reject it.",
                            nullptr, aPlan.config.audioChannels)
                            .arg(aTarget.label)
                            .arg(aPlan.audioChannelsExpected);
    }

    // A requested transparency the resolved artifact does not carry is worth
    // saying even when the plan already explained why: the user ticked the box.
    if (aRequest.allowTransparency && !aPlan.alphaEnabled
        && aTarget.alpha != ctrl::Capability::Forbidden
        && aPlan.artifact != ctrl::ArtifactKind::Video && !aPlan.gifPath) {
        out.warnings << QCoreApplication::translate(
                            "gui::ExportSummary",
                            "This format cannot carry transparency, so the export is opaque.");
    }

    return out;
}

QString exportCapText(qint64 aBytes, qint64 aCapBytes, bool aUserCap,
                      const QString& aDestinationLabel, bool* oOverCap) {
    if (oOverCap) *oOverCap = false;
    if (aCapBytes <= 0 || aBytes <= 0) return QString();
    const bool over = aBytes > aCapBytes;
    if (oOverCap) *oOverCap = over;
    const QString limit =
        aUserCap
            ? QCoreApplication::translate("gui::ExportSummary", "your %1 size cap")
                  .arg(sizeText(aCapBytes))
            : QCoreApplication::translate("gui::ExportSummary", "%1's %2 limit")
                  .arg(aDestinationLabel, sizeText(aCapBytes));
    return over
               ? QCoreApplication::translate("gui::ExportSummary", "%1, over %2.")
                     .arg(sizeText(aBytes), limit)
               : QCoreApplication::translate("gui::ExportSummary", "%1, within %2.")
                     .arg(sizeText(aBytes), limit);
}

QString exportFitText(int aAttempts, qint64 aUserCapBytes) {
    if (aUserCapBytes <= 0 || aAttempts <= 1) return QString();
    return QCoreApplication::translate("gui::ExportSummary", "Fitted in %n attempt(s).",
                                       nullptr, aAttempts);
}

QString exportFitReport(bool aFitRan, int aAttempts, qint64 aBytes, qint64 aLimitBytes,
                        bool aLimitFromDestination, const QString& aDestinationLabel,
                        const QSize& aSize, int aFps, int aFrames, double aDurationSeconds,
                        const QString& aQualityText, const QStringList& aLevers) {
    if (!aFitRan && aAttempts <= 1) return QString();
    QStringList parts;
    if (aLimitBytes > 0) {
        const QString limit =
            aLimitFromDestination
                ? QCoreApplication::translate("gui::ExportSummary", "%1 limit")
                      .arg(aDestinationLabel)
                : QCoreApplication::translate("gui::ExportSummary", "limit");
        parts << QCoreApplication::translate("gui::ExportSummary", "%1 of %2 (%3)")
                     .arg(sizeText(aBytes), sizeText(aLimitBytes), limit);
    } else if (aBytes > 0) {
        parts << sizeText(aBytes);
    }
    if (aSize.isValid() && !aSize.isEmpty()) {
        parts << QCoreApplication::translate("gui::ExportSummary", "%1 × %2")
                     .arg(aSize.width())
                     .arg(aSize.height());
    }
    if (aFps > 0) {
        parts << QCoreApplication::translate("gui::ExportSummary", "%1 fps").arg(aFps);
    }
    if (aFrames > 0) {
        parts << QCoreApplication::translate("gui::ExportSummary", "%n frame(s)", nullptr, aFrames);
    }
    if (aDurationSeconds > 0.0) parts << durationText(aDurationSeconds);
    if (!aQualityText.isEmpty()) parts << aQualityText;
    parts << QCoreApplication::translate("gui::ExportSummary", "%n attempt(s)", nullptr,
                                         std::max(1, aAttempts));
    if (!aLevers.isEmpty()) {
        QStringList names;
        for (const QString& lever : aLevers) {
            if (lever == QLatin1String("quality"))
                names << QCoreApplication::translate("gui::ExportSummary", "quality");
            else if (lever == QLatin1String("scale"))
                names << QCoreApplication::translate("gui::ExportSummary", "resolution");
            else if (lever == QLatin1String("frames"))
                names << QCoreApplication::translate("gui::ExportSummary", "frames");
            else if (lever == QLatin1String("dither"))
                names << QCoreApplication::translate("gui::ExportSummary", "dither");
            else
                names << lever;
        }
        parts << QCoreApplication::translate("gui::ExportSummary", "changed: %1")
                     .arg(names.join(QStringLiteral(", ")));
    }
    return parts.join(QStringLiteral(", "));
}

} // namespace gui
