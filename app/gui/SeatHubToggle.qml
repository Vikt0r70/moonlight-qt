import QtQuick
import QtQuick.Controls
import SeatHub.Tokens 1.0

// A labelled on/off setting row of the Settings page, drawn as a switch (10-UI-SPEC.md S11).
//
// The row reads and writes through `SettingsBridge`, which is the only object allowed to touch
// `StreamingPreferences`; this file never stores a value of its own beyond the copy it displays.
Item {
    id: root

    /// The SettingsBridge exposed by `SeatHubClient.settings`.
    property var bridge: null
    /// The `[streamsettings]` key this row is the control for.
    property string settingKey: ""
    property string title: ""
    property string description: ""
    /// A hair line above the row (every row of a card but its first).
    property bool divider: false

    /// The persisted value, mirrored here so the row has something to render while a write is
    /// refused (during a stream the whole page is read-only).
    property bool value: false
    /// D-14: the SeatHub sentence shown when the engine could not honour the saved value.
    property string warning: ""

    signal edited(bool value)

    // The 38x22 switch itself, drawn over a check box. The page's own switches use it too.
    component Track: Rectangle {
        id: track
        property bool on: false
        property bool focused: false
        width: 38
        height: 22
        radius: 11
        color: track.on ? Look.primary : Look.raised3
        border.width: 1
        border.color: track.on ? Look.primary : Look.lineStrong

        Rectangle {
            x: track.on ? 19 : 3
            y: 3
            width: 16
            height: 16
            radius: 8
            color: track.on ? Look.onPrimary : Look.muted
        }
        Rectangle {
            anchors.fill: parent
            anchors.margins: -3
            radius: 14
            visible: track.focused
            color: "transparent"
            border.width: 2
            border.color: Look.accent
        }
    }

    width: parent ? parent.width : 0
    implicitHeight: column.implicitHeight

    function refresh() {
        if (!bridge || settingKey.length === 0)
            return
        value = bridge.getValue(settingKey) === true
        warning = bridge.negotiationWarning(settingKey)
    }

    Component.onCompleted: refresh()

    Connections {
        target: root.bridge

        function onValueChanged(key) {
            if (key === root.settingKey)
                root.refresh()
        }

        function onNegotiationChanged() {
            root.refresh()
        }

        function onSessionOverridesChanged() {
            root.refresh()
        }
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
            implicitHeight: Math.max(labels.implicitHeight, toggle.height) + 28

            Column {
                id: labels
                anchors.left: parent.left
                anchors.leftMargin: 18
                anchors.right: toggle.left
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

            CheckBox {
                id: toggle
                anchors.right: parent.right
                anchors.rightMargin: 18
                anchors.verticalCenter: parent.verticalCenter
                width: 38
                height: 22
                padding: 0
                opacity: enabled ? 1 : 0.4
                enabled: root.bridge ? root.bridge.writable : false
                checked: root.value
                indicator: Track {
                    on: toggle.checked
                    focused: toggle.visualFocus
                }

                onToggled: {
                    if (!root.bridge || !root.bridge.writable)
                        return
                    if (root.bridge.setValue(root.settingKey, checked))
                        root.edited(checked)
                    else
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
