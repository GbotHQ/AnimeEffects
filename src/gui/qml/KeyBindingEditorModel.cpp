#include "gui/qml/KeyBindingEditorModel.h"

#include "commandcore/registry.h"

#include "ctrl/KeyBinding.h"

#include <QStringList>

namespace gui {

KeyBindingEditorModel::KeyBindingEditorModel(commandcore::Registry* aRegistry, QObject* aParent):
    commandcore::BindingEditorModel(aRegistry, aParent), mRegistry(aRegistry) {
    // The base rebuilds its rows on a structure or binding change; the tab strip and the
    // window height follow the rows, so they are recomputed from the same event rather
    // than from a second listener on the registry.
    connect(this, &QAbstractItemModel::modelReset, this, [this]() { recomputeCategories(); });

    // The library clears its own capture before reporting the finish, so the command a
    // capture belonged to is remembered as it opens.
    connect(this, &commandcore::BindingEditorModel::captureFinished, this, [this](bool aAccepted) {
        // An ACCEPTED capture replaced whatever the row held, and the application's
        // two-key entry is one of the things it can replace: the row must stop printing
        // it (a Delete is an accepted capture too, and the row is then "Not set").
        // A cancelled capture changed nothing, so the sequence stays where it was.
        if (aAccepted && !mCapturingId.isEmpty())
            mSequences.remove(mCapturingId);
        mLastCapturedId = mCapturingId;
        mCapturingId.clear();
        emit lastCapturedIdChanged();
    });

    recomputeCategories();
}

QVariant KeyBindingEditorModel::data(const QModelIndex& aIndex, int aRole) const {
    if (aIndex.isValid()) {
        const QString sequence = sequenceText(idForRow(aIndex.row()));
        if (!sequence.isEmpty()) {
            if (aRole == SequenceRole)
                return true;
            if (aRole == commandcore::BindingEditorModel::ChordTextRole)
                return sequence;
            // It IS bound - in a form the chord model does not hold. "Not set" would be
            // the one wrong answer for a key the user has set and the app fires.
            if (aRole == commandcore::BindingEditorModel::UnboundRole)
                return false;
        } else if (aRole == SequenceRole) {
            return false;
        }
    }
    return commandcore::BindingEditorModel::data(aIndex, aRole);
}

QHash<int, QByteArray> KeyBindingEditorModel::roleNames() const {
    QHash<int, QByteArray> roles = commandcore::BindingEditorModel::roleNames();
    roles.insert(SequenceRole, QByteArrayLiteral("sequence"));
    return roles;
}

QString KeyBindingEditorModel::categoryTitle(const QString& aCategory) const {
    // A command with no category would otherwise render an untitled tab, which is a
    // control nobody can name; the id is at least the name the catalogue gave it.
    return mCategoryTitles.value(aCategory, aCategory);
}

void KeyBindingEditorModel::setLegacySequences(const QHash<QString, QString>& aTextById) {
    mSequences = aTextById;
    mCapturingId.clear();
    if (rowCount() > 0)
        emit dataChanged(index(0), index(rowCount() - 1), QList<int>{ChordTextRole, UnboundRole, SequenceRole});
}

void KeyBindingEditorModel::startCapture(int aRow) {
    mCapturingId = idForRow(aRow);
    beginCapture(aRow);
}

void KeyBindingEditorModel::captureKeyEvent(int aKey, int aModifiers, bool aAutoRepeat) {
    // Shift's symbol folds back onto its key before it becomes a chord, exactly as the
    // key path does it (KeyCommandDelivery::chordFor -> ctrl::unshiftedKeyForShift):
    // without this the editor stored "BraceRight + Shift" while the dispatcher resolves
    // "BracketRight + Shift", so a captured Shift+] showed in the form and never fired.
    const Qt::KeyboardModifiers modifiers = Qt::KeyboardModifiers(aModifiers);
    const int key = (modifiers & Qt::ShiftModifier) ? ctrl::unshiftedKeyForShift(aKey) : aKey;

    // THE LIBRARY'S OWN KEYS ARE ITS RULE, NOT THIS APPLICATION'S: Escape cancels and
    // Delete/Backspace clear, and none of them ever becomes a binding. Everything else
    // must name a key this application can DELIVER, or the row would hold a binding that
    // can never fire (a bare modifier, a media key - command-core knows no key vocabulary
    // of its own, it refuses text that names no key, and the old form refused exactly
    // these before it looked at the chord). ctrl::KeyBinding is the one table of what a
    // key event can be here, and CommandCatalogue::chordFor refuses the same set.
    const bool libraryVerb = modifiers == Qt::NoModifier
                             && (key == Qt::Key_Escape || key == Qt::Key_Delete || key == Qt::Key_Backspace);
    if (!libraryVerb && !ctrl::KeyBinding(key, modifiers).isValidBinding())
        return;

    captureKey(key, modifiers, aAutoRepeat);
}

void KeyBindingEditorModel::resetAllBindings() {
    mSequences.clear();
    mCapturingId.clear();
    resetAll();
}

void KeyBindingEditorModel::requestReset() { emit resetRequested(); }

void KeyBindingEditorModel::requestAccept() { emit acceptRequested(); }

void KeyBindingEditorModel::requestCancel() { emit cancelRequested(); }

QString KeyBindingEditorModel::sequenceText(const QString& aId) const {
    if (aId.isEmpty())
        return QString();
    return mSequences.value(aId);
}

void KeyBindingEditorModel::recomputeCategories() {
    QStringList categories;
    QHash<QString, QString> titles;
    QHash<QString, int> counts;
    int tallest = 0;

    for (int row = 0; row < rowCount(); ++row) {
        const QModelIndex at = index(row);
        const QString id = at.data(CategoryRole).toString();
        if (!titles.contains(id)) {
            categories.push_back(id);
            titles.insert(id, at.data(CategoryTitleRole).toString());
        }
        const int count = counts.value(id) + 1;
        counts.insert(id, count);
        tallest = qMax(tallest, count);
    }

    if (categories == mCategories && titles == mCategoryTitles && tallest == mMaxCategoryRows)
        return;
    mCategories = categories;
    mCategoryTitles = titles;
    mMaxCategoryRows = tallest;
    emit categoriesChanged();
}

} // namespace gui
