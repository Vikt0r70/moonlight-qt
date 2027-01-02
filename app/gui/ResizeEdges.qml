import QtQuick
import QtQuick.Window
import SeatHub.Tokens 1.0

// The frameless window's sizing edges: 6 wide along the sides, 12 at the corners.
Item {
    id: root

    property var window

    z: 1101
    anchors.fill: parent
    visible: !root.window || (root.window.visibility !== Window.Maximized
                              && root.window.visibility !== Window.FullScreen)

    component Edge: MouseArea {
        property int edges: 0

        acceptedButtons: Qt.LeftButton
        onPressed: if (root.window) root.window.startSystemResize(edges)
    }

    Edge {
        edges: Qt.TopEdge
        cursorShape: Qt.SizeVerCursor
        x: 12
        width: parent.width - 24
        height: 6
    }
    Edge {
        edges: Qt.BottomEdge
        cursorShape: Qt.SizeVerCursor
        x: 12
        y: parent.height - 6
        width: parent.width - 24
        height: 6
    }
    Edge {
        edges: Qt.LeftEdge
        cursorShape: Qt.SizeHorCursor
        y: 12
        width: 6
        height: parent.height - 24
    }
    Edge {
        edges: Qt.RightEdge
        cursorShape: Qt.SizeHorCursor
        x: parent.width - 6
        y: 12
        width: 6
        height: parent.height - 24
    }
    Edge {
        edges: Qt.TopEdge | Qt.LeftEdge
        cursorShape: Qt.SizeFDiagCursor
        width: 12
        height: 12
    }
    Edge {
        edges: Qt.TopEdge | Qt.RightEdge
        cursorShape: Qt.SizeBDiagCursor
        x: parent.width - 12
        width: 12
        height: 12
    }
    Edge {
        edges: Qt.BottomEdge | Qt.LeftEdge
        cursorShape: Qt.SizeBDiagCursor
        y: parent.height - 12
        width: 12
        height: 12
    }
    Edge {
        edges: Qt.BottomEdge | Qt.RightEdge
        cursorShape: Qt.SizeFDiagCursor
        x: parent.width - 12
        y: parent.height - 12
        width: 12
        height: 12
    }
}
