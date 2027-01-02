import QtQuick
import QtQuick.Controls
import QtQuick.Window
import SeatHub.Tokens 1.0

// The signed-in home (`10-UI-SPEC` S6, D3): one large Play, the part that says why it cannot start
// now, and the stream settings line. The header above it carries the balance and the menu.
//
// `homeStatus` drives the state part. Play starts a new session, except while the account holds a
// PC (ADR-0189), when it reads `Resume` and takes that PC back. While `client.errorCard` has a
// title, the error card takes the whole screen.
Item {
    id: root

    /// The SeatHubClient facade. The only object this screen may talk to (D-35).
    property var client

    readonly property string status: client && client.homeStatus !== undefined
                                     ? String(client.homeStatus) : "ready"
    readonly property bool checking: root.status === "checking"
    readonly property bool previousEnding: root.status === "previous_ending"
    readonly property bool refused: root.status === "refused"
    readonly property bool ending: root.status === "ending"
    readonly property bool paused: root.status === "paused"
    readonly property bool offline: root.status === "offline"

    // The offline state's own scheduled wait, published by the client once a second.
    readonly property int retrySeconds: root.client && root.client.liveRetrySeconds !== undefined
                                        ? root.client.liveRetrySeconds : -1

    // The server's own words for a refusal or a Play pause, and its ADR-0008 reference.
    readonly property string refusalText: (client && client.failure && client.failure.error)
                                          ? String(client.failure.error) : ""
    readonly property string refusalReference: (client && client.reference)
                                               ? String(client.reference) : ""
    readonly property bool lowBalance: root.refused && client !== undefined && client !== null
                                       && !!client.failure
                                       && Number(client.failure.statusCode) === 402

    readonly property bool hasReturnHold: client !== undefined && client !== null
                                          && client.hasReturnHold === true
    readonly property bool returnHoldPaid: root.hasReturnHold && client.returnHoldPaid === true
    readonly property bool faultHold: client !== undefined && client !== null
                                      && client.holdEndedByFault === true
    readonly property bool faultHoldPaid: root.faultHold && client.holdEndedByFaultPaid === true
    readonly property bool endHoldBusy: !!(client && client.endHoldState
                                           && client.endHoldState.busy === true)
    readonly property string endHoldError: client && client.endHoldState
                                           && client.endHoldState.error
                                           ? String(client.endHoldState.error) : ""
    readonly property string endHoldReference: client && client.endHoldState
                                               && client.endHoldState.reference
                                               ? String(client.endHoldState.reference) : ""

    readonly property string accountPhase: client && client.accountStatus !== undefined
                                           ? String(client.accountStatus) : ""
    readonly property bool accountPending: root.accountPhase === "loading"
    readonly property bool accountFailed: root.accountPhase === "error"
    readonly property bool accountWaiting: client !== undefined && client !== null
                                           && client.accountWaiting === true
    readonly property bool accountBlocked: !!(client && client.blockedReason)

    readonly property bool hasCard: !!(client && client.errorCard && client.errorCard.title)

    readonly property string endReason: client && client.endReasonText
                                        ? String(client.endReasonText) : ""
    readonly property string streamSummary: client && client.streamSummary
                                            ? String(client.streamSummary) : ""
    // The operator's public content (CUST-26), shown only while a read holds it.
    readonly property bool publicContentReady: client !== undefined && client !== null
                                               && client.publicContentStatus === "ready"
    readonly property bool publicContentFailed: client !== undefined && client !== null
                                                && client.publicContentStatus === "error"
    readonly property string publicGreeting: root.client && root.client.publicGreetingText
                                             ? String(root.client.publicGreetingText) : ""
    readonly property string publicNotice: root.client && root.client.publicNoticeText
                                           ? String(root.client.publicNoticeText) : ""
    readonly property bool hasNews: root.publicContentFailed
                                    || (root.publicContentReady
                                        && (root.publicGreeting.length > 0
                                            || root.publicNotice.length > 0))

    // The fixed controls are measured once they exist, so long operator text scrolls in what they
    // leave and never pushes Play off a 960x640 window.
    property bool fixedControlsReady: false

    // A press on Play before the account was read: it waits for that answer.
    property bool earlyPress: false

    function pressPlay() {
        if (root.hasReturnHold) {
            root.client.resumeHold()
        } else if (root.accountPending) {
            root.earlyPress = true
        } else {
            root.client.start()
        }
    }

    function answerEarlyPress() {
        if (!root.earlyPress || root.accountPending)
            return
        root.earlyPress = false
        if (root.accountPhase !== "ready" || root.hasReturnHold || root.accountWaiting
                || root.accountBlocked || root.hasCard || root.checking || root.previousEnding
                || root.ending || root.paused)
            return
        root.client.start()
    }

    // Where the keys start in the current state. None while every control is disabled.
    function primaryTarget() {
        if (root.offline)
            return offlineTryNow
        if (root.lowBalance)
            return topUpButton
        return playButton.enabled ? playButton : null
    }

    function focusPrimaryAction() {
        if (root.hasCard) {
            if (faultLoader.item && faultLoader.item.focusPrimaryAction)
                faultLoader.item.focusPrimaryAction()
            return
        }
        const target = root.primaryTarget()
        if (target)
            target.forceActiveFocus()
    }

    function refocus() {
        if (endHoldDialog.open || root.hasCard || publicContentScroll.activeFocus)
            return
        root.focusPrimaryAction()
    }

    onStatusChanged: Qt.callLater(root.refocus)
    onLowBalanceChanged: Qt.callLater(root.refocus)
    onAccountPhaseChanged: Qt.callLater(root.answerEarlyPress)
    onHasReturnHoldChanged: if (!root.hasReturnHold) endHoldDialog.open = false
    onHasCardChanged: {
        if (root.hasCard) {
            root.earlyPress = false
            endHoldDialog.open = false
        } else {
            Qt.callLater(root.refocus)
        }
    }

    Connections {
        target: root.client ? root.client : null
        ignoreUnknownSignals: true
        function onAppStateChanged() {
            if (root.client.appState !== "home")
                root.earlyPress = false
        }
    }

    // Home is rebuilt whenever the app returns to it, so this is the entry read. Coming back to the
    // window while Home is open is the second moment. No timer and no poll.
    Component.onCompleted: if (root.client) root.client.refreshPublicContent()
    Connections {
        target: root.Window.window
        function onActiveChanged() {
            if (root.Window.window && root.Window.window.active && root.client)
                root.client.refreshPublicContent()
        }
    }

    // One line of text in the card look.
    component HomeStrip: Rectangle {
        id: strip
        property alias text: words.text
        property alias textName: words.objectName
        property color ink: Look.muted

        implicitHeight: words.implicitHeight + 24
        radius: Look.radiusControl
        color: Look.card
        border.width: 1
        border.color: Look.hair
        Accessible.role: Accessible.AlertMessage
        Accessible.name: words.text

        Text {
            id: words
            x: 14
            width: parent.width - 28
            anchors.verticalCenter: parent.verticalCenter
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: strip.ink
            font.family: Look.textFamily
            font.pointSize: Look.pt(14)
            Accessible.ignored: true
        }
    }

    Loader {
        id: faultLoader
        objectName: "homeErrorCard"
        anchors.fill: parent
        active: root.hasCard
        sourceComponent: Component {
            ErrorScreen { client: root.client }
        }
        onLoaded: if (item && item.focusPrimaryAction) item.focusPrimaryAction()
    }

    Item {
        id: homeBody
        anchors.fill: parent
        visible: !root.hasCard

        // The faint yellow glow behind the middle, painted once.
        Canvas {
            objectName: "homeGlow"
            anchors.centerIn: parent
            width: 520
            height: 260
            onPaint: {
                const context = getContext("2d")
                context.reset()
                const fill = context.createRadialGradient(width / 2, height / 2, 0,
                                                          width / 2, height / 2, 203)
                fill.addColorStop(0, Qt.rgba(Look.accent.r, Look.accent.g, Look.accent.b, 0.045))
                fill.addColorStop(1, Qt.rgba(Look.accent.r, Look.accent.g, Look.accent.b, 0))
                context.fillStyle = fill
                context.beginPath()
                context.ellipse(0, 0, width, height)
                context.fill()
            }
        }

        Column {
            anchors.centerIn: parent
            spacing: 20
            width: Math.min(parent.width - Look.sidePadding * 2, 420)

            Item {
                id: publicContentViewport
                width: parent.width
                // A positioner skips an item of no height, so no news means no gap.
                height: publicContentScroll.height

                Flickable {
                    id: publicContentScroll
                    objectName: "publicContentScroll"
                    width: parent.width
                    // Without a window there is no layout to measure; one logical pixel keeps the
                    // content reachable for property reads.
                    height: root.Window.window && root.fixedControlsReady
                            ? Math.min(publicContentColumn.implicitHeight,
                                       Math.max(0, root.height - 64
                                                   - fixedControls.implicitHeight - 20))
                            : (root.hasNews ? 1 : 0)
                    contentWidth: width
                    contentHeight: publicContentColumn.implicitHeight
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    visible: height > 0 || root.hasNews
                    // The overflow text joins keyboard traversal only while there is more to read,
                    // and never takes focus on entry. Qt refuses to clear activeFocusOnTab on the
                    // item that holds focus, so focus leaves first.
                    activeFocusOnTab: false
                    readonly property bool scrollable: contentHeight > height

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
                            nextY = contentY + Look.pt(20)
                        } else if (event.key === Qt.Key_Up) {
                            nextY = contentY - Look.pt(20)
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

                    // The operator's greeting and notice as authored, plain text only: nothing here
                    // can become a link or rich text.
                    Column {
                        id: publicContentColumn
                        objectName: "publicContentColumn"
                        width: publicContentScroll.width
                               - (publicContentScrollBar.visible
                                  ? publicContentScrollBar.implicitWidth : 0)
                        spacing: 20

                        HomeStrip {
                            width: parent.width
                            textName: "publicGreetingLine"
                            visible: root.publicContentReady && root.publicGreeting.length > 0
                            text: root.publicGreeting
                        }

                        HomeStrip {
                            width: parent.width
                            textName: "publicNoticeLine"
                            visible: root.publicContentReady && root.publicNotice.length > 0
                            text: root.publicNotice
                        }

                        HomeStrip {
                            width: parent.width
                            textName: "publicContentErrorLine"
                            visible: root.publicContentFailed
                            text: qsTr("We couldn't load the news.")
                        }
                    }
                }

                // A sibling of the clipped viewport, so the ring never moves or clips.
                Rectangle {
                    objectName: "publicContentFocusRing"
                    anchors.fill: publicContentScroll
                    anchors.margins: -4
                    visible: publicContentScroll.activeFocus
                             && publicContentScroll.height > 0
                             && publicContentScroll.scrollable
                    color: "transparent"
                    border.width: 2
                    border.color: Look.accent
                    radius: Look.radiusControl + 4
                    z: 2
                }
            }

            Column {
                id: fixedControls
                width: parent.width
                spacing: 20
                Component.onCompleted: root.fixedControlsReady = true

                // The held PC (ADR-0189). No countdown; `End hold` stays pressable while the account
                // read is pending and hides when it failed, as the id may be old by then.
                Rectangle {
                    objectName: "returnHoldCard"
                    width: parent.width
                    visible: root.hasReturnHold
                    implicitHeight: holdColumn.implicitHeight + 28
                    radius: Look.radiusCard
                    color: Look.card
                    border.width: 1
                    border.color: Look.line

                    Column {
                        id: holdColumn
                        x: 16
                        y: 14
                        width: parent.width - 32
                        spacing: 8

                        Item {
                            width: parent.width
                            height: Math.max(holdTitle.implicitHeight, heldBadge.height)

                            Text {
                                id: holdTitle
                                objectName: "returnHoldLine"
                                width: parent.width - heldBadge.width - 12
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Your PC is on hold.")
                                wrapMode: Text.Wrap
                                color: Look.strong
                                font.family: Look.textFamily
                                font.weight: Font.Bold
                                font.pointSize: Look.pt(15)
                            }

                            Rectangle {
                                id: heldBadge
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                width: badgeRow.implicitWidth + 16
                                height: 22
                                radius: Look.radiusBadge
                                color: Look.raised3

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
                                        objectName: "heldBadgeText"
                                        text: qsTr("Held")
                                        color: Look.text
                                        font.family: Look.textFamily
                                        font.weight: Font.Bold
                                        font.pointSize: Look.pt(12)
                                    }
                                }
                            }
                        }

                        Text {
                            objectName: "returnHoldPaidLine"
                            width: parent.width
                            visible: root.returnHoldPaid
                            text: qsTr("Holding this PC uses your minutes.")
                            wrapMode: Text.Wrap
                            color: Look.muted
                            font.family: Look.textFamily
                            font.pointSize: Look.pt(13.5)
                        }

                        Text {
                            objectName: "returnHoldFreeLine"
                            width: parent.width
                            visible: !root.returnHoldPaid
                            text: qsTr("This hold does not use your minutes.")
                            wrapMode: Text.Wrap
                            color: Look.muted
                            font.family: Look.textFamily
                            font.pointSize: Look.pt(13.5)
                        }

                        Text {
                            objectName: "returnHoldErrorLine"
                            width: parent.width
                            visible: root.accountFailed
                            text: qsTr("We couldn't reach RentaPC. Try again in a moment.")
                            wrapMode: Text.Wrap
                            color: Look.muted
                            font.family: Look.textFamily
                            font.pointSize: Look.pt(13.5)
                        }

                        SeatHubButton {
                            objectName: "endHoldButton"
                            width: parent.width
                            variant: "ghost"
                            size: "small"
                            animate: root.client ? root.client.animationEffects !== false : true
                            visible: !root.accountFailed
                            text: qsTr("End hold")
                            onClicked: {
                                // The hold, the minimum and the kind the dialog is opened for.
                                endHoldDialog.shownHoldId = root.client.returnHoldId
                                        ? String(root.client.returnHoldId) : ""
                                endHoldDialog.shownMinimum =
                                        root.client.returnHoldCancelMinimum === true
                                endHoldDialog.shownFree = root.client.returnHoldKind === "free"
                                endHoldDialog.open = true
                            }
                        }
                    }
                }

                // A hold we ended because of our own fault. It goes with the next Play.
                Rectangle {
                    objectName: "holdFaultCard"
                    width: parent.width
                    visible: root.faultHold
                    implicitHeight: faultColumn.implicitHeight + 28
                    radius: Look.radiusCard
                    color: Look.card
                    border.width: 1
                    border.color: Look.line

                    Column {
                        id: faultColumn
                        x: 16
                        y: 14
                        width: parent.width - 32
                        spacing: 8

                        Text {
                            objectName: "holdFaultLine"
                            width: parent.width
                            text: qsTr("We had to end your hold because of a fault on our side.")
                            wrapMode: Text.Wrap
                            color: Look.strong
                            font.family: Look.textFamily
                            font.pointSize: Look.pt(14.5)
                        }

                        Text {
                            objectName: "holdFaultPaidLine"
                            width: parent.width
                            visible: root.faultHoldPaid
                            text: qsTr("You were not charged after the fault showed.")
                            wrapMode: Text.Wrap
                            color: Look.muted
                            font.family: Look.textFamily
                            font.pointSize: Look.pt(13.5)
                        }
                    }
                }

                HomeStrip {
                    width: parent.width
                    textName: "stateLine"
                    visible: text.length > 0
                    ink: root.status === "busy" ? Look.text : Look.muted
                    text: {
                        if (root.checking)
                            return qsTr("Checking availability…")
                        if (root.previousEnding)
                            return qsTr("Ending your previous session…")
                        if (root.status === "busy")
                            return qsTr("None available right now.")
                        if (root.paused)
                            return root.refusalText
                        return ""
                    }
                }

                HomeStrip {
                    width: parent.width
                    textName: "endingLine"
                    visible: root.ending
                    text: qsTr("Ending your session. It keeps running until RentaPC confirms the end.")
                }

                ErrorBox {
                    objectName: "refusal"
                    width: parent.width
                    visible: root.refused && root.refusalText.length > 0
                    client: root.client
                    text: root.refusalText
                    reference: root.refusalReference
                }

                Rectangle {
                    objectName: "offlineRetry"
                    width: parent.width
                    visible: root.offline
                    implicitHeight: offlineColumn.implicitHeight + 28
                    radius: Look.radiusCard
                    color: Look.card
                    border.width: 1
                    border.color: Look.line

                    Column {
                        id: offlineColumn
                        x: 16
                        y: 14
                        width: parent.width - 32
                        spacing: 8

                        Text {
                            objectName: "offlineLine"
                            width: parent.width
                            text: qsTr("Can't reach RentaPC right now. Showing the last known balance.")
                            wrapMode: Text.Wrap
                            color: Look.text
                            font.family: Look.textFamily
                            font.pointSize: Look.pt(14.5)
                        }

                        Text {
                            objectName: "offlineRetryLine"
                            width: parent.width
                            text: root.retrySeconds > 0
                                  ? qsTr("Trying again in %1 s").arg(root.retrySeconds)
                                  : qsTr("Trying again soon")
                            wrapMode: Text.Wrap
                            color: Look.muted
                            font.family: Look.monoFamily
                            font.pointSize: Look.pt(13)
                        }

                        SeatHubButton {
                            id: offlineTryNow
                            objectName: "offlineTryNow"
                            width: parent.width
                            variant: "ghost"
                            size: "small"
                            animate: root.client ? root.client.animationEffects !== false : true
                            text: qsTr("Try now")
                            onClicked: root.client.retryNow()
                        }
                    }
                }

                // The last session, when it ended with no fault of ours.
                Column {
                    objectName: "lastSessionBox"
                    width: parent.width
                    spacing: 8
                    visible: root.endReason.length > 0

                    HomeStrip {
                        width: parent.width
                        textName: "endReasonLine"
                        ink: Look.text
                        text: root.endReason
                    }

                    SeatHubButton {
                        id: contactSupportButton
                        objectName: "contactSupportButton"
                        width: parent.width
                        variant: "ghost"
                        size: "small"
                        animate: root.client ? root.client.animationEffects !== false : true
                        text: qsTr("Contact support")
                        onClicked: root.client.openSupport()
                    }
                }

                SeatHubButton {
                    id: playButton
                    objectName: "playButton"
                    width: parent.width
                    size: "large"
                    animate: root.client ? root.client.animationEffects !== false : true
                    text: root.checking ? qsTr("Checking…")
                                        : (root.hasReturnHold ? qsTr("Resume") : qsTr("Play"))
                    enabled: !root.checking && !root.previousEnding && !root.ending && !root.paused
                             && !root.earlyPress
                    busy: root.checking || root.previousEnding || root.earlyPress
                    onClicked: root.pressPlay()
                }

                SeatHubButton {
                    id: topUpButton
                    objectName: "topUpButton"
                    width: parent.width
                    variant: "ghost"
                    animate: root.client ? root.client.animationEffects !== false : true
                    visible: root.lowBalance
                    text: qsTr("Top up")
                    glyph: "\u2197"
                    onClicked: root.client.openTopUp()
                }

                // The customer's own stream settings, and the region.
                Item {
                    width: parent.width
                    height: Math.max(Look.pillHeight, regionText.implicitHeight)

                    AbstractButton {
                        id: streamPill
                        objectName: "streamPill"
                        visible: root.streamSummary.length > 0
                        height: Look.pillHeight
                        width: Math.min(implicitContentWidth + leftPadding + rightPadding,
                                        parent.width - regionText.implicitWidth - 12)
                        leftPadding: 12
                        rightPadding: 12
                        anchors.verticalCenter: parent.verticalCenter
                        activeFocusOnTab: true
                        text: root.streamSummary
                        Accessible.role: Accessible.Button
                        Accessible.name: text
                        onClicked: root.client.openSettings()

                        contentItem: Item {
                            implicitWidth: pillDot.width + 8 + pillText.implicitWidth

                            Rectangle {
                                id: pillDot
                                width: 7
                                height: 7
                                radius: 3.5
                                color: Look.good
                                anchors.verticalCenter: parent.verticalCenter
                            }

                            Text {
                                id: pillText
                                objectName: "streamSummaryText"
                                x: pillDot.width + 8
                                width: parent.width - x
                                anchors.verticalCenter: parent.verticalCenter
                                text: streamPill.text
                                textFormat: Text.PlainText
                                elide: Text.ElideRight
                                color: Look.muted
                                font.family: Look.monoFamily
                                font.pointSize: Look.pt(12.5)
                            }
                        }

                        background: Rectangle {
                            radius: height / 2
                            color: streamPill.hovered ? Look.raised3 : "transparent"
                            border.width: 1
                            border.color: Look.line

                            Rectangle {
                                anchors.fill: parent
                                anchors.margins: -4
                                visible: streamPill.visualFocus
                                color: "transparent"
                                radius: height / 2
                                border.width: 2
                                border.color: Look.accent
                            }
                        }
                    }

                    Text {
                        id: regionText
                        objectName: "regionLine"
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Jordan \u00b7 <20ms")
                        color: Look.faint
                        font.family: Look.monoFamily
                        font.pointSize: Look.pt(11.5)
                    }
                }
            }
        }
    }

    // D3: `End hold` asks first. It sends only what it was opened for.
    SeatHubDialog {
        id: endHoldDialog
        objectName: "endHoldDialog"

        property string shownHoldId: ""
        property bool shownMinimum: false
        property bool shownFree: false
        readonly property string releaseText: qsTr("Your PC will be released, and you can't get back files you left on it.")

        title: qsTr("End your hold?")
        text: {
            if (endHoldDialog.shownMinimum)
                return endHoldDialog.releaseText + " "
                        + qsTr("This rental is charged at least 5 wallet minutes in total, limited to your balance, and Play is locked for 60 seconds; a second Cancel within 10 minutes locks it for 10 minutes. If we detect the PC could not start your stream, the minimum is not charged.")
            if (endHoldDialog.shownFree)
                return endHoldDialog.releaseText
            return endHoldDialog.releaseText + " " + qsTr("Billing for the hold stops immediately.")
        }
        initialFocus: endHoldKeepButton
        onDismissed: endHoldDialog.open = false

        content: [
            ErrorBox {
                objectName: "endHoldRefusal"
                width: parent ? parent.width : 0
                visible: root.endHoldError.length > 0
                client: root.client
                text: qsTr("We couldn't end this hold, so try again in a moment.")
                reference: root.endHoldReference
            }
        ]

        actions: [
            SeatHubButton {
                objectName: "endHoldConfirmButton"
                variant: "destructive"
                animate: root.client ? root.client.animationEffects !== false : true
                text: endHoldDialog.shownMinimum ? qsTr("End hold (5 minutes)") : qsTr("End hold")
                busy: root.endHoldBusy
                enabled: !root.endHoldBusy
                onClicked: {
                    // Consent belongs to the hold and the minimum the dialog showed.
                    if (endHoldDialog.shownHoldId !== String(root.client.returnHoldId || "")
                            || endHoldDialog.shownMinimum
                               !== (root.client.returnHoldCancelMinimum === true)) {
                        endHoldDialog.open = false
                        return
                    }
                    // A client without `endHoldState` answers nothing here, so the dialog closes.
                    const answers = root.client.endHoldState !== undefined
                    if (endHoldDialog.shownMinimum)
                        root.client.endHoldDisclosed(endHoldDialog.shownHoldId)
                    else
                        root.client.endHold()
                    if (!answers)
                        endHoldDialog.open = false
                }
            },
            SeatHubButton {
                id: endHoldKeepButton
                objectName: "endHoldKeepButton"
                variant: "ghost"
                animate: root.client ? root.client.animationEffects !== false : true
                text: qsTr("Keep hold")
                onClicked: endHoldDialog.open = false
            }
        ]
    }
}
