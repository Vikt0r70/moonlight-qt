import QtQuick
import QtQuick.Controls
import SeatHub.Tokens 1.0

// A setting row of the Settings page with a dropdown at its right (10-UI-SPEC.md S11).
//
// The options come from the bridge's catalogue rather than being re-typed in QML, so a dropdown
// can never offer a value the setting does not accept. Where a word on screen differs from the
// stored value, or the list has headings, `optionRows` carries both. The dropdown's own text
// elides, which is what keeps the longest codec and decoder names inside the page at the 960px
// minimum window width (UI-SPEC E9).
Item {
    id: root

    property var bridge: null
    property string settingKey: ""
    property string title: ""
    property string description: ""
    /// Overrides the bridge's option list when the control is a SeatHub aggregate rather than
    /// a single stored key (resolution presets are derived from `width` + `height`).
    property var optionsOverride: null
    /// `{ value, label, group }` per option; wins over `optionsOverride`.
    property var optionRows: null
    /// A function returning the value to display. Used by the aggregate controls; when null the
    /// value is read straight from `settingKey`.
    property var valueProvider: null
    /// The key whose refusal by a picture this row names.
    property string warningKey: settingKey
    /// A hair line above the row (every row of a card but its first).
    property bool divider: false

    property string value: ""
    property string warning: ""

    signal edited(string value)

    width: parent ? parent.width : 0
    implicitHeight: column.implicitHeight

    function currentOptions() {
        if (optionRows !== null)
            return optionRows.map(function(row) { return row.value })
        if (optionsOverride !== null)
            return optionsOverride
        return bridge && settingKey.length > 0 ? bridge.enumOptions(settingKey) : []
    }

    function currentLabels() {
        if (optionRows !== null)
            return optionRows.map(function(row) { return row.label })
        return currentOptions()
    }

    // The group's heading, for the first option of each group only.
    function headingAt(position) {
        if (optionRows === null || !optionRows[position] || !optionRows[position].group)
            return ""
        var group = optionRows[position].group
        return position === 0 || optionRows[position - 1].group !== group ? group : ""
    }

    function focusControl() {
        dropdown.forceActiveFocus()
    }

    function refresh() {
        if (!bridge)
            return
        value = valueProvider !== null ? String(valueProvider())
                                       : (settingKey.length > 0 ? String(bridge.getValue(settingKey)) : "")
        warning = warningKey.length > 0 ? bridge.negotiationWarning(warningKey) : ""
        dropdown.currentIndex = Math.max(0, currentOptions().indexOf(value))
    }

    Component.onCompleted: refresh()

    Connections {
        target: root.bridge

        function onValueChanged(key) {
            if (root.settingKey.length === 0 || key === root.settingKey || key === "width" || key === "height")
                root.refresh()
        }

        function onNegotiationChanged() {
            root.refresh()
        }

        function onSessionOverridesChanged() {
            root.refresh()
        }
    }

    FontMetrics {
        id: metrics
        font: dropdown.font
    }

    Rectangle {
        visible: root.divider
        width: parent.width
        height: 1
        color: Look.hair
    }

    Column {
        id: column
        width: parent.width
        bottomPadding: root.warning.length > 0 ? 14 : 0

        Item {
            width: parent.width
            implicitHeight: Math.max(labels.implicitHeight, dropdown.height) + 28

            Column {
                id: labels
                anchors.left: parent.left
                anchors.leftMargin: 18
                anchors.right: dropdown.left
                anchors.rightMargin: 16
                anchors.verticalCenter: parent.verticalCenter
                spacing: 2

                Text {
                    text: root.title
                    width: parent.width
                    wrapMode: Text.Wrap
                    color: Look.text
                    font.family: Look.textFamily
                    font.weight: Font.Medium
                    font.pointSize: Look.pt(13.5)
                }

                Text {
                    text: root.description
                    visible: text.length > 0
                    width: parent.width
                    wrapMode: Text.Wrap
                    color: Look.faint
                    font.family: Look.textFamily
                    font.pointSize: Look.pt(12)
                }
            }

            ComboBox {
                id: dropdown

                readonly property real widestLabel: {
                    var labelList = root.currentLabels()
                    var widest = 0
                    for (var i = 0; i < labelList.length; i++)
                        widest = Math.max(widest, metrics.advanceWidth(String(labelList[i])))
                    return widest
                }

                anchors.right: parent.right
                anchors.rightMargin: 18
                anchors.verticalCenter: parent.verticalCenter
                // At least 150 wide, and no wider than leaves the row's name its room.
                width: Math.min(300, Math.max(150, Math.ceil(widestLabel) + 42))
                height: Look.selectHeight
                leftPadding: 0
                rightPadding: 0
                opacity: enabled ? 1 : 0.45
                enabled: root.bridge ? root.bridge.writable : false
                model: root.currentLabels()
                onModelChanged: currentIndex = Math.max(0, root.currentOptions().indexOf(root.value))
                Accessible.name: root.title
                font.family: Look.textFamily
                font.pointSize: Look.pt(13)

                background: Rectangle {
                    radius: Look.radiusSmall
                    color: Look.input
                    border.color: dropdown.activeFocus ? Look.accent : Look.quietLine
                    border.width: 1
                }

                contentItem: Text {
                    leftPadding: 11
                    rightPadding: 28
                    text: dropdown.displayText
                    elide: Text.ElideRight
                    verticalAlignment: Text.AlignVCenter
                    color: Look.strong
                    font: dropdown.font
                }

                indicator: Text {
                    x: dropdown.width - width - 10
                    y: (dropdown.height - height) / 2
                    text: "\u25BE"
                    color: Look.muted
                    font.family: Look.textFamily
                    font.pointSize: Look.pt(11)
                    Accessible.ignored: true
                }

                // E9: the closed control elides, and so must the popup - the longest codec and
                // decoder names must not widen the page at the 960px minimum window width.
                popup.width: dropdown.width
                // BUG (combobox-popup-collapsed): the unqualified `contentItem` here resolved to
                // the ComboBox's OWN one-line display Text, not the popup's ListView, collapsing
                // every opened dropdown to a one-line band. Keep it qualified.
                popup.height: Math.min(popup.contentItem.implicitHeight
                                       + popup.topPadding + popup.bottomPadding, 320)
                popup.background: Rectangle {
                    radius: Look.radiusSmall
                    color: Look.input
                    border.color: Look.line
                    border.width: 1
                }

                delegate: ItemDelegate {
                    id: optionDelegate
                    readonly property string heading: root.headingAt(index)
                    readonly property int headingHeight: heading.length > 0 ? 24 : 0

                    width: dropdown.width
                    text: modelData
                    font: dropdown.font
                    highlighted: dropdown.highlightedIndex === index

                    contentItem: Text {
                        topPadding: optionDelegate.headingHeight
                        text: optionDelegate.text
                        elide: Text.ElideRight
                        verticalAlignment: Text.AlignVCenter
                        color: Look.text
                        font: dropdown.font

                        // The heading is part of its group's first row, so the arrow keys never
                        // stop on it; a click on it chooses nothing.
                        Text {
                            visible: optionDelegate.heading.length > 0
                            width: parent.width
                            text: optionDelegate.heading
                            elide: Text.ElideRight
                            color: Look.faint
                            font.family: Look.textFamily
                            font.pointSize: Look.pt(12)
                        }
                        MouseArea {
                            width: parent.width
                            height: optionDelegate.headingHeight
                            enabled: height > 0
                        }
                    }

                    background: Item {
                        Rectangle {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            height: parent.height - optionDelegate.headingHeight
                            color: optionDelegate.highlighted ? Look.raised3 : "transparent"
                        }
                    }
                }

                onActivated: {
                    if (!root.bridge || !root.bridge.writable)
                        return
                    var picked = String(root.currentOptions()[currentIndex])
                    if (root.settingKey.length > 0)
                        root.bridge.setValue(root.settingKey, picked)
                    root.edited(picked)
                    root.refresh()
                }
            }
        }

        NoticeStrip {
            x: 18
            width: parent.width - 36
            visible: root.warning.length > 0
            warn: true
            text: root.warning
        }
    }
}
