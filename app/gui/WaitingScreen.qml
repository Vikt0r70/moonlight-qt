import QtQuick
import SeatHub.Tokens 1.0

// The account is waiting for activation (10-UI-SPEC.md). It has no header: there is no balance and
// nothing to go to until an operator activates the account. The page opens by itself when that
// happens, because the client's state moves.
Item {
    id: root

    objectName: "waitingScreen"

    /// The SeatHubClient facade. The only object this screen may talk to (D-35).
    property var client

    function focusPrimaryAction() {
        message.forceActiveFocus()
    }

    // The contact details are read when the page shows.
    Component.onCompleted: {
        if (root.client)
            root.client.loadContact()
    }

    Column {
        anchors.centerIn: parent
        width: Math.min(parent.width - 2 * Look.sidePadding, 420)
        spacing: 16

        Text {
            objectName: "waitingTitle"
            width: parent.width
            text: qsTr("Your account is waiting for activation")
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignHCenter
            color: Look.strong
            font.family: Look.titleFamily
            font.weight: Font.ExtraBold
            font.pointSize: Look.pt(24)
        }

        SeatHubButton {
            id: message
            objectName: "waitingMessage"
            width: parent.width
            size: "large"
            text: qsTr("Message us on WhatsApp")
            animate: root.client ? root.client.animationEffects !== false : true
            onClicked: root.client.openActivationContact()
        }

        Text {
            objectName: "waitingNote"
            width: parent.width
            text: qsTr("This page opens by itself when your account is active.")
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignHCenter
            color: Look.muted
            font.family: Look.textFamily
            font.pointSize: Look.pt(13.5)
        }

        SeatHubButton {
            objectName: "waitingSignOut"
            anchors.horizontalCenter: parent.horizontalCenter
            variant: "quiet"
            size: "small"
            text: qsTr("Sign out")
            animate: root.client ? root.client.animationEffects !== false : true
            onClicked: root.client.signOut()
        }
    }
}
