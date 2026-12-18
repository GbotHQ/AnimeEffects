pragma Translator: "AnimeEffects.Properties"

import QtQuick
import QtQuick.Controls
import Anie.UI as Anie

// The inspector's numeric field: Anie.UI's NumberField at the dock's own field
// height, with the three things this panel needs around it.
//
// WHAT THE KIT OWNS: the gesture (click to type, drag to scrub with Shift fine /
// Alt coarse / Ctrl snap, wheel and arrows), the editor and its Escape, the
// clamp, and the AT-SPI value protocol. This file adds only the panel's
// composition:
//
//   * the in-field prefix (an axis letter, or one of the theme's glyphs) in its
//     own slot at the left, so a column of fields lines up down the panel;
//   * the per-channel right-click menu (Add/Remove <channel> Key) - the kit's
//     field leaves an unowned right click to its host for exactly this;
//   * a live preview: a scrub's samples are ONE undo step (the row rewrites its
//     command while the stack calls it modifiable), so they go out as
//     valuePreviewed and the release's value as valueEdited.
//
// A scrub or typed edit commits ONCE, on release/Enter, so one gesture is one
// undo step - the kit's bracketing (editStarted/editFinished) is what says which
// gesture a value belongs to.
Item {
    id: root

    property real value: 0
    property real from: 0
    property real to: 100
    property real step: 1
    property int decimals: 3
    property string label: ""
    property string prefix: ""
    property string prefixIcon: ""
    property string suffix: ""
    // A sentence about this field (its row's hover text), for a screen reader. The
    // description ALSO carries the unit note ("Degrees"), so this is appended to it
    // rather than replacing it: a row with no hover text keeps exactly the old words.
    property string description: ""
    // True when the selected targets hold different stored values. The kit
    // draws "—" and opens blank for editing; the anchor `value` stays the
    // property's canonical default so a scrub starts deterministically.
    property bool mixed: false
    // The inspector draws a line of X/Y/glyph prefixes, so it reserves one 24px lead-in
    // for every field and the numbers line up down the panel. A surface whose fields
    // carry no prefix must NOT reserve it: the number then starts 8px from the edge
    // instead of 24, which is the difference between a field that is mostly padding and
    // one that is mostly value (reported from the Tools dock, whose fields have no
    // prefix at all).
    property bool reservePrefix: true
    // Per-field keying: the row model and the channel this field names. A
    // right-click offers Add/Remove <channel> Key; -1 (or a row without a
    // channel key) leaves the field with no menu.
    property var row: null
    property int channel: -1
    readonly property string channelKeyAction:
        row && channel >= 0 ? row.channelKeyAction(channel) : ""
    // Read AGAIN when the menu opens: a Q_INVOKABLE call in a binding registers no
    // dependency, so the label above can still name the state from before the last
    // toggle. The open handler is the authority.
    property string openMenuAction: ""
    readonly property bool hovered: field.rowHovered
    // The field's two non-hover active states, for a live preview (the mesh
    // overlay): a scrub keeps the pointer grabbed, so it stays true even when
    // the pointer leaves the field's rectangle mid-drag.
    readonly property bool scrubbing: field.scrubbing
    readonly property bool editing: field.editing
    readonly property string accessibleDescription: {
        // The unit note keeps its exact old words when a row has no hover text, so
        // nothing that reads this description changes shape for the rows that had
        // nothing extra to say.
        const parts = []
        if (root.mixed) parts.push(qsTr("Multiple values (mixed)"))
        if (root.suffix === "°") parts.push(qsTr("Degrees"))
        if (root.description !== "") parts.push(root.description)
        return parts.join(". ")
    }
    signal valueEdited(real value)
    // Every pointer step of a scrub, BEFORE the release's valueEdited. The row
    // writes it live through one rewriteable command, so the canvas previews
    // while the drag moves and the whole gesture is one undo step; a field whose
    // row does not wire previewValue stays commit-on-release.
    signal valuePreviewed(real value)
    // Escape while scrubbing (typed Escape is the kit's own cancel path, which
    // never writes): the field discards its live preview command.
    signal cancelEdited()

    implicitHeight: 23
    implicitWidth: 84

    function quantize(v) {
        const p = Math.pow(10, root.decimals);
        return Math.round(Number(v) * p) / p;
    }

    // True between a scrub's first movement and its release: that gesture's
    // samples are previews, and the release's value is the commit.
    property bool scrubPreviewing: false

    AeTokens { id: tokensTable }

    Anie.NumberField {
        id: field
        anchors.fill: parent
        tokens: tokensTable
        value: root.value
        mixed: root.mixed
        minimum: root.from
        maximum: root.to
        step: root.step
        // The old ScrubSpinBox travelled step/4 per pixel (step/40 with Shift).
        // The kit's default is range/320, which is hundreds of times too fast
        // for an unbounded-looking range such as ±100000°.
        dragRate: root.step / 4
        alignRight: false
        precision: root.decimals
        // This panel reads at three decimals and a value is a number, not a wall
        // of zeros: the core drops the trailing ones (its `trimZeros`), so the
        // readout and the editor agree on "357.5".
        trimZeros: true
        unit: root.suffix
        // This app's wheel rule: the inspector is a long scrolling panel, so the
        // wheel belongs to the field only while its editor is open.
        wheelScope: "editing"
        label: ""
        accessibleName: root.label
        description: root.accessibleDescription
        enabled: root.enabled
        background: Component { AeFieldBox {} }
        contentItem: Component {
            AeFieldDisplay {
                leftInset: root.reservePrefix ? 16 : 0
            }
        }
        onEditStarted: {
            if (root.row && typeof root.row.beginFieldEdit === "function"
                && root.channel >= 0) {
                root.row.beginFieldEdit(root.channel)
            }
        }
        // A scrub's samples are the live preview; every other gesture (typed
        // commit, arrow, wheel) is ONE command with no half to close.
        onEdited: (value) => {
            if (field.scrubbing) {
                root.scrubPreviewing = true;
                root.valuePreviewed(root.quantize(value));
            } else {
                root.valueEdited(root.quantize(value));
            }
        }
        // The release's value: the scrub wrote a whole command already, so this
        // finalizes it (the same write, into the row's own commit path).
        onEditFinished: {
            if (root.scrubPreviewing) {
                root.scrubPreviewing = false;
                root.valueEdited(root.quantize(field.value));
            }
        }
    }

    // The prefix's own slot inside the field, above the field's ink: a Text or a
    // theme glyph, never a pointer target (the whole box stays one scrub area).
    Item {
        x: 4
        width: 15
        height: parent.height
        anchors.verticalCenter: parent.verticalCenter
        visible: root.prefix !== "" || root.prefixIcon !== ""
        Text {
            anchors.centerIn: parent
            visible: root.prefix !== ""
            text: root.prefix
            color: theme.textMutedDim
            opacity: root.enabled ? 1.0 : 0.45
            font: theme.fontBody
        }
        Image {
            // 15px is the largest integer glyph that centers exactly in the
            // 23px field (4px above, 4px below); 14px left it on a half pixel.
            anchors.horizontalCenter: parent.horizontalCenter
            y: Math.floor((parent.height - height) / 2)
            visible: root.prefixIcon !== ""
            width: 15
            height: 15
            source: root.prefixIcon === "" ? "" : theme.iconUrl(root.prefixIcon)
            // SVG sourceSize is in PIXELS. Size the raster to the icon's
            // physical footprint so a high-DPI screen does not stretch a 14px
            // bitmap; at scale 1 this is the same 14px that removes the
            // four-times-downsample blur of the old 64px source.
            sourceSize.width: Math.ceil(width * Screen.devicePixelRatio)
            sourceSize.height: Math.ceil(height * Screen.devicePixelRatio)
            fillMode: Image.PreserveAspectFit
            smooth: true
            opacity: root.enabled ? 1.0 : 0.45
        }
    }

    onValuePreviewed: (value) => {
        // Every row that names a channel (the inspector's rows and the filter
        // cards) answers previewValue; a field without one (a tool's slider row)
        // has channel -1 and commits on release.
        if (root.row && root.channel >= 0)
            root.row.previewValue(root.channel, value);
    }

    Shortcut {
        sequence: "Escape"
        enabled: root.scrubbing && root.enabled
        context: Qt.WindowShortcut
        onActivated: {
            root.scrubPreviewing = false
            if (root.row && typeof root.row.cancelFieldEdit === "function"
                && root.channel >= 0) {
                root.row.cancelFieldEdit(root.channel)
            }
            root.cancelEdited()
        }
    }

    TapHandler {
        acceptedButtons: Qt.RightButton
        enabled: root.enabled && root.channel >= 0 && root.row
        onSingleTapped: {
            root.openMenuAction = root.row ? root.row.channelKeyAction(root.channel) : ""
            if (root.openMenuAction !== "")
                keyMenu.popup()
        }
    }

    Menu {
        id: keyMenu
        MenuItem {
            text: root.openMenuAction
            onTriggered: if (root.row) root.row.toggleChannelKey(root.channel)
        }
    }
}
