#include "gui/export/DestinationListModel.h"

#include "gui/qml/FuzzyMatch.h"

#include <QCoreApplication>
#include <QSet>
#include <QSettings>

#include <algorithm>

namespace gui {

namespace {

// What search matches, per destination: the row's label, its id, its platform's
// title, its family key and title, its container and its artifact - separated by
// a unit separator (0x1f) so the phrase bonus can never be assembled from the
// tail of one field and the head of the next. See the picker model's note for the
// measured failure that rule fixes; the reasoning is unchanged here.
QString haystackFor(const ctrl::ExportTarget& aTarget, const QString& aGroupTitle,
                    const QString& aFamilyTitle) {
    QString h = aTarget.label + QChar(0x1f) + aTarget.id + QChar(0x1f) + aGroupTitle
                + QChar(0x1f) + aTarget.family + QChar(0x1f) + aFamilyTitle
                + QChar(0x1f) + aTarget.container;
    switch (aTarget.artifact) {
    case ctrl::ArtifactKind::Still:
        h += QChar(0x1f) + QStringLiteral("still image illustration png jpg");
        break;
    case ctrl::ArtifactKind::Sequence:
        h += QChar(0x1f) + QStringLiteral("sequence frames numbered stills png jpg");
        break;
    case ctrl::ArtifactKind::Video:
        h += QChar(0x1f) + QStringLiteral("video clip animation");
        break;
    }
    if (aTarget.caps.maxBytes > 0) h += QChar(0x1f) + QStringLiteral("capped size limit");
    return h.toLower();
}

QString familyTitle(const QString& aKey) {
    struct Family { const char* key; const char* title; };
    static const Family families[] = {
        { "chat", QT_TR_NOOP("Send in a chat") },
        { "post", QT_TR_NOOP("Post to a platform") },
        { "sticker", QT_TR_NOOP("Stickers and emoji") },
        { "overlay", QT_TR_NOOP("Overlays and transparency") },
        { "file", QT_TR_NOOP("A file") },
        { "archive", QT_TR_NOOP("Archive") },
    };
    for (const Family& f : families) {
        if (aKey == QLatin1String(f.key)) return QObject::tr(f.title);
    }
    return QString();
}

QString sectionKeyOf(const ctrl::ExportTarget& aTarget) {
    return aTarget.group.isEmpty() ? QStringLiteral("general") : aTarget.group;
}

bool rowOrderLessThan(const ctrl::ExportTarget& a, const ctrl::ExportTarget& b) {
    const bool aRanked = a.order > 0;
    const bool bRanked = b.order > 0;
    if (aRanked != bRanked) return aRanked;
    if (aRanked && a.order != b.order) return a.order < b.order;
    return QString::localeAwareCompare(a.label, b.label) < 0;
}

} // namespace

DestinationListModel::DestinationListModel(const QList<ctrl::ExportTarget>& aTargets,
                                           const QList<ctrl::ExportGroup>& aGroups,
                                           const QString& aCurrentId, QObject* aParent)
    : QAbstractListModel(aParent) {
    build(aTargets, aGroups);
    selectRemembered(aCurrentId);
    // The first paint must already have an answer highlighted: with nothing
    // remembered, that is the first destination on screen. (`setQuery("")` would
    // return early - the query is already empty - so this calls the pass itself.)
    applyQuery();
}

int DestinationListModel::rowCount(const QModelIndex& aParent) const {
    return aParent.isValid() ? 0 : mRows.size();
}

bool DestinationListModel::validRow(int aRow) const {
    return aRow >= 0 && aRow < mRows.size();
}

bool DestinationListModel::isAnswer(int aRow) const {
    return validRow(aRow) && !mRows[aRow].section && !mRows[aRow].separator
           && !mRows[aRow].caption && !mRows[aRow].error;
}

void DestinationListModel::build(const QList<ctrl::ExportTarget>& aTargets,
                                 const QList<ctrl::ExportGroup>& aGroups) {
    // A row whose codec exists only on another OS is not a destination this
    // machine can produce: it must not be offered as a selectable failure.
    QList<ctrl::ExportTarget> targets;
    for (const ctrl::ExportTarget& t : aTargets) {
        if (ctrl::platformSupported(t.platform)) targets.push_back(t);
    }
    QList<ctrl::ExportGroup> groups = aGroups;
    {
        QSet<QString> declared;
        for (const ctrl::ExportGroup& g : groups) declared.insert(g.id);
        for (const ctrl::ExportTarget& t : targets) {
            const QString key = sectionKeyOf(t);
            if (declared.contains(key)) continue;
            declared.insert(key);
            ctrl::ExportGroup extra;
            extra.id = key;
            extra.title = key;
            groups.push_back(extra);
        }
    }

    auto appendDestination = [&](const ctrl::ExportTarget& t, const QString& aGroupTitle,
                                 int aParent) {
        Row r;
        r.label = t.label;
        r.icon = t.icon;
        r.id = t.id;
        const QString title = familyTitle(t.family);
        r.haystack = haystackFor(t, aGroupTitle, title);
        // The container IS the artifact's extension for a still/sequence and the
        // muxed container for a video. It is the one fact that separates the
        // generic rows at a glance.
        r.detail = t.container.toUpper();
        r.note = t.note;
        r.tooltip = title.isEmpty() ? t.id : title + QStringLiteral("\n") + t.id;
        r.parent = aParent;
        mRows.push_back(r);
    };

    // ---- the short list ----------------------------------------------------
    // The table decides which rows are familiar enough to state twice. It is the
    // one block whose rows are ALSO listed under their own platform below, on
    // purpose: a person who recognizes their platform in the short list should not
    // have to find it again, and a person reading the catalog should not wonder
    // where the short list's rows went.
    {
        QList<ctrl::ExportTarget> popular;
        for (const ctrl::ExportTarget& t : targets) {
            if (t.popular) popular.push_back(t);
        }
        if (!popular.isEmpty()) {
            Row caption;
            caption.caption = true;
            caption.label = QCoreApplication::translate("gui::DestinationListModel", "Most used");
            mRows.push_back(caption);
            for (const ctrl::ExportTarget& t : popular) {
                QString title;
                for (const ctrl::ExportGroup& g : groups) {
                    if (g.id == sectionKeyOf(t)) {
                        title = g.title;
                        break;
                    }
                }
                appendDestination(t, title, -1);
            }
            Row separator;
            separator.separator = true;
            mRows.push_back(separator);
        }
    }

    {
        Row caption;
        caption.caption = true;
        caption.label =
            QCoreApplication::translate("gui::DestinationListModel", "All destinations");
        mRows.push_back(caption);
    }

    // ---- every group, in the table's order ---------------------------------
    for (const ctrl::ExportGroup& g : groups) {
        QList<ctrl::ExportTarget> rows;
        for (const ctrl::ExportTarget& t : targets) {
            if (sectionKeyOf(t) == g.id) rows.push_back(t);
        }
        if (rows.isEmpty()) continue;
        std::stable_sort(rows.begin(), rows.end(), rowOrderLessThan);

        if (rows.size() == 1 || !g.variants) {
            for (const ctrl::ExportTarget& t : rows) appendDestination(t, g.title, -1);
        } else {
            Row section;
            section.label = g.title;
            section.section = true;
            section.id = g.id;
            section.icon = rows.first().icon;
            // Closed until opened, like the picker. The remembered expansion state
            // decides which platforms the user left open.
            section.expanded = false;
            const int sectionRow = mRows.size();
            mRows.push_back(section);
            for (const ctrl::ExportTarget& t : rows) appendDestination(t, g.title, sectionRow);
            mRows[sectionRow].childCount = rows.size();
        }
    }

    // ---- the escape hatch --------------------------------------------------
    {
        Row separator;
        separator.separator = true;
        mRows.push_back(separator);
        Row custom;
        custom.custom = true;
        custom.label =
            QCoreApplication::translate("gui::DestinationListModel", "Custom format (advanced)");
        custom.tooltip = QCoreApplication::translate(
            "gui::DestinationListModel",
            "Choose the format, codec and encoder settings yourself");
        mRows.push_back(custom);
    }
}

int DestinationListModel::destinationCount() const {
    int n = 0;
    for (int i = 0; i < mRows.size(); ++i) {
        if (isAnswer(i) && !mRows[i].custom) ++n;
    }
    return n;
}

int DestinationListModel::visibleRowCount() const {
    int n = 0;
    for (int i = 0; i < mRows.size(); ++i) {
        if (isAnswer(i) && !mRows[i].custom && isOnScreen(i)) ++n;
    }
    return n;
}

int DestinationListModel::customRow() const {
    for (int i = 0; i < mRows.size(); ++i) {
        if (mRows[i].custom) return i;
    }
    return -1;
}

bool DestinationListModel::isSection(int aRow) const {
    return validRow(aRow) && mRows[aRow].section;
}

bool DestinationListModel::isSeparator(int aRow) const {
    return validRow(aRow) && mRows[aRow].separator;
}

bool DestinationListModel::isCaption(int aRow) const {
    return validRow(aRow) && mRows[aRow].caption;
}

bool DestinationListModel::isCustom(int aRow) const {
    return validRow(aRow) && mRows[aRow].custom;
}

bool DestinationListModel::isExpanded(int aRow) const {
    return validRow(aRow) && mRows[aRow].section && mRows[aRow].expanded;
}

bool DestinationListModel::isVisible(int aRow) const {
    return validRow(aRow) && mRows[aRow].visible;
}

bool DestinationListModel::isOnScreen(int aRow) const {
    if (!validRow(aRow)) return false;
    const Row& r = mRows[aRow];
    if (!r.visible) return false;
    if (r.section || r.error || r.separator || r.caption || r.custom) return true;
    return r.parent < 0 || mRows[r.parent].expanded;
}

QString DestinationListModel::idOf(int aRow) const {
    return validRow(aRow) ? mRows[aRow].id : QString();
}

QString DestinationListModel::labelOf(int aRow) const {
    return validRow(aRow) ? mRows[aRow].label : QString();
}

QString DestinationListModel::haystackOf(int aRow) const {
    return validRow(aRow) ? mRows[aRow].haystack : QString();
}

int DestinationListModel::childCount(int aRow) const {
    return validRow(aRow) ? mRows[aRow].childCount : 0;
}

int DestinationListModel::sectionOf(int aRow) const {
    return validRow(aRow) ? mRows[aRow].parent : -1;
}

QString DestinationListModel::sectionTooltip(int aRow) const {
    if (!isSection(aRow)) return QString();
    return QCoreApplication::translate("gui::DestinationPicker", "%1 destinations").arg(mRows[aRow].childCount);
}

QVariant DestinationListModel::data(const QModelIndex& aIndex, int aRole) const {
    if (!aIndex.isValid() || !validRow(aIndex.row())) return QVariant();
    const int row = aIndex.row();
    const Row& r = mRows[row];
    switch (aRole) {
    case LabelRole:      return r.label;
    case IconNameRole:   return r.icon;
    case IsSectionRole:  return r.section;
    case IsSeparatorRole: return r.separator;
    case IsCustomRole:   return r.custom;
    case IsCaptionRole:  return r.caption;
    case ExpandedRole:   return r.section && r.expanded;
    case OnScreenRole:   return isOnScreen(row);
    case VisibleRole:    return r.visible;
    case IdRole:         return r.id;
    case HaystackRole:   return r.haystack;
    case TooltipRole:    return r.section ? sectionTooltip(row) : r.tooltip;
    case SelectedRole:   return row == mCurrentRow;
    case ChildCountRole: return r.childCount;
    case LevelRole:      return r.parent < 0 ? 0 : 1;
    case DetailRole:     return r.detail;
    case NoteRole:       return r.note;
    default:             return QVariant();
    }
}

Qt::ItemFlags DestinationListModel::flags(const QModelIndex& aIndex) const {
    if (!aIndex.isValid() || !validRow(aIndex.row())) return Qt::NoItemFlags;
    const Row& r = mRows[aIndex.row()];
    if (r.section || r.error || r.separator || r.caption) return Qt::ItemIsEnabled;
    return Qt::ItemIsEnabled | Qt::ItemIsSelectable;
}

QHash<int, QByteArray> DestinationListModel::roleNames() const {
    return {
        { LabelRole, "label" },
        { IconNameRole, "iconName" },
        { IsSectionRole, "isSection" },
        { IsSeparatorRole, "isSeparator" },
        { IsCustomRole, "isCustom" },
        { IsCaptionRole, "isCaption" },
        { ExpandedRole, "expanded" },
        { OnScreenRole, "onScreen" },
        { VisibleRole, "visible" },
        { IdRole, "id" },
        { HaystackRole, "haystack" },
        { TooltipRole, "tooltip" },
        { SelectedRole, "selected" },
        { ChildCountRole, "childCount" },
        { LevelRole, "level" },
        { DetailRole, "detail" },
        { NoteRole, "note" },
    };
}

QString DestinationListModel::searchPlaceholder() const {
    return QCoreApplication::translate("gui::DestinationPicker", "Search: telegram, sticker, reels, illustration, wechat...");
}

QString DestinationListModel::searchAccessibleName() const {
    return QCoreApplication::translate("gui::DestinationPicker", "Search destinations");
}

void DestinationListModel::setError(const QString& aError) {
    Row r;
    r.label = aError;
    r.error = true;
    mRows.push_back(r);
    emit dataChanged(index(mRows.size() - 1), index(mRows.size() - 1));
}

void DestinationListModel::setQuery(const QString& aQuery) {
    if (mQuery == aQuery) return;
    mQuery = aQuery;
    emit queryChanged();
    applyQuery();
}

void DestinationListModel::applyQuery() {
    const QString q = mQuery.trimmed().toLower();
    bool expansionMoved = false;
    int firstDestination = -1;
    int bestDestination = -1;
    int bestScore = -1;

    for (int i = 0; i < mRows.size(); ++i) {
        Row& r = mRows[i];
        if (r.section) {
            bool anyChild = false;
            for (int c = 1; c <= r.childCount; ++c) {
                const int ci = i + c;
                if (ci >= mRows.size()) break;
                const bool match = q.isEmpty()
                                   || gui::fuzzy::queryScore(mRows[ci].haystack, q)
                                          != gui::fuzzy::kNoMatch;
                if (match) {
                    anyChild = true;
                    break;
                }
            }
            r.visible = anyChild;
            if (anyChild && !q.isEmpty() && !r.expanded) {
                r.expanded = true;
                expansionMoved = true;
            }
        } else if (r.caption || r.separator) {
            // A heading or a rule describes the list's STRUCTURE, so it is drawn
            // only while there is a structure to describe. A filtered list is a
            // list of matches.
            r.visible = q.isEmpty();
        } else if (r.error) {
            r.visible = true;
        } else if (r.custom) {
            // The escape hatch survives every query: it is what the user needs
            // when the thing they are looking for is not in the table.
            r.visible = true;
        } else {
            const int score = q.isEmpty() ? 0 : gui::fuzzy::queryScore(r.haystack, q);
            r.visible = q.isEmpty() || score != gui::fuzzy::kNoMatch;
            if (r.visible && firstDestination < 0) firstDestination = i;
            if (r.visible && score > bestScore) {
                bestScore = score;
                bestDestination = i;
            }
        }
    }

    const bool currentIsAnswer = isAnswer(mCurrentRow) && mRows[mCurrentRow].visible;
    int target;
    if (!q.isEmpty() && bestDestination >= 0) {
        target = bestDestination;
    } else {
        target = currentIsAnswer ? mCurrentRow : firstDestination;
    }
    if (target >= 0) {
        const int parent = mRows[target].parent;
        if (parent >= 0 && !mRows[parent].expanded) {
            mRows[parent].expanded = true;
            expansionMoved = true;
        }
        setCurrentRow(target);
    }

    if (!mRows.isEmpty()) emit dataChanged(index(0), index(mRows.size() - 1));
    emit visibleRowCountChanged();
    if (expansionMoved) emit expansionChanged();
}

void DestinationListModel::selectRemembered(const QString& aId) {
    if (aId.isEmpty()) return;
    for (int i = 0; i < mRows.size(); ++i) {
        if (!isAnswer(i) || mRows[i].custom || mRows[i].id != aId) continue;
        setCurrentRow(i);
        const int parent = mRows[i].parent;
        if (parent >= 0 && !mRows[parent].expanded) {
            mRows[parent].expanded = true;
            emit dataChanged(index(parent), index(parent), {ExpandedRole, OnScreenRole});
            const int first = parent + 1;
            const int last = parent + mRows[parent].childCount;
            if (last >= first) emit dataChanged(index(first), index(last), {OnScreenRole});
            emit visibleRowCountChanged();
            emit expansionChanged();
        }
        return;
    }
}

QStringList DestinationListModel::expandedIds() const {
    QStringList out;
    for (const Row& r : mRows)
        if (r.section && r.expanded && !r.id.isEmpty()) out << r.id;
    return out;
}

void DestinationListModel::restoreExpanded(QSettings& aSettings) {
    // First run: no key, every platform closed (the preselection's own platform is
    // opened by the constructor's selectRemembered(), which is not this state).
    const QStringList ids = aSettings.value(QStringLiteral("picker/expansion")).toStringList();
    if (!ids.isEmpty()) applyExpandedIds(ids);
}

void DestinationListModel::persistExpanded(QSettings& aSettings) const {
    aSettings.setValue(QStringLiteral("picker/expansion"), expandedIds());
}

void DestinationListModel::applyExpandedIds(const QStringList& aIds) {
    const QSet<QString> want(aIds.begin(), aIds.end());
    bool moved = false;
    for (int i = 0; i < mRows.size(); ++i) {
        Row& r = mRows[i];
        if (!r.section) continue;
        const bool open = want.contains(r.id);
        if (r.expanded != open) {
            r.expanded = open;
            moved = true;
        }
    }
    if (validRow(mCurrentRow)) {
        const int parent = mRows[mCurrentRow].parent;
        if (parent >= 0 && !mRows[parent].expanded) {
            mRows[parent].expanded = true;
            moved = true;
        }
    }
    if (!moved) return;
    if (!mRows.isEmpty())
        emit dataChanged(index(0), index(mRows.size() - 1), {ExpandedRole, OnScreenRole});
    emit visibleRowCountChanged();
    emit expansionChanged();
}

void DestinationListModel::setCurrentRow(int aRow) {
    if (mCurrentRow == aRow) return;
    mCurrentRow = aRow;
    emit currentRowChanged();
    if (!mRows.isEmpty()) emit dataChanged(index(0), index(mRows.size() - 1), {SelectedRole});
}

void DestinationListModel::select(int aRow) {
    if (!isAnswer(aRow) || !mRows[aRow].visible) return;
    setCurrentRow(aRow);
}

void DestinationListModel::toggleSection(int aRow) {
    if (!isSection(aRow)) return;
    mRows[aRow].expanded = !mRows[aRow].expanded;
    emit dataChanged(index(aRow), index(aRow), {ExpandedRole, OnScreenRole});
    const int first = aRow + 1;
    const int last = aRow + mRows[aRow].childCount;
    if (last >= first) emit dataChanged(index(first), index(last), {OnScreenRole});
    emit visibleRowCountChanged();
    emit expansionChanged();
}

void DestinationListModel::activate(int aRow) {
    if (validRow(aRow) && (mRows[aRow].separator || mRows[aRow].caption)) return;
    if (validRow(aRow) && mRows[aRow].section) {
        toggleSection(aRow);
        return;
    }
    if (!isAnswer(aRow) || !mRows[aRow].visible) return;
    setCurrentRow(aRow);
    if (mRows[aRow].custom) {
        mChosenId.clear();
        mCustomChosen = true;
    } else {
        mChosenId = mRows[aRow].id;
        mCustomChosen = false;
    }
    emit chosenIdChanged();
    emit activated();
}

void DestinationListModel::activateCurrent() { activate(mCurrentRow); }

void DestinationListModel::step(int aDelta) {
    QList<int> onScreen;
    for (int i = 0; i < mRows.size(); ++i) {
        // The keyboard steps over every non-answer, including a caption and a rule:
        // pressing Down must advance to the next CHOICE, not land on a heading and
        // need a second press.
        if (isAnswer(i) && isOnScreen(i)) onScreen.push_back(i);
    }
    if (onScreen.isEmpty()) return;
    const int pos = onScreen.indexOf(mCurrentRow);
    int next;
    if (pos < 0) {
        next = aDelta >= 0 ? 0 : onScreen.size() - 1;
    } else {
        next = qBound(0, pos + aDelta, onScreen.size() - 1);
    }
    setCurrentRow(onScreen[next]);
}

void DestinationListModel::expandCurrentSection() {
    if (validRow(mCurrentRow)) {
        if (mRows[mCurrentRow].section) {
            if (!mRows[mCurrentRow].expanded) toggleSection(mCurrentRow);
            return;
        }
        const int parent = mRows[mCurrentRow].parent;
        if (parent >= 0 && !mRows[parent].expanded) toggleSection(parent);
        return;
    }
    for (int i = 0; i < mRows.size(); ++i) {
        if (mRows[i].section && mRows[i].visible) {
            if (!mRows[i].expanded) toggleSection(i);
            return;
        }
    }
}

void DestinationListModel::collapseCurrentSection() {
    if (validRow(mCurrentRow)) {
        if (mRows[mCurrentRow].section) {
            if (mRows[mCurrentRow].expanded) toggleSection(mCurrentRow);
            return;
        }
        const int parent = mRows[mCurrentRow].parent;
        if (parent >= 0 && mRows[parent].expanded) toggleSection(parent);
        return;
    }
    for (int i = 0; i < mRows.size(); ++i) {
        if (mRows[i].section && mRows[i].visible && mRows[i].expanded) {
            toggleSection(i);
            return;
        }
    }
}

void DestinationListModel::selectCustom() {
    const int row = customRow();
    if (row >= 0) select(row);
}

} // namespace gui
