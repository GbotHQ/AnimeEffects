#ifndef GUI_EXPORT_EXPORTPREVIEW_H
#define GUI_EXPORT_EXPORTPREVIEW_H

#include <QObject>
#include <QPointer>
#include <QString>
#include <QTemporaryDir>
#include <QVariantList>

#include <atomic>
#include <memory>

#include "ctrl/export/ExportTypes.h"
#include "gui/export/ExportQueue.h"

class QOpenGLContext;
class QOffscreenSurface;
class QThread;

namespace core {
class Project;
}

namespace gui {


// The settings page's filmstrip: what the file will contain, drawn by the same
// renderer the export uses.
//
// It samples up to three output frames (first, middle, last) at a thumbnail
// resolution and publishes them as file URLs the scene can show. Each request
// snapshots the document with ProjectSaver and renders that immutable file on a
// worker with an INDEPENDENT offscreen context (loaded through ProjectLoader),
// so the preview never touches the live document's GL resources or races the
// viewport. The export queue serialization (`setQueue`) is kept: one render
// worker at a time, and a queue item starting stops the preview.
//
// Preview rules that keep it honest:
//   - the plan is the form's own ExportPlan, not a second guess at the output;
//   - the fit/padding is applied with the same rule the sink uses, so an
//     exact-size destination shows its margins;
//   - a request whose pixels would be identical (a filename edit, a collision
//     policy) does not re-render;
//   - the newest request wins; a render in flight is cancelled at the next
//     frame boundary and its result is discarded.
class ExportPreview : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList frames READ frames NOTIFY framesChanged)
    // An open document and a usable temp store: without both there is nothing
    // to snapshot, and the scene hides the strip rather than showing a hole.
    Q_PROPERTY(bool available READ available NOTIFY renderingChanged)
    Q_PROPERTY(bool rendering READ rendering NOTIFY renderingChanged)
    // The shape of the artifact, known before the first frame arrives: the
    // scene draws its placeholders at the output's own aspect ratio.
    Q_PROPERTY(int sampleCount READ sampleCount NOTIFY shapeChanged)
    Q_PROPERTY(qreal aspect READ aspect NOTIFY shapeChanged)
    // Why the strip is empty, when it is. Empty while a render is in flight.
    Q_PROPERTY(QString errorText READ errorText NOTIFY errorTextChanged)

public:
    explicit ExportPreview(QObject* aParent = nullptr);
    ~ExportPreview() override;

    // The live document to snapshot. Null disables the strip.
    void setProject(core::Project* aProject) { mProject = aProject; }
    // Compatibility no-op: previews use an independent offscreen context now.
    void setShareContext(QOpenGLContext* aContext) { mShareContext = aContext; }
    // The export queue shares the viewport's textures with this preview. A
    // request is refused while any queue item runs, and a queue item starting
    // stops the preview before its worker makes the shared context current.
    void setQueue(ExportQueue* aQueue);

    QVariantList frames() const { return mFrames; }
    bool available() const;
    bool rendering() const { return mThread != nullptr; }
    int sampleCount() const { return mSampleCount; }
    qreal aspect() const { return mAspect; }
    QString errorText() const { return mErrorText; }

    // Ask for the plan's sample frames. May be called on every form change: the
    // visual signature guard drops requests that could not change the pixels.
    void request(const ctrl::ExportPlan& aPlan, const ctrl::ExportRequest& aRequest);

    // Blocking. The export path calls this before it enqueues the job, because
    // the two workers would otherwise share textures at the same time. It also
    // drops a queued request: a stop is not a request to continue.
    Q_INVOKABLE void stopNow();

signals:
    void framesChanged();
    void renderingChanged();
    void shapeChanged();
    void errorTextChanged();

private:
    struct Job {
        ctrl::ExportPlan plan;
        ctrl::ExportRequest request;
        int sourceFps = 24;
        QList<int> outputFrames;
        quint64 generation = 0;
        QString signature;
        QString snapshotPath;
    };
    struct Result {
        QVariantList frames;
        QString error;
        quint64 generation = 0;
    };

    static void renderJob(const Job& aJob, const QString& aDirectory,
                          std::atomic<bool>& aCancel, Result& aResult, QOpenGLContext* aContext,
                          QOffscreenSurface* aSurface);
    void cleanupSnapshots();
    void startNext();
    void onThreadFinished();
    void setError(const QString& aText);

    core::Project* mProject = nullptr;
    QOpenGLContext* mShareContext = nullptr;
    QPointer<ExportQueue> mQueue;
    QOffscreenSurface* mWorkerSurface = nullptr;

    QVariantList mFrames;
    QString mErrorText;
    int mSampleCount = 0;
    qreal mAspect = 1.0;

    QTemporaryDir mTempDir;
    quint64 mGeneration = 0;
    QString mSignature;

    QThread* mThread = nullptr;
    std::shared_ptr<std::atomic<bool>> mCancel;
    std::shared_ptr<Result> mResult;

    bool mHasPending = false;
    Job mPending;
};

} // namespace gui

#endif // GUI_EXPORT_EXPORTPREVIEW_H
