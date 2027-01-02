import QtQuick
import SeatHub.Tokens 1.0

// The account is blocked (10-UI-SPEC.md). The customer is not signed in, so there is no header. The
// reason and the reference are the server's own words and are shown as plain text, never as markup.
Item {
    id: root

    objectName: "blockedScreen"

    /// The SeatHubClient facade. The only object this screen may talk to (D-35).
    property var client

    readonly property string reason: root.client && root.client.blockedReason
                                     ? String(root.client.blockedReason) : ""
    readonly property string reference: root.client && root.client.blockedReference
                                        ? String(root.client.blockedReference) : ""

    function focusPrimaryAction() {
        support.forceActiveFocus()
    }

    Column {
        anchors.centerIn: parent
        width: Math.min(parent.width - 2 * Look.sidePadding, 420)
        spacing: 16

        Text {
            objectName: "blockedTitle"
            width: parent.width
            text: qsTr("This account is blocked")
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignHCenter
            color: Look.strong
            font.family: Look.titleFamily
            font.weight: Font.ExtraBold
            font.pointSize: Look.pt(24)
        }

        Text {
            objectName: "blockedReason"
            visible: root.reason !== ""
            width: parent.width
            text: root.reason
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignHCenter
            color: Look.text
            font.family: Look.textFamily
            font.pointSize: Look.pt(14)
        }

        ReferenceRow {
            objectName: "blockedReference"
            visible: root.reference !== ""
            anchors.horizontalCenter: parent.horizontalCenter
            client: root.client
            reference: root.reference
        }

        SeatHubButton {
            id: support
            objectName: "blockedSupport"
            width: parent.width
            size: "large"
            text: qsTr("Contact support")
            animate: root.client ? root.client.animationEffects !== false : true
            onClicked: root.client.openSupport()
        }

        Text {
            objectName: "blockedNote"
            width: parent.width
            text: qsTr("If you think this is a mistake, contact RentaPC support.")
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignHCenter
            color: Look.muted
            font.family: Look.textFamily
            font.pointSize: Look.pt(13.5)
        }

        SeatHubButton {
            objectName: "blockedOtherAccount"
            anchors.horizontalCenter: parent.horizontalCenter
            variant: "quiet"
            size: "small"
            text: qsTr("Use another account")
            animate: root.client ? root.client.animationEffects !== false : true
            onClicked: root.client.useAnotherAccount()
        }
    }
}
