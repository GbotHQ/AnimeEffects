#include "gui/export/ExportPreferences.h"

#include <QSettings>
#include <QString>

namespace gui {

QSize exportWindowSize() {
    const QSize remembered = QSettings().value(QStringLiteral("exportdialog/size")).toSize();
    return remembered.isValid() && remembered.width() > 0
               ? remembered
               : QSize(kExportWindowDefaultWidth, kExportWindowDefaultHeight);
}

void saveExportWindowSize(const QSize& aSize) {
    QSettings().setValue(QStringLiteral("exportdialog/size"), aSize);
}

} // namespace gui
