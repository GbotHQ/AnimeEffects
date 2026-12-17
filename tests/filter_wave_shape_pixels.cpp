// The wave deform filter's five SHAPE fields change the RENDERED frame.
//
// harness: Qt Test (QTEST_MAIN over an offscreen GL context - the app's own
// frame path is under test, so it needs a GL context and its read-back, but no
// window and no scene graph). Class budget: display, 10 s - MEASURED 2026-12-09
// at 1.6 s through ctest and 3.4 s run directly under tests/support/headless-x.sh
// (same binary, two runs; the spread is the wrapper's compositor start), for
// about forty 128x128 renders and no fixed sleep.
//
// The report (row 129): the wave card's speed, crest, ripple-vs-sway, dual
// direction and dual scale move in the panel and nothing changes in the render,
// because those five are not graph channels - they are the property's state
// track (core::WaveStateKey) and no writer touched it. This file pins the half
// the user sees, per field: a real document, the real gui::FilterRowModel, and
// renders of the app's own frame path (core::ObjectTree::render) around each
// gesture.
//
//   [0] CONTROL: two renders of the untouched document are byte-identical and
//       the frame carries artwork, so a difference below is the edit;
//   [1] SPEED, at frame 2 (the phase is `speed * seconds`, so frame 0 has no
//       displacement whatever the speed): one previewValue() step, NOT released,
//       changes the frame and the PLAYED wave; a second step changes it again;
//       the release renders exactly like the last preview; ONE undo renders the
//       control frame byte-for-byte and leaves no second step;
//   [2] CREST, the same;
//   [3] DEFORM (ripple -> sway) is a two-state switch, so it commits at once: one
//       command changes the frame, one undo restores it;
//   [4] the DUAL WAVE's DIRECTION, the same as [1];
//   [5] the DUAL WAVE's SCALE, the same as [1].
//
// The fixture (document + frame target) is shared with tests/filter_live_pixels.cpp
// and tests/live_step_cost.cpp - one document, so a test and a measurement
// describe the same frame. This file builds it with the STRIPED pattern: a UV
// displacement of uniform white is white, so a solid fill hides exactly these
// fields (MEASURED on it: a crest step moved 0 pixels).
//
// The device is a real core-profile context on the display the suite gives it
// (tests/support/headless-x.sh asserts the renderer; software is refused).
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

class TestFilterWaveShapePixels: public QObject {
    Q_OBJECT

private:
    // A field must move a real part of the frame, not a handful of edge pixels.
    // MEASURED 2026-12-09 on this fixture (128x128 canvas, one 64x64 striped layer
    // drawn at 32x32, frame 2 for speed and 0 for the rest): a first step moves
    // 931 (speed), 1074 (crest), 1121 (deform), 1382 (dual angle) and 1203 (dual
    // scale) pixels, against 871-904 for adding the preset wave at all. The bar
    // sits at a third of the smallest, and a case prints what it measured when a
    // run ever falls below it.
    static constexpr int kChangedPixels = 300;
    static constexpr QSize kCanvas = QSize(128, 128);
    static constexpr QSize kImage = QSize(64, 64);
    // The phase advances from the document FRAME, so a speed change is only a
    // displacement away from frame 0. 2 of the fixture's 0..4 range at 24 fps is
    // 1/12 s: speed 0.4 -> 3.0 moves the field by 0.22 of a cycle.
    static constexpr int kSpeedFrame = 2;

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
    // "Add filter" command is dropped so the stack holds the gesture alone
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

    // The shape the DOCUMENT holds, read the way the panel reads it (the state
    // track at the playhead), not from the renderer's cache.
    core::WaveKey::Data documentShape() { return mInspector->accessor().waveData(); }

    // The shape the RENDERER plays at the frame that was last drawn: the blend
    // wrote it into the node's expansion, so a value here is a value the pass
    // received.
    core::WaveKey::Data playedShape() { return mScene->layer(0)->timeLine()->current().wave(); }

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

        mScene.reset(new filter_frame::Scene(
            kCanvas, kImage, 1, filter_frame::Scene::Pattern::Stripes
        ));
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

    // The shared body of the four SCRUBBED shape fields: a preview step must
    // reach the document and the render, the release must keep exactly what the
    // last preview showed, and one undo must take the whole gesture back.
    void scrubbedField(int aField, double aFirst, double aSecond, const char* aTag) {
        // A wave is NOT inert on add (its preset is a visible water surface), so
        // the frame without the filter is a different control from the frame with
        // the preset shape - both are kept, and each step is compared with the one
        // it is really about.
        const filter_frame::Frame plain = render();
        gui::FilterRowModel* wave = addFilter(core::TimeKeyType_Wave);
        QVERIFY2(wave && wave->kind() == QStringLiteral("wave"), "[scrub] the wave row is up");
        const filter_frame::Frame before = render();
        QVERIFY2(plain.differingPixels(before) > kChangedPixels,
                 "[scrub] the added wave's preset already deforms the frame");

        wave->previewValue(aField, aFirst); // one step, NOT released
        const filter_frame::Frame first = render();
        const int firstDiff = before.differingPixels(first);
        if (firstDiff <= kChangedPixels)
            std::printf("  %s measured %d differing pixels\n", aTag, firstDiff);
        QVERIFY2(firstDiff > kChangedPixels,
                 "[scrub] the frame CHANGED during the drag (the shape field is live, not release-only)");

        wave->previewValue(aField, aSecond);
        const filter_frame::Frame second = render();
        QVERIFY2(first.differingPixels(second) > kChangedPixels,
                 "[scrub] a later step changed it again");

        // The release goes through the row's own one-shot setter.
        if (aField == gui::FilterRowModel::kWaveSpeedField)
            wave->setWaveSpeed(aSecond);
        else if (aField == gui::FilterRowModel::kWaveCrestField)
            wave->setWaveCrest(aSecond);
        else if (aField == gui::FilterRowModel::kWaveDualAngleField)
            wave->setWaveDualAngle(aSecond);
        else
            wave->setWaveDualScale(aSecond);
        QVERIFY2(render() == second, "[scrub] the release renders exactly like the last preview");

        bool undone = false;
        mScene->project().commandStack().undo(&undone);
        QVERIFY2(undone, "[scrub] the gesture is ONE undo step");
        QVERIFY2(render() == before, "[scrub] one undo restores the control frame byte-for-byte");
        QVERIFY2(mScene->project().commandStack().undo() == QString(), "[scrub] no second step");
        mScene->project().commandStack().redo();
        QVERIFY2(render() == second, "[scrub] redo restores the previewed frame");
        mScene->project().commandStack().undo();
        QVERIFY2(render() == before, "[scrub] and the undo takes it away again");
        removeFilter(core::TimeKeyType_Wave);
        QVERIFY2(render() == plain, "[scrub] removing the filter returns the undeformed frame");
    }

    void waveSpeedChangesTheFrame() {
        // Frame 0 has no phase advance (the field is `speed * seconds`), so the
        // speed case plays at a frame where the phase has moved.
        mScene->animator().setFrame(kSpeedFrame);
        mTime = mScene->time(kSpeedFrame);
        const filter_frame::Frame plain = render();
        gui::FilterRowModel* wave = addFilter(core::TimeKeyType_Wave);
        QVERIFY2(wave && wave->kind() == QStringLiteral("wave"), "[1] the wave row is up");
        const float preset = documentShape().speed();
        QVERIFY2(std::fabs(preset - core::WaveKey::Preset::speed) < 1e-4f,
                 "[1] the added wave carries its preset speed");
        const filter_frame::Frame before = render();
        QVERIFY2(plain.differingPixels(before) > kChangedPixels,
                 "[1] the added wave's preset already deforms the frame");

        wave->previewValue(wave->waveSpeedField(), 3.0); // not released
        QVERIFY2(std::fabs(documentShape().speed() - 3.0f) < 1e-4f,
                 "[1] the speed write reached the DOCUMENT's state track");
        const filter_frame::Frame first = render();
        QVERIFY2(std::fabs(playedShape().speed() - 3.0f) < 1e-4f,
                 "[1] the PLAYED wave carries the new speed (the renderer reads the state)");
        const int firstDiff = before.differingPixels(first);
        if (firstDiff <= kChangedPixels)
            std::printf("  [1] measured %d differing pixels\n", firstDiff);
        QVERIFY2(firstDiff > kChangedPixels,
                 "[1] the speed step CHANGED the frame during the drag");

        wave->previewValue(wave->waveSpeedField(), 6.0);
        const filter_frame::Frame second = render();
        QVERIFY2(first.differingPixels(second) > kChangedPixels,
                 "[1] a later speed step changed it again");
        wave->setWaveSpeed(6.0); // the release
        QVERIFY2(std::fabs(documentShape().speed() - 6.0f) < 1e-4f,
                 "[1] the release keeps the last step's speed");
        QVERIFY2(render() == second, "[1] the release renders exactly like the last preview");

        bool undone = false;
        mScene->project().commandStack().undo(&undone);
        QVERIFY2(undone, "[1] the speed gesture is ONE undo step");
        QVERIFY2(std::fabs(documentShape().speed() - preset) < 1e-4f,
                 "[1] one undo restores the preset speed in the document");
        QVERIFY2(render() == before, "[1] one undo restores the control frame byte-for-byte");
        QVERIFY2(mScene->project().commandStack().undo() == QString(), "[1] no second step");
        mScene->project().commandStack().redo();
        QVERIFY2(render() == second, "[1] redo restores the previewed frame");
        mScene->project().commandStack().undo();
        removeFilter(core::TimeKeyType_Wave);
        QVERIFY2(render() == plain, "[1] removing the filter returns the undeformed frame");
        mScene->animator().setFrame(0);
        mTime = mScene->time(0);
    }

    void waveCrestChangesTheFrame() {
        scrubbedField(gui::FilterRowModel::kWaveCrestField, 3.0, 0.4, "[2]");
    }

    void waveDeformChangesTheFrame() {
        const filter_frame::Frame plain = render();
        gui::FilterRowModel* wave = addFilter(core::TimeKeyType_Wave);
        QVERIFY2(wave && wave->kind() == QStringLiteral("wave"), "[3] the wave row is up");
        QVERIFY2(documentShape().deform() == core::WaveKey::Deform_Ripple,
                 "[3] the added wave starts in Ripple");
        const filter_frame::Frame before = render();

        // A two-state switch has no in-between, so it commits at once - one
        // command, exactly like the blur card's Directional box.
        wave->setWaveRipple(false);
        QVERIFY2(documentShape().deform() == core::WaveKey::Deform_Sway,
                 "[3] the toggle reached the document's state track");
        const filter_frame::Frame swayed = render();
        QVERIFY2(playedShape().deform() == core::WaveKey::Deform_Sway,
                 "[3] the PLAYED wave carries the sway deformation");
        const int diff = before.differingPixels(swayed);
        if (diff <= kChangedPixels)
            std::printf("  [3] measured %d differing pixels\n", diff);
        QVERIFY2(diff > kChangedPixels, "[3] ripple and sway render DIFFERENT frames");

        bool undone = false;
        mScene->project().commandStack().undo(&undone);
        QVERIFY2(undone, "[3] the toggle is ONE undo step");
        QVERIFY2(documentShape().deform() == core::WaveKey::Deform_Ripple,
                 "[3] one undo restores the ripple deformation");
        QVERIFY2(render() == before, "[3] one undo restores the control frame byte-for-byte");
        QVERIFY2(mScene->project().commandStack().undo() == QString(), "[3] no second step");
        mScene->project().commandStack().redo();
        QVERIFY2(render() == swayed, "[3] redo restores the swayed frame");
        mScene->project().commandStack().undo();
        removeFilter(core::TimeKeyType_Wave);
        QVERIFY2(render() == plain, "[3] removing the filter returns the undeformed frame");
    }

    void waveDualAngleChangesTheFrame() {
        scrubbedField(gui::FilterRowModel::kWaveDualAngleField, 120.0, 20.0, "[4]");
    }

    void waveDualScaleChangesTheFrame() {
        scrubbedField(gui::FilterRowModel::kWaveDualScaleField, 0.3, 2.0, "[5]");
    }
};

QTEST_MAIN(TestFilterWaveShapePixels)
#include "filter_wave_shape_pixels.moc"
