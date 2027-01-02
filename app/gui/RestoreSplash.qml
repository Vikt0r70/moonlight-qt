import QtQuick
import SeatHub.Tokens 1.0

// The view for the "restoring" app state: what the customer sees while the stored credential is
// being read and confirmed with the control plane (CUST-08, `SeatHubClient.restoreSession()`).
//
// It exists so the sign-in form is never on screen while a valid credential is on disk - the form
// flashing up and then being replaced by Home is the failure this view prevents. It has no header,
// no balance element, no control and no focus (10-UI-SPEC.md, S1).
Item {
    id: root

    Column {
        anchors.centerIn: parent
        spacing: 20

        SeatHubLogo {
            objectName: "splashLogo"
            anchors.horizontalCenter: parent.horizontalCenter
            size: 36
        }

        // The seven broadcast bars, 140 x 4 in all.
        Row {
            objectName: "splashBars"
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: 4
            opacity: 0.9

            Repeater {
                model: ["#d9d9d9", "#e9d542", "#40d0d3", "#3fcf64", "#d553cf", "#ea4f4f", "#4b75ff"]

                delegate: Rectangle {
                    required property string modelData

                    objectName: "splashBar"
                    width: (140 - 6 * 4) / 7
                    height: 4
                    color: modelData
                }
            }
        }

        Text {
            objectName: "restoreLine"
            anchors.horizontalCenter: parent.horizontalCenter
            text: qsTr("Confirming your session…")
            color: Look.faint
            font.family: Look.monoFamily
            font.pointSize: Look.pt(12)
            font.letterSpacing: 0.04 * 12
        }
    }
}
