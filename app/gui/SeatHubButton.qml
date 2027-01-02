import QtQuick
import QtQuick.Controls
import SeatHub.Tokens 1.0

// The one action control in the SeatHub shell (10-UI-SPEC.md, "Buttons").
//
//   * `primary`     - the single filled action on a view.
//   * `ghost`       - an outlined action.
//   * `destructive` - a red tint that turns solid red under the pointer.
//   * `quiet`       - text only.
//   * `cancel`      - muted text with a hair line, for closing without doing anything.
//
// `Button` and not a bespoke Item: Qt Quick Controls supplies the tab chain, Space/Enter activation,
// the Accessible role and the pressed/hovered states, and `tst_update_feed`'s "exactly one button,
// labelled Update" assertion keeps holding because this is a QQuickButton.
Button {
    id: root

    /// "primary" | "ghost" | "destructive" | "quiet" | "cancel"
    property string variant: "primary"

    /// "normal" | "large" | "small"
    property string size: "normal"

    /// A loading button keeps its width and shows a turning ring beside its label.
    property bool busy: false

    /// False stops the ring turning, for a customer who has turned animations off.
    property bool animate: true

    /// A trailing glyph after the label, for a control that leaves the app (the website links carry
    /// the external-link arrow). Decoration only: the accessible name stays the label.
    property string glyph: ""

    readonly property bool isGhost: root.variant === "ghost"
    readonly property bool isDestructive: root.variant === "destructive"
    readonly property bool isPrimary: root.variant === "primary"
    readonly property bool isSmall: root.size === "small"

    readonly property color labelColor: {
        if (root.isPrimary)
            return Look.onPrimary
        if (root.isDestructive)
            return root.enabled && root.hovered ? Look.onPrimary : Look.danger
        if (root.variant === "cancel")
            return Look.muted
        return Look.text
    }

    implicitHeight: root.size === "large" ? Look.buttonLarge
                                          : (root.isSmall ? Look.buttonSmall : Look.buttonHeight)
    implicitWidth: contentItem.implicitWidth + leftPadding + rightPadding
    leftPadding: root.isSmall ? 14 : 20
    rightPadding: root.isSmall ? 14 : 20
    topPadding: 0
    bottomPadding: 0

    opacity: root.enabled ? 1.0 : 0.45
    transform: Translate { y: root.down ? 1 : 0 }

    activeFocusOnTab: true

    Accessible.role: Accessible.Button
    Accessible.name: root.text

    contentItem: Item {
        // The ring is not part of the width: a busy button stays as wide as it was.
        implicitWidth: label.implicitWidth
                       + (trailing.visible ? trailing.implicitWidth + row.spacing : 0)
        implicitHeight: label.implicitHeight

        Row {
            id: row
            anchors.centerIn: parent
            spacing: 8

            Item {
                objectName: "buttonRing"
                visible: root.busy
                width: 15
                height: 15
                anchors.verticalCenter: parent.verticalCenter

                Canvas {
                    id: ring
                    anchors.fill: parent
                    property color stroke: root.labelColor
                    onStrokeChanged: requestPaint()
                    onPaint: {
                        var context = getContext("2d")
                        context.reset()
                        context.lineWidth = 2
                        context.globalAlpha = 0.25
                        context.strokeStyle = ring.stroke
                        context.beginPath()
                        context.arc(width / 2, height / 2, width / 2 - 1, 0, Math.PI * 2)
                        context.stroke()
                        context.globalAlpha = 1
                        context.beginPath()
                        context.arc(width / 2, height / 2, width / 2 - 1, -Math.PI * 0.75,
                                    -Math.PI * 0.25)
                        context.stroke()
                    }
                    RotationAnimator on rotation {
                        from: 0
                        to: 360
                        duration: Look.spin
                        loops: Animation.Infinite
                        running: root.busy && root.animate
                    }
                }
            }

            Text {
                id: label
                objectName: "buttonLabel"
                text: root.text
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                wrapMode: Text.NoWrap
                elide: Text.ElideRight
                color: root.labelColor
                font.family: Look.textFamily
                font.weight: Font.Bold
                font.pointSize: Look.pt(root.size === "large" ? 15.5 : (root.isSmall ? 13 : 14.5))
                anchors.verticalCenter: parent.verticalCenter
            }

            Text {
                id: trailing
                objectName: "buttonGlyph"
                visible: root.glyph.length > 0
                text: root.glyph
                color: Look.muted
                font.family: Look.textFamily
                font.pixelSize: 20
                anchors.verticalCenter: parent.verticalCenter
            }
        }
    }

    background: Rectangle {
        radius: Look.radiusControl
        border.width: 1
        border.color: {
            if (root.isGhost)
                return root.enabled && root.hovered ? Qt.rgba(1, 1, 1, 0.34) : Look.lineStrong
            if (root.isDestructive)
                return root.enabled && root.hovered ? Look.danger : Look.dangerBorder
            if (root.variant === "cancel")
                return Look.hair
            return "transparent"
        }
        color: {
            const over = root.enabled && root.hovered
            if (root.isPrimary)
                return over ? Look.primaryHover : Look.primary
            if (root.isDestructive)
                return over ? Look.danger : Look.dangerTint
            return over ? Look.raised3 : "transparent"
        }
        Behavior on color {
            ColorAnimation { duration: root.animate ? Look.fast : 0 }
        }

        // The focus ring: 2 wide, 2 outside the button, for keyboard focus only.
        Rectangle {
            objectName: "focusRing"
            anchors.fill: parent
            anchors.margins: -4
            visible: root.visualFocus
            color: "transparent"
            radius: Look.radiusControl + 4
            border.width: 2
            border.color: Look.accent
        }
    }
}
