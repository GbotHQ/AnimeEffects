#include "ctrl/export/ExportTypes.h"

#include <QCoreApplication>

namespace ctrl {
namespace exporting {

QString exportStageName(ExportStage aStage) {
    switch (aStage) {
    case ExportStage::Preparing:
        return QCoreApplication::translate("ExportJob", "Preparing");
    case ExportStage::Rendering:
        return QCoreApplication::translate("ExportJob", "Rendering");
    case ExportStage::Encoding:
        return QCoreApplication::translate("ExportJob", "Encoding");
    case ExportStage::Fitting:
        return QCoreApplication::translate("ExportJob", "Fitting to the size limit");
    case ExportStage::Finalizing:
        return QCoreApplication::translate("ExportJob", "Finishing");
    case ExportStage::Done:
        return QCoreApplication::translate("ExportJob", "Done");
    case ExportStage::Canceled:
        return QCoreApplication::translate("ExportJob", "Canceled");
    case ExportStage::Failed:
        return QCoreApplication::translate("ExportJob", "Failed");
    }
    return QString();
}

} // namespace exporting
} // namespace ctrl
