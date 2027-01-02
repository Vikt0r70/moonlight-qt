import QtQuick
import QtQuick.Controls
import SeatHub.Tokens 1.0

// The window's own title bar (10-UI-SPEC.md, "Title bar"): the symbol and the name, then minimise,
// maximise and close. Close goes through `window.close()`, so `onClosing` stays the one way out.
Rectangle {
    id: root

    property var window

    readonly property bool maximised: root.window ? root.window.visibility === Window.Maximized : false

    function toggleMaximised() {
        if (!root.window)
            return
        if (root.maximised)
            root.window.showNormal()
        else
            root.window.showMaximized()
    }

    z: 1100
    height: Look.titleBarHeight
    visible: !root.window || root.window.visibility !== Window.FullScreen
    color: Look.bar

    // Moves the window. No target: the handler would otherwise drag the bar itself.
    DragHandler {
        target: null
        onActiveChanged: if (active && root.window) root.window.startSystemMove()
    }

    TapHandler {
        onDoubleTapped: root.toggleMaximised()
    }

    Row {
        anchors.left: parent.left
        anchors.leftMargin: 14
        anchors.verticalCenter: parent.verticalCenter
        spacing: 8

        Image {
            source: Qt.resolvedUrl("../res/rentapc-symbol.svg")
            width: 16
            height: 16
            sourceSize: Qt.size(32, 32)
            anchors.verticalCenter: parent.verticalCenter
        }

        Text {
            text: qsTr("RentaPC")
            color: Look.muted
            font.family: Look.textFamily
            font.pointSize: Look.pt(12)
            anchors.verticalCenter: parent.verticalCenter
        }
    }

    // The three window buttons are not tab stops: the keyboard has Alt+F4 and the system menu.
    component WindowButton: AbstractButton {
        id: button

        property string sign: ""
        property bool closes: false
        /// The square sign is drawn smaller than the others at the same size.
        property real signSize: 13

        width: 40
        height: root.height - 1
        focusPolicy: Qt.NoFocus

        Accessible.role: Accessible.Button

        background: Rectangle {
            color: !button.hovered ? "transparent"
                                   : (button.closes ? Look.closeHover : Qt.rgba(1, 1, 1, 0.06))
        }

        contentItem: Text {
            text: button.sign
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            color: button.hovered ? Look.strong : Look.muted
            font.family: Look.textFamily
            font.pointSize: Look.pt(button.signSize)
            Accessible.ignored: true
        }
    }

    Row {
        anchors.right: parent.right
        anchors.top: parent.top

        WindowButton {
            objectName: "minimiseButton"
            sign: "\u2013"
            Accessible.name: qsTr("Minimise")
            onClicked: if (root.window) root.window.showMinimized()
        }

        WindowButton {
            objectName: "maximiseButton"
            sign: root.maximised ? "\u2750" : "\u25A1"
            signSize: root.maximised ? 13 : 16
            Accessible.name: root.maximised ? qsTr("Restore") : qsTr("Maximise")
            onClicked: root.toggleMaximised()
        }

        WindowButton {
            objectName: "closeButton"
            sign: "\u2715"
            closes: true
            Accessible.name: qsTr("Close")
            onClicked: if (root.window) root.window.close()
        }
    }

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 1
        color: Look.hair
    }
}
