// The destination page's list, headless: grouping, search, selection, the "Most
// used" block and the Custom format row.
//
// This is the successor of the picker model's test. The behaviours it holds are the
// ones the destination list has always had - the platform grouping, the fuzzy
// search that reveals what it matched, a section never being an answer - plus the
// two rows the one-window exporter adds: a short "Most used" block from the table's
// `popular` attribute, and an explicit Custom format row that cannot be searched
// away.
//
// It drives gui::DestinationListModel directly: no QWidget, no QML engine, no
// display. The scene that binds to the same object is tested separately.
//
// harness: Qt Test (QApplication for QSettings/the model; no widget, no QML, no
// display). One slot per numbered contract; the table is loaded in initTestCase.
//
// Run: QT_QPA_PLATFORM=offscreen ./build/tests/Debug/destination_picker
#include <QApplication>
#include <QHash>
#include <QSet>
#include <QTest>
#include <QTextStream>

#include "ctrl/ExportTarget.h"
#include "gui/export/DestinationListModel.h"

using Model = gui::DestinationListModel;

#define check(ok, what) \
    QTest::qVerify((ok), #ok, (what).toUtf8().constData(), __FILE__, __LINE__)

static bool platformAvailableOnHost(const QString& aPlatform) {
    if (aPlatform.isEmpty() || aPlatform == QLatin1String("any")) return true;
#ifdef Q_OS_MACOS
    if (aPlatform == QLatin1String("apple")) return true;
#endif
#ifdef Q_OS_WIN
    if (aPlatform == QLatin1String("windows")) return true;
#endif
#ifdef Q_OS_LINUX
    if (aPlatform == QLatin1String("linux")) return true;
#endif
    return false;
}

static QList<int> sections(const Model& aModel) {
    QList<int> out;
    for (int i = 0; i < aModel.rowCount(); ++i) {
        if (aModel.isSection(i)) out.push_back(i);
    }
    return out;
}

// Every destination row, in either copy (the Most used block repeats some of them).
static QList<int> destinations(const Model& aModel) {
    QList<int> out;
    for (int i = 0; i < aModel.rowCount(); ++i) {
        if (!aModel.isSection(i) && !aModel.isSeparator(i) && !aModel.isCaption(i)
            && !aModel.isCustom(i) && !aModel.idOf(i).isEmpty()) {
            out.push_back(i);
        }
    }
    return out;
}

static int sectionNamed(const Model& aModel, const QString& aText) {
    for (int row : sections(aModel)) {
        if (aModel.labelOf(row) == aText) return row;
    }
    return -1;
}

// The FIRST row holding an id. A popular row is the first copy by construction, and
// that is the copy the remembered selection lands on.
static int rowOfId(const Model& aModel, const QString& aId) {
    for (int row : destinations(aModel)) {
        if (aModel.idOf(row) == aId) return row;
    }
    return -1;
}

static QList<int> sectionChildren(const Model& aModel, int aSection) {
    QList<int> out;
    for (int c = 1; c <= aModel.childCount(aSection); ++c) out.push_back(aSection + c);
    return out;
}

static int countOnScreen(const Model& aModel) {
    int n = 0;
    for (int row : destinations(aModel)) {
        if (aModel.isOnScreen(row)) ++n;
    }
    return n;
}

class TestDestinationPicker : public QObject {
    Q_OBJECT

    QList<ctrl::ExportTarget> mTargets;
    QList<ctrl::ExportGroup> mGroups;

private slots:
    void initTestCase() {
        mTargets = ctrl::ExportTargets::load(QStringLiteral(AE_EXPORT_TARGETS_PATH));
        mGroups = ctrl::ExportTargets::loadGroups(QStringLiteral(AE_EXPORT_TARGETS_PATH));
        QVERIFY2(mTargets.size() > 40,
                 qPrintable(QStringLiteral("the destination table loads (%1 rows)").arg(mTargets.size())));
    }

    void rememberedDestinationSelectedOnScreen() {
    // 1. The remembered destination is selected and ON SCREEN: its platform is open,
    //    and the popular copy at the top makes that true even before the platform is.
    {
        Model model(mTargets, mGroups, QStringLiteral("telegram.sticker"));
        check(model.rowCount() > 0, QStringLiteral("the list has rows"));
        if (model.rowCount() == 0) return; // the failed check above is the failure
        check(model.idOf(model.currentRow()) == QLatin1String("telegram.sticker"),
              QStringLiteral("the remembered destination is selected (%1)")
                  .arg(model.idOf(model.currentRow())));
        check(model.isOnScreen(model.currentRow()),
              QStringLiteral("and it is on screen: the platform holding it is open"));
    }
    }

    void platformsStartClosed() {
    // 2. The platforms start CLOSED, and the top of the list is the short block.
    {
        Model model(mTargets, mGroups, QString());
        const QList<int> heads = sections(model);
        check(heads.size() >= 10,
              QStringLiteral("the platforms are sections (%1)").arg(heads.size()));
        int open = 0;
        for (int head : heads) {
            if (model.isExpanded(head)) ++open;
        }
        check(open == 0, QStringLiteral("every platform starts closed (%1 open)").arg(open));
        check(countOnScreen(model) < mTargets.size(),
              QStringLiteral("so the list does not open on the whole catalog (%1 of %2)")
                  .arg(countOnScreen(model)).arg(mTargets.size()));

        int firstCaption = -1;
        for (int i = 0; i < model.rowCount(); ++i) {
            if (model.isCaption(i)) {
                firstCaption = i;
                break;
            }
        }
        check(firstCaption == 0, QStringLiteral("the list opens with its 'Most used' caption"));
        if (firstCaption >= 0) {
            check(model.labelOf(firstCaption) == QStringLiteral("Most used"),
                  QStringLiteral("which reads 'Most used' (%1)").arg(model.labelOf(firstCaption)));
        }
    }
    }

    void mostUsedBlockIsThePopularRows() {
    // 3. THE MOST USED BLOCK is the table's `popular` rows, at the top, and each of
    //    them ALSO appears in its own platform's section below.
    {
        QList<QString> popularIds;
        for (const ctrl::ExportTarget& t : mTargets) {
            if (t.popular) popularIds << t.id;
        }
        check(popularIds.size() >= 4,
              QStringLiteral("the table marks a short list (%1 rows)").arg(popularIds.size()));

        Model model(mTargets, mGroups, QString());
        int duplicates = 0;
        for (const QString& id : popularIds) {
            int copies = 0;
            for (int row : destinations(model)) {
                if (model.idOf(row) == id) ++copies;
            }
            if (copies == 2) ++duplicates;
        }
        check(duplicates == popularIds.size(),
              QStringLiteral("every popular row is listed twice: the short block and its platform "
                             "(%1 of %2)").arg(duplicates).arg(popularIds.size()));
        // The first copy is in the short block; the second is under its section.
        if (!popularIds.isEmpty()) {
            const int first = rowOfId(model, popularIds.first());
            check(first >= 0 && model.sectionOf(first) < 0,
                  QStringLiteral("the first copy is not inside a platform section"));
        }
    }
    }

    void customFormatRowSurvives() {
    // 4. THE CUSTOM FORMAT ROW is the last row, is an answer, and survives a query
    //    that matches nothing - the escape hatch the picker used to reach through a
    //    hidden fallback.
    {
        Model model(mTargets, mGroups, QString());
        const int custom = model.customRow();
        check(custom == model.rowCount() - 1,
              QStringLiteral("the Custom format row is last (%1 of %2)")
                  .arg(custom).arg(model.rowCount() - 1));
        check(custom >= 0 && model.isCustom(custom), QStringLiteral("and it is the custom row"));
        check(model.isOnScreen(custom), QStringLiteral("and it is on screen"));

        model.setQuery(QStringLiteral("zzqqjj"));
        check(model.visibleRowCount() == 0,
              QStringLiteral("'zzqqjj' matches no destination (%1 on screen)")
                  .arg(model.visibleRowCount()));
        check(model.isOnScreen(custom),
              QStringLiteral("but the Custom format row is still reachable under a query that matches nothing"));

        int activated = 0;
        const QMetaObject::Connection conn =
            QObject::connect(&model, &Model::activated, [&activated]() { ++activated; });
        model.activate(custom);
        check(activated == 1 && model.customChosen() && model.chosenId().isEmpty(),
              QStringLiteral("activating it chooses manual mode: one activation, custom chosen, "
                             "empty destination id (%1)")
                  .arg(model.chosenId()));
        QObject::disconnect(conn);
    }
    }

    void platformIsNotAnAnswer() {
    // 5. A PLATFORM IS NOT AN ANSWER and not selectable; Enter toggles it. On a
    //    destination, Enter chooses it.
    {
        Model model(mTargets, mGroups, QString());
        const int telegram = sectionNamed(model, QStringLiteral("Telegram"));
        check(telegram >= 0, QStringLiteral("the Telegram platform is a section"));
        if (telegram < 0) return; // the failed check above is the failure

        int activated = 0;
        const QMetaObject::Connection conn =
            QObject::connect(&model, &Model::activated, [&activated]() { ++activated; });
        check(!(model.flags(model.index(telegram, 0)) & Qt::ItemIsSelectable),
              QStringLiteral("a platform row is not selectable"));
        const int beforeSelect = model.currentRow();
        model.select(telegram);
        check(model.currentRow() == beforeSelect && !model.isSection(model.currentRow()),
              QStringLiteral("and the selection never lands on a platform"));

        model.activate(telegram);
        check(model.chosenId().isEmpty() && !model.customChosen(),
              QStringLiteral("Enter on a platform answers with nothing"));
        check(model.isExpanded(telegram), QStringLiteral("it opens the platform instead"));
        check(activated == 0, QStringLiteral("and is never accepted as the answer"));

        if (!model.isExpanded(telegram)) model.toggleSection(telegram);
        int sticker = -1;
        for (int c : sectionChildren(model, telegram)) {
            if (model.idOf(c) == QLatin1String("telegram.sticker")) sticker = c;
        }
        check(sticker >= 0, QStringLiteral("telegram.sticker is inside the Telegram section"));
        if (sticker >= 0) {
            model.select(sticker);
            model.activateCurrent();
            check(model.chosenId() == QLatin1String("telegram.sticker") && !model.customChosen(),
                  QStringLiteral("Enter on a destination answers with it (%1)")
                      .arg(model.chosenId()));
            check(ctrl::ExportTargets::find(mTargets, model.chosenId()).id == model.chosenId(),
                  QStringLiteral("and it is a row of the table"));
        }
        QObject::disconnect(conn);
    }
    }

    void searchNarrowsAndSelects() {
    // 6. THE SEARCH narrows, opens what it found and selects a destination.
    {
        Model model(mTargets, mGroups, QString());
        model.setQuery(QStringLiteral("wec"));
        check(!model.isSection(model.currentRow()),
              QStringLiteral("a search selects a destination, never the platform above it"));
        check(model.idOf(model.currentRow()).contains(QStringLiteral("wechat")),
              QStringLiteral("and selects one of its matches (%1)")
                  .arg(model.idOf(model.currentRow())));
        check(model.visibleRowCount() >= 1 && model.visibleRowCount() < mTargets.size(),
              QStringLiteral("a search narrows the list (%1 of %2)")
                  .arg(model.visibleRowCount()).arg(mTargets.size()));

        model.setQuery(QStringLiteral("youtube"));
        check(model.idOf(model.currentRow()) == QLatin1String("youtube.video"),
              QStringLiteral("a single-destination platform matches directly (%1)")
                  .arg(model.idOf(model.currentRow())));

        model.setQuery(QStringLiteral("instagram"));
        const int instagram = sectionNamed(model, QStringLiteral("Instagram"));
        check(instagram >= 0 && model.isVisible(instagram) && model.isExpanded(instagram),
              QStringLiteral("the platform that matched is open"));
        const int telegram = sectionNamed(model, QStringLiteral("Telegram"));
        check(telegram >= 0 && !model.isVisible(telegram),
              QStringLiteral("a platform with no match is not shown"));

        // Fuzzy, not substring: two adjacent words, a typo, and the best-scoring
        // winner. These are the cases a `contains` search cannot answer.
        model.setQuery(QStringLiteral("telegram sticker"));
        check(model.idOf(model.currentRow()) == QLatin1String("telegram.sticker"),
              QStringLiteral("'telegram sticker' selects the row whose own label is the phrase "
                             "(%1)").arg(model.idOf(model.currentRow())));
        model.setQuery(QStringLiteral("telegrm"));
        check(model.idOf(model.currentRow()).contains(QStringLiteral("telegram")),
              QStringLiteral("a typo still finds a Telegram destination (%1)")
                  .arg(model.idOf(model.currentRow())));
        model.setQuery(QStringLiteral("discord emoji"));
        check(model.idOf(model.currentRow()) == QLatin1String("discord.emoji"),
              QStringLiteral("'discord emoji' selects the best-scoring row (%1)")
                  .arg(model.idOf(model.currentRow())));

        model.setQuery(QStringLiteral("generic.video"));
        check(model.idOf(model.currentRow()) == QLatin1String("generic.video"),
              QStringLiteral("typing an id selects that row (%1)")
                  .arg(model.idOf(model.currentRow())));

        // A query that matches nothing leaves nothing to activate.
        model.setQuery(QStringLiteral("zzqqjj"));
        const QString beforeActivate = model.chosenId();
        model.activateCurrent();
        check(model.chosenId() == beforeActivate && !model.customChosen(),
              QStringLiteral("Enter on a query that matches nothing chooses no destination"));

        model.setQuery(QString());
        bool anyHidden = false;
        for (int row : destinations(model)) {
            if (!model.isVisible(row)) anyHidden = true;
        }
        check(!anyHidden, QStringLiteral("clearing the search restores every destination"));
        check(model.isExpanded(instagram),
              QStringLiteral("and leaves the platforms it opened open"));
    }
    }

    void keyboardSteppingStaysOnScreen() {
    // 7. Keyboard stepping only lands on answers that are on screen; the markers are
    //    stepped over rather than landed on.
    {
        Model model(mTargets, mGroups, QString());
        const int telegram = sectionNamed(model, QStringLiteral("Telegram"));
        QVERIFY2(telegram >= 0, "the Telegram platform is a section");
        if (!model.isExpanded(telegram)) model.toggleSection(telegram);
        const QList<int> kids = sectionChildren(model, telegram);
        QVERIFY2(!kids.isEmpty(), "the Telegram platform has destination rows");
        model.select(kids.first());
        int offscreen = 0, onMarker = 0;
        for (int i = 0; i < 160; ++i) {
            model.step(1);
            if (model.currentRow() < 0 || !model.isOnScreen(model.currentRow())) ++offscreen;
            if (model.isSection(model.currentRow()) || model.isSeparator(model.currentRow())
                || model.isCaption(model.currentRow())) {
                ++onMarker;
            }
        }
        check(offscreen == 0,
              QStringLiteral("walking the list never lands off screen (%1 times)").arg(offscreen));
        check(onMarker == 0,
              QStringLiteral("and never lands on a heading, a rule or a platform (%1 times)")
                  .arg(onMarker));
        check(!model.idOf(model.currentRow()).isEmpty() || model.isCustom(model.currentRow()),
              QStringLiteral("and reaches the destinations, and the custom row"));
    }
    }

    void structuralRules() {
    // 8. The structural rules: the table's separator is one row of its own kind, drawn
    //    with an empty query and hidden under one; a caption is the same.
    {
        Model model(mTargets, mGroups, QString());
        QList<int> separators;
        for (int i = 0; i < model.rowCount(); ++i) {
            if (model.isSeparator(i)) separators.push_back(i);
        }
        check(separators.size() == 2,
              QStringLiteral("the model draws the short block's rule and the custom row's (%1)")
                  .arg(separators.size()));
        for (int sep : separators) {
            check(model.idOf(sep).isEmpty() && model.labelOf(sep).isEmpty(),
                  QStringLiteral("a separator has no id and no label"));
            check(!(model.flags(model.index(sep, 0)) & Qt::ItemIsSelectable),
                  QStringLiteral("a separator is not selectable"));
            const int before = model.currentRow();
            model.activate(sep);
            check(model.currentRow() == before && model.chosenId().isEmpty(),
                  QStringLiteral("Enter on a separator does nothing"));
            check(model.isOnScreen(sep), QStringLiteral("and it is on screen with an empty query"));
        }
        model.setQuery(QStringLiteral("telegram"));
        for (int sep : separators) {
            check(!model.isOnScreen(sep), QStringLiteral("a separator is hidden under a query"));
        }
        for (int i = 0; i < model.rowCount(); ++i) {
            if (model.isCaption(i)) check(!model.isOnScreen(i), QStringLiteral("so is a caption"));
        }
    }
    }

    void expansionPersistence() {
    // 9. Expansion persistence: stable ids, never row numbers.
    {
        Model model(mTargets, mGroups, QString());
        const int telegram = sectionNamed(model, QStringLiteral("Telegram"));
        const int discord = sectionNamed(model, QStringLiteral("Discord"));
        QVERIFY2(telegram >= 0 && discord >= 0,
                 "the Telegram and Discord platforms are sections");
        model.toggleSection(telegram);
        check(model.expandedIds() == QStringList{QStringLiteral("telegram")},
              QStringLiteral("the open platform is remembered by id (%1)")
                  .arg(model.expandedIds().join(QLatin1Char(','))));

        Model restored(mTargets, mGroups, QString());
        restored.applyExpandedIds(model.expandedIds());
        check(restored.isExpanded(sectionNamed(restored, QStringLiteral("Telegram"))),
              QStringLiteral("restoring the ids reopens the platform"));
        check(!restored.isExpanded(sectionNamed(restored, QStringLiteral("Discord"))),
              QStringLiteral("and leaves the others closed"));
    }
    }

    void unreadableTableSaysSo() {
    // 10. A table that cannot be read says so as a row, and that row is not an answer.
    {
        Model model(mTargets, mGroups, QString());
        model.setError(QStringLiteral("cannot open the destination table"));
        const int last = model.rowCount() - 1;
        check(model.labelOf(last) == QStringLiteral("cannot open the destination table"),
              QStringLiteral("the error statement is the last row"));
        check(!(model.flags(model.index(last, 0)) & Qt::ItemIsSelectable),
              QStringLiteral("and it cannot be selected"));
    }
    }

    void everyDestinationStatesItsArtifact() {
    // 11b. Every destination states its artifact at the row's trailing edge.
    // The detail is the container ("MP4", "WEBM", "PNG", ...): the one fact that
    // separates the generic rows before a choice. The custom row has no artifact
    // to name, so it is the one answer with no detail.
    {
        Model model(mTargets, mGroups, QString());
        int missing = 0;
        for (int row : destinations(model)) {
            if (model.data(model.index(row, 0), Model::DetailRole).toString().isEmpty()) ++missing;
        }
        check(missing == 0,
              QStringLiteral("every destination names its artifact (%1 without a detail)")
                  .arg(missing));
        const int custom = model.customRow();
        check(model.data(model.index(custom, 0), Model::DetailRole).toString().isEmpty(),
              QStringLiteral("the custom-format row has no artifact of its own to name"));
    }
    }

    void everyDestinationReachable() {
    // 11. Every destination available on this OS is reachable, and the counts agree.
    {
        Model model(mTargets, mGroups, QString());
        const QList<int> rows = destinations(model);
        QSet<QString> ids;
        for (int row : rows) ids.insert(model.idOf(row));
        int supported = 0;
        for (const ctrl::ExportTarget& target : mTargets) {
            if (platformAvailableOnHost(target.platform)) ++supported;
        }
        check(ids.size() == supported,
              QStringLiteral("every destination available here is present (%1 of %2)")
                  .arg(ids.size()).arg(supported));
        check(model.destinationCount() == rows.size(),
              QStringLiteral("destinationCount counts the copies too (%1 of %2)")
                  .arg(model.destinationCount()).arg(rows.size()));
    }
    }

    void platformSpecificRowsAreHiddenOffPlatform() {
        // A row for an OS whose codec does not exist here must not be offered as a
        // selectable destination that fails only after it is chosen.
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
        target.artifact = ctrl::ArtifactKind::Video;
        target.platform = unsupported;
        Model model({target}, {}, QString());
        check(rowOfId(model, target.id) < 0,
              QStringLiteral("a %1-only row is not listed on this OS")
                  .arg(ctrl::platformName(unsupported)));

        target.platform = QStringLiteral("any");
        Model supportedModel({target}, {}, QString());
        check(rowOfId(supportedModel, target.id) >= 0,
              QStringLiteral("an any-platform row is listed"));
    }

};

QTEST_GUILESS_MAIN(TestDestinationPicker)

#include "destination_picker.moc"
