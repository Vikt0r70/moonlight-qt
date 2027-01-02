import QtQuick
import QtQuick.Controls
import SeatHub.Tokens 1.0

// The account is waiting for activation (10-UI-SPEC.md, S4). It has no header: there is no balance and
// nothing to go to until an operator activates the account. The page opens by itself when that
// happens, because the client's state moves.
//
// The frame is sign-in's: the logo top left, the TV wall on the right, one column 360 wide at x 48.
// Every part has a fixed place, and only the status line changes its words, so nothing moves.
Item {
    id: root

    objectName: "waitingScreen"

    /// The SeatHubClient facade. The only object this screen may talk to (D-35).
    property var client

    readonly property bool animate: root.client ? root.client.animationEffects !== false : true

    readonly property var contact: root.client && root.client.contact ? root.client.contact : ({})
    readonly property string contactStatus: root.contact.status ? String(root.contact.status) : "idle"
    readonly property bool contactLoading: root.contactStatus === "idle" || root.contactStatus === "loading"
    readonly property bool contactFailed: root.contactStatus === "error"
    readonly property string discordAddress: root.contactStatus === "ready" && root.contact.discord_url
                                             ? String(root.contact.discord_url) : ""
    readonly property string callNumber: root.contactStatus === "ready" && root.contact.call_number
                                         ? String(root.contact.call_number) : ""
    readonly property bool liveLost: root.client ? root.client.liveUpdatesPaused === true : false

    // Who is waiting. Kept from the last read that named them, so a read that starts again blanks
    // nothing.
    readonly property var account: root.client && root.client.account ? root.client.account : ({})
    property string username: ""
    property string phone: ""

    readonly property bool accountLoading: root.username === "" && root.client
                                           ? root.client.accountStatus === "loading" : false
    // A read that answers at once never flashes a skeleton.
    property bool accountPastDelay: false
    property bool contactPastDelay: false
    property bool copied: false

    // The column's top: 160 at 1100 x 720 and 120 at 960 x 640, counted from the top of the window,
    // the title bar included.
    readonly property int columnTop: Math.round((root.height - Look.titleBarHeight) / 2) - 200

    function focusPrimaryAction() {
        whatsapp.forceActiveFocus()
    }

    function keepAccount() {
        if (!root.account.username)
            return
        root.username = String(root.account.username)
        root.phone = root.account.phone ? String(root.account.phone) : ""
    }

    onAccountChanged: root.keepAccount()

    // The contact details are read when the page shows.
    Component.onCompleted: {
        root.keepAccount()
        if (root.client)
            root.client.loadContact()
    }

    Timer {
        interval: 300
        running: root.accountLoading
        onTriggered: root.accountPastDelay = true
    }

    Timer {
        interval: 300
        running: root.contactLoading
        onTriggered: root.contactPastDelay = true
    }

    Timer {
        id: copiedBack
        interval: 2000
        onTriggered: root.copied = false
    }

    // A grey bar where something is still being read.
    component Shimmer: Rectangle {
        id: bar
        property bool moving: true
        radius: Look.radiusBadge
        color: Look.raised2

        SequentialAnimation on opacity {
            running: bar.visible && bar.moving
            loops: Animation.Infinite
            NumberAnimation { to: 0.45; duration: Look.shimmer / 2 }
            NumberAnimation { to: 1; duration: Look.shimmer / 2 }
        }
    }

    // One item of the quiet row: text only, no border or fill.
    component RowLink: AbstractButton {
        id: link
        property bool underlined: false

        implicitHeight: 36
        leftPadding: 10
        rightPadding: 10
        activeFocusOnTab: true

        Accessible.role: Accessible.Button
        Accessible.name: link.text

        HoverHandler {
            cursorShape: Qt.PointingHandCursor
        }

        contentItem: Text {
            text: link.text
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            color: link.hovered ? Look.strong : Look.muted
            font.family: Look.textFamily
            font.pointSize: Look.pt(13)
            font.underline: link.underlined || link.hovered
        }

        background: Rectangle {
            color: "transparent"
            radius: Look.radiusBadge
            border.width: link.visualFocus ? 2 : 0
            border.color: Look.accent
        }
    }

    // A label and its value in the quiet box.
    component Detail: Column {
        id: detail
        property string label: ""
        property string value: ""
        property string valueName: ""

        Text {
            text: detail.label
            lineHeightMode: Text.FixedHeight
            lineHeight: 19
            color: Look.faint
            font.family: Look.textFamily
            font.pointSize: Look.pt(12)
        }

        Text {
            objectName: detail.valueName
            width: detail.width
            text: detail.value
            textFormat: Text.PlainText
            elide: Text.ElideRight
            lineHeightMode: Text.FixedHeight
            lineHeight: 22
            color: Look.text
            font.family: Look.textFamily
            font.weight: Font.Medium
            font.pointSize: Look.pt(15)
        }
    }

    SeatHubLogo {
        objectName: "waitingLogo"
        x: 48
        y: 36
        size: 22
    }

    TvWallPanel {
        anchors.left: parent.left
        anchors.leftMargin: Math.floor(root.width / 2.08) + 20
        anchors.right: parent.right
        anchors.rightMargin: 20
        anchors.top: parent.top
        anchors.topMargin: 20
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 20
        client: root.client
    }

    // While the account is not read: blank, then bars in the same places.
    Item {
        objectName: "waitingSkeleton"
        x: 48
        y: root.columnTop
        width: 360
        height: 456
        visible: root.accountLoading && root.accountPastDelay

        Accessible.role: Accessible.StaticText
        Accessible.name: qsTr("Checking your account")

        Shimmer { moving: root.animate; y: 4; width: 340; height: 26 }
        Shimmer { moving: root.animate; y: 38; width: 220; height: 26 }
        Shimmer { moving: root.animate; y: 92; width: 360; height: 50 }
        Shimmer { moving: root.animate; y: 160; width: 360; height: 122 }
        Shimmer { moving: root.animate; x: 40; y: 308; width: 280; height: 20 }
        Shimmer { moving: root.animate; x: 30; y: 366; width: 300; height: 16 }
        Shimmer { moving: root.animate; y: 412; width: 360; height: 44 }
    }

    Item {
        objectName: "waitingColumn"
        x: 48
        y: root.columnTop
        width: 360
        height: 456
        visible: !root.accountLoading

        Text {
            objectName: "waitingTitle"
            width: parent.width
            height: 68
            text: qsTr("Your account is waiting for activation")
            wrapMode: Text.Wrap
            lineHeightMode: Text.FixedHeight
            lineHeight: 34
            color: Look.strong
            font.family: Look.titleFamily
            font.weight: Font.ExtraBold
            font.pointSize: Look.pt(28)
        }

        SeatHubButton {
            id: whatsapp
            objectName: "waitingMessage"
            y: 92
            width: parent.width
            size: "large"
            text: qsTr("Message us on WhatsApp")
            animate: root.animate
            enabled: !root.contactLoading
            // Focus asked for while the address was not known yet arrives now.
            onEnabledChanged: if (whatsapp.enabled && whatsapp.focus) whatsapp.forceActiveFocus()
            onClicked: root.client.openActivationContact()
        }

        Rectangle {
            objectName: "waitingDetails"
            y: 160
            width: parent.width
            height: 122
            color: "transparent"
            radius: Look.radiusControl
            border.width: 1
            border.color: Look.quietLine

            Column {
                x: 14
                y: 14
                width: parent.width - 28
                spacing: 12

                Detail {
                    width: parent.width
                    label: qsTr("Username")
                    value: root.username
                    valueName: "waitingUsername"
                }

                Detail {
                    width: parent.width
                    label: qsTr("Your number")
                    value: root.phone
                    valueName: "waitingPhone"
                }
            }
        }

        Item {
            objectName: "waitingRow"
            y: 300
            width: parent.width
            height: 36

            Shimmer {
                objectName: "waitingContactShimmer"
                visible: root.contactLoading && root.contactPastDelay
                moving: root.animate
                anchors.centerIn: parent
                width: 280
                height: 20
            }

            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: 8

                RowLink {
                    objectName: "waitingDiscord"
                    visible: root.discordAddress !== ""
                    text: qsTr("Discord")
                    onClicked: root.client.openDiscord()
                }

                // Text, not a button: a PC does not dial.
                Text {
                    objectName: "waitingCall"
                    visible: root.callNumber !== ""
                    height: 36
                    leftPadding: 10
                    rightPadding: 10
                    verticalAlignment: Text.AlignVCenter
                    text: qsTr("Call %1").arg(root.callNumber)
                    textFormat: Text.PlainText
                    color: Look.muted
                    font.family: Look.textFamily
                    font.pointSize: Look.pt(13)
                }

                RowLink {
                    id: copyNumber
                    objectName: "waitingCopyNumber"
                    visible: root.callNumber !== ""
                    // As wide as the longer of its two words, so it never moves its neighbours.
                    width: Math.ceil(Math.max(copyWords.advanceWidth, copiedWords.advanceWidth)) + 22
                    text: root.copied ? qsTr("Copied") : qsTr("Copy number")
                    onClicked: {
                        root.client.copyText(root.callNumber)
                        root.copied = true
                        copiedBack.restart()
                    }

                    TextMetrics {
                        id: copyWords
                        font.family: Look.textFamily
                        font.pointSize: Look.pt(13)
                        text: qsTr("Copy number")
                    }

                    TextMetrics {
                        id: copiedWords
                        font: copyWords.font
                        text: qsTr("Copied")
                    }
                }

                RowLink {
                    objectName: "waitingContactRetry"
                    visible: root.contactFailed
                    text: qsTr("Try again")
                    onClicked: root.client.loadContact()
                }
            }
        }

        // The one line that changes: losing live updates is said over a failed contact read, and that
        // over the usual sentence.
        Item {
            objectName: "waitingStatusLine"
            y: 354
            width: parent.width
            height: 40

            Text {
                objectName: "waitingStatusText"
                visible: !root.liveLost && !root.contactFailed
                anchors.fill: parent
                text: qsTr("This page opens by itself when your account is active.")
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                color: Look.faint
                font.family: Look.textFamily
                font.pointSize: Look.pt(13)
            }

            Row {
                visible: !root.liveLost && root.contactFailed
                anchors.centerIn: parent
                spacing: 6

                Text {
                    id: failedMark
                    text: "◆"
                    color: Look.danger
                    font.family: Look.textFamily
                    font.pointSize: Look.pt(13)
                    Accessible.ignored: true
                }

                Text {
                    width: Math.min(implicitWidth, 360 - failedMark.width - 6)
                    text: qsTr("We couldn't load the contact details. Try again in a moment.")
                    wrapMode: Text.Wrap
                    color: Look.danger
                    font.family: Look.textFamily
                    font.pointSize: Look.pt(13)
                }
            }

            Row {
                visible: root.liveLost
                anchors.centerIn: parent

                Text {
                    height: 36
                    verticalAlignment: Text.AlignVCenter
                    text: qsTr("Reconnecting to RentaPC")
                    color: Look.faint
                    font.family: Look.textFamily
                    font.pointSize: Look.pt(13)
                }

                RowLink {
                    objectName: "waitingTryNow"
                    underlined: true
                    text: qsTr("Try now")
                    onClicked: root.client.retryNow()
                }
            }
        }

        SeatHubButton {
            objectName: "waitingSignOut"
            y: 412
            width: parent.width
            variant: "quiet"
            text: qsTr("Sign out")
            animate: root.animate
            onClicked: root.client.signOut()
        }
    }
}
