pragma Translator: "AnimeEffects.Dialogs"

import QtQuick
import Anie.UI as Anie

// A numeric field with an optional icon-only reset beside it, and an optional
// state WORD drawn instead of the number ("Auto").
//
// The field is Anie.UI's NumberField - the shared control - and everything about
// entering a number is its: click to type, drag to scrub (Shift fine, Alt
// coarse, Ctrl snap), wheel and arrow steps, Enter/Escape, the clamp, and the
// AT-SPI value protocol. This file adds only what the application needs on top:
//
//   * the label column (AeFieldLabel draws it, so a form row stays one grid),
//   * the reset button, which is a DIALOG affordance (the kit's own reset is the
//     value column's context menu, and a form row has room for the icon),
//   * the state word (the export form's "Auto", a state the OWNER sets),
//   * this application's field ink, through the kit's two skin slots
//     (AeFieldBox, AeFieldDisplay),
//   * the `mouseGrabber` hook a Qt::Popup host needs (see its comment below).
//
// `value` is READ by the field and `valueEdited` carries a user edit back, so a
// caller's `value: model.x` binding survives every gesture and follows the model
// - no field re-syncs itself from the model.
Item {
    id: root

    property real value: 0
    property real from: 0
    property real to: 100
    property real step: 1
    // Fractional values (the size cap is MB: 0.25 = 256 KiB). 0 keeps every
    // existing caller showing whole numbers.
    property int decimals: 0
    // The words a probe or a screen reader addresses this field by
    // ("Width", "Frame rate", ...). Required: a bare field announces nothing.
    property string label: ""
    // The icon-only reset: hidden when the words are empty.
    property string resetLabel: ""
    property bool resetVisible: true
    // The word this row reads when its value is NOT a number at all ("Auto" for the
    // codec's own knob and for the size cap). It is a STATE the owner sets, never a
    // comparison against a magic value: the old form compared the value to a sentinel
    // through Math.round, so a 0.25 MB cap - a real cap, 256 KiB - painted the word
    // "Auto" over itself (measured 2026-10-08).
    property string placeholder: ""
    property bool auto: false

    signal valueEdited(real value)
    signal resetRequested()

    // True while the pointer has the value column and is dragging it. The kit's
    // own scrub state, published for the hosts that need to know.
    readonly property bool scrubbing: field.scrubbing
    // A host that must follow a scrub OUTSIDE its own window - the animation
    // dialog is a Qt::Popup, and Qt re-targets a move that leaves it with the
    // held button cleared, which stops the scene's drag; the popup then forwards
    // those moves back (see AnimationSettingDialog::mouseMoveEvent). The hook is
    // the field's own scrubbing bracket, so the host is told exactly when a drag
    // begins and ends. A host without one (a plain dialog) leaves this null.
    property var mouseGrabber: null
    onScrubbingChanged: {
        if (!root.mouseGrabber)
            return
        if (root.scrubbing) {
            if (root.mouseGrabber.beginScrub)
                root.mouseGrabber.beginScrub()
        } else if (root.mouseGrabber.endScrub) {
            root.mouseGrabber.endScrub()
        }
    }

    // To the field's own decimals (0 keeps every existing caller at whole
    // numbers).
    function quantize(v) {
        const p = Math.pow(10, root.decimals);
        return Math.round(Number(v) * p) / p;
    }

    implicitHeight: theme.toolFieldHeight
    // The field and its reset are one control on one row.
    implicitWidth: field.implicitWidth + (resetter.visible ? resetter.width + 4 : 0)

    AeTokens { id: tokensTable }

    Anie.NumberField {
        id: field
        anchors.left: parent.left
        anchors.verticalCenter: parent.verticalCenter
        width: parent.width - (resetter.visible ? resetter.width + 4 : 0)
        // The row's own field height (theme.toolFieldHeight through the kit's
        // rowHeight token), not the kit's 28px default: a dialog row is 24px and a
        // taller box would bleed out of it.
        height: parent.height
        tokens: tokensTable
        value: root.value
        minimum: root.from
        maximum: root.to
        step: root.step
        dragRate: root.step / 4
        alignRight: false
        precision: root.decimals
        // This app's wheel rule: a form is long and scrolls, so the wheel belongs
        // to the field only while its editor is open (AGENTS.md, "Viewport
        // pointer input" records the rule the old field shipped).
        wheelScope: "editing"
        label: ""
        accessibleName: root.label
        enabled: root.enabled
        background: Component { AeFieldBox {} }
        contentItem: Component {
            AeFieldDisplay {
                word: root.auto ? root.placeholder : ""
            }
        }
        onEdited: (value) => root.valueEdited(root.quantize(value))
    }

    AeIconButton {
        id: resetter
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        visible: root.resetLabel !== "" && root.resetVisible
        enabled: root.enabled
        iconName: "arrow-clockwise"
        label: root.resetLabel
        // E29's kept kind: the Auto/Reset affordance keeps its words as the
        // tooltip ("Reset to native" / "Reset to auto" - item 35's resetLabel).
        // Keyed on the words: a field with no resetLabel has no reset to hover.
        showTip: root.resetLabel !== ""
        onClicked: root.resetRequested()
    }
}
