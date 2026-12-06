#ifndef GUI_KEYCOMMANDDELIVERY_H
#define GUI_KEYCOMMANDDELIVERY_H

#include <QHash>
#include <QKeyEvent>
#include <QString>

#include <optional>

#include "commandcore/chord.h"
#include "commandcore/dispatcher.h"

#include "ctrl/KeyBinding.h"

class QSettings;

namespace gui {

class CommandCatalogue;
class KeyCommandMap;

// THE APPLICATION'S KEY PATH (command-core migration, step A2).
//
// It replaces gui::KeyCommandInvoker, and it owns nothing the library already owns:
// the chord type, the resolver, the auto-repeat policy and the rate gate are
// command-core's. What stays here is the part that is this application's:
//
//   * a Qt KEY EVENT turned into a chord. command-core 0.1 has no
//     `Chord::fromKeyEvent`, so a key press is built as a ctrl::KeyBinding (which folds
//     Shift's symbol back onto its key - see ctrl::unshiftedKeyForShift - because a
//     binding is SPELLED on the unshifted key while Qt DELIVERS BraceRight) and then
//     converted by gui::CommandCatalogue::chordFor, the same conversion the shipped
//     table goes through. One conversion, so an event and a default cannot disagree
//     about what "Shift+]" is.
//   * the auto-repeat THROTTLE's value: `generalsettings/keybindings/keyDelay`
//     (default 125 ms), the setting this window has always read, pushed onto
//     `Dispatcher::repeatDelayMs`. The *policy* - which commands may repeat at all -
//     is `CommandSpec::repeats` on the catalogue, not a list here.
//   * the two-key form (`Ctrl+Q` then `P`) this application has shipped since the
//     settings format existed. command-core models one combination per binding, so the
//     second key is completed HERE and the command runs through the registry. A4/A5
//     decide whether the form survives the binding editor's replacement.
//
// DELIVERY IS MANUAL, AND THERE IS NO EVENT FILTER. `Dispatcher::Install::Manual`
// means the window keeps the event, and this class is called from
// MainWindow::keyPressEvent. That is what keeps a text field's keys its own: in a
// widgets application Qt's focus walk delivers a key to the focus widget FIRST, and
// this window's handler only ever sees what the walk left over - a QLineEdit accepts
// "x" and Enter, so the dispatcher never sees them. A QQuickWindow has the opposite
// rule (one window receives everything), which is why command-core also offers
// `Install::Shortcuts` and a typing context; neither is needed here, and
// tests/command_dispatch.cpp measures the difference.
class KeyCommandDelivery {
public:
    // `aMap` is the table whose listeners this delivers: the catalogue subscribes one
    // handler per command to the registry here, so construct this AFTER every panel has
    // registered its listeners through KeyCommandMap, and keep the map alive for as
    // long as this object is.
    KeyCommandDelivery(CommandCatalogue& aCatalogue, KeyCommandMap& aMap);
    ~KeyCommandDelivery();

    KeyCommandDelivery(const KeyCommandDelivery&) = delete;
    KeyCommandDelivery& operator=(const KeyCommandDelivery&) = delete;

    // A window's keyPressEvent/keyReleaseEvent hand the event here first. True means a
    // command owned the key: the window consumes the event and does nothing else.
    // False means no command holds it, and it belongs to whatever the focus walk
    // already gave it to.
    bool press(const QKeyEvent& aEvent);
    bool release(const QKeyEvent& aEvent);

    // The table changed under us (KeyBindingDialog wrote the accepted rows back into
    // KeyCommandMap): publish them again, so a rebind takes effect on the next key
    // rather than at the next launch.
    void syncBindings();

    commandcore::Dispatcher* dispatcher() const;

    // The held-key throttle, in milliseconds, from the application's own setting: the
    // same key the general settings dialog writes, so a value the user chose still
    // applies. 0 (a setting the dialog allows) delivers every repeat.
    static int repeatDelayMsFrom(const QSettings& aSettings);
    void applyRepeatDelay(); // the stored settings
    void applyRepeatDelay(const QSettings& aSettings);

    // The chord a Qt key event means, or nothing for a key this application cannot
    // bind (a modifier alone, a media key). Shift's symbol is folded onto its key.
    static std::optional<commandcore::Chord> chordFor(const QKeyEvent& aEvent);
    // A press/release the platform repeated gets RepeatPress/RepeatRelease, which is
    // what the dispatcher's repeat policy is written against.
    static commandcore::Dispatcher::KeyPhase phaseFor(const QKeyEvent& aEvent);

private:
    // The second key of a stored two-key binding: true when it completed one and the
    // command has run. Also releases the command a sequence started, on the next key.
    bool completeSequence(const QKeyEvent& aEvent);
    void releaseSequenceCommand();

    CommandCatalogue& mCatalogue;
    KeyCommandMap& mMap;
    // The key a two-key binding starts with (the pre-library prefix), and the table
    // key of the command a completed sequence ran (kept as the key, not the command
    // pointer, so this header stays free of KeyCommandMap's nested type), so that
    // command's releasers still fire.
    ctrl::KeyBinding mPrefix;
    QString mSequenceKey;
    // THE CHORD EACH HELD KEY ARMED, by the key it was pressed with. A release belongs
    // to the press of the same KEY, not to the same chord: a user who lets go of Shift
    // before Space delivers a bare Space on the release, which is Move canvas - so a
    // resolution by chord would end the wrong command and leave Shift+Space (rotate)
    // armed forever. Keyed by the chord's own key code, which is the folded one.
    QHash<int, commandcore::Chord> mArmed;
};

} // namespace gui

#endif // GUI_KEYCOMMANDDELIVERY_H
