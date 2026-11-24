// The progress page: the stage, the frame count, an honest ETA and Cancel.
//
// The numbers come from the job (gui::ExportJobController). Nothing here invents a
// percentage: while the work has no proportion to report - the fit loop re-encodes
// whole files - the bar is a plain "working" rule and `progress` is -1.
import QtQuick
import QtQuick.Layouts

Item {
    id: page

    signal cancelRequested()

    // The preview the settings page made, kept as the job's poster while it
    // runs: the export keeps a face instead of becoming a bare progress rule.
    // A quick export never rendered one, so the frame is simply absent there.
    readonly property var previewApi: (typeof preview !== "undefined") ? preview : null
    // The MIDDLE sample, not the first: an animation's frame 0 is often an
    // empty setup frame, and a black poster beside "Rendering" reads as a
    // failure. A still has one sample, so it is its own poster.
    readonly property var posterFrame: {
        if (previewApi === null || previewApi.frames.length === 0) return null;
        return previewApi.frames[Math.floor(previewApi.frames.length / 2)];
    }
    // The LIVE frame takes over as soon as the encoder delivers one; the poster
    // is only the fallback until then (and for a quick export that never had a
    // settings-page preview at all).
    readonly property bool live: job.previewRevision > 0
    readonly property real frameAspect:
        live ? (job.previewAspect > 0 ? job.previewAspect : 1.0)
             : (previewApi !== null && previewApi.aspect > 0 ? previewApi.aspect : 1.0)
    readonly property real posterHeight: 132
    readonly property real posterWidth:
        (live || posterFrame !== null) ? Math.min(320, Math.round(posterHeight * frameAspect)) : 0

    // The page's height for the window's per-page sizing. FIXED, not measured:
    // the frame/ETA/fit lines appear and disappear during a job, and a measured
    // height made the window grow and shrink mid-export (measured: the
    // live-preview control's two stills differed because the whole page moved).
    // 420 fits the poster, the identity, the stage, the bar, all three lines and
    // the Cancel button with slack.
    readonly property int naturalHeight: 420

    ColumnLayout {
        id: content
        anchors.centerIn: parent
        width: Math.min(parent.width - 48, 440)
        spacing: 14

        Rectangle {
            Layout.alignment: Qt.AlignHCenter
            visible: page.live || page.posterFrame !== null
            width: page.posterWidth
            height: page.posterHeight
            radius: 6
            color: theme.recessed
            border.width: 1
            border.color: theme.hairline
            clip: true
            Image {
                anchors.fill: parent
                // The revision is the reload key; the provider always answers
                // with the latest frame the worker delivered.
                source: page.live
                        ? "image://exportlive/" + job.previewRevision
                        : (page.posterFrame !== null ? page.posterFrame.url : "")
                asynchronous: true
                cache: false
                smooth: true
                fillMode: Image.PreserveAspectFit
                sourceSize.width: Math.ceil(width * Screen.devicePixelRatio)
                sourceSize.height: Math.ceil(height * Screen.devicePixelRatio)
                Accessible.role: Accessible.Graphic
                Accessible.name: qsTr("Preview of the export")
            }
        }

        // What is being produced, not only that something is: the destination and
        // the file name stay in view while the stage changes.
        RowLayout {
            Layout.alignment: Qt.AlignHCenter
            spacing: 6
            Image {
                visible: exportModel.destinationIconName !== ""
                source: exportModel.destinationIconName === ""
                        ? "" : theme.iconUrl(exportModel.destinationIconName)
                sourceSize.width: 16
                sourceSize.height: 16
                Layout.preferredWidth: 16
                Layout.preferredHeight: 16
                smooth: true
                fillMode: Image.PreserveAspectFit
            }
            Text {
                objectName: "exportProgressIdentity"
                text: exportModel.destinationLabel + ": " + exportModel.fileText
                color: theme.textMuted
                font: theme.fontCaption
                elide: Text.ElideMiddle
                Layout.maximumWidth: 360
                Accessible.role: Accessible.StaticText
                Accessible.name: text
            }
        }

        Text {
            objectName: "exportStageText"
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            text: job.stageText
            color: theme.text
            font: theme.fontTitle
            Accessible.role: Accessible.StaticText
            Accessible.name: text
        }

        Rectangle {
            id: track
            Layout.fillWidth: true
            Layout.preferredHeight: 6
            radius: 3
            color: theme.recessed
            Rectangle {
                height: parent.height
                radius: 3
                width: job.progress >= 0 ? Math.max(6, track.width * job.progress) : track.width
                color: theme.accent
                opacity: job.progress >= 0 ? 1.0 : 0.35
                Behavior on width { NumberAnimation { duration: 90 } }
            }
        }

        // The three transient lines share a FIXED block. They appear and
        // disappear during a job; when they did, the centred column grew and the
        // poster jumped by ~28px (measured: the static live-preview control's two
        // stills differed). A progress page must not move while it reports.
        ColumnLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 74
            spacing: 3

            Text {
                objectName: "exportFrameText"
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                visible: text !== ""
                text: job.frameText
                color: theme.textMuted
                font: theme.fontBody
                Accessible.role: Accessible.StaticText
                Accessible.name: text
            }

            Text {
                objectName: "exportEtaText"
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                visible: text !== ""
                text: job.etaText
                color: theme.textMutedDim
                font: theme.fontBody
            }

            // Fitting has no honest time bar: one attempt re-encodes the whole
            // set. The attempt count is the loop's own unit, so it is what the
            // page says.
            Text {
                objectName: "exportFitText"
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                visible: text !== ""
                text: job.fitText
                color: theme.textMuted
                font: theme.fontBody
                Accessible.role: Accessible.StaticText
                Accessible.name: text
            }
        }

        AeButton {
            objectName: "exportCancelButton"
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: 10
            text: job.canceling ? qsTr("Canceling…") : qsTr("Cancel")
            // The footer's Cancel (hidden on this page) closes the window; this
            // one cancels the job. The visible words are the same, but the
            // accessible name must say which action it is.
            Accessible.name: job.canceling ? qsTr("Canceling…") : qsTr("Cancel export")
            kind: "secondary"
            enabled: !job.canceling
            onClicked: page.cancelRequested()
        }
    }
}
