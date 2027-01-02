import QtQuick
import QtQuick.Controls
import SeatHub.Tokens 1.0

// The reconnect view (plan 261228-gny, copy.md Reconnect). Shown while the facade is in the
// `reconnecting` state: the stream window has gone, the same PC is being looked for, and the one
// action is `Stop trying` (not a Cancel, Hold my seat or End hold). The header above it is
// `main.qml`'s; this is the same centred column the Connecting view uses, English above Arabic on
// one non-mirrored left edge (ADR-0043, ADR-0090).
Item {
    id: root

    /// The SeatHubClient facade. The only object this screen may talk to (D-35).
    property var client: null

    function clearStopTarget() {
        if (!root.client) {
            return
        }
        root.client.reconnectStopRect = Qt.rect(0, 0, 0, 0)
        root.client.reconnectStopFocused = false
    }

    function focusPrimaryAction() {
        if (!root.visible || !stopTryingButton) {
            return
        }
        stopTryingButton.forceActiveFocus()
        if (root.client) {
            root.client.reconnectStopFocused = stopTryingButton.activeFocus
        }
    }

    function publishStopRect() {
        if (!root.client) {
            return
        }
        if (!root.visible || !stopTryingButton) {
            clearStopTarget()
            return
        }
        const p = stopTryingButton.mapToItem(null, 0, 0)
        root.client.reconnectStopRect = Qt.rect(p.x, p.y,
                                                stopTryingButton.width,
                                                stopTryingButton.height)
    }

    onVisibleChanged: publishStopRect()
    onWidthChanged: publishStopRect()
    onHeightChanged: publishStopRect()
    Component.onDestruction: clearStopTarget()
    Component.onCompleted: {
        publishStopRect()
        if (stopTryingButton) {
            stopTryingButton.forceActiveFocus()
            if (root.client) {
                root.client.reconnectStopFocused = root.visible && stopTryingButton.activeFocus
            }
        }
    }

    Column {
        id: column
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        anchors.topMargin: Math.max(0, (parent.height - column.implicitHeight) / 2)
        spacing: Metrics.s6
        width: Math.min(parent.width - Metrics.s16, 420)

        onXChanged: root.publishStopRect()
        onYChanged: root.publishStopRect()

        Text {
            objectName: "reconnectingTitle"
            width: parent.width
            text: qsTr("Connection lost")
            wrapMode: Text.Wrap
            color: Tokens.foregroundDefault
            font.family: Tokens.fontSansDefault
            font.pixelSize: Metrics.fontH2
        }

        Text {
            objectName: "reconnectingTitleArabic"
            width: parent.width
            visible: text.length > 0
            text: qsTr("انقطع الاتصال")
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignLeft
            LayoutMirroring.enabled: false
            color: Tokens.foregroundDefault
            font.family: Tokens.fontArabicDefault
            font.pixelSize: Metrics.fontH2
        }

        Text {
            objectName: "reconnectingBody"
            width: parent.width
            text: qsTr("Getting you back to your PC. This can take up to 2 minutes.")
            wrapMode: Text.Wrap
            color: Tokens.foregroundDefault
            font.family: Tokens.fontSansDefault
            font.pixelSize: Metrics.fontBody
            lineHeight: 1.4
        }

        Text {
            objectName: "reconnectingBodyArabic"
            width: parent.width
            visible: text.length > 0
            text: qsTr("نحاول إعادتك إلى جهازك. قد يستغرق ذلك حتى دقيقتين.")
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignLeft
            LayoutMirroring.enabled: false
            color: Tokens.foregroundDefault
            font.family: Tokens.fontArabicDefault
            font.pixelSize: Metrics.fontBody
            lineHeight: 1.4
        }

        Text {
            objectName: "reconnectingNote"
            width: parent.width
            text: qsTr("If we get you back, this time counts as play.")
            wrapMode: Text.Wrap
            color: Tokens.foregroundMutedDefault
            font.family: Tokens.fontSansDefault
            font.pixelSize: Metrics.fontSm
            lineHeight: 1.4
        }

        Text {
            objectName: "reconnectingNoteArabic"
            width: parent.width
            visible: text.length > 0
            text: qsTr("إذا عدت إلى اللعب، يُحتسب هذا الوقت ضمن وقت اللعب.")
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignLeft
            LayoutMirroring.enabled: false
            color: Tokens.foregroundMutedDefault
            font.family: Tokens.fontArabicDefault
            font.pixelSize: Metrics.fontSm
            lineHeight: 1.4
        }

        SeatHubButton {
            animate: root.client ? root.client.animationEffects !== false : true
            id: stopTryingButton
            objectName: "stopTryingButton"
            width: parent.width
            variant: "ghost"
            text: qsTr("Stop trying")
            readonly property string arabicText: qsTr("إيقاف المحاولة")
            implicitHeight: Math.max(Metrics.pointerTarget,
                                     contentItem.implicitHeight + topPadding + bottomPadding)
            topPadding: Metrics.s1
            bottomPadding: Metrics.s1
            Accessible.name: text + "\n" + arabicText
            contentItem: Column {
                Text {
                    objectName: "stopTryingButtonEnglish"
                    width: parent.width
                    text: stopTryingButton.text
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    color: Tokens.foregroundMutedDefault
                    font.family: Tokens.fontSansDefault
                    font.pixelSize: Metrics.fontCaption
                }
                Text {
                    objectName: "stopTryingButtonArabic"
                    width: parent.width
                    text: stopTryingButton.arabicText
                    textFormat: Text.PlainText
                    horizontalAlignment: Text.AlignHCenter
                    LayoutMirroring.enabled: false
                    wrapMode: Text.Wrap
                    color: Tokens.foregroundMutedDefault
                    font.family: Tokens.fontArabicDefault
                    font.pixelSize: Metrics.fontCaption
                }
            }

            onXChanged: root.publishStopRect()
            onYChanged: root.publishStopRect()
            onWidthChanged: root.publishStopRect()
            onHeightChanged: root.publishStopRect()
            onActiveFocusChanged: if (root.client) {
                root.client.reconnectStopFocused = root.visible && activeFocus
            }

            function stopTrying() {
                if (root.client) {
                    root.client.stopReconnect();
                }
            }

            onClicked: stopTrying()
            Keys.onReturnPressed: function(event) {
                stopTrying();
                event.accepted = true;
            }
            Keys.onEnterPressed: function(event) {
                stopTrying();
                event.accepted = true;
            }
        }
    }
}
