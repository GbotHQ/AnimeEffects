#include "ctrl/ExportTarget.h"

#include "ctrl/export/EncoderOptions.h"
#include "media/FFmpegHelpers.h"
#include "media/GifEncoder.h"

#include <QCoreApplication>
#include <QDomDocument>
#include <QFileInfo>
#include <QFile>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <climits>
#include <functional>

namespace ctrl {
namespace {

// ---------- parsing helpers -------------------------------------------------

Capability parseCapability(const QString& aText) {
    if (aText == QLatin1String("required")) return Capability::Required;
    if (aText == QLatin1String("forbidden")) return Capability::Forbidden;
    if (aText == QLatin1String("default-on")) return Capability::DefaultOn;
    if (aText == QLatin1String("default-off")) return Capability::DefaultOff;
    return Capability::Choice;
}

DestClass parseClass(const QString& aText) {
    if (aText == QLatin1String("reencode")) return DestClass::Reencode;
    if (aText == QLatin1String("direct")) return DestClass::Direct;
    if (aText == QLatin1String("archive")) return DestClass::Archive;
    return DestClass::Fixed;
}

FitMode parseFitMode(const QString& aText) {
    if (aText == QLatin1String("crop")) return FitMode::Crop;
    if (aText == QLatin1String("none")) return FitMode::None;
    return FitMode::Pad;
}

const char* bucketName(QualityBucket aBucket) {
    switch (aBucket) {
    case QualityBucket::Smaller: return "smaller";
    case QualityBucket::Balanced: return "balanced";
    case QualityBucket::Best: return "best";
    case QualityBucket::Lossless: return "lossless";
    }
    return "balanced";
}


SizeMode parseSizeMode(const QString& aText) {
    if (aText == QLatin1String("exact")) return SizeMode::Exact;
    if (aText == QLatin1String("max")) return SizeMode::Max;
    if (aText == QLatin1String("maxExactSide")) return SizeMode::MaxExactSide;
    if (aText == QLatin1String("maxMinSide")) return SizeMode::MaxMinSide;
    return SizeMode::Free;
}

int attrInt(const QDomElement& aElem, const QString& aName, int aDefault = 0) {
    bool ok = false;
    const int v = aElem.attribute(aName).toInt(&ok);
    return ok ? v : aDefault;
}

// A byte cap is a qint64 (Caps::maxBytes): a file limit is routinely gigabytes, and
// toInt() FAILS the moment a value passes INT_MAX and returns the default instead.
// Telegram's 2 GB (2147483648) is exactly one past it, so it parsed as "no cap" and
// the destination silently lost its limits row. Same shape as attrInt, same
// default-on-failure, only the width differs.
qint64 attrLongLong(const QDomElement& aElem, const QString& aName, qint64 aDefault = 0) {
    bool ok = false;
    const qint64 v = aElem.attribute(aName).toLongLong(&ok);
    return ok ? v : aDefault;
}

double attrDouble(const QDomElement& aElem, const QString& aName, double aDefault = 0.0) {
    bool ok = false;
    const double v = aElem.attribute(aName).toDouble(&ok);
    return ok ? v : aDefault;
}

// ---------- size helpers ---------------------------------------------------

// YUV planar formats need even dimensions. Always floor to even so we never
// overshoot a maximum.
int evenFloor(double aValue) {
    int v = (int)std::floor(aValue);
    if (v < 2) v = 2;
    if (v & 1) --v;
    return v;
}

// ---------- the (class, bucket) codec ladder --------------------------------
//
// Ordered best -> fallback. A candidate is used only if its encoder actually runs
// here, which is a question for the linked build and this machine together:
// `ffmpeg -encoders` is not a reliable answer, because it reports what the binary was
// compiled with, so e.g. av1_nvenc is listed on an RTX 3080 and fails at runtime. The
// probe is media::ffmpeg::encoderUsable, not encoderAvailable: a hardware encoder is
// routinely present in the binary while having no capable device on this machine.
//
// A codec FAMILY: one compression format, whose encoders differ only in how they
// produce it (software with the full rate-control toolbox, hardware with the speed).
// The ORDER of these lists is the ladder's policy, and it is a fact rather than a
// taste: per bit, AV1 beats H.265 beats H.264 at the same quality target, and within a
// family the software encoder exposes the better rate control while the hardware one is
// faster. Nothing else about the ladder is hand-ordered.
QStringList familyEncoders(const QString& aFamily) {
    if (aFamily == QLatin1String("av1")) return {QStringLiteral("libsvtav1"), QStringLiteral("libaom-av1"), QStringLiteral("av1_nvenc"), QStringLiteral("av1_qsv"), QStringLiteral("av1_vaapi"), QStringLiteral("av1_amf")};
    if (aFamily == QLatin1String("hevc")) return {QStringLiteral("libx265"), QStringLiteral("hevc_nvenc"), QStringLiteral("hevc_qsv"), QStringLiteral("hevc_vaapi"), QStringLiteral("hevc_amf")};
    if (aFamily == QLatin1String("h264")) return {QStringLiteral("libx264"), QStringLiteral("h264_nvenc"), QStringLiteral("h264_qsv"), QStringLiteral("h264_vaapi"), QStringLiteral("h264_amf")};
    if (aFamily == QLatin1String("lossless")) return {QStringLiteral("ffv1")};
    if (aFamily == QLatin1String("vp9")) return {QStringLiteral("libvpx-vp9"), QStringLiteral("vp9_vaapi")};
    return {};
}

// The <quality_control> entry that governs a codec FAMILY
// (assets/export/ExportTargets.txt:1221-1231). The table names SOFTWARE
// encoders: the span and the option are properties of the format's rate
// control, and the plan resolves the ENCODER, which on a machine with a usable
// hardware encoder is h264_nvenc / hevc_vaapi / av1_qsv ... — no entry of its
// own, so a lookup keyed on the resolved encoder missed the table and dropped
// the user's quality intent on every hardware-resolved row, silently. ONE
// mapping, consulted by every caller that turns a resolved encoder into a
// quality knob (qualityControlFor(), hence applyQualityIntent() and
// qualityKnobFor()), so the dialog and the plan cannot disagree about which
// knob a codec has, or over what span.
//
// MEASURED against the linked libavcodec (`ffmpeg -h encoder=h264_nvenc` on the
// same libavcodec.so.62 the build links): the hardware encoders of these
// families name their quality option differently — `cq` on NVENC, `qp` on
// VAAPI, and QSV and AMF expose none — so the family's option name is what the
// plan writes, and media::VideoEncoder::open's own "unknown encoder option"
// check is what answers a refusal (Exporter::execute then steps the export down
// to the family's software encoder, which does take the name). Renaming per
// backend is a data decision, not this function's.
QString qualityTableNameForFamily(const QString& aFamily) {
    if (aFamily == QLatin1String("av1")) return QStringLiteral("libsvtav1");
    if (aFamily == QLatin1String("hevc")) return QStringLiteral("libx265");
    if (aFamily == QLatin1String("h264")) return QStringLiteral("libx264");
    if (aFamily == QLatin1String("vp9")) return QStringLiteral("libvpx-vp9");
    return QString();
}

// ---------- I44: format keys (what the facts and the schema name) ----------
//
// The schema's `codecs` list names FORMATS ("Discord accepts AV1/H.265/H.264"),
// never encoder libraries (the ladder's own rule: the choice of implementation
// stays internal). These three functions are the translation between the two
// worlds: key -> candidate encoders, key -> what the row shows, encoder -> key.
QStringList formatEncoders(const QString& aFormat) {
    // The four families the ladder knows first: same names, same order policy.
    if (aFormat == QLatin1String("av1") || aFormat == QLatin1String("hevc")
        || aFormat == QLatin1String("h264") || aFormat == QLatin1String("ffv1")) {
        return familyEncoders(aFormat == QLatin1String("ffv1") ? QStringLiteral("lossless")
                                                              : aFormat);
    }
    if (aFormat == QLatin1String("vp9")) return {QStringLiteral("libvpx-vp9"), QStringLiteral("vp9_vaapi")};
    if (aFormat == QLatin1String("vp8")) return {QStringLiteral("libvpx")};
    if (aFormat == QLatin1String("webp")) return {QStringLiteral("libwebp"), QStringLiteral("libwebp_anim")};
    if (aFormat == QLatin1String("apng")) return {QStringLiteral("apng")};
    if (aFormat == QLatin1String("gif")) return {QStringLiteral("gif")};
    if (aFormat == QLatin1String("prores")) return {QStringLiteral("prores_ks")};
    return {};
}

QString familyLabel(const QString& aFamily) {
    if (aFamily == QLatin1String("av1")) return QStringLiteral("AV1");
    if (aFamily == QLatin1String("hevc")) return QStringLiteral("H.265");
    if (aFamily == QLatin1String("h264")) return QStringLiteral("H.264");
    if (aFamily == QLatin1String("lossless")) return QStringLiteral("FFV1");
    return aFamily;
}

QString formatLabel(const QString& aFormat) {
    if (aFormat == QLatin1String("ffv1")) return QStringLiteral("FFV1");
    if (aFormat == QLatin1String("vp9")) return QStringLiteral("VP9");
    if (aFormat == QLatin1String("vp8")) return QStringLiteral("VP8");
    if (aFormat == QLatin1String("webp")) return QStringLiteral("WebP");
    if (aFormat == QLatin1String("apng")) return QStringLiteral("APNG");
    if (aFormat == QLatin1String("prores")) return QStringLiteral("ProRes");
    if (aFormat == QLatin1String("gif")) return QStringLiteral("GIF");
    return familyLabel(aFormat); // av1 / hevc / h264, or the key itself
}

bool isHardwareEncoder(const QString& aName) {
    return aName.contains(QLatin1String("nvenc")) || aName.contains(QLatin1String("qsv"))
           || aName.contains(QLatin1String("vaapi")) || aName.contains(QLatin1String("amf"))
           || aName.contains(QLatin1String("videotoolbox"));
}

// Which kind of encoder a bucket wants first, when a format has both.
//
// A FACT ABOUT THE FORMAT, not a measurement: a hardware encoder of the same format is
// built for speed and a software one for rate control, so the time-sensitive buckets
// (Smaller, Balanced) take hardware first and the fidelity buckets (Best, Lossless) keep
// the declared (software) order.

struct Ladder {
    QStringList families; // codec families, most efficient first
    // true for the buckets that care about time: hardware first inside a family.
    bool fastFirst = true;
};

Ladder ladderFor(DestClass aClass, QualityBucket aBucket) {
    Ladder out;
    if (aClass == DestClass::Direct) {
        // The platform serves our file as-is, so DECODE COMPATIBILITY is the
        // requirement and quality per bit is not: H.264 is the one format every
        // browser, phone and TV plays. AV1 and H.265 remain reachable by naming a codec
        // in Advanced; they are not chosen for the user at any bucket.
        out.families = {QStringLiteral("h264")};
        out.fastFirst = true; // hardware H.264 when it runs here
        return out;
    }
    const bool lossless = aBucket == QualityBucket::Lossless;
    out.families = lossless
                       ? QStringList{QStringLiteral("lossless"), QStringLiteral("hevc"),
                                     QStringLiteral("av1"), QStringLiteral("h264")}
                       : QStringList{QStringLiteral("av1"), QStringLiteral("hevc"),
                                     QStringLiteral("h264")};
    // One rule for every bucket, and the only thing a bucket changes: whether
    // quality per bit or time wins when both encoders of a family run here.
    // The buckets that pay for speed are Smaller and Balanced, and no others:
    // "Best" has room to be slow, and Lossless is a master copy where the software
    // encoder's rate control is the whole point of the bucket. `!= Best` alone let
    // Lossless take the hardware encoder first, contradicting the comment this
    // struct carries.
    out.fastFirst = (aBucket == QualityBucket::Smaller
                     || aBucket == QualityBucket::Balanced);
    return out;
}

// The format as a person reads it. NOT the library that produced it: "libsvtav1",
// "hevc_nvenc" and "libvpx-vp9" are ours to choose and nobody's to adjudicate, so the
// facts name the format (AV1, H.265, VP9) and the choice of implementation stays
// internal.
// WHY this encoder, as one whole sentence per destination class, with the encoder as
// %1. These were three English literals glued onto a label with a leading ": ", which
// is untranslatable in practice: word order, the colon and the sentence break all move
// between languages, and a translator had no string to work with at all.
QString classReason(DestClass aClass, const QString& aEncoder) {
    switch (aClass) {
    case DestClass::Reencode:
        return QCoreApplication::translate(
                   "ExportTargets",
                   "%1. This site re-encodes uploads, so source quality matters more than "
                   "compatibility")
            .arg(aEncoder);
    case DestClass::Direct:
        return QCoreApplication::translate(
                   "ExportTargets",
                   "%1. This plays your file directly, so decode compatibility matters most")
            .arg(aEncoder);
    case DestClass::Archive:
        return QCoreApplication::translate(
                   "ExportTargets", "%1. A master copy, so fidelity matters most")
            .arg(aEncoder);
    default:
        return aEncoder;
    }
}

} // namespace

// The audio codec our exporter has a standard mapping for in this container.
// Derived, not requested: WebM cannot hold AAC and fails at
// avformat_write_header with EINVAL if you try — so the container decides. A
// container can be generally capable of audio (e.g. AVI) and still have no
// mapped encoder here; callers must treat empty as "no soundtrack for us".
QString audioCodecForContainer(const QString& aContainer) {
    const QString c = aContainer.toLower();
    if (c == QLatin1String("webm")) return QStringLiteral("libopus");
    if (c == QLatin1String("mp4") || c == QLatin1String("mov") || c == QLatin1String("m4v"))
        return QStringLiteral("aac");
    if (c == QLatin1String("mkv") || c == QLatin1String("matroska"))
        return QStringLiteral("aac");
    return QString();
}

// The exported half of the format-key translation (the encoder tables above are
// TU-local): declared in the header, so it lives OUTSIDE the anonymous
// namespace — a second definition inside it would make every call ambiguous.
QString formatKeyForEncoder(const QString& aEncoder) {
    if (aEncoder.isEmpty()) return QString();
    if (aEncoder.contains(QLatin1String("av1")) || aEncoder == QLatin1String("libaom-av1"))
        return QStringLiteral("av1");
    if (aEncoder.contains(QLatin1String("265")) || aEncoder.contains(QLatin1String("hevc")))
        return QStringLiteral("hevc");
    if (aEncoder.contains(QLatin1String("264"))) return QStringLiteral("h264");
    if (aEncoder == QLatin1String("ffv1")) return QStringLiteral("ffv1");
    if (aEncoder == QLatin1String("libvpx-vp9") || aEncoder == QLatin1String("vp9_vaapi"))
        return QStringLiteral("vp9");
    if (aEncoder == QLatin1String("libvpx")) return QStringLiteral("vp8");
    if (aEncoder.contains(QLatin1String("webp"))) return QStringLiteral("webp");
    if (aEncoder == QLatin1String("apng")) return QStringLiteral("apng");
    if (aEncoder == QLatin1String("gif")) return QStringLiteral("gif");
    if (aEncoder.contains(QLatin1String("prores"))) return QStringLiteral("prores");
    return QString();
}

namespace {

// The <quality_control> entry that governs a RESOLVED encoder: the encoder's own
// entry where the table names it, else its FAMILY's (see
// qualityTableNameForFamily). The table names software encoders, and the plan
// resolves the ENCODER, which on a machine with a usable hardware encoder is
// h264_nvenc / hevc_vaapi / av1_qsv ... — so a lookup keyed on the resolved
// encoder alone missed the table and dropped the user's quality intent on every
// hardware-resolved row, for exactly the inert-control reason this knob exists
// to fix. ONE function for both callers that turn a resolved encoder into a
// quality knob (applyQualityIntent and qualityKnobFor), so the dialog's quality
// control and the plan cannot disagree about which knob a codec has.
QualityControl qualityControlFor(const QString& aCodec) {
    return qualityControlForCodec(aCodec);
}

} // namespace

// The exported half of the same lookup: declared in the header so the fit loop
// can ask the same question the planner and the form do.
QualityControl qualityControlForCodec(const QString& aCodec) {
    const QString tableName = qualityTableNameForFamily(formatKeyForEncoder(aCodec));
    return ExportTargets::loadQualityControl().value(tableName.isEmpty() ? aCodec : tableName);
}

bool applyQualityIntent(const QString& aCodec, QualityBucket aBucket,
                        QMap<QString, QString>& aEncOptions, QStringList* aNotes) {
    const QualityControl control = qualityControlFor(aCodec);
    if (control.option.isEmpty()) return false; // no knob: nothing to trade
    const QHash<QString, double> positions = ExportTargets::loadBucketPositions();
    const QString bucket = QString::fromUtf8(bucketName(aBucket));
    if (!positions.contains(bucket)) {
        // A table without the policy cannot apply the intent, and saying nothing
        // would leave a control that looks like a decision and is not one.
        if (aNotes) {
            *aNotes << QCoreApplication::translate(
                           "ExportTargets",
                           "Quality intent not applied: the destination table declares no "
                           "<bucket_positions>, so '%1' was left at its own default.")
                           .arg(aCodec);
        }
        return false;
    }
    const double position = positions.value(bucket);
    const int value = (int)std::lround(control.best + (control.worst - control.best) * position);
    aEncOptions.insert(control.option, QString::number(value));
    if (aBucket == QualityBucket::Lossless && aNotes) {
        // The knob exists precisely because the codec is lossy (the table's own
        // rule: no knob means nothing to trade). Asking for lossless cannot be
        // honoured, so say so instead of quietly delivering the best lossy setting.
        *aNotes << QCoreApplication::translate(
                       "ExportTargets",
                       "'%1' is a lossy codec, so Lossless here means its highest quality, "
                       "not a lossless file.")
                       .arg(aCodec);
    }
    return true;
}


QString qualityKnobFor(const QString& aCodec) {
    // The family's entry when the codec has none of its own: the dialog must name
    // the same knob the plan applies through the encoder (ONE mapping,
    // qualityControlFor).
    return qualityControlFor(aCodec).option;
}

// ---------------------------------------------------------------------------

// A string from the data table, translated. The table is data, so its user-visible
// strings are extracted from src/ctrl/ExportTargetStrings.h (a data file is invisible
// to lupdate) and translated through the same context here.
static QString tableText(const QString& aText) {
    if (aText.isEmpty()) return aText;
    return QCoreApplication::translate("ExportTargets", aText.toUtf8().constData());
}

// A note may be wrapped over several lines in the data file for readability. The
// extractor sees it wrapped, so the key looked up at runtime has to be the same one:
// collapse every whitespace run to a single space, and both sides agree. The facts box
// wraps the text itself, so nothing about the display changes.
static QString oneLine(const QString& aText) {
    return aText.simplified();
}

QString ExportTargets::defaultPath() {
    return QStringLiteral(":/export/ExportTargets.txt");
}

QList<ExportGroup> ExportTargets::loadGroups(const QString& aPath) {
    QList<ExportGroup> out;

    QFile file(aPath);
    if (!file.open(QIODevice::ReadOnly)) return out;
    QDomDocument doc;
    if (!doc.setContent(&file)) return out;
    const QDomElement root = doc.firstChildElement(QStringLiteral("export_targets"));
    if (root.isNull()) return out;

    const QDomElement groups = root.firstChildElement(QStringLiteral("groups"));
    for (QDomElement g = groups.firstChildElement(QStringLiteral("group")); !g.isNull();
         g = g.nextSiblingElement(QStringLiteral("group"))) {
        ExportGroup group;
        group.id = g.attribute(QStringLiteral("id"));
        if (group.id.isEmpty()) continue;
        // A section whose title is missing still gets drawn: the KEY is worse than a
        // name but far better than a heading with no text, which reads as a bug.
        group.title = tableText(g.attribute(QStringLiteral("title")));
        if (group.title.isEmpty()) group.title = group.id;
        // Absent means "these rows are variants of one platform", which is what most
        // sections are; a section has to say so to be listed flat.
        group.variants = g.attribute(QStringLiteral("variants")) != QLatin1String("false");
        // Absent means "no rule after this block", which is every block but one. Read
        // the same way `variants` is: only the exact attribute the table documents
        // asks for the rule, so a typo leaves the list as it was rather than drawing
        // a boundary the table never asked for.
        group.separatorAfter =
            g.attribute(QStringLiteral("separatorAfter")) == QLatin1String("true");
        out.push_back(group);
    }
    return out;
}

QList<ExportTarget> ExportTargets::load(const QString& aPath, QString* aError) {
    QList<ExportTarget> out;

    QFile file(aPath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (aError)
            *aError = QCoreApplication::translate("ExportTargets", "cannot open %1")
                          .arg(aPath);
        return out;
    }

    QDomDocument doc;
    const auto parsed = doc.setContent(&file);
    if (!parsed) {
        if (aError) {
            *aError = QStringLiteral("%1:%2:%3 %4")
                          .arg(aPath)
                          .arg((qlonglong)parsed.errorLine)
                          .arg((qlonglong)parsed.errorColumn)
                          .arg(parsed.errorMessage);
        }
        return out;
    }

    const QDomElement root = doc.firstChildElement(QStringLiteral("export_targets"));
    if (root.isNull()) {
        if (aError)
            *aError = QCoreApplication::translate("ExportTargets",
                                                          "%1: missing <export_targets> root")
                          .arg(aPath);
        return out;
    }

    for (QDomElement d = root.firstChildElement(QStringLiteral("destination")); !d.isNull();
         d = d.nextSiblingElement(QStringLiteral("destination"))) {
        ExportTarget t;
        t.id = d.attribute(QStringLiteral("id"));
        if (t.id.isEmpty()) continue;
        t.label = tableText(d.attribute(QStringLiteral("label")));

        t.icon = d.attribute(QStringLiteral("icon"));
        t.group = d.attribute(QStringLiteral("group"));
        // The row's rank inside its section, where the section's order is a design
        // decision rather than an alphabet (see ExportTarget::order). Absent = 0 =
        // unranked, and attrInt's default-on-failure applies: a typo'd rank makes
        // the row unranked rather than throwing it out of the table.
        t.order = attrInt(d, QStringLiteral("order"));
        t.popular = d.attribute(QStringLiteral("popular")) == QLatin1String("true");
        t.family = d.attribute(QStringLiteral("family"));
        t.klass = parseClass(d.attribute(QStringLiteral("class")));
        // I44: accepted codecs as a LIST plus the declared default. The old
        // codecSelect fixed|ladder mode is gone: a row says WHAT the platform
        // takes, and the default either names one of them or is empty (the class
        // policy decides, constrained to the list).
        {
            const QString list = d.attribute(QStringLiteral("codecs"));
            for (const QString& key :
                 list.split(QRegularExpression(QStringLiteral("[\\s,]+")), Qt::SkipEmptyParts)) {
                t.codecs.append(key.trimmed());
            }
            t.defaultCodec = d.attribute(QStringLiteral("default"));
        }
        t.container = d.attribute(QStringLiteral("container"));
        {
            const QString kind = d.attribute(QStringLiteral("artifact"));
            if (kind == QLatin1String("still")) t.artifact = ArtifactKind::Still;
            else if (kind == QLatin1String("sequence")) t.artifact = ArtifactKind::Sequence;
        }
        t.codec = d.attribute(QStringLiteral("codec"));
        t.pixFmt = d.attribute(QStringLiteral("pixfmt"));
        t.fpsIgnored = d.attribute(QStringLiteral("fps")) == QLatin1String("ignored");
        t.alpha = parseCapability(d.attribute(QStringLiteral("alpha")));
        t.audio = parseCapability(d.attribute(QStringLiteral("audio")));
        t.loop = parseCapability(d.attribute(QStringLiteral("loop")));
        t.note = tableText(oneLine(d.attribute(QStringLiteral("note"))));
        t.checked = d.attribute(QStringLiteral("checked"));
        t.source = d.attribute(QStringLiteral("source"));
        t.verified = d.attribute(QStringLiteral("verified")) == QLatin1String("true");
        t.curated = d.attribute(QStringLiteral("curated")) == QLatin1String("true");
        t.loopMin = attrInt(d, QStringLiteral("loopMin"));
        t.loopMax = attrInt(d, QStringLiteral("loopMax"));
        t.platform = d.attribute(QStringLiteral("platform"));
        if (t.label.isEmpty()) t.label = t.id;

        const QDomElement sizeElem = d.firstChildElement(QStringLiteral("size"));
        if (!sizeElem.isNull()) {
            t.size.mode = parseSizeMode(sizeElem.attribute(QStringLiteral("mode")));
            t.size.w = attrInt(sizeElem, QStringLiteral("w"));
            t.size.h = attrInt(sizeElem, QStringLiteral("h"));
            t.size.side = attrInt(sizeElem, QStringLiteral("side"));
            t.size.minWidth = attrInt(sizeElem, QStringLiteral("minWidth"));
            t.size.minAspect = attrDouble(sizeElem, QStringLiteral("minAspect"));
            t.size.maxAspect = attrDouble(sizeElem, QStringLiteral("maxAspect"));
            t.size.fit = parseFitMode(sizeElem.attribute(QStringLiteral("fit")));
        }
        const QString degrade = d.attribute(QStringLiteral("degrade"));
        t.degradeOrder = degrade.isEmpty()
                             ? QStringList{QStringLiteral("quality"), QStringLiteral("scale"),
                                           QStringLiteral("frames")}
                             : degrade.split(QLatin1Char(','), Qt::SkipEmptyParts);

        const QDomElement capsElem = d.firstChildElement(QStringLiteral("caps"));
        if (!capsElem.isNull()) {
            t.caps.maxBytes = attrLongLong(capsElem, QStringLiteral("maxBytes"));
            t.caps.maxDurationSec = attrDouble(capsElem, QStringLiteral("maxDurationSec"));
            t.caps.minDurationSec = attrDouble(capsElem, QStringLiteral("minDurationSec"));
            t.caps.maxFps = attrInt(capsElem, QStringLiteral("maxFps"));
            t.caps.minFrames = attrInt(capsElem, QStringLiteral("minFrames"));
            t.caps.maxFrames = attrInt(capsElem, QStringLiteral("maxFrames"));
        }

        const QDomElement encOptsElem = d.firstChildElement(QStringLiteral("encOptions"));
        for (QDomElement o = encOptsElem.firstChildElement(QStringLiteral("opt")); !o.isNull();
             o = o.nextSiblingElement(QStringLiteral("opt"))) {
            const QString key = o.attribute(QStringLiteral("name"));
            if (!key.isEmpty()) t.encOptions.insert(key, o.attribute(QStringLiteral("value")));
        }

        // Container requirements, same shape as encOptions but consumed by the
        // muxer. The documented tag is <muxerOptions>; the old <muxOptions>
        // spelling is accepted so an older table still loads.
        QDomElement muxOptsElem = d.firstChildElement(QStringLiteral("muxerOptions"));
        if (muxOptsElem.isNull()) muxOptsElem = d.firstChildElement(QStringLiteral("muxOptions"));
        for (QDomElement o = muxOptsElem.firstChildElement(QStringLiteral("opt")); !o.isNull();
             o = o.nextSiblingElement(QStringLiteral("opt"))) {
            const QString key = o.attribute(QStringLiteral("name"));
            if (!key.isEmpty()) t.muxerOptions.insert(key, o.attribute(QStringLiteral("value")));
        }

        const QDomElement audioElem = d.firstChildElement(QStringLiteral("audio"));
        if (!audioElem.isNull()) {
            t.audioSpec.codec = audioElem.attribute(QStringLiteral("codec"));
            t.audioSpec.bitrate = attrInt(audioElem, QStringLiteral("bitrate"));
            t.audioSpec.channels = attrInt(audioElem, QStringLiteral("channels"));
            t.audioSpec.sampleRate = attrInt(audioElem, QStringLiteral("rate"));
        }
        // The contract documents minScalePct as a destination attribute, but
        // post.tumblr.gif carries it inside <caps>; read the destination
        // attribute first and accept the caps placement as the fallback so the
        // value is not silently replaced by the 25 default.
        const int destinationScale = attrInt(d, QStringLiteral("minScalePct"), 0);
        const int capsScale = attrInt(capsElem, QStringLiteral("minScalePct"), 0);
        t.minScalePct = destinationScale > 0 ? destinationScale
                        : (capsScale > 0 ? capsScale : 25);

        const QDomElement tagElem = d.firstChildElement(QStringLiteral("codecTag"));
        if (!tagElem.isNull()) {
            t.codecTag = tagElem.attribute(QStringLiteral("value"));
            // The optional family qualifier; empty means the tag is unconditional.
            t.codecTagCodec = tagElem.attribute(QStringLiteral("codec"));
        }

        const QDomElement noteElem = d.firstChildElement(QStringLiteral("note"));
        if (!noteElem.isNull() && t.note.isEmpty()) t.note = tableText(oneLine(noteElem.text()));

        out.push_back(t);
    }

    return out;
}

QHash<QString, QualityControl> ExportTargets::loadQualityControl(const QString& aPath) {
    // Parsed once per path: the table is tiny and does not change at runtime.
    static QHash<QString, QHash<QString, QualityControl>> cache;
    const auto it = cache.constFind(aPath);
    if (it != cache.constEnd()) return *it;

    QHash<QString, QualityControl> out;
    QFile file(aPath);
    if (file.open(QIODevice::ReadOnly)) {
        QDomDocument doc;
        const auto parsed = doc.setContent(&file);
        if (parsed) {
            const QDomElement root = doc.firstChildElement(QStringLiteral("export_targets"));
            const QDomElement qc = root.firstChildElement(QStringLiteral("quality_control"));
            for (QDomElement c = qc.firstChildElement(QStringLiteral("codec")); !c.isNull();
                 c = c.nextSiblingElement(QStringLiteral("codec"))) {
                QualityControl q;
                q.codec = c.attribute(QStringLiteral("name"));
                q.option = c.attribute(QStringLiteral("option"));
                q.best = attrInt(c, QStringLiteral("best"));
                q.worst = attrInt(c, QStringLiteral("worst"));
                if (!q.codec.isEmpty() && !q.option.isEmpty()) out.insert(q.codec, q);
            }
        }
    }
    cache.insert(aPath, out);
    return out;
}

QHash<QString, double> ExportTargets::loadBucketPositions(const QString& aPath) {
    static QHash<QString, QHash<QString, double>> cache;
    const auto it = cache.constFind(aPath);
    if (it != cache.constEnd()) return *it;

    QHash<QString, double> out;
    QFile file(aPath);
    if (file.open(QIODevice::ReadOnly)) {
        QDomDocument doc;
        if (doc.setContent(&file)) {
            const QDomElement root = doc.firstChildElement(QStringLiteral("export_targets"));
            const QDomElement bp = root.firstChildElement(QStringLiteral("bucket_positions"));
            for (QDomElement b = bp.firstChildElement(QStringLiteral("bucket")); !b.isNull();
                 b = b.nextSiblingElement(QStringLiteral("bucket"))) {
                out.insert(b.attribute(QStringLiteral("name")),
                           (double)attrDouble(b, QStringLiteral("position")));
            }
        }
    }
    cache.insert(aPath, out);
    return out;
}

ExportTarget ExportTargets::find(const QList<ExportTarget>& aTargets, const QString& aId) {
    for (const ExportTarget& t : aTargets) {
        if (t.id == aId) return t;
    }
    return ExportTarget();
}

// ---------------------------------------------------------------------------
// FrameSelection

FrameSelection FrameSelection::fromRange(int aFirst, int aLast) {
    FrameSelection s;
    if (aLast >= aFirst) s.ranges.append(FrameRange{aFirst, aLast});
    return s;
}

FrameSelection FrameSelection::fromCount(int aCount) {
    return aCount > 0 ? fromRange(0, aCount - 1) : FrameSelection();
}

int FrameSelection::total() const {
    int n = 0;
    for (const FrameRange& r : ranges) n += r.count();
    return n;
}

QList<int> FrameSelection::indices() const {
    QList<int> out;
    out.reserve(total());
    for (const FrameRange& r : ranges) {
        for (int f = r.first; f <= r.last; ++f) out.append(f);
    }
    return out;
}

FrameSelection FrameSelection::firstN(int aCount) const {
    FrameSelection out;
    int remaining = aCount;
    for (const FrameRange& r : ranges) {
        if (remaining <= 0) break;
        const int take = std::min(remaining, r.count());
        if (take <= 0) continue;
        out.ranges.append(FrameRange{r.first, r.first + take - 1});
        remaining -= take;
    }
    return out;
}

int FrameSelection::rangeCount() const {
    int valid = 0;
    for (const FrameRange& r : ranges) {
        if (r.count() > 0) ++valid;
    }
    return valid;
}

QString FrameSelection::describe() const {
    const int n = total();
    if (n == 0)
        return QCoreApplication::translate("ExportTargets", "no frames selected");
    // A backwards range contributes nothing, but is not pretended away: it just
    // does not add to the range count either.
    const int valid = rangeCount();
    if (valid <= 1) {
        // One number, two whole phrases: "frame%2" appended an English "s" to a count,
        // which no translator can move and which is wrong in any language that does not
        // pluralise like English.
        return n == 1 ? QCoreApplication::translate("ExportTargets", "%1 frame").arg(n)
                      : QCoreApplication::translate("ExportTargets", "%1 frames").arg(n);
    }
    return QCoreApplication::translate("ExportTargets",
                                       "%1 frames from %2 separate ranges")
        .arg(n)
        .arg(valid);
}

// ---------------------------------------------------------------------------

QString platformName(const QString& aPlatform) {
    const QString p = aPlatform.trimmed().toLower();
    if (p == QLatin1String("apple")) return QStringLiteral("macOS");
    if (p == QLatin1String("windows")) return QStringLiteral("Windows");
    if (p == QLatin1String("linux")) return QStringLiteral("Linux");
    return aPlatform; // unknown token: show it rather than invent a name
}

bool platformSupported(const QString& aPlatform) {
    const QString p = aPlatform.trimmed().toLower();
    if (p.isEmpty() || p == QLatin1String("any")) return true;
#ifdef Q_OS_MACOS
    if (p == QLatin1String("apple")) return true;
#endif
#ifdef Q_OS_WIN
    if (p == QLatin1String("windows")) return true;
#endif
#ifdef Q_OS_LINUX
    if (p == QLatin1String("linux")) return true;
#endif
    return false;
}

QSize applySizeRule(const SizeRule& aRule, const QSize& aSource, QStringList* aNotes) {
    if (!aSource.isValid() || aSource.isEmpty()) return aSource;

    const double sw = aSource.width();
    const double sh = aSource.height();

    switch (aRule.mode) {
    case SizeMode::Free:
        return QSize(evenFloor(sw), evenFloor(sh));

    case SizeMode::Exact:
        if (aNotes) {
            // Crop-or-pad is resolved (FitMode), so the note states which one
            // applies rather than calling it an open question.
            *aNotes << QCoreApplication::translate(
                           "ExportTargets",
                           "Size forced to %1x%2 (required by this destination); the art is %3.")
                           .arg(aRule.w)
                           .arg(aRule.h)
                           .arg(aRule.fit == FitMode::Crop
                                    ? QCoreApplication::translate("ExportTargets", "cropped to fill it")
                                    : QCoreApplication::translate("ExportTargets", "padded to fit it"));
        }
        return QSize(evenFloor(aRule.w), evenFloor(aRule.h));

    case SizeMode::Max: {
        // Capped at 1.0: a MAXIMUM does not enlarge. Without this, exporting a
        // 640x480 animation to TikTok produced 1080x810 — pure interpolation, paid
        // for in bytes and encode time, and every one of the fifteen max-mode rows
        // did it. `exact` and `maxExactSide` are the modes that mean "make it this
        // big" (Telegram requires one side to BE 512), and they still do.
        const double scale = std::min(1.0, std::min(aRule.w / sw, aRule.h / sh));
        return QSize(evenFloor(sw * scale), evenFloor(sh * scale));
    }

    case SizeMode::MaxExactSide: {
        const double scale = aRule.side / std::max(sw, sh);
        return QSize(evenFloor(sw * scale), evenFloor(sh * scale));
    }

    case SizeMode::MaxMinSide: {
        // The first stage is a maximum (no enlargement); the second is a FLOOR
        // ("one side must be at least @side"), which is the one place where
        // growing the art is the requirement rather than a side effect.
        double scale = std::min(1.0, std::min(aRule.w / sw, aRule.h / sh));
        QSize out(evenFloor(sw * scale), evenFloor(sh * scale));
        if (std::max(out.width(), out.height()) < aRule.side) {
            scale = aRule.side / (double)std::max(out.width(), out.height());
            out = QSize(evenFloor(out.width() * scale), evenFloor(out.height() * scale));
        }
        return out;
    }
    }
    return aSource;
}

void applyCaps(const Caps& aCaps, int* aFps, int* aFrames, QStringList* aNotes, int aSourceFps) {
    if (!aFps || !aFrames) return;

    // The rate the frame count is expressed in. The selection is project
    // frames; a duration is that count divided by the PROJECT rate, whatever
    // rate the file is written at.
    const int sourceFps = aSourceFps > 0 ? aSourceFps : *aFps;

    if (aCaps.maxFps > 0 && *aFps > aCaps.maxFps) {
        if (aNotes)
            *aNotes << QCoreApplication::translate(
                           "ExportTargets", "Frame rate reduced %1 -> %2 fps (destination limit).")
                           .arg(*aFps)
                           .arg(aCaps.maxFps);
        *aFps = aCaps.maxFps;
    }

    if (aCaps.maxDurationSec > 0.0 && sourceFps > 0) {
        const double duration = (double)*aFrames / (double)sourceFps;
        if (duration > aCaps.maxDurationSec) {
            const int allowed = (int)std::floor(aCaps.maxDurationSec * sourceFps);
            if (aNotes) {
                *aNotes << QCoreApplication::translate(
                               "ExportTargets", "Trimmed %1 -> %2 frames (%3s limit).")
                               .arg(*aFrames)
                               .arg(allowed)
                               .arg(aCaps.maxDurationSec);
            }
            *aFrames = allowed;
        }
    }

    if (aCaps.maxFrames > 0 && *aFrames > aCaps.maxFrames) {
        if (aNotes)
            *aNotes << QCoreApplication::translate(
                           "ExportTargets", "Trimmed %1 -> %2 frames (destination limit).")
                           .arg(*aFrames)
                           .arg(aCaps.maxFrames);
        *aFrames = aCaps.maxFrames;
    }

    if (aCaps.minFrames > 0 && *aFrames < aCaps.minFrames) {
        if (aNotes) {
            *aNotes << QCoreApplication::translate(
                               "ExportTargets",
                               "WARNING: destination needs at least %1 frames but only %2 are "
                               "available, so the upload will likely be rejected.")
                           .arg(aCaps.minFrames)
                           .arg(*aFrames);
        }
    }

    // A MINIMUM duration is the mirror of maxDurationSec and cannot be met by
    // exporting more of what the user selected: only they can extend the range.
    // Snapchat Spotlight is the case that needs it (a Spot must be 5 seconds or
    // longer), and without this the dialog said nothing at all about a file the
    // platform will refuse.
    if (aCaps.minDurationSec > 0.0 && sourceFps > 0) {
        const double duration = (double)*aFrames / (double)sourceFps;
        if (duration < aCaps.minDurationSec) {
            if (aNotes) {
                *aNotes << QCoreApplication::translate(
                               "ExportTargets",
                               "WARNING: destination needs at least %1 s but this export is %2 s, "
                               "so the upload will likely be rejected. Select a longer frame range.")
                               .arg(aCaps.minDurationSec)
                               .arg(duration, 0, 'f', 2);
            }
        }
    }
}

QString codecDisplayName(const QString& aCodec) {
    if (aCodec.isEmpty()) return QString();
    if (aCodec == QLatin1String("libvpx-vp9") || aCodec == QLatin1String("vp9_vaapi")) {
        return QStringLiteral("VP9");
    }
    if (aCodec.contains(QLatin1String("av1"))) return QStringLiteral("AV1");
    if (aCodec.contains(QLatin1String("265")) || aCodec.contains(QLatin1String("hevc"))) {
        return QStringLiteral("H.265");
    }
    if (aCodec.contains(QLatin1String("264"))) return QStringLiteral("H.264");
    if (aCodec == QLatin1String("ffv1")) return QStringLiteral("FFV1");
    if (aCodec.contains(QLatin1String("webp"))) return QStringLiteral("WebP");
    if (aCodec == QLatin1String("gif")) return QStringLiteral("GIF");
    if (aCodec.contains(QLatin1String("prores"))) return QStringLiteral("ProRes");
    return aCodec;
}

QString containerDisplayName(const QString& aContainer) {
    if (aContainer == QLatin1String("mp4") || aContainer == QLatin1String("m4v")) {
        return QStringLiteral("MP4");
    }
    if (aContainer == QLatin1String("webm")) return QStringLiteral("WebM");
    if (aContainer == QLatin1String("matroska") || aContainer == QLatin1String("mkv")) {
        return QStringLiteral("MKV");
    }
    return aContainer.toUpper();
}

QString resolveLadderCodec(DestClass aClass, QualityBucket aBucket, QString* aWhy) {
    const Ladder ladder = ladderFor(aClass, aBucket);
    // Nothing here is timed. The old gate measured each candidate by encoding eight
    // black frames and rejected whatever projected past a fixed 900 s (or 3600 s),
    // which is a number that means nothing at 480p and nothing at 4K, and which turned
    // into "the fastest available, whatever it is" exactly on the long exports where
    // the choice matters most. The choice is a POLICY now: the format comes from the
    // destination's class and the quality bucket, and inside a format the faster kind
    // of encoder is preferred unless the bucket is about fidelity.
    for (const QString& family : ladder.families) {
        // Which of this family's encoders actually run here, in the order this bucket
        // wants them: the declared order is software first (better rate control, which
        // is what Best and Lossless are paying for), and the time-sensitive buckets
        // take a hardware encoder first when one runs. Two groups, each in DECLARED
        // order — `prepend` reversed the hardware subsequence, so the last-declared
        // one won and an Intel+NVIDIA laptop took QSV over NVENC.
        QStringList hardware, software;
        for (const QString& name : familyEncoders(family)) {
            if (!media::ffmpeg::encoderUsable(name.toUtf8().constData())) continue;
            if (isHardwareEncoder(name))
                hardware.append(name);
            else
                software.append(name);
        }
        const QStringList order = ladder.fastFirst ? (hardware + software)
                                                   : (software + hardware);
        if (order.isEmpty()) continue;
        if (aWhy) *aWhy = classReason(aClass, familyLabel(family));
        return order.first();
    }
    if (aWhy)
        *aWhy = QCoreApplication::translate("ExportTargets",
                                               "no suitable encoder found in this build");
    return QString();
}

// I44: accepted ∩ build-capable — the intersection the contract names. A row
// offers a format only when THIS BUILD can produce it into THIS container: an
// encoder that runs here (encoderUsable, not "compiled in" — the ladder's own
// measured trap) and that the muxer takes. The row's pin is the measured,
// working implementation for its format where it has one (safari's
// hevc_videotoolbox: libx265 advertises yuva420p and then refuses it at open).
QList<CodecChoice> offeredCodecs(const ExportTarget& aTarget) {
    QList<CodecChoice> out;
    if (aTarget.artifact != ArtifactKind::Video) return out;

    // GIF is the one artifact media::GifEncoder owns rather than libav: present
    // whenever the app is (writableContainers' own rule) — no encoder to probe.
    if (aTarget.container.compare(QLatin1String("gif"), Qt::CaseInsensitive) == 0) {
        for (const QString& format : aTarget.codecs) {
            if (format != QLatin1String("gif")) continue;
            CodecChoice c;
            c.format = format;
            c.encoder = QStringLiteral("gif");
            c.label = formatLabel(format);
            out.append(c);
        }
        return out;
    }

    for (const QString& format : aTarget.codecs) {
        QStringList candidates;
        if (!aTarget.codec.isEmpty() && formatKeyForEncoder(aTarget.codec) == format)
            candidates.append(aTarget.codec);
        for (const QString& name : formatEncoders(format)) {
            if (!candidates.contains(name)) candidates.append(name);
        }
        for (const QString& encoder : candidates) {
            if (!media::ffmpeg::containerAcceptsUsableCodec(aTarget.container, encoder))
                continue;
            CodecChoice c;
            c.format = format;
            c.encoder = encoder;
            c.label = formatLabel(format);
            c.lossless = (format == QLatin1String("ffv1"));
            out.append(c);
            break;
        }
    }
    return out;
}

// I44: the default codec for a row. Its DECLARED default where it has one (the
// row's own decision needs no advocacy); otherwise the class policy — the
// ladder — constrained to the row's accepted list. The constraint is the schema
// change's whole point: the policy picks among what the destination takes and
// never beyond it (the old ladder would hand YouTube an FFV1 upload at Lossless
// because the policy knew the class but not the row).
CodecChoice resolveDefaultCodec(const ExportTarget& aTarget, QualityBucket aBucket,
                                bool aAlphaOn, QString* aWhy) {
    const QList<CodecChoice> offered = offeredCodecs(aTarget);
    if (offered.isEmpty()) {
        if (aWhy)
            *aWhy = QCoreApplication::translate("ExportTargets",
                                                "no suitable encoder found in this build");
        return CodecChoice();
    }

    // 1. the declared default. A default this build cannot produce falls
    //    through to the policy (still constrained to `codecs`): better the
    //    row's next accepted codec than a dead export.
    if (!aTarget.defaultCodec.isEmpty()) {
        for (const CodecChoice& c : offered) {
            if (c.format == aTarget.defaultCodec) return c;
        }
    }

    // 2. the class policy, list-constrained. Inside a family the ladder's own
    //    order rule applies unchanged (hardware first for the time-sensitive
    //    buckets, declared order for the fidelity ones).
    const Ladder ladder = ladderFor(aTarget.klass, aBucket);
    QStringList families = ladder.families;
    if (aTarget.klass == DestClass::Archive && aBucket != QualityBucket::Lossless) {
        // The archive rule (decided 2026-10-01; alpha capability MEASURED in
        // this build — libsvtav1 accepts yuva420p but stores no alpha at all,
        // libx265 refuses it outright, libvpx-vp9 and ffv1 carry it):
        //   transparency ON  -> VP9, the alpha-capable lossy pick (a MEASURED
        //       capability limit, not a preference: AV1 drops alpha silently
        //       here and H.265 refuses it);
        //   transparency OFF -> AV1 at EVERY non-Lossless bucket (Best,
        //       Balanced and Smaller file alike). Ruled 2026-10-01: "AV1 all
        //       the way makes more sense" — the ladder's family order already
        //       leads with AV1, and the transparency flag no longer reorders
        //       this row's families. H.265 is only the fallback for a build
        //       with no usable AV1 encoder. Lossless stays the ladder's own
        //       FFV1, always.
        //
        // The ladder's fastFirst split does NOT order this row's families any
        // more; it still governs hardware-encoder preference WITHIN a family
        // (the per-family ordering below puts the family's hardware encoders
        // ahead of its software ones when fastFirst is set), exactly as it does
        // for every other class.
        if (aAlphaOn) {
            families = QStringList{QStringLiteral("vp9")};
        }
    }
    for (const QString& family : families) {
        const QString format =
            (family == QLatin1String("lossless")) ? QStringLiteral("ffv1") : family;
        const CodecChoice* here = nullptr;
        for (const CodecChoice& c : offered) {
            if (c.format == format) {
                here = &c;
                break;
            }
        }
        if (!here) continue; // the row does not accept this family — policy yields
        // The family's own encoders in DECLARED order, hardware ahead of software
        // when this bucket asks for speed. NOT by prepending each hardware encoder
        // as it is met, which reversed the hardware subsequence: the LAST-declared
        // usable hardware encoder won (amf > vaapi > qsv > nvenc), so an
        // Intel+NVIDIA laptop took QSV over NVENC — the opposite of the order
        // familyEncoders() declares. Two groups, each in declared order, so the
        // first declared hardware encoder of the family is the one that wins.
        QStringList hardware, software;
        for (const QString& name : familyEncoders(family)) {
            if (!media::ffmpeg::encoderUsable(name.toUtf8().constData())) continue;
            if (isHardwareEncoder(name))
                hardware.append(name);
            else
                software.append(name);
        }
        const QStringList order = ladder.fastFirst ? (hardware + software)
                                                   : (software + hardware);
        if (order.isEmpty()) continue;
        CodecChoice c = *here;
        c.encoder = order.first();
        if (aWhy) *aWhy = classReason(aTarget.klass, formatLabel(format));
        return c;
    }

    // 3. the policy has no preference the row accepts: the row's own order.
    return offered.first();
}

// ---------------------------------------------------------------------------

ExportPlan planExport(const ExportTarget& aTarget, const ExportRequest& aRequest,
                      QualityBucket aBucket) {
    ExportPlan plan;
    plan.target = aTarget;

    if (aTarget.id.isEmpty()) {
        plan.error = QCoreApplication::translate("ExportTargets", "no destination selected");
        return plan;
    }
    if (!aRequest.sourceSize.isValid() || aRequest.sourceSize.isEmpty()) {
        plan.error = QCoreApplication::translate("ExportTargets", "invalid source size");
        return plan;
    }
    if (!platformSupported(aTarget.platform)) {
        plan.error = QCoreApplication::translate("ExportTargets", "%1 is only available on %2.")
                         .arg(aTarget.label, platformName(aTarget.platform));
        return plan;
    }

    // --- capabilities: declared per row, only ever a control when Choice -----
    //
    // ALPHA. Required and Forbidden are the DESTINATION's decision and the plan
    // honours them as they stand. The other three classes are the user's control
    // and differ only in what the checkbox STARTS at — DefaultOn pre-checks it,
    // DefaultOff leaves it clear — so what they resolve to is the answer the
    // caller carries, ExportRequest::allowTransparency. Hardcoding the class's
    // answer here was why the dialog's box lied: the user cleared it on a
    // default-on row and the export still wrote alpha (H42's core half). The
    // struct default stays true, so a bare request still answers "on".
    switch (aTarget.alpha) {
    case Capability::Required:
        plan.alphaEnabled = true;
        plan.notes << QCoreApplication::translate("ExportTargets",
                                                  "%1 is required by this destination.")
                          .arg(QCoreApplication::translate("ExportTargets", "Transparency"));
        break;
    case Capability::Forbidden:
        plan.alphaEnabled = false;
        break;
    default:
        plan.alphaEnabled = aRequest.allowTransparency;
        break;
    }
    // AUDIO is DERIVED, not requested (project has it, the user did not mute, the
    // destination permits it — see the includeAudio computation further down), so
    // the capability's only job at this point is the "forbidden" answer; the
    // non-forbidden classes resolve to their default and every path below
    // overwrites this with the derived decision.
    if (aTarget.audio == Capability::Required) {
        plan.notes << QCoreApplication::translate("ExportTargets",
                                                  "%1 is required by this destination.")
                          .arg(QCoreApplication::translate("ExportTargets", "Audio"));
    }
    plan.audioEnabled = (aTarget.audio == Capability::Required
                         || aTarget.audio == Capability::DefaultOn);

    // --- size, rate and frames: the deterministic, pre-encode half -----------
    //
    // Applied EXACTLY ONCE, and before the codec ladder, because the ladder
    // needs the real frame count to project its time budget. Keeping it in one
    // place, rather than also inside each codec branch, is what keeps the cap
    // notes from being emitted twice.
    if (aRequest.selection.isEmpty()) {
        plan.error = QCoreApplication::translate("ExportTargets", "no frames selected for export");
        return plan;
    }

    // A Free rule means the destination imposes no size, which is NOT the same
    // as deciding one: it leaves the user's own resolution in force (a 1920x1080
    // upload from a 1100x790 project is an ordinary thing to want). Only when the
    // caller named no size does the art's own size apply. This is handled here
    // rather than inside applySizeRule because it is request policy, not part of
    // what the destination's rule says.
    //
    // A MAX rule is a CEILING, not a decision, and the user's own resolution is the
    // other ceiling: the art fits inside the smaller of the two. Treating the
    // destination's box as the answer made every max-mode row (Discord, WhatsApp,
    // Signal, Instagram, TikTok, YouTube) a destination whose size the user could
    // not touch, so "export this at 640x360 for Discord" was not expressible on a
    // destination whose entire rule is "no bigger than 1280x720". The rules that
    // really do pin a size (Exact, MaxExactSide, MaxMinSide) still do.
    const bool hasRequested = aRequest.requestedSize.isValid()
                              && !aRequest.requestedSize.isEmpty();
    if (aTarget.size.mode == SizeMode::Free && hasRequested) {
        plan.size = QSize(evenFloor(aRequest.requestedSize.width()),
                          evenFloor(aRequest.requestedSize.height()));
    } else if (aTarget.size.mode == SizeMode::Max && hasRequested) {
        SizeRule bounded = aTarget.size;
        if (bounded.w > 0) bounded.w = std::min(bounded.w, aRequest.requestedSize.width());
        if (bounded.h > 0) bounded.h = std::min(bounded.h, aRequest.requestedSize.height());
        plan.size = applySizeRule(bounded, aRequest.sourceSize, &plan.notes);
    } else {
        plan.size = applySizeRule(aTarget.size, aRequest.sourceSize, &plan.notes);
    }
    // Size bounds the row publishes beyond the max box (Instagram feed: width
    // 320-1440, aspect 4:5..1.91:1). They are hard platform rules, so a plan that
    // cannot satisfy them is refused with a sentence instead of handing over a
    // file the platform rejects.
    if (aTarget.size.minWidth > 0 && plan.size.width() < aTarget.size.minWidth) {
        plan.error = QCoreApplication::translate(
                         "ExportTargets",
                         "%1 needs an image at least %2 px wide; this export is %3 px wide. "
                         "Use a larger image.")
                         .arg(aTarget.label)
                         .arg(aTarget.size.minWidth)
                         .arg(plan.size.width());
        plan.errorField = QStringLiteral("size");
        return plan;
    }
    if (plan.size.height() > 0) {
        const double aspect = double(plan.size.width()) / double(plan.size.height());
        if (aTarget.size.minAspect > 0.0 && aspect + 1e-6 < aTarget.size.minAspect) {
            plan.error = QCoreApplication::translate(
                             "ExportTargets",
                             "%1 needs an aspect ratio of at least %2:1; this export is %3:1. "
                             "Adjust the size or provide art with the required shape.")
                             .arg(aTarget.label)
                             .arg(aTarget.size.minAspect, 0, 'f', 2)
                             .arg(aspect, 0, 'f', 2);
            plan.errorField = QStringLiteral("size");
            return plan;
        }
        if (aTarget.size.maxAspect > 0.0 && aspect - 1e-6 > aTarget.size.maxAspect) {
            plan.error = QCoreApplication::translate(
                             "ExportTargets",
                             "%1 needs an aspect ratio of at most %2:1; this export is %3:1. "
                             "Adjust the size or provide art with the required shape.")
                             .arg(aTarget.label)
                             .arg(aTarget.size.maxAspect, 0, 'f', 2)
                             .arg(aspect, 0, 'f', 2);
            plan.errorField = QStringLiteral("size");
            return plan;
        }
    }

    plan.fps = aRequest.fps;
    int allowedFrames = aRequest.selection.total();
    applyCaps(aTarget.caps, &plan.fps, &allowedFrames, &plan.notes, aRequest.sourceFps);
    plan.selection = aRequest.selection.firstN(allowedFrames);
    if (aTarget.caps.minFrames > 0 && plan.frames() < aTarget.caps.minFrames) {
        plan.error = QCoreApplication::translate(
                         "ExportTargets",
                         "%1 needs at least %2 frames; %3 are selected. Select a longer frame "
                         "range.")
                         .arg(aTarget.label)
                         .arg(aTarget.caps.minFrames)
                         .arg(plan.frames());
        plan.errorField = QStringLiteral("ranges");
        return plan;
    }
    const int sourceFps = aRequest.sourceFps > 0 ? aRequest.sourceFps : plan.fps;
    if (aTarget.caps.minDurationSec > 0.0 && sourceFps > 0
        && (double(plan.frames()) / double(sourceFps)) + 1e-9 < aTarget.caps.minDurationSec) {
        plan.error = QCoreApplication::translate(
                         "ExportTargets",
                         "%1 needs at least %2 s; this selection is %3 s. Select a longer frame "
                         "range.")
                         .arg(aTarget.label)
                         .arg(aTarget.caps.minDurationSec)
                         .arg(double(plan.frames()) / double(sourceFps), 0, 'f', 2);
        plan.errorField = QStringLiteral("ranges");
        return plan;
    }
    // applyCaps has already reported any trim by COUNT. Add the selection detail
    // only when the selection has gaps, because "trimmed to 90 frames" does not
    // say which frames survived, and packing the ranges back-to-back is the
    // non-obvious consequence of choosing several ranges.
    if (plan.selection.rangeCount() > 1) {
        plan.notes << QCoreApplication::translate(
                          "ExportTargets",
                          "%1; the ranges play back to back and the frames between them are not "
                          "exported.")
                          .arg(plan.selection.describe());
    }

    // --- codec (I44: accepted list + declared default) -----------------------
    // The user's choice from the codec row wins WHERE THE DESTINATION ACCEPTS
    // IT — validated against the offered list (accepted ∩ this build can
    // produce), so a stale pick cannot smuggle in a codec the destination
    // refuses. Empty, or refused: the row's DECLARED default, else the class
    // policy constrained to the accepted list. Image artifacts have no codec at
    // all (their branch below writes through Qt's own image writers).
    QString codec;
    if (aTarget.artifact == ArtifactKind::Video) {
        const QList<CodecChoice> offered = offeredCodecs(aTarget);
        if (!aRequest.codec.isEmpty()) {
            for (const CodecChoice& c : offered) {
                if (c.encoder == aRequest.codec
                    || formatKeyForEncoder(aRequest.codec) == c.format) {
                    // The format is accepted. Keep the EXACT encoder asked for
                    // when it runs here and the muxer takes it: the request also
                    // carries the plan's own passthrough (possibly a hardware
                    // encoder of the offered format), and silently swapping it
                    // for the offered software entry would downgrade it.
                    codec = media::ffmpeg::containerAcceptsUsableCodec(aTarget.container,
                                                                       aRequest.codec)
                                ? aRequest.codec
                                : c.encoder;
                    break;
                }
            }
        }
        if (codec.isEmpty()) {
            QString why;
            // The archive codec rule follows the user's transparency toggle (the row's
            // Capability can force or veto it). Read plan.alphaEnabled, resolved by
            // the alpha capability above, and do NOT recompute it from the target and
            // the request here: the ladder's VP9/AV1 branch and the capability's
            // answer are one question, and two implementations of it is how the plan
            // could pick a codec that contradicts the alpha state it reports.
            const CodecChoice def = resolveDefaultCodec(aTarget, aBucket, plan.alphaEnabled, &why);
            if (def.encoder.isEmpty()) {
                plan.error = QCoreApplication::translate(
                    "ExportTargets", "no encoder available for this destination in this build");
                return plan;
            }
            codec = def.encoder;
            if (!why.isEmpty()) plan.notes << why;
        }
    }

    // Exact-size destinations (Discord 320x320, WhatsApp 512x512) need the
    // FILE to be that size while the art keeps its aspect. So render at the
    // fitted size and have the encoder pad the remainder with transparency —
    // never stretch, never crop.
    plan.renderSize = plan.size;
    if (aTarget.size.mode == SizeMode::Exact) {
        const double sw = aRequest.sourceSize.width();
        const double sh = aRequest.sourceSize.height();
        const double scale = std::min((double)aTarget.size.w / sw, (double)aTarget.size.h / sh);
        plan.renderSize = QSize(evenFloor(sw * scale), evenFloor(sh * scale));
    }

    // How the art reaches the destination's size. Resolved HERE because it is not
    // a video-only question: a GIF destination with an exact size needs the same
    // pad-or-crop, and the GIF path never builds a video config to carry it. The
    // video path re-applies it after makeConfig(), which replaces the whole config
    // and would otherwise wipe it (that is exactly how this broke once already).
    const media::FitMode fitMode = (aTarget.size.mode == SizeMode::Exact)
                                       ? (aTarget.size.fit == FitMode::Crop
                                              ? media::FitMode::Crop
                                              : media::FitMode::Pad)
                                       : media::FitMode::None;
    plan.config.fit = fitMode;

    // ---- loop contract for animated image containers ----------------------
    // GIF, APNG and WebP carry a loop count; every other container ignores one.
    // The destination's capability and finite bounds decide what the request's
    // count becomes, so `loop="required"` cannot be turned off and a fixed count
    // (KakaoTalk four loops) is enforced instead of silently becoming infinite.
    const bool animatedLoopContainer =
        aTarget.artifact == ArtifactKind::Video
        && (aTarget.container.compare(QLatin1String("gif"), Qt::CaseInsensitive) == 0
            || aTarget.container.compare(QLatin1String("apng"), Qt::CaseInsensitive) == 0
            || aTarget.container.compare(QLatin1String("webp"), Qt::CaseInsensitive) == 0);
    int resolvedLoop = -1;
    if (animatedLoopContainer) {
        const auto clampCount = [&aTarget](int aValue) {
            if (aValue > 0 && aTarget.loopMax > 0) aValue = std::min(aValue, aTarget.loopMax);
            if (aValue > 0 && aTarget.loopMin > 0) aValue = std::max(aValue, aTarget.loopMin);
            return aValue;
        };
        switch (aTarget.loop) {
        case Capability::Forbidden:
            resolvedLoop = -1;
            break;
        case Capability::Required:
            if (aTarget.loopMin > 0 && aTarget.loopMax >= aTarget.loopMin) {
                int v = aRequest.loopCount;
                if (v < 0) v = aTarget.loopMin;
                else if (v == 0) v = aTarget.loopMax;
                resolvedLoop = std::clamp(v, aTarget.loopMin, aTarget.loopMax);
            } else if (aTarget.loopMin > 0) {
                resolvedLoop = aTarget.loopMin;
            } else if (aTarget.loopMax > 0) {
                resolvedLoop = aTarget.loopMax;
            } else {
                resolvedLoop = 0; // must loop: forever when no finite count is published
            }
            break;
        case Capability::DefaultOn:
        case Capability::Choice:
        case Capability::DefaultOff:
            resolvedLoop = clampCount(aRequest.loopCount);
            break;
        }
    }
    plan.loopCount = resolvedLoop;

    if (!aTarget.note.isEmpty()) plan.notes << aTarget.note;

    if (!aTarget.verified && !aTarget.curated) {
        plan.notes << QCoreApplication::translate(
                          "ExportTargets",
                          "WARNING: this destination's limits are UNVERIFIED; re-check before "
                          "relying on them.");
    }

    // --- image artifacts ----------------------------------------------------
    // A still or a frame sequence is written by Qt's own image writers, not by an
    // encoder, so there is no codec to resolve and no container to mux. What the
    // plan DOES have to settle is how many frames leave: one, or the set.
    //
    // Caps still apply and still mean what they mean. maxFrames trims a sequence
    // (pixiv ugoira accepts at most 150 stills); maxBytes applies to the whole set
    // for a sequence and to the one file for a still.
    if (aTarget.artifact != ArtifactKind::Video) {
        plan.artifact = aTarget.artifact;
        plan.imageSuffix = aTarget.container.toLower();
        // The fit loop writes the artifact through the same path a plain export
        // uses, so the plan has to carry where it goes.
        plan.config.outputPath = aRequest.outputPath;
        plan.config.fit = fitMode;
        if (plan.imageSuffix.isEmpty()) plan.imageSuffix = QStringLiteral("png");
        // An image cannot carry a soundtrack, whatever the row says.
        plan.audioEnabled = false;
        if (aTarget.artifact == ArtifactKind::Still) {
            // One file means one frame, and it is the frame on screen.
            plan.selection = FrameSelection::fromRange(aRequest.playhead, aRequest.playhead);
            plan.notes << QCoreApplication::translate(
                              "ExportTargets",
                              "One still image (frame %1), written as %2. The frame range above "
                              "does not apply.")
                              .arg(aRequest.playhead)
                              .arg(plan.imageSuffix.toUpper());
        } else {
            plan.notes << QCoreApplication::translate(
                              "ExportTargets", "%1 frames written as numbered .%2 files.")
                              .arg(plan.frames())
                              .arg(plan.imageSuffix);
        }
        // The row's note and the UNVERIFIED warning were added above, before this
        // branch: adding them here a second time printed the note twice, which is
        // also how the frame-range controls got pushed out of the dialog.
        return plan;
    }

    // --- build the config ---------------------------------------------------
    // GIF does not go through VideoEncoder (media::GifEncoder owns it). The plan
    // still carries what that encoder needs, because the fit loop re-encodes
    // through the same path as a plain export: without the output path there, a
    // capped GIF destination has no way to be fitted at all.
    if (aTarget.container.compare(QLatin1String("gif"), Qt::CaseInsensitive) == 0) {
        plan.gifPath = true;
        plan.config.fit = fitMode;
        plan.config.outputPath = aRequest.outputPath;
        plan.config.fps = plan.fps;
        // Named so the fit loop finds this codec's quality knob in the table. GIF is
        // not a VideoEncoder codec, but "what trades quality for bytes" is a
        // per-codec fact and the table is where those live.
        plan.config.codec = QStringLiteral("gif");
        // D8: the Quality control was inert for GIF because this branch returned
        // before the intent was applied. The knob is the palette size (256..8),
        // which media::GifEncoder takes; the fit loop overrides it per attempt.
        applyQualityIntent(plan.config.codec, aBucket, plan.config.encOptions, &plan.notes);
        return plan;
    }

    QString err;
    plan.config = media::VideoEncoder::makeConfig(aTarget.container, codec, aTarget.pixFmt,
                                                  plan.alphaEnabled, plan.size.width(),
                                                  plan.size.height(), plan.fps, 0, &err);
    if (plan.config.codec.isEmpty()) {
        plan.error = QStringLiteral("%1: %2").arg(aTarget.label, err);
        return plan;
    }

    // The resolved pixel format must be genuinely ENCODABLE, not merely
    // advertised. Codecs list formats they then refuse: libx265 advertises
    // yuva420p and avcodec_open2 fails with ENOSYS, so makeConfig's static
    // compatibility check is not sufficient. Verify by probe, before the config
    // ever reaches open().
    if (!media::ffmpeg::encoderSupportsPixFormatUsable(plan.config.codec, plan.config.pixFmt)) {
        const bool alphaRequired = (aTarget.alpha == Capability::Required);
        QString err2;
        const media::VideoEncoder::Config fallback = media::VideoEncoder::makeConfig(
            aTarget.container, plan.config.codec, QString(), false, plan.size.width(),
            plan.size.height(), plan.fps, 0, &err2);
        const bool fallbackOk = !fallback.codec.isEmpty() &&
                                media::ffmpeg::encoderSupportsPixFormatUsable(fallback.codec,
                                                                              fallback.pixFmt);

        if (alphaRequired) {
            // Dropping alpha here would hand the user a file the platform
            // rejects, with no symptom until upload. Refuse and name the
            // alternative instead.
            plan.error = QCoreApplication::translate(
                             "ExportTargets",
                             "%1 requires transparency, but '%2' cannot encode an alpha channel "
                             "in this build (it advertises %3 and then refuses it). Use a "
                             "destination whose codec carries alpha: WebM/VP9, APNG, or FFV1.")
                             .arg(aTarget.label, plan.config.codec, plan.config.pixFmt);
            return plan;
        }
        if (!fallbackOk) {
            plan.error = QCoreApplication::translate(
                         "ExportTargets",
                         "%1: %2 could not encode %3 and no fallback worked (%4)")
                             .arg(aTarget.id, plan.config.codec, plan.config.pixFmt, err2);
            return plan;
        }
        plan.alphaEnabled = false;
        plan.notes << QCoreApplication::translate(
                          "ExportTargets",
                          "Transparency dropped: '%1' advertises %2 but cannot encode it here, "
                          "so %3 is used instead.")
                          .arg(plan.config.codec, plan.config.pixFmt,
                               fallback.pixFmt.isEmpty()
                                   ? QCoreApplication::translate("ExportTargets",
                                                                 "the encoder default")
                                                         : fallback.pixFmt);
        plan.config = fallback;
    }

    plan.config.outputPath = aRequest.outputPath;
    plan.config.fit = fitMode; // makeConfig() replaced the config; see above
    plan.config.encOptions = aTarget.encOptions;
    plan.config.muxerOptions = aTarget.muxerOptions;
    // The loop count is a MUXER option on APNG/WebP: `plays` (0 infinite,
    // 1 once, N plays) and `loop` (0 infinite, 1 once, N iterations). The raw
    // value maps directly; -1 ("play once") writes the muxer's 1. A container
    // without a loop field never receives the option.
    const QString loopContainer = plan.config.container.toLower();
    if (loopContainer == QLatin1String("apng") || loopContainer == QLatin1String("webp")) {
        const int raw = plan.loopCount < 0 ? 1 : plan.loopCount;
        plan.config.muxerOptions.insert(
            loopContainer == QLatin1String("apng") ? QStringLiteral("plays")
                                                   : QStringLiteral("loop"),
            QString::number(raw));
    }
    // The stream codec tag, gated by the optional family qualifier on the
    // element (ruling 2026-10-03: tag hvc1 whenever HEVC lands in an mp4/mov,
    // and nothing else changes).
    //
    // The witness is plan.config.codec — the encoder that will ACTUALLY be
    // encoded, after resolveEncoderName()'s same-family substitution and the
    // pixfmt fallback just above (which replaces the whole config, so reading a
    // local captured earlier would answer for a codec we are no longer using).
    // It is non-empty here: the empty case returned at the makeConfig() error
    // above. formatKeyForEncoder() is the same canonicalizer the codec
    // resolution itself uses (the `c.format` comparison above), so the
    // destination's qualifier and this witness speak one vocabulary.
    plan.config.codecTag = (aTarget.codecTagCodec.isEmpty() ||
                            aTarget.codecTagCodec == formatKeyForEncoder(plan.config.codec))
                               ? aTarget.codecTag
                               : QString();

    // The user's quality intent, applied through the codec's OWN knob.
    //
    // Without this the Quality selector was inert for every destination whose
    // codec is fixed — ten of the fourteen rows — because the bucket only ever
    // chose the codec, and the codec here is dictated by the platform. "Smaller
    // file" and "Best quality" then produced identical instructions.
    //
    // The knob is the private encoder option the table names ('crf' for the
    // VP9/AV1/x264/x265 families, 'quality' for WebP), NOT
    // media::VideoEncoder::Config::quality: that shorthands a 0-100 value onto
    // crf for H.264/H.265 only and is ignored for everything else, so it could
    // never have covered WebP or ProRes.
    //
    // RATE CONTROL: a target-bitrate encode is the other professional mode, and
    // it is mutually exclusive with the quality intent. A codec with no quality
    // knob has no choice. Writing both would let x264's CRF silently replace the
    // rate the user asked for (libx264 prefers CRF when both are set).
    const ctrl::QualityControl qualityControl = ctrl::qualityControlForCodec(plan.config.codec);
    // Bitrate mode needs a rate the ENCODER actually has. A codec without a
    // quality knob is bitrate-driven only when it has rate control at all:
    // FFV1/APNG/ProRes have none, and a synthetic rate there would make the fit
    // loop probe sixteen identical files.
    const bool rateControlAvailable =
        ctrl::exporting::encoderHasRateControl(plan.config.codec);
    plan.bitrateMode = rateControlAvailable
                       && (aRequest.rateControl == 1 || qualityControl.option.isEmpty());
    if (plan.bitrateMode) {
        // 0 = Auto = the encoder's own default rate. The fit loop derives a
        // starting rate from the cap when a capped export has none.
        plan.config.bitrate =
            aRequest.videoBitrateKbps > 0 ? aRequest.videoBitrateKbps * 1000 : 0;
        if (aRequest.twoPass && plan.config.bitrate <= 0) {
            plan.notes << QCoreApplication::translate(
                              "ExportTargets",
                              "Two-pass was not applied: it needs a target bitrate. Set one, or "
                              "turn two-pass off.");
        }
    } else {
        applyQualityIntent(plan.config.codec, aBucket, plan.config.encOptions, &plan.notes);
    }
    // Enforce the audio capability here, not by convention. Telegram rejects a
    // video sticker that carries an audio stream, so a forbidden capability has
    // to actively strip the audio config rather than rely on the caller
    // remembering not to call setAudio().
    // Audio presence is DERIVED, not requested: project has it, user didn't mute,
    // destination permits it. Because the only user intent is `mute` (a
    // restriction), it can never conflict with a destination that forbids audio
    // — so there is nothing to enforce and nothing to silently deny.
    const QString acodec = aTarget.audioSpec.codec.isEmpty() ? audioCodecForContainer(aTarget.container)
                                                         : aTarget.audioSpec.codec;
    // Per-destination audio parameters, with defaults where unspecified.
    // Precedence: an explicit Advanced override, then the destination's pinned
    // spec, then the request's last-resort default. The override is allowed —
    // Advanced is where a professional takes control — but when it contradicts a
    // value the destination PINS, the plan records the contract it broke so the
    // summary can state it (same model as the format override).
    const int pinnedChannels = aTarget.audioSpec.channels > 0 ? aTarget.audioSpec.channels : 0;
    const int pinnedRate = aTarget.audioSpec.sampleRate > 0 ? aTarget.audioSpec.sampleRate : 0;
    const int channels = aRequest.audioChannelsOverride > 0
                             ? aRequest.audioChannelsOverride
                             : (pinnedChannels > 0 ? pinnedChannels : aRequest.audioChannels);
    const int rate = aRequest.audioSampleRateOverride > 0
                         ? aRequest.audioSampleRateOverride
                         : (pinnedRate > 0 ? pinnedRate : aRequest.audioSampleRate);
    if (aRequest.audioChannelsOverride > 0 && pinnedChannels > 0
        && aRequest.audioChannelsOverride != pinnedChannels) {
        plan.audioChannelsOverridden = true;
        plan.audioChannelsExpected = pinnedChannels;
    }
    if (aRequest.audioSampleRateOverride > 0 && pinnedRate > 0
        && aRequest.audioSampleRateOverride != pinnedRate) {
        plan.audioSampleRateOverridden = true;
        plan.audioSampleRateExpected = pinnedRate;
    }
    const int bitrate =
        aRequest.audioBitrateKbps > 0
            ? aRequest.audioBitrateKbps * 1000
            : (aTarget.audioSpec.bitrate > 0 ? aTarget.audioSpec.bitrate : 128000);
    // Audio encoders are software, so plain availability is enough here (the
    // "listed but unusable" problem is specific to hardware encoders).
    const bool codecUsable =
        !acodec.isEmpty() && media::ffmpeg::encoderAvailable(acodec.toUtf8().constData());
    const bool projectHasExportableAudio = aRequest.exportableAudioTracks > 0;
    const bool includeAudio = (aTarget.audio != Capability::Forbidden) &&
                              projectHasExportableAudio && !aRequest.mute && codecUsable;
    plan.audioEnabled = includeAudio;

    if (includeAudio) {
        // The layout must be one the encoder can actually OPEN with. A control
        // that offers a value the encoder refuses would move the failure to the
        // middle of a render, after the frames were counted on; this is the
        // same rule as the container/codec check, applied to audio. libopus is
        // the live case: it accepts 48000/24000/16000/12000/8000 and refuses
        // 44100 at avcodec_open2. An encoder that declares no list makes no
        // claim, and is not refused.
        const QList<int> rates = media::ffmpeg::audioEncoderSampleRates(acodec);
        if (!rates.isEmpty() && !rates.contains(rate)) {
            QStringList rateNames;
            rateNames.reserve(rates.size());
            for (int r : rates) rateNames << QString::number(r);
            plan.error = QCoreApplication::translate(
                             "ExportTargets",
                             "%1 does not accept %2 Hz audio. Choose %3.")
                             .arg(acodec)
                             .arg(rate)
                             .arg(rateNames.join(QStringLiteral(" / ")));
            plan.errorField = QStringLiteral("advanced.audioRate");
            return plan;
        }
        const QList<int> channelsSupported = media::ffmpeg::audioEncoderChannelCounts(acodec);
        if (!channelsSupported.isEmpty() && !channelsSupported.contains(channels)) {
            plan.error = QCoreApplication::translate(
                             "ExportTargets",
                             "%1 does not accept %n-channel audio.",
                             nullptr, channels)
                             .arg(acodec);
            plan.errorField = QStringLiteral("advanced.audioChannels");
            return plan;
        }
        plan.config.audioCodec = acodec;
        plan.config.audioChannels = channels;
        plan.config.audioSampleRate = rate;
        plan.config.audioBitrate = bitrate;
    } else {
        plan.config.audioCodec.clear();
        plan.config.audioChannels = 0;
        plan.config.audioSampleRate = 0;
        // State the reason only when there WAS audio to leave out — otherwise
        // this is noise on every silent project.
        if (projectHasExportableAudio && !aRequest.mute &&
            aTarget.audio == Capability::Forbidden) {
            plan.notes << QCoreApplication::translate(
                              "ExportTargets", "No sound: %1 does not accept an audio track.")
                              .arg(aTarget.label);
        }
        if (aTarget.audio == Capability::Required && !projectHasExportableAudio) {
            plan.notes << QCoreApplication::translate(
                              "ExportTargets",
                              "WARNING: %1 expects sound but this project has no audio track.")
                              .arg(aTarget.label);
        }
    }
    return plan;
}

} // namespace ctrl
