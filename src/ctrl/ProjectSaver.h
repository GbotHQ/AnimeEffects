#ifndef CTRL_PROJECTSAVER_H
#define CTRL_PROJECTSAVER_H

#include <QImage>
#include <QString>
#include "util/StreamWriter.h"
#include "core/Project.h"

namespace ctrl {

class ProjectSaver {
public:
    ProjectSaver();
    // aThumbnail is stored as a PNG in the project's THMB block; a null image
    // writes the block with format "none", which still keeps the layout fixed.
    bool save(const QString& aFilePath, const core::Project& aProject,
              const QImage& aThumbnail = QImage());
    QString log() const { return mLog; }

private:
    bool writeHeader(util::StreamWriter& aWriter);
    bool writeGlobalBlock(util::StreamWriter& aWriter, const core::Project& aProject);
    bool writeAudioBlock(util::StreamWriter& aWriter, const core::Project& aProject);
    bool writeThumbnailBlock(util::StreamWriter& aWriter, const QImage& aThumbnail);
    QString mLog;
};

} // namespace ctrl

#endif // CTRL_PROJECTSAVER_H
