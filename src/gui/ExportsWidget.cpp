#include "gui/ExportsWidget.h"

#include <QQuickItem>
#include <QQuickWidget>
#include <QQmlContext>
#include <QQmlError>
#include <QUrl>
#include <QVBoxLayout>

#include "gui/export/ExportHistoryModel.h"
#include "gui/export/ExportQueue.h"
#include "gui/QmlHost.h"
#include "gui/qml/QmlTheme.h"
#include "gui/theme/Colors.h"

namespace gui {

ExportsWidget::ExportsWidget(ExportHistoryModel& aHistory, ExportQueue& aQueue,
                             const LocaleParam& aLocale, QWidget* aParent)
    : QWidget(aParent), mHistory(&aHistory), mQueue(&aQueue), mTheme(new QmlTheme(this)),
      mQuick(new QQuickWidget(this)) {
    setObjectName(QStringLiteral("exportsWidget"));
    setFocusPolicy(Qt::NoFocus);
    setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::MinimumExpanding);

    mQuick->setResizeMode(QQuickWidget::SizeRootObjectToView);
    mQuick->rootContext()->setContextProperty(QStringLiteral("exports"), mHistory);
    mQuick->rootContext()->setContextProperty(QStringLiteral("queue"), mQueue);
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
    }
}

ExportsWidget::~ExportsWidget() {
    delete mQuick;
    mQuick = nullptr;
}

void ExportsWidget::refreshTheme() {
    if (mTheme) mTheme->refresh();
    if (mQuick) mQuick->setClearColor(theme::Colors::current().base);
}

} // namespace gui
