#include "gui/ExportDialog.h"

#include "gui/DialogPlacement.h"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWidget>
#include <QOpenGLContext>
#include <QPainterPath>
#include <QRegion>
#include <QResizeEvent>
#include <QScreen>
#include <QShowEvent>
#include <QSettings>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QWindow>

#if AE_HAVE_XCB
#include <xcb/xcb.h>
#endif

#include "ctrl/ExportTarget.h"
#include "gui/export/DestinationListModel.h"
#include "gui/export/ExportHistoryModel.h"
#include "gui/export/ExportPreferences.h"
#include "gui/export/ExportJobController.h"
#include "gui/export/ExportQueueModel.h"
#include "gui/export/ExportPreview.h"
#include "gui/export/ExportPreviewImageProvider.h"
#include "gui/export/ExportQueue.h"
#include "gui/qml/QmlTheme.h"
#include "gui/theme/Colors.h"

#include <algorithm>
#include <cstdlib>

namespace gui {

namespace {
constexpr int kMinimumWidth = 560;
// The settings page is the tall one; the result and progress pages are not,
// and the window must be ABLE to shrink to them (the minimum used to pin every
// page at 520, which is what left the result page airy).
constexpr int kMinimumHeight = 280;
// The transparent margin around the rounded card, in logical pixels. The QML
// root draws the card at this inset (ExportDialog.qml's own `cardInset`), so the
// shadow has room outside the card and the window is still one rectangle. Both
// numbers must agree: the dialog's minimum and remembered size are about the
// CARD, not the margin.
constexpr int kCardInset = 24;

// X11 composites a window's alpha channel only while a compositor owns the
// screen's _NET_WM_CM_S<n> selection. MEASURED under Xvfb (no compositor): an
// alpha format is assigned, yet the margin around the card comes out as a grey
// rectangle. The same check HeaderBar already makes for its popup alpha; with
// no compositor the card's margin is painted in the theme's base instead, which
// looks like a dark frame rather than a broken window.
bool platformCompositesAlpha(int aScreen) {
    // A testing override. The selection check below is the standard one, but
    // MEASURED: picom v13 redirects the screen while leaving _NET_WM_CM_S0
    // unowned, so a run that needs either path must be able to say which.
    const QString override = qEnvironmentVariable("AE_EXPORT_CARD_ALPHA");
    if (override == QLatin1String("1")) return true;
    if (override == QLatin1String("0")) return false;

    const QString platform = QGuiApplication::platformName();
    if (platform.startsWith(QLatin1String("wayland"))) return true;
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    // DWM (Windows 8+) and the macOS compositor always composite the window's
    // alpha; there is no selection to check and no non-compositing mode to
    // support.
    return true;
#elif AE_HAVE_XCB
    if (platform == QLatin1String("xcb") && qGuiApp) {
        auto* x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
        if (!x11 || !x11->connection()) return false;
        xcb_connection_t* connection = x11->connection();
        const QByteArray atomName = "_NET_WM_CM_S" + QByteArray::number(qMax(0, aScreen));
        xcb_intern_atom_reply_t* atom = xcb_intern_atom_reply(
            connection,
            xcb_intern_atom(connection, 0, static_cast<uint16_t>(atomName.size()),
                            atomName.constData()),
            nullptr);
        if (!atom) return false;
        xcb_get_selection_owner_reply_t* owner = xcb_get_selection_owner_reply(
            connection, xcb_get_selection_owner(connection, atom->atom), nullptr);
        const bool active = owner && owner->owner != XCB_NONE;
        std::free(owner);
        std::free(atom);
        return active;
    }
#endif
    return false;
}
} // namespace

ExportDialog::ExportDialog(core::Project* aProject, ExportQueue* aQueue,
                           ExportHistoryModel* aHistory, const Init& aInit, QWidget* aParent)
    : QDialog(aParent), mProject(aProject), mQueue(aQueue), mHistory(aHistory), mInit(aInit) {
    setObjectName(QStringLiteral("exportWidget"));
    setWindowTitle(tr("Export"));
    setModal(true);
    // A floating card, not an OS-decorated frame: the scene draws its own
    // rounded surface and shadow, so the window itself is transparent. The
    // native frame would be a second, square shell around the same content and
    // cannot be rounded by the application.
    setWindowFlags(Qt::Dialog | Qt::FramelessWindowHint);
    QScreen* dialogScreen = screen();
    const int screenIndex =
        dialogScreen ? QGuiApplication::screens().indexOf(dialogScreen) : 0;
    mTransparentCard = platformCompositesAlpha(screenIndex);
    setAttribute(Qt::WA_TranslucentBackground, mTransparentCard);

    const QRect avail = screen() ? screen()->availableGeometry() : QRect();
    const int maxW = avail.width() > 0 ? avail.width() : kExportWindowDefaultWidth;
    const int maxH = avail.height() > 0 ? avail.height() : kExportWindowDefaultHeight;
    setMinimumSize(qMin(kMinimumWidth + 2 * kCardInset, maxW),
                   qMin(kMinimumHeight + 2 * kCardInset, maxH));
    {
        // The remembered size is the CARD; the window adds the shadow margin.
        const QSize wanted = exportWindowSize();
        resize(qMin(wanted.width() + 2 * kCardInset, maxW),
               qMin(wanted.height() + 2 * kCardInset, maxH));
    }
    mWorkingSize = size();
    if (!mTransparentCard) applyCardMask();

    // A confirmed close stops the queue and waits for its report: the window
    // holds the viewport's write lock, and releasing it while the worker still
    // reads the document is the race the wait exists to prevent.
    if (mQueue) {
        connect(mQueue, &ExportQueue::currentChanged, this, [this]() {
            if (mCloseStopping && mQueue && !mQueue->running()) {
                finishConfirmedClose();
                return;
            }
            // The question must not outlive its reason: a queue that finished
            // while it was open leaves a question about work that is done.
            if (mCloseConfirmVisible && !hasUnfinishedQueueItems())
                setCloseConfirmVisible(false);
        });
        connect(mQueue, &ExportQueue::queueChanged, this, [this]() {
            if (!mCloseStopping && mCloseConfirmVisible && !hasUnfinishedQueueItems())
                setCloseConfirmVisible(false);
        });
    }

    // ---- the models -------------------------------------------------------
    mForm = new ExportFormModel(aInit.form, this);

    const QList<ctrl::ExportTarget> targets = ctrl::ExportTargets::load();
    const QList<ctrl::ExportGroup> groups = ctrl::ExportTargets::loadGroups();
    mDestinations = new DestinationListModel(targets, groups, aInit.form.destinationId, this);
    if (mDestinations->destinationCount() == 0) {
        QString error;
        ctrl::ExportTargets::load(ctrl::ExportTargets::defaultPath(), &error);
        if (!error.isEmpty()) mDestinations->setError(error);
    }
    {
        // The page remembers which platforms were open (stable section ids).
        QSettings settings;
        mDestinations->restoreExpanded(settings);
        connect(mDestinations, &DestinationListModel::expansionChanged, this, [this]() {
            QSettings settings;
            mDestinations->persistExpanded(settings);
        });
    }

    mJob = new ExportJobController(mForm, mQueue, mHistory, this);
    mJob->setProject(aProject);
    mJob->setAudioTracks(aInit.audioTracks);
    // The queue page's rows come from the SHARED queue, not a copy: the Exports
    // dock and this window must never disagree about what is waiting or running.
    // A NEW window starts a NEW queue session: the finished jobs of the last one
    // live in the Exports dock's history, and leaving them here would show rows
    // that were not queued in this window.
    if (mQueue) {
        mQueue->clearFinished();
        // Each window starts a fresh queue SESSION: a pause left over from the
        // previous window would hold the new window's first "Add to queue"
        // silently (the state is visible, but a fresh window must not start
        // paused).
        mQueue->setPaused(false);
    }
    mQueueModel = new ExportQueueModel(mQueue, this);

    // The settings page's filmstrip. It samples the plan the form is showing,
    // on a worker sharing the viewport's context. The debounce coalesces a
    // typed name (which changes the plan but no pixel) and a drag through the
    // size field; the signature guard inside the preview drops the rest.
    mPreview = new ExportPreview(this);
    mPreview->setProject(aProject);
    mPreview->setShareContext(aInit.shareContext);
    mPreview->setQueue(mQueue);
    mPreviewTimer = new QTimer(this);
    mPreviewTimer->setSingleShot(true);
    mPreviewTimer->setInterval(220);
    connect(mPreviewTimer, &QTimer::timeout, this, [this]() {
        // The export owns the document's GL resources while ANY queue item runs;
        // a preview started behind the progress page would be a second reader.
        if (mJob->running() || (mQueue && mQueue->running())) return;
        mPreview->request(mForm->plan(), mForm->buildRequest());
    });
    connect(mForm, &ExportFormModel::planChanged, this,
            [this]() { mPreviewTimer->start(); });
    // A request made while the queue owns the shared textures was refused. Once
    // the queue goes idle, retry for the form the dialog is still showing.
    if (mQueue) {
        connect(mQueue, &ExportQueue::currentChanged, this, [this]() {
            if (!mQueue || mQueue->running() || mJob->running()) return;
            mPreviewTimer->start();
        });
    }
    // Both read the viewport's shared textures; the export owns them while it
    // runs. This connection is direct (same thread), so the worker is gone
    // before the job is enqueued.
    connect(mJob, &ExportJobController::aboutToStart, mPreview, &ExportPreview::stopNow);

    // The destination page is the authority for WHICH destination: its answer is
    // written into the form before the page turns.
    connect(mDestinations, &DestinationListModel::activated, this, [this]() {
        mForm->setDestinationId(mDestinations->chosenId());
    });

    mTheme = new QmlTheme(this);

    mQuick = new QQuickWidget(this);
    mQuick->setResizeMode(QQuickWidget::SizeRootObjectToView);
    // The scene root's implicit size is a SIZE HINT, not a floor: the dialog resizes
    // (and remembers its size), and a hint larger than the window left the dialog's
    // own background showing above the scene.
    mQuick->setMinimumSize(0, 0);
    mQuick->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    // The card's rounded corners and shadow need a transparent margin. Where the
    // platform does not composite it, the margin is painted in the theme's base:
    // the card then reads as a rounded frame on a dark ground instead of a grey
    // rectangle around a floating card.
    mQuick->setClearColor(mTransparentCard ? QColor(Qt::transparent)
                                           : theme::Colors::current().base);
    mQuick->setAttribute(Qt::WA_TranslucentBackground, mTransparentCard);
    mQuick->setAttribute(Qt::WA_NoSystemBackground, mTransparentCard);
    // The live progress frame. The engine owns the provider; the controller
    // fills it while its own item runs. The box follows the UI scale but is
    // capped: a 3x display needs no more than 512px for a 132px poster.
    auto* previewProvider = new ExportPreviewImageProvider;
    mQuick->engine()->addImageProvider(QStringLiteral("exportlive"), previewProvider);
    mJob->setPreviewProvider(previewProvider);
    const qreal previewDpr = qMax<qreal>(1.0, mQuick->devicePixelRatioF());
    const int previewBox = qMin(512, qRound(360.0 * previewDpr));
    // A measurement control: the same export with and without the live frame.
    if (qEnvironmentVariable("AE_EXPORT_LIVE_PREVIEW") != QLatin1String("0")) {
        mJob->setPreviewSize(QSize(previewBox, previewBox));
    }

    mQuick->rootContext()->setContextProperty(QStringLiteral("exportModel"), mForm);
    mQuick->rootContext()->setContextProperty(QStringLiteral("destinations"), mDestinations);
    mQuick->rootContext()->setContextProperty(QStringLiteral("job"), mJob);
    mQuick->rootContext()->setContextProperty(QStringLiteral("exportQueue"), mQueueModel);
    // The close question's state and answer (ExportDialog::reject).
    mQuick->rootContext()->setContextProperty(QStringLiteral("exportDialog"), this);
    mQuick->rootContext()->setContextProperty(QStringLiteral("preview"), mPreview);
    mQuick->rootContext()->setContextProperty(QStringLiteral("theme"), mTheme);
    mQuick->rootContext()->setContextProperty(
        QStringLiteral("exportStartPage"),
        aInit.page == StartPage::Destination ? QStringLiteral("destination")
                                             : QStringLiteral("settings"));
    mQuick->rootContext()->setContextProperty(QStringLiteral("exportAutoStart"),
                                              aInit.page == StartPage::Quick);
    mQuick->setSource(QUrl(QStringLiteral("qrc:/AnimeEffects/Dialogs/qml/ExportDialog.qml")));
    connect(mQuick, &QQuickWidget::statusChanged, this, [this](QQuickWidget::Status aStatus) {
        if (aStatus != QQuickWidget::Error) return;
        for (const QQmlError& error : mQuick->errors())
            qWarning().noquote() << error.toString();
    });

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(mQuick);

    if (QQuickItem* root = mQuick->rootObject()) {
        // reject() is QDialog's own slot, so the metaobject route reaches the
        // override below (it cancels a running job instead of closing).
        connect(root, SIGNAL(closeRequested()), this, SLOT(reject()));
        connect(root, SIGNAL(browseOutputRequested()), this, SLOT(browseOutput()));
        connect(root, SIGNAL(paletteRequested()), this, SLOT(choosePalette()));
        connect(root, SIGNAL(presetImportRequested()), this, SLOT(importPresetFile()));
        connect(root, SIGNAL(presetExportRequested()), this, SLOT(exportPresetFile()));
        connect(root, SIGNAL(pageBodyHeightRequested(int)), this,
                SLOT(requestPageBodyHeight(int)));
        connect(root, SIGNAL(workingHeightRequested()), this, SLOT(restoreWorkingHeight()));
    }

    connect(mJob, &ExportJobController::finished, this, [this]() {
        const bool ok = mJob->resultStatus() == QLatin1String("ok");
        emit exportFinished(ok, mJob->resultSummary());
    });

    // The first sample is requested now, not after the debounce: the strip's
    // shape (its sample count and aspect) must be known before the page is
    // shown, or the form would jump when the placeholders appear. The timer is
    // for EDITS. An auto-started export has already stopped the preview.
    if (!mJob->running() && !(mQueue && mQueue->running())) {
        mPreview->request(mForm->plan(), mForm->buildRequest());
    }
}

ExportDialog::~ExportDialog() {
    // The scene's bindings read the context objects, so it must go first. The
    // image provider is owned by the scene's engine; the controller must not
    // keep a pointer into it once that engine is gone, and the queue's preview
    // size is a shared setting that should not outlive this window.
    if (mJob) mJob->setPreviewProvider(nullptr);
    if (mQueue) mQueue->setPreviewSize(QSize());
    delete mQuick;
    mQuick = nullptr;
}

void ExportDialog::browseOutput() {
    const QString start = QDir(mForm->outputDirectory()).filePath(mForm->fileText());
    if (mForm->sequenceOptionsVisible()) {
        // A sequence is a directory; the name field is the stem of the numbered
        // files, and the folder chooser only asks where the folder goes.
        const QString folder = QFileDialog::getExistingDirectory(
            this, tr("Export Folder"), mForm->outputDirectory());
        if (folder.isEmpty()) return;
        mForm->setOutputDirectory(folder);
        return;
    }
    const QString suffix = mForm->outputExtension();
    const QString filter = tr("%1 files (*.%2)").arg(suffix.toUpper(), suffix);
    QString path = QFileDialog::getSaveFileName(this, tr("Export File"), start, filter);
    if (path.isEmpty()) return;
    // The artifact owns the extension; the transaction reconciles a foreign one and
    // says so. An empty one is completed here so the field reads the real name.
    if (QFileInfo(path).suffix().isEmpty()) path += QLatin1Char('.') + suffix;
    const QFileInfo info(path);
    mForm->setOutputDirectory(info.absolutePath());
    mForm->setOutputName(info.completeBaseName());
}

void ExportDialog::importPresetFile() {
    QSettings settings;
    const QString last = settings.value(QStringLiteral("export_preset_dir")).toString();
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Import Preset"), last.isEmpty() ? QDir::homePath() : last,
        tr("Export presets (*.json)"));
    if (path.isEmpty()) return;
    settings.setValue(QStringLiteral("export_preset_dir"), QFileInfo(path).absolutePath());
    if (!mForm->importPresetFromPath(path)) {
        // The model's sentence is shown inline by the preset row (presetError).
        mForm->presetError();
    }
}

void ExportDialog::exportPresetFile() {
    const QString name = mForm->presetName();
    if (name.isEmpty()) return;
    QSettings settings;
    const QString last = settings.value(QStringLiteral("export_preset_dir")).toString();
    QString suggested = name + QStringLiteral(".json");
    const QString start = QDir(last.isEmpty() ? QDir::homePath() : last).filePath(suggested);
    QString path = QFileDialog::getSaveFileName(this, tr("Export Preset"), start,
                                                tr("Export presets (*.json)"));
    if (path.isEmpty()) return;
    if (QFileInfo(path).suffix().isEmpty()) path += QStringLiteral(".json");
    settings.setValue(QStringLiteral("export_preset_dir"), QFileInfo(path).absolutePath());
    mForm->exportPresetToPath(name, path);
}

void ExportDialog::choosePalette() {
    const QString start = mForm->palettePath();
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Open Palette"), start.isEmpty() ? mForm->outputDirectory()
                                                  : QFileInfo(start).absolutePath(),
        tr("FFmpeg palette file (*.png)"));
    if (path.isEmpty()) return;
    mForm->setPalettePath(path);
    mForm->setCustomPalette(true);
}

void ExportDialog::showEvent(QShowEvent* aEvent) {
    QDialog::showEvent(aEvent);
    // The remembered size is already applied; center the frameless card over
    // the main window so the first frame is where a person expects it.
    centerOverParent(this);
    activateWindow();
    if (mQuick) mQuick->setFocus();
}

void ExportDialog::resizeEvent(QResizeEvent* aEvent) {
    // A user resize (or the platform's) becomes the height a working page
    // returns to. Our own auto-height calls set mAutoResizing so they do not
    // overwrite the user's choice.
    if (!mAutoResizing && isVisible()) mWorkingSize = aEvent->size();
    QDialog::resizeEvent(aEvent);
    if (!mTransparentCard) applyCardMask();
}

void ExportDialog::applyCardMask() {
    // The window's shape IS the card on a non-compositing X server: the shadow
    // margin is cut away rather than painted as a dark rectangle. A 1-bit region
    // cannot carry the shadow (that needs alpha), which is the honest trade: a
    // rounded card with a crisp edge, not a fake shadow.
    QPainterPath path;
    path.addRoundedRect(QRectF(kCardInset, kCardInset, width() - 2 * kCardInset,
                               height() - 2 * kCardInset),
                        8.0, 8.0);
    setMask(QRegion(path.toFillPolygon().toPolygon()));
}

void ExportDialog::reject() {
    if (mCloseStopping) return;
    if (mQueue && hasUnfinishedQueueItems() && !mConfirmedClose) {
        // Closing a window whose queue is still working is a STOP, not a
        // hide: ask first (a finished queue has nothing to lose, so the result
        // page's Done still closes silently).
        setCloseConfirmVisible(true);
        return;
    }
    QDialog::reject();
}

bool ExportDialog::hasUnfinishedQueueItems() const {
    if (!mQueue) return false;
    for (int i = 0; i < mQueue->count(); ++i) {
        const ExportQueue::Item* item = mQueue->itemAt(i);
        if (item && !item->finished) return true;
    }
    return false;
}

void ExportDialog::setCloseConfirmVisible(bool aVisible) {
    if (mCloseConfirmVisible == aVisible) return;
    mCloseConfirmVisible = aVisible;
    emit closeConfirmVisibleChanged();
}

void ExportDialog::confirmClose() {
    if (!mQueue) {
        QDialog::reject();
        return;
    }
    if (mCloseStopping) return;
    mCloseStopping = true;
    emit closeConfirmVisibleChanged();
    // Stop what is running and drop what is waiting: a queued job holds the
    // live document, which becomes editable as this window closes.
    mQueue->cancelCurrent();
    mQueue->clearPending();
    // cancelCurrent() can report synchronously (the inline path), in which case
    // the currentChanged handler has already finished the close.
    if (mCloseStopping && !mQueue->running()) finishConfirmedClose();
    // Otherwise the queue's currentChanged (connected below) closes once the
    // worker has reported. The window keeps holding the viewport's write lock
    // until then, which is the reason the wait exists.
}

void ExportDialog::finishConfirmedClose() {
    if (!mCloseStopping) return;
    mCloseStopping = false;
    mConfirmedClose = true;
    mCloseConfirmVisible = false;
    emit closeConfirmVisibleChanged();
    QDialog::reject();
}

void ExportDialog::cancelClose() {
    if (mCloseStopping) return;
    setCloseConfirmVisible(false);
}

void ExportDialog::requestPageBodyHeight(int aPixels) {
    if (aPixels <= 0) return;
    // The scene asks for everything below the header hairline (page content +
    // its margins + the footer when the page shows one). The window adds the
    // header and the shadow margin.
    constexpr int kHeader = 56 + 1;
    const QRect avail = screen() ? screen()->availableGeometry() : QRect();
    const int maxH = avail.height() > 0 ? avail.height() : height();
    const int wanted = aPixels + kHeader + 2 * kCardInset;
    mAutoResizing = true;
    resize(width(), std::clamp(wanted, minimumHeight(), maxH));
    mAutoResizing = false;
    if (!mTransparentCard) applyCardMask();
}

void ExportDialog::restoreWorkingHeight() {
    if (!mWorkingSize.isValid() || mWorkingSize.height() <= 0) return;
    const QRect avail = screen() ? screen()->availableGeometry() : QRect();
    const int maxH = avail.height() > 0 ? avail.height() : height();
    mAutoResizing = true;
    resize(width(), std::min(mWorkingSize.height(), maxH));
    mAutoResizing = false;
    if (!mTransparentCard) applyCardMask();
}

void ExportDialog::done(int aResult) {
    // A queued job that has not started must not outlive the window: it holds a
    // raw pointer to the live document, which becomes editable the moment this
    // modal closes. clearPending() leaves finished records (the Exports dock's
    // history is the record); confirmClose() stops a running one first.
    // Both kinds go: a waiting item would run against a document that becomes
    // editable, and a finished item still holds the old document pointer for a
    // Retry that no longer has a window to happen in. The history is the record.
    mCloseConfirmVisible = false;
    mConfirmedClose = false;
    if (mQueue) {
        mQueue->clearPending();
        mQueue->clearFinished();
        mQueue->setPaused(false);
    }
    QSettings settings;
    // The card, not the window: the transparent shadow margin is not a size the
    // user chose.
    saveExportWindowSize(size() - QSize(2 * kCardInset, 2 * kCardInset));
    mForm->savePreferences(settings, mInit.projectKey);
    settings.sync();
    QDialog::done(aResult);
}

} // namespace gui
