#include "gui/export/ExportFormModel.h"

#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>

#include "ctrl/export/EncoderOptions.h"
#include "ctrl/export/ExportPlanner.h"
#include "media/FFmpegHelpers.h"

namespace gui {

namespace {

int evenUp(int aValue) { return aValue % 2 ? aValue + 1 : aValue; }
int evenFloor(int aValue) {
    if (aValue < 2) return 2;
    return aValue % 2 ? aValue - 1 : aValue;
}

// Fit `source`'s aspect inside a box, even dimensions, never enlarging beyond the
// box. A preset names a box ("1080p") and the project's shape answers inside it;
// a portrait animation does not become landscape because 1080p is 1920x1080.
QSize fitAspect(const QSize& aSource, int aBoxW, int aBoxH) {
    if (!aSource.isValid() || aSource.isEmpty()) return QSize(aBoxW, aBoxH);
    const double scale = std::min(double(aBoxW) / aSource.width(), double(aBoxH) / aSource.height());
    return QSize(std::max(2, evenFloor(int(std::lround(aSource.width() * scale)))),
                 std::max(2, evenFloor(int(std::lround(aSource.height() * scale)))));
}

// A destination remembered on another OS is not a destination this machine
// offers: the picker hides it, so restoring the id would leave the form on a
// hidden row that cannot plan. Unknown ids keep their old behaviour (the label
// says what was asked for); a known row whose platform is unavailable falls back
// to Custom format.
QString availableDestinationId(const QString& aId) {
    if (aId.isEmpty()) return aId;
    const ctrl::ExportTarget target =
        ctrl::ExportTargets::find(ctrl::ExportTargets::load(), aId);
    if (!target.id.isEmpty() && !ctrl::platformSupported(target.platform)) return QString();
    return aId;
}

QString severityName(ctrl::exporting::ValidationSeverity aSeverity) {
    using ctrl::exporting::ValidationSeverity;
    switch (aSeverity) {
    case ValidationSeverity::Error: return QStringLiteral("error");
    case ValidationSeverity::Warning: return QStringLiteral("warning");
    case ValidationSeverity::Info: break;
    }
    return QStringLiteral("info");
}

QString defaultOutputDirectory() {
    QString dir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (dir.isEmpty()) dir = QStandardPaths::writableLocation(QStandardPaths::HomeLocation);
    if (dir.isEmpty()) dir = QDir::currentPath();
    return dir;
}

// The audio sample rates this window offers, in ascending order: 32 kHz (small
// files), 44.1 kHz (music), 48 kHz (delivery) and 96 kHz (mastering). The list
// is intersected with the resolved encoder's OWN declared rates, so a control
// can never offer a value avcodec will refuse after the render has started.
QList<int> professionalAudioRates() { return {32000, 44100, 48000, 96000}; }

QString kilohertzLabel(int aRate) {
    const double khz = double(aRate) / 1000.0;
    const QString number = (khz == std::floor(khz))
                               ? QString::number(int(khz))
                               : QString::number(khz, 'g', 3);
    return QCoreApplication::translate("gui::ExportFormModel", "%1 kHz").arg(number);
}

// The combo shape every Advanced row uses: { label, value } maps.
QVariantList choiceList(const QList<ctrl::exporting::EncoderChoice>& aChoices) {
    QVariantList out;
    out.reserve(aChoices.size());
    for (const auto& choice : aChoices) {
        QVariantMap row;
        row.insert(QStringLiteral("label"), choice.label);
        row.insert(QStringLiteral("value"), choice.value);
        out << row;
    }
    return out;
}

bool choiceHasValue(const QList<ctrl::exporting::EncoderChoice>& aChoices, int aValue) {
    for (const auto& choice : aChoices) {
        if (choice.value == aValue) return true;
    }
    return false;
}

// The document name without a project-file extension ("walk.anie" -> "walk").
QString baseNameOf(const QString& aName) {
    const QFileInfo info(aName);
    const QString base = info.completeBaseName();
    return base.isEmpty() ? aName : base;
}

ctrl::exporting::OverwritePolicy policyFromToken(const QString& aToken, bool* aKnown = nullptr) {
    using ctrl::exporting::OverwritePolicy;
    const QString token = aToken.trimmed().toLower();
    if (aKnown) *aKnown = true;
    if (token == QLatin1String("replace")) return OverwritePolicy::Replace;
    if (token == QLatin1String("keepboth") || token == QLatin1String("keep-both")
        || token == QLatin1String("keep_both")) {
        return OverwritePolicy::KeepBoth;
    }
    if (token != QLatin1String("ask") && aKnown) *aKnown = false;
    return OverwritePolicy::Ask;
}

QString policyToken(ctrl::exporting::OverwritePolicy aPolicy) {
    using ctrl::exporting::OverwritePolicy;
    switch (aPolicy) {
    case OverwritePolicy::Replace: return QStringLiteral("replace");
    case OverwritePolicy::KeepBoth: return QStringLiteral("keepBoth");
    case OverwritePolicy::Ask: break;
    }
    return QStringLiteral("ask");
}

// What is wrong with a typed name as a FILE name. The field asks for one name,
// not a path: a separator, a reserved device name or a trailing dot are refused
// here with the rule stated, instead of failing inside the writer with an OS
// message. `aMaximumBytes` is the room the artifact's own extension (and, for a
// sequence, the frame digits) leaves inside the filesystem's 255-byte limit.
QString outputNameProblem(const QString& aName, int aMaximumBytes) {
    const auto tr = [](const char* aText) {
        return QCoreApplication::translate("gui::ExportFormModel", aText);
    };
    if (aName.trimmed().isEmpty()) return tr("Give the export a name.");
    if (aName.contains(QLatin1Char('/')) || aName.contains(QLatin1Char('\\'))) {
        return tr("The name cannot contain a path separator; the folder is chosen above.");
    }
    if (aName == QLatin1String(".") || aName == QLatin1String("..")) {
        return tr("\".\" and \"..\" are not file names.");
    }
    // Windows' own invalid set. This application ships there, and a file named
    // "a:b.mp4" is a name no Windows machine can open - refusing it here costs
    // nothing and prevents a file that only works on the machine that made it.
    for (const QChar c : QStringLiteral(":*?\"<>|")) {
        if (aName.contains(c)) {
            return tr("The name cannot contain any of : * ? \" < > |.");
        }
    }
    for (const QChar c : aName) {
        if (c.unicode() < 0x20 || c.unicode() == 0x7f) {
            return tr("The name contains a control character.");
        }
    }
    if (aName.endsWith(QLatin1Char(' ')) || aName.endsWith(QLatin1Char('.'))) {
        return tr("The name cannot end with a space or a period.");
    }
    // Windows reserves these for devices, with or without an extension. A name
    // that cannot be written on one of the systems this application runs on is
    // not a name this form should accept quietly.
    static const QSet<QString> reserved = {
        QStringLiteral("CON"),  QStringLiteral("PRN"),  QStringLiteral("AUX"),
        QStringLiteral("NUL"),  QStringLiteral("COM1"), QStringLiteral("COM2"),
        QStringLiteral("COM3"), QStringLiteral("COM4"), QStringLiteral("COM5"),
        QStringLiteral("COM6"), QStringLiteral("COM7"), QStringLiteral("COM8"),
        QStringLiteral("COM9"), QStringLiteral("LPT1"), QStringLiteral("LPT2"),
        QStringLiteral("LPT3"), QStringLiteral("LPT4"), QStringLiteral("LPT5"),
        QStringLiteral("LPT6"), QStringLiteral("LPT7"), QStringLiteral("LPT8"),
        QStringLiteral("LPT9"),
    };
    const QString device = aName.section(QLatin1Char('.'), 0, 0).trimmed().toUpper();
    if (reserved.contains(device)) {
        return QCoreApplication::translate(
                   "gui::ExportFormModel",
                   "\"%1\" is a reserved device name on Windows; choose another name.")
            .arg(aName);
    }
    if (aName.toUtf8().size() > aMaximumBytes) {
        return tr("The name is too long for a file name with this extension.");
    }
    return QString();
}

// The first free "name (2).ext" beside `aPath`, mirroring OutputTransaction's
// KeepBoth choice so the summary can state the name before the job runs.
QString freeNameFor(const QString& aPath) {
    const QFileInfo info(aPath);
    const QString dir = info.absolutePath();
    const QString base = info.completeBaseName();
    const QString suffix = info.suffix();
    for (int i = 2; i < 10000; ++i) {
        const QString candidate = dir + QLatin1Char('/') + base + QStringLiteral(" (%1)").arg(i)
                                  + (suffix.isEmpty() ? QString() : QLatin1Char('.') + suffix);
        if (!QFileInfo::exists(candidate)) return candidate;
    }
    return aPath;
}

// A stem that already ends in another artifact's extension. The file will carry
// BOTH (the artifact owns the last one); that is valid, but it is not what
// "cat.mov" usually means, so the form says it instead of leaving the user to
// discover "cat.mov.mp4" on disk. Only known media suffixes are recognised, so
// "clip.v2" is a name, not a complaint.
QString foreignExtensionWarning(const QString& aName, const QString& aArtifactExtension) {
    const int dot = aName.lastIndexOf(QLatin1Char('.'));
    if (dot <= 0 || dot == aName.size() - 1) return QString();
    const QString ext = aName.mid(dot + 1).toLower();
    if (ext == aArtifactExtension.toLower()) return QString();
    static const QSet<QString> media = {
        QStringLiteral("mp4"),  QStringLiteral("mkv"),  QStringLiteral("mov"),
        QStringLiteral("webm"), QStringLiteral("gif"),  QStringLiteral("png"),
        QStringLiteral("jpg"),  QStringLiteral("jpeg"), QStringLiteral("webp"),
        QStringLiteral("bmp"),  QStringLiteral("tif"),  QStringLiteral("tiff"),
        QStringLiteral("avif"), QStringLiteral("apng"), QStringLiteral("m4v"),
        QStringLiteral("ogv"),
    };
    if (!media.contains(ext)) return QString();
    return QCoreApplication::translate(
               "gui::ExportFormModel",
               "The name already ends in .%1; the file will be named \"%2.%3\".")
        .arg(ext, aName, aArtifactExtension);
}

} // namespace

// ===========================================================================
// ValidationIssueModel
// ===========================================================================
ValidationIssueModel::ValidationIssueModel(QObject* aParent) : QAbstractListModel(aParent) {}

int ValidationIssueModel::rowCount(const QModelIndex& aParent) const {
    return aParent.isValid() ? 0 : mIssues.size();
}

int ValidationIssueModel::errorCount() const {
    int n = 0;
    for (const auto& issue : mIssues) {
        if (issue.severity == ctrl::exporting::ValidationSeverity::Error) ++n;
    }
    return n;
}

int ValidationIssueModel::warningCount() const {
    int n = 0;
    for (const auto& issue : mIssues) {
        if (issue.severity == ctrl::exporting::ValidationSeverity::Warning) ++n;
    }
    return n;
}

void ValidationIssueModel::setIssues(
    const QList<ctrl::exporting::ValidationIssue>& aIssues) {
    beginResetModel();
    mIssues = aIssues;
    endResetModel();
    emit countChanged();
}

QVariant ValidationIssueModel::data(const QModelIndex& aIndex, int aRole) const {
    if (!aIndex.isValid() || aIndex.row() < 0 || aIndex.row() >= mIssues.size()) return QVariant();
    const auto& issue = mIssues.at(aIndex.row());
    switch (aRole) {
    case FieldRole:    return issue.fieldId;
    case MessageRole:  return issue.message;
    case DetailRole:   return issue.detail;
    case SeverityRole: return severityName(issue.severity);
    default:           return QVariant();
    }
}

QHash<int, QByteArray> ValidationIssueModel::roleNames() const {
    return {
        {FieldRole, "field"},
        {MessageRole, "message"},
        {DetailRole, "detail"},
        {SeverityRole, "severity"},
    };
}

bool ValidationIssueModel::hasError(const QString& aFieldId) const {
    for (const auto& issue : mIssues) {
        if (issue.fieldId == aFieldId
            && issue.severity == ctrl::exporting::ValidationSeverity::Error) {
            return true;
        }
    }
    return false;
}

QString ValidationIssueModel::messageFor(const QString& aFieldId) const {
    for (const auto& issue : mIssues) {
        if (issue.fieldId == aFieldId) return issue.message;
    }
    return QString();
}

QString ValidationIssueModel::warningFor(const QString& aFieldId) const {
    for (const auto& issue : mIssues) {
        if (issue.fieldId == aFieldId
            && issue.severity == ctrl::exporting::ValidationSeverity::Warning) {
            return issue.message;
        }
    }
    return QString();
}

// ===========================================================================
// ExportRangeListModel
// ===========================================================================
ExportRangeListModel::ExportRangeListModel(QObject* aParent) : QAbstractListModel(aParent) {}

int ExportRangeListModel::rowCount(const QModelIndex& aParent) const {
    return aParent.isValid() ? 0 : mRanges.size();
}

QVariant ExportRangeListModel::data(const QModelIndex& aIndex, int aRole) const {
    if (!aIndex.isValid() || aIndex.row() < 0 || aIndex.row() >= mRanges.size()) return QVariant();
    const ctrl::FrameRange& range = mRanges.at(aIndex.row());
    switch (aRole) {
    case FirstRole: return range.first;
    case LastRole:  return range.last;
    case FirstNameRole:
        return QCoreApplication::translate("gui::ExportFormModel", "First frame %1").arg(range.first);
    case LastNameRole:
        return QCoreApplication::translate("gui::ExportFormModel", "Last frame %1").arg(range.last);
    case CanRemoveRole: return mRanges.size() > 1;
    default:            return QVariant();
    }
}

QHash<int, QByteArray> ExportRangeListModel::roleNames() const {
    return {
        {FirstRole, "first"},
        {LastRole, "last"},
        {FirstNameRole, "firstName"},
        {LastNameRole, "lastName"},
        {CanRemoveRole, "canRemove"},
    };
}

void ExportRangeListModel::setRanges(const QList<ctrl::FrameRange>& aRanges) {
    beginResetModel();
    mRanges = aRanges;
    endResetModel();
    emit countChanged();
    emit rangesChanged();
}

void ExportRangeListModel::setProjectExtent(int aFirst, int aLast) {
    mProjectFirst = aFirst;
    mProjectLast = aLast;
    {
        bool moved = false;
        for (ctrl::FrameRange& r : mRanges) {
            const int first = std::clamp(r.first, mProjectFirst, mProjectLast);
            const int last = std::clamp(r.last, mProjectFirst, mProjectLast);
            if (first != r.first || last != r.last) {
                r.first = std::min(first, last);
                r.last = std::max(first, last);
                moved = true;
            }
        }
        if (moved && !mRanges.isEmpty()) {
            emit dataChanged(index(0), index(mRanges.size() - 1));
            emit rangesChanged();
        }
    }
}

void ExportRangeListModel::addRange(int aLastFrame) {
    // A new range is the frame the user is looking at, or the project's last frame
    // when a caller has no playhead: never an empty row that reads as an error.
    const int last = std::clamp(aLastFrame, mProjectFirst, mProjectLast);
    const int first = std::min(last, std::max(mProjectFirst, last - 23));
    if (mRanges.isEmpty()) {
        mRanges.append(ctrl::FrameRange{first, last});
    } else {
        mRanges.append(ctrl::FrameRange{first, last});
    }
    emit countChanged();
    emit rangesChanged();
    emit dataChanged(index(0), index(mRanges.size() - 1));
}

void ExportRangeListModel::removeRange(int aIndex) {
    if (aIndex < 0 || aIndex >= mRanges.size() || mRanges.size() <= 1) return;
    beginRemoveRows(QModelIndex(), aIndex, aIndex);
    mRanges.removeAt(aIndex);
    endRemoveRows();
    emit countChanged();
    emit rangesChanged();
    if (!mRanges.isEmpty()) emit dataChanged(index(0), index(mRanges.size() - 1));
}

void ExportRangeListModel::setRangeFirst(int aIndex, int aValue) {
    if (aIndex < 0 || aIndex >= mRanges.size()) return;
    ctrl::FrameRange& r = mRanges[aIndex];
    const int value = std::clamp(aValue, mProjectFirst, mProjectLast);
    // The field is a bound pair: typing first > last swaps them rather than
    // leaving a range the plan would reject. A range is directional, not signed.
    if (value > r.last) r.last = value;
    r.first = value;
    emit dataChanged(index(aIndex), index(aIndex));
    emit rangesChanged();
}

void ExportRangeListModel::setRangeLast(int aIndex, int aValue) {
    if (aIndex < 0 || aIndex >= mRanges.size()) return;
    ctrl::FrameRange& r = mRanges[aIndex];
    const int value = std::clamp(aValue, mProjectFirst, mProjectLast);
    if (value < r.first) r.first = value;
    r.last = value;
    emit dataChanged(index(aIndex), index(aIndex));
    emit rangesChanged();
}

int ExportRangeListModel::spanFirst() const {
    int first = INT32_MAX;
    for (const ctrl::FrameRange& r : mRanges) first = std::min(first, r.first);
    return mRanges.isEmpty() ? mProjectFirst : first;
}

int ExportRangeListModel::spanLast() const {
    int last = INT32_MIN;
    for (const ctrl::FrameRange& r : mRanges) last = std::max(last, r.last);
    return mRanges.isEmpty() ? mProjectLast : last;
}

// ===========================================================================
// ExportFormModel
// ===========================================================================
ExportFormModel::ExportFormModel(const Init& aInit, QObject* aParent)
    : QObject(aParent), mInit(aInit), mViewportBackground(aInit.viewportBackground) {
    mRanges.setProjectExtent(aInit.projectFirstFrame, aInit.projectLastFrame);
    if (!aInit.ranges.isEmpty()) {
        mRanges.setRanges(aInit.ranges);
    } else {
        mRanges.setRanges({ctrl::FrameRange{aInit.projectFirstFrame, aInit.projectLastFrame}});
    }

    const QSize native = aInit.nativeSize.isValid() && !aInit.nativeSize.isEmpty()
                             ? aInit.nativeSize
                             : QSize(1920, 1080);
    mInit.nativeSize = native;
    mWidth = aInit.requestedSize.isValid() && !aInit.requestedSize.isEmpty()
                 ? aInit.requestedSize.width()
                 : native.width();
    mHeight = aInit.requestedSize.isValid() && !aInit.requestedSize.isEmpty()
                  ? aInit.requestedSize.height()
                  : native.height();
    mLockRatio = native;
    mKeepAspectRatio = aInit.keepAspectRatio;

    // Which preset the remembered pair came from, so the combo opens on the
    // answer the user last gave instead of always reading "Custom".
    mSizePreset = QStringLiteral("custom");
    if (mWidth == native.width() && mHeight == native.height()) {
        mSizePreset = QStringLiteral("project");
    } else if (QSize(mWidth, mHeight) == fitAspect(native, 1920, 1080)) {
        mSizePreset = QStringLiteral("1080");
    } else if (QSize(mWidth, mHeight) == fitAspect(native, 1280, 720)) {
        mSizePreset = QStringLiteral("720");
    } else if (mWidth == 1080 && mHeight == 1080) {
        mSizePreset = QStringLiteral("square");
    }

    mQualityIndex = std::clamp(aInit.qualityIndex, 0, 3);
    mFps = aInit.fps > 0 ? aInit.fps : (aInit.nativeFps > 0 ? aInit.nativeFps : 24);
    mTransparency = aInit.transparency;
    mTransparencyPreference = aInit.transparency;
    mSizeCapBytes = std::max<qint64>(0, aInit.sizeCapBytes);
    mImageQuality = std::clamp(aInit.imageQuality, -1, 100);
    mCustomPalette = aInit.customPalette;
    mPalettePath = aInit.palettePath;
    mLoopCount = aInit.loopCount;
    if (!aInit.loop && mLoopCount == 0) mLoopCount = -1;
    mFitUnderLimit = aInit.fitUnderLimit;
    mFitQuality = aInit.fitQuality;
    mFitScale = aInit.fitScale;
    mFitFrames = aInit.fitFrames;
    mBitrateKbps = std::max(0, aInit.manualBitrateKbps);
    mSpec.manualBitrateKbps = mBitrateKbps;

    // ---- the output name and folder ---------------------------------------
    mOutputDirectory = aInit.outputDirectory;
    if (mOutputDirectory.isEmpty() || !QFileInfo(mOutputDirectory).isDir()) {
        mOutputDirectory = defaultOutputDirectory();
    }
    mOutputName = aInit.outputName;
    if (mOutputName.isEmpty()) {
        mOutputName = baseNameOf(aInit.projectName.isEmpty() ? QStringLiteral("Export")
                                                             : aInit.projectName);
    }
    mSpec.output.startNumber = std::max(1, aInit.sequenceStart);
    mSpec.output.digits = std::clamp(aInit.sequenceDigits, 1, 9);
    mSpec.output.overwrite = policyFromToken(aInit.overwriteMode);
    mSpec.output.verify = true;
    mSpec.output.capture = ctrl::exporting::CapturePolicy::Stream;

    // ---- the persisted choices --------------------------------------------
    // A destination the caller remembered is restored by id below, unless this
    // machine does not offer that row's platform.
    mSpec.target.id = availableDestinationId(aInit.destinationId);
    if (mSpec.target.id.isEmpty()) {
        mSpec.manualContainer = aInit.manualContainer.isEmpty() ? QStringLiteral("mp4")
                                                                : aInit.manualContainer;
        mSpec.manualCodec = aInit.manualCodec;
    }
    mSpec.quality = qualityBucket();
    mSpec.mute = !aInit.includeSound;
    mAudioBitrateKbps = std::clamp(aInit.audioBitrateKbps, 0, 512);
    mAudioSampleRateOverride = aInit.audioSampleRateOverride > 0
                                   ? std::clamp(aInit.audioSampleRateOverride, 8000, 192000)
                                   : 0;
    mAudioChannelsOverride = std::clamp(aInit.audioChannelsOverride, 0, 2);
    mRateControl = std::clamp(aInit.rateControl, 0, 1);
    mRateControlExplicit = mRateControl == 1;
    mVideoProfile = std::max(0, aInit.videoProfile);
    mVideoLevel = std::max(0, aInit.videoLevel);
    mKeyframeInterval = std::clamp(aInit.keyframeInterval, 0, 10000);
    mMaxBitrateKbps = std::clamp(aInit.maxBitrateKbps, 0, 200000);
    mTwoPass = aInit.twoPass;
    mColorSpace = std::clamp(aInit.colorSpace, 0, 2);
    mColorRange = std::clamp(aInit.colorRange, 0, 2);

    refresh();
    loadPresetStore();
}

int ExportFormModel::sourceFps() const {
    return mInit.nativeFps > 0 ? mInit.nativeFps : 24;
}

ctrl::ExportRequest ExportFormModel::buildRequest() const {
    ctrl::ExportRequest request;
    request.sourceSize = mInit.nativeSize;
    request.sourceFps = sourceFps();
    request.requestedSize = QSize(mWidth, mHeight);
    request.fps = mFps;
    request.selection.ranges = mRanges.ranges();
    request.playhead = mInit.playhead;
    request.allowTransparency = mTransparency;
    request.exportableAudioTracks = mInit.exportableAudioTracks;
    request.mute = mSpec.mute;
    request.audioBitrateKbps = mAudioBitrateKbps;
    request.audioSampleRateOverride = mAudioSampleRateOverride;
    request.audioChannelsOverride = mAudioChannelsOverride;
    request.rateControl = mRateControl;
    request.videoBitrateKbps = mBitrateKbps;
    request.videoMaxBitrateKbps = mMaxBitrateKbps;
    request.videoProfile = mVideoProfile;
    request.videoLevel = mVideoLevel;
    request.keyframeInterval = mKeyframeInterval;
    request.twoPass = mTwoPass;
    request.colorSpace = mColorSpace;
    request.colorRange = mColorRange;
    request.viewportBackground = mViewportBackground;
    request.loopCount = mLoopCount;
    request.gifDither = mGifDither;
    request.gifPaletteMode = mGifPaletteMode;
    if (mCustomPalette && !mPalettePath.isEmpty() && QFileInfo(mPalettePath).isFile()) {
        request.gifPalettePath = mPalettePath;
    }
    if (mCodecPinned && mCodecIndex >= 0 && mCodecIndex < mCodecChoices.size()) {
        request.codec = mCodecChoices.at(mCodecIndex).encoder;
    }
    return request;
}

void ExportFormModel::setDestinationId(const QString& aNamedId) {
    const QString aId = availableDestinationId(aNamedId);
    if (mSpec.target.id == aId) return;
    mSpec.target = ctrl::ExportTarget();
    mSpec.target.id = aId;
    if (!aId.isEmpty()) {
        // Resolve now so a caller can read the label without a refresh in between.
        mSpec.target = ctrl::ExportTargets::find(ctrl::ExportTargets::load(), aId);
    }
    // A codec pin belonged to the destination the user left. So did any format
    // override: it was chosen against that destination's class. Custom mode
    // starts at MP4 again; the quality number is codec-specific and returns to
    // Auto with the codec it belonged to.
    mCodecPinned = false;
    mSpec.request.codec.clear();
    mSpec.manualCodec.clear();
    mCodecIndex = -1;
    mSpec.manualContainer = aId.isEmpty() ? QStringLiteral("mp4") : QString();
    // The rate-control mode and the target rate are not codec-specific: keep
    // them across destinations so switching from one H.264 preset to another
    // does not leave Target bitrate selected with an empty field.
    mQualityOverride = -1;
    mSpec.manualEncOptions.clear();
    emit destinationChanged();
    refresh();
    mPresetName.clear();
    loadPresetStore();
}

void ExportFormModel::applyDestination() {
    QString targetError;
    const ctrl::ExportTarget resolved = ctrl::exporting::ExportPlanner::resolveTarget(mSpec, &targetError);
    if (customFormat()) {
        mTarget = resolved;
        mDestinationLabel = QCoreApplication::translate("gui::ExportFormModel", "Custom format");
        mDestinationIconName.clear();
    } else {
        mTarget = resolved;
        if (mTarget.id.isEmpty()) {
            // An id the table no longer has. Keep the id as the label so the row
            // states what was asked for rather than going blank.
            mDestinationLabel = mSpec.target.id;
            mDestinationIconName.clear();
        } else {
            mDestinationLabel = mTarget.label;
            mDestinationIconName = mTarget.icon;
        }
    }
}

ctrl::Capability ExportFormModel::effectiveAlphaCapability() const {
    ctrl::Capability cap = mTarget.alpha;
    if (!mSpec.manualContainer.isEmpty()
        && (mTarget.artifact == ctrl::ArtifactKind::Still
            || mTarget.artifact == ctrl::ArtifactKind::Sequence)) {
        const QString requested = mSpec.manualContainer;
        const bool custom = customFormat();
        const bool overrides = custom
            || (requested != mTarget.container
                && requested != QLatin1String("image/") + mTarget.container);
        if (requested.startsWith(QLatin1String("image/")) && overrides) {
            const QString suffix = requested.mid(int(qstrlen("image/"))).toLower();
            if (!suffix.isEmpty()) {
                cap = (suffix == QLatin1String("jpg") || suffix == QLatin1String("jpeg"))
                          ? ctrl::Capability::Forbidden
                          : ctrl::Capability::Choice;
            }
        }
    }
    return cap;
}

bool ExportFormModel::transparencyLocked() const {
    const ctrl::Capability cap = effectiveAlphaCapability();
    return cap == ctrl::Capability::Required || cap == ctrl::Capability::Forbidden;
}

void ExportFormModel::refresh() {
    if (mRefreshing) return;
    mRefreshing = true;

    // The custom target's pixel format follows the transparency request, so the
    // request's own alpha answer must be current before the target is resolved.
    mSpec.request.allowTransparency = mTransparency;
    applyDestination();

    // A destination's alpha capability decides what the checkbox STARTS at. It
    // has to be applied BEFORE buildRequest()/planning, because the codec ladder
    // and the plan follow the answer (archive.master picks VP9 for alpha, AV1
    // without). DefaultOn/DefaultOff/Required/Forbidden are the destination's
    // pre-set/default answer; Choice keeps the remembered user preference. The
    // preference itself is not overwritten by a destination default, so visiting
    // a required or default-on row does not change what a Choice row starts at.
    // A still/sequence image format override changes the EFFECTIVE capability
    // (JPEG forbids alpha; PNG/WebP make it a choice), so the key includes that.
    const ctrl::Capability alphaCap = effectiveAlphaCapability();
    const bool alphaDestinationChanged =
        !mAlphaDestinationApplied || mSpec.target.id != mAlphaDestinationId
        || alphaCap != mAlphaCapability;
    if (alphaDestinationChanged) {
        switch (alphaCap) {
        case ctrl::Capability::Required:
        case ctrl::Capability::DefaultOn:
            mTransparency = true;
            break;
        case ctrl::Capability::Forbidden:
        case ctrl::Capability::DefaultOff:
            mTransparency = false;
            break;
        case ctrl::Capability::Choice:
            mTransparency = mTransparencyPreference;
            break;
        }
        mAlphaDestinationId = mSpec.target.id;
        mAlphaCapability = alphaCap;
        mAlphaDestinationApplied = true;
    }
    // Required/Forbidden are the destination's RULE on every refresh.
    if (alphaCap == ctrl::Capability::Required) {
        mTransparency = true;
    } else if (alphaCap == ctrl::Capability::Forbidden) {
        mTransparency = false;
    }
    mSpec.request.allowTransparency = mTransparency;
    clampRanges();

    // The request is built from the controls; the planner normalizes it and plans.
    ctrl::ExportRequest request = buildRequest();
    mSpec.request = request;
    mSpec.quality = qualityBucket();

    // Output policy that the planner reads (image quality) and the fit contract
    // the queue/spec carries must be current BEFORE planning, so the plan's
    // resolved quality text and fit metadata describe the same request.
    mSpec.output.path = outputPath();
    mSpec.output.imageStem = mOutputName;
    mSpec.output.imageQuality = mImageQuality;
    mSpec.fitUnderLimit = mFitUnderLimit;
    mSpec.fitQuality = mFitQuality;
    mSpec.fitScale = mFitScale;
    mSpec.fitFrames = mFitFrames;

    ctrl::exporting::ProjectFacts facts;
    facts.imageSize = mInit.nativeSize;
    facts.fps = sourceFps();
    facts.frameRange = util::Range(mInit.projectFirstFrame, mInit.projectLastFrame);
    mPlan = ctrl::exporting::ExportPlanner::planFor(facts, &mSpec);
    mRequest = mSpec.request;

    mArtifact = mPlan.ok() ? mPlan.artifact : mTarget.artifact;
    // The destination's caps trim the PLAN, never the user's requested frame
    // rate: visiting a 30 fps-capped destination must not persist 30 fps when
    // the user later picks an uncapped one. The base summary states the
    // effective output and reason before exporting.
    mFpsMaximum = 1000;
    updateSizeIndexFromRequest();
    rebuildArtifactRows();
    rebuildCodecChoices();

    // The output's shape depends on the artifact: a file for video/still, a
    // directory for a sequence.
    mSpec.output.path = outputPath();
    mSpec.output.imageStem = mOutputName;

    updateCollision();
    rebuildSummary();
    rebuildValidation();

    mRefreshing = false;
    emit planChanged();
    emit summaryChanged();
    emit issuesChanged();
    emit constraintsChanged();
    emit destinationChanged();
    emit sizeOptionsChanged();
    emit sizeChanged();
    emit formatOptionsChanged();
    emit codecOptionsChanged();
    emit outputChanged();
    emit qualityChanged();
    emit fpsChanged();
    emit soundChanged();
    emit transparencyChanged();
    emit qualityOverrideChanged();
    emit bitrateChanged();
    emit rateControlChanged();
    emit codecControlsChanged();
    emit audioLayoutChanged();
    emit audioLayoutOptionsChanged();
    emit imageQualityChanged();
    emit sizeCapChanged();
    emit sequenceOptionsChanged();
    emit loopChanged();
    emit fitChanged();
    emit paletteChanged();
    updatePresetModified();
}

void ExportFormModel::clampRanges() {
    mRanges.setProjectExtent(mInit.projectFirstFrame, mInit.projectLastFrame);
}

QString ExportFormModel::outputExtension() const {
    if (mPlan.ok()) return ctrl::exporting::ExportPlanner::artifactExtension(mPlan);
    // A plan that has not resolved yet still has to give the File row an
    // extension, or the field would jump from "name" to "name.mp4" as the user
    // types. Fall back to the artifact the target declares.
    if (mTarget.artifact != ctrl::ArtifactKind::Video) {
        return mTarget.container.isEmpty() ? QStringLiteral("png") : mTarget.container;
    }
    if (customFormat()) {
        const QString container = mSpec.manualContainer;
        if (container.startsWith(QLatin1String("image/"))) return container.mid(6);
        if (container.compare(QLatin1String("matroska"), Qt::CaseInsensitive) == 0)
            return QStringLiteral("mkv");
        if (container.compare(QLatin1String("quicktime"), Qt::CaseInsensitive) == 0)
            return QStringLiteral("mov");
        return container.isEmpty() ? QStringLiteral("mp4") : container;
    }
    return mTarget.container.isEmpty() ? QStringLiteral("mp4") : mTarget.container;
}

QString ExportFormModel::outputPath() const {
    if (mArtifact == ctrl::ArtifactKind::Sequence) return mOutputDirectory;
    return QDir(mOutputDirectory).filePath(mOutputName + QLatin1Char('.') + outputExtension());
}

QString ExportFormModel::fileText() const {
    const QString ext = outputExtension();
    if (mArtifact == ctrl::ArtifactKind::Sequence) {
        return QStringLiteral("%1%2.%3")
            .arg(mOutputName,
                 QString::number(mSpec.output.startNumber)
                     .rightJustified(mSpec.output.digits, QLatin1Char('0')),
                 ext);
    }
    return mOutputName + QLatin1Char('.') + ext;
}

QString ExportFormModel::directoryText() const { return mOutputDirectory; }

void ExportFormModel::setOutputDirectory(const QString& aDirectory) {
    if (mOutputDirectory == aDirectory) return;
    mOutputDirectory = aDirectory;
    emit outputChanged();
    refresh();
}

void ExportFormModel::setOutputName(const QString& aName) {
    QString name = aName;
    // A name the user typed WITH the artifact's own extension is the name plus the
    // row's suffix; storing it twice would write "cat.mp4.mp4". Any OTHER suffix
    // is part of the stem: the File row states the artifact's extension beside the
    // field, so "cat.mov" becomes "cat.mov.mp4" - the file is still an MP4, and
    // validation WARNs about the double extension rather than renaming silently.
    const QString suffix = QLatin1Char('.') + outputExtension();
    if (name.endsWith(suffix, Qt::CaseInsensitive)) {
        name.chop(suffix.size());
    }
    if (mOutputName == name) return;
    mOutputName = name;
    emit outputChanged();
    refresh();
}

QString ExportFormModel::overwriteMode() const {
    return policyToken(mSpec.output.overwrite);
}

void ExportFormModel::setOverwriteMode(const QString& aMode) {
    bool known = false;
    const ctrl::exporting::OverwritePolicy policy = policyFromToken(aMode, &known);
    if (!known || policy == mSpec.output.overwrite) return;
    mSpec.output.overwrite = policy;
    // The policy is part of the spec AND part of the sentence the summary shows;
    // both notifications name a real change, not the whole form.
    emit overwriteChanged();
    emit outputChanged();
}

QVariantList ExportFormModel::overwriteOptions() const {
    QVariantList out;
    const auto add = [&out](const QString& aToken, const QString& aLabel) {
        QVariantMap row;
        row.insert(QStringLiteral("value"), aToken);
        row.insert(QStringLiteral("label"), aLabel);
        out << row;
    };
    add(QStringLiteral("ask"), tr("Ask before replacing"));
    add(QStringLiteral("replace"), tr("Replace"));
    add(QStringLiteral("keepBoth"), tr("Keep both (number the new one)"));
    return out;
}

void ExportFormModel::updateCollision() {
    mCollisionPath.clear();
    if (mOutputName.trimmed().isEmpty()) return;

    if (mArtifact == ctrl::ArtifactKind::Sequence) {
        if (!QFileInfo(mOutputDirectory).isDir()) return;
        // The transaction's own pattern: the set is told apart from unrelated
        // files in the folder by the stem, the digit count and the extension.
        const QRegularExpression pattern(
            QStringLiteral("^%1\\d{%2}\\.%3$")
                .arg(QRegularExpression::escape(mOutputName))
                .arg(std::max(1, mSpec.output.digits))
                .arg(QRegularExpression::escape(outputExtension())));
        const QDir dir(mOutputDirectory);
        const QStringList names =
            dir.entryList(QStringList{mOutputName + QLatin1Char('*')}, QDir::Files);
        for (const QString& candidate : names) {
            if (pattern.match(candidate).hasMatch()) {
                mCollisionPath = dir.filePath(candidate);
                break;
            }
        }
        return;
    }

    const QString path = outputPath();
    if (!path.isEmpty() && QFileInfo::exists(path)) mCollisionPath = path;
}

bool ExportFormModel::needsOverwriteConfirmation() const {
    return mSpec.output.overwrite == ctrl::exporting::OverwritePolicy::Ask
           && !mCollisionPath.isEmpty();
}

QString ExportFormModel::overwriteText() const {
    using ctrl::exporting::OverwritePolicy;
    if (mCollisionPath.isEmpty()) return QString();
    const bool sequence = mArtifact == ctrl::ArtifactKind::Sequence;

    switch (mSpec.output.overwrite) {
    case OverwritePolicy::Ask:
        return sequence
                   ? tr("Numbered frames already exist in this folder. You will be asked before "
                        "they are replaced.")
                   : tr("%1 already exists. You will be asked before it is replaced.")
                         .arg(QFileInfo(mCollisionPath).fileName());
    case OverwritePolicy::Replace:
        return sequence
                   ? tr("Numbered frames already exist in this folder and will be replaced.")
                   : tr("%1 already exists and will be replaced.")
                         .arg(QFileInfo(mCollisionPath).fileName());
    case OverwritePolicy::KeepBoth:
        break;
    }

    if (sequence) {
        QString base = mOutputDirectory;
        while (base.size() > 1 && base.endsWith(QLatin1Char('/'))) base.chop(1);
        const QFileInfo info(base);
        if (info.fileName().isEmpty()) {
            return tr("Numbered frames already exist in this folder and the existing set is "
                      "kept.");
        }
        for (int i = 2; i < 10000; ++i) {
            const QString candidate =
                info.absolutePath() + QLatin1Char('/') + info.fileName()
                + QStringLiteral(" (%1)").arg(i);
            if (!QFileInfo::exists(candidate)) {
                return tr("Numbered frames already exist in this folder; the set will be "
                          "written to \"%1\" instead.")
                    .arg(QFileInfo(candidate).fileName());
            }
        }
        return tr("Numbered frames already exist in this folder and the existing set is kept.");
    }
    return tr("%1 already exists; the export will be saved as %2.")
        .arg(QFileInfo(mCollisionPath).fileName(),
             QFileInfo(freeNameFor(outputPath())).fileName());
}

QString ExportFormModel::overwriteQuestion() const {
    if (mCollisionPath.isEmpty()) return QString();
    if (mArtifact == ctrl::ArtifactKind::Sequence) {
        return tr("Numbered frames already exist in this folder. Replace them, or keep both?");
    }
    return tr("%1 already exists. Replace it, or keep both?")
        .arg(QFileInfo(mCollisionPath).fileName());
}

void ExportFormModel::setSequenceStart(int aValue) {
    const int value = std::max(1, aValue);
    if (mSpec.output.startNumber == value) return;
    mSpec.output.startNumber = value;
    // The collision pattern and the digit-fit rule are both functions of the
    // numbering, and neither goes through refresh(): re-state them here.
    updateCollision();
    rebuildValidation();
    emit sequenceOptionsChanged();
    emit outputChanged();
    emit issuesChanged();
}

void ExportFormModel::setSequenceDigits(int aValue) {
    const int value = std::clamp(aValue, 1, 9);
    if (mSpec.output.digits == value) return;
    mSpec.output.digits = value;
    updateCollision();
    rebuildValidation();
    emit sequenceOptionsChanged();
    emit outputChanged();
    emit issuesChanged();
}

// ---------------------------------------------------------------- size
QVariantList ExportFormModel::sizeOptions() const {
    QVariantList out;
    if (!mSizeEditable) {
        QVariantMap row;
        row.insert(QStringLiteral("id"), QStringLiteral("destination"));
        row.insert(QStringLiteral("label"),
                   QCoreApplication::translate("gui::ExportFormModel", "Destination size (%1 × %2)")
                       .arg(mPlan.ok() ? mPlan.size.width() : mWidth)
                       .arg(mPlan.ok() ? mPlan.size.height() : mHeight));
        out << row;
        return out;
    }
    const QSize native = mInit.nativeSize;
    // Each label is a full translate call: lupdate does not expand a helper, and a
    // preset table reached through one would be invisible to translators (the trap
    // the project's i18n notes call out).
    struct Preset { const char* id; QString label; QSize size; };
    const Preset presets[] = {
        { "project", QCoreApplication::translate("gui::ExportFormModel", "Project size"), native },
        { "1080", QCoreApplication::translate("gui::ExportFormModel", "1080p"),
          fitAspect(native, 1920, 1080) },
        { "720", QCoreApplication::translate("gui::ExportFormModel", "720p"),
          fitAspect(native, 1280, 720) },
        { "square", QCoreApplication::translate("gui::ExportFormModel", "Square"),
          QSize(1080, 1080) },
    };
    for (const Preset& p : presets) {
        QVariantMap row;
        row.insert(QStringLiteral("id"), QString::fromLatin1(p.id));
        row.insert(QStringLiteral("label"),
                   p.label + QStringLiteral(" (%1 × %2)")
                                 .arg(p.size.width())
                                 .arg(p.size.height()));
        out << row;
    }
    QVariantMap custom;
    custom.insert(QStringLiteral("id"), QStringLiteral("custom"));
    custom.insert(QStringLiteral("label"),
                  QCoreApplication::translate("gui::ExportFormModel", "Custom (%1 × %2)")
                      .arg(mWidth)
                      .arg(mHeight));
    out << custom;
    return out;
}

int ExportFormModel::sizeIndex() const {
    const QVariantList options = sizeOptions();
    for (int i = 0; i < options.size(); ++i) {
        if (options.at(i).toMap().value(QStringLiteral("id")).toString() == mSizePreset) return i;
    }
    return int(std::max<qsizetype>(0, options.size() - 1));
}

QSize ExportFormModel::presetSize(int aIndex) const {
    const QVariantList options = sizeOptions();
    if (aIndex < 0 || aIndex >= options.size()) return QSize(mWidth, mHeight);
    const QString id = options.at(aIndex).toMap().value(QStringLiteral("id")).toString();
    if (id == QLatin1String("project")) return mInit.nativeSize;
    if (id == QLatin1String("1080")) return fitAspect(mInit.nativeSize, 1920, 1080);
    if (id == QLatin1String("720")) return fitAspect(mInit.nativeSize, 1280, 720);
    if (id == QLatin1String("square")) return QSize(1080, 1080);
    return QSize(mWidth, mHeight);
}

void ExportFormModel::updateSizeIndexFromRequest() {
    const bool editable = mTarget.size.mode == ctrl::SizeMode::Free
                          || mTarget.size.mode == ctrl::SizeMode::Max;
    mSizeEditable = editable;
    if (!editable) {
        mSizePreset = QStringLiteral("destination");
        if (mPlan.ok()) {
            mWidth = mPlan.size.width();
            mHeight = mPlan.size.height();
        }
        return;
    }
    if (mSizePreset == QLatin1String("destination")) {
        // Leaving a dictating destination restores the user's own pair: the last
        // numbers on screen were the destination's, not theirs.
        mWidth = mInit.nativeSize.width();
        mHeight = mInit.nativeSize.height();
        mSizePreset = QStringLiteral("project");
    }
}

void ExportFormModel::applySizePreset() {
    if (mSizePreset == QLatin1String("destination")) return;
    mUpdatingSize = true;
    const QSize size = presetSize(sizeIndex());
    if (mSizePreset != QLatin1String("custom")) {
        mWidth = size.width();
        mHeight = size.height();
    }
    mUpdatingSize = false;
}

void ExportFormModel::setSizeIndex(int aIndex) {
    const QVariantList options = sizeOptions();
    if (aIndex < 0 || aIndex >= options.size()) return;
    const QString id = options.at(aIndex).toMap().value(QStringLiteral("id")).toString();
    if (id == mSizePreset) return;
    mSizePreset = id;
    applySizePreset();
    emit sizeChanged();
    refresh();
}

void ExportFormModel::setRequestedSize(const QSize& aSize) {
    mWidth = std::max(2, aSize.width());
    mHeight = std::max(2, aSize.height());
    mSizePreset = QStringLiteral("custom");
    for (const QVariant& v : sizeOptions()) {
        const QVariantMap row = v.toMap();
        const QString id = row.value(QStringLiteral("id")).toString();
        if (id == QLatin1String("custom") || id == QLatin1String("destination")) continue;
        if (presetSize(sizeOptions().indexOf(v)) == QSize(mWidth, mHeight)) {
            mSizePreset = id;
            break;
        }
    }
}

void ExportFormModel::setWidth(int aValue) {
    if (mUpdatingSize) return;
    const int value = std::max(2, evenUp(aValue));
    if (value == mWidth) return;
    mWidth = value;
    if (mKeepAspectRatio && mLockRatio.width() > 0) {
        mHeight = std::max(2, evenUp(int(std::lround(double(value) * mLockRatio.height()
                                                     / mLockRatio.width()))));
    }
    mSizePreset = QStringLiteral("custom");
    emit sizeChanged();
    refresh();
}

void ExportFormModel::setHeight(int aValue) {
    if (mUpdatingSize) return;
    const int value = std::max(2, evenUp(aValue));
    if (value == mHeight) return;
    mHeight = value;
    if (mKeepAspectRatio && mLockRatio.height() > 0) {
        mWidth = std::max(2, evenUp(int(std::lround(double(value) * mLockRatio.width()
                                                    / mLockRatio.height()))));
    }
    mSizePreset = QStringLiteral("custom");
    emit sizeChanged();
    refresh();
}

void ExportFormModel::setKeepAspectRatio(bool aOn) {
    if (mKeepAspectRatio == aOn) return;
    mKeepAspectRatio = aOn;
    if (aOn) mLockRatio = QSize(mWidth, mHeight);
    emit sizeChanged();
}

QString ExportFormModel::sizeText() const {
    if (!mPlan.ok()) return QStringLiteral("%1 × %2").arg(mWidth).arg(mHeight);
    return QStringLiteral("%1 × %2").arg(mPlan.size.width()).arg(mPlan.size.height());
}

QString ExportFormModel::previewRangeText() const {
    if (!mPlan.ok()) return QString();
    const QList<int> frames = mPlan.selection.indices();
    if (frames.isEmpty()) return QString();
    if (mArtifact == ctrl::ArtifactKind::Still || frames.size() == 1) {
        return tr("Frame %1").arg(frames.first());
    }

    const QList<ctrl::FrameRange>& ranges = mPlan.selection.ranges;
    const auto span = [](const ctrl::FrameRange& aRange) {
        return aRange.first == aRange.last
                   ? QStringLiteral("%1").arg(aRange.first)
                   : QStringLiteral("%1 to %2").arg(aRange.first).arg(aRange.last);
    };
    if (ranges.size() == 1 && ranges.first().valid()) {
        return tr("Frames %1").arg(span(ranges.first()));
    }
    if (ranges.size() == 2 && ranges.at(0).valid() && ranges.at(1).valid()) {
        return tr("Frames %1, %2").arg(span(ranges.at(0)), span(ranges.at(1)));
    }
    // More than two ranges: the set is the fact, the list would not fit a line.
    return tr("%n frame(s) from %1 ranges", nullptr, frames.size())
        .arg(mPlan.selection.rangeCount());
}


QString ExportFormModel::previewPaletteNote() const {
    if (!mPlan.ok() || !mPlan.gifPath) return QString();
    if (!mSpec.request.gifPalettePath.isEmpty()) {
        return tr("Colours are quantised to the chosen palette.");
    }
    if (mSpec.request.gifPaletteMode == 1) {
        return tr("Each sample is quantised to a GIF palette of its own.");
    }
    return tr("Colours are quantised to a GIF palette built from these frames.");
}

// ------------------------------------------------------------- quality
QStringList ExportFormModel::qualityLabels() const {
    // The base view's three answers, plus Lossless where a row actually keeps a
    // master (the archive class). A lossy codec's Lossless bucket is its highest
    // quality with a note saying so - true, but not a base-view answer; exact
    // numbers live under Advanced, where the codec's own knob is a field.
    QStringList labels;
    labels << QCoreApplication::translate("gui::ExportFormModel", "Recommended") << QCoreApplication::translate("gui::ExportFormModel", "Smaller file") << QCoreApplication::translate("gui::ExportFormModel", "Best quality");
    if (!customFormat() && mTarget.klass == ctrl::DestClass::Archive) {
        labels << QCoreApplication::translate("gui::ExportFormModel", "Lossless");
    }
    return labels;
}

void ExportFormModel::setQualityIndex(int aIndex) {
    const int clamped = std::clamp(aIndex, 0, int(qualityLabels().size()) - 1);
    if (mQualityIndex == clamped) return;
    mQualityIndex = clamped;
    // Choosing a bucket hands the decision back to the intent; a named codec
    // number cannot outlive the choice that ended it (the old model's rule).
    // Clearing only the member left the manual option in the spec, so the plan
    // kept applying the number the combo no longer showed.
    mQualityOverride = -1;
    mSpec.manualEncOptions.clear();
    emit qualityChanged();
    emit qualityOverrideChanged();
    refresh();
}

ctrl::QualityBucket ExportFormModel::qualityBucket() const {
    // The combo's order is the base view's words: Recommended, Smaller file, Best
    // quality, [Lossless]. The bucket it maps to is the planning vocabulary.
    switch (mQualityIndex) {
    case 1: return ctrl::QualityBucket::Smaller;
    case 2: return ctrl::QualityBucket::Best;
    case 3: return ctrl::QualityBucket::Lossless;
    default: return ctrl::QualityBucket::Balanced;
    }
}

void ExportFormModel::setTransparency(bool aOn) {
    // Required/Forbidden are rules, not a user choice. A toggle while such a
    // destination is active must not rewrite the remembered preference for a
    // later Choice row.
    const ctrl::Capability cap = effectiveAlphaCapability();
    if (cap == ctrl::Capability::Required || cap == ctrl::Capability::Forbidden) {
        return;
    }
    mTransparencyPreference = aOn;
    if (mTransparency == aOn) return;
    mTransparency = aOn;
    emit transparencyChanged();
    refresh();
}

void ExportFormModel::setAudioBitrateKbps(int aValue) {
    const int value = std::clamp(aValue, 0, 512);
    if (mAudioBitrateKbps == value) return;
    mAudioBitrateKbps = value;
    emit audioBitrateChanged();
    refresh();
}

// The resolved audio layout the destination pins (0 when it pins nothing).
// Only used to label the Auto entries and to keep the offered values honest;
// the PLANNER owns the actual precedence.
int ExportFormModel::pinnedAudioSampleRate() const {
    return mTarget.audioSpec.sampleRate > 0 ? mTarget.audioSpec.sampleRate : 0;
}

int ExportFormModel::pinnedAudioChannels() const {
    return mTarget.audioSpec.channels > 0 ? mTarget.audioSpec.channels : 0;
}

QString ExportFormModel::audioAutoRateText() const {
    // Auto resolves to the destination's pinned spec; an unpinned destination
    // falls back to the request's 48000, the rate every destination in the
    // catalog is authored with anyway.
    const int rate = pinnedAudioSampleRate();
    return kilohertzLabel(rate > 0 ? rate : 48000);
}

QString ExportFormModel::audioAutoChannelsText() const {
    const int channels = pinnedAudioChannels() > 0 ? pinnedAudioChannels() : 2;
    return channels == 1 ? tr("Mono") : tr("Stereo");
}

QVariantList ExportFormModel::audioSampleRateOptions() const {
    QVariantList out;
    const auto add = [&out](const QString& aLabel, int aValue) {
        QVariantMap row;
        row.insert(QStringLiteral("label"), aLabel);
        row.insert(QStringLiteral("value"), aValue);
        out << row;
    };
    add(tr("Auto (%1)").arg(audioAutoRateText()), 0);

    // Intersect with the encoder's own list when it declares one; an encoder
    // that makes no claim (libvorbis resamples internally) accepts the whole
    // professional set.
    QList<int> offered = professionalAudioRates();
    const QList<int> declared = mPlan.ok() && !mPlan.config.audioCodec.isEmpty()
                                    ? media::ffmpeg::audioEncoderSampleRates(mPlan.config.audioCodec)
                                    : QList<int>();
    if (!declared.isEmpty()) {
        offered.erase(std::remove_if(offered.begin(), offered.end(),
                                     [&declared](int r) { return !declared.contains(r); }),
                      offered.end());
    }
    for (int rate : offered) add(kilohertzLabel(rate), rate);

    // A remembered override the current codec no longer offers must stay
    // SELECTED (silently rewriting a user's choice is worse); the row shows it
    // at the end and the planner refuses it with the reason, beside this field.
    if (mAudioSampleRateOverride > 0 && !offered.contains(mAudioSampleRateOverride)) {
        add(kilohertzLabel(mAudioSampleRateOverride), mAudioSampleRateOverride);
    }
    return out;
}

void ExportFormModel::setAudioSampleRateOverride(int aRate) {
    const int value = aRate > 0 ? std::clamp(aRate, 8000, 192000) : 0;
    if (mAudioSampleRateOverride == value) return;
    mAudioSampleRateOverride = value;
    emit audioLayoutChanged();
    refresh();
}

QVariantList ExportFormModel::audioChannelOptions() const {
    QVariantList out;
    const auto add = [&out](const QString& aLabel, int aValue) {
        QVariantMap row;
        row.insert(QStringLiteral("label"), aLabel);
        row.insert(QStringLiteral("value"), aValue);
        out << row;
    };
    add(tr("Auto (%1)").arg(audioAutoChannelsText()), 0);
    add(tr("Mono"), 1);
    add(tr("Stereo"), 2);
    return out;
}

void ExportFormModel::setAudioChannelsOverride(int aChannels) {
    const int value = std::clamp(aChannels, 0, 2);
    if (mAudioChannelsOverride == value) return;
    mAudioChannelsOverride = value;
    emit audioLayoutChanged();
    refresh();
}

void ExportFormModel::setIncludeSound(bool aOn) {
    if (includeSound() == aOn) return;
    mSpec.mute = !aOn;
    emit soundChanged();
    refresh();
}

void ExportFormModel::setAdvancedOpen(bool aOpen) {
    if (mAdvancedOpen == aOpen) return;
    mAdvancedOpen = aOpen;
    emit advancedOpenChanged();
}

// ------------------------------------------------------------- advanced
namespace {
QString formatDisplayName(const QString& aContainer) {
    const QString lower = aContainer.toLower();
    if (lower == QLatin1String("matroska")) return QStringLiteral("MKV");
    if (lower == QLatin1String("quicktime")) return QStringLiteral("MOV");
    if (lower == QLatin1String("jpeg")) return QStringLiteral("JPG");
    return aContainer.toUpper();
}
} // namespace

QVariantList ExportFormModel::formatOptions() const {
    QVariantList out;

    // A named destination is a PRESET, not a lock. Adobe Media Encoder, Resolve's
    // Deliver page and HandBrake all keep the format selectable next to the
    // preset; the preset supplies the default and the constraints. The first
    // entry is the destination's own format (the no-override answer); the rest
    // are the formats this build can actually write in the same artifact class.
    if (!customFormat()) {
        const QString native = mTarget.container.isEmpty()
                                   ? (mTarget.artifact == ctrl::ArtifactKind::Video
                                          ? QStringLiteral("mp4")
                                          : QStringLiteral("png"))
                                   : mTarget.container;
        QVariantMap nativeRow;
        nativeRow.insert(QStringLiteral("label"),
                         tr("%1 (destination)").arg(formatDisplayName(native)));
        nativeRow.insert(QStringLiteral("id"), QString());
        out << nativeRow;

        if (mTarget.artifact == ctrl::ArtifactKind::Video) {
            for (const media::ffmpeg::ContainerOption& c :
                 media::ffmpeg::writableContainers()) {
                if (c.name.compare(native, Qt::CaseInsensitive) == 0) continue;
                QVariantMap row;
                row.insert(QStringLiteral("label"), c.label);
                row.insert(QStringLiteral("id"), c.name);
                out << row;
            }
        } else {
            const bool sequence = mTarget.artifact == ctrl::ArtifactKind::Sequence;
            const QString suffix = native.toLower();
            if (suffix != QLatin1String("png")) {
                QVariantMap png;
                png.insert(QStringLiteral("label"),
                           sequence ? tr("PNG sequence") : tr("PNG"));
                png.insert(QStringLiteral("id"), QStringLiteral("image/png"));
                out << png;
            }
            if (suffix != QLatin1String("jpg") && suffix != QLatin1String("jpeg")) {
                QVariantMap jpg;
                jpg.insert(QStringLiteral("label"),
                           sequence ? tr("JPEG sequence") : tr("JPEG"));
                jpg.insert(QStringLiteral("id"), QStringLiteral("image/jpg"));
                out << jpg;
            }
            if (suffix != QLatin1String("webp")) {
                QVariantMap webp;
                webp.insert(QStringLiteral("label"),
                            sequence ? tr("WebP sequence") : tr("WebP"));
                webp.insert(QStringLiteral("id"), QStringLiteral("image/webp"));
                out << webp;
            }
        }
        return out;
    }

    for (const media::ffmpeg::ContainerOption& c : media::ffmpeg::writableContainers()) {
        QVariantMap row;
        row.insert(QStringLiteral("label"), c.label);
        row.insert(QStringLiteral("id"), c.name);
        out << row;
    }
    QVariantMap png;
    png.insert(QStringLiteral("label"), QCoreApplication::translate("gui::ExportFormModel", "PNG sequence"));
    png.insert(QStringLiteral("id"), QStringLiteral("image/png"));
    out << png;
    QVariantMap jpg;
    jpg.insert(QStringLiteral("label"), QCoreApplication::translate("gui::ExportFormModel", "JPEG sequence"));
    jpg.insert(QStringLiteral("id"), QStringLiteral("image/jpg"));
    out << jpg;
    QVariantMap webp;
    webp.insert(QStringLiteral("label"), QCoreApplication::translate("gui::ExportFormModel", "WebP sequence"));
    webp.insert(QStringLiteral("id"), QStringLiteral("image/webp"));
    out << webp;
    return out;
}

int ExportFormModel::formatIndex() const {
    if (!customFormat()) {
        const QString requested = mSpec.manualContainer;
        if (requested.isEmpty()
            || requested.compare(mTarget.container, Qt::CaseInsensitive) == 0
            || requested.compare(QStringLiteral("image/") + mTarget.container,
                                 Qt::CaseInsensitive) == 0) {
            return 0;
        }
    }
    const QVariantList options = formatOptions();
    for (int i = 0; i < options.size(); ++i) {
        if (options.at(i).toMap().value(QStringLiteral("id")).toString()
            == mSpec.manualContainer) {
            return i;
        }
    }
    return 0;
}

void ExportFormModel::setFormatIndex(int aIndex) {
    const QVariantList options = formatOptions();
    if (aIndex < 0 || aIndex >= options.size()) return;
    const QString id = options.at(aIndex).toMap().value(QStringLiteral("id")).toString();

    if (!customFormat()) {
        if (aIndex == 0 || id.isEmpty()) {
            if (mSpec.manualContainer.isEmpty()) return;
            mSpec.manualContainer.clear();
        } else {
            if (mSpec.manualContainer == id) return;
            mSpec.manualContainer = id;
        }
        // The codec and the codec's quality number belonged to the format the
        // user left; both are re-derived from the new container.
        mSpec.manualCodec.clear();
        mSpec.request.codec.clear();
        mCodecPinned = false;
        mQualityOverride = -1;
        mSpec.manualEncOptions.clear();
        emit formatChanged();
        refresh();
        return;
    }

    if (id == mSpec.manualContainer) return;
    mSpec.manualContainer = id;
    mSpec.manualCodec.clear();
    mCodecPinned = false;
    mQualityOverride = -1;
    mSpec.manualEncOptions.clear();
    emit formatChanged();
    refresh();
}

bool ExportFormModel::formatVisible() const {
    return customFormat() || formatOptions().size() > 1;
}

QVariantList ExportFormModel::codecOptions() const {
    QVariantList out;
    for (const CodecOption& c : mCodecChoices) {
        QVariantMap row;
        row.insert(QStringLiteral("label"), c.label);
        row.insert(QStringLiteral("encoder"), c.encoder);
        out << row;
    }
    return out;
}

void ExportFormModel::rebuildCodecChoices() {
    mCodecChoices.clear();
    if (mArtifact != ctrl::ArtifactKind::Video) {
        mCodecIndex = -1;
        return;
    }
    if (customFormat()) {
        if (mSpec.manualContainer.startsWith(QLatin1String("image/"))) {
            mCodecIndex = -1;
            return;
        }
        for (const media::ffmpeg::CodecOption& c :
             media::ffmpeg::usableCodecsForContainer(mSpec.manualContainer)) {
            mCodecChoices.append({c.label, c.encoder, c.alphaCapable});
        }
    } else {
        const QString override =
            (!mSpec.manualContainer.isEmpty()
             && !mSpec.manualContainer.startsWith(QLatin1String("image/")))
                ? mSpec.manualContainer
                : QString();
        if (!override.isEmpty() && override != mTarget.container) {
            // The user chose another container: the codec list is that
            // container's, from the build's own probe (the same source the
            // planner resolves against).
            for (const media::ffmpeg::CodecOption& c :
                 media::ffmpeg::usableCodecsForContainer(override)) {
                mCodecChoices.append({c.label, c.encoder, c.alphaCapable});
            }
        } else {
            for (const ctrl::CodecChoice& c : ctrl::offeredCodecs(mTarget)) {
                bool alpha = false;
                for (const media::ffmpeg::CodecOption& o :
                     media::ffmpeg::usableCodecsForContainer(mTarget.container)) {
                    if (o.encoder == c.encoder) {
                        alpha = o.alphaCapable;
                        break;
                    }
                }
                mCodecChoices.append({c.label, c.encoder, alpha});
            }
        }
    }
    const QString wanted = mPlan.ok() ? mPlan.config.codec : QString();
    mCodecIndex = mCodecChoices.isEmpty() ? -1 : 0;
    for (int i = 0; i < mCodecChoices.size(); ++i) {
        if (mCodecChoices.at(i).encoder == wanted
            || ctrl::formatKeyForEncoder(mCodecChoices.at(i).encoder)
                   == ctrl::formatKeyForEncoder(wanted)) {
            mCodecIndex = i;
            break;
        }
    }
}

void ExportFormModel::setCodecIndex(int aIndex) {
    if (aIndex < 0 || aIndex >= mCodecChoices.size()) return;
    mCodecIndex = aIndex;
    mCodecPinned = true;
    if (!customFormat()) {
        mSpec.request.codec = mCodecChoices.at(aIndex).encoder;
    } else {
        mSpec.manualCodec = mCodecChoices.at(aIndex).encoder;
    }
    emit codecChanged();
    refresh();
}

bool ExportFormModel::codecVisible() const {
    if (mArtifact != ctrl::ArtifactKind::Video) return false;
    // More than one choice is a choice; a destination that dictates one codec
    // states it in the summary, it does not offer it (contract item 42).
    return mCodecChoices.size() > 1;
}

QString ExportFormModel::codecText() const {
    if (mPlan.ok()) {
        if (mArtifact != ctrl::ArtifactKind::Video) return QString();
        return ctrl::codecDisplayName(mPlan.config.codec);
    }
    return QString();
}

void ExportFormModel::setFps(int aValue) {
    const int value = std::clamp(aValue, 1, 1000);
    if (mFps == value) return;
    mFps = value;
    emit fpsChanged();
    refresh();
}

bool ExportFormModel::fpsVisible() const {
    return mArtifact != ctrl::ArtifactKind::Still
           && mArtifact != ctrl::ArtifactKind::Sequence && !mTarget.fpsIgnored;
}

bool ExportFormModel::rangeVisible() const { return mArtifact != ctrl::ArtifactKind::Still; }

bool ExportFormModel::sequenceOptionsVisible() const {
    return mArtifact == ctrl::ArtifactKind::Sequence;
}

bool ExportFormModel::loopVisible() const {
    if (!mPlan.ok() || mPlan.artifact != ctrl::ArtifactKind::Video) return false;
    // What the plan ACTUALLY writes, not the original row's container: a format
    // override replaces the container, so its loop contract must follow the
    // overridden target rather than the destination preset it left.
    const QString container = (mPlan.gifPath ? QStringLiteral("gif")
                                             : mPlan.config.container).toLower();
    const bool animated = container == QLatin1String("gif")
                          || container == QLatin1String("apng")
                          || container == QLatin1String("webp");
    if (!animated) return false;
    return mPlan.target.loop != ctrl::Capability::Forbidden;
}

bool ExportFormModel::loopLocked() const {
    return loopVisible() && mPlan.ok() && mPlan.target.loop == ctrl::Capability::Required;
}

int ExportFormModel::loopCount() const {
    if (mPlan.ok() && loopVisible()) return mPlan.loopCount;
    return mLoopCount;
}

bool ExportFormModel::loopEnabled() const {
    return loopVisible() && loopCount() != -1;
}

void ExportFormModel::setLoopCount(int aValue) {
    const int value = std::clamp(aValue, -1, 65535);
    if (mLoopCount == value) return;
    mLoopCount = value;
    emit loopChanged();
    refresh();
}

void ExportFormModel::setLoopForever(bool aOn) {
    setLoopCount(aOn ? 0 : -1);
}

void ExportFormModel::setLoopEnabled(bool aOn) {
    if (loopLocked()) return;
    if (aOn) {
        if (mLoopCount == -1 || mLoopCount < 0) setLoopCount(0);
        else if (loopCount() < 0) setLoopCount(0);
    } else {
        setLoopCount(-1);
    }
}

int ExportFormModel::loopCountMinimum() const {
    const ctrl::ExportTarget& target = mPlan.ok() ? mPlan.target : mTarget;
    if (target.loopMin > 0) return target.loopMin;
    return 0;
}

int ExportFormModel::loopCountMaximum() const {
    const ctrl::ExportTarget& target = mPlan.ok() ? mPlan.target : mTarget;
    if (target.loopMax > 0) return target.loopMax;
    return 65535;
}

bool ExportFormModel::loopCountEditable() const {
    if (!loopVisible()) return false;
    const ctrl::ExportTarget& target = mPlan.ok() ? mPlan.target : mTarget;
    if (target.loop == ctrl::Capability::Required) {
        // A finite range (LINE 1-4) lets the user choose the count; a fixed
        // count or a bare "must loop" is enforced/read-only.
        return target.loopMin > 0 && target.loopMax > target.loopMin;
    }
    if (target.loopMax > 0 && target.loopMin == target.loopMax) return false;
    return true;
}

QString ExportFormModel::loopStatusText() const {
    if (!loopVisible()) return QString();
    const int n = loopCount();
    if (!loopCountEditable() || !loopEnabled() || loopLocked()) {
        QString text;
        if (n < 0) text = tr("Plays once");
        else if (n == 0) text = tr("Loops forever");
        else text = tr("Loop count %1").arg(n);
        if (loopLocked()) text = tr("%1 (required)").arg(text);
        return text;
    }
    return QString();
}

// ---- resolved quality text and lossless explanations ----------------------
QString ExportFormModel::qualityNoteText() const {
    if (!mPlan.ok()) return QString();
    // Image artifacts: PNG's note is the summary line (qualityValueText);
    // JPEG/WebP show their own quality field on the base view.
    if (mPlan.artifact == ctrl::ArtifactKind::Still
        || mPlan.artifact == ctrl::ArtifactKind::Sequence)
        return QString();
    if (mPlan.gifPath) return QString();
    const QString container = mPlan.config.container.toLower();
    const QString codec = mPlan.config.codec.toLower();
    if (container == QLatin1String("apng") || codec == QLatin1String("apng"))
        return tr("APNG is lossless; there is no quality setting.");
    if (codec.contains(QLatin1String("ffv1")))
        return tr("FFV1 is lossless; there is no quality setting.");
    return QString();
}

QString ExportFormModel::imageQualityLabel() const {
    const QString suffix = (mPlan.ok() ? mPlan.imageSuffix : mTarget.container).toLower();
    if (suffix == QLatin1String("jpg") || suffix == QLatin1String("jpeg"))
        return tr("JPEG quality");
    if (suffix == QLatin1String("webp")) return tr("WebP quality");
    return tr("Image quality");
}

QString ExportFormModel::fpsCapText() const {
    if (!mPlan.ok() || !fpsVisible()) return QString();
    if (mPlan.fps <= 0 || mPlan.fps >= mFps) return QString();
    return tr("Effective: %1 fps (destination limit %2 fps)")
        .arg(mPlan.fps)
        .arg(mTarget.caps.maxFps);
}

bool ExportFormModel::fitVisible() const {
    return mPlan.ok() && fitLimitBytes() > 0;
}

qint64 ExportFormModel::fitLimitBytes() const {
    const qint64 userCap = mSizeCapBytes > 0 ? mSizeCapBytes : 0;
    const qint64 targetCap =
        mPlan.ok() && mTarget.caps.maxBytes > 0
            ? mTarget.caps.maxBytes
            : (mTarget.caps.maxBytes > 0 ? mTarget.caps.maxBytes : 0);
    if (userCap > 0 && targetCap > 0) return std::min(userCap, targetCap);
    if (userCap > 0) return userCap;
    return targetCap;
}

QString ExportFormModel::fitLimitText() const {
    const qint64 bytes = fitLimitBytes();
    if (bytes <= 0) return QString();
    if (bytes >= 1024LL * 1024 * 1024) {
        return tr("%1 GB").arg(QString::number(bytes / (1024.0 * 1024 * 1024), 'g', 3));
    }
    if (bytes >= 1024LL * 1024) {
        return tr("%1 MB").arg(QString::number(bytes / (1024.0 * 1024), 'g', 3));
    }
    return tr("%1 KB").arg(bytes / 1024);
}

void ExportFormModel::setFitUnderLimit(bool aOn) {
    if (mFitUnderLimit == aOn) return;
    mFitUnderLimit = aOn;
    emit fitChanged();
    refresh();
}

void ExportFormModel::setFitQuality(bool aOn) {
    if (mFitQuality == aOn) return;
    mFitQuality = aOn;
    emit fitChanged();
    refresh();
}

bool ExportFormModel::fitQualityAvailable() const {
    if (!mPlan.ok()) return false;
    if (mPlan.gifPath) return true;
    if (mPlan.artifact == ctrl::ArtifactKind::Still
        || mPlan.artifact == ctrl::ArtifactKind::Sequence) {
        const QString suffix = mPlan.imageSuffix.toLower();
        return suffix == QLatin1String("jpg") || suffix == QLatin1String("jpeg")
               || suffix == QLatin1String("webp");
    }
    const QString codec = mPlan.config.codec;
    if (!ctrl::qualityKnobFor(codec).isEmpty()) return true;
    return ctrl::exporting::encoderHasRateControl(codec);
}

void ExportFormModel::setFitScale(bool aOn) {
    if (mFitScale == aOn) return;
    mFitScale = aOn;
    emit fitChanged();
    refresh();
}

void ExportFormModel::setFitFrames(bool aOn) {
    if (mFitFrames == aOn) return;
    mFitFrames = aOn;
    emit fitChanged();
    refresh();
}

QString ExportFormModel::fitConsequenceText() const {
    if (!fitVisible() || !mFitUnderLimit) return QString();
    QStringList parts;
    if (!fitQualityAvailable()) {
        parts << tr("This format is lossless and has no quality setting; enable Reduce "
                    "resolution or Drop frames to fit.");
    }
    if (mFitScale) {
        const bool fixedSize = mTarget.size.mode == ctrl::SizeMode::Exact
                               || mTarget.size.mode == ctrl::SizeMode::MaxExactSide
                               || mTarget.size.mode == ctrl::SizeMode::MaxMinSide;
        parts << (fixedSize
                      ? tr("Reduce resolution: the art is rendered smaller and padded to %1 × %2 "
                           "(softer).")
                            .arg(mPlan.size.width())
                            .arg(mPlan.size.height())
                      : tr("Reduce resolution: the output may become smaller than %1 × %2.")
                            .arg(mPlan.size.width())
                            .arg(mPlan.size.height()));
    }
    if (mFitFrames) {
        parts << tr("Drop frames / reduce fps: smoothness and timing change; frame rate and "
                    "frame count may fall.");
    }
    return parts.join(QLatin1Char(' '));
}

bool ExportFormModel::paletteVisible() const { return mPlan.ok() && mPlan.gifPath; }

bool ExportFormModel::gifDitherVisible() const { return mPlan.ok() && mPlan.gifPath; }

QVariantList ExportFormModel::gifDitherOptions() const {
    QVariantList out;
    const auto add = [&out](const QString& aLabel, int aValue) {
        QVariantMap row;
        row.insert(QStringLiteral("label"), aLabel);
        row.insert(QStringLiteral("value"), aValue);
        out << row;
    };
    add(tr("None"), 0);
    add(tr("Diffusion"), 1);
    add(tr("Ordered"), 2);
    return out;
}

void ExportFormModel::setGifDitherIndex(int aIndex) {
    const int value = std::clamp(aIndex, 0, 2);
    if (mGifDither == value) return;
    mGifDither = value;
    emit gifDitherChanged();
    refresh();
}

bool ExportFormModel::gifPaletteModeVisible() const {
    // A user palette is one fixed table; the local mode cannot mean anything
    // beside it, so the row says so by disappearing.
    const bool customTable = mCustomPalette && !mPalettePath.isEmpty();
    return mPlan.ok() && mPlan.gifPath && !customTable;
}

QVariantList ExportFormModel::gifPaletteModeOptions() const {
    QVariantList out;
    const auto add = [&out](const QString& aLabel, int aValue) {
        QVariantMap row;
        row.insert(QStringLiteral("label"), aLabel);
        row.insert(QStringLiteral("value"), aValue);
        out << row;
    };
    add(tr("Global"), 0);
    add(tr("Local"), 1);
    return out;
}

void ExportFormModel::setGifPaletteMode(int aMode) {
    const int value = std::clamp(aMode, 0, 1);
    if (mGifPaletteMode == value) return;
    mGifPaletteMode = value;
    emit gifPaletteModeChanged();
    refresh();
}

void ExportFormModel::setCustomPalette(bool aOn) {
    if (mCustomPalette == aOn) return;
    mCustomPalette = aOn;
    emit paletteChanged();
    refresh();
}

void ExportFormModel::setPalettePath(const QString& aPath) {
    if (mPalettePath == aPath) return;
    mPalettePath = aPath;
    emit paletteChanged();
    refresh();
}

void ExportFormModel::setQualityOverride(int aValue) {
    if (aValue < mQualityOverrideMinimum || aValue > mQualityOverrideMaximum) return;
    if (mQualityOverride == aValue) return;
    mQualityOverride = aValue;
    mSpec.manualEncOptions.insert(mQualityOverrideOption.isEmpty()
                                      ? QStringLiteral("quality")
                                      : mQualityOverrideOption,
                                  QString::number(aValue));
    emit qualityOverrideChanged();
    refresh();
}

void ExportFormModel::setQualityOverrideToAuto() {
    if (mQualityOverride < 0) return;
    mQualityOverride = -1;
    mSpec.manualEncOptions.clear();
    emit qualityOverrideChanged();
    refresh();
}

void ExportFormModel::setBitrateKbps(int aValue) {
    const int value = std::max(0, aValue);
    if (mBitrateKbps == value) return;
    mBitrateKbps = value;
    mSpec.manualBitrateKbps = value;
    emit bitrateChanged();
    refresh();
}

void ExportFormModel::setImageQuality(int aValue) {
    const int value = std::clamp(aValue, -1, 100);
    if (mImageQuality == value) return;
    mImageQuality = value;
    emit imageQualityChanged();
    refresh();
}

QVariantList ExportFormModel::rateControlOptions() const {
    QVariantList out;
    QVariantMap quality;
    quality.insert(QStringLiteral("label"), tr("Quality"));
    quality.insert(QStringLiteral("value"), 0);
    out << quality;
    QVariantMap bitrate;
    bitrate.insert(QStringLiteral("label"), tr("Target bitrate"));
    bitrate.insert(QStringLiteral("value"), 1);
    out << bitrate;
    return out;
}

void ExportFormModel::setRateControlIndex(int aIndex) {
    const int value = std::clamp(aIndex, 0, 1);
    if (mRateControl == value) return;
    mRateControl = value;
    mRateControlExplicit = true;
    emit rateControlChanged();
    refresh();
}

QVariantList ExportFormModel::videoProfileOptions() const {
    return choiceList(ctrl::exporting::profileChoices(mPlan.config.codec));
}

void ExportFormModel::setVideoProfile(int aValue) {
    const int value = std::max(0, aValue);
    if (mVideoProfile == value) return;
    mVideoProfile = value;
    emit codecControlsChanged();
    refresh();
}

QVariantList ExportFormModel::videoLevelOptions() const {
    return choiceList(ctrl::exporting::levelChoices(mPlan.config.codec));
}

void ExportFormModel::setVideoLevel(int aValue) {
    const int value = std::max(0, aValue);
    if (mVideoLevel == value) return;
    mVideoLevel = value;
    emit codecControlsChanged();
    refresh();
}

void ExportFormModel::setMaxBitrateKbps(int aValue) {
    const int value = std::clamp(aValue, 0, 200000);
    if (mMaxBitrateKbps == value) return;
    mMaxBitrateKbps = value;
    emit codecControlsChanged();
    refresh();
}

void ExportFormModel::setKeyframeInterval(int aFrames) {
    const int value = std::clamp(aFrames, 0, 10000);
    if (mKeyframeInterval == value) return;
    mKeyframeInterval = value;
    emit codecControlsChanged();
    refresh();
}

void ExportFormModel::setTwoPass(bool aOn) {
    if (mTwoPass == aOn) return;
    mTwoPass = aOn;
    emit codecControlsChanged();
    refresh();
}

QVariantList ExportFormModel::colorSpaceOptions() const {
    QVariantList out;
    const auto add = [&out](const QString& aLabel, int aValue) {
        QVariantMap row;
        row.insert(QStringLiteral("label"), aLabel);
        row.insert(QStringLiteral("value"), aValue);
        out << row;
    };
    add(tr("Auto"), 0);
    add(tr("BT.709"), 1);
    add(tr("BT.601"), 2);
    return out;
}

void ExportFormModel::setColorSpace(int aValue) {
    const int value = std::clamp(aValue, 0, 2);
    if (mColorSpace == value) return;
    mColorSpace = value;
    emit codecControlsChanged();
    refresh();
}

QVariantList ExportFormModel::colorRangeOptions() const {
    QVariantList out;
    const auto add = [&out](const QString& aLabel, int aValue) {
        QVariantMap row;
        row.insert(QStringLiteral("label"), aLabel);
        row.insert(QStringLiteral("value"), aValue);
        out << row;
    };
    add(tr("Auto"), 0);
    add(tr("Limited (16–235)"), 1);
    add(tr("Full (0–255)"), 2);
    return out;
}

void ExportFormModel::setColorRange(int aValue) {
    const int value = std::clamp(aValue, 0, 2);
    if (mColorRange == value) return;
    mColorRange = value;
    emit codecControlsChanged();
    refresh();
}

void ExportFormModel::setSizeCapMB(double aValue) {
    const qint64 bytes = aValue > 0.0 ? qint64(std::llround(aValue * 1024.0 * 1024.0)) : 0;
    if (mSizeCapBytes == bytes) return;
    mSizeCapBytes = bytes;
    mSpec.sizeCapBytes = mSizeCapBytes;
    emit sizeCapChanged();
    refresh();
}

void ExportFormModel::setSizeCapToAuto() { setSizeCapMB(0.0); }

// -------------------------------------------------------------- the rows
void ExportFormModel::rebuildArtifactRows() {
    const bool gif = mPlan.ok() && mPlan.gifPath;
    const bool video = mArtifact == ctrl::ArtifactKind::Video;
    const bool image = mArtifact == ctrl::ArtifactKind::Still
                       || mArtifact == ctrl::ArtifactKind::Sequence;
    const QString suffix = (mPlan.ok() ? mPlan.imageSuffix : mTarget.container).toLower();

    // ---- transparency -----------------------------------------------------
    const ctrl::Capability alphaCap = effectiveAlphaCapability();
    bool alphaPossible = false;
    if (alphaCap == ctrl::Capability::Required) {
        alphaPossible = true;
    } else if (alphaCap == ctrl::Capability::Forbidden) {
        alphaPossible = false;
    } else if (image) {
        // Qt's writers: PNG and WebP carry alpha, JPEG does not.
        alphaPossible = suffix == QLatin1String("png") || suffix == QLatin1String("webp")
                        || mSpec.manualContainer.endsWith(QLatin1String("webp"));
    } else if (gif) {
        alphaPossible = true;
    } else if (video) {
        // Asked of the probe, not of a table: libx265 lists yuva420p and refuses
        // to open with it.
        for (const media::ffmpeg::CodecOption& c :
             media::ffmpeg::usableCodecsForContainer(mPlan.ok() ? mPlan.config.container
                                                                : mTarget.container)) {
            if (c.encoder == (mPlan.ok() ? mPlan.config.codec : QString())) {
                alphaPossible = c.alphaCapable;
                break;
            }
        }
    }
    mTransparencyVisible = alphaPossible;

    // ---- sound ------------------------------------------------------------
    // Included by default when the project HAS sound and the destination can
    // carry it (review D7). A GIF and a sequence cannot; a muted destination
    // cannot.
    const QString audioContainer = mPlan.ok() ? mPlan.config.container : mTarget.container;
    mSoundVisible = video && !gif && mInit.exportableAudioTracks > 0
                    && mTarget.audio != ctrl::Capability::Forbidden
                    && media::ffmpeg::containerCarriesAudio(audioContainer)
                    && !ctrl::audioCodecForContainer(audioContainer).isEmpty();

    // ---- quality ----------------------------------------------------------
    // Shown exactly where the intent acts: a GIF's palette, or a video encoder
    // with a quality knob. APNG, a still and a sequence have no bucket to apply
    // (D14).
    const QString knob = mPlan.ok() ? ctrl::qualityKnobFor(mPlan.config.codec) : QString();
    mQualityVisible = gif || (video && !knob.isEmpty());

    // ---- image quality ----------------------------------------------------
    // PNG ignores Qt's quality argument, so a PNG sequence must not offer it
    // (D19). JPEG and WebP do.
    mImageQualityVisible = image
                           && (suffix == QLatin1String("jpg") || suffix == QLatin1String("jpeg")
                               || suffix == QLatin1String("webp"));

    // ---- the codec's own numbers -----------------------------------------
    const ctrl::QualityControl control =
        mPlan.ok() ? ctrl::qualityControlForCodec(mPlan.config.codec) : ctrl::QualityControl();
    const QString codec = mPlan.ok() ? mPlan.config.codec : QString();
    const bool hasQualityKnob = !control.option.isEmpty();

    // RATE CONTROL needs a rate the ENCODER actually has. An intra-only codec
    // (APNG, ProRes, FFV1, WebP, GIF) ignores one: offering the bitrate row wrote
    // a number into the plan that the encoder never read, and the summary then
    // projected a size from it. A bitrate-only codec (VP8, MPEG-4, Theora) has
    // the rate but no quality knob, so the mode row has nothing to say there and
    // the bitrate is the one control.
    const bool rateControlAvailable =
        video && !gif && ctrl::exporting::encoderHasRateControl(codec);
    mRateControlVisible = rateControlAvailable && hasQualityKnob;
    if (!rateControlAvailable) mRateControl = 0;
    else if (!hasQualityKnob) mRateControl = 1;

    // The knob the number writes. A number belongs to the encoder's own option
    // and cannot travel to another: switching format already clears it, and a
    // codec change inside one format (or to a GIF, whose knob is the palette)
    // must not leave "crf" pointing at a plan that reads "palette".
    const QString knobOption = hasQualityKnob ? control.option : QString();
    if (!mQualityOverrideOption.isEmpty() && mQualityOverrideOption != knobOption) {
        mQualityOverride = -1;
        mSpec.manualEncOptions.clear();
    }
    mQualityOverrideOption = knobOption;

    // A GIF has no rate control, but it does have the one number a professional
    // GIF encoder exposes: how many palette entries the frame may use
    // (Photoshop's Colors, ScreenToGif's Max colors). It is the same override
    // mechanism, named for its unit instead of the codec's family name.
    const bool gifPaletteKnob = gif && knobOption == QLatin1String("palette");
    mQualityOverrideVisible =
        gifPaletteKnob || (video && !gif && hasQualityKnob && mRateControl == 0);
    if (gifPaletteKnob) {
        // The encoder and the file both hold at most 256; two is the smallest
        // table that still says anything with black and white. The table's own
        // "worst" (8) is where the fit loop stops before shrinking the image, a
        // different floor for an automatic loop.
        mQualityOverrideMinimum = 2;
        mQualityOverrideMaximum = 256;
        mQualityOverrideLabel = QCoreApplication::translate("gui::ExportFormModel", "Colours");
    } else if (hasQualityKnob) {
        mQualityOverrideMinimum = std::min(control.best, control.worst);
        mQualityOverrideMaximum = std::max(control.best, control.worst);
        mQualityOverrideLabel =
            control.option == QLatin1String("crf") ? QCoreApplication::translate("gui::ExportFormModel", "CRF") : QCoreApplication::translate("gui::ExportFormModel", "Quality");
    } else {
        mQualityOverride = -1;
        mQualityOverrideMinimum = 0;
        mQualityOverrideMaximum = 0;
        mQualityOverrideLabel.clear();
    }
    if (mQualityOverride >= 0
        && (mQualityOverride < mQualityOverrideMinimum
            || mQualityOverride > mQualityOverrideMaximum)) {
        mQualityOverride = -1;
        mSpec.manualEncOptions.clear();
    }
    mBitrateVisible = rateControlAvailable && (mRateControl == 1 || !hasQualityKnob);

    // ---- the codec's advanced controls -----------------------------------
    // Visibility is a CAPABILITY answer, not a taste: a row the encoder cannot
    // honour is hidden, and a stale value is cleared so the request never asks
    // for something the codec would silently ignore.
    const bool videoArtifact = video && !gif && mPlan.ok();
    mVideoProfileVisible = videoArtifact && ctrl::exporting::encoderHasProfile(codec);
    mVideoLevelVisible = videoArtifact && ctrl::exporting::encoderHasLevel(codec);
    // Every frame of an intra-only codec is a keyframe; the row would be a
    // control with no meaning.
    mKeyframeVisible = videoArtifact && !ctrl::exporting::encoderIsIntraOnly(codec);
    // A ceiling belongs to a QUALITY encode: a target-bitrate encode already has
    // its rate, and the row would be a second, contradictory statement of it.
    mMaxBitrateVisible = videoArtifact && !mPlan.bitrateMode
                         && ctrl::exporting::encoderSupportsMaxBitrate(codec);
    if (!mMaxBitrateVisible) mMaxBitrateKbps = 0;
    mColorDescriptionVisible =
        videoArtifact && ctrl::exporting::encoderHasColorDescription(codec);
    mTwoPassVisible = videoArtifact && mRateControl == 1
                      && ctrl::exporting::encoderHasTwoPass(codec);

    if (!mVideoProfileVisible
        || !choiceHasValue(ctrl::exporting::profileChoices(codec), mVideoProfile)) {
        mVideoProfile = 0;
    }
    if (!mVideoLevelVisible
        || !choiceHasValue(ctrl::exporting::levelChoices(codec), mVideoLevel)) {
        mVideoLevel = 0;
    }
    if (!mColorDescriptionVisible) {
        mColorSpace = 0;
        mColorRange = 0;
    }
    // Two-pass needs a rate to distribute. A ticked box with an Auto rate would
    // be a control that promises nothing, so the value follows the bitrate.
    if (!mTwoPassVisible || mBitrateKbps <= 0) mTwoPass = false;
    if (!mKeyframeVisible) mKeyframeInterval = 0;
}

void ExportFormModel::rebuildSummary() {
    mSummary = buildExportSummary(mPlan, mTarget, mRequest, sourceFps(), mSizeCapBytes,
                                  mFitUnderLimit, mFitQuality, mFitScale, mFitFrames);
}

void ExportFormModel::rebuildValidation() {
    QList<ctrl::exporting::ValidationIssue> issues;
    const auto add = [&issues](const QString& aField, const QString& aMessage,
                               ctrl::exporting::ValidationSeverity aSeverity,
                               const QString& aDetail = QString()) {
        ctrl::exporting::ValidationIssue issue;
        issue.fieldId = aField;
        issue.message = aMessage;
        issue.detail = aDetail;
        issue.severity = aSeverity;
        issues << issue;
    };
    using Severity = ctrl::exporting::ValidationSeverity;

    if (!mPlan.ok()) {
        // A planner error that names its own control goes beside that field;
        // everything else is about the destination/format as a whole.
        const QString field = !mPlan.errorField.isEmpty()
                                  ? mPlan.errorField
                                  : (customFormat() ? QStringLiteral("advanced.format")
                                                    : QStringLiteral("destination"));
        add(field,
            mPlan.error.isEmpty() ? QCoreApplication::translate("gui::ExportFormModel", "This export cannot be planned.") : mPlan.error,
            Severity::Error);
    }

    // The artifact owns the extension (and a sequence its frame digits), so the
    // typed stem has that much less room inside the filesystem's 255-byte name
    // limit. Stating the rule here beats an OS write error after a long render.
    const int suffixBytes = 1 + outputExtension().toUtf8().size()
                            + (sequenceOptionsVisible() ? mSpec.output.digits : 0);
    const QString nameProblem =
        outputNameProblem(mOutputName, std::max(1, 255 - suffixBytes));
    if (!nameProblem.isEmpty()) {
        add(QStringLiteral("output.name"), nameProblem, Severity::Error);
    } else {
        const QString warning = foreignExtensionWarning(mOutputName, outputExtension());
        if (!warning.isEmpty()) {
            add(QStringLiteral("output.name"), warning, Severity::Warning);
        }
    }

    const QFileInfo folderInfo(mOutputDirectory);
    if (mOutputDirectory.trimmed().isEmpty() || !folderInfo.isDir()) {
        add(QStringLiteral("output.folder"),
            QCoreApplication::translate("gui::ExportFormModel", "The folder %1 does not exist.").arg(mOutputDirectory), Severity::Error);
    } else if (!folderInfo.isWritable()) {
        add(QStringLiteral("output.folder"),
            QCoreApplication::translate("gui::ExportFormModel", "The folder %1 is not writable.")
                .arg(mOutputDirectory),
            Severity::Error);
    }

    // A name can be free and still be the wrong KIND: a folder where a file is
    // written, or a file where a sequence needs its folder. Replace cannot fix
    // either, so this is an error at the form rather than a transaction failure.
    if (mPlan.ok() && !mOutputName.trimmed().isEmpty()) {
        const QFileInfo targetInfo(outputPath());
        if (mArtifact == ctrl::ArtifactKind::Sequence) {
            if (targetInfo.exists() && !targetInfo.isDir()) {
                add(QStringLiteral("output.name"),
                    QCoreApplication::translate(
                        "gui::ExportFormModel",
                        "A file named \"%1\" exists where this export needs a folder.")
                        .arg(targetInfo.fileName()),
                    Severity::Error);
            }
        } else if (targetInfo.isDir()) {
            add(QStringLiteral("output.name"),
                QCoreApplication::translate(
                    "gui::ExportFormModel",
                    "A folder named \"%1\" exists where this export needs a file.")
                    .arg(targetInfo.fileName()),
                Severity::Error);
        }
    }

    // The sequence's own numbering has to fit its digit count: the writer pads
    // to it but never truncates, and a five-digit frame in a four-digit set is
    // a set the verifier cannot match.
    if (sequenceOptionsVisible() && mPlan.ok()) {
        const qint64 last =
            qint64(mSpec.output.startNumber) + std::max(0, mPlan.frames() - 1);
        const int needed = int(QString::number(last).size());
        if (needed > mSpec.output.digits) {
            add(QStringLiteral("advanced.sequence"),
                QCoreApplication::translate(
                    "gui::ExportFormModel",
                    "The frames would reach %1, which needs %2 digits; the numbering has %3.")
                    .arg(last)
                    .arg(needed)
                    .arg(mSpec.output.digits),
                Severity::Error);
        }
    }
    if (rangeVisible() && mRanges.ranges().isEmpty()) {
        add(QStringLiteral("ranges"), QCoreApplication::translate("gui::ExportFormModel", "Select at least one frame to export."),
            Severity::Error);
    }
    if (mCustomPalette && paletteVisible()
        && (mPalettePath.isEmpty() || !QFileInfo(mPalettePath).isFile())) {
        add(QStringLiteral("advanced.palette"),
            QCoreApplication::translate("gui::ExportFormModel", "Choose an existing palette file, or turn the custom palette off."),
            Severity::Error);
    }

    // A bitrate MODE with no number is a quality encode under a bitrate label
    // (libx264 falls back to its default CRF). The mode is offered only for a
    // codec with a quality knob, so the rate is the user's to name.
    if (mRateControlVisible && mRateControl == 1 && mBitrateKbps <= 0) {
        add(QStringLiteral("advanced.bitrate"),
            QCoreApplication::translate(
                "gui::ExportFormModel",
                "Set a target bitrate, or switch Rate control back to Quality."),
            Severity::Error);
    }

    // D13, with the sign the other way round: a bitrate BELOW a useful floor is
    // the one that costs quality. The old form warned above 5000 kbps.
    if (mBitrateVisible && mBitrateKbps > 0 && mBitrateKbps < 500) {
        add(QStringLiteral("advanced.bitrate"),
            QCoreApplication::translate("gui::ExportFormModel", "This bitrate is low and may produce a blocky file."), Severity::Warning);
    }

    // Minimum duration/frames are blocking errors in the planner (errorField
    // "ranges") because only the user can extend the selection.
    // Fit warnings state the consequence before an over-limit/failed encode.
    if (mPlan.ok() && fitVisible()) {
        if (!mFitUnderLimit) {
            add(QStringLiteral("fit"),
                tr("Fitting is off; the file may exceed the %1 limit.").arg(fitLimitText()),
                Severity::Warning);
        } else if (!fitQualityAvailable() && !mFitScale && !mFitFrames) {
            add(QStringLiteral("fit"),
                tr("This format is lossless and has no quality setting; enable Reduce resolution "
                   "or Drop frames to fit under %1, or turn Fit off.")
                    .arg(fitLimitText()),
                Severity::Warning);
        }
    }
    // `mSummary.warnings` are ALREADY rendered by the summary box. Copying them
    // into the field-issue model made the box show each one twice once that model
    // gained a visible warning list; they are not field-level sentences, so they
    // stay in the summary only.

    mIssues.setIssues(issues);
    ++mIssuesRevision;
    mValidationWarnings.clear();
    for (const auto& issue : issues) {
        if (issue.severity == Severity::Warning) mValidationWarnings << issue.message;
    }
}

QString ExportFormModel::firstIssueText() const {
    for (const auto& issue : mIssues.issues()) {
        if (issue.severity == ctrl::exporting::ValidationSeverity::Error) return issue.message;
    }
    if (mIssues.count() > 0) return mIssues.issues().first().message;
    return QString();
}

// -------------------------------------------------------------- the spec
ctrl::exporting::ExportSpec ExportFormModel::buildSpec() const {
    ctrl::exporting::ExportSpec spec = mSpec;
    // A destination spec carries the resolved row; a manual spec leaves the
    // target empty so the planner builds the synthetic custom row.
    if (!customFormat()) {
        spec.target = mTarget;
    } else {
        spec.target = ctrl::ExportTarget();
    }
    spec.request = mRequest;
    // A quality knob is not in charge in bitrate mode; leaving the value in the
    // spec would let applyManualOverrides() write a CRF beside the rate, which
    // libx264 resolves in CRF's favour.
    if (mRateControl == 1) spec.manualEncOptions.clear();
    spec.quality = qualityBucket();
    spec.output.path = outputPath();
    spec.output.imageStem = mOutputName;
    spec.output.startNumber = mSpec.output.startNumber;
    spec.output.digits = mSpec.output.digits;
    spec.output.overwrite = mSpec.output.overwrite;
    spec.output.verify = mSpec.output.verify;
    spec.output.capture = mSpec.output.capture;
    spec.output.imageQuality = mImageQuality;
    spec.sizeCapBytes = mSizeCapBytes;
    spec.fitUnderLimit = mFitUnderLimit;
    spec.fitQuality = mFitQuality;
    spec.fitScale = mFitScale;
    spec.fitFrames = mFitFrames;
    return spec;
}

// ------------------------------------------------------------ preferences
void ExportFormModel::loadPreferences(Init* aInit, const QSize& aNativeSize, int aNativeFps,
                                      int aFirstFrame, int aLastFrame, int aPlayhead,
                                      int aExportableTracks, const QString& aProjectName,
                                      const QString& aProjectKey, QSettings& aSettings) {
    if (!aInit) return;
    aInit->nativeSize = aNativeSize;
    aInit->nativeFps = aNativeFps;
    aInit->projectFirstFrame = aFirstFrame;
    aInit->projectLastFrame = aLastFrame;
    aInit->playhead = aPlayhead;
    aInit->exportableAudioTracks = aExportableTracks;
    aInit->projectName = aProjectName;

    aInit->destinationId =
        availableDestinationId(aSettings.value(QStringLiteral("export_destination")).toString());
    // The stored index is the LEGACY combo's order (0 = Smaller, 1 = Balanced, 2 =
    // Best, 3 = Lossless); the new base view lists Recommended first. One mapping,
    // here, so a saved preference keeps meaning the quality the user chose.
    const int legacyQuality = aSettings.value(QStringLiteral("export_quality_bucket"), 1).toInt();
    switch (legacyQuality) {
    case 0: aInit->qualityIndex = 1; break;
    case 2: aInit->qualityIndex = 2; break;
    case 3: aInit->qualityIndex = 3; break;
    default: aInit->qualityIndex = 0; break;
    }
    aInit->includeSound = aSettings.value(QStringLiteral("export_allow_audio"), true).toBool();
    aInit->audioBitrateKbps =
        std::clamp(aSettings.value(QStringLiteral("export_audio_bitrate"), 0).toInt(), 0, 512);
    aInit->audioSampleRateOverride =
        std::clamp(aSettings.value(QStringLiteral("export_audio_sample_rate"), 0).toInt(),
                   0, 192000);
    aInit->audioChannelsOverride =
        std::clamp(aSettings.value(QStringLiteral("export_audio_channels"), 0).toInt(), 0, 2);
    aInit->rateControl =
        std::clamp(aSettings.value(QStringLiteral("export_rate_control"), 0).toInt(), 0, 1);
    aInit->manualBitrateKbps =
        std::clamp(aSettings.value(QStringLiteral("export_video_bitrate"), 0).toInt(), 0,
                   200000);
    aInit->keyframeInterval =
        std::clamp(aSettings.value(QStringLiteral("export_keyframe_interval"), 0).toInt(), 0,
                   10000);
    aInit->maxBitrateKbps =
        std::clamp(aSettings.value(QStringLiteral("export_max_bitrate"), 0).toInt(), 0, 200000);
    aInit->colorSpace =
        std::clamp(aSettings.value(QStringLiteral("export_color_space"), 0).toInt(), 0, 2);
    aInit->colorRange =
        std::clamp(aSettings.value(QStringLiteral("export_color_range"), 0).toInt(), 0, 2);
    aInit->sizeCapBytes = std::max<qint64>(
        0, qint64(aSettings.value(QStringLiteral("export_size_cap_mb"), 0.0).toDouble()
                  * 1024.0 * 1024.0));
    aInit->fitUnderLimit =
        aSettings.value(QStringLiteral("export_fit_under_limit"), true).toBool();
    aInit->fitQuality = aSettings.value(QStringLiteral("export_fit_quality"), true).toBool();
    aInit->fitScale = aSettings.value(QStringLiteral("export_fit_scale"), false).toBool();
    aInit->fitFrames = aSettings.value(QStringLiteral("export_fit_frames"), false).toBool();
    aInit->imageQuality =
        std::clamp(aSettings.value(QStringLiteral("export_image_quality"), -1).toInt(), -1, 100);
    {
        bool known = false;
        const auto policy = policyFromToken(
            aSettings.value(QStringLiteral("export_overwrite"), QStringLiteral("ask")).toString(),
            &known);
        // Normalize to the token the model writes, so a hand-edited key cannot
        // round-trip as a spelling the combo does not know.
        aInit->overwriteMode = known ? policyToken(policy) : QStringLiteral("ask");
    }
    aInit->transparency =
        aSettings.value(QStringLiteral("export_allow_transparency"), false).toBool();
    aInit->keepAspectRatio = aSettings.value(QStringLiteral("export_aspect_ratio"), 1).toInt() != 2;
    aInit->loop = aSettings.value(QStringLiteral("export_loop_anim"), true).toBool();
    aInit->loopCount = aSettings.contains(QStringLiteral("export_loop_count"))
                           ? std::clamp(aSettings.value(QStringLiteral("export_loop_count")).toInt(),
                                        -1, 65535)
                           : (aInit->loop ? 0 : -1);
    const QString palette = aSettings.value(QStringLiteral("export_palette_path")).toString();
    const QFileInfo paletteInfo(palette);
    const bool paletteOk = !palette.isEmpty() && paletteInfo.isFile() && paletteInfo.isReadable();
    aInit->palettePath = paletteOk ? paletteInfo.absoluteFilePath() : QString();
    aInit->customPalette =
        paletteOk && aSettings.value(QStringLiteral("export_custom_palette"), false).toBool();

    aInit->outputDirectory = aSettings.value(QStringLiteral("export_last_dir")).toString();
    aInit->outputName = QFileInfo(aSettings.value(QStringLiteral("export_last_name")).toString())
                            .completeBaseName();

    // Per-project inputs: a frame range belongs to the animation it was chosen in.
    const QString key = QStringLiteral("export_inputs/") + aProjectKey;
    const QJsonArray ranges =
        QJsonDocument::fromJson(aSettings.value(key + QStringLiteral("/ranges")).toString().toUtf8())
            .array();
    for (const QJsonValue& v : ranges) {
        const QJsonArray pair = v.toArray();
        if (pair.size() != 2) continue;
        aInit->ranges.append(ctrl::FrameRange{
            std::clamp(pair.at(0).toInt(), aFirstFrame, aLastFrame),
            std::clamp(pair.at(1).toInt(), aFirstFrame, aLastFrame)});
    }
    const int w = aSettings.value(key + QStringLiteral("/width"), 0).toInt();
    const int h = aSettings.value(key + QStringLiteral("/height"), 0).toInt();
    if (w > 0 && h > 0) aInit->requestedSize = QSize(w, h);
    aInit->fps = aSettings.value(key + QStringLiteral("/fps"), 0).toInt();
}

void ExportFormModel::savePreferences(QSettings& aSettings, const QString& aProjectKey) const {
    aSettings.setValue(QStringLiteral("export_destination"), destinationId());
    // Write the legacy order back too: the quick-export menu and an older build
    // read the same key, and "Best" must not arrive as "Smaller file".
    int legacyQuality = 1;
    switch (mQualityIndex) {
    case 1: legacyQuality = 0; break;
    case 2: legacyQuality = 2; break;
    case 3: legacyQuality = 3; break;
    default: legacyQuality = 1; break;
    }
    aSettings.setValue(QStringLiteral("export_quality_bucket"), legacyQuality);
    aSettings.setValue(QStringLiteral("export_aspect_ratio"), mKeepAspectRatio ? 1 : 2);
    aSettings.setValue(QStringLiteral("export_allow_transparency"), mTransparencyPreference);
    aSettings.setValue(QStringLiteral("export_allow_audio"), includeSound());
    aSettings.setValue(QStringLiteral("export_audio_bitrate"), mAudioBitrateKbps);
    aSettings.setValue(QStringLiteral("export_audio_sample_rate"), mAudioSampleRateOverride);
    aSettings.setValue(QStringLiteral("export_audio_channels"), mAudioChannelsOverride);
    aSettings.setValue(QStringLiteral("export_rate_control"),
                       mRateControlExplicit ? mRateControl : 0);
    aSettings.setValue(QStringLiteral("export_video_bitrate"), mBitrateKbps);
    aSettings.setValue(QStringLiteral("export_keyframe_interval"), mKeyframeInterval);
    aSettings.setValue(QStringLiteral("export_max_bitrate"), mMaxBitrateKbps);
    aSettings.setValue(QStringLiteral("export_color_space"), mColorSpace);
    aSettings.setValue(QStringLiteral("export_color_range"), mColorRange);
    aSettings.setValue(QStringLiteral("export_size_cap_mb"),
                       double(mSizeCapBytes) / (1024.0 * 1024.0));
    aSettings.setValue(QStringLiteral("export_fit_under_limit"), mFitUnderLimit);
    aSettings.setValue(QStringLiteral("export_fit_quality"), mFitQuality);
    aSettings.setValue(QStringLiteral("export_fit_scale"), mFitScale);
    aSettings.setValue(QStringLiteral("export_fit_frames"), mFitFrames);
    aSettings.setValue(QStringLiteral("export_image_quality"), mImageQuality);
    aSettings.setValue(QStringLiteral("export_loop_anim"), mLoopCount != -1);
    aSettings.setValue(QStringLiteral("export_loop_count"), mLoopCount);
    aSettings.setValue(QStringLiteral("export_custom_palette"), mCustomPalette);
    aSettings.setValue(QStringLiteral("export_palette_path"), mPalettePath);
    aSettings.setValue(QStringLiteral("export_last_dir"), mOutputDirectory);
    aSettings.setValue(QStringLiteral("export_overwrite"), overwriteMode());
    // The STEM, not fileText(): a sequence's fileText is "stem0001.png", and feeding
    // that back as the name would number the next export "stem00010001.png".
    aSettings.setValue(QStringLiteral("export_last_name"), mOutputName);

    const QString key = QStringLiteral("export_inputs/") + aProjectKey;
    QJsonArray ranges;
    for (const ctrl::FrameRange& range : mRanges.ranges()) {
        QJsonArray pair;
        pair << range.first << range.last;
        ranges << pair;
    }
    aSettings.setValue(key + QStringLiteral("/ranges"),
                       QString::fromUtf8(
                           QJsonDocument(ranges).toJson(QJsonDocument::Compact)));
    aSettings.setValue(key + QStringLiteral("/width"), mWidth);
    aSettings.setValue(key + QStringLiteral("/height"), mHeight);
    aSettings.setValue(key + QStringLiteral("/fps"), mFps);
}

// ---- presets ---------------------------------------------------------------
//
// The store is QSettings, one JSON object per destination: {name: fields}.
// A preset describes the DELIVERABLE, so the file name, folder, range and
// overwrite policy are deliberately absent; those are this export's or this
// project's, not the destination's.

namespace {

QString presetStoreKey(const QString& aDestinationId) {
    return QStringLiteral("export_presets/")
           + (aDestinationId.isEmpty() ? QStringLiteral("custom") : aDestinationId);
}

// True when every field the model produces is present in the stored object with
// the same value. Extra keys in the stored object are ignored, so a preset saved
// by a newer build does not read as modified when an older build opens it.
bool presetFieldsMatch(const QJsonObject& aCurrent, const QJsonObject& aStored) {
    for (auto it = aCurrent.constBegin(); it != aCurrent.constEnd(); ++it) {
        const QJsonValue stored = aStored.value(it.key());
        if (stored.isUndefined()) return false;
        if (it.value().isDouble() && stored.isDouble()) {
            if (it.value().toDouble() != stored.toDouble()) return false;
        } else if (it.value() != stored) {
            return false;
        }
    }
    return true;
}

} // namespace

QJsonObject ExportFormModel::presetStore() const {
    QSettings settings;
    const QString raw = settings.value(presetStoreKey(destinationId())).toString();
    return QJsonDocument::fromJson(raw.toUtf8()).object();
}

void ExportFormModel::persistPresetStore(const QJsonObject& aStore) {
    QSettings settings;
    settings.setValue(presetStoreKey(destinationId()),
                      QString::fromUtf8(QJsonDocument(aStore).toJson(QJsonDocument::Compact)));
    settings.sync();
}

void ExportFormModel::loadPresetStore() {
    const QJsonObject store = presetStore();
    QStringList names = store.keys();
    std::sort(names.begin(), names.end());
    mPresetNames = names;
    if (!mPresetName.isEmpty() && !store.contains(mPresetName)) mPresetName.clear();
    mPresetError.clear();
    if (!mApplyingPreset) updatePresetModified();
    emit presetsChanged();
}

QJsonObject ExportFormModel::presetJson() const {
    QJsonObject o;
    o.insert(QStringLiteral("quality"), mQualityIndex);
    o.insert(QStringLiteral("width"), mWidth);
    o.insert(QStringLiteral("height"), mHeight);
    o.insert(QStringLiteral("fps"), mFps);
    o.insert(QStringLiteral("transparency"), mTransparency);
    o.insert(QStringLiteral("includeSound"), includeSound());
    o.insert(QStringLiteral("audioBitrate"), mAudioBitrateKbps);
    o.insert(QStringLiteral("audioRate"), mAudioSampleRateOverride);
    o.insert(QStringLiteral("audioChannels"), mAudioChannelsOverride);
    o.insert(QStringLiteral("sizeCapMB"), sizeCapMB());
    o.insert(QStringLiteral("imageQuality"), mImageQuality);
    o.insert(QStringLiteral("sequenceStart"), mSpec.output.startNumber);
    o.insert(QStringLiteral("sequenceDigits"), mSpec.output.digits);
    o.insert(QStringLiteral("rateControl"), mRateControl);
    o.insert(QStringLiteral("rateControlExplicit"), mRateControlExplicit);
    o.insert(QStringLiteral("qualityOverride"), mQualityOverride);
    o.insert(QStringLiteral("bitrate"), mBitrateKbps);
    o.insert(QStringLiteral("profile"), mVideoProfile);
    o.insert(QStringLiteral("level"), mVideoLevel);
    o.insert(QStringLiteral("keyframe"), mKeyframeInterval);
    o.insert(QStringLiteral("maxBitrate"), mMaxBitrateKbps);
    o.insert(QStringLiteral("twoPass"), mTwoPass);
    o.insert(QStringLiteral("colorSpace"), mColorSpace);
    o.insert(QStringLiteral("colorRange"), mColorRange);
    o.insert(QStringLiteral("loop"), mLoopCount != -1);
    o.insert(QStringLiteral("loopCount"), mLoopCount);
    o.insert(QStringLiteral("fitUnderLimit"), mFitUnderLimit);
    o.insert(QStringLiteral("fitQuality"), mFitQuality);
    o.insert(QStringLiteral("fitScale"), mFitScale);
    o.insert(QStringLiteral("fitFrames"), mFitFrames);
    o.insert(QStringLiteral("gifDither"), mGifDither);
    o.insert(QStringLiteral("gifPalette"), mGifPaletteMode);
    o.insert(QStringLiteral("customPalette"), mCustomPalette);
    o.insert(QStringLiteral("palettePath"), mPalettePath);
    o.insert(QStringLiteral("keepAspect"), mKeepAspectRatio);
    o.insert(QStringLiteral("format"), mSpec.manualContainer);
    o.insert(QStringLiteral("codec"), mSpec.request.codec);
    return o;
}

void ExportFormModel::updatePresetModified() {
    if (mApplyingPreset) return;
    bool modified = false;
    if (!mPresetName.isEmpty()) {
        const QJsonObject stored = presetStore().value(mPresetName).toObject();
        if (stored.isEmpty()) {
            mPresetName.clear();
            modified = false;
        } else {
            modified = !presetFieldsMatch(presetJson(), stored);
        }
    }
    if (modified == mPresetModified) return;
    mPresetModified = modified;
    emit presetModifiedChanged();
}

bool ExportFormModel::applyPreset(const QString& aName) {
    if (aName.isEmpty()) {
        mPresetName.clear();
        mPresetError.clear();
        updatePresetModified();
        mPresetModified = false;
        emit presetsChanged();
        return true;
    }
    const QJsonObject stored = presetStore().value(aName).toObject();
    if (stored.isEmpty()) {
        mPresetError = QCoreApplication::translate("gui::ExportFormModel",
                                                   "That preset no longer exists.");
        emit presetsChanged();
        return false;
    }
    mApplyingPreset = true;
    mPresetError.clear();

    // The format override first: the rows it re-derives (codec, quality number,
    // bitrate) are then set from the preset rather than from the old format.
    if (stored.contains(QStringLiteral("format"))) {
        const QString container = stored.value(QStringLiteral("format")).toString();
        if (customFormat()) {
            mSpec.manualContainer =
                container.isEmpty() ? QStringLiteral("mp4") : container;
            mSpec.manualCodec = stored.value(QStringLiteral("codec")).toString();
            mSpec.request.codec = mSpec.manualCodec;
            mCodecPinned = !mSpec.manualCodec.isEmpty();
            mCodecIndex = -1;
        } else {
            const QVariantList options = formatOptions();
            int index = 0;
            for (int i = 0; i < options.size(); ++i) {
                if (options.at(i).toMap().value(QStringLiteral("id")).toString() == container) {
                    index = i;
                    break;
                }
            }
            setFormatIndex(index);
        }
    }
    // A named destination's codec choice is part of the deliverable too. It is
    // stored as the encoder/format key, re-validated against the choices the
    // chosen format offers now; an unavailable one falls back to the default.
    if (!customFormat()) {
        const QString storedCodec = stored.value(QStringLiteral("codec")).toString();
        mSpec.request.codec.clear();
        mCodecPinned = false;
        mCodecIndex = -1;
        if (!storedCodec.isEmpty()) {
            const QString wantedKey = ctrl::formatKeyForEncoder(storedCodec);
            for (int i = 0; i < mCodecChoices.size(); ++i) {
                const QString encoder = mCodecChoices.at(i).encoder;
                if (encoder == storedCodec
                    || (!wantedKey.isEmpty()
                        && ctrl::formatKeyForEncoder(encoder) == wantedKey)) {
                    mSpec.request.codec = encoder;
                    mCodecPinned = true;
                    mCodecIndex = i;
                    break;
                }
            }
        }
    }
    const int width = stored.value(QStringLiteral("width")).toInt();
    const int height = stored.value(QStringLiteral("height")).toInt();
    if (width > 0 && height > 0) setRequestedSize(QSize(width, height));
    setFps(stored.value(QStringLiteral("fps")).toInt(mFps));
    setQualityIndex(stored.value(QStringLiteral("quality")).toInt(mQualityIndex));
    {
        const int storedOverride =
            stored.value(QStringLiteral("qualityOverride")).toInt(mQualityOverride);
        if (storedOverride < 0) setQualityOverrideToAuto();
        else setQualityOverride(storedOverride);
    }
    setBitrateKbps(stored.value(QStringLiteral("bitrate")).toInt(mBitrateKbps));
    setTransparency(stored.value(QStringLiteral("transparency")).toBool(mTransparency));
    setIncludeSound(stored.value(QStringLiteral("includeSound")).toBool(includeSound()));
    setAudioBitrateKbps(stored.value(QStringLiteral("audioBitrate")).toInt(mAudioBitrateKbps));
    setAudioSampleRateOverride(
        stored.value(QStringLiteral("audioRate")).toInt(mAudioSampleRateOverride));
    setAudioChannelsOverride(
        stored.value(QStringLiteral("audioChannels")).toInt(mAudioChannelsOverride));
    setSizeCapMB(stored.value(QStringLiteral("sizeCapMB")).toDouble(sizeCapMB()));
    setImageQuality(stored.value(QStringLiteral("imageQuality")).toInt(mImageQuality));
    setSequenceStart(stored.value(QStringLiteral("sequenceStart")).toInt(mSpec.output.startNumber));
    setSequenceDigits(stored.value(QStringLiteral("sequenceDigits")).toInt(mSpec.output.digits));
    setRateControlIndex(stored.value(QStringLiteral("rateControl")).toInt(mRateControl));
    mRateControlExplicit =
        stored.value(QStringLiteral("rateControlExplicit")).toBool(mRateControlExplicit);
    setVideoProfile(stored.value(QStringLiteral("profile")).toInt(mVideoProfile));
    setVideoLevel(stored.value(QStringLiteral("level")).toInt(mVideoLevel));
    setKeyframeInterval(stored.value(QStringLiteral("keyframe")).toInt(mKeyframeInterval));
    setMaxBitrateKbps(stored.value(QStringLiteral("maxBitrate")).toInt(mMaxBitrateKbps));
    setTwoPass(stored.value(QStringLiteral("twoPass")).toBool(mTwoPass));
    setColorSpace(stored.value(QStringLiteral("colorSpace")).toInt(mColorSpace));
    setColorRange(stored.value(QStringLiteral("colorRange")).toInt(mColorRange));
    if (stored.contains(QStringLiteral("loopCount"))) {
        setLoopCount(stored.value(QStringLiteral("loopCount")).toInt(mLoopCount));
    } else {
        setLoopForever(stored.value(QStringLiteral("loop")).toBool(mLoopCount != -1));
    }
    setFitUnderLimit(stored.value(QStringLiteral("fitUnderLimit")).toBool(mFitUnderLimit));
    setFitQuality(stored.value(QStringLiteral("fitQuality")).toBool(mFitQuality));
    setFitScale(stored.value(QStringLiteral("fitScale")).toBool(mFitScale));
    setFitFrames(stored.value(QStringLiteral("fitFrames")).toBool(mFitFrames));
    setGifDitherIndex(stored.value(QStringLiteral("gifDither")).toInt(mGifDither));
    setGifPaletteMode(stored.value(QStringLiteral("gifPalette")).toInt(mGifPaletteMode));
    setCustomPalette(stored.value(QStringLiteral("customPalette")).toBool(mCustomPalette));
    const QString palette = stored.value(QStringLiteral("palettePath")).toString();
    if (!palette.isEmpty()) setPalettePath(palette);
    setKeepAspectRatio(stored.value(QStringLiteral("keepAspect")).toBool(mKeepAspectRatio));

    mApplyingPreset = false;
    mPresetName = aName;
    refresh();
    updatePresetModified();
    emit presetsChanged();
    return true;
}

bool ExportFormModel::savePreset(const QString& aName) {
    const QString name = aName.trimmed();
    if (name.isEmpty()) {
        mPresetError = QCoreApplication::translate("gui::ExportFormModel",
                                                   "Name the preset.");
        emit presetsChanged();
        return false;
    }
    if (name.size() > 40) {
        mPresetError = QCoreApplication::translate("gui::ExportFormModel",
                                                   "Preset names can be at most 40 characters.");
        emit presetsChanged();
        return false;
    }
    QJsonObject store = presetStore();
    for (auto it = store.constBegin(); it != store.constEnd(); ++it) {
        if (it.key().compare(name, Qt::CaseInsensitive) != 0) continue;
        // Saving under the SELECTED preset's own name updates it: the save
        // dialog opens prefilled with that exact name, so refusing it would
        // make a tuned preset impossible to update without deleting it first.
        // A different case is a DIFFERENT name (case-insensitive collision) and
        // stays refused, as any other existing name does.
        if (name != mPresetName || it.key() != mPresetName) {
            mPresetError = QCoreApplication::translate(
                "gui::ExportFormModel", "A preset with that name already exists.");
            emit presetsChanged();
            return false;
        }
        store.remove(it.key());
        break;
    }
    store.insert(name, presetJson());
    persistPresetStore(store);
    mPresetError.clear();
    mPresetName = name;
    mPresetModified = false;
    loadPresetStore();
    emit presetModifiedChanged();
    return true;
}

bool ExportFormModel::exportPresetToPath(const QString& aName, const QString& aPath) {
    const QJsonObject stored = presetStore().value(aName).toObject();
    if (aName.isEmpty() || stored.isEmpty()) {
        mPresetError = QCoreApplication::translate("gui::ExportFormModel",
                                                   "Choose a saved preset to export.");
        emit presetsChanged();
        return false;
    }
    QJsonObject envelope;
    envelope.insert(QStringLiteral("format"), QStringLiteral("animeeffects-export-preset"));
    envelope.insert(QStringLiteral("version"), 1);
    envelope.insert(QStringLiteral("destination"), destinationId());
    envelope.insert(QStringLiteral("destinationLabel"), destinationLabel());
    envelope.insert(QStringLiteral("name"), aName);
    envelope.insert(QStringLiteral("settings"), stored);
    QFile file(aPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        mPresetError = QCoreApplication::translate("gui::ExportFormModel",
                                                   "The preset could not be written to %1.")
                           .arg(aPath);
        emit presetsChanged();
        return false;
    }
    const QByteArray json =
        QJsonDocument(envelope).toJson(QJsonDocument::Indented);
    if (file.write(json) != json.size()) {
        mPresetError = QCoreApplication::translate("gui::ExportFormModel",
                                                   "The preset could not be written to %1.")
                           .arg(aPath);
        emit presetsChanged();
        return false;
    }
    mPresetError.clear();
    emit presetsChanged();
    return true;
}

bool ExportFormModel::importPresetFromPath(const QString& aPath) {
    QFile file(aPath);
    if (!file.open(QIODevice::ReadOnly)) {
        mPresetError = QCoreApplication::translate("gui::ExportFormModel",
                                                   "The preset file could not be read.");
        emit presetsChanged();
        return false;
    }
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    const QJsonObject envelope = doc.object();
    if (parseError.error != QJsonParseError::NoError
        || envelope.value(QStringLiteral("format")).toString()
               != QLatin1String("animeeffects-export-preset")) {
        mPresetError = QCoreApplication::translate("gui::ExportFormModel",
                                                   "That file is not an export preset.");
        emit presetsChanged();
        return false;
    }
    if (envelope.value(QStringLiteral("version")).toInt(0) > 1) {
        mPresetError = QCoreApplication::translate(
            "gui::ExportFormModel", "That preset was written by a newer version.");
        emit presetsChanged();
        return false;
    }
    const QString fileDestination = envelope.value(QStringLiteral("destination")).toString();
    if (fileDestination != destinationId()) {
        QString label = envelope.value(QStringLiteral("destinationLabel")).toString();
        if (label.isEmpty()) label = fileDestination.isEmpty()
                                          ? QCoreApplication::translate("gui::ExportFormModel",
                                                                        "Custom format")
                                          : fileDestination;
        mPresetError = QCoreApplication::translate(
                           "gui::ExportFormModel",
                           "That preset is for %1, not %2. Choose that destination first.")
                           .arg(label, destinationLabel());
        emit presetsChanged();
        return false;
    }
    const QJsonObject settings = envelope.value(QStringLiteral("settings")).toObject();
    if (settings.isEmpty()) {
        mPresetError = QCoreApplication::translate("gui::ExportFormModel",
                                                   "That preset has no settings.");
        emit presetsChanged();
        return false;
    }
    QString name = envelope.value(QStringLiteral("name")).toString().trimmed();
    if (name.isEmpty()) name = QFileInfo(aPath).completeBaseName();
    if (name.size() > 40) name = name.left(40).trimmed();
    QJsonObject store = presetStore();
    QString unique = name;
    for (int suffix = 2; store.contains(unique) && suffix < 100; ++suffix) {
        unique = QStringLiteral("%1 (%2)").arg(name).arg(suffix);
    }
    store.insert(unique, settings);
    persistPresetStore(store);
    mPresetName = unique;
    mPresetModified = false;
    mPresetError.clear();
    loadPresetStore();
    emit presetModifiedChanged();
    return true;
}

void ExportFormModel::clearPresetError() {
    if (mPresetError.isEmpty()) return;
    mPresetError.clear();
    emit presetsChanged();
}

void ExportFormModel::deletePreset(const QString& aName) {
    QJsonObject store = presetStore();
    if (!store.contains(aName)) return;
    store.remove(aName);
    persistPresetStore(store);
    if (mPresetName == aName) {
        mPresetName.clear();
        mPresetModified = false;
        emit presetModifiedChanged();
    }
    mPresetError.clear();
    loadPresetStore();
}

} // namespace gui
