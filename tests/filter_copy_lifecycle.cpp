// Filter stack/mask copy and removal lifecycle contracts:
//
//   * removing a filter drops its painted mask fields and explicit state keys as
//     well as its channel keys, as ONE undo step; undo restores the exact fields
//     and keys, redo drops them again, and a saved timeline carries none of the
//     removed data; re-adding the filter starts neutral with fresh defaults;
//   * duplicating a folder, its child layer, or a standalone layer preserves the
//     filter stack (order + enabled), every painted filter mask, channel base
//     values, explicit channel/state keys and state base values; undo/redo keeps
//     them and editing the copy leaves the source untouched.
//
// harness: Qt Test (QTEST_GUILESS_MAIN: documents, timelines and an in-memory
// stream need no window or GL context). One slot per independent contract, each
// building its own document.
#include <QCoreApplication>
#include <QTest>
#include <QVersionNumber>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <sstream>

#include "XCAssert.h"
#include "XCReport.h"
#include "cmnd/Stack.h"
#include "core/BlurStateKey.h"
#include "core/ChannelKey.h"
#include "core/Deserializer.h"
#include "core/FilterMask.h"
#include "core/FolderNode.h"
#include "core/FormatVersion.h"
#include "core/HSVStateKey.h"
#include "core/LayerNode.h"
#include "core/OutlineKey.h"
#include "core/Project.h"
#include "core/Serializer.h"
#include "core/TimeKey.h"
#include "core/TimeLine.h"
#include "core/WaveKey.h"
#include "core/WaveStateKey.h"
#include "ctrl/TimeLineUtil.h"
#include "ctrl/TreeActions.h"
#include "gl/DeviceInfo.h"
#include "util/Easing.h"
#include "util/IDSolver.h"
#include "util/IProgressReporter.h"
#include "util/StreamReader.h"
#include "util/StreamWriter.h"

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
    core::Frame mFrame = core::Frame(5);
};

class NullReporter: public util::IProgressReporter {
public:
    void setSection(const QString&) override {}
    void setMaximum(int) override {}
    void setProgress(int) override {}
    bool wasCanceled() const override { return false; }
};

// Non-fatal so one red run names every missing piece of the contract.
#define CHECK(cond) \
    do { \
        QTest::qVerify((cond), #cond, "", __FILE__, __LINE__); \
    } while (false)

bool nearly(float aLhs, float aRhs, float aEpsilon = 1.0e-5f) {
    return std::fabs(aLhs - aRhs) <= aEpsilon;
}

std::string serializeTimeline(const core::TimeLine& aLine) {
    std::ostringstream bytes;
    util::StreamWriter writer(bytes);
    core::Serializer out(writer);
    CHECK(aLine.serialize(out));
    return bytes.str();
}

bool deserializeTimeline(const std::string& aBytes, core::TimeLine& aLine) {
    std::istringstream input(aBytes);
    util::LEStreamReader reader(input);
    util::IDSolver<void*> solver;
    NullReporter reporter;
    gl::DeviceInfo device;
    core::Deserializer in(
        reader, solver, aBytes.size() + 1,
        QVersionNumber(0, AE_PROJECT_FORMAT_MINOR_VERSION), device, reporter, 0
    );
    return aLine.deserialize(in);
}

void paintPattern(core::FilterMask& aMask, int aSeed) {
    QImage& image = aMask.image();
    for (int y = 0; y < image.height(); ++y) {
        uchar* row = image.scanLine(y);
        for (int x = 0; x < image.width(); ++x) {
            row[x] = uchar((x * 17 + y * 29 + aSeed) & 0xFF);
        }
    }
    aMask.markDirty(image.rect());
}

void checkMaskEqual(const core::FilterMask* aActual, const core::FilterMask* aExpected) {
    CHECK((aActual == nullptr) == (aExpected == nullptr));
    if (!aActual || !aExpected) {
        return;
    }
    CHECK(aActual->contentRect() == aExpected->contentRect());
    CHECK(aActual->neutral() == aExpected->neutral());
    CHECK(aActual->image().size() == aExpected->image().size());
    CHECK(aActual->image() == aExpected->image());
}

void addWaveMask(core::TimeLine& aLine, int aSeed) {
    core::FilterMask& amount =
        aLine.ensureFilterMask(core::TimeKeyType_Wave, core::FilterMaskChannel_Amount,
                               QRectF(0.0, 0.0, 16.0, 12.0));
    paintPattern(amount, aSeed);
    core::FilterMask& timeOffset =
        aLine.ensureFilterMask(core::TimeKeyType_Wave, core::FilterMaskChannel_TimeOffset,
                               QRectF(2.0, 3.0, 10.0, 8.0));
    paintPattern(timeOffset, aSeed + 41);
}

void addBlurMask(core::TimeLine& aLine, int aSeed) {
    core::FilterMask& amount =
        aLine.ensureFilterMask(core::TimeKeyType_Blur, core::FilterMaskChannel_Amount,
                               QRectF(-3.0, 1.0, 18.0, 10.0));
    paintPattern(amount, aSeed);
}

void addHsvMask(core::TimeLine& aLine, int aSeed) {
    core::FilterMask& amount =
        aLine.ensureFilterMask(core::TimeKeyType_HSV, core::FilterMaskChannel_Amount,
                               QRectF(1.0, 2.0, 12.0, 14.0));
    paintPattern(amount, aSeed);
}

void addOutlineMask(core::TimeLine& aLine, int aSeed) {
    core::FilterMask& amount =
        aLine.ensureFilterMask(core::TimeKeyType_Outline, core::FilterMaskChannel_Amount,
                               QRectF(-256.0, -256.0, 320.0, 300.0));
    paintPattern(amount, aSeed);
}

void addExplicitWaveData(core::TimeLine& aLine) {
    aLine.channelTrack(core::TimeKeyType_Wave, 0)->insertKey(5, 77.0f);
    aLine.channelTrack(core::TimeKeyType_Wave, 1)->insertKey(5, 88.0f);
    auto state = std::make_unique<core::WaveStateKey>();
    state->setSpeed(3.5f);
    state->setCrest(2.25f);
    state->setDualAngleDeg(40.0f);
    state->setDualScale(1.5f);
    state->setTimeOffset(0.2f);
    state->setDeform(core::WaveKey::Deform_Sway);
    aLine.property(core::TimeKeyType_Wave)->state().insertKey(5, std::move(state));
}

void checkWaveExplicitData(const core::TimeLine& aLine) {
    const auto* strength = aLine.channelKey(core::TimeKeyType_Wave, 0, 5);
    const auto* wavelength = aLine.channelKey(core::TimeKeyType_Wave, 1, 5);
    CHECK(strength != nullptr && nearly(strength->value(), 77.0f));
    CHECK(wavelength != nullptr && nearly(wavelength->value(), 88.0f));
    const auto* state = dynamic_cast<const core::WaveStateKey*>(
        aLine.property(core::TimeKeyType_Wave)->state().keyAt(5));
    CHECK(state != nullptr);
    if (state) {
        CHECK(nearly(state->speed(), 3.5f));
        CHECK(nearly(state->crest(), 2.25f));
        CHECK(nearly(state->dualAngleDeg(), 40.0f));
        CHECK(nearly(state->dualScale(), 1.5f));
        CHECK(nearly(state->timeOffset(), 0.2f));
        CHECK(state->deform() == core::WaveKey::Deform_Sway);
    }
}

// A timeline with stack order/enabled, base values (filter + ordinary properties),
// state base/keys, channel keys and all three painted filter mask lanes.
void configureRichTimeline(core::TimeLine& aLine, int aSeed) {
    aLine.setFilterEntries({
        core::FilterEntry(core::TimeKeyType_Wave, false),
        core::FilterEntry(core::TimeKeyType_Outline, true),
        core::FilterEntry(core::TimeKeyType_Blur, true),
        core::FilterEntry(core::TimeKeyType_HSV, true),
    });

    const float blurBase[3] = {7.5f + float(aSeed), 3.25f, 12.5f};
    for (int c = 0; c < 3; ++c) {
        aLine.setChannelBaseValue(core::TimeKeyType_Blur, c, blurBase[c]);
    }
    const float waveBase[5] = {
        11.0f + float(aSeed), 130.0f, 17.5f, 0.375f, 0.625f
    };
    for (int c = 0; c < 5; ++c) {
        aLine.setChannelBaseValue(core::TimeKeyType_Wave, c, waveBase[c]);
    }
    aLine.setChannelBaseValue(core::TimeKeyType_HSV, 0, 42.0f);
    aLine.setChannelBaseValue(core::TimeKeyType_HSV, 1, 80.0f);
    aLine.setChannelBaseValue(core::TimeKeyType_HSV, 2, 90.0f);
    const float outlineBase[5] = {12.5f + float(aSeed), 0.75f, 0.25f, 0.5f, 0.9f};
    for (int c = 0; c < 5; ++c)
        aLine.setChannelBaseValue(core::TimeKeyType_Outline, c, outlineBase[c]);
    aLine.setChannelBaseValue(core::TimeKeyType_Move, 0, 12.5f);
    aLine.setChannelBaseValue(core::TimeKeyType_Move, 1, -3.25f);
    aLine.setChannelBaseValue(core::TimeKeyType_Opacity, 0, 0.65f);

    auto blurBaseState = std::make_unique<core::BlurStateKey>();
    blurBaseState->setDirectional(true);
    aLine.property(core::TimeKeyType_Blur)->state().setBaseState(std::move(blurBaseState));
    auto waveBaseState = std::make_unique<core::WaveStateKey>();
    waveBaseState->setSpeed(0.75f);
    waveBaseState->setCrest(1.75f);
    waveBaseState->setDualAngleDeg(15.0f);
    waveBaseState->setDualScale(1.25f);
    waveBaseState->setTimeOffset(0.125f);
    waveBaseState->setDeform(core::WaveKey::Deform_Sway);
    aLine.property(core::TimeKeyType_Wave)->state().setBaseState(std::move(waveBaseState));
    auto hsvBaseState = std::make_unique<core::HSVStateKey>();
    hsvBaseState->setAbsolute(true);
    aLine.property(core::TimeKeyType_HSV)->state().setBaseState(std::move(hsvBaseState));

    aLine.channelTrack(core::TimeKeyType_Blur, 0)->insertKey(2, 9.25f);
    aLine.channelTrack(core::TimeKeyType_Wave, 0)->insertKey(4, 44.0f);
    aLine.channelTrack(core::TimeKeyType_HSV, 0)->insertKey(2, 55.0f);
    for (int c = 0; c < 5; ++c)
        aLine.channelTrack(core::TimeKeyType_Outline, c)->insertKey(2, outlineBase[c] + 0.03f * float(c));

    auto blurStateKey = std::make_unique<core::BlurStateKey>();
    blurStateKey->setDirectional(false);
    aLine.property(core::TimeKeyType_Blur)->state().insertKey(2, std::move(blurStateKey));
    auto waveStateKey = std::make_unique<core::WaveStateKey>();
    waveStateKey->setSpeed(3.5f);
    waveStateKey->setCrest(2.25f);
    waveStateKey->setDualAngleDeg(40.0f);
    waveStateKey->setDualScale(1.5f);
    waveStateKey->setTimeOffset(0.2f);
    waveStateKey->setDeform(core::WaveKey::Deform_Ripple);
    aLine.property(core::TimeKeyType_Wave)->state().insertKey(4, std::move(waveStateKey));
    auto hsvStateKey = std::make_unique<core::HSVStateKey>();
    hsvStateKey->setAbsolute(false);
    aLine.property(core::TimeKeyType_HSV)->state().insertKey(2, std::move(hsvStateKey));

    addWaveMask(aLine, aSeed);
    addBlurMask(aLine, aSeed + 3);
    addHsvMask(aLine, aSeed + 7);
    addOutlineMask(aLine, aSeed + 11);
}

void checkTimelineCopied(const core::TimeLine& aActual, const core::TimeLine& aExpected) {
    CHECK(aActual.storedFilters() == aExpected.storedFilters());
    CHECK(aActual.filters() == aExpected.filters());

    // Every channel base value, including non-filter properties (Move, Opacity),
    // and every channel key value.
    for (int t = 0; t < core::TimeKeyType_TERM; ++t) {
        const auto type = static_cast<core::TimeKeyType>(t);
        if (!core::TimeLine::usesChannelTracks(type)) {
            continue;
        }
        for (int c = 0; c < core::propertyChannelCount(type); ++c) {
            CHECK(nearly(
                aActual.channelBaseValue(type, c), aExpected.channelBaseValue(type, c)
            ));
            const core::ChannelTrack* actualTrack = aActual.channelTrack(type, c);
            const core::ChannelTrack* expectedTrack = aExpected.channelTrack(type, c);
            CHECK((actualTrack == nullptr) == (expectedTrack == nullptr));
            if (!actualTrack || !expectedTrack) {
                continue;
            }
            CHECK(actualTrack->keyCount() == expectedTrack->keyCount());
            for (auto itr = expectedTrack->keys().constBegin();
                 itr != expectedTrack->keys().constEnd(); ++itr) {
                const auto* actualKey = actualTrack->keyAt(itr.key());
                const auto* expectedKey = static_cast<const core::ChannelKey*>(itr.value());
                CHECK(actualKey != nullptr);
                if (actualKey) {
                    CHECK(nearly(actualKey->value(), expectedKey->value()));
                    CHECK(actualKey->easing().type == expectedKey->easing().type);
                }
            }
        }
    }

    // Filter masks on every filter lane and channel.
    for (int t = 0; t < core::TimeKeyType_TERM; ++t) {
        const auto type = static_cast<core::TimeKeyType>(t);
        if (!core::isFilterType(type)) {
            continue;
        }
        for (int c = 0; c < core::FilterMaskChannel_TERM; ++c) {
            checkMaskEqual(
                aActual.filterMask(type, static_cast<core::FilterMaskChannel>(c)),
                aExpected.filterMask(type, static_cast<core::FilterMaskChannel>(c))
            );
        }
    }

    // Typed state base values and state keys.
    const auto* actualBlurBase = dynamic_cast<const core::BlurStateKey*>(
        aActual.property(core::TimeKeyType_Blur)->state().baseState());
    const auto* expectedBlurBase = dynamic_cast<const core::BlurStateKey*>(
        aExpected.property(core::TimeKeyType_Blur)->state().baseState());
    CHECK(actualBlurBase && expectedBlurBase
          && actualBlurBase->directional() == expectedBlurBase->directional());
    const auto* actualBlurKey = dynamic_cast<const core::BlurStateKey*>(
        aActual.property(core::TimeKeyType_Blur)->state().keyAt(2));
    const auto* expectedBlurKey = dynamic_cast<const core::BlurStateKey*>(
        aExpected.property(core::TimeKeyType_Blur)->state().keyAt(2));
    CHECK(actualBlurKey && expectedBlurKey
          && actualBlurKey->directional() == expectedBlurKey->directional());

    const auto* actualWaveBase = dynamic_cast<const core::WaveStateKey*>(
        aActual.property(core::TimeKeyType_Wave)->state().baseState());
    const auto* expectedWaveBase = dynamic_cast<const core::WaveStateKey*>(
        aExpected.property(core::TimeKeyType_Wave)->state().baseState());
    CHECK(actualWaveBase && expectedWaveBase);
    if (actualWaveBase && expectedWaveBase) {
        CHECK(nearly(actualWaveBase->speed(), expectedWaveBase->speed()));
        CHECK(nearly(actualWaveBase->crest(), expectedWaveBase->crest()));
        CHECK(nearly(actualWaveBase->dualAngleDeg(), expectedWaveBase->dualAngleDeg()));
        CHECK(nearly(actualWaveBase->dualScale(), expectedWaveBase->dualScale()));
        CHECK(nearly(actualWaveBase->timeOffset(), expectedWaveBase->timeOffset()));
        CHECK(actualWaveBase->deform() == expectedWaveBase->deform());
    }
    const auto* actualWaveKey = dynamic_cast<const core::WaveStateKey*>(
        aActual.property(core::TimeKeyType_Wave)->state().keyAt(4));
    const auto* expectedWaveKey = dynamic_cast<const core::WaveStateKey*>(
        aExpected.property(core::TimeKeyType_Wave)->state().keyAt(4));
    CHECK(actualWaveKey && expectedWaveKey);
    if (actualWaveKey && expectedWaveKey) {
        CHECK(nearly(actualWaveKey->speed(), expectedWaveKey->speed()));
        CHECK(nearly(actualWaveKey->crest(), expectedWaveKey->crest()));
        CHECK(nearly(actualWaveKey->dualAngleDeg(), expectedWaveKey->dualAngleDeg()));
        CHECK(nearly(actualWaveKey->dualScale(), expectedWaveKey->dualScale()));
        CHECK(nearly(actualWaveKey->timeOffset(), expectedWaveKey->timeOffset()));
        CHECK(actualWaveKey->deform() == expectedWaveKey->deform());
    }

    const auto* actualHsvBase = dynamic_cast<const core::HSVStateKey*>(
        aActual.property(core::TimeKeyType_HSV)->state().baseState());
    const auto* expectedHsvBase = dynamic_cast<const core::HSVStateKey*>(
        aExpected.property(core::TimeKeyType_HSV)->state().baseState());
    CHECK(actualHsvBase && expectedHsvBase
          && actualHsvBase->absolute() == expectedHsvBase->absolute());
    const auto* actualHsvKey = dynamic_cast<const core::HSVStateKey*>(
        aActual.property(core::TimeKeyType_HSV)->state().keyAt(2));
    const auto* expectedHsvKey = dynamic_cast<const core::HSVStateKey*>(
        aExpected.property(core::TimeKeyType_HSV)->state().keyAt(2));
    CHECK(actualHsvKey && expectedHsvKey
          && actualHsvKey->absolute() == expectedHsvKey->absolute());
}

} // namespace

class TestFilterCopyLifecycle : public QObject {
    Q_OBJECT

private slots:
    void removalDropsMaskAndStateWithUndo() {
        TestAnimator animator;
        core::Project project(QStringLiteral("filter_copy_remove.anie"), animator, nullptr);
        core::FolderNode folder(QStringLiteral("folder"));
        folder.setDefaultPosture(QVector2D(0.0f, 0.0f));
        core::TimeLine& line = *folder.timeLine();

        ctrl::TimeLineUtil::addFilter(project, folder, core::TimeKeyType_Wave);
        project.commandStack().clear();

        for (int c = 0; c < 5; ++c) {
            line.setChannelBaseValue(core::TimeKeyType_Wave, c, 10.0f + float(c));
        }
        auto baseState = std::make_unique<core::WaveStateKey>();
        baseState->setSpeed(2.0f);
        baseState->setCrest(1.5f);
        line.property(core::TimeKeyType_Wave)->state().setBaseState(std::move(baseState));

        addExplicitWaveData(line);
        addWaveMask(line, 9);
        const core::FilterMask* amount = line.filterMask(
            core::TimeKeyType_Wave, core::FilterMaskChannel_Amount);
        const core::FilterMask* timeOffset = line.filterMask(
            core::TimeKeyType_Wave, core::FilterMaskChannel_TimeOffset);
        CHECK(amount != nullptr && timeOffset != nullptr);
        if (!amount || !timeOffset) {
            return;
        }
        const QRectF amountRect = amount->contentRect();
        const QRectF timeRect = timeOffset->contentRect();
        const QImage amountImage = amount->image().copy();
        const QImage timeImage = timeOffset->image().copy();
        const int amountNeutral = amount->neutral();
        const int timeNeutral = timeOffset->neutral();

        ctrl::TimeLineUtil::removeFilter(project, folder, core::TimeKeyType_Wave);

        CHECK(!line.hasFilter(core::TimeKeyType_Wave));
        CHECK(line.filterMask(core::TimeKeyType_Wave, core::FilterMaskChannel_Amount) == nullptr);
        CHECK(line.filterMask(core::TimeKeyType_Wave, core::FilterMaskChannel_TimeOffset) == nullptr);
        CHECK(line.stateMap(core::TimeKeyType_Wave).isEmpty());
        CHECK(!line.hasTimeKey(core::TimeKeyType_Wave, 5));
        CHECK(line.channelTrack(core::TimeKeyType_Wave, 0)->keys().isEmpty());
        CHECK(line.channelTrack(core::TimeKeyType_Wave, 1)->keys().isEmpty());

        // The removed mask must not be written by a save either.
        const std::string removedBytes = serializeTimeline(line);
        core::TimeLine removedLoaded;
        CHECK(deserializeTimeline(removedBytes, removedLoaded));
        CHECK(removedLoaded.filters().isEmpty());
        CHECK(removedLoaded.filterMask(core::TimeKeyType_Wave, core::FilterMaskChannel_Amount) == nullptr);
        CHECK(removedLoaded.filterMask(core::TimeKeyType_Wave, core::FilterMaskChannel_TimeOffset) == nullptr);
        CHECK(removedLoaded.stateMap(core::TimeKeyType_Wave).isEmpty());
        CHECK(!removedLoaded.hasTimeKey(core::TimeKeyType_Wave, 5));

        // Undo restores the stack entry, both mask fields byte-for-byte and every
        // explicit channel/state key.
        project.commandStack().undo();
        CHECK(line.hasFilter(core::TimeKeyType_Wave));
        const core::FilterMask* restoredAmount = line.filterMask(
            core::TimeKeyType_Wave, core::FilterMaskChannel_Amount);
        const core::FilterMask* restoredTime = line.filterMask(
            core::TimeKeyType_Wave, core::FilterMaskChannel_TimeOffset);
        CHECK(restoredAmount != nullptr && restoredTime != nullptr);
        if (restoredAmount && restoredTime) {
            CHECK(restoredAmount->contentRect() == amountRect);
            CHECK(restoredTime->contentRect() == timeRect);
            CHECK(restoredAmount->neutral() == amountNeutral);
            CHECK(restoredTime->neutral() == timeNeutral);
            CHECK(restoredAmount->image() == amountImage);
            CHECK(restoredTime->image() == timeImage);
        }
        checkWaveExplicitData(line);

        project.commandStack().redo();
        CHECK(!line.hasFilter(core::TimeKeyType_Wave));
        CHECK(line.filterMask(core::TimeKeyType_Wave, core::FilterMaskChannel_Amount) == nullptr);
        CHECK(line.filterMask(core::TimeKeyType_Wave, core::FilterMaskChannel_TimeOffset) == nullptr);
        CHECK(line.stateMap(core::TimeKeyType_Wave).isEmpty());
        CHECK(!line.hasTimeKey(core::TimeKeyType_Wave, 5));

        // Re-adding starts neutral and fresh; nothing from the removed filter
        // resurrects, even though the structural base value is overwritten to its
        // preset.
        ctrl::TimeLineUtil::addFilter(project, folder, core::TimeKeyType_Wave);
        CHECK(line.hasFilter(core::TimeKeyType_Wave));
        CHECK(line.filterMask(core::TimeKeyType_Wave, core::FilterMaskChannel_Amount) == nullptr);
        CHECK(line.filterMask(core::TimeKeyType_Wave, core::FilterMaskChannel_TimeOffset) == nullptr);
        CHECK(line.stateMap(core::TimeKeyType_Wave).isEmpty());
        CHECK(line.channelTrack(core::TimeKeyType_Wave, 0)->keys().isEmpty());
        CHECK(line.channelTrack(core::TimeKeyType_Wave, 1)->keys().isEmpty());
        const core::WaveKey::Data preset = core::WaveKey::Data::presetData();
        CHECK(nearly(line.channelBaseValue(core::TimeKeyType_Wave, 0), preset.strength()));
        const auto* rebased = dynamic_cast<const core::WaveStateKey*>(
            line.property(core::TimeKeyType_Wave)->state().baseState());
        CHECK(rebased != nullptr);
        if (rebased) {
            CHECK(nearly(rebased->speed(), preset.speed()));
            CHECK(nearly(rebased->crest(), preset.crest()));
        }
    }

    void removalDropsEveryFilterMask() {
        TestAnimator animator;
        for (const core::TimeKeyType type : {core::TimeKeyType_HSV, core::TimeKeyType_Blur, core::TimeKeyType_Outline}) {
            core::Project project(QStringLiteral("filter_copy_remove_all.anie"), animator, nullptr);
            core::FolderNode folder(QStringLiteral("folder"));
            folder.setDefaultPosture(QVector2D(0.0f, 0.0f));
            core::TimeLine& line = *folder.timeLine();
            ctrl::TimeLineUtil::addFilter(project, folder, type);
            project.commandStack().clear();

            if (type == core::TimeKeyType_HSV) {
                addHsvMask(line, 13);
                line.channelTrack(type, 0)->insertKey(5, 33.0f);
            } else if (type == core::TimeKeyType_Blur) {
                addBlurMask(line, 17);
                line.channelTrack(type, 0)->insertKey(5, 21.0f);
            } else {
                addOutlineMask(line, 19);
                line.channelTrack(type, 0)->insertKey(5, 19.0f);
                line.channelTrack(type, 2)->insertKey(5, 0.4f);
                line.channelTrack(type, 4)->insertKey(5, 0.8f);
            }
            const core::FilterMask* before = line.filterMask(type, core::FilterMaskChannel_Amount);
            CHECK(before != nullptr);
            if (!before) {
                continue;
            }
            const QRectF rect = before->contentRect();
            const QImage image = before->image().copy();

            ctrl::TimeLineUtil::removeFilter(project, folder, type);
            CHECK(!line.hasFilter(type));
            CHECK(line.filterMask(type, core::FilterMaskChannel_Amount) == nullptr);
            CHECK(!line.hasTimeKey(type, 5));

            project.commandStack().undo();
            CHECK(line.hasFilter(type));
            CHECK(line.hasTimeKey(type, 5));
            const core::FilterMask* restored =
                line.filterMask(type, core::FilterMaskChannel_Amount);
            CHECK(restored != nullptr);
            if (restored) {
                CHECK(restored->contentRect() == rect);
                CHECK(restored->image() == image);
            }
        }
    }

    void outlineRemoveAndDuplicatePreserveMaskAndColour() {
        TestAnimator animator;
        animator.setFrame(3);
        core::Project project(QStringLiteral("outline_copy.anie"), animator, nullptr);
        auto* root = new core::FolderNode(QStringLiteral("root"));
        project.objectTree().grabTopNode(root);
        auto* source = new core::FolderNode(QStringLiteral("source"));
        root->children().pushBack(source);
        auto* line = source->timeLine();
        ctrl::TimeLineUtil::addFilter(project, *source, core::TimeKeyType_Outline);
        project.commandStack().clear();
        for (int c = 0; c < 5; ++c)
            line->setChannelBaseValue(core::TimeKeyType_Outline, c, 0.1f + 0.1f * float(c));
        line->channelTrack(core::TimeKeyType_Outline, 0)->insertKey(3, 22.0f);
        line->channelTrack(core::TimeKeyType_Outline, 2)->insertKey(3, 0.75f);
        line->channelTrack(core::TimeKeyType_Outline, 3)->insertKey(3, 0.25f);
        line->channelTrack(core::TimeKeyType_Outline, 4)->insertKey(3, 0.5f);
        addOutlineMask(*line, 23);
        const core::FilterMask* mask = line->filterMask(
            core::TimeKeyType_Outline, core::FilterMaskChannel_Amount);
        CHECK(mask != nullptr);
        if (!mask) return;
        const QRectF rect = mask->contentRect();
        const QImage image = mask->image().copy();
        const float baseColour = line->channelBaseValue(core::TimeKeyType_Outline, 2);

        core::ObjectNode* copy = ctrl::tree::duplicateNode(project, *source);
        CHECK(copy != nullptr && copy->timeLine() != nullptr);
        if (!copy || !copy->timeLine()) return;
        CHECK(copy->timeLine()->filters() == line->filters());
        for (int c = 0; c < 5; ++c) {
            CHECK(nearly(copy->timeLine()->channelBaseValue(core::TimeKeyType_Outline, c),
                         line->channelBaseValue(core::TimeKeyType_Outline, c)));
        }
        CHECK(copy->timeLine()->channelKey(core::TimeKeyType_Outline, 0, 3) != nullptr);
        CHECK(nearly(copy->timeLine()->channelKey(core::TimeKeyType_Outline, 2, 3)->value(), 0.75f));
        core::FilterMask* copyMask = copy->timeLine()->filterMask(
            core::TimeKeyType_Outline, core::FilterMaskChannel_Amount);
        CHECK(copyMask != nullptr);
        if (copyMask) checkMaskEqual(copyMask, mask);
        if (copyMask) {
            copyMask->image().scanLine(0)[0] ^= 0x55;
            copyMask->markDirtyAll();
            copy->timeLine()->setChannelBaseValue(core::TimeKeyType_Outline, 2, 0.9f);
            CHECK(mask->image().scanLine(0)[0] != copyMask->image().scanLine(0)[0]);
            CHECK(nearly(line->channelBaseValue(core::TimeKeyType_Outline, 2), baseColour));
        }
        project.commandStack().undo(); // undo the duplicate
        project.commandStack().redo();
        CHECK(root->children().size() == 2);

        // Removal drops the stack entry, all Outline channel keys and the
        // Amount mask; undo restores them byte-exact.
        ctrl::TimeLineUtil::removeFilter(project, *source, core::TimeKeyType_Outline);
        CHECK(!line->hasFilter(core::TimeKeyType_Outline));
        CHECK(line->filterMask(core::TimeKeyType_Outline, core::FilterMaskChannel_Amount) == nullptr);
        CHECK(line->channelTrack(core::TimeKeyType_Outline, 0)->keys().isEmpty());
        CHECK(line->channelTrack(core::TimeKeyType_Outline, 2)->keys().isEmpty());
        project.commandStack().undo();
        CHECK(line->hasFilter(core::TimeKeyType_Outline));
        const core::FilterMask* restored = line->filterMask(
            core::TimeKeyType_Outline, core::FilterMaskChannel_Amount);
        CHECK(restored != nullptr);
        if (restored) {
            CHECK(restored->contentRect() == rect);
            CHECK(restored->image() == image);
        }
        CHECK(nearly(line->channelBaseValue(core::TimeKeyType_Outline, 2), baseColour));
        CHECK(nearly(line->channelKey(core::TimeKeyType_Outline, 2, 3)->value(), 0.75f));
    }

    void duplicateFolderCopiesTimelineState() {
        TestAnimator animator;
        core::Project project(QStringLiteral("filter_copy_duplicate_folder.anie"), animator, nullptr);
        auto* root = new core::FolderNode(QStringLiteral("root"));
        project.objectTree().grabTopNode(root);
        auto* source = new core::FolderNode(QStringLiteral("source"));
        root->children().pushBack(source);
        auto* childLayer = new core::LayerNode(
            QStringLiteral("child"), project.objectTree().shaderHolder());
        source->children().pushBack(childLayer);

        configureRichTimeline(*source->timeLine(), 2);
        configureRichTimeline(*childLayer->timeLine(), 19);

        core::ObjectNode* copy = ctrl::tree::duplicateNode(project, *source);
        CHECK(copy != nullptr);
        CHECK(root->children().size() == 2);
        if (!copy) {
            return;
        }
        CHECK(copy != source);
        CHECK(copy->canHoldChild());
        CHECK(copy->children().size() == 1);
        if (copy->children().size() == 1) {
            core::ObjectNode* copiedChild = copy->children().front();
            CHECK(copiedChild->type() == core::ObjectType_Layer);
            CHECK(copiedChild->timeLine() != nullptr);
            if (copiedChild->timeLine()) {
                checkTimelineCopied(*copiedChild->timeLine(), *childLayer->timeLine());
            }
        }
        if (copy->timeLine()) {
            checkTimelineCopied(*copy->timeLine(), *source->timeLine());
        }

        // The copy is a complete document timeline: it survives a save/reload.
        if (copy->timeLine()) {
            const std::string bytes = serializeTimeline(*copy->timeLine());
            core::TimeLine loaded;
            CHECK(deserializeTimeline(bytes, loaded));
            checkTimelineCopied(loaded, *source->timeLine());
        }

        project.commandStack().undo();
        CHECK(root->children().size() == 1);
        if (copy->timeLine()) {
            checkTimelineCopied(*copy->timeLine(), *source->timeLine());
        }
        project.commandStack().redo();
        CHECK(root->children().size() == 2);
        CHECK(root->children().back() == copy);
        if (copy->timeLine()) {
            checkTimelineCopied(*copy->timeLine(), *source->timeLine());
        }

        // Editing the copy must not reach the source.
        if (copy->timeLine() && source->timeLine()) {
            core::TimeLine& copyLine = *copy->timeLine();
            core::TimeLine& sourceLine = *source->timeLine();
            const float sourceBlur = sourceLine.channelBaseValue(core::TimeKeyType_Blur, 0);
            const float sourceWaveKey =
                sourceLine.channelKey(core::TimeKeyType_Wave, 0, 4)->value();
            const auto* sourceMask = sourceLine.filterMask(
                core::TimeKeyType_Wave, core::FilterMaskChannel_Amount);
            const uchar sourcePixel = sourceMask ? sourceMask->image().constScanLine(0)[0] : 0;
            const auto* sourceWaveState = dynamic_cast<const core::WaveStateKey*>(
                sourceLine.property(core::TimeKeyType_Wave)->state().keyAt(4));
            const float sourceSpeed = sourceWaveState ? sourceWaveState->speed() : 0.0f;

            copyLine.setChannelBaseValue(core::TimeKeyType_Blur, 0, 123.0f);
            copyLine.channelTrack(core::TimeKeyType_Wave, 0)->insertKey(4, 999.0f);
            if (core::FilterMask* copyMask = copyLine.filterMask(
                    core::TimeKeyType_Wave, core::FilterMaskChannel_Amount)) {
                uchar* row = copyMask->image().scanLine(0);
                row[0] = uchar(row[0] ^ 0x5A);
                copyMask->markDirty(QRect(0, 0, 1, 1));
            }
            if (auto* copyWaveState = dynamic_cast<core::WaveStateKey*>(
                    copyLine.property(core::TimeKeyType_Wave)->state().keyAt(4))) {
                copyWaveState->setSpeed(99.0f);
            }
            CHECK(nearly(sourceLine.channelBaseValue(core::TimeKeyType_Blur, 0), sourceBlur));
            CHECK(nearly(
                sourceLine.channelKey(core::TimeKeyType_Wave, 0, 4)->value(), sourceWaveKey));
            CHECK(sourceMask && sourceMask->image().constScanLine(0)[0] == sourcePixel);
            CHECK(sourceWaveState && nearly(sourceWaveState->speed(), sourceSpeed));
            CHECK(nearly(copyLine.channelBaseValue(core::TimeKeyType_Blur, 0), 123.0f));
        }
    }

    void duplicateLayerCopiesTimelineState() {
        TestAnimator animator;
        core::Project project(QStringLiteral("filter_copy_duplicate_layer.anie"), animator, nullptr);
        auto* root = new core::FolderNode(QStringLiteral("root"));
        project.objectTree().grabTopNode(root);
        auto* source = new core::LayerNode(QStringLiteral("source"), project.objectTree().shaderHolder());
        root->children().pushBack(source);
        configureRichTimeline(*source->timeLine(), 5);

        core::ObjectNode* copy = ctrl::tree::duplicateNode(project, *source);
        CHECK(copy != nullptr);
        CHECK(root->children().size() == 2);
        if (!copy || !copy->timeLine()) {
            return;
        }
        CHECK(copy->type() == core::ObjectType_Layer);
        checkTimelineCopied(*copy->timeLine(), *source->timeLine());

        project.commandStack().undo();
        CHECK(root->children().size() == 1);
        checkTimelineCopied(*copy->timeLine(), *source->timeLine());
        project.commandStack().redo();
        CHECK(root->children().size() == 2 && root->children().back() == copy);
        checkTimelineCopied(*copy->timeLine(), *source->timeLine());
    }
};

QTEST_GUILESS_MAIN(TestFilterCopyLifecycle)
#include "filter_copy_lifecycle.moc"
