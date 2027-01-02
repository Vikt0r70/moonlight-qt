import QtQuick
import QtQuick.Controls
import SeatHub.Tokens 1.0

// The profile's tabs: one tab per list, one list region under them (10-UI-SPEC S10).
//
// A small toggle group: exactly one tab is selected, marked by a fill, a line around it and the
// brighter text, and the others are quiet. Each tab is a `Button`; only the selected one is in the
// tab chain, and the arrow keys move between the tabs, as they do in a toolbar - one Tab stop for
// the group, arrows inside it.
//
// It only says which tab is selected (`currentIndex`) and when one is activated
// (`tabActivated(index)`); what each tab shows is the screen's business.
FocusScope {
    id: root

    objectName: "seatHubTabs"

    /// The tab labels, in order.
    property var titles: []

    /// The selected tab.
    property int currentIndex: 0

    /// Emitted when the customer selects a tab (a click or an arrow key), including the one that is
    /// already selected.
    signal tabActivated(int index)

    implicitHeight: Look.pillHeight
    implicitWidth: row.implicitWidth

    /// Selects tab `index` (ignored when there is no such tab), and moves focus to it so the arrow
    /// keys keep working from where the customer is.
    function select(index) {
        if (index < 0 || index >= root.titles.length)
            return
        root.currentIndex = index
        const tab = tabs.itemAt(index)
        if (tab)
            tab.forceActiveFocus()
        root.tabActivated(index)
    }

    /// An arrow key: the same as `select`, and the ring shows where the keyboard went.
    function move(index) {
        const tab = tabs.itemAt(index)
        if (!tab)
            return
        tab.forceActiveFocus(Qt.TabFocusReason)
        root.select(index)
    }

    /// Where the screen puts the focus when it opens.
    function focusSelected() {
        const tab = tabs.itemAt(root.currentIndex)
        if (tab)
            tab.forceActiveFocus()
    }

    Row {
        id: row
        spacing: 6

        Repeater {
            id: tabs
            model: root.titles

            delegate: Button {
                id: tab

                required property int index
                required property var modelData

                readonly property bool selected: tab.index === root.currentIndex

                objectName: "tab" + tab.index
                text: String(tab.modelData)
                height: Look.pillHeight
                // One tab stop for the whole group: the selected tab. The arrows do the rest.
                activeFocusOnTab: tab.selected
                focusPolicy: Qt.StrongFocus
                leftPadding: 14
                rightPadding: 14
                topPadding: 0
                bottomPadding: 0

                Accessible.role: Accessible.PageTab
                Accessible.name: tab.text
                Accessible.selected: tab.selected

                onClicked: root.select(tab.index)

                Keys.onLeftPressed: root.move(tab.index - 1)
                Keys.onRightPressed: root.move(tab.index + 1)

                contentItem: Text {
                    text: tab.text
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    wrapMode: Text.NoWrap
                    color: tab.selected || tab.hovered ? Look.strong : Look.muted
                    font.family: Look.textFamily
                    font.pointSize: Look.pt(13.5)
                    font.weight: Font.DemiBold
                }

                background: Rectangle {
                    radius: Look.radiusControl
                    border.width: 1
                    border.color: tab.selected ? Look.line : "transparent"
                    color: tab.selected ? Look.raised2
                                        : (tab.hovered ? Look.raised1 : "transparent")
                    Behavior on color {
                        ColorAnimation { duration: Look.fast }
                    }

                    Rectangle {
                        objectName: "focusRing"
                        anchors.fill: parent
                        anchors.margins: -2
                        visible: tab.visualFocus
                        color: "transparent"
                        radius: Look.radiusControl + 2
                        border.width: 2
                        border.color: Look.accent
                    }
                }
            }
        }
    }
}
