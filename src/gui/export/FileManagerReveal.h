#ifndef GUI_EXPORT_FILEMANAGERREVEAL_H
#define GUI_EXPORT_FILEMANAGERREVEAL_H

#include <QObject>
#include <QString>
#include <QStringList>

namespace gui {

// Reveals a written file in the desktop's file manager, with the file SELECTED.
//
// A file URL is not enough: `QDesktopServices::openUrl(QUrl::fromLocalFile(file))`
// (or TS/QML's `Qt.openUrlExternally("file://...")`) hands the desktop a path that
// a file manager opens as a FOLDER and stops there - the file the user just wrote
// is not selected, which is the whole point of the action. The interface the
// freedesktop file managers actually implement is
//
//     org.freedesktop.FileManager1.ShowItems(QStringList uris, QString startup_id)
//
// on service and path `org.freedesktop.FileManager1`, so that is the primary path.
// The startup id is empty on purpose: this is not a launch the user is waiting for,
// so there is no focus-stealing token to pass and no window to activate.
//
// NOT EVERY DESKTOP IMPLEMENTS IT - no session bus at all (a bare TTY, macOS,
// Windows, or a D-Bus session this process cannot see), no service owning the name,
// or a file manager that answers with an error. Then the parent FOLDER is opened
// with QDesktopServices, which is the best such a desktop can do; the file is then
// shown but not selected, instead of not being shown at all. A file that is no
// longer on disk has nothing to select either, so it takes the same fallback.
//
// The two protected hooks are the gate's seam: the row action is asserted against
// the call this class WOULD send, so the test needs neither a session bus nor a
// file manager running, and the fallback is asserted the same way.
class FileManagerReveal : public QObject {
    Q_OBJECT
public:
    explicit FileManagerReveal(QObject* aParent = nullptr);

    // What ShowItems addresses the call by. Static (and separate from the send) so
    // a gate compares the wire form of the call without a bus.
    static const QString& showItemsService();
    static const QString& showItemsPath();
    static const QString& showItemsInterface();
    static const QString& showItemsMethod();

    // "file:///..." for a local path: the argument form ShowItems takes. Fully
    // encoded, because the string crosses a D-Bus boundary as an opaque URI.
    static QString fileUri(const QString& aPath);

    // Show `aPath` in the file manager, selected when the file manager takes it.
    // Returns true only when the file was handed over; false means the folder
    // fallback ran (the file was gone, or the desktop has no FileManager1).
    Q_INVOKABLE bool reveal(const QString& aPath);

protected:
    // Send the call. False when no file manager took it: no session bus, no owner
    // of the service name, an error reply, or a timeout.
    virtual bool sendShowItems(const QStringList& aUris, const QString& aStartupId);
    // The fallback: the parent folder, handed to the desktop's own handler.
    virtual void openFolder(const QString& aFolderPath);
};

} // namespace gui

#endif // GUI_EXPORT_FILEMANAGERREVEAL_H
