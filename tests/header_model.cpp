// THE HEADER'S WIDGET-FREE MODELS.
//
// The header is a Qt Quick scene, but none of it needs a QQuickWindow to answer the
// questions it owns:
//   * gui::MenuCommand - the catalogue adapter a menu row binds to (step A3): its
//     words, its effective chord, the registry's enabled/checked state, and one
//     trigger route shared by click, keyboard and accessibility.
//   * gui::ViewSettingsModel - the six viewport controls that moved out of the Tools
//     dock, including the rotation verbs' raise/announce/lower contract.
//   * gui::DockSlotsModel - the three layout toggles and the window-owned state.
//
// harness: Catch2 v3 (QCoreApplication; widget-free models), one TEST_CASE per
// model: MenuCommand, ViewSettingsModel, DockSlotsModel. Each block builds its
// own registry/model, so no case depends on another.
#include <QCoreApplication>
#include <QSignalSpy>
#include <QTextStream>
#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>

#include "commandcore/chord.h"
#include "commandcore/dispatcher.h"
#include "commandcore/registry.h"

#include "gui/MainViewSetting.h"
#include "gui/DockArea.h"
#include "gui/qml/DockSlotsModel.h"
#include "gui/qml/MenuCommand.h"
#include "gui/qml/ViewSettingsModel.h"

namespace {

std::string aeCheckMessage(const QString& aText) { return aText.toStdString(); }

} // namespace

#define check(ok, what)               \
    do {                              \
        INFO(aeCheckMessage(what));    \
        CHECK(static_cast<bool>(ok));  \
    } while (false)

TEST_CASE("MenuCommand is a live adapter over a catalogue id") {
        // ---- MenuCommand: an adapter over a catalogue id -----------------------------
        // The adapter owns no state: the words, the chord and enabled/checked are the
        // catalogue's registry and dispatcher (command-core migration, step A3). So this
        // needs a real registry, which also proves the two-way wiring: setState reaches the
        // row, trigger reaches the subscriber.
        {
            commandcore::Registry registry;
            commandcore::Category category;
            category.id = QStringLiteral("file");
            category.title = QStringLiteral("File");
            registry.setCategories(QVector<commandcore::Category>{category});
            const auto add = [&registry](const char* aId, const char* aTitle, bool aCheckable, const QString& aChord) {
                commandcore::CommandSpec spec;
                spec.id = QString::fromLatin1(aId);
                spec.title = QString::fromLatin1(aTitle);
                spec.category = QStringLiteral("file");
                spec.checkable = aCheckable;
                if (!aChord.isEmpty())
                    spec.defaultChords = QStringList{aChord};
                return registry.addCommand(spec);
            };
            check(add("open-project", "Open project", false, QStringLiteral("Ctrl+O")),
                  QStringLiteral("the fixture registers its commands"));
            check(add("panel-tools", "Tools", true, QString()), QStringLiteral("and the checkable one"));

            int ran = 0;
            int toggled = 0;
            registry.subscribe(QStringLiteral("open-project"), [&ran]() { ++ran; });
            // The window's half, as the real one does it: the body toggles the dock and then
            // pushes the dock's real state back (MainWindow::updateLayoutButtons).
            registry.subscribe(QStringLiteral("panel-tools"), [&registry, &toggled]() {
                ++toggled;
                registry.setState(QStringLiteral("panel-tools"), commandcore::CommandState{true, false, QString()});
            });
            commandcore::Dispatcher dispatcher(&registry);

            gui::MenuCommand command(registry, dispatcher, QStringLiteral("open-project"));
            gui::MenuCommand toggler(registry, dispatcher, QStringLiteral("panel-tools"));

            check(command.text() == QStringLiteral("Open project"), QStringLiteral("a command keeps its words"));
            check(command.shortcutText() == QStringLiteral("Ctrl+O"),
                  QStringLiteral("and shows the effective chord as its shortcut"));
            check(command.isEnabled(), QStringLiteral("a command starts enabled"));
            check(!command.isCheckable(), QStringLiteral("a plain command is not checkable"));

            command.trigger();
            check(ran == 1, QStringLiteral("trigger runs the command's subscriber"));

            command.setEnabled(false);
            check(!command.isEnabled(), QStringLiteral("a command can be disabled"));
            command.trigger();
            check(ran == 1, QStringLiteral("a disabled command is a no-op"));
            command.setEnabled(true);
            command.trigger();
            check(ran == 2, QStringLiteral("and enabled again it runs once more"));

            // A rebind is the library's, and the row follows it: this is the shortcut column
            // the menu did not have before step A3.
            registry.setChords(QStringLiteral("open-project"),
                               QVector<commandcore::Chord>{commandcore::Chord(Qt::Key_P, Qt::ControlModifier)});
            check(command.shortcutText() == QStringLiteral("Ctrl+P"),
                  QStringLiteral("a rebind shows the new chord at once"));

            check(toggler.isCheckable(), QStringLiteral("a checkable command says so"));
            check(!toggler.isChecked(), QStringLiteral("and starts unchecked"));
            toggler.trigger();
            QCoreApplication::processEvents(); // the registry coalesces its state signal
            check(toggled == 1, QStringLiteral("its trigger runs the dock's body"));
            check(!toggler.isChecked(),
                  QStringLiteral("and the state the window pushes back is what the row shows"));
            toggler.setChecked(true);
            check(toggler.isChecked(), QStringLiteral("the window can light the row"));
        }
}

TEST_CASE("ViewSettingsModel owns the six viewport controls") {
        // ---- ViewSettingsModel: the six controls that left the Tools dock ------------
        {
            gui::MainViewSetting setting;
            gui::ViewSettingsModel model(&setting);
            QSignalSpy changed(&model, &gui::ViewSettingsModel::changed);
            QSignalSpy announced(&model, &gui::ViewSettingsModel::viewSettingChanged);

            check(!model.showMesh() && !model.cutOutsideFrame() && !model.flipCanvas(),
                  QStringLiteral("the view toggles start off"));
            model.setShowMesh(true);
            check(setting.showLayerMesh && model.showMesh(), QStringLiteral("Show mesh writes the setting"));
            check(changed.count() == 1 && announced.count() == 1,
                  QStringLiteral("and announces the change once"));
            model.setShowMesh(true);
            check(changed.count() == 1 && announced.count() == 1,
                  QStringLiteral("writing the same value notifies nothing"));

            model.setCutOutsideFrame(true);
            model.setFlipCanvas(true);
            check(setting.cutImagesByTheFrame && setting.flipCanvas,
                  QStringLiteral("the other two toggles write their settings"));
            check(changed.count() == 3, QStringLiteral("each toggle is one change"));

            // The rotation verbs are TRIGGERS. The flag is up while the announcement
            // runs and down immediately after; a latched flag would rotate the canvas
            // on every later view change (the deleted ViewPanel's contract).
            bool sawAcw = false;
            bool sawReset = false;
            bool sawCw = false;
            QObject::connect(&model, &gui::ViewSettingsModel::viewSettingChanged, [&]() {
                sawAcw = sawAcw || setting.rotateViewACW;
                sawReset = sawReset || setting.resetRotateView;
                sawCw = sawCw || setting.rotateViewCW;
            });
            model.rotateCounterClockwise();
            model.resetRotation();
            model.rotateClockwise();
            check(sawAcw && sawReset && sawCw, QStringLiteral("each rotation verb raises its flag"));
            check(!setting.rotateViewACW && !setting.resetRotateView && !setting.rotateViewCW,
                  QStringLiteral("and lowers it again"));

            model.setKeyHints(QStringLiteral("Alt+Q"), QStringLiteral("F1"), QStringLiteral("Alt+E"));
            check(model.rotateCounterClockwiseTip().contains(QStringLiteral("Alt+Q"))
                      && model.resetRotationTip().contains(QStringLiteral("F1"))
                      && model.rotateClockwiseTip().contains(QStringLiteral("Alt+E")),
                  QStringLiteral("the rotation tooltips name the live bindings"));
            check(!model.showMeshTip().isEmpty() && !model.cutOutsideFrameTip().isEmpty()
                      && !model.flipCanvasTip().isEmpty(),
                  QStringLiteral("every view control has its words"));
        }
}

TEST_CASE("DockSlotsModel owns the three layout toggles") {
        // ---- DockSlotsModel: the three layout toggles --------------------------------
        {
            gui::DockSlotsModel model;
            QVector<gui::DockSlotSpec> specs = {
                {int(gui::DockArea::Left), QStringLiteral("sidebar-left"), QStringLiteral("Show or hide the left side")},
                {int(gui::DockArea::Right), QStringLiteral("sidebar-right"), QStringLiteral("Show or hide the right side")},
                {int(gui::DockArea::Bottom), QStringLiteral("sidebar-bottom"), QStringLiteral("Show or hide the bottom")},
            };
            model.setSlots(specs);
            const QVariantList toggles = model.toggles();
            check(toggles.size() == 3, QStringLiteral("three slots, in window order"));
            auto* left = qobject_cast<gui::DockSlotItem*>(toggles.at(0).value<QObject*>());
            auto* bottom = qobject_cast<gui::DockSlotItem*>(toggles.at(2).value<QObject*>());
            check(left && left->area() == int(gui::DockArea::Left)
                      && left->glyph() == QStringLiteral("sidebar-left"),
                  QStringLiteral("the first is the left slot with the left glyph"));
            check(bottom && bottom->area() == int(gui::DockArea::Bottom), QStringLiteral("the last is the bottom slot"));

            model.setSlotState(int(gui::DockArea::Left), true, true,
                               QStringLiteral("Show or hide the left side"),
                               QStringLiteral("Show or hide the left side"));
            check(left->isChecked() && left->isAvailable(), QStringLiteral("a populated slot can be lit and enabled"));
            check(left->tip() == QStringLiteral("Show or hide the left side"), QStringLiteral("its tooltip follows"));

            model.setSlotState(int(gui::DockArea::Bottom), false, false,
                               QStringLiteral("Show or hide the bottom"),
                               QStringLiteral("Nothing is docked on the bottom"));
            check(!bottom->isChecked() && !bottom->isAvailable(), QStringLiteral("an empty slot is unlit and disabled"));
            check(bottom->tip() == QStringLiteral("Nothing is docked on the bottom"),
                  QStringLiteral("and its tooltip explains why it cannot be used"));

            QSignalSpy requested(&model, &gui::DockSlotsModel::toggleRequested);
            model.toggle(1);
            check(requested.count() == 1, QStringLiteral("a slot press asks for a toggle"));
            check(requested.at(0).at(0).value<int>() == int(gui::DockArea::Right),
                  QStringLiteral("naming the area, never a QWidget"));
            model.toggle(-1);
            model.toggle(99);
            check(requested.count() == 1, QStringLiteral("an out-of-range press is a no-op"));
        }
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    return Catch::Session().run(argc, argv);
}

