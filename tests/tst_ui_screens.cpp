/*****************************************************************************
 * SeatHub fork - QML shell tests (audit F1/F2/F4/E9/E10, Plan 03-04's technique).
 *
 * QML has no compiler here: a syntax error, a missing property or a binding that
 * throws is invisible to the C++ build and only shows up when the client starts.
 * This suite loads every screen in `app/gui` that the SeatHub shell uses, and then
 * asserts the states the UI audit found missing actually render:
 *
 *   1. every shell screen instantiates (a QML error fails the test)
 *   2. `Metrics` really parses the generated tokens (F15)
 *   3. Home renders each of its four states and the end-reason sentence (F1, E10)
 *   4. Sign in shows a rejected phone number's error and the resend countdown (F2, F6)
 *   5. the forced-update modal keeps `Update` tabbable and has no dismissal path (F4)
 *   6. the settings dropdown elides long option names in its popup too (E9)
 *   7. the disabled action label stays legible (F5)
 *
 * What this suite cannot do: it cannot take a screenshot, cannot see a pixel, and
 * cannot put a real window on a screen. Loading and property inspection are the whole
 * of the evidence, and any claim about how the UI *looks* is out of scope here.
 *****************************************************************************/

#include "ui_fixture.h"

using namespace UiFixture;

class TstUiScreens : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void metricsAreParsedFromTheGeneratedTokens();
    void everyShellScreenLoads();
    void sessionSegueKeepsTheLauncherOnAReconnectUntilThePictureReturns();
    void theClientRaisesNoNotificationOfAnyKind();
    void appHeaderCarriesTheWordmarkTheBalanceAndTheMenuInThatOrder();
    void theShellGivesEverySignedInViewTheHeaderAndNeitherSignInNorTheSplash();
    void balancePillDrawsEachOfItsStates();
    void balancePillChangesColourExactlyAtTheSpecsThresholds();
    void theBalancePillShowsTheLiveUpdatesIndicatorWhilePaused();
    void theBalancePillPulsesOnALiveChange();
    void theSignedOutNoticeShowsOverWhicheverScreenIsCurrent();
    void theMainWindowHostsTheSignedOutNotice();
    void everyDeliberateExitAsksTheOneEndQuestion();
    void menuHasItsThreeItemsAndTopUpAsksTheFacadeForTheWebsite();
    void menuPopupIsWideEnoughToShowItsThreeItems();
    void menuOpensOnSpaceMovesWithArrowsAndEscapeReturnsFocusToTheTrigger();
    void theShellRoutesTheRestoreStateToTheSplashNotToSignIn();
    void theShellShowsTheMenuViewOverConnectingAndErrorAndHomeShowsTheWaitingPlay();
    void noSeatHubScreenBuildsAWebsiteAddressItself();
    void forcedUpdateModalKeepsUpdateTabbableAndUndismissable();
    void updateWindowShowsTheFrozenVariantsInARealWindow();
    void disabledActionLabelStaysLegible();
    void agentConfigPanelMasksTheTokenAndNeverRendersIt();
    void theWindowSequenceRestoresOnlyAfterTheEngineIsDone();
    void theWindowComesBackAtTheSizeAndStateTheCustomerLeft();
    void noScreenRendersAnInternalStateOrEndReasonKey();
    void everyCustomerScreenHasSpecStates();

private:
    // The per-screen halves of the spec-states test, each run at both desktop sizes. A QVERIFY
    // inside one returns from it only, so the slot checks `currentTestFailed()` after each.
    void checkHeaderAt(const QSize& size);
};

void TstUiScreens::initTestCase()
{
    QVERIFY2(!guiDir().isEmpty(), "app/gui could not be located from the test binary");
}

void TstUiScreens::metricsAreParsedFromTheGeneratedTokens()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // Read the singleton values the way QML does, so this asserts the parsed numbers and
    // not the token strings they come from (audit F15: Metrics must derive, not duplicate).
    QQmlComponent probe(&engine);
    probe.setData(QByteArrayLiteral(
                      "import QtQml\n"
                      "import SeatHub.Tokens 1.0\n"
                      "QtObject {\n"
                      "    property int s5: Metrics.s5\n"
                      "    property int radiusLg: Metrics.radiusLg\n"
                      "    property int fontSm: Metrics.fontSm\n"
                      "    property int fontH1: Metrics.fontH1\n"
                      "    property int fontCaption: Metrics.fontCaption\n"
                      "    property int motionFast: Metrics.motionFast\n"
                      "    property int motionPage: Metrics.motionPage\n"
                      "    property int touchTarget: Metrics.touchTarget\n"
                      "    property int pointerTarget: Metrics.pointerTarget\n"
                      "    property int captionFromRem: Metrics.tokenRem(Tokens.scaleCaptionSize)\n"
                      "    property int spacingFromPx: Metrics.tokenPx(Tokens.step6)\n"
                      "}\n"),
                  QUrl(QStringLiteral("qrc:/tst_metrics_probe.qml")));
    QScopedPointer<QObject> values(probe.create());
    QVERIFY2(values, qPrintable(probe.errorString()));

    QCOMPARE(values->property("s5").toInt(), 20);              // 20px step
    QCOMPARE(values->property("radiusLg").toInt(), 20);        // 20px radius
    QCOMPARE(values->property("fontSm").toInt(), 14);          // 0.875rem
    QCOMPARE(values->property("fontH1").toInt(), 32);          // 2rem
    QCOMPARE(values->property("fontCaption").toInt(), 13);     // 0.8125rem
    QCOMPARE(values->property("motionFast").toInt(), 120);     // 120ms
    QCOMPARE(values->property("motionPage").toInt(), 420);     // 420ms
    QCOMPARE(values->property("touchTarget").toInt(), 44);     // ui.md §9
    QCOMPARE(values->property("pointerTarget").toInt(), 40);
    QCOMPARE(values->property("captionFromRem").toInt(), 13);  // rem conversion is real
    QCOMPARE(values->property("spacingFromPx").toInt(), 24);
}

void TstUiScreens::everyShellScreenLoads()
{
    // Every screen the shell can put on screen, plus the two components this pass added.
    // `main.qml` is excluded: it instantiates the real SeatHubClient type, which only the
    // application registers. The resource checker below covers it instead.
    const QStringList screens = {
        QStringLiteral("Tokens.qml"),        QStringLiteral("Metrics.qml"),
        QStringLiteral("SignInScreen.qml"),  QStringLiteral("HomeScreen.qml"),
        QStringLiteral("ErrorScreen.qml"),   QStringLiteral("SettingsPage.qml"),
        QStringLiteral("SessionSegue.qml"),  QStringLiteral("ForcedUpdateModal.qml"),
        QStringLiteral("SeatHubOTPField.qml"), QStringLiteral("SeatHubButton.qml"),
        QStringLiteral("SeatHubStepper.qml"), QStringLiteral("SeatHubToggle.qml"),
        QStringLiteral("SeatHubSelect.qml"), QStringLiteral("SeatHubNumberField.qml"),
                              QStringLiteral("SeatHubReadOnlyRow.qml"),
                              QStringLiteral("AgentConfigPanel.qml"),
                              QStringLiteral("BalancePill.qml"),
                              QStringLiteral("SignedOutNotice.qml"),
                              QStringLiteral("AppHeader.qml"),
                              QStringLiteral("SeatHubMenu.qml"),
                              QStringLiteral("RestoreSplash.qml"),
                              QStringLiteral("ConnectingScreen.qml"),
                              QStringLiteral("ReconnectingScreen.qml"),
                              QStringLiteral("SeatHubIdentifierField.qml"),
                              QStringLiteral("SeatHubCountryPicker.qml"),
    };

    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    FakeUpdates updates;
    FakeBridge bridge;

    for (const QString& screen : screens) {
        QString error;
        QScopedPointer<QObject> root(instantiate(&engine, screen, &error));
        QVERIFY2(root, qPrintable(screen + QStringLiteral(": ") + error));

        // The shell screens take their facade through a property; give them one so their
        // bindings and handlers come up in the state production uses.
        if (root->metaObject()->indexOfProperty("client") >= 0) {
            root->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client)));
        }
        if (root->metaObject()->indexOfProperty("updates") >= 0) {
            root->setProperty("updates", QVariant::fromValue(static_cast<QObject*>(&updates)));
        }
        if (root->metaObject()->indexOfProperty("bridge") >= 0) {
            root->setProperty("bridge", QVariant::fromValue(static_cast<QObject*>(&bridge)));
        }
    }

    // And the resources: every QML file the app compiles in must exist on disk under the
    // path `app/qml.qrc` names, so a rename cannot leave the binary without a screen.
    const QString qrcPath = QDir(guiDir()).filePath(QStringLiteral("../qml.qrc"));
    QFile qrc(qrcPath);
    QVERIFY2(qrc.open(QIODevice::ReadOnly | QIODevice::Text), qPrintable(qrcPath));
    const QString qrcText = QString::fromUtf8(qrc.readAll());
    for (const QString& screen : screens) {
        QVERIFY2(qrcText.contains(QStringLiteral("gui/") + screen),
                 qPrintable(screen + QStringLiteral(" is not listed in app/qml.qrc")));
        QVERIFY2(QFile::exists(guiDir() + QLatin1Char('/') + screen),
                 qPrintable(screen + QStringLiteral(" is not on disk")));
    }

    // The retired language switcher must not be compiled in (ADR-0043, audit F18).
    QVERIFY2(!qrcText.contains(QStringLiteral("gui/SettingsView.qml")),
             "the retired 27-locale language switcher must not be in the resource");
}

void TstUiScreens::sessionSegueKeepsTheLauncherOnAReconnectUntilThePictureReturns()
{
    // CR-03 / second review: the real SessionSegue does not hide the launcher on the replacement
    // engine's early connectionStarted while the facade is still `reconnecting`; it hides only
    // when picture evidence moves the facade to `streaming`, and restores on readyForDeletion.
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    QQmlComponent component(&engine,
                            QUrl::fromLocalFile(guiDir() + QStringLiteral("/SessionSegue.qml")));
    QScopedPointer<QObject> segue(component.create());
    QVERIFY2(segue, qPrintable(component.errorString()));

    FakeShellClient client;
    client.setAppState(QStringLiteral("reconnecting"));
    QQuickWindow window;
    window.resize(960, 640);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    segue->setProperty("window", QVariant::fromValue<QObject*>(&window));
    segue->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client)));

    QVERIFY(QMetaObject::invokeMethod(segue.data(), "connectionStarted"));
    QVERIFY2(window.isVisible(), "a replacement start must keep the reconnecting shell visible");
    client.setAppState(QStringLiteral("streaming"));
    QTRY_VERIFY_WITH_TIMEOUT(!window.isVisible(), 5000);
    QVERIFY(QMetaObject::invokeMethod(segue.data(), "sessionReadyForDeletion"));
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 5000);
}

void TstUiScreens::appHeaderCarriesTheWordmarkTheBalanceAndTheMenuInThatOrder()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    client.setBalance(135, QStringLiteral("2 h 15 min"), false);

    QString error;
    QScopedPointer<QObject> header(instantiate(&engine, QStringLiteral("AppHeader.qml"), &error));
    QVERIFY2(header, qPrintable(error));
    QVERIFY(header->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    // A 64px row (`s16`), the design contract's height. Its width comes from the window in the app;
    // here it is given one so the right-hand items have somewhere to anchor.
    QCOMPARE(header->property("height").toInt(), 64);
    QVERIFY(header->setProperty("width", 960));

    // The balance element is in it and shows the facade's own text: the client draws it and does no
    // arithmetic (CUST-06).
    QObject* pill = header->findChild<QObject*>(QStringLiteral("balancePill"));
    QVERIFY2(pill, "the header must carry the balance element");
    QVERIFY(findVisibleTextItem(pill, QStringLiteral("2 h 15 min")));

    // And it follows the facade: a new balance is drawn without a reload.
    client.setBalance(45, QStringLiteral("45 min"), false);
    QVERIFY(findVisibleTextItem(pill, QStringLiteral("45 min")));
    QVERIFY(!findVisibleTextItem(pill, QStringLiteral("2 h 15 min")));

    // The menu is in it, and the balance is not a control: nothing about the pill takes focus or a
    // click, so the customer's eye stays on Play (values).
    QObject* menu = header->findChild<QObject*>(QStringLiteral("seatHubMenu"));
    QVERIFY2(menu, "the header must carry the menu");
    QVERIFY2(!pill->property("activeFocusOnTab").toBool(), "the balance element is not focusable");
    for (QObject* item : pill->findChildren<QObject*>()) {
        QVERIFY2(!item->inherits("QQuickButton"), "the balance element is data, not a button");
        QVERIFY2(!item->inherits("QQuickMouseArea"), "the balance element takes no clicks");
    }

    // Wordmark, then balance, then menu, left to right, each measured in the header's own
    // coordinates.
    QObject* wordmark = findVisibleTextItem(header.data(), QStringLiteral("RentaPC"));
    QVERIFY2(wordmark, "the header must carry the wordmark");
    auto xIn = [&](QObject* object) {
        double x = 0;
        for (QQuickItem* item = qobject_cast<QQuickItem*>(object);
             item && item != static_cast<QQuickItem*>(header.data()); item = item->parentItem()) {
            x += item->x();
        }
        return x;
    };
    QVERIFY2(xIn(wordmark) < xIn(pill), "the wordmark is on the left of the balance");
    QVERIFY2(xIn(pill) < xIn(menu), "the balance comes before the menu button");
}

void TstUiScreens::theShellGivesEverySignedInViewTheHeaderAndNeitherSignInNorTheSplash()
{
    // `main.qml` instantiates the real SeatHubClient, which only the application registers, so it
    // cannot be loaded here (05-02 deviation 2 set this technique). What can be tested for real is
    // the rule itself: `showsHeader()` is lifted out of the source and evaluated for every state
    // the facade can be in, and the wiring around it is read as source.
    QFile file(guiDir() + QStringLiteral("/main.qml"));
    QVERIFY2(file.open(QIODevice::ReadOnly), "main.qml must be readable");
    const QString source = QString::fromUtf8(file.readAll());

    const QRegularExpression fn(
        QStringLiteral("(function showsHeader\\(state, signedIn\\) \\{.*?\\n    \\})"),
        QRegularExpression::DotMatchesEverythingOption);
    const QRegularExpressionMatch match = fn.match(source);
    QVERIFY2(match.hasMatch(), "main.qml must define showsHeader(state, signedIn)");

    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    QQmlComponent probe(&engine);
    probe.setData((QStringLiteral("import QtQml\nQtObject {\n") + match.captured(1)
                   + QStringLiteral("\n}\n")).toUtf8(),
                  QUrl(QStringLiteral("qrc:/tst_header_rule.qml")));
    QScopedPointer<QObject> rule(probe.create());
    QVERIFY2(rule, qPrintable(probe.errorString()));

    auto shows = [&](const QString& state, bool signedIn) {
        QVariant answer;
        QMetaObject::invokeMethod(rule.data(), "showsHeader", Q_RETURN_ARG(QVariant, answer),
                                  Q_ARG(QVariant, state), Q_ARG(QVariant, signedIn));
        return answer.toBool();
    };

    // Every signed-in view has it: Home (and Settings, which is a view inside home), Connecting,
    // and the error view.
    for (const QString& state : { QStringLiteral("home"), QStringLiteral("connecting"),
                                  QStringLiteral("reconnecting"), QStringLiteral("streaming"),
                                  QStringLiteral("error") }) {
        QVERIFY2(shows(state, true), qPrintable(state + QStringLiteral(" must carry the header")));
    }

    // Sign-in and the restore splash never do, and nothing does before a customer is signed in.
    QVERIFY(!shows(QStringLiteral("signed_out"), false));
    QVERIFY(!shows(QStringLiteral("signed_out"), true));
    QVERIFY(!shows(QStringLiteral("restoring"), false));
    QVERIFY(!shows(QStringLiteral("restoring"), true));
    QVERIFY(!shows(QStringLiteral("home"), false));
    QVERIFY(!shows(QStringLiteral("reconnecting"), false));
    QVERIFY(!shows(QStringLiteral("error"), false));
    QVERIFY2(!shows(QStringLiteral("a state nobody named"), true),
             "an unnamed state must not grow a header by accident");

    // The wiring: one header, under the forced-update modal, with the loader laid out below it, and
    // none of the screens carrying a copy of their own.
    QCOMPARE(source.count(QStringLiteral("AppHeader {")), 1);
    QVERIFY(source.contains(QStringLiteral("client: seatHub")));
    QVERIFY(source.contains(
        QStringLiteral("visible: window.showsHeader(seatHub.appState, seatHub.signedIn)")));
    QVERIFY2(source.contains(QStringLiteral("anchors.top: appHeader.visible ? appHeader.bottom")),
             "the view loader must sit below the header, not behind it");
    QVERIFY2(source.indexOf(QStringLiteral("AppHeader {"))
                 < source.indexOf(QStringLiteral("ForcedUpdateModal {")),
             "the forced-update modal must still cover the header");

    for (const QString& name : { QStringLiteral("HomeScreen.qml"), QStringLiteral("SettingsPage.qml"),
                                 QStringLiteral("ErrorScreen.qml"), QStringLiteral("SignInScreen.qml"),
                                 QStringLiteral("RestoreSplash.qml"),
                                 QStringLiteral("ForcedUpdateModal.qml") }) {
        QVERIFY2(!readSource(guiDir() + QLatin1Char('/') + name)
                       .contains(QRegularExpression(QStringLiteral("AppHeader\s*\{"))),
                 qPrintable(name + QStringLiteral(" must not carry a header of its own")));
    }

    // Compiled in: a control missing from the resource file would not exist at runtime.
    QFile qrc(guiDir() + QStringLiteral("/../qml.qrc"));
    QVERIFY(qrc.open(QIODevice::ReadOnly));
    const QString qrcText = QString::fromUtf8(qrc.readAll());
    for (const QString& name : { QStringLiteral("AppHeader.qml"), QStringLiteral("SeatHubMenu.qml"),
                                 QStringLiteral("BalancePill.qml") }) {
        QVERIFY2(qrcText.contains(QStringLiteral("gui/") + name),
                 qPrintable(name + QStringLiteral(" is not in app/qml.qrc")));
    }
}

void TstUiScreens::balancePillDrawsEachOfItsStates()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> pill(instantiate(&engine, QStringLiteral("BalancePill.qml"), &error));
    QVERIFY2(pill, qPrintable(error));
    QVERIFY(pill->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    // populated: the value in the mono family, `--foreground`, tabular.
    client.setBalance(135, QStringLiteral("2 h 15 min"), false);
    QObject* value = findVisibleTextItem(pill.data(), QStringLiteral("2 h 15 min"));
    QVERIFY2(value, "the populated balance must render");
    QCOMPARE(value->property("font").value<QFont>().family(), QString::fromLatin1(kMonoFamily));
    QCOMPARE(value->property("color").value<QColor>(), QColor(QStringLiteral("#fafafa")));
    QVERIFY(!findVisibleTextItem(pill.data(), QStringLiteral("last known")));
    QVERIFY(!findVisibleTextItem(pill.data(), QStringLiteral("Unavailable")));

    // low (10 minutes or fewer): warn colour, and a glyph so colour is not the only signal.
    client.setBalance(8, QStringLiteral("8 min"), false);
    value = findVisibleTextItem(pill.data(), QStringLiteral("8 min"));
    QVERIFY(value);
    QCOMPARE(value->property("color").value<QColor>(), QColor(QStringLiteral("#f59e0b")));
    QVERIFY2(findVisibleTextItem(pill.data(), QStringLiteral("▲")),
             "a low balance must carry a glyph besides the colour");

    // critical (2 minutes or fewer): destructive colour, and a different glyph.
    client.setBalance(2, QStringLiteral("2 min"), false);
    value = findVisibleTextItem(pill.data(), QStringLiteral("2 min"));
    QVERIFY(value);
    QCOMPARE(value->property("color").value<QColor>(), QColor(QStringLiteral("#ef4444")));
    QVERIFY(findVisibleTextItem(pill.data(), QStringLiteral("◆")));

    // last known: the read failed but an earlier one succeeded. The value stays, muted, and says so.
    client.setBalance(8, QStringLiteral("8 min"), true);
    value = findVisibleTextItem(pill.data(), QStringLiteral("8 min"));
    QVERIFY2(value, "a failed read must not blank the balance");
    QCOMPARE(value->property("color").value<QColor>(), QColor(QStringLiteral("#a3a3a3")));
    QVERIFY2(findVisibleTextItem(pill.data(), QStringLiteral("last known")),
             "a stale balance must be labelled");

    // unavailable: no read has ever succeeded and the last one failed.
    client.setBalance(-1, QString(), true);
    QVERIFY(findVisibleTextItem(pill.data(), QStringLiteral("Unavailable")));
    QVERIFY(!findVisibleTextItem(pill.data(), QStringLiteral("last known")));

    // Never a raw minute count, and never a second formatter: the element draws what the facade
    // gives it, and `duration_text` is the one place minutes become words.
    QFile source(guiDir() + QStringLiteral("/BalancePill.qml"));
    QVERIFY(source.open(QIODevice::ReadOnly));
    const QString text = QString::fromUtf8(source.readAll());
    QVERIFY2(!text.contains(QStringLiteral(" min\"")) && !text.contains(QStringLiteral(" h \"")),
             "the balance element must not format a duration itself");
}

void TstUiScreens::balancePillChangesColourExactlyAtTheSpecsThresholds()
{
    // `screens.md` section 25 and `timing.md`: warn at 10 minutes and under, danger at 2 minutes and
    // under. The thresholds are the spec's, so the boundary values are pinned on both sides.
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> pill(instantiate(&engine, QStringLiteral("BalancePill.qml"), &error));
    QVERIFY2(pill, qPrintable(error));
    QVERIFY(pill->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    struct Case { qint64 minutes; const char* level; };
    const Case cases[] = { { 61, "normal" }, { 11, "normal" }, { 10, "low" },
                           { 3, "low" },     { 2, "critical" }, { 0, "critical" } };
    for (const Case& c : cases) {
        client.setBalance(c.minutes, QStringLiteral("x"), false);
        QCOMPARE(pill->property("level").toString(), QString::fromLatin1(c.level));
    }

    // Colour is never the only signal: the two glyphs differ from each other, and a normal balance has
    // neither.
    client.setBalance(11, QStringLiteral("11 min"), false);
    QVERIFY(!findVisibleTextItem(pill.data(), QStringLiteral("▲")));
    QVERIFY(!findVisibleTextItem(pill.data(), QStringLiteral("◆")));
    client.setBalance(10, QStringLiteral("10 min"), false);
    QVERIFY(findVisibleTextItem(pill.data(), QStringLiteral("▲")));
    QVERIFY(!findVisibleTextItem(pill.data(), QStringLiteral("◆")));
    client.setBalance(2, QStringLiteral("2 min"), false);
    QVERIFY(findVisibleTextItem(pill.data(), QStringLiteral("◆")));
    QVERIFY(!findVisibleTextItem(pill.data(), QStringLiteral("▲")));

    // A stale value is not judged against the thresholds: the read that made it stale may be hours
    // old, and a warning colour on a number that may no longer be true would say something the client
    // does not know.
    client.setBalance(2, QStringLiteral("2 min"), true);
    QCOMPARE(pill->property("level").toString(), QStringLiteral("muted"));

    // Never read and nothing failed yet: the first-read skeleton, with neither a value nor a word.
    client.setBalance(-1, QString(), false);
    QVERIFY(pill->property("loading").toBool());
    QVERIFY(!findVisibleTextItem(pill.data(), QStringLiteral("Unavailable")));
}

void TstUiScreens::theBalancePillShowsTheLiveUpdatesIndicatorWhilePaused()
{
    // D-04, ADR-0067, ui.md §7 "Live-updates indicator".
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> pill(instantiate(&engine, QStringLiteral("BalancePill.qml"), &error));
    QVERIFY2(pill, qPrintable(error));
    QVERIFY(pill->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
    client.setBalance(135, QStringLiteral("2 h 15 min"), false);

    QVERIFY2(!pill->property("paused").toBool(), "hidden by default");
    QVERIFY(!findVisibleTextItem(pill.data(), QStringLiteral("Reconnecting to RentaPC…")));
    QObject* dot = pill->findChild<QObject*>(QStringLiteral("liveUpdatesDot"));
    QVERIFY(dot);
    QVERIFY2(!effectivelyVisible(dot), "the warn dot must be hidden by default too");

    client.setLiveUpdatesPaused(true);
    QVERIFY(pill->property("paused").toBool());
    QVERIFY2(findVisibleTextItem(pill.data(), QStringLiteral("Reconnecting to RentaPC…")),
             "the indicator's own sentence must show while paused");
    QVERIFY2(effectivelyVisible(dot), "a warn dot must show beside it - colour is never alone (§9)");
    QCOMPARE(dot->property("color").value<QColor>(), QColor(QStringLiteral("#f59e0b")));

    client.setLiveUpdatesPaused(false);
    QVERIFY2(!pill->property("paused").toBool(), "gone the moment it is live again");
    QVERIFY(!findVisibleTextItem(pill.data(), QStringLiteral("Reconnecting to RentaPC…")));
    QVERIFY(!effectivelyVisible(dot));
}

void TstUiScreens::theBalancePillPulsesOnALiveChange()
{
    // D-05, ADR-0067: one opacity pulse, never on the first known value, never for an unchanged
    // value, never with animation effects off.
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    client.setAnimationEffects(true);
    QString error;
    QScopedPointer<QObject> pill(instantiate(&engine, QStringLiteral("BalancePill.qml"), &error));
    QVERIFY2(pill, qPrintable(error));
    QVERIFY(pill->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    QObject* pulse = pill->findChild<QObject*>(QStringLiteral("balancePulse"));
    QVERIFY(pulse);

    // The first known value: nothing to compare it against yet.
    client.setBalance(90, QStringLiteral("1 h 30 min"), false);
    QVERIFY2(!pulse->property("running").toBool(), "the first value must never pulse");

    // The same value again, from a second read that answered no differently.
    client.setBalance(90, QStringLiteral("1 h 30 min"), false);
    QVERIFY2(!pulse->property("running").toBool(), "an unchanged value must never pulse");

    // A genuine change: one pulse.
    client.setBalance(75, QStringLiteral("1 h 15 min"), false);
    QVERIFY2(pulse->property("running").toBool(), "a live change must pulse");

    // With animation effects off, a genuine change never pulses.
    pulse->setProperty("running", false);
    client.setAnimationEffects(false);
    client.setBalance(60, QStringLiteral("1 h"), false);
    QVERIFY2(!pulse->property("running").toBool(),
             "animation effects off must suppress the pulse the same way it suppresses every "
             "other reveal in this client");
}

void TstUiScreens::theSignedOutNoticeShowsOverWhicheverScreenIsCurrent()
{
    // D-07, ADR-0067, the owner's design A-87; ui.md §7 "Signed-out notice".
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> notice(
        instantiate(&engine, QStringLiteral("SignedOutNotice.qml"), &error));
    QVERIFY2(notice, qPrintable(error));
    QVERIFY(notice->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    QObject* panel = notice->findChild<QObject*>(QStringLiteral("signedOutPanel"));
    QVERIFY(panel);

    QVERIFY2(!effectivelyVisible(panel), "hidden by default");
    QVERIFY(!findVisibleTextItem(notice.data(), QStringLiteral("You were signed out.")));

    client.setSignedOutNotice(true);
    QVERIFY(effectivelyVisible(panel));
    QVERIFY2(findVisibleTextItem(notice.data(), QStringLiteral("You were signed out.")),
             "copy.md's own sentence, verbatim");

    // Never dismissible, never blocking: no button, no MouseArea anywhere in the tree.
    for (QObject* item : notice->findChildren<QObject*>()) {
        QVERIFY2(!item->inherits("QQuickButton"), "the notice has no dismiss control");
        QVERIFY2(!item->inherits("QQuickMouseArea"),
                 "the notice must never take input from the screen under it");
    }

    client.setSignedOutNotice(false);
    QVERIFY(!effectivelyVisible(panel));
}

void TstUiScreens::theMainWindowHostsTheSignedOutNotice()
{
    // `main.qml` instantiates the real SeatHubClient, which only the application registers, so it
    // is read as source - the same technique `theShellRoutesTheRestoreStateToTheSplashNotToSignIn`
    // already uses.
    const QString source = readSource(guiDir() + QStringLiteral("/main.qml"));
    QVERIFY2(!source.isEmpty(), "main.qml must be readable");

    const int noticeStart = source.indexOf(QStringLiteral("\n    SignedOutNotice {"));
    QVERIFY2(noticeStart >= 0,
             "SignedOutNotice must be a direct child of the ApplicationWindow, at "
             "ForcedUpdateModal's own four-space indentation");

    const int blockClose = source.indexOf(QStringLiteral("\n    }"), noticeStart);
    QVERIFY2(blockClose > noticeStart, "the SignedOutNotice block must have its own closing brace");
    const QString block = source.mid(noticeStart, blockClose - noticeStart);
    QVERIFY2(block.contains(QStringLiteral("client: seatHub")),
             "the notice must read the same facade every other view does");

    // Outside the Loader, and before the forced-update modal (which must still cover everything).
    const int loaderIndex = source.indexOf(QStringLiteral("id: viewLoader"));
    const int modalIndex = source.indexOf(QStringLiteral("ForcedUpdateModal {"));
    QVERIFY(loaderIndex >= 0);
    QVERIFY(modalIndex >= 0);
    QVERIFY2(noticeStart > loaderIndex && noticeStart < modalIndex,
             "the notice must sit after the view Loader and before ForcedUpdateModal");

    // Compiled in.
    const QString qrcText = readSource(guiDir() + QStringLiteral("/../qml.qrc"));
    QVERIFY(qrcText.contains(QStringLiteral("gui/SignedOutNotice.qml")));
}

void TstUiScreens::menuHasItsThreeItemsAndTopUpAsksTheFacadeForTheWebsite()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> menu(instantiate(&engine, QStringLiteral("SeatHubMenu.qml"), &error));
    QVERIFY2(menu, qPrintable(error));
    QVERIFY(menu->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    // The trigger is a real button with the accessible name `Menu`, tabbable, and 40x40.
    QObject* trigger = menu->property("trigger").value<QObject*>();
    QVERIFY(trigger);
    QVERIFY(trigger->inherits("QQuickButton"));
    QVERIFY(trigger->property("activeFocusOnTab").toBool());
    QCOMPARE(menu->property("implicitWidth").toInt(), 40);
    QCOMPARE(menu->property("implicitHeight").toInt(), 40);

    // Exactly the three items the design contract lists, in its order: Profile, Top up, Settings.
    QObject* popup = menu->property("menu").value<QObject*>();
    QVERIFY(popup);
    QCOMPARE(popup->property("count").toInt(), 3);
    QObject* profile = menu->findChild<QObject*>(QStringLiteral("menuItemProfile"));
    QObject* topUp = menu->findChild<QObject*>(QStringLiteral("menuItemTopUp"));
    QObject* settings = menu->findChild<QObject*>(QStringLiteral("menuItemSettings"));
    QVERIFY(profile);
    QVERIFY(topUp);
    QVERIFY(settings);
    QCOMPARE(profile->property("text").toString(), QStringLiteral("Profile"));
    QCOMPARE(topUp->property("text").toString(), QStringLiteral("Top up"));
    QCOMPARE(settings->property("text").toString(), QStringLiteral("Settings"));

    // `Top up` leaves the app, and says so with the external-link mark; the other two do not.
    QCOMPARE(topUp->property("glyph").toString(), QStringLiteral("↗"));
    QVERIFY(profile->property("glyph").toString().isEmpty());
    QVERIFY(settings->property("glyph").toString().isEmpty());

    // `Profile` opens the customer's own page, through the facade.
    QVERIFY(QMetaObject::invokeMethod(profile, "triggered"));
    QCOMPARE(client.profileOpens(), 1);
    QCOMPARE(client.topUps(), 0);
    QCOMPARE(client.settingsOpens(), 0);

    // Activating an item calls the facade, and only the facade: no address is built here. The URL
    // itself is asserted against the real facade in `tst_facade_wiring`.
    QVERIFY(QMetaObject::invokeMethod(topUp, "triggered"));
    QCOMPARE(client.topUps(), 1);
    QCOMPARE(client.settingsOpens(), 0);
    QVERIFY(QMetaObject::invokeMethod(settings, "triggered"));
    QCOMPARE(client.settingsOpens(), 1);
    QCOMPARE(client.topUps(), 1);

    const QString source = readSource(guiDir() + QStringLiteral("/SeatHubMenu.qml"));
    QVERIFY2(source.contains(QStringLiteral("client.openTopUp()")),
             "the top-up item must ask the facade, not open an address itself");
    QVERIFY(!source.contains(QStringLiteral("Qt.openUrlExternally")));
    QVERIFY(!source.contains(QStringLiteral("http")));

    // A click outside closes it, and Escape does.
    const int policy = popup->property("closePolicy").toInt();
    QVERIFY2(policy & 0x01, "a click outside must close the menu");  // Popup.CloseOnPressOutside
    QVERIFY2(policy & 0x10, "Escape must close the menu");           // Popup.CloseOnEscape
}

void TstUiScreens::menuPopupIsWideEnoughToShowItsThreeItems()
{
    // The bug this test pins: the header menu opened but rendered a near-zero-width sliver, so
    // Profile / Top up / Settings were invisible and unclickable (menu-popup-zero-width). The
    // existing menu tests never measure the *popup's rendered width* - `menuHasItsThreeItems...`
    // asserts the root Item's implicitWidth (the 40x40 trigger), and finds items by objectName,
    // which exist regardless of geometry. A zero-width popup passed everything.
    //
    // A Menu is a Popup: it needs a shown, exposed window to lay out. This builds one (the
    // technique of `menuOpensOnSpace...`), opens the popup, waits for it to be visible, and only
    // then measures. The width math lives in the shared C++ template `T.Menu` and both the Basic
    // (forced here) and Material (production, app/main.cpp:733) styles share an identical
    // `implicitWidth: max(implicitBackgroundWidth + insets, implicitContentWidth + hpadding)`
    // formula and an identical default `background: Rectangle { implicitWidth: 200 }`, so a
    // Basic-style measurement reproduces the Material-style production bug faithfully.
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QQmlComponent component(&engine);
    component.setData(QByteArrayLiteral(
                          "import QtQuick\n"
                          "import QtQuick.Controls\n"
                          "ApplicationWindow {\n"
                          "    id: win\n"
                          "    width: 400; height: 300; visible: true\n"
                          "    property var client: null\n"
                          "    SeatHubMenu {\n"
                          "        objectName: \"underTest\"\n"
                          "        anchors.right: parent.right\n"
                          "        anchors.top: parent.top\n"
                          "        client: win.client\n"
                          "    }\n"
                          "}\n"),
                      QUrl::fromLocalFile(guiDir() + QStringLiteral("/tst_menu_width_window.qml")));
    QScopedPointer<QObject> created(component.create());
    QVERIFY2(created, qPrintable(component.errorString()));
    auto* window = qobject_cast<QQuickWindow*>(created.data());
    QVERIFY(window);
    QVERIFY(window->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->requestActivate();
    QVERIFY(QTest::qWaitForWindowActive(window));

    QObject* menu = window->findChild<QObject*>(QStringLiteral("underTest"));
    QVERIFY(menu);
    QObject* popup = menu->property("menu").value<QObject*>();
    QVERIFY(popup);

    // Open it the way the customer does, and wait until it has genuinely laid out. A reading of 0
    // would mean the popup never opened (a suspect harness), not the bug - so verify visible first.
    QVERIFY(QMetaObject::invokeMethod(popup, "open"));
    QTRY_VERIFY_WITH_TIMEOUT(popup->property("opened").toBool(), 3000);
    QTRY_VERIFY_WITH_TIMEOUT(popup->property("visible").toBool(), 3000);

    auto* contentItem = popup->property("contentItem").value<QQuickItem*>();
    auto* profile = menu->findChild<QQuickItem*>(QStringLiteral("menuItemProfile"));
    auto* topUp = menu->findChild<QQuickItem*>(QStringLiteral("menuItemTopUp"));
    auto* settings = menu->findChild<QQuickItem*>(QStringLiteral("menuItemSettings"));
    QVERIFY(profile);
    QVERIFY(topUp);
    QVERIFY(settings);

    const qreal popupWidth = popup->property("width").toReal();
    const qreal popupImplicitWidth = popup->property("implicitWidth").toReal();
    const qreal implicitContentWidth = popup->property("implicitContentWidth").toReal();
    const qreal implicitBackgroundWidth = popup->property("implicitBackgroundWidth").toReal();
    const qreal contentWidth = popup->property("contentWidth").toReal();
    const qreal leftPadding = popup->property("leftPadding").toReal();
    const qreal rightPadding = popup->property("rightPadding").toReal();
    const qreal listWidth = contentItem ? contentItem->width() : -1;
    const qreal listImplicitWidth = contentItem ? contentItem->implicitWidth() : -1;
    const qreal listContentWidth = contentItem ? contentItem->property("contentWidth").toReal() : -1;
    const qreal rowImplicitWidth = profile->implicitWidth();
    const qreal rowWidth = profile->width();

    qWarning().noquote() << "MENUPROBE style=" << QQuickStyle::name()
                         << "popup.width=" << popupWidth
                         << "popup.implicitWidth=" << popupImplicitWidth
                         << "implicitContentWidth=" << implicitContentWidth
                         << "implicitBackgroundWidth=" << implicitBackgroundWidth
                         << "contentWidth=" << contentWidth
                         << "leftPadding=" << leftPadding << "rightPadding=" << rightPadding
                         << "list.width=" << listWidth
                         << "list.implicitWidth=" << listImplicitWidth
                         << "list.contentWidth=" << listContentWidth
                         << "row.implicitWidth=" << rowImplicitWidth
                         << "row.width=" << rowWidth
                         << "topUp.width=" << topUp->width()
                         << "settings.width=" << settings->width();

    // The row's implicitWidth is the width a row *wants* (its label plus padding, floored at the
    // design's menu min-width `Metrics.s24 * 2`). If it is ~0 the diagnosis is measurement, not
    // propagation, and the fix differs - fail loudly rather than silently mis-measure.
    QVERIFY2(rowImplicitWidth > 40,
             qPrintable(QStringLiteral("a row reports implicitWidth %1 (<=40): measurement branch, "
                                       "not the propagation bug - re-plan").arg(rowImplicitWidth)));

    // Core symptom: the popup must be at least as wide as a row wants to be. On today's code the
    // popup collapses to padding while the row wants ~192, so this fails; the fix restores the
    // floor and it passes. Derived from the row (no invented constant).
    QVERIFY2(popupWidth >= rowImplicitWidth,
             qPrintable(QStringLiteral("popup width %1 is narrower than a row's implicitWidth %2 - "
                                       "the items cannot render").arg(popupWidth).arg(rowImplicitWidth)));

    // Each of the three items is laid out at a readable width (the full menu content area, popup
    // width minus its horizontal padding), not squeezed to a sliver, and lies inside the popup.
    const qreal availableWidth = popupWidth - leftPadding - rightPadding;
    for (QQuickItem* row : { profile, topUp, settings }) {
        QVERIFY2(row->width() >= availableWidth - 1.0,
                 qPrintable(QStringLiteral("item '%1' is %2px wide, the menu content area is %3px - "
                                           "it is squeezed")
                                .arg(row->property("text").toString())
                                .arg(row->width())
                                .arg(availableWidth)));
    }

    // Close what we opened before the window is torn down: a Menu is a Popup with an input grab
    // (a transient native window on Windows), and destroying its window while it is open is an
    // abnormal teardown that can leave stale focus state for the next windowed test.
    QVERIFY(QMetaObject::invokeMethod(popup, "close"));
    QTRY_VERIFY_WITH_TIMEOUT(!popup->property("opened").toBool(), 3000);
}

void TstUiScreens::menuOpensOnSpaceMovesWithArrowsAndEscapeReturnsFocusToTheTrigger()
{
    // The keyboard behaviour the design contract asks for, driven with real key events in a real
    // (if unseen) window: Space opens, the arrow keys move, Escape closes and the trigger has focus
    // again. This is the one test here that needs a window, so it builds one.
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QQmlComponent component(&engine);
    component.setData(QByteArrayLiteral(
                          "import QtQuick\n"
                          "import QtQuick.Controls\n"
                          "ApplicationWindow {\n"
                          "    id: win\n"
                          "    width: 400; height: 300; visible: true\n"
                          "    property var client: null\n"
                          "    SeatHubMenu {\n"
                          "        objectName: \"underTest\"\n"
                          "        anchors.right: parent.right\n"
                          "        anchors.top: parent.top\n"
                          "        client: win.client\n"
                          "    }\n"
                          "}\n"),
                      QUrl::fromLocalFile(guiDir() + QStringLiteral("/tst_menu_window.qml")));
    QScopedPointer<QObject> created(component.create());
    QVERIFY2(created, qPrintable(component.errorString()));
    auto* window = qobject_cast<QQuickWindow*>(created.data());
    QVERIFY(window);
    QVERIFY(window->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->requestActivate();
    QVERIFY(QTest::qWaitForWindowActive(window));

    QObject* menu = window->findChild<QObject*>(QStringLiteral("underTest"));
    QVERIFY(menu);
    auto* trigger = menu->property("trigger").value<QQuickItem*>();
    QObject* popup = menu->property("menu").value<QObject*>();
    QVERIFY(trigger);
    QVERIFY(popup);

    trigger->forceActiveFocus();
    QVERIFY(trigger->hasActiveFocus());
    QVERIFY(!popup->property("opened").toBool());

    // Space opens it.
    QTest::keyClick(window, Qt::Key_Space);
    QTRY_VERIFY_WITH_TIMEOUT(popup->property("opened").toBool(), 3000);

    // The arrow keys move through the items and Enter activates one.
    QTest::keyClick(window, Qt::Key_Down);
    QTest::keyClick(window, Qt::Key_Down);
    QTest::keyClick(window, Qt::Key_Up);
    QTest::keyClick(window, Qt::Key_Return);
    QTRY_VERIFY_WITH_TIMEOUT(!popup->property("opened").toBool(), 3000);
    QCOMPARE(client.profileOpens() + client.topUps() + client.settingsOpens(), 1);
    // Down, Down, Up from nothing highlighted lands on the first item, which is Profile now.
    QVERIFY2(client.profileOpens() == 1, "the first item is the profile");
    QCOMPARE(client.topUps(), 0);

    // Escape closes it and returns focus to the trigger.
    QTest::keyClick(window, Qt::Key_Space);
    QTRY_VERIFY_WITH_TIMEOUT(popup->property("opened").toBool(), 3000);
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_VERIFY_WITH_TIMEOUT(!popup->property("opened").toBool(), 3000);
    QTRY_VERIFY_WITH_TIMEOUT(trigger->hasActiveFocus(), 3000);
}

void TstUiScreens::theClientRaisesNoNotificationOfAnyKind()
{
    // CUST-09, D-20: the client raises no tray icon, no balloon, no operating-system notice and no
    // sound for any event, the balance running low included: state changes are shown in place. This
    // scans the client's own sources for the mechanisms that would, so adding one fails here.
    const QStringList forbidden = {
        QStringLiteral("QSystemTrayIcon"),       QStringLiteral("showMessage("),
        QStringLiteral("QSoundEffect"),          QStringLiteral("SoundEffect"),
        QStringLiteral("QSound"),                QStringLiteral("QMediaPlayer"),
        QStringLiteral("QAudioOutput"),          QStringLiteral("QApplication::beep"),
        QStringLiteral("QGuiApplication::beep"), QStringLiteral("MessageBeep"),
        QStringLiteral("Shell_NotifyIcon"),      QStringLiteral("ToastNotification"),
        QStringLiteral("Platform.SystemTrayIcon"),
    };

    const QDir seathub(guiDir() + QStringLiteral("/../seathub"));
    const QDir gui(guiDir());
    QStringList files;
    for (const QString& name :
         seathub.entryList({ QStringLiteral("*.cpp"), QStringLiteral("*.h") })) {
        files.append(seathub.filePath(name));
    }
    for (const QString& name : gui.entryList({ QStringLiteral("*.qml") })) {
        files.append(gui.filePath(name));
    }
    QVERIFY2(files.size() > 40, "the scan must actually see the client's sources");
    for (const QString& path : files) {
        const QString source = readSource(path);
        QVERIFY2(!source.isEmpty(), qPrintable(path));
        for (const QString& pattern : forbidden) {
            QVERIFY2(!source.contains(pattern),
                     qPrintable(QFileInfo(path).fileName() + QStringLiteral(" uses ") + pattern));
        }
    }
}

void TstUiScreens::everyDeliberateExitAsksTheOneEndQuestion()
{
    // CUST-22 / ADR-0176: the three deliberate exits - the in-stream shortcut, the End action and
    // closing the RentaPC window - all reach the same question, and no exit skips it. `main.qml`
    // instantiates the real `SeatHubClient`, which only the application registers, so the routes are
    // read from the source, as in `theMainWindowHostsTheSignedOutNotice`. What the question *is*
    // (a real topmost window, its clicks and its keys) is proven in `tst_end_choice`; what an answer
    // puts on the wire is proven in `tst_control_plane` and `tst_facade_wiring`.
    const QString source = readSource(guiDir() + QStringLiteral("/main.qml"));
    QVERIFY2(!source.isEmpty(), "main.qml must be readable");

    QVERIFY2(source.contains(QStringLiteral("onActivated: seatHub.requestEndChoice(window)")),
             "the Ctrl+Alt+Shift+Q shortcut must ask the one question");
    QVERIFY2(source.contains(QStringLiteral("onClicked: seatHub.requestEndChoice(window)")),
             "the End action must ask the one question");

    const int closing = source.indexOf(QStringLiteral("onClosing:"));
    QVERIFY2(closing >= 0,
             "closing the RentaPC window must be handled, or the customer's X ends a stream without "
             "answering");
    // H12 / ADR-0203 AM-4: the close now goes through one entry point in the facade, so the rule a
    // settled seat needs (keep the hold, ask nothing) sits beside the old guard instead of in QML.
    const QString closingBlock = source.mid(closing, 900);
    QVERIFY2(closingBlock.contains(QStringLiteral("close.accepted = !seatHub.requestShellClose(window)")),
             "the close is refused only while the question opened; it accepts once the question is "
             "dismissed (escape, X or an answered close)");
    QVERIFY2(!closingBlock.contains(QStringLiteral("seatHub.session.active")),
             "`session.active` is false while connecting, so it cannot be the guard");
    QVERIFY2(!closingBlock.contains(QStringLiteral("close.accepted = false")),
             "an unconditional refusal leaves no way to close the window without answering");
    QVERIFY2(!closingBlock.contains(QStringLiteral("seatHub.requestEndChoice(window)")),
             "the close asks through requestShellClose(), which applies the one question to every "
             "close except a seat the customer already kept");

    // Connecting's Cancel is not the End question any more: before the engine exists it is the
    // strict cancel (ADR-0187 AD-1), which asks nothing, never holds and never posts `/end`. The
    // three exits above still ask.
    const QString connecting = readSource(guiDir() + QStringLiteral("/ConnectingScreen.qml"));
    QVERIFY2(!connecting.isEmpty(), "ConnectingScreen.qml must be readable");
    QVERIFY2(connecting.contains(QStringLiteral("root.client.cancelConnecting(Window.window)")),
             "Connecting's Cancel must call cancelConnecting(), not the End question or interrupt()");
    QVERIFY2(connecting.contains(QStringLiteral(
                 "root.client.confirmBootCancel(Window.window, bootCancelWarning.shownSessionId, "
                 "bootCancelWarning.shownFeeApplies)")),
             "the Cancel confirmation must pass the attempt and the fee flag the warning showed, "
             "not a bare cancel or the current attempt read back from the facade");
    QVERIFY2(!connecting.contains(QStringLiteral("requestEndChoice")),
             "Connecting's Cancel must not open the End dialog (ADR-0187 AD-1)");
    QVERIFY2(connecting.contains(QStringLiteral(
                 "Cancel this Play (5 minutes)")),
             "the boot destructive action names the five-minute fee");
    QVERIFY2(connecting.contains(QStringLiteral(
                 "Cancelling charges 5 wallet minutes, limited to your balance, and Play is "
                 "locked for 60 seconds")),
             "the boot prompt states the fee and the lock");

    QVERIFY2(!source.contains(QStringLiteral("endSessionConfirm")),
             "the old in-window QML confirm is replaced by the native question, not kept alongside it");
    QVERIFY2(!source.contains(QStringLiteral("seatHub.interrupt()")),
             "no screen route may end the stream without asking first");
}

void TstUiScreens::theShellRoutesTheRestoreStateToTheSplashNotToSignIn()
{
    // `main.qml` instantiates the real SeatHubClient, which only the application registers, so it
    // is read as source - the same technique the window-sequence test uses. The invariant: the
    // state the facade is constructed in ("restoring") has its own route to the splash, because
    // `componentForState()` falls through to the sign-in form for any state it does not name, and
    // that fall-through is exactly the flash the splash exists to prevent.
    QFile file(guiDir() + QStringLiteral("/main.qml"));
    QVERIFY2(file.open(QIODevice::ReadOnly), "main.qml must be readable");
    const QString source = QString::fromUtf8(file.readAll());

    QVERIFY2(source.contains(QRegularExpression(
                 QStringLiteral("case\\s+\"restoring\"\\s*:\\s*return\\s+restoreComponent"))),
             "the restoring state must route to the restore splash");

    // The splash component is the splash and nothing else.
    const QRegularExpression component(
        QStringLiteral("id:\\s*restoreComponent\\s*(.*?)\\n    \\}"),
        QRegularExpression::DotMatchesEverythingOption);
    const QRegularExpressionMatch match = component.match(source);
    QVERIFY2(match.hasMatch(), "restoreComponent must exist in main.qml");
    QVERIFY(match.captured(1).contains(QStringLiteral("RestoreSplash")));
    QVERIFY2(!match.captured(1).contains(QStringLiteral("SignInScreen")),
             "the restore route must never instantiate the sign-in form");

    // The facade leaves that state, and main.qml starts the restore exactly once.
    QCOMPARE(source.count(QStringLiteral("seatHub.restoreSession()")), 1);

    // The splash and the pill are compiled in.
    QFile qrc(guiDir() + QStringLiteral("/../qml.qrc"));
    QVERIFY(qrc.open(QIODevice::ReadOnly));
    const QString qrcText = QString::fromUtf8(qrc.readAll());
    QVERIFY(qrcText.contains(QStringLiteral("gui/RestoreSplash.qml")));
    QVERIFY(qrcText.contains(QStringLiteral("gui/BalancePill.qml")));
}

void TstUiScreens::theShellShowsTheMenuViewOverConnectingAndErrorAndHomeShowsTheWaitingPlay()
{
    // R6A (screens.md §27): the menu is on the Connecting and Error views, and choosing Profile or
    // Settings there shows that view at once over the current one. `main.qml` routes by app state, so
    // the routing is what is read: the menu's view is chosen for all three states the menu is on, and
    // for no other.
    const QString main = readSource(guiDir() + QStringLiteral("/main.qml"));
    QVERIFY(!main.isEmpty());
    QVERIFY(main.contains(QStringLiteral("function withMenuView(view)")));
    for (const QString& state : { QStringLiteral("home"), QStringLiteral("connecting"),
                                  QStringLiteral("error") }) {
        const QRegularExpression routed(QStringLiteral("case \"%1\":\\s+return window\\.withMenuView\\(")
                                            .arg(state));
        QVERIFY2(main.contains(routed), qPrintable(state));
    }
    QVERIFY2(main.contains(QRegularExpression(QStringLiteral("case \"streaming\":\\s+return streamingComponent"))),
             "a running stream is not a view the menu opens over");
    // The helper puts Settings, then the profile, above the view it was given.
    const int helper = main.indexOf(QStringLiteral("function withMenuView(view)"));
    const int settings = main.indexOf(QStringLiteral("seatHub.inSettings"), helper);
    const int profile = main.indexOf(QStringLiteral("seatHub.inProfile"), helper);
    QVERIFY(helper >= 0 && settings > helper && profile > settings);
    // And a change of either flag swaps the view at once, over whatever state is current.
    QVERIFY(main.contains(QStringLiteral("function onInSettingsChanged()")));
    QVERIFY(main.contains(QStringLiteral("function onInProfileChanged()")));

    // Home while the Play that answered PREVIOUS_SESSION_ENDING is repeated (C-SAMEPLAY): the busy Play
    // names what is happening, and it cannot be pressed again.
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> home(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(home, qPrintable(error));
    QVERIFY(home->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
    home->setProperty("width", 960);
    home->setProperty("height", 640);
    QVERIFY(!findVisibleTextItem(home.data(), QStringLiteral("Ending your previous session…")));

    client.setHomeStatus(QStringLiteral("previous_ending"));
    QVERIFY2(findVisibleTextItem(home.data(), QStringLiteral("Ending your previous session…")),
             "C-SAMEPLAY: the busy Play says what is happening");
    QObject* play = home->findChild<QObject*>(QStringLiteral("playButton"));
    QVERIFY(play);
    QVERIFY(play->property("busy").toBool());
    QVERIFY(!play->property("enabled").toBool());
    // Nothing else claims the screen: no checking line, no refusal.
    QVERIFY(!findVisibleTextItem(home.data(), QStringLiteral("Checking availability…")));

    client.setHomeStatus(QStringLiteral("ready"));
    client.setAccountState(QStringLiteral("ready"));
    QVERIFY(!findVisibleTextItem(home.data(), QStringLiteral("Ending your previous session…")));
    QVERIFY(play->property("enabled").toBool());
    QVERIFY(!play->property("busy").toBool());
}

void TstUiScreens::noSeatHubScreenBuildsAWebsiteAddressItself()
{
    // T-05-25: a link is built in one place (`web_origin.h`, joined by `SeatHubClient::websiteUrl`),
    // so it cannot end up carrying anything it should not. No SeatHub-authored QML file may hold an
    // address. The three upstream Moonlight files that do (a docs link and a store link, none of
    // them a SeatHub screen) are not this client's and are left as they are.
    const QStringList upstream = { QStringLiteral("AutoResizingComboBox.qml"),
                                   QStringLiteral("NavigableMessageDialog.qml"),
                                   QStringLiteral("PcView.qml") };
    const QDir gui(guiDir());
    int checked = 0;
    for (const QString& name : gui.entryList({ QStringLiteral("*.qml") })) {
        if (upstream.contains(name)) {
            continue;
        }
        ++checked;
        const QString source = readSource(gui.filePath(name));
        QVERIFY2(!source.contains(QStringLiteral("https://")), qPrintable(name));
        QVERIFY2(!source.contains(QStringLiteral("http://")), qPrintable(name));
        QVERIFY2(!source.contains(QStringLiteral("sevenhills.damra.co")), qPrintable(name));
    }
    QVERIFY(checked > 10);
}

void TstUiScreens::forcedUpdateModalKeepsUpdateTabbableAndUndismissable()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeUpdates updates;
    updates.offerUpdate();

    QString error;
    QScopedPointer<QObject> modal(
        instantiate(&engine, QStringLiteral("ForcedUpdateModal.qml"), &error));
    QVERIFY2(modal, qPrintable(error));
    QVERIFY(modal->setProperty("updates", QVariant::fromValue(static_cast<QObject*>(&updates))));

    QVERIFY2(modal->property("shown").toBool(), "an offered update must show the modal");

    // Exactly one action, and it is tabbable: the audit's F4 was a keyboard that could
    // never reach `Update` because the card swallowed every key.
    QList<QObject*> buttons;
    QList<QObject*> tabbables;
    for (QObject* item : modal->findChildren<QObject*>()) {
        if (item->inherits("QQuickButton")) {
            buttons.append(item);
        }
        if (item->property("activeFocusOnTab").toBool()) {
            tabbables.append(item);
        }
    }
    QCOMPARE(buttons.size(), 1);
    QObject* action = buttons.first();
    QVERIFY2(action->property("text").toString() == QStringLiteral("Update"),
             "the one action is Update");
    QVERIFY2(action->property("activeFocusOnTab").toBool(),
             "Update must be reachable by Tab (audit F4)");
    QCOMPARE(tabbables.size(), 1);
    QCOMPARE(tabbables.first(), action);

    // And nothing that could dismiss it: D-41 keeps every customer out of a streaming
    // session on a stale build, so no Cancel / Later / Close affordance may exist, and the
    // card owns the whole window while it is up.
    const QStringList forbidden = {QStringLiteral("Cancel"), QStringLiteral("Later"),
                                   QStringLiteral("Close"), QStringLiteral("Dismiss"),
                                   QStringLiteral("Skip"), QStringLiteral("Not now")};
    for (const QString& text : renderedTexts(modal.data())) {
        for (const QString& word : forbidden) {
            QVERIFY2(!text.contains(word, Qt::CaseInsensitive),
                     qPrintable(QStringLiteral("the forced-update modal must not offer '%1'")
                                    .arg(text)));
        }
    }

    bool swallowsClicks = false;
    for (QObject* item : modal->findChildren<QObject*>()) {
        if (item->inherits("QQuickMouseArea")
            && item->property("acceptedButtons").toInt() == int(Qt::AllButtons)) {
            swallowsClicks = true;
            break;
        }
    }
    QVERIFY2(swallowsClicks, "the modal must keep swallowing clicks aimed at the page behind it");

    // The card is the root of the focus ring while it is shown; its Keys handler answers
    // Tab by moving focus inside the card (see the QML), so the ring cannot escape.
    QVERIFY2(modal->property("focus").toBool(), "the modal owns focus while it is shown");
}

void TstUiScreens::updateWindowShowsTheFrozenVariantsInARealWindow()
{
    // Exact authority: docs/spec/copy.md, "Update window"; screens.md §49.
    QQmlEngine engine; registerTokenSingletons(&engine);
    FakeUpdates updates; updates.offerUpdate();
    QString error;
    QScopedPointer<QObject> modal(instantiate(&engine, "ForcedUpdateModal.qml", &error));
    QVERIFY2(modal, qPrintable(error));
    auto* item = qobject_cast<QQuickItem*>(modal.data()); QVERIFY(item);
    QQuickWindow window; window.resize(960, 640); item->setParentItem(window.contentItem());
    QVERIFY(modal->setProperty("updates", QVariant::fromValue(static_cast<QObject*>(&updates))));
    window.show(); QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.requestActivate(); QVERIFY(QTest::qWaitForWindowActive(&window));
    QVERIFY(findVisibleTextItem(modal.data(), "Version 9.9.9 is available. RentaPC has to restart to finish updating."));
    for (const auto& when : QStringList{"the next time you open RentaPC", "in about 90 minutes", "in about 3 hours"}) {
        updates.variant(true, false, "failed", when);
        QVERIFY(findVisibleTextItem(modal.data(), QString("RentaPC could not finish updating, so playing is paused until it does. It will try again %1.").arg(when)));
        QVERIFY(findVisibleTextItem(modal.data(), "SUPPORT-REF"));
        QTest::keyClick(&window, Qt::Key_Escape); QVERIFY(item->isVisible());
    }
    updates.variant(true, true, "failed");
    QVERIFY(findVisibleTextItem(modal.data(), "RentaPC could not update itself. Download the new version and install it to keep playing."));
    QTRY_VERIFY(modal->findChild<QObject*>("downloadAction"));
    QVERIFY(modal->findChild<QObject*>("updateAction"));
    // ADR-0077: every offer is required, so a variant that reports it as not mandatory still
    // shows the single Update action, never a Not now action, and cannot be dismissed.
    updates.variant(false, false, "available");
    QVERIFY(findVisibleTextItem(modal.data(), "Version 9.9.9 is available. RentaPC has to restart to finish updating."));
    QTRY_VERIFY(modal->findChild<QQuickItem*>("updateAction"));
    QVERIFY(!modal->findChild<QObject*>("notNowAction"));
    QTest::keyClick(&window, Qt::Key_Escape); QVERIFY(item->isVisible());
    updates.variant(false, false, "failed"); QVERIFY(item->isVisible());
    QVERIFY(!modal->findChild<QObject*>("notNowAction"));
    updates.variant(true, false, "downloading"); QVERIFY(item->isVisible());
    QVERIFY(findVisibleTextItem(modal.data(), "Downloading: 0%"));
}

void TstUiScreens::disabledActionLabelStaysLegible()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    QString error;
    QScopedPointer<QObject> button(instantiate(&engine, QStringLiteral("SeatHubButton.qml"), &error));
    QVERIFY2(button, qPrintable(error));
    button->setProperty("text", QStringLiteral("Verify and continue"));
    button->setProperty("enabled", false);

    QObject* contentItem = button->property("contentItem").value<QObject*>();
    QObject* background = button->property("background").value<QObject*>();
    QVERIFY2(contentItem, "the button must draw its label through a contentItem");
    QVERIFY2(background, "the button must draw its own background");

    // The contentItem is a row (the label, plus the spinner while the button is busy), so the
    // label is the text item inside it.
    QObject* label = nullptr;
    for (QObject* child : contentItem->findChildren<QObject*>()) {
        if (child->property("text").isValid() && child->property("color").isValid()) {
            label = child;
            break;
        }
    }
    QVERIFY2(label, "the button must draw its label through a text item");

    const QColor labelColor = label->property("color").value<QColor>();
    // The fill animates in `--dur-fast` (ui.md §6), so the disabled colour arrives one
    // animation after the state change: read it the way it settles, and in doing so prove the
    // motion token is wired rather than merely declared.
    QTRY_COMPARE(background->property("color").value<QColor>(),
                 QColor(QStringLiteral("#262626")));   // surface3Default
    const QColor fillColor = background->property("color").value<QColor>();
    QCOMPARE(labelColor, QColor(QStringLiteral("#a3a3a3")));  // foregroundMutedDefault

    // ui.md §3.2: disabled text may drop to 3:1, and it must not drop below. The audit
    // measured ~1.19:1 for the old primary-foreground-on-surface-3 pair (F5).
    const double ratio = contrastRatio(labelColor, fillColor);
    QVERIFY2(ratio >= 3.0, qPrintable(QStringLiteral("disabled label contrast is %1:1")
                                          .arg(ratio, 0, 'f', 2)));

    // The focus ring is a real 2px `--focus` border on the control, from the tokens.
    QFile buttonFile(guiDir() + QStringLiteral("/SeatHubButton.qml"));
    QVERIFY2(buttonFile.open(QIODevice::ReadOnly), "SeatHubButton.qml must be readable");
    const QString source = QString::fromUtf8(buttonFile.readAll());
    QVERIFY2(source.contains(QStringLiteral("border.width: root.activeFocus ? 2 : 0")),
             "the button must draw the spec's 2px focus ring (ui.md §9, audit F14)");
    QVERIFY2(source.contains(QStringLiteral("Tokens.focusDefault")),
             "the focus ring must use the focus token, not a literal colour");
}

void TstUiScreens::agentConfigPanelMasksTheTokenAndNeverRendersIt()
{
    // The file the Node Agent writes, in the agents' own shape
    // (`seathub-host-agents/crates/node-agent/src/main.rs`).
    const QString path =
        QDir(QDir::tempPath()).filePath(QStringLiteral("seathub-agent-config.json"));
    const QString token = QStringLiteral("0123456789abcdefghijklmnopqrstuv");
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(QStringLiteral("{\"host_id\":\"4d5e6f70-1111-2222-3333-444455556666\","
                                  "\"token\":\"%1\","
                                  "\"base_url\":\"https://api.rentapc.online\"}")
                       .arg(token)
                       .toUtf8());
    }

    const QVariantMap described = AgentConfig::describe(QUrl::fromLocalFile(path));
    QCOMPARE(described.value(QStringLiteral("path")).toString(), path);
    QCOMPARE(described.value(QStringLiteral("ok")).toBool(), true);
    QVERIFY2(!described.contains(QStringLiteral("token")),
             "the agent token must never cross into QML (D-30)");

    const QString masked = described.value(QStringLiteral("token_masked")).toString();
    QVERIFY2(!masked.isEmpty(), "a token that was found must come back masked");
    QVERIFY2(!masked.contains(token), "the mask must not contain the token");

    // The mask's shape is `agent_config.h`'s design: the first four characters, eight bullets, the
    // last four. Both four-character ends are shown on purpose - a support reader needs something
    // to match against - so the assertion is what is true of the design. It used to assert that the
    // token's last *eight* characters were absent, under a message claiming the mask hid the tail;
    // the design never claimed that, and the assertion passed only because eight characters is a
    // wider window than the mask reveals (defect F-11).
    QCOMPARE(masked, token.left(4) + QString(8, QChar(0x2022)) + token.right(4));

    // A file that is not there is an ordinary answer with a reason, and no invented code.
    const QVariantMap missing = AgentConfig::describe(QUrl::fromLocalFile(path + QStringLiteral(".gone")));
    QCOMPARE(missing.value(QStringLiteral("ok")).toBool(), false);
    QVERIFY(!missing.value(QStringLiteral("error")).toString().isEmpty());
    QVERIFY2(missing.value(QStringLiteral("token_masked")).toString().isEmpty(),
             "nothing was read, so nothing may be shown");
    QVERIFY2(!missing.value(QStringLiteral("error")).toString().contains(QStringLiteral("SH-")),
             "ADR-0008: the client does not invent reference codes");

    QFile::remove(path);

    // And the panel renders the path and the mask, and never the token itself.
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    QString error;
    QScopedPointer<QObject> panel(instantiate(&engine, QStringLiteral("AgentConfigPanel.qml"), &error));
    QVERIFY2(panel, qPrintable(error));
    panel->setProperty("described", described);

    bool sawPath = false;
    bool sawMask = false;
    const QList<QObject*> children = panel->findChildren<QObject*>();
    for (QObject* child : children) {
        const QVariant textValue = child->property("text");
        if (!textValue.isValid()) {
            continue;
        }
        const QString text = textValue.toString();
        QVERIFY2(!text.contains(token),
                 "the agent token must never appear in a rendered string");
        if (text == path) {
            sawPath = true;
        }
        if (text.startsWith(QStringLiteral("Agent token"))) {
            sawMask = true;
            QVERIFY2(text.contains(masked), "the mask the panel shows is not the mask it read");
        }
    }
    QVERIFY2(sawPath, "the panel must show which file was read");
    QVERIFY2(sawMask, "the panel must show the masked agent token");
}

void TstUiScreens::theWindowSequenceRestoresOnlyAfterTheEngineIsDone()
{
    // D-01 (one visible window at a time), D-03 (restore only once SDL destruction is proven) and
    // Pitfall 1 (`quitStarting` must not restore) are the phase's most-quoted invariants - and no
    // automated check touched them. What existed was a hand-run grep in the plan's verify block and
    // a reading of the file. This reads the same file the grep read, and says exactly which handler
    // each visibility line is in.
    //
    // It is source analysis, not a render: it cannot show that the window sequence is pleasant to
    // watch, only that there is one place that hides and one place that restores, and that the
    // restore is not on a signal that fires while SDL is still alive.
    QFile file(guiDir() + QStringLiteral("/SessionSegue.qml"));
    QVERIFY2(file.open(QIODevice::ReadOnly), "SessionSegue.qml must be readable");
    const QString source = QString::fromUtf8(file.readAll());

    // One `function name() { ... }` per handler, and the file's bodies hold no nested braces, so a
    // body runs to the first closing brace on a line of its own. That closing brace is indented
    // (`\n    }`), which the first version of this pattern got wrong: it required `}` at column
    // zero, so every "body" ran to the end of the file and every assertion about which handler a
    // line lives in was quietly meaningless.
    // Brace-balanced body scan: CR-03/WR-05 added a conditional hide inside connectionStarted,
    // so the old first-closing-brace regex stopped before the line it was asserting.
    const auto bodyOf = [&source](const QString& name) -> QString {
        const QRegularExpression re(QStringLiteral("function\\s+%1\\s*\\([^)]*\\)\\s*\\{").arg(name));
        const QRegularExpressionMatch match = re.match(source);
        if (!match.hasMatch()) {
            return QString();
        }
        const int open = match.capturedEnd() - 1;
        int depth = 0;
        for (int i = open; i < source.size(); ++i) {
            if (source.at(i) == QLatin1Char('{')) {
                ++depth;
            } else if (source.at(i) == QLatin1Char('}')) {
                --depth;
                if (depth == 0) {
                    return source.mid(open + 1, i - open - 1);
                }
            }
        }
        return QString();
    };

    // D-01: the hide is on `connectionStarted`, which the engine emits before it creates its SDL
    // window (app/streaming/session.cpp). WR-06 moved the actual hide into one shared helper so a
    // second handler cannot save an already-hidden window over the remembered placement.
    const QString connectionStarted = bodyOf(QStringLiteral("connectionStarted"));
    QVERIFY2(!connectionStarted.isEmpty(), "connectionStarted() must exist in SessionSegue.qml");
    QVERIFY2(connectionStarted.contains(QStringLiteral("hideForStream()")),
             "D-01: connectionStarted must hide the Qt window through the one hide helper");
    const QString hideForStream = bodyOf(QStringLiteral("hideForStream"));
    QVERIFY2(!hideForStream.isEmpty(), "hideForStream() must exist in SessionSegue.qml");
    QVERIFY2(hideForStream.contains(QStringLiteral("window.visible = false")),
             "D-01: hideForStream must hide the Qt window");

    // D-03 / Pitfall 1: the only restore is on `readyForDeletion`, and neither of the two signals
    // that fire while SDL is still alive may touch the window.
    const QString readyForDeletion = bodyOf(QStringLiteral("sessionReadyForDeletion"));
    QVERIFY2(!readyForDeletion.isEmpty(),
             "sessionReadyForDeletion() must exist in SessionSegue.qml");
    QVERIFY2(readyForDeletion.contains(QStringLiteral("window.visible = true")),
             "D-03: readyForDeletion is where the Qt window comes back");

    const QString quitStarting = bodyOf(QStringLiteral("quitStarting"));
    QVERIFY2(!quitStarting.isEmpty(), "quitStarting() must exist in SessionSegue.qml");
    QVERIFY2(!quitStarting.contains(QStringLiteral("visible")),
             "Pitfall 1: quitStarting fires before SDL destroys its window, so it must not "
             "restore the Qt window - that would put two windows on screen at once");

    const QString sessionFinished = bodyOf(QStringLiteral("sessionFinished"));
    QVERIFY2(!sessionFinished.isEmpty(), "sessionFinished() must exist in SessionSegue.qml");
    QVERIFY2(!sessionFinished.contains(QStringLiteral("visible")),
             "D-03: at sessionFinished SDL destruction is still pending, so no restore yet");

    // WR-06: both stream-start signals go through hideForStream(), so there is one hide site and
    // one restore site in the file; the helper itself refuses to save an already-hidden window.
    QCOMPARE(source.count(QStringLiteral("window.visible = false")), 1);
    QCOMPARE(source.count(QStringLiteral("window.visible = true")), 1);
    QVERIFY2(hideForStream.contains(QStringLiteral("!window.visible")),
             "WR-06: an already-hidden window must not overwrite its remembered placement");

    // The forwarding handler must not hide or restore behind the named function's back.
    const QString onQuit = bodyOf(QStringLiteral("onQuitStarting"));
    QVERIFY2(!onQuit.contains(QStringLiteral("visible")),
             "the Qt signal handler for quitStarting must not touch the window either");
}

void TstUiScreens::theWindowComesBackAtTheSizeAndStateTheCustomerLeft()
{
    // DEF-04: the window is hidden for the stream and shown again at the end. It must come back at
    // the size, position and maximised state the customer left, not at the declared default, and
    // not at whatever Windows chose while it was hidden.
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    QQmlComponent component(&engine,
                            QUrl::fromLocalFile(guiDir() + QStringLiteral("/SessionSegue.qml")));
    QScopedPointer<QObject> segue(component.create());
    QVERIFY2(segue, qPrintable(component.errorString()));

    QQuickWindow window;
    QScreen* screen = QGuiApplication::primaryScreen();
    QVERIFY2(screen, "the window test needs a screen");
    const QRect available = screen->availableGeometry();
    QVERIFY2(available.width() >= 640 && available.height() >= 480,
             "the screen is too small to prove a windowed restore");
    QRect left(available.x() + 40, available.y() + 40,
               available.width() * 7 / 10, available.height() * 7 / 10);
    const QRect chosenWhileHidden(available.x() + 20, available.y() + 20,
                                  qMax(320, available.width() * 2 / 5),
                                  qMax(240, available.height() * 2 / 5));
    QVERIFY2(left != chosenWhileHidden, "the two saved geometries must differ");
    window.setGeometry(left);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    left = window.geometry();
    QVERIFY2(left != chosenWhileHidden,
             "the real windowed geometry must differ from the geometry chosen while hidden");
    segue->setProperty("window", QVariant::fromValue<QObject*>(&window));

    const QMetaObject* segueMeta = segue->metaObject();
    const int savedGeometryIndex = segueMeta->indexOfProperty("savedGeometry");
    const int savedVisibilityIndex = segueMeta->indexOfProperty("savedVisibility");
    QVERIFY2(savedGeometryIndex >= 0, "SessionSegue must keep the geometry it saved");
    QVERIFY2(savedVisibilityIndex >= 0, "SessionSegue must keep the visibility it saved");

    // (a) Windowed: save A on the hide, let Windows pick B while hidden, and come back at A.
    QVERIFY(QMetaObject::invokeMethod(segue.data(), "connectionStarted"));
    QVERIFY2(!window.isVisible(), "connectionStarted must hide the window");
    QCOMPARE(segue->property("savedGeometry").toRectF().toRect(), left);
    QCOMPARE(segue->property("savedVisibility").toInt(), int(QWindow::Windowed));

    window.setGeometry(chosenWhileHidden);
    QVERIFY(QMetaObject::invokeMethod(segue.data(), "sessionReadyForDeletion"));
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(window.geometry(), left, 5000);

    // (b) Maximised: it must still be maximised when it comes back, whatever happened while hidden.
    window.setGeometry(left);
    window.showMaximized();
    QTRY_COMPARE_WITH_TIMEOUT(window.visibility(), QWindow::Maximized, 5000);
    QVERIFY(QMetaObject::invokeMethod(segue.data(), "connectionStarted"));
    QVERIFY2(!window.isVisible(), "connectionStarted must hide the maximised window");
    QCOMPARE(segue->property("savedVisibility").toInt(), int(QWindow::Maximized));
    window.setVisibility(QWindow::Windowed);
    window.setGeometry(chosenWhileHidden);
    QVERIFY(QMetaObject::invokeMethod(segue.data(), "sessionReadyForDeletion"));
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(window.visibility(), QWindow::Maximized, 5000);
}

void TstUiScreens::noScreenRendersAnInternalStateOrEndReasonKey()
{
    // An internal state name, an end-reason key or an engine stage string is developer vocabulary
    // (`copy.md` Support & errors: "customer-facing never do"). The customer's sentences are the deck's
    // and the server's own, chosen in C++; no QML file may spell a key to print it, or quote one.
    const QStringList keys = {
        QStringLiteral("READINESS_TIMEOUT"), QStringLiteral("CONNECT_TIMEOUT"),
        QStringLiteral("MODE_BOOT_TIMEOUT"), QStringLiteral("BALANCE_EXHAUSTED"),
        QStringLiteral("HOST_LOST"),         QStringLiteral("CLIENT_SILENT"),
        QStringLiteral("GRACE_EXPIRED"),     QStringLiteral("OPERATOR_FORCED"),
        QStringLiteral("TEARDOWN_TIMEOUT"),  QStringLiteral("CUSTOMER_ENDED"),
        QStringLiteral("PREPARING"),         QStringLiteral("ALLOCATED"),
        QStringLiteral("STAGE_")};

    const QDir gui(guiDir());
    const QStringList files = gui.entryList({QStringLiteral("*.qml")}, QDir::Files);
    QVERIFY(files.size() > 10);
    for (const QString& file : files) {
        const QString source = readSource(gui.filePath(file));
        for (const QString& key : keys) {
            QVERIFY2(!source.contains(key),
                     qPrintable(QStringLiteral("%1 spells the internal name %2").arg(file, key)));
        }
    }
}

void TstUiScreens::checkHeaderAt(const QSize& size)
{
    const QString where = QStringLiteral("Header at ") + sizeLabel(size);
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    Hosted host;
    QString error;
    QScopedPointer<QObject> header(instantiate(&engine, QStringLiteral("AppHeader.qml"), &error));
    QVERIFY2(header, qPrintable(error));
    QVERIFY(header->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
    QVERIFY2(host.show(header.data(), size, 0, kSignedInHeaderPx), qPrintable(where));

    QObject* pill = header->findChild<QObject*>(QStringLiteral("balancePill"));
    QVERIFY(pill);
    QCOMPARE(qobject_cast<QQuickItem*>(pill)->height(), 32.0);

    // The persistent balance in each of its states: always on screen, always named `Your credit`, and
    // the state is in the words as well as the colour.
    struct Case { qint64 minutes; const char* text; bool stale; const char* name; bool glyph; };
    const Case cases[] = {
        { -1, "", false, "Your credit: loading", false },
        { 135, "2 h 15 min", false, "Your credit: 2 h 15 min", false },
        { 10, "10 min", false, "Your credit: 10 min", true },
        { 2, "2 min", false, "Your credit: 2 min", true },
        { 45, "45 min", true, "Your credit: 45 min last known", false },
        { -1, "", true, "Your credit: Unavailable", false },
    };
    for (const Case& c : cases) {
        client.setBalance(c.minutes, QString::fromLatin1(c.text), c.stale);
        QVERIFY2(isShown(pill), qPrintable(where + QStringLiteral(": the balance never disappears")));
        QCOMPARE(accessibleName(pill), QString::fromLatin1(c.name));
        QObject* glyph = pill->findChild<QObject*>(QStringLiteral("balanceGlyph"));
        QVERIFY(glyph);
        QCOMPARE(isShown(glyph), c.glyph);
        if (c.glyph) {
            // WINDOWS #25: the warn / danger mark at the ui.md §8 inline 20px, inside the 32px pill.
            expectInlineGlyph(glyph, where + QStringLiteral(", balance mark"),
                              qobject_cast<QQuickItem*>(pill)->height());
            QVERIFY2(!QTest::currentTestFailed(), qPrintable(where));
            QVERIFY2(accessibleIgnored(glyph), "the pill's own name says it; the mark is not read twice");
        }
    }

    // The menu: 40x40 trigger named `Menu`, the only tab stop in the header (the balance is data),
    // three items in order named by their words; the external-link mark is not read out.
    QObject* menu = header->findChild<QObject*>(QStringLiteral("seatHubMenu"));
    QVERIFY(menu);
    QObject* trigger = menu->property("trigger").value<QObject*>();
    QVERIFY(trigger);
    QCOMPARE(spokenName(trigger), QStringLiteral("Menu"));
    QCOMPARE(qobject_cast<QQuickItem*>(trigger)->width(), 40.0);
    QCOMPARE(qobject_cast<QQuickItem*>(trigger)->height(), 40.0);
    COMPARE_TABS( QStringList{ QStringLiteral("Menu") });
    // WINDOWS #28: the `menu` mark at the ui.md §8 inline 20px, inside the 40x40 trigger.
    QObject* menuGlyph = menu->findChild<QObject*>(QStringLiteral("menuGlyph"));
    QVERIFY(menuGlyph);
    expectInlineGlyph(menuGlyph, where + QStringLiteral(", menu mark"),
                      qobject_cast<QQuickItem*>(trigger)->height());
    QVERIFY2(!QTest::currentTestFailed(), qPrintable(where));
    QVERIFY(accessibleIgnored(menuGlyph));
    const QStringList items = { QStringLiteral("menuItemProfile"), QStringLiteral("menuItemTopUp"),
                                QStringLiteral("menuItemSettings") };
    const QStringList itemNames = { QStringLiteral("Profile"), QStringLiteral("Top up"),
                                    QStringLiteral("Settings") };
    for (int i = 0; i < items.size(); ++i) {
        QObject* menuItem = menu->findChild<QObject*>(items.at(i));
        QVERIFY2(menuItem, qPrintable(items.at(i)));
        QCOMPARE(spokenName(menuItem), itemNames.at(i));
        QCOMPARE(accessibleRole(menuItem), int(QAccessible::MenuItem));
    }
    QObject* topUpItem = menu->findChild<QObject*>(QStringLiteral("menuItemTopUp"));
    {
        // WINDOWS #28: the external-link mark on Top up at the ui.md §8 inline 20px, inside the 40px row.
        const QList<QObject*> rowGlyphs = deepChildren(topUpItem, QStringLiteral("rowGlyph"));
        QVERIFY2(!rowGlyphs.isEmpty(), qPrintable(where));
        for (QObject* glyph : rowGlyphs) {
            QVERIFY2(accessibleIgnored(glyph), "the external-link mark is decoration");
            expectInlineGlyph(glyph, where + QStringLiteral(", menu row mark"), 40.0);
        }
        QVERIFY2(!QTest::currentTestFailed(), qPrintable(where));
    }

    // Wordmark, balance and menu all fit the header at this width.
    QVERIFY2(host.textsOutsideWindow(header.data(), true).isEmpty(), qPrintable(where));
    QVERIFY2(unnamedControls(header.data(), true).isEmpty(), qPrintable(where));
}

void TstUiScreens::everyCustomerScreenHasSpecStates()
{
    // The signed-in header, at each source-specified desktop size. The screens under it have their own
    // halves of this test in tst_ui_account, tst_ui_play and tst_ui_settings.
    for (const QSize& size : customerDesktopSizes()) {
        checkHeaderAt(size);
        QVERIFY2(!QTest::currentTestFailed(), "Common shell: the signed-in header");
    }

    // The balance stays on every signed-in screen: Home, Starting and the Profile (a view inside Home)
    // all carry the header, and sign-in and the splash do not. `main.qml` needs the real facade type, so
    // the rule is read as source (the technique of `theShellGivesEverySignedInViewTheHeader...`).
    const QString main = readSource(guiDir() + QStringLiteral("/main.qml"));
    QVERIFY(!main.isEmpty());
    const QRegularExpression rule(
        QStringLiteral("function showsHeader\\(state, signedIn\\) \\{(.*?)\\n    \\}"),
        QRegularExpression::DotMatchesEverythingOption);
    const QRegularExpressionMatch match = rule.match(main);
    QVERIFY2(match.hasMatch(), "main.qml must define showsHeader(state, signedIn)");
    for (const char* state : { "home", "connecting" }) {
        QVERIFY2(match.captured(1).contains(QStringLiteral("case \"%1\":").arg(QLatin1String(state))),
                 state);
    }
    QVERIFY(!match.captured(1).contains(QStringLiteral("signed_out")));
    QVERIFY(!match.captured(1).contains(QStringLiteral("restoring")));
    QVERIFY2(main.contains(QRegularExpression(
                 QStringLiteral("if \\(seatHub\\.inProfile\\)\\s+return profileComponent"))),
             "the profile is a view over home, connecting and error, so it carries the header");
    QVERIFY2(match.captured(1).contains(QStringLiteral("case \"error\":")),
             "the error view carries the header, and so the menu the profile opens from");

    // The window title and size: `SeatHub` on a fixed 1100x720 window, 960x640 at the smallest; the
    // stream window is `Playing - SeatHub` (copy.md C9, the fixed neutral word).
    QVERIFY(main.contains(QStringLiteral("title: qsTr(\"RentaPC\")")));
    QVERIFY(main.contains(QStringLiteral("width: 1100")));
    QVERIFY(main.contains(QStringLiteral("height: 720")));
    QVERIFY(main.contains(QStringLiteral("minimumWidth: 960")));
    QVERIFY(main.contains(QStringLiteral("minimumHeight: 640")));
    const QString streamName = readSource(guiDir() + QStringLiteral("/../seathub/stream_window_name.h"));
    QVERIFY2(streamName.contains(QStringLiteral("QStringLiteral(\"Playing\")")),
             "the stream window's name is the fixed word Playing");

    // Sign-out shows the signed-out notice: window-level, announced when it appears, not focusable,
    // and no control of its own.
    {
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        QQmlEngine engine;
        registerTokenSingletons(&engine);
        FakeShellClient client;
        QString error;
        QScopedPointer<QObject> notice(instantiate(&engine, QStringLiteral("SignedOutNotice.qml"), &error));
        QVERIFY2(notice, qPrintable(error));
        QVERIFY(notice->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
        QObject* panel = notice->findChild<QObject*>(QStringLiteral("signedOutPanel"));
        QVERIFY(panel);
        QVERIFY(!isShown(panel));
        client.setSignedOutNotice(true);
        QVERIFY(isShown(panel));
        QCOMPARE(accessibleName(panel), QStringLiteral("You were signed out."));
        QCOMPARE(accessibleRole(panel), int(QAccessible::AlertMessage));
        QVERIFY(controlsUnder(notice.data(), false).isEmpty());
    }

    // WINDOWS 25, 26 and 28: the geometric characters that stand in for the spec's icons are the same
    // six everywhere - the low / critical mark, the country chevron, the check, the external-link arrow
    // and the menu mark - sized to the spec's figures (pill 16px, menu 20px, asserted above), with no
    // image, icon font or new asset. A real Lucide set is a spec edit and an asset first, so it is not
    // improvised here.
    {
        const QStringList files = {
            QStringLiteral("BalancePill.qml"),    QStringLiteral("SeatHubIdentifierField.qml"),
            QStringLiteral("SeatHubMenu.qml"),    QStringLiteral("HomeScreen.qml"),
            QStringLiteral("SignInScreen.qml"),   QStringLiteral("ConnectingScreen.qml"),
            QStringLiteral("ProfileScreen.qml"),  QStringLiteral("SeatHubListView.qml"),
            QStringLiteral("SeatHubCountryPicker.qml"), QStringLiteral("SettingsPage.qml"),
        };
        const QSet<uint> allowed = { 0x25B2, 0x25C6, 0x25BE, 0x2713, 0x2197, 0x2630 };
        static const QRegularExpression escape(QStringLiteral("\\\\u([0-9a-fA-F]{4})"));
        for (const QString& name : files) {
            QString source = readSource(guiDir() + QLatin1Char('/') + name);
            QVERIFY2(!source.isEmpty(), qPrintable(name));
            source.remove(QRegularExpression(QStringLiteral("//[^\\n]*")));
            QVERIFY2(!source.contains(QRegularExpression(QStringLiteral("\\bImage\\s*\\{|\\.svg|icon\\.source|IconImage"))),
                     qPrintable(name + QStringLiteral(" must not introduce an icon asset or system")));
            for (const QChar ch : source) {
                if (ch.unicode() >= 0x2190 && ch.unicode() <= 0x2BFF) {
                    QVERIFY2(allowed.contains(ch.unicode()),
                             qPrintable(name + QStringLiteral(": a new symbol character ")
                                        + QString::number(ch.unicode(), 16)));
                }
            }
            auto it = escape.globalMatch(source);
            while (it.hasNext()) {
                const uint code = it.next().captured(1).toUInt(nullptr, 16);
                if (code >= 0x2190 && code <= 0x2BFF) {
                    QVERIFY2(allowed.contains(code),
                             qPrintable(name + QStringLiteral(": a new symbol escape ") + QString::number(code, 16)));
                }
            }
        }
    }
}

QTEST_MAIN(TstUiScreens)

#include "tst_ui_screens.moc"
