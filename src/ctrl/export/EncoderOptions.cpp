#include "ctrl/export/EncoderOptions.h"

#include <QCoreApplication>
#include <QStringList>

extern "C" {
#include <libavcodec/avcodec.h>
}

namespace ctrl {
namespace exporting {

namespace {

QString tr(const char* aText) {
    return QCoreApplication::translate("ctrl::exporting::EncoderOptions", aText);
}

// The wrappers whose option names this file knows and the test suite verifies.
// A HARDWARE encoder shares the codec id but spells every one of these
// differently (nvenc's `level` is an enum with its own names, QSV uses MFX
// profiles), so it is excluded here rather than guessed at.
bool isLibx264(const QString& aName) { return aName.startsWith(QLatin1String("libx264")); }
bool isLibx265(const QString& aName) { return aName.startsWith(QLatin1String("libx265")); }
bool isLibvpx(const QString& aName) {
    return aName.startsWith(QLatin1String("libvpx"));
}

struct LevelRow {
    int idc;
    const char* label;
};

// H.264 Annex A. The idc IS the number players report (41 = 4.1).
const LevelRow kH264Levels[] = {
    {30, "3.0"}, {31, "3.1"}, {32, "3.2"}, {40, "4.0"}, {41, "4.1"}, {42, "4.2"},
    {50, "5.0"}, {51, "5.1"}, {52, "5.2"}, {60, "6.0"}, {61, "6.1"}, {62, "6.2"},
};

// H.265 general_level_idc = 30 x level. There is no 3.2/4.2/5.2.
const LevelRow kH265Levels[] = {
    {60, "2.0"}, {63, "2.1"}, {90, "3.0"}, {93, "3.1"}, {120, "4.0"}, {123, "4.1"},
    {150, "5.0"}, {153, "5.1"}, {180, "6.0"}, {183, "6.1"}, {186, "6.2"},
};

const LevelRow* levelTable(const QString& aEncoder, int* oCount) {
    if (isLibx264(aEncoder)) {
        *oCount = int(sizeof(kH264Levels) / sizeof(kH264Levels[0]));
        return kH264Levels;
    }
    if (isLibx265(aEncoder)) {
        *oCount = int(sizeof(kH265Levels) / sizeof(kH265Levels[0]));
        return kH265Levels;
    }
    *oCount = 0;
    return nullptr;
}

const char* levelLabel(const QString& aEncoder, int aIdc) {
    int count = 0;
    const LevelRow* rows = levelTable(aEncoder, &count);
    for (int i = 0; i < count; ++i) {
        if (rows[i].idc == aIdc) return rows[i].label;
    }
    return nullptr;
}

// x264/x265 profile names, keyed by the libav profile value.
const char* profileNameH264(int aProfile) {
    switch (aProfile) {
    case AV_PROFILE_H264_BASELINE: return "baseline";
    case AV_PROFILE_H264_MAIN: return "main";
    case AV_PROFILE_H264_HIGH: return "high";
    default: return nullptr;
    }
}

const char* profileNameH265(int aProfile) {
    switch (aProfile) {
    case AV_PROFILE_HEVC_MAIN: return "main";
    default: return nullptr;
    }
}

// Append one key=value to a :-separated parameter list, leaving any existing
// requirements (a destination's own x265-params) intact.
void appendParam(QMap<QString, QString>& aOptions, const QString& aKey, const QString& aValue) {
    QString params = aOptions.value(QStringLiteral("x265-params"));
    if (!params.isEmpty()) params += QLatin1Char(':');
    params += aKey + QLatin1Char('=') + aValue;
    aOptions.insert(QStringLiteral("x265-params"), params);
}

} // namespace

QString advancedControlsFamily(const QString& aEncoder) {
    if (isLibx264(aEncoder)) return QStringLiteral("h264");
    if (isLibx265(aEncoder)) return QStringLiteral("hevc");
    return QString();
}

bool encoderHasProfile(const QString& aEncoder) {
    return !advancedControlsFamily(aEncoder).isEmpty();
}

bool encoderHasLevel(const QString& aEncoder) {
    return !advancedControlsFamily(aEncoder).isEmpty();
}

bool encoderHasColorDescription(const QString& aEncoder) {
    return !advancedControlsFamily(aEncoder).isEmpty();
}

bool encoderHasTwoPass(const QString& aEncoder) {
    // The three software wrappers whose statistics plumbing is known and gated.
    // mpeg4 and the hardware families also accept PASS flags, but their output
    // has not been verified here, and a broken two-pass encode is worse than no
    // two-pass control.
    return isLibx264(aEncoder) || isLibx265(aEncoder) || isLibvpx(aEncoder);
}

bool encoderIsIntraOnly(const QString& aEncoder) {
    if (aEncoder.isEmpty()) return false;
    return aEncoder == QLatin1String("ffv1") || aEncoder == QLatin1String("utvideo")
           || aEncoder == QLatin1String("huffyuv") || aEncoder == QLatin1String("apng")
           || aEncoder == QLatin1String("gif") || aEncoder == QLatin1String("libwebp")
           || aEncoder.contains(QLatin1String("prores"));
}

bool encoderSupportsMaxBitrate(const QString& aEncoder) {
    return isLibx264(aEncoder) || isLibx265(aEncoder);
}

bool encoderHasRateControl(const QString& aEncoder) {
    if (aEncoder.isEmpty()) return false;
    return !encoderIsIntraOnly(aEncoder);
}

QList<EncoderChoice> profileChoices(const QString& aEncoder) {
    QList<EncoderChoice> out;
    if (!encoderHasProfile(aEncoder)) return out;
    out.append(EncoderChoice{tr("Auto"), 0});
    if (isLibx264(aEncoder)) {
        out.append(EncoderChoice{tr("Baseline"), AV_PROFILE_H264_BASELINE});
        out.append(EncoderChoice{tr("Main"), AV_PROFILE_H264_MAIN});
        out.append(EncoderChoice{tr("High"), AV_PROFILE_H264_HIGH});
    } else {
        // Main only: Main 10 needs a 10-bit pixel format this exporter does not
        // produce, and offering it would fail at open.
        out.append(EncoderChoice{tr("Main"), AV_PROFILE_HEVC_MAIN});
    }
    return out;
}

QList<EncoderChoice> levelChoices(const QString& aEncoder) {
    QList<EncoderChoice> out;
    int count = 0;
    const LevelRow* rows = levelTable(aEncoder, &count);
    if (!rows) return out;
    out.append(EncoderChoice{tr("Auto"), 0});
    for (int i = 0; i < count; ++i) {
        out.append(EncoderChoice{QString::fromLatin1(rows[i].label), rows[i].idc});
    }
    return out;
}

bool applyProfile(const QString& aEncoder, int aProfile, QMap<QString, QString>& aOptions,
                  QString* aError) {
    if (aProfile == 0) return true;
    // Only a value the family OFFERS is expressible; anything else is a stale
    // selection from another codec, and silently dropping it would produce a
    // file with a different profile than the one on screen.
    const char* name = isLibx264(aEncoder) ? profileNameH264(aProfile)
                                           : profileNameH265(aProfile);
    if (!name) {
        if (aError) {
            *aError = QCoreApplication::translate(
                          "ctrl::exporting::EncoderOptions",
                          "%1 does not offer the selected profile. Choose Auto or another "
                          "profile.")
                          .arg(aEncoder);
        }
        return false;
    }
    aOptions.insert(QStringLiteral("profile"), QString::fromLatin1(name));
    return true;
}

bool applyLevel(const QString& aEncoder, int aLevel, QMap<QString, QString>& aOptions,
                QString* aError) {
    if (aLevel == 0) return true;
    const char* label = levelLabel(aEncoder, aLevel);
    if (!label) {
        if (aError) {
            *aError = QCoreApplication::translate(
                          "ctrl::exporting::EncoderOptions",
                          "%1 does not offer the selected level. Choose Auto or another level.")
                          .arg(aEncoder);
        }
        return false;
    }
    if (isLibx264(aEncoder)) {
        // x264's own `level` option parses the Annex A idc ("41"), not the
        // dotted UI label ("4.1"): libx264's param parser rejects the dot.
        aOptions.insert(QStringLiteral("level"), QString::number(aLevel));
    } else {
        appendParam(aOptions, QStringLiteral("level-idc"), QString::fromLatin1(label));
    }
    return true;
}

bool applyTwoPassStats(const QString& aEncoder, const QString& aStatsPath, int aPass,
                       QMap<QString, QString>& aOptions, QString* aError) {
    if (aStatsPath.isEmpty()) {
        if (aError) {
            *aError = QCoreApplication::translate(
                          "ctrl::exporting::EncoderOptions",
                          "A two-pass encode needs a statistics file.");
        }
        return false;
    }
    if (isLibx264(aEncoder)) {
        // libx264's AVOption is `passlogfile`; x264 writes/reads the file itself.
        aOptions.insert(QStringLiteral("passlogfile"), aStatsPath);
        return true;
    }
    if (isLibx265(aEncoder)) {
        // FFmpeg's libx265 wrapper has no statistics AVOption: `x265-stats` does
        // not exist there and avcodec_open2 refuses it ("unknown encoder
        // option"). x265 itself reads `stats` and `pass`, and the wrapper's
        // `x265-params` dictionary is parsed with those keys, so that is the
        // route. Appended to whatever the other controls already put there
        // (level-idc, presets), because x265-params is one colon-separated list.
        if (aPass != 1 && aPass != 2) {
            if (aError) {
                *aError = tr("A two-pass encode needs pass 1 or pass 2.");
            }
            return false;
        }
        // x265-params is a colon-separated parameter list, so the drive colon in
        // a Windows stats path (C:/...) would start a new parameter and x265
        // refuses the whole option. x265 accepts the colon escaped with a
        // backslash (measured with libx265 on Windows: stats=C\:/path writes
        // the file at C:/path).
        QString statsPath = aStatsPath;
#ifdef Q_OS_WIN
        statsPath.replace(QLatin1Char('\\'), QLatin1Char('/'));
#endif
        statsPath.replace(QLatin1Char(':'), QStringLiteral("\\:"));
        QString params = aOptions.value(QStringLiteral("x265-params"));
        if (!params.isEmpty() && !params.endsWith(QLatin1Char(':')))
            params += QLatin1Char(':');
        params += QStringLiteral("pass=%1:stats=%2").arg(aPass).arg(statsPath);
        aOptions.insert(QStringLiteral("x265-params"), params);
        return true;
    }
    if (isLibvpx(aEncoder)) {
        // libvpx uses avctx->stats_out / stats_in (base64 buffers), owned by
        // VideoEncoder; there is no file option to write.
        return true;
    }
    if (aError) {
        *aError = QCoreApplication::translate(
                      "ctrl::exporting::EncoderOptions",
                      "%1 does not support a two-pass encode.")
                      .arg(aEncoder);
    }
    return false;
}

} // namespace exporting
} // namespace ctrl
