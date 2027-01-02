import QtQuick
import QtQuick.Controls
import SeatHub.Tokens 1.0

// The connecting view (`docs/spec/screens.md` §24, `05-UI-SPEC` "Connecting"; CUST-12, CUST-13). The
// header above it is `main.qml`'s; this is the centred column under it: the three-stage stepper and,
// beneath it, either the one way out of a wait (`Cancel`) or - when connecting has stopped - where it
// stopped and the two ways on.
//
// It is its own file, and not a component inside `main.qml`, so a test can load it with a stand-in
// facade and read what it shows; `main.qml` cannot be instantiated without the real facade type.
//
// A stall is named by the failure the facade reports, never by a timer of this screen's: the stage
// that was active turns destructive in the stepper, `Stopped at: {stage}` and the sentence for what
// the server decided (or the client's own pairing deadline) sit under it, and the two actions are
// `Try again` and `Back to home`. The customer is never offered another rig, a rig list or a retry
// against a named machine: the server chooses (CUST-03). Every word is the copy deck's or the
// server's own; no state name, end-reason key or engine stage string is drawn here (CUST-10).
//
// A reference, when the control plane gave one, is mono and never broken across lines (ADR-0008); a
// failure with none - a client-local one, or a session the server ended without saying why - draws no
// reference row at all rather than a label with nothing after it.
//
// Long sentences wrap inside the 420px column: the longest end-reason sentence and the stalled-step
// line stack rather than clip at the smallest supported window. Only the over-limit sentence needs
// more: while it shows, the column is up to 720px and the three ways on stand in one row.
Item {
    id: root

    /// The SeatHubClient facade. The only object this screen may talk to (D-35).
    property var client: null

    // WR-01 (screens.md § 24, *Paid-prompt action labels*): the paid prompts' actions draw two label
    // lines, so they replace SeatHubButton's one-line label and keep its colour rule exactly.
    function paidActionColor(button) {
        if (!button.enabled) {
            return Tokens.foregroundMutedDefault;
        }
        if (button.isDestructive) {
            return Tokens.destructiveForegroundDefault;
        }
        return button.isGhost ? Tokens.foregroundMutedDefault : Tokens.primaryForegroundDefault;
    }

    readonly property bool failed: root.client && root.client.connectFailed === true
    readonly property string stalledStep: root.client && root.client.stalledStepText
                                          ? String(root.client.stalledStepText) : ""
    readonly property string stalledReason: root.client && root.client.stalledReasonText
                                            ? String(root.client.stalledReasonText) : ""
    // Moonlight's own pre-stream text (ADR-0091) is engine wording: drawn as plain text, never markup.
    readonly property bool stalledReasonPlain: root.client && root.client.stalledReasonPlain === true
    readonly property string reference: root.client && root.client.reference
                                        ? String(root.client.reference) : ""
    // v2.0 03-06: the Arabic line of the same outcome, and whether this failure offers support.
    readonly property string arabicOutcome: root.client && root.client.endReasonTextArabic
                                            ? String(root.client.endReasonTextArabic) : ""
    readonly property bool contactSupport: root.client && root.client.contactSupportVisible === true
    // 06-07: a return to a kept PC that failed past the limit got no time back, and says so.
    readonly property string returnOverLimit: root.client && root.client.returnOverLimitText
                                              ? String(root.client.returnOverLimitText) : ""
    // That sentence makes the failed screen too tall for the smallest window in the 420px column.
    readonly property bool overLimitLayout: root.failed && root.returnOverLimit.length > 0
    // CUST-21/ADR-0171: the customer's own place while a live hostless wait is open, in both
    // approved scripts. Separate from the stage line, which names progress and never a number.
    readonly property string queuePlace: root.client && root.client.queuePlaceText
                                         ? String(root.client.queuePlaceText) : ""
    readonly property string queuePlaceArabic: root.client && root.client.queuePlaceTextArabic
                                               ? String(root.client.queuePlaceTextArabic) : ""
    // ADR-0202 AD-1: an attempt that began as a warm Resume shows no control at all while it
    // connects. An ordinary Play (even one with a hold still open) shows Cancel like everyone else.
    readonly property bool resumeFromHold: root.client && root.client.connectingFromHold === true
    // 3.59.0/ADR-0203 AD-8: the session's own route decides what this screen may offer - a `boot`
    // start (the Play woke the PC) and a `queue` start (the customer is in line) can keep their seat,
    // a fast start and a warm Resume cannot - and the seat the facade says is kept is what the screen
    // reads as held. The map carries every key (seathub_client.h), so no binding here sees undefined.
    readonly property string startPath: root.client && root.client.startPath
                                        ? String(root.client.startPath) : ""
    readonly property var seatHold: root.client && root.client.seatHold
                                    ? root.client.seatHold : ({})
    readonly property bool heldSeat: root.seatHold.held === true
    readonly property bool seatHoldBusy: root.seatHold.busy === true
    readonly property string seatHoldError: root.seatHold.error ? String(root.seatHold.error) : ""
    readonly property string seatHoldErrorArabic: root.seatHold.errorArabic
                                                  ? String(root.seatHold.errorArabic) : ""
    readonly property string seatHoldReference: root.seatHold.reference
                                                ? String(root.seatHold.reference) : ""

    // H12 / ADR-0203 AM-4: a waiting seat this device only recovered from the server, with no
    // attempt of its own. Nothing here is posted to reach it; it is shown where an attached
    // attempt's own held seat would be, and the only action is the customer's own `End hold`.
    readonly property bool passiveWait: root.client && root.client.heldWait
                                        && root.client.heldWait.active === true
    readonly property var waitingSeat: root.passiveWait ? root.client.heldWait : root.seatHold
    readonly property bool waitingSeatBusy: root.waitingSeat.busy === true
    readonly property string waitingSeatError: root.waitingSeat.error
                                               ? String(root.waitingSeat.error) : ""
    readonly property string waitingSeatReference: root.waitingSeat.reference
                                                   ? String(root.waitingSeat.reference) : ""

    // 08-17 / B7: capture the waiting seat the popup shows, so the confirmation hands the facade
    // the same snapshot instead of reading terms back later. 08-62 (W-1): one opener used by the
    // button and by the facade's fee-appeared signal, so a reopened popup always shows the current
    // seat and fee.
    function openEndHeldWaitPopup() {
        endHeldWaitPopup.shownSessionId = root.waitingSeat.sessionId
                                          ? String(root.waitingSeat.sessionId) : "";
        endHeldWaitPopup.shownStartPath = root.waitingSeat.startPath
                                          ? String(root.waitingSeat.startPath) : "";
        endHeldWaitPopup.shownMinutes = root.waitingSeat.minutes
                                        ? Number(root.waitingSeat.minutes) : 0;
        endHeldWaitPopup.shownNoLimit = root.waitingSeat.noLimit === true;
        endHeldWaitPopup.shownBillingFrom = root.waitingSeat.billingFrom
                                            ? String(root.waitingSeat.billingFrom) : "";
        endHeldWaitPopup.shownFeeApplies =
            root.waitingSeat.cancelMinimumApplies === true;
        endHeldWaitPopup.open();
    }

    // ADR-0212 item 1 (ruling 1): once RentaPC's own pairing completes Cancel is hidden, so an open
    // fee warning closes with it and can no longer send.
    Connections {
        target: root.client
        function onRenterPairedChanged() {
            if (root.client && root.client.renterPaired === true) {
                bootCancelWarning.close();
            }
        }
        // 08-62 (W-1): the release was refused because the fee now applies though the popup showed
        // none; reopen it with the current seat.
        function onHeldWaitFeeAppeared() {
            root.openEndHeldWaitPopup();
        }
    }

    Column {
        id: column
        // D3 (0.1.47): the column is placed from its top against the height it has when no place
        // text is showing (the queue slot below always reserves its lines), never against the live
        // height. A place line that wraps past its reserve therefore grows downward instead of
        // re-centring the screen under the customer's finger.
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        anchors.topMargin: Math.max(0, (parent.height - column.implicitHeight) / 2)
        spacing: Metrics.s6
        width: Math.min(parent.width - Metrics.s16, root.overLimitLayout ? 720 : 420)

        // The connect phase is the deck's three stages, each a real transition, not a spinner that
        // resets (ui.md §6, audit F8, CUST-12).
        SeatHubStepper {
            id: stepper
            objectName: "stepper"
            width: parent.width
            client: root.client
            failed: root.failed
        }

        // CUST-21/ADR-0171 (copy.md:666-669): the customer's own place in the queue, under the
        // stepper. It is the server's latest answer - never an ETA, the queue's length or another
        // customer's place - and the Arabic line sits under the English one in the same
        // non-mirrored layout (ADR-0043). D3 (0.1.47): the slot keeps room for one English and one
        // Arabic line on an ordinary Play, so Cancel stays where it is when the place arrives; the
        // row itself still appears only while it holds text, and a failed screen or a warm Resume
        // reserves nothing.
        Item {
            id: queuePlaceSlot
            objectName: "queuePlaceSlot"
            width: parent.width
            height: queuePlaceSlot.reservesLines
                    ? queueMeasure.implicitHeight * 2 + Metrics.s2
                    : queuePlaceRow.implicitHeight

            readonly property bool reservesLines: !root.failed && !root.resumeFromHold

            // The one measurement the reserve uses: body text at the deck's line height. Hidden
            // items take no space in the column, so this is a reading, not a layout element.
            Text {
                id: queueMeasure
                visible: false
                text: "Ag"
                font.family: Tokens.fontSansDefault
                font.pixelSize: Metrics.fontBody
                lineHeight: 1.4
            }

            Column {
                id: queuePlaceRow
                objectName: "queuePlace"
                width: parent.width
                spacing: Metrics.s2
                visible: root.queuePlace.length > 0

                Text {
                    objectName: "queuePlaceLine"
                    width: parent.width
                    text: root.queuePlace
                    wrapMode: Text.Wrap
                    color: Tokens.foregroundDefault
                    font.family: Tokens.fontSansDefault
                    font.pixelSize: Metrics.fontBody
                    lineHeight: 1.4
                }

                Text {
                    objectName: "queuePlaceArabic"
                    width: parent.width
                    visible: text.length > 0
                    text: root.queuePlaceArabic
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    horizontalAlignment: Text.AlignLeft
                    LayoutMirroring.enabled: false
                    color: Tokens.foregroundDefault
                    font.family: Tokens.fontArabicDefault
                    font.pixelSize: Metrics.fontBody
                    lineHeight: 1.4
                }
            }
        }

        // 3.59.0/ADR-0203 AD-8 (copy.md § Play flow): once the seat is kept the screen says so and
        // names the length in the deck's own words - English above Arabic, one non-mirrored layout
        // (ADR-0043). The length buttons are gone from the popup's place; Cancel stays.
        // H12 / ADR-0203 AM-4: a seat recovered from the server on a fresh launch (this device has no
        // attempt of its own) draws the same two lines from `heldWait`, with its own End hold below.
        Column {
            id: seatHeld
            objectName: "seatHeld"
            width: parent.width
            spacing: Metrics.s2
            visible: (root.heldSeat || root.passiveWait) && !root.failed

            Text {
                objectName: "seatHeldLine"
                width: parent.width
                text: root.waitingSeat.heldText ? String(root.waitingSeat.heldText) : ""
                wrapMode: Text.Wrap
                color: Tokens.foregroundDefault
                font.family: Tokens.fontSansDefault
                font.pixelSize: Metrics.fontBody
                lineHeight: 1.4
            }

            Text {
                objectName: "seatHeldLength"
                width: parent.width
                text: root.waitingSeat.text ? String(root.waitingSeat.text) : ""
                wrapMode: Text.Wrap
                color: Tokens.foregroundDefault
                font.family: Tokens.fontSansDefault
                font.pixelSize: Metrics.fontBody
                lineHeight: 1.4
            }

            Text {
                objectName: "seatHeldArabic"
                width: parent.width
                visible: text.length > 0
                text: root.waitingSeat.heldTextArabic ? String(root.waitingSeat.heldTextArabic) : ""
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignLeft
                LayoutMirroring.enabled: false
                color: Tokens.foregroundDefault
                font.family: Tokens.fontArabicDefault
                font.pixelSize: Metrics.fontBody
                lineHeight: 1.4
            }

            Text {
                objectName: "seatHeldLengthArabic"
                width: parent.width
                visible: text.length > 0
                text: root.waitingSeat.textArabic ? String(root.waitingSeat.textArabic) : ""
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignLeft
                LayoutMirroring.enabled: false
                color: Tokens.foregroundDefault
                font.family: Tokens.fontArabicDefault
                font.pixelSize: Metrics.fontBody
                lineHeight: 1.4
            }
        }

        // Where it stopped, and why, in the deck's words.
        Column {
            id: stalled
            objectName: "stalled"
            width: parent.width
            spacing: Metrics.s2
            visible: root.failed

            Row {
                width: parent.width
                spacing: Metrics.s2

                Text {
                    id: stalledMark
                    objectName: "stalledMark"
                    text: "◆"
                    color: Tokens.destructiveDefault
                    font.family: Tokens.fontSansDefault
                    font.pixelSize: Metrics.fontBody
                    // Decoration beside the colour: the stage and the sentence are what is read out.
                    Accessible.ignored: true
                }

                Text {
                    objectName: "stalledStep"
                    width: parent.width - stalledMark.width - parent.spacing
                    text: root.stalledStep
                    wrapMode: Text.Wrap
                    color: Tokens.destructiveDefault
                    font.family: Tokens.fontSansDefault
                    font.pixelSize: Metrics.fontBody
                    font.weight: Font.DemiBold
                }
            }

            // Styled text: the end-reason sentences carry their minute count in the mono family. The
            // facade escapes any sentence that is not the deck's, so nothing here is read as markup.
            Text {
                objectName: "stalledReason"
                width: parent.width
                text: root.stalledReason
                textFormat: root.stalledReasonPlain ? Text.PlainText : Text.StyledText
                wrapMode: Text.Wrap
                color: Tokens.foregroundDefault
                font.family: Tokens.fontSansDefault
                font.pixelSize: Metrics.fontBody
                lineHeight: 1.4
            }

            // v2.0 03-06 (REQ-CUST01, ADR-0147/ADR-0043): the Arabic line of the same outcome, in
            // the tokens' Arabic family, under the English one and on the same left edge. One layout
            // carries both languages: no mirroring, no toggle. Empty means no element and no gap.
            Text {
                objectName: "endReasonArabic"
                width: parent.width
                visible: text.length > 0
                text: root.arabicOutcome
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignLeft
                LayoutMirroring.enabled: false
                color: Tokens.foregroundDefault
                font.family: Tokens.fontArabicDefault
                font.pixelSize: Metrics.fontBody
                lineHeight: 1.4
            }

            Text {
                objectName: "returnOverLimitLine"
                width: parent.width
                visible: text.length > 0
                text: root.returnOverLimit
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: Tokens.foregroundDefault
                font.family: Tokens.fontSansDefault
                font.pixelSize: Metrics.fontBody
                lineHeight: 1.4
            }

            Row {
                objectName: "stalledReferenceRow"
                spacing: Metrics.s2
                visible: root.reference.length > 0

                Text {
                    text: qsTr("Reference")
                    color: Tokens.foregroundMutedDefault
                    font.family: Tokens.fontSansDefault
                    font.pixelSize: Metrics.fontSm
                }

                Text {
                    objectName: "stalledReference"
                    text: root.reference
                    wrapMode: Text.NoWrap
                    color: Tokens.foregroundDefault
                    font.family: Tokens.fontMonoDefault
                    font.pixelSize: Metrics.fontSm
                }
            }
        }

        // Stopped: try again (the primary action), or go home, and contact support where the outcome
        // offers it. Below each other, or in one row with equal widths for the over-limit sentence.
        Flow {
            id: failedActions
            width: parent.width
            spacing: Metrics.s6
            visible: root.failed

            readonly property real buttonWidth: root.overLimitLayout
                                                ? Math.floor((width - 2 * spacing) / 3) : width

            SeatHubButton {
                animate: root.client ? root.client.animationEffects !== false : true
                id: tryAgainButton
                objectName: "tryAgainButton"
                width: failedActions.buttonWidth
                visible: root.failed
                // D-05/C4: Try again always ends the old, never-streamed session first and waits
                // for it before a fresh Play goes out - the busy state is exactly that wait, not a
                // local spinner of this screen's own (`retryBusy`, `seathub_client.h`).
                busy: root.client && root.client.retryBusy === true
                text: qsTr("Try again")

                onClicked: root.client.retry()
            }

            SeatHubButton {
                animate: root.client ? root.client.animationEffects !== false : true
                id: backButton
                objectName: "backButton"
                width: failedActions.buttonWidth
                variant: "ghost"
                visible: root.failed
                text: qsTr("Back to home")

                onClicked: root.client.dismissError()
            }

            // v2.0 03-06 (REQ-CUST01, DD-6): the combined PC-problem outcome (copy.md row 652)
            // offers this, beside the two ways on, and so does a return that got no time back
            // (06-07). The facade's openSupport() picks the compiled address (T-03-16).
            SeatHubButton {
                animate: root.client ? root.client.animationEffects !== false : true
                id: contactSupportButton
                objectName: "contactSupportButton"
                width: failedActions.buttonWidth
                variant: "ghost"
                visible: root.failed && (root.contactSupport || root.returnOverLimit.length > 0)
                text: qsTr("Contact support")

                onClicked: root.client.openSupport()
            }
        }

        // ADR-0187 AD-1: a Cancel the server could not be reached about shows this, keeps the
        // strict record for the next launch, and never falls back to `/end`.
        Text {
            objectName: "cancelUnconfirmed"
            width: parent.width
            visible: !root.failed && root.client && root.client.cancelUnconfirmed === true
            text: qsTr("We couldn't confirm the cancellation.")
            wrapMode: Text.WordWrap
            color: Tokens.foregroundMutedDefault
            font.family: Tokens.fontSansDefault
            font.pixelSize: Metrics.fontSm
        }

        // 3.59.0/ADR-0203 AD-8: a seat can be kept only on a start that is not a fast one. Its popup
        // offers the four lengths; while one press is out both controls wait (screens.md § 24).
        // H12: a seat this device only recovered was already kept elsewhere, so it offers no second
        // Hold and no Cancel - neither control has an attempt of its own to act on.
        SeatHubButton {
            animate: root.client ? root.client.animationEffects !== false : true
            id: holdSeatButton
            objectName: "holdSeatButton"
            width: parent.width
            variant: "ghost"
            visible: !root.failed && !root.resumeFromHold && !root.passiveWait && !root.heldSeat
                     && (root.startPath === "boot" || root.startPath === "queue")
            enabled: !root.seatHoldBusy
            busy: root.seatHoldBusy
            text: qsTr("Hold my seat")

            onClicked: seatHoldPopup.open()
        }

        SeatHubButton {
            animate: root.client ? root.client.animationEffects !== false : true
            id: cancelButton
            objectName: "cancelButton"
            width: parent.width
            variant: "ghost"
            // ADR-0212 item 1 + B3-08: Cancel exists only before pairing; a fast start and a Resume
            // never show it, and a failed or recovered-wait screen keeps its existing guard.
            visible: !root.failed && !root.resumeFromHold && !root.passiveWait
                     && root.startPath !== "fast" && !root.client.renterPaired
            enabled: !root.seatHoldBusy
            text: qsTr("Cancel")

            // ADR-0187 AD-1 + ADR-0212 item 2: a strict cancel before the engine, not the End
            // question. The server's own per-Play fact decides whether the disclosed fee warning
            // comes first, whatever the start path; without it (a queue wait with no wake) the
            // strict Cancel goes at once and unmarked.
            onClicked: {
                if (root.client.cancelMinimumApplies === true) {
                    bootCancelWarning.shownSessionId = root.client.sessionId
                                                       ? String(root.client.sessionId) : "";
                    bootCancelWarning.shownFeeApplies = true;
                    bootCancelWarning.open();
                } else {
                    root.client.cancelConnecting(Window.window);
                }
            }
        }

        // H12 / ADR-0203 AM-4 / B3: the one action a recovered waiting seat carries. A boot seat
        // bills from the press and a queue place is free, so leaving the wait un-releasable would
        // let a hold accrue with no customer stop. The confirmation keeps the copy deck's pre-READY
        // body for the start path (copy.md:721-727); closing the app still sends nothing.
        SeatHubButton {
            animate: root.client ? root.client.animationEffects !== false : true
            id: releaseHeldWaitButton
            objectName: "releaseHeldWaitButton"
            width: parent.width
            variant: "ghost"
            visible: !root.failed && root.passiveWait
            enabled: !root.waitingSeatBusy
            busy: root.waitingSeatBusy
            text: qsTr("End hold")

            onClicked: root.openEndHeldWaitPopup()
        }

        // A release the server has not confirmed keeps the seat on screen with its own sentence and
        // reference, so an unanswered press never looks like a released seat.
        Column {
            id: heldWaitError
            objectName: "heldWaitError"
            width: parent.width
            spacing: Metrics.s2
            visible: !root.failed && root.passiveWait && root.waitingSeatError.length > 0

            Text {
                objectName: "heldWaitErrorLine"
                width: parent.width
                text: root.waitingSeatError
                wrapMode: Text.WordWrap
                color: Tokens.destructiveDefault
                font.family: Tokens.fontSansDefault
                font.pixelSize: Metrics.fontSm
                lineHeight: 1.4
            }

            Row {
                objectName: "heldWaitErrorReferenceRow"
                spacing: Metrics.s2
                visible: root.waitingSeatReference.length > 0

                Text {
                    text: qsTr("Reference")
                    color: Tokens.foregroundMutedDefault
                    font.family: Tokens.fontSansDefault
                    font.pixelSize: Metrics.fontSm
                }

                Text {
                    objectName: "heldWaitErrorReference"
                    text: root.waitingSeatReference
                    wrapMode: Text.NoWrap
                    color: Tokens.foregroundDefault
                    font.family: Tokens.fontMonoDefault
                    font.pixelSize: Metrics.fontSm
                }
            }
        }

        // A seat-hold refusal keeps the customer here with the server's own sentence and reference;
        // nothing about the Play changes and both controls are usable again (screens.md § 24).
        Column {
            id: seatHoldError
            objectName: "seatHoldError"
            width: parent.width
            spacing: Metrics.s2
            visible: !root.failed && root.seatHoldError.length > 0

            Text {
                objectName: "seatHoldErrorLine"
                width: parent.width
                text: root.seatHoldError
                wrapMode: Text.Wrap
                color: Tokens.destructiveDefault
                font.family: Tokens.fontSansDefault
                font.pixelSize: Metrics.fontSm
                lineHeight: 1.4
            }

            Text {
                objectName: "seatHoldErrorArabic"
                width: parent.width
                visible: text.length > 0
                text: root.seatHoldErrorArabic
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignLeft
                LayoutMirroring.enabled: false
                color: Tokens.destructiveDefault
                font.family: Tokens.fontArabicDefault
                font.pixelSize: Metrics.fontSm
                lineHeight: 1.4
            }

            Row {
                objectName: "seatHoldErrorReferenceRow"
                spacing: Metrics.s2
                visible: root.seatHoldReference.length > 0

                Text {
                    text: qsTr("Reference")
                    color: Tokens.foregroundMutedDefault
                    font.family: Tokens.fontSansDefault
                    font.pixelSize: Metrics.fontSm
                }

                Text {
                    objectName: "seatHoldErrorReference"
                    text: root.seatHoldReference
                    wrapMode: Text.NoWrap
                    color: Tokens.foregroundDefault
                    font.family: Tokens.fontMonoDefault
                    font.pixelSize: Metrics.fontSm
                }
            }
        }
    }

    // 3.68.0/ADR-0212 item 2: the Cancel fee warning. The server's per-Play fact says the fee
    // applies, so the question comes first and nothing reaches the server until `Cancel the Play`.
    Popup {
        id: bootCancelWarning
        objectName: "bootCancelWarning"
        // 08-17 / B7 + ADR-0212 item 2: the attempt and the fee flag the warning was opened for;
        // only a confirmation that still matches both sends.
        property string shownSessionId: ""
        property bool shownFeeApplies: false
        parent: Overlay.overlay
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        width: Math.min(parent ? parent.width - Metrics.s16 : 420, 420)
        height: warningContent.implicitHeight + Metrics.s8
        x: parent ? (parent.width - width) / 2 : 0
        y: parent ? (parent.height - height) / 2 : 0

        background: Rectangle {
            color: Tokens.surface2Default
            radius: Metrics.radiusMd
            border.width: 1
            border.color: Tokens.borderDefault
        }

        contentItem: Column {
            id: warningContent
            spacing: Metrics.s4

            Text {
                objectName: "bootCancelTitle"
                width: parent.width
                text: qsTr("Cancel this Play?")
                wrapMode: Text.Wrap
                color: Tokens.foregroundDefault
                font.family: Tokens.fontSansDefault
                font.pixelSize: Metrics.fontBody
                font.weight: Font.DemiBold
            }

            Text {
                objectName: "bootCancelWarningLine"
                width: parent.width
                text: qsTr("Your seat will be lost. Cancelling charges 5 wallet minutes, limited to your balance, and Play is locked for 60 seconds; a second Cancel within 10 minutes locks it for 10 minutes.")
                wrapMode: Text.Wrap
                color: Tokens.foregroundDefault
                font.family: Tokens.fontSansDefault
                font.pixelSize: Metrics.fontBody
                lineHeight: 1.4
            }

            Text {
                objectName: "bootCancelWarningLineArabic"
                width: parent.width
                text: qsTr("ستفقد مقعدك. سيتم خصم 5 دقائق من رصيدك، في حدود رصيدك المتاح، وسيُغلق زرّ اللعب لمدة 60 ثانية؛ والإلغاء الثاني خلال 10 دقائق يغلقه لمدة 10 دقائق.")
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignLeft
                LayoutMirroring.enabled: false
                color: Tokens.foregroundDefault
                font.family: Tokens.fontArabicDefault
                font.pixelSize: Metrics.fontBody
                lineHeight: 1.4
            }

            // ADR-0211 item 4a (copy.md:716-717): the waiver line, EN then AR in the same
            // non-mirrored LTR layout (ADR-0043).
            Text {
                objectName: "bootCancelWaiverLine"
                width: parent.width
                text: qsTr("If we detect the PC could not start your stream, you are not charged.")
                wrapMode: Text.Wrap
                color: Tokens.foregroundDefault
                font.family: Tokens.fontSansDefault
                font.pixelSize: Metrics.fontBody
                lineHeight: 1.4
            }

            Text {
                objectName: "bootCancelWaiverLineArabic"
                width: parent.width
                text: qsTr("إذا رصدنا تعذّر بدء البث على الجهاز، فلن يتم خصم أي مبلغ.")
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignLeft
                LayoutMirroring.enabled: false
                color: Tokens.foregroundDefault
                font.family: Tokens.fontArabicDefault
                font.pixelSize: Metrics.fontBody
                lineHeight: 1.4
            }

            SeatHubButton {
                animate: root.client ? root.client.animationEffects !== false : true
                id: bootCancelConfirmButton
                objectName: "bootCancelConfirmButton"
                width: parent.width
                variant: "destructive"
                text: qsTr("Cancel this Play (5 minutes)")
                readonly property string arabicText: qsTr("إلغاء التشغيل (5 دقائق)")
                implicitHeight: Math.max(Metrics.touchTarget,
                                         contentItem.implicitHeight + topPadding + bottomPadding)
                // With the 4px step as padding the two lines fit the existing 40/44px target, so no
                // popup grows (tst_ui_screens pins the button heights).
                topPadding: Metrics.s1
                bottomPadding: Metrics.s1
                Accessible.name: text + "\n" + arabicText
                contentItem: Column {
                    Text {
                        objectName: "bootCancelConfirmButtonEnglish"
                        width: parent.width
                        text: bootCancelConfirmButton.text
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        color: root.paidActionColor(bootCancelConfirmButton)
                        font.family: Tokens.fontSansDefault
                        font.pixelSize: Metrics.fontBody
                    }
                    Text {
                        objectName: "bootCancelConfirmButtonArabic"
                        width: parent.width
                        text: bootCancelConfirmButton.arabicText
                        textFormat: Text.PlainText
                        horizontalAlignment: Text.AlignHCenter
                        LayoutMirroring.enabled: false
                        wrapMode: Text.Wrap
                        color: root.paidActionColor(bootCancelConfirmButton)
                        font.family: Tokens.fontArabicDefault
                        font.pixelSize: Metrics.fontBody
                    }
                }

                onClicked: {
                    bootCancelWarning.close();
                    root.client.confirmBootCancel(Window.window, bootCancelWarning.shownSessionId, bootCancelWarning.shownFeeApplies);
                }
            }

            SeatHubButton {
                animate: root.client ? root.client.animationEffects !== false : true
                id: bootCancelKeepButton
                objectName: "bootCancelKeepButton"
                width: parent.width
                variant: "ghost"
                text: qsTr("Keep waiting")
                readonly property string arabicText: qsTr("مواصلة الانتظار")
                implicitHeight: Math.max(Metrics.pointerTarget,
                                         contentItem.implicitHeight + topPadding + bottomPadding)
                // With the 4px step as padding the two lines fit the existing 40/44px target, so no
                // popup grows (tst_ui_screens pins the button heights).
                topPadding: Metrics.s1
                bottomPadding: Metrics.s1
                Accessible.name: text + "\n" + arabicText
                contentItem: Column {
                    Text {
                        objectName: "bootCancelKeepButtonEnglish"
                        width: parent.width
                        text: bootCancelKeepButton.text
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        color: root.paidActionColor(bootCancelKeepButton)
                        font.family: Tokens.fontSansDefault
                        font.pixelSize: Metrics.fontCaption
                    }
                    Text {
                        objectName: "bootCancelKeepButtonArabic"
                        width: parent.width
                        text: bootCancelKeepButton.arabicText
                        textFormat: Text.PlainText
                        horizontalAlignment: Text.AlignHCenter
                        LayoutMirroring.enabled: false
                        wrapMode: Text.Wrap
                        color: root.paidActionColor(bootCancelKeepButton)
                        font.family: Tokens.fontArabicDefault
                        font.pixelSize: Metrics.fontCaption
                    }
                }

                onClicked: bootCancelWarning.close()
            }
        }
    }

    // H12 / ADR-0203 AM-4: the pre-READY `End this hold?` popup for a seat this device recovered.
    // The title and the two actions are the Home popup's (copy.md:721-727); 3.68.0/ADR-0212 item 2
    // (B3-08) picks the fee or free body from the server's per-Play fact, whatever the start path.
    Popup {
        id: endHeldWaitPopup
        objectName: "endHeldWaitPopup"
        // 08-17 / B7 + ADR-0212 item 2: the waiting seat and the fee flag this popup showed; the
        // confirmation hands them back unchanged.
        property string shownSessionId: ""
        property string shownStartPath: ""
        property int shownMinutes: 0
        property bool shownNoLimit: false
        property string shownBillingFrom: ""
        property bool shownFeeApplies: false
        parent: Overlay.overlay
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        width: Math.min(parent ? parent.width - Metrics.s16 : 420, 420)
        height: endHeldWaitContent.implicitHeight + Metrics.s8
        x: parent ? (parent.width - width) / 2 : 0
        y: parent ? (parent.height - height) / 2 : 0

        background: Rectangle {
            color: Tokens.surface2Default
            radius: Metrics.radiusMd
            border.width: 1
            border.color: Tokens.borderDefault
        }

        contentItem: Column {
            id: endHeldWaitContent
            spacing: Metrics.s4

            Text {
                objectName: "endHeldWaitTitle"
                width: parent.width
                text: qsTr("End this hold?")
                wrapMode: Text.WordWrap
                color: Tokens.foregroundDefault
                font.family: Tokens.fontSansDefault
                font.pixelSize: Metrics.fontH3
                lineHeight: 1.3
            }

            Text {
                objectName: "endHeldWaitBody"
                width: parent.width
                text: endHeldWaitPopup.shownFeeApplies
                      ? qsTr("Ending it gives up your seat and stops the hold now. Cancelling charges 5 wallet minutes, limited to your balance, and Play is locked for 60 seconds; a second Cancel within 10 minutes locks it for 10 minutes.")
                      : qsTr("Ending it gives up your place in line.")
                wrapMode: Text.WordWrap
                color: Tokens.foregroundMutedDefault
                font.family: Tokens.fontSansDefault
                font.pixelSize: Metrics.fontBody
                lineHeight: 1.4
            }

            Text {
                objectName: "endHeldWaitBodyArabic"
                width: parent.width
                text: endHeldWaitPopup.shownFeeApplies
                      ? qsTr("إنهاء الحجز يعني التخلي عن مقعدك وإيقافه الآن. سيتم خصم 5 دقائق من رصيدك، في حدود رصيدك المتاح، وسيُغلق زرّ اللعب لمدة 60 ثانية؛ والإلغاء الثاني خلال 10 دقائق يغلقه لمدة 10 دقائق.")
                      : qsTr("إنهاؤه يعني التخلي عن مكانك في قائمة الانتظار.")
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignLeft
                LayoutMirroring.enabled: false
                color: Tokens.foregroundMutedDefault
                font.family: Tokens.fontArabicDefault
                font.pixelSize: Metrics.fontBody
                lineHeight: 1.4
            }

            // screens.md:1397 / copy.md:716-717: a fee warning carries the same waiver line as the
            // Cancel confirmation. A free wait has no fee to waive, so it has none.
            Text {
                objectName: "endHeldWaitWaiver"
                visible: endHeldWaitPopup.shownFeeApplies
                width: parent.width
                text: qsTr("If we detect the PC could not start your stream, you are not charged.")
                wrapMode: Text.WordWrap
                color: Tokens.foregroundMutedDefault
                font.family: Tokens.fontSansDefault
                font.pixelSize: Metrics.fontBody
                lineHeight: 1.4
            }

            Text {
                objectName: "endHeldWaitWaiverArabic"
                visible: endHeldWaitPopup.shownFeeApplies
                width: parent.width
                text: qsTr("إذا رصدنا تعذّر بدء البث على الجهاز، فلن يتم خصم أي مبلغ.")
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignLeft
                LayoutMirroring.enabled: false
                color: Tokens.foregroundMutedDefault
                font.family: Tokens.fontArabicDefault
                font.pixelSize: Metrics.fontBody
                lineHeight: 1.4
            }

            SeatHubButton {
                animate: root.client ? root.client.animationEffects !== false : true
                id: endHeldWaitConfirmButton
                objectName: "endHeldWaitConfirmButton"
                width: parent.width
                variant: "destructive"
                text: endHeldWaitPopup.shownFeeApplies
                      ? qsTr("End hold (5 minutes)")
                      : qsTr("End hold")
                readonly property string arabicText: endHeldWaitPopup.shownFeeApplies
                                                     ? qsTr("إنهاء الحجز (5 دقائق)")
                                                     : qsTr("إنهاء الحجز")
                implicitHeight: Math.max(Metrics.touchTarget,
                                         contentItem.implicitHeight + topPadding + bottomPadding)
                // With the 4px step as padding the two lines fit the existing 40/44px target, so no
                // popup grows (tst_ui_screens pins the button heights).
                topPadding: Metrics.s1
                bottomPadding: Metrics.s1
                Accessible.name: text + "\n" + arabicText
                contentItem: Column {
                    Text {
                        objectName: "endHeldWaitConfirmButtonEnglish"
                        width: parent.width
                        text: endHeldWaitConfirmButton.text
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        color: root.paidActionColor(endHeldWaitConfirmButton)
                        font.family: Tokens.fontSansDefault
                        font.pixelSize: Metrics.fontBody
                    }
                    Text {
                        objectName: "endHeldWaitConfirmButtonArabic"
                        width: parent.width
                        text: endHeldWaitConfirmButton.arabicText
                        textFormat: Text.PlainText
                        horizontalAlignment: Text.AlignHCenter
                        LayoutMirroring.enabled: false
                        wrapMode: Text.Wrap
                        color: root.paidActionColor(endHeldWaitConfirmButton)
                        font.family: Tokens.fontArabicDefault
                        font.pixelSize: Metrics.fontBody
                    }
                }

                onClicked: {
                    endHeldWaitPopup.close();
                    root.client.releaseHeldWait(endHeldWaitPopup.shownSessionId, endHeldWaitPopup.shownStartPath, endHeldWaitPopup.shownMinutes, endHeldWaitPopup.shownNoLimit, endHeldWaitPopup.shownBillingFrom, endHeldWaitPopup.shownFeeApplies);
                }
            }

            SeatHubButton {
                animate: root.client ? root.client.animationEffects !== false : true
                id: endHeldWaitKeepButton
                objectName: "endHeldWaitKeepButton"
                width: parent.width
                variant: "ghost"
                text: qsTr("Keep it")
                readonly property string arabicText: qsTr("الإبقاء عليه")
                implicitHeight: Math.max(Metrics.pointerTarget,
                                         contentItem.implicitHeight + topPadding + bottomPadding)
                // With the 4px step as padding the two lines fit the existing 40/44px target, so no
                // popup grows (tst_ui_screens pins the button heights).
                topPadding: Metrics.s1
                bottomPadding: Metrics.s1
                Accessible.name: text + "\n" + arabicText
                contentItem: Column {
                    Text {
                        objectName: "endHeldWaitKeepButtonEnglish"
                        width: parent.width
                        text: endHeldWaitKeepButton.text
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        color: root.paidActionColor(endHeldWaitKeepButton)
                        font.family: Tokens.fontSansDefault
                        font.pixelSize: Metrics.fontCaption
                    }
                    Text {
                        objectName: "endHeldWaitKeepButtonArabic"
                        width: parent.width
                        text: endHeldWaitKeepButton.arabicText
                        textFormat: Text.PlainText
                        horizontalAlignment: Text.AlignHCenter
                        LayoutMirroring.enabled: false
                        wrapMode: Text.Wrap
                        color: root.paidActionColor(endHeldWaitKeepButton)
                        font.family: Tokens.fontArabicDefault
                        font.pixelSize: Metrics.fontCaption
                    }
                }

                onClicked: endHeldWaitPopup.close()
            }
        }
    }

    // 3.59.0/ADR-0203 AD-8: one popup with the four lengths and the note that says where the time
    // comes from. Pressing a length sends the customer's own choice; no length is preselected.
    Popup {
        id: seatHoldPopup
        objectName: "seatHoldPopup"
        parent: Overlay.overlay
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        width: Math.min(parent ? parent.width - Metrics.s16 : 420, 420)
        height: seatHoldContent.implicitHeight + Metrics.s8
        x: parent ? (parent.width - width) / 2 : 0
        y: parent ? (parent.height - height) / 2 : 0

        background: Rectangle {
            color: Tokens.surface2Default
            radius: Metrics.radiusMd
            border.width: 1
            border.color: Tokens.borderDefault
        }

        contentItem: Column {
            id: seatHoldContent
            spacing: Metrics.s4

            Text {
                objectName: "seatHoldTitle"
                width: parent.width
                text: qsTr("Hold my seat")
                wrapMode: Text.Wrap
                color: Tokens.foregroundDefault
                font.family: Tokens.fontSansDefault
                font.pixelSize: Metrics.fontBody
                font.weight: Font.DemiBold
            }

            Text {
                objectName: "seatHoldBody"
                width: parent.width
                text: qsTr("We can hold your seat until you come back. A PC will be switched on and wait for you.")
                wrapMode: Text.Wrap
                color: Tokens.foregroundDefault
                font.family: Tokens.fontSansDefault
                font.pixelSize: Metrics.fontBody
                lineHeight: 1.4
            }

            Text {
                objectName: "seatHoldBodyArabic"
                width: parent.width
                text: qsTr("يمكننا الاحتفاظ بمقعدك حتى تعود. سيتم تشغيل جهاز كمبيوتر وينتظرك.")
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignLeft
                LayoutMirroring.enabled: false
                color: Tokens.foregroundDefault
                font.family: Tokens.fontArabicDefault
                font.pixelSize: Metrics.fontBody
                lineHeight: 1.4
            }

            Text {
                objectName: "seatHoldNote"
                width: parent.width
                text: qsTr("Waiting is free. The time you choose is a limit, not an advance charge: billing starts when your PC is ready, up to that time or until your balance runs out.")
                wrapMode: Text.Wrap
                color: Tokens.foregroundMutedDefault
                font.family: Tokens.fontSansDefault
                font.pixelSize: Metrics.fontSm
                lineHeight: 1.4
            }

            Text {
                objectName: "seatHoldNoteArabic"
                width: parent.width
                text: qsTr("الانتظار مجاني. المدة التي تختارها حدّ أقصى لا يُخصم مقدّمًا: يبدأ الخصم من رصيدك عندما يصبح جهازك جاهزًا، إلى حدّ تلك المدة أو حتى ينفد رصيدك.")
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignLeft
                LayoutMirroring.enabled: false
                color: Tokens.foregroundMutedDefault
                font.family: Tokens.fontArabicDefault
                font.pixelSize: Metrics.fontSm
                lineHeight: 1.4
            }

            SeatHubButton {
                animate: root.client ? root.client.animationEffects !== false : true
                id: seatHold10Button
                objectName: "seatHold10Button"
                width: parent.width
                variant: "ghost"
                text: qsTr("10 minutes")
                readonly property string arabicText: qsTr("10 دقائق")
                implicitHeight: Math.max(Metrics.pointerTarget,
                                         contentItem.implicitHeight + topPadding + bottomPadding)
                // With the 4px step as padding the two lines fit the existing 40/44px target, so no
                // popup grows (tst_ui_screens pins the button heights).
                topPadding: Metrics.s1
                bottomPadding: Metrics.s1
                Accessible.name: text + "\n" + arabicText
                contentItem: Column {
                    Text {
                        objectName: "seatHold10ButtonEnglish"
                        width: parent.width
                        text: seatHold10Button.text
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        color: root.paidActionColor(seatHold10Button)
                        font.family: Tokens.fontSansDefault
                        font.pixelSize: Metrics.fontCaption
                    }
                    Text {
                        objectName: "seatHold10ButtonArabic"
                        width: parent.width
                        text: seatHold10Button.arabicText
                        textFormat: Text.PlainText
                        horizontalAlignment: Text.AlignHCenter
                        LayoutMirroring.enabled: false
                        wrapMode: Text.Wrap
                        color: root.paidActionColor(seatHold10Button)
                        font.family: Tokens.fontArabicDefault
                        font.pixelSize: Metrics.fontCaption
                    }
                }

                onClicked: {
                    seatHoldPopup.close();
                    root.client.requestSeatHold(10);
                }
            }

            SeatHubButton {
                animate: root.client ? root.client.animationEffects !== false : true
                id: seatHold30Button
                objectName: "seatHold30Button"
                width: parent.width
                variant: "ghost"
                text: qsTr("30 minutes")
                readonly property string arabicText: qsTr("30 دقيقة")
                implicitHeight: Math.max(Metrics.pointerTarget,
                                         contentItem.implicitHeight + topPadding + bottomPadding)
                // With the 4px step as padding the two lines fit the existing 40/44px target, so no
                // popup grows (tst_ui_screens pins the button heights).
                topPadding: Metrics.s1
                bottomPadding: Metrics.s1
                Accessible.name: text + "\n" + arabicText
                contentItem: Column {
                    Text {
                        objectName: "seatHold30ButtonEnglish"
                        width: parent.width
                        text: seatHold30Button.text
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        color: root.paidActionColor(seatHold30Button)
                        font.family: Tokens.fontSansDefault
                        font.pixelSize: Metrics.fontCaption
                    }
                    Text {
                        objectName: "seatHold30ButtonArabic"
                        width: parent.width
                        text: seatHold30Button.arabicText
                        textFormat: Text.PlainText
                        horizontalAlignment: Text.AlignHCenter
                        LayoutMirroring.enabled: false
                        wrapMode: Text.Wrap
                        color: root.paidActionColor(seatHold30Button)
                        font.family: Tokens.fontArabicDefault
                        font.pixelSize: Metrics.fontCaption
                    }
                }

                onClicked: {
                    seatHoldPopup.close();
                    root.client.requestSeatHold(30);
                }
            }

            SeatHubButton {
                animate: root.client ? root.client.animationEffects !== false : true
                id: seatHold60Button
                objectName: "seatHold60Button"
                width: parent.width
                variant: "ghost"
                text: qsTr("1 hour")
                readonly property string arabicText: qsTr("ساعة واحدة")
                implicitHeight: Math.max(Metrics.pointerTarget,
                                         contentItem.implicitHeight + topPadding + bottomPadding)
                // With the 4px step as padding the two lines fit the existing 40/44px target, so no
                // popup grows (tst_ui_screens pins the button heights).
                topPadding: Metrics.s1
                bottomPadding: Metrics.s1
                Accessible.name: text + "\n" + arabicText
                contentItem: Column {
                    Text {
                        objectName: "seatHold60ButtonEnglish"
                        width: parent.width
                        text: seatHold60Button.text
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        color: root.paidActionColor(seatHold60Button)
                        font.family: Tokens.fontSansDefault
                        font.pixelSize: Metrics.fontCaption
                    }
                    Text {
                        objectName: "seatHold60ButtonArabic"
                        width: parent.width
                        text: seatHold60Button.arabicText
                        textFormat: Text.PlainText
                        horizontalAlignment: Text.AlignHCenter
                        LayoutMirroring.enabled: false
                        wrapMode: Text.Wrap
                        color: root.paidActionColor(seatHold60Button)
                        font.family: Tokens.fontArabicDefault
                        font.pixelSize: Metrics.fontCaption
                    }
                }

                onClicked: {
                    seatHoldPopup.close();
                    root.client.requestSeatHold(60);
                }
            }

            SeatHubButton {
                animate: root.client ? root.client.animationEffects !== false : true
                id: seatHoldNoLimitButton
                objectName: "seatHoldNoLimitButton"
                width: parent.width
                variant: "ghost"
                text: qsTr("No limit")
                readonly property string arabicText: qsTr("بلا حد")
                implicitHeight: Math.max(Metrics.pointerTarget,
                                         contentItem.implicitHeight + topPadding + bottomPadding)
                // With the 4px step as padding the two lines fit the existing 40/44px target, so no
                // popup grows (tst_ui_screens pins the button heights).
                topPadding: Metrics.s1
                bottomPadding: Metrics.s1
                Accessible.name: text + "\n" + arabicText
                contentItem: Column {
                    Text {
                        objectName: "seatHoldNoLimitButtonEnglish"
                        width: parent.width
                        text: seatHoldNoLimitButton.text
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        color: root.paidActionColor(seatHoldNoLimitButton)
                        font.family: Tokens.fontSansDefault
                        font.pixelSize: Metrics.fontCaption
                    }
                    Text {
                        objectName: "seatHoldNoLimitButtonArabic"
                        width: parent.width
                        text: seatHoldNoLimitButton.arabicText
                        textFormat: Text.PlainText
                        horizontalAlignment: Text.AlignHCenter
                        LayoutMirroring.enabled: false
                        wrapMode: Text.Wrap
                        color: root.paidActionColor(seatHoldNoLimitButton)
                        font.family: Tokens.fontArabicDefault
                        font.pixelSize: Metrics.fontCaption
                    }
                }

                onClicked: {
                    seatHoldPopup.close();
                    root.client.requestSeatHoldNoLimit();
                }
            }

            SeatHubButton {
                animate: root.client ? root.client.animationEffects !== false : true
                id: seatHoldKeepButton
                objectName: "seatHoldKeepButton"
                width: parent.width
                variant: "ghost"
                text: qsTr("Keep waiting")
                readonly property string arabicText: qsTr("مواصلة الانتظار")
                implicitHeight: Math.max(Metrics.pointerTarget,
                                         contentItem.implicitHeight + topPadding + bottomPadding)
                // With the 4px step as padding the two lines fit the existing 40/44px target, so no
                // popup grows (tst_ui_screens pins the button heights).
                topPadding: Metrics.s1
                bottomPadding: Metrics.s1
                Accessible.name: text + "\n" + arabicText
                contentItem: Column {
                    Text {
                        objectName: "seatHoldKeepButtonEnglish"
                        width: parent.width
                        text: seatHoldKeepButton.text
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        color: root.paidActionColor(seatHoldKeepButton)
                        font.family: Tokens.fontSansDefault
                        font.pixelSize: Metrics.fontCaption
                    }
                    Text {
                        objectName: "seatHoldKeepButtonArabic"
                        width: parent.width
                        text: seatHoldKeepButton.arabicText
                        textFormat: Text.PlainText
                        horizontalAlignment: Text.AlignHCenter
                        LayoutMirroring.enabled: false
                        wrapMode: Text.Wrap
                        color: root.paidActionColor(seatHoldKeepButton)
                        font.family: Tokens.fontArabicDefault
                        font.pixelSize: Metrics.fontCaption
                    }
                }

                onClicked: seatHoldPopup.close()
            }
        }
    }
}
