#include "gui/export/FileManagerReveal.h"

#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QUrl>

#if AE_HAVE_DBUS
#include <QDBusConnection>
#include <QDBusMessage>
#endif

namespace gui {

const QString& FileManagerReveal::showItemsService() {
    static const QString name = QStringLiteral("org.freedesktop.FileManager1");
    return name;
}

const QString& FileManagerReveal::showItemsPath() {
    static const QString path = QStringLiteral("/org/freedesktop/FileManager1");
    return path;
}

const QString& FileManagerReveal::showItemsInterface() {
    static const QString name = QStringLiteral("org.freedesktop.FileManager1");
    return name;
}

const QString& FileManagerReveal::showItemsMethod() {
    static const QString name = QStringLiteral("ShowItems");
    return name;
}

FileManagerReveal::FileManagerReveal(QObject* aParent) : QObject(aParent) {}

QString FileManagerReveal::fileUri(const QString& aPath) {
    if (aPath.isEmpty()) return QString();
    return QUrl::fromLocalFile(QFileInfo(aPath).absoluteFilePath()).toString(QUrl::FullyEncoded);
}

bool FileManagerReveal::reveal(const QString& aPath) {
    if (aPath.isEmpty()) return false;
    const QFileInfo file(aPath);
    // Nothing to select when the file is gone (a record whose export was canceled or
    // deleted since): the folder is the only true answer, and "Open destination
    // folder" is what the action says either way.
    if (!file.exists()) {
        openFolder(file.absolutePath());
        return false;
    }
    if (sendShowItems(QStringList{fileUri(aPath)}, QString())) return true;
    openFolder(file.absolutePath());
    return false;
}

bool FileManagerReveal::sendShowItems(const QStringList& aUris, const QString& aStartupId) {
#if AE_HAVE_DBUS
    if (aUris.isEmpty()) return false;
    const QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) return false;
    QDBusMessage message = QDBusMessage::createMethodCall(showItemsService(), showItemsPath(),
                                                          showItemsInterface(), showItemsMethod());
    message << aUris << aStartupId;
    // Blocking, but not forever: the call runs on the GUI thread the dock lives on,
    // and a file manager that never answers must not freeze the window. Two seconds
    // is several times what a local file manager takes to raise its window.
    const QDBusMessage reply = bus.call(message, QDBus::Block, 2000);
    // An error reply means nobody implemented it (or the file manager refused), so
    // the caller falls back to the folder. A successful reply needs no inspection:
    // the interface's contract is that the file is now shown.
    return reply.type() != QDBusMessage::ErrorMessage;
#else
    // No QtDBus on this platform, so there is no FileManager1 to ask: the folder
    // fallback is the whole behaviour here (see the header).
    Q_UNUSED(aUris)
    Q_UNUSED(aStartupId)
    return false;
#endif
}

void FileManagerReveal::openFolder(const QString& aFolderPath) {
    if (aFolderPath.isEmpty()) return;
    const QFileInfo folder(aFolderPath);
    if (!folder.isDir()) return;
    QDesktopServices::openUrl(QUrl::fromLocalFile(folder.absoluteFilePath()));
}

} // namespace gui
