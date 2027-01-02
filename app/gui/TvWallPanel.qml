import QtQuick
import SeatHub.Tokens 1.0

// The right panel of the sign-in frame (10-UI-SPEC.md, S2, S4, S5): the TV wall above the headline.
// A computer that cannot draw the wall shows the headline alone.
Rectangle {
    id: root

    objectName: "tvWallPanel"

    /// The SeatHubClient facade, set by the screen that holds the panel. The wall reads it.
    property var client

    /// True while the wall is drawing; the line about clicking a screen shows only then.
    readonly property bool wallShown: wall.status === Loader.Ready && wall.item.available === true

    color: Look.wallPanel
    border.width: 1
    border.color: Look.hair
    radius: Look.radiusPanel
    clip: true

    // The room above the headline.
    Item {
        id: room
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: caption.top
        anchors.margins: 28

        // As wide as the panel allows and at most 560, shaped 600 : 520.
        Loader {
            id: wall
            anchors.centerIn: parent
            width: Math.max(0, Math.min(560, room.width, room.height * 600 / 520))
            height: width * 520 / 600
            source: "TvWallView.qml"
        }
    }

    Column {
        id: caption
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: 28
        spacing: 8

        Text {
            objectName: "wallHeadline"
            width: Math.min(320, parent.width)
            text: qsTr("Your gaming PC is ready when you are.")
            wrapMode: Text.Wrap
            lineHeight: 1.12
            color: Look.strong
            font.family: Look.titleFamily
            font.weight: Font.ExtraBold
            font.pointSize: Look.pt(26)
            font.letterSpacing: -0.02 * 26
        }

        Text {
            objectName: "wallHint"
            visible: root.wallShown
            text: qsTr("Click any screen to change channel")
            color: Look.faint
            font.family: Look.monoFamily
            font.pointSize: Look.pt(11)
            font.letterSpacing: 0.04 * 11
        }
    }
}
