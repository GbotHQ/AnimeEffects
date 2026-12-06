#include "gui/qml/MenuCommand.h"

#include <QVariantMap>

namespace gui {

MenuCommand::MenuCommand(commandcore::Registry& aRegistry,
                         commandcore::Dispatcher& aDispatcher,
                         const QString& aId,
                         QObject* aParent):
    QObject(aParent),
    mId(aId),
    mRegistry(&aRegistry),
    mDispatcher(&aDispatcher) {
    refresh();
    refreshState();
    refreshShortcutText();

    // State is coalesced by the registry (one signal per event-loop turn), so twenty
    // commands reacting to one project open is one notification each, not twenty
    // rebuilds.
    connect(&aRegistry, &commandcore::Registry::commandStateChanged, this, [this]() {
        refreshState();
    });
    // The effective binding changed: a rebind (KeyCommandDelivery::syncBindings) or the
    // store's own load. The menu's right column is what a user checks after rebinding.
    connect(&aRegistry, &commandcore::Registry::bindingsChanged, this, [this]() {
        refreshShortcutText();
    });
}

void MenuCommand::refresh() {
    if (!mRegistry || !mRegistry->contains(mId))
        return;
    const QVariantMap record = mRegistry->info(mId);
    const QString title = record.value(QStringLiteral("title")).toString();
    if (!title.isEmpty())
        mTitle = title;
    mCheckable = record.value(QStringLiteral("checkable")).toBool();
}

void MenuCommand::refreshState() {
    if (!mRegistry || !mRegistry->contains(mId))
        return;
    const QVariantMap record = mRegistry->info(mId);
    const bool enabled = record.value(QStringLiteral("enabled")).toBool();
    const bool checked = record.value(QStringLiteral("checked")).toBool();
    const bool enabledChangedNow = enabled != mEnabled;
    const bool checkedChangedNow = checked != mChecked;
    mEnabled = enabled;
    mChecked = checked;
    if (enabledChangedNow)
        emit enabledChanged();
    if (checkedChangedNow)
        emit checkedChanged();
}

void MenuCommand::refreshShortcutText() {
    QString text;
    if (mDispatcher) {
        // The library's own display for a command with more than one binding; this
        // application ships one chord per command, so this is "Ctrl+S" today.
        text = mDispatcher->chordTexts(mId).join(QStringLiteral(" / "));
    }
    if (text == mShortcutText)
        return;
    mShortcutText = text;
    emit shortcutTextChanged();
}

void MenuCommand::setEnabled(bool aEnabled) {
    if (!mRegistry)
        return;
    // The OTHER field is read back, never taken from this adapter's cache: the registry
    // owns the state and a notification may still be on its way (setState coalesces to
    // one signal per event-loop turn), so writing a cached `checked` here could undo a
    // value the window pushed in the same turn. The written field is ours to set, and
    // the scene is told NOW rather than on the next turn - a menu row that only greys a
    // turn later reads as a click that did nothing.
    commandcore::CommandState state;
    state.enabled = aEnabled;
    state.checked = mCheckedFromRegistry(true);
    mRegistry->setState(mId, state);
    if (mEnabled != aEnabled) {
        mEnabled = aEnabled;
        emit enabledChanged();
    }
}

void MenuCommand::setChecked(bool aChecked) {
    if (!mCheckable || !mRegistry)
        return;
    // `checked` has one wrinkle `enabled` does not: commandcore flips it for a checkable
    // command BEFORE the body runs (a QML Action does), so the registry can hold a value
    // this adapter has not been told about yet. The window's push is the correction (a
    // dock's visibility is the dock's), and it must not be skipped as "already equal".
    commandcore::CommandState state;
    state.enabled = mEnabledFromRegistry(true);
    state.checked = aChecked;
    mRegistry->setState(mId, state);
    if (mChecked != aChecked) {
        mChecked = aChecked;
        emit checkedChanged();
    }
}

bool MenuCommand::mEnabledFromRegistry(bool aFallback) const {
    if (!mRegistry || !mRegistry->contains(mId))
        return aFallback;
    return mRegistry->info(mId).value(QStringLiteral("enabled")).toBool();
}

bool MenuCommand::mCheckedFromRegistry(bool aFallback) const {
    if (!mRegistry || !mRegistry->contains(mId))
        return aFallback;
    return mRegistry->info(mId).value(QStringLiteral("checked")).toBool();
}

void MenuCommand::trigger() {
    if (auto* registry = mRegistry.data())
        registry->execute(mId);
}

} // namespace gui
