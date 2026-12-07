#ifndef GUI_MENUCOMMANDTABLE_H
#define GUI_MENUCOMMANDTABLE_H

#include <QString>
#include <QVector>

namespace gui {

// THE HEADER MENU'S COMMAND DECLARATION (command-core migration, step A3).
//
// Until this step the menu had its own registry: gui::MainMenuBar held a QHash of
// MenuCommands keyed by camelCase ids ("newProject", "saveProject"), tr()'d its own
// titles, and nothing joined them to the key table - the key table's "SaveProject"
// and the menu's "saveProject" were one verb with two names, plus the catalogue's
// kebab id as a third.
//
// Now there is one declaration per command, and this table is where the header menu's
// commands are declared. A row's `id` is the catalogue id AND the QML `commandId:`
// literal: the same string, so there is no mapping left to drift. The title and
// category are the command's title and category everywhere it appears (the menu row,
// the catalogue's grouping, and - for the rows the key table also declares - the
// key-bindings list), which is why a row carries ONE title instead of each surface
// carrying its own.
//
// THE THREE COMMANDS A KEY AND A MENU ROW SHARE (undo, redo, save-project) are rows
// here like every other one, marked `sharedWithKeyTable`: their chords and their
// auto-repeat policy are the key table's, and their words are this table's (the key
// table asks for them through menuCommandTitle/menuCategoryTitle), so the Edit/File
// menu rows and the key-bindings list cannot disagree.
//
// Every title is spelled QT_TRANSLATE_NOOP with the context it ALREADY ships in, so
// moving the source string out of gui::MainMenuBar's tr() calls does not orphan the
// five catalogs: a context is a catalog key, and an entry under a different one
// silently falls back to English (AGENTS.md). The Panels rows name the docks, whose
// titles live in gui::MainWindow's context; Assets keeps gui::MainMenuBar's context
// because its word already ships there (it was Edit's row), and the window registers
// that dock with menuCommandTitle, so the tab and the row are still one message.
struct MenuCommandRow {
    const char* id;
    const char* title;
    const char* context;
    const char* category;
    bool checkable;
    // Declared by gui::KeyCommandMap as well: this row supplies its words and its
    // category, and the catalogue must NOT add a second command spec for the id.
    bool sharedWithKeyTable;
};

// The categories the header menus group their rows by ("file", "edit", ...). Their
// titles are the menus' own titles, from the same context, so the catalogue's
// category list and the menu bar cannot name one group two ways.
struct MenuCategoryRow {
    const char* id;
    const char* title;
    const char* context;
};

// Every command the header menu shows, in "menus first" table order.
const QVector<MenuCommandRow>& menuCommandRows();
// The categories the menus group by, in menu-bar order.
const QVector<MenuCategoryRow>& menuCategories();

// Lookups answer null / an empty string for an id this table does not declare.
const MenuCommandRow* menuCommandRow(const QString& aId);
const MenuCategoryRow* menuCategoryRow(const QString& aId);
// The translated title. Empty for an id the table does not declare - the caller must
// treat that as "this command has no menu row", never as a row with no words.
QString menuCommandTitle(const QString& aId);
// The menu's category token ("edit"), and its translated title ("Edit"). Empty when
// the table does not declare the id/category.
QString menuCommandCategory(const QString& aId);
QString menuCategoryTitle(const QString& aId);

} // namespace gui

#endif // GUI_MENUCOMMANDTABLE_H
