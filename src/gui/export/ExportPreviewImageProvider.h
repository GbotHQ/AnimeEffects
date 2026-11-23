#ifndef GUI_EXPORT_EXPORTPREVIEWIMAGEPROVIDER_H
#define GUI_EXPORT_EXPORTPREVIEWIMAGEPROVIDER_H

#include <QImage>
#include <QMutex>
#include <QMutexLocker>
#include <QQuickImageProvider>

namespace gui {

// The live progress frame, handed to QML as image://exportlive/<revision>.
//
// The revision changes with every delivered frame, so the QML Image reloads;
// the provider itself always returns the latest image. The job emits the frame
// from its worker; ExportQueue forwards it queued to the GUI thread, where the
// controller stores it. requestImage may still run on the render thread of a
// threaded scene graph, so the image is guarded by a mutex rather than relying on
// QQuickWidget's current render loop.
class ExportPreviewImageProvider : public QQuickImageProvider {
public:
    ExportPreviewImageProvider() : QQuickImageProvider(QQuickImageProvider::Image) {}

    QImage requestImage(const QString&, QSize* aSize, const QSize&) override {
        QMutexLocker locker(&mMutex);
        if (aSize) *aSize = mImage.size();
        return mImage;
    }

    void setImage(const QImage& aImage) {
        QMutexLocker locker(&mMutex);
        mImage = aImage;
    }

private:
    QMutex mMutex;
    QImage mImage;
};

} // namespace gui

#endif // GUI_EXPORT_EXPORTPREVIEWIMAGEPROVIDER_H
