// The rig overlay's visual contract: theme-aware hierarchy, selected/focus ink,
// control-bone handles, constraint links, influence wash and brush ring. CPU QPainter only.
// harness: Qt Test QTEST_MAIN (QImage/QPainter pixel read-back: the gate asserts
// the ink it drew, so the application rung is the one it needs; no window or GL).
#include <QApplication>
#include <QStandardPaths>
#include <QColor>
#include <QDir>
#include <QImage>
#include <QLinearGradient>
#include <QPainter>
#include <QTest>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "XCAssert.h"
#include "XCReport.h"
#include "core/Bone2.h"
#include "core/CameraInfo.h"
#include "core/RenderInfo.h"
#include "ctrl/bone/bone_Renderer.h"
#include "gui/theme/Colors.h"
#include "util/Circle.h"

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
[[maybe_unused]] QByteArray aeCheckText(const char* aText) { return QByteArray(aText); }
[[maybe_unused]] QByteArray aeCheckText(const QString& aText) { return aText.toUtf8(); }

// Non-fatal, like the old counter: a failed ink probe still reports the rest.
#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckText(what).constData(), __FILE__, __LINE__)

constexpr int kWidth = 400;
constexpr int kHeight = 300;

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

// The old main took an optional screenshot directory as argv[1]. Qt Test owns
// argv, and ctest appends its loggers (-o -,txt -o <xml>,junitxml), so the
// framework's options are filtered out in main and the remaining positional
// argument keeps its old meaning.
QStringList gTestArgs;
} // namespace

class TestBoneOverlayVisual : public QObject {
    Q_OBJECT

    core::CameraInfo mCamera;
    core::RenderInfo mInfo;
    core::Bone2* mRoot = nullptr;
    core::Bone2* mChild = nullptr;
    core::Bone2* mIkTarget = nullptr;
    core::Bone2* mPole = nullptr;
    QPointF mRootScreen;
    QPointF mChildScreen;
    const QColor mBackground{32, 32, 32};

    static QImage canvas(const QColor& aBackground) {
        QImage image(kWidth, kHeight, QImage::Format_ARGB32_Premultiplied);
        image.fill(aBackground);
        return image;
    }

    // The IK/pole/limit/follow state the constraint cases render. Re-asserted by
    // each of them, so a case that moves the target cannot leak into the next.
    QList<core::Bone2*> installConstraints() {
        mIkTarget->setWorldPos(QVector2D(320.0f, 180.0f), nullptr);
        mIkTarget->updateWorldTransform();
        mChild->setIkConstraint(mIkTarget->boneId(), 2);
        mChild->setIkPoleTarget(mPole->boneId());
        mChild->setRotateLimit(true, -0.6f, 0.8f);
        mIkTarget->setCopyRotation(mRoot->boneId(), 0.65f, 0.15f);
        mChild->setIkWeightRuntime(1.0f);
        return {mRoot, mIkTarget, mPole};
    }

    QImage renderBones(const QList<core::Bone2*>& aTops, bool aConstraints = true,
                       const QColor& aBackground = QColor(32, 32, 32)) {
        QImage image = canvas(aBackground);
        QPainter painter(&image);
        ctrl::bone::Renderer renderer(painter, mInfo);
        renderer.setAntialiasing(true);
        renderer.setFocusConnector(true);
        renderer.setConstraintsVisible(aConstraints);
        renderer.renderBones(aTops);
        painter.end();
        return image;
    }

    QImage renderOne(const core::Bone2* aBone, bool aConstraints, const QColor& aBackground) {
        QImage image = canvas(aBackground);
        QPainter painter(&image);
        ctrl::bone::Renderer renderer(painter, mInfo);
        renderer.setAntialiasing(true);
        renderer.setFocusConnector(true);
        renderer.setConstraintsVisible(aConstraints);
        renderer.renderBones(aBone);
        painter.end();
        return image;
    }

private slots:
    void initTestCase() {
        theme::Colors::activate(true, theme::kDefaultAccent);
        mCamera.reset(QSize(kWidth, kHeight), 1.0, QSize(0, 0), QPoint(0, 0));
        mInfo.camera = mCamera;
        mInfo.cursorVisible = true;

        mRoot = new core::Bone2();
        mRoot->setWorldPos(QVector2D(160.0f, 120.0f), nullptr);
        mRoot->updateWorldTransform();
        mChild = new core::Bone2();
        mChild->setWorldPos(QVector2D(240.0f, 120.0f), mRoot);
        mChild->setRange(0, QVector2D(24.0f, 12.0f));
        mChild->setRange(1, QVector2D(24.0f, 12.0f));
        mRoot->children().pushBack(mChild);
        mRoot->updateWorldTransform();

        mIkTarget = new core::Bone2();
        mIkTarget->setWorldPos(QVector2D(320.0f, 180.0f), nullptr);
        mIkTarget->updateWorldTransform();
        mPole = new core::Bone2();
        mPole->setWorldPos(QVector2D(200.0f, 60.0f), nullptr);
        mPole->updateWorldTransform();

        mRootScreen = mCamera.toScreenPos(QPointF(160.0f, 120.0f));
        mChildScreen = mCamera.toScreenPos(QPointF(240.0f, 120.0f));
    }

    void cleanupTestCase() {
        delete mIkTarget;
        delete mPole;
        delete mRoot;
        mIkTarget = nullptr;
        mPole = nullptr;
        mRoot = nullptr;
        mChild = nullptr;
    }

    // Every case states the theme it asserts, so the order cases run in cannot
    // decide their ink.
    void init() { theme::Colors::activate(true, theme::kDefaultAccent); }

    void restJointsUseTheLiveBoneToken() {
        const QImage idle = renderOne(mRoot, false, mBackground);
        const theme::Colors& dark = theme::Colors::current();
        check(pixel(idle, mRootScreen) == dark.boneKey, QStringLiteral("rest joints use the live bone token"));
        check(pixel(idle, mChildScreen) == dark.boneKey,
              QStringLiteral("child joints share the hierarchy ink"));
        check(changedPixels(idle, mBackground) > 300, QStringLiteral("the rig draws a substantial overlay"));
    }

    void selectionUsesTheAccentToken() {
        const QImage idle = renderOne(mRoot, false, mBackground);
        util::LifeLink selection;
        mChild->setSelect(selection);
        const QImage selected = renderOne(mRoot, false, mBackground);
        const theme::Colors& dark = theme::Colors::current();
        check(pixel(selected, mChildScreen) == dark.accentBright,
              QStringLiteral("the selected joint uses the accent token"));
        check(selected != idle, QStringLiteral("selection visibly changes the rig overlay"));
    }

    void focusUsesTheTextToken() {
        util::LifeLink focus;
        mChild->setFocus(focus);
        const QImage focused = renderOne(mRoot, false, mBackground);
        const theme::Colors& dark = theme::Colors::current();
        check(pixel(focused, mChildScreen) == dark.text,
              QStringLiteral("the focused joint uses the text token"));
    }

    void theInfluenceWashIsVisible() {
        QImage influence = canvas(mBackground);
        QPainter painter(&influence);
        ctrl::bone::Renderer renderer(painter, mInfo);
        renderer.setAntialiasing(true);
        renderer.renderInfluence(mRoot);
        painter.end();
        check(changedPixels(influence, mBackground) > 100,
              QStringLiteral("the influence wash is visible"));
    }

    void theBrushRingIsVisible() {
        QImage brush = canvas(mBackground);
        QPainter painter(&brush);
        ctrl::bone::Renderer renderer(painter, mInfo);
        renderer.setAntialiasing(true);
        // the FOOTPRINT state: mInfo is at rest, so the ring is the painted diameter (the two
        // states are gated in tests/brush_ring.cpp; this case only needs a ring to exist)
        check(mInfo.brushDial == false, QStringLiteral("the render info starts at rest"));
        renderer.renderBrush(util::Circle(QVector2D(200.0f, 150.0f), 30.0f), false, 0.5f);
        painter.end();
        check(changedPixels(brush, mBackground) > 100, QStringLiteral("the brush ring is visible"));
    }

    void theLightThemeRepaintsFromItsOwnTokens() {
        theme::Colors::activate(false, theme::kDefaultAccent);
        const QImage light = renderOne(mRoot, false, QColor(220, 220, 220));
        const theme::Colors& pale = theme::Colors::current();
        check(pixel(light, mRootScreen) == pale.boneKey,
              QStringLiteral("the light theme repaints from its own bone token"));
    }

    void hidingConstraintsLeavesTheBonesByteIdentical() {
        // ONE renderBones(QList) call with constraints hidden must equal the sum of
        // per-top calls: the renderer resolves the whole rig by bone id once.
        const QList<core::Bone2*> tops = installConstraints();
        const QImage together = renderBones(tops, false);
        QImage manual = canvas(mBackground);
        {
            QPainter painter(&manual);
            ctrl::bone::Renderer renderer(painter, mInfo);
            renderer.setAntialiasing(true);
            renderer.setFocusConnector(true);
            renderer.setConstraintsVisible(false);
            for (const core::Bone2* top : tops) {
                renderer.renderBones(top);
            }
        }
        check(together == manual,
              QStringLiteral("hiding constraints leaves the ordinary bone overlay byte-identical"));
    }

    void constraintLinksAreDrawn() {
        const QList<core::Bone2*> tops = installConstraints();
        const QImage off = renderBones(tops, false);
        const QImage on = renderBones(tops, true);
        check(on != off, QStringLiteral("constraint links visibly change the rig overlay"));
        check(pixel(on, QPointF(280, 150)) != mBackground,
              QStringLiteral("the IK effector draws a line to its target"));
        check(pixel(on, QPointF(220, 105)) != mBackground,
              QStringLiteral("the pole target draws its bend guide"));
        check(pixel(on, QPointF(257, 120)) != mBackground,
              QStringLiteral("a rotation limit draws its allowed arc"));
        check(pixel(on, QPointF(192, 110)) != mBackground,
              QStringLiteral("a follow link draws its weighted curve"));
        check(pixel(on, QPointF(320, 180)) != mBackground,
              QStringLiteral("the IK target carries a distinct handle ring"));
    }

    void aPartialIkWeightFadesTheGuide() {
        const QList<core::Bone2*> tops = installConstraints();
        const QImage on = renderBones(tops, true);
        mChild->setIkWeightRuntime(0.25f);
        const QImage faded = renderBones(tops, true);
        mChild->setIkWeightRuntime(1.0f);
        check(faded != on, QStringLiteral("a partial IK weight visibly fades the constraint guide"));
    }

    void anUnreachableTargetUsesWarningInk() {
        const QList<core::Bone2*> tops = installConstraints();
        const QImage reachable = renderBones(tops, true);
        mIkTarget->setWorldPos(QVector2D(390.0f, 260.0f), nullptr);
        mIkTarget->updateWorldTransform();
        const QImage unreachable = renderBones(tops, true);
        check(unreachable != reachable,
              QStringLiteral("an unreachable IK target changes the constraint overlay"));
        const QColor ink = pixel(unreachable, QPointF(315, 190));
        check(ink.red() > ink.blue() + 10,
              QStringLiteral("an unreachable target uses warning ink instead of accent ink"));
        // Restore the target the other constraint cases state.
        mIkTarget->setWorldPos(QVector2D(320.0f, 180.0f), nullptr);
        mIkTarget->updateWorldTransform();
    }

    void constraintInkFollowsTheLightTheme() {
        const QList<core::Bone2*> tops = installConstraints();
        theme::Colors::activate(false, theme::kDefaultAccent);
        const QImage light = renderBones(tops, true, QColor(220, 220, 220));
        check(pixel(light, QPointF(280, 150)) != QColor(220, 220, 220),
              QStringLiteral("constraint overlay ink follows the light theme"));
    }

    void reviewCaptures() {
        // The old main wrote five review captures when given a directory. It is a
        // slot now so the files are named in the report; without a directory it
        // asserts nothing and writes nothing.
        if (gTestArgs.isEmpty()) return;
        QDir().mkpath(gTestArgs.first());
        const auto shoot = [this](const char* aName, bool aDark, bool aConstraints, bool aSelected) {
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
            if (aSelected) mChild->setSelect(selection);
            QPainter rig(&shot);
            ctrl::bone::Renderer renderer(rig, shotInfo);
            renderer.setAntialiasing(true);
            renderer.setFocusConnector(true);
            renderer.renderInfluence(mRoot);
            if (aConstraints) {
                const QList<core::Bone2*> tops = installConstraints();
                renderer.renderBones(tops);
            } else {
                renderer.renderBones(mRoot);
            }
            rig.end();
            const QString path = gTestArgs.first() + QLatin1Char('/')
                + QString::fromLocal8Bit(aName) + QStringLiteral(".png");
            shot.save(path);
            std::printf("SHOT %s\n", path.toLocal8Bit().constData());
        };
        shoot("01-rig-dark", true, false, false);
        shoot("02-rig-selected-dark", true, false, true);
        shoot("03-rig-light", false, false, false);
        shoot("04-constraints-dark", true, true, false);
        shoot("05-constraints-light", false, true, false);
    }
};

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    // The old positional argument (a screenshot directory / a project path) has to
    // come OUT of the argv Qt Test sees: a positional argument is read as a
    // test-function NAME, so passing it through would run a function named
    // QStandardPaths::writableLocation(QStandardPaths::TempLocation) + QStringLiteral("/ae-shots") and write nothing. ctest's loggers (-o -,txt -o <file>,junitxml)
    // keep their values.
    std::vector<char*> qexecArgv;
    qexecArgv.push_back(argv[0]);
    bool wantValue = false;
    for (int i = 1; i < argc; ++i) {
        const QString argument = QString::fromLocal8Bit(argv[i]);
        if (wantValue) {
            qexecArgv.push_back(argv[i]);
            wantValue = false;
        } else if (argument.startsWith(QLatin1Char('-'))) {
            qexecArgv.push_back(argv[i]);
            wantValue = argument == QLatin1String("-o")
                || argument == QLatin1String("-maxwarnings")
                || argument == QLatin1String("-eventdelay")
                || argument == QLatin1String("-keydelay")
                || argument == QLatin1String("-mousedelay");
        } else {
            gTestArgs << argument;
        }
    }
    TestBoneOverlayVisual test;
    return QTest::qExec(&test, int(qexecArgv.size()), qexecArgv.data());
}

#include "bone_overlay_visual.moc"
