import QtQuick
import QtQuick.Controls
import SeatHub.Tokens 1.0

// Sign in (10-UI-SPEC.md, S2; `docs/spec/screens.md` §22; Phase 5 D-01 to D-06).
//
// ONE screen: one identifier field ("Email or phone"), one `Password` field with `Show`, and
// `Sign in`. A phone number and an email sign in through the same field and the same password
// (`POST /api/auth/login`); there is no code step and no separate email/password step. The country
// picker shows only while the field holds phone-shaped text (digits, spaces, `-`, `(`, `)`, `.` and one
// optional leading `+`, at least three digits - `SeatHubIdentifierField.classify`), its default is
// Jordan (`JO +962`) and any other country stays selectable.
//
// What goes out is the raw typed text and the picked ISO region: this screen never builds E.164 and
// never sends a doubled dial code. The server canonicalises a phone-shaped identifier with that
// region and treats anything else as an email.
//
// A refusal is the red box above the first field. When no account uses that email or phone it offers
// `Create an account on the website`; a disabled account gets `Contact support`. SeatHub never
// creates an account: signup, password reset, terms and privacy are the WEBSITE's, reached by a link
// (D-03, D-04), and no link carries a credential. The client never builds an address itself; it asks
// the facade to open one (`openWebsite`), so the addresses live in `web_origin.h` and nowhere in QML.
//
// A field-level mistake is named above its field before anything is sent.
//
// The typed password lives in the field for the length of one attempt and is cleared after it. It is
// never stored, never logged and never leaves this screen except as the argument of the sign-in call.
Item {
    id: root

    /// The SeatHubClient facade. The only object this screen may talk to (D-35).
    property var client

    /// Emitted when a sign-in succeeds and the view should move on.
    signal signedIn()

    // Local view state, not app state - it never leaves this screen.
    property bool signingIn: false
    readonly property bool working: root.signingIn

    /// A field-level mistake, named before anything is sent (shown above its own field).
    property string identifierError: ""
    property string passwordError: ""
    /// A refusal that names no field (the red box), with its ADR-0008 reference.
    property string errorText: ""
    property string errorReference: ""
    /// True after the server answered that no account uses that email or phone (C-SIGNIN): the
    /// website's sign-up page is then offered in the box.
    property bool noAccount: false
    /// True after the refusal code `account_disabled`: the box then offers `Contact support`.
    property bool disabledAccount: false

    property bool showPassword: false

    function clearErrors() {
        identifierError = ""
        passwordError = ""
        errorText = ""
        errorReference = ""
        noAccount = false
        disabledAccount = false
    }

    // The one action. A mistake the screen can see is named on its field and nothing is sent.
    function signInWithPassword() {
        clearErrors()
        var typed = identifierField.typed
        // An empty field, or text that is neither phone-shaped (three digits or more) nor shaped like
        // an email address, is named before a round trip is spent on it.
        if (typed === "" || identifierField.mode === "partial"
                || (identifierField.mode === "email" && !identifierField.looksLikeEmail)) {
            identifierError = qsTr("Enter your email or phone number.")
        }
        if (passwordField.text === "") {
            passwordError = qsTr("Enter your password.")
        }
        if (identifierError.length > 0) {
            identifierField.focusInput()
            return
        }
        if (passwordError.length > 0) {
            passwordField.forceActiveFocus()
            return
        }
        signingIn = true
        // The raw typed text and the picked region (the country in force: a number written with `+`
        // or `00` names its own). An email carries no region.
        client.signInWithPassword(typed, passwordField.text,
                                  identifierField.mode === "email" ? "" : identifierField.countryIso)
    }

    Component.onCompleted: identifierField.focusInput()

    Connections {
        target: root.client

        function onPasswordSignInRejected(message, reference, noAccount) {
            root.signingIn = false
            root.disabledAccount = root.client.signInRefusalCode === "account_disabled"
            // The message is SeatHub copy or the server's own sentence; the reference is what support
            // needs (ADR-0008).
            root.errorText = root.disabledAccount
                    ? qsTr("This account is disabled, so contact RentaPC support.") : message
            root.errorReference = reference ? reference : ""
            root.noAccount = noAccount === true
            // The password is held for one attempt only.
            passwordField.text = ""
            if (root.noAccount)
                identifierField.focusInput()
            else
                passwordField.forceActiveFocus()
        }

        function onPasswordSignInAccepted() {
            root.signingIn = false
            passwordField.text = ""
            root.signedIn()
        }
    }

    // A field-level mistake: a mark beside the colour, and the sentence.
    component ErrorLine: Row {
        id: line
        property string message: ""
        width: parent ? parent.width : 0
        spacing: 6
        visible: line.message.length > 0

        Text {
            id: mark
            objectName: "errorGlyph"
            text: "◆"
            color: Look.danger
            font.family: Look.textFamily
            font.pointSize: Look.pt(12.5)
            // Decoration beside the colour: the sentence is what is read out.
            Accessible.ignored: true
        }

        Text {
            width: line.width - mark.width - line.spacing
            text: line.message
            wrapMode: Text.Wrap
            color: Look.danger
            font.family: Look.textFamily
            font.pointSize: Look.pt(12.5)
        }
    }

    // A field's label.
    component FieldLabel: Text {
        color: Look.muted
        font.family: Look.textFamily
        font.weight: Font.Medium
        font.pointSize: Look.pt(12.5)
    }

    // A text link: underlined under the pointer, ringed for the keyboard.
    component TextLink: AbstractButton {
        id: link
        property real px: 12
        property color ink: Look.muted
        property string glyph: ""

        padding: 0
        activeFocusOnTab: true

        Accessible.role: Accessible.Button
        Accessible.name: link.text

        HoverHandler {
            cursorShape: Qt.PointingHandCursor
        }

        contentItem: Row {
            spacing: 4

            Text {
                text: link.text
                color: link.hovered ? Look.strong : link.ink
                font.family: Look.textFamily
                font.pointSize: Look.pt(link.px)
                font.underline: link.hovered
            }

            Text {
                objectName: "linkGlyph"
                visible: link.glyph !== ""
                text: link.glyph
                color: Look.muted
                font.family: Look.textFamily
                font.pointSize: Look.pt(link.px)
                Accessible.ignored: true
            }
        }

        background: Item {
            Rectangle {
                anchors.fill: parent
                anchors.margins: -4
                visible: link.visualFocus
                color: "transparent"
                radius: Look.radiusBadge
                border.width: 2
                border.color: Look.accent
            }
        }
    }

    // --- Left: the logo, the form, the links ---
    Item {
        id: pane
        objectName: "signInPane"
        width: Math.floor(root.width / 2.08)
        height: root.height

        SeatHubLogo {
            id: logo
            objectName: "signInLogo"
            x: 48
            y: 36
            size: 22
        }

        Item {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: logo.bottom
            anchors.bottom: footer.top
            anchors.leftMargin: 48
            anchors.rightMargin: 48

            Column {
                id: form
                objectName: "signInForm"
                width: Math.min(360, parent.width)
                anchors.verticalCenter: parent.verticalCenter
                spacing: 20

                Text {
                    objectName: "signInTitle"
                    text: qsTr("Sign in")
                    color: Look.strong
                    font.family: Look.titleFamily
                    font.weight: Font.ExtraBold
                    font.pointSize: Look.pt(28)
                }

                // A refusal that names no field: above the first field, with its reference.
                ErrorBox {
                    objectName: "refusalLine"
                    width: parent.width
                    visible: root.errorText.length > 0
                    client: root.client
                    text: root.errorText
                    reference: root.errorReference
                    linkText: root.noAccount ? qsTr("Create an account on the website")
                                             : (root.disabledAccount ? qsTr("Contact support") : "")
                    linkGlyph: root.noAccount ? "↗" : ""
                    linkName: root.noAccount ? "noAccountSignUp" : "supportLink"
                    onLinkActivated: {
                        if (root.noAccount)
                            root.client.openWebsite("signup")
                        else
                            root.client.openSupport()
                    }
                }

                // --- The identifier: an email or a phone number ---
                Column {
                    objectName: "identifierStep"
                    width: parent.width
                    spacing: 7

                    FieldLabel { text: qsTr("Email or phone") }

                    ErrorLine {
                        objectName: "fieldErrorLine"
                        message: root.identifierError
                    }

                    SeatHubIdentifierField {
                        id: identifierField
                        objectName: "identifierField"
                        width: parent.width
                        enabled: !root.working
                        countries: root.client && root.client.countries ? root.client.countries : []
                        defaultCountryCode: root.client && root.client.defaultCountryCode
                                            ? root.client.defaultCountryCode : "JO"
                        animate: root.client && root.client.animationEffects !== undefined
                                 ? root.client.animationEffects : true
                        errorText: root.identifierError
                        // Enter signs in; with the password still empty it moves on to it.
                        onAccepted: {
                            if (passwordField.text === "")
                                passwordField.forceActiveFocus()
                            else
                                root.signInWithPassword()
                        }
                        // What was wrong is no longer wrong once the customer edits the field, and a
                        // different identifier is a different question for the server.
                        onTextChanged: {
                            if (root.identifierError.length > 0) root.identifierError = ""
                            if (root.noAccount || root.disabledAccount) {
                                root.noAccount = false
                                root.disabledAccount = false
                                root.errorText = ""
                                root.errorReference = ""
                            }
                        }
                    }
                }

                // --- The password ---
                Column {
                    objectName: "passwordStep"
                    width: parent.width
                    spacing: 7

                    Item {
                        width: parent.width
                        height: Math.max(passwordLabel.implicitHeight, resetLink.implicitHeight)

                        FieldLabel {
                            id: passwordLabel
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("Password")
                            // `labelledBy` below gives this label an attached object, whose name is then
                            // empty unless set, so the label's own text is named here.
                            Accessible.name: text
                        }

                        TextLink {
                            id: resetLink
                            objectName: "forgotPasswordLink"
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("Reset password")
                            onClicked: root.client.openWebsite("reset")
                        }
                    }

                    ErrorLine {
                        objectName: "passwordErrorLine"
                        message: root.passwordError
                    }

                    TextField {
                        id: passwordField
                        objectName: "passwordField"
                        width: parent.width
                        height: Look.fieldHeight
                        enabled: !root.working
                        echoMode: root.showPassword ? TextInput.Normal : TextInput.Password
                        // No prediction, no history: this is a secret.
                        inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase
                        leftPadding: 12
                        rightPadding: reveal.width + 8
                        placeholderText: qsTr("Enter your password")
                        placeholderTextColor: Look.faint
                        color: Look.text
                        font.family: Look.textFamily
                        font.pointSize: Look.pt(14.5)
                        // Qt reports an empty `Accessible.name` for a password-echo field while
                        // accessibility is active (QQuickAccessibleAttached::name), so the label
                        // relation is what tells a screen reader this field is "Password".
                        Accessible.name: qsTr("Password")
                        Accessible.labelledBy: passwordLabel
                        Accessible.description: root.passwordError
                        background: Rectangle {
                            radius: Look.radiusControl
                            color: Look.input
                            border.width: 1
                            border.color: root.passwordError.length > 0
                                          ? Look.danger
                                          : (passwordField.activeFocus ? Look.accent : Look.outline)

                            Rectangle {
                                anchors.fill: parent
                                anchors.margins: -1
                                visible: passwordField.activeFocus
                                color: "transparent"
                                radius: Look.radiusControl + 1
                                border.width: 1
                                border.color: Look.accent
                            }
                        }
                        onAccepted: root.signInWithPassword()
                        onTextChanged: if (root.passwordError.length > 0) root.passwordError = ""

                        SeatHubButton {
                            id: reveal
                            objectName: "revealPassword"
                            anchors.right: parent.right
                            anchors.rightMargin: 4
                            anchors.verticalCenter: parent.verticalCenter
                            variant: "quiet"
                            size: "small"
                            animate: root.client ? root.client.animationEffects !== false : true
                            text: root.showPassword ? qsTr("Hide") : qsTr("Show")
                            Accessible.name: root.showPassword ? qsTr("Hide password")
                                                               : qsTr("Show password")
                            onClicked: root.showPassword = !root.showPassword
                        }
                    }
                }

                // --- Primary action: busy while the server is asked ---
                SeatHubButton {
                    objectName: "primaryAction"
                    width: parent.width
                    size: "large"
                    enabled: !root.working
                    busy: root.working
                    animate: root.client ? root.client.animationEffects !== false : true
                    text: root.working ? qsTr("Signing in…") : qsTr("Sign in")
                    onClicked: root.signInWithPassword()
                }

                Item {
                    width: parent.width
                    height: Math.max(newHere.implicitHeight, createLink.implicitHeight)

                    Text {
                        id: newHere
                        objectName: "newHereLine"
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("New to RentaPC?")
                        color: Look.faint
                        font.family: Look.textFamily
                        font.pointSize: Look.pt(13)
                    }

                    TextLink {
                        id: createLink
                        objectName: "createAccountLink"
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        px: 13
                        ink: Look.text
                        text: qsTr("Create an account on the website")
                        glyph: "↗"
                        onClicked: root.client.openWebsite("signup")
                    }
                }
            }
        }

        Row {
            id: footer
            x: 48
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 36
            spacing: 16

            TextLink {
                objectName: "termsLink"
                ink: Look.faint
                text: qsTr("Terms")
                onClicked: root.client.openWebsite("terms")
            }

            TextLink {
                objectName: "privacyLink"
                ink: Look.faint
                text: qsTr("Privacy")
                onClicked: root.client.openWebsite("privacy")
            }
        }
    }

    // --- Right: the TV wall's panel ---
    TvWallPanel {
        anchors.left: pane.right
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.margins: 20
        client: root.client
    }
}
