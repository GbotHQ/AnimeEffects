// The rig overlay's visual contract: theme-aware hierarchy, selected/focus ink,
// control-bone handles, constraint links, influence wash and brush ring. CPU QPainter only.
#include <QApplication>
#include <QColor>
#include <QDir>
#include <QImage>
#include <QLinearGradient>
#include <QPainter>
#include <cmath>
#include <cstdio>

#include "XCAssert.h"
#include "XCReport.h"
#include "core/Bone2.h"
#include "core/CameraInfo.h"
#include "core/RenderInfo.h"
#include "ctrl/bone/bone_Renderer.h"
#include "gui/theme/Colors.h"
#include "util/Circle.h"
#include <cstdlib>

class HarnessAssertHandler : public XCAssertHandler {
public:
    void failure() const override { std::abort(); }
};
class HarnessErrorHandler : public XCErrorHandler {
public:
    void critical(const QString&, const QString&, const QString&) const override { std::abort(); }
};
HarnessAssertHandler gAssertHandler;
HarnessErrorHandler gErrorHandler;
XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

namespace {
int failures = 0;
void check(bool aOk, const char* aWhat) {
    std::printf("%s  %s\n", aOk ? "PASS" : "FAIL", aWhat);
    if (!aOk) ++failures;
}
QColor pixel(const QImage& aImage, const QPointF& aPoint) {
    return QColor::fromRgba(aImage.pixel(
        int(std::lround(aPoint.x())), int(std::lround(aPoint.y()))
    ));
}
int changedPixels(const QImage& aImage, const QColor& aBackground) {
    int count = 0;
    for (int y = 0; y < aImage.height(); ++y) {
        for (int x = 0; x < aImage.width(); ++x) {
            if (aImage.pixel(x, y) != aBackground.rgb()) ++count;
        }
    }
    return count;
}
} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    theme::Colors::activate(true, theme::kDefaultAccent);

    core::CameraInfo camera;
    camera.reset(QSize(400, 300), 1.0, QSize(0, 0), QPoint(0, 0));
    core::RenderInfo info;
    info.camera = camera;

    auto* root = new core::Bone2();
    root->setWorldPos(QVector2D(160.0f, 120.0f), nullptr);
    root->updateWorldTransform();
    auto* child = new core::Bone2();
    child->setWorldPos(QVector2D(240.0f, 120.0f), root);
    child->setRange(0, QVector2D(24.0f, 12.0f));
    child->setRange(1, QVector2D(24.0f, 12.0f));
    root->children().pushBack(child);
    root->updateWorldTransform();

    const QPointF rootScreen = camera.toScreenPos(QPointF(160.0f, 120.0f));
    const QPointF childScreen = camera.toScreenPos(QPointF(240.0f, 120.0f));
    const QColor background(32, 32, 32);

    QImage idle(400, 300, QImage::Format_ARGB32_Premultiplied);
    idle.fill(background);
    {
        QPainter painter(&idle);
        ctrl::bone::Renderer renderer(painter, info);
        renderer.setAntialiasing(true);
        renderer.setFocusConnector(true);
        renderer.renderBones(root);
    }
    const theme::Colors& dark = theme::Colors::current();
    check(pixel(idle, rootScreen) == dark.boneKey, "rest joints use the live bone token");
    check(pixel(idle, childScreen) == dark.boneKey, "child joints share the hierarchy ink");
    check(changedPixels(idle, background) > 300, "the rig draws a substantial overlay");

    {
        util::LifeLink selection;
        child->setSelect(selection);
        QImage selected(400, 300, QImage::Format_ARGB32_Premultiplied);
        selected.fill(background);
        QPainter painter(&selected);
        ctrl::bone::Renderer renderer(painter, info);
        renderer.setAntialiasing(true);
        renderer.setFocusConnector(true);
        renderer.renderBones(root);
        check(pixel(selected, childScreen) == dark.accentBright,
              "the selected joint uses the accent token");
        check(selected != idle, "selection visibly changes the rig overlay");
    }

    {
        util::LifeLink focus;
        child->setFocus(focus);
        QImage focused(400, 300, QImage::Format_ARGB32_Premultiplied);
        focused.fill(background);
        QPainter painter(&focused);
        ctrl::bone::Renderer renderer(painter, info);
        renderer.setAntialiasing(true);
        renderer.setFocusConnector(true);
        renderer.renderBones(root);
        check(pixel(focused, childScreen) == dark.text, "the focused joint uses the text token");
    }

    {
        QImage influence(400, 300, QImage::Format_ARGB32_Premultiplied);
        influence.fill(background);
        QPainter painter(&influence);
        ctrl::bone::Renderer renderer(painter, info);
        renderer.setAntialiasing(true);
        renderer.renderInfluence(root);
        check(changedPixels(influence, background) > 100, "the influence wash is visible");
    }

    {
        QImage brush(400, 300, QImage::Format_ARGB32_Premultiplied);
        brush.fill(background);
        QPainter painter(&brush);
        ctrl::bone::Renderer renderer(painter, info);
        renderer.setAntialiasing(true);
        renderer.renderBrush(util::Circle(QVector2D(200.0f, 150.0f), 30.0f), false, 0.5f);
        check(changedPixels(brush, background) > 100, "the brush ring is visible");
    }

    theme::Colors::activate(false, theme::kDefaultAccent);
    QImage light(400, 300, QImage::Format_ARGB32_Premultiplied);
    light.fill(QColor(220, 220, 220));
    {
        QPainter painter(&light);
        ctrl::bone::Renderer renderer(painter, info);
        renderer.setAntialiasing(true);
        renderer.setFocusConnector(true);
        renderer.renderBones(root);
    }
    const theme::Colors& pale = theme::Colors::current();
    check(pixel(light, rootScreen) == pale.boneKey, "the light theme repaints from its own bone token");

    // ---- constraint overlay: IK, pole, follow and rotation limit ----------
    auto* ikTarget = new core::Bone2();
    ikTarget->setWorldPos(QVector2D(320.0f, 180.0f), nullptr);
    ikTarget->updateWorldTransform();
    auto* pole = new core::Bone2();
    pole->setWorldPos(QVector2D(200.0f, 60.0f), nullptr);
    pole->updateWorldTransform();
    child->setIkConstraint(ikTarget->boneId(), 2);
    child->setIkPoleTarget(pole->boneId());
    child->setRotateLimit(true, -0.6f, 0.8f);
    ikTarget->setCopyRotation(root->boneId(), 0.65f, 0.15f);
    const QList<core::Bone2*> constraintTops{root, ikTarget, pole};

    QImage constraintsOff(400, 300, QImage::Format_ARGB32_Premultiplied);
    constraintsOff.fill(background);
    {
        QPainter painter(&constraintsOff);
        ctrl::bone::Renderer renderer(painter, info);
        renderer.setAntialiasing(true);
        renderer.setFocusConnector(true);
        renderer.setConstraintsVisible(false);
        renderer.renderBones(constraintTops);
    }
    QImage constraintsManual(400, 300, QImage::Format_ARGB32_Premultiplied);
    constraintsManual.fill(background);
    {
        QPainter painter(&constraintsManual);
        ctrl::bone::Renderer renderer(painter, info);
        renderer.setAntialiasing(true);
        renderer.setFocusConnector(true);
        renderer.setConstraintsVisible(false);
        for (const core::Bone2* top : constraintTops) {
            renderer.renderBones(top);
        }
    }
    check(constraintsOff == constraintsManual,
          "hiding constraints leaves the ordinary bone overlay byte-identical");
    QImage constraintsOn(400, 300, QImage::Format_ARGB32_Premultiplied);
    constraintsOn.fill(background);
    {
        QPainter painter(&constraintsOn);
        ctrl::bone::Renderer renderer(painter, info);
        renderer.setAntialiasing(true);
        renderer.setFocusConnector(true);
        renderer.renderBones(constraintTops);
    }
    check(constraintsOn != constraintsOff, "constraint links visibly change the rig overlay");
    check(pixel(constraintsOn, QPointF(280, 150)) != background,
          "the IK effector draws a line to its target");
    check(pixel(constraintsOn, QPointF(220, 105)) != background,
          "the pole target draws its bend guide");
    check(pixel(constraintsOn, QPointF(257, 120)) != background,
          "a rotation limit draws its allowed arc");
    check(pixel(constraintsOn, QPointF(192, 110)) != background,
          "a follow link draws its weighted curve");
    check(pixel(constraintsOn, QPointF(320, 180)) != background,
          "the IK target carries a distinct handle ring");

    child->setIkWeightRuntime(0.25f);
    QImage fadedIk(400, 300, QImage::Format_ARGB32_Premultiplied);
    fadedIk.fill(background);
    {
        QPainter painter(&fadedIk);
        ctrl::bone::Renderer renderer(painter, info);
        renderer.setAntialiasing(true);
        renderer.setFocusConnector(true);
        renderer.renderBones(constraintTops);
    }
    check(fadedIk != constraintsOn, "a partial IK weight visibly fades the constraint guide");
    child->setIkWeightRuntime(1.0f);

    ikTarget->setWorldPos(QVector2D(390.0f, 260.0f), nullptr);
    ikTarget->updateWorldTransform();
    QImage unreachable(400, 300, QImage::Format_ARGB32_Premultiplied);
    unreachable.fill(background);
    {
        QPainter painter(&unreachable);
        ctrl::bone::Renderer renderer(painter, info);
        renderer.setAntialiasing(true);
        renderer.setFocusConnector(true);
        renderer.renderBones(constraintTops);
    }
    check(unreachable != constraintsOn, "an unreachable IK target changes the constraint overlay");
    const QColor unreachableInk = pixel(unreachable, QPointF(315, 190));
    check(unreachableInk.red() > unreachableInk.blue() + 10,
          "an unreachable target uses warning ink instead of accent ink");

    theme::Colors::activate(false, theme::kDefaultAccent);
    ikTarget->setWorldPos(QVector2D(320.0f, 180.0f), nullptr);
    ikTarget->updateWorldTransform();
    QImage constraintsLight(400, 300, QImage::Format_ARGB32_Premultiplied);
    constraintsLight.fill(QColor(220, 220, 220));
    {
        QPainter painter(&constraintsLight);
        ctrl::bone::Renderer renderer(painter, info);
        renderer.setAntialiasing(true);
        renderer.setFocusConnector(true);
        renderer.renderBones(constraintTops);
    }
    check(pixel(constraintsLight, QPointF(280, 150)) != QColor(220, 220, 220),
          "constraint overlay ink follows the light theme");

    if (argc > 1) {
        QDir().mkpath(QString::fromLocal8Bit(argv[1]));
        const auto save = [&](const char* aName, bool aDark, bool aSelected) {
            theme::Colors::activate(aDark, theme::kDefaultAccent);
            QImage shot(640, 420, QImage::Format_ARGB32_Premultiplied);
            QLinearGradient gradient(QPointF(0, 0), QPointF(640, 420));
            if (aDark) {
                gradient.setColorAt(0.0, QColor(38, 43, 54));
                gradient.setColorAt(1.0, QColor(18, 21, 27));
            } else {
                gradient.setColorAt(0.0, QColor(248, 249, 251));
                gradient.setColorAt(1.0, QColor(224, 228, 235));
            }
            QPainter painter(&shot);
            painter.fillRect(shot.rect(), gradient);
            painter.setPen(QPen(aDark ? QColor(90, 98, 115) : QColor(160, 168, 181), 1.0));
            painter.setBrush(QColor(202, 112, 72, 120));
            painter.drawRoundedRect(QRectF(150, 120, 340, 180), 24, 24);
            painter.end();

            core::CameraInfo shotCamera;
            shotCamera.reset(QSize(640, 420), 1.0, QSize(0, 0), QPoint(160, 90));
            core::RenderInfo shotInfo;
            shotInfo.camera = shotCamera;
            util::LifeLink selection;
            if (aSelected) child->setSelect(selection);
            QPainter rig(&shot);
            ctrl::bone::Renderer renderer(rig, shotInfo);
            renderer.setAntialiasing(true);
            renderer.setFocusConnector(true);
            renderer.renderInfluence(root);
            renderer.renderBones(root);
            rig.end();
            const QString path = QString::fromLocal8Bit(argv[1]) + QLatin1Char('/')
                + QString::fromLocal8Bit(aName) + QStringLiteral(".png");
            shot.save(path);
            std::printf("SHOT %s\n", path.toLocal8Bit().constData());
        };
        save("01-rig-dark", true, false);
        save("02-rig-selected-dark", true, true);
        save("03-rig-light", false, false);

        ikTarget->setWorldPos(QVector2D(320.0f, 180.0f), nullptr);
        ikTarget->updateWorldTransform();
        const auto saveConstraints = [&](const char* aName, bool aDark) {
            theme::Colors::activate(aDark, theme::kDefaultAccent);
            QImage shot(640, 420, QImage::Format_ARGB32_Premultiplied);
            QLinearGradient gradient(QPointF(0, 0), QPointF(640, 420));
            if (aDark) {
                gradient.setColorAt(0.0, QColor(38, 43, 54));
                gradient.setColorAt(1.0, QColor(18, 21, 27));
            } else {
                gradient.setColorAt(0.0, QColor(248, 249, 251));
                gradient.setColorAt(1.0, QColor(224, 228, 235));
            }
            QPainter painter(&shot);
            painter.fillRect(shot.rect(), gradient);
            painter.setPen(QPen(aDark ? QColor(90, 98, 115) : QColor(160, 168, 181), 1.0));
            painter.setBrush(QColor(202, 112, 72, 120));
            painter.drawRoundedRect(QRectF(150, 120, 340, 180), 24, 24);
            painter.end();

            core::CameraInfo shotCamera;
            shotCamera.reset(QSize(640, 420), 1.0, QSize(0, 0), QPoint(160, 90));
            core::RenderInfo shotInfo;
            shotInfo.camera = shotCamera;
            QPainter rig(&shot);
            ctrl::bone::Renderer renderer(rig, shotInfo);
            renderer.setAntialiasing(true);
            renderer.setFocusConnector(true);
            renderer.renderInfluence(root);
            renderer.renderBones(constraintTops);
            rig.end();
            const QString path = QString::fromLocal8Bit(argv[1]) + QLatin1Char('/')
                + QString::fromLocal8Bit(aName) + QStringLiteral(".png");
            shot.save(path);
            std::printf("SHOT %s\n", path.toLocal8Bit().constData());
        };
        saveConstraints("04-constraints-dark", true);
        saveConstraints("05-constraints-light", false);
    }

    delete ikTarget;
    delete pole;
    delete root;
    if (failures) {
        std::printf("FAILED %d check(s)\n", failures);
        return 1;
    }
    std::printf("OK: bone rig overlay geometry, constraints, states and theme ink agree\n");
    return 0;
}
