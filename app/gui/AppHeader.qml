import QtQuick
import SeatHub.Tokens 1.0

// The signed-in header (10-UI-SPEC.md, "Header"; CUST-06, D-19).
//
// A 64px row over a hair line: the logo on the left (with `/ Profile` or `/ Settings` after it) and,
// on the right and in this order, the balance pill and the account button. It carries the balance on
// every signed-in screen, so the customer's credit never leaves the corner while they are signed in.
// While live updates are lost, a strip under the row says so and offers `Try now` (D-04).
//
// It takes the facade as its only property and talks to nothing else. Which views get it is
// `main.qml`'s decision, so this file has no idea what screen it sits over.
Item {
    id: root

    objectName: "appHeader"

    /// The SeatHubClient facade. The only object this header may talk to (D-35).
    property var client

    /// The page's name after the logo, or empty.
    property string crumb: ""

    readonly property bool paused: root.client ? root.client.liveUpdatesPaused === true : false

    implicitHeight: Look.headerHeight + (root.paused ? strip.height : 0)
    height: implicitHeight

    Item {
        id: bar
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: Look.headerHeight

        Rectangle {
            anchors.fill: parent
            color: Look.bar
        }

        Row {
            anchors.left: parent.left
            anchors.leftMargin: Look.sidePadding
            anchors.verticalCenter: parent.verticalCenter
            spacing: 14

            SeatHubLogo {
                objectName: "headerLogo"
                size: 20
                anchors.verticalCenter: parent.verticalCenter
            }

            Text {
                objectName: "headerCrumb"
                visible: root.crumb !== ""
                text: "/  " + root.crumb
                textFormat: Text.PlainText
                color: Look.muted
                font.family: Look.textFamily
                font.pointSize: Look.pt(13)
                anchors.verticalCenter: parent.verticalCenter
            }
        }

        Row {
            anchors.right: parent.right
            anchors.rightMargin: Look.sidePadding
            anchors.verticalCenter: parent.verticalCenter
            spacing: 12

            BalancePill {
                id: balancePill
                anchors.verticalCenter: parent.verticalCenter
                client: root.client
            }

            SeatHubMenu {
                id: menu
                anchors.verticalCenter: parent.verticalCenter
                client: root.client
            }
        }

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 1
            color: Look.hair
        }
    }

    Item {
        id: strip
        objectName: "liveStrip"
        anchors.top: bar.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        height: 48
        visible: root.paused

        Rectangle {
            anchors.fill: parent
            color: Look.bar
        }

        Row {
            anchors.centerIn: parent
            spacing: 14

            Text {
                objectName: "liveStripText"
                text: qsTr("Reconnecting to RentaPC")
                color: Look.accent
                font.family: Look.textFamily
                font.pointSize: Look.pt(13)
                anchors.verticalCenter: parent.verticalCenter
            }

            SeatHubButton {
                objectName: "liveStripRetry"
                variant: "ghost"
                size: "small"
                text: qsTr("Try now")
                animate: root.client ? root.client.animationEffects !== false : true
                anchors.verticalCenter: parent.verticalCenter
                onClicked: root.client.retryNow()
            }
        }

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 1
            color: Look.hair
        }
    }
}
