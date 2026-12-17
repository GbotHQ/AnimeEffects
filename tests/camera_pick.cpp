// The visual-selection pick's CROP camera.
//
// The pick must render one unit at the click's neighbourhood instead of the whole
// viewport (see docs/design/ui/visual-selection.md). `CameraInfo::croppedAt`
// gives that window the same pixels as the full camera: the clicked world point
// is the crop's centre, and scale, rotation and flip are unchanged, so a blur
// kernel or a mesh keeps its pixel scale. A wrong centre would pick a different
// layer; a wrong scale would sample a different mip level.
//
// harness: Qt Test (QGuiApplication for CameraInfo's Qt types; no window).
// Three cases over one camera, built in init().
#include <QGuiApplication>
#include <QPointF>
#include <QSize>
#include <QTextStream>
#include <QVector2D>
#include <QTest>
#include <cmath>

#include "core/CameraInfo.h"
#include "XCAssert.h"

// The core library references the assert handler main() provides; this gate
// defines a null one, as the other core-only gates do.
XCAssertHandler* gXCAssertHandler = nullptr;

namespace {

#define check(ok, what) \
    QTest::qVerify((ok), #ok, (what).toUtf8().constData(), __FILE__, __LINE__)

} // namespace

class TestCameraPick : public QObject {
    Q_OBJECT

    core::CameraInfo mCamera;
    core::CameraInfo mCrop;
    QPointF mClick;
    QSize mWindow;

private slots:
    void init() {
        mCamera.reset(QSize(800, 600), 2.0, QSize(1000, 400), QPoint(0, 0));
        mCamera.setScale(1.7f);
        mCamera.setRotate(0.4f);
        mCamera.setFlip(true);
        mClick = QPointF(321.0, 123.0); // device pixels
        mWindow = QSize(64, 48);
        mCrop = mCamera.croppedAt(mClick, mWindow);
    }

    void cropCoversTheRequestedDeviceWindow() {
        check(mCrop.deviceScreenSize() == mWindow,
              QStringLiteral("the crop camera covers the requested device window (%1x%2)")
                  .arg(mCrop.deviceScreenSize().width()).arg(mCrop.deviceScreenSize().height()));
    }

    void clickedWorldPointIsTheCropCentre() {
        // The QPointF overload returns QPointF; keep the comparison in one type.
        const QVector2D worldAtClick = QVector2D(mCamera.toWorldPos(mClick / 2.0));
        const QVector2D cropCentreWorld = mCrop.toWorldPos(mCrop.screenCenter());
        check((cropCentreWorld - worldAtClick).length() < 0.01f,
              QStringLiteral("the clicked world point is the crop's centre (%1,%2 vs %3,%4)")
                  .arg(cropCentreWorld.x()).arg(cropCentreWorld.y())
                  .arg(worldAtClick.x()).arg(worldAtClick.y()));
    }

    void neighbourhoodKeepsItsScreenOffsets() {
        // The same neighbourhood, at the same screen offsets: a +10,-5 LOGICAL pixel
        // step from the click under the full camera is +10,-5 in the crop.
        const QVector2D neighbourWorld =
            QVector2D(mCamera.toWorldPos(mClick / 2.0 + QPointF(10.0, -5.0)));
        const QVector2D neighbourScreen = mCrop.toScreenPos(neighbourWorld);
        const QVector2D expected = mCrop.screenCenter() + QVector2D(10.0f, -5.0f);
        check((neighbourScreen - expected).length() < 0.5f,
              QStringLiteral("the neighbourhood keeps its screen offsets (%1,%2 vs %3,%4)")
                  .arg(neighbourScreen.x()).arg(neighbourScreen.y())
                  .arg(expected.x()).arg(expected.y()));
    }
};

QTEST_GUILESS_MAIN(TestCameraPick)

#include "camera_pick.moc"
