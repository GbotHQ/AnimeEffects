#ifndef GUI_EXPORT_EXPORTFORMMODEL_H
#define GUI_EXPORT_EXPORTFORMMODEL_H

#include <QAbstractListModel>
#include <QColor>
#include <QJsonObject>
#include <QObject>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QVector>

#include "ctrl/ExportTarget.h"
#include "ctrl/export/ExportTypes.h"
#include "gui/export/ExportSummary.h"

class QSettings;

namespace gui {

class ExportRangeListModel;

// One thing the form can point at: the model's answer to "why can I not
// export", addressed to a FIELD rather than to a modal dialog.
//
// The rows are the same ValidationIssue values the engine uses; the model is
// only what a Qt Quick scene can repeat over. `fieldId` names the control
// ("output.path", "ranges", "advanced.bitrate"), so the page can mark the
// offending row instead of printing a wall of text (review D18).
class ValidationIssueModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(int errorCount READ errorCount NOTIFY countChanged)
    Q_PROPERTY(int warningCount READ warningCount NOTIFY countChanged)
public:
    enum Role {
        FieldRole = Qt::UserRole + 1,
        MessageRole,
        DetailRole,
        SeverityRole, // "error" / "warning" / "info"
    };

    explicit ValidationIssueModel(QObject* aParent = nullptr);

    int rowCount(const QModelIndex& aParent = QModelIndex()) const override;
    QVariant data(const QModelIndex& aIndex, int aRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return mIssues.size(); }
    int errorCount() const;
    int warningCount() const;
    const QList<ctrl::exporting::ValidationIssue>& issues() const { return mIssues; }
    void setIssues(const QList<ctrl::exporting::ValidationIssue>& aIssues);

    // The control ids that carry an error / any issue, as one space-separated
    // string QML can search. A list property would allocate per row; the page
    // asks "does field X carry an error" once per row.
    Q_INVOKABLE bool hasError(const QString& aFieldId) const;
    Q_INVOKABLE QString messageFor(const QString& aFieldId) const;
    // A warning for the field, or empty. Warnings do not block Export, so they
    // need their own accessor: `messageFor` would let an error and a warning
    // overwrite each other's sentence.
    Q_INVOKABLE QString warningFor(const QString& aFieldId) const;

signals:
    void countChanged();

private:
    QList<ctrl::exporting::ValidationIssue> mIssues;
};

// The frame selection: one row per range, so the trash button on row N removes
// row N (the widget form removed the LAST row whatever button was pressed).
class ExportRangeListModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(bool canRemove READ canRemove NOTIFY countChanged)
public:
    enum Role {
        FirstRole = Qt::UserRole + 1,
        LastRole,
        FirstNameRole,
        LastNameRole,
        CanRemoveRole,
    };

    explicit ExportRangeListModel(QObject* aParent = nullptr);

    int rowCount(const QModelIndex& aParent = QModelIndex()) const override;
    QVariant data(const QModelIndex& aIndex, int aRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return mRanges.size(); }
    bool canRemove() const { return mRanges.size() > 1; }
    const QList<ctrl::FrameRange>& ranges() const { return mRanges; }
    void setRanges(const QList<ctrl::FrameRange>& aRanges);
    void setProjectExtent(int aFirst, int aLast);

    Q_INVOKABLE void addRange(int aLastFrame);
    Q_INVOKABLE void removeRange(int aIndex);
    Q_INVOKABLE void setRangeFirst(int aIndex, int aValue);
    Q_INVOKABLE void setRangeLast(int aIndex, int aValue);

    int spanFirst() const;
    int spanLast() const;

signals:
    void countChanged();
    void rangesChanged();

private:
    QList<ctrl::FrameRange> mRanges;
    int mProjectFirst = 0;
    int mProjectLast = 0;
};

// Everything the export window decides, as a value model: the spec being edited,
// the plan that spec produces, the plain-language summary of that plan, and the
// issues that stop it. No widget, no GL, no dialog - tests/export_form.cpp drives
// exactly this class.
//
// The target architecture's rule (docs/design/export/export-refactor-plan.md):
// the UI reads a plan; it never reconstructs one. Every visible number is a
// property computed from mPlan/mSummary here, and the Export button hands the job
// the same spec this model planned from.
class ExportFormModel : public QObject {
    Q_OBJECT

    // ---- the destination ---------------------------------------------------
    Q_PROPERTY(QString destinationId READ destinationId WRITE setDestinationId NOTIFY destinationChanged)
    Q_PROPERTY(QString destinationLabel READ destinationLabel NOTIFY destinationChanged)
    Q_PROPERTY(QString destinationIconName READ destinationIconName NOTIFY destinationChanged)
    Q_PROPERTY(bool customFormat READ customFormat NOTIFY destinationChanged)
    Q_PROPERTY(bool destinationChosen READ destinationChosen NOTIFY destinationChanged)

    // ---- the file ----------------------------------------------------------
    Q_PROPERTY(QString outputDirectory READ outputDirectory WRITE setOutputDirectory NOTIFY outputChanged)
    Q_PROPERTY(QString outputName READ outputName WRITE setOutputName NOTIFY outputChanged)
    Q_PROPERTY(QString outputExtension READ outputExtension NOTIFY planChanged)
    Q_PROPERTY(QString outputPath READ outputPath NOTIFY outputChanged)
    // What the File row shows: "name.mp4", or "name0001.png" for a sequence.
    Q_PROPERTY(QString fileText READ fileText NOTIFY outputChanged)
    Q_PROPERTY(QString directoryText READ directoryText NOTIFY outputChanged)

    // What happens when the name is taken. The engine has three policies; the
    // window shows all three and states the consequence before Export is pressed.
    Q_PROPERTY(QString overwriteMode READ overwriteMode WRITE setOverwriteMode NOTIFY overwriteChanged)
    Q_PROPERTY(QVariantList overwriteOptions READ overwriteOptions CONSTANT)
    Q_PROPERTY(bool outputCollision READ outputCollision NOTIFY outputChanged)
    Q_PROPERTY(QString outputCollisionPath READ outputCollisionPath NOTIFY outputChanged)
    // True when the policy is Ask and the name is taken: the window confirms
    // before it starts a job that would have to fail on the transaction's check.
    Q_PROPERTY(bool needsOverwriteConfirmation READ needsOverwriteConfirmation NOTIFY outputChanged)
    // One sentence for the summary: "cat.mp4 already exists; the export will be
    // saved as cat (2).mp4." Empty when there is nothing to say.
    Q_PROPERTY(QString overwriteText READ overwriteText NOTIFY outputChanged)
    // The confirmation's own sentence. `overwriteText` is written for the
    // settings page ("you will be asked"); repeating it inside the question it
    // announces would tell the user they are about to be asked while asking.
    Q_PROPERTY(QString overwriteQuestion READ overwriteQuestion NOTIFY outputChanged)

    // ---- the base rows -----------------------------------------------------
    Q_PROPERTY(QVariantList sizeOptions READ sizeOptions NOTIFY sizeOptionsChanged)
    Q_PROPERTY(int sizeIndex READ sizeIndex WRITE setSizeIndex NOTIFY sizeChanged)
    Q_PROPERTY(bool sizeEditable READ sizeEditable NOTIFY constraintsChanged)
    Q_PROPERTY(int width READ width WRITE setWidth NOTIFY sizeChanged)
    Q_PROPERTY(int height READ height WRITE setHeight NOTIFY sizeChanged)
    Q_PROPERTY(bool keepAspectRatio READ keepAspectRatio WRITE setKeepAspectRatio NOTIFY sizeChanged)
    Q_PROPERTY(QString sizeText READ sizeText NOTIFY planChanged)

    Q_PROPERTY(QStringList qualityLabels READ qualityLabels NOTIFY qualityChanged)
    Q_PROPERTY(int qualityIndex READ qualityIndex WRITE setQualityIndex NOTIFY qualityChanged)
    Q_PROPERTY(bool qualityVisible READ qualityVisible NOTIFY constraintsChanged)
    // The combo's fourth answer: true while the user has named the codec's own
    // number, which is exactly when the intent is NOT in charge. Naming a number
    // must not leave "Recommended" standing over it - the shipped convention is
    // that the combo reads "Custom" instead of disabling.
    Q_PROPERTY(bool qualityCustom READ qualityCustom NOTIFY qualityOverrideChanged)

    Q_PROPERTY(bool transparencyVisible READ transparencyVisible NOTIFY constraintsChanged)
    Q_PROPERTY(bool transparencyLocked READ transparencyLocked NOTIFY constraintsChanged)
    Q_PROPERTY(bool transparency READ transparency WRITE setTransparency NOTIFY transparencyChanged)

    Q_PROPERTY(bool soundVisible READ soundVisible NOTIFY constraintsChanged)
    Q_PROPERTY(bool includeSound READ includeSound WRITE setIncludeSound NOTIFY soundChanged)
    // The audio encoder's rate, a quality knob with no layout consequence. 0 =
    // the destination's declared rate (shown as Auto).
    Q_PROPERTY(bool audioBitrateVisible READ audioBitrateVisible NOTIFY constraintsChanged)
    Q_PROPERTY(int audioBitrateKbps READ audioBitrateKbps WRITE setAudioBitrateKbps
                   NOTIFY audioBitrateChanged)
    // The audio LAYOUT (sample rate and channel count). Auto follows the
    // destination's pinned spec; an explicit value is an Advanced override that
    // the summary warns about when it contradicts a destination that pins one.
    Q_PROPERTY(bool audioLayoutVisible READ audioLayoutVisible NOTIFY constraintsChanged)
    Q_PROPERTY(QVariantList audioSampleRateOptions READ audioSampleRateOptions
                   NOTIFY audioLayoutOptionsChanged)
    Q_PROPERTY(int audioSampleRateOverride READ audioSampleRateOverride
                   WRITE setAudioSampleRateOverride NOTIFY audioLayoutChanged)
    Q_PROPERTY(QVariantList audioChannelOptions READ audioChannelOptions
                   NOTIFY audioLayoutOptionsChanged)
    Q_PROPERTY(int audioChannelsOverride READ audioChannelsOverride
                   WRITE setAudioChannelsOverride NOTIFY audioLayoutChanged)

    // ---- the summary -------------------------------------------------------
    // The exact PROJECT frames the preview samples from. The strip's tiles name
    // their own frame, but a reader must not have to infer whether 0/100/200 was
    // hardcoded or is this plan's selection; the heading states the range the
    // samples come from, after caps.
    Q_PROPERTY(QString previewRangeText READ previewRangeText NOTIFY planChanged)
    // What the strip's pixels went through that the render did not: a GIF's
    // palette. Empty for every other artifact.
    Q_PROPERTY(QString previewPaletteNote READ previewPaletteNote NOTIFY planChanged)
    Q_PROPERTY(QString summaryLine READ summaryLine NOTIFY summaryChanged)
    Q_PROPERTY(QString summaryCapLine READ summaryCapLine NOTIFY summaryChanged)
    Q_PROPERTY(QString summaryLimitsLine READ summaryLimitsLine NOTIFY summaryChanged)
    Q_PROPERTY(QString summaryEffectiveLine READ summaryEffectiveLine NOTIFY summaryChanged)
    Q_PROPERTY(QString summaryLoopLine READ summaryLoopLine NOTIFY summaryChanged)
    Q_PROPERTY(QString qualityValueText READ qualityValueText NOTIFY summaryChanged)
    Q_PROPERTY(QString qualityNoteText READ qualityNoteText NOTIFY summaryChanged)
    Q_PROPERTY(QString imageQualityLabel READ imageQualityLabel NOTIFY summaryChanged)
    Q_PROPERTY(QString fpsCapText READ fpsCapText NOTIFY summaryChanged)
    Q_PROPERTY(QString summaryArtifact READ summaryArtifact NOTIFY summaryChanged)
    // The chosen destination's own explanation (the catalogue note; Adobe's
    // preset Comments equivalent). Shown on the BASE view, one disclosure away,
    // not behind Advanced: a destination's terms belong with its label.
    Q_PROPERTY(QString destinationNote READ destinationNote NOTIFY destinationChanged)
    Q_PROPERTY(QStringList summaryNotes READ summaryNotes NOTIFY summaryChanged)
    Q_PROPERTY(QStringList summaryWarnings READ summaryWarnings NOTIFY summaryChanged)
    // Field-level WARNINGS (a low bitrate, a double extension). Errors have their
    // own inline sentence; warnings must be visible somewhere too, and the summary
    // box is the one place a reader looks for "what should I know".
    Q_PROPERTY(QStringList validationWarnings READ validationWarnings NOTIFY issuesChanged)

    // ---- advanced ----------------------------------------------------------
    Q_PROPERTY(bool advancedOpen READ advancedOpen WRITE setAdvancedOpen NOTIFY advancedOpenChanged)

    // Custom format / the destination's accepted codecs. These rows live in
    // Advanced; the base view never shows a format or a codec.
    Q_PROPERTY(QVariantList formatOptions READ formatOptions NOTIFY formatOptionsChanged)
    Q_PROPERTY(int formatIndex READ formatIndex WRITE setFormatIndex NOTIFY formatChanged)
    Q_PROPERTY(bool formatVisible READ formatVisible NOTIFY constraintsChanged)
    Q_PROPERTY(QVariantList codecOptions READ codecOptions NOTIFY codecOptionsChanged)
    Q_PROPERTY(int codecIndex READ codecIndex WRITE setCodecIndex NOTIFY codecChanged)
    Q_PROPERTY(bool codecVisible READ codecVisible NOTIFY constraintsChanged)
    Q_PROPERTY(QString codecText READ codecText NOTIFY planChanged)

    Q_PROPERTY(int fps READ fps WRITE setFps NOTIFY fpsChanged)
    Q_PROPERTY(int fpsMaximum READ fpsMaximum NOTIFY fpsChanged)
    Q_PROPERTY(bool fpsVisible READ fpsVisible NOTIFY constraintsChanged)
    Q_PROPERTY(int nativeFps READ nativeFps NOTIFY constraintsChanged)

    Q_PROPERTY(ExportRangeListModel* ranges READ ranges CONSTANT)
    Q_PROPERTY(bool rangeVisible READ rangeVisible NOTIFY constraintsChanged)
    Q_PROPERTY(bool sequenceOptionsVisible READ sequenceOptionsVisible NOTIFY constraintsChanged)
    Q_PROPERTY(int sequenceStart READ sequenceStart WRITE setSequenceStart NOTIFY sequenceOptionsChanged)
    Q_PROPERTY(int sequenceDigits READ sequenceDigits WRITE setSequenceDigits NOTIFY sequenceOptionsChanged)

    Q_PROPERTY(bool loopVisible READ loopVisible NOTIFY constraintsChanged)
    Q_PROPERTY(bool loopForever READ loopForever WRITE setLoopForever NOTIFY loopChanged)
    Q_PROPERTY(bool loopLocked READ loopLocked NOTIFY constraintsChanged)
    Q_PROPERTY(bool loopEnabled READ loopEnabled WRITE setLoopEnabled NOTIFY loopChanged)
    Q_PROPERTY(int loopCount READ loopCount WRITE setLoopCount NOTIFY loopChanged)
    Q_PROPERTY(int loopCountMinimum READ loopCountMinimum NOTIFY constraintsChanged)
    Q_PROPERTY(int loopCountMaximum READ loopCountMaximum NOTIFY constraintsChanged)
    Q_PROPERTY(bool loopCountEditable READ loopCountEditable NOTIFY constraintsChanged)
    Q_PROPERTY(QString loopStatusText READ loopStatusText NOTIFY planChanged)
    Q_PROPERTY(bool paletteVisible READ paletteVisible NOTIFY constraintsChanged)
    Q_PROPERTY(bool customPalette READ customPalette WRITE setCustomPalette NOTIFY paletteChanged)
    Q_PROPERTY(QString palettePath READ palettePath NOTIFY paletteChanged)
    // GIF only: the mapping between the 256-colour palette and the pixels.
    // 0 = none, 1 = error diffusion (the professional default family), 2 = ordered.
    Q_PROPERTY(bool gifDitherVisible READ gifDitherVisible NOTIFY constraintsChanged)
    Q_PROPERTY(QVariantList gifDitherOptions READ gifDitherOptions CONSTANT)
    Q_PROPERTY(int gifDitherIndex READ gifDitherIndex WRITE setGifDitherIndex
                   NOTIFY gifDitherChanged)
    // GIF only: one colour table for the animation, or a local table per frame
    // (Aseprite/ScreenToGif's option; the file is larger and colours can jump at
    // a table boundary, but each frame keeps its own colours).
    Q_PROPERTY(bool gifPaletteModeVisible READ gifPaletteModeVisible
                   NOTIFY constraintsChanged)
    Q_PROPERTY(QVariantList gifPaletteModeOptions READ gifPaletteModeOptions CONSTANT)
    Q_PROPERTY(int gifPaletteMode READ gifPaletteMode WRITE setGifPaletteMode
                   NOTIFY gifPaletteModeChanged)

    // The encoder's own numbers, all Advanced-only.
    Q_PROPERTY(bool qualityOverrideVisible READ qualityOverrideVisible NOTIFY constraintsChanged)
    Q_PROPERTY(int qualityOverride READ qualityOverride WRITE setQualityOverride NOTIFY qualityOverrideChanged)
    Q_PROPERTY(int qualityOverrideMinimum READ qualityOverrideMinimum NOTIFY qualityOverrideChanged)
    Q_PROPERTY(int qualityOverrideMaximum READ qualityOverrideMaximum NOTIFY qualityOverrideChanged)
    Q_PROPERTY(bool qualityOverrideAuto READ qualityOverrideAuto NOTIFY qualityOverrideChanged)
    Q_PROPERTY(QString qualityOverrideLabel READ qualityOverrideLabel NOTIFY qualityOverrideChanged)
    Q_PROPERTY(bool bitrateVisible READ bitrateVisible NOTIFY constraintsChanged)
    Q_PROPERTY(int bitrateKbps READ bitrateKbps WRITE setBitrateKbps NOTIFY bitrateChanged)
    Q_PROPERTY(bool bitrateAuto READ bitrateAuto NOTIFY bitrateChanged)
    Q_PROPERTY(bool imageQualityVisible READ imageQualityVisible NOTIFY constraintsChanged)
    Q_PROPERTY(int imageQuality READ imageQuality WRITE setImageQuality NOTIFY imageQualityChanged)
    Q_PROPERTY(bool imageQualityAuto READ imageQualityAuto NOTIFY imageQualityChanged)

    // ---- rate control and the codec's advanced controls --------------------
    // A codec with a quality knob can be driven either by quality (the intent /
    // CRF) or by a target bitrate. A codec without one has only a bitrate; the
    // mode row is hidden and the bitrate row stays, exactly as before.
    Q_PROPERTY(bool rateControlVisible READ rateControlVisible NOTIFY constraintsChanged)
    Q_PROPERTY(QVariantList rateControlOptions READ rateControlOptions CONSTANT)
    Q_PROPERTY(int rateControlIndex READ rateControlIndex WRITE setRateControlIndex
                   NOTIFY rateControlChanged)

    // Profile / level / colour description exist only where the encoder writes
    // them (see ctrl/export/EncoderOptions.h); two-pass only where a stats file
    // is verified. Hidden, not disabled: a control the codec cannot honour is
    // not a choice.
    Q_PROPERTY(bool videoProfileVisible READ videoProfileVisible NOTIFY constraintsChanged)
    Q_PROPERTY(QVariantList videoProfileOptions READ videoProfileOptions
                   NOTIFY codecControlsChanged)
    Q_PROPERTY(int videoProfile READ videoProfile WRITE setVideoProfile
                   NOTIFY codecControlsChanged)
    Q_PROPERTY(bool videoLevelVisible READ videoLevelVisible NOTIFY constraintsChanged)
    Q_PROPERTY(QVariantList videoLevelOptions READ videoLevelOptions NOTIFY codecControlsChanged)
    Q_PROPERTY(int videoLevel READ videoLevel WRITE setVideoLevel NOTIFY codecControlsChanged)
    Q_PROPERTY(bool maxBitrateVisible READ maxBitrateVisible NOTIFY constraintsChanged)
    Q_PROPERTY(int maxBitrateKbps READ maxBitrateKbps WRITE setMaxBitrateKbps
                   NOTIFY codecControlsChanged)
    Q_PROPERTY(bool keyframeVisible READ keyframeVisible NOTIFY constraintsChanged)
    Q_PROPERTY(int keyframeInterval READ keyframeInterval WRITE setKeyframeInterval
                   NOTIFY codecControlsChanged)
    Q_PROPERTY(bool twoPassVisible READ twoPassVisible NOTIFY constraintsChanged)
    Q_PROPERTY(bool twoPass READ twoPass WRITE setTwoPass NOTIFY codecControlsChanged)
    Q_PROPERTY(bool colorDescriptionVisible READ colorDescriptionVisible
                   NOTIFY constraintsChanged)
    Q_PROPERTY(QVariantList colorSpaceOptions READ colorSpaceOptions CONSTANT)
    Q_PROPERTY(int colorSpace READ colorSpace WRITE setColorSpace NOTIFY codecControlsChanged)
    Q_PROPERTY(QVariantList colorRangeOptions READ colorRangeOptions CONSTANT)
    Q_PROPERTY(int colorRange READ colorRange WRITE setColorRange NOTIFY codecControlsChanged)

    Q_PROPERTY(double sizeCapMB READ sizeCapMB WRITE setSizeCapMB NOTIFY sizeCapChanged)
    Q_PROPERTY(bool sizeCapVisible READ sizeCapVisible NOTIFY constraintsChanged)
    Q_PROPERTY(bool sizeCapAuto READ sizeCapAuto NOTIFY sizeCapChanged)

    // ---- explicit byte-limit fitting levers --------------------------------
    Q_PROPERTY(bool fitVisible READ fitVisible NOTIFY constraintsChanged)
    Q_PROPERTY(bool fitUnderLimit READ fitUnderLimit WRITE setFitUnderLimit NOTIFY fitChanged)
    Q_PROPERTY(QString fitLimitText READ fitLimitText NOTIFY fitChanged)
    Q_PROPERTY(bool fitQuality READ fitQuality WRITE setFitQuality NOTIFY fitChanged)
    Q_PROPERTY(bool fitQualityAvailable READ fitQualityAvailable NOTIFY constraintsChanged)
    Q_PROPERTY(bool fitScale READ fitScale WRITE setFitScale NOTIFY fitChanged)
    Q_PROPERTY(bool fitFrames READ fitFrames WRITE setFitFrames NOTIFY fitChanged)
    Q_PROPERTY(QString fitConsequenceText READ fitConsequenceText NOTIFY fitChanged)

    // ---- the outcome -------------------------------------------------------
    Q_PROPERTY(gui::ValidationIssueModel* issues READ issues CONSTANT)
    // Bumped with every validation rebuild. A QML binding that calls a function
    // reading `issues` (a CONSTANT object) would never re-evaluate, because the
    // function's C++ calls register no dependency: reading this counter in the
    // function is what makes an inline error appear when it is raised.
    Q_PROPERTY(int issuesRevision READ issuesRevision NOTIFY issuesChanged)
    Q_PROPERTY(bool canExport READ canExport NOTIFY issuesChanged)
    Q_PROPERTY(QString firstIssueText READ firstIssueText NOTIFY issuesChanged)
    Q_PROPERTY(QString planError READ planError NOTIFY planChanged)

public:
    // What the form needs to know about the project and the remembered
    // preferences. Passing this instead of reaching for a project keeps the model
    // headless and linkable into a test.
    struct Init {
        QSize nativeSize;
        int nativeFps = 24;
        int projectFirstFrame = 0;
        int projectLastFrame = 0;
        int playhead = 0;
        int exportableAudioTracks = 0;
        QString projectName;

        QString destinationId;
        int qualityIndex = 1;
        QSize requestedSize; // empty = the project's own size
        int fps = 0;         // 0 = the project's rate
        QList<ctrl::FrameRange> ranges;
        bool transparency = false;
        bool keepAspectRatio = true;
        bool loop = true;
        int loopCount = 0; // -1 play once, 0 forever, >0 loop count
        // Sound is included by default when the project has any (review D7). This
        // is the MUTE control's state, not a separate "want audio" preference.
        bool includeSound = true;
        int audioBitrateKbps = 0;
        int audioSampleRateOverride = 0;
        int audioChannelsOverride = 0;
        bool customPalette = false;
        QString palettePath;
        qint64 sizeCapBytes = 0;
        bool fitUnderLimit = true;
        bool fitQuality = true;
        bool fitScale = false;
        bool fitFrames = false;
        int imageQuality = -1; // -1 = the writer's own default
        int sequenceStart = 1;
        int sequenceDigits = 4;
        // The codec's Advanced answers (see ExportRequest). 0 = Auto.
        int rateControl = 0;
        int videoProfile = 0;
        int videoLevel = 0;
        int keyframeInterval = 0;
        int maxBitrateKbps = 0;
        bool twoPass = false;
        int colorSpace = 0;
        int colorRange = 0;

        QString outputDirectory;
        QString outputName;
        // "ask" / "replace" / "keepBoth": the remembered collision policy.
        QString overwriteMode = QStringLiteral("ask");
        // The colour the export paints behind the art when the artifact is
        // opaque. Resolved by the GUI (the project's override or the theme's
        // recessed token); the engine never reaches for a theme.
        QColor viewportBackground;
        QString manualContainer;
        QString manualCodec;
        int manualBitrateKbps = 0;
    };

    explicit ExportFormModel(const Init& aInit, QObject* aParent = nullptr);

    // Read the remembered preferences out of QSettings (no widgets). The values
    // are the ones the legacy form wrote, so a user's saved destination, size and
    // range survive the cutover.
    static void loadPreferences(Init* aInit, const QSize& aNativeSize, int aNativeFps,
                                int aFirstFrame, int aLastFrame, int aPlayhead,
                                int aExportableTracks, const QString& aProjectName,
                                const QString& aProjectKey, QSettings& aSettings);
    // Write them back. Per-project inputs (ranges/size/fps) are keyed by the
    // project, as they always were: a range belongs to the animation it was
    // chosen in.
    void savePreferences(QSettings& aSettings, const QString& aProjectKey) const;

    // ---- presets -----------------------------------------------------------
    //
    // A preset is the DELIVERABLE the base and Advanced rows describe, saved
    // under a name for this destination: quality, size, rate, sound, palette,
    // format override and the codec controls. It never stores the file name,
    // the folder, the frame range or the overwrite policy: those belong to this
    // export or this project, not to the destination. The model is the store
    // (QSettings, keyed by destination id), so the form model's own test drives
    // saving, applying and deleting without a window.
    Q_PROPERTY(QStringList presetNames READ presetNames NOTIFY presetsChanged)
    // Empty means "Destination default": no baseline is selected. A name means
    // that preset is selected, and presetModified says the rows no longer match
    // its stored values (the HandBrake "modified" state, not a silent lie).
    Q_PROPERTY(QString presetName READ presetName NOTIFY presetsChanged)
    Q_PROPERTY(bool presetModified READ presetModified NOTIFY presetModifiedChanged)
    // The save dialog's inline error (duplicate name, empty name, too long).
    Q_PROPERTY(QString presetError READ presetError NOTIFY presetsChanged)
    Q_INVOKABLE bool applyPreset(const QString& aName);
    Q_INVOKABLE bool savePreset(const QString& aName);
    Q_INVOKABLE void deletePreset(const QString& aName);
    // A refused save leaves its sentence for the dialog; opening the dialog
    // again starts clean.
    Q_INVOKABLE void clearPresetError();
    // Preset FILES, the portable form of the same record (AME's .epr, HandBrake's
    // exported JSON). The envelope names its format, version and destination, so
    // importing a preset for another destination is refused with a sentence
    // rather than applied to the wrong contract.
    Q_INVOKABLE bool exportPresetToPath(const QString& aName, const QString& aPath);
    Q_INVOKABLE bool importPresetFromPath(const QString& aPath);
    QStringList presetNames() const { return mPresetNames; }
    QString presetName() const { return mPresetName; }
    bool presetModified() const { return mPresetModified; }
    QString presetError() const { return mPresetError; }

    // ---- destination -------------------------------------------------------
    QString destinationId() const { return mSpec.target.id; }
    void setDestinationId(const QString& aId);
    bool customFormat() const { return mSpec.target.id.isEmpty(); }
    bool destinationChosen() const { return !mSpec.target.id.isEmpty(); }
    QString destinationLabel() const { return mDestinationLabel; }
    QString destinationIconName() const { return mDestinationIconName; }
    const ctrl::ExportTarget& target() const { return mTarget; }

    // ---- file --------------------------------------------------------------
    QString outputDirectory() const { return mOutputDirectory; }
    void setOutputDirectory(const QString& aDirectory);
    QString outputName() const { return mOutputName; }
    void setOutputName(const QString& aName);
    QString outputExtension() const;
    QString outputPath() const;
    QString fileText() const;
    QString directoryText() const;

    QString overwriteMode() const;
    void setOverwriteMode(const QString& aMode);
    QVariantList overwriteOptions() const;
    bool outputCollision() const { return !mCollisionPath.isEmpty(); }
    QString outputCollisionPath() const { return mCollisionPath; }
    bool needsOverwriteConfirmation() const;
    QString overwriteText() const;
    QString overwriteQuestion() const;

    // ---- base rows ---------------------------------------------------------
    QVariantList sizeOptions() const;
    int sizeIndex() const;
    void setSizeIndex(int aIndex);
    bool sizeEditable() const { return mSizeEditable; }
    int width() const { return mWidth; }
    int height() const { return mHeight; }
    void setWidth(int aValue);
    void setHeight(int aValue);
    bool keepAspectRatio() const { return mKeepAspectRatio; }
    void setKeepAspectRatio(bool aOn);
    QString sizeText() const;

    QStringList qualityLabels() const;
    int qualityIndex() const { return mQualityIndex; }
    void setQualityIndex(int aIndex);
    ctrl::QualityBucket qualityBucket() const;
    bool qualityVisible() const { return mQualityVisible; }
    bool qualityCustom() const { return mQualityOverride >= 0; }

    bool transparencyVisible() const { return mTransparencyVisible; }
    // Required/Forbidden are the destination's rule (including an image-format
    // override): the checkbox is shown as state, not as an editable control.
    bool transparencyLocked() const;
    bool transparency() const { return mTransparency; }
    void setTransparency(bool aOn);
    bool soundVisible() const { return mSoundVisible; }
    bool includeSound() const { return !mSpec.mute; }
    bool audioBitrateVisible() const { return mSoundVisible && !mSpec.mute; }
    int audioBitrateKbps() const { return mAudioBitrateKbps; }
    void setAudioBitrateKbps(int aValue);
    bool audioLayoutVisible() const { return mSoundVisible && !mSpec.mute; }
    QVariantList audioSampleRateOptions() const;
    int audioSampleRateOverride() const { return mAudioSampleRateOverride; }
    void setAudioSampleRateOverride(int aRate);
    QVariantList audioChannelOptions() const;
    int audioChannelsOverride() const { return mAudioChannelsOverride; }
    void setAudioChannelsOverride(int aChannels);
    void setIncludeSound(bool aOn);

    // ---- summary -----------------------------------------------------------
    QString previewRangeText() const;
    QString previewPaletteNote() const;
    const ExportSummary& summary() const { return mSummary; }
    QString summaryLine() const { return mSummary.headline; }
    QString summaryCapLine() const { return mSummary.capText; }
    QString summaryLimitsLine() const { return mSummary.limitsText; }
    QString summaryEffectiveLine() const { return mSummary.effectiveText; }
    QString summaryLoopLine() const { return mSummary.loopText; }
    QString qualityValueText() const { return mSummary.qualityText; }
    QString qualityNoteText() const;
    QString imageQualityLabel() const;
    QString fpsCapText() const;
    QString summaryArtifact() const { return mSummary.artifactText; }
    QString destinationNote() const { return mTarget.note; }
    QStringList summaryNotes() const { return mSummary.notes; }
    QStringList summaryWarnings() const { return mSummary.warnings; }
    QStringList validationWarnings() const { return mValidationWarnings; }

    // ---- advanced ----------------------------------------------------------
    bool advancedOpen() const { return mAdvancedOpen; }
    void setAdvancedOpen(bool aOpen);

    QVariantList formatOptions() const;
    int formatIndex() const;
    void setFormatIndex(int aIndex);
    bool formatVisible() const;
    QVariantList codecOptions() const;
    int codecIndex() const { return mCodecIndex; }
    void setCodecIndex(int aIndex);
    bool codecVisible() const;
    QString codecText() const;

    int fps() const { return mFps; }
    void setFps(int aValue);
    int fpsMaximum() const { return mFpsMaximum; }
    bool fpsVisible() const;
    int nativeFps() const { return mInit.nativeFps; }

    ExportRangeListModel* ranges() const { return const_cast<ExportRangeListModel*>(&mRanges); }
    bool rangeVisible() const;
    bool sequenceOptionsVisible() const;
    int sequenceStart() const { return mSpec.output.startNumber; }
    void setSequenceStart(int aValue);
    int sequenceDigits() const { return mSpec.output.digits; }
    void setSequenceDigits(int aValue);

    bool loopVisible() const;
    bool loopForever() const { return loopCount() == 0; }
    void setLoopForever(bool aOn);
    bool loopLocked() const;
    bool loopEnabled() const;
    void setLoopEnabled(bool aOn);
    int loopCount() const;
    void setLoopCount(int aValue);
    int loopCountMinimum() const;
    int loopCountMaximum() const;
    bool loopCountEditable() const;
    QString loopStatusText() const;
    bool paletteVisible() const;
    bool customPalette() const { return mCustomPalette; }
    void setCustomPalette(bool aOn);
    QString palettePath() const { return mPalettePath; }
    Q_INVOKABLE void setPalettePath(const QString& aPath);
    bool gifDitherVisible() const;
    QVariantList gifDitherOptions() const;
    int gifDitherIndex() const { return mGifDither; }
    void setGifDitherIndex(int aIndex);
    bool gifPaletteModeVisible() const;
    QVariantList gifPaletteModeOptions() const;
    int gifPaletteMode() const { return mGifPaletteMode; }
    void setGifPaletteMode(int aMode);

    bool qualityOverrideVisible() const { return mQualityOverrideVisible; }
    int qualityOverride() const { return mQualityOverride; }
    void setQualityOverride(int aValue);
    int qualityOverrideMinimum() const { return mQualityOverrideMinimum; }
    int qualityOverrideMaximum() const { return mQualityOverrideMaximum; }
    bool qualityOverrideAuto() const { return mQualityOverride < 0; }
    QString qualityOverrideLabel() const { return mQualityOverrideLabel; }
    Q_INVOKABLE void setQualityOverrideToAuto();

    bool bitrateVisible() const { return mBitrateVisible; }
    int bitrateKbps() const { return mBitrateKbps; }
    void setBitrateKbps(int aValue);
    bool bitrateAuto() const { return mBitrateKbps <= 0; }
    bool imageQualityVisible() const { return mImageQualityVisible; }
    int imageQuality() const { return mImageQuality; }
    void setImageQuality(int aValue);
    bool imageQualityAuto() const { return mImageQuality < 0; }

    bool rateControlVisible() const { return mRateControlVisible; }
    QVariantList rateControlOptions() const;
    int rateControlIndex() const { return mRateControl; }
    void setRateControlIndex(int aIndex);
    bool videoProfileVisible() const { return mVideoProfileVisible; }
    QVariantList videoProfileOptions() const;
    int videoProfile() const { return mVideoProfile; }
    void setVideoProfile(int aValue);
    bool videoLevelVisible() const { return mVideoLevelVisible; }
    QVariantList videoLevelOptions() const;
    int videoLevel() const { return mVideoLevel; }
    void setVideoLevel(int aValue);
    bool maxBitrateVisible() const { return mMaxBitrateVisible; }
    int maxBitrateKbps() const { return mMaxBitrateKbps; }
    void setMaxBitrateKbps(int aValue);
    bool keyframeVisible() const { return mKeyframeVisible; }
    int keyframeInterval() const { return mKeyframeInterval; }
    void setKeyframeInterval(int aFrames);
    bool twoPassVisible() const { return mTwoPassVisible; }
    bool twoPass() const { return mTwoPass; }
    void setTwoPass(bool aOn);
    bool colorDescriptionVisible() const { return mColorDescriptionVisible; }
    QVariantList colorSpaceOptions() const;
    int colorSpace() const { return mColorSpace; }
    void setColorSpace(int aValue);
    QVariantList colorRangeOptions() const;
    int colorRange() const { return mColorRange; }
    void setColorRange(int aValue);

    double sizeCapMB() const { return mSizeCapBytes / (1024.0 * 1024.0); }
    void setSizeCapMB(double aValue);
    bool sizeCapVisible() const { return true; }
    bool sizeCapAuto() const { return mSizeCapBytes <= 0; }
    Q_INVOKABLE void setSizeCapToAuto();

    bool fitVisible() const;
    qint64 fitLimitBytes() const;
    QString fitLimitText() const;
    bool fitUnderLimit() const { return mFitUnderLimit; }
    void setFitUnderLimit(bool aOn);
    bool fitQuality() const { return mFitQuality; }
    void setFitQuality(bool aOn);
    bool fitQualityAvailable() const;
    bool fitScale() const { return mFitScale; }
    void setFitScale(bool aOn);
    bool fitFrames() const { return mFitFrames; }
    void setFitFrames(bool aOn);
    QString fitConsequenceText() const;

    // ---- outcome -----------------------------------------------------------
    ValidationIssueModel* issues() const { return const_cast<ValidationIssueModel*>(&mIssues); }
    int issuesRevision() const { return mIssuesRevision; }
    bool canExport() const { return mIssues.errorCount() == 0 && mPlan.ok(); }
    QString firstIssueText() const;
    QString planError() const { return mPlan.error; }

    // ---- the plan and the spec --------------------------------------------
    const ctrl::ExportPlan& plan() const { return mPlan; }
    // The spec the job executes. It carries the plan the form has already shown,
    // so what the user saw is what runs.
    ctrl::exporting::ExportSpec buildSpec() const;
    ctrl::exporting::ExportSpec spec() const { return mSpec; }

    // The request the plan is computed from (the same inputs the summary used).
    ctrl::ExportRequest buildRequest() const;

    // Recompute the plan, the summary and the validation after an edit. Every
    // setter calls it; the scene never has to.
    Q_INVOKABLE void refresh();

signals:
    void presetsChanged();
    void presetModifiedChanged();
    void destinationChanged();
    void outputChanged();
    void overwriteChanged();
    void sizeOptionsChanged();
    void sizeChanged();
    void qualityChanged();
    void qualityOverrideChanged();
    void bitrateChanged();
    void rateControlChanged();
    void codecControlsChanged();
    void imageQualityChanged();
    void sizeCapChanged();
    void transparencyChanged();
    void soundChanged();
    void audioBitrateChanged();
    void audioLayoutChanged();
    void audioLayoutOptionsChanged();
    void constraintsChanged();
    void planChanged();
    void summaryChanged();
    void issuesChanged();
    void advancedOpenChanged();
    void formatOptionsChanged();
    void formatChanged();
    void codecOptionsChanged();
    void codecChanged();
    void fpsChanged();
    void sequenceOptionsChanged();
    void loopChanged();
    void fitChanged();
    void paletteChanged();
    void gifDitherChanged();
    void gifPaletteModeChanged();
    void languageChanged();

private:
    void applyDestination();
    void applySizePreset();
    void rebuildPlan();
    void rebuildSummary();
    void rebuildValidation();
    void updateCollision();
    void rebuildArtifactRows();
    void rebuildCodecChoices();
    int pinnedAudioSampleRate() const;
    int pinnedAudioChannels() const;
    QString audioAutoRateText() const;
    QString audioAutoChannelsText() const;
    void updateSizeIndexFromRequest();
    void setRequestedSize(const QSize& aSize);
    QSize presetSize(int aIndex) const;
    void clampRanges();
    int sourceFps() const;
    ctrl::Capability effectiveAlphaCapability() const;
    void emitEverything();

    Init mInit;
    ctrl::exporting::ExportSpec mSpec;
    ctrl::ExportTarget mTarget;
    ctrl::ExportPlan mPlan;
    ctrl::ExportRequest mRequest;
    ExportSummary mSummary;
    ValidationIssueModel mIssues;
    int mIssuesRevision = 0;
    QStringList mValidationWarnings;
    ExportRangeListModel mRanges;

    QString mDestinationLabel;
    QString mDestinationIconName;
    // The typed destination, kept apart from mSpec.output.path because a
    // sequence's spec path is a DIRECTORY while a video's is a file: one field
    // cannot be both without changing meaning when the artifact changes.
    QString mOutputDirectory;
    QString mOutputName;
    // The existing file (or first frame of the existing set) the name collides
    // with; empty when the name is free. Refreshed with the plan, never cached
    // across a directory change.
    QString mCollisionPath;
    QColor mViewportBackground;

    // The base view's size row. `mSizeIndex` names a PRESET, not a pair: the
    // width/height pair is what the preset resolves to, and custom is the only
    // preset whose numbers the user owns directly.
    int mSizeIndex = 0;
    QString mSizePreset = QStringLiteral("project");
    bool mSizeEditable = true;
    bool mUpdatingSize = false;
    int mWidth = 0;
    int mHeight = 0;
    QSize mLockRatio;
    bool mKeepAspectRatio = true;

    int mQualityIndex = 1;
    bool mQualityVisible = false;

    bool mTransparency = false;
    // The remembered user preference (Init::transparency), distinct from the
    // current checkbox value so a destination's capability default/rule does
    // not overwrite what a later Choice destination should start at.
    bool mTransparencyPreference = false;
    bool mTransparencyVisible = false;
    QString mAlphaDestinationId;
    ctrl::Capability mAlphaCapability = ctrl::Capability::Choice;
    bool mAlphaDestinationApplied = false;
    bool mSoundVisible = false;

    bool mAdvancedOpen = false;

    struct FormatOption {
        QString label;
        QString id;
    };
    QList<FormatOption> mFormatChoices;
    int mFormatIndex = -1;
    struct CodecOption {
        QString label;
        QString encoder;
        bool alphaCapable = false;
    };
    QList<CodecOption> mCodecChoices;
    int mCodecIndex = -1;
    bool mCodecPinned = false;

    int mFps = 24;
    int mFpsMaximum = 1000;

    ctrl::ArtifactKind mArtifact = ctrl::ArtifactKind::Video;

    int mAudioBitrateKbps = 0;
    int mAudioSampleRateOverride = 0;
    int mAudioChannelsOverride = 0;
    // Codec advanced controls. The values are the request's field values; the
    // VISIBILITY is derived from the resolved codec in refresh().
    int mRateControl = 0;
    // True when the USER chose the mode. A codec with no quality knob forces
    // bitrate internally; persisting that inferred value would reopen the next
    // window in a mode the user never picked.
    bool mRateControlExplicit = false;
    int mVideoProfile = 0;
    int mVideoLevel = 0;
    int mKeyframeInterval = 0;
    int mMaxBitrateKbps = 0;
    bool mTwoPass = false;
    int mColorSpace = 0;
    int mColorRange = 0;
    bool mRateControlVisible = false;
    bool mVideoProfileVisible = false;
    bool mVideoLevelVisible = false;
    bool mKeyframeVisible = false;
    bool mMaxBitrateVisible = false;
    bool mTwoPassVisible = false;
    bool mColorDescriptionVisible = false;
    int mLoopCount = 0;
    bool mFitUnderLimit = true;
    bool mFitQuality = true;
    bool mFitScale = false;
    bool mFitFrames = false;

    // Preset store state (see the public block). mApplyingPreset suppresses the
    // modified check while a preset's own setters run.
    QStringList mPresetNames;
    QString mPresetName;
    bool mPresetModified = false;
    QString mPresetError;
    bool mApplyingPreset = false;
    void loadPresetStore();
    void persistPresetStore(const QJsonObject& aStore);
    QJsonObject presetStore() const;
    QJsonObject presetJson() const;
    void updatePresetModified();
    bool mCustomPalette = false;
    QString mPalettePath;
    int mGifDither = 1; // diffusion; the GIF sink reads it from the request
    int mGifPaletteMode = 0; // global; 1 = local table per frame

    int mQualityOverride = -1;
    int mQualityOverrideMinimum = 0;
    int mQualityOverrideMaximum = 0;
    QString mQualityOverrideLabel;
    // The encOptions key the number writes ("crf", "quality", or a GIF's
    // "palette"). Kept with the label so the write cannot guess the knob from its
    // display name - a GIF names it Colours, and the old label comparison would
    // have written "quality" into a plan whose encoder reads "palette".
    QString mQualityOverrideOption;
    bool mQualityOverrideVisible = false;

    int mBitrateKbps = 0;
    bool mBitrateVisible = false;
    int mImageQuality = -1;
    bool mImageQualityVisible = false;

    qint64 mSizeCapBytes = 0;

    bool mRefreshing = false;
};

} // namespace gui

#endif // GUI_EXPORT_EXPORTFORMMODEL_H
