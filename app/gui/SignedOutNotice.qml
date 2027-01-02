import QtQuick
import SeatHub.Tokens 1.0

// The D-07 signed-out notice (ADR-0067; 10-UI-SPEC.md, "Dialog"): a dialog over whichever screen is
// current, which stays until its button or Esc is pressed. Instantiated once in `main.qml`, outside
// the view Loader, so a view change can never take it away.
//
// It shows and hides purely from `client.signedOutNotice`, and its one way on is
// `client.acknowledgeSignedOutNotice()`, which signs out.
SeatHubDialog {
    id: root
    objectName: "signedOutPanel"

    /// The SeatHubClient facade (D-35).
    property var client

    open: root.client ? root.client.signedOutNotice === true : false
    title: qsTr("You were signed out")
    text: qsTr("You were signed out from another device or by RentaPC. Sign in again to continue.")
    initialFocus: signInButton
    onDismissed: root.client.acknowledgeSignedOutNotice()

    actions: [
        SeatHubButton {
            id: signInButton
            objectName: "signedOutSignIn"
            text: qsTr("Sign in")
            animate: root.client ? root.client.animationEffects !== false : true
            onClicked: root.client.acknowledgeSignedOutNotice()
        }
    ]
}
