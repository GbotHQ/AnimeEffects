#ifndef GUI_EXPORT_EXPORTQUEUESTORE_H
#define GUI_EXPORT_EXPORTQUEUESTORE_H

#include <QString>

namespace core {
class Project;
}

namespace gui {
namespace exportstore {

// Writes an immutable ProjectSaver snapshot (no thumbnail) atomically through a
// sibling temporary file. Used by the settings preview, which renders a
// throwaway file in its own temporary directory; the export queue itself keeps
// its frozen state in memory and never calls this.
bool saveProjectSnapshot(const QString& aPath, const core::Project& aProject,
                         QString* oError = nullptr);

} // namespace exportstore
} // namespace gui

#endif // GUI_EXPORT_EXPORTQUEUESTORE_H
