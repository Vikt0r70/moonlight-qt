import QtQuick
import SeatHub.Tokens 1.0

// A confirmed action's words, at the bottom centre for a short while. Takes no focus and no input.
Item {
    id: root

    /// False shows and hides without movement, for a customer who has turned animations off.
    property bool animate: true
    property bool showing: false
    property string message: ""

    function show(text) {
        root.message = text
        root.showing = true
        stay.restart()
    }

    anchors.left: parent ? parent.left : undefined
    anchors.right: parent ? parent.right : undefined
    anchors.bottom: parent ? parent.bottom : undefined
    anchors.bottomMargin: 18
    height: box.height

    Timer {
        id: stay
        interval: Look.toastStay
        onTriggered: root.showing = false
    }

    Rectangle {
        id: box
        anchors.horizontalCenter: parent.horizontalCenter
        width: words.implicitWidth + 28
        height: words.implicitHeight + 16
        y: root.showing ? 0 : 16
        opacity: root.showing ? 1 : 0
        visible: root.showing || opacity > 0
        radius: Look.radiusControl
        color: Look.raised2
        border.width: 1
        border.color: Look.lineStrong

        Accessible.role: Accessible.AlertMessage
        Accessible.name: root.message

        Behavior on y {
            NumberAnimation { duration: root.animate ? Look.toastMove : 0 }
        }
        Behavior on opacity {
            NumberAnimation { duration: root.animate ? Look.toastMove : 0 }
        }

        Text {
            id: words
            objectName: "toastText"
            anchors.centerIn: parent
            text: root.message
            textFormat: Text.PlainText
            color: Look.strong
            font.family: Look.textFamily
            font.pointSize: Look.pt(13)
            Accessible.ignored: true
        }
    }
}
