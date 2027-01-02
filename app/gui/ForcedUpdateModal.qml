import QtQuick
import QtQuick.Controls
import SeatHub.Tokens 1.0

// The forced-update modal (D-38, D-41, D-42, D-43; 10-UI-SPEC.md U1, copy.md "Update window").
//
// ADR-0077 / screens.md §49: the newest published release is the floor, so every offer is required.
// Only an install older than that release is offered one; a newer install is current (R5).
// There is no optional offer and no way to dismiss the window, and a failed update never hides it.
//
// It is never shown while a stream is running (Pitfall 8): `SeatHubClient` refuses to check,
// refuse to download, and refuse to install during a session, and this file renders nothing
// while `updates.blockedBySession` is true. An offer that arrives mid-session is offered again
// the moment the session ends.
//
// SeatHub updates through Velopack (ADR-0086): the one press downloads the release and hands it to
// Velopack's updater, which shows its own small progress window while it swaps the app folder and then
// reopens SeatHub. There is no administrator prompt. The release is unsigned (D-43).
Item {
    id: modal

    /// `SeatHubClient.updates`.
    property var updates: null
    /// The `SeatHubClient` facade, for the reduced-motion switch (D-35).
    property var client: null

    readonly property var offer: updates !== null && updates !== undefined
                                 ? updates.availableUpdate : null
    readonly property string offeredVersion: {
        if (offer === null || offer === undefined || offer.version === undefined)
            return ""
        return String(offer.version)
    }
    readonly property bool hasOffer: offeredVersion.length > 0
    // D-41 + Pitfall 8: nothing while a stream is running.
    readonly property bool requiredUpdate: hasOffer
    readonly property bool exhausted: requiredUpdate && updates.exhausted === true
    readonly property bool shown: hasOffer && updates.blockedBySession !== true
    readonly property string stateName: updates ? String(updates.state || "") : ""
    readonly property bool downloading: stateName === "downloading"
    readonly property bool checking: stateName === "checking"
    // `ready` is a finished download on its way to `installing`: the client hands it to Velopack's
    // updater by itself, because the one press that began the download is the only one there is (D-41).
    readonly property bool busy: downloading
                                 || stateName === "verifying"
                                 || stateName === "ready"
                                 || stateName === "installing"
    readonly property bool failedState: stateName === "failed"
    readonly property int progress: updates
                                    ? Math.max(0, Math.min(100, Number(updates.progress) || 0)) : 0
    readonly property bool barShown: downloading || stateName === "verifying" || stateName === "ready"
    readonly property bool buttonsShown: hasOffer && !busy
    readonly property string failureError: updates && updates.failure && updates.failure.error
                                           ? String(updates.failure.error) : ""
    readonly property string failureReference: updates && updates.failure && updates.failure.reference
                                               ? String(updates.failure.reference) : ""
    readonly property string bodyText: {
        if (busy) {
            if (stateName === "installing")
                return qsTr("Starting the installer\u2026")
            if (stateName === "verifying" || stateName === "ready")
                return qsTr("Checking the download: %1%").arg(progress)
            return qsTr("Downloading: %1%").arg(progress)
        }
        if (exhausted)
            return qsTr("RentaPC couldn't update itself, so download the new version and install it.")
        if (failedState) {
            var when = updates && updates.nextAttemptText ? String(updates.nextAttemptText) : ""
            return qsTr("The update didn't finish, so try again. RentaPC will also try %1.").arg(when)
        }
        return qsTr("Version %1 is required before starting a new session. RentaPC will close while the installer runs.").arg(offeredVersion)
    }

    anchors.fill: parent
    visible: shown
    z: 1000
    focus: shown

    // Nothing behind this may be clicked, scrolled or dragged while it is up.
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.AllButtons
        hoverEnabled: true
        onWheel: function(wheel) { wheel.accepted = true }
    }

    // The ground behind the card.
    Rectangle {
        anchors.fill: parent
        color: Look.backdrop
    }

    // Nor typed into, nor tabbed out of - with one exception, because swallowing every key
    // also swallowed Tab and left the action unreachable by keyboard (audit F4). Every key is
    // still refused; Tab is answered by moving the focus ring inside the card, so the ring cannot
    // escape to the page behind. There is still no dismissal path of any kind (D-41).
    Keys.onPressed: function(event) {
        if (event.key === Qt.Key_Tab || event.key === Qt.Key_Backtab) {
            if (updateAction.visible && updateAction.enabled)
                updateAction.forceActiveFocus()
            else if (secondaryAction.item && secondaryAction.item.enabled)
                secondaryAction.item.forceActiveFocus()
            event.accepted = true
            return
        }
        event.accepted = true
    }

    // The top button takes the focus when a button can be pressed; while none shows, or while
    // the window is checking (buttons disabled), the root keeps it.
    function focusTop() {
        if (!modal.shown)
            return
        if (updateAction.visible && updateAction.enabled)
            updateAction.forceActiveFocus()
        else if (secondaryAction.item && secondaryAction.item.enabled)
            secondaryAction.item.forceActiveFocus()
        else
            modal.forceActiveFocus()
    }

    onShownChanged: {
        if (shown)
            focusTop()
    }
    onCheckingChanged: {
        if (!checking)
            Qt.callLater(modal.focusTop)
        else if (shown)
            modal.forceActiveFocus()
    }
    onButtonsShownChanged: {
        if (shown && buttonsShown)
            Qt.callLater(modal.focusTop)
    }

    Rectangle {
        id: card
        objectName: "updateCard"

        anchors.centerIn: parent
        width: Math.min(Look.dialogWidth, parent.width - 48)
        implicitHeight: content.implicitHeight + 48
        height: implicitHeight
        radius: Look.radiusCard
        color: Look.card
        border.color: Look.lineStrong
        border.width: 1

        Column {
            id: content
            anchors.fill: parent
            anchors.margins: 24
            spacing: 16

            // The app's symbol beside the badge (D-18): a yellow dot and its word.
            Row {
                spacing: 10

                Image {
                    source: Qt.resolvedUrl("../res/rentapc-symbol.svg")
                    sourceSize.width: 24
                    sourceSize.height: 24
                    width: 24
                    height: 24
                    fillMode: Image.PreserveAspectFit
                    Accessible.ignored: true
                }

                Rectangle {
                    objectName: "updateBadge"
                    anchors.verticalCenter: parent.verticalCenter
                    width: badgeRow.implicitWidth + 18
                    height: badgeRow.implicitHeight + 6
                    radius: Look.radiusBadge
                    color: Look.raised1
                    border.color: Look.hair
                    border.width: 1

                    Row {
                        id: badgeRow
                        anchors.centerIn: parent
                        spacing: 6

                        Rectangle {
                            width: 7
                            height: 7
                            radius: 3.5
                            color: Look.accent
                            anchors.verticalCenter: parent.verticalCenter
                        }

                        Text {
                            objectName: "updateBadgeText"
                            text: qsTr("Update required")
                            color: Look.muted
                            font.family: Look.textFamily
                            font.pointSize: Look.pt(12)
                            font.weight: Font.DemiBold
                        }
                    }
                }
            }

            Text {
                objectName: "updateTitle"
                width: parent.width
                wrapMode: Text.Wrap
                text: qsTr("Update RentaPC to continue")
                color: Look.strong
                font.family: Look.titleFamily
                font.pointSize: Look.pt(22)
                font.weight: Font.ExtraBold
            }

            Column {
                width: parent.width
                spacing: 10

                Text {
                    objectName: "updateBody"
                    width: parent.width
                    wrapMode: Text.Wrap
                    text: modal.bodyText
                    color: Look.muted
                    font.family: Look.textFamily
                    font.pointSize: Look.pt(14)
                    lineHeight: 1.3
                }

                Rectangle {
                    objectName: "updateBar"
                    visible: modal.barShown
                    width: parent.width
                    height: 6
                    radius: 3
                    color: Look.raised3

                    Rectangle {
                        width: parent.width * modal.progress / 100
                        height: parent.height
                        radius: 3
                        color: Look.primary
                    }
                }
            }

            // A failure here is shown with its support reference (copy.md §Support & errors).
            Column {
                width: parent.width
                spacing: 6
                visible: modal.failedState && (modal.failureError.length > 0 || modal.failureReference.length > 0)

                Text {
                    objectName: "updateFailure"
                    width: parent.width
                    wrapMode: Text.Wrap
                    visible: text.length > 0
                    text: modal.failureError
                    color: Look.danger
                    font.family: Look.textFamily
                    font.pointSize: Look.pt(13)
                }

                Text {
                    objectName: "updateReference"
                    visible: text.length > 0
                    text: modal.failureReference
                    color: Look.muted
                    font.family: Look.monoFamily
                    font.pointSize: Look.pt(12)
                }
            }

            // One button under the other, full width, 8 apart.
            Column {
                width: parent.width
                spacing: 8
                visible: modal.buttonsShown

                SeatHubButton {
                    id: updateAction
                    objectName: modal.exhausted ? "downloadAction" : "updateAction"

                    width: parent.width
                    animate: modal.client ? modal.client.animationEffects !== false : true
                    enabled: modal.hasOffer && !modal.checking && !modal.busy
                    text: modal.exhausted ? qsTr("Download \u2197")
                                          : (modal.failedState ? qsTr("Try again")
                                                               : qsTr("Download and install"))

                    // Tab must not leave the card (audit F4). Space and Enter still activate the
                    // button through Qt's own handling; only the tab keys are answered here.
                    Keys.onPressed: function(event) {
                        if (event.key === Qt.Key_Tab || event.key === Qt.Key_Backtab) {
                            if (secondaryAction.item && secondaryAction.item.enabled)
                                secondaryAction.item.forceActiveFocus()
                            else
                                modal.forceActiveFocus()
                            event.accepted = true
                        }
                        if (event.key === Qt.Key_Escape)
                            event.accepted = true
                    }

                    onClicked: {
                        if (updates === null || updates === undefined)
                            return
                        if (modal.exhausted)
                            updates.openManualDownload()
                        else if (modal.failedState)
                            updates.tryAgain()
                        else
                            // The client downloads the release the authenticated feed row names; the
                            // applier stages it outside the installation and hashes the downloaded
                            // package against the signed digest before handing it to the updater
                            // (REL-06). A finished download goes on to Velopack's updater by itself.
                            updates.downloadUpdate()
                    }
                }

                Loader {
                    id: secondaryAction
                    width: parent.width
                    // The second action exists only once retries are used up or an attempt failed:
                    // there is no `Not now`.
                    active: modal.hasOffer && (modal.exhausted || modal.failedState)
                    sourceComponent: Component {
                        SeatHubButton {
                            width: secondaryAction.width
                            variant: "ghost"
                            animate: modal.client ? modal.client.animationEffects !== false : true
                            objectName: modal.exhausted ? "updateAction" : "downloadAction"
                            enabled: modal.hasOffer && !modal.checking && !modal.busy
                            text: modal.exhausted ? qsTr("Try again") : qsTr("Download \u2197")
                            Keys.onPressed: function(event) {
                                if (event.key === Qt.Key_Tab || event.key === Qt.Key_Backtab) {
                                    if (updateAction.visible && updateAction.enabled)
                                        updateAction.forceActiveFocus()
                                    else
                                        modal.forceActiveFocus()
                                    event.accepted = true
                                }
                                if (event.key === Qt.Key_Escape)
                                    event.accepted = true
                            }
                            // Re-reads the current release first; opens only that row's address.
                            onClicked: {
                                if (updates === null || updates === undefined)
                                    return
                                if (modal.exhausted)
                                    updates.tryAgain()
                                else
                                    updates.openManualDownload()
                            }
                        }
                    }
                }
            }
        }
    }
}
