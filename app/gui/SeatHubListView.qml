import QtQuick
import QtQuick.Controls
import SeatHub.Tokens 1.0

// One of the profile's three histories: a table in a card (10-UI-SPEC S10).
//
// It draws a list model the facade owns (`SessionListModel` and its two siblings in
// `customer_lists.h`) and does nothing else: no request, no arithmetic on what a row says, no
// formatting. Every row is already display text - a title, a status word with its tone, an amount and
// a date - and `columns` says which of them this list shows, under which heading, and how wide.
// Nothing here can name a rig, because nothing it is given does.
//
// The card is a fixed box: a heading row that stays, and the rows that scroll under it. When the
// server said there is more, the rows end with `Load more`.
//
// Every state is its own, independent of the other two lists and of the rest of the profile:
//
//   loading      the first page is out. After 300 ms (a fast answer never flashes it): the named
//                line (`loadingText`) over shimmer rows.
//   empty        the list answered and is empty: one sentence and one action.
//   populated    the rows, then `Load more` or `You've reached the end.`
//   loading more `Loading more…` with its ring; the rows stay.
//   error        `errorTitle`, `Try again in a moment.`, `Try again` and the reference; a failure of
//                a later page shows the same under the loaded rows.
Item {
    id: root

    objectName: "seatHubListView"

    /// The list model from the facade (a `CustomerListModel`): `status`, `count`, `hasMore`,
    /// `loadingMore`, `moreFailed`, `errorReference`, and the six row roles.
    property var list: null

    /// The facade, for one thing: whether the customer turned animations off.
    property var client: null

    /// The list's own name (`Sessions`, `Credit history`, `Top-ups`): what a screen reader calls the
    /// region of rows when focus lands on it.
    property string title: ""

    /// The columns, left to right: `{ heading, role, share }`.
    property var columns: []

    /// The named loading line for this list.
    property string loadingText: ""

    /// The empty state's one sentence and its one action.
    property string emptyText: ""
    property string emptyActionText: ""
    property string emptyActionGlyph: ""

    /// What the error state is headed.
    property string errorTitle: ""

    /// How long a first page may take before its skeleton shows. A fast answer never flashes it.
    property int loadingDelay: 300

    /// The customer pressed `Load more`.
    signal nextPageRequested()

    /// `Try again`: the first page failed and is asked for again, or a later page did and is.
    signal retryRequested()

    /// The empty state's action (`Back to home`, or `Top up`).
    signal emptyActionTriggered()

    // What the model says. Every read is guarded, so a list that is not attached draws nothing.
    readonly property string status: root.list && root.list.status !== undefined
                                     ? String(root.list.status) : "idle"
    readonly property int rowCount: root.list && root.list.count !== undefined
                                    ? Number(root.list.count) : 0
    readonly property bool hasMore: root.list ? root.list.hasMore === true : false
    readonly property bool loadingMore: root.list ? root.list.loadingMore === true : false
    readonly property bool moreFailed: root.list ? root.list.moreFailed === true : false
    readonly property string errorReference: root.list && root.list.errorReference
                                             ? String(root.list.errorReference) : ""

    readonly property bool showLoading: root.status === "loading"
    readonly property bool showError: root.status === "error"
    readonly property bool showEmpty: root.status === "ready" && root.rowCount === 0
    readonly property bool showRows: root.status === "ready" && root.rowCount > 0

    /// True once a first page has been out for longer than `loadingDelay`.
    property bool pastLoadingDelay: false

    readonly property int headHeight: 44
    readonly property int rowHeight: 46
    readonly property int cellGap: 12
    readonly property int cellPadding: 18

    /// The width of column `index`: its share of what the padding and the gaps leave.
    function columnWidth(index) {
        let total = 0
        for (let i = 0; i < root.columns.length; ++i)
            total = total + root.columns[i].share
        if (total <= 0)
            return 0
        const room = root.width - 2 - root.cellPadding * 2 - root.cellGap * (root.columns.length - 1)
        return Math.max(0, Math.floor(room * root.columns[index].share / total))
    }

    function restartDelay() {
        root.pastLoadingDelay = root.showLoading && root.loadingDelay <= 0
        if (root.showLoading && root.loadingDelay > 0)
            delayTimer.restart()
        else
            delayTimer.stop()
    }

    onShowLoadingChanged: root.restartDelay()
    Component.onCompleted: root.restartDelay()

    Timer {
        id: delayTimer
        interval: root.loadingDelay
        onTriggered: root.pastLoadingDelay = root.showLoading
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

    component Reference: Text {
        visible: text.length > 0
        wrapMode: Text.NoWrap
        color: Look.muted
        font.family: Look.monoFamily
        font.pointSize: Look.pt(12.5)
    }

    component Hint: Text {
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.Wrap
        text: qsTr("Try again in a moment.")
        color: Look.muted
        font.family: Look.textFamily
        font.pointSize: Look.pt(13.5)
    }

    component ErrorTitle: Text {
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.Wrap
        color: Look.strong
        font.family: Look.textFamily
        font.pointSize: Look.pt(14.5)
        font.weight: Font.Bold
    }

    Rectangle {
        anchors.fill: parent
        radius: Look.radiusCard
        color: Look.card
        border.width: 1
        border.color: Look.hair
    }

    // The focus ring sits above the rows and is a border only, so the box never changes size when the
    // list takes focus.
    Rectangle {
        objectName: "listFocusRing"
        anchors.fill: parent
        z: 2
        radius: Look.radiusCard
        color: "transparent"
        border.width: 2
        border.color: Look.accent
        visible: rows.activeFocus
    }

    // --- the heading row ---------------------------------------------------------------------------

    Item {
        objectName: "headRow"
        x: 1
        y: 1
        width: root.width - 2
        height: root.headHeight - 1
        visible: root.status !== "idle"

        Rectangle {
            anchors.fill: parent
            radius: Look.radiusCard - 1
            color: Qt.rgba(1, 1, 1, 0.015)
        }

        Row {
            x: root.cellPadding
            height: parent.height
            spacing: root.cellGap

            Repeater {
                model: root.columns

                delegate: Text {
                    required property var modelData
                    required property int index

                    objectName: "headCell"
                    width: root.columnWidth(index)
                    height: root.headHeight - 1
                    verticalAlignment: Text.AlignVCenter
                    text: modelData.heading
                    elide: Text.ElideRight
                    color: Look.muted
                    font.family: Look.textFamily
                    font.pointSize: Look.pt(12)
                    font.weight: Font.DemiBold
                }
            }
        }

        Rectangle {
            anchors.bottom: parent.bottom
            width: parent.width
            height: 1
            color: Look.hair
        }
    }

    // --- populated ---------------------------------------------------------------------------------

    ListView {
        id: rows

        objectName: "rows"
        x: 1
        y: root.headHeight
        width: root.width - 2
        height: Math.max(0, root.height - root.headHeight - 1)
        visible: root.showRows
        clip: true
        model: root.list
        boundsBehavior: Flickable.StopAtBounds

        // The keyboard reaches and scrolls every list: the region is one tab stop, and the Up and
        // Down keys move through its rows. The current row is marked only while the list has focus.
        activeFocusOnTab: root.showRows
        keyNavigationEnabled: true
        keyNavigationWraps: false
        highlightMoveDuration: 0
        Accessible.role: Accessible.List
        Accessible.name: root.title

        // A list reset behind the view leaves no current row; focus lands on the first one.
        onActiveFocusChanged: if (rows.activeFocus && rows.count > 0 && rows.currentIndex < 0)
                                  rows.currentIndex = 0

        // Shows while there is more than fits, and not otherwise.
        ScrollBar.vertical: ScrollBar {
            policy: rows.contentHeight > rows.height ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
        }

        delegate: Rectangle {
            id: row

            required property string titleText
            required property string statusText
            required property string tone
            required property string amountText
            required property string amountTone
            required property string dateText

            function cellText(role) {
                switch (role) {
                case "titleText": return row.titleText
                case "statusText": return row.statusText
                case "amountText": return row.amountText
                case "dateText": return row.dateText
                default: return ""
                }
            }

            objectName: "listRow"
            width: ListView.view ? ListView.view.width : 0
            height: root.rowHeight
            color: hover.hovered || (row.ListView.isCurrentItem && rows.activeFocus)
                   ? Look.raised1 : "transparent"

            Accessible.role: Accessible.ListItem
            Accessible.name: root.columns.map(function (column) { return row.cellText(column.role) })
                                 .filter(function (part) { return part.length > 0 }).join(", ")

            HoverHandler {
                id: hover
            }

            Row {
                x: root.cellPadding
                height: parent.height
                spacing: root.cellGap

                Repeater {
                    model: root.columns

                    delegate: Item {
                        id: cell

                        required property var modelData
                        required property int index

                        readonly property string role: cell.modelData.role
                        readonly property bool marked: cell.role === "statusText" && row.tone.length > 0
                        readonly property bool mono: cell.role === "amountText" || cell.role === "dateText"
                        readonly property bool credit: cell.role === "amountText"
                                                       && row.amountTone === "good"

                        width: root.columnWidth(cell.index)
                        height: row.height

                        // A dot beside a status word: the mark is never colour alone.
                        Rectangle {
                            objectName: "statusDot"
                            visible: cell.marked
                            anchors.verticalCenter: parent.verticalCenter
                            width: 7
                            height: 7
                            radius: 3.5
                            color: row.tone === "good" ? Look.good : Look.faint
                        }

                        Text {
                            objectName: "cell_" + cell.role
                            x: cell.marked ? 14 : 0
                            width: parent.width - x
                            height: parent.height
                            verticalAlignment: Text.AlignVCenter
                            text: row.cellText(cell.role)
                            // A number or a date is never cut short: it shrinks to fit instead. Words
                            // wrap to a second line.
                            wrapMode: cell.mono ? Text.NoWrap : Text.Wrap
                            maximumLineCount: cell.mono ? 1 : 2
                            elide: cell.mono ? Text.ElideNone : Text.ElideRight
                            fontSizeMode: cell.mono ? Text.HorizontalFit : Text.FixedSize
                            minimumPointSize: Look.pt(10)
                            color: cell.credit ? Look.good
                                   : (cell.role === "titleText" ? Look.strong
                                      : (cell.role === "amountText" ? Look.text : Look.muted))
                            font.family: cell.mono ? Look.monoFamily : Look.textFamily
                            font.pointSize: Look.pt(cell.mono ? 12.5 : 13.5)
                            font.weight: cell.credit ? Font.DemiBold
                                         : (cell.role === "titleText" ? Font.Medium : Font.Normal)
                            font.features: { "tnum": 1 }
                        }
                    }
                }
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: Look.hair
            }
        }

        footer: Item {
            id: footer

            objectName: "footer"
            width: rows.width
            height: root.moreFailed && !root.loadingMore ? moreFailedColumn.height : 56

            Item {
                objectName: "footerMore"
                anchors.fill: parent
                visible: root.hasMore && !root.loadingMore && !root.moreFailed

                SeatHubButton {
                    objectName: "loadMore"
                    anchors.centerIn: parent
                    variant: "ghost"
                    size: "small"
                    animate: root.client ? root.client.animationEffects !== false : true
                    text: qsTr("Load more")
                    onClicked: root.nextPageRequested()
                    // A button below the fold is brought into view when the keyboard reaches it.
                    onActiveFocusChanged: if (activeFocus) rows.positionViewAtEnd()
                }
            }

            Item {
                objectName: "footerLoading"
                anchors.fill: parent
                visible: root.loadingMore

                SeatHubButton {
                    anchors.centerIn: parent
                    variant: "ghost"
                    size: "small"
                    busy: true
                    animate: root.client ? root.client.animationEffects !== false : true
                    text: qsTr("Loading more…")
                }
            }

            // A later page failed: the rows already loaded are still above it.
            Column {
                id: moreFailedColumn
                objectName: "footerError"
                visible: root.moreFailed && !root.loadingMore
                width: parent.width
                padding: 16
                spacing: 8

                ErrorTitle {
                    objectName: "footerErrorText"
                    width: parent.width - 32
                    text: root.errorTitle
                }

                Hint {
                    width: parent.width - 32
                }

                SeatHubButton {
                    objectName: "footerRetry"
                    anchors.horizontalCenter: parent.horizontalCenter
                    variant: "ghost"
                    size: "small"
                    animate: root.client ? root.client.animationEffects !== false : true
                    text: qsTr("Try again")
                    onClicked: root.retryRequested()
                }

                Reference {
                    objectName: "footerErrorReference"
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: root.errorReference
                }
            }

            // End of the feed: the list reloads when the profile is opened again.
            Text {
                objectName: "endOfFeed"
                anchors.fill: parent
                visible: !root.hasMore && !root.loadingMore && !root.moreFailed
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                text: qsTr("You've reached the end.")
                color: Look.faint
                font.family: Look.textFamily
                font.pointSize: Look.pt(13)
            }
        }
    }

    // --- loading: the named line over shimmer rows -------------------------------------------------

    Column {
        id: loading

        objectName: "loadingState"
        x: 1
        y: root.headHeight
        width: root.width - 2
        height: Math.max(0, root.height - root.headHeight - 1)
        visible: root.showLoading && root.pastLoadingDelay
        clip: true

        Text {
            objectName: "loadingLine"
            width: parent.width
            height: root.rowHeight
            leftPadding: root.cellPadding
            verticalAlignment: Text.AlignVCenter
            text: root.loadingText
            color: Look.muted
            font.family: Look.textFamily
            font.pointSize: Look.pt(13)
        }

        Repeater {
            model: 6

            delegate: Item {
                width: loading.width
                height: root.rowHeight

                Row {
                    x: root.cellPadding
                    height: parent.height
                    spacing: root.cellGap

                    Repeater {
                        model: root.columns

                        delegate: Item {
                            required property int index

                            width: root.columnWidth(index)
                            height: root.rowHeight

                            Shimmer {
                                objectName: "shimmerBar"
                                anchors.verticalCenter: parent.verticalCenter
                                width: Math.round(parent.width * 0.7)
                                height: 12
                                animate: root.client ? root.client.animationEffects !== false : true
                            }
                        }
                    }
                }

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 1
                    color: Look.hair
                }
            }
        }
    }

    // --- empty: one sentence and one action --------------------------------------------------------

    Item {
        objectName: "emptyState"
        x: 1
        y: root.headHeight
        width: root.width - 2
        height: Math.max(0, root.height - root.headHeight - 1)
        visible: root.showEmpty

        Column {
            anchors.centerIn: parent
            width: Math.min(parent.width - 32, 320)
            spacing: 16

            Text {
                objectName: "emptyText"
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                text: root.emptyText
                wrapMode: Text.Wrap
                color: Look.text
                font.family: Look.textFamily
                font.pointSize: Look.pt(14.5)
            }

            SeatHubButton {
                objectName: "emptyAction"
                anchors.horizontalCenter: parent.horizontalCenter
                variant: "ghost"
                size: "small"
                animate: root.client ? root.client.animationEffects !== false : true
                text: root.emptyActionText
                glyph: root.emptyActionGlyph
                onClicked: root.emptyActionTriggered()
            }
        }
    }

    // --- error: what failed, a way to try again, the reference -------------------------------------

    Column {
        objectName: "errorState"
        anchors.centerIn: parent
        width: Math.min(parent.width - 32, 360)
        spacing: 8
        visible: root.showError

        ErrorTitle {
            objectName: "errorText"
            width: parent.width
            text: root.errorTitle
        }

        Hint {
            width: parent.width
        }

        SeatHubButton {
            objectName: "retryButton"
            anchors.horizontalCenter: parent.horizontalCenter
            variant: "ghost"
            size: "small"
            animate: root.client ? root.client.animationEffects !== false : true
            text: qsTr("Try again")
            onClicked: root.retryRequested()
        }

        // ADR-0008: a reference is mono, never translated, never broken across lines.
        Reference {
            objectName: "errorReference"
            anchors.horizontalCenter: parent.horizontalCenter
            text: root.errorReference
        }
    }
}
