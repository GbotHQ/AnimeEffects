#ifndef GUI_EXPORT_DESTINATIONLISTMODEL_H
#define GUI_EXPORT_DESTINATIONLISTMODEL_H

#include <QAbstractListModel>
#include <QHash>
#include <QList>
#include <QString>

#include "ctrl/ExportTarget.h"

class QSettings;

namespace gui {

// The destination page's list: the destination table as rows a Qt Quick scene
// binds to and a headless test drives with no QML engine and no display.
//
// This is the model the one-window exporter's first page is built on. It keeps
// the picker's hard-won reading rules - a platform with several destinations is a
// node you open, a platform with one IS that destination, the search is fuzzy and
// reveals what it matched, a section is never an answer - and adds the two things
// the page needs that a modal picker never did:
//
//  * a "Most used" block at the top, from the table's own `popular` attribute;
//  * an explicit "Custom format (advanced)" row at the bottom, always reachable,
//    instead of a hidden fallback reached by a query that matches nothing.
//
// ONE FLAT ROW LIST, deliberately (the same shape the picker used): every node is
// a row in document order, including rows that are not on screen (onScreen=false,
// which the scene collapses to zero height) and rows that are not answers at all
// (captions, separators, section headers). Row indices are therefore stable across
// expansion and filtering, and a test can ask a tree-shaped question of a list
// model.
//
// ROW KINDS, and what each one may do:
//   caption     a decorative heading ("Most used", "All destinations"). No id,
//               not selectable, never current, hidden under a query.
//   section     a platform with variants. Not selectable; Enter toggles it.
//   destination a real answer. Selectable, current, activates.
//   custom      the manual escape hatch. Selectable, activates with an empty id.
//   separator   a rule between blocks. Not selectable; Enter does nothing.
//   error       the "table could not be read" statement. Not selectable.
class DestinationListModel : public QAbstractListModel {
    Q_OBJECT
    // The current ROW is always an answer (a destination or the custom row), or -1.
    Q_PROPERTY(int currentRow READ currentRow NOTIFY currentRowChanged)
    Q_PROPERTY(int visibleRowCount READ visibleRowCount NOTIFY visibleRowCountChanged)
    Q_PROPERTY(QString query READ query WRITE setQuery NOTIFY queryChanged)
    Q_PROPERTY(QString searchPlaceholder READ searchPlaceholder CONSTANT)
    Q_PROPERTY(QString searchAccessibleName READ searchAccessibleName CONSTANT)
    // The rows the page's own chrome needs to find: the custom row by index, and
    // "is this id still the chosen destination" by id.
    Q_PROPERTY(int customRow READ customRow NOTIFY visibleRowCountChanged)
    Q_PROPERTY(QString chosenId READ chosenId NOTIFY chosenIdChanged)
    Q_PROPERTY(bool customChosen READ customChosen NOTIFY chosenIdChanged)

public:
    enum Role {
        LabelRole = Qt::UserRole + 1,
        IconNameRole,
        IsSectionRole,
        IsSeparatorRole,
        IsCustomRole,
        IsCaptionRole,
        ExpandedRole,
        OnScreenRole,
        VisibleRole, // matches the query, regardless of whether its section is open
        IdRole,
        HaystackRole,
        TooltipRole,
        SelectedRole,
        ChildCountRole,
        // 0 = listed directly, 1 = nested under a section. One number the scene
        // binds every horizontal lane to; a childless top-level row is level 0.
        LevelRole,
        // The artifact the row writes ("MP4", "WEBM", "PNG"): the one fact that
        // distinguishes "Video" from "Animated image" from "Image sequence"
        // before the row is chosen.
        DetailRole,
        NoteRole,
    };

    // aCurrentId preselects the remembered destination (empty = none for a
    // destination; the empty string is NOT the custom row here - the custom row
    // is its own row kind, and is preselected only by selectCustom()).
    DestinationListModel(const QList<ctrl::ExportTarget>& aTargets,
                         const QList<ctrl::ExportGroup>& aGroups,
                         const QString& aCurrentId, QObject* aParent = nullptr);

    int rowCount(const QModelIndex& aParent = QModelIndex()) const override;
    QVariant data(const QModelIndex& aIndex, int aRole) const override;
    Qt::ItemFlags flags(const QModelIndex& aIndex) const override;
    QHash<int, QByteArray> roleNames() const override;

    // ---- what the page asks ------------------------------------------------
    QString chosenId() const { return mChosenId; }
    bool customChosen() const { return mCustomChosen; }
    int currentRow() const { return mCurrentRow; }
    // Destinations on screen: a section/caption/separator/custom row is not a
    // destination, and a child of a closed section is not on screen.
    int visibleRowCount() const;
    // Every destination row, on screen or not.
    int destinationCount() const;
    int customRow() const;

    QString query() const { return mQuery; }

    Q_INVOKABLE bool isSection(int aRow) const;
    Q_INVOKABLE bool isSeparator(int aRow) const;
    Q_INVOKABLE bool isCaption(int aRow) const;
    Q_INVOKABLE bool isCustom(int aRow) const;
    Q_INVOKABLE bool isExpanded(int aRow) const;
    Q_INVOKABLE bool isOnScreen(int aRow) const;
    Q_INVOKABLE bool isVisible(int aRow) const;
    Q_INVOKABLE QString idOf(int aRow) const;
    Q_INVOKABLE QString labelOf(int aRow) const;
    Q_INVOKABLE QString haystackOf(int aRow) const;
    Q_INVOKABLE int childCount(int aRow) const;
    Q_INVOKABLE int sectionOf(int aRow) const;
    Q_INVOKABLE QString sectionTooltip(int aRow) const;

    // ---- persistence -------------------------------------------------------
    // Stable section ids of every open platform, never row numbers.
    Q_INVOKABLE QStringList expandedIds() const;
    Q_INVOKABLE void applyExpandedIds(const QStringList& aIds);
    // The two lines the page needs to remember the open platforms across
    // sessions. They are here, not in the dialog, so the settings key and the
    // id list are one definition and can be tested without a window.
    void restoreExpanded(QSettings& aSettings);
    void persistExpanded(QSettings& aSettings) const;

    // ---- the page's own words (translated; see the definitions) -----------
    QString searchPlaceholder() const;
    QString searchAccessibleName() const;

    // The "the destination table could not be read" statement, as a row that is
    // not selectable and not an answer.
    void setError(const QString& aError);

public slots:
    // The search field: fuzzy, reveals what it matched, never closes what the user
    // opened. The best match becomes current; with an empty query the current
    // answer keeps its place while it is still on screen.
    void setQuery(const QString& aQuery);
    Q_INVOKABLE void toggleSection(int aRow);
    // Select an answer (a destination or the custom row); every other kind is
    // refused.
    Q_INVOKABLE void select(int aRow);
    // Enter/click: a section toggles; an answer sets the chosen destination and
    // emits activated(); a caption/separator/error does nothing at all.
    Q_INVOKABLE void activate(int aRow);
    Q_INVOKABLE void activateCurrent();
    Q_INVOKABLE void step(int aDelta);
    Q_INVOKABLE void expandCurrentSection();
    Q_INVOKABLE void collapseCurrentSection();
    // Select the custom-format row (the page's "Custom format" entries call this).
    Q_INVOKABLE void selectCustom();
    // Preselect a remembered destination id (and open its platform).
    void selectRemembered(const QString& aId);

signals:
    // An answer was chosen (a destination id, or the custom row). The page
    // continues; this model does not close anything.
    void activated();
    void currentRowChanged();
    void visibleRowCountChanged();
    void queryChanged();
    void chosenIdChanged();
    // Any expansion change, whatever route made it. The page persists on this.
    void expansionChanged();

private:
    struct Row {
        QString label;
        QString icon;
        QString id;
        QString haystack;
        QString tooltip;
        QString detail;
        // The destination's own explanation ("the ceiling is the reason this row
        // exists"). Adobe's preset COMMENTS are the equivalent: part of the
        // preset's definition, shown when the preset is chosen. Here it is the
        // settings summary's job; the browser exposes it to assistive tech only.
        QString note;
        bool section = false;
        bool separator = false;
        bool caption = false;
        bool custom = false;
        bool expanded = true;
        bool visible = true;
        bool error = false;
        int parent = -1;
        int childCount = 0;
    };

    void build(const QList<ctrl::ExportTarget>& aTargets,
               const QList<ctrl::ExportGroup>& aGroups);
    void applyQuery();
    void setCurrentRow(int aRow);
    bool validRow(int aRow) const;
    // A row that can be chosen: a destination or the custom row.
    bool isAnswer(int aRow) const;

    QList<Row> mRows;
    QString mQuery;
    int mCurrentRow = -1;
    QString mChosenId;
    bool mCustomChosen = false;
};

} // namespace gui

#endif // GUI_EXPORT_DESTINATIONLISTMODEL_H
