#include "gui/RigWidget.h"

#include "gui/QmlHost.h"
#include "gui/qml/QmlTheme.h"
#include "gui/qml/ToolViewModel.h"
#include "gui/theme/Colors.h"

#include <QQmlContext>
#include <QQuickWidget>
#include <QUrl>
#include <QVBoxLayout>

namespace gui {

RigWidget::RigWidget(ToolViewModel* aModel, const LocaleParam& aLocale, QWidget* aParent):
    QWidget(aParent), mTheme(new QmlTheme(this)), mQuick(nullptr) {
    setObjectName(QStringLiteral("rigWidget"));
    setMinimumWidth(200);
    setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::MinimumExpanding);

    mQuick = new KeyForwardingQuickWidget(this);
    mQuick->setResizeMode(QQuickWidget::SizeRootObjectToView);
    // The shared ToolViewModel is owned by ToolWidget and Qt may destroy that dock
    // before this one. Tear the scene down as soon as the model goes (before QML
    // nulls the context property) rather than letting its bindings re-evaluate
    // against a destroyed model during DockHost's child sweep.
    connect(aModel, &QObject::destroyed, this, [this]() {
        delete mQuick;
        mQuick = nullptr;
    });
    mQuick->rootContext()->setContextProperty(QStringLiteral("toolModel"), aModel);
    mQuick->rootContext()->setContextProperty(QStringLiteral("theme"), mTheme);
    mQuick->rootContext()->setContextProperty(QStringLiteral("uiFont"), qmlUiFont(aLocale));
    mQuick->setClearColor(theme::Colors::current().base);
    mQuick->setSource(QUrl(QStringLiteral("qrc:/AnimeEffects/Dialogs/qml/RigPanel.qml")));
    connect(mQuick, &QQuickWidget::statusChanged, this, [this](QQuickWidget::Status aStatus) {
        if (aStatus == QQuickWidget::Error) {
            for (const QQmlError& error : mQuick->errors())
                qWarning().noquote() << error.toString();
        }
    });

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(mQuick);
}

RigWidget::~RigWidget() {
    // The scene binds to the model and theme context objects. Tear it down first, as
    // ToolWidget and the dialog shells do, so teardown never re-reads a cleared context
    // property. Deleting the child scene ahead of the base-class child sweep also puts
    // it before the QmlTheme sibling created first.
    delete mQuick;
    mQuick = nullptr;
}

} // namespace gui
