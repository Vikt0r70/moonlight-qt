import QtQuick
import QtQuick.Controls
import SeatHub.Tokens 1.0

// `Reference`, the code, and a button that copies it. The row keeps its width while it says `Copied`.
Row {
    id: root

    property var client
    property string reference: ""
    property bool copied: false

    spacing: 8

    onReferenceChanged: root.copied = false

    Timer {
        id: back
        interval: 2000
        onTriggered: root.copied = false
    }

    Text {
        text: qsTr("Reference")
        color: Look.muted
        font.family: Look.textFamily
        font.pointSize: Look.pt(12.5)
        anchors.verticalCenter: parent.verticalCenter
    }

    TextMetrics {
        id: codeSize
        font: code.font
        text: root.reference
    }

    TextMetrics {
        id: copiedSize
        font: code.font
        text: qsTr("Copied")
    }

    Text {
        id: code
        objectName: "referenceCode"
        width: Math.ceil(Math.max(codeSize.advanceWidth, copiedSize.advanceWidth)) + 2
        text: root.copied ? qsTr("Copied") : root.reference
        textFormat: Text.PlainText
        color: Look.strong
        font.family: Look.monoFamily
        font.pointSize: Look.pt(12.5)
        anchors.verticalCenter: parent.verticalCenter
    }

    AbstractButton {
        id: copy
        objectName: "copyReference"
        width: 28
        height: 28
        activeFocusOnTab: true
        anchors.verticalCenter: parent.verticalCenter

        Accessible.role: Accessible.Button
        Accessible.name: qsTr("Copy reference")

        onClicked: {
            if (root.client)
                root.client.copyText(root.reference)
            root.copied = true
            back.restart()
        }

        background: Rectangle {
            radius: Look.radiusBadge
            color: copy.hovered ? Look.raised3 : "transparent"

            Rectangle {
                anchors.fill: parent
                anchors.margins: -4
                visible: copy.visualFocus
                color: "transparent"
                radius: Look.radiusBadge + 4
                border.width: 2
                border.color: Look.accent
            }
        }

        // Two sheets, one behind the other.
        contentItem: Item {
            Rectangle {
                x: 7
                y: 7
                width: 10
                height: 12
                radius: 2
                color: "transparent"
                border.width: 1
                border.color: Look.muted
            }
            Rectangle {
                x: 11
                y: 10
                width: 10
                height: 12
                radius: 2
                color: Look.card
                border.width: 1
                border.color: Look.muted
            }
        }
    }
}
