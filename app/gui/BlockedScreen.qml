import QtQuick
import QtQuick.Controls
import SeatHub.Tokens 1.0

// The account is blocked (10-UI-SPEC.md, S5). The customer is not signed in, so there is no header. The
// reason and the reference are the server's own words and are shown as plain text, never as markup.
//
// The arrangement is the waiting screen's: the same frame, sizes, gaps and places. With no reason there
// is no box, and what stands below it moves up by the box and its gap.
Item {
    id: root

    objectName: "blockedScreen"

    /// The SeatHubClient facade. The only object this screen may talk to (D-35).
    property var client

    readonly property string reason: root.client && root.client.blockedReason
                                     ? String(root.client.blockedReason) : ""
    readonly property string reference: root.client && root.client.blockedReference
                                        ? String(root.client.blockedReference) : ""
    readonly property bool animate: root.client ? root.client.animationEffects !== false : true

    // The column's top: 160 at 1100 x 720 and 120 at 960 x 640, counted from the top of the window,
    // the title bar included.
    readonly property int columnTop: Math.round((root.height - Look.titleBarHeight) / 2) - 200
    readonly property int lift: root.reason !== "" ? 0 : 140

    function focusPrimaryAction() {
        support.forceActiveFocus()
    }

    SeatHubLogo {
        objectName: "blockedLogo"
        x: 48
        y: 36
        size: 22
    }

    TvWallPanel {
        anchors.left: parent.left
        anchors.leftMargin: Math.floor(root.width / 2.08) + 20
        anchors.right: parent.right
        anchors.rightMargin: 20
        anchors.top: parent.top
        anchors.topMargin: 20
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 20
        client: root.client
    }

    Item {
        x: 48
        y: root.columnTop
        width: 360
        height: 456

        Text {
            objectName: "blockedTitle"
            width: parent.width
            // One line, at the bottom of the place the waiting screen's two lines take.
            y: 68 - height
            text: qsTr("This account is blocked")
            color: Look.strong
            font.family: Look.titleFamily
            font.weight: Font.ExtraBold
            font.pointSize: Look.pt(28)
        }

        SeatHubButton {
            id: support
            objectName: "blockedSupport"
            y: 92
            width: parent.width
            size: "large"
            text: qsTr("Contact support")
            animate: root.animate
            onClicked: root.client.openSupport()
        }

        Rectangle {
            objectName: "blockedDetails"
            visible: root.reason !== ""
            y: 160
            width: parent.width
            height: 122
            color: "transparent"
            radius: Look.radiusControl
            border.width: 1
            border.color: Look.quietLine

            Text {
                id: reasonLabel
                x: 14
                y: 14
                text: qsTr("Reason")
                color: Look.faint
                font.family: Look.textFamily
                font.pointSize: Look.pt(12)
            }

            // A long reason scrolls inside the box.
            Flickable {
                id: scroll
                objectName: "blockedReasonScroll"
                x: 14
                anchors.top: reasonLabel.bottom
                anchors.topMargin: 4
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 14
                width: parent.width - 28
                contentWidth: width
                contentHeight: reasonText.height
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                activeFocusOnTab: scroll.contentHeight > scroll.height
                Keys.onUpPressed: scroll.contentY = Math.max(0, scroll.contentY - 20)
                Keys.onDownPressed: scroll.contentY = Math.max(0, Math.min(scroll.contentHeight - scroll.height,
                                                                           scroll.contentY + 20))

                Accessible.role: Accessible.StaticText
                Accessible.name: root.reason

                ScrollBar.vertical: ScrollBar {
                    policy: scroll.contentHeight > scroll.height ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
                }

                Text {
                    id: reasonText
                    objectName: "blockedReason"
                    width: scroll.width - 10
                    text: root.reason
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: Look.text
                    font.family: Look.textFamily
                    font.weight: Font.Medium
                    font.pointSize: Look.pt(15)
                }
            }
        }

        Item {
            objectName: "blockedRow"
            y: 300 - root.lift
            width: parent.width
            height: 36

            ReferenceRow {
                objectName: "blockedReference"
                visible: root.reference !== ""
                anchors.centerIn: parent
                client: root.client
                reference: root.reference
            }
        }

        Item {
            objectName: "blockedStatusLine"
            y: 354 - root.lift
            width: parent.width
            height: 40

            Text {
                objectName: "blockedNote"
                anchors.fill: parent
                text: qsTr("If you think this is a mistake, contact RentaPC support.")
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                color: Look.faint
                font.family: Look.textFamily
                font.pointSize: Look.pt(13)
            }
        }

        SeatHubButton {
            objectName: "blockedOtherAccount"
            y: 412 - root.lift
            width: parent.width
            variant: "quiet"
            text: qsTr("Use another account")
            animate: root.animate
            onClicked: root.client.useAnotherAccount()
        }
    }
}
