#ifndef GUI_KEYROW_H
#define GUI_KEYROW_H

#include <QString>

#include "ctrl/KeyBinding.h"

namespace gui {

// One row of KeyCommandMap's shipped table, as plain values.
//
// KeyCommandMap owns the table, but its header pulls in <QShortcut> and a QObject
// base, so a widget-free unit cannot include it (gui/qml/KeyBindingEditorModel.h states
// the same rule for itself). This struct is the seam: the map hands its rows out as
// these, and gui/CommandCatalogue turns them into the command-core catalogue without
// ever seeing the map.
struct KeyRow {
    // The id the settings file stores ("SaveProject"). It is an input, not an id any
    // more: gui/CommandCatalogue maps it to the command's kebab id.
    QString key;
    // The untranslated group token ("general"). A category id must not change when
    // the user switches the UI language, which is why the map carries both forms.
    QString groupKey;
    // The translated group title the key-bindings form shows ("General").
    QString group;
    QString label;
    // The binding in force (the shipped default, or the user's override once
    // KeyCommandMap::readFrom has run) and the shipped default it was seeded with.
    ctrl::KeyBinding binding;
    ctrl::KeyBinding defaultBinding;
};

} // namespace gui

#endif // GUI_KEYROW_H
