import QtQuick
import SeatHub.Tokens 1.0

// A quiet line of news with an optional small button at its right (10-UI-SPEC.md, "Notice strip").
Rectangle {
    id: root

    property string text: ""
    default property alias content: slot.data

    implicitHeight: Math.max(words.implicitHeight, slot.height) + 24
    radius: Look.radiusControl
    color: Look.card
    border.width: 1
    border.color: Look.hair

    Accessible.role: Accessible.AlertMessage
    Accessible.name: root.text

    Text {
        id: words
        anchors.left: parent.left
        anchors.leftMargin: 14
        anchors.right: slot.left
        anchors.rightMargin: slot.width > 0 ? 12 : 0
        anchors.verticalCenter: parent.verticalCenter
        text: root.text
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        color: Look.muted
        font.family: Look.textFamily
        font.pointSize: Look.pt(14)
        Accessible.ignored: true
    }

    Row {
        id: slot
        anchors.right: parent.right
        anchors.rightMargin: 14
        anchors.verticalCenter: parent.verticalCenter
    }
}
