import QtQuick

// THIS APPLICATION'S field box, through Anie.UI's `background` skin slot.
//
// The kit's NumberField owns the gesture (click to type, drag to scrub, wheel,
// arrows), the editor, the clamp and the accessibility protocol; its box is a
// skin slot because the three applications disagree about the ink. This is this
// application's cascade, unchanged from the control it replaces: the raised field
// fill, an invisible border at rest (same colour as the fill, so only hover and
// focus draw one), the hover fill and border under the pointer, and the neutral
// `active` fill while the value is being scrubbed - the state a button shows
// while pressed.
//
// The slot hands over the control (`owner`) and the behaviour core (`field`),
// so the states are READ from the control instead of kept in a second copy here.
// `owner` is null until the kit's Loader has created its item; the guards keep
// the first evaluation quiet.
Rectangle {
    id: root

    property var field
    property var owner

    readonly property bool fieldEnabled: !root.owner || root.owner.enabled
    readonly property bool fieldHovered: root.owner ? root.owner.hovered : false
    readonly property bool fieldEditing: root.owner ? root.owner.editing : false
    readonly property bool fieldScrubbing: root.owner ? root.owner.scrubbing : false

    radius: 4
    color: !root.fieldEnabled ? theme.recessed
           : root.fieldScrubbing ? theme.active
           : root.fieldHovered ? theme.raisedHover
           : theme.raised
    border.width: 1
    border.color: !root.fieldEnabled ? theme.recessed
                  : root.fieldEditing ? theme.focus
                  : root.fieldHovered ? theme.hover
                  : theme.raised
}
