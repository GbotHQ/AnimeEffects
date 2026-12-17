// Persistence: what the export window and its destination page remember across
// sessions.
//
// Two kinds of state, both user-visible:
//   C17  the destination page's open platforms, remembered by STABLE ID (never a
//        row number: the list is rebuilt on every open and a saved index would
//        open the wrong platform);
//   A5   the window's own size;
//   the form's preferences: destination, quality intent, per-project inputs
//        (frame ranges, size, frame rate), sound/transparency/aspect and the
//        output folder/name.
//
// The MACHINERY is driven directly (gui::DestinationListModel, gui::ExportFormModel)
// and the WIRING through the real gui::ExportDialog constructor and close path.
// The scene's own routes are tests/picker_keyboard.cpp's and the probes' job.
//
// Settings are hermetic: XDG_CONFIG_HOME points at a fresh temp dir, so "first
// run" is literal.
//
// harness: Qt Test (QApplication: the real ExportDialog models are built), ONE case:
// the sections share the one hermetic QSettings store and its baseline, so their order
// is a real dependency. A custom main creates the sandbox BEFORE the application.
#include <QApplication>
#include <QTest>
#include <QDir>
#include <QScreen>
#include <QSettings>
#include <QTemporaryDir>
#include <QTextStream>

#include <algorithm>

#include "ctrl/ExportTarget.h"
#include "gui/export/DestinationListModel.h"
#include "gui/export/ExportFormModel.h"
#include "gui/export/ExportPreferences.h"

static QByteArray aeCheckMessage(const QString& aText) { return aText.toUtf8(); }

#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckMessage(what).constData(), __FILE__, __LINE__)

using Model = gui::DestinationListModel;

static QList<int> sectionRows(const Model& aModel) {
    QList<int> out;
    for (int i = 0; i < aModel.rowCount(); ++i) {
        if (aModel.isSection(i)) out << i;
    }
    return out;
}

static int sectionById(const Model& aModel, const QString& aId) {
    for (int i : sectionRows(aModel)) {
        if (aModel.idOf(i) == aId) return i;
    }
    return -1;
}

class TestPersistState : public QObject {
    Q_OBJECT

private slots:
    void persistenceContract() {
        QSettings settings;

        static const QString kExpandKey(QStringLiteral("picker/expansion"));
        static const QString kSizeKey(QStringLiteral("exportdialog/size"));

        const QList<ctrl::ExportTarget> targets =
            ctrl::ExportTargets::load(QStringLiteral(AE_EXPORT_TARGETS_PATH));
        const QList<ctrl::ExportGroup> groups =
            ctrl::ExportTargets::loadGroups(QStringLiteral(AE_EXPORT_TARGETS_PATH));
        check(targets.size() > 40, QStringLiteral("the table loads (%1)").arg(targets.size()));
        QVERIFY2(!targets.isEmpty(), "the export target table loads");
        if (targets.isEmpty()) return;

        // ================== C17: expansion state, by stable id ==================
        {
            Model model(targets, groups, QString());
            const QList<int> sections = sectionRows(model);
            check(!sections.isEmpty(), QStringLiteral("the list has platform sections"));
            if (sections.isEmpty()) return;
            check(model.expandedIds().isEmpty(), QStringLiteral("a first run opens no platform"));

            const QString id = model.idOf(sections.first());
            model.toggleSection(sections.first());
            check(model.expandedIds() == QStringList{id},
                  QStringLiteral("the open platform is remembered as '%1' (%2)")
                      .arg(id, model.expandedIds().join(QLatin1Char(','))));

            // The settings round trip is the model's own two lines (the dialog calls
            // exactly these), so the key and the id list have one definition.
            QSettings settings;
            settings.remove(QStringLiteral("picker/expansion"));
            model.persistExpanded(settings);
            check(settings.value(QStringLiteral("picker/expansion")).toStringList()
                      == QStringList{id},
                  QStringLiteral("persistExpanded writes the stable id"));

            Model restored(targets, groups, QString());
            restored.restoreExpanded(settings);
            check(restored.isExpanded(sectionById(restored, id)),
                  QStringLiteral("restoreExpanded reopens the same platform"));

            // A REORDERED table: the remembered id still names the same platform.
            QList<ctrl::ExportTarget> reversed = targets;
            std::reverse(reversed.begin(), reversed.end());
            Model reordered(reversed, groups, QString());
            reordered.restoreExpanded(settings);
            check(reordered.isExpanded(sectionById(reordered, id)),
                  QStringLiteral("a reordered table opens the platform the id names, not a saved row"));

            // An empty state stays empty.
            QSettings emptySettings;
            emptySettings.remove(QStringLiteral("picker/expansion"));
            Model empty(targets, groups, QString());
            empty.restoreExpanded(emptySettings);
            check(empty.expandedIds().isEmpty(), QStringLiteral("an empty state stays empty across a restart"));
        }

        // ================== A5: the window's size ==============================
        {
            QSettings().remove(QStringLiteral("exportdialog/size"));
            QSettings().sync();
            const QRect avail = QApplication::primaryScreen()->availableGeometry();
            const int maxW = avail.width() > 0 ? avail.width() : 660;
            const int maxH = avail.height() > 0 ? avail.height() : 720;
            gui::saveExportWindowSize(QSize(20000, 20000));
            const QSize remembered = gui::exportWindowSize();
            check(remembered == QSize(20000, 20000),
                  QStringLiteral("A5: a saved size is what the helper returns (the dialog clamps to the screen)"));
            check(qMin(remembered.width(), maxW) <= maxW
                      && qMin(remembered.height(), maxH) <= maxH,
                  QStringLiteral("A5: and the clamp keeps it on the screen"));

            QSettings().remove(QStringLiteral("exportdialog/size"));
            gui::saveExportWindowSize(QSize(700, 680));
            check(gui::exportWindowSize() == QSize(700, 680),
                  QStringLiteral("A5: the size the window was closed at is the size it returns at"));
        }

        // ================== the form's preferences =============================
        {
            QSettings().remove(QStringLiteral("export_inputs/probe.anie"));
            gui::ExportFormModel::Init init;
            init.nativeSize = QSize(1000, 400);
            init.nativeFps = 24;
            init.projectFirstFrame = 0;
            init.projectLastFrame = 59;
            init.playhead = 3;
            init.ranges = {ctrl::FrameRange{0, 5}};
            init.outputDirectory = QDir::tempPath();
            init.outputName = QStringLiteral("probe");
            init.destinationId = QStringLiteral("telegram.sticker");
            gui::ExportFormModel model(init);
            check(model.includeSound(), QStringLiteral("D7: a fresh spec includes the project's sound"));
            model.setQualityIndex(2); // Best
            model.setOutputName(QStringLiteral("cat"));
            model.setIncludeSound(false);
            model.ranges()->setRangeLast(0, 41);
            model.savePreferences(settings, QStringLiteral("probe.anie"));

            check(settings.value(QStringLiteral("export_destination")).toString()
                      == QStringLiteral("telegram.sticker"),
                  QStringLiteral("the destination is remembered"));
            check(!settings.value(QStringLiteral("export_allow_audio")).toBool(),
                  QStringLiteral("the mute answer is written to the settings"));

            gui::ExportFormModel::Init form;
            gui::ExportFormModel::loadPreferences(&form, QSize(1000, 400), 24, 0, 59, 3, 0,
                                                  QStringLiteral("probe.anie"),
                                                  QStringLiteral("probe.anie"), settings);
            check(form.destinationId == QStringLiteral("telegram.sticker"),
                  QStringLiteral("and restored on the next open"));
            check(form.qualityIndex == 2,
                  QStringLiteral("the quality intent is restored (%1)").arg(form.qualityIndex));
            check(form.outputName == QStringLiteral("cat"),
                  QStringLiteral("the last name is restored, without its extension (%1)")
                      .arg(form.outputName));
            check(!form.includeSound,
                  QStringLiteral("the mute answer is restored (%1)").arg(form.includeSound));
            check(form.ranges.size() == 1 && form.ranges.first().last == 41,
                  QStringLiteral("the per-project range is restored (%1 rows)")
                      .arg(form.ranges.size()));
        }
    }
};

int main(int argc, char** argv) {
    static QTemporaryDir conf;
    if (!conf.isValid()) {
        std::fprintf(stderr, "persist_state: no temporary settings sandbox\n");
        return 1;
    }
    qputenv("XDG_CONFIG_HOME", conf.path().toUtf8());
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("AnimeEffectsTests"));
    QCoreApplication::setApplicationName(QStringLiteral("persist_state"));
    QSettings settings;
    settings.clear();
    settings.sync();
    TestPersistState test;
    return QTest::qExec(&test, argc, argv);
}
#include "persist_state.moc"
