// A FILTER field's scrub changes the RENDERED frame WHILE THE DRAG MOVES.
//
// gui::FilterRowModel::previewValue is the call the inspector's number field
// makes on every pointer step; inspector_live_scrub.cpp pins what that does to
// the DOCUMENT. This gate pins the half the user sees: the same row model, a real
// document, and renders of the app's own frame path (core::ObjectTree::render)
// taken around a step that has NOT been released yet - so a field that only
// commits on release fails here no matter how correct its write is.
//
//   [0] CONTROL: two renders of the untouched document are byte-identical (and
//       the frame carries artwork), so a difference below is the edit;
//   [1] the BLUR AMOUNT field: one previewValue() step, no release, changes the
//       frame (its three-channel write reaches the isolating composite), and a
//       second step changes it again;
//   [2] the RELEASE renders exactly like the last preview - the drag showed what
//       the commit keeps;
//   [3] ONE undo renders the control frame byte-for-byte and there is no second
//       undo step: the gesture was one command;
//   [4] the WAVE strength channel: the same, through the deform pass;
//   [5] the wave's WAVELENGTH channel too (a second channel of the same
//       property), with its release and undo.
//
// The fixture (document + frame target) is shared with tests/live_step_cost.cpp,
// the tool that measures what one step costs.
//
// The device is a real core-profile context on the display the suite gives it
// (tests/support/headless-x.sh asserts the renderer; software is refused).
// harness: Qt Test (QTEST_MAIN over an offscreen GL context; the frame path is
// under test).
#include <QApplication>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLVersionFunctionsFactory>
#include <QSurfaceFormat>
#include <QTest>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>

#include "XCAssert.h"
#include "filter_frame_fixture.h"
#include "gl/Global.h"
#include "gl/VertexArrayObject.h"
#include "gui/AudioPlaybackWidget.h"
#include "gui/ViaPoint.h"
#include "gui/qml/FilterStackModel.h"
#include "gui/qml/InspectorViewModel.h"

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
XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

namespace gui {
// The model only reaches this from the asset chooser; this gate never opens it.
img::ResourceNode* ViaPoint::requireOneResource() { return nullptr; }
} // namespace gui

class TestFilterLivePixels: public QObject {
    Q_OBJECT

private:
    // A step must move a real part of the frame, not a handful of edge pixels.
    // MEASURED on this fixture (128x128, one 64x64 layer): a blur amount step 1963
    // differing pixels, a wave strength step 580, a wavelength step 779 - the bar
    // sits at a third of the smallest, and a case prints what it measured when a
    // run ever falls below it.
    static constexpr int kChangedPixels = 200;
    static constexpr QSize kCanvas = QSize(128, 128);
    static constexpr QSize kImage = QSize(64, 64);

    QOffscreenSurface mSurface;
    QOpenGLContext mContext;
    QScopedPointer<gl::VertexArrayObject> mDefaultVao;
    std::unique_ptr<filter_frame::Scene> mScene;
    std::unique_ptr<gui::InspectorViewModel> mInspector;
    std::unique_ptr<filter_frame::Target> mTarget;
    core::TimeInfo mTime;

    // Every render flushes the blend first: that is the driver's
    // flushPendingBlend, and without it a frame samples the values from before
    // the step (the master cache is still stamped for this frame).
    filter_frame::Frame render() {
        return mTarget->render(mScene->tree(), mTime, kCanvas, /*aFlush=*/true);
    }

    // Adding the filter is SETUP, not part of what this gate counts: its own
    // "Add filter" command is dropped so the stack holds the scrub gesture alone
    // (which is what "one undo step" is asserted against).
    gui::FilterRowModel* addFilter(core::TimeKeyType aType) {
        mInspector->filters()->addFilter(int(aType));
        mScene->project().commandStack().clear();
        gui::FilterRowModel* found = nullptr;
        for (int i = 0; i < mInspector->filters()->rows().size(); ++i) {
            gui::FilterRowModel* row = mInspector->filters()->rowAt(i);
            if (row && row->type() == int(aType))
                found = row;
        }
        return found;
    }

    void removeFilter(core::TimeKeyType aType) {
        mInspector->filters()->removeFilter(int(aType));
        mScene->project().commandStack().clear();
    }

    static float base(const core::TimeLine& aLine, core::TimeKeyType aType, int aComponent) {
        return aLine.channelBaseValue(aType, aComponent);
    }

private slots:
    void initTestCase() {
        QSurfaceFormat format;
        format.setProfile(QSurfaceFormat::CoreProfile);
        format.setVersion(gl::Global::kVersion.first, gl::Global::kVersion.second);
        QSurfaceFormat::setDefaultFormat(format);
        mSurface.setFormat(format);
        mSurface.create();
        mContext.setFormat(format);
        QVERIFY2(mSurface.isValid(), "the offscreen surface is valid");
        QVERIFY2(mContext.create(), "a GL context is created");
        QVERIFY2(mContext.makeCurrent(&mSurface), "the GL context is current");
        auto* funcs = QOpenGLVersionFunctionsFactory::get<gl::Global::Functions>(&mContext);
        QVERIFY2(funcs && funcs->initializeOpenGLFunctions(), "the GL functions initialize");
        gl::Global::setContext(mContext, mSurface);
        gl::Global::setFunctions(*funcs);
        mDefaultVao.reset(new gl::VertexArrayObject());
        mDefaultVao->bind();

        mScene.reset(new filter_frame::Scene(kCanvas, kImage, 1));
        mInspector.reset(new gui::InspectorViewModel(nullptr));
        mInspector->setProject(&mScene->project());
        mInspector->setTarget(mScene->layer(0));
        mTime = mScene->time(0);
        mTarget.reset(new filter_frame::Target(kCanvas));
    }

    void cleanupTestCase() {
        // The document owns GL textures and meshes: release it while the context
        // is still current.
        mInspector.reset();
        mTarget.reset();
        mScene.reset();
        mDefaultVao.reset();
        mContext.doneCurrent();
    }

    void framePathIsStable() {
        const filter_frame::Frame first = render();
        const filter_frame::Frame second = render();
        QVERIFY2(first == second, "[0] two renders of the untouched document are identical");
        QVERIFY2(first.inkPixels() > 1000, "[0] the fixture draws artwork");
    }

    void blurAmountPreviewsDuringTheDrag() {
        gui::FilterRowModel* blur = addFilter(core::TimeKeyType_Blur);
        QVERIFY2(blur && blur->kind() == QStringLiteral("blur"), "[1] the blur row is up");
        const filter_frame::Frame before = render();

        blur->previewValue(blur->amountChannel(), 12.0); // one step, NOT released
        QVERIFY2(base(*mScene->layer(0)->timeLine(), core::TimeKeyType_Blur, 0) > 0.0f,
                 "[1] the preview reached the document");
        const filter_frame::Frame first = render();
        const int firstDiff = before.differingPixels(first);
        if (firstDiff <= kChangedPixels)
            std::printf("  [1] measured %d differing pixels\n", firstDiff);
        QVERIFY2(firstDiff > kChangedPixels,
                 "[1] the frame CHANGED during the drag (the amount is live, not release-only)");

        blur->previewValue(blur->amountChannel(), 28.0);
        const filter_frame::Frame second = render();
        QVERIFY2(first.differingPixels(second) > kChangedPixels,
                 "[1] a later step changed it again (every step is drawn)");

        blur->setAmount(28.0); // the release
        QVERIFY2(render() == second, "[2] the release renders exactly like the last preview");

        bool undone = false;
        mScene->project().commandStack().undo(&undone);
        QVERIFY2(undone, "[3] the gesture is one undo step");
        const filter_frame::Frame undoneFrame = render();
        QVERIFY2(undoneFrame == before, "[3] one undo restores the control frame byte-for-byte");
        QVERIFY2(mScene->project().commandStack().undo() == QString(), "[3] no second step");
        mScene->project().commandStack().redo();
        QVERIFY2(render() == second, "[3] redo restores the previewed frame");
        mScene->project().commandStack().undo();
        QVERIFY2(render() == before, "[3] and the undo takes it away again");
        removeFilter(core::TimeKeyType_Blur);
        QVERIFY2(render() == before, "[3] removing an inert filter returns the untouched frame");
    }

    void waveChannelsPreviewsDuringTheDrag() {
        gui::FilterRowModel* wave = addFilter(core::TimeKeyType_Wave);
        QVERIFY2(wave && wave->kind() == QStringLiteral("wave"), "[4] the wave row is up");
        const filter_frame::Frame before = render();

        wave->previewValue(0, 30.0); // strength, the first graph channel - not released
        QVERIFY2(std::fabs(base(*mScene->layer(0)->timeLine(), core::TimeKeyType_Wave, 0) - 30.0f)
                     < 1e-4f,
                 "[4] the preview reached the document");
        const filter_frame::Frame strength = render();
        const int strengthDiff = before.differingPixels(strength);
        if (strengthDiff <= kChangedPixels)
            std::printf("  [4] measured %d differing pixels\n", strengthDiff);
        QVERIFY2(strengthDiff > kChangedPixels,
                 "[4] the frame CHANGED during the drag (a wave channel is live, not release-only)");
        wave->setWaveStrength(30.0);
        QVERIFY2(render() == strength, "[4] the release renders exactly like the last preview");
        mScene->project().commandStack().undo();
        QVERIFY2(render() == before, "[4] one undo restores the control frame byte-for-byte");
        QVERIFY2(mScene->project().commandStack().undo() == QString(), "[4] no second undo step");

        // [5] A second channel of the same property: the wavelength.
        mScene->project().commandStack().redo(); // the strength is back for this gesture
        const filter_frame::Frame withStrength = render();
        wave->previewValue(1, 96.0);
        const filter_frame::Frame wavelength = render();
        const int wavelengthDiff = wavelength.differingPixels(withStrength);
        if (wavelengthDiff <= kChangedPixels)
            std::printf("  [5] measured %d differing pixels\n", wavelengthDiff);
        QVERIFY2(wavelengthDiff > kChangedPixels,
                 "[5] the wavelength step changed the frame during the drag");
        wave->setWaveWavelength(96.0);
        QVERIFY2(render() == wavelength, "[5] and the release keeps it");
        mScene->project().commandStack().undo();
        QVERIFY2(render() == withStrength, "[5] one undo restores the previous wave frame");
        // The strength gesture [4] put back is the only other entry, so the next
        // undo takes the wave to the control frame: two gestures, two steps.
        mScene->project().commandStack().undo();
        QVERIFY2(render() == before, "[5] the two gestures were two steps, not one");
        QVERIFY2(mScene->project().commandStack().undo() == QString(), "[5] nothing else is left");
        removeFilter(core::TimeKeyType_Wave);
    }
};

QTEST_MAIN(TestFilterLivePixels)
#include "filter_live_pixels.moc"
