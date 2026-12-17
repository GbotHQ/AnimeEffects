#include "gui/export/ExportQueueStore.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>

#include "ctrl/ProjectSaver.h"

namespace gui {
namespace exportstore {

namespace {

QString trStore(const char* aText) {
    return QCoreApplication::translate("gui::ExportQueueStore", aText);
}

} // namespace

bool saveProjectSnapshot(const QString& aPath, const core::Project& aProject,
                         QString* oError) {
    if (aPath.isEmpty()) {
        if (oError) *oError = trStore("The preview snapshot path is empty.");
        return false;
    }
    const QFileInfo info(aPath);
    const QString directory = info.absolutePath();
    if (!directory.isEmpty() && !QDir().mkpath(directory)) {
        if (oError) *oError = trStore("The preview snapshot folder could not be created.");
        return false;
    }
    const QString tempPath = aPath + QStringLiteral(".tmp");
    QFile::remove(tempPath);
    ctrl::ProjectSaver saver;
    if (!saver.save(tempPath, aProject, QImage())) {
        QFile::remove(tempPath);
        if (oError) {
            const QString detail = saver.log();
            *oError = detail.isEmpty()
                          ? trStore("The preview snapshot could not be saved.")
                          : trStore("The preview snapshot could not be saved. (%1)").arg(detail);
        }
        return false;
    }
    if (!QFileInfo::exists(tempPath)) {
        if (oError) *oError = trStore("The preview snapshot was not written.");
        return false;
    }
    if (QFile::exists(aPath)) QFile::remove(aPath);
    if (!QFile::rename(tempPath, aPath)) {
        QFile::remove(tempPath);
        if (oError) *oError = trStore("The preview snapshot could not be finalized.");
        return false;
    }
    return true;
}

} // namespace exportstore
} // namespace gui
