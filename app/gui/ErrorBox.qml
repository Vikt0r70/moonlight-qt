import QtQuick
import QtQuick.Controls
import SeatHub.Tokens 1.0

// The red box (10-UI-SPEC.md, "Red box"): the sentence, then the reference when there is one.
Rectangle {
    id: root

    property var client
    property string text: ""
    property string reference: ""
    property string linkText: ""
    /// The link's object name, for a screen that has more than one kind of link.
    property string linkName: ""
    /// The mark after a link that leaves the app.
    property string linkGlyph: ""

    signal linkActivated()

    implicitHeight: lines.implicitHeight + 20
    radius: Look.radiusControl
    color: Look.dangerFill
    border.width: 1
    border.color: Look.dangerLine

    Accessible.role: Accessible.AlertMessage
    Accessible.name: root.text

    Column {
        id: lines
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.leftMargin: 12
        anchors.rightMargin: 12
        anchors.topMargin: 10
        spacing: 4

        Row {
            width: parent.width
            spacing: 8

            Text {
                id: mark
                text: "\u25C6"
                color: Look.danger
                font.family: Look.textFamily
                font.pointSize: Look.pt(13.5)
                Accessible.ignored: true
            }

            Text {
                width: parent.width - mark.width - parent.spacing
                text: root.text
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: Look.danger
                font.family: Look.textFamily
                font.pointSize: Look.pt(13.5)
                Accessible.ignored: true
            }
        }

        ReferenceRow {
            visible: root.reference !== ""
            client: root.client
            reference: root.reference
        }

        SeatHubButton {
            objectName: root.linkName
            visible: root.linkText !== ""
            variant: "quiet"
            size: "small"
            text: root.linkText
            animate: root.client ? root.client.animationEffects !== false : true
            glyph: root.linkGlyph
            onClicked: root.linkActivated()
        }
    }
}
