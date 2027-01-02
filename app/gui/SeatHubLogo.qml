import QtQuick

import SeatHub.Tokens 1.0

// The RentaPC wordmark, a picture of the website's `brand/wordmark.svg` (Qt's SVG reader does not draw
// its mask reliably), with the Beta tag beside it.
Row {
    id: root

    property int size: 20
    property bool beta: true

    spacing: 6

    Accessible.role: Accessible.StaticText
    Accessible.name: qsTr("RentaPC")

    Image {
        source: Qt.resolvedUrl("../res/rentapc-wordmark.png")
        mipmap: true
        height: root.size
        width: implicitHeight > 0 ? Math.round(height * implicitWidth / implicitHeight) : 0
    }

    Rectangle {
        visible: root.beta
        anchors.verticalCenter: parent.verticalCenter
        width: tag.implicitWidth + 10
        height: tag.implicitHeight + 4
        radius: 2
        color: Look.accent

        Text {
            id: tag
            anchors.centerIn: parent
            text: qsTr("Beta")
            color: Look.onAccent
            font.family: Look.monoFamily
            font.pointSize: Look.pt(9)
            font.bold: true
            font.capitalization: Font.AllUppercase
        }
    }
}
