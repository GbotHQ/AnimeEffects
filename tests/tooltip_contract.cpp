// The tooltip contract, offscreen: E29's explicit set, E27's placement, E28's
// never-clipped clamp - with E26's timing kept honest in passing.
// harness: Qt Test QTEST_MAIN (a QQuickWindow with the real controls and window-
// delivered hover: the set, the placement and the overlay mount are window facts).
//
// Why this file exists: the 2026-09-30 decisions made the tooltip SET and its
// PLACEMENT contract lines, and both are geometry/timing facts that a
// screenshot cannot pin (the contract's own verification table). Everything
// here asserts an observable: which controls reveal a tooltip at all (driven by
// REAL window-delivered hover, then a dwell past the 500 ms delay), where the
// bubble lands (E27: below its owner, flipping above at the bottom edge), and
// that it always fits the window (E28: shifted/clamped inside - the measured
// defect it replaces overhung a 500px window by 114 px and was simply cut).
//
// The call sites are the REAL files: AeTextField's clear button and
// AeFrameRangeRow's remove button must be in the DROPPED set (they restate
// their visible glyph's action words), AeNumberField's reset and the export
// dialog's "Reset to …" buttons the KEPT one (E29 + item 35), and the real
// ExportDialog.qml is walked button by button so the set cannot silently grow.
//
// Since 2026-10-26 the bubble is MOUNTED IN THE WINDOW OVERLAY (notes.md: card
// tooltips were drawn behind the cards), so this file also pins that mount: the
// revealed tip's parent item is the overlay rather than the control, the bubble
// out-ranks an in-window Popup's item, and a revealed tip is still not a
// pointer target (E30's pass-through half).
//
// E26's timing is measured as a LATENCY, not sampled at two instants: the reveal
// comes late enough to honour the delay and soon enough to have come at all. A
// negative case (the dropped kind reveals nothing) waits out the delay token the
// contract names and then asserts the state, because "nothing happened" has no
// signal to wait on.
//
// Run: QT_QPA_PLATFORM=offscreen ./build/tests/Debug/tooltip_contract
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QHoverEvent>
#include <QMouseEvent>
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
#include <functional>

#include "ctrl/ExportTarget.h"
#include "gui/export/ExportFormModel.h"
#include "gui/qml/QmlTheme.h"
#include "gui/theme/Icons.h"

namespace {
[[maybe_unused]] QByteArray aeCheckText(const char* aText) { return QByteArray(aText); }
[[maybe_unused]] QByteArray aeCheckText(const QString& aText) { return aText.toUtf8(); }

// Non-fatal, like the old counter: one wrong probe still reports the rest.
#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckText(what).constData(), __FILE__, __LINE__)

// One event-loop turn; processEvents blocks until an event arrives or the cap
// expires, so nothing is slept on top of it.
void tick() { QCoreApplication::processEvents(QEventLoop::AllEvents, 5); }

// Wait for a predicate (the state a case asserts), bounded.
bool waitFor(const std::function<bool()>& aDone, int aTimeoutMs = 5000) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < aTimeoutMs) {
        if (aDone()) return true;
        tick();
    }
    return aDone();
}

// The reveal is a Timer + a property, so the CONTRACT is its latency: wait for the
// property and report when it came (-1 = it never did).
int waitForProp(QObject* aObject, const char* aName, bool aValue, int aTimeoutMs = 5000) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < aTimeoutMs) {
        if (aObject->property(aName).toBool() == aValue) return int(t.elapsed());
        tick();
    }
    return aObject->property(aName).toBool() == aValue ? int(t.elapsed()) : -1;
}

// A NEGATIVE assertion's window: the dropped kind must reveal NOTHING after a full
// dwell, and no signal reports "nothing happened". The pump runs for the DELAY
// TOKEN the contract names (so a timer that should have fired had its chance) and
// the state is then asserted. No sleep is added on top of the event loop.
void dwell(int aMs) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < aMs) tick();
}

// Window-delivered hover (geom's measured pattern: pointer handlers see the
// window's delivery path, never events posted at the item). A move enters the
// target and leaves whatever was hovered before.
void hoverAt(QQuickWindow* w, QQuickItem* content, QQuickItem* target, QPointF local) {
    const QPointF p = target->mapToItem(content, local);
    QHoverEvent he(QEvent::HoverMove, p, p, p - QPointF(40, 0));
    QCoreApplication::sendEvent(w, &he);
    QCoreApplication::processEvents();
}
void hoverAway(QQuickWindow* w) {
    QHoverEvent he(QEvent::HoverMove, QPointF(-100, -100), QPointF(-100, -100), QPointF(0, 0));
    QCoreApplication::sendEvent(w, &he);
    QCoreApplication::processEvents();
}

QList<QObject*> tipsBelow(QObject* aRoot) {
    QList<QObject*> out;
    const auto all = aRoot->findChildren<QObject*>();
    for (QObject* o : all)
        if (QByteArray(o->metaObject()->className()).contains("AeToolTip")) out << o;
    return out;
}

QObject* tipIn(QObject* aRoot) {
    const auto tips = tipsBelow(aRoot);
    return tips.isEmpty() ? nullptr : tips.first();
}

bool isRevealed(QObject* aTip) { return aTip && aTip->property("revealed").toBool(); }
} // namespace

class TestTooltipContract : public QObject {
    Q_OBJECT

    gui::QmlTheme* mTheme = nullptr;
    QQmlEngine* mEngine = nullptr;
    QTemporaryDir* mSceneDir = nullptr;
    QTemporaryDir* mIconDir = nullptr;
    QQmlComponent* mComponent = nullptr;
    QQuickItem* mRoot = nullptr;
    QQuickWindow* mWindow = nullptr;

    QQuickItem* item(const char* aName) {
        return mRoot ? mRoot->findChild<QQuickItem*>(QString::fromUtf8(aName)) : nullptr;
    }
    QObject* tip(const char* aName) {
        return mRoot ? mRoot->findChild<QObject*>(QString::fromUtf8(aName)) : nullptr;
    }

    // The five placement probes, revealed or hidden. Idempotent: a tip already
    // revealed is not re-armed, so a case can ask for them without disturbing one
    // another.
    static constexpr const char* kProbes[] = {"tipMid", "tipBottom", "tipRight", "tipCorner", "tipMulti"};
    void revealProbes() {
        for (const char* n : kProbes) {
            if (QObject* t = tip(n)) t->setProperty("shown", true);
        }
        waitFor([this] {
            for (const char* n : kProbes) {
                if (QObject* t = tip(n); t && !isRevealed(t)) return false;
            }
            return true;
        });
    }
    void hideProbes() {
        for (const char* n : kProbes) {
            if (QObject* t = tip(n)) t->setProperty("shown", false);
        }
    }

private slots:
    void initTestCase() {
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        mTheme = new gui::QmlTheme;
        mIconDir = new QTemporaryDir;
        check(mIconDir->isValid(), QStringLiteral("a scratch dir for the tinted icons"));
        theme::tintIcons(QStringLiteral(AE_ICON_SRC), mIconDir->path(), theme::Colors::current());
        theme::setIconDir(mIconDir->path());

        mEngine = new QQmlEngine;
        mEngine->rootContext()->setContextProperty(QStringLiteral("theme"), mTheme);

        // ---- the unit + real-control scene (500x400, edges reachable) -----------
        mSceneDir = new QTemporaryDir;
        check(mSceneDir->isValid(), QStringLiteral("a scratch dir for the scene"));
        const QString scenePath = mSceneDir->path() + QStringLiteral("/scene.qml");
        {
            QFile f(scenePath);
            check(f.open(QIODevice::WriteOnly | QIODevice::Text),
                  QStringLiteral("the scene file can be written"));
            QByteArray q;
            q += "import QtQuick\n";
            // Popup only for the overlay-rank assertion below (a real in-window
            // popup item, which lives in the same overlay as the tip).
            q += "import QtQuick.Controls\n";
            q += "import \"file:" AE_QML_DIR "\"\n";
            q += "Item {\n";
            q += "  width: 500; height: 400\n";
            // Placement probes: explicit owner rects at the interesting edges. Each
            // probe declares a NAMED owner and passes it as `ownerItem`; `parent`
            // would be the overlay while revealed, so it is not the labelled item.
            q += "  Item { id: probeMid; width: 40; height: 26; x: 200; y: 150\n";
            q += "    AeToolTip { objectName: \"tipMid\"; text: \"MID\"; ownerItem: probeMid; ownerX: 0; ownerY: 0; ownerW: 40; ownerH: 26 } }\n";
            q += "  Item { id: probeBottom; width: 40; height: 26; x: 200; y: 360\n";
            q += "    AeToolTip { objectName: \"tipBottom\"; text: \"BOTTOM\"; ownerItem: probeBottom; ownerX: 0; ownerY: 0; ownerW: 40; ownerH: 26 } }\n";
            q += "  Item { id: probeRight; width: 26; height: 26; x: 462; y: 100\n";
            q += "    AeToolTip { objectName: \"tipRight\"; text: \"Reset to native\"; ownerItem: probeRight; ownerX: 0; ownerY: 0; ownerW: 26; ownerH: 26 } }\n";
            q += "  Item { id: probeCorner; width: 26; height: 26; x: 462; y: 372\n";
            q += "    AeToolTip { objectName: \"tipCorner\"; text: \"Reset to native\"; ownerItem: probeCorner; ownerX: 0; ownerY: 0; ownerW: 26; ownerH: 26 } }\n";
            q += "  Item { id: probeMulti; width: 40; height: 26; x: 200; y: 240\n";
            q += "    AeToolTip { objectName: \"tipMulti\"; text: \"Label line\\nfamily line\\nid line\"; ownerItem: probeMulti; ownerX: 0; ownerY: 0; ownerW: 40; ownerH: 26 } }\n";
            // The real call sites.
            q += "  AeIconButton { objectName: \"btnKeep\"; x: 30; y: 30; iconName: \"arrow-clockwise\"; label: \"Reset to auto\"; showTip: true }\n";
            q += "  AeIconButton { objectName: \"btnDrop\"; x: 30; y: 70; iconName: \"link\"; label: \"Keep aspect ratio\" }\n";
            q += "  AeTextField { objectName: \"fieldClear\"; x: 30; y: 110; width: 200; text: \"hello\"; clearButton: true; accessibleName: \"Name\" }\n";
            q += "  AeFrameRangeRow { objectName: \"rowRange\"; x: 30; y: 150; width: 320; firstFrame: 1; lastFrame: 48; firstLabel: \"First frame\"; lastLabel: \"Last frame\"; ordinal: 1 }\n";
            q += "  AeNumberField { objectName: \"numReset\"; x: 30; y: 195; width: 180; label: \"Width\"; resetLabel: \"Reset to native\"; placeholder: \"Auto\"; value: 10; from: 0; to: 4096 }\n";
            // E30's pass-through sink, clear of every probe bubble: an ordinary
            // control with a handler, clicked while a tooltip is revealed.
            q += "  Rectangle { objectName: \"e30Sink\"; x: 30; y: 320; width: 120; height: 30; color: \"transparent\"\n";
            q += "    property int clicks: 0\n";
            q += "    MouseArea { anchors.fill: parent; onClicked: parent.clicks++ } }\n";
            // The z probe: an in-window Popup, parented to the same overlay when
            // opened, and opened AFTER the tips were created (the order Qt's
            // openPopup would otherwise reward).
            q += "  Popup { objectName: \"probePopup\"; x: 300; y: 20; width: 60; height: 40 }\n";
            q += "}\n";
            f.write(q);
        }

        mComponent = new QQmlComponent(mEngine, QUrl::fromLocalFile(scenePath));
        if (mComponent->isError()) {
            for (const QQmlError& e : mComponent->errors())
                QTextStream(stderr) << "scene load error: " << e.toString() << "\n";
            QFAIL("the tooltip scene does not compile");
        }
        QObject* created = mComponent->create();
        mRoot = qobject_cast<QQuickItem*>(created);
        check(mRoot != nullptr, QStringLiteral("the scene root builds"));
        QVERIFY2(mRoot, "the scene root builds");

        mWindow = new QQuickWindow;
        mWindow->resize(500, 400);
        mWindow->show();
        mRoot->setParentItem(mWindow->contentItem());
        // The window must PRESENT a frame before pointer delivery (and so hover)
        // is applied to its items; wait for the frame signal, not for a delay.
        QSignalSpy frameSpy(mWindow, &QQuickWindow::frameSwapped);
        QVERIFY2(QTest::qWaitFor([this] { return mWindow->isExposed(); }, 5000),
                 "the window is exposed");
        if (frameSpy.isEmpty()) QVERIFY2(frameSpy.wait(5000), "the scene presented a frame");
    }

    void cleanupTestCase() {
        hideProbes();
        delete mRoot;
        mRoot = nullptr;
        delete mWindow;
        mWindow = nullptr;
        delete mComponent;
        mComponent = nullptr;
        delete mSceneDir;
        mSceneDir = nullptr;
        delete mIconDir;
        mIconDir = nullptr;
        delete mEngine;
        mEngine = nullptr;
        delete mTheme;
        mTheme = nullptr;
    }

    void theDelayIsStillReal() {
        // ---- E26: the delay is still real (non-regression on the timing law) ----
        // The old form sampled two instants (150 ms: no; 950 ms: yes). The latency
        // measures the same law and bounds both sides of it.
        QObject* tipMid = tip("tipMid");
        check(tipMid != nullptr, QStringLiteral("the placement probes loaded"));
        QVERIFY2(tipMid, "the placement probes loaded");
        tipMid->setProperty("text", QStringLiteral("MID"));
        tipMid->setProperty("shown", true);
        const int latency = waitForProp(tipMid, "revealed", true, 5000);
        check(latency >= 0, QStringLiteral("E26: the tooltip has appeared"));
        check(latency >= 400,
              QStringLiteral("E26: it did not appear instantly - the 500ms delay was honoured "
                             "(revealed after %1ms)")
                  .arg(latency));
        check(latency <= 2000,
              QStringLiteral("E26: and it did appear (revealed after %1ms)").arg(latency));
        tipMid->setProperty("shown", false);
        QVERIFY(waitForProp(tipMid, "revealed", false, 3000) >= 0);
    }

    void placementIsBelowFirstAndClampedInside() {
        // ---- E27/E28: placement geometry, revealed ------------------------------
        revealProbes();
        QQuickItem* content = mWindow->contentItem();

        auto geom = [&](const char* n, qreal& X, qreal& Y, qreal& W, qreal& H) {
            auto* it = qobject_cast<QQuickItem*>(mRoot->findChild<QObject*>(QString::fromUtf8(n)));
            if (!it) { X = Y = W = H = -1; return; }
            const QPointF p = it->mapToItem(content, QPointF(0, 0));
            X = p.x(); Y = p.y(); W = it->width(); H = it->height();
        };
        qreal x, y, w, h;

        // E27 below-first: mid-window owner has room below -> BELOW, centred.
        geom("tipMid", x, y, w, h);
        check(y == 150 + 26 + 6, QStringLiteral("E27: below-first (y=%1, want %2)").arg(y).arg(150 + 26 + 6));
        // Centred within the placement's Math.round (a half-pixel of slack).
        check(qAbs(x - (200 + 20 - w / 2)) <= 1.0,
              QStringLiteral("E27: centred on the owner (x=%1, w=%2)").arg(x).arg(w));

        // E27 flip: owner at the bottom edge has no room below -> ABOVE.
        geom("tipBottom", x, y, w, h);
        check(y + h <= 360, QStringLiteral("E27: flipped ABOVE the bottom-edge owner (y=%1 h=%2)").arg(y).arg(h));
        check(y >= 0, QStringLiteral("E28: and it is inside the window"));

        // E28 clamp: wide tip on a right-edge owner -> shifted inside, still below.
        geom("tipRight", x, y, w, h);
        check(x >= 0 && x + w <= 500.5, QStringLiteral("E28: right edge never clips (x=%1 w=%2)").arg(x).arg(w));
        check(y == 100 + 26 + 6, QStringLiteral("E27: and still below-first (y=%1)").arg(y));

        // E28 + flip together: corner owner -> fully inside the window.
        geom("tipCorner", x, y, w, h);
        check(x >= 0 && x + w <= 500.5 && y >= 0 && y + h <= 400.5,
              QStringLiteral("E28: the corner tip fits the window (x=%1 y=%2 w=%3 h=%4)").arg(x).arg(y).arg(w).arg(h));
        check(y + h <= 372, QStringLiteral("E27: and it flipped above (y=%1 h=%2)").arg(y).arg(h));

        // The multi-line bubble fits its text (E29 'shows it in full' + E28).
        geom("tipMulti", x, y, w, h);
        check(h > 22 && y + h <= 400.5 && y >= 240 + 26,
              QStringLiteral("the bubble grows for multi-line text and still sits below (y=%1 h=%2)").arg(y).arg(h));
        hideProbes();
    }

    void theBubbleIsMountedInTheWindowOverlay() {
        // ---- the overlay mount: where the bubble lives, and what that costs -----
        //
        // notes.md: "Tooltips in the filter cards items draw behind the cards so
        // they're invisible." A tooltip that is a CHILD of its control can only be
        // ordered among that control's siblings, so the card's opaque expanded body
        // (a later sibling of the header that owns the icon) and every later card
        // painted over it. The fix is the overlay, whose placement is above all
        // scene content. These assertions pin its observable consequences; the
        // E27/E28 case still pins the geometry, unchanged.
        revealProbes();
        QQuickItem* content = mWindow->contentItem();
        QQuickItem* overlay = nullptr;
        for (QQuickItem* c : content->childItems())
            if (QByteArray(c->metaObject()->className()).contains("QQuickOverlay"))
                { overlay = c; break; }
        check(overlay != nullptr,
              QStringLiteral("precondition: revealing a tooltip really created the window overlay"));
        check(overlay && overlay->isVisible(),
              QStringLiteral("precondition: the overlay is visible while the bubble is up (it keeps "
                             "itself visible while it has any child)"));

        auto* tipMid = qobject_cast<QQuickItem*>(tip("tipMid"));
        check(tipMid && tipMid->property("revealed").toBool(),
              QStringLiteral("precondition: tipMid is still revealed for the overlay checks"));
        if (tipMid && overlay)
            check(tipMid->parentItem() == overlay,
                  QStringLiteral("the revealed bubble IS a child of the window overlay, not of the "
                                 "control it labels (so card bodies and later cards cannot cover it)"));

        // An in-window Popup lives in the same overlay, and this one is opened
        // AFTER the tip was inserted - the order in which child ordering alone
        // would put the popup on top.
        QObject* popup = mRoot->findChild<QObject*>(QStringLiteral("probePopup"));
        check(popup != nullptr, QStringLiteral("precondition: the probe popup loaded"));
        QQuickItem* popupItem = nullptr;
        if (popup) {
            QMetaObject::invokeMethod(popup, "open");
            popupItem = nullptr;
            waitFor([&popupItem, popup] {
                if (popupItem) return true;
                for (QQuickItem* c : popup->findChildren<QQuickItem*>())
                    if (QByteArray(c->metaObject()->className()).contains("QQuickPopupItem"))
                        { popupItem = c; return true; }
                return false;
            });
            check(popupItem != nullptr, QStringLiteral("precondition: the open popup has a popup item"));
        }
        if (tipMid && popupItem)
            check(tipMid->z() > popupItem->z(),
                  QString(QStringLiteral("the bubble out-ranks an open Popup's item (z %1 > %2), so a "
                                         "filter card's dropdown cannot paint over its own label"))
                      .arg(tipMid->z()).arg(popupItem->z()));
        // Close it again: the blocks below drive hover and expect no open popup.
        if (popup) popup->setProperty("visible", false);
        waitFor([popup] { return !popup->property("visible").toBool(); });

        // E30's pass-through half. The overlay covers the whole window while the
        // bubble is up, and it accepts every mouse button; a label that became a
        // pointer target (or turned the overlay into a click blocker) would show
        // up here as a control that no longer reacts.
        QQuickItem* sink = item("e30Sink");
        check(sink && sink->property("clicks").toInt() == 0,
              QStringLiteral("precondition: the click sink starts unused"));
        if (sink) {
            const QPointF p = sink->mapToItem(content, QPointF(sink->width() / 2, sink->height() / 2));
            QMouseEvent press(QEvent::MouseButtonPress, p, p,
                              Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(mWindow, &press);
            QMouseEvent release(QEvent::MouseButtonRelease, p, p,
                                Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(mWindow, &release);
            waitFor([sink] { return sink->property("clicks").toInt() == 1; });
            check(sink->property("clicks").toInt() == 1,
                  QStringLiteral("E30: a click on ANOTHER control still fires it while a tooltip is "
                                 "revealed (the bubble is not a pointer target)"));
        }

        // HIDDEN MEANS UNMOUNTED. A tip left attached but invisible would keep
        // the overlay (a full-window item that accepts every mouse button)
        // visible for the application's whole life, filtering every press; the
        // parent binding is the mechanism, so it is asserted directly and then
        // through the overlay it would otherwise hold open.
        if (tipMid) {
            tipMid->setProperty("shown", false);
            waitFor([tipMid] { return tipMid->property("revealed").toBool() == false; });
            check(!tipMid->property("revealed").toBool() && tipMid->parentItem() == nullptr,
                  QStringLiteral("a hidden bubble is DETACHED from the overlay"));
        }
        hideProbes();
        waitFor([overlay] { return overlay && !overlay->isVisible(); });
        check(overlay && !overlay->isVisible(),
              QStringLiteral("with every bubble hidden the overlay is INVISIBLE again (no tooltip keeps "
                             "it alive)"));
    }

    void theSetKeepsOnlyTheResetAffordances() {
        // ---- E29: the set, driven by REAL hover + a dwell -----------------------
        QQuickItem* content = mWindow->contentItem();
        QQuickItem* keep = item("btnKeep");
        QQuickItem* drop = item("btnDrop");
        check(keep && drop, QStringLiteral("the kept and dropped buttons loaded"));
        if (keep && drop) {
            QObject* keepTip = tipIn(keep);
            QObject* dropTip = tipIn(drop);
            check(keepTip && dropTip,
                  QStringLiteral("both buttons carry a tooltip ITEM (gated, not deleted)"));
            hoverAt(mWindow, content, keep, QPointF(13, 13));
            // E26/E29 as a latency: the kept kind waits for the dwell, then reveals.
            const int latency = keepTip ? waitForProp(keepTip, "revealed", true, 5000) : -1;
            check(latency >= 400,
                  QStringLiteral("E26/E29: the KEPT tooltip waited for the dwell before revealing (%1ms)")
                      .arg(latency));
            check(keepTip && keepTip->property("revealed").toBool(),
                  QStringLiteral("E29: the kept kind (a Reset button) DOES reveal after the dwell"));
            hoverAway(mWindow);
            waitFor([keepTip] { return !isRevealed(keepTip); });
            hoverAt(mWindow, content, drop, QPointF(13, 13));
            // NEGATIVE: one full dwell with nothing to reveal.
            dwell(mTheme->toolTipDelay());
            check(dropTip && !dropTip->property("revealed").toBool()
                      && !dropTip->property("visible").toBool(),
                  QStringLiteral("E29: the DROPPED kind reveals NOTHING after hover+dwell"));
            hoverAway(mWindow);
        }

        // The set at the real field call sites (configuration, so the set cannot
        // silently grow): showTip is exactly the Auto/Reset affordances.
        auto gate = [](QObject* aRoot, const char* aType) {
            QList<QObject*> out;
            const auto all = aRoot->findChildren<QObject*>();
            for (QObject* o : all)
                if (QByteArray(o->metaObject()->className()).contains(aType)) out << o;
            return out;
        };
        QQuickItem* field = item("fieldClear");
        QQuickItem* rowR = item("rowRange");
        QQuickItem* num = item("numReset");
        check(field && rowR && num,
              QStringLiteral("the real AeTextField / AeFrameRangeRow / AeNumberField loaded"));
        if (field) {
            const auto btns = gate(field, "AeIconButton");
            check(!btns.isEmpty(), QStringLiteral("the clear button exists (precondition)"));
            bool anyTip = false;
            for (QObject* b : btns) anyTip = anyTip || b->property("showTip").toBool();
            check(!anyTip, QStringLiteral("E29: AeTextField's Clear keeps NO tooltip"));
        }
        if (rowR) {
            const auto btns = gate(rowR, "AeIconButton");
            check(!btns.isEmpty(), QStringLiteral("the remove button exists (precondition)"));
            for (QObject* b : btns) {
                const QString label = b->property("label").toString();
                if (label.isEmpty()) continue; // hidden field-resets with no words
                check(!b->property("showTip").toBool(),
                      QStringLiteral("E29: AeFrameRangeRow's \"%1\" keeps NO tooltip").arg(label));
            }
        }
        if (num) {
            const auto btns = gate(num, "AeIconButton");
            bool found = false;
            for (QObject* b : btns) {
                if (b->property("label").toString() == QLatin1String("Reset to native")) {
                    found = true;
                    check(b->property("showTip").toBool(),
                          QStringLiteral("E29: AeNumberField's reset keeps its tooltip (item 35's words)"));
                }
            }
            check(found, QStringLiteral("the reset button exists (precondition)"));
        }
    }

    void theSettingsPageKeepsOnlyTheResetAffordances() {
        // ---- E29: the set at the REAL settings page's call sites -----------------
        //
        // The one-window exporter's settings page is where the number fields (and
        // therefore the Reset affordances) live. Advanced is opened on the model
        // before the scene is built, because a closed disclosure creates none of its
        // rows: a scene with no icon buttons would pass the loop below vacuously.
        QQmlComponent dlg(mEngine, QUrl(QStringLiteral("file:" AE_QML_DIR "/ExportSettingsPage.qml")));
        if (dlg.isError()) {
            for (const QQmlError& e : dlg.errors())
                QTextStream(stderr) << "settings page load error: " << e.toString() << "\n";
        }
        gui::ExportFormModel::Init init;
        init.nativeSize = QSize(1000, 400);
        init.nativeFps = 24;
        init.projectFirstFrame = 0;
        init.projectLastFrame = 59;
        init.playhead = 3;
        init.ranges = {ctrl::FrameRange{0, 5}};
        init.destinationId = QStringLiteral("telegram.sticker");
        init.qualityIndex = 0;
        init.outputDirectory = QDir::tempPath();
        init.outputName = QStringLiteral("probe");
        gui::ExportFormModel model(init);
        model.setAdvancedOpen(true);
        mEngine->rootContext()->setContextProperty(QStringLiteral("exportModel"), &model);
        QObject* dlgRoot = dlg.create();
        auto* dlgItem = qobject_cast<QQuickItem*>(dlgRoot);
        check(dlgItem != nullptr,
              QStringLiteral("the real ExportSettingsPage.qml builds with the real form model"));
        if (dlgItem) {
            dlgItem->setParentItem(mWindow->contentItem());
            // The page builds its rows on the next polish; wait for the buttons the
            // precondition below asks for, not for a settle delay.
            waitFor([dlgItem] {
                for (QObject* o : dlgItem->findChildren<QObject*>())
                    if (QByteArray(o->metaObject()->className()).contains("AeIconButton")) return true;
                return false;
            });
            struct Site { QString label; bool tip; };
            QList<Site> sites;
            const auto all = dlgItem->findChildren<QObject*>();
            for (QObject* o : all) {
                if (!QByteArray(o->metaObject()->className()).contains("AeIconButton")) continue;
                sites << Site{o->property("label").toString(), o->property("showTip").toBool()};
            }
            check(!sites.isEmpty(),
                  QStringLiteral("the page really instantiates icon buttons (precondition)"));
            int kept = 0;
            bool ruleHolds = true;
            QString offender;
            bool sawReset = false;
            for (const Site& s : sites) {
                const bool isReset = s.label.startsWith(QLatin1String("Reset "));
                if (s.tip) ++kept;
                if (s.tip && !isReset) { ruleHolds = false; offender = s.label; }
                if (!s.tip && isReset) { ruleHolds = false; offender = s.label; }
                if (isReset && s.tip) sawReset = true;
            }
            check(sawReset, QStringLiteral("at least one Reset button keeps its tooltip (precondition)"));
            check(ruleHolds,
                  QStringLiteral("E29: showTip is EXACTLY the Reset affordances (offender: \"%1\")").arg(offender));
            check(kept >= 2, QStringLiteral("E29: the kept set is the page's resets (kept=%1)").arg(kept));
        }
        delete dlgRoot;
    }
};

QTEST_MAIN(TestTooltipContract)

#include "tooltip_contract.moc"
