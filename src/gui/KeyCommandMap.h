#ifndef GUI_KEYCOMMANDMAP_H
#define GUI_KEYCOMMANDMAP_H

#include <functional>
#include <QMap>
#include <QList>
#include <QShortcut>
#include <QSettings>
#include <QVector>
#include "ctrl/KeyBinding.h"
#include "gui/KeyRow.h"

namespace gui {

class KeyCommandMap: public QObject {
    Q_OBJECT
public:
    struct KeyCommand {
        KeyCommand();
        KeyCommand(
            const QString& aKey, const QString& aGroupKey, const QString& aGroup, const QString& aLabel,
            const ctrl::KeyBinding& aBinding
        );
        QString key;
        // Untranslated group token ("general"); group is its translated title
        // ("General"). The pair lets gui/CommandCatalogue publish a category id the
        // language switch cannot move.
        QString groupKey;
        QString group;
        QString label;
        ctrl::KeyBinding binding;
        // The binding the command ships with, before any user override is
        // loaded. Kept so a "reset to defaults" can restore it live (and
        // persist it on save) instead of requiring an app restart.
        ctrl::KeyBinding defaultBinding;
        // Listeners fire on the binding's press/release, in registration
        // order. Several widgets legitimately react to one key (MoveCanvas
        // pans the viewport AND the timeline), so a command holds a list —
        // a single invoker slot would silently drop the second listener.
        QList<std::function<void()>> invokers;
        QList<std::function<void()>> releasers;
        void addListener(std::function<void()> aInvoker, std::function<void()> aReleaser = {}) {
            invokers.push_back(aInvoker);
            if (aReleaser)
                releasers.push_back(aReleaser);
        }
    };

    typedef QMap<QString, KeyCommand*> MapType;
    typedef QList<KeyCommand*> ListType;

    KeyCommandMap(QWidget& aParent);
    ~KeyCommandMap();

    void readFrom(const QSettings& aSrc);
    // The format this application shipped before step A5 (group "keybindings", int
    // triples). The application no longer writes it - command-core's BindingStore owns
    // persistence under "commands" - but the group stays for one release so a downgrade
    // finds its keys, and the legacy tests build fixtures in it.
    void writeTo(QSettings& aDest);
    // Rebuild the two-key index after a binding was written in place (the binding store
    // mirroring its effective bindings onto this table, step A5). The index is what
    // KeyCommandDelivery completes sequences from.
    void refreshSubKeyCommands();

    KeyCommand* get(const QString& aIdentifier) { return mSearchMap[aIdentifier]; }
    const KeyCommand* get(const QString& aIdentifier) const { return mSearchMap[aIdentifier]; }

    const ListType& commands() const { return mCommands; }
    const ListType& subKeyCommands() const { return mSubKeyCommands; }

    // The whole table as plain values, in table order. This map is still the ONE
    // owner of the table; the catalogue is a reader of these rows.
    QVector<KeyRow> rows() const;

private:
    // A command's group: the id the catalogue publishes and the title the dock shows.
    // One group's id (the catalogue's category token, which a language switch must
    // not move) and its translated title. A QString id rather than a literal: the
    // groups that a MENU command belongs to take their token from
    // gui/MenuCommandTable.h, the one declaration of those commands' categories.
    struct KeyGroup {
        QString id;
        QString title;
    };
    void addNewKey(const QString& aKey, const KeyGroup& aGroup, const QString& aName, const ctrl::KeyBinding& aBinding);
    void readValue(const QSettings& aSrc, KeyCommand& aCommand);

    ListType mCommands;
    ListType mSubKeyCommands;
    MapType mSearchMap;
    QWidget& mParent;
};

} // namespace gui

#endif // GUI_KEYCOMMANDMAP_H
