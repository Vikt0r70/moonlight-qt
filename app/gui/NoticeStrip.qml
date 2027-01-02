import QtQuick
import SeatHub.Tokens 1.0

// A quiet line of news with an optional small button at its right (10-UI-SPEC.md, "Notice strip").
Rectangle {
    id: root

    property string text: ""
    default property alias content: slot.data
    /// Yellow, for something the customer should act on (10-UI-SPEC.md S11).
    property bool warn: false

    implicitHeight: Math.max(words.implicitHeight, slot.height) + (root.warn ? 18 : 24)
    radius: Look.radiusControl
    color: root.warn ? Qt.rgba(Look.accent.r, Look.accent.g, Look.accent.b, 0.09) : Look.card
    border.width: 1
    border.color: root.warn ? Qt.rgba(Look.accent.r, Look.accent.g, Look.accent.b, 0.35) : Look.hair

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
        color: root.warn ? Look.accent : Look.muted
        font.family: Look.textFamily
        font.weight: root.warn ? Font.Medium : Font.Normal
        font.pointSize: Look.pt(root.warn ? 13 : 14)
        Accessible.ignored: true
    }

    Row {
        id: slot
        anchors.right: parent.right
        anchors.rightMargin: 14
        anchors.verticalCenter: parent.verticalCenter
    }
}
