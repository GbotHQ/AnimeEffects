#ifndef GUI_EXPORT_EXPORTPREFERENCES_H
#define GUI_EXPORT_EXPORTPREFERENCES_H

#include <QSize>

namespace gui {

// The export window's remembered size, as settings-only helpers.
//
// They live outside gui::ExportDialog so the persistence can be exercised without
// constructing a window (which needs the whole application's GL and audio stack),
// and so the key and its default exist once.
constexpr int kExportWindowDefaultWidth = 660;
constexpr int kExportWindowDefaultHeight = 720;

QSize exportWindowSize();
void saveExportWindowSize(const QSize& aSize);

} // namespace gui

#endif // GUI_EXPORT_EXPORTPREFERENCES_H
