import QtQuick
import QtQuick.Controls
import SeatHub.Tokens 1.0
import ReportingConsent 1.0

// ADR-0070 item 9; 10-UI-SPEC.md N1 (the notice about reports), drawn as the one dialog.
// Eligibility belongs to the facade. No timer, network request or upload gate lives here.
Item {
    id: root
    anchors.fill: parent
    z: 999
    property var client

    SeatHubDialog {
        id: panel
        objectName: "diagnosticsPanel"
        z: 999
        open: root.client ? root.client.diagnosticsNoticePending === true : false
        title: qsTr("What RentaPC sends us")
        text: ReportingConsent.coveredUploadsAllowed
              ? qsTr("While you play, RentaPC sends us how the stream is running: frame rate, delay, lost frames and picture size. If an update fails, it also sends a short note about what went wrong. It never sends your PIN, password, email or phone number, or the address of the PC you rent.")
              : qsTr("Reporting is off, so RentaPC doesn't send stream numbers or crash reports. You can turn it on in Settings.")
        initialFocus: ok

        // Nothing but the button closes it: Esc does nothing here.
        onOpenChanged: {
            if (open)
                panel.Accessible.announce(panel.title + ". " + panel.text, Accessible.Polite)
        }

        actions: [
            SeatHubButton {
                id: ok
                objectName: "diagnosticsOK"
                text: qsTr("Got it")
                focus: true
                animate: root.client ? root.client.animationEffects !== false : true
                // Keep the sole action focused; unrelated keys cannot reach the page.
                Keys.onPressed: function(event) {
                    if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                        root.client.acknowledgeDiagnosticsNotice()
                        event.accepted = true
                    } else {
                        event.accepted = event.key !== Qt.Key_Space
                    }
                }
                onClicked: root.client.acknowledgeDiagnosticsNotice()
            }
        ]
    }
}
