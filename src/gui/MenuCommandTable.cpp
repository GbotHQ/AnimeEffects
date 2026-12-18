#include "gui/MenuCommandTable.h"

#include <QCoreApplication>

namespace gui {
namespace {

// The menu's categories, in menu-bar order, then the two the Preferences/Help menus
// use. The key table's own groups (timeline, view, tools) are NOT here: those
// commands have no menu row, and their group is the key list's.
const MenuCategoryRow kCategories[] = {
    {"file", QT_TRANSLATE_NOOP("gui::MainMenuBar", "File"), "gui::MainMenuBar"},
    {"edit", QT_TRANSLATE_NOOP("gui::MainMenuBar", "Edit"), "gui::MainMenuBar"},
    {"panels", QT_TRANSLATE_NOOP("gui::MainMenuBar", "Panels"), "gui::MainMenuBar"},
    {"preferences", QT_TRANSLATE_NOOP("gui::MainMenuBar", "Preferences"), "gui::MainMenuBar"},
    {"help", QT_TRANSLATE_NOOP("gui::MainMenuBar", "Help"), "gui::MainMenuBar"},
};

// THE COMMANDS, in the order the menus show them. The QML scene owns the placement
// (which menu, which separator, the Open recent submenu); this table owns what the
// command IS. A row's id is the QML `commandId:` literal, spelled once.
//
// "Undo"/"Redo"/"Save project" are also key commands (Ctrl+Z, Ctrl+Shift+Z, Ctrl+S),
// so they are marked sharedWithKeyTable: they are declared once, here, and
// gui::KeyCommandMap reads their words and category from this table rather than
// keeping a second copy that could drift.
const MenuCommandRow kCommands[] = {
    // ---- File ---------------------------------------------------------------
    {"new-project", QT_TRANSLATE_NOOP("gui::MainMenuBar", "New project"), "gui::MainMenuBar", "file", false, false},
    {"open-project", QT_TRANSLATE_NOOP("gui::MainMenuBar", "Open project"), "gui::MainMenuBar", "file", false, false},
    {"save-project", QT_TRANSLATE_NOOP("gui::MainMenuBar", "Save project"), "gui::MainMenuBar", "file", false, true},
    {"save-project-as",
     QT_TRANSLATE_NOOP("gui::MainMenuBar", "Save project as"),
     "gui::MainMenuBar",
     "file",
     false,
     false},
    {"export-project",
     QT_TRANSLATE_NOOP("gui::MainMenuBar", "Export project as"),
     "gui::MainMenuBar",
     "file",
     false,
     false},
    {"quick-export",
     QT_TRANSLATE_NOOP("gui::MainMenuBar", "Quickly export as..."),
     "gui::MainMenuBar",
     "file",
     false,
     false},
    {"export-again", QT_TRANSLATE_NOOP("gui::MainMenuBar", "Export again"), "gui::MainMenuBar", "file", false, false},
    {"close-project",
     QT_TRANSLATE_NOOP("gui::MainMenuBar", "Close project"),
     "gui::MainMenuBar",
     "file",
     false,
     false},

    // ---- Edit ---------------------------------------------------------------
    {"undo", QT_TRANSLATE_NOOP("gui::MainMenuBar", "Undo"), "gui::MainMenuBar", "edit", false, true},
    {"redo", QT_TRANSLATE_NOOP("gui::MainMenuBar", "Redo"), "gui::MainMenuBar", "edit", false, true},
    {"project-settings",
     QT_TRANSLATE_NOOP("gui::MainMenuBar", "Project settings"),
     "gui::MainMenuBar",
     "edit",
     false,
     false},

    // ---- Panels (checkable: the row shows whether its dock is up) -----------
    // The five titles are the DOCKS' titles, which live in gui::MainWindow's catalog
    // because the dock tab and the menu row are the same word.
    {"panel-tools", QT_TRANSLATE_NOOP("gui::MainWindow", "Tools"), "gui::MainWindow", "panels", true, false},
    {"panel-properties",
     QT_TRANSLATE_NOOP("gui::MainWindow", "Properties"),
     "gui::MainWindow",
     "panels",
     true,
     false},
    {"panel-exports", QT_TRANSLATE_NOOP("gui::MainWindow", "Exports"), "gui::MainWindow", "panels", true, false},
    {"panel-rig", QT_TRANSLATE_NOOP("gui::MainWindow", "Rig"), "gui::MainWindow", "panels", true, false},
    // "Assets" keeps the gui::MainMenuBar context it shipped in as Edit's row: a
    // context is a catalog key, and the five catalogs already translate the word
    // there. The dock registers its tab with THIS entry (menuCommandTitle), so the
    // tab and the Panels row stay one word.
    {"panel-assets", QT_TRANSLATE_NOOP("gui::MainMenuBar", "Assets"), "gui::MainMenuBar", "panels", true, false},
    {"panel-animation",
     QT_TRANSLATE_NOOP("gui::MainWindow", "Animation"),
     "gui::MainWindow",
     "panels",
     true,
     false},

    // ---- Preferences --------------------------------------------------------
    {"settings", QT_TRANSLATE_NOOP("gui::MainMenuBar", "Settings"), "gui::MainMenuBar", "preferences", false, false},
    {"keybindings",
     QT_TRANSLATE_NOOP("gui::MainMenuBar", "Keybindings"),
     "gui::MainMenuBar",
     "preferences",
     false,
     false},

    // ---- Help ---------------------------------------------------------------
    {"about", QT_TRANSLATE_NOOP("gui::MainMenuBar", "About AnimeEffects"), "gui::MainMenuBar", "help", false, false},
    {"check-updates",
     QT_TRANSLATE_NOOP("gui::MainMenuBar", "Check for updates"),
     "gui::MainMenuBar",
     "help",
     false,
     false},
    {"telemetry",
     QT_TRANSLATE_NOOP("gui::MainMenuBar", "System telemetry"),
     "gui::MainMenuBar",
     "help",
     false,
     false},

    // ---- The one top-level BUTTON in the bar (see HeaderBar.qml) ------------
    {"donate", QT_TRANSLATE_NOOP("gui::MainMenuBar", "Donate"), "gui::MainMenuBar", "help", false, false},
};

QString translated(const char* aContext, const char* aText) {
    return aText ? QCoreApplication::translate(aContext, aText) : QString();
}

} // namespace

const QVector<MenuCommandRow>& menuCommandRows() {
    static const QVector<MenuCommandRow> rows = [] {
        QVector<MenuCommandRow> table;
        for (const MenuCommandRow& row : kCommands)
            table.push_back(row);
        return table;
    }();
    return rows;
}

const QVector<MenuCategoryRow>& menuCategories() {
    static const QVector<MenuCategoryRow> rows = [] {
        QVector<MenuCategoryRow> table;
        for (const MenuCategoryRow& row : kCategories)
            table.push_back(row);
        return table;
    }();
    return rows;
}

const MenuCommandRow* menuCommandRow(const QString& aId) {
    for (const MenuCommandRow& row : menuCommandRows()) {
        if (aId == QLatin1String(row.id))
            return &row;
    }
    return nullptr;
}

const MenuCategoryRow* menuCategoryRow(const QString& aId) {
    for (const MenuCategoryRow& row : kCategories) {
        if (aId == QLatin1String(row.id))
            return &row;
    }
    return nullptr;
}

QString menuCommandTitle(const QString& aId) {
    const MenuCommandRow* row = menuCommandRow(aId);
    return row ? translated(row->context, row->title) : QString();
}

QString menuCommandCategory(const QString& aId) {
    const MenuCommandRow* row = menuCommandRow(aId);
    return row ? QString::fromLatin1(row->category) : QString();
}

QString menuCategoryTitle(const QString& aId) {
    const MenuCategoryRow* row = menuCategoryRow(aId);
    return row ? translated(row->context, row->title) : QString();
}

} // namespace gui
