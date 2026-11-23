#ifndef GUI_EXPORT_EXPORTPREVIEW_H
#define GUI_EXPORT_EXPORTPREVIEW_H

#include <QObject>
#include <QString>
#include <QTemporaryDir>
#include <QVariantList>

#include <atomic>
#include <memory>

#include "ctrl/export/ExportTypes.h"

class QOpenGLContext;
class QThread;

namespace core {
class Project;
}

namespace gui {

// The settings page's filmstrip: what the file will contain, drawn by the same
// renderer the export uses.
//
// It samples up to three output frames (first, middle, last) at a thumbnail
// resolution and publishes them as file URLs the scene can show. The render runs
// on its own thread with an offscreen context SHARING the viewport's, exactly as
// the export worker does: both read the live document's GL resources, so they
// must never overlap - the dialog stops this one before the job starts
// (`stopNow`), and the modal window means the document cannot change meanwhile.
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
    // A document and a shared GL context: without both there is nothing to draw
    // with, and the scene hides the strip rather than showing an empty hole.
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

    // The live document and the viewport context a worker shares. Either being
    // null disables the strip (a headless caller has no GL to draw with).
    void setProject(core::Project* aProject) { mProject = aProject; }
    void setShareContext(QOpenGLContext* aContext) { mShareContext = aContext; }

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
    };
    struct Result {
        QVariantList frames;
        QString error;
        quint64 generation = 0;
    };

    static void renderJob(core::Project* aProject, QOpenGLContext* aShareContext, const Job& aJob,
                          const QString& aDirectory, std::atomic<bool>& aCancel, Result& aResult);
    void startNext();
    void onThreadFinished();
    void setError(const QString& aText);

    core::Project* mProject = nullptr;
    QOpenGLContext* mShareContext = nullptr;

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
