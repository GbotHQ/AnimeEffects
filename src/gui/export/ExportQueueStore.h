#ifndef GUI_EXPORT_EXPORTQUEUESTORE_H
#define GUI_EXPORT_EXPORTQUEUESTORE_H

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QVector>

#include "ctrl/export/ExportTypes.h"
#include "media/AudioMixer.h"

namespace core {
class Project;
}

namespace gui {
namespace exportstore {

// Lossless JSON forms for a queued export. The manifest stores these so a job
// survives an application restart without the document that created it.
QJsonObject specToJson(const ctrl::exporting::ExportSpec& aSpec);
bool specFromJson(const QJsonObject& aObject, ctrl::exporting::ExportSpec& aSpec,
                  QString* oError = nullptr);

QJsonArray tracksToJson(const QVector<media::AudioMixer::Track>& aTracks);
bool tracksFromJson(const QJsonArray& aArray, QVector<media::AudioMixer::Track>& aTracks,
                    QString* oError = nullptr);

// Writes an immutable ProjectSaver snapshot (no thumbnail) atomically through a
// sibling temporary file. The project stays on the calling thread; the file is
// then independent of it.
bool saveProjectSnapshot(const QString& aPath, const core::Project& aProject,
                         QString* oError = nullptr);

// Reads only the header: signature, little-endian marker and format version.
// Cheap enough to validate a restored queue on startup without GL.
bool validateProjectSnapshot(const QString& aPath, QString* oError = nullptr);

} // namespace exportstore
} // namespace gui

#endif // GUI_EXPORT_EXPORTQUEUESTORE_H
