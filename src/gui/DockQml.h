#ifndef GUI_DOCKQML_H
#define GUI_DOCKQML_H

#include <QFile>
#include <QString>
#include <QUrl>

namespace gui {

/// The scene URL for one dock QML file.
///
/// The application compiles the scenes into the qrc module. The offscreen tests
/// build DockHost without that resource bundle, so they define AE_DOCK_QML_DIR
/// and fall back to the source tree when the resource is not registered. A
/// packaged build never has the define and always uses qrc, so a missing scene
/// is a real error there rather than a silent file: fallback.
inline QUrl dockQmlUrl(const char* aName) {
#ifdef AE_DOCK_QML_DIR
    const QString resource = QStringLiteral(":/AnimeEffects/Dialogs/qml/")
                             + QLatin1String(aName);
    if (!QFile::exists(resource)) {
        return QUrl::fromLocalFile(QStringLiteral(AE_DOCK_QML_DIR "/")
                                   + QLatin1String(aName));
    }
#endif
    return QUrl(QStringLiteral("qrc:/AnimeEffects/Dialogs/qml/") + QLatin1String(aName));
}

} // namespace gui

#endif // GUI_DOCKQML_H
