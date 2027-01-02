import QtQuick
import QtQuick.Controls
import SeatHub.Tokens 1.0
import ReportingConsent 1.0

// The Settings page (10-UI-SPEC.md S11): Moonlight 6.1.0's own rows in cards, two columns.
//
// A row D-25 removes is not rendered at all here - not disabled, not hidden behind a disclosure -
// and `settings-audit.md` carries every removal with its reason for the owner's sign-off (D-47).
//
// What this page deliberately is not:
//   * Not a second preference store. Every read and every write goes through
//     `SeatHubClient.settings` -> `SettingsBridge` -> upstream `StreamingPreferences` (D-12).
//   * Not editable during a session. `SettingsBridge.writable` is false while a stream runs, so
//     the rows disable themselves and show one banner instead of silently dropping a change
//     (Pitfall 6). Changes apply to the next stream (D-13).
//   * Not a place where a saved value is rewritten because the host disagreed with it. The
//     fallback the engine reports appears under the row as text, and the saved value stays
//     exactly as saved (D-14).
Item {
    id: page

    /// The SeatHubClient facade. The only object this page may talk to (D-35).
    property var client

    readonly property var prefs: client ? client.settings : null
    readonly property bool writable: prefs ? prefs.writable : false

    // Each row names its control for assistive technology (`ui.md` §9: programmatic labels). A row is
    // the row's own title as a named group around its switch, dropdown or number field, so the
    // control a screen reader lands on is announced under the setting it changes and not as a
    // bare check box, a bare current value or an unlabelled number.
    component NamedToggle: SeatHubToggle {
        Accessible.role: Accessible.Grouping
        Accessible.name: title
    }
    component NamedSelect: SeatHubSelect {
        Accessible.role: Accessible.Grouping
        Accessible.name: title
    }
    component NamedNumberField: SeatHubNumberField {
        Accessible.role: Accessible.Grouping
        Accessible.name: title
    }

    // A titled card of rows.
    component Card: Rectangle {
        id: card
        property string title: ""
        default property alias rows: cardRows.data

        width: parent ? parent.width : 0
        implicitHeight: cardColumn.implicitHeight
        radius: Look.radiusCard
        color: Look.card
        border.width: 1
        border.color: Look.hair

        Column {
            id: cardColumn
            width: parent.width

            Item {
                width: parent.width
                implicitHeight: cardTitle.implicitHeight + 26

                Text {
                    id: cardTitle
                    x: 18
                    width: parent.width - 36
                    anchors.verticalCenter: parent.verticalCenter
                    text: card.title
                    wrapMode: Text.Wrap
                    color: Look.strong
                    font.family: Look.titleFamily
                    font.weight: Font.Bold
                    font.pointSize: Look.pt(14)
                }
                Rectangle {
                    anchors.bottom: parent.bottom
                    width: parent.width
                    height: 1
                    color: Look.hair
                }
            }

            Column {
                id: cardRows
                width: parent.width
            }
        }
    }

    // A line about the row above it.
    component RowStrip: Item {
        id: rowStrip
        property alias text: strip.text
        property alias warn: strip.warn

        width: parent ? parent.width : 0
        implicitHeight: strip.implicitHeight + 14

        NoticeStrip {
            id: strip
            x: 18
            width: rowStrip.width - 36
            warn: true
        }
    }

    // The switch of a row that is not one stored key.
    component PageSwitch: CheckBox {
        id: pageSwitch
        width: 38
        height: 22
        padding: 0
        opacity: enabled ? 1 : 0.4
        indicator: SeatHubToggle.Track {
            on: pageSwitch.checked
            focused: pageSwitch.visualFocus
        }
    }

    // The custom width/height fields are the "Custom" state of the Resolution control (`width` +
    // `height`), so they appear when the pair is not a listed size OR when the user has explicitly
    // asked for Custom from the dropdown (see requestedCustomResolution).
    property bool customResolution: false
    // Same pattern for Frame rate.
    property bool customFrameRate: false

    // "Custom" is a state of the stored pair, not a value the bridge can store (settings_bridge.cpp:
    // setResolutionPreset("Custom") writes no size). So a user who picks "Custom" while the stored
    // values still match a listed size would otherwise never see the fields. These flags carry the
    // user's REQUEST as transient UI state: set true when "Custom" is picked, false when a listed
    // value is picked. They deliberately do NOT persist across page reconstruction.
    property bool requestedCustomResolution: false
    property bool requestedCustomFrameRate: false

    // ADR-0042 / D-49: one switch (off = never) plus a dropdown reachable only when it is on. The
    // stored value is a single key, `capturesyskeys`.
    property bool captureChecked: false
    property string captureWhen: "fullscreen"

    // What the bridge answers for the present choices. It has no change signal of its own for
    // these, so they are read again after every change.
    property var sizeRows: []
    property var rateChoices: []
    property var modeNotice: ({})
    property string rateNote: ""

    function refreshDerived() {
        if (!prefs)
            return
        sizeRows = prefs.resolutionOptions()
        rateChoices = prefs.frameRatePresets()
        modeNotice = prefs.modeNotice()
        rateNote = prefs.rateNote()
        // A genuinely-custom stored pair, or an explicit request, keeps the fields open.
        customResolution = requestedCustomResolution || prefs.resolutionPreset() === "Custom"
        customFrameRate = requestedCustomFrameRate || prefs.frameRatePreset() === "Custom"
        var mode = String(prefs.captureSysKeysMode())
        captureChecked = mode !== "never"
        captureWhen = captureChecked ? mode : "fullscreen"
        // After the properties above, which the rows' own values are read from.
        resolutionSelect.refresh()
        frameRateSelect.refresh()
        captureWhenSelect.refresh()
    }

    function valueRows(pairs) {
        return pairs.map(function(pair) { return { "value": pair[0], "label": pair[1], "group": "" } })
    }

    onPrefsChanged: refreshDerived()
    Component.onCompleted: {
        refreshDerived()
        // The page opens on its first control.
        Qt.callLater(resolutionSelect.focusControl)
    }

    Connections {
        target: page.prefs

        function onValueChanged(key) {
            page.refreshDerived()
        }

        function onWritableChanged() {
            page.refreshDerived()
        }

        function onSessionOverridesChanged() {
            page.refreshDerived()
        }
    }

    // ------------------------------------------------------------------------------------ body
    // Declared before the header so the tab key walks the two columns first and `Back` last.
    Flickable {
        id: flick
        anchors.top: header.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        contentWidth: width
        contentHeight: Math.max(leftColumn.implicitHeight, rightColumn.implicitHeight) + 20 + 32
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        ScrollBar.vertical: ScrollBar {}

        Row {
            id: columns
            x: Look.sidePadding
            y: 20
            width: flick.width - 2 * Look.sidePadding
            spacing: 24

            // =================================================================== column 1
            Column {
                id: leftColumn
                width: (columns.width - columns.spacing) / 2
                spacing: 20

                Card {
                    title: page.prefs ? page.prefs.groupTitle("basic") : qsTr("Basic Settings")

                    NamedSelect {
                        id: resolutionSelect
                        bridge: page.prefs
                        title: qsTr("Resolution")
                        warningKey: "width"
                        optionRows: page.sizeRows
                        // Display "Custom" whenever the fields are open (requested or derived),
                        // so the dropdown never snaps back to a size while a custom value is
                        // being entered.
                        valueProvider: function() { return page.customResolution ? "Custom" : (page.prefs ? page.prefs.resolutionPreset() : "") }
                        onEdited: function(value) {
                            // Record the request BEFORE the bridge write: a listed value's write
                            // emits valueChanged synchronously, and refreshDerived() must already
                            // see the cleared flag. The trailing refreshDerived() covers "Custom",
                            // which may store nothing and emit no signal.
                            page.requestedCustomResolution = (value === "Custom")
                            page.prefs.setResolutionPreset(value)
                            page.refreshDerived()
                        }
                    }

                    Item {
                        width: parent.width
                        implicitHeight: 62
                        visible: page.customResolution

                        Rectangle {
                            width: parent.width
                            height: 1
                            color: Look.hair
                        }
                        Text {
                            anchors.left: parent.left
                            anchors.leftMargin: 18
                            anchors.right: sizeFields.left
                            anchors.rightMargin: 16
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("Custom width / height")
                            wrapMode: Text.Wrap
                            color: Look.text
                            font.family: Look.textFamily
                            font.weight: Font.Medium
                            font.pointSize: Look.pt(13.5)
                        }
                        Row {
                            id: sizeFields
                            anchors.right: parent.right
                            anchors.rightMargin: 18
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 8

                            NamedNumberField {
                                settingKey: "width"
                                bridge: page.prefs
                                compact: true
                                title: qsTr("Custom width")
                                minimum: 1
                                maximum: 7680
                            }
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: "\u00D7"
                                color: Look.faint
                                font.family: Look.textFamily
                                font.pointSize: Look.pt(13)
                            }
                            NamedNumberField {
                                settingKey: "height"
                                bridge: page.prefs
                                compact: true
                                title: qsTr("Custom height")
                                minimum: 1
                                maximum: 4320
                            }
                        }
                    }

                    // Under the custom fields when they show, else under Resolution.
                    RowStrip {
                        visible: page.modeNotice.key === "width"
                        text: visible ? page.modeNotice.text : ""
                    }

                    NamedSelect {
                        id: frameRateSelect
                        divider: true
                        title: qsTr("Frame rate")
                        bridge: page.prefs
                        warningKey: "fps"
                        optionsOverride: page.rateChoices
                        valueProvider: function() { return page.customFrameRate ? "Custom" : (page.prefs ? page.prefs.frameRatePreset() : "") }
                        onEdited: function(value) {
                            page.requestedCustomFrameRate = (value === "Custom")
                            page.prefs.setFrameRatePreset(value)
                            page.refreshDerived()
                        }
                    }

                    NamedNumberField {
                        divider: true
                        settingKey: "fps"
                        bridge: page.prefs
                        visible: page.customFrameRate
                        title: qsTr("Custom frame rate")
                        suffix: qsTr("fps")
                        minimum: 60
                        maximum: 480
                    }

                    RowStrip {
                        visible: page.modeNotice.key === "fps"
                        text: visible ? page.modeNotice.text : ""
                    }

                    RowStrip {
                        warn: false
                        visible: page.rateNote.length > 0
                        text: page.rateNote
                    }

                    Rectangle {
                        width: parent.width
                        height: 1
                        color: Look.hair
                    }

                    Column {
                        id: bitrateColumn
                        property string title: qsTr("Video bitrate")
                        width: parent.width
                        leftPadding: 18
                        rightPadding: 18
                        topPadding: 14
                        bottomPadding: 14
                        spacing: 10

                        // The value is the SAVED bitrate, so a saved value above a lowered
                        // ceiling is shown as it is stored.
                        Item {
                            width: bitrateColumn.width - 36
                            implicitHeight: Math.max(bitrateTitle.implicitHeight, bitrateValue.implicitHeight)

                            Text {
                                id: bitrateTitle
                                objectName: "bitrateTitle"
                                anchors.left: parent.left
                                anchors.right: bitrateValue.left
                                anchors.rightMargin: 16
                                text: qsTr("Video bitrate:")
                                color: Look.text
                                font.family: Look.textFamily
                                font.weight: Font.Medium
                                font.pointSize: Look.pt(13.5)
                            }
                            Text {
                                id: bitrateValue
                                objectName: "bitrateValue"
                                anchors.right: parent.right
                                text: qsTr("%1 Mbps").arg(bitrateSlider.savedKbps / 1000.0)
                                color: Look.strong
                                font.family: Look.monoFamily
                                font.pointSize: Look.pt(13)
                            }
                        }

                        Slider {
                            id: bitrateSlider
                            objectName: "bitrateSlider"
                            Accessible.name: qsTr("Video bitrate")
                            width: bitrateColumn.width - 36
                            // `bitrateMaximum()` is a plain method with no change signal, so the
                            // ceiling is held in a property that the Unlock change refreshes.
                            property int ceilingKbps: page.prefs ? page.prefs.bitrateMaximum() : 150000
                            property int savedKbps: page.prefs ? page.prefs.getSavedValue("bitrate") : 20000
                            from: 500
                            to: ceilingKbps
                            stepSize: 500
                            snapMode: Slider.SnapOnRelease
                            opacity: enabled ? 1 : 0.45
                            enabled: page.prefs ? page.prefs.writable : true

                            value: page.prefs ? page.prefs.getSavedValue("bitrate") : 20000

                            background: Rectangle {
                                x: bitrateSlider.leftPadding
                                y: bitrateSlider.topPadding + (bitrateSlider.availableHeight - height) / 2
                                width: bitrateSlider.availableWidth
                                height: 4
                                radius: 2
                                color: Look.raised3

                                Rectangle {
                                    width: bitrateSlider.visualPosition * parent.width
                                    height: parent.height
                                    radius: 2
                                    color: Look.text
                                }
                            }
                            handle: Rectangle {
                                x: bitrateSlider.leftPadding
                                   + bitrateSlider.visualPosition * (bitrateSlider.availableWidth - width)
                                y: bitrateSlider.topPadding + (bitrateSlider.availableHeight - height) / 2
                                implicitWidth: 16
                                implicitHeight: 16
                                radius: 8
                                color: Look.text
                                border.width: bitrateSlider.visualFocus ? 2 : 0
                                border.color: Look.accent
                            }

                            onMoved: {
                                if (page.prefs) {
                                    page.prefs.setValue("bitrate", Math.round(value))
                                }
                            }

                            Keys.onPressed: function(event) {
                                if (event.key === Qt.Key_PageUp || event.key === Qt.Key_PageDown) {
                                    event.accepted = true;
                                }
                            }

                            Connections {
                                target: page.prefs
                                function onValueChanged(key) {
                                    if (key === "bitrate" || key === "unlockbitrate") {
                                        // The ceiling first, so the value is never clamped by the old one.
                                        bitrateSlider.ceilingKbps = page.prefs.bitrateMaximum()
                                        bitrateSlider.savedKbps = page.prefs.getSavedValue("bitrate")
                                        bitrateSlider.value = bitrateSlider.savedKbps
                                    }
                                }
                            }
                        }
                    }

                    // One control over `windowmode` and its legacy predecessor `fullscreen`;
                    // upstream resolves the legacy key into `windowmode` on load.
                    NamedSelect {
                        divider: true
                        bridge: page.prefs
                        title: qsTr("Display mode")
                        optionRows: page.valueRows([["Fullscreen", qsTr("Full-screen")],
                                                    ["Borderless windowed", qsTr("Borderless windowed")],
                                                    ["Windowed", qsTr("Windowed")]])
                        valueProvider: function() { return page.prefs ? page.prefs.displayMode() : "" }
                        onEdited: function(value) { page.prefs.setDisplayMode(value) }
                    }

                    NamedToggle {
                        divider: true
                        settingKey: "vsync"
                        bridge: page.prefs
                        title: qsTr("V-Sync")
                        description: qsTr("Reduces tearing at the cost of slight latency.")
                    }

                    NamedToggle {
                        divider: true
                        settingKey: "framepacing"
                        bridge: page.prefs
                        title: qsTr("Frame pacing")
                        description: qsTr("Smooths frame delivery to match your display refresh.")
                    }
                }

                Card {
                    title: page.prefs ? page.prefs.groupTitle("audio") : qsTr("Audio Settings")

                    NamedSelect {
                        settingKey: "audiocfg"
                        bridge: page.prefs
                        title: qsTr("Audio configuration")
                    }

                    // D-25a: NOT removed. Stays visible with upstream's own default, checked (host
                    // muted) - a renter's game audio does not play out of the owner's speakers
                    // unless they untick it.
                    NamedToggle {
                        divider: true
                        settingKey: "hostaudio"
                        bridge: page.prefs
                        title: qsTr("Mute host PC speakers while streaming")
                    }

                    NamedToggle {
                        divider: true
                        settingKey: "muteonfocusloss"
                        bridge: page.prefs
                        title: qsTr("Mute audio stream when RentaPC is not the active window")
                    }
                }

                // "Quit app on host PC after ending stream" (D-25(c)), "Language" and "Discord Rich
                // Presence integration" (D-25(b)) are not rendered: each is forced on every load.
                Card {
                    title: qsTr("Host & UI Settings")

                    NamedToggle {
                        settingKey: "gameopts"
                        bridge: page.prefs
                        title: qsTr("Optimize game settings for streaming")
                    }

                    // One control over `uidisplaymode` and its legacy predecessor `startwindowed`.
                    NamedSelect {
                        divider: true
                        bridge: page.prefs
                        title: qsTr("GUI display mode")
                        optionRows: page.valueRows([["Windowed", qsTr("Windowed")],
                                                    ["Maximized", qsTr("Maximized")],
                                                    ["Fullscreen", qsTr("Full-screen")]])
                        valueProvider: function() { return page.prefs ? page.prefs.launchDisplayMode() : "" }
                        onEdited: function(value) { page.prefs.setLaunchDisplayMode(value) }
                    }

                    // OD-05: stays visible with upstream's own default.
                    NamedToggle {
                        divider: true
                        settingKey: "connwarnings"
                        bridge: page.prefs
                        title: qsTr("Show connection quality warnings")
                    }

                    NamedToggle {
                        divider: true
                        settingKey: "keepawake"
                        bridge: page.prefs
                        title: qsTr("Keep the display awake while streaming")
                    }
                }
            }

            // =================================================================== column 2
            Column {
                id: rightColumn
                width: (columns.width - columns.spacing) / 2
                spacing: 20

                Card {
                    title: page.prefs ? page.prefs.groupTitle("input") : qsTr("Input Settings")

                    // ADR-0042 / D-49: a switch (off = never) plus a dropdown offering only
                    // "In fullscreen only" and "Always". SeatHub's own default (on, in
                    // fullscreen) differs from upstream's (never).
                    Item {
                        width: parent.width
                        implicitHeight: Math.max(captureText.implicitHeight, captureToggle.height) + 28

                        Column {
                            id: captureText
                            anchors.left: parent.left
                            anchors.leftMargin: 18
                            anchors.right: captureToggle.left
                            anchors.rightMargin: 16
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 2

                            Text {
                                width: parent.width
                                wrapMode: Text.Wrap
                                text: qsTr("Capture system keyboard shortcuts")
                                color: Look.text
                                font.family: Look.textFamily
                                font.weight: Font.Medium
                                font.pointSize: Look.pt(13.5)
                            }
                            Text {
                                width: parent.width
                                wrapMode: Text.Wrap
                                text: qsTr("Sends Alt+Tab and Windows keys to the remote PC.")
                                color: Look.faint
                                font.family: Look.textFamily
                                font.pointSize: Look.pt(12)
                            }
                        }

                        PageSwitch {
                            id: captureToggle
                            anchors.right: parent.right
                            anchors.rightMargin: 18
                            anchors.verticalCenter: parent.verticalCenter
                            enabled: page.writable
                            checked: page.captureChecked
                            Accessible.name: qsTr("Capture system keyboard shortcuts")

                            onToggled: {
                                if (!page.prefs || !page.prefs.writable)
                                    return
                                if (checked)
                                    page.prefs.setCaptureSysKeysMode(page.captureWhen)
                                else
                                    page.prefs.setCaptureSysKeysMode("never")
                                page.refreshDerived()
                            }
                        }
                    }

                    NamedSelect {
                        id: captureWhenSelect
                        divider: true
                        visible: page.captureChecked
                        bridge: page.prefs
                        title: qsTr("Capture shortcuts when")
                        optionRows: page.valueRows([["fullscreen", qsTr("In fullscreen only")],
                                                    ["always", qsTr("Always")]])
                        valueProvider: function() { return page.captureWhen }
                        onEdited: function(value) {
                            page.prefs.setCaptureSysKeysMode(value)
                            page.refreshDerived()
                        }
                    }

                    // D-50: the consequence of "Always" is recorded, so it is also told.
                    RowStrip {
                        visible: page.captureChecked && page.captureWhen === "always"
                        text: qsTr("Sending Ctrl+Alt+Del to the host can bring up its secure desktop. The stream can't show that screen, so the session may end.")
                    }

                    NamedToggle {
                        divider: true
                        settingKey: "mouseacceleration"
                        bridge: page.prefs
                        title: qsTr("Optimize mouse for remote desktop instead of games")
                    }

                    NamedToggle {
                        divider: true
                        settingKey: "abstouchmode"
                        bridge: page.prefs
                        title: qsTr("Use touchscreen as a virtual trackpad")
                    }

                    NamedToggle {
                        divider: true
                        settingKey: "swapmousebuttons"
                        bridge: page.prefs
                        title: qsTr("Swap left and right mouse buttons")
                    }

                    NamedToggle {
                        divider: true
                        settingKey: "reversescroll"
                        bridge: page.prefs
                        title: qsTr("Reverse mouse scrolling direction")
                    }
                }

                Card {
                    title: page.prefs ? page.prefs.groupTitle("gamepad") : qsTr("Gamepad Settings")

                    NamedToggle {
                        settingKey: "swapfacebuttons"
                        bridge: page.prefs
                        title: qsTr("Swap A/B and X/Y gamepad buttons")
                    }

                    NamedToggle {
                        divider: true
                        settingKey: "multicontroller"
                        bridge: page.prefs
                        title: qsTr("Force gamepad #1 always connected")
                    }

                    NamedToggle {
                        divider: true
                        settingKey: "gamepadmouse"
                        bridge: page.prefs
                        title: qsTr("Enable mouse control with gamepads by holding the 'Start' button")
                    }

                    NamedToggle {
                        divider: true
                        settingKey: "backgroundgamepad"
                        bridge: page.prefs
                        title: qsTr("Process gamepad input when RentaPC is in the background")
                    }
                }

                // "Automatically find PCs on the local network" and "Automatically detect blocked
                // connections" (D-25(b)/(c)) are not rendered: both forced off on every load.
                Card {
                    title: page.prefs ? page.prefs.groupTitle("advanced") : qsTr("Advanced Settings")

                    NamedSelect {
                        settingKey: "videodec"
                        bridge: page.prefs
                        title: qsTr("Video decoder")
                        optionRows: page.valueRows([["Automatic (Recommended)", qsTr("Automatic (recommended)")],
                                                    ["Force hardware decoding", qsTr("Force hardware decoding")],
                                                    ["Force software decoding", qsTr("Force software decoding")]])
                    }

                    NamedSelect {
                        divider: true
                        settingKey: "videocfg"
                        bridge: page.prefs
                        title: qsTr("Video codec")
                        optionRows: page.valueRows([["Automatic (Recommended)", qsTr("Automatic")],
                                                    ["H.264", "H.264"],
                                                    ["HEVC (H.265)", "HEVC (H.265)"],
                                                    ["AV1 (Experimental)", qsTr("AV1 (Experimental)")]])
                    }

                    NamedToggle {
                        divider: true
                        settingKey: "hdr"
                        bridge: page.prefs
                        title: qsTr("Enable HDR (Experimental)")
                    }

                    NamedToggle {
                        divider: true
                        settingKey: "yuv444"
                        bridge: page.prefs
                        title: qsTr("Enable YUV 4:4:4 (Experimental)")
                    }

                    NamedToggle {
                        divider: true
                        settingKey: "unlockbitrate"
                        bridge: page.prefs
                        title: qsTr("Unlock bitrate limit (Experimental)")
                    }
                }

                // ADR-0107: the one control over what RentaPC sends us beyond what a session needs
                // (crash reports, logs, stream quality numbers, session evidence). It is not a
                // stream setting and not a `[streamsettings]` key: it reads and writes the choice
                // the setup window recorded, through the ReportingConsent singleton. No server
                // value, sign-in, update or reinstall changes it; only this row does.
                Card {
                    title: qsTr("Reports")

                    Item {
                        objectName: "reportingConsentRow"
                        width: parent.width
                        implicitHeight: Math.max(reportingText.implicitHeight, reportingBox.height) + 28

                        Accessible.role: Accessible.Grouping
                        Accessible.name: qsTr("Send crash reports, logs and session evidence")

                        Column {
                            id: reportingText
                            anchors.left: parent.left
                            anchors.leftMargin: 18
                            anchors.right: reportingBox.left
                            anchors.rightMargin: 16
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 4

                            Text {
                                objectName: "reportingConsentTitle"
                                text: qsTr("Send crash reports, logs and session evidence")
                                width: parent.width
                                wrapMode: Text.Wrap
                                color: Look.text
                                font.family: Look.textFamily
                                font.weight: Font.Medium
                                font.pointSize: Look.pt(13.5)
                            }
                            Text {
                                objectName: "reportingConsentDescription"
                                text: ReportingConsent.coveredUploadsAllowed
                                      ? qsTr("RentaPC sends crash reports and logs to Sentry, and stream quality numbers and session evidence to us, to help us fix problems.")
                                      : qsTr("Nothing in that list leaves your PC. We can't give proper support for errors with this turned off.")
                                width: parent.width
                                wrapMode: Text.Wrap
                                color: Look.faint
                                font.family: Look.textFamily
                                font.pointSize: Look.pt(12)
                                lineHeight: 1.3
                            }
                            Text {
                                objectName: "reportingConsentEffect"
                                text: qsTr("This takes full effect the next time you start RentaPC.")
                                width: parent.width
                                wrapMode: Text.Wrap
                                color: Look.faint
                                font.family: Look.textFamily
                                font.pointSize: Look.pt(12)
                            }
                        }

                        PageSwitch {
                            id: reportingBox
                            objectName: "reportingConsentBox"
                            anchors.right: parent.right
                            anchors.rightMargin: 18
                            anchors.verticalCenter: parent.verticalCenter
                            enabled: page.writable
                            checked: ReportingConsent.coveredUploadsAllowed

                            onToggled: ReportingConsent.setCoveredUploadsAllowed(checked)
                        }

                        // A user click breaks the `checked` binding above; this keeps the switch
                        // in step with the recorded choice if it changes elsewhere.
                        Binding {
                            target: reportingBox
                            property: "checked"
                            value: ReportingConsent.coveredUploadsAllowed
                        }
                    }
                }

                // D-23/CUST-17: upstream's "Show performance stats while streaming" is a group, one
                // switch per stats value, each labelled with Moonlight's own line text. All off is
                // a valid state (OD-03); the underlying option follows automatically.
                Card {
                    title: qsTr("Show performance stats while streaming")

                    Repeater {
                        model: page.prefs ? page.prefs.statsToggleKeys() : []

                        Item {
                            id: statRow
                            required property string modelData
                            required property int index
                            readonly property string statKey: modelData

                            width: parent ? parent.width : 0
                            implicitHeight: Math.max(statLabel.implicitHeight, statToggle.height) + 28

                            Rectangle {
                                visible: statRow.index > 0
                                width: parent.width
                                height: 1
                                color: Look.hair
                            }
                            Text {
                                id: statLabel
                                anchors.left: parent.left
                                anchors.leftMargin: 18
                                anchors.right: statToggle.left
                                anchors.rightMargin: 16
                                anchors.verticalCenter: parent.verticalCenter
                                wrapMode: Text.Wrap
                                text: page.prefs ? page.prefs.statsToggleLabel(statRow.statKey) : ""
                                color: Look.text
                                font.family: Look.textFamily
                                font.weight: Font.Medium
                                font.pointSize: Look.pt(13.5)
                            }
                            PageSwitch {
                                id: statToggle
                                anchors.right: parent.right
                                anchors.rightMargin: 18
                                anchors.verticalCenter: parent.verticalCenter
                                enabled: page.writable
                                checked: page.prefs ? page.prefs.getStatsToggle(statRow.statKey) : false
                                Accessible.name: page.prefs ? page.prefs.statsToggleLabel(statRow.statKey) : ""

                                onToggled: {
                                    if (!page.prefs || !page.prefs.writable)
                                        return
                                    if (!page.prefs.setStatsToggle(statRow.statKey, checked))
                                        checked = page.prefs.getStatsToggle(statRow.statKey)
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // ---------------------------------------------------------------------------------- header
    Item {
        id: header
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: headerColumn.implicitHeight + 22 + 16

        Column {
            id: headerColumn
            x: Look.sidePadding
            y: 22
            width: parent.width - 2 * Look.sidePadding
            spacing: 8

            Item {
                width: parent.width
                implicitHeight: backButton.implicitHeight

                Text {
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Settings")
                    color: Look.strong
                    font.family: Look.titleFamily
                    font.weight: Font.ExtraBold
                    font.pointSize: Look.pt(22)
                }
                SeatHubButton {
                    id: backButton
                    anchors.right: parent.right
                    variant: "ghost"
                    size: "small"
                    text: qsTr("Back")
                    animate: page.client ? page.client.animationEffects !== false : true

                    onClicked: {
                        if (page.client)
                            page.client.closeSettings()
                    }
                }
            }

            // D-14, ADR-0063, ADR-0072: the one plain-text line under the page title.
            Text {
                width: parent.width
                text: ReportingConsent.coveredUploadsAllowed
                      ? qsTr("RentaPC sends diagnostic logs, stream quality numbers and crash reports to us so we can fix problems.")
                      : qsTr("You turned reports off. Crash reports stop once RentaPC has been restarted.")
                wrapMode: Text.Wrap
                color: Look.muted
                font.family: Look.textFamily
                font.pointSize: Look.pt(13)
            }

            // Pitfall 6: during a session nothing here can be changed, and the page says so.
            NoticeStrip {
                width: parent.width
                visible: page.prefs ? !page.prefs.writable : false
                warn: true
                text: qsTr("You're streaming. These settings can't be changed until the session ends.")
            }
        }

        Rectangle {
            anchors.bottom: parent.bottom
            width: parent.width
            height: 1
            color: Look.hair
        }
    }
}
