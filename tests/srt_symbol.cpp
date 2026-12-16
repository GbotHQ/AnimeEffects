// The Transform gizmo's visible geometry and hit targets must agree: corners
// are uniform scale, edge pucks are one axis, the origin moves, and the top
// rotation control is an explicit knob with a curved-arrow cursor. The ink comes
// from the live theme tokens in both themes.
// harness: Qt Test (a QApplication; the gizmo is painted through QPainter), ONE
// case on purpose: the checks build one symbol and then change its state
// (focus, theme, hidden origin), so each reads the previous state.
#include <QTest>

#include <QApplication>
#include <QColor>
#include <QDir>
#include <QImage>
#include <QLinearGradient>
#include <QPainter>
#include <QVector2D>
#include <cmath>
#include <cstdio>

#include "core/CameraInfo.h"
#include "core/RenderInfo.h"
#include "ctrl/srt/srt_Symbol.h"
#include "gui/theme/Colors.h"
#include "XCAssert.h"
#include "XCReport.h"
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
[[maybe_unused]] QByteArray aeCheckText(const char* aText) { return QByteArray(aText); }
[[maybe_unused]] QByteArray aeCheckText(const QString& aText) { return aText.toUtf8(); }

#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckText(what).constData(), __FILE__, __LINE__)

QColor pixel(const QImage& aImage, const QPointF& aPoint) {
    return QColor::fromRgba(aImage.pixel(
        int(std::lround(aPoint.x())), int(std::lround(aPoint.y()))
    ));
}

bool hasAccentInk(const QImage& aImage, const QRectF& aRect, const QColor& aBackground) {
    const int left = std::max(0, int(std::floor(aRect.left())));
    const int top = std::max(0, int(std::floor(aRect.top())));
    const int right = std::min(aImage.width() - 1, int(std::ceil(aRect.right())));
    const int bottom = std::min(aImage.height() - 1, int(std::ceil(aRect.bottom())));
    for (int y = top; y <= bottom; ++y) {
        for (int x = left; x <= right; ++x) {
            const QColor pixel = QColor::fromRgba(aImage.pixel(x, y));
            const int spread = std::max({pixel.red(), pixel.green(), pixel.blue()})
                - std::min({pixel.red(), pixel.green(), pixel.blue()});
            if (spread > 12 && pixel.rgb() != aBackground.rgb()) return true;
        }
    }
    return false;
}

bool differsIn(const QImage& aA, const QImage& aB, const QRectF& aRect) {
    const int left = std::max(0, int(std::floor(aRect.left())));
    const int top = std::max(0, int(std::floor(aRect.top())));
    const int right = std::min(aA.width() - 1, int(std::ceil(aRect.right())));
    const int bottom = std::min(aA.height() - 1, int(std::ceil(aRect.bottom())));
    for (int y = top; y <= bottom; ++y) {
        for (int x = left; x <= right; ++x) {
            if (aA.pixel(x, y) != aB.pixel(x, y)) return true;
        }
    }
    return false;
}
} // namespace

// The old main took an optional screenshot directory as argv[1]; the custom main
// below filters Qt Test's own options and keeps the positional argument.
static QStringList gTestArgs;

class TestSrtSymbol : public QObject {
    Q_OBJECT

private slots:
    void gizmoGeometryStatesAndThemeInk() {

    theme::Colors::activate(true, theme::kDefaultAccent);

    core::CameraInfo camera;
    camera.reset(QSize(800, 600), 1.0, QSize(0, 0), QPoint(400, 300));
    ctrl::srt::Symbol symbol;
    symbol.build(QMatrix4x4(), QRectF(-100.0f, -100.0f, 200.0f, 200.0f),
                 QVector2D(), camera);

    const QPointF center = camera.toScreenPos(QPointF(0.0f, 0.0f));
    const float half = 100.0f * ctrl::srt::getSymbolScale(camera);
    const QPointF corner = camera.toScreenPos(QPointF(half, half));
    const QPointF right = camera.toScreenPos(QPointF(half, 0.0f));
    const QPointF top = camera.toScreenPos(QPointF(0.0f, -half));
    const QPointF rotation = center + QPointF(0.0, -(half + 18.0));

    check(symbol.findFocus(QVector2D(center)).first == ctrl::srt::FocusType_Trans,
          "the origin is Move");
    check(symbol.findFocus(QVector2D(camera.toScreenPos(QPointF(8.0f, 6.0f)))).first
              == ctrl::srt::FocusType_Trans,
          "the frame interior is Move");
    check(symbol.findFocus(QVector2D(corner)).first == ctrl::srt::FocusType_Scale,
          "corner square is uniform Scale");
    check(symbol.findFocus(QVector2D(right)).first == ctrl::srt::FocusType_ScaleX,
          "right midpoint is Scale X");
    check(symbol.findFocus(QVector2D(camera.toScreenPos(QPointF(half + 6.0f, -half * 0.5f)))).first
              == ctrl::srt::FocusType_ScaleX,
          "the resizable band reaches outside the frame edge");
    check(symbol.findFocus(QVector2D(top)).first == ctrl::srt::FocusType_ScaleY,
          "top midpoint is Scale Y");
    check(rotation.y() < top.y(), "rotation sits outside the top edge");
    check(symbol.findFocus(QVector2D(rotation)).first == ctrl::srt::FocusType_Rotate,
          "the top handle is Rotate");
    check(symbol.findFocus(QVector2D(rotation + QPointF(10.0, 0.0))).first
              == ctrl::srt::FocusType_Rotate,
          "the rotation hit target is larger than its visible glyph");
    check(symbol.findFocus(QVector2D(center + QPointF(130.0, 130.0))).first == ctrl::srt::FocusType_TERM,
          "outside the gizmo is no focus");
    check(symbol.findFocus(QVector2D(center + QPointF(50.0, -(half + 18.0)))).first
              == ctrl::srt::FocusType_TERM,
          "rotation is an explicit handle, not the whole outside");
    check(symbol.findFocus(QVector2D(top), true).first == ctrl::srt::FocusType_ScaleY,
          "the top scale handle keeps its hit region");
    check(symbol.findFocus(QVector2D(center), true).first == ctrl::srt::FocusType_Pivot,
          "Alt over the origin claims the pivot before Move");

    QMatrix4x4 rotated;
    rotated.rotate(90.0f, 0.0f, 0.0f, 1.0f);
    ctrl::srt::Symbol rotatedSymbol;
    rotatedSymbol.build(rotated, QRectF(-100.0f, -100.0f, 200.0f, 200.0f),
                        QVector2D(), camera);
    check(rotatedSymbol.findFocus(QVector2D(center + QPointF(half + 18.0f, 0.0f))).first
              == ctrl::srt::FocusType_Rotate,
          "the rotation knob follows the content's own top edge when the layer turns");

    // A reflected local affine (negative determinant) reverses the projected
    // quad winding; hit testing must still accept the frame and its corners.
    QMatrix4x4 reflected;
    reflected.scale(-1.0f, 1.0f, 1.0f);
    ctrl::srt::Symbol reflectedSymbol;
    reflectedSymbol.build(reflected, QRectF(-100.0f, -100.0f, 200.0f, 200.0f),
                          QVector2D(), camera);
    check(reflectedSymbol.findFocus(QVector2D(camera.toScreenPos(QPointF(-40.0f, 20.0f)))).first
              == ctrl::srt::FocusType_Trans,
          "a reflected frame interior is still Move");
    check(reflectedSymbol.findFocus(QVector2D(camera.toScreenPos(QPointF(-half, half)))).first
              == ctrl::srt::FocusType_Scale,
          "a reflected frame corner is still Scale");

    QImage image(800, 600, QImage::Format_ARGB32_Premultiplied);
    image.fill(QColor(32, 32, 32));
    core::RenderInfo info;
    info.camera = camera;
    {
        QPainter painter(&image);
        symbol.draw(info, painter, ctrl::srt::FocusType_TERM, false);
    }
    const QColor darkBackground(32, 32, 32);
    const QPointF framePoint = camera.toScreenPos(QPointF(half * 0.5f, half));
    check(hasAccentInk(image, QRectF(framePoint.x() - 4.0, framePoint.y() - 4.0, 8.0, 8.0),
                       darkBackground),
          "the bounds frame uses accent ink rather than gray");
    check(hasAccentInk(image, QRectF(right.x() - 6.0, right.y() - 6.0, 12.0, 12.0), darkBackground)
          && hasAccentInk(image, QRectF(top.x() - 6.0, top.y() - 6.0, 12.0, 12.0), darkBackground),
          "axis handles use the same solid accent square language as the corners");
    check(hasAccentInk(image, QRectF(corner.x() - 6.0, corner.y() - 6.0, 12.0, 12.0), darkBackground),
          "uniform-scale corners are solid accent handles");
    check(hasAccentInk(image, QRectF(center.x() - 6.0, center.y() - 6.0, 12.0, 12.0), darkBackground),
          "the origin is a small accent crosshair");
    check(hasAccentInk(image, QRectF(rotation.x() - 7.0, rotation.y() - 7.0, 14.0, 14.0), darkBackground),
          "rotation is a small neutral knob");
    check(hasAccentInk(image, QRectF(center.x() - 2.0, rotation.y() + 3.0,
                                     4.0, top.y() - rotation.y() - 6.0), darkBackground),
          "a hairline connects the knob to the content's top edge");
    check(pixel(image, rotation + QPointF(10.0, 0.0)).rgb() == darkBackground.rgb(),
          "the rotation glyph stays visually small outside its hit target");

    QImage edgeFocused = image;
    const QPointF topQuarter = camera.toScreenPos(QPointF(-half * 0.5f, -half));
    const QPointF topRightQuarter = camera.toScreenPos(QPointF(half * 0.5f, -half));
    const QPointF bottomLeft = camera.toScreenPos(QPointF(-half, half));
    check(symbol.findFocus(QVector2D(top)).first == ctrl::srt::FocusType_ScaleY,
          "the top edge is the vertical-scale target");
    {
        QPainter painter(&edgeFocused);
        symbol.draw(info, painter, ctrl::srt::FocusType_ScaleY, false);
    }
    check(differsIn(edgeFocused, image,
                    QRectF(topQuarter.x() - 3.0, topQuarter.y() - 4.0, 7.0, 9.0))
              && differsIn(edgeFocused, image,
                           QRectF(topRightQuarter.x() - 3.0, topRightQuarter.y() - 4.0, 7.0, 9.0)),
          "hovering a scale edge accents the whole edge");
    check(pixel(edgeFocused, bottomLeft) == pixel(image, bottomLeft),
          "and leaves untouched handles at full contrast");

    int inkRows = 0;
    const QColor frameInk = theme::Colors::current().focus;
    for (int y = int(std::floor(topQuarter.y())) - 3;
         y <= int(std::floor(topQuarter.y())) + 3; ++y) {
        if (pixel(image, QPointF(topQuarter.x(), y)) == frameInk) {
            ++inkRows;
        }
    }
    check(inkRows == 1, "the frame ink occupies exactly one device row at DPR 1");

    int inked = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (image.pixel(x, y) != image.pixel(0, 0)) ++inked;
        }
    }
    check(inked > 800, "the gizmo paints a substantial, non-empty silhouette");

    symbol.findFocus(QVector2D(rotation));
    QImage focused = image;
    {
        QPainter painter(&focused);
        symbol.draw(info, painter, ctrl::srt::FocusType_Rotate, false);
    }
    check(focused != image, "hover/active rotation is visibly different from idle");

    QImage direct(800, 600, QImage::Format_ARGB32_Premultiplied);
    direct.fill(darkBackground);
    {
        QPainter painter(&direct);
        symbol.draw(info, painter, ctrl::srt::FocusType_TERM, false, false);
    }
    check(hasAccentInk(direct, QRectF(rotation.x() - 7.0, rotation.y() - 7.0, 14.0, 14.0),
                       darkBackground),
          "hiding the origin keeps the rotation knob visible");
    check(pixel(direct, center).rgb() == darkBackground.rgb(),
          "a hidden origin leaves the content centre unpainted");

    theme::Colors::activate(false, theme::kDefaultAccent);
    QImage light(800, 600, QImage::Format_ARGB32_Premultiplied);
    light.fill(QColor(220, 220, 220));
    {
        QPainter painter(&light);
        symbol.draw(info, painter, ctrl::srt::FocusType_TERM, false);
    }
    const QColor lightBackground(220, 220, 220);
    check(hasAccentInk(light, QRectF(right.x() - 6.0, right.y() - 6.0, 12.0, 12.0), lightBackground)
          && hasAccentInk(light, QRectF(top.x() - 6.0, top.y() - 6.0, 12.0, 12.0), lightBackground),
          "the light theme repaints solid accent handles");
    check(hasAccentInk(light, QRectF(rotation.x() - 7.0, rotation.y() - 7.0, 14.0, 14.0), lightBackground),
          "the light theme repaints the rotation handle");

    const QCursor pointer = ctrl::srt::rotationCursor();
    const QImage pointerImage = pointer.pixmap().toImage();
    check(!pointerImage.isNull() && pointerImage.width() == 32 && pointerImage.height() == 32,
          "the rotation cursor is a real 32px glyph");

    if (!gTestArgs.isEmpty()) {
        QDir().mkpath(gTestArgs.first());
        const auto save = [&](const char* aName, ctrl::srt::FocusType aFocus,
                              const QPointF& aPoint, bool aDark,
                              bool aShowPivot = true) {
            theme::Colors::activate(aDark, theme::kDefaultAccent);
            QImage shot(800, 600, QImage::Format_ARGB32_Premultiplied);
            QLinearGradient gradient(QPointF(0, 0), QPointF(800, 600));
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
            painter.setBrush(QColor(202, 112, 72, 170));
            painter.drawRoundedRect(QRectF(238, 205, 324, 190), 18, 18);
            painter.setBrush(QColor(238, 194, 112, 190));
            painter.drawEllipse(QRectF(310, 238, 180, 124));
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(42, 47, 58, 150));
            painter.drawEllipse(QRectF(350, 270, 100, 60));
            painter.end();

            symbol.build(QMatrix4x4(), QRectF(-162.0f, -95.0f, 324.0f, 190.0f),
                         QVector2D(), camera);
            if (aFocus != ctrl::srt::FocusType_TERM) {
                symbol.findFocus(QVector2D(aPoint), aFocus == ctrl::srt::FocusType_Pivot);
            } else {
                symbol.findFocus(QVector2D(center + QPointF(250, 250)));
            }
            QPainter gizmo(&shot);
            symbol.draw(info, gizmo, aFocus, false, aShowPivot);
            gizmo.end();
            const QString path = gTestArgs.first() + QLatin1Char('/')
                + QString::fromLocal8Bit(aName) + QStringLiteral(".png");
            shot.save(path);
            std::printf("SHOT %s\n", path.toLocal8Bit().constData());
        };
        const QPointF shotCorner = camera.toScreenPos(QPointF(162.0f, 95.0f));
        const QPointF shotRight = camera.toScreenPos(QPointF(162.0f, 0.0f));
        const QPointF shotTop = camera.toScreenPos(QPointF(0.0f, -95.0f));
        const QPointF shotRotation = center + QPointF(0.0, -(95.0 + 18.0));
        save("01-idle-dark", ctrl::srt::FocusType_TERM, QPointF(), true);
        save("02-move-dark", ctrl::srt::FocusType_Trans, center, true);
        save("03-uniform-scale-dark", ctrl::srt::FocusType_Scale, shotCorner, true);
        save("04-scale-x-dark", ctrl::srt::FocusType_ScaleX, shotRight, true);
        save("05-scale-y-dark", ctrl::srt::FocusType_ScaleY, shotTop, true);
        save("06-rotate-dark", ctrl::srt::FocusType_Rotate, shotRotation, true);
        save("07-idle-light", ctrl::srt::FocusType_TERM, QPointF(), false);
        save("08-rotation-dark", ctrl::srt::FocusType_Rotate, shotRotation, true, false);
        save("09-pivot-drag-dark", ctrl::srt::FocusType_Pivot, center, true, true);
        pointerImage.scaled(128, 128, Qt::KeepAspectRatio, Qt::FastTransformation)
            .save(gTestArgs.first()
                  + QStringLiteral("/10-rotation-cursor.png"));
    }
    }
};

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    for (int i = 1; i < argc; ++i) {
        const QString argument = QString::fromLocal8Bit(argv[i]);
        if (argument == QLatin1String("-o"))
            ++i;
        else if (!argument.startsWith(QLatin1Char('-')))
            gTestArgs << argument;
    }
    TestSrtSymbol test;
    return QTest::qExec(&test, argc, argv);
}
#include "srt_symbol.moc"
