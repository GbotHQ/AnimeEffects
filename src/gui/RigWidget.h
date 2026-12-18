#ifndef GUI_RIGWIDGET_H
#define GUI_RIGWIDGET_H

#include <QWidget>

#include "gui/LocaleParam.h"

class QQuickWidget;

namespace gui {

class QmlTheme;
class ToolViewModel;

// The Rig dock's Qt Quick host. It shares ToolWidget's ToolViewModel, so the
// outliner, rest fields, constraints and variants act on the same driver and
// selection; this widget only owns the scene, theme and font.
class RigWidget: public QWidget {
    Q_OBJECT
public:
    RigWidget(ToolViewModel* aModel, const LocaleParam& aLocale, QWidget* aParent);
    ~RigWidget() override;

private:
    QmlTheme* mTheme;
    QQuickWidget* mQuick;
};

} // namespace gui

#endif // GUI_RIGWIDGET_H
