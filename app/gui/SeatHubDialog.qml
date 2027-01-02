import QtQuick
import QtQuick.Effects
import QtQuick.Window
import SeatHub.Tokens 1.0

// The one dialog (10-UI-SPEC.md, "Dialog"). An Item and never a Popup: Qt draws popups above
// everything, the title bar included. While open it lies on the window's content item, below the
// title bar, so the window can still be moved, minimised and closed.
FocusScope {
    id: root

    property bool open: false
    property string title: ""
    property string text: ""
    default property alias content: body.data
    property alias actions: actionColumn.data
    /// What takes the focus on opening; by default the first control in the card.
    property Item initialFocus: null
    /// What is blurred behind the dialog. The dialog must never lie inside it.
    property Item blurSource: root.hostWindow ? (root.hostWindow.shellContent ?? null) : null

    signal dismissed()

    readonly property var hostWindow: Window.window
    property Item previousFocus: null
    property bool shown: false

    visible: root.open
    z: 900

    // The parent is assigned, never bound: bound to null while closed, `Window.window` would be null
    // as well and the dialog could never open again.
    function sync() {
        if (root.open && root.hostWindow && !root.shown) {
            root.shown = true
            root.previousFocus = root.hostWindow.activeFocusItem
            root.parent = root.hostWindow.contentItem
            Qt.callLater(root.takeFocus)
        } else if (!root.open && root.shown) {
            root.shown = false
            if (root.previousFocus)
                root.previousFocus.forceActiveFocus(Qt.PopupFocusReason)
            root.previousFocus = null
        }
    }

    function takeFocus() {
        if (!root.open)
            return
        if (root.initialFocus)
            root.initialFocus.forceActiveFocus(Qt.PopupFocusReason)
        else
            root.focusEdge(true, Qt.PopupFocusReason)
    }

    // Tab may not leave the card: the two edge items below hand the focus to the other end.
    function focusEdge(first, reason) {
        const edge = first ? startEdge : endEdge
        const other = first ? endEdge : startEdge
        const target = edge.nextItemInFocusChain(first)
        if (target && target !== other)
            target.forceActiveFocus(reason)
        else
            card.forceActiveFocus(reason)
    }

    onOpenChanged: root.sync()
    onHostWindowChanged: root.sync()
    Component.onCompleted: root.sync()

    anchors.fill: parent
    anchors.topMargin: Look.titleBarHeight

    Keys.onEscapePressed: root.dismissed()

    ShaderEffectSource {
        id: behind
        anchors.fill: parent
        visible: false
        live: root.open
        sourceItem: root.open ? root.blurSource : null
        sourceRect: Qt.rect(0, 0, width, height)
    }

    MultiEffect {
        anchors.fill: parent
        visible: root.blurSource !== null
        source: behind
        autoPaddingEnabled: false
        blurEnabled: true
        blurMax: 16
        blur: 0.5
    }

    // The dark ground, which takes every click and turn of the wheel.
    Rectangle {
        objectName: "dialogBackdrop"
        anchors.fill: parent
        color: Look.backdrop

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
            hoverEnabled: true
            onWheel: wheel => wheel.accepted = true
        }
    }

    RectangularShadow {
        anchors.fill: card
        radius: Look.radiusCard
        offset.y: 24
        blur: 64
        color: Qt.rgba(0, 0, 0, 0.7)
    }

    Rectangle {
        id: card
        objectName: "dialogCard"
        anchors.centerIn: parent
        width: Math.min(Look.dialogWidth, root.width - 48)
        height: Math.min(layout.implicitHeight + 48,
                         (root.height + Look.titleBarHeight) * 0.9)
        color: Look.card
        border.width: 1
        border.color: Look.lineStrong
        radius: Look.radiusCard

        Accessible.role: Accessible.Dialog
        Accessible.name: root.title

        Flickable {
            anchors.fill: parent
            anchors.margins: 24
            contentWidth: width
            contentHeight: layout.implicitHeight
            boundsBehavior: Flickable.StopAtBounds
            clip: contentHeight > height

            Column {
                id: layout
                width: parent.width
                spacing: 16

                Item {
                    id: startEdge
                    width: 0
                    height: 0
                    // A Column skips an item without a size, so the edge takes no gap.
                    activeFocusOnTab: true
                    Accessible.ignored: true
                    onActiveFocusChanged: if (activeFocus) root.focusEdge(false, Qt.BacktabFocusReason)
                }

                Text {
                    objectName: "dialogTitle"
                    width: parent.width
                    visible: root.title !== ""
                    text: root.title
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: Look.strong
                    font.family: Look.titleFamily
                    font.weight: Font.ExtraBold
                    font.pointSize: Look.pt(22)
                }

                Text {
                    objectName: "dialogText"
                    width: parent.width
                    visible: root.text !== ""
                    text: root.text
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    lineHeight: 1.3
                    color: Look.muted
                    font.family: Look.textFamily
                    font.pointSize: Look.pt(14)
                }

                Column {
                    id: body
                    width: parent.width
                    spacing: 16
                    visible: children.length > 0
                }

                Column {
                    id: actionColumn
                    width: parent.width
                    spacing: 8
                    visible: children.length > 0
                    // Every action is as wide as the card.
                    onChildrenChanged: {
                        for (let i = 0; i < children.length; ++i) {
                            const action = children[i]
                            action.width = Qt.binding(() => actionColumn.width)
                        }
                    }
                }

                Item {
                    id: endEdge
                    width: 0
                    height: 0
                    activeFocusOnTab: true
                    Accessible.ignored: true
                    onActiveFocusChanged: if (activeFocus) root.focusEdge(true, Qt.TabFocusReason)
                }
            }
        }
    }
}
