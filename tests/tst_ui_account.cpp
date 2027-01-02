/*****************************************************************************
 * QML shell tests: the restore splash, Sign in and the Profile.
 * The stand-ins and helpers are in `ui_fixture.h`.
 *****************************************************************************/

#include <functional>

#include "ui_fixture.h"
#include "seathub/tv_wall_item.h"

using namespace UiFixture;

class TstUiAccount : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void theProfileIsRoutedAsAViewInsideHomeAndHomeNoLongerSignsOut();
    void theProfileShowsTheThreeIdentityRowsReadOnlyWithTheEmailMarkInWords();
    void aMissingEmailOrPhoneKeepsItsRowAndSaysNotAdded();
    void longIdentityValuesWrapInsideTheColumnInsteadOfBeingCut();
    void theIdentityBlockHasItsOwnLoadingAndErrorStates();
    void theTwoTotalsAreDrawnFromTheServersNumbersAndHaveTheirOwnStates();
    void theTabsSelectByClickAndByArrowKeysAndOnlyTheSelectedOneIsATabStop();
    void aListDrawsEachOfItsStates();
    void aListAsksForTheNextPageOnlyWhenItsRowsEnd();
    void theProfileAsksOnlyForTheListItShowsAndTheOthersWaitForTheirTab();
    void oneListFailingLeavesTheOthersTheTotalsAndTheIdentityIntact();
    void aRowNamesNoRigAndNoProfileFileCanReadOne();
    void signOutBackAndTheWebsiteLinkFromTheProfileReachTheFacade();
    void theEmptyActionsGoWhereTheirWordsSay();
    void theProfileFitsItsWindowAndKeepsTheListWideEnough();
    void theProfileIsTheDrawnOne();
    void eachListSaysWhatItIsDoing();
    void theProfileStatesAreDrawnForThePictures();
    void restoreSplashShowsItsLineAndNeverTheSignInForm();
    void signInScreenShowsOneFieldAndOnePasswordAndNoCodeStep();
    void identifierFieldShowsTheTagAtThreeDigitsAndHidesItOnALetter();
    void identifierFieldNamesTheCountryANumberWritesForItself();
    void identifierFieldKeepsTheDigitsWhenTheCountryChanges();
    void aLongEmailScrollsInsideTheFieldInsteadOfResizingIt();
    void theTagRevealsThroughOpacityAndATransformNeverALayoutProperty();
    void countryPickerSearchesByNameOrDialDigitsAndSaysSoWhenNothingMatches();
    void countryPickerHighlightsTheCountryInForceAndPicksIt();
    void countryPickerReadsOnlyTheBundledListAndElidesLongNames();
    void signInSendsAPhoneAsTypedWithThePickedRegionThroughThePassword();
    void signInAnEmailSendsNoRegionAndHidesTheCountryTag();
    void signInNamesAFieldLevelMistakeBeforeAnythingIsSent();
    void signInShowsARefusalVerbatimAndClearsThePassword();
    void signInOffersTheWebsiteSignUpWhenNoAccountMatches();
    void signInKeepsTheWidthOfTheBusyControl();
    void signInOpensTheWebsiteForSignupAndResetAndHasNoScreenOfItsOwn();
    void theSignInPasswordKeepsItsNameWhileAccessibilityIsActive();
    void accountScreensHaveSpecStates();
    void theSplashIsTheDrawnOne();
    void signInHasTheDrawnPartsInOrder();
    void aMissingValueIsSaidAboveItsField();
    void aRefusalStandsAboveTheFirstField();
    void aDisabledAccountCanWriteToUs();
    void signInOpensTermsAndPrivacy();
    void theSignInStatesAreDrawnForThePictures();
    void theWaitingScreenKeepsItsPlaces();
    void lineFiveShowsTheLowestMessage();
    void aMissingContactLeavesTheRow();
    void theNumberIsCopied();
    void withoutContactDetailsWhatsAppStillOpens();
    void aReadAgainKeepsTheWaitingScreen();
    void theBlockedScreenUsesTheSamePlaces();
    void theAccountStatesAreDrawnForThePictures();

private:
    // The per-screen halves of the spec-states test, each run at both desktop sizes. A QVERIFY
    // inside one returns from it only, so the slot checks `currentTestFailed()` after each.
    void checkSignInAt(const QSize& size);
    void checkRestoreSplashAt(const QSize& size);
    void checkProfileAt(const QSize& size);
};

void TstUiAccount::initTestCase()
{
    QVERIFY2(!guiDir().isEmpty(), "app/gui could not be located from the test binary");
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    qmlRegisterType<seathub::TvWallItem>("SeatHub.Look", 1, 0, "TvWall");
    // The wall draws on a graphics card and is not what these tests look at. The picture test
    // switches it on again.
    seathub::TvWallItem::setUnavailableForTests(true);
}

void TstUiAccount::restoreSplashShowsItsLineAndNeverTheSignInForm()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    QString error;
    QScopedPointer<QObject> splash(instantiate(&engine, QStringLiteral("RestoreSplash.qml"), &error));
    QVERIFY2(splash, qPrintable(error));

    // 10-UI-SPEC.md, S1, verbatim.
    QVERIFY2(findVisibleTextItem(splash.data(), QStringLiteral("Confirming your session…")),
             "the restore splash must show the contract's line");

    // No form, no field, no button, and no balance element (there is no balance before sign-in).
    for (QObject* item : splash->findChildren<QObject*>()) {
        QVERIFY2(!item->inherits("QQuickButton"), "the splash has no action");
        QVERIFY2(!item->inherits("QQuickTextInput"), "the splash has no field");
    }
    QVERIFY(!splash->findChild<QObject*>(QStringLiteral("balancePill")));
    for (const QString& formText : { QStringLiteral("Enter your phone number"),
                                     QStringLiteral("Continue"), QStringLiteral("Sign in") }) {
        QVERIFY2(!findTextItem(splash.data(), formText),
                 qPrintable(QStringLiteral("the splash must not carry sign-in copy: ") + formText));
    }
}

void TstUiAccount::signInScreenShowsOneFieldAndOnePasswordAndNoCodeStep()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("SignInScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    // C-SIGNIN: the one field, the password and `Sign in` are all there at once, for a phone and an
    // email alike. There is no `Continue` step and no code step.
    QVERIFY2(findVisibleTextItem(screen.data(), QStringLiteral("Email or phone")),
             "the identifier field is on screen from the start");
    QVERIFY2(findVisibleTextItem(screen.data(), QStringLiteral("Password")),
             "the password is on screen from the start, not behind a Continue step");
    QVERIFY2(findVisibleTextItem(screen.data(), QStringLiteral("Show")), "the reveal control");
    QVERIFY2(!findVisibleTextItem(screen.data(), QStringLiteral("Continue")), "no Continue step remains");
    QVERIFY2(!findVisibleTextItem(screen.data(), QStringLiteral("Enter the 6-digit code")),
             "no code step remains");
    QObject* offer = screen->findChild<QObject*>(QStringLiteral("noAccountSignUp"));
    QVERIFY2(!offer || !offer->property("visible").toBool(),
             "the sign-up offer in the red box belongs to a no-account answer");

    // Nothing in the screen's source talks to a code route, and it never builds a phone number.
    const QString source = readSource(guiDir() + QStringLiteral("/SignInScreen.qml"));
    QVERIFY(!source.isEmpty());
    for (const QString& retired : { QStringLiteral("verifyOtp"), QStringLiteral("requestOtp"),
                                    QStringLiteral("toE164"), QStringLiteral("SeatHubOTPField"),
                                    QStringLiteral("otpRequested") }) {
        QVERIFY2(!source.contains(retired), qPrintable(retired));
    }

    // Audit F2: a refusal that names no field is visible, with its ADR-0008 reference in mono.
    const QString rejected = QStringLiteral("That password is wrong.");
    client.deliverPasswordRejected(rejected, QStringLiteral("SH-4F7KQ2"));
    QVERIFY2(findVisibleTextItem(screen.data(), rejected),
             "a refusal must show the control plane's reason (audit F2)");
    QObject* codeItem = findVisibleTextItem(screen.data(), QStringLiteral("SH-4F7KQ2"));
    QVERIFY2(codeItem, "the ADR-0008 reference must be rendered");
    QCOMPARE(codeItem->property("font").value<QFont>().family(),
             engine.singletonInstance<QObject*>("SeatHub.Tokens", "Look")->property("monoFamily").toString());
}

namespace {

// TextInput.Normal and TextInput.Password (`QQuickTextInput::EchoMode`).
const int kEchoNormal = 0;

const int kEchoPassword = 2;

// A loaded identifier field with the bundled list, the machine's-region default and no animation.
struct FieldFixture
{
    QQmlEngine engine;
    QScopedPointer<QObject> field;
    QString error;

    bool load()
    {
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        registerTokenSingletons(&engine);
        field.reset(instantiate(&engine, QStringLiteral("SeatHubIdentifierField.qml"), &error));
        if (!field) {
            return false;
        }
        field->setProperty("animate", false);
        field->setProperty("countries", QVariant::fromValue(bundledCountries()));
        field->setProperty("defaultCountryCode", QStringLiteral("JO"));
        return true;
    }

    void type(const QString& text) { field->setProperty("text", text); }
    QString mode() const { return field->property("mode").toString(); }
    bool tagShown() const { return field->property("tagShown").toBool(); }
    QString iso() const { return field->property("countryIso").toString(); }
    QString dial() const { return field->property("countryDial").toString(); }
    double reveal() const { return field->property("reveal").toDouble(); }
};

} // namespace

void TstUiAccount::identifierFieldShowsTheTagAtThreeDigitsAndHidesItOnALetter()
{
    FieldFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));

    // Nothing typed: no tag, no mode.
    QCOMPARE(fx.mode(), QStringLiteral("empty"));
    QVERIFY(!fx.tagShown());
    QCOMPARE(fx.reveal(), 0.0);

    // One and two digits are a number being typed, but not yet enough for the tag (screens.md §22).
    fx.type(QStringLiteral("07"));
    QCOMPARE(fx.mode(), QStringLiteral("partial"));
    QVERIFY(!fx.tagShown());

    // Three digits: the tag appears, on the machine's region by default.
    fx.type(QStringLiteral("079"));
    QCOMPARE(fx.mode(), QStringLiteral("phone"));
    QVERIFY(fx.tagShown());
    QCOMPARE(fx.reveal(), 1.0);
    QCOMPARE(fx.iso(), QStringLiteral("JO"));
    QCOMPARE(fx.dial(), QStringLiteral("+962"));

    // Separators and a leading plus do not change what it is; Arabic-Indic digits are read as digits.
    fx.type(QStringLiteral("(079) 000-00.00"));
    QVERIFY(fx.tagShown());
    fx.type(QString::fromUtf16(u"\u0660\u0667\u0669"));
    QCOMPARE(fx.mode(), QStringLiteral("phone"));
    QVERIFY(fx.tagShown());

    // A letter hides it at once, and so does an at-sign.
    fx.type(QStringLiteral("079a"));
    QCOMPARE(fx.mode(), QStringLiteral("email"));
    QVERIFY(!fx.tagShown());
    QCOMPARE(fx.reveal(), 0.0);

    fx.type(QStringLiteral("079"));
    QVERIFY(fx.tagShown());
    fx.type(QStringLiteral("079@"));
    QCOMPARE(fx.mode(), QStringLiteral("email"));
    QVERIFY(!fx.tagShown());

    // An email as a whole is an email, and never grows a tag.
    fx.type(QStringLiteral("lina@example.com"));
    QCOMPARE(fx.mode(), QStringLiteral("email"));
    QVERIFY(!fx.tagShown());
    QVERIFY(fx.field->property("looksLikeEmail").toBool());

    // Back to nothing: the tag goes with the text.
    fx.type(QString());
    QVERIFY(!fx.tagShown());
}

void TstUiAccount::identifierFieldNamesTheCountryANumberWritesForItself()
{
    FieldFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));

    // A leading plus wins over the tag, and the tag then shows the country the number matched.
    fx.type(QStringLiteral("+447911123456"));
    QVERIFY(fx.tagShown());
    QCOMPARE(fx.iso(), QStringLiteral("GB"));
    QCOMPARE(fx.dial(), QStringLiteral("+44"));
    // ...without changing the country the customer picked.
    QCOMPARE(fx.field->property("countryCode").toString(), QStringLiteral("JO"));

    // So does the international prefix written as a double zero.
    fx.type(QStringLiteral("00966501234567"));
    QCOMPARE(fx.iso(), QStringLiteral("SA"));

    // The longest dial code is the match: `+1876` is Jamaica, not the `+1` of Canada or the US.
    fx.type(QStringLiteral("+18765550123"));
    QCOMPARE(fx.iso(), QStringLiteral("JM"));
    fx.type(QStringLiteral("+14155550123"));
    QCOMPARE(fx.dial(), QStringLiteral("+1"));

    // A number with no prefix is the picked country's.
    fx.type(QStringLiteral("0790000000"));
    QCOMPARE(fx.iso(), QStringLiteral("JO"));
}

void TstUiAccount::identifierFieldKeepsTheDigitsWhenTheCountryChanges()
{
    FieldFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));

    fx.type(QStringLiteral("0790000000"));
    QCOMPARE(fx.iso(), QStringLiteral("JO"));

    QVERIFY(QMetaObject::invokeMethod(fx.field.data(), "setCountry", Q_ARG(QVariant, QStringLiteral("GB"))));

    QCOMPARE(fx.field->property("text").toString(), QStringLiteral("0790000000"));
    QCOMPARE(fx.iso(), QStringLiteral("GB"));
    QCOMPARE(fx.dial(), QStringLiteral("+44"));
    // The dial code a national number is completed with follows the tag.
    QCOMPARE(fx.field->property("selectedDial").toString(), QStringLiteral("+44"));
    QVERIFY(fx.tagShown());
}

void TstUiAccount::aLongEmailScrollsInsideTheFieldInsteadOfResizingIt()
{
    FieldFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));

    QObject* input = fx.field->findChild<QObject*>(QStringLiteral("identifierInput"));
    QObject* frame = fx.field->findChild<QObject*>(QStringLiteral("identifierFrame"));
    QVERIFY(input && frame);

    fx.type(QStringLiteral("lina@example.com"));
    const double fieldWidth = fx.field->property("width").toDouble();
    const double fieldHeight = fx.field->property("height").toDouble();
    const double frameWidth = frame->property("width").toDouble();
    const double inputWidth = input->property("width").toDouble();
    QVERIFY(inputWidth > 0);

    fx.type(QString(200, QLatin1Char('a')) + QStringLiteral("@example.com"));
    QCOMPARE(fx.field->property("width").toDouble(), fieldWidth);
    QCOMPARE(fx.field->property("height").toDouble(), fieldHeight);
    QCOMPARE(frame->property("width").toDouble(), frameWidth);
    QCOMPARE(input->property("width").toDouble(), inputWidth);
    // The text is wider than the box it sits in, so it scrolls there: it does not wrap either.
    QVERIFY(input->property("contentWidth").toDouble() > inputWidth);
    QCOMPARE(input->property("clip").toBool(), true);
}

void TstUiAccount::theTagRevealsThroughOpacityAndATransformNeverALayoutProperty()
{
    // The motion contract (`ui.md` §6, screens.md §22): nothing animates a width, an x or a padding.
    // QML cannot be measured frame by frame in a test, so the source is what is read: every
    // animation, and every Behavior, in the three sign-in files.
    const QStringList files = { QStringLiteral("SeatHubIdentifierField.qml"),
                                QStringLiteral("SeatHubCountryPicker.qml"),
                                QStringLiteral("SignInScreen.qml") };
    const QRegularExpression layoutProperty(
        QStringLiteral("(?:width|height|x|y|implicitWidth|implicitHeight|padding|leftPadding|"
                       "rightPadding|topPadding|bottomPadding|leftMargin|rightMargin|spacing)"));
    const QRegularExpression behaviorOn(QStringLiteral("Behavior\\s+on\\s+([A-Za-z_.]+)"));
    const QRegularExpression animatedProperty(
        QStringLiteral("(?:Number|Property|Parallel|Sequential)?Animation\\s+on\\s+([A-Za-z_.]+)"));
    const QRegularExpression propertyList(
        QStringLiteral("\\bproperties?\\s*:\\s*\"([^\"]+)\""));

    bool sawReveal = false;
    for (const QString& file : files) {
        const QString source = readSource(guiDir() + QLatin1Char('/') + file);
        QVERIFY2(!source.isEmpty(), qPrintable(file));

        for (const QRegularExpression& re : { behaviorOn, animatedProperty }) {
            QRegularExpressionMatchIterator it = re.globalMatch(source);
            while (it.hasNext()) {
                const QString property = it.next().captured(1);
                QVERIFY2(!QRegularExpression(QStringLiteral("^(?:") + layoutProperty.pattern()
                                             + QStringLiteral(")$")).match(property).hasMatch(),
                         qPrintable(file + QStringLiteral(" animates the layout property ") + property));
                if (property == QLatin1String("reveal")) {
                    sawReveal = true;
                }
            }
        }
        QRegularExpressionMatchIterator named = propertyList.globalMatch(source);
        while (named.hasNext()) {
            const QString list = named.next().captured(1);
            for (const QString& property : list.split(QLatin1Char(','))) {
                QVERIFY2(!QRegularExpression(QStringLiteral("^(?:") + layoutProperty.pattern()
                                             + QStringLiteral(")$")).match(property.trimmed()).hasMatch(),
                         qPrintable(file + QStringLiteral(" animates the layout property ") + property));
            }
        }
    }
    QVERIFY2(sawReveal, "the tag's reveal is the one animated value");

    // The reveal drives opacity and a transform, and the animation is 180ms ease-out.
    const QString field = readSource(guiDir() + QStringLiteral("/SeatHubIdentifierField.qml"));
    QVERIFY(field.contains(QStringLiteral("opacity: root.reveal")));
    QVERIFY(field.contains(QStringLiteral("Translate { x: (1 - root.reveal) * -8 }")));
    QVERIFY(field.contains(QStringLiteral("duration: Look.fast")));
    QVERIFY(field.contains(QStringLiteral("Easing.OutCubic")));
    // With Windows' animation effects off there is no transition.
    QVERIFY(field.contains(QStringLiteral("enabled: root.animate")));
    // The tag is a real button that reads its own country aloud.
    QVERIFY(field.contains(QRegularExpression(QStringLiteral("Button\\s*\\{\\s*id:\\s*tagButton"))));
    QVERIFY(field.contains(QStringLiteral("Accessible.name: qsTr(\"Country code: %1\").arg(root.country.name)")));
}

void TstUiAccount::countryPickerSearchesByNameOrDialDigitsAndSaysSoWhenNothingMatches()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    QString error;
    QScopedPointer<QObject> picker(instantiate(&engine, QStringLiteral("SeatHubCountryPicker.qml"), &error));
    QVERIFY2(picker, qPrintable(error));
    const QVariantList countries = bundledCountries();
    QVERIFY(countries.size() > 100);
    picker->setProperty("model", QVariant::fromValue(countries));

    auto matched = [&picker](const QString& query) {
        picker->setProperty("query", query);
        return picker->property("matchedIsoList").toString().split(QLatin1Char(','),
                                                                    Qt::SkipEmptyParts);
    };

    // Nothing typed: every country.
    QCOMPARE(matched(QString()).size(), countries.size());
    QVERIFY(!picker->property("noMatches").toBool());

    // By name, anywhere in it, in any case.
    QVERIFY(matched(QStringLiteral("jord")).contains(QStringLiteral("JO")));
    QVERIFY(matched(QStringLiteral("KINGDOM")).contains(QStringLiteral("GB")));
    {
        const QStringList united = matched(QStringLiteral("united"));
        QCOMPARE(QSet<QString>(united.begin(), united.end()).size(), 3);
    }
    // // Arab Emirates, Kingdom, States

    // By the digits a dial code starts with: `962`, `+962` and `00962` all mean the same.
    for (const QString& query : { QStringLiteral("962"), QStringLiteral("+962"), QStringLiteral("00962") }) {
        const QStringList hits = matched(query);
        QVERIFY2(hits.contains(QStringLiteral("JO")), qPrintable(query));
        QVERIFY2(hits.size() < 10, qPrintable(query));
    }
    QVERIFY(matched(QStringLiteral("+44")).contains(QStringLiteral("GB")));
    // A dial-code query matches from the start of the code, not from its middle.
    QVERIFY(!matched(QStringLiteral("62")).contains(QStringLiteral("JO")));

    // Nothing matches: a sentence says so, and the list is gone.
    QVERIFY(matched(QStringLiteral("zzzzzz")).isEmpty());
    QVERIFY(picker->property("noMatches").toBool());
    QObject* line = picker->findChild<QObject*>(QStringLiteral("noMatchLine"));
    QVERIFY(line);
    QCOMPARE(line->property("text").toString(), QStringLiteral("No country matches that."));
    QVERIFY(line->property("visible").toBool());
    QObject* list = picker->findChild<QObject*>(QStringLiteral("countryList"));
    QVERIFY(list);
    QVERIFY(!list->property("visible").toBool());

    // And the line is quiet again once something matches.
    QVERIFY(!matched(QStringLiteral("jordan")).isEmpty());
    QVERIFY(!line->property("visible").toBool());
}

void TstUiAccount::countryPickerHighlightsTheCountryInForceAndPicksIt()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    QString error;
    QScopedPointer<QObject> picker(instantiate(&engine, QStringLiteral("SeatHubCountryPicker.qml"), &error));
    QVERIFY2(picker, qPrintable(error));
    picker->setProperty("model", QVariant::fromValue(bundledCountries()));
    picker->setProperty("selectedIso", QStringLiteral("SA"));

    QSignalSpy picked(picker.data(), SIGNAL(picked(QString)));
    QSignalSpy dismissed(picker.data(), SIGNAL(dismissed()));

    // Opening puts the highlight on the country in force: choosing at once picks it.
    QVERIFY(QMetaObject::invokeMethod(picker.data(), "reset"));
    QVERIFY(QMetaObject::invokeMethod(picker.data(), "pickCurrent"));
    QCOMPARE(picked.count(), 1);
    QCOMPARE(picked.first().first().toString(), QStringLiteral("SA"));

    // A search leaves the first match highlighted, so Enter picks it.
    picker->setProperty("query", QStringLiteral("jord"));
    QObject* search = picker->findChild<QObject*>(QStringLiteral("countrySearch"));
    QVERIFY(search);
    search->setProperty("text", QStringLiteral("jord"));
    QVERIFY(QMetaObject::invokeMethod(picker.data(), "pickCurrent"));
    QCOMPARE(picked.count(), 2);
    QCOMPARE(picked.last().first().toString(), QStringLiteral("JO"));

    // Escape asks the host to close the popup; it picks nothing.
    QKeyEvent press(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QCoreApplication::sendEvent(search, &press);
    QCOMPARE(dismissed.count(), 1);
    QCOMPARE(picked.count(), 2);
}

void TstUiAccount::countryPickerReadsOnlyTheBundledListAndElidesLongNames()
{
    const QString source = readSource(guiDir() + QStringLiteral("/SeatHubCountryPicker.qml"));
    QVERIFY(!source.isEmpty());

    // It fetches nothing: no network object, no address, no include.
    for (const QString& forbidden : { QStringLiteral("XMLHttpRequest"), QStringLiteral("http://"),
                                      QStringLiteral("https://"), QStringLiteral("WebSocket"),
                                      QStringLiteral("Qt.include"), QStringLiteral("fetch(") }) {
        QVERIFY2(!source.contains(forbidden), qPrintable(forbidden));
    }
    // Its data is the model it is given, and the field gives it the facade's bundled list.
    QVERIFY(source.contains(QStringLiteral("property var model")));
    const QString field = readSource(guiDir() + QStringLiteral("/SeatHubIdentifierField.qml"));
    QVERIFY(field.contains(QStringLiteral("model: root.countries")));
    QVERIFY(readSource(guiDir() + QStringLiteral("/SignInScreen.qml"))
                .contains(QStringLiteral("root.client.countries")));

    // A long name elides in its row, and the whole name is the row's accessible name.
    QVERIFY(source.contains(QStringLiteral("elide: Text.ElideRight")));
    QVERIFY(source.contains(QStringLiteral("Accessible.name: row.modelData.name + \", \" + row.modelData.dial")));
    // The list is at most 256px and scrolls inside itself.
    QVERIFY(source.contains(QStringLiteral("height: Math.min(contentHeight, 256)")));
    QVERIFY(source.contains(QStringLiteral("clip: true")));
    // Escape closes it.
    QVERIFY(source.contains(QStringLiteral("Keys.onEscapePressed: root.dismissed()")));

    // And the data really is bundled: the resource file the app links, with the list in it.
    const QString countries = readSource(guiDir() + QStringLiteral("/../seathub/countries.qrc"));
    QVERIFY(countries.contains(QStringLiteral("countries.json")));
    const QString app = readSource(guiDir() + QStringLiteral("/../app.pro"));
    QVERIFY(app.contains(QStringLiteral("seathub/countries.qrc")));
}

namespace {

// The sign-in screen with a stand-in facade, the field's animation off, ready to type into.
struct SignInFixture
{
    QQmlEngine engine;
    FakeShellClient client;
    QScopedPointer<QObject> screen;
    QString error;

    bool load()
    {
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        registerTokenSingletons(&engine);
        screen.reset(instantiate(&engine, QStringLiteral("SignInScreen.qml"), &error));
        if (!screen) {
            return false;
        }
        screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client)));
        // A window-sized parent, so the card has a width to be measured against.
        screen->setProperty("width", 960);
        screen->setProperty("height", 640);
        return true;
    }

    QObject* child(const char* name) const { return screen->findChild<QObject*>(QLatin1String(name)); }
    QObject* field() const { return child("identifierField"); }
    void type(const QString& text) { field()->setProperty("text", text); }
    void call(const char* method) { QVERIFY(QMetaObject::invokeMethod(screen.data(), method)); }
    void click(const char* objectName)
    {
        QObject* button = child(objectName);
        QVERIFY2(button, objectName);
        QVERIFY(QMetaObject::invokeMethod(button, "clicked"));
    }
    QString step() const { return screen->property("step").toString(); }
    bool sees(const QString& text) const { return findVisibleTextItem(screen.data(), text) != nullptr; }
};

} // namespace

void TstUiAccount::signInSendsAPhoneAsTypedWithThePickedRegionThroughThePassword()
{
    SignInFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));
    QVERIFY(fx.field());
    QVERIFY(fx.sees(QStringLiteral("Email or phone")));
    QVERIFY(fx.sees(QStringLiteral("you@example.com or 079...")));
    QVERIFY(fx.sees(QStringLiteral("Password")));
    QVERIFY(fx.sees(QStringLiteral("Sign in")));
    QVERIFY(!fx.sees(QStringLiteral("Continue")));
    // Jordan is the default country for every sign-in.
    QCOMPARE(fx.field()->property("countryIso").toString(), QStringLiteral("JO"));
    QCOMPARE(fx.field()->property("countryDial").toString(), QStringLiteral("+962"));

    // A number typed the way a customer in Amman writes it: sent exactly so, with the region. The
    // client builds no E.164 and no dial code.
    QObject* password = fx.child("passwordField");
    QVERIFY(password);
    fx.type(QStringLiteral("0790000000"));
    QVERIFY(fx.field()->property("tagShown").toBool());
    password->setProperty("text", QStringLiteral("correct horse battery"));
    fx.call("signInWithPassword");
    QCOMPARE(fx.client.passwordAttempts().size(), 1);
    QCOMPARE(fx.client.passwordAttempts().first().first, QStringLiteral("0790000000"));
    QCOMPARE(fx.client.passwordAttempts().first().second, QStringLiteral("correct horse battery"));
    QCOMPARE(fx.client.passwordRegions(), QStringList{ QStringLiteral("JO") });
    // The screen waits for the server; the control is busy and the typed number is still there.
    QVERIFY(fx.child("primaryAction")->property("busy").toBool());
    QCOMPARE(fx.field()->property("text").toString(), QStringLiteral("0790000000"));

    // Accepted: the screen reports it, and the password is not kept.
    QSignalSpy signedIn(fx.screen.data(), SIGNAL(signedIn()));
    fx.client.deliverPasswordAccepted();
    QCOMPARE(signedIn.count(), 1);
    QVERIFY(password->property("text").toString().isEmpty());

    // A number typed with its own country code is believed over the tag: the country in force goes.
    fx.type(QStringLiteral("+447911123456"));
    QCOMPARE(fx.field()->property("countryIso").toString(), QStringLiteral("GB"));
    password->setProperty("text", QStringLiteral("pw-two-pw-two"));
    fx.call("signInWithPassword");
    QCOMPARE(fx.client.passwordAttempts().last().first, QStringLiteral("+447911123456"));
    QCOMPARE(fx.client.passwordRegions().last(), QStringLiteral("GB"));
    fx.client.deliverPasswordRejected(QStringLiteral("That password is wrong."), QString());

    // Another country picked with the tag: the digits stay as typed and the picked region goes.
    fx.type(QStringLiteral("07911123456"));
    QVERIFY(QMetaObject::invokeMethod(fx.field(), "setCountry", Q_ARG(QVariant, QStringLiteral("GB"))));
    password->setProperty("text", QStringLiteral("pw-three-pw"));
    fx.call("signInWithPassword");
    QCOMPARE(fx.client.passwordAttempts().last().first, QStringLiteral("07911123456"));
    QCOMPARE(fx.client.passwordRegions().last(), QStringLiteral("GB"));
}

void TstUiAccount::signInAnEmailSendsNoRegionAndHidesTheCountryTag()
{
    SignInFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));

    // No phone picker while an email is typed.
    fx.type(QStringLiteral("lina@example.com"));
    QVERIFY(!fx.field()->property("tagShown").toBool());
    QCOMPARE(fx.field()->property("mode").toString(), QStringLiteral("email"));

    // The password is hidden until the reveal control is used, and the control says what it does.
    QObject* password = fx.child("passwordField");
    QVERIFY(password);
    QCOMPARE(password->property("echoMode").toInt(), kEchoPassword);
    QObject* reveal = fx.child("revealPassword");
    QVERIFY(reveal);
    QVERIFY(fx.sees(QStringLiteral("Show")));
    QCOMPARE(accessibleName(reveal), QStringLiteral("Show password"));
    fx.click("revealPassword");
    QCOMPARE(password->property("echoMode").toInt(), kEchoNormal);
    QVERIFY(fx.sees(QStringLiteral("Hide")));
    QCOMPARE(accessibleName(reveal), QStringLiteral("Hide password"));
    fx.click("revealPassword");
    QCOMPARE(password->property("echoMode").toInt(), kEchoPassword);

    // Sign in sends the identifier as typed, the password and no region.
    password->setProperty("text", QStringLiteral("correct horse battery"));
    fx.call("signInWithPassword");
    QCOMPARE(fx.client.passwordAttempts().size(), 1);
    QCOMPARE(fx.client.passwordAttempts().first().first, QStringLiteral("lina@example.com"));
    QCOMPARE(fx.client.passwordAttempts().first().second, QStringLiteral("correct horse battery"));
    QCOMPARE(fx.client.passwordRegions(), QStringList{ QString() });
    QVERIFY(fx.child("primaryAction")->property("busy").toBool());

    // Typing a letter over a phone number takes the picker away again.
    fx.type(QStringLiteral("0790000000"));
    QVERIFY(fx.field()->property("tagShown").toBool());
    fx.type(QStringLiteral("0790000000a"));
    QVERIFY(!fx.field()->property("tagShown").toBool());
}

void TstUiAccount::signInNamesAFieldLevelMistakeBeforeAnythingIsSent()
{
    SignInFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));

    // Nothing typed at all: both fields are named.
    fx.call("signInWithPassword");
    QVERIFY(fx.sees(QStringLiteral("Enter your email or phone number.")));
    QVERIFY(fx.sees(QStringLiteral("Enter your password.")));

    // Too few digits to be a number.
    fx.type(QStringLiteral("12"));
    fx.child("passwordField")->setProperty("text", QStringLiteral("x"));
    fx.call("signInWithPassword");
    QVERIFY(fx.sees(QStringLiteral("Enter your email or phone number.")));
    QVERIFY(!fx.sees(QStringLiteral("Enter your password.")));

    // Something that is not an address.
    fx.type(QStringLiteral("lina@"));
    fx.call("signInWithPassword");
    QVERIFY(fx.sees(QStringLiteral("Enter your email or phone number.")));

    // A blank password, with a good identifier.
    fx.type(QStringLiteral("lina@example.com"));
    fx.child("passwordField")->setProperty("text", QString());
    fx.call("signInWithPassword");
    QVERIFY(fx.sees(QStringLiteral("Enter your password.")));
    QVERIFY(!fx.sees(QStringLiteral("Enter your email or phone number.")));

    // None of it reached the facade.
    QVERIFY(fx.client.passwordAttempts().isEmpty());

    // And the message goes when the customer edits the field.
    fx.child("passwordField")->setProperty("text", QStringLiteral("x"));
    QVERIFY(!fx.sees(QStringLiteral("Enter your password.")));
}

void TstUiAccount::signInShowsARefusalVerbatimAndClearsThePassword()
{
    SignInFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));

    fx.type(QStringLiteral("lina@example.com"));
    QObject* password = fx.child("passwordField");
    password->setProperty("text", QStringLiteral("hunter22hunter"));
    fx.call("signInWithPassword");

    const QString sentence = QString::fromUtf16(u"That account is disabled \u2014 contact support.");
    fx.client.deliverPasswordRejected(sentence, QStringLiteral("SH-5M8NP3"));

    QVERIFY2(fx.sees(sentence), "the server's own sentence, word for word");
    QObject* reference = findVisibleTextItem(fx.screen.data(), QStringLiteral("SH-5M8NP3"));
    QVERIFY2(reference, "the ADR-0008 reference must be shown");
    QCOMPARE(reference->property("font").value<QFont>().family(),
             fx.engine.singletonInstance<QObject*>("SeatHub.Tokens", "Look")->property("monoFamily").toString());
    // The password is held for one attempt only, and the control is usable again.
    QVERIFY(password->property("text").toString().isEmpty());
    QVERIFY(!fx.child("primaryAction")->property("busy").toBool());
    QVERIFY(fx.child("primaryAction")->property("enabled").toBool());
    // A refusal that is not "no account" offers no sign-up page in its box.
    QObject* offer = fx.child("noAccountSignUp");
    QVERIFY(!offer || !offer->property("visible").toBool());

    // The offline sentence is a refusal like any other.
    const QString offline = QStringLiteral("We couldn't reach RentaPC. Try again in a moment.");
    fx.client.deliverPasswordRejected(offline, QString());
    QVERIFY(fx.sees(offline));
    QVERIFY(!fx.sees(sentence));
}

void TstUiAccount::signInOffersTheWebsiteSignUpWhenNoAccountMatches()
{
    SignInFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));

    fx.type(QStringLiteral("0790000000"));
    fx.child("passwordField")->setProperty("text", QStringLiteral("hunter22hunter"));
    fx.call("signInWithPassword");

    // The server's sentence, word for word, and now the offer to create an account on the website,
    // inside the red box. The same words also stand under the button at all times.
    const QString sentence = QStringLiteral("No account uses that email or phone.");
    const auto offered = [&fx] {
        QObject* offer = fx.child("noAccountSignUp");
        return offer && offer->property("visible").toBool();
    };
    QVERIFY(!offered());
    fx.client.deliverPasswordRejected(sentence, QStringLiteral("SH-3K2XQ1"), true);
    QVERIFY(fx.sees(sentence));
    QVERIFY2(offered(), "C-SIGNIN: nothing matched, so the website's sign-up page is offered");
    QVERIFY(fx.screen->property("noAccount").toBool());

    // It is a real control that asks the facade to open the sign-up page; no address, no credential.
    fx.click("noAccountSignUp");
    QCOMPARE(fx.client.opened(), QStringList{ QStringLiteral("signup") });

    // The offer belongs to this answer: a different identifier is a different question.
    fx.type(QStringLiteral("0791111111"));
    QVERIFY(!offered());
    QVERIFY(!fx.sees(sentence));
    QVERIFY(!fx.screen->property("noAccount").toBool());

    // SeatHub never creates an account: both offers open the website's sign-up page, and the screen
    // holds no control that makes one.
    const QString source = readSource(guiDir() + QStringLiteral("/SignInScreen.qml"));
    QVERIFY(source.contains(QStringLiteral("Create an account on the website")));
    QVERIFY(!source.contains(QStringLiteral("createAccount(")));
}

void TstUiAccount::signInKeepsTheWidthOfTheBusyControl()
{
    SignInFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));

    QObject* primary = fx.child("primaryAction");
    QVERIFY(primary);
    const double idleWidth = primary->property("width").toDouble();
    QVERIFY(idleWidth > 0);
    QVERIFY(primary->property("enabled").toBool());

    fx.type(QStringLiteral("0790000000"));
    fx.child("passwordField")->setProperty("text", QStringLiteral("hunter22hunter"));
    fx.call("signInWithPassword");
    QVERIFY(primary->property("busy").toBool());
    QVERIFY(!primary->property("enabled").toBool());
    QCOMPARE(primary->property("width").toDouble(), idleWidth);
    // The button fills the form, so its width does not move when the busy label replaces the idle one.
    QCOMPARE(primary->property("text").toString(), QStringLiteral("Signing in…"));
}

void TstUiAccount::signInOpensTheWebsiteForSignupAndResetAndHasNoScreenOfItsOwn()
{
    SignInFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));

    QVERIFY(fx.sees(QStringLiteral("New to RentaPC?")));
    QVERIFY(fx.sees(QStringLiteral("Create an account on the website")));
    QVERIFY(fx.sees(QStringLiteral("Reset password")));

    fx.click("createAccountLink");
    fx.click("forgotPasswordLink");
    // The screen asks by name; the facade owns the addresses, and no credential goes with either.
    QCOMPARE(fx.client.opened(), (QStringList{ QStringLiteral("signup"), QStringLiteral("reset") }));

    // Signup and reset are the website's: the client has no screen for either.
    const QDir gui(guiDir());
    for (const QString& name : gui.entryList({ QStringLiteral("*.qml") })) {
        for (const QString& retired : { QStringLiteral("signup"), QStringLiteral("register"),
                                        QStringLiteral("forgot"), QStringLiteral("reset") }) {
            QVERIFY2(!name.contains(retired, Qt::CaseInsensitive),
                     qPrintable(QStringLiteral("the client has no ") + retired + QStringLiteral(" screen: ") + name));
        }
    }
    const QString main = readSource(guiDir() + QStringLiteral("/main.qml"));
    QVERIFY(!main.contains(QStringLiteral("SignUp"), Qt::CaseInsensitive));
}

// A stand-in for the three list models as the drawn Profile reads them (`customer_lists.h`): the same
// properties and the six row roles. `tst_facade_wiring` asserts the real models expose these names.
class DrawnList : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(QString status READ status NOTIFY stateChanged)
    Q_PROPERTY(bool loadingMore READ loadingMore NOTIFY stateChanged)
    Q_PROPERTY(bool moreFailed READ moreFailed NOTIFY stateChanged)
    Q_PROPERTY(bool hasMore READ hasMore NOTIFY stateChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY stateChanged)
    Q_PROPERTY(QString errorReference READ errorReference NOTIFY stateChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    struct Row
    {
        QString title;
        QString status;
        QString tone;
        QString amount;
        QString amountTone;
        QString date;
    };

    QString status() const { return m_status; }
    bool loadingMore() const { return m_loadingMore; }
    bool moreFailed() const { return m_moreFailed; }
    bool hasMore() const { return m_hasMore; }
    QString errorText() const { return m_errorText; }
    QString errorReference() const { return m_errorReference; }
    int count() const { return m_rows.size(); }

    int rowCount(const QModelIndex& parent = QModelIndex()) const override
    {
        return parent.isValid() ? 0 : m_rows.size();
    }
    QVariant data(const QModelIndex& index, int role) const override
    {
        if (!index.isValid() || index.row() >= m_rows.size()) {
            return QVariant();
        }
        const Row& row = m_rows.at(index.row());
        switch (role) {
        case Qt::UserRole + 1: return row.title;
        case Qt::UserRole + 2: return row.status;
        case Qt::UserRole + 3: return row.tone;
        case Qt::UserRole + 4: return row.amount;
        case Qt::UserRole + 5: return row.amountTone;
        case Qt::UserRole + 6: return row.date;
        default: return QVariant();
        }
    }
    QHash<int, QByteArray> roleNames() const override
    {
        return { { Qt::UserRole + 1, "titleText" },  { Qt::UserRole + 2, "statusText" },
                 { Qt::UserRole + 3, "tone" },       { Qt::UserRole + 4, "amountText" },
                 { Qt::UserRole + 5, "amountTone" }, { Qt::UserRole + 6, "dateText" } };
    }

    void setRows(const QList<Row>& rows)
    {
        beginResetModel();
        m_rows = rows;
        endResetModel();
        emit countChanged();
    }
    void appendRows(const QList<Row>& rows)
    {
        beginInsertRows(QModelIndex(), m_rows.size(), m_rows.size() + rows.size() - 1);
        m_rows.append(rows);
        endInsertRows();
        emit countChanged();
    }
    void setState(const QString& status, bool hasMore = false, bool loadingMore = false,
                  bool moreFailed = false, const QString& errorText = QString(),
                  const QString& errorReference = QString())
    {
        m_status = status;
        m_hasMore = hasMore;
        m_loadingMore = loadingMore;
        m_moreFailed = moreFailed;
        m_errorText = errorText;
        m_errorReference = errorReference;
        emit stateChanged();
    }

    /// `n` ordinary session rows. Nothing in them names a rig.
    static QList<Row> plainRows(int n)
    {
        QList<Row> rows;
        for (int i = 0; i < n; ++i) {
            rows.append({ QStringLiteral("Cloud PC session"), QStringLiteral("Completed"),
                          QStringLiteral("good"), QStringLiteral("%1m").arg(i + 1), QString(),
                          QStringLiteral("Dec 18 · 21:%1").arg(i % 60, 2, 10, QLatin1Char('0')) });
        }
        return rows;
    }

signals:
    void stateChanged();
    void countChanged();

private:
    QList<Row> m_rows;
    QString m_status = QStringLiteral("idle");
    bool m_loadingMore = false;
    bool m_moreFailed = false;
    bool m_hasMore = false;
    QString m_errorText;
    QString m_errorReference;
};

// The facade stand-in with those lists in the place of the fixture's four-role ones.
class ProfileClient : public UiFixture::FakeShellClient
{
    Q_OBJECT
    Q_PROPERTY(QObject* sessionHistory READ sessionHistory CONSTANT)
    Q_PROPERTY(QObject* creditHistory READ creditHistory CONSTANT)
    Q_PROPERTY(QObject* topupHistory READ topupHistory CONSTANT)

public:
    QObject* sessionHistory() { return &m_sessions; }
    QObject* creditHistory() { return &m_credit; }
    QObject* topupHistory() { return &m_topups; }
    DrawnList* sessions() { return &m_sessions; }
    DrawnList* credit() { return &m_credit; }
    DrawnList* topups() { return &m_topups; }

private:
    DrawnList m_sessions;
    DrawnList m_credit;
    DrawnList m_topups;
};

namespace {

// `Text.WrapAnywhere` as QML's properties report it.
const int QQuickText_WrapAnywhere = 3;

/// A family name as `Look` has it: the shipped font where the test run names the fonts folder, the
/// fallback where it does not.
QString familyOfLook(QQmlEngine& engine, const char* property)
{
    return engine.singletonInstance<QObject*>("SeatHub.Tokens", "Look")->property(property).toString();
}

/// The profile screen on a stand-in facade, sized like the window under the header. It is created with
/// the facade already set, because the screen asks for its first list as it completes.
struct ProfileFixture
{
    QQmlEngine engine;
    ProfileClient client;
    QScopedPointer<QObject> screen;
    QString error;

    bool load(int width = 1100, int height = 656, int loadingDelay = 0)
    {
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        registerTokenSingletons(&engine);
        QQmlComponent component(&engine,
                                QUrl::fromLocalFile(guiDir() + QStringLiteral("/ProfileScreen.qml")));
        screen.reset(component.createWithInitialProperties(
            { { QStringLiteral("client"), QVariant::fromValue(static_cast<QObject*>(&client)) },
              { QStringLiteral("width"), width },
              { QStringLiteral("height"), height },
              { QStringLiteral("loadingDelay"), loadingDelay } }));
        if (!screen) {
            error = component.errorString();
            return false;
        }
        return true;
    }

    QObject* child(const char* name) const { return deepChild(screen.data(), QLatin1String(name)); }
    bool sees(const QString& text) const { return seesText(screen.data(), text); }
    bool visible(const char* name) const
    {
        QObject* item = child(name);
        return item && isShown(item);
    }
    void click(const char* objectName)
    {
        QObject* button = child(objectName);
        QVERIFY2(button, objectName);
        QVERIFY(QMetaObject::invokeMethod(button, "clicked"));
    }
    void selectTab(int index)
    {
        QVERIFY(QMetaObject::invokeMethod(child("tabsBar"), "select", Q_ARG(QVariant, index)));
    }

    /// A child of one identity row (`value`, `mark`, `markWord`, `label`).
    static QObject* inRow(QObject* row, const char* name)
    {
        return row ? deepChild(row, QLatin1String(name)) : nullptr;
    }
    QObject* row(const char* name) const { return child(name); }

    /// Fills everything the profile reads with an ordinary signed-in customer.
    void ordinary()
    {
        client.setAccount(QStringLiteral("player1"), QStringLiteral("player1@example.com"),
                          QStringLiteral("+962790000000"), true);
        client.setTotals(QStringLiteral("ready"), QStringLiteral("2 h 15 min"), QStringLiteral("45 min"));
        client.sessions()->setRows(DrawnList::plainRows(3));
        client.sessions()->setState(QStringLiteral("ready"));
    }
};

} // namespace

void TstUiAccount::theProfileIsRoutedAsAViewInsideHomeAndHomeNoLongerSignsOut()
{
    // The profile is a view inside the home state, like Settings: it keeps the signed-in header, and
    // a session that ends while it is open still lands on the right view. `main.qml` cannot be
    // instantiated without the real facade type, so its routing is asserted from its source.
    const QString main = readSource(guiDir() + QStringLiteral("/main.qml"));
    // R6A: Home, Connecting and Error all route through `withMenuView`, which puts the profile (and
    // Settings) above the current view while `inProfile` (or `inSettings`) holds.
    QVERIFY2(main.contains(QRegularExpression(
                 QStringLiteral("if \\(seatHub\\.inProfile\\)\\s+return profileComponent"))),
             "the menu's view must route to the profile while `inProfile` holds");
    QVERIFY2(main.contains(QRegularExpression(
                 QStringLiteral("case \"home\":\\s+return window\\.withMenuView\\(homeComponent\\)"))),
             "home must route through the menu's view");
    QVERIFY(main.contains(QStringLiteral("onInProfileChanged")));
    QVERIFY(main.contains(QStringLiteral("ProfileScreen {")));
    QVERIFY2(!main.contains(QStringLiteral("\"profile\"")), "the profile is not an app state");

    // The three new files are in the resource file, or they would not exist at runtime.
    const QString qrc = readSource(guiDir() + QStringLiteral("/../qml.qrc"));
    for (const QString& name : { QStringLiteral("ProfileScreen.qml"), QStringLiteral("SeatHubTabs.qml"),
                                 QStringLiteral("SeatHubListView.qml") }) {
        QVERIFY2(qrc.contains(name), qPrintable(name));
    }

    // Sign out moved here: Home neither calls it nor shows the identity line any more.
    const QString home = readSource(guiDir() + QStringLiteral("/HomeScreen.qml"));
    const QString profile = readSource(guiDir() + QStringLiteral("/ProfileScreen.qml"));
    QVERIFY(!home.contains(QStringLiteral("signOut")));
    QVERIFY(profile.contains(QStringLiteral("signOut")));
    QVERIFY(!home.contains(QStringLiteral("client.identity")));

    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> homeScreen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(homeScreen, qPrintable(error));
    QVERIFY(homeScreen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
    QVERIFY(!findVisibleTextItem(homeScreen.data(), QStringLiteral("Sign out")));
    QVERIFY(!findVisibleTextItem(homeScreen.data(), QStringLiteral("+962 7 0001 0002")));
    QVERIFY(findVisibleTextItem(homeScreen.data(), QStringLiteral("Play")));
}

void TstUiAccount::theProfileShowsTheThreeIdentityRowsReadOnlyWithTheEmailMarkInWords()
{
    ProfileFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));
    fx.ordinary();

    QVERIFY(fx.sees(QStringLiteral("Profile")));
    QObject* username = fx.row("rowUsername");
    QObject* email = fx.row("rowEmail");
    QObject* phone = fx.row("rowPhone");
    QVERIFY(username && email && phone);
    QVERIFY(isShown(username) && isShown(email) && isShown(phone));

    QCOMPARE(ProfileFixture::inRow(username, "value")->property("text").toString(), QStringLiteral("player1"));
    QCOMPARE(ProfileFixture::inRow(email, "value")->property("text").toString(),
             QStringLiteral("player1@example.com"));
    QCOMPARE(ProfileFixture::inRow(phone, "value")->property("text").toString(),
             QStringLiteral("+962790000000"));
    QCOMPARE(ProfileFixture::inRow(username, "label")->property("text").toString(), QStringLiteral("Username"));
    QCOMPARE(ProfileFixture::inRow(email, "label")->property("text").toString(), QStringLiteral("Email"));
    QCOMPARE(ProfileFixture::inRow(phone, "label")->property("text").toString(),
             QStringLiteral("Phone number"));

    // A phone number is mono; the two names are not.
    QCOMPARE(ProfileFixture::inRow(phone, "value")->property("font").value<QFont>().family(),
             familyOfLook(fx.engine, "monoFamily"));
    QCOMPARE(ProfileFixture::inRow(username, "value")->property("font").value<QFont>().family(),
             familyOfLook(fx.engine, "textFamily"));

    // The mark is a word as well as a colour: `Verified` with the green dot ...
    QObject* mark = ProfileFixture::inRow(email, "mark");
    QVERIFY(mark && isShown(mark));
    QCOMPARE(ProfileFixture::inRow(email, "markWord")->property("text").toString(), QStringLiteral("Verified"));
    QVERIFY(!ProfileFixture::inRow(username, "mark")->property("visible").toBool());
    QVERIFY(!ProfileFixture::inRow(phone, "mark")->property("visible").toBool());

    // ... and `Unverified` with the yellow dot once the account says so. No banner, and nothing blocks.
    fx.client.setAccount(QStringLiteral("player1"), QStringLiteral("player1@example.com"),
                         QStringLiteral("+962790000000"), false);
    QCOMPARE(ProfileFixture::inRow(fx.row("rowEmail"), "markWord")->property("text").toString(),
             QStringLiteral("Unverified"));
    for (const QString& banner : { QStringLiteral("Verify"), QStringLiteral("Confirm your email"),
                                   QStringLiteral("Send code"), QStringLiteral("we'll send a code") }) {
        QVERIFY2(!fx.sees(banner), qPrintable(banner));
    }

    // Read-only: no field, and no control that would change a username, email or phone.
    QObject* block = fx.child("identityBlock");
    QVERIFY(block);
    for (QObject* item : visualTree(block)) {
        QVERIFY2(!item->inherits("QQuickTextInput"), "the profile has no editable field");
        QVERIFY2(!item->inherits("QQuickTextEdit"), "the profile has no editable field");
        // The one control in the block is the error state Try again, and it is not shown here.
        QVERIFY2(!(item->inherits("QQuickButton") && isShown(item)),
                 "the identity rows are not controls");
    }
    QVERIFY(!fx.sees(QStringLiteral("Change these on the website")));
    QVERIFY(!fx.sees(QStringLiteral("Edit")));
    QVERIFY(!fx.sees(QStringLiteral("Change these details")));
}

void TstUiAccount::aMissingEmailOrPhoneKeepsItsRowAndSaysNotAdded()
{
    ProfileFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));
    fx.ordinary();
    // A phone-only account has no email; an account may have no phone.
    fx.client.setAccount(QStringLiteral("player1"), QString(), QString(), false);

    for (const char* name : { "rowEmail", "rowPhone" }) {
        QObject* row = fx.row(name);
        QVERIFY(row && isShown(row));
        QObject* value = ProfileFixture::inRow(row, "value");
        QVERIFY(value && isShown(value));
        QCOMPARE(value->property("text").toString(), QStringLiteral("Not added"));
        // `Not added` is muted, and a missing email has no mark to hang on it.
        QCOMPARE(value->property("color").value<QColor>(), QColor(QStringLiteral("#9ba1ab")));
        QVERIFY(!ProfileFixture::inRow(row, "mark")->property("visible").toBool());
    }
    // The label is still there: the row is what says `Email` and `Phone number`.
    QVERIFY(fx.sees(QStringLiteral("Email")));
    QVERIFY(fx.sees(QStringLiteral("Phone number")));
    // The rows that are present are unaffected.
    QCOMPARE(ProfileFixture::inRow(fx.row("rowUsername"), "value")->property("text").toString(),
             QStringLiteral("player1"));
}

void TstUiAccount::longIdentityValuesWrapInsideTheColumnInsteadOfBeingCut()
{
    ProfileFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));
    fx.ordinary();
    const QString username = QString(60, QLatin1Char('u'));
    const QString email = QString(70, QLatin1Char('e')) + QStringLiteral("@example.com");
    fx.client.setAccount(username, email, QStringLiteral("+962790000000"), false);

    for (const char* name : { "rowUsername", "rowEmail" }) {
        QObject* value = ProfileFixture::inRow(fx.row(name), "value");
        QVERIFY(value);
        // Wrapped at any character, never truncated, and never wider than the 272 the rail leaves.
        QVERIFY2(value->property("lineCount").toInt() > 1, name);
        QVERIFY2(!value->property("truncated").toBool(), name);
        QVERIFY2(value->property("contentWidth").toReal() <= 272.0, name);
        QCOMPARE(value->property("wrapMode").toInt(), int(QQuickText_WrapAnywhere));
    }
    // The whole address is still there, in one piece.
    QCOMPARE(ProfileFixture::inRow(fx.row("rowEmail"), "value")->property("text").toString(), email);
    // And the mark has moved under it rather than off the rail.
    QVERIFY(ProfileFixture::inRow(fx.row("rowEmail"), "mark")->property("y").toReal()
            >= ProfileFixture::inRow(fx.row("rowEmail"), "value")->property("height").toReal());
}

void TstUiAccount::theIdentityBlockHasItsOwnLoadingAndErrorStates()
{
    ProfileFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));
    fx.ordinary();

    // Loading (the delay is 0 here): skeletons of the final row shape, and no rows.
    fx.client.setAccountState(QStringLiteral("loading"));
    QVERIFY(fx.visible("identityLoading"));
    QVERIFY(!fx.visible("identityRows"));
    QVERIFY(!fx.visible("identityError"));
    // The rest of the page does not notice.
    QVERIFY(fx.sees(QStringLiteral("Time played")));
    QVERIFY(fx.sees(QStringLiteral("2 h 15 min")));

    // Error: the server's sentence, its reference in mono, and a way to try again.
    fx.client.setAccountState(QStringLiteral("error"), QStringLiteral("We couldn't load your details."),
                              QStringLiteral("SH-4F7KQ2"));
    QVERIFY(fx.visible("identityError"));
    QVERIFY(!fx.visible("identityRows"));
    QVERIFY(!fx.visible("identityLoading"));
    QVERIFY(fx.sees(QStringLiteral("◆ We couldn't load your details.")));
    QObject* reference = fx.child("identityErrorReference");
    QVERIFY(reference && isShown(reference));
    QCOMPARE(reference->property("text").toString(), QStringLiteral("SH-4F7KQ2"));
    QCOMPARE(reference->property("font").value<QFont>().family(), familyOfLook(fx.engine, "monoFamily"));
    QCOMPARE(reference->property("wrapMode").toInt(), int(QQuickText_NoWrap));
    fx.click("identityRetry");
    QVERIFY(fx.client.calls().contains(QStringLiteral("reloadAccount")));

    // An error with no reference draws no reference.
    fx.client.setAccountState(QStringLiteral("error"), QStringLiteral("We couldn't reach RentaPC."));
    QVERIFY(!fx.visible("identityErrorReference"));

    // Back to the rows once the identity is read.
    fx.client.setAccount(QStringLiteral("player1"), QStringLiteral("player1@example.com"),
                         QStringLiteral("+962790000000"), true);
    QVERIFY(fx.visible("identityRows"));
    QVERIFY(!fx.visible("identityLoading"));
    QVERIFY(!fx.visible("identityError"));

    // A fast answer never flashes a skeleton: with the real delay, nothing shows before it.
    ProfileFixture slow;
    QVERIFY2(slow.load(1100, 656, 300), qPrintable(slow.error));
    slow.ordinary();
    slow.client.setAccountState(QStringLiteral("loading"));
    QVERIFY(!slow.visible("identityLoading"));
    QTRY_VERIFY_WITH_TIMEOUT(slow.visible("identityLoading"), 3000);
}

void TstUiAccount::theTwoTotalsAreDrawnFromTheServersNumbersAndHaveTheirOwnStates()
{
    ProfileFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));
    fx.ordinary();

    // Two boxes side by side, `Hours left` first, each with the text the facade gave, formatted in
    // C++, drawn in the mono face.
    QObject* played = fx.child("tileHours");
    QObject* left = fx.child("tileCredit");
    QVERIFY(played && left);
    QVERIFY(isShown(played) && isShown(left));
    QCOMPARE(ProfileFixture::inRow(left, "tileLabel")->property("text").toString(), QStringLiteral("Hours left"));
    QCOMPARE(ProfileFixture::inRow(played, "tileLabel")->property("text").toString(), QStringLiteral("Time played"));
    QObject* playedValue = ProfileFixture::inRow(played, "tileValue");
    QObject* leftValue = ProfileFixture::inRow(left, "tileValue");
    QCOMPARE(playedValue->property("text").toString(), QStringLiteral("2 h 15 min"));
    QCOMPARE(leftValue->property("text").toString(), QStringLiteral("45 min"));
    QCOMPARE(playedValue->property("font").value<QFont>().family(), familyOfLook(fx.engine, "monoFamily"));
    QCOMPARE(playedValue->property("font").value<QFont>().pointSizeF(), 13.5);
    // 272 less the gap of 10, halved.
    QCOMPARE(left->property("width").toReal(), 131.0);
    QCOMPARE(played->property("width").toReal(), 131.0);

    // A value that would not fit is shrunk, never cut.
    fx.client.setTotals(QStringLiteral("ready"), QStringLiteral("100 h 00 min"), QStringLiteral("100 h 00 min"));
    QVERIFY(!playedValue->property("truncated").toBool());
    QVERIFY(playedValue->property("contentWidth").toReal() <= playedValue->property("width").toReal() + 0.5);

    // Loading: skeleton boxes, and no numbers.
    fx.client.setTotals(QStringLiteral("loading"));
    QVERIFY(fx.visible("totalsLoading"));
    QVERIFY(!fx.visible("totalTiles"));
    QVERIFY(!fx.visible("totalsError"));

    // Error: one box across both with a way to try again; no number and certainly no zero.
    fx.client.setTotals(QStringLiteral("error"), QString(), QString(), QStringLiteral("We couldn't total that."),
                        QStringLiteral("SH-4F7KQ2"));
    QVERIFY(fx.visible("totalsError"));
    QVERIFY(!fx.visible("totalTiles"));
    QVERIFY(fx.sees(QStringLiteral("We couldn't load your totals")));
    QCOMPARE(fx.child("totalsErrorReference")->property("text").toString(), QStringLiteral("SH-4F7KQ2"));
    QVERIFY(!fx.sees(QStringLiteral("0m")));
    QVERIFY(!fx.sees(QStringLiteral("0 min")));
    fx.click("totalsRetry");
    QVERIFY(fx.client.calls().contains(QStringLiteral("reloadTotals")));

    // The lists and the identity never noticed.
    QVERIFY(fx.visible("identityRows"));
    QVERIFY(fx.visible("list_sessions"));
}

void TstUiAccount::theTabsSelectByClickAndByArrowKeysAndOnlyTheSelectedOneIsATabStop()
{
    // The tabs need a window for real key events, so this builds one (the menu test's technique).
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    QQmlComponent component(&engine);
    component.setData(QByteArrayLiteral(
                          "import QtQuick\n"
                          "import QtQuick.Controls\n"
                          "ApplicationWindow {\n"
                          "    id: win\n"
                          "    width: 600; height: 200; visible: true\n"
                          "    SeatHubTabs {\n"
                          "        objectName: \"underTest\"\n"
                          "        titles: [\"Sessions\", \"Credit history\", \"Top-ups\"]\n"
                          "    }\n"
                          "}\n"),
                      QUrl::fromLocalFile(guiDir() + QStringLiteral("/tst_tabs_window.qml")));
    QScopedPointer<QObject> created(component.create());
    QVERIFY2(created, qPrintable(component.errorString()));
    auto* window = qobject_cast<QQuickWindow*>(created.data());
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->requestActivate();
    QVERIFY(QTest::qWaitForWindowActive(window));

    QObject* tabs = deepChild(window, QStringLiteral("underTest"));
    QVERIFY(tabs);
    QSignalSpy activated(tabs, SIGNAL(tabActivated(int)));
    auto tab = [&](int i) {
        return qobject_cast<QQuickItem*>(deepChild(tabs, QStringLiteral("tab%1").arg(i)));
    };
    QVERIFY(tab(0) && tab(1) && tab(2));

    // Three tabs, each a real button as high as the drawing, named as the deck words them.
    QCOMPARE(tab(0)->property("text").toString(), QStringLiteral("Sessions"));
    QCOMPARE(tab(1)->property("text").toString(), QStringLiteral("Credit history"));
    QCOMPARE(tab(2)->property("text").toString(), QStringLiteral("Top-ups"));
    for (int i = 0; i < 3; ++i) {
        QVERIFY(tab(i)->inherits("QQuickButton"));
        QVERIFY(tab(i)->height() >= 34);
    }

    // The selected tab is marked by a fill AND by its brighter text, and it is the only tab stop.
    QCOMPARE(tabs->property("currentIndex").toInt(), 0);
    auto textColorOf = [&](int i) {
        QObject* label = tab(i)->property("contentItem").value<QObject*>();
        return label->property("color").value<QColor>();
    };
    auto fillOf = [&](int i) {
        QObject* background = tab(i)->property("background").value<QObject*>();
        return background->property("color").value<QColor>();
    };
    QCOMPARE(textColorOf(0), QColor(QStringLiteral("#ffffff")));
    QCOMPARE(textColorOf(1), QColor(QStringLiteral("#9ba1ab")));
    QVERIFY(fillOf(0).alpha() > 0);
    QCOMPARE(fillOf(1).alpha(), 0);
    QVERIFY(tab(0)->property("activeFocusOnTab").toBool());
    QVERIFY(!tab(1)->property("activeFocusOnTab").toBool());
    QVERIFY(!tab(2)->property("activeFocusOnTab").toBool());

    // A click selects it.
    QVERIFY(QMetaObject::invokeMethod(tab(1), "clicked"));
    QCOMPARE(tabs->property("currentIndex").toInt(), 1);
    QCOMPARE(activated.count(), 1);
    QCOMPARE(activated.at(0).at(0).toInt(), 1);
    QCOMPARE(textColorOf(1), QColor(QStringLiteral("#ffffff")));
    QCOMPARE(textColorOf(0), QColor(QStringLiteral("#9ba1ab")));
    QTRY_VERIFY_WITH_TIMEOUT(tab(1)->hasActiveFocus(), 3000);
    QVERIFY(tab(1)->property("activeFocusOnTab").toBool());
    QVERIFY(!tab(0)->property("activeFocusOnTab").toBool());

    // The arrow keys move between tabs, and stop at the ends.
    QTest::keyClick(window, Qt::Key_Right);
    QTRY_COMPARE_WITH_TIMEOUT(tabs->property("currentIndex").toInt(), 2, 3000);
    QTest::keyClick(window, Qt::Key_Right);
    QCOMPARE(tabs->property("currentIndex").toInt(), 2);
    QTest::keyClick(window, Qt::Key_Left);
    QTRY_COMPARE_WITH_TIMEOUT(tabs->property("currentIndex").toInt(), 1, 3000);
    QTest::keyClick(window, Qt::Key_Left);
    QTest::keyClick(window, Qt::Key_Left);
    QTRY_COMPARE_WITH_TIMEOUT(tabs->property("currentIndex").toInt(), 0, 3000);
    QVERIFY(tab(0)->hasActiveFocus());
}

namespace {

/// The session columns, as `ProfileScreen.qml` hands them to its list.
QVariantList sessionColumns()
{
    auto column = [](const char* heading, const char* role, double share) {
        return QVariant(QVariantMap{ { QStringLiteral("heading"), QLatin1String(heading) },
                                     { QStringLiteral("role"), QLatin1String(role) },
                                     { QStringLiteral("share"), share } });
    };
    return { column("Session", "titleText", 1.4), column("Status", "statusText", 0.9),
             column("Duration", "amountText", 0.7), column("Started", "dateText", 0.8) };
}

/// A list view of its own, with a stand-in list, sized like the region under the tabs.
struct ListFixture
{
    QQmlEngine engine;
    DrawnList list;
    QScopedPointer<QObject> view;
    QString error;

    bool load(int width = 584, int height = 300, int loadingDelay = 0)
    {
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        registerTokenSingletons(&engine);
        QQmlComponent component(&engine,
                                QUrl::fromLocalFile(guiDir() + QStringLiteral("/SeatHubListView.qml")));
        view.reset(component.createWithInitialProperties(
            { { QStringLiteral("list"), QVariant::fromValue(static_cast<QObject*>(&list)) },
              { QStringLiteral("width"), width },
              { QStringLiteral("height"), height },
              { QStringLiteral("loadingDelay"), loadingDelay },
              { QStringLiteral("columns"), sessionColumns() },
              { QStringLiteral("loadingText"), QStringLiteral("Loading your sessions…") },
              { QStringLiteral("emptyText"), QStringLiteral("No sessions yet.") },
              { QStringLiteral("emptyActionText"), QStringLiteral("Back to home") },
              { QStringLiteral("errorTitle"), QStringLiteral("We couldn't load your sessions") } }));
        if (!view) {
            error = component.errorString();
            return false;
        }
        return true;
    }
    QObject* child(const char* name) const { return deepChild(view.data(), QLatin1String(name)); }
    QList<QObject*> all(const char* name) const { return deepChildren(view.data(), QLatin1String(name)); }
    bool visible(const char* name) const
    {
        QObject* item = child(name);
        return item && isShown(item);
    }
    bool sees(const QString& text) const { return seesText(view.data(), text); }
    void layout() { QMetaObject::invokeMethod(child("rows"), "forceLayout"); }
};

} // namespace

void TstUiAccount::aListDrawsEachOfItsStates()
{
    ListFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));

    // Nothing asked for yet: nothing drawn in the card.
    QVERIFY(!fx.visible("loadingState") && !fx.visible("emptyState") && !fx.visible("errorState")
            && !fx.visible("rows") && !fx.visible("headRow"));

    // Loading: the named line over shimmer rows of the final shape, under the heading row.
    fx.list.setState(QStringLiteral("loading"));
    QVERIFY(fx.visible("loadingState"));
    QVERIFY(fx.visible("headRow"));
    QVERIFY(fx.sees(QStringLiteral("Loading your sessions…")));
    QCOMPARE(fx.all("shimmerBar").size(), 24);
    QVERIFY(!fx.visible("rows"));

    // Empty: one sentence and one action, no rows, no skeletons.
    fx.list.setState(QStringLiteral("ready"));
    QVERIFY(fx.visible("emptyState"));
    QVERIFY(fx.sees(QStringLiteral("No sessions yet.")));
    QObject* action = fx.child("emptyAction");
    QVERIFY(action && isShown(action));
    QCOMPARE(action->property("text").toString(), QStringLiteral("Back to home"));
    QSignalSpy emptyAction(fx.view.data(), SIGNAL(emptyActionTriggered()));
    QVERIFY(QMetaObject::invokeMethod(action, "clicked"));
    QCOMPARE(emptyAction.count(), 1);
    QVERIFY(!fx.visible("loadingState") && !fx.visible("errorState") && !fx.visible("rows"));

    // Populated: the rows, each already display text.
    fx.list.setRows({ { QStringLiteral("Cloud PC session"), QStringLiteral("Completed"), QStringLiteral("good"),
                        QStringLiteral("2h 14m"), QString(), QStringLiteral("Dec 18 · 21:10") },
                      { QStringLiteral("Cloud PC session"), QStringLiteral("Didn't start"), QStringLiteral("faint"),
                        QStringLiteral("0m"), QString(), QStringLiteral("Dec 17 · 13:00") } });
    fx.list.setState(QStringLiteral("ready"));
    fx.layout();
    QVERIFY(fx.visible("rows"));
    QVERIFY(!fx.visible("emptyState") && !fx.visible("loadingState") && !fx.visible("errorState"));
    QCOMPARE(fx.all("cell_titleText").size(), 2);
    QCOMPARE(fx.all("listRow").first()->property("height").toInt(), 46);
    QVERIFY(fx.sees(QStringLiteral("Dec 18 · 21:10")));
    QVERIFY(fx.sees(QStringLiteral("Didn't start")));
    QVERIFY(fx.sees(QStringLiteral("2h 14m")));
    // Durations and dates are mono; the words are not.
    QCOMPARE(fx.all("cell_dateText").first()->property("font").value<QFont>().family(),
             familyOfLook(fx.engine, "monoFamily"));
    QCOMPARE(fx.all("cell_amountText").first()->property("font").value<QFont>().family(),
             familyOfLook(fx.engine, "monoFamily"));
    QCOMPARE(fx.all("cell_titleText").first()->property("font").value<QFont>().family(),
             familyOfLook(fx.engine, "textFamily"));
    // A status carries its dot: green for `good`, faint otherwise.
    const QList<QObject*> dots = fx.all("statusDot");
    int good = 0;
    int faint = 0;
    for (QObject* dot : dots) {
        if (!dot->property("visible").toBool()) {
            continue;
        }
        good += dot->property("color").value<QColor>() == QColor(QStringLiteral("#3fcf64")) ? 1 : 0;
        faint += dot->property("color").value<QColor>() == QColor(QStringLiteral("#7f8590")) ? 1 : 0;
    }
    QCOMPARE(good, 1);
    QCOMPARE(faint, 1);

    // End of the feed: the server has no more, so the closing line shows under the rows.
    QVERIFY2(fx.sees(QStringLiteral("You've reached the end.")), "the last page ends the list");
    QVERIFY(fx.visible("endOfFeed"));
    QVERIFY(!fx.visible("footerMore") && !fx.visible("footerLoading") && !fx.visible("footerError"));

    // More to come: `Load more`.
    QSignalSpy asked(fx.view.data(), SIGNAL(nextPageRequested()));
    fx.list.setState(QStringLiteral("ready"), true);
    fx.layout();
    QVERIFY(fx.visible("footerMore"));
    QVERIFY(!fx.visible("endOfFeed"));
    QCOMPARE(fx.child("loadMore")->property("text").toString(), QStringLiteral("Load more"));
    QVERIFY(QMetaObject::invokeMethod(fx.child("loadMore"), "clicked"));
    QCOMPARE(asked.count(), 1);

    // Next page loading: the footer says so; the rows stay.
    fx.list.setState(QStringLiteral("ready"), /*hasMore*/ true, /*loadingMore*/ true);
    fx.layout();
    QVERIFY(fx.visible("footerLoading"));
    QVERIFY(!fx.visible("footerMore") && !fx.visible("endOfFeed"));
    QVERIFY(fx.sees(QStringLiteral("Loading more…")));
    QVERIFY(fx.sees(QStringLiteral("Dec 18 · 21:10")));

    // A later page failed: the same words and reference under the rows, every loaded row kept.
    fx.list.setState(QStringLiteral("ready"), true, false, true, QStringLiteral("Server words."),
                     QStringLiteral("SH-4F7KQ2"));
    fx.layout();
    QVERIFY(fx.visible("footerError"));
    QVERIFY(fx.sees(QStringLiteral("We couldn't load your sessions")));
    QVERIFY(fx.sees(QStringLiteral("Try again in a moment.")));
    QCOMPARE(fx.child("footerErrorReference")->property("text").toString(), QStringLiteral("SH-4F7KQ2"));
    QVERIFY(fx.sees(QStringLiteral("Dec 18 · 21:10")));
    QSignalSpy retry(fx.view.data(), SIGNAL(retryRequested()));
    QVERIFY(QMetaObject::invokeMethod(fx.child("footerRetry"), "clicked"));
    QCOMPARE(retry.count(), 1);

    // The first page failed.
    fx.list.setRows({});
    fx.list.setState(QStringLiteral("error"), false, false, false, QStringLiteral("Server words."),
                     QStringLiteral("SH-4F7KQ2"));
    QVERIFY(fx.visible("errorState"));
    QVERIFY(!fx.visible("rows") && !fx.visible("emptyState") && !fx.visible("loadingState"));
    QVERIFY(fx.sees(QStringLiteral("We couldn't load your sessions")));
    QVERIFY(fx.sees(QStringLiteral("Try again in a moment.")));
    QObject* reference = fx.child("errorReference");
    QVERIFY(reference && isShown(reference));
    QCOMPARE(reference->property("text").toString(), QStringLiteral("SH-4F7KQ2"));
    QCOMPARE(reference->property("font").value<QFont>().family(), familyOfLook(fx.engine, "monoFamily"));
    QCOMPARE(reference->property("wrapMode").toInt(), int(QQuickText_NoWrap));
    QVERIFY(QMetaObject::invokeMethod(fx.child("retryButton"), "clicked"));
    QCOMPARE(retry.count(), 2);

    // An error with no reference draws no reference.
    fx.list.setState(QStringLiteral("error"));
    QVERIFY(!fx.visible("errorReference"));

    // Overflow: a long status wraps inside its column and its row.
    fx.list.setRows({ { QStringLiteral("Cloud PC session"), QStringLiteral("PC didn't come back, not charged"),
                        QStringLiteral("faint"), QStringLiteral("0m"), QString(),
                        QStringLiteral("Dec 18, 2026 · 21:10") } });
    fx.list.setState(QStringLiteral("ready"));
    fx.layout();
    for (const char* name : { "cell_statusText", "cell_dateText" }) {
        QObject* cell = fx.all(name).first();
        QVERIFY2(cell->property("contentWidth").toReal() <= cell->property("width").toReal() + 0.5, name);
        QVERIFY2(cell->property("contentHeight").toReal() <= 46.0, name);
    }

    // The skeleton waits for its delay: a fast answer never flashes it.
    ListFixture slow;
    QVERIFY2(slow.load(584, 300, 300), qPrintable(slow.error));
    slow.list.setState(QStringLiteral("loading"));
    QVERIFY(!slow.visible("loadingState"));
    QTRY_VERIFY_WITH_TIMEOUT(slow.visible("loadingState"), 3000);
    slow.list.setState(QStringLiteral("ready"));
    QVERIFY(!slow.visible("loadingState"));
}

void TstUiAccount::aListAsksForTheNextPageOnlyWhenItsRowsEnd()
{
    ListFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));
    QSignalSpy asked(fx.view.data(), SIGNAL(nextPageRequested()));

    // Fifteen rows are taller than the card and the server has more: `Load more` waits at the end of
    // the rows, and nothing is asked for by scrolling there.
    fx.list.setRows(DrawnList::plainRows(15));
    fx.list.setState(QStringLiteral("ready"), /*hasMore*/ true);
    fx.layout();
    QObject* rows = fx.child("rows");
    QVERIFY(rows->property("contentHeight").toReal() > rows->property("height").toReal());
    QVERIFY(QMetaObject::invokeMethod(rows, "positionViewAtEnd"));
    QTest::qWait(150);
    QCOMPARE(asked.count(), 0);
    QVERIFY(fx.visible("footerMore"));
    QVERIFY(QMetaObject::invokeMethod(fx.child("loadMore"), "clicked"));
    QCOMPARE(asked.count(), 1);

    // While a page is loading, or after one failed, there is no `Load more` to press.
    fx.list.setState(QStringLiteral("ready"), true, /*loadingMore*/ true);
    QVERIFY(!fx.visible("footerMore"));
    fx.list.setState(QStringLiteral("ready"), true, false, /*moreFailed*/ true);
    QVERIFY(!fx.visible("footerMore"));

    // With no more to give there is none either.
    fx.list.setState(QStringLiteral("ready"), /*hasMore*/ false);
    QVERIFY(!fx.visible("footerMore"));
    QVERIFY(fx.visible("endOfFeed"));
    QCOMPARE(asked.count(), 1);
}

void TstUiAccount::theProfileAsksOnlyForTheListItShowsAndTheOthersWaitForTheirTab()
{
    ProfileFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));
    fx.ordinary();

    // On opening: the sessions tab is showing, so only sessions are asked for.
    QCOMPARE(fx.client.calls(), QStringList{ QStringLiteral("loadFirstPage:sessions") });
    QVERIFY(fx.visible("list_sessions"));
    QVERIFY(!fx.visible("list_credit"));
    QVERIFY(!fx.visible("list_topups"));

    // Opening a tab asks for that list, and only that list.
    fx.selectTab(1);
    QCOMPARE(fx.client.calls().last(), QStringLiteral("loadFirstPage:credit"));
    QVERIFY(fx.visible("list_credit"));
    QVERIFY(!fx.visible("list_sessions"));
    QCOMPARE(fx.client.calls().size(), 2);

    fx.selectTab(2);
    QCOMPARE(fx.client.calls().last(), QStringLiteral("loadFirstPage:topups"));
    QVERIFY(fx.visible("list_topups"));
    QCOMPARE(fx.client.calls().size(), 3);

    // The tabs carry the deck's words, in order.
    QVERIFY(fx.sees(QStringLiteral("Sessions")));
    QVERIFY(fx.sees(QStringLiteral("Credit history")));
    QVERIFY(fx.sees(QStringLiteral("Top-ups")));

    // `Load more` asks the facade for that list's next page, by name.
    fx.client.topups()->setRows(DrawnList::plainRows(15));
    fx.client.topups()->setState(QStringLiteral("ready"), true);
    QObject* view = fx.child("list_topups");
    QVERIFY(view);
    QVERIFY(QMetaObject::invokeMethod(deepChild(view, QStringLiteral("loadMore")), "clicked"));
    QVERIFY(fx.client.calls().contains(QStringLiteral("loadNextPage:topups")));

    // Each list's own `Try again`: a failed first page starts that list over; a failed later page asks
    // for that same page again.
    fx.selectTab(0);
    fx.client.sessions()->setRows({});
    fx.client.sessions()->setState(QStringLiteral("error"), false, false, false, QStringLiteral("Try later."),
                                   QStringLiteral("SH-4F7KQ2"));
    QVERIFY(QMetaObject::invokeMethod(deepChild(fx.child("list_sessions"), QStringLiteral("retryButton")),
                                      "clicked"));
    QVERIFY(fx.client.calls().contains(QStringLiteral("reloadList:sessions")));

    fx.client.sessions()->setRows(DrawnList::plainRows(2));
    fx.client.sessions()->setState(QStringLiteral("ready"), true, false, true, QStringLiteral("Try later."));
    QVERIFY(QMetaObject::invokeMethod(deepChild(fx.child("list_sessions"), QStringLiteral("footerRetry")),
                                      "clicked"));
    QVERIFY(fx.client.calls().contains(QStringLiteral("loadNextPage:sessions")));
}

void TstUiAccount::oneListFailingLeavesTheOthersTheTotalsAndTheIdentityIntact()
{
    ProfileFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));
    fx.ordinary();
    fx.client.credit()->setRows({ { QStringLiteral("Top-up"), QString(), QString(), QStringLiteral("+5h 00m"),
                                    QStringLiteral("good"), QStringLiteral("Dec 12") } });
    fx.client.credit()->setState(QStringLiteral("ready"));
    fx.client.topups()->setRows({});
    fx.client.topups()->setState(QStringLiteral("ready"));

    // Sessions fails.
    fx.client.sessions()->setRows({});
    fx.client.sessions()->setState(QStringLiteral("error"), false, false, false,
                                   QStringLiteral("Server words."), QStringLiteral("SH-4F7KQ2"));
    QVERIFY(fx.visible("list_sessions"));
    QVERIFY(fx.sees(QStringLiteral("We couldn't load your sessions")));

    // The identity block and both boxes are intact.
    QVERIFY(fx.visible("identityRows"));
    QVERIFY(fx.sees(QStringLiteral("player1@example.com")));
    QVERIFY(fx.visible("totalTiles"));
    QVERIFY(fx.sees(QStringLiteral("2 h 15 min")));

    // And the other two lists are their own: credit history has its row, top-ups is empty.
    fx.selectTab(1);
    QVERIFY(fx.sees(QStringLiteral("+5h 00m")));
    QVERIFY(!fx.sees(QStringLiteral("We couldn't load your sessions")));
    fx.selectTab(2);
    QVERIFY(fx.sees(QStringLiteral("No top-ups yet.")));
    QVERIFY(!fx.sees(QStringLiteral("We couldn't load your sessions")));

    // The reverse: the totals fail and every list and the identity carry on.
    fx.selectTab(1);
    fx.client.setTotals(QStringLiteral("error"), QString(), QString(), QStringLiteral("We couldn't total that."));
    QVERIFY(fx.visible("totalsError"));
    QVERIFY(fx.sees(QStringLiteral("+5h 00m")));
    QVERIFY(fx.visible("identityRows"));

    // And the identity fails while the lists and totals carry on.
    fx.client.setTotals(QStringLiteral("ready"), QStringLiteral("2 h 15 min"), QStringLiteral("45 min"));
    fx.client.setAccountState(QStringLiteral("error"), QStringLiteral("We couldn't load your details."));
    QVERIFY(fx.visible("identityError"));
    QVERIFY(fx.visible("totalTiles"));
    QVERIFY(fx.sees(QStringLiteral("+5h 00m")));
}

void TstUiAccount::aRowNamesNoRigAndNoProfileFileCanReadOne()
{
    // CUST-01, T-05-37. Every row is built from the six roles the model gives it, and a delegate that
    // asked for a seventh would fail to load: so what a row can show is what the model gave it.
    ListFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));
    fx.list.setRows(DrawnList::plainRows(4));
    fx.list.setState(QStringLiteral("ready"));
    fx.layout();
    int cells = 0;
    for (const char* name : { "cell_titleText", "cell_statusText", "cell_amountText", "cell_dateText" }) {
        for (QObject* cell : fx.all(name)) {
            ++cells;
            const QString text = cell->property("text").toString();
            QVERIFY2(!text.contains(QStringLiteral("Rig"), Qt::CaseSensitive), qPrintable(text));
            QVERIFY2(!text.contains(QStringLiteral("host"), Qt::CaseInsensitive), qPrintable(text));
        }
    }
    QCOMPARE(cells, 16);

    // And none of the three files can read a machine: no host or rig-identity member in any of them.
    for (const QString& name : { QStringLiteral("ProfileScreen.qml"), QStringLiteral("SeatHubListView.qml"),
                                 QStringLiteral("SeatHubTabs.qml") }) {
        const QString source = readSource(guiDir() + QLatin1Char('/') + name);
        QVERIFY2(!source.isEmpty(), qPrintable(name));
        // A word starting `host` (not the `ghost` button variant): no host member of any spelling.
        QVERIFY2(!source.contains(QRegularExpression(QStringLiteral("\\bhost"),
                                                     QRegularExpression::CaseInsensitiveOption)),
                 qPrintable(name));
        QVERIFY2(!source.contains(QStringLiteral("rigName")), qPrintable(name));
        QVERIFY2(!source.contains(QStringLiteral("rig_name")), qPrintable(name));
        // Nor do they build a number: no sum, count or total is computed in QML.
        QVERIFY2(!source.contains(QStringLiteral("reduce(")), qPrintable(name));
        QVERIFY2(!source.contains(QStringLiteral("parseInt")), qPrintable(name));
        QVERIFY2(!source.contains(QStringLiteral("+= ")), qPrintable(name));
    }
}

void TstUiAccount::signOutBackAndTheWebsiteLinkFromTheProfileReachTheFacade()
{
    ProfileFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));
    fx.ordinary();

    // Sign out is here, and it is the facade's own (it revokes, deletes the credential and lands on
    // sign-in even offline: `tst_facade_wiring` proves those). No confirmation stands in between.
    QObject* signOut = fx.child("signOutButton");
    QVERIFY(signOut && isShown(signOut));
    QCOMPARE(signOut->property("text").toString(), QStringLiteral("Sign out"));
    QCOMPARE(signOut->property("variant").toString(), QStringLiteral("destructive"));
    fx.click("signOutButton");
    QCOMPARE(fx.client.signOuts(), 1);

    // Back leaves the profile.
    fx.click("backButton");
    QVERIFY(fx.client.calls().contains(QStringLiteral("closeProfile")));

    // The plain link opens the website's home page, by name, and promises nothing: it is worded
    // `Open the website`, never as an instruction to change details there.
    QObject* link = fx.child("openWebsiteButton");
    QVERIFY(link && isShown(link));
    QCOMPARE(link->property("text").toString(), QStringLiteral("Open the website ↗"));
    QCOMPARE(spokenName(link), QStringLiteral("Open the website"));
    fx.click("openWebsiteButton");
    QCOMPARE(fx.client.opened(), QStringList{ QStringLiteral("home") });
    QVERIFY(!fx.sees(QStringLiteral("Change these on the website")));

    // The screen builds no address: it asks the facade by name.
    const QString source = readSource(guiDir() + QStringLiteral("/ProfileScreen.qml"));
    QVERIFY(!source.contains(QStringLiteral("http")));
    QVERIFY(!source.contains(QStringLiteral("sevenhills")));
    QVERIFY(source.contains(QStringLiteral("client.openWebsite(\"home\")")));
}

void TstUiAccount::theEmptyActionsGoWhereTheirWordsSay()
{
    ProfileFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));
    fx.ordinary();
    fx.client.sessions()->setRows({});
    fx.client.sessions()->setState(QStringLiteral("ready"));
    fx.client.credit()->setRows({});
    fx.client.credit()->setState(QStringLiteral("ready"));
    fx.client.topups()->setRows({});
    fx.client.topups()->setState(QStringLiteral("ready"));

    // Sessions: one sentence and `Back to home`.
    QVERIFY(fx.sees(QStringLiteral("No sessions yet.")));
    QObject* action = deepChild(fx.child("list_sessions"), QStringLiteral("emptyAction"));
    QCOMPARE(action->property("text").toString(), QStringLiteral("Back to home"));
    QCOMPARE(action->property("glyph").toString(), QString());
    QVERIFY(QMetaObject::invokeMethod(action, "clicked"));
    QVERIFY(fx.client.calls().contains(QStringLiteral("closeProfile")));
    QCOMPARE(fx.client.topUps(), 0);

    // Credit history and top-ups: one sentence and `Top up ↗`, which opens the website.
    fx.selectTab(1);
    QVERIFY(fx.sees(QStringLiteral("No credit history yet.")));
    action = deepChild(fx.child("list_credit"), QStringLiteral("emptyAction"));
    QCOMPARE(action->property("text").toString(), QStringLiteral("Top up"));
    QCOMPARE(action->property("glyph").toString(), QStringLiteral("↗"));
    QVERIFY(QMetaObject::invokeMethod(action, "clicked"));
    QCOMPARE(fx.client.topUps(), 1);

    fx.selectTab(2);
    QVERIFY(fx.sees(QStringLiteral("No top-ups yet.")));
    action = deepChild(fx.child("list_topups"), QStringLiteral("emptyAction"));
    QCOMPARE(action->property("text").toString(), QStringLiteral("Top up"));
    QVERIFY(QMetaObject::invokeMethod(action, "clicked"));
    QCOMPARE(fx.client.topUps(), 2);

    // Loading names the thing loading, per list.
    fx.client.credit()->setState(QStringLiteral("loading"));
    fx.client.topups()->setState(QStringLiteral("loading"));
    QVERIFY(fx.sees(QStringLiteral("Loading your top-ups…")));
    fx.selectTab(1);
    QVERIFY(fx.sees(QStringLiteral("Loading your credit history…")));
    fx.selectTab(0);
    fx.client.sessions()->setState(QStringLiteral("loading"));
    QVERIFY(fx.sees(QStringLiteral("Loading your sessions…")));
}

void TstUiAccount::theProfileFitsItsWindowAndKeepsTheListWideEnough()
{
    // Default window under the title bar and the header: 1100 x 622. Nothing in the rail scrolls.
    {
        ProfileFixture fx;
        QVERIFY2(fx.load(1100, 622), qPrintable(fx.error));
        fx.ordinary();
        QObject* left = fx.child("leftColumn");
        QVERIFY(left);
        QVERIFY2(left->property("contentHeight").toReal() <= left->property("height").toReal() + 0.5,
                 "at the default size the rail fits without scrolling");
        QObject* right = fx.child("rightColumn");
        QVERIFY(right);
        QVERIFY(right->property("width").toReal() >= 528.0);
    }
    // Smallest window: 960 x 542. The table keeps its width, and whatever the rail cannot fit scrolls
    // above Back and Sign out, so nothing is unreachable.
    {
        ProfileFixture fx;
        QVERIFY2(fx.load(960, 542), qPrintable(fx.error));
        fx.ordinary();
        QObject* right = fx.child("rightColumn");
        QVERIFY(right);
        QVERIFY2(right->property("width").toReal() >= 528.0, "the table is at least 528px wide at 960px");
        QVERIFY(fx.visible("signOutButton"));
    }
}

void TstUiAccount::theProfileIsTheDrawnOne()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    ProfileClient client;
    client.setAccount(QStringLiteral("player1"), QStringLiteral("player1@example.com"),
                      QStringLiteral("+962790000000"), true);
    client.setTotals(QStringLiteral("ready"), QStringLiteral("42h 15m"), QStringLiteral("14h 20m"));
    client.sessions()->setRows(DrawnList::plainRows(3));
    client.sessions()->setState(QStringLiteral("ready"));

    const QSize size(1100, 686);
    Hosted host;
    QString error;
    QQmlComponent component(&engine, QUrl::fromLocalFile(guiDir() + QStringLiteral("/ProfileScreen.qml")));
    QScopedPointer<QObject> screen(component.createWithInitialProperties(
        { { QStringLiteral("client"), QVariant::fromValue(static_cast<QObject*>(&client)) },
          { QStringLiteral("width"), size.width() },
          { QStringLiteral("height"), size.height() - kSignedInHeaderPx },
          { QStringLiteral("loadingDelay"), 0 } }));
    QVERIFY2(screen, qPrintable(component.errorString()));
    QVERIFY(host.show(screen.data(), size, kSignedInHeaderPx));
    QVERIFY(!host.window.grabWindow().isNull());
    auto child = [&](const char* name) { return deepChild(screen.data(), QLatin1String(name)); };

    // The rail, 320 wide, with its parts in order.
    QCOMPARE(child("rail")->property("width").toInt(), 320);
    const char* const order[] = { "profileTitle", "rowUsername", "rowEmail", "rowPhone", "openWebsiteButton",
                                  "totalTiles", "backButton", "signOutButton" };
    for (int i = 1; i < 8; ++i) {
        QVERIFY2(child(order[i - 1]) && child(order[i]), order[i]);
        QVERIFY2(sceneTop(child(order[i - 1])) < sceneTop(child(order[i])), order[i]);
    }
    QCOMPARE(deepChild(child("rowEmail"), QStringLiteral("markWord"))->property("text").toString(),
             QStringLiteral("Verified"));
    // The two boxes are side by side.
    QCOMPARE(sceneTop(child("tileCredit")), sceneTop(child("tileHours")));
    QVERIFY(child("tileCredit")->property("x").toReal() < child("tileHours")->property("x").toReal());

    // The headings of each tab.
    const QList<QStringList> headings = {
        { QStringLiteral("Session"), QStringLiteral("Status"), QStringLiteral("Duration"), QStringLiteral("Started") },
        { QStringLiteral("Entry"), QStringLiteral("Change"), QStringLiteral("Date") },
        { QStringLiteral("Pack"), QStringLiteral("Status"), QStringLiteral("Hours"), QStringLiteral("Date") }
    };
    const QStringList views = { QStringLiteral("list_sessions"), QStringLiteral("list_credit"),
                                QStringLiteral("list_topups") };
    for (int tab = 0; tab < 3; ++tab) {
        QStringList drawn;
        for (QObject* cell : deepChildren(deepChild(screen.data(), views.at(tab)), QStringLiteral("headCell"))) {
            drawn.append(cell->property("text").toString());
        }
        QCOMPARE(drawn, headings.at(tab));
    }

    // The first tab takes the focus; left and right change the tab.
    host.window.requestActivate();
    QVERIFY(QTest::qWaitForWindowActive(&host.window));
    QVERIFY(QMetaObject::invokeMethod(screen.data(), "focusPrimaryAction"));
    QTRY_VERIFY(deepChild(screen.data(), QStringLiteral("tab0"))->property("activeFocus").toBool());
    QTest::keyClick(&host.window, Qt::Key_Right);
    QTRY_COMPARE(screen->property("currentTab").toInt(), 1);
    QTest::keyClick(&host.window, Qt::Key_Left);
    QTRY_COMPARE(screen->property("currentTab").toInt(), 0);
}

void TstUiAccount::eachListSaysWhatItIsDoing()
{
    ProfileFixture fx;
    QVERIFY2(fx.load(1100, 622, 300), qPrintable(fx.error));
    fx.ordinary();

    const QStringList keys = { QStringLiteral("sessions"), QStringLiteral("credit"), QStringLiteral("topups") };
    const QStringList names = { QStringLiteral("sessions"), QStringLiteral("credit history"),
                                QStringLiteral("top-ups") };
    const QStringList actions = { QStringLiteral("Back to home"), QStringLiteral("Top up"),
                                  QStringLiteral("Top up") };
    const QStringList empties = { QStringLiteral("No sessions yet."), QStringLiteral("No credit history yet."),
                                  QStringLiteral("No top-ups yet.") };
    for (int tab = 0; tab < 3; ++tab) {
        fx.selectTab(tab);
        DrawnList* list = tab == 0 ? fx.client.sessions() : (tab == 1 ? fx.client.credit() : fx.client.topups());
        QObject* view = deepChild(fx.screen.data(), QStringLiteral("list_") + keys.at(tab));
        QVERIFY(view);
        auto part = [&](const char* name) { return deepChild(view, QLatin1String(name)); };
        const QString loadingLine = QStringLiteral("Loading your ") + names.at(tab) + QStringLiteral("…");
        const QString failed = QStringLiteral("We couldn't load your ") + names.at(tab);

        list->setRows({});
        list->setState(QStringLiteral("loading"));
        QVERIFY2(!isShown(part("loadingState")), qPrintable(keys.at(tab)));
        QTRY_VERIFY_WITH_TIMEOUT(isShown(part("loadingState")), 3000);
        QCOMPARE(part("loadingLine")->property("text").toString(), loadingLine);

        list->setState(QStringLiteral("ready"));
        QVERIFY2(fx.sees(empties.at(tab)), qPrintable(keys.at(tab)));
        QCOMPARE(part("emptyAction")->property("text").toString(), actions.at(tab));

        list->setState(QStringLiteral("error"), false, false, false, QStringLiteral("Server words."),
                       QStringLiteral("SH-4F7KQ2"));
        QCOMPARE(part("errorText")->property("text").toString(), failed);
        QVERIFY(fx.sees(QStringLiteral("Try again in a moment.")));
        QCOMPARE(part("errorReference")->property("text").toString(), QStringLiteral("SH-4F7KQ2"));
        QCOMPARE(part("retryButton")->property("text").toString(), QStringLiteral("Try again"));

        list->setRows(DrawnList::plainRows(15));
        list->setState(QStringLiteral("ready"), true);
        QCOMPARE(part("loadMore")->property("text").toString(), QStringLiteral("Load more"));
        QVERIFY(isShown(part("loadMore")));
        QVERIFY(QMetaObject::invokeMethod(part("loadMore"), "clicked"));
        QVERIFY(fx.client.calls().contains(QStringLiteral("loadNextPage:") + keys.at(tab)));

        list->setState(QStringLiteral("ready"), false);
        QVERIFY(isShown(part("endOfFeed")));
        QCOMPARE(part("endOfFeed")->property("text").toString(), QStringLiteral("You've reached the end."));
    }
}

void TstUiAccount::theProfileStatesAreDrawnForThePictures()
{
    struct Shot
    {
        QQmlEngine engine;
        ProfileClient client;
        LookWindow host;
    };
    const QList<DrawnList::Row> sessions = {
        { QStringLiteral("Cloud PC session"), QStringLiteral("Completed"), QStringLiteral("good"),
          QStringLiteral("2h 14m"), QString(), QStringLiteral("Dec 18 · 21:10") },
        { QStringLiteral("Cloud PC session"), QStringLiteral("Lost contact with the PC"), QStringLiteral("faint"),
          QStringLiteral("45m"), QString(), QStringLiteral("Dec 16 · 18:02") },
        { QStringLiteral("Cloud PC session"), QStringLiteral("Didn't start"), QStringLiteral("faint"),
          QStringLiteral("0m"), QString(), QStringLiteral("Dec 15 · 20:40") }
    };
    const QList<DrawnList::Row> credit = {
        { QStringLiteral("Session usage"), QString(), QString(), QStringLiteral("-2h 14m"), QString(),
          QStringLiteral("Dec 18") },
        { QStringLiteral("Top-up"), QString(), QString(), QStringLiteral("+10h 00m"), QStringLiteral("good"),
          QStringLiteral("Dec 15") }
    };
    const QList<DrawnList::Row> topups = {
        { QStringLiteral("Starter · 10 hours"), QStringLiteral("Hours added"), QStringLiteral("good"),
          QStringLiteral("+10h 00m"), QStringLiteral("good"), QStringLiteral("Dec 15 · CliQ") },
        { QStringLiteral("Regular"), QStringLiteral("Waiting"), QStringLiteral("faint"), QStringLiteral("-"),
          QString(), QStringLiteral("Dec 14 · CliQ") }
    };
    const QStringList states = { QStringLiteral("s10-good"), QStringLiteral("s10-history"),
                                 QStringLiteral("s10-topups"), QStringLiteral("s10-loading"),
                                 QStringLiteral("s10-empty"), QStringLiteral("s10-empty-history"),
                                 QStringLiteral("s10-empty-topups"), QStringLiteral("s10-page"),
                                 QStringLiteral("s10-more"), QStringLiteral("s10-end"),
                                 QStringLiteral("s10-error"), QStringLiteral("s10-totals"),
                                 QStringLiteral("s10-unverified") };

    QQuickStyle::setStyle(QStringLiteral("Basic"));
    for (const QSize& size : customerDesktopSizes()) {
        for (const QString& state : states) {
            Shot shot;
            registerTokenSingletons(&shot.engine);
            ProfileClient& client = shot.client;
            if (state != QStringLiteral("s10-loading")) {
                client.setAccount(QStringLiteral("player1"), QStringLiteral("player1@example.com"),
                                  QStringLiteral("+962 79 000 0000"), state != QStringLiteral("s10-unverified"));
                if (state == QStringLiteral("s10-totals")) {
                    client.setTotals(QStringLiteral("error"), QString(), QString(),
                                     QStringLiteral("Server words."), QStringLiteral("SH-4F7KQ2"));
                } else {
                    client.setTotals(QStringLiteral("ready"), QStringLiteral("42h 15m"), QStringLiteral("14h 20m"));
                }
            }
            QVERIFY2(shot.host.show(shot.engine, &client,
                                    "ProfileScreen { objectName: 'screenUnderTest'; anchors.fill: parent; "
                                    "client: fake; loadingDelay: 0 }",
                                    true, size),
                     qPrintable(shot.host.error));
            QObject* screen = shot.host.window->findChild<QObject*>(QStringLiteral("screenUnderTest"));
            QVERIFY(screen);

            const int tab = state.endsWith(QStringLiteral("history")) ? 1
                            : (state.endsWith(QStringLiteral("topups")) ? 2 : 0);
            QVERIFY(QMetaObject::invokeMethod(deepChild(screen, QStringLiteral("tabsBar")), "select",
                                              Q_ARG(QVariant, tab)));
            DrawnList* list = tab == 0 ? client.sessions() : (tab == 1 ? client.credit() : client.topups());
            if (state == QStringLiteral("s10-loading")) {
                list->setState(QStringLiteral("loading"));
            } else if (state.startsWith(QStringLiteral("s10-empty"))) {
                list->setState(QStringLiteral("ready"));
            } else if (state == QStringLiteral("s10-error")) {
                list->setState(QStringLiteral("error"), false, false, false, QStringLiteral("Server words."),
                               QStringLiteral("SH-4F7KQ2"));
            } else if (state == QStringLiteral("s10-page") || state == QStringLiteral("s10-more")
                       || state == QStringLiteral("s10-end")) {
                list->setRows(DrawnList::plainRows(15));
                list->setState(QStringLiteral("ready"), state != QStringLiteral("s10-end"),
                               state == QStringLiteral("s10-more"));
                QObject* rows = deepChild(deepChild(screen, QStringLiteral("list_sessions")),
                                          QStringLiteral("rows"));
                QVERIFY(QMetaObject::invokeMethod(rows, "forceLayout"));
                QVERIFY(QMetaObject::invokeMethod(rows, "positionViewAtEnd"));
            } else {
                list->setRows(tab == 0 ? sessions : (tab == 1 ? credit : topups));
                list->setState(QStringLiteral("ready"));
            }
            QVERIFY(!shot.host.window->grabWindow().isNull());
            savePicture(shot.host.window, state);
        }
    }
}


namespace {

QString accessibleDescription(QObject* item)
{
    QObject* attached = accessibleOf(item);
    return attached ? attached->property("description").toString() : QString();
}

QObject* hostedProfile(QQmlEngine* engine, ProfileClient* client, const QSize& size, QString* error)
{
    QQmlComponent component(engine, QUrl::fromLocalFile(guiDir() + QStringLiteral("/ProfileScreen.qml")));
    QObject* root = component.createWithInitialProperties(
        { { QStringLiteral("client"), QVariant::fromValue(static_cast<QObject*>(client)) },
          { QStringLiteral("width"), size.width() },
          { QStringLiteral("height"), size.height() - kSignedInHeaderPx },
          { QStringLiteral("loadingDelay"), 0 } });
    if (!root && error) {
        *error = component.errorString();
    }
    return root;
}

DrawnList* profileListFor(ProfileClient& client, int tab)
{
    return tab == 0 ? client.sessions() : (tab == 1 ? client.credit() : client.topups());
}

} // namespace

void TstUiAccount::checkSignInAt(const QSize& size)
{
    const QString where = QStringLiteral("Sign in at ") + sizeLabel(size);
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    Hosted host;
    QString error;
    QQmlComponent component(&engine, QUrl::fromLocalFile(guiDir() + QStringLiteral("/SignInScreen.qml")));
    QScopedPointer<QObject> screen(component.createWithInitialProperties(
        { { QStringLiteral("client"), QVariant::fromValue(static_cast<QObject*>(&client)) } }));
    if (!screen) {
        error = component.errorString();
    }
    QVERIFY2(screen, qPrintable(error));
    // Sign in carries no header, so it fills the window.
    QVERIFY2(host.show(screen.data(), size, 0), qPrintable(where));

    auto child = [&](const char* name) { return deepChild(screen.data(), QLatin1String(name)); };
    auto sees = [&](const QString& text) { return seesText(screen.data(), text); };
    auto call = [&](const char* method) { return QMetaObject::invokeMethod(screen.data(), method); };
    auto type = [&](const QString& text) { child("identifierField")->setProperty("text", text); };
    auto click = [&](const char* name) {
        QObject* button = child(name);
        return button && QMetaObject::invokeMethod(button, "clicked");
    };
    const QStringList emptyStops = { QStringLiteral("Email or phone"), QStringLiteral("Reset password"),
                                     QStringLiteral("Password"), QStringLiteral("Show password"),
                                     QStringLiteral("Sign in"),
                                     QStringLiteral("Create an account on the website"),
                                     QStringLiteral("Terms"), QStringLiteral("Privacy") };

    // Empty: both labels and an enabled Sign in; the input takes focus; the order is the field, the
    // reset link, the password with its reveal control, the primary action, then the links to the
    // website. The input is named after the field's label.
    QVERIFY2(sees(QStringLiteral("Email or phone")), qPrintable(where));
    QVERIFY2(sees(QStringLiteral("Password")), qPrintable(where));
    QObject* primary = child("primaryAction");
    QVERIFY(primary);
    QVERIFY(primary->property("enabled").toBool());
    QVERIFY(!primary->property("busy").toBool());
    QCOMPARE(spokenName(primary), QStringLiteral("Sign in"));
    COMPARE_TABS(emptyStops);
    QObject* input = child("identifierInput");
    QVERIFY(input);
    QCOMPARE(accessibleName(input), QStringLiteral("Email or phone"));
    QTRY_VERIFY2(input->property("activeFocus").toBool(),
                 "the field starts focused so the customer can type at once");

    // Error, before anything is sent: each message sits above its own field and is that field's
    // accessible description; the mark beside it is not read out.
    QVERIFY(call("signInWithPassword"));
    QVERIFY2(sees(QStringLiteral("Enter your email or phone number.")), qPrintable(where));
    QVERIFY2(sees(QStringLiteral("Enter your password.")), qPrintable(where));
    QCOMPARE(accessibleDescription(input), QStringLiteral("Enter your email or phone number."));
    host.window.grabWindow();
    QTRY_VERIFY2(sceneTop(child("fieldErrorLine")) < sceneTop(child("identifierField")),
             qPrintable(where + QStringLiteral(": the message sits above the field")));
    QObject* password = child("passwordField");
    QVERIFY(password);
    QCOMPARE(spokenName(password), QStringLiteral("Password"));
    QCOMPARE(accessibleDescription(password), QStringLiteral("Enter your password."));
    QTRY_VERIFY2(sceneTop(child("passwordErrorLine")) < sceneTop(password),
             qPrintable(where + QStringLiteral(": the password message sits above its field")));
    QVERIFY(client.passwordAttempts().isEmpty());
    {
        const QList<QObject*> errorGlyphs = deepChildren(screen.data(), QStringLiteral("errorGlyph"));
        QVERIFY2(!errorGlyphs.isEmpty(), qPrintable(where));
        for (QObject* glyph : errorGlyphs) {
            QVERIFY2(accessibleIgnored(glyph), "the error mark is not read out");
        }
    }

    // Non-Jordan region: the tag starts on Jordan, a country picked with the tag is believed, the
    // digits stay, and the number goes out as typed with that country's ISO code.
    type(QStringLiteral("07911123456"));
    QObject* field = child("identifierField");
    QVERIFY(field->property("tagShown").toBool());
    QCOMPARE(field->property("countryIso").toString(), QStringLiteral("JO"));
    QVERIFY(QMetaObject::invokeMethod(field, "setCountry", Q_ARG(QVariant, QStringLiteral("GB"))));
    QCOMPARE(field->property("countryIso").toString(), QStringLiteral("GB"));
    QCOMPARE(field->property("countryDial").toString(), QStringLiteral("+44"));
    QCOMPARE(field->property("text").toString(), QStringLiteral("07911123456"));
    QObject* tagIso = child("tagIso");
    QVERIFY(tagIso);
    QCOMPARE(tagIso->property("text").toString(), QStringLiteral("GB"));
    QObject* tag = child("countryTag");
    QVERIFY(tag);
    QCOMPARE(accessibleName(tag), QStringLiteral("Country code: United Kingdom"));
    QObject* chevron = child("tagChevron");
    QVERIFY(chevron);
    QVERIFY2(accessibleIgnored(chevron), "the chevron is not read out beside the country");
    // WINDOWS #26: the chevron at the ui.md §8 inline size, inside the 28px country tag.
    expectInlineGlyph(chevron, where + QStringLiteral(", country chevron"),
                      qobject_cast<QQuickItem*>(tag)->height());
    QVERIFY2(!QTest::currentTestFailed(), qPrintable(where));
    QVERIFY2(!QTest::currentTestFailed(), qPrintable(where));
    COMPARE_TABS(
             (QStringList{ QStringLiteral("Email or phone"), QStringLiteral("Country code: United Kingdom"),
                           QStringLiteral("Reset password"), QStringLiteral("Password"),
                           QStringLiteral("Show password"), QStringLiteral("Sign in"),
                           QStringLiteral("Create an account on the website"), QStringLiteral("Terms"),
                           QStringLiteral("Privacy") }));

    // Loading: the pressed control says so, keeps its width and is busy.
    password->setProperty("text", QStringLiteral("a good password"));
    const qreal buttonWidth = qobject_cast<QQuickItem*>(primary)->width();
    QVERIFY(call("signInWithPassword"));
    QCOMPARE(client.passwordAttempts().size(), 1);
    QCOMPARE(client.passwordAttempts().last().first, QStringLiteral("07911123456"));
    QCOMPARE(client.passwordRegions(), QStringList{ QStringLiteral("GB") });
    QVERIFY(primary->property("busy").toBool());
    QCOMPARE(spokenName(primary), QStringLiteral("Signing in…"));
    QCOMPARE(qobject_cast<QQuickItem*>(primary)->width(), buttonWidth);

    // Error, a refusal that names no field: above the first field, with the reference in mono.
    client.deliverPasswordRejected(QStringLiteral("That password is wrong."), QStringLiteral("SH-4F7KQ2"));
    QVERIFY(!primary->property("busy").toBool());
    QVERIFY2(sees(QStringLiteral("That password is wrong.")), qPrintable(where));
    QObject* reference = findVisibleTextItem(screen.data(), QStringLiteral("SH-4F7KQ2"));
    QVERIFY2(reference, qPrintable(where));
    QCOMPARE(reference->property("font").value<QFont>().family(),
             engine.singletonInstance<QObject*>("SeatHub.Tokens", "Look")->property("monoFamily").toString());
    host.window.grabWindow();
    QTRY_VERIFY2(sceneTop(child("refusalLine")) < sceneTop(child("identifierField")), qPrintable(where));
    QVERIFY2(!child("noAccountSignUp") || !isShown(child("noAccountSignUp")), qPrintable(where));

    // Offline: the deck's sentence in the same box, and no reference row (none exists for it).
    client.deliverPasswordRejected(QStringLiteral("We couldn't reach RentaPC. Try again in a moment."),
                                   QString());
    QVERIFY2(sees(QStringLiteral("We couldn't reach RentaPC. Try again in a moment.")),
             qPrintable(where));
    QVERIFY2(!findVisibleTextItem(screen.data(), QStringLiteral("SH-4F7KQ2")), qPrintable(where));

    // No account: the server's sentence and, under it, the offer to create an account on the
    // website. The offer is a Tab stop before the first field, with the external-link arrow.
    password->setProperty("text", QStringLiteral("a good password"));
    QVERIFY(call("signInWithPassword"));
    client.deliverPasswordRejected(QStringLiteral("No account uses that email or phone."),
                                   QStringLiteral("SH-3K2XQ1"), true);
    QVERIFY2(sees(QStringLiteral("No account uses that email or phone.")), qPrintable(where));
    QVERIFY(child("noAccountSignUp"));
    QVERIFY2(isShown(child("noAccountSignUp")), qPrintable(where));
    COMPARE_TABS(
             (QStringList{ QStringLiteral("Copy reference"),
                           QStringLiteral("Create an account on the website"),
                           QStringLiteral("Email or phone"), QStringLiteral("Country code: United Kingdom"),
                           QStringLiteral("Reset password"), QStringLiteral("Password"),
                           QStringLiteral("Show password"), QStringLiteral("Sign in"),
                           QStringLiteral("Create an account on the website"), QStringLiteral("Terms"),
                           QStringLiteral("Privacy") }));
    host.window.grabWindow();
    QTRY_VERIFY2(sceneTop(child("refusalLine")) < sceneTop(child("noAccountSignUp")),
                 qPrintable(where + QStringLiteral(": the offer sits inside the box")));
    QTRY_VERIFY2(sceneTop(child("noAccountSignUp")) < sceneTop(child("identifierField")), qPrintable(where));
    {
        int shownArrows = 0;
        for (QObject* glyph : deepChildren(screen.data(), QStringLiteral("buttonGlyph"))) {
            if (isShown(glyph)) {
                ++shownArrows;
                expectInlineGlyph(glyph, where + QStringLiteral(", website link arrow"), 40.0);
                QVERIFY2(!QTest::currentTestFailed(), qPrintable(where));
            }
        }
        QVERIFY2(shownArrows == 1, qPrintable(where + QStringLiteral(": the offer in the box carries the arrow")));
    }
    QVERIFY(click("noAccountSignUp"));
    QCOMPARE(client.opened().last(), QStringLiteral("signup"));

    QVERIFY2(unnamedControls(screen.data(), true).isEmpty(), qPrintable(where));
    QVERIFY2(host.textsOutsideWindow(screen.data(), true).isEmpty(),
             qPrintable(where + QStringLiteral(": ") + host.textsOutsideWindow(screen.data(), true).join(" | ")));
    // Nothing on the sign-in screen is a stream quality control or a balance (no header before sign-in).
    expectNoQualitySelector(screen.data(), where);
    QVERIFY2(!screen->findChild<QObject*>(QStringLiteral("balancePill")), qPrintable(where));

    // WINDOWS #26: the selected country's check in the picker, at the ui.md §8 inline size, in a slot
    // as wide as the glyph and inside the 40px row.
    {
        QScopedPointer<QObject> picker(instantiate(&engine, QStringLiteral("SeatHubCountryPicker.qml"), &error));
        QVERIFY2(picker, qPrintable(error));
        picker->setProperty("model", QVariant::fromValue(bundledCountries()));
        picker->setProperty("selectedIso", QStringLiteral("GB"));
        picker->setProperty("query", QStringLiteral("kingdom"));
        Hosted pickerHost;
        QVERIFY2(pickerHost.show(picker.data(), QSize(288, 360), 0), qPrintable(where));
        QObject* mark = nullptr;
        QTRY_VERIFY2((mark = [&] {
                          for (QObject* candidate : deepChildren(picker.data(), QStringLiteral("selectedMark"))) {
                              if (isShown(candidate)) {
                                  return candidate;
                              }
                          }
                          return static_cast<QObject*>(nullptr);
                      }()),
                     qPrintable(where + QStringLiteral(": the selected country shows its check")));
        expectInlineGlyph(mark, where + QStringLiteral(", selected country check"), 40.0);
        QVERIFY2(mark->property("contentWidth").toReal() <= mark->property("width").toReal() + 0.5,
                 qPrintable(where + QStringLiteral(": the check fits its slot")));
        QVERIFY2(accessibleIgnored(mark), qPrintable(where));
    }
}

void TstUiAccount::checkRestoreSplashAt(const QSize& size)
{
    const QString where = QStringLiteral("Restore splash at ") + sizeLabel(size);
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    Hosted host;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("RestoreSplash.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY2(host.show(screen.data(), size, 0), qPrintable(where));

    // The logo and `Confirming your session…`: never the form, and nothing to press or tab to.
    QVERIFY2(seesText(screen.data(), QStringLiteral("Confirming your session…")), qPrintable(where));
    QVERIFY2(deepChild(screen.data(), QStringLiteral("splashLogo")), qPrintable(where));
    QVERIFY2(!seesText(screen.data(), QStringLiteral("Sign in")), qPrintable(where));
    QVERIFY2(!seesText(screen.data(), QStringLiteral("Continue")), qPrintable(where));
    QVERIFY2(controlsUnder(screen.data(), false).isEmpty(), qPrintable(where));
    QVERIFY2(host.tabOrder().isEmpty(), qPrintable(host.tabOrder().join(" | ")));
    QVERIFY2(host.textsOutsideWindow(screen.data(), true).isEmpty(), qPrintable(where));
}

void TstUiAccount::checkProfileAt(const QSize& size)
{
    const QString where = QStringLiteral("Profile at ") + sizeLabel(size);
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    ProfileClient client;
    Hosted host;
    QString error;
    QScopedPointer<QObject> screen(hostedProfile(&engine, &client, size, &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY2(host.show(screen.data(), size, kSignedInHeaderPx), qPrintable(where));
    auto child = [&](const char* name) { return deepChild(screen.data(), QLatin1String(name)); };
    auto sees = [&](const QString& text) { return seesText(screen.data(), text); };
    auto shown = [&](const char* name) { QObject* o = child(name); return o && isShown(o); };

    const QStringList titles = { QStringLiteral("Sessions"), QStringLiteral("Credit history"),
                                 QStringLiteral("Top-ups") };
    const QStringList loadingLines = { QStringLiteral("Loading your sessions…"),
                                       QStringLiteral("Loading your credit history…"),
                                       QStringLiteral("Loading your top-ups…") };
    const QStringList emptyLines = { QStringLiteral("No sessions yet."), QStringLiteral("No credit history yet."),
                                     QStringLiteral("No top-ups yet.") };
    const QStringList emptyActions = { QStringLiteral("Back to home"), QStringLiteral("Top up"),
                                       QStringLiteral("Top up") };
    const QStringList failedLines = { QStringLiteral("We couldn't load your sessions"),
                                      QStringLiteral("We couldn't load your credit history"),
                                      QStringLiteral("We couldn't load your top-ups") };
    const QString sentence = QStringLiteral("We couldn't reach RentaPC. Try again in a moment.");

    // Loading: every part loads on its own - skeletons and the named lines, the page not blank.
    QVERIFY2(sees(QStringLiteral("Profile")), qPrintable(where));
    QVERIFY2(shown("identityLoading"), qPrintable(where));
    QVERIFY2(shown("totalsLoading"), qPrintable(where));
    profileListFor(client, 0)->setState(QStringLiteral("loading"));
    QVERIFY2(sees(loadingLines.at(0)), qPrintable(where));

    // Error, each part on its own, and nothing else blanked. The mark before the identity sentence is
    // not read out with it.
    client.setAccountState(QStringLiteral("error"), sentence, QStringLiteral("SH-4F7KQ2"));
    QVERIFY2(shown("identityError"), qPrintable(where));
    QCOMPARE(accessibleName(child("identityErrorText")), sentence);
    QCOMPARE(child("identityErrorReference")->property("text").toString(), QStringLiteral("SH-4F7KQ2"));
    QVERIFY(shown("identityRetry"));
    client.setTotals(QStringLiteral("ready"), QStringLiteral("2 h 15 min"), QStringLiteral("45 min"));
    QVERIFY2(sees(QStringLiteral("Hours left")) && sees(QStringLiteral("Time played")),
             qPrintable(where + QStringLiteral(": one failing never blanks the others")));
    client.setTotals(QStringLiteral("error"), QString(), QString(), sentence, QStringLiteral("SH-9K2XQ1"));
    QVERIFY2(shown("totalsError"), qPrintable(where));
    QCOMPARE(child("totalsErrorText")->property("text").toString(),
             QStringLiteral("We couldn't load your totals"));
    QVERIFY(shown("totalsRetry"));
    client.setAccount(QStringLiteral("player1"), QStringLiteral("player1@example.com"),
                      QStringLiteral("+962790000000"), true);
    client.setTotals(QStringLiteral("ready"), QStringLiteral("2 h 15 min"), QStringLiteral("45 min"));
    QVERIFY2(shown("identityRows") && sees(QStringLiteral("Verified")), qPrintable(where));
    // A missing email or phone keeps its row and says so.
    client.setAccount(QStringLiteral("player1"), QString(), QString(), false);
    QCOMPARE(deepChild(child("rowEmail"), QStringLiteral("value"))->property("text").toString(),
             QStringLiteral("Not added"));
    QCOMPARE(deepChild(child("rowPhone"), QStringLiteral("value"))->property("text").toString(),
             QStringLiteral("Not added"));
    client.setAccount(QStringLiteral("player1"), QStringLiteral("player1@example.com"),
                      QStringLiteral("+962790000000"), true);

    // Each list in each state, on its own tab. The tabs name themselves; the region of rows is named
    // after its tab and is one tab stop, so the keyboard reaches and scrolls it.
    for (int tab = 0; tab < 3; ++tab) {
        const QString which = where + QStringLiteral(", ") + titles.at(tab);
        QVERIFY(QMetaObject::invokeMethod(child("tabsBar"), "select", Q_ARG(QVariant, tab)));
        DrawnList* list = profileListFor(client, tab);
        const QString objectName = QStringLiteral("list_")
                                   + (tab == 0 ? QStringLiteral("sessions")
                                               : (tab == 1 ? QStringLiteral("credit") : QStringLiteral("topups")));
        QObject* view = deepChild(screen.data(), objectName);
        QVERIFY2(view, qPrintable(which));
        QCOMPARE(view->property("title").toString(), titles.at(tab));

        list->setRows({});
        list->setState(QStringLiteral("loading"));
        QVERIFY2(sees(loadingLines.at(tab)), qPrintable(which));
        QVERIFY2(isShown(deepChild(view, QStringLiteral("loadingState"))), qPrintable(which));

        list->setState(QStringLiteral("ready"));
        QVERIFY2(sees(emptyLines.at(tab)), qPrintable(which));
        QObject* action = deepChild(view, QStringLiteral("emptyAction"));
        QVERIFY(action);
        QCOMPARE(spokenName(action), emptyActions.at(tab));
        const QStringList emptyStops = host.tabOrder();
        QCOMPARE(emptyStops.last(), emptyActions.at(tab));

        list->setState(QStringLiteral("error"), false, false, false, sentence, QStringLiteral("SH-4F7KQ2"));
        QCOMPARE(deepChild(view, QStringLiteral("errorText"))->property("text").toString(), failedLines.at(tab));
        QCOMPARE(deepChild(view, QStringLiteral("errorReference"))->property("text").toString(),
                 QStringLiteral("SH-4F7KQ2"));
        QCOMPARE(spokenName(deepChild(view, QStringLiteral("retryButton"))), QStringLiteral("Try again"));

        list->setRows(DrawnList::plainRows(15));
        list->setState(QStringLiteral("ready"), true);
        QVERIFY2(isShown(deepChild(view, QStringLiteral("rows"))), qPrintable(which));
        QVERIFY2(isShown(deepChild(view, QStringLiteral("loadMore"))), qPrintable(which));
        // Next page loading: the footer says so; the loaded rows stay.
        list->setState(QStringLiteral("ready"), true, true);
        QVERIFY2(isShown(deepChild(view, QStringLiteral("footerLoading"))), qPrintable(which));
        QCOMPARE(view->property("rowCount").toInt(), 15);
        // A later page failing keeps the loaded rows and offers Try again in the footer.
        list->setState(QStringLiteral("ready"), true, false, true, sentence, QStringLiteral("SH-4F7KQ2"));
        QVERIFY2(isShown(deepChild(view, QStringLiteral("footerError"))), qPrintable(which));
        QCOMPARE(deepChild(view, QStringLiteral("footerErrorText"))->property("text").toString(),
                 failedLines.at(tab));
        QCOMPARE(view->property("rowCount").toInt(), 15);
        // End of the feed.
        list->setState(QStringLiteral("ready"), false);
        QVERIFY2(sees(QStringLiteral("You've reached the end.")), qPrintable(which));

        // The order is the rail's three actions, the tabs, and the region of rows last (named after
        // its tab). The selected tab is always a stop; a tab selected earlier can remain one in a
        // shown window, so the tabs are held to being in order and including the selected one.
        {
            const QStringList stops = host.tabOrder();
            const QString order = where + QStringLiteral(", ") + titles.at(tab) + QStringLiteral(": ")
                                  + stops.join(" | ");
            QVERIFY2(stops.size() >= 5, qPrintable(order));
            QCOMPARE(stops.mid(0, 3), (QStringList{ QStringLiteral("Open the website"), QStringLiteral("Back"),
                                                    QStringLiteral("Sign out") }));
            QCOMPARE(stops.last(), QStringLiteral("list:") + titles.at(tab));
            const QStringList tabStops = stops.mid(3, stops.size() - 4);
            QVERIFY2(tabStops.contains(titles.at(tab)), qPrintable(order));
            int previous = -1;
            for (const QString& stop : tabStops) {
                const int at = titles.indexOf(stop);
                QVERIFY2(at > previous, qPrintable(order));
                previous = at;
            }
        }
    }

    // Credit history with the ledger as the server sends it (C15-13): one row per billed minute stays
    // one row per minute - paged 15 at a time, never collapsed or summed by the client - and each row
    // is read out as its plain name, its signed amount and its date.
    {
        QVERIFY(QMetaObject::invokeMethod(child("tabsBar"), "select", Q_ARG(QVariant, 1)));
        DrawnList* credit = profileListFor(client, 1);
        QList<DrawnList::Row> minuteRows;
        for (int i = 0; i < 15; ++i) {
            minuteRows.append({ QStringLiteral("Session usage"), QString(), QString(), QStringLiteral("-1m"),
                                QString(), QStringLiteral("Dec %1").arg(15 - i) });
        }
        credit->setRows(minuteRows);
        credit->setState(QStringLiteral("ready"), true);
        QObject* view = deepChild(screen.data(), QStringLiteral("list_credit"));
        QCOMPARE(view->property("rowCount").toInt(), 15);
        credit->appendRows(minuteRows);
        QCOMPARE(view->property("rowCount").toInt(), 30);
        credit->setState(QStringLiteral("ready"), false);
        QObject* rows = deepChild(view, QStringLiteral("rows"));
        QVERIFY(rows);
        QCOMPARE(rows->property("count").toInt(), 30);
        const QList<QObject*> amounts = deepChildren(view, QStringLiteral("cell_amountText"));
        QVERIFY(!amounts.isEmpty());
        for (QObject* amount : amounts) {
            QCOMPARE(amount->property("text").toString(), QStringLiteral("-1m"));
        }
        for (QObject* name : deepChildren(view, QStringLiteral("cell_titleText"))) {
            QCOMPARE(name->property("text").toString(), QStringLiteral("Session usage"));
        }
        QVERIFY(QMetaObject::invokeMethod(rows, "positionViewAtBeginning"));
        QVERIFY(QMetaObject::invokeMethod(rows, "forceLayout"));
        QStringList spoken;
        for (QObject* row : deepChildren(view, QStringLiteral("listRow"))) {
            spoken.append(accessibleName(row));
        }
        QVERIFY2(spoken.contains(QStringLiteral("Session usage, -1m, Dec 15")), qPrintable(spoken.join(" / ")));
    }

    // Sessions list success state: a row shows how the session ended in the words the facade gives.
    {
        QVERIFY(QMetaObject::invokeMethod(child("tabsBar"), "select", Q_ARG(QVariant, 0)));
        DrawnList* sessions = profileListFor(client, 0);
        sessions->setRows({ { QStringLiteral("Cloud PC session"), QStringLiteral("Dropped too often"),
                              QStringLiteral("faint"), QStringLiteral("23m"), QString(),
                              QStringLiteral("Dec 12 · 21:59") } });
        sessions->setState(QStringLiteral("ready"), false);
        QObject* view = deepChild(screen.data(), QStringLiteral("list_sessions"));
        QVERIFY(view);
        const QList<QObject*> states = deepChildren(view, QStringLiteral("cell_statusText"));
        QVERIFY2(!states.isEmpty(), qPrintable(where));
        QCOMPARE(states.first()->property("text").toString(), QStringLiteral("Dropped too often"));
        const QList<QObject*> rows = deepChildren(view, QStringLiteral("listRow"));
        QVERIFY(!rows.isEmpty());
        QCOMPARE(accessibleName(rows.first()),
                 QStringLiteral("Cloud PC session, Dropped too often, 23m, Dec 12 · 21:59"));
    }

    // Keyboard: the rows take focus with Tab and move with the arrow keys; focus is visible (a ring).
    {
        QVERIFY(QMetaObject::invokeMethod(child("tabsBar"), "select", Q_ARG(QVariant, 0)));
        DrawnList* sessions = profileListFor(client, 0);
        sessions->setRows(DrawnList::plainRows(15));
        sessions->setState(QStringLiteral("ready"), false);
        QObject* view = deepChild(screen.data(), QStringLiteral("list_sessions"));
        QObject* rows = deepChild(view, QStringLiteral("rows"));
        QVERIFY(rows);
        QVERIFY2(rows->property("activeFocusOnTab").toBool(), "the list region is a tab stop");
        QObject* ring = deepChild(view, QStringLiteral("listFocusRing"));
        QVERIFY(ring);
        QVERIFY2(!isShown(ring), "no ring until the list has focus");
        host.window.requestActivate();
        QVERIFY2(QTest::qWaitForWindowActive(&host.window), qPrintable(where));
        QVERIFY(QMetaObject::invokeMethod(rows, "forceActiveFocus"));
        QTRY_VERIFY2(rows->property("activeFocus").toBool(), qPrintable(where));
        QVERIFY2(isShown(ring), "the focus ring shows while the list has focus");
        QCOMPARE(rows->property("currentIndex").toInt(), 0);
        QTest::keyClick(&host.window, Qt::Key_Down);
        QCOMPARE(rows->property("currentIndex").toInt(), 1);
        QTest::keyClick(&host.window, Qt::Key_Down);
        QCOMPARE(rows->property("currentIndex").toInt(), 2);
        QTest::keyClick(&host.window, Qt::Key_Up);
        QCOMPARE(rows->property("currentIndex").toInt(), 1);
    }

    // Sign out and the website link are named; nothing on the page is unnamed; nothing runs outside the
    // window sideways (the rail scrolls at the smallest size, so the bottom is not checked).
    QVERIFY2(unnamedControls(screen.data(), true).isEmpty(),
             qPrintable(where + QStringLiteral(": ") + unnamedControls(screen.data(), true).join(", ")));
    QVERIFY2(host.textsOutsideWindow(screen.data(), false).isEmpty(),
             qPrintable(where + QStringLiteral(": ") + host.textsOutsideWindow(screen.data(), false).join(" | ")));
    expectNoQualitySelector(screen.data(), where);
}

// Qt Quick marks a password-echo field as a password edit while accessibility is active and then reports
// an empty own name for it (QQuickAccessibleAttached::name), so the Sign in password field is named for a
// screen reader through its `Accessible.labelledBy` label. This runs the whole Sign in check with
// accessibility switched on before the screen is built, as a UI Automation client does, and reads the
// label back from the accessibility interface the Windows bridge reads.
void TstUiAccount::theSignInPasswordKeepsItsNameWhileAccessibilityIsActive()
{
    const bool wasActive = QAccessible::isActive();
    QAccessible::setActive(true);
    const auto restore = qScopeGuard([wasActive] { QAccessible::setActive(wasActive); });
    QVERIFY2(QAccessible::isActive(), "accessibility could not be switched on for this test");

    {
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        QQmlEngine engine;
        registerTokenSingletons(&engine);
        FakeShellClient client;
        Hosted host;
        QString error;
        QQmlComponent component(&engine, QUrl::fromLocalFile(guiDir() + QStringLiteral("/SignInScreen.qml")));
        QScopedPointer<QObject> screen(component.createWithInitialProperties(
            { { QStringLiteral("client"), QVariant::fromValue(static_cast<QObject*>(&client)) } }));
        if (!screen) {
            error = component.errorString();
        }
        QVERIFY2(screen, qPrintable(error));
        QVERIFY(host.show(screen.data(), QSize(1100, 720), 0));
        deepChild(screen.data(), QLatin1String("identifierField"))
            ->setProperty("text", QStringLiteral("lina@example.com"));

        QObject* password = deepChild(screen.data(), QLatin1String("passwordField"));
        QVERIFY(password);
        QAccessibleInterface* field = QAccessible::queryAccessibleInterface(password);
        QVERIFY(field);
        QVERIFY2(field->state().passwordEdit, "the password field is a password edit while accessibility is active");
        // What the UI Automation bridge reports as the field's "labeled by".
        const auto labels = field->relations(QAccessible::Label);
        QCOMPARE(labels.size(), 1);
        QVERIFY(labels.first().first);
        QCOMPARE(labels.first().first->text(QAccessible::Name), QStringLiteral("Password"));
        QCOMPARE(spokenName(password), QStringLiteral("Password"));
    }

    for (const QSize& size : customerDesktopSizes()) {
        checkSignInAt(size);
        QVERIFY2(!QTest::currentTestFailed(), qPrintable(QStringLiteral("§22 Sign in at ") + sizeLabel(size)
                                                         + QStringLiteral(" with accessibility active")));
    }
}

void TstUiAccount::accountScreensHaveSpecStates()
{
    for (const QSize& size : customerDesktopSizes()) {
        checkSignInAt(size);
        QVERIFY2(!QTest::currentTestFailed(), "§22 Sign in");
        checkRestoreSplashAt(size);
        QVERIFY2(!QTest::currentTestFailed(), "§22 Restore on launch");
        checkProfileAt(size);
        QVERIFY2(!QTest::currentTestFailed(), "§27 Profile");
    }
}

// --- The drawn splash and sign-in (10-UI-SPEC.md, S1 and S2) ---

namespace {

// One account screen inside the app's own window, under the title bar, for the tests that look at it
// and for its pictures.
struct DrawnScreen
{
    QQmlEngine engine;
    FakeShellClient client;
    LookWindow host;
    QObject* screen = nullptr;

    bool load(const QByteArray& source, const QSize& size)
    {
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        registerTokenSingletons(&engine);
        if (!host.show(engine, &client, source, false, size)) {
            return false;
        }
        screen = host.window->findChild<QObject*>(QStringLiteral("screenUnderTest"));
        return screen != nullptr;
    }

    QObject* child(const char* name) const { return deepChild(screen, QLatin1String(name)); }
    bool sees(const QString& text) const { return seesText(screen, text); }

    // Types both values and presses the one action.
    void signIn(const QString& identifier, const QString& password)
    {
        child("identifierField")->setProperty("text", identifier);
        child("passwordField")->setProperty("text", password);
        QVERIFY(QMetaObject::invokeMethod(screen, "signInWithPassword"));
    }
};

const QByteArray kSignInSource =
    QByteArrayLiteral("SignInScreen { objectName: 'screenUnderTest'; anchors.fill: parent; client: fake }");
const QByteArray kSplashSource =
    QByteArrayLiteral("RestoreSplash { objectName: 'screenUnderTest'; anchors.fill: parent }");

const QString kWrongPassword = QStringLiteral("That password is wrong, so try again or reset it.");

} // namespace

void TstUiAccount::theSplashIsTheDrawnOne()
{
    for (const QSize& size : customerDesktopSizes()) {
        const QString where = QStringLiteral("Splash at ") + sizeLabel(size);
        DrawnScreen drawn;
        QVERIFY2(drawn.load(kSplashSource, size), qPrintable(where + QStringLiteral(": ") + drawn.host.error));
        QVERIFY2(drawn.child("splashLogo"), qPrintable(where));
        QVERIFY2(drawn.sees(QStringLiteral("Confirming your session…")), qPrintable(where));
        QCOMPARE(deepChildren(drawn.screen, QStringLiteral("splashBar")).size(), 7);
        QObject* bars = drawn.child("splashBars");
        QVERIFY2(bars, qPrintable(where));
        QTRY_COMPARE(bars->property("width").toReal(), 140.0);
        // Nothing to press, so nothing takes the keyboard.
        QVERIFY2(controlsUnder(drawn.screen, false).isEmpty(), qPrintable(where));
    }
}

void TstUiAccount::signInHasTheDrawnPartsInOrder()
{
    for (const QSize& size : customerDesktopSizes()) {
        const QString where = QStringLiteral("Sign in at ") + sizeLabel(size);
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        QQmlEngine engine;
        registerTokenSingletons(&engine);
        FakeShellClient client;
        Hosted host;
        QQmlComponent component(&engine, QUrl::fromLocalFile(guiDir() + QStringLiteral("/SignInScreen.qml")));
        QScopedPointer<QObject> screen(component.createWithInitialProperties(
            { { QStringLiteral("client"), QVariant::fromValue(static_cast<QObject*>(&client)) } }));
        QVERIFY2(screen, qPrintable(component.errorString()));
        // The title bar takes the top 34.
        QVERIFY2(host.show(screen.data(), size, 34), qPrintable(where));
        host.window.grabWindow();

        auto child = [&](const char* name) { return deepChild(screen.data(), QLatin1String(name)); };
        for (const QString& text : { QStringLiteral("Sign in"), QStringLiteral("Email or phone"),
                                     QStringLiteral("you@example.com or 079..."), QStringLiteral("Password"),
                                     QStringLiteral("Reset password"), QStringLiteral("Show"),
                                     QStringLiteral("New to RentaPC?"),
                                     QStringLiteral("Create an account on the website"),
                                     QStringLiteral("Terms"), QStringLiteral("Privacy"),
                                     QStringLiteral("Your gaming PC is ready when you are.") }) {
            QVERIFY2(seesText(screen.data(), text), qPrintable(where + QStringLiteral(": ") + text));
        }
        QCOMPARE(child("passwordField")->property("placeholderText").toString(),
                 QStringLiteral("Enter your password"));

        // Top to bottom on the left.
        const char* const order[] = { "signInLogo", "signInTitle", "identifierField", "passwordField",
                                      "primaryAction", "createAccountLink", "termsLink" };
        for (int i = 1; i < 7; ++i) {
            QVERIFY2(sceneTop(child(order[i - 1])) < sceneTop(child(order[i])),
                     qPrintable(where + QStringLiteral(": ") + QLatin1String(order[i])));
        }

        // The form is no wider than 360, and the wall's panel stands to its right.
        auto* form = qobject_cast<QQuickItem*>(child("signInForm"));
        auto* panel = qobject_cast<QQuickItem*>(child("tvWallPanel"));
        QVERIFY(form);
        QVERIFY(panel);
        QVERIFY2(form->width() <= 360.0, qPrintable(where));
        QVERIFY2(panel->mapToScene(QPointF(0, 0)).x() >= form->mapToScene(QPointF(form->width(), 0)).x(),
                 qPrintable(where));
        // No graphics card for the wall (switched off above): the panel keeps its headline only.
        QVERIFY2(!isShown(child("wallHint")), qPrintable(where));

        child("identifierField")->setProperty("text", QStringLiteral("0790000000"));
        COMPARE_TABS(
            (QStringList{ QStringLiteral("Email or phone"), QStringLiteral("Country code: Jordan"),
                          QStringLiteral("Reset password"), QStringLiteral("Password"),
                          QStringLiteral("Show password"), QStringLiteral("Sign in"),
                          QStringLiteral("Create an account on the website"), QStringLiteral("Terms"),
                          QStringLiteral("Privacy") }));
        QVERIFY2(host.textsOutsideWindow(screen.data(), true).isEmpty(),
                 qPrintable(where + QStringLiteral(": ")
                            + host.textsOutsideWindow(screen.data(), true).join(QStringLiteral(" | "))));
    }
}

void TstUiAccount::aMissingValueIsSaidAboveItsField()
{
    for (const QSize& size : customerDesktopSizes()) {
        DrawnScreen drawn;
        QVERIFY2(drawn.load(kSignInSource, size), qPrintable(drawn.host.error));
        QVERIFY(QMetaObject::invokeMethod(drawn.screen, "signInWithPassword"));
        QVERIFY(drawn.sees(QStringLiteral("Enter your email or phone number.")));
        QVERIFY(drawn.sees(QStringLiteral("Enter your password.")));
        drawn.host.window->grabWindow();
        QTRY_VERIFY(sceneTop(drawn.child("fieldErrorLine")) < sceneTop(drawn.child("identifierField")));
        QTRY_VERIFY(sceneTop(drawn.child("passwordErrorLine")) < sceneTop(drawn.child("passwordField")));
        QVERIFY(drawn.client.passwordAttempts().isEmpty());
    }
}

void TstUiAccount::aRefusalStandsAboveTheFirstField()
{
    for (const QSize& size : customerDesktopSizes()) {
        DrawnScreen drawn;
        QVERIFY2(drawn.load(kSignInSource, size), qPrintable(drawn.host.error));
        drawn.signIn(QStringLiteral("player1@example.com"), QStringLiteral("not-the-password"));
        drawn.client.deliverPasswordRejected(kWrongPassword, QStringLiteral("SH-4F7KQ2"));

        QVERIFY(drawn.sees(kWrongPassword));
        QVERIFY(drawn.sees(QStringLiteral("SH-4F7KQ2")));
        QVERIFY(isShown(drawn.child("refusalLine")));
        QObject* password = drawn.child("passwordField");
        QVERIFY(password->property("text").toString().isEmpty());
        QTRY_VERIFY(password->property("activeFocus").toBool());
        drawn.host.window->grabWindow();
        QTRY_VERIFY(sceneTop(drawn.child("refusalLine")) < sceneTop(drawn.child("identifierField")));
    }
}

void TstUiAccount::aDisabledAccountCanWriteToUs()
{
    DrawnScreen drawn;
    QVERIFY2(drawn.load(kSignInSource, customerDesktopSizes().first()), qPrintable(drawn.host.error));
    drawn.signIn(QStringLiteral("player1@example.com"), QStringLiteral("a good password"));
    drawn.client.setSignInRefusalCode(QStringLiteral("account_disabled"));
    drawn.client.deliverPasswordRejected(QStringLiteral("That account is disabled."),
                                         QStringLiteral("SH-5M8NP3"));

    QVERIFY(drawn.sees(QStringLiteral("This account is disabled, so contact RentaPC support.")));
    QObject* link = drawn.child("supportLink");
    QVERIFY(link);
    QVERIFY(isShown(link));
    QCOMPARE(link->property("text").toString(), QStringLiteral("Contact support"));
    QVERIFY(QMetaObject::invokeMethod(link, "clicked"));
    QCOMPARE(drawn.client.supportOpens(), 1);
    QVERIFY(drawn.client.opened().isEmpty());
}

void TstUiAccount::signInOpensTermsAndPrivacy()
{
    SignInFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));
    fx.click("termsLink");
    fx.click("privacyLink");
    QCOMPARE(fx.client.opened(), (QStringList{ QStringLiteral("terms"), QStringLiteral("privacy") }));
}

// The states of the drawing, saved as pictures when SEATHUB_LOOK_DIR is set. Each state is also checked
// for its own sentence, so the test means something without the pictures.
void TstUiAccount::theSignInStatesAreDrawnForThePictures()
{
    const bool pictures = !qEnvironmentVariable("SEATHUB_LOOK_DIR").isEmpty();
    // The wall may draw in these pictures where the machine has a graphics card for it.
    seathub::TvWallItem::setUnavailableForTests(!pictures);
    const auto restore = qScopeGuard([] { seathub::TvWallItem::setUnavailableForTests(true); });
    bool wallExpected = pictures;

    struct State
    {
        const char* name;
        QString sentence;
        std::function<void(DrawnScreen&)> reach;
    };
    const QString email = QStringLiteral("player1@example.com");
    const QString secret = QStringLiteral("a good password");
    const auto refuse = [&](DrawnScreen& drawn, const QString& sentence, bool noAccount) {
        drawn.signIn(email, secret);
        drawn.client.deliverPasswordRejected(sentence, QStringLiteral("SH-3K2XQ1"), noAccount);
    };
    const QString noAccount = QStringLiteral("No account uses that email or phone.");
    const QString offline = QStringLiteral("We couldn't reach RentaPC. Try again in a moment.");

    const QList<State> states = {
        { "s2-empty", QStringLiteral("New to RentaPC?"), [](DrawnScreen&) {} },
        { "s2-phone", QStringLiteral("JO"),
          [](DrawnScreen& drawn) {
              drawn.child("identifierField")->setProperty("text", QStringLiteral("0790000000"));
          } },
        { "s2-sending", QStringLiteral("Signing in…"),
          [&](DrawnScreen& drawn) { drawn.signIn(email, secret); } },
        { "s2-id-empty", QStringLiteral("Enter your email or phone number."),
          [&](DrawnScreen& drawn) { drawn.signIn(QString(), secret); } },
        { "s2-pw-empty", QStringLiteral("Enter your password."),
          [&](DrawnScreen& drawn) { drawn.signIn(email, QString()); } },
        { "s2-no-account", noAccount, [&](DrawnScreen& drawn) { refuse(drawn, noAccount, true); } },
        { "s2-wrong-pw", kWrongPassword,
          [&](DrawnScreen& drawn) { refuse(drawn, kWrongPassword, false); } },
        { "s2-disabled", QStringLiteral("This account is disabled, so contact RentaPC support."),
          [&](DrawnScreen& drawn) {
              drawn.client.setSignInRefusalCode(QStringLiteral("account_disabled"));
              refuse(drawn, QStringLiteral("That account is disabled."), false);
          } },
        { "s2-refused", offline, [&](DrawnScreen& drawn) { refuse(drawn, offline, false); } },
    };

    for (const QSize& size : customerDesktopSizes()) {
        {
            DrawnScreen splash;
            QVERIFY2(splash.load(kSplashSource, size), qPrintable(splash.host.error));
            savePicture(splash.host.window, QStringLiteral("s1-loading"));
        }
        for (const State& state : states) {
            DrawnScreen drawn;
            QVERIFY2(drawn.load(kSignInSource, size), qPrintable(drawn.host.error));
            state.reach(drawn);
            QVERIFY2(drawn.sees(state.sentence), state.name);
            // The wall opens on its own thread: give it a moment, and stop waiting for the rest of the
            // pictures once it has not come.
            if (wallExpected) {
                QObject* panel = drawn.child("tvWallPanel");
                QVERIFY(panel);
                wallExpected = QTest::qWaitFor([panel] { return panel->property("wallShown").toBool(); },
                                               3000);
                if (wallExpected) {
                    QTest::qWait(1500);
                }
            }
            savePicture(drawn.host.window, QString::fromLatin1(state.name));
            QVERIFY2(!QTest::currentTestFailed(), state.name);
        }
    }
}

const QByteArray kWaitingSource =
    QByteArrayLiteral("WaitingScreen { objectName: 'screenUnderTest'; anchors.fill: parent; client: fake }");
const QByteArray kBlockedSource =
    QByteArrayLiteral("BlockedScreen { objectName: 'screenUnderTest'; anchors.fill: parent; client: fake }");
const QString kDiscordAddress = QStringLiteral("https://discord.gg/example");
const QString kCallNumber = QStringLiteral("+962 7 0000 0000");
const QString kLongReason =
    QStringLiteral("This account shared its sign-in with other people.\n").repeated(12);

QVariantMap readyContact(const QString& discord = kDiscordAddress, const QString& number = kCallNumber)
{
    return { { QStringLiteral("status"), QStringLiteral("ready") },
             { QStringLiteral("discord_url"), discord },
             { QStringLiteral("call_number"), number } };
}

QVariantMap contactState(const QString& status)
{
    return { { QStringLiteral("status"), status } };
}

void giveAccount(FakeShellClient& client)
{
    client.setAccount(QStringLiteral("player1"), QStringLiteral("player1@example.com"),
                      QStringLiteral("+962 79 000 0000"), true);
}

qreal sceneLeft(QObject* object)
{
    auto* item = qobject_cast<QQuickItem*>(object);
    return item ? item->mapToScene(QPointF(0, 0)).x() : 0;
}

qreal widthOf(QObject* object) { return object->property("width").toReal(); }
qreal heightOf(QObject* object) { return object->property("height").toReal(); }

// Each named part stands at its y of the drawing (window coordinates, title bar included).
void expectPlaces(DrawnScreen& drawn, const QList<QPair<const char*, int>>& places, const QString& where)
{
    drawn.host.window->grabWindow();
    for (const auto& place : places) {
        QObject* part = drawn.child(place.first);
        QVERIFY2(part, qPrintable(where + QStringLiteral(": no ") + QLatin1String(place.first)));
        QVERIFY2(qAbs(sceneTop(part) - place.second) <= 1.0,
                 qPrintable(where + QStringLiteral(": %1 stands at %2, drawn at %3")
                                        .arg(QLatin1String(place.first))
                                        .arg(sceneTop(part))
                                        .arg(place.second)));
    }
}

void TstUiAccount::theWaitingScreenKeepsItsPlaces()
{
    for (const QSize& size : customerDesktopSizes()) {
        const bool tall = size.height() == 720;
        const QList<QPair<const char*, int>> places = {
            { "waitingTitle", tall ? 160 : 120 },      { "waitingMessage", tall ? 252 : 212 },
            { "waitingDetails", tall ? 320 : 280 },    { "waitingRow", tall ? 460 : 420 },
            { "waitingStatusLine", tall ? 514 : 474 }, { "waitingSignOut", tall ? 572 : 532 },
        };

        DrawnScreen drawn;
        giveAccount(drawn.client);
        drawn.client.setContact(readyContact());
        QVERIFY2(drawn.load(kWaitingSource, size), qPrintable(drawn.host.error));
        QCOMPARE(drawn.client.callCount(QStringLiteral("loadContact")), 1);
        QVERIFY(drawn.sees(QStringLiteral("Your account is waiting for activation")));
        QVERIFY(drawn.sees(QStringLiteral("player1")));
        QVERIFY(drawn.sees(QStringLiteral("+962 79 000 0000")));
        QVERIFY(drawn.sees(QStringLiteral("Call +962 7 0000 0000")));

        expectPlaces(drawn, places, sizeLabel(size) + QStringLiteral(" normal"));
        if (QTest::currentTestFailed())
            return;
        QCOMPARE(heightOf(drawn.child("waitingTitle")), 68.0);
        QCOMPARE(widthOf(drawn.child("waitingMessage")), 360.0);
        QCOMPARE(sceneLeft(drawn.child("waitingMessage")), 48.0);
        QCOMPARE(heightOf(drawn.child("waitingDetails")), 122.0);

        // The tab order, from the one strong button.
        auto* stop = qobject_cast<QQuickItem*>(drawn.child("waitingMessage"));
        for (const char* next : { "waitingDiscord", "waitingCopyNumber", "waitingSignOut" }) {
            QVERIFY(stop);
            stop = stop->nextItemInFocusChain(true);
            QCOMPARE(static_cast<QObject*>(stop), drawn.child(next));
        }

        drawn.client.setContact(contactState(QStringLiteral("error")));
        expectPlaces(drawn, places, sizeLabel(size) + QStringLiteral(" contact failed"));
        drawn.client.setLiveUpdatesPaused(true);
        expectPlaces(drawn, places, sizeLabel(size) + QStringLiteral(" live lost"));
        if (QTest::currentTestFailed())
            return;
    }
}

void TstUiAccount::lineFiveShowsTheLowestMessage()
{
    const QString failed = QStringLiteral("We couldn't load the contact details. Try again in a moment.");
    const QString normal = QStringLiteral("This page opens by itself when your account is active.");
    DrawnScreen drawn;
    giveAccount(drawn.client);
    QVERIFY2(drawn.load(kWaitingSource, QSize(1100, 720)), qPrintable(drawn.host.error));
    QVERIFY(drawn.sees(normal));

    drawn.client.setContact(contactState(QStringLiteral("error")));
    QTRY_VERIFY(drawn.sees(failed));
    QVERIFY(!drawn.sees(normal));

    drawn.client.setLiveUpdatesPaused(true);
    QTRY_VERIFY(drawn.sees(QStringLiteral("Reconnecting to RentaPC")));
    QVERIFY(!drawn.sees(failed));
    QObject* tryNow = drawn.child("waitingTryNow");
    QVERIFY(tryNow);
    QVERIFY(isShown(tryNow));
    QVERIFY(QMetaObject::invokeMethod(tryNow, "clicked"));
    QCOMPARE(drawn.client.retryNows(), 1);
}

void TstUiAccount::aMissingContactLeavesTheRow()
{
    DrawnScreen drawn;
    giveAccount(drawn.client);
    drawn.client.setContact(readyContact(QString()));
    QVERIFY2(drawn.load(kWaitingSource, QSize(1100, 720)), qPrintable(drawn.host.error));
    drawn.host.window->grabWindow();
    QObject* discord = drawn.child("waitingDiscord");
    QObject* call = drawn.child("waitingCall");
    QObject* copy = drawn.child("waitingCopyNumber");
    QVERIFY(discord && call && copy);
    QVERIFY(!isShown(discord));
    QVERIFY(isShown(call));
    QVERIFY(isShown(copy));
    // Still centred on the column, which runs from 48 to 408.
    QTRY_VERIFY(qAbs((sceneLeft(call) + sceneLeft(copy) + widthOf(copy)) / 2 - 228) <= 1.0);

    drawn.client.setContact(readyContact(kDiscordAddress, QString()));
    QTRY_VERIFY(isShown(discord));
    QVERIFY(!isShown(call));
    QVERIFY(!isShown(copy));

    drawn.client.setContact(readyContact(QString(), QString()));
    QTRY_VERIFY(!isShown(discord));
    QVERIFY(!isShown(call));
    expectPlaces(drawn, { { "waitingRow", 460 }, { "waitingSignOut", 572 } },
                 QStringLiteral("empty row"));
    if (QTest::currentTestFailed())
        return;
    QCOMPARE(heightOf(drawn.child("waitingRow")), 36.0);
}

void TstUiAccount::theNumberIsCopied()
{
    DrawnScreen drawn;
    giveAccount(drawn.client);
    drawn.client.setContact(readyContact());
    QVERIFY2(drawn.load(kWaitingSource, QSize(1100, 720)), qPrintable(drawn.host.error));
    drawn.host.window->grabWindow();
    QObject* copy = drawn.child("waitingCopyNumber");
    QVERIFY(copy);
    QCOMPARE(copy->property("text").toString(), QStringLiteral("Copy number"));
    const qreal width = widthOf(copy);

    QVERIFY(QMetaObject::invokeMethod(copy, "clicked"));
    QCOMPARE(drawn.client.copied(), QStringList{ kCallNumber });
    QCOMPARE(copy->property("text").toString(), QStringLiteral("Copied"));
    drawn.host.window->grabWindow();
    QCOMPARE(widthOf(copy), width);
    QTRY_COMPARE_WITH_TIMEOUT(copy->property("text").toString(), QStringLiteral("Copy number"), 4000);
}

void TstUiAccount::withoutContactDetailsWhatsAppStillOpens()
{
    DrawnScreen drawn;
    giveAccount(drawn.client);
    QVERIFY2(drawn.load(kWaitingSource, QSize(1100, 720)), qPrintable(drawn.host.error));
    QObject* message = drawn.child("waitingMessage");
    QVERIFY(message);
    // The address is not known yet: off, and the focus asked for now arrives when it is on.
    QVERIFY(!message->property("enabled").toBool());
    QVERIFY(QMetaObject::invokeMethod(drawn.screen, "focusPrimaryAction"));

    drawn.client.setContact(contactState(QStringLiteral("error")));
    QTRY_VERIFY(message->property("enabled").toBool());
    QTRY_VERIFY(message->property("activeFocus").toBool());
    QVERIFY(QMetaObject::invokeMethod(message, "clicked"));
    QCOMPARE(drawn.client.activationOpens(), 1);

    QObject* retry = drawn.child("waitingContactRetry");
    QVERIFY(retry);
    QVERIFY(isShown(retry));
    QCOMPARE(retry->property("text").toString(), QStringLiteral("Try again"));
    QVERIFY(QMetaObject::invokeMethod(retry, "clicked"));
    QCOMPARE(drawn.client.callCount(QStringLiteral("loadContact")), 2);
}

void TstUiAccount::aReadAgainKeepsTheWaitingScreen()
{
    const QString title = QStringLiteral("Your account is waiting for activation");
    {
        DrawnScreen drawn;
        giveAccount(drawn.client);
        QVERIFY2(drawn.load(kWaitingSource, QSize(1100, 720)), qPrintable(drawn.host.error));
        QVERIFY(drawn.sees(title));
        drawn.client.setAccountState(QStringLiteral("loading"));
        QTest::qWait(400);
        QVERIFY(drawn.sees(title));
        QVERIFY(drawn.sees(QStringLiteral("player1")));
        QVERIFY(!isShown(drawn.child("waitingSkeleton")));
    }
    // No username yet: blank for 300 ms, then the shimmer bars.
    DrawnScreen drawn;
    QVERIFY2(drawn.load(kWaitingSource, QSize(1100, 720)), qPrintable(drawn.host.error));
    QVERIFY(!drawn.sees(title));
    QObject* skeleton = drawn.child("waitingSkeleton");
    QVERIFY(skeleton);
    QTRY_VERIFY(isShown(skeleton));
    QCOMPARE(accessibleName(skeleton), QStringLiteral("Checking your account"));
    QVERIFY(!drawn.sees(title));
}

void TstUiAccount::theBlockedScreenUsesTheSamePlaces()
{
    for (const QSize& size : customerDesktopSizes()) {
        const int up = size.height() == 720 ? 0 : 40;
        {
            DrawnScreen drawn;
            drawn.client.setBlocked(kLongReason, QStringLiteral("SH-7D3MKE"));
            QVERIFY2(drawn.load(kBlockedSource, size), qPrintable(drawn.host.error));
            expectPlaces(drawn,
                         { { "blockedSupport", 252 - up },
                           { "blockedDetails", 320 - up },
                           { "blockedRow", 460 - up },
                           { "blockedStatusLine", 514 - up },
                           { "blockedOtherAccount", 572 - up } },
                         sizeLabel(size));
            if (QTest::currentTestFailed())
                return;
            // One line, at the bottom of the title's 68.
            QObject* title = drawn.child("blockedTitle");
            QVERIFY(title);
            QVERIFY(qAbs(sceneTop(title) + heightOf(title) - (228 - up)) <= 1.0);
            QCOMPARE(heightOf(drawn.child("blockedDetails")), 122.0);
            QObject* scroll = drawn.child("blockedReasonScroll");
            QVERIFY(scroll);
            QVERIFY(heightOf(scroll) <= 122.0);
            QVERIFY(scroll->property("contentHeight").toReal() > heightOf(scroll));
            QVERIFY(drawn.sees(QStringLiteral("Reason")));
            QVERIFY(drawn.sees(QStringLiteral("SH-7D3MKE")));

            QVERIFY(QMetaObject::invokeMethod(drawn.screen, "focusPrimaryAction"));
            QTRY_VERIFY(drawn.child("blockedSupport")->property("activeFocus").toBool());
        }
        {
            DrawnScreen drawn;
            drawn.client.setBlocked(QStringLiteral("<b>x</b>"), QString());
            QVERIFY2(drawn.load(kBlockedSource, size), qPrintable(drawn.host.error));
            QVERIFY(drawn.sees(QStringLiteral("<b>x</b>")));
            QVERIFY(!isShown(drawn.child("blockedReference")));
        }
        DrawnScreen drawn;
        drawn.client.setBlocked(QString(), QString());
        QVERIFY2(drawn.load(kBlockedSource, size), qPrintable(drawn.host.error));
        QVERIFY(!isShown(drawn.child("blockedDetails")));
        expectPlaces(drawn,
                     { { "blockedSupport", 252 - up },
                       { "blockedRow", 320 - up },
                       { "blockedStatusLine", 374 - up },
                       { "blockedOtherAccount", 432 - up } },
                     sizeLabel(size) + QStringLiteral(" no reason"));
        if (QTest::currentTestFailed())
            return;
    }
}

void TstUiAccount::theAccountStatesAreDrawnForThePictures()
{
    struct State
    {
        const char* name;
        QByteArray source;
        std::function<void(FakeShellClient&)> give;
    };
    const auto waiting = [](const QVariantMap& contact) {
        return [contact](FakeShellClient& client) {
            giveAccount(client);
            client.setContact(contact);
        };
    };
    const QList<State> states = {
        { "s4-good", kWaitingSource, waiting(readyContact()) },
        { "s4-loading", kWaitingSource, [](FakeShellClient&) {} },
        { "s4-contact-loading", kWaitingSource, waiting(contactState(QStringLiteral("loading"))) },
        { "s4-norows", kWaitingSource, waiting(readyContact(QString(), QString())) },
        { "s4-nocontact", kWaitingSource, waiting(contactState(QStringLiteral("error"))) },
        { "s4-live", kWaitingSource,
          [](FakeShellClient& client) {
              giveAccount(client);
              client.setContact(readyContact());
              client.setLiveUpdatesPaused(true);
          } },
        { "s5-reason", kBlockedSource,
          [](FakeShellClient& client) {
              client.setBlocked(QStringLiteral("This account shared its sign-in with other people."),
                                QStringLiteral("SH-7D3MKE"));
          } },
        { "s5-noreason", kBlockedSource,
          [](FakeShellClient& client) { client.setBlocked(QString(), QString()); } },
    };

    for (const QSize& size : customerDesktopSizes()) {
        for (const State& state : states) {
            DrawnScreen drawn;
            state.give(drawn.client);
            QVERIFY2(drawn.load(state.source, size), qPrintable(drawn.host.error));
            // Past the 300 ms a skeleton waits.
            QTest::qWait(400);
            savePicture(drawn.host.window, QString::fromLatin1(state.name));
            QVERIFY2(!QTest::currentTestFailed(), state.name);
        }
    }
}

QTEST_MAIN(TstUiAccount)

#include "tst_ui_account.moc"
