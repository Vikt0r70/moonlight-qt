import QtQuick
import QtQuick.Controls
import SeatHub.Tokens 1.0

// The signed-in home: one large Play control and, at most, one honest line (`docs/spec/screens.md`
// §23, `05-UI-SPEC` "Home"; CUST-03, CUST-04, D-19, D-20). The header above it (`AppHeader`, wired
// in `main.qml`) carries the balance and the menu, so this screen holds neither.
//
// Every state §23 requires is here (audit F1):
//
//   ready     nothing but Play. An ordinary Play starts a NEW session: nothing here reattaches an
//             earlier session after a sign-in, restart, close or crash. The one exception is a live
//             hold (ADR-0189): while the account carries one, Play reads `Resume` and takes back the
//             held PC without a new charge, and the hold card's one action is `End hold`. When the
//             previous session ended, its end reason sits above Play as one quiet sentence.
//   checking  `client.homeStatus` is "checking": Play has been pressed and the control plane is being
//             asked for a rig. The line names the thing loading (copy.md §5) and Play is busy.
//   previous_ending  C-SAMEPLAY: Play was pressed while this account's own old rental was still held;
//             the server ended it at once and answered the retryable `PREVIOUS_SESSION_ENDING`, and
//             the client repeats the same Play until the rig has finished closing it. Play stays
//             busy and the line reads `Ending your previous session…`.
//   busy      the control plane said nothing is free. The deck's one sentence and nothing more: no
//             count, no position in a line, no rig detail and no offer of a notification (CUST-04,
//             CUST-02, D-20). Play stays the one action: pressing it asks again.
//   refused   the control plane answered and refused in its own words (the balance floor, or a
//             session the customer already has). That sentence is shown as the server wrote it, its
//             reference in mono after it, and a quiet top-up control sits under Play. The client
//             holds no balance threshold of its own: whether a customer may start is only ever the
//             server's answer (CUST-10, D-19).
//   offline   the control plane could not be reached. The deck's full offline sentence sits above
//             Play, the balance element in the header reads `last known`, and Play stays pressable.
//   error     any other server error is the error view, not a state of this screen.
//
// Exactly one control is bright: Play. The top-up control is a quiet (ghost) one. The signed-in identity
// and Sign out live on the profile (`ProfileScreen.qml`), reached from the header's menu (CUST-08).
//
// Long sentences wrap inside the column, and a reference code is never broken across lines.
Item {
    id: root

    /// The SeatHubClient facade. The only object this screen may talk to (D-35).
    property var client

    readonly property string status: client && client.homeStatus !== undefined
                                     ? String(client.homeStatus) : "ready"
    readonly property bool checking: root.status === "checking"
    // C-SAMEPLAY: the Play that answered `PREVIOUS_SESSION_ENDING` is being repeated.
    readonly property bool previousEnding: root.status === "previous_ending"
    readonly property bool refused: root.status === "refused"
    readonly property bool ending: root.status === "ending"

    // C-RECONNECT: the offline state's own scheduled wait (the live-updates retry or the 10 s
    // fallback read), published by the client once a second - never a client-side timer.
    readonly property int retrySeconds: root.client ? root.client.liveRetrySeconds : -1

    // The one line above Play for the states that have one. `copy.md` §Play flow gives the first two
    // and §Support & errors the third, each verbatim.
    readonly property string stateLine: {
        if (root.status === "checking")
            return qsTr("Checking availability…")
        if (root.status === "previous_ending")
            return qsTr("Ending your previous session…")
        if (root.status === "busy")
            return qsTr("None available right now.")
        if (root.status === "offline")
            return qsTr("Can't reach RentaPC right now. Showing the last known balance.")
        return ""
    }

    // The server's own words for a refusal, and its ADR-0008 reference.
    readonly property string refusalText: (client && client.failure && client.failure.error)
                                          ? String(client.failure.error) : ""
    readonly property string refusalReference: (client && client.reference)
                                               ? String(client.reference) : ""
    // v2.0 03-06 (REQ-CUST01, ADR-0147/ADR-0043): the Arabic line of the last session's outcome, and
    // whether that outcome offers support. Same one layout, no mirroring.
    readonly property string arabicOutcome: (client && client.endReasonTextArabic)
                                            ? String(client.endReasonTextArabic) : ""
    readonly property bool contactSupport: client && client.contactSupportVisible === true
    // The account's number is saved and it waits for an operator to activate it.
    readonly property bool accountWaiting: client !== undefined && client !== null
                                           && client.accountWaiting === true

    // ADR-0187 AD-2: the held PC. There is no countdown and no client clock; the next account frame
    // or the first `hold_expired` is what clears a stale hold.
    readonly property bool hasReturnHold: client !== undefined && client !== null
                                          && client.hasReturnHold === true
    readonly property bool returnHoldPaid: root.hasReturnHold && client.returnHoldPaid === true
    readonly property string accountPhase: client && client.accountStatus !== undefined
                                           ? String(client.accountStatus) : ""
    readonly property bool accountPending: root.accountPhase === "loading"
    readonly property bool accountFailed: root.accountPhase === "error"

    // CUST-26 / CONT-02: the operator's live public content. A slot is shown only while it holds
    // text; an absent slot is no content and an authored-empty one stays empty (the facade never
    // substitutes client wording for either). Support hours are shown only once a read succeeded, so
    // loading or a failed read leaves nothing looking current.
    readonly property bool publicContentReady: client !== undefined && client !== null
                                                && client.publicContentStatus === "ready"
    // D3 (0.1.47): support hours are account information, not optional published copy. Returning
    // Home from Connecting asks for a fresh read, so the first frame carries `loading` while the
    // facade still holds the answered text; the line stays on screen instead of blinking out.
    readonly property bool supportKeptWhileLoading: client !== undefined && client !== null
                                                    && client.publicContentStatus === "loading"
    readonly property string publicGreeting: root.client && root.client.publicGreetingText
                                             ? String(root.client.publicGreetingText) : ""
    readonly property string publicGreetingArabic: root.client && root.client.publicGreetingTextArabic
                                                   ? String(root.client.publicGreetingTextArabic) : ""
    readonly property string publicNotice: root.client && root.client.publicNoticeText
                                           ? String(root.client.publicNoticeText) : ""
    readonly property string publicNoticeArabic: root.client && root.client.publicNoticeTextArabic
                                                 ? String(root.client.publicNoticeTextArabic) : ""

    // W7-11 CR-05: the fixed controls are measured once they exist (their heights depend on wrap
    // and state), so the optional published copy is bounded by what is left and Play stays on
    // screen at the minimum window (960x640, under the 64px header). Until the measurement lands,
    // the optional region takes no height.
    property bool fixedControlsReady: false

    // WR-01 / screens.md § 24 (paid-prompt action labels): the one colour rule for a paid action
    // label, the same rule ConnectingScreen uses for its bilingual paid prompts.
    function paidActionColor(button) {
        if (!button.enabled) {
            return Tokens.foregroundMutedDefault;
        }
        if (button.isDestructive) {
            return Tokens.destructiveForegroundDefault;
        }
        return button.isGhost ? Tokens.foregroundMutedDefault : Tokens.primaryForegroundDefault;
    }

    // Home is rebuilt whenever the app leaves and returns to it (`main.qml` swaps the Loader), so
    // this is the entry read. Coming back to the window while Home is open is the second moment.
    // One read per moment: no timer and no poll.
    Component.onCompleted: if (root.client) root.client.refreshPublicContent()
    Connections {
        target: root.Window.window
        function onActiveChanged() {
            if (root.Window.window && root.Window.window.active && root.client)
                root.client.refreshPublicContent()
        }
    }

    Column {
        anchors.centerIn: parent
        spacing: Metrics.s6
        width: Math.min(parent.width - Metrics.s16, 420)

        // CUST-26 / CONT-02 (W7-11 CR-05): the optional published copy lives in its own clipped,
        // bounded region. It takes only what the fixed controls leave on screen, so long operator
        // text scrolls here and never pushes Play off a 960x640 window. No copy means no space.
        Item {
            id: publicContentViewport
            width: parent.width
            height: publicContentScroll.height

        Flickable {
            id: publicContentScroll
            objectName: "publicContentScroll"
            width: parent.width
            // A component with no window yet (the QML suite's own inspection path) has no layout to
            // measure; one logical pixel keeps its content reachable for property reads. A real
            // window always takes the measured branch and the clipped, bounded height.
            height: root.Window.window && root.fixedControlsReady
                    ? Math.min(publicContentColumn.implicitHeight,
                               Math.max(0, root.height - (Metrics.s8 * 2)
                                           - fixedControls.implicitHeight - Metrics.s6))
                    : (root.publicContentReady ? 1 : 0)
            contentWidth: width
            contentHeight: publicContentColumn.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            visible: height > 0 || root.publicContentReady
            // ui.md §9: the overflow copy joins keyboard traversal only while there is more to
            // read, and it never takes focus on entry. Qt refuses to clear activeFocusOnTab on the
            // item that holds focus, so hand focus to Play first and only then leave the chain.
            activeFocusOnTab: false
            readonly property bool scrollable: contentHeight > height
            // Play is disabled while a start is checking, so hand focus to the first visible enabled
            // action instead of dropping the ring; only clear when Home offers none.
            function handOffFocus() {
                if (playButton.enabled) {
                    playButton.forceActiveFocus()
                } else if (contactSupportButton.visible && contactSupportButton.enabled) {
                    contactSupportButton.forceActiveFocus()
                } else if (topUpButton.visible && topUpButton.enabled) {
                    topUpButton.forceActiveFocus()
                } else if (offlineTryNow.visible && offlineTryNow.enabled) {
                    offlineTryNow.forceActiveFocus()
                } else {
                    publicContentScroll.focus = false
                }
            }
            onScrollableChanged: {
                if (scrollable) {
                    activeFocusOnTab = true
                    return
                }
                if (activeFocus)
                    handOffFocus()
                activeFocusOnTab = false
            }

            Keys.onPressed: function(event) {
                const maxY = Math.max(0, contentHeight - height)
                if (maxY <= 0) {
                    return
                }
                let nextY = contentY
                if (event.key === Qt.Key_Down) {
                    nextY = contentY + Metrics.fontBody
                } else if (event.key === Qt.Key_Up) {
                    nextY = contentY - Metrics.fontBody
                } else if (event.key === Qt.Key_PageDown) {
                    nextY = contentY + height
                } else if (event.key === Qt.Key_PageUp) {
                    nextY = contentY - height
                } else if (event.key === Qt.Key_Home) {
                    nextY = 0
                } else if (event.key === Qt.Key_End) {
                    nextY = maxY
                } else {
                    return
                }
                contentY = Math.max(0, Math.min(maxY, nextY))
                event.accepted = true
            }

            ScrollBar.vertical: ScrollBar {
                id: publicContentScrollBar
                objectName: "publicContentScrollBar"
                policy: publicContentScroll.contentHeight > publicContentScroll.height
                        ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
            }

            Column {
                id: publicContentColumn
                objectName: "publicContentColumn"
                // The attached bar is drawn inside the Flickable's own bounds, over the text. Reserve
                // its width only while it is shown so wrapped lines never end under it.
                width: publicContentScroll.width
                       - (publicContentScrollBar.visible ? publicContentScrollBar.implicitWidth : 0)
                spacing: Metrics.s6

        // CUST-26 / CONT-02: the operator's current greeting and notice, exactly as authored, in
        // both scripts and one non-mirrored layout (ADR-0043). Plain text only: nothing here can
        // become a link, a control or rich text. Empty means no element and no gap. A previous
        // read's copy is hidden while the next one loads, so stale words never look current.
        Text {
            objectName: "publicGreetingLine"
            width: parent.width
            visible: root.publicContentReady && text.length > 0
            text: root.publicGreeting
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: Tokens.foregroundDefault
            font.family: Tokens.fontSansDefault
            font.pixelSize: Metrics.fontBody
        }

        Text {
            objectName: "publicGreetingLineArabic"
            width: parent.width
            visible: root.publicContentReady && text.length > 0
            text: root.publicGreetingArabic
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignLeft
            LayoutMirroring.enabled: false
            color: Tokens.foregroundDefault
            font.family: Tokens.fontArabicDefault
            font.pixelSize: Metrics.fontBody
        }

        Text {
            objectName: "publicNoticeLine"
            width: parent.width
            visible: root.publicContentReady && text.length > 0
            text: root.publicNotice
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: Tokens.foregroundMutedDefault
            font.family: Tokens.fontSansDefault
            font.pixelSize: Metrics.fontBody
        }

        Text {
            objectName: "publicNoticeLineArabic"
            width: parent.width
            visible: root.publicContentReady && text.length > 0
            text: root.publicNoticeArabic
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignLeft
            LayoutMirroring.enabled: false
            color: Tokens.foregroundMutedDefault
            font.family: Tokens.fontArabicDefault
            font.pixelSize: Metrics.fontBody
        }

        // CUST-26 / CONT-02: the server's support availability and the supplied local change time.
        // Every line is the facade's text, verbatim and plain; the PC never computes hours, converts
        // the instant to its own clock, or writes a replacement line. The two optional pairs (the
        // operator's copy and a holiday override) appear only while the server carries them.
        Column {
            id: supportHours
            objectName: "supportHours"
            width: parent.width
            spacing: Metrics.s1
            visible: (root.publicContentReady || root.supportKeptWhileLoading)
                     && supportHours.supportAvailability.length > 0

            readonly property string supportAvailability: root.client
                && root.client.supportAvailabilityText
                ? String(root.client.supportAvailabilityText) : ""

            Text {
                objectName: "supportStatusLine"
                width: parent.width
                visible: text.length > 0
                text: supportHours.supportAvailability
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: Tokens.foregroundMutedDefault
                font.family: Tokens.fontSansDefault
                font.pixelSize: Metrics.fontBody
            }

            Text {
                objectName: "supportCopyLine"
                width: parent.width
                visible: text.length > 0
                text: root.client && root.client.supportCopyText
                      ? String(root.client.supportCopyText) : ""
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: Tokens.foregroundMutedDefault
                font.family: Tokens.fontSansDefault
                font.pixelSize: Metrics.fontBody
            }

            Text {
                objectName: "supportCopyLineArabic"
                width: parent.width
                visible: text.length > 0
                text: root.client && root.client.supportCopyTextArabic
                      ? String(root.client.supportCopyTextArabic) : ""
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignLeft
                LayoutMirroring.enabled: false
                color: Tokens.foregroundMutedDefault
                font.family: Tokens.fontArabicDefault
                font.pixelSize: Metrics.fontBody
            }

            Text {
                objectName: "supportHolidayLine"
                width: parent.width
                visible: text.length > 0
                text: root.client && root.client.supportHolidayText
                      ? String(root.client.supportHolidayText) : ""
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: Tokens.foregroundMutedDefault
                font.family: Tokens.fontSansDefault
                font.pixelSize: Metrics.fontBody
            }

            Text {
                objectName: "supportHolidayLineArabic"
                width: parent.width
                visible: text.length > 0
                text: root.client && root.client.supportHolidayTextArabic
                      ? String(root.client.supportHolidayTextArabic) : ""
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignLeft
                LayoutMirroring.enabled: false
                color: Tokens.foregroundMutedDefault
                font.family: Tokens.fontArabicDefault
                font.pixelSize: Metrics.fontBody
            }
            }
        }
        }

        // ui.md §9: 2px focus ring at a 2px offset. It is a sibling of the clipped viewport so
        // scrolling content never moves it and the ring is never clipped.
        Rectangle {
            objectName: "publicContentFocusRing"
            anchors.fill: publicContentScroll
            anchors.margins: -4
            visible: publicContentScroll.activeFocus
                     && publicContentScroll.height > 0
                     && publicContentScroll.scrollable
            color: "transparent"
            border.width: 2
            border.color: Tokens.focusDefault
            radius: Metrics.radiusSm
            z: 2
        }
        }

        Column {
            id: fixedControls
            width: parent.width
            spacing: Metrics.s6
            Component.onCompleted: root.fixedControlsReady = true

        // Moonlight's own message for a stream it ended (ADR-0091), exactly as the engine wrote it.
        // Plain text: it is engine wording, never markup. Hidden when there is none.
        Text {
            id: engineEndMessageText
            objectName: "engineEndMessageLine"
            width: parent.width
            visible: text.length > 0
            text: root.client && root.client.engineEndMessage ? String(root.client.engineEndMessage) : ""
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: Tokens.foregroundMutedDefault
            font.family: Tokens.fontSansDefault
            font.pixelSize: Metrics.fontBody
        }

        // The last session's end reason, from copy.md §Session end reasons (audit E10). One quiet
        // sentence that wraps, so it reflows instead of clipping at 960x640, and it clears the moment
        // the next session starts.
        Text {
            id: endReasonText
            objectName: "endReasonLine"
            width: parent.width
            visible: text.length > 0
            text: root.client && root.client.endReasonText ? String(root.client.endReasonText) : ""
            textFormat: Text.StyledText
            wrapMode: Text.Wrap
            color: Tokens.foregroundMutedDefault
            font.family: Tokens.fontSansDefault
            font.pixelSize: Metrics.fontBody
        }

        // v2.0 03-06 (REQ-CUST01, ADR-0147/ADR-0043): the Arabic line of the same outcome, in the
        // tokens' Arabic family, under the English one and on the same left edge. Empty means no
        // element and no gap.
        Text {
            id: endReasonLineArabic
            objectName: "endReasonLineArabic"
            width: parent.width
            visible: text.length > 0
            text: root.arabicOutcome
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignLeft
            LayoutMirroring.enabled: false
            color: Tokens.foregroundMutedDefault
            font.family: Tokens.fontArabicDefault
            font.pixelSize: Metrics.fontBody
        }

        // What a waiting account is told, in both languages. Play above stays pressable.
        Text {
            id: accountWaitingLine
            objectName: "accountWaitingLine"
            width: parent.width
            visible: root.accountWaiting
            text: qsTr("Your account is waiting for activation. Contact RentaPC and we'll activate it.")
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: Tokens.foregroundMutedDefault
            font.family: Tokens.fontSansDefault
            font.pixelSize: Metrics.fontBody
        }

        Text {
            id: accountWaitingLineArabic
            objectName: "accountWaitingLineArabic"
            width: parent.width
            visible: root.accountWaiting
            text: "حسابك بانتظار التفعيل. تواصل مع RentaPC وسنقوم بتفعيله."
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignLeft
            LayoutMirroring.enabled: false
            color: Tokens.foregroundMutedDefault
            font.family: Tokens.fontArabicDefault
            font.pixelSize: Metrics.fontBody
        }

        // v2.0 03-06 (DD-6): offered by the combined PC-problem outcome, where it opens the website
        // home through the facade's own openSupport() - the compiled URL (T-03-16) - and to a
        // waiting account, where it opens the activation chat.
        SeatHubButton {
            id: contactSupportButton
            objectName: "contactSupportButton"
            width: parent.width
            variant: "ghost"
            visible: root.contactSupport || root.accountWaiting
            text: qsTr("Contact support")

            onClicked: {
                if (root.accountWaiting)
                    root.client.openActivationContact()
                else
                    root.client.openSupport()
            }
        }

        // ADR-0187 AD-2, ADR-0189 AD-1/AD-2: the held PC. Nothing is drawn without a hold, there is no
        // countdown, and the card carries one ghost action. Play above reads `Resume` and takes back
        // this PC; `End hold` stays pressable while the account read is pending. A failed read keeps
        // the last known hold, hides End hold (the client may not have the right id any more) and
        // shows the reach-error line.
        Column {
            id: returnHoldCard
            objectName: "returnHoldCard"
            width: parent.width
            spacing: Metrics.s1
            visible: root.hasReturnHold

            Text {
                objectName: "returnHoldLine"
                width: parent.width
                text: qsTr("Your PC is on hold.")
                wrapMode: Text.Wrap
                color: Tokens.foregroundDefault
                font.family: Tokens.fontSansDefault
                font.pixelSize: Metrics.fontBody
            }

            Text {
                objectName: "returnHoldPaidLine"
                width: parent.width
                visible: root.returnHoldPaid
                text: qsTr("Holding this PC uses your minutes.")
                wrapMode: Text.Wrap
                color: Tokens.foregroundMutedDefault
                font.family: Tokens.fontSansDefault
                font.pixelSize: Metrics.fontBody
            }

            Text {
                objectName: "returnHoldErrorLine"
                width: parent.width
                visible: root.accountFailed
                text: qsTr("We couldn't reach RentaPC. Try again in a moment.")
                wrapMode: Text.Wrap
                color: Tokens.foregroundMutedDefault
                font.family: Tokens.fontSansDefault
                font.pixelSize: Metrics.fontBody
            }

            SeatHubButton {
                objectName: "endHoldButton"
                width: parent.width
                variant: "ghost"
                visible: !root.accountFailed
                text: qsTr("End hold")
                onClicked: {
                    // ADR-0211 item 4b: snapshot the hold and the minimum flag this popup opens for.
                    endHoldPopup.shownHoldId = root.client.returnHoldId
                                               ? String(root.client.returnHoldId) : ""
                    endHoldPopup.shownMinimum = root.client.returnHoldCancelMinimum === true
                    endHoldPopup.open()
                }
            }
        }

        // The state line: named loading, the no-rig sentence, or the offline sentence.
        Text {
            id: stateText
            objectName: "stateLine"
            width: parent.width
            visible: text.length > 0
            text: root.stateLine
            wrapMode: Text.Wrap
            color: Tokens.foregroundDefault
            font.family: Tokens.fontSansDefault
            font.pixelSize: Metrics.fontBody
        }

        // C-ENDING (screens.md §23): an End is saved but the server has not confirmed it - Home
        // shows this and Play stays disabled until it clears.
        Text {
            id: endingLine
            objectName: "endingLine"
            width: parent.width
            visible: root.ending
            text: qsTr("Ending your session. It keeps running until RentaPC confirms the end.")
            wrapMode: Text.Wrap
            color: Tokens.foregroundDefault
            font.family: Tokens.fontSansDefault
            font.pixelSize: Metrics.fontBody
        }

        // C-RECONNECT: the offline line's own retry, with a live countdown and Try now.
        Column {
            id: offlineRetry
            objectName: "offlineRetry"
            width: parent.width
            spacing: Metrics.s1
            visible: root.status === "offline"

            Text {
                objectName: "offlineRetryLine"
                width: parent.width
                text: root.retrySeconds > 0
                    ? qsTr("Trying again in %1 s").arg(root.retrySeconds)
                    : qsTr("Trying again soon")
                wrapMode: Text.Wrap
                color: Tokens.foregroundMutedDefault
                font.family: Tokens.fontSansDefault
                font.pixelSize: Metrics.fontBody
            }

            SeatHubButton {
                objectName: "offlineTryNow"
                width: parent.width
                variant: "ghost"
                text: qsTr("Try now")

                onClicked: root.client.retryNow()
            }
        }

        // A refusal: a glyph beside the colour (the fork ships no icon set), the server's sentence,
        // and its reference in mono. The sentence wraps; the reference does not.
        Column {
            id: refusal
            objectName: "refusal"
            width: parent.width
            spacing: Metrics.s1
            visible: root.refused && root.refusalText.length > 0

            Row {
                width: parent.width
                spacing: Metrics.s2

                Text {
                    id: refusalGlyph
                    objectName: "refusalGlyph"
                    text: "◆"
                    color: Tokens.destructiveDefault
                    font.family: Tokens.fontSansDefault
                    font.pixelSize: Metrics.s5
                    // Decoration beside the colour (WINDOWS #28), at the 20px inline icon size of
                    // `docs/spec/ui.md` §8: the sentence is what is read out.
                    Accessible.ignored: true
                }

                Text {
                    objectName: "refusalText"
                    width: parent.width - refusalGlyph.width - parent.spacing
                    text: root.refusalText
                    wrapMode: Text.Wrap
                    color: Tokens.destructiveDefault
                    font.family: Tokens.fontSansDefault
                    font.pixelSize: Metrics.fontBody
                }
            }

            Row {
                spacing: Metrics.s2
                visible: root.refusalReference.length > 0

                Text {
                    text: qsTr("Reference")
                    color: Tokens.foregroundMutedDefault
                    font.family: Tokens.fontSansDefault
                    font.pixelSize: Metrics.fontSm
                }

                Text {
                    objectName: "refusalReference"
                    // ADR-0008: a reference is always mono, never translated, and never broken
                    // across lines: one that wrapped could not be read out or searched for.
                    text: root.refusalReference
                    wrapMode: Text.NoWrap
                    color: Tokens.foregroundDefault
                    font.family: Tokens.fontMonoDefault
                    font.pixelSize: Metrics.fontSm
                }
            }
        }

        // The one bright control, and the largest on screen: full column width, 64px tall. With a
        // live hold it reads `Resume` and takes back that PC (ADR-0189 AD-1); otherwise it starts a
        // new session. It spins and is disabled while an end or check is in flight.
        SeatHubButton {
            id: playButton
            objectName: "playButton"
            width: parent.width
            implicitHeight: Metrics.s16
            text: root.hasReturnHold ? qsTr("Resume") : qsTr("Play")
            enabled: !root.checking && !root.previousEnding && !root.ending
                     && (!root.accountPending || root.hasReturnHold)
            busy: root.checking || root.previousEnding || root.ending
                  || (root.accountPending && !root.hasReturnHold)

            onClicked: root.hasReturnHold ? root.client.resumeHold() : root.client.start()
        }

        // Under a refusal, a quiet way to top up: it opens the website, through the facade.
        SeatHubButton {
            id: topUpButton
            objectName: "topUpButton"
            width: parent.width
            variant: "ghost"
            visible: root.refused
            text: qsTr("Top up")
            glyph: "↗"

            onClicked: root.client.openTopUp()
        }
        }
    }

    // D-08 (screens.md §23): `End hold` asks first. The hold ends at once and the PC goes to the
    // next customer; the popup never speaks about Play, and dismissing it leaves Play as it was.
    Popup {
        id: endHoldPopup
        objectName: "endHoldPopup"
        // ADR-0211 item 4b: the hold and the minimum flag the popup opened with. A confirmation
        // whose current account values no longer match sends nothing; the next press reopens with
        // the current values.
        property string shownHoldId: ""
        property bool shownMinimum: false
        parent: Overlay.overlay
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        width: Math.min(parent ? parent.width - Metrics.s16 : 420, 420)
        height: endHoldContent.implicitHeight + Metrics.s8
        x: parent ? (parent.width - width) / 2 : 0
        y: parent ? (parent.height - height) / 2 : 0

        background: Rectangle {
            color: Tokens.surface2Default
            radius: Metrics.radiusMd
            border.width: 1
            border.color: Tokens.borderDefault
        }

        contentItem: Column {
            id: endHoldContent
            spacing: Metrics.s4

            Text {
                objectName: "endHoldTitle"
                width: parent.width
                text: qsTr("End this hold?")
                wrapMode: Text.Wrap
                color: Tokens.foregroundDefault
                font.family: Tokens.fontSansDefault
                font.pixelSize: Metrics.fontBody
                font.weight: Font.DemiBold
            }

            // D-08 / ADR-0211 item 4b (copy.md:807): the plain body by default; the minimum body
            // when the server's cancel_minimum_applies was true for the hold this popup showed.
            Text {
                objectName: "endHoldBody"
                width: parent.width
                text: endHoldPopup.shownMinimum
                      ? qsTr("Ending it gives up the PC now. This rental is charged at least 5 wallet minutes in total, limited to your balance, and Play is locked for 60 seconds; a second Cancel within 10 minutes locks it for 10 minutes. If we detect the PC could not start your stream, the minimum is not charged.")
                      : qsTr("The hold ends now and the PC goes to the next customer.")
                wrapMode: Text.Wrap
                color: Tokens.foregroundDefault
                font.family: Tokens.fontSansDefault
                font.pixelSize: Metrics.fontBody
                lineHeight: 1.4
            }

            Text {
                objectName: "endHoldBodyArabic"
                width: parent.width
                visible: endHoldPopup.shownMinimum
                text: endHoldPopup.shownMinimum
                      ? qsTr("إنهاء الحجز يعني التخلي عن الجهاز الآن. سيُحتسب لهذا الاستئجار 5 دقائق على الأقل من رصيدك إجمالًا، في حدود رصيدك المتاح، وسيُغلق زرّ اللعب لمدة 60 ثانية؛ والإلغاء الثاني خلال 10 دقائق يغلقه لمدة 10 دقائق. إذا رصدنا تعذّر بدء البث على الجهاز، فلن يُخصم الحد الأدنى.")
                      : ""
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
                id: endHoldConfirmButton
                objectName: "endHoldConfirmButton"
                width: parent.width
                variant: endHoldPopup.shownMinimum ? "destructive" : "primary"
                text: endHoldPopup.shownMinimum
                      ? qsTr("End hold (5 minutes)")
                      : qsTr("End hold")
                readonly property string arabicText: endHoldPopup.shownMinimum
                      ? qsTr("إنهاء الحجز (5 دقائق)")
                      : ""
                implicitHeight: Math.max(Metrics.touchTarget,
                                         contentItem.implicitHeight + topPadding + bottomPadding)
                topPadding: Metrics.s1
                bottomPadding: Metrics.s1
                Accessible.name: arabicText.length > 0 ? text + "\n" + arabicText : text
                contentItem: Column {
                    Text {
                        objectName: "endHoldConfirmButtonEnglish"
                        width: parent.width
                        text: endHoldConfirmButton.text
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        color: root.paidActionColor(endHoldConfirmButton)
                        font.family: Tokens.fontSansDefault
                        font.pixelSize: Metrics.fontBody
                    }
                    Text {
                        objectName: "endHoldConfirmButtonArabic"
                        visible: endHoldConfirmButton.arabicText.length > 0
                        width: parent.width
                        text: endHoldConfirmButton.arabicText
                        textFormat: Text.PlainText
                        horizontalAlignment: Text.AlignHCenter
                        LayoutMirroring.enabled: false
                        wrapMode: Text.Wrap
                        color: root.paidActionColor(endHoldConfirmButton)
                        font.family: Tokens.fontArabicDefault
                        font.pixelSize: Metrics.fontBody
                    }
                }

                onClicked: {
                    endHoldPopup.close();
                    // ADR-0211 item 4b: consent belongs to the hold and flag the popup showed.
                    if (endHoldPopup.shownHoldId !== root.client.returnHoldId
                        || endHoldPopup.shownMinimum !== root.client.returnHoldCancelMinimum) {
                        return;
                    }
                    if (endHoldPopup.shownMinimum) {
                        root.client.endHoldDisclosed(endHoldPopup.shownHoldId);
                    } else {
                        root.client.endHold();
                    }
                }
            }

            SeatHubButton {
                id: endHoldKeepButton
                objectName: "endHoldKeepButton"
                width: parent.width
                variant: "ghost"
                text: qsTr("Keep it")
                // screens.md:1398 (WR-01) and copy.md:807: in the minimum variant the safe dismiss
                // action reads English above Arabic like the confirm action beside it.
                readonly property string arabicText: endHoldPopup.shownMinimum
                      ? qsTr("الإبقاء عليه")
                      : ""
                implicitHeight: Math.max(Metrics.touchTarget,
                                         contentItem.implicitHeight + topPadding + bottomPadding)
                topPadding: Metrics.s1
                bottomPadding: Metrics.s1
                Accessible.name: arabicText.length > 0 ? text + "\n" + arabicText : text
                contentItem: Column {
                    Text {
                        objectName: "endHoldKeepButtonEnglish"
                        width: parent.width
                        text: endHoldKeepButton.text
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        color: root.paidActionColor(endHoldKeepButton)
                        font.family: Tokens.fontSansDefault
                        font.pixelSize: Metrics.fontBody
                    }
                    Text {
                        objectName: "endHoldKeepButtonArabic"
                        visible: endHoldKeepButton.arabicText.length > 0
                        width: parent.width
                        text: endHoldKeepButton.arabicText
                        textFormat: Text.PlainText
                        horizontalAlignment: Text.AlignHCenter
                        LayoutMirroring.enabled: false
                        wrapMode: Text.Wrap
                        color: root.paidActionColor(endHoldKeepButton)
                        font.family: Tokens.fontArabicDefault
                        font.pixelSize: Metrics.fontBody
                    }
                }

                onClicked: endHoldPopup.close()
            }
        }
    }
}
