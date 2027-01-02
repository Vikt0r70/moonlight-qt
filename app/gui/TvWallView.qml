import QtQuick
import SeatHub.Look 1.0

// The TV wall in the sign-in panel (D-21, S2). Made by RentaPC's owner.
// TvWallPanel.qml loads this view and holds `client`; the wall reads it from there.
Item {
    id: view

    // The client is set by TvWallPanel. Without one the wall keeps moving.
    readonly property bool animationsOn: (typeof client !== "undefined" && client)
                                         ? client.animationEffects !== false : true
    readonly property bool streaming: (typeof client !== "undefined" && client)
                                      ? (client.appState === "streaming" || client.appState === "reconnecting")
                                      : false

    implicitWidth: 560
    implicitHeight: Math.round(560 * 520 / 600)

    /// False on a computer that cannot draw the wall.
    readonly property bool available: tv.available

    TvWall {
        id: tv
        objectName: "tvWall"
        anchors.centerIn: parent
        width: Math.min(560, view.width > 0 ? view.width : 560)
        height: width * 520 / 600
        animate: view.animationsOn
        paused: view.streaming
    }
}
