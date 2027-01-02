import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import SeatHub.Tokens 1.0

// The header's account menu (D-19; 10-UI-SPEC.md, "Account menu").
//
// A 34px button with the customer's first letter and name, and a 210px popup 8px under it,
// right-aligned: `Home`, `Profile`, `Top up`, `Settings`, a line, `Contact support`,
// `Open the website`, `Sign out`, a second line and the version, which is not a button and is the
// only place the version shows (D-02).
//
// `Top up` and `Open the website` leave the app and carry the external-link mark. No address is
// built in this file - the facade owns every website address, and a test asserts no SeatHub QML
// names one.
//
// Keyboard: Enter or Space on the button opens it with the first item highlighted, the arrow keys
// move through the items, Enter activates one, Escape closes and hands focus back to the button,
// and a click outside closes. `Menu` supplies the arrow-key, Enter and Escape behaviour.
//
// The fork ships no icon set (WINDOWS #25), so the marks are geometric characters.
Item {
    id: root

    objectName: "seatHubMenu"

    /// The SeatHubClient facade. The only object this menu may talk to (D-35).
    property var client

    /// The popup and its trigger, exposed so a test can drive them.
    readonly property alias menu: menu
    readonly property alias trigger: trigger

    /// The signed-in customer's name, as the button shows it.
    readonly property string username: {
        if (root.client && root.client.account && root.client.account.username)
            return String(root.client.account.username)
        return root.client && root.client.identity ? String(root.client.identity) : ""
    }

    implicitWidth: trigger.implicitWidth
    implicitHeight: Look.pillHeight

    Button {
        id: trigger

        objectName: "menuButton"
        anchors.fill: parent
        activeFocusOnTab: true

        Accessible.role: Accessible.Button
        Accessible.name: qsTr("Menu")

        // Enter and Space both arrive here as `clicked`. A second press while it is open closes it.
        onClicked: menu.opened ? menu.close() : menu.open()

        leftPadding: 8
        rightPadding: 10

        contentItem: Row {
            spacing: 8

            Rectangle {
                width: 20
                height: 20
                radius: 10
                color: Look.raised3
                anchors.verticalCenter: parent.verticalCenter

                Text {
                    objectName: "menuLetter"
                    anchors.centerIn: parent
                    text: root.username.charAt(0).toUpperCase()
                    textFormat: Text.PlainText
                    color: Look.strong
                    font.family: Look.textFamily
                    font.weight: Font.Bold
                    font.pointSize: Look.pt(11)
                    Accessible.ignored: true
                }
            }

            Text {
                objectName: "menuName"
                visible: root.username !== ""
                width: Math.min(implicitWidth, 160)
                text: root.username
                textFormat: Text.PlainText
                elide: Text.ElideRight
                color: Look.text
                font.family: Look.textFamily
                font.pointSize: Look.pt(13)
                anchors.verticalCenter: parent.verticalCenter
                Accessible.ignored: true
            }

            Text {
                objectName: "menuGlyph"
                text: "▾"
                color: Look.muted
                font.family: Look.textFamily
                font.pointSize: Look.pt(10)
                anchors.verticalCenter: parent.verticalCenter
                Accessible.ignored: true
            }
        }

        background: Rectangle {
            radius: Look.radiusControl
            border.width: 1
            border.color: trigger.hovered || menu.opened ? Look.lineStrong : Look.line
            color: trigger.hovered || menu.opened ? Look.raised2 : "transparent"
            Behavior on color {
                ColorAnimation { duration: Look.fast }
            }

            Rectangle {
                anchors.fill: parent
                anchors.margins: -4
                visible: trigger.visualFocus
                color: "transparent"
                radius: Look.radiusControl + 4
                border.width: 2
                border.color: Look.accent
            }
        }
    }

    // One row: the label, and the external-link mark on an item that leaves the app.
    component MenuRow: MenuItem {
        id: row

        /// A trailing mark. Decoration only: the accessible name stays the label.
        property string glyph: ""
        property bool danger: false

        implicitHeight: 36
        implicitWidth: contentItem.implicitWidth + leftPadding + rightPadding
        leftPadding: 10
        rightPadding: 10
        topPadding: 0
        bottomPadding: 0

        Accessible.role: Accessible.MenuItem
        Accessible.name: row.text

        readonly property color ink: row.danger ? Look.danger
                                     : row.highlighted ? Look.strong : Look.text

        contentItem: Item {
            implicitWidth: rowLabel.implicitWidth + (row.glyph !== "" ? rowMark.implicitWidth + 12 : 0)
            implicitHeight: rowLabel.implicitHeight

            Text {
                id: rowLabel
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                text: row.text
                color: row.ink
                font.family: Look.textFamily
                font.weight: Font.Medium
                font.pointSize: Look.pt(13.5)
            }

            Text {
                id: rowMark
                objectName: "rowGlyph"
                visible: row.glyph !== ""
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                text: row.glyph
                color: Look.muted
                font.family: Look.textFamily
                font.pointSize: Look.pt(13)
                Accessible.ignored: true
            }
        }

        background: Rectangle {
            radius: Look.radiusBadge
            border.width: row.visualFocus ? 2 : 0
            border.color: Look.accent
            color: !row.highlighted ? "transparent"
                   : row.danger ? Look.dangerFill : Look.raised2
        }
    }

    component MenuLine: MenuSeparator {
        leftPadding: 6
        rightPadding: 6
        topPadding: 4
        bottomPadding: 4

        contentItem: Rectangle {
            implicitHeight: 1
            color: Look.hair
        }
    }

    Menu {
        id: menu

        objectName: "menuPopup"
        x: root.width - width
        y: root.height + 8
        width: 210
        padding: 6
        spacing: 2
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

        onOpened: menu.currentIndex = 0

        // Escape (or a click outside) closes it and the trigger takes focus back, so the customer is
        // never left with focus on nothing.
        onClosed: trigger.forceActiveFocus()

        background: Rectangle {
            implicitWidth: 210
            radius: Look.radiusMenu
            color: Look.card
            border.width: 1
            border.color: Look.lineStrong

            RectangularShadow {
                anchors.fill: parent
                z: -1
                radius: Look.radiusMenu
                offset.y: 18
                blur: 44
                color: Qt.rgba(0, 0, 0, 0.65)
            }
        }

        MenuRow {
            objectName: "menuItemHome"
            text: qsTr("Home")

            onTriggered: {
                root.client.closeSettings()
                root.client.closeProfile()
            }
        }

        MenuRow {
            objectName: "menuItemProfile"
            text: qsTr("Profile")

            onTriggered: root.client.openProfile()
        }

        MenuRow {
            objectName: "menuItemTopUp"
            text: qsTr("Top up")
            glyph: "↗"

            onTriggered: root.client.openTopUp()
        }

        MenuRow {
            objectName: "menuItemSettings"
            text: qsTr("Settings")

            onTriggered: root.client.openSettings()
        }

        MenuLine {}

        MenuRow {
            objectName: "menuItemSupport"
            text: qsTr("Contact support")

            onTriggered: root.client.openSupport()
        }

        MenuRow {
            objectName: "menuItemWebsite"
            text: qsTr("Open the website")
            glyph: "↗"

            onTriggered: root.client.openWebsite("home")
        }

        MenuRow {
            objectName: "menuItemSignOut"
            text: qsTr("Sign out")
            danger: true

            onTriggered: root.client.signOut()
        }

        MenuLine {}

        Text {
            objectName: "menuVersion"
            text: qsTr("Version %1").arg(root.client && root.client.appVersion
                                         ? root.client.appVersion : "")
            textFormat: Text.PlainText
            leftPadding: 10
            rightPadding: 10
            topPadding: 4
            bottomPadding: 4
            color: Look.muted
            font.family: Look.textFamily
            font.pointSize: Look.pt(12)
        }
    }
}
