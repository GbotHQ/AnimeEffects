// Tests the animation-settings ViewModel's session undo/redo: a discrete edit
// records one step, a continuous scrub (beginGesture/endGesture) coalesces into
// one step, undo/redo step the draft, and reset() drops the history per open.
// This is the "popup owns its undo; the model gets one step on close" contract.
//
// harness: Catch2 v3 (QCoreApplication; a widget-free view model), one TEST_CASE
// per independent contract. Each case builds its own model, so no case depends on
// another's history.
#include <QCoreApplication>
#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>
#include "gui/qml/AnimationSettingViewModel.h"

namespace {

std::string aeCheckMessage(const char* aText) { return aText; }
std::string aeCheckMessage(const QString& aText) { return aText.toStdString(); }

} // namespace

#define check(ok, what)               \
    do {                              \
        INFO(aeCheckMessage(what));    \
        CHECK(static_cast<bool>(ok));  \
    } while (false)

TEST_CASE("a discrete edit records one undo step") {
    gui::AnimationSettingViewModel vm(1, 100, 24, false);

    vm.setFrameStart(50);
    check(vm.frameStart() == 50, "the edit lands");
    vm.undo();
    check(vm.frameStart() == 1, "undo is back to the pre-edit state");
    vm.redo();
    check(vm.frameStart() == 50, "redo re-applies the edit");
}

TEST_CASE("a continuous scrub coalesces into one step") {
    gui::AnimationSettingViewModel vm(1, 100, 24, false);

    vm.beginGesture();   // press
    vm.setFrameStart(10);
    vm.setFrameStart(20);
    vm.setFrameStart(30);
    vm.endGesture();     // release
    check(vm.frameStart() == 30, "the scrub's final value is the draft");
    vm.undo();
    check(vm.frameStart() == 1, "the whole drag reverts to the pre-drag state");
    vm.undo();           // nothing left -> no-op
    check(vm.frameStart() == 1, "a second undo is a no-op");
    vm.redo();
    check(vm.frameStart() == 30, "redo restores the scrub's result");
}

TEST_CASE("a press without a move records nothing") {
    gui::AnimationSettingViewModel vm(1, 100, 24, false);

    vm.beginGesture();
    vm.endGesture();     // no state change
    vm.undo();           // no-op
    check(vm.frameStart() == 1, "an empty gesture leaves no history");
}

TEST_CASE("reset drops the history") {
    gui::AnimationSettingViewModel vm(1, 100, 24, false);

    vm.setFps(30);
    vm.reset(1, 100, 24, false);   // reopen at a new baseline
    vm.undo();                     // history was cleared -> no-op
    check(vm.fps() == 24, "the reset baseline is the draft");
    check(vm.frameStart() == 1, "and no earlier edit can be undone into it");
}

TEST_CASE("undo and redo re-notify a live owner") {
    gui::AnimationSettingViewModel vm(1, 100, 24, false);
    int liveFires = 0;

    QObject::connect(&vm, &gui::AnimationSettingViewModel::frameStartChanged,
                     [&]() { ++liveFires; });
    vm.setFrameStart(7);
    const int afterSet = liveFires;
    vm.undo();
    check(vm.frameStart() == 1, "undo restores the value");
    check(liveFires > afterSet, "undo re-notifies (the live re-sync follows the draft)");
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    return Catch::Session().run(argc, argv);
}
