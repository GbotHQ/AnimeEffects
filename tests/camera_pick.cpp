// The visual-selection pick's CROP camera.
//
// The pick must render one unit at the click's neighbourhood instead of the whole
// viewport (see docs/design/ui/visual-selection.md). `CameraInfo::croppedAt`
// gives that window the same pixels as the full camera: the clicked world point
// is the crop's centre, and scale, rotation and flip are unchanged, so a blur
// kernel or a mesh keeps its pixel scale. A wrong centre would pick a different
// layer; a wrong scale would sample a different mip level.
#include <QGuiApplication>
#include <QPointF>
#include <QSize>
#include <QTextStream>
#include <QVector2D>
#include <cmath>

#include "core/CameraInfo.h"
#include "XCAssert.h"

// The core library references the assert handler main() provides; this gate
// defines a null one, as the other core-only gates do.
XCAssertHandler* gXCAssertHandler = nullptr;

namespace {

int failures = 0;

void check(bool aOk, const QString& aWhat) {
    QTextStream out(stdout);
    out << (aOk ? "PASS  " : "FAIL  ") << aWhat << "\n";
    if (!aOk) ++failures;
}

} // namespace

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);

    core::CameraInfo camera;
    camera.reset(QSize(800, 600), 2.0, QSize(1000, 400), QPoint(0, 0));
    camera.setScale(1.7f);
    camera.setRotate(0.4f);
    camera.setFlip(true);

    const QPointF click(321.0, 123.0); // device pixels
    const QSize window(64, 48);
    const core::CameraInfo crop = camera.croppedAt(click, window);

    check(crop.deviceScreenSize() == window,
          QStringLiteral("the crop camera covers the requested device window (%1x%2)")
              .arg(crop.deviceScreenSize().width()).arg(crop.deviceScreenSize().height()));

    // The QPointF overload returns QPointF; keep the comparison in one type.
    const QVector2D worldAtClick = QVector2D(camera.toWorldPos(click / 2.0));
    const QVector2D cropCentreWorld = crop.toWorldPos(crop.screenCenter());
    check((cropCentreWorld - worldAtClick).length() < 0.01f,
          QStringLiteral("the clicked world point is the crop's centre (%1,%2 vs %3,%4)")
              .arg(cropCentreWorld.x()).arg(cropCentreWorld.y())
              .arg(worldAtClick.x()).arg(worldAtClick.y()));

    // The same neighbourhood, at the same screen offsets: a +10,-5 LOGICAL pixel
    // step from the click under the full camera is +10,-5 in the crop.
    const QVector2D neighbourWorld =
        QVector2D(camera.toWorldPos(click / 2.0 + QPointF(10.0, -5.0)));
    const QVector2D neighbourScreen = crop.toScreenPos(neighbourWorld);
    const QVector2D expected = crop.screenCenter() + QVector2D(10.0f, -5.0f);
    check((neighbourScreen - expected).length() < 0.5f,
          QStringLiteral("the neighbourhood keeps its screen offsets (%1,%2 vs %3,%4)")
              .arg(neighbourScreen.x()).arg(neighbourScreen.y())
              .arg(expected.x()).arg(expected.y()));

    QTextStream(stdout) << "=== result === "
                        << (failures == 0 ? QStringLiteral("all checks passed")
                                          : QStringLiteral("%1 FAILED").arg(failures))
                        << "\n";
    return failures == 0 ? 0 : 1;
}
