#include "gui/KeyCommandDelivery.h"

#include <QDebug>
#include <QSettings>

#include "gui/CommandCatalogue.h"
#include "gui/KeyCommandMap.h"

namespace gui {
namespace {

// The setting the general settings dialog writes, and the default this application
// has always used when it is absent.
const char* const kKeyDelaySetting = "generalsettings/keybindings/keyDelay";
constexpr int kDefaultKeyDelayMs = 125;

} // namespace

KeyCommandDelivery::KeyCommandDelivery(CommandCatalogue& aCatalogue, KeyCommandMap& aMap):
    mCatalogue(aCatalogue), mMap(aMap) {
    // The step that turns "the library knows this table" into "the library runs it":
    // one subscriber per command, calling the listeners KeyCommandInvoker used to call.
    // The bindings in force were applied from the store before this by
    // CommandCatalogue::loadBindings; attach does not publish bindings any more (A5).
    mCatalogue.attach(mMap);

    // A KEY TRACE, for a probe and for a human: the dispatcher names every chord it
    // resolved, what it resolved to, and why a repeat was dropped. Off unless
    // AE_KEY_TRACE is set - it prints a line per key event, which is a debugging
    // instrument rather than something to leave on.
    if (qEnvironmentVariableIsSet("AE_KEY_TRACE")) {
        if (commandcore::Dispatcher* resolver = dispatcher()) {
            resolver->setTraceEnabled(true);
            QObject::connect(
                resolver, &commandcore::Dispatcher::trace, resolver,
                [](const QString& aLine) { qInfo().noquote() << "key:" << aLine; }
            );
        }
    }
}

KeyCommandDelivery::~KeyCommandDelivery() = default;

commandcore::Dispatcher* KeyCommandDelivery::dispatcher() const { return mCatalogue.dispatcher(); }

//-------------------------------------------------------------------------------------------------
int KeyCommandDelivery::repeatDelayMsFrom(const QSettings& aSettings) {
    const QVariant stored = aSettings.value(QLatin1String(kKeyDelaySetting));
    return stored.isValid() ? stored.toInt() : kDefaultKeyDelayMs;
}

void KeyCommandDelivery::applyRepeatDelay() {
    QSettings settings;
    applyRepeatDelay(settings);
}

void KeyCommandDelivery::applyRepeatDelay(const QSettings& aSettings) {
    if (commandcore::Dispatcher* resolver = dispatcher())
        resolver->setRepeatDelayMs(repeatDelayMsFrom(aSettings));
}

//-------------------------------------------------------------------------------------------------
std::optional<commandcore::Chord> KeyCommandDelivery::chordFor(const QKeyEvent& aEvent) {
    // A binding is spelled on the unshifted key while Qt delivers the shifted symbol,
    // so the symbol is folded back first (this is the helper the invoker used; the
    // library has no equivalent in 0.1). The conversion itself is the catalogue's, so
    // a key event and the shipped default of the same key are the same chord.
    const int key = (aEvent.modifiers() & Qt::ShiftModifier) ? ctrl::unshiftedKeyForShift(aEvent.key())
                                                             : aEvent.key();
    return CommandCatalogue::chordFor(ctrl::KeyBinding(key, aEvent.modifiers()));
}

commandcore::Dispatcher::KeyPhase KeyCommandDelivery::phaseFor(const QKeyEvent& aEvent) {
    using KeyPhase = commandcore::Dispatcher::KeyPhase;
    const bool release = aEvent.type() == QEvent::KeyRelease;
    if (aEvent.isAutoRepeat())
        return release ? KeyPhase::RepeatRelease : KeyPhase::RepeatPress;
    return release ? KeyPhase::Release : KeyPhase::Press;
}

//-------------------------------------------------------------------------------------------------
bool KeyCommandDelivery::press(const QKeyEvent& aEvent) {
    commandcore::Dispatcher* resolver = dispatcher();
    if (!resolver)
        return false;
    const std::optional<commandcore::Chord> chord = chordFor(aEvent);
    if (!chord)
        return false; // a modifier alone, or a key this application cannot bind

    // A sequence in flight is released by the next key, which is how the invoker
    // treated the command a two-key binding ran.
    releaseSequenceCommand();

    if (completeSequence(aEvent))
        return true;

    // A REPEAT belongs to the press of the same key too: if the key is held and a
    // modifier comes up, every repeat and the release still mean the chord the press
    // armed (holding Shift+Space and letting go of Shift must not turn the drag into
    // Move canvas). Measured live with AE_KEY_TRACE before this rule existed.
    if (aEvent.isAutoRepeat()) {
        const auto armed = mArmed.constFind(chord->key());
        if (armed != mArmed.cend())
            return resolver->dispatch(armed.value(), phaseFor(aEvent));
    }

    // Remember this press as a possible two-key prefix. The invoker remembered every
    // valid key (bound or not), and a bare second key is what completes the form.
    mPrefix = ctrl::KeyBinding(chord->key(), aEvent.modifiers());
    const bool consumed = resolver->dispatch(*chord, phaseFor(aEvent));
    if (consumed && !aEvent.isAutoRepeat())
        mArmed.insert(chord->key(), *chord);
    return consumed;
}

bool KeyCommandDelivery::release(const QKeyEvent& aEvent) {
    commandcore::Dispatcher* resolver = dispatcher();
    if (!resolver)
        return false;
    bool consumed = false;
    // The second key of a two-key binding is not a chord the library knows, so the
    // command it started is released here.
    if (!mSequenceKey.isEmpty()) {
        releaseSequenceCommand();
        consumed = true;
    }
    // A release belongs to the press of the same KEY: that is the command it ends. The
    // chord it would resolve to on its own can name a DIFFERENT command (Shift up before
    // Space gives a bare Space = Move canvas), and the invoker's "release the last
    // command" rule was really this rule.
    int key = aEvent.key();
    if (const std::optional<commandcore::Chord> chord = chordFor(aEvent))
        key = chord->key();
    const auto armed = mArmed.constFind(key);
    if (armed != mArmed.cend()) {
        const commandcore::Chord armedChord = armed.value();
        if (!aEvent.isAutoRepeat())
            mArmed.erase(armed); // still armed through the repeats of a held key
        return resolver->dispatch(armedChord, phaseFor(aEvent));
    }

    if (const std::optional<commandcore::Chord> chord = chordFor(aEvent))
        consumed = resolver->dispatch(*chord, phaseFor(aEvent)) || consumed;
    return consumed;
}

bool KeyCommandDelivery::completeSequence(const QKeyEvent& aEvent) {
    if (!mPrefix.isValidBinding() || (aEvent.modifiers() & ~Qt::KeyboardModifiers(Qt::KeypadModifier)))
        return false;

    ctrl::KeyBinding completed = mPrefix;
    completed.setSubKeyCode(aEvent.key());
    for (const KeyCommandMap::KeyCommand* command : mMap.subKeyCommands()) {
        if (command->invokers.isEmpty() || !command->binding.isValidBinding()
            || !command->binding.matchesExactlyWith(completed)) {
            continue;
        }
        // The prefix is spent whether or not the command runs: it completed a binding.
        mPrefix = ctrl::KeyBinding();
        mSequenceKey = command->key;
        // The command's chord is not in the registry (a two-key binding has no chord
        // form - CommandCatalogue::chordFor refuses it), so it runs by id and the
        // catalogue's subscriber is what delivers the listeners.
        if (commandcore::Registry* registry = mCatalogue.registry())
            registry->execute(CommandCatalogue::idForLegacyKey(command->key));
        return true;
    }
    return false;
}

void KeyCommandDelivery::releaseSequenceCommand() {
    if (mSequenceKey.isEmpty())
        return;
    const QString key = mSequenceKey;
    mSequenceKey.clear();
    if (const KeyCommandMap::KeyCommand* command = mMap.get(key)) {
        for (const auto& releaser : command->releasers)
            releaser();
    }
}

} // namespace gui
