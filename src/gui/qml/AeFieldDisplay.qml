import QtQuick

// THIS APPLICATION'S value readout, through Anie.UI's `contentItem` skin slot.
//
// The kit's field draws the number and the unit itself (two tones, no
// trailing-zero trim); this slot exists because AnimeEffects needs one thing
// the kit cannot know: a STATE WORD drawn instead of the number. The export
// form's fields read "Auto" when the codec's own knob is in charge (AE's
// `auto`/`placeholder`), and the number behind that word must not show through
// it. Drawing both states in one readout is the honest way to keep them in the
// same place, the same face and the same tone.
//
// The ink is this application's, unchanged from the field it replaces: one tone for the
// number and its unit (`theme.text`, `theme.textDisabled` when disabled) in the
// app's own face at the base size. The one difference is ALIGNMENT: the kit's
// editor is right-aligned, so the readout is too - a field whose readout and
// editor disagree makes the number jump sideways on the click that starts an
// edit, and a column of numbers aligns by its last digit either way.
Item {
    id: root

    property var field
    property var owner

    // Drawn instead of the number when it is not empty (AE's "Auto" state).
    property string word: ""
    // Room for a leading glyph drawn inside the box (the inspector's axis
    // letters). The number starts after it, exactly where the old field's
    // contentLeft put it.
    property real leftInset: 0

    // The number is the core's own text: a host that wants the inspector's
    // trailing zeros dropped sets the field's `trimZeros`, so the readout and
    // the editor cannot disagree about the same value.
    readonly property string readout: (root.owner ? root.owner.displayText + root.owner.unit : "")

    Text {
        id: readoutText
        anchors.fill: parent
        anchors.leftMargin: root.leftInset
        visible: root.word === ""
        text: root.readout
        // One tone, as before: a dimmer unit was never this application's ink.
        color: root.owner && root.owner.enabled ? theme.text : theme.textDisabled
        font: theme.fontBody
        horizontalAlignment: Text.AlignRight
        verticalAlignment: Text.AlignVCenter
        // A value too long for the box keeps its right end (the digits that
        // matter) visible instead of running out of the field.
        elide: Text.ElideLeft
    }

    // The state word. Same box, same face: it IS the field's value, spelled.
    Text {
        objectName: "aeAutoWord"
        anchors.fill: parent
        visible: root.word !== ""
        text: root.word
        color: theme.textMuted
        font: theme.fontBody
        horizontalAlignment: Text.AlignRight
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideLeft
    }
}
