// The QML inspector's model contract: values, key states, model-2 writes, the
// filter stack, and undo. The scene itself is verified live; this gate keeps the
// document decisions from depending on whether a delegate happened to load.
//
// harness: Qt Test (QApplication for the QML models' Qt types; no scene). ONE
// sequential case: every block mutates the same inspector and document, so naming
// them as separate cases would invent an order contract.
//
// Run: QT_QPA_PLATFORM=offscreen ./inspector_view_model
#include <QApplication>
#include <QVariantMap>
#include <QTest>
#include <cstdio>
#include <memory>

#include "core/Animator.h"
#include "core/BlurKey.h"
#include "core/BlurStateKey.h"
#include "core/FolderNode.h"
#include "core/HsvKey.h"
#include "core/MoveKey.h"
#include "core/OpacityKey.h"
#include "core/Project.h"
#include "core/RotateKey.h"
#include "core/WaveKey.h"
#include "core/WaveStateKey.h"
#include "gui/qml/FilterStackModel.h"
#include "gui/qml/InspectorRowModel.h"
#include "gui/qml/InspectorViewModel.h"
#include "gui/ViaPoint.h"
#include "img/BlendMode.h"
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



#define CHECK(cond)                                                                                          \
    do {                                                                                                     \
        if (!QTest::qVerify((cond), #cond, "", __FILE__, __LINE__))                                          \
            return;                                                                                          \
    } while (false)

QVector2D moveDefault(const core::TimeLine& line) {
    if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Move)) {
        return QVector2D(
            line.channelBaseValue(core::TimeKeyType_Move, 0),
            line.channelBaseValue(core::TimeKeyType_Move, 1)
        );
    }
    return static_cast<const core::MoveKey*>(line.baseValue(core::TimeKeyType_Move))->data().pos();
}

QVector2D moveAt(const core::TimeLine& line, int frame) {
    if (core::TimeLine::usesChannelTracks(core::TimeKeyType_Move)) {
        const auto* x = line.channelKey(core::TimeKeyType_Move, 0, frame);
        const auto* y = line.channelKey(core::TimeKeyType_Move, 1, frame);
        return QVector2D(x ? x->value() : 0.0f, y ? y->value() : 0.0f);
    }
    const auto* key = static_cast<const core::MoveKey*>(line.timeKey(core::TimeKeyType_Move, frame));
    return key ? key->data().pos() : QVector2D();
}

// The expansion state exactly as the delegate would read it, row by row. The
// gate prints this before the checks below so a regression names the cards it
// left open (or closed) instead of only the line that tripped.
QString expansionState(gui::FilterStackModel& aFilters) {
    QString text;
    const int count = aFilters.rows().size();
    for (int i = 0; i < count; ++i) {
        gui::FilterRowModel* row = aFilters.rowAt(i);
        if (!row)
            continue;
        if (!text.isEmpty())
            text += QLatin1Char(' ');
        text += row->kind() + QLatin1Char(':')
                + (row->expanded() ? QStringLiteral("open") : QStringLiteral("closed"));
    }
    return text.isEmpty() ? QStringLiteral("<no rows>") : text;
}

void run() {
    TestAnimator animator;
    animator.setFrame(10);
    core::Project project(QStringLiteral("inspector_view_model.anie"), animator, nullptr);
    core::FolderNode folder(QStringLiteral("folder"));
    folder.setDefaultPosture(QVector2D(100.0f, 200.0f));
    folder.setDefaultDepth(-3.0f);
    folder.setDefaultOpacity(0.75f);
    core::TimeLine& line = *folder.timeLine();

    gui::InspectorViewModel inspector(nullptr);
    inspector.setProject(&project);
    inspector.setTarget(&folder);
    CHECK(!inspector.multipleSelection());
    CHECK(inspector.multipleSelectionText() == QStringLiteral("Multiple layers selected"));

    // A fresh layer: model 2 reads the defaults as its values.
    CHECK(inspector.move()->x() == 100.0);
    CHECK(inspector.move()->y() == 200.0);
    CHECK(inspector.depth()->depth() == -3.0);
    CHECK(inspector.opacity()->opacity() == 0.75);
    CHECK(inspector.move()->keyState() == QStringLiteral("static"));
    CHECK(inspector.move()->keyEnabled());
    CHECK(inspector.meshCellLabel() == QStringLiteral("Mesh spacing"));
    CHECK(inspector.meshCellTooltip().contains(QStringLiteral("Distance between mesh vertices")));

    // A static edit writes the default and creates no key.
    inspector.move()->setX(11.0);
    CHECK(!line.hasChannelKeys(core::TimeKeyType_Move, 0));
    CHECK(moveDefault(line) == QVector2D(11.0f, 200.0f));

    // A keyed property edits the key at the playhead, and undo restores it.
    inspector.move()->toggleKey();
    CHECK(inspector.move()->keyState() == QStringLiteral("keyed"));
    CHECK(line.hasChannelKey(core::TimeKeyType_Move, 0, 10));
    const QVector2D beforeEdit = moveAt(line, 10);
    inspector.move()->setX(11.0);
    inspector.move()->setY(33.0);
    CHECK(moveAt(line, 10) == QVector2D(11.0f, 33.0f));
    project.commandStack().undo();
    inspector.refresh();
    CHECK(moveAt(line, 10) == beforeEdit);

    // A FIELD's own menu keys only that channel: X exists while Y does not.
    if (line.hasChannelKey(core::TimeKeyType_Move, 0, 10)) {
        inspector.move()->toggleKey();
        inspector.refresh();
    }
    CHECK(inspector.move()->channelKeyAction(0).startsWith(QStringLiteral("Add")));
    inspector.move()->toggleChannelKey(0);
    CHECK(line.hasChannelKey(core::TimeKeyType_Move, 0, 10));
    CHECK(!line.hasChannelKey(core::TimeKeyType_Move, 1, 10));
    CHECK(inspector.move()->channelKeyAction(0).startsWith(QStringLiteral("Remove")));
    inspector.move()->toggleChannelKey(0);
    CHECK(!line.hasChannelKey(core::TimeKeyType_Move, 0, 10));

    // The dot is a toggle: adding on a static property materialises the value
    // group; toggling again removes those value keys and keeps the static base.
    inspector.move()->toggleKey();
    CHECK(inspector.move()->keyState() == QStringLiteral("keyed"));
    CHECK(line.hasChannelKey(core::TimeKeyType_Move, 0, 10));
    inspector.move()->toggleKey();
    CHECK(inspector.move()->keyState() == QStringLiteral("static"));
    CHECK(!line.hasChannelKey(core::TimeKeyType_Move, 0, 10));

    // Multi-selection: content stays live (no hiding notice); multipleSelection
    // is derived from the resolved target set.
    {
        inspector.setTarget(nullptr);
        CHECK(!inspector.hasTarget());
        CHECK(!inspector.multipleSelection());
        CHECK(inspector.targetCount() == 0);
        core::FolderNode second(QStringLiteral("second"));
        second.setDefaultPosture(QVector2D(50.0f, 60.0f));
        inspector.setSelection(nullptr, {&folder, &second});
        CHECK(inspector.hasTarget() && inspector.multipleSelection());
        CHECK(inspector.move()->visible() && inspector.move()->enabled());
        inspector.refresh();
        CHECK(inspector.move()->xMixed());
        CHECK(inspector.move()->yMixed());
        inspector.setSelection(nullptr, {&folder});
        CHECK(inspector.hasTarget() && !inspector.multipleSelection());
    }

    // The mesh-spacing field's transient preview reaches the viewport host with the
    // inspected node and clears when the selection moves.
    {
        int previewEvents = 0;
        core::ObjectNode* previewNode = nullptr;
        bool previewActive = false;
        auto slot = inspector.onMeshPreviewRequested.connect(
            [&](core::ObjectNode* aNode, bool aActive) {
                ++previewEvents;
                previewNode = aNode;
                previewActive = aActive;
            }
        );
        inspector.setMeshPreviewActive(true);
        CHECK(previewEvents == 1 && previewNode == &folder && previewActive);
        core::FolderNode other(QStringLiteral("other preview"));
        inspector.setTarget(&other);
        CHECK(previewEvents == 2 && previewNode == nullptr && !previewActive);
        inspector.onMeshPreviewRequested.disconnect(slot);
        inspector.setTarget(&folder);
    }
    CHECK(moveDefault(line) == QVector2D(11.0f, 200.0f));

    // Rotation is degrees in the model and radians in the document.
    inspector.rotate()->setAngle(45.0);
    CHECK(inspector.rotate()->angle() == 45.0);
    CHECK(std::abs(line.channelBaseValue(core::TimeKeyType_Rotate, 0) - 0.7853982f) < 0.0001f);

    // Filters: add is static-first, the dot creates the explicit key, and the
    // row's fields edit the document.
    CHECK(inspector.filters()->rows().isEmpty());
    // THE CATALOG ANSWERS A TYPO. `notes.md`: a typo left the picker's list EMPTY, and
    // the fix is the shared fuzzy matcher, whose rule 7 allows one edit (two from seven
    // characters). These are the rows the picker offers, by catalog index, and the
    // NEGATIVES are as load-bearing as the positives: a tolerant matcher that matches
    // everything is worse than a substring test.
    {
        QStringList names;
        for (const QVariant& entry : inspector.filters()->catalog())
            names.append(entry.toMap().value(QStringLiteral("name")).toString());
        CHECK(names.size() == 5);
        CHECK(names.indexOf(QStringLiteral("Outline")) >= 0);
        const auto score = [&](const QString& query, int index) {
            return inspector.filters()->catalogScore(index, query);
        };
        const int blurRow = names.indexOf(QStringLiteral("Blur"));
        const int hsvRow = names.indexOf(QStringLiteral("HSV"));
        CHECK(blurRow >= 0 && hsvRow >= 0);
        std::printf("MEASURED catalog scores: blur=%d blurr=%d blu=%d hsb=%d zzzz=%d empty=%d\n",
                    score(QStringLiteral("blur"), blurRow),
                    score(QStringLiteral("blurr"), blurRow),
                    score(QStringLiteral("blu"), blurRow),
                    score(QStringLiteral("hsb"), hsvRow),
                    score(QStringLiteral("zzzz"), blurRow),
                    score(QString(), blurRow));
        CHECK(score(QStringLiteral("blur"), blurRow) > 0);      // the exact word
        CHECK(score(QStringLiteral("blurr"), blurRow) > 0);     // ONE LETTER TOO MANY - the report
        CHECK(score(QStringLiteral("bulr"), blurRow) > 0);      // a transposition
        CHECK(score(QStringLiteral("blu"), blurRow) > 0);       // a prefix
        CHECK(score(QStringLiteral("blurr"), hsvRow) == -1);    // and it does not match everything
        CHECK(score(QStringLiteral("zzzz"), blurRow) == -1);    // unrelated
        CHECK(score(QStringLiteral("hsb"), hsvRow) == -1);      // 3 letters: below rule 7's floor
        CHECK(score(QString(), blurRow) >= 0);                  // empty query keeps every row
        CHECK(score(QStringLiteral("deform"), names.indexOf(QStringLiteral("Wave Deform"))) > 0);
        // A typo must not OUTRANK the word it corrects: the picker's highlight starts at
        // the first row the query answers, so an inverted order would aim Return at a
        // correction while the exact word sat below it.
        CHECK(score(QStringLiteral("blur"), blurRow) > score(QStringLiteral("blurr"), blurRow));
    }

    inspector.filters()->addFilter(core::TimeKeyType_HSV);
    CHECK(inspector.filters()->rows().size() == 1);
    CHECK(inspector.filters()->hasFilter(core::TimeKeyType_HSV));
    auto* hsv = inspector.filters()->rowAt(0);
    CHECK(hsv && hsv->kind() == QStringLiteral("hsv"));
    CHECK(hsv->keyState() == QStringLiteral("static"));
    hsv->setHue(42);
    if (core::TimeLine::usesChannelTracks(core::TimeKeyType_HSV)) {
        CHECK(!line.hasChannelKeys(core::TimeKeyType_HSV, 0));
        CHECK(line.channelBaseValue(core::TimeKeyType_HSV, 0) == 42.0f);
    } else {
        CHECK(line.map(core::TimeKeyType_HSV).isEmpty());
        CHECK(static_cast<const core::HSVKey*>(line.baseValue(core::TimeKeyType_HSV))->data().hsv().at(0) == 42);
    }
    hsv->toggleKey();
    CHECK(hsv->keyState() == QStringLiteral("keyed"));

    // The first add expands; collapsing it is a user state that survives a
    // frame refresh (a playback tick must not reopen a card).
    CHECK(hsv->expanded());
    inspector.filters()->toggleExpanded(core::TimeKeyType_HSV);
    CHECK(!hsv->expanded());
    inspector.refreshFrame();
    CHECK(!hsv->expanded());

    inspector.filters()->addFilter(core::TimeKeyType_Blur);
    CHECK(inspector.filters()->rows().size() == 2);
    CHECK(inspector.filters()->rowAt(1)->kind() == QStringLiteral("blur"));

    // The card's Paint state is per FIELD and per NODE: only the lane/channel the
    // tool is actually painting on this node disables that row.
    inspector.setMaskPaintState(&folder, false, true, core::TimeKeyType_HSV,
                                core::FilterMaskChannel_Amount);
    CHECK(inspector.maskPaintIsFilter());
    CHECK(inspector.filters()->rowAt(0)->amountPaintActive());
    CHECK(!inspector.filters()->rowAt(0)->timePaintActive());
    inspector.setMaskPaintState(&folder, false, true, core::TimeKeyType_HSV,
                                core::FilterMaskChannel_TimeOffset);
    CHECK(inspector.filters()->rowAt(0)->timePaintActive());
    CHECK(!inspector.filters()->rowAt(0)->amountPaintActive());
    inspector.setMaskPaintState(&folder, true, false, core::TimeKeyType_TERM,
                                core::FilterMaskChannel_Amount);
    CHECK(inspector.maskPaintActive());
    CHECK(!inspector.filters()->rowAt(0)->amountPaintActive());
    core::FolderNode other(QStringLiteral("other"));
    inspector.setMaskPaintState(&other, true, false, core::TimeKeyType_TERM,
                                core::FilterMaskChannel_Amount);
    CHECK(!inspector.maskPaintActive() && !inspector.filters()->rowAt(0)->amountPaintActive());

    // Expansion is a SET keyed by TYPE, not one slot. The second add opens its
    // own card and leaves the first card's state alone (it was collapsed just
    // above); the old single `mSelected` could not describe this state at all,
    // because it re-derived every row from one type and so kept exactly one
    // card open by construction.
    std::printf("expanded after the second add: %s\n", qPrintable(expansionState(*inspector.filters())));
    CHECK(!inspector.filters()->rowAt(0)->expanded());
    CHECK(inspector.filters()->rowAt(1)->expanded());

    inspector.filters()->toggleExpanded(core::TimeKeyType_HSV);
    std::printf("expanded with both cards open: %s\n", qPrintable(expansionState(*inspector.filters())));
    CHECK(inspector.filters()->rowAt(0)->expanded());
    CHECK(inspector.filters()->rowAt(1)->expanded());

    // A playback tick re-projects the set; with no exclusivity in it, both stay
    // open. This is the frame-tick path that used to close all but one card.
    inspector.refreshFrame();
    std::printf("expanded after refreshFrame: %s\n", qPrintable(expansionState(*inspector.filters())));
    CHECK(inspector.filters()->rowAt(0)->expanded());
    CHECK(inspector.filters()->rowAt(1)->expanded());

    // One header click flips one type and cannot touch the other card.
    inspector.filters()->toggleExpanded(core::TimeKeyType_Blur);
    std::printf("expanded after closing blur: %s\n", qPrintable(expansionState(*inspector.filters())));
    CHECK(inspector.filters()->rowAt(0)->expanded());
    CHECK(!inspector.filters()->rowAt(1)->expanded());
    inspector.filters()->toggleExpanded(core::TimeKeyType_Blur);
    std::printf("expanded after reopening blur: %s\n", qPrintable(expansionState(*inspector.filters())));
    CHECK(inspector.filters()->rowAt(0)->expanded());
    CHECK(inspector.filters()->rowAt(1)->expanded());

    // Reorder and the eye are stack state, both undoable.
    inspector.filters()->moveFilter(core::TimeKeyType_Blur, 0);
    CHECK(inspector.filters()->rowAt(0)->kind() == QStringLiteral("blur"));
    // A reorder DESTROYS and recreates every row (that is why the state cannot
    // live on a row pointer or an index); the set carries the open cards over,
    // and the rebuilt rows are constructed already expanded.
    std::printf("expanded after moving blur to the top: %s\n", qPrintable(expansionState(*inspector.filters())));
    CHECK(inspector.filters()->rowAt(0)->expanded());
    CHECK(inspector.filters()->rowAt(1)->expanded());
    project.commandStack().undo();
    inspector.refresh();
    CHECK(inspector.filters()->rowAt(0)->kind() == QStringLiteral("hsv"));
    // The undo is another rebuild; it must not reopen or close anything either.
    std::printf("expanded after undoing the reorder: %s\n", qPrintable(expansionState(*inspector.filters())));
    CHECK(inspector.filters()->rowAt(0)->expanded());
    CHECK(inspector.filters()->rowAt(1)->expanded());
    inspector.filters()->setFilterEnabled(core::TimeKeyType_Blur, false);
    CHECK(!line.filterEnabled(core::TimeKeyType_Blur));
    project.commandStack().undo();
    inspector.refresh();
    CHECK(line.filterEnabled(core::TimeKeyType_Blur));

    // Removing a filter also removes its lane's explicit keys, in one step.
    inspector.filters()->removeFilter(core::TimeKeyType_HSV);
    CHECK(!inspector.filters()->hasFilter(core::TimeKeyType_HSV));
    CHECK(!line.hasTimeKey(core::TimeKeyType_HSV, 10));
    // The removed type leaves the set with its filter; the other card is still
    // open after the rebuild that removal forces.
    std::printf("expanded after removing hsv: %s\n", qPrintable(expansionState(*inspector.filters())));
    CHECK(inspector.filters()->rows().size() == 1);
    CHECK(inspector.filters()->rowAt(0)->kind() == QStringLiteral("blur"));
    CHECK(inspector.filters()->rowAt(0)->expanded());
    project.commandStack().undo();
    inspector.refresh();
    CHECK(inspector.filters()->hasFilter(core::TimeKeyType_HSV));
    CHECK(line.hasTimeKey(core::TimeKeyType_HSV, 10));

    // Constants are renderer state; disabled on a node without a renderer is
    // covered by the widget path, and here the folder reports both.
    CHECK(inspector.blendEnabled());
    CHECK(inspector.clippedEnabled());
    inspector.setClipped(true);
    CHECK(folder.renderer()->isClipped());
    project.commandStack().undo();
    inspector.refresh();
    CHECK(!folder.renderer()->isClipped());

    // The blend dropdown's model: 28 modes, and the widget control's five group
    // dividers (after Normal, DarkerColor, LighterColor, HardMix, Divide) carried
    // as a `separatorAfter` flag on the option map - and on nothing else. Named
    // by MODE, not by index: the flag is what AeComboBox's delegate turns into the
    // style's 9px band, so a row count or an off-by-one here would silently move
    // a rule in the popup.
    const QVariantList blendOptions = inspector.blendOptions();
    if (blendOptions.size() != 28) {
        QFAIL(qPrintable(QStringLiteral("blend options: %1 rows, expected 28").arg(blendOptions.size())));
    }
    const img::BlendMode blendGroups[] = {
        img::BlendMode_Normal,
        img::BlendMode_DarkerColor,
        img::BlendMode_LighterColor,
        img::BlendMode_HardMix,
        img::BlendMode_Divide,
    };
    for (int i = 0; i < blendOptions.size(); ++i) {
        const QVariantMap option = blendOptions.at(i).toMap();
        const int mode = option.value(QStringLiteral("value")).toInt();
        bool expectSeparator = false;
        for (img::BlendMode group : blendGroups)
            expectSeparator = expectSeparator || mode == int(group);
        const bool separator = option.value(QStringLiteral("separatorAfter")).toBool();
        if (separator != expectSeparator) {
            QFAIL(qPrintable(QStringLiteral("row %1 (%2): separatorAfter %3, expected %4")
                                 .arg(i)
                                 .arg(option.value(QStringLiteral("label")).toString(),
                                      separator ? QStringLiteral("true") : QStringLiteral("false"))
                                 .arg(expectSeparator ? QStringLiteral("true") : QStringLiteral("false"))));
        }
    }

    // The flag is decoration: the value <-> index round trip the panel edits
    // through must still resolve every mode in both directions.
    for (int i = 0; i < blendOptions.size(); ++i) {
        const img::BlendMode expected =
            img::BlendMode(blendOptions.at(i).toMap().value(QStringLiteral("value")).toInt());
        inspector.setBlendIndex(i);
        if (folder.renderer()->blendMode() != expected) {
            QFAIL(qPrintable(QStringLiteral("setBlendIndex(%1) selected mode %2, expected %3")
                                 .arg(i)
                                 .arg(int(folder.renderer()->blendMode()))
                                 .arg(int(expected))));
        }
        inspector.refresh();
        if (inspector.blendIndex() != i) {
            QFAIL(qPrintable(QStringLiteral("row %1 (%2) reads back as index %3")
                                 .arg(i)
                                 .arg(blendOptions.at(i).toMap().value(QStringLiteral("label")).toString())
                                 .arg(inspector.blendIndex())));
        }
    }

    // ---- ADDING A MATTE GOES STRAIGHT INTO PAINTING -------------------------------
    // Reported: "adding a mask doesn't immediately go into painting even though presumably if you
    // create a mask, you want to paint it". The hop lives in the model, not in the card.
    {
        int paintRequests = 0;
        util::SlotId slot = inspector.onLayerMaskPaintRequested.connect([&]() { ++paintRequests; });
        // a canvas, so the matte HAS a content box to allocate
        project.attribute().setImageSize(QSize(64, 64));
        inspector.addMask();
        QVERIFY2(inspector.maskPresent(), "addMask made no matte");
        QVERIFY2(paintRequests == 1, qPrintable(QStringLiteral("addMask did not ask for the paint tool (%1)")
                                                    .arg(paintRequests)));
        // the state is announced without a selection change, and a KEY event re-announces it too
        int changes = 0;
        QObject::connect(&inspector, &gui::InspectorViewModel::changed, [&]() { ++changes; });
        inspector.toggleMaskKey();
        QVERIFY2(inspector.maskKeyed() && changes != 0,
                 qPrintable(QStringLiteral("the key toggle did not announce the matte state (%1)")
                                .arg(changes)));
        const int afterToggle = changes;
        inspector.refreshKeys();
        QVERIFY2(changes != afterToggle,
                 "a key event did not re-announce the matte (the reported stale dot)");
        inspector.onLayerMaskPaintRequested.disconnect(slot);
    }

    // ---- A PROPERTY'S STATE KEY IS A KEY, for the dot and for the timeline ----
    //
    // The wave's five SHAPE decisions (speed, crest, ripple/sway, the dual wave's angle and
    // scale) are step-held and live on the property's STATE track as a core::WaveStateKey, not
    // in a graph channel (gui/prop/prop_KeyAccessor.cpp's writeWaveShape, commit f7542488). A
    // document migrated from the legacy bundle keys carries one such key at every old wave
    // frame, and assignWaveShape writes there at the playhead.
    //
    // The fixture below is exactly that case: the WAVE has channel keys (a value animation) AND
    // a state key at frame 20, where no channel key sits. Both readers asked the channel tracks
    // alone, so the card's dot said "animated" (a half-filled dot) while the property had a key
    // AT THE PLAYHEAD, and TimeLine::hasTimeKey() said no. What a state key MEANS is unchanged:
    // this is a read/visibility fix.
    {
        const int stateFrame = 20;
        inspector.filters()->addFilter(core::TimeKeyType_Wave);
        gui::FilterRowModel* wave = nullptr;
        for (int i = 0; i < inspector.filters()->rows().size(); ++i) {
            gui::FilterRowModel* row = inspector.filters()->rowAt(i);
            if (row && row->kind() == QStringLiteral("wave"))
                wave = row;
        }
        CHECK(wave != nullptr);
        // a VALUE animation at frame 10: five channel keys, all linked (knockNewWave keys the
        // whole property from the played values), which is what makes the property a normal
        // animated lane
        inspector.accessor().knockNewWave();
        core::WaveKey::Data values;
        values.setStrength(12.0f);
        values.setWavelength(90.0f);
        inspector.accessor().assignWave(values);
        CHECK(line.hasChannelKey(core::TimeKeyType_Wave, 0, 10));
        CHECK(line.isFrameLinked(core::TimeKeyType_Wave, 10));
        // ...and the step-held shape as a STATE KEY at another frame
        core::PropertyTrack* waveProp = line.property(core::TimeKeyType_Wave);
        CHECK(waveProp != nullptr);
        auto shapeState = std::unique_ptr<core::StateKey>(new core::WaveStateKey());
        static_cast<core::WaveStateKey*>(shapeState.get())->setSpeed(2.5f);
        CHECK(waveProp->state().insertKey(stateFrame, std::move(shapeState)) != nullptr);

        animator.setFrame(stateFrame);
        inspector.refreshKeys();
        // the state is the one the property reads at this frame (the premise of the case)
        const auto* sampled = static_cast<const core::WaveStateKey*>(
            waveProp->state().sampleState(stateFrame)
        );
        CHECK(sampled != nullptr && sampled->speed() == 2.5f);
        CHECK(!line.hasChannelKey(core::TimeKeyType_Wave, 0, stateFrame));

        // (1) the CARD'S DOT: a key sits at the playhead, so the dot is the keyed state
        std::printf("wave keyState at a state-keyed frame: %s\n", qPrintable(wave->keyState()));
        CHECK(wave->keyState() == QStringLiteral("keyed"));
        // (2) the DOCUMENT QUERY the timeline and the tree ask
        std::printf(
            "hasTimeKey(Wave, %d) with a state key there: %d\n", stateFrame,
            int(line.hasTimeKey(core::TimeKeyType_Wave, stateFrame))
        );
        CHECK(line.hasTimeKey(core::TimeKeyType_Wave, stateFrame));
        // and a frame with neither is still unkeyed, so the dot is not just always filled
        animator.setFrame(stateFrame + 1);
        inspector.refreshKeys();
        CHECK(wave->keyState() == QStringLiteral("animated"));
        CHECK(!line.hasTimeKey(core::TimeKeyType_Wave, stateFrame + 1));
        animator.setFrame(10);
        inspector.refreshKeys();
    }

    // ---- assignBlurDirectional WRITES THE STATE THE PROPERTY READS AT THE FRAME ----
    //
    // Same defect class as the wave's shape fields (row 129/133): "directional" is a step-held
    // MODE and lives on the property's state track, but the toggle always wrote the BASE state.
    // A document migrated from the legacy bundle keys carries a core::BlurStateKey at every old
    // blur frame (TimeLine::migrateLegacyKeyMapsToTracks), and StateTrack::sampleState takes
    // such a key over the base - so on that document the toggle moved NOTHING: not the render,
    // not the card's own field set. The fix writes the state the property reads at the frame,
    // exactly as the wave's shape writer does.
    {
        const int modeFrame = 40;
        animator.setFrame(modeFrame);
        inspector.filters()->addFilter(core::TimeKeyType_Blur);
        gui::FilterRowModel* blur = nullptr;
        for (int i = 0; i < inspector.filters()->rows().size(); ++i) {
            gui::FilterRowModel* row = inspector.filters()->rowAt(i);
            if (row && row->kind() == QStringLiteral("blur"))
                blur = row;
        }
        CHECK(blur != nullptr);
        core::PropertyTrack* blurProp = line.property(core::TimeKeyType_Blur);
        CHECK(blurProp != nullptr);
        // The base state a SHADOWED base write would land on: an earlier block of this scene
        // already toggled the mode on this property, so the base exists and has a value. That
        // value is the CONTROL for "the toggle did not write the base" below.
        const auto* baseBefore = static_cast<const core::BlurStateKey*>(blurProp->state().baseState());
        const bool baseDirectionalBefore = baseBefore && baseBefore->directional();
        // the migrated-project shape: a state key AT the playhead, directional off
        auto mode = std::unique_ptr<core::StateKey>(new core::BlurStateKey());
        static_cast<core::BlurStateKey*>(mode.get())->setDirectional(false);
        CHECK(blurProp->state().insertKey(modeFrame, std::move(mode)) != nullptr);
        inspector.refreshKeys();
        CHECK(!blur->directional());

        blur->setDirectional(true);
        std::printf(
            "blur directional after the toggle, read at frame %d: %d (base state was %d)\n",
            modeFrame, int(blur->directional()), int(baseDirectionalBefore)
        );
        // the CARD's own state, which is the value the property reads at this frame
        CHECK(blur->directional());
        const auto* sampled = static_cast<const core::BlurStateKey*>(
            blurProp->state().sampleState(modeFrame)
        );
        CHECK(sampled != nullptr && sampled->directional());
        // ...and it did NOT write the base state, which this frame's key shadows: a base write is
        // exactly the defect (the field would move in the panel while nothing read it)
        const auto* baseAfter = static_cast<const core::BlurStateKey*>(blurProp->state().baseState());
        CHECK(baseAfter != nullptr && baseAfter->directional() == baseDirectionalBefore);

        // ONE undo step, and it is the toggle's own command
        const QString undone = project.commandStack().undo();
        CHECK(undone == QStringLiteral("Update blur mode"));
        inspector.refreshKeys();
        const auto* afterUndo = static_cast<const core::BlurStateKey*>(
            blurProp->state().sampleState(modeFrame)
        );
        CHECK(afterUndo != nullptr && !afterUndo->directional());
        CHECK(!blur->directional());
        // nothing else of the toggle is left on the stack
        CHECK(project.commandStack().undo() != QStringLiteral("Update blur mode"));
        project.commandStack().redo(); // the filter add
        project.commandStack().redo(); // the toggle
        inspector.refreshKeys();
        CHECK(blur->directional());
        animator.setFrame(10);
        inspector.refreshKeys();
    }

}

} // namespace

class TestInspectorViewModel : public QObject {
    Q_OBJECT

private slots:
    // One sequential scene; see the file header.
    void inspectorModelContract() { run(); }
};

QTEST_GUILESS_MAIN(TestInspectorViewModel)

#include "inspector_view_model.moc"
