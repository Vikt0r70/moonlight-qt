pragma Singleton

import QtQuick

// Every value of the new look (10-UI-SPEC.md, "Design system"). Screens and parts read them here.
QtObject {
    // The dark ink on a light or yellow ground. QML reads a value written after a name that starts
    // with `on` as a signal handler, so `onAccent` and `onPrimary` are aliases.
    property QtObject ink: QtObject {
        id: inks
        readonly property color dark: "#08090b"
    }

    // Surfaces
    readonly property color page: "#08090b"
    readonly property color bar: "#0c0e11"
    readonly property color raised1: "#111418"
    readonly property color raised2: "#171b20"
    readonly property color raised3: "#21262d"
    readonly property color card: "#0e0f12"
    readonly property color input: "#111215"

    // Text
    readonly property color text: "#e9ebee"
    readonly property color strong: "#ffffff"
    readonly property color muted: "#9ba1ab"
    readonly property color faint: "#7f8590"

    // Signals
    readonly property color accent: "#e9d542"
    readonly property alias onAccent: inks.dark
    readonly property color good: "#3fcf64"
    readonly property color danger: "#ea4f4f"
    readonly property color info: "#40d0d3"

    // Buttons
    readonly property color primary: "#e9ebee"
    readonly property color primaryHover: "#ffffff"
    readonly property alias onPrimary: inks.dark
    readonly property color closeHover: "#c42b1c"

    // The TV wall's panel
    readonly property color wallPanel: "#020203"

    // Lines, as white over whatever lies below
    readonly property color hair: Qt.rgba(1, 1, 1, 0.08)
    readonly property color line: Qt.rgba(1, 1, 1, 0.09)
    readonly property color lineStrong: Qt.rgba(1, 1, 1, 0.22)
    readonly property color outline: Qt.rgba(1, 1, 1, 0.36)
    readonly property color quietLine: Qt.rgba(1, 1, 1, 0.12)

    // Tints of `danger`
    readonly property color dangerFill: Qt.rgba(danger.r, danger.g, danger.b, 0.08)
    readonly property color dangerLine: Qt.rgba(danger.r, danger.g, danger.b, 0.28)
    readonly property color dangerTint: Qt.rgba(danger.r, danger.g, danger.b, 0.14)
    readonly property color dangerBorder: Qt.rgba(danger.r, danger.g, danger.b, 0.40)

    // Behind a dialog
    readonly property color backdrop: Qt.rgba(4 / 255, 5 / 255, 7 / 255, 0.78)

    // Radii
    readonly property int radiusCard: 12
    readonly property int radiusPanel: 16
    readonly property int radiusControl: 8
    readonly property int radiusBadge: 6
    readonly property int radiusMenu: 10
    readonly property int radiusSmall: 7
    readonly property int radiusFigure: 10

    // Sizes
    readonly property int titleBarHeight: 34
    readonly property int headerHeight: 64
    readonly property int buttonHeight: 44
    readonly property int buttonLarge: 50
    readonly property int buttonSmall: 36
    readonly property int fieldHeight: 44
    readonly property int pillHeight: 34
    readonly property int selectHeight: 34
    readonly property int sidePadding: 28
    readonly property int dialogWidth: 420

    // Movement, in milliseconds
    readonly property int fast: 140
    readonly property int toastMove: 200
    readonly property int toastStay: 2400
    readonly property int pulse: 220
    readonly property int shimmer: 1400
    readonly property int breathe: 2000
    readonly property int spin: 700

    // The families. LookFonts::apply() replaces them once the font files are loaded.
    property string titleFamily: "Segoe UI"
    property string textFamily: "Segoe UI"
    property string monoFamily: "Consolas"

    // The prototype's sizes are CSS pixels; QML's pointSize is three quarters of that.
    function pt(px) {
        return px * 0.75
    }
}
