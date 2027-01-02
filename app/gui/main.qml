import QtQuick
import QtQuick.Controls
import QtQuick.Window
import SeatHub 1.0
import SeatHub.Tokens 1.0

// SeatHub's QML entry point. Replaces upstream moonlight-qt's launcher window entirely.
//
// What is deliberately absent, and must stay absent:
//   * The stock PC/app browser (`PcView.qml`, `AppView.qml`) and its "Moonlight" toolbar.
//   * `ErrorMessageDialog.qml`. No error is ever shown in the engine's own words - every
//     failure goes through SeatHubClient's mapped copy plus an ADR-0008 reference (D-51).
//   * The `initialView` CLI route. `app/main.cpp` still constructs it for the CLI
//     commands, but nothing here consumes it, so no Moonlight-worded segue window can
//     appear during connect, stream or teardown.
//
// The window is the thing the D-01 visibility sequence hides and restores; `SessionSegue`
// owns that, using this same window.
ApplicationWindow {
    id: window

    // screens.md §26 asks for 1100x720 with 960x640 as the supported minimum (audit F17).
    width: 1100
    height: 720
    minimumWidth: 960
    minimumHeight: 640
    visible: true
    title: qsTr("RentaPC")
    color: Look.page

    // The window draws its own title bar and edges (10-UI-SPEC.md, "Shell"). The button and system
    // menu hints keep minimise, maximise and Alt+Space working without Windows' own frame.
    flags: Qt.Window | Qt.FramelessWindowHint | Qt.WindowMinMaxButtonsHint | Qt.WindowSystemMenuHint

    /// Everything under the title bar: what a dialog blurs.
    property alias shellContent: shellArea

    // The single object the QML layer talks to (D-35).
    SeatHubClient {
        id: seatHub
    }

    // CUST-22 / ADR-0176: closing the RentaPC window is one of the three deliberate exits, and no
    // exit skips the question. H12 / ADR-0203 AM-4: a seat the customer already kept while waiting
    // is a settled answer, so that close asks nothing and sends nothing - the hold and its billing
    // continue and the next launch reads it from the server. `requestShellClose()` owns that rule;
    // while the stream runs the window's X is handled on the stream's own window (the native
    // question is over it), and every other close asks the one question as before.
    onClosing: function(close) {
        // The close is refused only while the question actually opened; once it is dismissed
        // (escape, X, or an answered close) the window closes.
        close.accepted = !seatHub.requestShellClose(window)
    }

    Component.onCompleted: {
        seatHub.setHostWindow(window)

        // D-41: the feed is checked on launch. `SeatHubClient` refuses the check while a stream
        // is running (Pitfall 8), and re-checks when one ends.
        seatHub.updates.checkForUpdates()

        // CUST-08: the stored sign-in is read and confirmed once, here. Until it resolves the
        // client is in the "restoring" state and shows the splash - never the sign-in form.
        seatHub.restoreSession()
    }

    function componentForState(state) {
        // A waiting account has one screen, whatever the menu last chose.
        if (state === "home" && seatHub.accountWaiting)
            return waitingComponent
        switch (state) {
        // Routed explicitly: an unrecognised state falls through to the sign-in form below, which is
        // exactly the flash the restore splash exists to prevent.
        case "restoring":  return restoreComponent
        case "signed_out": return signInComponent
        // A blocked account is not signed in; it gets its own screen with the reason.
        case "blocked":    return blockedComponent
        // Settings and the profile are views inside the home state, not states of their own: a
        // session can end while either page is open, and it must still be the right view when it
        // does (and both keep the signed-in header, which `showsHeader` gives to "home").
        case "home":       return window.withMenuView(homeComponent)
        // R6A (screens.md §27): the menu is on the Connecting and Error views too, and choosing
        // Profile or Settings there shows that view at once over the current one; Back returns to it.
        // The client's state is untouched by this, so the view underneath is exactly where it was.
        case "connecting": return window.withMenuView(connectingComponent)
        case "reconnecting": return window.withMenuView(reconnectingComponent)
        case "streaming":  return streamingComponent
        case "error":      return window.withMenuView(errorComponent)
        }
        return signInComponent
    }

    // The view the menu chose, if it chose one: Settings or the profile replace `view` while open (only
    // one of them is ever open - the client keeps them exclusive), and `view` itself otherwise.
    function withMenuView(view) {
        if (seatHub.inSettings)
            return settingsComponent
        if (seatHub.inProfile)
            return profileComponent
        return view
    }

    // Whether a view carries the header, and the balance in it (CUST-06, D-19): every signed-in view -
    // Home, Settings and the profile (views over Home, Connecting and the error view), Connecting and
    // the error view - and neither sign-in nor the restore splash, because there is no balance before
    // sign-in. Reconnecting has none either, and nor does the waiting screen. Anything this does not
    // name has no header, so a new state cannot grow one by accident.
    function showsHeader(state, signedIn) {
        if (!signedIn)
            return false
        switch (state) {
        case "home":
        case "connecting":
        case "streaming":
        case "error":
            return true
        }
        return false
    }

    // The title bar keeps its own height and lies above every notice and the update window, so the
    // window can always be moved, minimised and closed.
    TitleBar {
        id: titleBar
        window: window
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
    }

    Item {
        id: shellArea
        anchors.top: titleBar.visible ? titleBar.bottom : parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom

        // One header for every signed-in view, not one per screen: four copies would be four places
        // to drift. It sits under the forced-update modal, which still covers everything.
        AppHeader {
            id: appHeader
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            visible: window.showsHeader(seatHub.appState, seatHub.signedIn)
                     && !(seatHub.appState === "home" && seatHub.accountWaiting)
            client: seatHub
            crumb: seatHub.inSettings ? qsTr("Settings") : (seatHub.inProfile ? qsTr("Profile") : "")
        }

        Loader {
            id: viewLoader
            anchors.top: appHeader.visible ? appHeader.bottom : parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            sourceComponent: window.componentForState(seatHub.appState)

            onLoaded: {
                if (item && item.forceActiveFocus) {
                    item.forceActiveFocus()
                }
                // WR-04: the loader's root focus must not steal the Stop button's focus.
                if (item && item.focusPrimaryAction) {
                    item.focusPrimaryAction()
                }
            }
        }
    }

    Connections {
        target: seatHub

        function onAppStateChanged() {
            viewLoader.sourceComponent = window.componentForState(seatHub.appState)
        }

        function onInSettingsChanged() {
            viewLoader.sourceComponent = window.componentForState(seatHub.appState)
        }

        function onInProfileChanged() {
            viewLoader.sourceComponent = window.componentForState(seatHub.appState)
        }

        function onAccountWaitingChanged() {
            viewLoader.sourceComponent = window.componentForState(seatHub.appState)
        }

        function onToastRequested(text) {
            toast.show(text)
        }
    }

    // D-07 (ADR-0067, the owner's design A-87): the signed-out notice lives outside the Loader,
    // the same way the forced-update modal below does, so a view change can never take it away
    // mid-notice.
    SignedOutNotice {
        id: signedOutNotice
        client: seatHub
    }

    DiagnosticsNotice {
        id: diagnosticsNotice
        client: seatHub
    }

    // The forced-update modal lives outside the Loader so a view change can never take it away
    // mid-update (D-41). It renders nothing while a stream is running (Pitfall 8) and swallows
    // every event aimed at the page behind it while it is up.
    ForcedUpdateModal {
        id: forcedUpdate
        updates: seatHub.updates
        client: seatHub
    }

    Connections {
        target: seatHub.updates

        // D-43/D-42: the installer is unsigned, so Windows raises its own SmartScreen warning
        // and the per-machine install raises a UAC prompt. SeatHub's part is to stop, so the
        // installer can replace the binary it is running from.
        function onInstallRequested() {
            Qt.quit()
        }
    }

    // The D-01 visibility sequence and the lifecycle handlers. Instantiated outside the
    // Loader so it survives every view change - it must outlive the view it hides.
    SessionSegue {
        id: segue
        window: window
        lifecycle: seatHub.session
        client: seatHub
    }

    SeatHubToast {
        id: toast
        z: 950
        animate: seatHub.animationEffects
    }

    ResizeEdges {
        window: window
    }

    // CUST-22 / ADR-0176: every deliberate exit asks the one end question first. While the real
    // stream window has focus the engine's own SdlInputHandler matches this combo and the hook
    // hands it to the same question; this shortcut covers the case where the Qt window still has
    // it (the connecting phase, and the tracer's stubbed run), where requestEndChoice is the plain
    // pre-stream cancel.
    Shortcut {
        sequence: "Ctrl+Alt+Shift+Q"
        context: Qt.ApplicationShortcut
        onActivated: seatHub.requestEndChoice(window)
    }

    Component {
        id: restoreComponent

        RestoreSplash {
        }
    }

    Component {
        id: blockedComponent

        BlockedScreen {
            client: seatHub
        }
    }

    Component {
        id: waitingComponent

        WaitingScreen {
            client: seatHub
        }
    }

    Component {
        id: signInComponent

        SignInScreen {
            client: seatHub
        }
    }

    Component {
        id: homeComponent

        HomeScreen {
            client: seatHub
        }
    }

    // The customer's own page (CUST-08, CUST-14): identity, two totals and three histories.
    Component {
        id: profileComponent

        ProfileScreen {
            client: seatHub
        }
    }

    Component {
        id: settingsComponent

        SettingsPage {
            client: seatHub
        }
    }

    // Connecting: visible only until the engine reports connectionStarted, at which point
    // SessionSegue hides this whole window (D-01). Its own file (`ConnectingScreen.qml`) so a test
    // can load it: the stepper, the named stall and its two ways on live there.
    Component {
        id: connectingComponent

        ConnectingScreen {
            client: seatHub
        }
    }

    // Reconnecting: after a lost connection to a stream with picture, while the same PC is looked
    // for. Its own file (`ReconnectingScreen.qml`) so a test can load it; the one action is
    // `Stop trying` (plan 261228-gny, ADR-0090).
    Component {
        id: reconnectingComponent

        ReconnectingScreen {
            client: seatHub
        }
    }

    // Streaming. Normally unreachable - the window is hidden before the stream window
    // exists (D-01). It exists so the state machine has a defined view rather than a blank
    // window if the hide ever fails.
    Component {
        id: streamingComponent

        Item {
            Column {
                anchors.centerIn: parent
                spacing: Metrics.s4
                width: Math.min(parent.width - Metrics.s16, 420)

                Text {
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    text: qsTr("Streaming")
                    color: Tokens.successDefault
                    font.family: Tokens.fontSansDefault
                    font.pixelSize: Metrics.fontH2
                }

                SeatHubButton {
                    id: endSessionButton
                    width: parent.width
                    variant: "destructive"
                    text: qsTr("End session")

                    onClicked: seatHub.requestEndChoice(window)
                }
            }
        }
    }

    Component {
        id: errorComponent

        ErrorScreen {
            client: seatHub
        }
    }
}
