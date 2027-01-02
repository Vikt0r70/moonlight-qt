import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import SeatHub.Tokens 1.0

// The country list behind the sign-in field's tag (`docs/spec/screens.md` §22, 05-UI-SPEC SeatHubCountryPicker).
//
// The panel a popup wraps, drawn like the account menu: a search box at the top and a scrolling list
// under it, Jordan first, each row the country's name with its dial code to the right, the current
// country marked, a sentence when nothing matches. It behaves the way the website's picker does
// (`country-picker.tsx`): a query matches a name anywhere in it, or the digits a dial code starts
// with, and `+962`, `962` and `00962` all mean the dial code.
//
// Its data is the `model` it is handed - the bundled list the facade exposes (`SeatHubClient.countries`).
// It fetches nothing and knows nothing about the network, so the picker is as available offline as
// it is online (the loading, error and partial rows of the UI contract do not exist for it).
//
// Flat, LTR, never mirrored (ADR-0043). Rows are 40px, the pointer target of `ui.md` §9. A long name
// elides, and the full name is the row's accessible name so a screen reader still says all of it.
//
// It is an Item rather than a Popup on purpose: the popup that hosts it lives in the field, and the
// panel stays loadable (and assertable) on its own.
Item {
    id: root

    /// `{iso, name, dial}` rows, in the order to show them.
    property var model: []
    /// The ISO code of the country in force, marked in the list.
    property string selectedIso: ""
    /// What the search box holds. Set it to search from code; typing sets it for the customer.
    property string query: ""

    /// The rows the query leaves: Jordan first, the others in the same order.
    readonly property var matches: root.filter(root.model, root.query)
    readonly property bool noMatches: root.matches.length === 0
    /// How many rows the query leaves, and which (their ISO codes, comma-joined, in list order).
    readonly property int matchCount: root.matches.length
    readonly property string matchedIsoList: root.matches.map(function (row) { return row.iso }).join(",")

    /// A row was chosen.
    signal picked(string iso)
    /// Escape was pressed: the host closes the popup and returns focus to the tag.
    signal dismissed()

    width: 288
    implicitWidth: 288
    implicitHeight: box.implicitHeight

    // The website's `countryMatches`: name anywhere, or the dial code's digits from the start.
    function rowMatches(row, query) {
        var needle = query.trim().toLowerCase()
        if (needle === "")
            return true
        if (row.name.toLowerCase().indexOf(needle) >= 0)
            return true
        var digits = needle.replace(/^\+|^00/, "")
        return /^\d+$/.test(digits) && row.dial.slice(1).indexOf(digits) === 0
    }

    function filter(rows, query) {
        var first = []
        var rest = []
        for (var i = 0; i < rows.length; ++i) {
            if (root.rowMatches(rows[i], query)) {
                if (rows[i].iso === "JO")
                    first.push(rows[i])
                else
                    rest.push(rows[i])
            }
        }
        return first.concat(rest)
    }

    /// Clears the search, puts the highlight on the country in force and focuses the search box.
    function reset() {
        search.text = ""
        root.query = ""
        var at = -1
        for (var i = 0; i < root.matches.length; ++i) {
            if (root.matches[i].iso === root.selectedIso) {
                at = i
                break
            }
        }
        list.currentIndex = at >= 0 ? at : 0
        list.positionViewAtIndex(list.currentIndex, ListView.Contain)
        search.forceActiveFocus()
    }

    function pickCurrent() {
        if (list.currentIndex >= 0 && list.currentIndex < root.matches.length)
            root.picked(root.matches[list.currentIndex].iso)
    }

    Rectangle {
        id: box
        anchors.fill: parent
        implicitHeight: content.implicitHeight + 12
        radius: Look.radiusMenu
        color: Look.card
        border.width: 1
        border.color: Look.lineStrong

        RectangularShadow {
            anchors.fill: parent
            z: -1
            radius: Look.radiusMenu
            offset.y: 18
            blur: 44
            color: Qt.rgba(0, 0, 0, 0.65)
        }

        Column {
            id: content
            x: 6
            y: 6
            width: parent.width - 12
            spacing: 6

            TextField {
                id: search
                objectName: "countrySearch"
                width: parent.width
                height: Look.fieldHeight
                leftPadding: 10
                placeholderText: qsTr("Search countries")
                placeholderTextColor: Look.faint
                color: Look.text
                font.family: Look.textFamily
                font.pointSize: Look.pt(13.5)
                inputMethodHints: Qt.ImhNoPredictiveText
                Accessible.name: qsTr("Search countries")

                background: Rectangle {
                    radius: Look.radiusBadge
                    color: Look.input
                    border.width: 1
                    border.color: search.activeFocus ? Look.accent : Look.outline
                }

                onTextChanged: {
                    root.query = search.text
                    list.currentIndex = 0
                }

                Keys.onDownPressed: list.incrementCurrentIndex()
                Keys.onUpPressed: list.decrementCurrentIndex()
                Keys.onReturnPressed: root.pickCurrent()
                Keys.onEnterPressed: root.pickCurrent()
                Keys.onEscapePressed: root.dismissed()
            }

            ListView {
                id: list
                objectName: "countryList"
                width: parent.width
                // "A list of at most 256px with internal scroll" - it shrinks to fit a short result.
                height: Math.min(contentHeight, 256)
                visible: !root.noMatches
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                model: root.matches
                currentIndex: 0
                ScrollBar.vertical: ScrollBar {}

                delegate: Item {
                    id: row
                    required property var modelData
                    required property int index

                    objectName: "countryRow"
                    width: list.width
                    height: Look.fieldHeight

                    readonly property bool isSelected: row.modelData.iso === root.selectedIso

                    Accessible.role: Accessible.ListItem
                    // The full name and the code, even when the visible name is elided.
                    Accessible.name: row.modelData.name + ", " + row.modelData.dial
                    Accessible.selected: row.isSelected

                    Rectangle {
                        anchors.fill: parent
                        radius: Look.radiusBadge
                        color: row.ListView.isCurrentItem ? Look.raised2 : "transparent"
                    }

                    // The selected row's mark. A glyph beside the colour (the fork ships no icon set),
                    // at the 20px inline icon size of `docs/spec/ui.md` §8; its slot is as wide.
                    Text {
                        id: mark
                        objectName: "selectedMark"
                        x: 8
                        anchors.verticalCenter: parent.verticalCenter
                        width: 20
                        visible: row.isSelected
                        text: "\u2713"
                        color: Look.text
                        font.family: Look.textFamily
                        font.pixelSize: 20
                        // The row's `Accessible.selected` already says it; the mark is not read.
                        Accessible.ignored: true
                    }

                    Text {
                        id: dial
                        anchors.right: parent.right
                        anchors.rightMargin: 10
                        anchors.verticalCenter: parent.verticalCenter
                        text: row.modelData.dial
                        color: Look.muted
                        font.family: Look.monoFamily
                        font.pointSize: Look.pt(12.5)
                    }

                    Text {
                        objectName: "countryName"
                        anchors.left: mark.right
                        anchors.leftMargin: 4
                        anchors.right: dial.left
                        anchors.rightMargin: 12
                        anchors.verticalCenter: parent.verticalCenter
                        text: row.modelData.name
                        elide: Text.ElideRight
                        wrapMode: Text.NoWrap
                        color: Look.text
                        font.family: Look.textFamily
                        font.weight: Font.Medium
                        font.pointSize: Look.pt(13.5)
                    }

                    MouseArea {
                        anchors.fill: parent
                        hoverEnabled: true
                        onEntered: list.currentIndex = row.index
                        onClicked: root.picked(row.modelData.iso)
                    }
                }
            }

            Text {
                objectName: "noMatchLine"
                width: parent.width
                height: Look.fieldHeight
                visible: root.noMatches
                verticalAlignment: Text.AlignVCenter
                horizontalAlignment: Text.AlignHCenter
                // docs/spec/screens.md §22 and the website's own line.
                text: qsTr("No country matches that.")
                color: Look.muted
                font.family: Look.textFamily
                font.pointSize: Look.pt(13.5)
            }
        }
    }
}
