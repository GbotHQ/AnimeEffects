#include "gui/ExportsWidget.h"

#include <QQuickItem>
#include <QQuickWidget>
#include <QQmlContext>
#include <QQmlError>
#include <QUrl>
#include <QVBoxLayout>

#include "gui/export/ExportHistoryModel.h"
#include "gui/export/ExportQueue.h"
#include "gui/export/ExportQueueModel.h"
#include "gui/export/FileManagerReveal.h"
#include "gui/QmlHost.h"
#include "gui/qml/QmlTheme.h"
#include "gui/theme/Colors.h"

namespace gui {

ExportsWidget::ExportsWidget(ExportHistoryModel& aHistory, ExportQueue& aQueue, const LocaleParam& aLocale,
                             QWidget* aParent)
    : QWidget(aParent), mHistory(&aHistory), mQueue(&aQueue), mReveal(new FileManagerReveal(this)),
      mTheme(new QmlTheme(this)), mQuick(new QQuickWidget(this)) {
    setObjectName(QStringLiteral("exportsWidget"));
    setFocusPolicy(Qt::NoFocus);
    setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::MinimumExpanding);

    mQuick->setResizeMode(QQuickWidget::SizeRootObjectToView);
    mQuick->rootContext()->setContextProperty(QStringLiteral("exports"), mHistory);
    // The raw queue feeds the existing running line; the model is the full
    // application-wide queue surface (pending/running/finished + every action).
    mQuick->rootContext()->setContextProperty(QStringLiteral("queue"), mQueue);
    mQueueModel = new ExportQueueModel(mQueue, this);
    mQuick->rootContext()->setContextProperty(QStringLiteral("exportQueue"), mQueueModel);
    // The dock's own state and its file-manager call: a scene cannot issue a D-Bus
    // method, and the header's enablement is the window's project state.
    mQuick->rootContext()->setContextProperty(QStringLiteral("exportsPanel"), this);
    mQuick->rootContext()->setContextProperty(QStringLiteral("reveal"), mReveal);
    mQuick->rootContext()->setContextProperty(QStringLiteral("theme"), mTheme);
    mQuick->rootContext()->setContextProperty(QStringLiteral("uiFont"), qmlUiFont(aLocale));
    mQuick->setClearColor(theme::Colors::current().base);
    mQuick->setSource(QUrl(QStringLiteral("qrc:/AnimeEffects/Dialogs/qml/ExportsPanel.qml")));
    connect(mQuick, &QQuickWidget::statusChanged, this, [this](QQuickWidget::Status aStatus) {
        if (aStatus != QQuickWidget::Error) return;
        for (const QQmlError& error : mQuick->errors())
            qWarning().noquote() << error.toString();
    });

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(mQuick);

    if (QQuickItem* root = mQuick->rootObject()) {
        connect(root, SIGNAL(exportAgainRequested(QString)), this,
                SIGNAL(exportAgainRequested(QString)));
        connect(root, SIGNAL(exportRequested()), this, SIGNAL(exportRequested()));
    }
}

ExportsWidget::~ExportsWidget() {
    delete mQuick;
    mQuick = nullptr;
}

void ExportsWidget::setHasProject(bool aHasProject) {
    if (mHasProject == aHasProject) return;
    mHasProject = aHasProject;
    emit hasProjectChanged();
}

void ExportsWidget::refreshTheme() {
    if (mTheme) mTheme->refresh();
    if (mQuick) mQuick->setClearColor(theme::Colors::current().base);
}

} // namespace gui
