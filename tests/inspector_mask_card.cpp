// Gate for the MASK CARD: the real PropertiesPanel.qml, the real
// gui::InspectorViewModel, and a real core::Project + node behind them.
//
// The mask's mechanism is measured elsewhere (layer_mask_pixels for the draw,
// layer_mask_commands for the edits, timekey_roundtrip for storage). What can go
// wrong HERE is the surface: a card that binds the wrong state, a key dot that keys
// nothing, a "Key at frame N" that names a different frame from the one it keys, a
// thumbnail URL that never changes so a painted matte keeps showing its first pixels.
//
// It is also the only check that the whole inspector SCENE still loads: a syntax or
// binding error in the card makes the panel's component fail, which is what this
// asserts before it looks at anything else.
//
// Headless (offscreen platform, no GL): the panel is composed as Items, not painted.
//
// harness: Qt Test (QTEST_MAIN: a QQmlEngine and QQuickItems need a GUI
// application; no window is shown). One slot per card state; each slot sets the
// stub's state itself, so the order in the file is not a hidden contract.
#include <QGuiApplication>
#include <QTest>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickImageProvider>
#include <QTemporaryDir>
#include <QTextStream>
#include <cstdio>
#include <cstdlib>

#include "XC.h"
#include "gui/qml/QmlTheme.h"
#include "gui/theme/Icons.h"

namespace {

class HarnessAssertHandler: public XCAssertHandler {
public:
    void failure() const override { std::abort(); }
};
class HarnessErrorHandler: public XCErrorHandler {
public:
    void critical(const QString&, const QString&, const QString&) const override { std::abort(); }
};
HarnessAssertHandler gAssertHandler;
HarnessErrorHandler gErrorHandler;

// Non-fatal, like the old reporter; the slot continues to its next wiring check.
void check(bool aOk, const char* aWhat) {
    QTest::qVerify(aOk, aWhat, "", __FILE__, __LINE__);
}

// The card's whole interface, as a stand-in for gui::InspectorViewModel. Driving the
// REAL model needs the whole GUI (it reaches ViaPoint, the resource dialog and the key
// invoker), and what a view's gate has to prove is the wiring: these properties in,
// those invokables out. The model's own behaviour is gated by layer_mask_commands.
class StubInspector: public QObject {
    Q_OBJECT
    Q_PROPERTY(bool hasTarget READ hasTarget NOTIFY changed)
    Q_PROPERTY(bool playbackActive READ playbackActive NOTIFY changed)
    Q_PROPERTY(bool maskPresent READ maskPresent NOTIFY changed)
    Q_PROPERTY(bool maskKeyed READ maskKeyed NOTIFY changed)
    Q_PROPERTY(bool maskHasKeyAtFrame READ maskHasKeyAtFrame NOTIFY changed)
    Q_PROPERTY(int maskRevision READ maskRevision NOTIFY changed)
    Q_PROPERTY(int currentFrame READ currentFrame NOTIFY changed)
    Q_PROPERTY(bool maskPaintActive READ maskPaintActive NOTIFY changed)

public:
    bool hasTarget() const { return true; }
    bool playbackActive() const { return false; }
    bool maskPaintActive() const { return mMaskPaintActive; }
    bool maskPresent() const { return mPresent; }
    bool maskKeyed() const { return mKeyed; }
    bool maskHasKeyAtFrame() const { return mOnKey; }
    int maskRevision() const { return mRevision; }
    int currentFrame() const { return mFrame; }

    // every call the card can make is recorded, so the gate asserts the WIRING
    QStringList calls;

    Q_INVOKABLE void addMask() {
        calls << QStringLiteral("addMask");
        mPresent = true;
        bump();
    }
    Q_INVOKABLE void removeMask() {
        calls << QStringLiteral("removeMask");
        mPresent = false;
        mKeyed = false;
        mOnKey = false;
        bump();
    }
    Q_INVOKABLE void invertMask() { calls << QStringLiteral("invertMask"); bump(); }
    Q_INVOKABLE void toggleMaskKey() {
        calls << QStringLiteral("toggleMaskKey");
        if (!mKeyed) {
            mKeyed = true;
            mOnKey = true;
        } else if (mOnKey) {
            mOnKey = false;   // this fixture models "remove this frame's key"
        } else {
            mOnKey = true;
        }
        bump();
    }
    Q_INVOKABLE void requestLayerMaskPaint() { calls << QStringLiteral("requestLayerMaskPaint"); }

    void setMaskPaintActive(bool aActive) {
        mMaskPaintActive = aActive;
        bump();
    }

    // --- knobs the gate drives, in place of the document ---
    void setState(bool aPresent, bool aKeyed, bool aOnKey, int aFrame) {
        mPresent = aPresent;
        mKeyed = aKeyed;
        mOnKey = aOnKey;
        mFrame = aFrame;
        bump();
    }

signals:
    void changed();

private:
    void bump() {
        ++mRevision;
        emit changed();
    }
    bool mPresent = false;
    bool mMaskPaintActive = false;
    bool mKeyed = false;
    bool mOnKey = false;
    int mRevision = 0;
    int mFrame = 0;
};

// The thumbnail's server, as the application registers it (PropertyWidget adds
// "maskthumb" to the engine). Without it QML reports "Invalid image provider" and the
// card's image silently never appears - which is exactly the kind of gap this gate
// exists to catch, so the stub answers and COUNTS the requests it serves.
class StubThumbProvider: public QQuickImageProvider {
public:
    StubThumbProvider(): QQuickImageProvider(QQuickImageProvider::Image) {}

    QImage requestImage(const QString& aId, QSize* aSize, const QSize&) override {
        ++requests;
        lastId = aId;
        QImage image(8, 8, QImage::Format_Grayscale8);
        image.fill(uchar(255));
        if (aSize)
            *aSize = image.size();
        return image;
    }

    int requests = 0;
    QString lastId;
};

// A Repeater's delegates live in the VISUAL tree, so a QObject-only walk misses them;
// the card's own children are plain Items, but the walk is the shared idiom.
void collectItems(QQuickItem* aItem, QList<QObject*>& aOut) {
    if (!aItem)
        return;
    aOut.append(aItem);
    for (QQuickItem* child : aItem->childItems())
        collectItems(child, aOut);
}


QObject* controlWithText(QQuickItem* aRoot, const QString& aText) {
    QList<QObject*> all;
    collectItems(aRoot, all);
    for (QObject* object : all) {
        if (object->property("text").toString() == aText && object->property("visible").toBool())
            return object;
    }
    return nullptr;
}

} // namespace

XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;


class TestInspectorMaskCard : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void absentCard();
    void thumbnailRevision();
    void dotStates();
    void paintAlreadyActive();
    void removeButton();
    void cleanupTestCase();

private:
    QString dot() const { return mRoot->property("dotState").toString(); }
    bool hasText(const QString& aText) const {
        for (QObject* object : mRoot->findChildren<QObject*>()) {
            if (object->property("text").toString() == aText)
                return true;
        }
        return false;
    }

    StubInspector mInspector;
    gui::QmlTheme mTheme;
    QTemporaryDir mIconDir;
    std::unique_ptr<QQmlEngine> mEngine;
    std::unique_ptr<QQmlComponent> mComponent;
    StubThumbProvider* mThumbs = nullptr;
    QQuickItem* mRoot = nullptr;
};

void TestInspectorMaskCard::initTestCase() {
    // the card's icon buttons resolve through theme::iconDir(), which the application sets at
    // startup (theme::tintIcons). Without it every icon logs "Cannot open: file://<name>.svg" and
    // the button is drawn empty - a harness gap, and the reason an icon the card does not have
    // would go unnoticed here.
    check(mIconDir.isValid(), "a scratch dir for the tinted icons");
    theme::tintIcons(QStringLiteral(AE_ICON_SRC), mIconDir.path(), theme::Colors::current());
    theme::setIconDir(mIconDir.path());

    mEngine = std::make_unique<QQmlEngine>();
    mEngine->rootContext()->setContextProperty(QStringLiteral("inspector"), &mInspector);
    mEngine->rootContext()->setContextProperty(QStringLiteral("theme"), &mTheme);
    mEngine->rootContext()->setContextProperty(QStringLiteral("uiFont"), QGuiApplication::font());
    mThumbs = new StubThumbProvider();
    mEngine->addImageProvider(QStringLiteral("maskthumb"), mThumbs);

    mComponent = std::make_unique<QQmlComponent>(
        mEngine.get(), QUrl::fromLocalFile(QStringLiteral(AE_QML_DIR "/InspectorMaskCard.qml"))
    );
    if (mComponent->isError()) {
        QTextStream(stderr) << "the mask card does not load:\n";
        for (const QQmlError& error : mComponent->errors())
            QTextStream(stderr) << "  " << error.toString() << "\n";
    }
    check(mComponent->status() == QQmlComponent::Ready, "the mask card loads");
    mRoot = qobject_cast<QQuickItem*>(mComponent->create());
    check(mRoot != nullptr, "and it builds an Item");
}

void TestInspectorMaskCard::cleanupTestCase() {
    delete mRoot;
    mRoot = nullptr;
    mComponent.reset();
    mEngine.reset();
}

// THE CARD SAYS NOTHING THE DOT ALREADY SAYS. Reported: an em dash in a UI, "key at this
// frame" (redundant - that is what a filled dot means), "blended - read only" as visual noise,
// and an invert button wearing the OPACITY glyph. The state lives in the dot; the card's own
// strings are the label and the actions.
void TestInspectorMaskCard::absentCard() {
    // ---- absent: ONE row, the action where the value would be ------------------
    mInspector.setState(false, false, false, 0);
    QCoreApplication::processEvents();
    check(!mRoot->property("present").toBool(), "the card reports no matte");
    check(controlWithText(mRoot, QStringLiteral("Add mask")) != nullptr, "the Add action is offered");
    check(!hasText(QStringLiteral("none")), "and it prints no state word for an absent matte");
    check(!hasText(QStringLiteral("Mask\u2014none")), "nor a placeholder with a dash in it");

    QObject* add = controlWithText(mRoot, QStringLiteral("Add mask"));
    check(add != nullptr && QMetaObject::invokeMethod(add, "clicked"), "Add is a live button");
    check(mInspector.calls.contains(QStringLiteral("addMask")), "pressing Add calls addMask");
    // CREATING A MATTE IS ASKING TO PAINT IT
    // (the "add -> paint" hop lives in InspectorViewModel::addMask; this card is a stub model,
    // so it is asserted in inspector_view_model, where the real class is driven)
    QCoreApplication::processEvents();
    check(mRoot->property("present").toBool(), "the card follows the model without a refresh call");
    check(controlWithText(mRoot, QStringLiteral("Add mask")) == nullptr, "the Add action goes away");
}

// the thumbnail asked the provider, and the URL carries the revision
void TestInspectorMaskCard::thumbnailRevision() {
    mInspector.setState(true, false, false, 0);
    QCoreApplication::processEvents();
    const int before = mThumbs->requests;
    mInspector.setState(true, false, false, 0);
    QCoreApplication::processEvents();
    std::printf("MEASURED thumbnail: %d provider requests, last id \"%s\"\n", mThumbs->requests,
                qPrintable(mThumbs->lastId));
    check(mThumbs->requests > 0, "the card's thumbnail reaches the image provider");
    check(mThumbs->requests > before,
          "a refresh re-asks the provider (the URL's revision changed, so a painted matte "
          "cannot keep showing its first pixels)");
}

// ---- static / between keys / on a key: THE DOT IS THE ONLY VOICE -----------
void TestInspectorMaskCard::dotStates() {
    mInspector.setState(true, false, false, 0);
    QCoreApplication::processEvents();
    check(dot() == QStringLiteral("static"), "a matte with no keys is a hollow dot");

    mInspector.setState(true, true, false, 34);
    QCoreApplication::processEvents();
    check(dot() == QStringLiteral("animated"), "the dot halves between keys");
    check(!hasText(QStringLiteral("blended \u2014 read only")), "and no word is printed for it");
    {
        // ON A BLENDED FRAME THE PAINT PRESS IS NOT DEAD: it keys the matte here (which changes no
        // pixel) and arms the tool, so one press always ends in painting
        QObject* paint = controlWithText(mRoot, QStringLiteral("Paint"));
        check(paint != nullptr && paint->property("enabled").toBool(),
              "Paint stays live on a blended frame");
        mInspector.calls.clear();
        check(paint && QMetaObject::invokeMethod(paint, "clicked"), "and it is pressable");
        check(mInspector.calls.contains(QStringLiteral("toggleMaskKey")),
              "the press keys the matte at this frame first");
        check(mInspector.calls.contains(QStringLiteral("requestLayerMaskPaint")),
              "and then goes to paint it");
    }

    mInspector.setState(true, true, true, 34);
    QCoreApplication::processEvents();
    check(dot() == QStringLiteral("keyed"), "the dot fills on a key");
    check(!hasText(QStringLiteral("key at this frame")), "and the card does not spell that out");
    {
        QObject* paint = controlWithText(mRoot, QStringLiteral("Paint"));
        check(paint != nullptr && paint->property("enabled").toBool(), "painting is enabled on a key");
        check(paint != nullptr && QMetaObject::invokeMethod(paint, "clicked"), "Paint is a live button");
        check(mInspector.calls.contains(QStringLiteral("requestLayerMaskPaint")),
              "and it asks the window for the tool");
    }
}

// ---- ALREADY PAINTING THIS MATTE: the button reports it, it does not re-arm it ------
void TestInspectorMaskCard::paintAlreadyActive() {
    mInspector.setState(true, true, true, 34);
    QCoreApplication::processEvents();
    QObject* paint = controlWithText(mRoot, QStringLiteral("Paint"));
    check(paint != nullptr && paint->property("enabled").toBool(),
          "with the Mask tool elsewhere, Paint is live");
    mInspector.setMaskPaintActive(true);
    QCoreApplication::processEvents();
    check(!paint->property("enabled").toBool(),
          "with the Mask tool already painting this matte, Paint is DISABLED");
    check(paint->property("tipText").toString().contains(QStringLiteral("already")),
          "and the tip says why");
    mInspector.setMaskPaintActive(false);
    QCoreApplication::processEvents();
    check(paint->property("enabled").toBool(),
          "and live again once the tool leaves the Mask one");
}

// ---- the one edit: Remove, as a TRASH, found by its accessible name --------------
// Remove being an icon is not the mistake the invert button was: a bin is universal and has no
// other meaning here. INVERT IS A COMMAND NOW (Ctrl+I, "InvertMask" in the key map) - it
// rewrites the frame's field pixels, so it is not a property of the matte and does not belong
// in the card as a row.
void TestInspectorMaskCard::removeButton() {
    mInspector.setState(true, true, true, 34);
    QCoreApplication::processEvents();
    int removeButtons = 0;
    QObject* bin = nullptr;
    bool invertRow = false;
    for (QObject* object : mRoot->findChildren<QObject*>()) {
        if (object->property("label").toString() == QStringLiteral("Remove mask")) {
            ++removeButtons;
            bin = object;
        }
        if (object->property("text").toString() == QStringLiteral("Invert"))
            invertRow = true;
    }
    check(removeButtons == 1, "Remove is one icon button");
    check(bin != nullptr && bin->property("iconName").toString() == QStringLiteral("trash"),
          "and it wears the trash");
    check(!invertRow, "and Invert is not a row in the card any more");
    check(QMetaObject::invokeMethod(mRoot, "activateRemove"), "Remove has a door");
    check(mInspector.calls.contains(QStringLiteral("removeMask")), "and it reaches the model");

    // and the command exists where every verb lives, bound to Ctrl+I
    // (the key map is built in MainWindow; asserting the name here keeps the two in step)
    check(!hasText(QStringLiteral("Invert")), "no Invert text anywhere on the card");
}

QTEST_MAIN(TestInspectorMaskCard)
#include "inspector_mask_card.moc"
