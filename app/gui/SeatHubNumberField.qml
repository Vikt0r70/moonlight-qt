import QtQuick
import QtQuick.Controls
import SeatHub.Tokens 1.0

// A numeric setting row of the Settings page (10-UI-SPEC.md S11).
//
// The bounds are the ones the value genuinely has - upstream's parser ranges are not re-typed
// here, and no new bound is invented, so a value this control refuses is a value the engine
// would refuse too (or one that makes no sense at all, like a negative packet size).
Item {
    id: root

    property var bridge: null
    property string settingKey: ""
    property string title: ""
    property string description: ""

    property int minimum: 0
    property int maximum: 2147483647
    property string suffix: ""
    /// See `SeatHubSelect.valueProvider`.
    property var valueProvider: null
    /// A function returning this field's own bound, re-read on `refresh()`. Used when the bound
    /// itself depends on another setting (the bitrate ceiling widens while "Unlock bitrate
    /// limit" is on, D-26) - `maximum` alone would not react to that other key's own writes.
    property var maximumProvider: null
    /// Extra keys, besides `settingKey`, whose `valueChanged` should also trigger a refresh -
    /// the key `maximumProvider` reads, when it is not this field's own.
    property var refreshTriggerKeys: []
    /// Only the field, for a row that holds two of them.
    property bool compact: false
    /// A hair line above the row (every row of a card but its first).
    property bool divider: false

    property int value: 0
    property string warning: ""

    signal edited(int value)

    width: compact ? 92 : (parent ? parent.width : 0)
    implicitHeight: column.implicitHeight

    function refresh() {
        if (!bridge)
            return
        if (maximumProvider !== null)
            maximum = maximumProvider()
        value = valueProvider !== null ? parseInt(valueProvider(), 10)
                                       : (settingKey.length > 0 ? parseInt(bridge.getValue(settingKey), 10) : 0)
        if (isNaN(value))
            value = root.minimum
        field.text = String(value)
        warning = settingKey.length > 0 ? bridge.negotiationWarning(settingKey) : ""
    }

    Component.onCompleted: refresh()

    Connections {
        target: root.bridge

        function onValueChanged(key) {
            if (key === root.settingKey || root.refreshTriggerKeys.indexOf(key) >= 0)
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
        visible: root.divider && !root.compact
        width: parent.width
        height: 1
        color: Look.hair
    }

    Column {
        id: column
        width: parent.width
        bottomPadding: strip.shown ? 14 : 0

        Item {
            width: parent.width
            implicitHeight: root.compact ? field.height : Math.max(labels.implicitHeight, field.height) + 28

            Column {
                id: labels
                visible: !root.compact
                anchors.left: parent.left
                anchors.leftMargin: 18
                anchors.right: field.left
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

            TextField {
                id: field
                anchors.right: suffixLabel.visible ? suffixLabel.left : parent.right
                anchors.rightMargin: suffixLabel.visible ? 8 : (root.compact ? 0 : 18)
                anchors.verticalCenter: parent.verticalCenter
                width: 92
                height: Look.selectHeight
                opacity: enabled ? 1 : 0.45
                enabled: root.bridge ? root.bridge.writable : false
                inputMethodHints: Qt.ImhDigitsOnly
                selectByMouse: true
                color: Look.strong
                font.family: Look.monoFamily
                font.pointSize: Look.pt(13)
                font.kerning: false
                font.features: { "tnum": 1 }
                leftPadding: 10
                rightPadding: 10
                verticalAlignment: TextInput.AlignVCenter
                Accessible.name: root.title
                background: Rectangle {
                    radius: Look.radiusSmall
                    color: Look.input
                    border.color: field.activeFocus ? Look.accent : Look.quietLine
                    border.width: 1
                }

                validator: IntValidator {
                    bottom: root.minimum
                    top: root.maximum
                }

                onEditingFinished: {
                    if (!root.bridge || !root.bridge.writable)
                        return
                    var parsed = parseInt(text, 10)
                    if (isNaN(parsed) || parsed < root.minimum || parsed > root.maximum) {
                        root.refresh()
                        return
                    }
                    if (root.settingKey.length > 0 && root.bridge.setValue(root.settingKey, parsed))
                        root.edited(parsed)
                    root.refresh()
                }
            }

            Text {
                id: suffixLabel
                visible: !root.compact && root.suffix.length > 0
                anchors.right: parent.right
                anchors.rightMargin: 18
                anchors.verticalCenter: parent.verticalCenter
                text: root.suffix
                color: Look.faint
                font.family: Look.monoFamily
                font.pointSize: Look.pt(12)
            }
        }

        NoticeStrip {
            id: strip
            readonly property bool shown: !root.compact && root.warning.length > 0
            x: 18
            width: parent.width - 36
            visible: shown
            warn: true
            text: root.warning
        }
    }
}
