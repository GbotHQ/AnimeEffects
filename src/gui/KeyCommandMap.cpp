#include "gui/KeyCommandMap.h"

#include <QVariant>

// The constructor passes the parent widget to QObject, which needs the complete type
// (the header only forward-declares it through its QWidget& signature).
#include <QWidget>

#include "gui/MenuCommandTable.h"

namespace gui {

//-------------------------------------------------------------------------------------------------
KeyCommandMap::KeyCommand::KeyCommand(): key(), groupKey(), group(), label(), binding(), defaultBinding(), invokers(), releasers() {}

KeyCommandMap::KeyCommand::KeyCommand(
    const QString& aKey, const QString& aGroupKey, const QString& aGroup, const QString& aLabel,
    const ctrl::KeyBinding& aBinding
):
    key(aKey), groupKey(aGroupKey), group(aGroup), label(aLabel), binding(aBinding), defaultBinding(aBinding),
    invokers(), releasers() {}

//-------------------------------------------------------------------------------------------------
KeyCommandMap::KeyCommandMap(QWidget& aParent):
     QObject(&aParent), mCommands(), mSubKeyCommands(), mSearchMap(), mParent(aParent) {
    // THE GROUPS A MENU COMMAND ALSO BELONGS TO (command-core migration, step A3).
    // Undo, Redo and Save project have a menu row as well as a key, and since A3 a
    // command has ONE title and ONE category wherever it appears: the words and the
    // token come from gui/MenuCommandTable.h (the header menu's declaration), so the
    // Edit/File menu rows and this list cannot disagree about what a command is
    // called or where it groups. A second copy here is how the two surfaces drifted
    // apart in the first place.
    const KeyGroup edit{menuCommandCategory(QStringLiteral("undo")), menuCategoryTitle(menuCommandCategory(QStringLiteral("undo")))};
    const KeyGroup file{
        menuCommandCategory(QStringLiteral("save-project")), menuCategoryTitle(menuCommandCategory(QStringLiteral("save-project")))
    };
    const KeyGroup timeline{QStringLiteral("timeline"), tr("Timeline")};
    const KeyGroup view{QStringLiteral("view"), tr("View")};
    const KeyGroup tools{QStringLiteral("tools"), tr("Tools")};

    addNewKey(QStringLiteral("Undo"), edit, menuCommandTitle(QStringLiteral("undo")), ctrl::KeyBinding(Qt::Key_Z, Qt::ControlModifier));

    addNewKey(
        QStringLiteral("Redo"), edit, menuCommandTitle(QStringLiteral("redo")),
        ctrl::KeyBinding(Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier)
    );

    addNewKey(QStringLiteral("SaveProject"), file, menuCommandTitle(QStringLiteral("save-project")), ctrl::KeyBinding(Qt::Key_S, Qt::ControlModifier));

    addNewKey(QStringLiteral("Copy"), timeline, tr("Copy selected key(s)"), ctrl::KeyBinding(Qt::Key_C, Qt::ControlModifier));

    addNewKey(QStringLiteral("Paste"), timeline, tr("Paste selected key(s)"), ctrl::KeyBinding(Qt::Key_V, Qt::ControlModifier));

    addNewKey(QStringLiteral("Delete"), timeline, tr("Delete selected key(s)"), ctrl::KeyBinding(Qt::Key_Delete));

    // Hiding the docks is a VIEW action: with the three menu commands in their menus'
    // groups, "general" had exactly this one row left, and a catch-all tab holding one
    // command is a worse answer than the group the command belongs to.
    addNewKey(QStringLiteral("ToggleDocks"), view, tr("Hide/Show docks"), ctrl::KeyBinding(Qt::Key_Q, Qt::ControlModifier));

    addNewKey(
        QStringLiteral("MoveRight"), timeline, tr("Move one frame to the right"), ctrl::KeyBinding(Qt::Key_Right, Qt::ControlModifier)
    );

    addNewKey(
        QStringLiteral("MoveLeft"), timeline, tr("Move one frame to the Left"), ctrl::KeyBinding(Qt::Key_Left, Qt::ControlModifier)
    );

    addNewKey(
        QStringLiteral("MoveToInit"), timeline, tr("Move to the initial frame"), ctrl::KeyBinding(Qt::Key_Up, Qt::ControlModifier)
    );

    addNewKey(
        QStringLiteral("MoveToLast"), timeline, tr("Move to the last frame"), ctrl::KeyBinding(Qt::Key_Down, Qt::ControlModifier)
    );

    addNewKey(QStringLiteral("ToggleRepeat"), timeline, tr("Enable/disable looping"), ctrl::KeyBinding(Qt::Key_R, Qt::ControlModifier));

    addNewKey(
        QStringLiteral("PlayPause"), timeline, tr("Play or pause playback"), ctrl::KeyBinding(Qt::Key_Space, Qt::ControlModifier)
    );

    addNewKey(QStringLiteral("MoveCanvas"), view, tr("Move canvas"), ctrl::KeyBinding(Qt::Key_Space, Qt::NoModifier));

    addNewKey(QStringLiteral("RotateCanvas"), view, tr("Rotate canvas"), ctrl::KeyBinding(Qt::Key_Space, Qt::ShiftModifier));

    addNewKey(
        QStringLiteral("RotateCanvas15Clockwise"), view, tr("Rotate canvas 15° clockwise"), ctrl::KeyBinding(Qt::Key_E, Qt::AltModifier)
    );

    addNewKey(
        QStringLiteral("RotateCanvas15AntiClockwise"),
        view,
        tr("Rotate canvas 15° anticlockwise"),
        ctrl::KeyBinding(Qt::Key_Q, Qt::AltModifier)
    );

    addNewKey(QStringLiteral("ResetCanvasAngle"), view, tr("Reset canvas angle"), ctrl::KeyBinding(Qt::Key_F1));

    addNewKey(QStringLiteral("SelectCursor"), tools, tr("Select cursor tool"), ctrl::KeyBinding(Qt::Key_1));

    addNewKey(QStringLiteral("SelectSRT"), tools, tr("Select SRT editor"), ctrl::KeyBinding(Qt::Key_2));

    addNewKey(QStringLiteral("SelectBone"), tools, tr("Select bone editor"), ctrl::KeyBinding(Qt::Key_3));

    addNewKey(QStringLiteral("SelectPose"), tools, tr("Select pose editor"), ctrl::KeyBinding(Qt::Key_4));

    addNewKey(QStringLiteral("SelectMesh"), tools, tr("Select mesh editor"), ctrl::KeyBinding(Qt::Key_5));

    addNewKey(QStringLiteral("SelectFFD"), tools, tr("Select FFD editor"), ctrl::KeyBinding(Qt::Key_6));

    // The painter's brush keys (Photoshop and Clip Studio Paint agree on [ and ]):
    // one notch per press, Shift for the hardness. The same adjustments are on the
    // Alt + right-drag gesture in the viewport.
    addNewKey(
        QStringLiteral("BrushSizeIncrease"), tools, tr("Increase the brush size"), ctrl::KeyBinding(Qt::Key_BracketRight)
    );
    addNewKey(
        QStringLiteral("BrushSizeDecrease"), tools, tr("Decrease the brush size"), ctrl::KeyBinding(Qt::Key_BracketLeft)
    );
    addNewKey(
        QStringLiteral("BrushHardnessIncrease"),
        tools,
        tr("Increase the brush hardness"),
        ctrl::KeyBinding(Qt::Key_BracketRight, Qt::ShiftModifier)
    );
    addNewKey(
        QStringLiteral("BrushHardnessDecrease"),
        tools,
        tr("Decrease the brush hardness"),
        ctrl::KeyBinding(Qt::Key_BracketLeft, Qt::ShiftModifier)
    );

    // The painter's value swap. Photoshop, Clip Studio Paint, Krita and GIMP all paint a
    // mask with two inks - black hides, white reveals - and swap them with X; this brush
    // has one value it paints toward, so X swaps that value between its two ends (0 % and
    // 100 %), which is the same gesture with one fewer concept. Only the Mask tool listens.
    addNewKey(QStringLiteral("SwapMaskValue"), tools, tr("Swap the mask paint value"), ctrl::KeyBinding(Qt::Key_X));

    // INVERT THE MATTE IS A COMMAND, NOT A BUTTON. Photoshop inverts a mask with Ctrl+I and no
    // control anywhere on its panel; here it was a row in the matte's card, which (a) is not a
    // property (it rewrites the frame's field pixels), and (b) put an image operation in the
    // painting section. As a rebindable command it sits where this application keeps every verb a
    // user might want on a key, and the Mask tool is the only listener.
    addNewKey(
        QStringLiteral("InvertMask"), tools, tr("Invert the layer mask"), ctrl::KeyBinding(Qt::Key_I, Qt::ControlModifier)
    );

    addNewKey(QStringLiteral("MoveFrameLeft"), timeline, tr("Move one frame to the left"), ctrl::KeyBinding(Qt::Key_1, Qt::AltModifier));

    addNewKey(QStringLiteral("MoveFrameRight"), timeline, tr("Move one frame to the right"), ctrl::KeyBinding(Qt::Key_3, Qt::AltModifier));

    refreshSubKeyCommands();
}

KeyCommandMap::~KeyCommandMap() { qDeleteAll(mCommands); }

void KeyCommandMap::addNewKey(
    const QString& aKey, const KeyGroup& aGroup, const QString& aName, const ctrl::KeyBinding& aBinding
) {
    auto command = new KeyCommand(aKey, aGroup.id, aGroup.title, aName, aBinding);
    mSearchMap[aKey] = command;
    mCommands.push_back(command);
}

QVector<KeyRow> KeyCommandMap::rows() const {
    QVector<KeyRow> rows;
    rows.reserve(mCommands.size());
    for (const auto* command : mCommands) {
        KeyRow row;
        row.key = command->key;
        row.groupKey = command->groupKey;
        row.group = command->group;
        row.label = command->label;
        row.binding = command->binding;
        row.defaultBinding = command->defaultBinding;
        rows.push_back(row);
    }
    return rows;
}

void KeyCommandMap::readFrom(const QSettings& aSrc) {
    // Reset every binding to its shipped default first, so a repeated read is
    // idempotent and a removed/absent override cannot leave a stale binding
    // behind. Only user differences are then re-applied.
    for (auto command : mCommands) {
        command->binding = command->defaultBinding;
        readValue(aSrc, *command);
    }
    refreshSubKeyCommands();
}

void KeyCommandMap::writeTo(QSettings& aDest) {
    // The store holds only overrides — differences from the shipped default.
    // Resetting to defaults therefore simply drops every entry, which is the
    // correct end state and needs no restart.
    for (auto command : mCommands) {
        if (command->binding.matchesExactlyWith(command->defaultBinding)) {
            aDest.remove(command->key);
        } else {
            aDest.setValue(command->key, command->binding.serialValue());
        }
    }
    refreshSubKeyCommands();
}

void KeyCommandMap::readValue(const QSettings& aSrc, KeyCommand& aCommand) {
    const QVariant stored = aSrc.value(aCommand.key);
    // QSettings QUOTES a string that contains commas, and reads an UNQUOTED comma value
    // back as a QStringList - whose toString() is empty. Reading only toString() therefore
    // turned a hand-edited entry into "no binding" and silently restored the shipped
    // default. Both shapes spell the same int triple, so both are accepted.
    const QString raw = stored.typeId() == QMetaType::QStringList
                            ? stored.toStringList().join(QLatin1Char(','))
                            : stored.toString();
    aCommand.binding.setSerialValue(raw);
}

void KeyCommandMap::refreshSubKeyCommands() {
    mSubKeyCommands.clear();

    for (auto command : mCommands) {
        if (command->binding.hasSubKeyCode()) {
            mSubKeyCommands.push_back(command);
        }
    }
}

} // namespace gui
