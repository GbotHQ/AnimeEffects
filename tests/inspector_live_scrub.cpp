// A scrubbed Properties field previews the DOCUMENT while the drag moves, and
// the whole gesture is ONE undo step.
//
// The report: "fields that should be able to preview live while scrubbing don't,
// like position and opacity". The field's QML half is gated by
// inspector_scrub_preview.cpp; this gate pins the document half through the real
// gui::InspectorViewModel / gui::prop::KeyAccessor:
//
//   [1] POSITION, static: previewValue(0, ...) changes the channel base value on
//       every step, the commit closes the gesture, and ONE undo restores the
//       value the scrub began with;
//   [2] OPACITY, static: the same, including 0 (the field's own clamp), and
//       every step announces the base value the canvas re-blends from;
//   [3] OPACITY, animated: the preview edits the key at the playhead (creating
//       none), announces it, and one undo restores it;
//   [4] ROTATE reports degrees to the panel and radians in the document, live;
//   [5] a frame-linked Move key materialises nothing extra and leaves the
//       unscrubbed sibling alone;
//   [6] HSV hue previews through the filter row's own path;
//   [7] the image center previews live too (its two stores move together);
//   [8] the BLUR AMOUNT previews live and writes the WHOLE ellipse (X = Y =
//       amount, angle 0) in the one command the release finishes;
//   [9] a keyed BLUR channel previews through its key, and the amount gesture on
//       that frame materialises the other two channels, which one undo removes;
//   [10] a WAVE graph channel previews its base value live (one undo);
//   [11] a keyed WAVE channel previews through its key on a LINKED frame and
//       leaves the four siblings alone;
//   [12] the wave's five SHAPE rows (speed, crest, ripple-vs-sway, the dual
//       wave's angle and scale) preview live into the property's STATE track and
//       one undo takes the gesture back - the write that reaches the renderer;
//   [13] a state-key track (a project migrated from the legacy bundle keys) takes
//       the same write at the PLAYHEAD: the key the frame plays is what changes,
//       the base state is untouched, and one undo puts the key's shape back.
//
// Headless: no GL, no widgets, no .anie fixture.
// harness: Qt Test (QTEST_GUILESS_MAIN; the model needs no window)
#include <QTest>
#include <cmath>
#include <cstdio>

#include "core/Animator.h"
#include "core/ChannelTrack.h"
#include "core/FolderNode.h"
#include "core/Project.h"
#include "core/PropertyTrack.h"
#include "core/TimeKeyExpans.h"
#include "core/TimeLine.h"
#include "core/TimeLineEvent.h"
#include "core/WaveStateKey.h"
#include "gui/ViaPoint.h"
#include "gui/qml/FilterStackModel.h"
#include "gui/qml/InspectorRowModel.h"
#include "gui/qml/InspectorViewModel.h"
#include "XCAssert.h"
#include "XCReport.h"

#include "gui/AudioPlaybackWidget.h"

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
// The model only calls this from the asset chooser; a headless gate never opens
// the dialog. Defining the one symbol keeps the test free of the GL/dialog stack.
img::ResourceNode* ViaPoint::requireOneResource() { return nullptr; }
} // namespace gui

namespace {

class TestAnimator: public core::Animator {
public:
    core::Frame currentFrame() const override { return mFrame; }
    void stop() override {}
    void suspend() override {}
    void resume() override {}
    bool isSuspended() const override { return false; }
    void setFrame(int aFrame) { mFrame = core::Frame(aFrame); }

private:
    core::Frame mFrame;
};

bool nearly(double a, double b) { return std::fabs(a - b) <= 1e-4; }

float base(const core::TimeLine& aLine, core::TimeKeyType aType, int aComponent) {
    return aLine.channelBaseValue(aType, aComponent);
}

float keyValue(const core::TimeLine& aLine, core::TimeKeyType aType, int aComponent, int aFrame) {
    const core::ChannelKey* key = aLine.channelKey(aType, aComponent, aFrame);
    return key ? key->value() : -1000.0f;
}

// A fresh inspector over a fresh project. Every scenario gets its own stack so
// "one undo step" is countable: the first undo must find the gesture's command.
struct Fixture {
    TestAnimator animator;
    core::Project project;
    core::FolderNode folder;
    gui::InspectorViewModel inspector;

    Fixture(): project(QStringLiteral("live_scrub.anie"), animator, nullptr),
               folder(QStringLiteral("live")), inspector(nullptr) {
        project.attribute().setFrameRange(util::Range(0, 30));
        project.attribute().setFps(24);
        animator.setFrame(10);
        inspector.setProject(&project);
        inspector.setTarget(&folder);
    }
};

// Adding a filter is SETUP, not part of the gesture these cases count: its own
// "Add filter" command is dropped, so "one undo step" is asserted against the
// scrub alone.
void addFilter(core::TimeKeyType aType, Fixture& aFixture) {
    aFixture.inspector.filters()->addFilter(int(aType));
    aFixture.project.commandStack().clear();
    aFixture.inspector.refresh();
}

} // namespace

class TestInspectorLiveScrub: public QObject {
    Q_OBJECT

private slots:
    void positionStatic() {
        Fixture f;
        f.folder.setDefaultPosture(QVector2D(100.0f, 200.0f));
        f.inspector.refresh();
        core::TimeLine& line = *f.folder.timeLine();
        QVERIFY2(nearly(base(line, core::TimeKeyType_Move, 0), 100.0f),
                 "[1] the static X starts at 100");

        f.inspector.move()->previewValue(0, 130.0);
        QVERIFY2(nearly(base(line, core::TimeKeyType_Move, 0), 130.0f),
                 "[1] the first scrub step already moved the document");
        f.inspector.move()->previewValue(0, 160.0);
        QVERIFY2(nearly(base(line, core::TimeKeyType_Move, 0), 160.0f),
                 "[1] a later step moved it again");
        f.inspector.move()->setX(160.0); // the release
        QVERIFY2(nearly(base(line, core::TimeKeyType_Move, 0), 160.0f),
                 "[1] the commit keeps the last step's value");
        QVERIFY2(!line.hasChannelKeys(core::TimeKeyType_Move, 0),
                 "[1] a static edit creates no key");
        QVERIFY2(nearly(base(line, core::TimeKeyType_Move, 1), 200.0f), "[1] Y is untouched");

        bool undone = false;
        const QString first = f.project.commandStack().undo(&undone);
        QVERIFY2(undone && !first.isEmpty(), "[1] the gesture is ONE undo step");
        QVERIFY2(nearly(base(line, core::TimeKeyType_Move, 0), 100.0f),
                 "[1] undo restores the value the scrub began with");
        QVERIFY2(f.project.commandStack().undo() == QString(),
                 "[1] there is no second step to undo");
        f.project.commandStack().redo();
        QVERIFY2(nearly(base(line, core::TimeKeyType_Move, 0), 160.0f),
                 "[1] redo restores the committed value");
    }

    void opacityStatic() {
        Fixture f;
        f.folder.setDefaultOpacity(1.0f);
        f.inspector.refresh();
        core::TimeLine& line = *f.folder.timeLine();

        // Every live step must ANNOUNCE the base value, or the canvas never
        // re-blends between the first write and the release.
        int liveEvents = 0;
        int baseEvents = 0;
        auto slot = f.project.onTimeLineModified.connect(
            [&](core::TimeLineEvent& aEvent, bool aUndone) {
                if (aUndone)
                    return;
                ++liveEvents;
                for (const core::TimeLineEvent::Target& target : aEvent.baseValueTargets()) {
                    if (target.node == &f.folder && target.pos.type() == core::TimeKeyType_Opacity)
                        ++baseEvents;
                }
            }
        );

        f.inspector.opacity()->previewValue(0, 0.8);
        QVERIFY2(nearly(base(line, core::TimeKeyType_Opacity, 0), 0.8f),
                 "[2] a scrub step changes the opacity live");
        f.inspector.opacity()->previewValue(0, 0.25);
        QVERIFY2(nearly(base(line, core::TimeKeyType_Opacity, 0), 0.25f),
                 "[2] a later step reaches 25%");
        f.inspector.opacity()->previewValue(0, 0.0);
        QVERIFY2(nearly(base(line, core::TimeKeyType_Opacity, 0), 0.0f),
                 "[2] the live field can reach 0%");
        f.inspector.opacity()->previewValue(0, 0.5);
        QVERIFY2(liveEvents >= 3, "[2] every live step announced the edit");
        QVERIFY2(baseEvents == liveEvents,
                 "[2] each announcement names the opacity base value");
        f.inspector.opacity()->setOpacity(0.5);
        QVERIFY2(nearly(base(line, core::TimeKeyType_Opacity, 0), 0.5f), "[2] the commit is 50%");
        f.project.onTimeLineModified.disconnect(slot);

        bool undone = false;
        f.project.commandStack().undo(&undone);
        QVERIFY2(undone, "[2] the opacity gesture is one undo step");
        QVERIFY2(nearly(base(line, core::TimeKeyType_Opacity, 0), 1.0f), "[2] undo restores 100%");
        QVERIFY2(f.project.commandStack().undo() == QString(), "[2] no second step");
        f.project.commandStack().redo();
        QVERIFY2(nearly(base(line, core::TimeKeyType_Opacity, 0), 0.5f), "[2] redo restores 50%");
    }

    void opacityAnimated() {
        Fixture f;
        core::TimeLine& line = *f.folder.timeLine();
        core::ChannelTrack* track = line.channelTrack(core::TimeKeyType_Opacity, 0);
        QVERIFY2(track != nullptr, "[3] the opacity track exists");
        track->insertKey(10, 0.2f);
        f.inspector.refresh();
        const int keysBefore = track->keyCount();

        int keyEvents = 0;
        auto keySlot = f.project.onTimeLineModified.connect(
            [&](core::TimeLineEvent& aEvent, bool aUndone) {
                if (aUndone)
                    return;
                for (const core::TimeLineEvent::Target& target : aEvent.targets()) {
                    if (target.node == &f.folder && target.pos.type() == core::TimeKeyType_Opacity
                        && target.pos.index() == 10)
                        ++keyEvents;
                }
            }
        );

        f.inspector.opacity()->previewValue(0, 0.4);
        QVERIFY2(nearly(keyValue(line, core::TimeKeyType_Opacity, 0, 10), 0.4f),
                 "[3] the key at the playhead previews live");
        f.inspector.opacity()->previewValue(0, 0.6);
        QVERIFY2(nearly(keyValue(line, core::TimeKeyType_Opacity, 0, 10), 0.6f),
                 "[3] a later step rewrites the same key");
        QVERIFY2(keyEvents >= 2, "[3] each step announced the key at the playhead");
        f.project.onTimeLineModified.disconnect(keySlot);
        f.inspector.opacity()->setOpacity(0.6);
        QVERIFY2(track->keyCount() == keysBefore, "[3] the scrub creates no extra key");

        bool undone = false;
        f.project.commandStack().undo(&undone);
        QVERIFY2(undone, "[3] the keyed gesture is one undo step");
        QVERIFY2(nearly(keyValue(line, core::TimeKeyType_Opacity, 0, 10), 0.2f),
                 "[3] undo restores the key's old value");
        QVERIFY2(f.project.commandStack().undo() == QString(), "[3] no second step");
        f.project.commandStack().redo();
        QVERIFY2(nearly(keyValue(line, core::TimeKeyType_Opacity, 0, 10), 0.6f),
                 "[3] redo restores 0.6");
    }

    void rotateDegrees() {
        Fixture f;
        f.inspector.rotate()->previewValue(0, 45.0);
        const float radians = base(*f.folder.timeLine(), core::TimeKeyType_Rotate, 0);
        QVERIFY2(std::fabs(radians - 0.7853982f) < 1e-4f,
                 "[4] a live rotate step writes radians to the document");
        f.inspector.rotate()->setAngle(90.0);
        QVERIFY2(std::fabs(base(*f.folder.timeLine(), core::TimeKeyType_Rotate, 0) - 1.5707963f)
                     < 1e-4f,
                 "[4] the commit writes the final angle once");
        f.project.commandStack().undo();
        QVERIFY2(nearly(base(*f.folder.timeLine(), core::TimeKeyType_Rotate, 0), 0.0f),
                 "[4] undo restores the pre-scrub angle");
    }

    void opacityAutoKeyCreatesOneKey() {
        Fixture f;
        f.folder.setDefaultOpacity(1.0f);
        f.inspector.accessor().setAutoKey(true);
        f.inspector.refresh();
        core::TimeLine& line = *f.folder.timeLine();
        core::ChannelTrack* track = line.channelTrack(core::TimeKeyType_Opacity, 0);
        QVERIFY2(track != nullptr, "[3b] the opacity track exists");

        f.inspector.opacity()->previewValue(0, 0.5);
        QVERIFY2(track->keyCount() == 1, "[3b] the first live step materialised the key");
        QVERIFY2(nearly(keyValue(line, core::TimeKeyType_Opacity, 0, 10), 0.5f),
                 "[3b] the created key holds the live value");
        f.inspector.opacity()->previewValue(0, 0.75);
        QVERIFY2(nearly(keyValue(line, core::TimeKeyType_Opacity, 0, 10), 0.75f),
                 "[3b] a later step rewrites it");
        f.inspector.opacity()->setOpacity(0.75);

        bool undone = false;
        f.project.commandStack().undo(&undone);
        QVERIFY2(undone, "[3b] auto-key plus the value is ONE undo step");
        QVERIFY2(track->keyCount() == 0, "[3b] undo removes the key the gesture created");
        QVERIFY2(nearly(base(line, core::TimeKeyType_Opacity, 0), 1.0f),
                 "[3b] and the static value stays 100%");
        f.project.commandStack().redo();
        QVERIFY2(track->keyCount() == 1, "[3b] redo recreates the key");
        QVERIFY2(nearly(keyValue(line, core::TimeKeyType_Opacity, 0, 10), 0.75f),
                 "[3b] with the committed value");
    }

    void moveGroupsDoNotCrossKey() {
        Fixture f;
        core::TimeLine& line = *f.folder.timeLine();
        f.folder.setDefaultPosture(QVector2D(100.0f, 200.0f));
        f.inspector.refresh();
        core::ChannelTrack* x = line.channelTrack(core::TimeKeyType_Move, 0);
        core::ChannelTrack* cx = line.channelTrack(core::TimeKeyType_Move, 2);
        QVERIFY2(x && cx, "[5b] the position and centroid tracks exist");

        // A keyed CENTROID must not turn a static position edit into a key.
        cx->insertKey(10, 7.0f);
        f.inspector.refresh();
        f.inspector.move()->previewValue(0, 130.0);
        QVERIFY2(nearly(base(line, core::TimeKeyType_Move, 0), 130.0f),
                 "[5b] the static position still previews its base value");
        QVERIFY2(!line.hasChannelKey(core::TimeKeyType_Move, 0, 10),
                 "[5b] a keyed centroid does not materialise a position key");
        f.inspector.move()->setX(130.0);
        f.project.commandStack().undo();
        QVERIFY2(nearly(base(line, core::TimeKeyType_Move, 0), 100.0f),
                 "[5b] one undo restores the position base");
        cx->clearKeys();

        // The reverse: a keyed POSITION must not turn a static centroid edit
        // into a key.
        x->insertKey(10, 3.0f);
        f.inspector.refresh();
        f.inspector.move()->previewValue(2, 5.0);
        QVERIFY2(nearly(base(line, core::TimeKeyType_Move, 2), 5.0f),
                 "[5b] the static centroid previews its base value");
        QVERIFY2(!line.hasChannelKey(core::TimeKeyType_Move, 2, 10),
                 "[5b] a keyed position does not materialise a centroid key");
        f.inspector.move()->setCentroidX(5.0);
        f.project.commandStack().undo();
        QVERIFY2(nearly(base(line, core::TimeKeyType_Move, 2), 0.0f),
                 "[5b] one undo restores the centroid base");
    }

    void moveLinkedKey() {
        Fixture f;
        core::TimeLine& line = *f.folder.timeLine();
        core::ChannelTrack* x = line.channelTrack(core::TimeKeyType_Move, 0);
        core::ChannelTrack* y = line.channelTrack(core::TimeKeyType_Move, 1);
        QVERIFY2(x && y, "[5] the Move pair exists");
        x->insertKey(10, 1.0f);
        y->insertKey(10, 2.0f);
        f.inspector.refresh();
        QVERIFY2(line.frameEditIsLinked(core::TimeKeyType_Move, 10),
                 "[5] the frame is a linked property key");

        f.inspector.move()->previewValue(0, 5.0);
        QVERIFY2(nearly(keyValue(line, core::TimeKeyType_Move, 0, 10), 5.0f),
                 "[5] X previews through its key");
        QVERIFY2(nearly(keyValue(line, core::TimeKeyType_Move, 1, 10), 2.0f),
                 "[5] the unscrubbed sibling Y is untouched");
        QVERIFY2(x->keyCount() == 1 && y->keyCount() == 1, "[5] no sibling key was duplicated");
        f.inspector.move()->setX(5.0);
        f.project.commandStack().undo();
        QVERIFY2(nearly(keyValue(line, core::TimeKeyType_Move, 0, 10), 1.0f),
                 "[5] one undo restores X");
        QVERIFY2(nearly(keyValue(line, core::TimeKeyType_Move, 1, 10), 2.0f),
                 "[5] and leaves Y at its own value");
    }

    void hsvThroughFilterRow() {
        Fixture f;
        f.inspector.filters()->addFilter(core::TimeKeyType_HSV);
        gui::FilterRowModel* hsv = f.inspector.filters()->rowAt(0);
        QVERIFY2(hsv && hsv->kind() == QStringLiteral("hsv"), "[6] the HSV row is up");
        hsv->previewValue(0, 42.0);
        QVERIFY2(nearly(base(*f.folder.timeLine(), core::TimeKeyType_HSV, 0), 42.0f),
                 "[6] hue previews like the transform fields");
        hsv->setHue(60);
        QVERIFY2(nearly(base(*f.folder.timeLine(), core::TimeKeyType_HSV, 0), 60.0f),
                 "[6] the commit is 60");
        f.project.commandStack().undo();
        QVERIFY2(nearly(base(*f.folder.timeLine(), core::TimeKeyType_HSV, 0), 0.0f),
                 "[6] one undo restores the pre-scrub hue");
    }

    void imageCenterStatic() {
        Fixture f;
        core::TimeLine& line = *f.folder.timeLine();

        const float beforeX = base(line, core::TimeKeyType_Image, 0);
        const float beforeY = base(line, core::TimeKeyType_Image, 1);

        // The panel shows the content CENTER; the document stores its negative
        // offset. The live preview must apply the same negation as the commit.
        f.inspector.image()->previewValue(0, 123.0);
        QVERIFY2(nearly(base(line, core::TimeKeyType_Image, 0), -123.0f),
                 "[7] the image center previews live");
        QVERIFY2(nearly(base(line, core::TimeKeyType_Image, 1), beforeY),
                 "[7] the other offset component is untouched");
        f.inspector.image()->setCenterX(123.0);
        QVERIFY2(nearly(base(line, core::TimeKeyType_Image, 0), -123.0f),
                 "[7] the commit keeps the previewed offset");
        f.project.commandStack().undo();
        QVERIFY2(nearly(base(line, core::TimeKeyType_Image, 0), beforeX),
                 "[7] one undo restores the pre-scrub offset");
        QVERIFY2(f.project.commandStack().undo() == QString(), "[7] no second step");
        f.project.commandStack().redo();
        QVERIFY2(nearly(base(line, core::TimeKeyType_Image, 0), -123.0f),
                 "[7] redo restores the offset");
    }

    void blurAmountThroughFilterRow() {
        Fixture f;
        addFilter(core::TimeKeyType_Blur, f);
        gui::FilterRowModel* blur = f.inspector.filters()->rowAt(0);
        QVERIFY2(blur && blur->kind() == QStringLiteral("blur"), "[8] the blur row is up");
        // The amount is NOT a channel, so the field that names it must offer no
        // per-channel key menu (the card's right-click) and no key of its own.
        QVERIFY2(blur->amountChannel() >= core::propertyChannelCount(core::TimeKeyType_Blur),
                 "[8] the amount's component id sits past the property's channels");
        QVERIFY2(blur->channelKeyAction(blur->amountChannel()).isEmpty()
                     && !blur->channelKeyExists(blur->amountChannel()),
                 "[8] ... so the amount field has no channel key menu");
        core::TimeLine& line = *f.folder.timeLine();

        // A DIRECTIONAL blur: the amount field means the whole ellipse, so a live
        // step must move X, Y AND the angle - or the drag would show an ellipse
        // the release turns into a circle.
        line.setChannelBaseValue(core::TimeKeyType_Blur, 0, 4.0f);
        line.setChannelBaseValue(core::TimeKeyType_Blur, 1, 9.0f);
        line.setChannelBaseValue(core::TimeKeyType_Blur, 2, 30.0f);
        f.inspector.refresh();

        int baseEvents = 0;
        auto slot = f.project.onTimeLineModified.connect(
            [&](core::TimeLineEvent& aEvent, bool aUndone) {
                if (aUndone)
                    return;
                for (const core::TimeLineEvent::Target& target : aEvent.baseValueTargets()) {
                    if (target.node == &f.folder
                        && target.pos.type() == core::TimeKeyType_Blur) {
                        ++baseEvents;
                    }
                }
            }
        );
        blur->previewValue(blur->amountChannel(), 20.0);
        QVERIFY2(nearly(base(line, core::TimeKeyType_Blur, 0), 20.0f),
                 "[8] a scrub step reaches blur X");
        QVERIFY2(nearly(base(line, core::TimeKeyType_Blur, 1), 20.0f),
                 "[8] ... and blur Y (the amount is the ellipse)");
        QVERIFY2(nearly(base(line, core::TimeKeyType_Blur, 2), 0.0f),
                 "[8] ... and clears the angle");
        blur->previewValue(blur->amountChannel(), 33.0);
        QVERIFY2(nearly(base(line, core::TimeKeyType_Blur, 0), 33.0f),
                 "[8] a later step rewrote it");
        QVERIFY2(baseEvents >= 2, "[8] every live step announced the blur base value");
        f.project.onTimeLineModified.disconnect(slot);

        blur->setAmount(33.0); // the release
        QVERIFY2(nearly(base(line, core::TimeKeyType_Blur, 0), 33.0f),
                 "[8] the commit keeps the last step's value");
        QVERIFY2(!line.hasChannelKeys(core::TimeKeyType_Blur, 0),
                 "[8] a static amount creates no key");

        bool undone = false;
        f.project.commandStack().undo(&undone);
        QVERIFY2(undone, "[8] the amount gesture is ONE undo step");
        QVERIFY2(nearly(base(line, core::TimeKeyType_Blur, 0), 4.0f)
                     && nearly(base(line, core::TimeKeyType_Blur, 1), 9.0f)
                     && nearly(base(line, core::TimeKeyType_Blur, 2), 30.0f),
                 "[8] one undo restores all three channels the drag wrote");
        QVERIFY2(f.project.commandStack().undo() == QString(), "[8] there is no second step");
        f.project.commandStack().redo();
        QVERIFY2(nearly(base(line, core::TimeKeyType_Blur, 1), 33.0f),
                 "[8] redo restores the committed amount");
    }

    void blurChannelsKeyed() {
        Fixture f;
        addFilter(core::TimeKeyType_Blur, f);
        gui::FilterRowModel* blur = f.inspector.filters()->rowAt(0);
        QVERIFY2(blur != nullptr, "[9] the blur row is up");
        core::TimeLine& line = *f.folder.timeLine();
        core::ChannelTrack* x = line.channelTrack(core::TimeKeyType_Blur, 0);
        core::ChannelTrack* y = line.channelTrack(core::TimeKeyType_Blur, 1);
        core::ChannelTrack* angle = line.channelTrack(core::TimeKeyType_Blur, 2);
        QVERIFY2(x && y && angle, "[9] the three blur channels exist");
        x->insertKey(10, 3.0f);
        f.inspector.refresh();
        QVERIFY2(!line.frameEditIsLinked(core::TimeKeyType_Blur, 10),
                 "[9] one keyed channel is a SPLIT frame");

        blur->previewValue(0, 12.0);
        QVERIFY2(nearly(keyValue(line, core::TimeKeyType_Blur, 0, 10), 12.0f),
                 "[9] Blur X previews through its key");
        QVERIFY2(y->keys().isEmpty() && angle->keys().isEmpty(),
                 "[9] a split frame gains no sibling key");
        blur->setBlurX(12.0);
        bool undone = false;
        f.project.commandStack().undo(&undone);
        QVERIFY2(undone, "[9] the X gesture is ONE undo step");
        QVERIFY2(nearly(keyValue(line, core::TimeKeyType_Blur, 0, 10), 3.0f),
                 "[9] undo restores the key's value");
        QVERIFY2(f.project.commandStack().undo() == QString(), "[9] no second step");
        f.project.commandStack().redo();
        QVERIFY2(nearly(keyValue(line, core::TimeKeyType_Blur, 0, 10), 12.0f),
                 "[9] redo restores the previewed value");

        // The AMOUNT field on that keyed frame writes all three channels - it IS
        // the ellipse - materialising the two the frame lacks, and one undo takes
        // both the values and those keys back.
        blur->previewValue(blur->amountChannel(), 25.0);
        QVERIFY2(nearly(keyValue(line, core::TimeKeyType_Blur, 0, 10), 25.0f),
                 "[9] the amount writes X's key");
        QVERIFY2(nearly(keyValue(line, core::TimeKeyType_Blur, 1, 10), 25.0f),
                 "[9] ... materialises and writes Y's");
        QVERIFY2(nearly(keyValue(line, core::TimeKeyType_Blur, 2, 10), 0.0f),
                 "[9] ... and the angle's");
        blur->setAmount(25.0);
        QVERIFY2(nearly(keyValue(line, core::TimeKeyType_Blur, 1, 10), 25.0f),
                 "[9] the commit keeps what the drag showed");
        f.project.commandStack().undo(&undone);
        QVERIFY2(undone, "[9] the keyed amount gesture is ONE undo step");
        QVERIFY2(nearly(keyValue(line, core::TimeKeyType_Blur, 0, 10), 12.0f),
                 "[9] undo restores X to the value before this gesture");
        QVERIFY2(y->keys().isEmpty() && angle->keys().isEmpty(),
                 "[9] undo removes the two keys the gesture created");
    }

    void waveChannelStatic() {
        Fixture f;
        addFilter(core::TimeKeyType_Wave, f);
        gui::FilterRowModel* wave = f.inspector.filters()->rowAt(0);
        QVERIFY2(wave && wave->kind() == QStringLiteral("wave"), "[10] the wave row is up");
        core::TimeLine& line = *f.folder.timeLine();
        // The add leaves the wave at its visible preset; scrub from there.
        line.setChannelBaseValue(core::TimeKeyType_Wave, 0, 6.0f);
        const float wavelengthBefore = base(line, core::TimeKeyType_Wave, 1);
        f.inspector.refresh();

        int baseEvents = 0;
        auto slot = f.project.onTimeLineModified.connect(
            [&](core::TimeLineEvent& aEvent, bool aUndone) {
                if (aUndone)
                    return;
                for (const core::TimeLineEvent::Target& target : aEvent.baseValueTargets()) {
                    if (target.node == &f.folder
                        && target.pos.type() == core::TimeKeyType_Wave) {
                        ++baseEvents;
                    }
                }
            }
        );
        wave->previewValue(0, 30.0);
        QVERIFY2(nearly(base(line, core::TimeKeyType_Wave, 0), 30.0f),
                 "[10] the wave strength previews live");
        wave->previewValue(0, 48.0);
        QVERIFY2(nearly(base(line, core::TimeKeyType_Wave, 0), 48.0f),
                 "[10] a later step rewrote it");
        QVERIFY2(baseEvents >= 2, "[10] every live step announced the wave base value");
        QVERIFY2(nearly(base(line, core::TimeKeyType_Wave, 1), wavelengthBefore),
                 "[10] a strength scrub leaves the wavelength alone");
        f.project.onTimeLineModified.disconnect(slot);

        wave->setWaveStrength(48.0);
        QVERIFY2(nearly(base(line, core::TimeKeyType_Wave, 0), 48.0f),
                 "[10] the commit keeps the last step's value");
        bool undone = false;
        f.project.commandStack().undo(&undone);
        QVERIFY2(undone, "[10] the wave gesture is ONE undo step");
        QVERIFY2(nearly(base(line, core::TimeKeyType_Wave, 0), 6.0f),
                 "[10] undo restores the value the scrub began with");
        QVERIFY2(f.project.commandStack().undo() == QString(), "[10] no second step");
        f.project.commandStack().redo();
        QVERIFY2(nearly(base(line, core::TimeKeyType_Wave, 0), 48.0f),
                 "[10] redo restores the committed strength");
    }

    void waveShapeStatic() {
        Fixture f;
        addFilter(core::TimeKeyType_Wave, f);
        gui::FilterRowModel* wave = f.inspector.filters()->rowAt(0);
        QVERIFY2(wave && wave->kind() == QStringLiteral("wave"), "[12] the wave row is up");
        core::TimeLine& line = *f.folder.timeLine();
        core::PropertyTrack* prop = line.property(core::TimeKeyType_Wave);
        QVERIFY2(prop != nullptr, "[12] the wave property track exists");
        const auto* preset = static_cast<const core::WaveStateKey*>(prop->state().baseState());
        QVERIFY2(preset != nullptr, "[12] the added wave carries a base STATE (its preset)");
        QVERIFY2(nearly(double(preset->speed()), double(core::WaveKey::Preset::speed)),
                 "[12] the preset speed is what the panel shows");

        // The state the canvas re-blends from: the base value, because this track
        // has no state keys.
        int baseEvents = 0;
        auto slot = f.project.onTimeLineModified.connect(
            [&](core::TimeLineEvent& aEvent, bool aUndone) {
                if (aUndone)
                    return;
                for (const core::TimeLineEvent::Target& target : aEvent.baseValueTargets()) {
                    if (target.node == &f.folder && target.pos.type() == core::TimeKeyType_Wave)
                        ++baseEvents;
                }
            }
        );

        wave->previewValue(wave->waveSpeedField(), 3.0);
        const auto* edge = static_cast<const core::WaveStateKey*>(prop->state().baseState());
        QVERIFY2(edge && nearly(double(edge->speed()), 3.0),
                 "[12] the SPEED step reached the property's base state");
        QVERIFY2(nearly(double(f.inspector.accessor().waveData().speed()), 3.0),
                 "[12] and the panel reads it back through the state");
        wave->previewValue(wave->waveSpeedField(), 5.0);
        QVERIFY2(prop->state().baseState()
                     && nearly(double(static_cast<const core::WaveStateKey*>(
                                          prop->state().baseState())->speed()),
                               5.0),
                 "[12] a later step rewrote it");
        QVERIFY2(baseEvents >= 2, "[12] every live step announced the wave base value");
        f.project.onTimeLineModified.disconnect(slot);

        wave->setWaveSpeed(5.0); // the release
        const auto* released = static_cast<const core::WaveStateKey*>(prop->state().baseState());
        QVERIFY2(released && nearly(double(released->speed()), 5.0),
                 "[12] the release keeps the last step's value");
        QVERIFY2(released && nearly(double(released->crest()), double(core::WaveKey::Preset::crest)),
                 "[12] a speed gesture leaves the crest alone");

        bool undone = false;
        f.project.commandStack().undo(&undone);
        QVERIFY2(undone, "[12] the shape gesture is ONE undo step");
        QVERIFY2(nearly(double(static_cast<const core::WaveStateKey*>(prop->state().baseState())
                                   ->speed()),
                        double(core::WaveKey::Preset::speed)),
                 "[12] undo restores the speed the scrub began with");
        QVERIFY2(f.project.commandStack().undo() == QString(), "[12] no second step");
        f.project.commandStack().redo();
        QVERIFY2(nearly(double(static_cast<const core::WaveStateKey*>(prop->state().baseState())
                                   ->speed()),
                        5.0),
                 "[12] redo restores the committed speed");

        // The other four shape rows go through the same write; the deform mode is
        // a two-state switch, so it commits without a scrub.
        wave->setWaveCrest(2.5);
        wave->setWaveDualAngle(120.0);
        wave->setWaveDualScale(1.8);
        wave->setWaveRipple(false);
        const auto* shape = static_cast<const core::WaveStateKey*>(prop->state().baseState());
        QVERIFY2(shape && nearly(double(shape->crest()), 2.5)
                     && nearly(double(shape->dualAngleDeg()), 120.0)
                     && nearly(double(shape->dualScale()), 1.8)
                     && shape->deform() == core::WaveKey::Deform_Sway,
                 "[12] crest, dual angle, dual scale and the deform mode land in the state");
        QVERIFY2(nearly(double(shape->speed()), 5.0),
                 "[12] those writes keep the shape fields they do not name");
    }

    void waveShapeKeyed() {
        Fixture f;
        addFilter(core::TimeKeyType_Wave, f);
        gui::FilterRowModel* wave = f.inspector.filters()->rowAt(0);
        QVERIFY2(wave != nullptr, "[13] the wave row is up");
        core::TimeLine& line = *f.folder.timeLine();
        core::PropertyTrack* prop = line.property(core::TimeKeyType_Wave);
        QVERIFY2(prop != nullptr, "[13] the wave property track exists");

        // A project migrated from the legacy bundle keys carries a STATE KEY at
        // every old wave frame (TimeLine::migrateLegacyKeyMapsToTracks), and the
        // sampler takes that key over the base - so this is the shape of a real
        // migrated document, built directly because no UI authors one.
        auto migrated = std::make_unique<core::WaveStateKey>();
        migrated->setSpeed(1.25f);
        migrated->setCrest(2.0f);
        migrated->setDeform(core::WaveKey::Deform_Sway);
        QVERIFY2(prop->state().insertKey(10, std::move(migrated)) != nullptr,
                 "[13] the fixture's migrated state key sits at the playhead");
        f.inspector.refresh();
        QVERIFY2(nearly(double(f.inspector.accessor().waveData().speed()), 1.25),
                 "[13] the panel reads the shape the key plays, not the base");
        const double baseSpeedBefore =
            double(static_cast<const core::WaveStateKey*>(prop->state().baseState())->speed());

        wave->previewValue(wave->waveSpeedField(), 4.0);
        QVERIFY2(prop->state().keyAt(10) != nullptr
                     && nearly(double(static_cast<const core::WaveStateKey*>(
                                          prop->state().keyAt(10))->speed()),
                               4.0),
                 "[13] the write lands on the key the frame plays");
        QVERIFY2(nearly(double(static_cast<const core::WaveStateKey*>(prop->state().keyAt(10))
                                   ->crest()),
                        2.0),
                 "[13] and keeps that key's other fields");
        QVERIFY2(prop->state().baseState() != nullptr
                     && nearly(double(static_cast<const core::WaveStateKey*>(
                                          prop->state().baseState())->speed()),
                               baseSpeedBefore),
                 "[13] the base state is NOT touched (it is shadowed here)");
        QVERIFY2(prop->state().keyCount() == 1,
                 "[13] a key at the playhead is UPDATED, not duplicated");

        wave->setWaveSpeed(4.0); // the release
        bool undone = false;
        f.project.commandStack().undo(&undone);
        QVERIFY2(undone, "[13] the keyed shape gesture is ONE undo step");
        QVERIFY2(prop->state().keyAt(10) != nullptr
                     && nearly(double(static_cast<const core::WaveStateKey*>(
                                          prop->state().keyAt(10))->speed()),
                               1.25),
                 "[13] undo puts the key's own shape back");
        QVERIFY2(f.project.commandStack().undo() == QString(), "[13] no second step");

        // A state key BEFORE the playhead still governs this frame, so the edit
        // creates a key HERE (a state is step-held) - and its undo removes it
        // again, leaving the older key and the base exactly as they were.
        prop->state().removeKey(10);
        auto earlier = std::make_unique<core::WaveStateKey>();
        earlier->setSpeed(0.75f);
        QVERIFY2(prop->state().insertKey(4, std::move(earlier)) != nullptr,
                 "[13] a state key sits before the playhead");
        const double baseBeforeSecond =
            double(static_cast<const core::WaveStateKey*>(prop->state().baseState())->speed());
        wave->previewValue(wave->waveSpeedField(), 6.0);
        QVERIFY2(prop->state().keyAt(10) != nullptr
                     && nearly(double(static_cast<const core::WaveStateKey*>(
                                          prop->state().keyAt(10))->speed()),
                               6.0),
                 "[13] a new state key carries the edit at the playhead");
        wave->setWaveSpeed(6.0);
        f.project.commandStack().undo(&undone);
        QVERIFY2(undone, "[13] that gesture is ONE undo step");
        QVERIFY2(prop->state().keyAt(10) == nullptr,
                 "[13] undo removes the key the edit created");
        QVERIFY2(prop->state().keyAt(4) != nullptr
                     && nearly(double(static_cast<const core::WaveStateKey*>(
                                          prop->state().keyAt(4))->speed()),
                               0.75),
                 "[13] and leaves the older key alone");
        QVERIFY2(nearly(double(static_cast<const core::WaveStateKey*>(prop->state().baseState())
                                   ->speed()),
                        baseBeforeSecond),
                 "[13] the base state never moved");
    }

    void waveChannelKeyed() {
        Fixture f;
        addFilter(core::TimeKeyType_Wave, f);
        gui::FilterRowModel* wave = f.inspector.filters()->rowAt(0);
        QVERIFY2(wave != nullptr, "[11] the wave row is up");
        core::TimeLine& line = *f.folder.timeLine();
        QVector<core::ChannelTrack*> tracks;
        for (int c = 0; c < 5; ++c) {
            tracks.append(line.channelTrack(core::TimeKeyType_Wave, c));
            QVERIFY2(tracks.last() != nullptr, "[11] every graph channel has a track");
            tracks.last()->insertKey(10, float(c) + 1.0f);
        }
        f.inspector.refresh();
        QVERIFY2(line.frameEditIsLinked(core::TimeKeyType_Wave, 10),
                 "[11] all five channels keyed is a LINKED frame");

        wave->previewValue(2, 45.0); // direction
        QVERIFY2(nearly(keyValue(line, core::TimeKeyType_Wave, 2, 10), 45.0f),
                 "[11] the direction previews through its key");
        QVERIFY2(nearly(keyValue(line, core::TimeKeyType_Wave, 1, 10), 2.0f)
                     && nearly(keyValue(line, core::TimeKeyType_Wave, 3, 10), 4.0f),
                 "[11] the unscrubbed siblings keep their own values");
        QVERIFY2(tracks.at(2)->keyCount() == 1, "[11] no sibling key was duplicated");
        wave->setWaveDirection(45.0);
        bool undone = false;
        f.project.commandStack().undo(&undone);
        QVERIFY2(undone, "[11] the keyed wave gesture is ONE undo step");
        QVERIFY2(nearly(keyValue(line, core::TimeKeyType_Wave, 2, 10), 3.0f),
                 "[11] undo restores the key's value");
        QVERIFY2(f.project.commandStack().undo() == QString(), "[11] no second step");
    }
};

QTEST_GUILESS_MAIN(TestInspectorLiveScrub)
#include "inspector_live_scrub.moc"
