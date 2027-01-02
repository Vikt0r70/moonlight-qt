import QtQuick
import QtQuick.Controls
import SeatHub.Tokens 1.0

// The customer's own page: who they are, what is left and what they have played, and the three short
// histories behind those numbers (10-UI-SPEC S10; CUST-08, CUST-14, D-13 to D-17).
//
// Read-only, under the signed-in header (`AppHeader`, wired once in `main.qml`):
//
//   rail, 320     the title, username, email with its mark, phone number, the website link, the two
//                 boxes, and Back and Sign out at the bottom.
//   right         three tabs over one table that scrolls inside itself. The page does not scroll.
//
// It talks to the facade and to nothing else (D-35), and it draws what the facade gives it. Every
// number is the server's own answer, formatted in C++: nothing here adds, counts or infers, and no
// row can name a rig because nothing it is given does (CUST-01). Each of the three lists, the two
// boxes and the identity block loads, fails and is retried on its own: one failing never blanks
// another (D-14).
//
// A missing email or phone keeps its row and reads `Not added`. Long values wrap inside the rail
// instead of being cut off. There is no unverified-email banner in the client (D-17): the mark says
// `Verified` or `Unverified`, in a word as well as a colour, and nothing blocks on it. The rail's
// middle scrolls when the window is too low, and Back and Sign out stay at the bottom.
Item {
    id: root

    objectName: "profileScreen"

    /// The SeatHubClient facade. The only object this screen may talk to (D-35).
    property var client: null

    /// How long a load may take before its skeleton shows (a fast answer never flashes one).
    property int loadingDelay: 300

    /// The selected list.
    property int currentTab: 0

    // The three lists, in tab order: the facade's name for each, its words and its columns.
    readonly property var lists: [
        { key: "sessions", title: qsTr("Sessions"),
          loading: qsTr("Loading your sessions…"), empty: qsTr("No sessions yet."),
          action: qsTr("Back to home"), glyph: "",
          error: qsTr("We couldn't load your sessions"),
          columns: [ { heading: qsTr("Session"), role: "titleText", share: 1.4 },
                     { heading: qsTr("Status"), role: "statusText", share: 0.9 },
                     { heading: qsTr("Duration"), role: "amountText", share: 0.7 },
                     { heading: qsTr("Started"), role: "dateText", share: 0.8 } ] },
        { key: "credit", title: qsTr("Credit history"),
          loading: qsTr("Loading your credit history…"), empty: qsTr("No credit history yet."),
          action: qsTr("Top up"), glyph: "↗",
          error: qsTr("We couldn't load your credit history"),
          columns: [ { heading: qsTr("Entry"), role: "titleText", share: 1.4 },
                     { heading: qsTr("Change"), role: "amountText", share: 0.8 },
                     { heading: qsTr("Date"), role: "dateText", share: 0.7 } ] },
        { key: "topups", title: qsTr("Top-ups"),
          loading: qsTr("Loading your top-ups…"), empty: qsTr("No top-ups yet."),
          action: qsTr("Top up"), glyph: "↗",
          error: qsTr("We couldn't load your top-ups"),
          columns: [ { heading: qsTr("Pack"), role: "titleText", share: 1.4 },
                     { heading: qsTr("Status"), role: "statusText", share: 0.9 },
                     { heading: qsTr("Hours"), role: "amountText", share: 0.7 },
                     { heading: qsTr("Date"), role: "dateText", share: 0.8 } ] }
    ]

    readonly property var account: root.client && root.client.account ? root.client.account : ({})
    readonly property string accountStatus: root.client && root.client.accountStatus
                                            ? String(root.client.accountStatus) : "loading"
    readonly property string totalsStatus: root.client && root.client.totalsStatus
                                           ? String(root.client.totalsStatus) : "loading"

    readonly property int railWidth: 320

    function focusPrimaryAction() {
        tabsBar.focusSelected()
    }

    function listFor(index) {
        if (!root.client)
            return null
        switch (index) {
        case 0: return root.client.sessionHistory
        case 1: return root.client.creditHistory
        default: return root.client.topupHistory
        }
    }

    // A list is asked for when its tab is first shown. The facade asks once and ignores the rest, so
    // switching back to a tab that is already loaded costs nothing.
    function loadTab(index) {
        if (root.client && index >= 0 && index < root.lists.length)
            root.client.loadFirstPage(root.lists[index].key)
    }

    onCurrentTabChanged: root.loadTab(root.currentTab)

    // The 300 ms before a skeleton shows, for the identity block and the two boxes.
    property bool identityPastDelay: false
    property bool totalsPastDelay: false

    readonly property bool identityLoading: root.accountStatus === "loading"
    readonly property bool totalsLoading: root.totalsStatus === "loading"
                                          || root.totalsStatus === "idle"

    function restartIdentityDelay() {
        root.identityPastDelay = root.identityLoading && root.loadingDelay <= 0
        if (root.identityLoading && root.loadingDelay > 0)
            identityTimer.restart()
        else
            identityTimer.stop()
    }
    function restartTotalsDelay() {
        root.totalsPastDelay = root.totalsLoading && root.loadingDelay <= 0
        if (root.totalsLoading && root.loadingDelay > 0)
            totalsTimer.restart()
        else
            totalsTimer.stop()
    }
    onIdentityLoadingChanged: root.restartIdentityDelay()
    onTotalsLoadingChanged: root.restartTotalsDelay()
    Component.onCompleted: {
        root.restartIdentityDelay()
        root.restartTotalsDelay()
        root.loadTab(root.currentTab)
    }

    Timer {
        id: identityTimer
        interval: root.loadingDelay
        onTriggered: root.identityPastDelay = root.identityLoading
    }
    Timer {
        id: totalsTimer
        interval: root.loadingDelay
        onTriggered: root.totalsPastDelay = root.totalsLoading
    }

    component Shimmer: Rectangle {
        id: bar

        property bool animate: true

        radius: Look.radiusBadge
        color: Look.raised2

        SequentialAnimation on opacity {
            running: bar.animate && bar.visible
            loops: Animation.Infinite
            NumberAnimation { to: 0.5; duration: Look.shimmer / 2 }
            NumberAnimation { to: 1; duration: Look.shimmer / 2 }
        }
    }

    // A label above its value: a small capital label, then the value, which wraps anywhere rather than
    // being cut; a missing value reads `Not added` in the muted colour. A mark (`verified` or
    // `unverified`) sits beside the value where it fits and under it where it does not.
    component IdentityRow: Column {
        id: identityRow

        /// The label, the value ("" is a missing one), whether the value is a number (mono), and the
        /// mark, if any.
        property string label: ""
        property string value: ""
        property bool mono: false
        property string mark: ""

        readonly property bool missing: identityRow.value.length === 0

        width: parent ? parent.width : 0
        spacing: 3

        Text {
            objectName: "label"
            text: identityRow.label
            color: Look.faint
            font.family: Look.textFamily
            font.pointSize: Look.pt(11)
            font.weight: Font.Bold
            font.capitalization: Font.AllUppercase
            font.letterSpacing: 0.9
        }

        Item {
            id: valueBlock

            width: parent.width
            height: beside ? valueText.height
                           : valueText.height + (markRow.visible ? 4 + markRow.height : 0)

            readonly property bool beside: markRow.visible
                                           && valueWidth.advanceWidth + 8 + markRow.width <= width

            TextMetrics {
                id: valueWidth
                font: valueText.font
                text: valueText.text
            }

            Text {
                id: valueText
                objectName: "value"
                width: valueBlock.beside ? Math.ceil(valueWidth.advanceWidth) + 1 : valueBlock.width
                text: identityRow.missing ? qsTr("Not added") : identityRow.value
                // A long value wraps at any character: an address with no spaces must not run off the
                // rail or be cut short.
                wrapMode: Text.WrapAnywhere
                color: identityRow.missing ? Look.muted : Look.strong
                font.family: identityRow.mono && !identityRow.missing ? Look.monoFamily
                                                                       : Look.textFamily
                font.pointSize: Look.pt(identityRow.mono && !identityRow.missing ? 13.5 : 14.5)
            }

            Row {
                id: markRow
                objectName: "mark"
                visible: identityRow.mark.length > 0 && !identityRow.missing
                spacing: 5
                x: valueBlock.beside ? valueText.width + 8 : 0
                y: valueBlock.beside ? (valueText.height - height) / 2 : valueText.height + 4

                Rectangle {
                    objectName: "markDot"
                    anchors.verticalCenter: parent.verticalCenter
                    width: 7
                    height: 7
                    radius: 3.5
                    color: identityRow.mark === "verified" ? Look.good : Look.accent
                }

                Text {
                    objectName: "markWord"
                    anchors.verticalCenter: parent.verticalCenter
                    text: identityRow.mark === "verified" ? qsTr("Verified") : qsTr("Unverified")
                    color: identityRow.mark === "verified" ? Look.good : Look.accent
                    font.family: Look.textFamily
                    font.pointSize: Look.pt(11.5)
                    font.weight: Font.DemiBold
                }
            }
        }
    }

    // One of the two boxes: the number over its label.
    component TotalTile: Rectangle {
        id: tile

        property string label: ""
        property string value: ""

        implicitHeight: tileColumn.implicitHeight + 24
        radius: Look.radiusFigure
        color: Look.card
        border.width: 1
        border.color: Look.hair

        Column {
            id: tileColumn
            x: 14
            y: 12
            width: parent.width - 28
            spacing: 4

            Text {
                objectName: "tileValue"
                width: parent.width
                text: tile.value
                // The value is a number: it shrinks to fit rather than being cut short.
                fontSizeMode: Text.HorizontalFit
                minimumPointSize: Look.pt(12)
                wrapMode: Text.NoWrap
                color: Look.strong
                font.family: Look.monoFamily
                font.pointSize: Look.pt(18)
                font.weight: Font.DemiBold
                font.features: { "tnum": 1 }
            }

            Text {
                objectName: "tileLabel"
                text: tile.label
                color: Look.muted
                font.family: Look.textFamily
                font.pointSize: Look.pt(12)
            }
        }
    }

    // A plain underlined link.
    component WebLink: AbstractButton {
        id: link

        padding: 0
        activeFocusOnTab: true
        Accessible.role: Accessible.Button

        contentItem: Text {
            text: link.text
            color: link.hovered ? Look.strong : Look.muted
            font.family: Look.textFamily
            font.pointSize: Look.pt(13.5)
            font.weight: Font.Medium
            font.underline: true
        }

        background: Rectangle {
            color: "transparent"
            radius: Look.radiusBadge
            border.width: link.visualFocus ? 2 : 0
            border.color: Look.accent
        }
    }

    // --- the rail -----------------------------------------------------------------------------------

    Rectangle {
        objectName: "rail"
        width: root.railWidth
        height: root.height
        color: Look.bar

        Rectangle {
            anchors.right: parent.right
            width: 1
            height: parent.height
            color: Look.hair
        }

        Flickable {
            id: leftScroll

            objectName: "leftColumn"
            x: 24
            y: 24
            width: root.railWidth - 48
            height: Math.max(0, actions.y - 20 - y)
            contentWidth: width
            contentHeight: leftColumn.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds

            // Only at a low window does the middle not fit; then it scrolls and nothing is lost.
            ScrollBar.vertical: ScrollBar {
                policy: leftScroll.contentHeight > leftScroll.height ? ScrollBar.AlwaysOn
                                                                     : ScrollBar.AlwaysOff
            }

            Column {
                id: leftColumn

                width: leftScroll.width
                spacing: 20

                Text {
                    objectName: "profileTitle"
                    width: parent.width
                    text: qsTr("Profile")
                    color: Look.strong
                    font.family: Look.titleFamily
                    font.pointSize: Look.pt(28)
                    font.weight: Font.ExtraBold
                    font.letterSpacing: -0.5
                }

                Column {
                    width: parent.width
                    spacing: 14

                    // The identity block: skeleton rows, the server's sentence, or the three rows.
                    Item {
                        id: identityBlock

                        objectName: "identityBlock"
                        width: parent.width
                        height: root.accountStatus === "ready" ? identityRows.implicitHeight
                                : (root.accountStatus === "error" ? identityError.implicitHeight
                                                                  : identitySkeleton.implicitHeight)

                        Column {
                            id: identityRows

                            objectName: "identityRows"
                            width: parent.width
                            spacing: 14
                            visible: root.accountStatus === "ready"

                            IdentityRow {
                                objectName: "rowUsername"
                                label: qsTr("Username")
                                value: root.account.username ? String(root.account.username) : ""
                            }

                            IdentityRow {
                                objectName: "rowEmail"
                                label: qsTr("Email")
                                value: root.account.email ? String(root.account.email) : ""
                                mark: !value.length ? ""
                                      : (root.account.email_verified === true ? "verified"
                                                                              : "unverified")
                            }

                            IdentityRow {
                                objectName: "rowPhone"
                                label: qsTr("Phone number")
                                value: root.account.phone ? String(root.account.phone) : ""
                                mono: true
                            }
                        }

                        // Loading, past the delay: three skeletons of the final row shape.
                        Column {
                            id: identitySkeleton

                            objectName: "identityLoading"
                            width: parent.width
                            spacing: 14
                            visible: root.accountStatus === "loading" && root.identityPastDelay

                            Repeater {
                                model: 3

                                delegate: Column {
                                    width: identitySkeleton.width
                                    spacing: 6

                                    Shimmer {
                                        width: 72
                                        height: 10
                                        animate: root.client ? root.client.animationEffects !== false : true
                                    }

                                    Shimmer {
                                        width: parent.width * 0.7
                                        height: 16
                                        animate: root.client ? root.client.animationEffects !== false : true
                                    }
                                }
                            }
                        }

                        // Error: the server's sentence, its reference and a way to try again. The rest
                        // of the page is unaffected.
                        Column {
                            id: identityError

                            objectName: "identityError"
                            width: parent.width
                            spacing: 8
                            visible: root.accountStatus === "error"

                            Text {
                                objectName: "identityErrorText"
                                width: parent.width
                                text: "◆ " + (root.client && root.client.accountError
                                               ? String(root.client.accountError) : "")
                                // The sentence is read out; the decorative mark before it is not.
                                Accessible.name: root.client && root.client.accountError
                                                 ? String(root.client.accountError) : ""
                                wrapMode: Text.Wrap
                                color: Look.danger
                                font.family: Look.textFamily
                                font.pointSize: Look.pt(13.5)
                            }

                            Text {
                                objectName: "identityErrorReference"
                                visible: text.length > 0
                                text: root.client && root.client.accountErrorReference
                                      ? String(root.client.accountErrorReference) : ""
                                wrapMode: Text.NoWrap
                                color: Look.muted
                                font.family: Look.monoFamily
                                font.pointSize: Look.pt(12.5)
                            }

                            SeatHubButton {
                                objectName: "identityRetry"
                                variant: "ghost"
                                size: "small"
                                animate: root.client ? root.client.animationEffects !== false : true
                                text: qsTr("Try again")
                                onClicked: root.client.reloadAccount()
                            }
                        }
                    }

                    // The website's home page. It promises nothing (OD-11).
                    WebLink {
                        objectName: "openWebsiteButton"
                        text: qsTr("Open the website ↗")
                        Accessible.name: qsTr("Open the website")

                        onClicked: root.client.openWebsite("home")
                    }
                }

                // The two boxes: the server's numbers, formatted and nothing more.
                Item {
                    id: totalsBlock

                    objectName: "totalsBlock"
                    width: parent.width
                    height: root.totalsStatus === "error" ? totalsError.implicitHeight
                            : (tiles.visible ? tiles.height : skeletonTiles.height)

                    readonly property int tileWidth: Math.floor((width - 10) / 2)

                    Row {
                        id: tiles

                        objectName: "totalTiles"
                        spacing: 10
                        visible: root.totalsStatus === "ready"

                        TotalTile {
                            objectName: "tileCredit"
                            width: totalsBlock.tileWidth
                            label: qsTr("Hours left")
                            value: root.client && root.client.creditLeftText
                                   ? String(root.client.creditLeftText) : ""
                        }

                        TotalTile {
                            objectName: "tileHours"
                            width: totalsBlock.tileWidth
                            label: qsTr("Time played")
                            value: root.client && root.client.hoursPlayedText
                                   ? String(root.client.hoursPlayedText) : ""
                        }
                    }

                    // Loading, past the delay: two shimmer boxes.
                    Row {
                        id: skeletonTiles

                        objectName: "totalsLoading"
                        spacing: 10
                        visible: root.totalsLoading && root.totalsPastDelay

                        Repeater {
                            model: 2

                            delegate: Shimmer {
                                width: totalsBlock.tileWidth
                                height: 68
                                radius: Look.radiusFigure
                                animate: root.client ? root.client.animationEffects !== false : true
                            }
                        }
                    }

                    // Error: one box across both, with a way to try again. No number, and no zero.
                    Rectangle {
                        id: totalsError

                        objectName: "totalsError"
                        width: parent.width
                        implicitHeight: totalsErrorColumn.implicitHeight + 24
                        radius: Look.radiusFigure
                        color: Look.card
                        border.width: 1
                        border.color: Look.hair
                        visible: root.totalsStatus === "error"

                        Column {
                            id: totalsErrorColumn
                            x: 14
                            y: 12
                            width: parent.width - 28
                            spacing: 8

                            Text {
                                objectName: "totalsErrorText"
                                width: parent.width
                                text: qsTr("We couldn't load your totals")
                                wrapMode: Text.Wrap
                                color: Look.strong
                                font.family: Look.textFamily
                                font.pointSize: Look.pt(13.5)
                                font.weight: Font.DemiBold
                            }

                            SeatHubButton {
                                objectName: "totalsRetry"
                                variant: "ghost"
                                size: "small"
                                animate: root.client ? root.client.animationEffects !== false : true
                                text: qsTr("Try again")
                                onClicked: root.client.reloadTotals()
                            }

                            Text {
                                objectName: "totalsErrorReference"
                                visible: text.length > 0
                                text: root.client && root.client.totalsErrorReference
                                      ? String(root.client.totalsErrorReference) : ""
                                wrapMode: Text.NoWrap
                                color: Look.muted
                                font.family: Look.monoFamily
                                font.pointSize: Look.pt(12.5)
                            }
                        }
                    }
                }
            }
        }

        // Back, and Sign out at the bottom of the rail: no confirmation (sign-in is one step away); it
        // revokes on the server, deletes the local credential and lands on sign-in even offline.
        Column {
            id: actions

            x: 24
            y: parent.height - height - 20
            width: root.railWidth - 48
            spacing: 8

            SeatHubButton {
                objectName: "backButton"
                width: parent.width
                variant: "ghost"
                size: "small"
                animate: root.client ? root.client.animationEffects !== false : true
                text: qsTr("Back")

                onClicked: root.client.closeProfile()
            }

            SeatHubButton {
                objectName: "signOutButton"
                width: parent.width
                variant: "destructive"
                size: "small"
                animate: root.client ? root.client.animationEffects !== false : true
                text: qsTr("Sign out")

                onClicked: root.client.signOut()
            }
        }
    }

    // --- the table side -----------------------------------------------------------------------------

    Item {
        id: rightColumn

        objectName: "rightColumn"
        x: root.railWidth + Look.sidePadding
        y: 24
        width: root.width - x - Look.sidePadding
        height: root.height - 48

        SeatHubTabs {
            id: tabsBar

            objectName: "tabsBar"
            titles: root.lists.map(function (list) { return list.title })

            onCurrentIndexChanged: root.currentTab = tabsBar.currentIndex
        }

        Rectangle {
            id: tabsLine
            y: tabsBar.height + 12
            width: parent.width
            height: 1
            color: Look.hair
        }

        // One region under the tabs; the list of the selected tab fills it. The three lists are all
        // here and only the selected one shows, so each keeps its own scroll position and its state.
        Item {
            id: listRegion

            y: tabsLine.y + 17
            width: parent.width
            height: parent.height - y

            Repeater {
                model: root.lists

                delegate: SeatHubListView {
                    id: listView

                    required property int index
                    required property var modelData

                    objectName: "list_" + listView.modelData.key
                    anchors.fill: parent
                    visible: listView.index === root.currentTab
                    client: root.client
                    list: root.listFor(listView.index)
                    title: listView.modelData.title
                    columns: listView.modelData.columns
                    loadingText: listView.modelData.loading
                    emptyText: listView.modelData.empty
                    emptyActionText: listView.modelData.action
                    emptyActionGlyph: listView.modelData.glyph
                    errorTitle: listView.modelData.error
                    loadingDelay: root.loadingDelay

                    onNextPageRequested: root.client.loadNextPage(listView.modelData.key)

                    // A failed later page is asked for again; a failed first page starts the list over.
                    onRetryRequested: {
                        if (listView.moreFailed)
                            root.client.loadNextPage(listView.modelData.key)
                        else
                            root.client.reloadList(listView.modelData.key)
                    }

                    onEmptyActionTriggered: {
                        if (listView.modelData.key === "sessions")
                            root.client.closeProfile()
                        else
                            root.client.openTopUp()
                    }
                }
            }
        }
    }
}
