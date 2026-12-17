// The export form, headless: what it STATES and what it OFFERS, per destination.
// test-budget: 20 s - walks every destination in the catalogue with real
// encoder/CapController probes; measured 7.46 s on Windows and 2.04 s in Debug.
//
// This is the one-window exporter's settings model under test - the successor of
// the legacy form test. Every bug the export form has had is one of two shapes:
//
//   * the facts contradicted the controls ("Audio: no" beside a ticked "Include
//     sound"; a Format combo beside a stated "MP4"; a frame rate asked for before
//     writing one JPEG);
//   * a control was hidden or frozen that the destination did not decide.
//
// Both shapes are questions about STATE and TEXT, so both are asked without a
// project, a GL context, a window manager or a click - `gui::ExportFormModel` is
// widget-free and is exactly what the scene binds to.
//
// The test walks EVERY row of the destination table and asserts the invariants
// that hold for all of them, then checks the destinations and cases where the
// rules are specific. It also holds the review's D12-D19 acceptance criteria:
// the base summary names no codec, counts use numerus, Quality appears only
// where it acts, PNG offers no image quality, validation is an inline issue and
// not a modal, and a low bitrate - not a high one - is the warning.
//
// harness: Qt Test (custom main with QCoreApplication + QTest::qExec: the form is
// widget-free and asks only for Qt Core; the slots follow the file's numbered
// sections, and each one builds the models it needs from a shared temp folder).
#include <QCoreApplication>
#include <QDate>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QTextStream>
#include <QTranslator>

#include <algorithm>

#include "ctrl/ExportTarget.h"
#include "ctrl/export/EncoderOptions.h"
#include "ctrl/export/ExportPlanner.h"
#include "gui/export/ExportFormModel.h"

// Non-fatal, like the old reporter: a section reports every check it can.
static void check(bool aOk, const QString& aWhat) {
    QTest::qVerify(aOk, "check", aWhat.toUtf8().constData(), __FILE__, __LINE__);
}

// The project facts the form is constructed with: a 1000x400 project (MIXED
// aspect, so an exact rule has to pad or crop), frame 0..59, the playhead on
// frame 3, six selected frames, and no audio - the case whose facts used to read
// "Audio: no" beside a ticked "Export with audio".
static gui::ExportFormModel::Init initFor(const QString& aDirectory) {
    gui::ExportFormModel::Init init;
    init.nativeSize = QSize(1000, 400);
    init.nativeFps = 24;
    init.projectFirstFrame = 0;
    init.projectLastFrame = 59;
    init.playhead = 3;
    init.ranges = {ctrl::FrameRange{0, 5}};
    init.exportableAudioTracks = 0;
    init.projectName = QStringLiteral("probe.anie");
    init.outputDirectory = aDirectory;
    init.outputName = QStringLiteral("probe");
    init.qualityIndex = 0;
    return init;
}

static const ctrl::exporting::ValidationIssue* issueFor(const gui::ExportFormModel& aModel,
                                                        const QString& aField) {
    for (const auto& issue : aModel.issues()->issues()) {
        if (issue.fieldId == aField) return &issue;
    }
    return nullptr;
}

// A catalog probe for the numerus path. The form must ask for a count through
// Qt's numerus form ("%n frame(s)") rather than gluing a number to a plural word;
// this translator answers that call with the two English forms, so the assertion
// is about the CALL and not about a generated catalog (which is i18n debt the
// moment a string is new).
class NumerusProbe : public QTranslator {
public:
    QString translate(const char* aContext, const char* aSource, const char* aDisambiguation,
                      int aN) const override {
        Q_UNUSED(aContext);
        Q_UNUSED(aDisambiguation);
        if (qstrcmp(aSource, "%n frame(s)") == 0) {
            return aN == 1 ? QStringLiteral("1 frame") : QStringLiteral("%1 frames").arg(aN);
        }
        if (qstrcmp(aSource, "Fitted in %n attempt(s).") == 0) {
            return aN == 1 ? QStringLiteral("Fitted in 1 attempt.")
                           : QStringLiteral("Fitted in %1 attempts.").arg(aN);
        }
        return QString();
    }
};


class TestExportForm : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void tableContract();
    void everyDestination();
    void destinationRules();
    void defaultOnTransparency();
    void customJpegSequenceAlpha();
    void formatOverrideAudio();
    void platformGating();
    void hiddenPlatformRestore();
    void numerusCounts();
    void inlineValidation();
    void manualMode();
    void sizePresets();
    void audioBitrate();
    void audioLayout();
    void rateControl();
    void preferences();
    void specAgreement();
    void fileNameAndCollision();
    void resultLines();
    void advancedOnFixedDestination();
    void presets();
    void productQualityFitAndLoop();

private:
    NumerusProbe mNumerusProbe;
    QTemporaryDir mTemp;
    QString dir;
    QList<ctrl::ExportTarget> targets;
};

void TestExportForm::initTestCase() {
    // Presets live in QSettings; main() points XDG_CONFIG_HOME at a scratch dir
    // before the application exists, so the developer's real store is untouched.
    // The numerus translator is process-wide and must answer before the first
    // summary is built.
    QCoreApplication::installTranslator(&mNumerusProbe);
    check(mTemp.isValid(), QStringLiteral("a real output folder exists for the form to write into"));
    dir = mTemp.path();
    targets = ctrl::ExportTargets::load(QStringLiteral(AE_EXPORT_TARGETS_PATH));
}

void TestExportForm::tableContract() {
    // The shipped catalogue is a curated table: 38 primary-source-verified
    // platform rows plus 6 curated product/technical presets (generic.video,
    // generic.animation, generic.sequence, archive.master, obs.overlay,
    // safari.transparent). Unverified rows left the picker (product decisions
    // §1); the count is locked so the docs and the UI cannot drift apart.
    check(targets.size() == 44,
          QStringLiteral("the destination table loads its 44 shipped rows (%1)")
              .arg(targets.size()));
    if (targets.isEmpty()) {
        QFAIL("the destination table is empty");
        return;
    }

    // The table is a DATA CONTRACT (see its header): ids are unique, an image
    // artifact carries an image suffix, a video does not, and every verified row
    // names the date and the source it was verified against. A malformed row is
    // a silently missing destination otherwise.
    {
        QSet<QString> ids;
        int duplicates = 0;
        int wrongContainer = 0;
        int missingEvidence = 0;
        int badDate = 0;
        int unprovenanced = 0;
        int bothProvenanced = 0;
        int curated = 0;
        int verified = 0;
        const QStringList imageSuffixes = {
            QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"),
            QStringLiteral("webp"), QStringLiteral("bmp"), QStringLiteral("tif"),
            QStringLiteral("tiff"),
        };
        for (const ctrl::ExportTarget& target : targets) {
            if (ids.contains(target.id)) ++duplicates;
            ids.insert(target.id);
            const QString container = target.container.toLower();
            // Animated WebP is a VIDEO artifact whose container has an image
            // suffix, so the rule is about the image artifacts, not the reverse:
            // a still/sequence row must name an image format it can write.
            if (target.artifact == ctrl::ArtifactKind::Video) {
                if (container.isEmpty()) ++wrongContainer;
            } else if (!imageSuffixes.contains(container)) {
                ++wrongContainer;
            }
            if (target.verified) ++verified;
            if (target.curated) ++curated;
            if (target.verified && target.curated) ++bothProvenanced;
            if (!target.verified && !target.curated) ++unprovenanced;
            if (target.source.trimmed().isEmpty()) ++missingEvidence;
            if (!QDate::fromString(target.checked, Qt::ISODate).isValid()) ++badDate;
            if (target.curated
                && !target.source.startsWith(QLatin1String("AnimeEffects design"))) {
                ++missingEvidence;
            }
        }
        check(duplicates == 0,
              QStringLiteral("the table has no duplicate ids (%1)").arg(duplicates));
        check(wrongContainer == 0,
              QStringLiteral("every artifact declares the right container kind (%1 wrong)")
                  .arg(wrongContainer));
        check(missingEvidence == 0,
              QStringLiteral("every row names its source, curated rows say AnimeEffects design "
                             "(%1 missing)")
                  .arg(missingEvidence));
        check(badDate == 0,
              QStringLiteral("every row carries an ISO checked date (%1 bad)")
                  .arg(badDate));
        check(unprovenanced == 0,
              QStringLiteral("no unverified row is shipped in the picker (%1)")
                  .arg(unprovenanced));
        check(bothProvenanced == 0,
              QStringLiteral("no row claims both verified and curated (%1)")
                  .arg(bothProvenanced));
        check(verified == 38 && curated == 6,
              QStringLiteral("the catalogue keeps its 38 verified + 6 curated rows (got %1+%2)")
                  .arg(verified).arg(curated));
    }
}

void TestExportForm::everyDestination() {
    // =====================================================================
    // 1. Every destination: the invariants that hold for all of them.
    // =====================================================================
    {
        int planned = 0, refused = 0, leakedCodec = 0, duplicateFps = 0;
        int badQuality = 0, badImageQuality = 0, badExtension = 0, badSummary = 0;
        int badCap = 0, badSound = 0, unexpectedIssue = 0;
        int duplicateWarning = 0, missingWarning = 0;
        for (const ctrl::ExportTarget& target : targets) {
            // A row for another OS is not offered here and is normalized away
            // by the form; hiddenPlatformRestore covers that fallback.
            if (!ctrl::platformSupported(target.platform)) continue;
            gui::ExportFormModel model(initFor(dir));
            model.setDestinationId(target.id);
            const ctrl::ExportPlan plan = model.plan();
            if (!plan.ok()) {
                ++refused;
                check(!model.firstIssueText().isEmpty(),
                      QStringLiteral("%1: a refusal is stated, not silent (%2)")
                          .arg(target.id, plan.error));
                continue;
            }
            ++planned;

            check(model.destinationLabel() == target.label,
                  QStringLiteral("%1: the destination row names the table's label (%2)")
                      .arg(target.id, model.destinationLabel()));

            const QString summary = model.summaryLine();
            if (summary.isEmpty()) {
                ++badSummary;
                check(false, QStringLiteral("%1: the summary is not empty").arg(target.id));
            }
            // D16: no codec name on the base view. The container's own name is
            // allowed ("MP4 video" is the deliverable); a codec that is not also
            // the container is not.
            const QString codecName = ctrl::codecDisplayName(plan.config.codec);
            const QString containerName = ctrl::containerDisplayName(plan.config.container);
            if (!plan.gifPath && !codecName.isEmpty() && codecName != containerName
                && summary.contains(codecName)) {
                ++leakedCodec;
                check(false, QStringLiteral("%1: the summary names a codec ('%2' in '%3')")
                                 .arg(target.id, codecName, summary));
            }
            // D16: the frame rate appears once at most, and the headline does not
            // repeat the size sentence's rate.
            const QString fpsWord = QStringLiteral("%1 fps").arg(plan.fps);
            if (summary.count(fpsWord) > 1) {
                ++duplicateFps;
                check(false, QStringLiteral("%1: the rate is stated once (%2)").arg(target.id, summary));
            }

            // D14: Quality is shown exactly where the intent acts - a GIF's palette
            // or a video codec with a knob. APNG, ProRes, a still and a sequence
            // have no bucket to apply.
            const bool expectQuality =
                plan.gifPath
                || (plan.artifact == ctrl::ArtifactKind::Video
                    && !ctrl::qualityKnobFor(plan.config.codec).isEmpty());
            if (model.qualityVisible() != expectQuality) {
                ++badQuality;
                check(false, QStringLiteral("%1: Quality visibility is %2, expected %3 (codec %4)")
                                 .arg(target.id)
                                 .arg(model.qualityVisible())
                                 .arg(expectQuality)
                                 .arg(plan.config.codec));
            }

            // D19: the image-quality field only where Qt's writer honours it.
            const QString suffix = plan.imageSuffix.toLower();
            const bool expectImageQuality =
                plan.artifact != ctrl::ArtifactKind::Video
                && (suffix == QLatin1String("jpg") || suffix == QLatin1String("jpeg")
                    || suffix == QLatin1String("webp"));
            if (model.imageQualityVisible() != expectImageQuality) {
                ++badImageQuality;
                check(false, QStringLiteral("%1: image quality is %2, expected %3 (%4)")
                                 .arg(target.id)
                                 .arg(model.imageQualityVisible())
                                 .arg(expectImageQuality)
                                 .arg(suffix));
            }

            // The artifact owns the extension, and the File row states it.
            const QString extension = model.outputExtension();
            if (extension.isEmpty() || !model.fileText().endsWith(QLatin1Char('.') + extension)
                || model.fileText().contains(QLatin1String(".."))) {
                ++badExtension;
                check(false, QStringLiteral("%1: the file row states the extension (%2)")
                                 .arg(target.id, model.fileText()));
            }

            // A destination with a byte cap states it; one without says nothing.
            if ((target.caps.maxBytes > 0) != !model.summaryCapLine().isEmpty()) {
                ++badCap;
                check(false, QStringLiteral("%1: the cap line is present exactly when a cap exists "
                                            "('%2')")
                                 .arg(target.id, model.summaryCapLine()));
            }

            // No project audio means no sound control, whatever the destination allows.
            if (model.soundVisible()) {
                ++badSound;
                check(false, QStringLiteral("%1: no project audio, so no sound row").arg(target.id));
            }

            // With a real folder and a name, nothing about this spec is an error.
            if (!model.canExport()) {
                ++unexpectedIssue;
                check(false, QStringLiteral("%1: a valid spec can export (%2)")
                                 .arg(target.id, model.firstIssueText()));
            }

            // An UNVERIFIED destination states its warning ONCE, in the summary
            // box's own list. Copying it into the field-issue model made the box
            // render it twice when that model gained a visible warning list.
            // Only an UNVERIFIED row warns; curated product presets are
            // honest defaults, not unverified platform claims.
            if (!target.verified && !target.curated) {
                const QString summaryWarnings =
                    model.summaryWarnings().join(QLatin1Char(' '));
                const QString fieldWarnings =
                    model.validationWarnings().join(QLatin1Char(' '));
                if (!summaryWarnings.contains(QLatin1String("UNVERIFIED"))) ++missingWarning;
                if (fieldWarnings.contains(QLatin1String("UNVERIFIED"))) ++duplicateWarning;
            }
        }
        QTextStream(stdout) << "        walked " << targets.size() << " destinations: " << planned
                            << " planned, " << refused << " refused\n";
        check(leakedCodec == 0, QStringLiteral("D16: no destination's summary leaks a codec name"));
        check(duplicateFps == 0, QStringLiteral("D16: no destination states the frame rate twice"));
        check(badQuality == 0, QStringLiteral("D14: Quality is shown exactly where it acts"));
        check(badImageQuality == 0, QStringLiteral("D19: image quality is offered only where it is honoured"));
        check(badExtension == 0, QStringLiteral("the artifact owns the file extension"));
        check(badSummary == 0, QStringLiteral("every destination states a summary"));
        check(badCap == 0, QStringLiteral("the cap line appears exactly when a cap exists"));
        check(badSound == 0, QStringLiteral("the sound row follows the project, not only the destination"));
        check(unexpectedIssue == 0, QStringLiteral("a valid spec carries no error"));
        check(missingWarning == 0,
              QStringLiteral("an UNVERIFIED destination states its warning (%1 missing)")
                  .arg(missingWarning));
        check(duplicateWarning == 0,
              QStringLiteral("and states it once, not in both warning lists (%1 duplicated)")
                  .arg(duplicateWarning));
    }

}

void TestExportForm::destinationRules() {
    // =====================================================================
    // 2. A destination by name: the rules that are specific.
    // =====================================================================
    {
        // Telegram sticker: APNG in WebM? (the table says webm/vp9) - transparency is
        // REQUIRED, sound is forbidden, and the size is dictated.
        gui::ExportFormModel model(initFor(dir));
        model.setDestinationId(QStringLiteral("telegram.sticker"));
        const ctrl::ExportPlan plan = model.plan();
        check(plan.ok(), QStringLiteral("telegram.sticker plans (%1)").arg(plan.error));
        check(model.transparencyVisible() && plan.alphaEnabled,
              QStringLiteral("telegram.sticker: transparency is stated and on"));
        check(!model.soundVisible(), QStringLiteral("telegram.sticker: no sound row (the destination forbids it)"));
        check(model.qualityVisible(), QStringLiteral("telegram.sticker: Quality is offered (VP9 has a CRF knob)"));
        check(!model.sizeEditable(), QStringLiteral("telegram.sticker: the destination dictates the size"));
        check(std::max(plan.size.width(), plan.size.height()) == 512,
              QStringLiteral("telegram.sticker: the long side is the required 512 (%1 × %2)")
                  .arg(plan.size.width()).arg(plan.size.height()));
        check(model.sizeText()
                  == QStringLiteral("%1 × %2").arg(plan.size.width()).arg(plan.size.height()),
              QStringLiteral("telegram.sticker: the size row states the plan's own size (%1)")
                  .arg(model.sizeText()));
        check(model.summaryArtifact().contains(QStringLiteral("video")),
              QStringLiteral("telegram.sticker: the summary calls it a video (%1)")
                  .arg(model.summaryArtifact()));
    }
    {
        // A PNG still: one image, no range, no rate, no quality bucket, no image
        // quality (PNG ignores it), and transparency is possible.
        gui::ExportFormModel model(initFor(dir));
        model.setDestinationId(QStringLiteral("still.pixiv.illustration"));
        const ctrl::ExportPlan plan = model.plan();
        check(plan.ok(), QStringLiteral("still.pixiv.illustration plans (%1)").arg(plan.error));
        check(model.summaryArtifact() == QStringLiteral("PNG image"),
              QStringLiteral("a still is stated as one PNG image (%1)").arg(model.summaryArtifact()));
        check(!model.rangeVisible(), QStringLiteral("a still has no frame-range row"));
        check(!model.fpsVisible(), QStringLiteral("a still has no frame-rate row"));
        check(!model.imageQualityVisible(), QStringLiteral("D19: a PNG still offers no image quality"));
        check(!model.qualityVisible(), QStringLiteral("a still offers no quality bucket"));
        check(model.transparencyVisible(), QStringLiteral("a PNG still can carry transparency"));
        check(model.summaryLine() == QStringLiteral("PNG image"),
              QStringLiteral("a still's summary is just the artifact (%1)").arg(model.summaryLine()));
    }
    {
        // A JPEG still: no transparency, and the image-quality field IS offered.
        // Instagram's published 320 px minimum and 4:5..1.91:1 aspect require a
        // compliant source size (the shared 1000x400 fixture is 2.5:1 and is
        // refused by the enforced contract).
        gui::ExportFormModel::Init igInit = initFor(dir);
        igInit.nativeSize = QSize(1000, 1000);
        gui::ExportFormModel model(igInit);
        model.setDestinationId(QStringLiteral("still.instagram.feed"));
        check(model.plan().ok(), QStringLiteral("still.instagram.feed plans (%1)")
                                     .arg(model.plan().error));
        check(!model.transparencyVisible(), QStringLiteral("JPEG cannot carry transparency, so the row is hidden"));
        check(model.imageQualityVisible(), QStringLiteral("D19: a JPEG still offers image quality"));
    }
    {
        // A sequence: numbered files, no rate row, and the file row shows the number.
        gui::ExportFormModel model(initFor(dir));
        model.setDestinationId(QStringLiteral("post.pixiv.ugoira"));
        check(model.plan().ok(), QStringLiteral("post.pixiv.ugoira plans (%1)")
                                     .arg(model.plan().error));
        check(model.sequenceOptionsVisible(), QStringLiteral("a sequence exposes its numbering"));
        check(!model.fpsVisible(), QStringLiteral("a sequence's timing is authored elsewhere, so no rate row"));
        check(!model.imageQualityVisible(), QStringLiteral("D19: a PNG sequence offers no image quality"));
        check(model.fileText().endsWith(QStringLiteral("0001.png")),
              QStringLiteral("the file row states the first numbered frame (%1)").arg(model.fileText()));
        check(model.outputPath() == dir,
              QStringLiteral("a sequence's destination is a directory (%1)").arg(model.outputPath()));
    }
    {
        // An APNG sticker: the artifact is a video but there is no quality knob, so
        // Quality must NOT appear (D14's exact reported case).
        gui::ExportFormModel model(initFor(dir));
        model.setDestinationId(QStringLiteral("discord.sticker"));
        check(model.plan().ok(), QStringLiteral("discord.sticker plans (%1)")
                                     .arg(model.plan().error));
        check(!model.qualityVisible(), QStringLiteral("D14: APNG offers no Quality (no bucket applies)"));
    }
    {
        // A GIF: Quality acts through the palette, the loop and palette rows appear.
        gui::ExportFormModel model(initFor(dir));
        model.setDestinationId(QStringLiteral("twitch.emote"));
        check(model.plan().ok(), QStringLiteral("twitch.emote plans (%1)").arg(model.plan().error));
        check(model.qualityVisible(), QStringLiteral("D8/D14: a GIF's Quality is the palette knob, so it is shown"));
        check(model.loopVisible(), QStringLiteral("a GIF offers the loop row"));
        check(model.paletteVisible(), QStringLiteral("a GIF offers the palette row"));
        check(!model.imageQualityVisible(), QStringLiteral("a GIF is not an image sequence"));
        check(model.gifDitherVisible(), QStringLiteral("a GIF offers the dither row"));
        check(model.gifDitherOptions().size() == 3, QStringLiteral("with three answers"));
        check(model.gifDitherIndex() == 1, QStringLiteral("Diffusion is the default (the professional default family)"));
        model.setGifDitherIndex(0);
        check(model.spec().request.gifDither == 0, QStringLiteral("None reaches the request"));
        model.setGifDitherIndex(2);
        check(model.spec().request.gifDither == 2, QStringLiteral("Ordered reaches the request"));
        model.setGifDitherIndex(1);
        check(model.spec().request.gifDither == 1, QStringLiteral("Diffusion reaches the request"));
        check(model.gifPaletteModeVisible(), QStringLiteral("a GIF offers the Global/Local table choice"));
        check(model.gifPaletteModeOptions().size() == 2, QStringLiteral("with two answers"));
        check(model.gifPaletteMode() == 0, QStringLiteral("Global is the default"));
        model.setGifPaletteMode(1);
        check(model.spec().request.gifPaletteMode == 1, QStringLiteral("Local reaches the request"));
        check(model.summaryNotes().join(QLatin1Char(' '))
                  .contains(QStringLiteral("Each frame carries its own palette")),
              QStringLiteral("and the summary states the trade (%1)")
                  .arg(model.summaryNotes().join(QStringLiteral("|"))));
        model.setGifPaletteMode(0);
        check(model.spec().request.gifPaletteMode == 0, QStringLiteral("and Global returns"));
        // The strip shows the palette-mapped samples, and says so: a full-colour
        // render would imply colours the file cannot carry.
        check(model.previewPaletteNote().contains(QStringLiteral("GIF palette")),
              QStringLiteral("a GIF's preview states its palette (%1)")
                  .arg(model.previewPaletteNote()));
        model.setGifPaletteMode(1);
        check(model.previewPaletteNote().contains(QStringLiteral("of its own")),
              QStringLiteral("a Local preview names its per-frame table (%1)")
                  .arg(model.previewPaletteNote()));
        model.setGifPaletteMode(0);
        // A GIF's palette size is the one number a professional encoder exposes
        // directly (Photoshop's Colors, ScreenToGif's Max colors). The quality
        // buckets are a coarse intent, not a substitute for a named table size.
        check(model.qualityOverrideVisible(), QStringLiteral("a GIF exposes its palette size as a number"));
        check(model.qualityOverrideLabel() == QStringLiteral("Colours"),
              QStringLiteral("named for its unit, not the codec family (%1)")
                  .arg(model.qualityOverrideLabel()));
        check(model.qualityOverrideAuto(), QStringLiteral("Auto leaves the intent in charge"));
        check(model.qualityOverrideMinimum() == 2 && model.qualityOverrideMaximum() == 256,
              QStringLiteral("the range is a GIF table's (%1..%2)")
                  .arg(model.qualityOverrideMinimum())
                  .arg(model.qualityOverrideMaximum()));
        model.setQualityOverride(64);
        check(model.spec().manualEncOptions.value(QStringLiteral("palette"))
                  == QStringLiteral("64"),
              QStringLiteral("the number is written to the knob the encoder reads (palette)"));
        check(model.qualityOverride() == 64, QStringLiteral("and the field holds it"));
        check(model.qualityCustom(), QStringLiteral("naming a number makes the Quality combo read Custom"));
        check(model.plan().config.encOptions.value(QStringLiteral("palette")).toInt() == 64,
              QStringLiteral("a FIXED destination still honours it (%1)")
                  .arg(model.plan().config.encOptions.value(QStringLiteral("palette"))));
        model.setQualityOverrideToAuto();
        check(model.qualityOverrideAuto(), QStringLiteral("Auto is a state that can be restored"));
        check(model.plan().config.encOptions.value(QStringLiteral("palette")).toInt() != 64,
              QStringLiteral("and the quality bucket's palette returns"));
        // Picking a bucket also ENDS the named number: resetting the member but
        // leaving the spec's manual option kept applying the number the combo no
        // longer showed.
        model.setQualityOverride(64);
        model.setQualityIndex(2);
        check(model.qualityOverrideAuto(), QStringLiteral("choosing a bucket clears the number"));
        check(model.spec().manualEncOptions.isEmpty(),
              QStringLiteral("and the spec's manual option with it"));
        check(model.plan().config.encOptions.value(QStringLiteral("palette")).toInt() != 64,
              QStringLiteral("so the bucket's palette is the plan's"));
        // A number belongs to the encoder's own option. Leaving the GIF must not
        // leave "palette=64" behind for a plan whose encoder reads "crf".
        model.setQualityOverride(64);
        model.setDestinationId(QStringLiteral("generic.video"));
        check(model.qualityOverrideAuto(), QStringLiteral("a knob change clears the number"));
        check(model.spec().manualEncOptions.isEmpty(),
              QStringLiteral("and the old encoder option does not travel with it"));
        check(!model.gifDitherVisible(), QStringLiteral("a non-GIF destination hides the dither row"));
        check(!model.gifPaletteModeVisible(), QStringLiteral("and the palette-scope row"));
        check(model.qualityOverrideLabel() != QStringLiteral("Colours"),
              QStringLiteral("and a video's knob is not a GIF palette"));
    }
    {
        // The same number in the CUSTOM target (empty id), whose manual options
        // are copied verbatim rather than read through a fixed destination.
        gui::ExportFormModel model(initFor(dir));
        model.setDestinationId(QString());
        int gifIndex = -1;
        const QVariantList formats = model.formatOptions();
        for (int i = 0; i < formats.size(); ++i) {
            if (formats.at(i).toMap().value(QStringLiteral("id")).toString()
                == QLatin1String("gif")) {
                gifIndex = i;
            }
        }
        check(gifIndex >= 0, QStringLiteral("the manual formats include GIF"));
        if (gifIndex >= 0) {
            model.setFormatIndex(gifIndex);
            check(model.plan().ok(), QStringLiteral("the custom GIF plans (%1)")
                                         .arg(model.plan().error));
            check(model.qualityOverrideVisible(), QStringLiteral("the custom GIF exposes its palette size"));
            model.setQualityOverride(32);
            check(model.plan().config.encOptions.value(QStringLiteral("palette")).toInt() == 32,
                  QStringLiteral("the number reaches a custom plan (%1)")
                      .arg(model.plan().config.encOptions.value(QStringLiteral("palette"))));
        }
    }
    {
        // The archive row can honestly offer Lossless.
        gui::ExportFormModel model(initFor(dir));
        model.setDestinationId(QStringLiteral("archive.master"));
        check(model.qualityLabels().contains(QStringLiteral("Lossless")),
              QStringLiteral("the archive row offers Lossless (%1)")
                  .arg(model.qualityLabels().join(QLatin1Char('|'))));
    }
    {
        // A DESTINATION'S OWN DESCRIPTION is a preset comment: Adobe's Preset
        // Settings has a Comments field, HandBrake's docs describe each preset,
        // Resolve's manual explains its presets. None of the three prints a
        // paragraph in the BROWSER, so this window puts the note where Adobe puts
        // its comment - in the settings summary of the chosen preset.
        gui::ExportFormModel model(initFor(dir));
        model.setDestinationId(QStringLiteral("generic.video"));
        check(model.destinationNote().contains(QStringLiteral("The generic video")),
              QStringLiteral("the chosen destination's note is exposed for the BASE view (%1)")
                  .arg(model.destinationNote().left(60)));
        check(!model.summaryNotes().join(QLatin1Char(' '))
                   .contains(QStringLiteral("The generic video")),
              QStringLiteral("and is not repeated in the Advanced notes list"));
        check(model.target().note.contains(QStringLiteral("generic video")),
              QStringLiteral("the row itself carries the note for the browser's accessible description"));
        // Curated product presets stay honest: they carry their own description
        // and source in the About note, and never invent an UNVERIFIED warning.
        model.setDestinationId(QStringLiteral("generic.video"));
        check(model.destinationNote().contains(QStringLiteral("generic video")),
              QStringLiteral("the curated preset's About text is the row note (%1)")
                  .arg(model.destinationNote().left(60)));
        check(!model.summaryWarnings().join(QLatin1Char(' '))
                   .contains(QStringLiteral("UNVERIFIED")),
              QStringLiteral("a curated preset is not mislabelled UNVERIFIED"));
    }

}

void TestExportForm::defaultOnTransparency() {
    // A destination's alpha="default-on" is a pre-set checkbox, not an opaque
    // export: it starts checked because the destination asks for it, and the
    // user can still clear it.
    {
        gui::ExportFormModel::Init init = initFor(dir);
        init.destinationId = QStringLiteral("generic.animation");
        gui::ExportFormModel model(init);
        check(model.transparencyVisible(), QStringLiteral("an animated WebP offers transparency"));
        check(model.transparency(),
              QStringLiteral("alpha=default-on starts with the checkbox checked"));
        check(model.plan().ok() && model.plan().alphaEnabled,
              QStringLiteral("and the plan carries alpha ON (%1)").arg(model.plan().error));
        model.setTransparency(false);
        check(!model.transparency() && model.plan().alphaEnabled == false,
              QStringLiteral("clearing a default-on checkbox is honoured by the plan"));
    }
    {
        // A saved preference still governs a Choice destination in both directions.
        gui::ExportFormModel::Init onInit = initFor(dir);
        onInit.transparency = true;
        onInit.destinationId = QStringLiteral("twitch.emote");
        gui::ExportFormModel onModel(onInit);
        check(onModel.transparency() && onModel.plan().alphaEnabled,
              QStringLiteral("a saved transparency=true reaches a Choice destination"));

        gui::ExportFormModel::Init offInit = initFor(dir);
        offInit.transparency = false;
        offInit.destinationId = QStringLiteral("twitch.emote");
        gui::ExportFormModel offModel(offInit);
        check(!offModel.transparency() && !offModel.plan().alphaEnabled,
              QStringLiteral("a saved transparency=false reaches a Choice destination"));
    }
    {
        // A destination default or a forced capability must not rewrite the
        // remembered preference just by visiting that destination.
        QTemporaryDir iniDir;
        QSettings settings(iniDir.path() + QStringLiteral("/probe.ini"),
                           QSettings::IniFormat);
        settings.setValue(QStringLiteral("export_allow_transparency"), false);
        gui::ExportFormModel::Init init = initFor(dir);
        init.transparency = false;
        init.destinationId = QStringLiteral("generic.animation");
        gui::ExportFormModel model(init);
        check(model.transparency(), QStringLiteral("the default-on row still starts checked"));
        model.savePreferences(settings, QStringLiteral("cat"));
        check(!settings.value(QStringLiteral("export_allow_transparency")).toBool(),
              QStringLiteral("visiting default-on leaves the saved preference false"));

        gui::ExportFormModel::Init requiredInit = initFor(dir);
        requiredInit.transparency = false;
        requiredInit.destinationId = QStringLiteral("telegram.sticker");
        gui::ExportFormModel requiredModel(requiredInit);
        check(requiredModel.transparency(),
              QStringLiteral("a required-alpha destination still shows alpha on"));
        requiredModel.savePreferences(settings, QStringLiteral("cat"));
        check(!settings.value(QStringLiteral("export_allow_transparency")).toBool(),
              QStringLiteral("visiting a required-alpha row leaves the saved preference false"));
    }
    {
        // A Required row is a RULE, not a toggle. Clicking it must not rewrite
        // the remembered preference for a later Choice destination.
        QTemporaryDir iniDir;
        QSettings settings(iniDir.path() + QStringLiteral("/required.ini"),
                           QSettings::IniFormat);
        settings.setValue(QStringLiteral("export_allow_transparency"), true);
        gui::ExportFormModel::Init requiredInit = initFor(dir);
        requiredInit.transparency = true;
        requiredInit.destinationId = QStringLiteral("telegram.sticker");
        gui::ExportFormModel requiredModel(requiredInit);
        check(requiredModel.transparencyLocked(),
              QStringLiteral("a required-alpha row locks the checkbox"));
        check(requiredModel.transparency(),
              QStringLiteral("the required-alpha checkbox is on"));
        requiredModel.setTransparency(false);
        check(requiredModel.transparency()
                  && requiredModel.plan().alphaEnabled,
              QStringLiteral("toggling a required row cannot turn alpha off"));
        requiredModel.savePreferences(settings, QStringLiteral("cat"));
        check(settings.value(QStringLiteral("export_allow_transparency")).toBool(),
              QStringLiteral("toggling a required row leaves the saved preference true"));
    }
    {
        // A still destination's PNG default-on changes meaning when the user
        // overrides the format to JPEG. The checkbox and plan must agree, and
        // switching back to PNG must return to alpha on.
        auto formatIndex = [](const gui::ExportFormModel& aModel, const QString& aId) {
            const QVariantList options = aModel.formatOptions();
            for (int i = 0; i < options.size(); ++i) {
                if (options.at(i).toMap().value(QStringLiteral("id")).toString() == aId)
                    return i;
            }
            return -1;
        };
        gui::ExportFormModel::Init init = initFor(dir);
        init.destinationId = QStringLiteral("still.pixiv.illustration");
        gui::ExportFormModel model(init);
        check(model.transparency() && model.plan().alphaEnabled,
              QStringLiteral("PNG default-on still starts with alpha on"));
        const int jpg = formatIndex(model, QStringLiteral("image/jpg"));
        check(jpg >= 0, QStringLiteral("the still destination offers JPEG override"));
        if (jpg >= 0) {
            model.setFormatIndex(jpg);
            check(model.plan().ok() && !model.plan().alphaEnabled,
                  QStringLiteral("JPEG override disables alpha in the plan (%1)")
                      .arg(model.plan().error));
            check(!model.transparency() && model.transparencyLocked(),
                  QStringLiteral("JPEG override unchecks and locks the transparency row"));
            model.setFormatIndex(0);
            check(model.plan().ok() && model.plan().alphaEnabled
                      && model.transparency() && !model.transparencyLocked(),
                  QStringLiteral("returning to the destination PNG restores alpha on"));
        }
    }
}

void TestExportForm::customJpegSequenceAlpha() {
    // Custom format image/jpg has no visible transparency control and must not
    // let a remembered transparency preference turn alpha on for JPEG output.
    gui::ExportFormModel::Init init = initFor(dir);
    init.transparency = true;
    init.destinationId = QString();
    init.manualContainer = QStringLiteral("image/jpg");
    gui::ExportFormModel model(init);
    check(model.customFormat(), QStringLiteral("empty destination id is custom format"));
    check(model.plan().ok(), QStringLiteral("custom JPEG sequence plans (%1)")
                                 .arg(model.plan().error));
    check(model.transparencyLocked(),
          QStringLiteral("custom JPEG locks the effective alpha capability"));
    check(!model.transparency() && !model.plan().alphaEnabled,
          QStringLiteral("custom JPEG does not enable transparency from the saved preference"));
    check(!model.transparencyVisible(),
          QStringLiteral("custom JPEG does not show a transparency checkbox"));
}

void TestExportForm::formatOverrideAudio() {
    auto formatIndex = [](const gui::ExportFormModel& aModel, const QString& aId) {
        const QVariantList options = aModel.formatOptions();
        for (int i = 0; i < options.size(); ++i) {
            if (options.at(i).toMap().value(QStringLiteral("id")).toString() == aId) return i;
        }
        return -1;
    };
    {
        // MP4/AAC destination overridden to WebM must re-derive the audio codec
        // for the new container instead of trying to mux AAC into WebM.
        gui::ExportFormModel::Init init = initFor(dir);
        init.exportableAudioTracks = 1;
        gui::ExportFormModel model(init);
        model.setDestinationId(QStringLiteral("generic.video"));
        const int webm = formatIndex(model, QStringLiteral("webm"));
        check(webm >= 0, QStringLiteral("Video offers WebM as a format override"));
        if (webm >= 0) {
            model.setFormatIndex(webm);
            check(model.plan().ok(),
                  QStringLiteral("MP4->WebM with sound plans (%1)").arg(model.plan().error));
            check(model.plan().config.container == QStringLiteral("webm"),
                  QStringLiteral("the plan writes WebM (%1)").arg(model.plan().config.container));
            check(model.plan().audioEnabled, QStringLiteral("the soundtrack is still included"));
            check(model.plan().config.audioCodec == QLatin1String("libopus"),
                  QStringLiteral("WebM derives Opus, not the old AAC (%1)")
                      .arg(model.plan().config.audioCodec));
        }
    }
    {
        // A container that cannot carry audio (GIF) must drop it cleanly.
        gui::ExportFormModel::Init init = initFor(dir);
        init.exportableAudioTracks = 1;
        gui::ExportFormModel model(init);
        model.setDestinationId(QStringLiteral("generic.video"));
        const int gif = formatIndex(model, QStringLiteral("gif"));
        check(gif >= 0, QStringLiteral("Video offers GIF as a format override"));
        if (gif >= 0) {
            model.setFormatIndex(gif);
            check(model.plan().ok(),
                  QStringLiteral("MP4->GIF with sound plans (%1)").arg(model.plan().error));
            check(!model.plan().audioEnabled && model.plan().config.audioCodec.isEmpty(),
                  QStringLiteral("GIF carries no soundtrack (%1, %2)")
                      .arg(model.plan().audioEnabled)
                      .arg(model.plan().config.audioCodec));
        }
    }
    {
        // The reverse direction: WebM/Opus overridden to MP4 derives AAC.
        gui::ExportFormModel::Init init = initFor(dir);
        init.exportableAudioTracks = 1;
        gui::ExportFormModel model(init);
        model.setDestinationId(QStringLiteral("obs.overlay"));
        const int mp4 = formatIndex(model, QStringLiteral("mp4"));
        check(mp4 >= 0, QStringLiteral("OBS overlay offers MP4 as a format override"));
        if (mp4 >= 0) {
            model.setFormatIndex(mp4);
            check(model.plan().ok(),
                  QStringLiteral("WebM->MP4 with sound plans (%1)").arg(model.plan().error));
            check(model.plan().audioEnabled, QStringLiteral("MP4 keeps the soundtrack"));
            check(model.plan().config.audioCodec == QLatin1String("aac"),
                  QStringLiteral("MP4 derives AAC, not the old Opus (%1)")
                      .arg(model.plan().config.audioCodec));
        }
    }
    {
        // AVI carries audio in general but this exporter has no audio codec
        // mapping for it. The soundtrack must not be silently presented as
        // included while the plan drops it.
        gui::ExportFormModel::Init init = initFor(dir);
        init.exportableAudioTracks = 1;
        gui::ExportFormModel model(init);
        model.setDestinationId(QStringLiteral("generic.video"));
        const int avi = formatIndex(model, QStringLiteral("avi"));
        check(avi >= 0, QStringLiteral("Video offers AVI as a format override"));
        if (avi >= 0) {
            model.setFormatIndex(avi);
            check(model.plan().ok(),
                  QStringLiteral("MP4->AVI plans (%1)").arg(model.plan().error));
            check(model.plan().config.container == QStringLiteral("avi"),
                  QStringLiteral("the plan writes AVI (%1)").arg(model.plan().config.container));
            check(!model.plan().audioEnabled && model.plan().config.audioCodec.isEmpty(),
                  QStringLiteral("AVI has no audio mapping and plans no soundtrack"));
            check(!model.soundVisible(),
                  QStringLiteral("the AVI override does not offer a soundtrack checkbox"));
        }
    }
}

void TestExportForm::platformGating() {
    // A row whose codec exists only on another OS must fail with a platform
    // reason, not a confusing alpha/codec error.
#ifdef Q_OS_LINUX
    const QString unsupported = QStringLiteral("apple");
#elif defined(Q_OS_MACOS)
    const QString unsupported = QStringLiteral("windows");
#else
    const QString unsupported = QStringLiteral("linux");
#endif
    ctrl::ExportTarget target;
    target.id = QStringLiteral("test.platform");
    target.label = QStringLiteral("Platform test");
    target.container = QStringLiteral("mp4");
    target.codec = QStringLiteral("libx264");
    target.codecs = QStringList{QStringLiteral("h264")};
    target.defaultCodec = QStringLiteral("h264");
    target.pixFmt = QStringLiteral("yuv420p");
    target.artifact = ctrl::ArtifactKind::Video;
    target.alpha = ctrl::Capability::Forbidden;
    target.audio = ctrl::Capability::Forbidden;
    target.loop = ctrl::Capability::Forbidden;
    target.size.mode = ctrl::SizeMode::Free;
    target.verified = true;
    target.platform = unsupported;

    ctrl::ExportRequest req;
    req.sourceSize = QSize(64, 64);
    req.sourceFps = 24;
    req.fps = 24;
    req.selection = ctrl::FrameSelection::fromRange(0, 1);
    req.allowTransparency = false;
    const ctrl::ExportPlan plan = ctrl::planExport(target, req, ctrl::QualityBucket::Balanced);
    check(!plan.ok(), QStringLiteral("a destination for another OS refuses to plan"));
    check(plan.error.contains(ctrl::platformName(unsupported)),
          QStringLiteral("the refusal names %1 (%2)")
              .arg(ctrl::platformName(unsupported), plan.error));
}

void TestExportForm::hiddenPlatformRestore() {
    // A destination remembered on another OS (the export dialog hides those
    // rows) must not be restored as an unexportable hidden destination on this
    // host. The stored id is ignored on a host where the row is unavailable;
    // the form starts as Custom format and savePreferences writes it back out.
#ifdef Q_OS_MACOS
    const bool appleHere = true;
#else
    const bool appleHere = false;
#endif
    QTemporaryDir iniDir;
    QSettings settings(iniDir.path() + QStringLiteral("/probe.ini"), QSettings::IniFormat);
    const QString hiddenId = QStringLiteral("safari.transparent");
    settings.setValue(QStringLiteral("export_destination"), hiddenId);

    gui::ExportFormModel::Init init = initFor(dir);
    gui::ExportFormModel::loadPreferences(&init, QSize(640, 480), 24, 0, 5, 0, 0,
                                          QStringLiteral("cat.anie"), QStringLiteral("cat"),
                                          settings);
    if (!appleHere) {
        check(init.destinationId.isEmpty(),
              QStringLiteral("a destination for another OS is not restored (%1)")
                  .arg(init.destinationId));
    } else {
        check(init.destinationId == hiddenId,
              QStringLiteral("a supported destination is restored (%1)").arg(init.destinationId));
    }

    // The dialog's own entry points can still pass a remembered id straight
    // into Init (a quick export), so the model normalizes it as well.
    gui::ExportFormModel::Init direct = initFor(dir);
    direct.destinationId = hiddenId;
    gui::ExportFormModel model(direct);
    if (!appleHere) {
        check(model.customFormat(),
              QStringLiteral("a hidden platform row opens as Custom format (%1)")
                  .arg(model.destinationId()));
        check(model.plan().ok(),
              QStringLiteral("and the form can plan a working export (%1)").arg(model.plan().error));
        model.setDestinationId(hiddenId);
        check(model.customFormat(),
              QStringLiteral("selecting the hidden id cannot restore it (%1)")
                  .arg(model.destinationId()));
        check(model.plan().ok(),
              QStringLiteral("and the fallback plan still works (%1)").arg(model.plan().error));
    } else {
        check(model.destinationId() == hiddenId,
              QStringLiteral("the supported platform row is kept (%1)").arg(model.destinationId()));
    }
}

void TestExportForm::numerusCounts() {
    // =====================================================================
    // 3. Numerus counts (D17).
    // =====================================================================
    {
        gui::ExportFormModel::Init one = initFor(dir);
        one.ranges = {ctrl::FrameRange{0, 0}};
        gui::ExportFormModel model(one);
        model.setDestinationId(QStringLiteral("generic.video"));
        check(model.summaryLine().contains(QStringLiteral("1 frame"))
                  && !model.summaryLine().contains(QStringLiteral("1 frames")),
              QStringLiteral("D17: one frame reads '1 frame' (%1)").arg(model.summaryLine()));

        gui::ExportFormModel::Init six = initFor(dir);
        six.ranges = {ctrl::FrameRange{0, 5}};
        gui::ExportFormModel model6(six);
        model6.setDestinationId(QStringLiteral("generic.video"));
        check(model6.summaryLine().contains(QStringLiteral("6 frames")),
              QStringLiteral("D17: six frames read '6 frames' (%1)").arg(model6.summaryLine()));
        // The summary is a sentence with its facts SEPARATED by commas. The
        // decorative middot/em-dash form was removed (the reported "· everywhere");
        // commas are what the researched tools' labeled rows read as.
        check(!model6.summaryLine().contains(QChar(0x00b7))
                  && !model6.summaryLine().contains(QChar(0x2014)),
              QStringLiteral("the summary uses no decorative middot or em dash (%1)")
                  .arg(model6.summaryLine()));
        check(model6.summaryLine().contains(QStringLiteral(", ")),
              QStringLiteral("and its facts are comma-separated (%1)").arg(model6.summaryLine()));
    }

}

void TestExportForm::inlineValidation() {
    // =====================================================================
    // 4. Inline validation (D18) and the bitrate warning (D13).
    // =====================================================================
    {
        gui::ExportFormModel model(initFor(dir));
        model.setDestinationId(QStringLiteral("generic.video"));
        check(model.canExport(), QStringLiteral("a complete spec can export"));

        model.setOutputName(QString());
        check(!model.canExport(), QStringLiteral("an empty name blocks the export"));
        const auto* nameIssue = issueFor(model, QStringLiteral("output.name"));
        check(nameIssue != nullptr, QStringLiteral("D18: the issue names the field ('output.name'), not a modal"));
        check(nameIssue && !nameIssue->message.isEmpty(),
              QStringLiteral("D18: and carries one user-facing sentence"));

        model.setOutputName(QStringLiteral("probe"));
        model.setOutputDirectory(dir + QStringLiteral("/no-such-folder"));
        check(!model.canExport(), QStringLiteral("a missing folder blocks the export"));
        check(issueFor(model, QStringLiteral("output.folder")) != nullptr,
              QStringLiteral("D18: the missing folder is an inline issue on the folder row"));

        model.setOutputDirectory(dir);
        check(model.canExport(), QStringLiteral("restoring the folder clears the error"));

        // D13: LOW bitrate is the warning. The legacy form warned above 5000.
        //
        // The bitrate row exists for an encoder with no quality knob (ProRes,
        // FFV1); a CRF codec offers the knob instead, and showing both would be
        // two answers to one question. Find such an encoder in the manual list
        // rather than assuming a container's first codec is one.
        model.setDestinationId(QString());
        int mkvIndex = -1;
        const QVariantList formats = model.formatOptions();
        for (int i = 0; i < formats.size(); ++i) {
            if (formats.at(i).toMap().value(QStringLiteral("id")).toString()
                == QLatin1String("mkv")) {
                mkvIndex = i;
            }
        }
        check(mkvIndex >= 0, QStringLiteral("the manual formats include Matroska"));
        if (mkvIndex >= 0) model.setFormatIndex(mkvIndex);
        int knobless = -1;
        const QVariantList codecs = model.codecOptions();
        for (int i = 0; i < codecs.size(); ++i) {
            const QString encoder =
                codecs.at(i).toMap().value(QStringLiteral("encoder")).toString();
            // A lossless intra-only codec has NO rate knob at all: its bitrate
            // row is hidden (offering it wrote a number the encoder ignores and
            // the summary then projected a size from it). The bitrate-only case
            // is an inter-frame encoder with no quality-table entry (VP8,
            // MPEG-4, Theora).
            if (ctrl::qualityKnobFor(encoder).isEmpty()
                && ctrl::exporting::encoderHasRateControl(encoder)) {
                knobless = i;
                break;
            }
        }
        check(knobless >= 0, QStringLiteral("Matroska offers a rate-controlled encoder with no quality knob"));
        if (knobless >= 0) model.setCodecIndex(knobless);
        check(model.bitrateVisible(), QStringLiteral("that encoder offers the bitrate row instead"));
        model.setBitrateKbps(300);
        const auto* low = issueFor(model, QStringLiteral("advanced.bitrate"));
        check(low != nullptr && low->severity == ctrl::exporting::ValidationSeverity::Warning,
              QStringLiteral("D13: 300 kbps is warned as low"));
        check(model.validationWarnings().join(QLatin1Char(' ')).contains(
                  QStringLiteral("blocky")),
              QStringLiteral("D13: the low-bitrate warning reaches the summary's warning list, not a hidden model"));
        check(model.issues()->warningFor(QStringLiteral("advanced.bitrate")).contains(
                  QStringLiteral("blocky")),
              QStringLiteral("D13: and the field can state it beside itself"));
        model.setBitrateKbps(8000);
        check(issueFor(model, QStringLiteral("advanced.bitrate")) == nullptr,
              QStringLiteral("D13: 8000 kbps is not warned"));
    }

}

void TestExportForm::manualMode() {
    // =====================================================================
    // 5. Manual mode: Format and Codec are Advanced, and the custom target plans.
    // =====================================================================
    {
        gui::ExportFormModel model(initFor(dir));
        model.setDestinationId(QString());
        check(model.customFormat(), QStringLiteral("an empty destination is the custom format"));
        check(model.formatVisible(), QStringLiteral("the Format row exists in custom mode"));
        check(model.plan().ok(), QStringLiteral("the custom MP4 plans (%1)").arg(model.plan().error));
        check(model.summaryArtifact() == QStringLiteral("MP4 video"),
              QStringLiteral("the custom summary names the deliverable (%1)")
                  .arg(model.summaryArtifact()));

        // The format combo's manual list: find the PNG sequence entry by id.
        int pngIndex = -1;
        const QVariantList formats = model.formatOptions();
        for (int i = 0; i < formats.size(); ++i) {
            if (formats.at(i).toMap().value(QStringLiteral("id")).toString()
                == QLatin1String("image/png")) {
                pngIndex = i;
            }
        }
        check(pngIndex >= 0, QStringLiteral("the manual formats include a PNG sequence"));
        if (pngIndex >= 0) {
            model.setFormatIndex(pngIndex);
            check(model.plan().ok(), QStringLiteral("the PNG sequence plans (%1)")
                                         .arg(model.plan().error));
            check(model.sequenceOptionsVisible(), QStringLiteral("the sequence numbering appears"));
            check(!model.qualityVisible(), QStringLiteral("a PNG sequence has no quality bucket"));
            check(!model.imageQualityVisible(), QStringLiteral("D19: a PNG sequence offers no image quality"));
            check(model.outputExtension() == QStringLiteral("png"),
                  QStringLiteral("the extension follows the format (%1)")
                      .arg(model.outputExtension()));
        }
    }
    {
        // The codec's own knob, in advanced: the plan carries the number.
        gui::ExportFormModel model(initFor(dir));
        model.setDestinationId(QString());
        int mp4Index = -1;
        const QVariantList formats = model.formatOptions();
        for (int i = 0; i < formats.size(); ++i) {
            if (formats.at(i).toMap().value(QStringLiteral("id")).toString()
                == QLatin1String("mp4")) {
                mp4Index = i;
            }
        }
        if (mp4Index >= 0) model.setFormatIndex(mp4Index);
        check(model.codecVisible(),
              QStringLiteral("a manual MP4 offers the codecs the build can produce"));
        check(model.qualityOverrideVisible(),
              QStringLiteral("D15/advanced: the codec's own knob is offered in Advanced"));
        if (model.qualityOverrideVisible()) {
            check(model.qualityOverrideLabel() == QStringLiteral("CRF"),
                  QStringLiteral("the knob is named CRF (%1)").arg(model.qualityOverrideLabel()));
            model.setQualityOverride(model.qualityOverrideMinimum());
            check(!model.qualityOverrideAuto(), QStringLiteral("naming a number leaves Auto"));
            check(model.plan().config.encOptions.contains(QStringLiteral("crf")),
                  QStringLiteral("and the plan carries it"));
            model.setQualityOverrideToAuto();
            check(model.qualityOverrideAuto(), QStringLiteral("Auto is a state that can be restored"));
        }
    }

}

void TestExportForm::sizePresets() {
    // =====================================================================
    // 6. Size presets: the destination's rule wins, otherwise the user's.
    // =====================================================================
    {
        gui::ExportFormModel model(initFor(dir));
        model.setDestinationId(QStringLiteral("generic.video"));
        check(model.sizeEditable(), QStringLiteral("a Free destination leaves the size to the user"));
        const QVariantList options = model.sizeOptions();
        check(options.size() == 5,
              QStringLiteral("the base size row offers 4 presets plus Custom (%1)")
                  .arg(options.size()));
        check(model.sizeText() == QStringLiteral("1000 × 400"),
              QStringLiteral("the project preset is the project's own size (%1)").arg(model.sizeText()));
        // 1080p preserves the project's aspect: 1000x400 is wider than 16:9, so the
        // long side is 1920 and the short side is 768.
        int p1080 = -1;
        for (int i = 0; i < options.size(); ++i) {
            if (options.at(i).toMap().value(QStringLiteral("id")) == QStringLiteral("1080")) p1080 = i;
        }
        check(p1080 >= 0, QStringLiteral("the 1080p preset exists"));
        if (p1080 >= 0) {
            model.setSizeIndex(p1080);
            check(model.sizeText() == QStringLiteral("1920 × 768"),
                  QStringLiteral("1080p fits the project's aspect inside 1920x1080 (%1)")
                      .arg(model.sizeText()));
        }
        // A dictated size wins over any preset.
        model.setDestinationId(QStringLiteral("twitch.emote"));
        check(!model.sizeEditable(), QStringLiteral("an exact destination disables the size row"));
        check(model.sizeText() == QStringLiteral("112 × 112"),
              QStringLiteral("and states the destination's own size (%1)").arg(model.sizeText()));
    }

    // =====================================================================
    // 6b. The format is a preset default, not a lock.
    // =====================================================================
    {
        gui::ExportFormModel model(initFor(dir));
        model.setDestinationId(QStringLiteral("generic.video"));
        check(model.formatVisible(), QStringLiteral("a named destination still offers the Format row"));
        const QVariantList options = model.formatOptions();
        check(options.size() > 1, QStringLiteral("with the destination's own format and alternatives"));
        check(options.first().toMap().value(QStringLiteral("id")).toString().isEmpty(),
              QStringLiteral("the first answer is the destination's own format"));
        int webm = -1;
        for (int i = 0; i < options.size(); ++i) {
            if (options.at(i).toMap().value(QStringLiteral("id")).toString()
                == QStringLiteral("webm")) {
                webm = i;
            }
        }
        check(webm >= 0, QStringLiteral("WebM is one of the alternatives"));
        if (webm >= 0) {
            model.setFormatIndex(webm);
            check(model.plan().ok(), QStringLiteral("the override plans (%1)")
                                         .arg(model.plan().error));
            check(model.plan().formatOverridden, QStringLiteral("the plan records the override"));
            check(model.plan().formatExpected == QStringLiteral("mp4"),
                  QStringLiteral("and the format the destination expects"));
            check(model.plan().config.container == QStringLiteral("webm"),
                  QStringLiteral("the output container is the chosen one (%1)")
                      .arg(model.plan().config.container));
            check(model.outputExtension() == QStringLiteral("webm"),
                  QStringLiteral("the file extension follows it (%1)")
                      .arg(model.outputExtension()));
            check(model.summaryWarnings().join(QLatin1Char(' '))
                      .contains(QStringLiteral("expects MP4")),
                  QStringLiteral("the summary warns what the destination expects (%1)")
                      .arg(model.summaryWarnings().join(QLatin1Char('|'))));
            check(model.formatIndex() == webm, QStringLiteral("the combo reads the override back"));
            model.setFormatIndex(0);
            check(!model.plan().formatOverridden, QStringLiteral("choosing the destination's format clears it"));
            check(model.plan().config.container == QStringLiteral("mp4"),
                  QStringLiteral("and the native container returns"));
        }
    }
    {
        // The same rule inside the image class: a still stays a still.
        gui::ExportFormModel model(initFor(dir));
        model.setDestinationId(QStringLiteral("still.pixiv.illustration"));
        const QVariantList options = model.formatOptions();
        int jpg = -1;
        for (int i = 0; i < options.size(); ++i) {
            if (options.at(i).toMap().value(QStringLiteral("id")).toString()
                == QStringLiteral("image/jpg")) {
                jpg = i;
            }
        }
        check(jpg >= 0, QStringLiteral("a PNG still offers JPEG as an override"));
        if (jpg >= 0) {
            model.setFormatIndex(jpg);
            check(model.plan().ok(), QStringLiteral("the still override plans (%1)")
                                         .arg(model.plan().error));
            check(model.plan().artifact == ctrl::ArtifactKind::Still,
                  QStringLiteral("the artifact stays one still image"));
            check(model.plan().imageSuffix == QStringLiteral("jpg"),
                  QStringLiteral("with the chosen suffix (%1)").arg(model.plan().imageSuffix));
            check(model.plan().formatOverridden, QStringLiteral("and it is marked as an override"));
        }
    }

}

void TestExportForm::audioBitrate() {
    // =====================================================================
    // 6c. The audio bitrate: a quality knob with no layout consequence.
    // =====================================================================
    {
        gui::ExportFormModel::Init init = initFor(dir);
        init.exportableAudioTracks = 1;
        gui::ExportFormModel model(init);
        model.setDestinationId(QStringLiteral("generic.video"));
        check(model.audioBitrateVisible(), QStringLiteral("a video with sound offers the audio bitrate"));
        check(model.plan().audioEnabled, QStringLiteral("and the plan includes the sound"));
        check(model.plan().config.audioBitrate == 160000,
              QStringLiteral("the destination's declared 160k is the default (%1)")
                  .arg(model.plan().config.audioBitrate));
        model.setAudioBitrateKbps(192);
        check(model.plan().config.audioBitrate == 192000,
              QStringLiteral("a chosen rate reaches the encoder (%1)")
                  .arg(model.plan().config.audioBitrate));
        check(model.spec().request.audioBitrateKbps == 192,
              QStringLiteral("and the request carries it for the job"));
        model.setAudioBitrateKbps(0);
        check(model.plan().config.audioBitrate == 160000,
              QStringLiteral("Auto returns to the destination's rate"));
        model.setDestinationId(QStringLiteral("twitch.emote"));
        check(!model.audioBitrateVisible(), QStringLiteral("a silent GIF hides the audio row"));
    }

}

void TestExportForm::audioLayout() {
    // =====================================================================
    // 6d. The audio LAYOUT: an Advanced override with the format's warning model.
    // =====================================================================
    {
        gui::ExportFormModel::Init init = initFor(dir);
        init.exportableAudioTracks = 1;
        gui::ExportFormModel model(init);
        model.setDestinationId(QStringLiteral("generic.video"));
        check(model.audioLayoutVisible(), QStringLiteral("a video with sound offers the audio layout"));
        check(model.plan().config.audioSampleRate == 48000
                  && model.plan().config.audioChannels == 2,
              QStringLiteral("the destination's pinned 48 kHz stereo is the default"));
        check(!model.plan().audioSampleRateOverridden
                  && !model.plan().audioChannelsOverridden,
              QStringLiteral("an unmodified layout is not an override"));

        // The Auto entry names the resolved value, so it is never opaque.
        const QVariantList rates = model.audioSampleRateOptions();
        QStringList rateLabels;
        QList<int> rateValues;
        for (const QVariant& row : rates) {
            rateLabels << row.toMap().value(QStringLiteral("label")).toString();
            rateValues << row.toMap().value(QStringLiteral("value")).toInt();
        }
        check(rateValues.contains(0) && rateValues.contains(44100)
                  && rateValues.contains(48000),
              QStringLiteral("AAC offers Auto and the professional rates (%1)")
                  .arg(rateLabels.join(QStringLiteral(", "))));
        check(rateLabels.value(0).contains(QStringLiteral("48")),
              QStringLiteral("Auto names the destination's rate (%1)")
                  .arg(rateLabels.value(0)));

        model.setAudioSampleRateOverride(44100);
        check(model.plan().config.audioSampleRate == 44100,
              QStringLiteral("the chosen rate reaches the encoder (%1)")
                  .arg(model.plan().config.audioSampleRate));
        check(model.spec().request.audioSampleRateOverride == 44100,
              QStringLiteral("and the request carries it for the job"));
        check(model.plan().audioSampleRateOverridden
                  && model.plan().audioSampleRateExpected == 48000,
              QStringLiteral("the plan records the contract the override broke"));
        check(model.summaryWarnings().join(QLatin1Char(' '))
                  .contains(QStringLiteral("44100 Hz audio")),
              QStringLiteral("the summary warns what will be written (%1)")
                  .arg(model.summaryWarnings().join(QStringLiteral("|"))));
        check(model.summaryWarnings().join(QLatin1Char(' '))
                  .contains(QStringLiteral("expects 48000 Hz")),
              QStringLiteral("and what the destination expects"));

        model.setAudioChannelsOverride(1);
        check(model.plan().config.audioChannels == 1,
              QStringLiteral("mono reaches the encoder (%1)")
                  .arg(model.plan().config.audioChannels));
        check(model.plan().audioChannelsOverridden && model.plan().audioChannelsExpected == 2,
              QStringLiteral("the channel override is marked the same way"));
        check(model.summaryWarnings().join(QLatin1Char(' '))
                  .contains(QStringLiteral("1-channel audio")),
              QStringLiteral("and the summary says mono (%1)")
                  .arg(model.summaryWarnings().join(QStringLiteral("|"))));

        model.setAudioSampleRateOverride(0);
        model.setAudioChannelsOverride(0);
        check(model.plan().config.audioSampleRate == 48000
                  && model.plan().config.audioChannels == 2,
              QStringLiteral("Auto returns both to the destination's layout"));
        check(model.summaryWarnings().join(QLatin1Char(' ')).contains(QStringLiteral("48000"))
                  == false,
              QStringLiteral("and the warning disappears"));
    }
    {
        // A codec that refuses the chosen rate is refused BEFORE the render: the
        // WebM path is libopus, which accepts 48 kHz but not 44.1.
        gui::ExportFormModel::Init init = initFor(dir);
        init.exportableAudioTracks = 1;
        gui::ExportFormModel model(init);
        model.setDestinationId(QStringLiteral("obs.overlay"));
        const QVariantList rates = model.audioSampleRateOptions();
        bool offers44100 = false;
        for (const QVariant& row : rates) {
            if (row.toMap().value(QStringLiteral("value")).toInt() == 44100) offers44100 = true;
        }
        check(!offers44100,
              QStringLiteral("the Opus row does not offer a rate libopus refuses (%1)")
                  .arg(model.audioSampleRateOptions().size()));
        // Force it the way a format switch can: an override chosen against MP4,
        // then the destination changed under it.
        model.setAudioSampleRateOverride(44100);
        check(!model.plan().ok(), QStringLiteral("the planner refuses the unsupported rate"));
        check(model.plan().error.contains(QStringLiteral("44100"))
                  && model.plan().error.contains(QStringLiteral("libopus")),
              QStringLiteral("naming the value and the encoder (%1)").arg(model.plan().error));
        check(model.plan().errorField == QStringLiteral("advanced.audioRate"),
              QStringLiteral("and the field the error belongs to"));
        check(!model.canExport(), QStringLiteral("the Export button is refused"));
    }

}

void TestExportForm::rateControl() {
    // =====================================================================
    // 6e. Rate control and the codec's Advanced controls.
    // =====================================================================
    {
        gui::ExportFormModel::Init init = initFor(dir);
        gui::ExportFormModel model(init);
        model.setDestinationId(QStringLiteral("generic.video"));
        check(model.rateControlVisible(), QStringLiteral("an H.264 export offers a rate-control mode"));
        check(model.videoProfileVisible() && model.videoLevelVisible(),
              QStringLiteral("and the profile and level rows"));
        check(model.keyframeVisible() && model.colorDescriptionVisible(),
              QStringLiteral("and the keyframe and colour rows"));
        check(!model.twoPassVisible(), QStringLiteral("two-pass is not offered in quality mode"));
        check(model.plan().bitrateMode == false,
              QStringLiteral("a quality-mode plan is not bitrate-driven"));
        check(model.plan().config.encOptions.contains(QStringLiteral("crf")),
              QStringLiteral("the quality intent writes the codec's CRF (%1)")
                  .arg(model.plan().config.encOptions.value(QStringLiteral("crf"))));
        // A CEILING for a quality encode: the row exists in Quality mode, the plan
        // and the summary carry it, and bitrate mode hides it (the rate is named
        // there).
        check(model.maxBitrateVisible(), QStringLiteral("quality mode offers a maximum bitrate"));
        model.setMaxBitrateKbps(800);
        check(model.plan().config.maxBitrate == 800000,
              QStringLiteral("the ceiling reaches the encoder config (%1)")
                  .arg(model.plan().config.maxBitrate));
        check(model.spec().request.videoMaxBitrateKbps == 800,
              QStringLiteral("and the request carries it"));
        check(model.summaryLine().contains(QStringLiteral("max 800 kbps")),
              QStringLiteral("the summary states the ceiling (%1)").arg(model.summaryLine()));


        model.setRateControlIndex(1);
        check(!model.qualityOverrideVisible(), QStringLiteral("bitrate mode hides the CRF field"));
        check(!model.maxBitrateVisible() && model.maxBitrateKbps() == 0,
              QStringLiteral("and the ceiling (a target rate already names it)"));
        check(model.plan().config.maxBitrate == 0,
              QStringLiteral("so the plan carries no ceiling beside a target rate"));
        check(model.bitrateVisible(), QStringLiteral("and shows the bitrate field"));
        check(!model.canExport()
                  && model.firstIssueText().contains(QStringLiteral("Set a target bitrate")),
              QStringLiteral("bitrate mode without a rate refuses Export (%1)")
                  .arg(model.firstIssueText()));
        model.setBitrateKbps(4000);
        check(model.canExport(), QStringLiteral("the rate clears the refusal (%1)")
                                     .arg(model.firstIssueText()));
        check(model.plan().bitrateMode && model.plan().config.bitrate == 4000000,
              QStringLiteral("the chosen rate reaches the plan (%1)")
                  .arg(model.plan().config.bitrate));
        check(!model.plan().config.encOptions.contains(QStringLiteral("crf")),
              QStringLiteral("and the CRF is NOT written beside it"));
        check(model.twoPassVisible(), QStringLiteral("a bitrate H.264 export offers two-pass"));
        model.setTwoPass(true);
        check(model.plan().twoPass, QStringLiteral("a ticked two-pass export is scheduled"));
        check(model.summaryLine().contains(QStringLiteral("2-pass")),
              QStringLiteral("the summary states the two passes (%1)")
                  .arg(model.summaryLine()));
        model.setBitrateKbps(0);
        check(!model.twoPass(), QStringLiteral("Auto clears two-pass (it has no rate to distribute)"));
        check(!model.plan().twoPass, QStringLiteral("and the plan does not promise it"));
        model.setBitrateKbps(4000);
        model.setTwoPass(true);

        // Leaving bitrate mode must not carry the rate into a quality plan: it
        // is a contradictory instruction (libx264 prefers the CRF) and it made
        // the summary project a size for a CRF export, which deliberately states
        // none. The typed rate is remembered for the mode it belongs to.
        model.setRateControlIndex(0);
        check(!model.plan().bitrateMode, QStringLiteral("quality mode again"));
        check(model.plan().config.bitrate == 0,
              QStringLiteral("the rate the user left behind does not ride along (%1)")
                  .arg(model.plan().config.bitrate));
        check(model.plan().config.encOptions.contains(QStringLiteral("crf")),
              QStringLiteral("and the intent's CRF is the instruction"));
        check(!model.summaryLine().contains(QStringLiteral("estimated")),
              QStringLiteral("a CRF export states no estimate (%1)").arg(model.summaryLine()));
        model.setRateControlIndex(1);
        check(model.plan().bitrateMode && model.plan().config.bitrate == 4000000,
              QStringLiteral("returning restores the typed rate (%1)")
                  .arg(model.plan().config.bitrate));

        // Profile/level use the codec's OWN spelling through EncoderOptions.
        model.setVideoProfile(100); // AV_PROFILE_H264_HIGH
        model.setVideoLevel(41);
        check(model.plan().ok(), QStringLiteral("the profile plan is valid (%1)")
                                     .arg(model.plan().error));
        check(model.plan().config.encOptions.value(QStringLiteral("profile"))
                  == QStringLiteral("high"),
              QStringLiteral("the High profile is x264's 'high' (%1)")
                  .arg(model.plan().config.encOptions.value(QStringLiteral("profile"))));
        check(model.plan().config.encOptions.value(QStringLiteral("level"))
                  == QStringLiteral("41"),
              QStringLiteral("level 4.1 is x264's idc string '41' (%1)")
                  .arg(model.plan().config.encOptions.value(QStringLiteral("level"))));
        check(model.plan().config.profile == 100 && model.plan().config.level == 41,
              QStringLiteral("and the stream description carries both"));

        model.setKeyframeInterval(48);
        check(model.plan().config.gopSize == 48,
              QStringLiteral("the keyframe interval reaches the plan (%1)")
                  .arg(model.plan().config.gopSize));
        check(model.spec().request.keyframeInterval == 48,
              QStringLiteral("and the request carries it"));

        model.setColorSpace(1);
        model.setColorRange(2);
        check(model.plan().config.colorSpace == 1 && model.plan().config.colorRange == 2,
              QStringLiteral("the colour description reaches the plan"));

        // A codec change invalidates the codec-specific answers: the rows hide
        // and the request must not carry a value the new encoder ignores.
        model.setDestinationId(QStringLiteral("obs.overlay"));
        check(model.plan().ok(), QStringLiteral("the WebM plan is valid (%1)")
                                     .arg(model.plan().error));
        check(!model.videoProfileVisible() && !model.videoLevelVisible(),
              QStringLiteral("a VP9 export hides the profile and level rows"));
        check(!model.colorDescriptionVisible(), QStringLiteral("and the colour rows"));
        check(model.videoProfile() == 0 && model.videoLevel() == 0,
              QStringLiteral("and the stale profile/level values are cleared"));
        check(model.colorSpace() == 0 && model.colorRange() == 0,
              QStringLiteral("and the stale colour values"));
        check(model.keyframeVisible(), QStringLiteral("the keyframe interval stays (every encoder has one)"));
        check(model.twoPassVisible(), QStringLiteral("and two-pass is still offered for libvpx"));

        model.setDestinationId(QStringLiteral("twitch.emote"));
        check(!model.rateControlVisible() && !model.keyframeVisible()
                  && !model.twoPassVisible(),
              QStringLiteral("a GIF hides every codec-advanced row"));

        // An animated image is intra-only: every frame is a keyframe, so the
        // interval row would be a control with nothing to control.
        model.setDestinationId(QStringLiteral("generic.animation"));
        check(model.plan().ok(), QStringLiteral("the animated-image plan is valid (%1)")
                                     .arg(model.plan().error));
        check(!model.keyframeVisible(),
              QStringLiteral("an intra-only codec (%1) hides the keyframe row")
                  .arg(model.plan().config.codec));
        check(!model.videoProfileVisible() && !model.colorDescriptionVisible(),
              QStringLiteral("and the profile/colour rows"));
    }
    {
        // The planner's own guard: an API caller can hand a stale profile to a
        // codec that does not write one. It must SAY so, not silently drop it.
        ctrl::exporting::ExportSpec spec;
        spec.target.id = QStringLiteral("obs.overlay");
        spec.request.exportableAudioTracks = 0;
        spec.request.selection = ctrl::FrameSelection::fromRange(0, 5);
        spec.request.requestedSize = QSize(320, 240);
        spec.request.fps = 24;
        spec.request.sourceSize = QSize(320, 240);
        spec.request.sourceFps = 24;
        spec.request.videoProfile = 100;
        spec.request.videoLevel = 41;
        spec.request.colorSpace = 1;
        spec.request.colorRange = 2;
        ctrl::exporting::ProjectFacts facts;
        facts.imageSize = QSize(320, 240);
        facts.fps = 24;
        facts.frameRange = util::Range(0, 5);
        const ctrl::ExportPlan plan = ctrl::exporting::ExportPlanner::planFor(facts, &spec);
        check(plan.ok(), QStringLiteral("the stale-control plan still exports (%1)")
                             .arg(plan.error));
        const QString notes = plan.notes.join(QLatin1Char(' '));
        check(notes.contains(QStringLiteral("profile was not applied")),
              QStringLiteral("the dropped profile is stated (%1)").arg(notes));
        check(notes.contains(QStringLiteral("level was not applied")),
              QStringLiteral("the dropped level too"));
        check(notes.contains(QStringLiteral("Colour space and range were not applied")),
              QStringLiteral("and the dropped colour description"));
        check(!plan.config.encOptions.contains(QStringLiteral("profile")),
              QStringLiteral("nothing was written into the VP9 options"));
    }

}

void TestExportForm::preferences() {
    // =====================================================================
    // 7. The preferences round-trip (and the legacy quality order).
    // =====================================================================
    {
        QTemporaryDir iniDir;
        QSettings settings(iniDir.path() + QStringLiteral("/probe.ini"),
                           QSettings::IniFormat);
        settings.setValue(QStringLiteral("export_destination"), QStringLiteral("telegram.sticker"));
        settings.setValue(QStringLiteral("export_quality_bucket"), 2); // legacy "Best"
        settings.setValue(QStringLiteral("export_allow_audio"), false);
        settings.setValue(QStringLiteral("export_audio_sample_rate"), 44100);
        settings.setValue(QStringLiteral("export_audio_channels"), 1);
        gui::ExportFormModel::Init init;
        gui::ExportFormModel::loadPreferences(&init, QSize(640, 480), 30, 0, 99, 7, 3,
                                              QStringLiteral("cat.anie"), QStringLiteral("cat"),
                                              settings);
        check(init.destinationId == QStringLiteral("telegram.sticker"),
              QStringLiteral("the remembered destination is restored"));
        check(init.qualityIndex == 2,
              QStringLiteral("legacy 'Best' (2) maps to the new combo's Best (%1)")
                  .arg(init.qualityIndex));
        check(!init.includeSound, QStringLiteral("the remembered mute is restored"));
        check(init.nativeSize == QSize(640, 480) && init.nativeFps == 30,
              QStringLiteral("the project facts are filled"));
        check(init.audioSampleRateOverride == 44100 && init.audioChannelsOverride == 1,
              QStringLiteral("the remembered audio layout is restored"));

        gui::ExportFormModel model(initFor(iniDir.path()));
        model.setDestinationId(QStringLiteral("telegram.sticker"));
        model.setQualityIndex(1); // Smaller file
        model.setAudioSampleRateOverride(48000);
        model.setAudioChannelsOverride(1);
        model.savePreferences(settings, QStringLiteral("cat"));
        check(settings.value(QStringLiteral("export_quality_bucket")).toInt() == 0,
              QStringLiteral("saving writes the LEGACY order back (Smaller = 0)"));
        check(settings.value(QStringLiteral("export_destination")).toString()
                  == QStringLiteral("telegram.sticker"),
              QStringLiteral("and the destination"));
        check(settings.value(QStringLiteral("export_audio_sample_rate")).toInt() == 48000
                  && settings.value(QStringLiteral("export_audio_channels")).toInt() == 1,
              QStringLiteral("and the audio layout"));
    }

}

void TestExportForm::specAgreement() {
    // =====================================================================
    // 8. The plan and the spec agree, which is what the job executes.
    // =====================================================================
    {
        gui::ExportFormModel model(initFor(dir));
        model.setDestinationId(QStringLiteral("generic.sequence"));
        const ctrl::exporting::ExportSpec spec = model.buildSpec();
        check(spec.target.id == QStringLiteral("generic.sequence"),
              QStringLiteral("the spec carries the destination row"));
        check(spec.output.path == dir, QStringLiteral("a sequence's spec path is the directory"));
        check(!spec.output.imageStem.isEmpty(), QStringLiteral("and the stem is the typed name"));
        check(spec.request.selection.total() == 6,
              QStringLiteral("the spec carries every selected frame (%1)")
                  .arg(spec.request.selection.total()));
        check(spec.request.requestedSize == QSize(model.width(), model.height()),
              QStringLiteral("the spec carries the requested size"));
        check(spec.request.mute == !model.includeSound(), QStringLiteral("and the mute answer"));
        check(spec.quality == model.qualityBucket(), QStringLiteral("and the quality bucket"));
    }

}

void TestExportForm::fileNameAndCollision() {
    // =====================================================================
    // 9. The file name is a file name, and a taken name is a stated choice.
    // =====================================================================
    {
        gui::ExportFormModel model(initFor(dir));
        model.setDestinationId(QStringLiteral("generic.video"));

        const auto refused = [&](const QString& aName) {
            model.setOutputName(aName);
            const auto* issue = issueFor(model, QStringLiteral("output.name"));
            return issue && issue->severity == ctrl::exporting::ValidationSeverity::Error
                   && !model.canExport();
        };
        check(refused(QStringLiteral("a/b")), QStringLiteral("a path separator is refused"));
        check(refused(QStringLiteral("a\\b")), QStringLiteral("a backslash is refused"));
        check(refused(QStringLiteral("a:b")), QStringLiteral("a Windows-invalid character is refused"));
        check(refused(QStringLiteral("a*b")), QStringLiteral("and every one of the set"));
        check(refused(QStringLiteral(".")), QStringLiteral("'.' is refused"));
        check(refused(QStringLiteral("..")), QStringLiteral("'..' is refused"));
        check(refused(QStringLiteral("trailing.")), QStringLiteral("a trailing period is refused"));
        check(refused(QStringLiteral("trailing ")), QStringLiteral("a trailing space is refused"));
        check(refused(QStringLiteral("CON")), QStringLiteral("a reserved device name is refused"));
        check(refused(QStringLiteral("con.txt")), QStringLiteral("a reserved name with an extension is refused"));
        check(refused(QString(QStringLiteral("bell")) + QChar(0x07)),
              QStringLiteral("a control character is refused"));
        check(refused(QString(300, QLatin1Char('a'))), QStringLiteral("an over-long name is refused"));
        check(!refused(QStringLiteral("Ünïcode name")),
              QStringLiteral("ordinary Unicode and spaces are accepted"));

        // A foreign media suffix is part of the stem and produces a double
        // extension; that is stated, not refused, and not silently rewritten.
        model.setOutputName(QStringLiteral("probe.mov"));
        const auto* foreign = issueFor(model, QStringLiteral("output.name"));
        check(foreign
                  && foreign->severity == ctrl::exporting::ValidationSeverity::Warning
                  && foreign->message.contains(QStringLiteral("probe.mov.mp4")),
              QStringLiteral("a foreign media suffix is warned about (%1)")
                  .arg(foreign ? foreign->message : QStringLiteral("no issue")));
        check(model.canExport(), QStringLiteral("and the warning does not block the export"));
        check(model.validationWarnings().join(QLatin1Char(' ')).contains(
                  QStringLiteral("probe.mov.mp4")),
              QStringLiteral("the warning is visible in the summary's warning list"));
        check(model.issues()->warningFor(QStringLiteral("output.name")).contains(
                  QStringLiteral("probe.mov.mp4")),
              QStringLiteral("and beside the name field"));
        model.setOutputName(QStringLiteral("probe.v2"));
        check(issueFor(model, QStringLiteral("output.name")) == nullptr,
              QStringLiteral("'v2' is part of the name, not a media extension"));

        // The name is free again: no policy is needed and the summary is silent.
        model.setOutputName(QStringLiteral("collision-probe"));
        check(!model.outputCollision(), QStringLiteral("a free name reports no collision"));
        check(model.overwriteText().isEmpty(), QStringLiteral("and the summary says nothing about overwriting"));
        check(!model.needsOverwriteConfirmation(), QStringLiteral("and nothing is confirmed"));

        const QString target = model.outputPath();
        {
            QFile file(target);
            check(file.open(QIODevice::WriteOnly), QStringLiteral("a pre-existing export is created"));
            file.write("old");
            file.close();
        }
        model.refresh();
        check(model.outputCollision(),
              QStringLiteral("the taken name is detected (%1)").arg(model.outputCollisionPath()));
        check(model.overwriteMode() == QStringLiteral("ask"), QStringLiteral("Ask is the default policy"));
        check(model.needsOverwriteConfirmation(), QStringLiteral("Ask + a collision asks before starting"));
        check(model.overwriteText().contains(QFileInfo(target).fileName())
                  && model.overwriteText().contains(QStringLiteral("asked")),
              QStringLiteral("the summary states the question (%1)").arg(model.overwriteText()));
        check(model.overwriteQuestion().contains(QStringLiteral("Replace it")),
              QStringLiteral("the confirmation asks its own question (%1)")
                  .arg(model.overwriteQuestion()));

        model.setOverwriteMode(QStringLiteral("keepBoth"));
        check(!model.needsOverwriteConfirmation(), QStringLiteral("Keep both needs no confirmation"));
        check(model.overwriteText().contains(QStringLiteral(" (2)")),
              QStringLiteral("the summary names the new file (%1)").arg(model.overwriteText()));
        check(model.buildSpec().output.overwrite
                  == ctrl::exporting::OverwritePolicy::KeepBoth,
              QStringLiteral("the spec carries Keep both"));

        model.setOverwriteMode(QStringLiteral("replace"));
        check(model.overwriteText().contains(QStringLiteral("will be replaced")),
              QStringLiteral("Replace states the consequence (%1)").arg(model.overwriteText()));
        check(model.buildSpec().output.overwrite
                  == ctrl::exporting::OverwritePolicy::Replace,
              QStringLiteral("the spec carries Replace"));
        check(!model.needsOverwriteConfirmation(), QStringLiteral("Replace needs no confirmation"));

        QFile::remove(target);
        model.refresh();
        check(!model.outputCollision() && model.overwriteText().isEmpty(),
              QStringLiteral("removing the file clears the collision and its sentence"));
    }
    {
        // A sequence's collision is the SET, not frame 1: any matching numbered
        // frame makes the whole folder collide, exactly as the transaction decides.
        gui::ExportFormModel model(initFor(dir));
        model.setDestinationId(QStringLiteral("generic.sequence"));
        model.setOutputName(QStringLiteral("seqprobe"));
        model.setSequenceStart(1);
        model.setSequenceDigits(4);
        const QString frame = QDir(dir).filePath(QStringLiteral("seqprobe0003.png"));
        {
            QFile file(frame);
            check(file.open(QIODevice::WriteOnly), QStringLiteral("an existing numbered frame is created"));
            file.close();
        }
        model.refresh();
        check(model.outputCollision(), QStringLiteral("a numbered frame later in the set is a collision"));
        check(model.overwriteText().contains(QStringLiteral("Numbered frames")),
              QStringLiteral("the sequence sentence is about the set (%1)").arg(model.overwriteText()));
        model.setOverwriteMode(QStringLiteral("keepBoth"));
        check(model.overwriteText().contains(QStringLiteral(" (2)")),
              QStringLiteral("Keep both names the new folder (%1)").arg(model.overwriteText()));
        QFile::remove(frame);
        model.refresh();
        check(!model.outputCollision(), QStringLiteral("removing the frame clears the collision"));

        // The numbering must fit its digits: the writer pads, never truncates.
        model.setSequenceStart(99);
        model.setSequenceDigits(2);
        check(issueFor(model, QStringLiteral("advanced.sequence")) != nullptr,
              QStringLiteral("a start number that outgrows the digits is refused"));
        model.setSequenceDigits(3);
        check(issueFor(model, QStringLiteral("advanced.sequence")) == nullptr,
              QStringLiteral("and widening the digits fixes it"));
    }
    {
        // The policy is a preference: it survives a save/load cycle, and a
        // hand-edited unknown token falls back to Ask instead of round-tripping.
        QTemporaryDir iniDir;
        QSettings settings(iniDir.path() + QStringLiteral("/probe.ini"),
                           QSettings::IniFormat);
        gui::ExportFormModel model(initFor(iniDir.path()));
        model.setDestinationId(QStringLiteral("generic.video"));
        model.setOverwriteMode(QStringLiteral("keepBoth"));
        model.savePreferences(settings, QStringLiteral("cat"));
        gui::ExportFormModel::Init init;
        gui::ExportFormModel::loadPreferences(&init, QSize(640, 480), 30, 0, 9, 0, 0,
                                              QStringLiteral("cat.anie"), QStringLiteral("cat"),
                                              settings);
        check(init.overwriteMode == QStringLiteral("keepBoth"),
              QStringLiteral("the overwrite policy is remembered (%1)").arg(init.overwriteMode));

        settings.setValue(QStringLiteral("export_overwrite"), QStringLiteral("nonsense"));
        gui::ExportFormModel::Init unknown;
        gui::ExportFormModel::loadPreferences(&unknown, QSize(640, 480), 30, 0, 9, 0, 0,
                                              QStringLiteral("cat.anie"), QStringLiteral("cat"),
                                              settings);
        check(unknown.overwriteMode == QStringLiteral("ask"),
              QStringLiteral("an unknown stored policy falls back to Ask"));
    }

}

void TestExportForm::resultLines() {
    // =====================================================================
    // 10. The result page's two derived lines.
    // =====================================================================
    {
        bool over = false;
        const QString within = gui::exportCapText(4LL * 1024 * 1024, 5LL * 1024 * 1024, true,
                                                  QStringLiteral("Telegram"), &over);
        check(!over && within.contains(QStringLiteral("within"))
                  && within.contains(QStringLiteral("size cap")),
              QStringLiteral("a user-capped result reads within the cap (%1)").arg(within));

        const QString exceeded = gui::exportCapText(6LL * 1024 * 1024, 5LL * 1024 * 1024, false,
                                                    QStringLiteral("Telegram"), &over);
        check(over && exceeded.contains(QStringLiteral("over"))
                  && exceeded.contains(QStringLiteral("Telegram")),
              QStringLiteral("an over-cap result names the destination (%1)").arg(exceeded));

        check(gui::exportCapText(1000, 0, false, QStringLiteral("Telegram"), nullptr).isEmpty(),
              QStringLiteral("no limit means no cap line"));
        check(gui::exportFitText(1, 5LL * 1024 * 1024).isEmpty(),
              QStringLiteral("one fit attempt is not a line of its own"));
        check(gui::exportFitText(3, 5LL * 1024 * 1024).contains(QStringLiteral("3")),
              QStringLiteral("a multi-attempt fit states its count (%1)")
                  .arg(gui::exportFitText(3, 5LL * 1024 * 1024)));
        check(gui::exportFitText(3, 0).isEmpty(), QStringLiteral("an uncapped export never says 'fitted'"));
        // The result page's winning-attempt report names every fact the fit can
        // change, not only an attempt count.
        const QString report = gui::exportFitReport(
            true, 3, 120000, 200000, true, QStringLiteral("Telegram"),
            QSize(512, 384), 24, 90, 3.75, QStringLiteral("CRF 28"),
            QStringList{QStringLiteral("quality"), QStringLiteral("scale")});
        check(report.contains(QStringLiteral("117 KB")) || report.contains(QStringLiteral("120")),
              QStringLiteral("the fit report states final bytes (%1)").arg(report));
        check(report.contains(QStringLiteral("195 KB"))
                  && report.contains(QStringLiteral("Telegram limit")),
              QStringLiteral("and the limit it fitted under (%1)").arg(report));
        check(report.contains(QStringLiteral("512 × 384"))
                  && report.contains(QStringLiteral("24 fps"))
                  && report.contains(QStringLiteral("90 frames"))
                  && report.contains(QStringLiteral("3.8 s")),
              QStringLiteral("and resolution, fps, frames and duration (%1)").arg(report));
        check(report.contains(QStringLiteral("CRF 28"))
                  && report.contains(QStringLiteral("3 attempt"))
                  && report.contains(QStringLiteral("changed: quality, resolution")),
              QStringLiteral("and quality, attempts and changed levers (%1)").arg(report));
        check(gui::exportFitReport(false, 1, 1000, 0, false, QString(), QSize(10, 10), 24, 1,
                                   1.0 / 24.0, QString(), QStringList())
                  .isEmpty(),
              QStringLiteral("an uncapped single attempt has no fit report"));

        // A one-frame 24 fps clip is 0.04 s: one decimal would print "0.0 s".
        gui::ExportFormModel::Init oneFrame = initFor(dir);
        oneFrame.ranges = {ctrl::FrameRange{0, 0}};
        gui::ExportFormModel shortClip(oneFrame);
        shortClip.setDestinationId(QStringLiteral("generic.video"));
        check(shortClip.summaryLine().contains(QStringLiteral("<0.1 s")),
              QStringLiteral("a sub-tenth-second clip is not rounded to '0.0 s' (%1)")
                  .arg(shortClip.summaryLine()));
    }

}

void TestExportForm::advancedOnFixedDestination() {
    // A FIXED destination's Advanced controls are not decoration. The codec's
    // own number reaches the plan, and a codec with no CRF uses the bitrate (and
    // then the summary can state an estimated size). Before the planner fix both
    // fields were visible and silently dropped for every named destination.
    {
        gui::ExportFormModel model(initFor(dir));
        model.setDestinationId(QStringLiteral("generic.video"));
        check(model.qualityOverrideVisible(),
              QStringLiteral("a fixed destination with a CRF codec offers the knob"));
        if (model.qualityOverrideVisible()) {
            const int value = model.qualityOverrideMinimum();
            model.setQualityOverride(value);
            check(model.plan().config.encOptions.value(QStringLiteral("crf"))
                      == QString::number(value),
                  QStringLiteral("and the plan carries the value"));
        }
    }
    {
        // A fixed destination driven by a target rate: the estimate must use the
        // REAL duration (the old form rounded a 0.25 s clip to 0 s -> "0 KB").
        // It must also come from the MODE the plan is in: an intra-only encoder
        // no longer even offers the rate, because writing one changed nothing
        // and the projection then stated a size for a file the encoder made from
        // a quality setting.
        gui::ExportFormModel model(initFor(dir));
        model.setDestinationId(QStringLiteral("generic.video"));
        model.setRateControlIndex(1);
        check(model.bitrateVisible(), QStringLiteral("a fixed H.264 destination offers the rate in bitrate mode"));
        model.setBitrateKbps(1200);
        check(model.plan().bitrateMode && model.plan().config.bitrate == 1200 * 1000,
              QStringLiteral("the Advanced bitrate reaches the plan (%1)")
                  .arg(model.plan().config.bitrate));
        check(model.summaryLine().contains(QStringLiteral("estimated"))
                  && !model.summaryLine().contains(QStringLiteral("0 KB estimated")),
              QStringLiteral("and the summary states the estimate, not 0 KB (%1)")
                  .arg(model.summaryLine()));
        // The same destination with an INTRA-ONLY codec: no rate row, and no
        // invented estimate.
        model.setDestinationId(QStringLiteral("discord.sticker"));
        check(!model.bitrateVisible(), QStringLiteral("an APNG video offers no bitrate"));
        check(model.plan().config.bitrate == 0, QStringLiteral("and the plan carries none"));
        check(!model.summaryLine().contains(QStringLiteral("estimated")),
              QStringLiteral("so no estimate is projected (%1)").arg(model.summaryLine()));
    }

}

void TestExportForm::presets() {
    // ---- presets -----------------------------------------------------------
    // The model is the store: save the DELIVERABLE, change a row, re-apply it,
    // and prove the modified state and the on-disk store are honest. A second
    // model with the same destination must see the same presets (QSettings),
    // and deleting one must be visible to a third.
    {
        gui::ExportFormModel::Init presetInit = initFor(dir);
        presetInit.destinationId = QStringLiteral("generic.video");
        gui::ExportFormModel model(presetInit);
        model.setFps(30);
        model.setSizeCapMB(3.0);
        check(model.presetNames().isEmpty(), QStringLiteral("a new destination starts with no presets"));
        check(model.savePreset(QStringLiteral("High quality")),
              QStringLiteral("a preset saves (%1)").arg(model.presetError()));
        check(model.presetNames() == QStringList{QStringLiteral("High quality")},
              QStringLiteral("and appears in the list (%1)")
                  .arg(model.presetNames().join(QStringLiteral(", "))));
        check(model.presetName() == QStringLiteral("High quality") && !model.presetModified(),
              QStringLiteral("the saved preset is selected and unmodified"));

        model.setFps(12);
        check(model.presetModified(), QStringLiteral("changing a row marks the preset modified"));
        check(model.applyPreset(QStringLiteral("High quality")),
              QStringLiteral("the preset applies"));
        check(model.fps() == 30 && qFuzzyCompare(model.sizeCapMB(), 3.0),
              QStringLiteral("and restores its values (fps %1, cap %2)")
                  .arg(model.fps()).arg(model.sizeCapMB()));
        check(!model.presetModified(), QStringLiteral("and reads as unmodified again"));

        check(!model.savePreset(QStringLiteral("  ")) && !model.presetError().isEmpty(),
              QStringLiteral("an empty name is refused with a sentence"));
        check(!model.savePreset(QStringLiteral("high QUALITY"))
                  && !model.presetError().isEmpty(),
              QStringLiteral("a duplicate name (any case) is refused"));
        // The save dialog pre-fills the selected preset's name; Save must update
        // it rather than refusing its own name.
        model.setFps(12);
        check(model.presetModified(), QStringLiteral("the edit marks the selected preset modified"));
        check(model.savePreset(QStringLiteral("High quality")),
              QStringLiteral("saving under the selected name updates it (%1)")
                  .arg(model.presetError()));
        check(!model.presetModified(), QStringLiteral("the update clears the modified state"));
        check(model.applyPreset(QStringLiteral("High quality")) && model.fps() == 12,
              QStringLiteral("and the preset now carries the updated value"));
        model.setFps(15);
        check(model.savePreset(QStringLiteral("Half rate")),
              QStringLiteral("a second preset saves (%1)").arg(model.presetError()));

        {
            gui::ExportFormModel::Init again = initFor(dir);
            again.destinationId = QStringLiteral("generic.video");
            gui::ExportFormModel second(again);
            check(second.presetNames().size() == 2,
                  QStringLiteral("a new model sees the stored presets (%1)")
                      .arg(second.presetNames().size()));
            check(second.applyPreset(QStringLiteral("High quality"))
                      && second.fps() == 12,
                  QStringLiteral("and applies a stored preset's values"));
            second.deletePreset(QStringLiteral("High quality"));
            check(!second.presetNames().contains(QStringLiteral("High quality")),
                  QStringLiteral("deleting removes it from the list"));
        }
        {
            gui::ExportFormModel::Init thirdInit = initFor(dir);
            thirdInit.destinationId = QStringLiteral("generic.video");
            gui::ExportFormModel third(thirdInit);
            check(!third.presetNames().contains(QStringLiteral("High quality"))
                      && third.presetNames().contains(QStringLiteral("Half rate")),
                  QStringLiteral("a later model sees the deletion, and the other preset survives"));
            check(!third.applyPreset(QStringLiteral("Missing")),
                  QStringLiteral("applying a name that is not there is refused"));
        }

        // ---- portable preset files ----------------------------------------
        // The same record as a file (AME's .epr, HandBrake's exported JSON): an
        // envelope names its format, version and destination; the settings are
        // the preset object itself.
        gui::ExportFormModel portable(presetInit);
        portable.setFps(30);
        check(portable.savePreset(QStringLiteral("Portable")),
              QStringLiteral("the portable preset saves (%1)").arg(portable.presetError()));
        const QString presetFile = dir + QStringLiteral("/portable.json");
        check(portable.exportPresetToPath(QStringLiteral("Portable"), presetFile),
              QStringLiteral("the preset exports to a file (%1)").arg(portable.presetError()));
        QFile exported(presetFile);
        check(exported.open(QIODevice::ReadOnly), QStringLiteral("the exported file opens"));
        const QJsonObject envelope = QJsonDocument::fromJson(exported.readAll()).object();
        check(envelope.value(QStringLiteral("format")).toString()
                  == QStringLiteral("animeeffects-export-preset"),
              QStringLiteral("the file names its format"));
        check(envelope.value(QStringLiteral("destination")).toString()
                  == QStringLiteral("generic.video"),
              QStringLiteral("and its destination"));
        check(envelope.value(QStringLiteral("name")).toString()
                  == QStringLiteral("Portable"),
              QStringLiteral("and its name"));
        check(envelope.value(QStringLiteral("settings")).toObject()
                      .value(QStringLiteral("fps")).toInt()
                  == 30,
              QStringLiteral("and the saved fields"));

        portable.deletePreset(QStringLiteral("Portable"));
        check(portable.importPresetFromPath(presetFile),
              QStringLiteral("the file imports (%1)").arg(portable.presetError()));
        check(portable.presetNames().contains(QStringLiteral("Portable"))
                  && portable.applyPreset(QStringLiteral("Portable"))
                  && portable.fps() == 30,
              QStringLiteral("the imported preset is selected and applies its values"));
        check(portable.importPresetFromPath(presetFile),
              QStringLiteral("importing the same file again is allowed"));
        check(portable.presetNames().contains(QStringLiteral("Portable (2)")),
              QStringLiteral("a duplicate name is numbered instead of overwriting (%1)")
                  .arg(portable.presetNames().join(QStringLiteral(", "))));

        QJsonObject foreign = envelope;
        foreign.insert(QStringLiteral("destination"), QStringLiteral("telegram.sticker"));
        const QString foreignFile = dir + QStringLiteral("/foreign.json");
        QFile foreignOut(foreignFile);
        check(foreignOut.open(QIODevice::WriteOnly), QStringLiteral("the foreign file is written"));
        foreignOut.write(QJsonDocument(foreign).toJson());
        foreignOut.close();
        check(!portable.importPresetFromPath(foreignFile)
                  && !portable.presetError().isEmpty(),
              QStringLiteral("a preset for another destination is refused (%1)")
                  .arg(portable.presetError()));

        const QString badFile = dir + QStringLiteral("/bad.json");
        QFile badOut(badFile);
        check(badOut.open(QIODevice::WriteOnly), QStringLiteral("the malformed file is written"));
        badOut.write("not a preset");
        badOut.close();
        check(!portable.importPresetFromPath(badFile), QStringLiteral("a file that is not a preset is refused"));
        check(!portable.exportPresetToPath(QStringLiteral("Missing"), presetFile),
              QStringLiteral("exporting a name that is not saved is refused"));
    }

}


void TestExportForm::productQualityFitAndLoop() {
    // =====================================================================
    // 11. Product contract: primary quality/rate controls, explicit fit
    //     levers with up-front consequences, and animated-format loop rows.
    // =====================================================================
    {
        // Video: Quality/CRF and Target bitrate are primary controls, and the
        // resolved knob is stated without opening Advanced.
        gui::ExportFormModel model(initFor(dir));
        model.setDestinationId(QStringLiteral("generic.video"));
        check(model.plan().ok(), QStringLiteral("generic.video plans (%1)").arg(model.plan().error));
        check(model.rateControlVisible(), QStringLiteral("video offers a rate-control mode"));
        check(model.qualityOverrideVisible(), QStringLiteral("Quality mode offers the codec knob"));
        check(model.qualityOverrideLabel() == QStringLiteral("CRF"),
              QStringLiteral("H.264's quality knob is named CRF (%1)").arg(model.qualityOverrideLabel()));
        check(!model.bitrateVisible(), QStringLiteral("Quality mode hides the target bitrate field"));
        check(model.qualityValueText().contains(QStringLiteral("CRF")),
              QStringLiteral("the base summary names the resolved CRF (%1)").arg(model.qualityValueText()));
        check(!model.imageQualityVisible(),
              QStringLiteral("a video export does not show the image-writer quality field"));
        check(!model.fitVisible(), QStringLiteral("an uncapped destination shows no fit controls"));
        check(!model.loopVisible(), QStringLiteral("a video has no loop control"));

        model.setRateControlIndex(1);
        check(model.bitrateVisible() && !model.qualityOverrideVisible(),
              QStringLiteral("Target bitrate mode swaps CRF for the kbps field"));
        model.setBitrateKbps(4000);
        check(model.qualityValueText().contains(QStringLiteral("kbps")),
              QStringLiteral("the base summary states the target bitrate (%1)").arg(model.qualityValueText()));
        check(model.spec().request.rateControl == 1 && model.spec().request.videoBitrateKbps == 4000,
              QStringLiteral("the selected rate mode reaches the request"));

        // A destination fps cap changes the effective plan, never the user's
        // requested fps (so leaving it cannot persist a lowered rate).
        gui::ExportFormModel capped(initFor(dir));
        capped.setDestinationId(QStringLiteral("telegram.sticker"));
        capped.setFps(60);
        check(capped.plan().ok(), QStringLiteral("telegram.sticker plans at 60 fps (%1)")
                                      .arg(capped.plan().error));
        check(capped.fps() == 60, QStringLiteral("the form keeps the requested 60 fps"));
        check(capped.plan().fps == 30, QStringLiteral("the plan uses the destination's 30 fps cap"));
        check(capped.fpsCapText().contains(QStringLiteral("30")),
              QStringLiteral("the base view states the effective capped fps (%1)").arg(capped.fpsCapText()));
        check(capped.spec().request.fps == 60, QStringLiteral("the request keeps the user's rate"));
        capped.setDestinationId(QStringLiteral("generic.video"));
        check(capped.plan().fps == 60 && capped.fps() == 60,
              QStringLiteral("removing the cap restores the user's 60 fps (%1)").arg(capped.plan().fps));
    }
    {
        // JPEG still: its quality field is primary and reaches the writer,
        // while the destination's published byte cap exposes explicit fit levers.
        gui::ExportFormModel::Init igInit = initFor(dir);
        igInit.nativeSize = QSize(1000, 1000);
        gui::ExportFormModel model(igInit);
        model.setDestinationId(QStringLiteral("still.instagram.feed"));
        check(model.plan().ok(), QStringLiteral("Instagram photo plans (%1)").arg(model.plan().error));
        check(model.imageQualityVisible(), QStringLiteral("a JPEG still offers the image-writer quality field"));
        check(model.imageQualityLabel() == QStringLiteral("JPEG quality"),
              QStringLiteral("the field names the format's quality (%1)").arg(model.imageQualityLabel()));
        check(!model.qualityVisible(), QStringLiteral("a still has no video quality bucket"));
        model.setImageQuality(64);
        check(model.spec().output.imageQuality == 64,
              QStringLiteral("the image quality reaches the writer spec (%1)").arg(model.spec().output.imageQuality));
        check(model.qualityValueText().contains(QStringLiteral("JPEG quality 64")),
              QStringLiteral("the summary states the writer quality (%1)").arg(model.qualityValueText()));
        check(model.fitVisible(), QStringLiteral("the destination's 8 MB cap exposes the fit row"));
        check(model.fitLimitText() == QStringLiteral("8 MB"),
              QStringLiteral("the destination byte limit is stated up front (%1)").arg(model.fitLimitText()));
        check(model.fitQualityAvailable() && model.fitQuality(),
              QStringLiteral("JPEG has a quality lever and fitting may use it by default"));
        check(!model.fitScale() && !model.fitFrames(),
              QStringLiteral("scale and frame levers are off by default"));
        model.setFitScale(true);
        check(model.spec().fitScale && model.fitConsequenceText().contains(QStringLiteral("Reduce resolution")),
              QStringLiteral("enabling scale states its consequence (%1)").arg(model.fitConsequenceText()));
        model.setFitFrames(true);
        check(model.spec().fitFrames && model.fitConsequenceText().contains(QStringLiteral("Drop frames")),
              QStringLiteral("enabling frames states its consequence (%1)").arg(model.fitConsequenceText()));
        model.setFitUnderLimit(false);
        check(!model.spec().fitUnderLimit && model.fitConsequenceText().isEmpty(),
              QStringLiteral("turning fit off drops the lever consequence text"));
        check(model.summaryCapLine().contains(QStringLiteral("fitting is off")),
              QStringLiteral("the summary states the limit is not enforced (%1)").arg(model.summaryCapLine()));
    }
    {
        // PNG still and PNG sequence are lossless: no inert quality field, an
        // explicit note, and fit cannot silently use a quality lever.
        gui::ExportFormModel still(initFor(dir));
        still.setDestinationId(QStringLiteral("still.pixiv.illustration"));
        check(still.plan().ok(), QStringLiteral("PNG still plans (%1)").arg(still.plan().error));
        check(!still.imageQualityVisible(), QStringLiteral("PNG ignores image quality so the field is hidden"));
        check(still.qualityValueText().contains(QStringLiteral("lossless")),
              QStringLiteral("the base view states PNG is lossless (%1)").arg(still.qualityValueText()));
        check(still.qualityNoteText().isEmpty(),
              QStringLiteral("the lossless fact is stated once, not duplicated"));

        gui::ExportFormModel seq(initFor(dir));
        seq.setDestinationId(QStringLiteral("generic.sequence"));
        seq.setSizeCapMB(0.001); // ~1 KB, enough to expose the fit contract
        check(seq.plan().ok(), QStringLiteral("PNG sequence plans (%1)").arg(seq.plan().error));
        check(!seq.imageQualityVisible(), QStringLiteral("a PNG sequence has no image quality field"));
        check(seq.fitVisible(), QStringLiteral("a user byte cap exposes the fit row on a sequence"));
        check(!seq.fitQualityAvailable(),
              QStringLiteral("PNG has no quality lever; fitQualityAvailable is false"));
        check(seq.fitConsequenceText().contains(QStringLiteral("lossless")),
              QStringLiteral("the base view says why fitting needs explicit levers (%1)")
                  .arg(seq.fitConsequenceText()));
        seq.setFitScale(true);
        check(seq.fitConsequenceText().contains(QStringLiteral("Reduce resolution")),
              QStringLiteral("scale consent states the output may shrink (%1)").arg(seq.fitConsequenceText()));
    }
    {
        // Animated image loop row: default-on formats expose an editable
        // enabled/count state, required rows lock their rule, and the resolved
        // loop count is in the plan and the base summary.
        gui::ExportFormModel webp(initFor(dir));
        webp.setDestinationId(QStringLiteral("generic.animation"));
        check(webp.plan().ok(), QStringLiteral("animated WebP plans (%1)").arg(webp.plan().error));
        check(webp.loopVisible() && !webp.loopLocked() && webp.loopCountEditable(),
              QStringLiteral("the WebP preset offers an editable loop row"));
        check(webp.loopEnabled() && webp.plan().loopCount == 0,
              QStringLiteral("the default-on loop resolves to 0 (forever)"));
        check(webp.summaryLoopLine().contains(QStringLiteral("Loops forever")),
              QStringLiteral("the summary states the loop (%1)").arg(webp.summaryLoopLine()));
        webp.setLoopForever(false);
        check(!webp.loopEnabled() && webp.plan().loopCount == -1 && webp.spec().request.loopCount == -1,
              QStringLiteral("unchecking Loop writes play-once (-1) to request and plan"));
        check(webp.summaryLoopLine().contains(QStringLiteral("Plays once")),
              QStringLiteral("the summary states play-once (%1)").arg(webp.summaryLoopLine()));
        webp.setLoopCount(3);
        check(webp.loopEnabled() && webp.plan().loopCount == 3 && webp.spec().request.loopCount == 3,
              QStringLiteral("a fixed loop count reaches request and plan"));
        check(webp.summaryLoopLine().contains(QStringLiteral("Loop count 3")),
              QStringLiteral("the summary states the fixed count (%1)").arg(webp.summaryLoopLine()));

        // LINE: APNG requires 1-4 loops; the range is editable and clamped by
        // the planner, never an inert status line.
        gui::ExportFormModel::Init lineInit = initFor(dir);
        lineInit.nativeSize = QSize(400, 400);
        gui::ExportFormModel line(lineInit);
        line.setDestinationId(QStringLiteral("line.sticker"));
        check(line.plan().ok(), QStringLiteral("LINE sticker plans (%1)").arg(line.plan().error));
        check(line.loopVisible() && line.loopLocked() && line.loopCountEditable(),
              QStringLiteral("LINE exposes the required finite loop range"));
        check(line.loopCountMinimum() == 1 && line.loopCountMaximum() == 4,
              QStringLiteral("LINE's range is 1..4 (%1..%2)")
                  .arg(line.loopCountMinimum()).arg(line.loopCountMaximum()));
        check(line.plan().loopCount == 4,
              QStringLiteral("LINE's default finite loop is the upper bound (%1)").arg(line.plan().loopCount));
        line.setLoopCount(2);
        check(line.plan().loopCount == 2 && line.spec().request.loopCount == 2,
              QStringLiteral("LINE accepts a count in its range"));
        line.setLoopCount(9);
        check(line.plan().loopCount == 4,
              QStringLiteral("LINE clamps a count above its range (%1)").arg(line.plan().loopCount));

        // KakaoTalk pins WebP to exactly four loops: shown, not editable.
        gui::ExportFormModel::Init kakaoInit = initFor(dir);
        kakaoInit.nativeSize = QSize(400, 400);
        gui::ExportFormModel kakao(kakaoInit);
        kakao.setDestinationId(QStringLiteral("kakaotalk.sticker"));
        check(kakao.plan().ok(), QStringLiteral("KakaoTalk sticker plans (%1)").arg(kakao.plan().error));
        check(kakao.loopVisible() && kakao.loopLocked() && !kakao.loopCountEditable(),
              QStringLiteral("KakaoTalk pins the loop count"));
        check(kakao.plan().loopCount == 4 && kakao.loopCount() == 4,
              QStringLiteral("KakaoTalk resolves four loops (%1)").arg(kakao.plan().loopCount));
        kakao.setLoopCount(2);
        check(kakao.plan().loopCount == 4, QStringLiteral("a pinned loop count cannot be changed"));
        check(kakao.loopStatusText().contains(QStringLiteral("4")),
              QStringLiteral("the status states the fixed count (%1)").arg(kakao.loopStatusText()));

        // WeChat is GIF-only and must loop forever when no finite bound exists.
        gui::ExportFormModel::Init wechatInit = initFor(dir);
        wechatInit.nativeSize = QSize(240, 240);
        gui::ExportFormModel wechat(wechatInit);
        wechat.setDestinationId(QStringLiteral("wechat.sticker"));
        check(wechat.plan().ok(), QStringLiteral("WeChat sticker plans (%1)").arg(wechat.plan().error));
        check(wechat.loopVisible() && wechat.loopLocked() && !wechat.loopCountEditable(),
              QStringLiteral("WeChat's required GIF loop is read-only"));
        check(wechat.plan().loopCount == 0 && wechat.summaryLoopLine().contains(QStringLiteral("Loops forever")),
              QStringLiteral("WeChat resolves forever (%1 / %2)")
                  .arg(wechat.plan().loopCount).arg(wechat.summaryLoopLine()));

        // A fixed destination cap is visible and blocks silent lossless fit.
        gui::ExportFormModel::Init discordInit = initFor(dir);
        discordInit.nativeSize = QSize(400, 400);
        gui::ExportFormModel discord(discordInit);
        discord.setDestinationId(QStringLiteral("discord.emoji"));
        check(discord.plan().ok(), QStringLiteral("Discord emoji plans (%1)").arg(discord.plan().error));
        check(discord.fitVisible() && discord.fitLimitText() == QStringLiteral("256 KB"),
              QStringLiteral("the destination's byte cap is visible (%1)").arg(discord.fitLimitText()));
        check(discord.fitQualityAvailable(),
              QStringLiteral("animated WebP has a quality lever so fitting is available"));
    }

    {
        // A format override replaces the destination's container, so the loop
        // contract follows the OVERRIDDEN target: an animated override offers
        // the loop row (not the saved destination's rule), and overriding a
        // required-loop GIF destination to MP4 hides it.
        gui::ExportFormModel model(initFor(dir));
        model.setDestinationId(QStringLiteral("generic.video"));
        const QVariantList formats = model.formatOptions();
        int webp = -1;
        for (int i = 0; i < formats.size(); ++i) {
            if (formats.at(i).toMap().value(QStringLiteral("id")).toString()
                == QStringLiteral("webp")) {
                webp = i;
            }
        }
        check(webp >= 0, QStringLiteral("Video offers WebP as a format override"));
        if (webp >= 0) {
            model.setFormatIndex(webp);
            check(model.plan().ok(), QStringLiteral("MP4->WebP overlay plans (%1)")
                                         .arg(model.plan().error));
            check(model.loopVisible() && !model.loopLocked() && model.loopCountEditable(),
                  QStringLiteral("the animated override offers an editable loop"));
            check(model.plan().loopCount == 0,
                  QStringLiteral("the default-on loop resolves to forever (%1)").arg(model.plan().loopCount));
            check(model.summaryLoopLine().contains(QStringLiteral("Loops forever"))
                      && !model.summaryLoopLine().contains(QStringLiteral("required")),
                  QStringLiteral("the summary states the override's loop, not a dest rule (%1)")
                      .arg(model.summaryLoopLine()));
            model.setLoopCount(3);
            check(model.plan().loopCount == 3,
                  QStringLiteral("a fixed count reaches the overridden plan (%1)").arg(model.plan().loopCount));
        }

        gui::ExportFormModel::Init wechatInit = initFor(dir);
        wechatInit.nativeSize = QSize(240, 240);
        gui::ExportFormModel wechat(wechatInit);
        wechat.setDestinationId(QStringLiteral("wechat.sticker"));
        check(wechat.loopVisible() && wechat.loopLocked(),
              QStringLiteral("WeChat's GIF loop is required before an override"));
        const QVariantList gifFormats = wechat.formatOptions();
        int mp4 = -1;
        for (int i = 0; i < gifFormats.size(); ++i) {
            if (gifFormats.at(i).toMap().value(QStringLiteral("id")).toString()
                == QStringLiteral("mp4")) {
                mp4 = i;
            }
        }
        check(mp4 >= 0, QStringLiteral("WeChat offers MP4 as a format override"));
        if (mp4 >= 0) {
            wechat.setFormatIndex(mp4);
            check(wechat.plan().ok(),
                  QStringLiteral("GIF->MP4 override plans (%1)").arg(wechat.plan().error));
            check(!wechat.loopVisible(),
                  QStringLiteral("MP4 has no loop field, so the unlocked override hides it"));
        }
    }
    {
        // The rate-control mode and its target rate survive a destination or
        // format switch (both are codec-independent); the new destination keeps
        // a VALID bitrate field instead of showing an empty one that blocks Export.
        gui::ExportFormModel model(initFor(dir));
        model.setDestinationId(QStringLiteral("generic.video"));
        model.setRateControlIndex(1);
        model.setBitrateKbps(4000);
        check(model.canExport(), QStringLiteral("bitrate mode exports with a rate"));
        model.setDestinationId(QStringLiteral("youtube.video"));
        check(model.rateControlIndex() == 1 && model.bitrateVisible()
                  && model.bitrateKbps() == 4000,
              QStringLiteral("a new destination keeps Target bitrate and its rate (%1/%2)")
                  .arg(model.rateControlIndex()).arg(model.bitrateKbps()));
        check(model.canExport(),
              QStringLiteral("and the new destination does not carry a bitrate-mode error (%1)")
                  .arg(model.firstIssueText()));

        const QVariantList formats = model.formatOptions();
        int webm = -1;
        for (int i = 0; i < formats.size(); ++i) {
            if (formats.at(i).toMap().value(QStringLiteral("id")).toString()
                == QStringLiteral("webm")) {
                webm = i;
            }
        }
        check(webm >= 0, QStringLiteral("Video offers WebM as an override"));
        if (webm >= 0) {
            model.setFormatIndex(webm);
            check(model.rateControlIndex() == 1 && model.bitrateVisible()
                      && model.bitrateKbps() == 4000,
                  QStringLiteral("a format override keeps Target bitrate and its rate (%1/%2)")
                      .arg(model.rateControlIndex()).arg(model.bitrateKbps()));
            check(model.canExport(),
                  QStringLiteral("and the overridden format exports without a new error (%1)")
                      .arg(model.firstIssueText()));
        }
    }
    {
        // WebP stills expose the WebP writer quality on the base view and the
        // fit loop treats imageQuality as its quality lever, just like JPEG.
        gui::ExportFormModel model(initFor(dir));
        model.setDestinationId(QStringLiteral("still.pixiv.illustration"));
        const QVariantList formats = model.formatOptions();
        int webp = -1;
        for (int i = 0; i < formats.size(); ++i) {
            if (formats.at(i).toMap().value(QStringLiteral("id")).toString()
                == QStringLiteral("image/webp")) {
                webp = i;
            }
        }
        check(webp >= 0, QStringLiteral("a PNG still offers WebP as a format override"));
        if (webp >= 0) {
            model.setFormatIndex(webp);
            check(model.plan().ok(), QStringLiteral("WebP still override plans (%1)")
                                         .arg(model.plan().error));
            check(model.imageQualityVisible()
                      && model.imageQualityLabel() == QStringLiteral("WebP quality"),
                  QStringLiteral("the WebP field is named WebP quality (%1)")
                      .arg(model.imageQualityLabel()));
            check(model.fitVisible() && model.fitQualityAvailable(),
                  QStringLiteral("the destination byte cap exposes the WebP quality fit lever"));
            model.setImageQuality(64);
            check(model.spec().output.imageQuality == 64,
                  QStringLiteral("WebP quality reaches the writer spec (%1)")
                      .arg(model.spec().output.imageQuality));
            check(model.qualityValueText().contains(QStringLiteral("WebP quality 64")),
                  QStringLiteral("the summary states WebP quality 64 (%1)")
                      .arg(model.qualityValueText()));
        }
    }
    {
        // A preset stores the codec choice and the loop/fit/image quality rows,
        // and applying it restores the codec on a named destination too.
        gui::ExportFormModel model(initFor(dir));
        model.setDestinationId(QStringLiteral("generic.video"));
        const QVariantList codecs = model.codecOptions();
        check(codecs.size() > 1,
              QStringLiteral("generic.video offers multiple codecs in this build (%1)")
                  .arg(codecs.size()));
        int chosenIndex = -1;
        if (codecs.size() > 1) {
            chosenIndex = model.codecIndex() == 0 ? 1 : 0;
            model.setCodecIndex(chosenIndex);
        }
        const QString chosenEncoder =
            codecs.isEmpty() ? QString()
                             : codecs.value(chosenIndex >= 0 ? chosenIndex : 0)
                                   .toMap().value(QStringLiteral("encoder")).toString();
        check(!chosenEncoder.isEmpty() && model.spec().request.codec == chosenEncoder,
              QStringLiteral("the chosen codec reaches the spec (%1)")
                  .arg(model.spec().request.codec));
        model.setLoopCount(2); // generic.video hides loop but stores the pref-like value
        model.setImageQuality(71);
        model.setFitScale(true);
        check(model.savePreset(QStringLiteral("Codec choice")),
              QStringLiteral("the preset with a codec choice saves (%1)").arg(model.presetError()));
        if (codecs.size() > 1 && chosenIndex >= 0) {
            const int other = chosenIndex == 0 ? 1 : 0;
            model.setCodecIndex(other);
            check(model.presetModified(),
                  QStringLiteral("changing only the codec marks the preset modified"));
            check(model.applyPreset(QStringLiteral("Codec choice")),
                  QStringLiteral("the preset re-applies (%1)").arg(model.presetError()));
            check(model.spec().request.codec == chosenEncoder
                      && model.codecIndex() == chosenIndex,
                  QStringLiteral("restoring the preset restores the codec choice (%1, index %2)")
                      .arg(model.spec().request.codec).arg(model.codecIndex()));
        }
        check(model.imageQuality() == 71 && model.fitScale(),
              QStringLiteral("the preset restored imageQuality and fit levers (%1, %2)")
                  .arg(model.imageQuality()).arg(model.fitScale()));
        model.deletePreset(QStringLiteral("Codec choice"));
    }

    // Preferences and named presets carry every new setting rather than
    // resetting them on reopen.
    {
        QSettings settings;
        settings.clear();
        gui::ExportFormModel::Init init = initFor(dir);
        init.loopCount = 3;
        init.fitUnderLimit = false;
        init.fitQuality = false;
        init.fitScale = true;
        init.fitFrames = true;
        init.imageQuality = 64;
        init.rateControl = 1;
        init.manualBitrateKbps = 2500;
        gui::ExportFormModel save(init);
        save.setRateControlIndex(1);
        save.setBitrateKbps(2500);
        save.savePreferences(settings, QStringLiteral("proj"));
        gui::ExportFormModel::Init loaded;
        gui::ExportFormModel::loadPreferences(&loaded, QSize(1000, 400), 24, 0, 59, 3, 0,
                                              QStringLiteral("probe.anie"), QStringLiteral("probe"),
                                              settings);
        check(loaded.loopCount == 3, QStringLiteral("loop count round-trips (%1)").arg(loaded.loopCount));
        check(!loaded.fitUnderLimit && !loaded.fitQuality && loaded.fitScale && loaded.fitFrames,
              QStringLiteral("fit lever choices round-trip"));
        check(loaded.imageQuality == 64, QStringLiteral("image quality round-trips (%1)").arg(loaded.imageQuality));
        check(loaded.rateControl == 1 && loaded.manualBitrateKbps == 2500,
              QStringLiteral("rate control and target bitrate round-trip (%1, %2)")
                  .arg(loaded.rateControl).arg(loaded.manualBitrateKbps));
    }
}

int main(int argc, char** argv) {
    // Before the application: QSettings must not see the developer's config.
    QTemporaryDir settingsDir;
    qputenv("XDG_CONFIG_HOME", settingsDir.path().toUtf8());
    QCoreApplication::setOrganizationName(QStringLiteral("AnimeEffectsTests"));
    QCoreApplication::setApplicationName(QStringLiteral("export_form"));
    // XDG_CONFIG_HOME is ignored by QSettings' native backend on Windows; use
    // an isolated ini tree there too so the test never sees a developer's presets.
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());
    QCoreApplication app(argc, argv);
    TestExportForm test;
    return QTest::qExec(&test, argc, argv);
}

#include "export_form.moc"
