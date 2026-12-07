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
//   [7] the image center previews live too (its two stores move together).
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
#include "core/TimeKeyExpans.h"
#include "core/TimeLine.h"
#include "core/TimeLineEvent.h"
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
};

QTEST_GUILESS_MAIN(TestInspectorLiveScrub)
#include "inspector_live_scrub.moc"
