// AeButton's hover fade and C21: "No row paints a wrong intermediate colour".
// harness: Qt Test QTEST_MAIN (a QQuickWindow with the real AeButton scene: the
// animated property belongs to a live Qt Quick scene).
//
// The defect this gates (measured 2026-09-30, hover-spike/): the ghost variant's
// rest fill was "transparent" = rgba(0,0,0,0), and `Behavior on color` lerps
// straight RGBA - so the 80 ms fade to theme.raised passed through dark
// semi-transparent frames ("Add range hover flashes black"). The fill's own
// colour climbed #000000 -> #020202 -> #0a0a0a -> #171717 -> #292929 -> #404040,
// and the leave fade dipped below the base ON SCREEN (video frame series,
// hover-spike/out/rec_before.mp4, the (20,24,37) and (30,30,30) transition dips).
//
// What is asserted here is the ANIMATED PROPERTY (background.color), which is
// exactly what paints - NOT a grab: measured, QQuickItemGrabResult composites the
// item onto opaque black, which hides alpha and turns every fade into a climb
// from 0, making the instrument blind to this class of defect.
//
// The rules (C21):
//   * a fade between a transparent and an opaque fill must keep the fill's RGB
//     CONSTANT (the transparent endpoint is the opaque colour at alpha 0) -
//     any frame whose RGB falls toward black is the flash;
//   * a fade between two opaque fills stays inside the endpoints' RGB range;
//   * the hover state on first entry equals the hover state on the fifth;
//   * settled looks are unchanged (rest = nothing painted, hover = the token).
//
// Deliberate-break proof (run, reverted): restoring `"transparent"` makes the
// RGB-constancy and black-detector asserts fail on entry and leave.
//
// Run: QT_QPA_PLATFORM=offscreen ./build/tests/Debug/hover_parity
#include <QApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QHoverEvent>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTextStream>

#include "gui/qml/QmlTheme.h"
#include "gui/theme/Icons.h"

namespace {
[[maybe_unused]] QByteArray aeCheckText(const char* aText) { return QByteArray(aText); }
[[maybe_unused]] QByteArray aeCheckText(const QString& aText) { return aText.toUtf8(); }

// Non-fatal, like the old counter: one wrong frame still reports the rest.
#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckText(what).constData(), __FILE__, __LINE__)

void hoverAt(QQuickWindow* win, QPointF scenePt) {
    QHoverEvent he(QEvent::HoverMove, scenePt, scenePt, scenePt);
    QCoreApplication::sendEvent(win, &he);
}

QColor bgColor(QQuickItem* btn) {
    QQuickItem* bg = btn->property("background").value<QQuickItem*>();
    return bg ? bg->property("color").value<QColor>() : QColor();
}

// One animation frame's worth of event loop. processEvents BLOCKS until an event
// arrives or the cap expires, so the animation driver ticks - no sleep is added on
// top of it.
void tick() { QCoreApplication::processEvents(QEventLoop::AllEvents, 5); }

// The fade is a QML Behavior: it has no finished signal, and the property is the
// thing under test. So a settle is a bounded wait FOR THE STATE (the animated
// fill reaching the endpoint), never a fixed delay.
bool waitForFill(QQuickItem* aButton, bool (*aDone)(const QColor&), int aTimeoutMs = 3000) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < aTimeoutMs) {
        if (aDone(bgColor(aButton))) return true;
        tick();
    }
    return aDone(bgColor(aButton));
}

struct Sample { QColor c; int t; };

// Flip hover and sample the animated fill every frame for `dur` ms. The window is
// the MEASUREMENT (a 200 ms transition sampled while it runs), not a wait: there is
// nothing to wait for until the sample set exists.
QList<Sample> capture(QQuickWindow* win, QQuickItem* btn, QPointF on, QPointF off,
                      bool entering, int dur) {
    hoverAt(win, entering ? on : off);
    QElapsedTimer t;
    t.start();
    QList<Sample> s;
    while (t.elapsed() <= dur) {
        s.append({ bgColor(btn), (int)t.elapsed() });
        tick();
    }
    return s;
}
} // namespace

class TestHoverParity : public QObject {
    Q_OBJECT

    gui::QmlTheme* mTheme = nullptr;
    QTemporaryDir* mIconDir = nullptr;
    QTemporaryDir* mSceneDir = nullptr;
    QQmlEngine* mEngine = nullptr;
    QQuickWindow* mWindow = nullptr;
    QQuickItem* mRoot = nullptr;
    QQuickItem* mGhost = nullptr;
    QQuickItem* mSecond = nullptr;
    QColor mRaised;
    QColor mRaisedHover;
    QPointF mGOn;
    QPointF mGOff;
    QPointF mSOn;
    QPointF mSOff;

    static bool atRestGhost(const QColor& c) { return c.alpha() == 0; }
    static bool atHoverGhost(const QColor& c) { return c.alpha() == 255; }

private slots:
    void initTestCase() {
        // Before any QML Controls type is created: the style decides what the
        // button's own background delegate is compared against.
        QQuickStyle::setStyle(QStringLiteral("Basic"));

        mTheme = new gui::QmlTheme;
        mIconDir = new QTemporaryDir;
        check(mIconDir->isValid(), QStringLiteral("a scratch dir for the tinted icons"));
        theme::tintIcons(QStringLiteral(AE_ICON_SRC), mIconDir->path(), theme::Colors::current());
        theme::setIconDir(mIconDir->path());

        mRaised = mTheme->raised();
        mRaisedHover = mTheme->raisedHover();

        mSceneDir = new QTemporaryDir;
        const QString scenePath = mSceneDir->path() + QStringLiteral("/scene.qml");
        {
            QFile f(scenePath);
            check(f.open(QIODevice::WriteOnly | QIODevice::Text),
                  QStringLiteral("the scene file can be written"));
            f.write(
                "import QtQuick\n"
                "import \"file:" AE_QML_DIR "\"\n"
                "Item {\n"
                "    width: 320; height: 200\n"
                "    AeButton { objectName: \"ghost\"; kind: \"ghost\"; text: \"Add range\"; x: 20; y: 20 }\n"
                "    AeButton { objectName: \"secondary\"; kind: \"secondary\"; text: \"Cancel\"; x: 20; y: 120 }\n"
                "}\n");
        }

        mEngine = new QQmlEngine;
        mEngine->rootContext()->setContextProperty(QStringLiteral("theme"), mTheme);
        QQmlComponent comp(mEngine, QUrl::fromLocalFile(scenePath));
        if (comp.isError()) {
            for (const auto& e : comp.errors())
                QTextStream(stdout) << "scene error: " << e.toString() << "\n";
            QFAIL("the hover scene does not compile");
        }
        mWindow = new QQuickWindow;
        mWindow->resize(320, 200);
        mWindow->show();
        mRoot = qobject_cast<QQuickItem*>(comp.create());
        check(mRoot != nullptr, QStringLiteral("the scene builds with the real AeButton"));
        QVERIFY2(mRoot, "the scene builds with the real AeButton");
        mRoot->setParentItem(mWindow->contentItem());

        // Qt Quick applies hover to an item once the window has drawn, and a
        // Behavior advances on the render loop's ticks: the first capture must not
        // run before the scene has presented a frame. This WAITS FOR THE FRAME (the
        // signal), it does not settle for a guessed duration.
        QSignalSpy frameSpy(mWindow, &QQuickWindow::frameSwapped);
        QVERIFY2(QTest::qWaitFor([this] { return mWindow->isExposed(); }, 5000),
                 "the window is exposed");
        if (mWindow->isVisible() && frameSpy.isEmpty()) {
            QVERIFY2(frameSpy.wait(5000), "the scene presented a frame");
        }

        mGhost = mRoot->findChild<QQuickItem*>(QStringLiteral("ghost"));
        mSecond = mRoot->findChild<QQuickItem*>(QStringLiteral("secondary"));
        check(mGhost && mGhost->property("background").value<QQuickItem*>(),
              QStringLiteral("precondition: the ghost button and its background exist"));
        check(mSecond && mSecond->property("background").value<QQuickItem*>(),
              QStringLiteral("precondition: the secondary button and its background exist"));
        QVERIFY2(mGhost && mSecond, "both buttons exist in the scene");

        mGOn = mGhost->mapToItem(mWindow->contentItem(), QPointF(mGhost->width() / 2, mGhost->height() / 2));
        mGOff = QPointF(mGOn.x(), mGOn.y() - 70);
        mSOn = mSecond->mapToItem(mWindow->contentItem(), QPointF(mSecond->width() / 2, mSecond->height() / 2));
        mSOff = QPointF(mSOn.x(), mSOn.y() - 70);
    }

    void cleanupTestCase() {
        delete mRoot;
        mRoot = nullptr;
        delete mWindow;
        mWindow = nullptr;
        delete mEngine;
        mEngine = nullptr;
        delete mSceneDir;
        mSceneDir = nullptr;
        delete mIconDir;
        mIconDir = nullptr;
        delete mTheme;
        mTheme = nullptr;
    }

    // The direction is the case, so each runs on its own parked start state: OFF
    // before an entry, ON before a leave. The park is a wait for the fill to reach
    // that endpoint (a settle, stated as the state it means).
    void ghostEntryFadeKeepsTheFillRgb() { checkGhostFade(true); }
    void ghostLeaveFadeKeepsTheFillRgb() { checkGhostFade(false); }

    void theHoverStateIsStableAcrossEntries() {
        // ---- C21 parity: first entry == fifth entry ----------------------------
        QColor settled1, settled5;
        for (int k = 1; k <= 5; ++k) {
            hoverAt(mWindow, mGOff);
            QVERIFY(waitForFill(mGhost, &atRestGhost));
            capture(mWindow, mGhost, mGOn, mGOff, true, 160);
            QVERIFY(waitForFill(mGhost, &atHoverGhost));
            const QColor settled = bgColor(mGhost);
            if (k == 1) settled1 = settled;
            if (k == 5) settled5 = settled;
        }
        check(settled1 == settled5,
              QStringLiteral("C21: the hover state on first entry equals the hover state on the fifth"));
        check(settled1.rgba()
                  == QColor(mRaised.red(), mRaised.green(), mRaised.blue(), 255).rgba(),
              QStringLiteral("settled hover is theme.raised, fully opaque"));
        hoverAt(mWindow, mGOff);
        QVERIFY(waitForFill(mGhost, &atRestGhost));
        const QColor rest = bgColor(mGhost);
        check(rest.alpha() == 0 && rest.red() == mRaised.red() && rest.green() == mRaised.green()
                  && rest.blue() == mRaised.blue(),
              QStringLiteral("settled rest is the raised RGB at alpha 0 - paints nothing, same look as 'transparent'"));
    }

    void secondaryOpaqueFadeStaysInRange() {
        // ---- secondary: the opaque-to-opaque rule ------------------------------
        hoverAt(mWindow, mSOff);
        QVERIFY(waitForFill(mSecond, &atHoverGhost)); // opaque in both states
        {
            const QList<Sample> s = capture(mWindow, mSecond, mSOn, mSOff, true, 200);
            bool inRange = true;
            for (const Sample& sm : s) {
                const int lo = qMin(mRaised.red(), mRaisedHover.red());
                const int hi = qMax(mRaised.red(), mRaisedHover.red());
                if (sm.c.red() < lo - 3 || sm.c.red() > hi + 3) inRange = false;
            }
            check(inRange,
                  QStringLiteral("C21 secondary: the opaque-to-opaque fade stays inside the endpoints' RGB range"));
        }
        QVERIFY(waitForFill(mSecond, &atHoverGhost));
        check(bgColor(mSecond) == QColor(mRaisedHover.red(), mRaisedHover.green(), mRaisedHover.blue(), 255),
              QStringLiteral("secondary settled hover is theme.raisedHover"));
    }

private:
    void checkGhostFade(bool aEntering) {
        // Park on the START state of the transition being captured: OFF before an
        // entry, ON before a leave - else the fade runs during the settle and the
        // capture samples a state that is not changing.
        hoverAt(mWindow, aEntering ? mGOff : mGOn);
        QVERIFY(waitForFill(mGhost, aEntering ? &atRestGhost : &atHoverGhost));
        const QList<Sample> s = capture(mWindow, mGhost, mGOn, mGOff, aEntering, 200);
        const QString dir = aEntering ? QStringLiteral("entry") : QStringLiteral("leave");
        bool rgbFlat = true, blackFrame = false;
        int aMin = 255, aMax = 0;
        for (const Sample& sm : s) {
            const int d = qMax(qAbs(sm.c.red() - mRaised.red()),
                               qMax(qAbs(sm.c.green() - mRaised.green()),
                                    qAbs(sm.c.blue() - mRaised.blue())));
            if (d > 3) rgbFlat = false;
            // C21's detector: an in-between frame (alpha mid-fade) whose fill
            // has gone dark is the flash.
            if (sm.c.alpha() > 20 && sm.c.alpha() < 235 && sm.c.red() < 16) blackFrame = true;
            if (sm.c.alpha() > 20 && sm.c.alpha() < 235 && sm.c.green() < 16) blackFrame = true;
            if (sm.c.alpha() > 20 && sm.c.alpha() < 235 && sm.c.blue() < 16) blackFrame = true;
            aMin = qMin(aMin, sm.c.alpha());
            aMax = qMax(aMax, sm.c.alpha());
        }
        check(rgbFlat, QStringLiteral("C21 ghost ") + dir
                           + QStringLiteral(": the fade keeps the fill RGB at theme.raised (no dark RGB)"));
        check(!blackFrame, QStringLiteral("C21 ghost ") + dir
                               + QStringLiteral(": no mid-fade frame has a black-ish fill"));
        if (aEntering)
            check(aMax - aMin > 100, QStringLiteral("precondition: the entry fade really animated (alpha moved)"));
        else
            check(aMax - aMin > 100, QStringLiteral("precondition: the leave fade really animated (alpha moved)"));
    }
};

QTEST_MAIN(TestHoverParity)

#include "hover_parity.moc"
