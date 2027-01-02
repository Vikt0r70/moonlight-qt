/*****************************************************************************
 * SeatHub fork - QML shell tests (audit F1/F2/F4/E9/E10, Plan 03-04's technique).
 *
 * QML has no compiler here: a syntax error, a missing property or a binding that
 * throws is invisible to the C++ build and only shows up when the client starts.
 * This suite loads every screen in `app/gui` that the SeatHub shell uses, and then
 * asserts the states the UI audit found missing actually render. Account, play and
 * settings screens have their own suites (tst_ui_account, tst_ui_play,
 * tst_ui_settings); this one keeps what belongs to the shell:
 *
 *   1. every shell screen instantiates (a QML error fails the test)
 *   2. `Metrics` really parses the generated tokens (F15), `Look` holds the new
 *      look's values, and no font file is in the repository
 *   3. the header, the balance pill, the menu and the signed-out notice
 *   4. the forced-update modal keeps `Update` tabbable and has no dismissal path (F4)
 *   5. the disabled action label stays legible (F5)
 *
 * What this suite cannot do: it cannot take a screenshot, cannot see a pixel, and
 * cannot put a real window on a screen. Loading and property inspection are the whole
 * of the evidence, and any claim about how the UI *looks* is out of scope here.
 *****************************************************************************/

#include "ui_fixture.h"

#include <QDirIterator>
#include <QQmlProperty>
#include <QStyleHints>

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
    void lostLiveUpdatesShowAStripWithTryNow();
    void theBalancePillPulsesOnALiveChange();
    void theSignedOutNoticeShowsOverWhicheverScreenIsCurrent();
    void theMainWindowHostsTheSignedOutNotice();
    void everyDeliberateExitAsksTheOneEndQuestion();
    void theMenuHasTheContractsEntriesInOrder();
    void menuPopupIsWideEnoughToShowItsThreeItems();
    void menuOpensOnSpaceMovesWithArrowsAndEscapeReturnsFocusToTheTrigger();
    void theShellRoutesTheRestoreStateToTheSplashNotToSignIn();
    void theTitleBarMovesAndSizesTheWindow();
    void theTitleBarWorksWhileAnUpdateIsRequired();
    void aWaitingAccountGetsItsOwnScreenWithoutAHeader();
    void aBlockedAccountGetsItsOwnScreen();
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
    void theLookHasTheContractsValues();
    void theFiguresOverThePictureKeepTheirColours();
    void missingFontsFallBackWithoutAnError();
    void noFontFileIsInTheRepository();
    void buttonsHaveTheDrawnSizes();
    void aDialogKeepsTheFocusInsideAndReturnsIt();
    void aReferenceIsCopiedAndSaysSo();
    void aToastShowsItsTextAndGoes();
    void theWindowFrameHeaderAndADialogDraw();
    void theMainWindowHasItsOwnFrame();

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
        QStringLiteral("Look.qml"),          QStringLiteral("SeatHubLogo.qml"),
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
                              QStringLiteral("TitleBar.qml"),
                              QStringLiteral("ResizeEdges.qml"),
                              QStringLiteral("SeatHubDialog.qml"),
                              QStringLiteral("NoticeStrip.qml"),
                              QStringLiteral("ErrorBox.qml"),
                              QStringLiteral("ReferenceRow.qml"),
                              QStringLiteral("SeatHubToast.qml"),
                              QStringLiteral("WaitingScreen.qml"),
                              QStringLiteral("BlockedScreen.qml"),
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
    QObject* wordmark = header->findChild<QObject*>(QStringLiteral("headerLogo"));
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
                                  QStringLiteral("streaming"), QStringLiteral("error") }) {
        QVERIFY2(shows(state, true), qPrintable(state + QStringLiteral(" must carry the header")));
    }

    // Sign-in and the restore splash never do, and nothing does before a customer is signed in.
    QVERIFY(!shows(QStringLiteral("signed_out"), false));
    QVERIFY(!shows(QStringLiteral("signed_out"), true));
    QVERIFY(!shows(QStringLiteral("restoring"), false));
    QVERIFY(!shows(QStringLiteral("restoring"), true));
    QVERIFY(!shows(QStringLiteral("home"), false));
    QVERIFY2(!shows(QStringLiteral("reconnecting"), true), "reconnecting has no header");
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
    QCOMPARE(value->property("font").value<QFont>().family(),
             engine.singletonInstance<QObject*>("SeatHub.Tokens", "Look")->property("monoFamily").toString());
    QCOMPARE(value->property("color").value<QColor>(), QColor(QStringLiteral("#ffffff")));
    QVERIFY(!findVisibleTextItem(pill.data(), QStringLiteral("last known")));
    QVERIFY(!findVisibleTextItem(pill.data(), QStringLiteral("Unavailable")));

    // low (10 minutes or fewer): warn colour, and a glyph so colour is not the only signal.
    client.setBalance(8, QStringLiteral("8 min"), false);
    value = findVisibleTextItem(pill.data(), QStringLiteral("8 min"));
    QVERIFY(value);
    QCOMPARE(value->property("color").value<QColor>(), QColor(QStringLiteral("#e9d542")));
    QVERIFY2(findVisibleTextItem(pill.data(), QStringLiteral("▲")),
             "a low balance must carry a glyph besides the colour");

    // critical (2 minutes or fewer): destructive colour, and a different glyph.
    client.setBalance(2, QStringLiteral("2 min"), false);
    value = findVisibleTextItem(pill.data(), QStringLiteral("2 min"));
    QVERIFY(value);
    QCOMPARE(value->property("color").value<QColor>(), QColor(QStringLiteral("#ea4f4f")));
    QVERIFY(findVisibleTextItem(pill.data(), QStringLiteral("◆")));

    // last known: the read failed but an earlier one succeeded. The value stays, muted, and says so.
    client.setBalance(8, QStringLiteral("8 min"), true);
    value = findVisibleTextItem(pill.data(), QStringLiteral("8 min"));
    QVERIFY2(value, "a failed read must not blank the balance");
    QCOMPARE(value->property("color").value<QColor>(), QColor(QStringLiteral("#9ba1ab")));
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

void TstUiScreens::lostLiveUpdatesShowAStripWithTryNow()
{
    // D-04; 10-UI-SPEC.md "Header": a strip under the header, with one action and no count of seconds.
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    client.setBalance(135, QStringLiteral("2 h 15 min"), false);
    QString error;
    QScopedPointer<QObject> header(instantiate(&engine, QStringLiteral("AppHeader.qml"), &error));
    QVERIFY2(header, qPrintable(error));
    QVERIFY(header->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    QObject* strip = header->findChild<QObject*>(QStringLiteral("liveStrip"));
    QVERIFY(strip);
    QVERIFY2(!effectivelyVisible(strip), "hidden while live updates arrive");
    QCOMPARE(header->property("height").toInt(), 64);

    client.setLiveUpdatesPaused(true);
    QVERIFY(effectivelyVisible(strip));
    QVERIFY(findVisibleTextItem(header.data(), QStringLiteral("Reconnecting to RentaPC")));
    QVERIFY2(header->property("height").toInt() > 64, "the header grows by the strip");
    QObject* tryNow = header->findChild<QObject*>(QStringLiteral("liveStripRetry"));
    QVERIFY(tryNow);
    QCOMPARE(tryNow->property("text").toString(), QStringLiteral("Try now"));
    QVERIFY(QMetaObject::invokeMethod(tryNow, "clicked"));
    QCOMPARE(client.retryNows(), 1);

    client.setLiveUpdatesPaused(false);
    QVERIFY(!effectivelyVisible(strip));
    QCOMPARE(header->property("height").toInt(), 64);

    for (const QString& name : { QStringLiteral("AppHeader.qml"), QStringLiteral("BalancePill.qml") }) {
        QVERIFY2(!readSource(guiDir() + QLatin1Char('/') + name).contains(QStringLiteral("retrySeconds")),
                 qPrintable(name + QStringLiteral(" must not count seconds")));
    }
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

namespace {

// A window written in a test, loaded as though it lay in app/gui, so that the parts resolve by name.
// It has drawn one frame when it is returned.
QQuickWindow* hostQml(QQmlEngine& engine, const QByteArray& body, QScopedPointer<QObject>& owner,
                      QString* error)
{
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport SeatHub.Tokens 1.0\n" + body,
                      QUrl::fromLocalFile(guiDir() + QStringLiteral("/Hosted.qml")));
    owner.reset(component.create());
    auto* window = qobject_cast<QQuickWindow*>(owner.data());
    if (!window) {
        *error = component.errorString();
        return nullptr;
    }
    window->show();
    if (!QTest::qWaitForWindowExposed(window)) {
        *error = QStringLiteral("the window was never exposed");
        return nullptr;
    }
    window->requestActivate();
    if (window->grabWindow().isNull()) {
        *error = QStringLiteral("the window drew no frame");
        return nullptr;
    }
    return window;
}

} // namespace

void TstUiScreens::theSignedOutNoticeShowsOverWhicheverScreenIsCurrent()
{
    // D-07, ADR-0067; 10-UI-SPEC.md "Dialog": it stays until its button or Esc.
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QScopedPointer<QObject> owner;
    QString error;
    QQuickWindow* window = hostQml(engine,
        "import QtQuick.Window\n"
        "Window { width: 960; height: 640; SignedOutNotice {} }\n",
        owner, &error);
    QVERIFY2(window, qPrintable(error));
    QObject* panel = window->findChild<QObject*>(QStringLiteral("signedOutPanel"));
    QVERIFY(panel);
    QVERIFY(panel->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    QVERIFY2(!effectivelyVisible(panel), "hidden by default");

    client.setSignedOutNotice(true);
    QTRY_VERIFY(effectivelyVisible(panel));
    QVERIFY(findVisibleTextItem(window, QStringLiteral("You were signed out")));
    QVERIFY(findVisibleTextItem(window, QStringLiteral(
        "You were signed out from another device or by RentaPC. Sign in again to continue.")));
    QObject* button = window->findChild<QObject*>(QStringLiteral("signedOutSignIn"));
    QVERIFY(button);
    QCOMPARE(button->property("text").toString(), QStringLiteral("Sign in"));
    QTRY_VERIFY(button->property("activeFocus").toBool());

    // The button and Esc both acknowledge; the notice itself waits for the client.
    QVERIFY(QMetaObject::invokeMethod(button, "clicked"));
    QCOMPARE(client.callCount(QStringLiteral("acknowledgeSignedOutNotice")), 1);
    QTest::keyClick(window, Qt::Key_Escape);
    QCOMPARE(client.callCount(QStringLiteral("acknowledgeSignedOutNotice")), 2);
    QVERIFY(effectivelyVisible(panel));

    client.setSignedOutNotice(false);
    QTRY_VERIFY(!effectivelyVisible(panel));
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

void TstUiScreens::theMenuHasTheContractsEntriesInOrder()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> menu(instantiate(&engine, QStringLiteral("SeatHubMenu.qml"), &error));
    QVERIFY2(menu, qPrintable(error));
    QVERIFY(menu->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    // The trigger is a real button with the accessible name `Menu`, tabbable, as high as the pill.
    QObject* trigger = menu->property("trigger").value<QObject*>();
    QVERIFY(trigger);
    QVERIFY(trigger->inherits("QQuickButton"));
    QVERIFY(trigger->property("activeFocusOnTab").toBool());
    QCOMPARE(menu->property("implicitHeight").toInt(), 34);

    // The contract's entries, in its order; the empty names are the two lines.
    QObject* popup = menu->property("menu").value<QObject*>();
    QVERIFY(popup);
    QStringList names;
    QStringList texts;
    for (int i = 0; i < popup->property("count").toInt(); ++i) {
        QQuickItem* entry = nullptr;
        QVERIFY(QMetaObject::invokeMethod(popup, "itemAt", Q_RETURN_ARG(QQuickItem*, entry), Q_ARG(int, i)));
        QVERIFY(entry);
        names.append(entry->objectName());
        texts.append(entry->property("text").toString());
    }
    QCOMPARE(names, QStringList({ QStringLiteral("menuItemHome"), QStringLiteral("menuItemProfile"),
                                  QStringLiteral("menuItemTopUp"), QStringLiteral("menuItemSettings"),
                                  QString(), QStringLiteral("menuItemSupport"),
                                  QStringLiteral("menuItemWebsite"), QStringLiteral("menuItemSignOut"),
                                  QString(), QStringLiteral("menuVersion") }));
    QCOMPARE(texts, QStringList({ QStringLiteral("Home"), QStringLiteral("Profile"),
                                  QStringLiteral("Top up"), QStringLiteral("Settings"), QString(),
                                  QStringLiteral("Contact support"), QStringLiteral("Open the website"),
                                  QStringLiteral("Sign out"), QString(),
                                  QStringLiteral("Version 9.9.9") }));

    auto entry = [&](const char* name) { return menu->findChild<QObject*>(QString::fromLatin1(name)); };
    QVERIFY2(!entry("menuVersion")->inherits("QQuickAbstractButton"), "the version is not a button");

    // The two that leave the app say so with the external-link mark; the others do not.
    QCOMPARE(entry("menuItemTopUp")->property("glyph").toString(), QStringLiteral("\u2197"));
    QCOMPARE(entry("menuItemWebsite")->property("glyph").toString(), QStringLiteral("\u2197"));
    for (const char* name : { "menuItemHome", "menuItemProfile", "menuItemSettings", "menuItemSupport",
                              "menuItemSignOut" }) {
        QVERIFY2(entry(name)->property("glyph").toString().isEmpty(), name);
    }

    // Each entry calls its function once, and only the facade: no address is built here.
    for (const char* name : { "menuItemHome", "menuItemProfile", "menuItemTopUp", "menuItemSettings",
                              "menuItemSupport", "menuItemWebsite", "menuItemSignOut" }) {
        QVERIFY2(QMetaObject::invokeMethod(entry(name), "triggered"), name);
    }
    QCOMPARE(client.callCount(QStringLiteral("closeSettings")), 1);
    QCOMPARE(client.callCount(QStringLiteral("closeProfile")), 1);
    QCOMPARE(client.profileOpens(), 1);
    QCOMPARE(client.topUps(), 1);
    QCOMPARE(client.settingsOpens(), 1);
    QCOMPARE(client.supportOpens(), 1);
    QCOMPARE(client.opened(), QStringList{ QStringLiteral("home") });
    QCOMPARE(client.signOuts(), 1);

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

// The forced-update window's facade with every state the window draws (D-35's duck-typed
// boundary). The shared FakeUpdates is frozen without a progress setter, so this one also
// drives the progress, the retries-used-up flag and the retry time.
class ForcedUpdateFake : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString state READ state NOTIFY changed)
    Q_PROPERTY(QVariantMap availableUpdate READ availableUpdate NOTIFY changed)
    Q_PROPERTY(int progress READ progress NOTIFY changed)
    Q_PROPERTY(QVariantMap failure READ failure NOTIFY changed)
    Q_PROPERTY(bool blockedBySession READ blockedBySession NOTIFY changed)
    Q_PROPERTY(bool readyToInstall READ readyToInstall NOTIFY changed)
    Q_PROPERTY(bool mandatory READ mandatory NOTIFY changed)
    Q_PROPERTY(bool exhausted READ exhausted NOTIFY changed)
    Q_PROPERTY(QString nextAttemptText READ nextAttemptText NOTIFY changed)

public:
    QString state() const { return m_state; }
    QVariantMap availableUpdate() const { return m_availableUpdate; }
    int progress() const { return m_progress; }
    QVariantMap failure() const { return m_failure; }
    bool blockedBySession() const { return false; }
    bool readyToInstall() const { return false; }
    bool mandatory() const { return m_mandatory; }
    bool exhausted() const { return m_exhausted; }
    QString nextAttemptText() const { return m_when; }

    void offerUpdate()
    {
        m_state = QStringLiteral("available");
        m_availableUpdate = QVariantMap{{QStringLiteral("version"), QStringLiteral("9.9.9")},
                                        {QStringLiteral("url"), QStringLiteral("https://example.invalid/x")},
                                        {QStringLiteral("sha256"), QString(64, QLatin1Char('a'))}};
        emit changed();
    }

    void variant(bool required, bool exhausted, const QString& state, const QString& when = {},
                 int progress = 0)
    {
        m_mandatory = required;
        m_exhausted = exhausted;
        m_state = state;
        m_when = when;
        m_progress = progress;
        m_failure = state == "failed"
            ? QVariantMap{{QStringLiteral("error"), QStringLiteral("The installer couldn't start, so try again.")},
                          {QStringLiteral("reference"), QStringLiteral("SUPPORT-REF")}}
            : QVariantMap{};
        emit changed();
    }

    Q_INVOKABLE bool openManualDownload() { return true; }
    Q_INVOKABLE bool tryAgain() { return true; }
    Q_INVOKABLE bool downloadUpdate() { return true; }
    Q_INVOKABLE bool installDownloaded() { return true; }

signals:
    void changed();

private:
    QString m_state = QStringLiteral("idle");
    QVariantMap m_availableUpdate;
    int m_progress = 0;
    QVariantMap m_failure;
    bool m_mandatory = true;
    bool m_exhausted = false;
    QString m_when;
};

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
    // 10-08: the one action of the available state is copy.md P-180's `Download and install`
    // (was `Update`).
    QVERIFY2(action->property("text").toString() == QStringLiteral("Download and install"),
             "the one action is Download and install");
    QVERIFY2(action->property("activeFocusOnTab").toBool(),
             "Update must be reachable by Tab (audit F4)");
    QCOMPARE(tabbables.size(), 1);
    QCOMPARE(tabbables.first(), action);

    // And nothing that could dismiss it: D-41 keeps every customer out of a streaming
    // session on a stale build, so no Cancel / Later / Close affordance may exist, and the
    // card owns the whole window while it is up. Only the labels a customer can press and the
    // title are checked: copy.md P-175's own sentence says RentaPC "will close" while the
    // installer runs.
    const QStringList forbidden = {QStringLiteral("Cancel"), QStringLiteral("Later"),
                                   QStringLiteral("Close"), QStringLiteral("Dismiss"),
                                   QStringLiteral("Skip"), QStringLiteral("Not now")};
    QStringList labels;
    labels << action->property("text").toString();
    QObject* title = modal->findChild<QObject*>(QStringLiteral("updateTitle"));
    QVERIFY2(title, "the window must show its title");
    labels << title->property("text").toString();
    for (const QString& text : labels) {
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
    // Exact authority: docs/spec/copy.md, "Update window" (P-173..P-187); 10-UI-SPEC.md U1.
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine; registerTokenSingletons(&engine);
    ForcedUpdateFake updates; updates.offerUpdate();
    QString error;
    QScopedPointer<QObject> modal(instantiate(&engine, "ForcedUpdateModal.qml", &error));
    QVERIFY2(modal, qPrintable(error));
    auto* item = qobject_cast<QQuickItem*>(modal.data()); QVERIFY(item);
    QQuickWindow window; window.resize(1100, 720); item->setParentItem(window.contentItem());
    QVERIFY(modal->setProperty("updates", QVariant::fromValue(static_cast<QObject*>(&updates))));
    window.show(); QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.requestActivate(); QVERIFY(QTest::qWaitForWindowActive(&window));
    window.grabWindow();

    const auto shows = [&](const QString& text) { return findVisibleTextItem(modal.data(), text) != nullptr; };
    const auto buttonTexts = [&]() {
        QStringList texts;
        for (QObject* node : modal->findChildren<QObject*>()) {
            QQuickItem* button = qobject_cast<QQuickItem*>(node);
            if (node->inherits("QQuickButton") && button != nullptr && button->isVisible()) {
                texts.append(node->property("text").toString());
            }
        }
        return texts;
    };

    // ready (available): P-173, P-174, P-175 and the one button Download and install.
    QVERIFY(shows("Update required"));
    QVERIFY(shows("Update RentaPC to continue"));
    QVERIFY(shows("Version 9.9.9 is required before starting a new session. RentaPC will close while the installer runs."));
    QCOMPARE(buttonTexts(), QStringList{"Download and install"});
    savePicture(&window, QStringLiteral("u1-ready"));

    // down: P-179 downloading, the bar, no buttons.
    updates.variant(true, false, "downloading", {}, 40);
    QVERIFY(shows("Downloading: 40%"));
    QCOMPARE(buttonTexts(), QStringList{});
    savePicture(&window, QStringLiteral("u1-down"));

    // check: P-179 checking at 100, the bar, no buttons.
    updates.variant(true, false, "verifying", {}, 100);
    QVERIFY(shows("Checking the download: 100%"));
    QCOMPARE(buttonTexts(), QStringList{});
    savePicture(&window, QStringLiteral("u1-check"));

    // install: P-179 starting the installer, no bar, no buttons.
    updates.variant(true, false, "installing");
    QVERIFY(shows(QStringLiteral("Starting the installer") + QChar(0x2026)));
    QCOMPARE(buttonTexts(), QStringList{});
    savePicture(&window, QStringLiteral("u1-install"));

    // failed: P-176 with the retry time, the failure and its reference, Try again and Download ↗.
    for (const auto& when : QStringList{"the next time you open it", "in about 90 minutes", "in about 3 hours"}) {
        updates.variant(true, false, "failed", when);
        QVERIFY(shows(QStringLiteral("The update didn't finish, so try again. RentaPC will also try %1.").arg(when)));
        QVERIFY(shows("The installer couldn't start, so try again."));
        QVERIFY(shows("SUPPORT-REF"));
        QTest::keyClick(&window, Qt::Key_Escape); QVERIFY(item->isVisible());
    }
    QCOMPARE(buttonTexts(), (QStringList{QStringLiteral("Try again"), QStringLiteral("Download \u2197")}));
    savePicture(&window, QStringLiteral("u1-failed"));

    // exhausted: P-177, primary Download ↗ and ghost Try again; the failure stays under its words
    // while the state is failed.
    updates.variant(true, true, "failed");
    QVERIFY(shows("RentaPC couldn't update itself, so download the new version and install it."));
    QTRY_VERIFY(modal->findChild<QObject*>("downloadAction"));
    QVERIFY(modal->findChild<QObject*>("updateAction"));
    QCOMPARE(buttonTexts(), (QStringList{QStringLiteral("Download \u2197"), QStringLiteral("Try again")}));
    savePicture(&window, QStringLiteral("u1-exhausted"));

    // ADR-0077: every offer is required, so a variant that reports it as not mandatory still
    // shows the window, never a Not now action, and cannot be dismissed.
    updates.variant(false, false, "available");
    QVERIFY(shows("Version 9.9.9 is required before starting a new session. RentaPC will close while the installer runs."));
    QTRY_VERIFY(modal->findChild<QQuickItem*>("updateAction"));
    QVERIFY(!modal->findChild<QObject*>("notNowAction"));
    QTest::keyClick(&window, Qt::Key_Escape); QVERIFY(item->isVisible());
    updates.variant(false, false, "failed"); QVERIFY(item->isVisible());
    QVERIFY(!modal->findChild<QObject*>("notNowAction"));
    updates.variant(true, false, "downloading", {}, 40); QVERIFY(item->isVisible());
    QVERIFY(shows("Downloading: 40%"));
}

void TstUiScreens::disabledActionLabelStaysLegible()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    QScopedPointer<QObject> owner;
    QString error;
    QQuickWindow* window = hostQml(engine,
        "Window { width: 400; height: 200\n"
        "  SeatHubButton { objectName: 'action'; x: 20; y: 20; text: 'Verify and continue' }\n"
        "}\n", owner, &error);
    QVERIFY2(window, qPrintable(error));
    auto* button = window->findChild<QQuickItem*>(QStringLiteral("action"));
    QVERIFY(button);
    button->setProperty("enabled", false);

    QObject* contentItem = button->property("contentItem").value<QObject*>();
    QObject* background = button->property("background").value<QObject*>();
    QVERIFY2(contentItem, "the button must draw its label through a contentItem");
    QVERIFY2(background, "the button must draw its own background");

    QObject* label = button->findChild<QObject*>(QStringLiteral("buttonLabel"));
    QVERIFY2(label, "the button must draw its label through a text item");

    // A disabled button keeps its colours and fades as a whole to 45%. The fill animates in
    // `Look.fast`, so read it the way it settles.
    QCOMPARE(button->opacity(), 0.45);
    QTRY_COMPARE(background->property("color").value<QColor>(), QColor(QStringLiteral("#e9ebee")));
    const QColor labelColor = label->property("color").value<QColor>();
    QCOMPARE(labelColor, QColor(QStringLiteral("#08090b")));

    // Disabled text may drop to 3:1 and no further, measured as drawn over the page.
    const QColor page(QStringLiteral("#08090b"));
    const auto drawn = [&page](const QColor& colour) {
        return QColor::fromRgbF(colour.redF() * 0.45 + page.redF() * 0.55,
                                colour.greenF() * 0.45 + page.greenF() * 0.55,
                                colour.blueF() * 0.45 + page.blueF() * 0.55);
    };
    const double ratio = contrastRatio(drawn(labelColor), drawn(background->property("color").value<QColor>()));
    QVERIFY2(ratio >= 3.0, qPrintable(QStringLiteral("disabled label contrast is %1:1")
                                          .arg(ratio, 0, 'f', 2)));

    // The focus ring: 2px of the accent, 2px outside the button, for keyboard focus only.
    button->setProperty("enabled", true);
    auto* ring = button->findChild<QQuickItem*>(QStringLiteral("focusRing"));
    QVERIFY(ring);
    QVERIFY(!ring->isVisible());
    button->forceActiveFocus(Qt::MouseFocusReason);
    QVERIFY(!ring->isVisible());
    button->setFocus(false);
    button->forceActiveFocus(Qt::TabFocusReason);
    QVERIFY(ring->isVisible());
    QCOMPARE(QQmlProperty::read(ring, QStringLiteral("border.width")).toInt(), 2);
    QCOMPARE(QQmlProperty::read(ring, QStringLiteral("border.color")).value<QColor>(),
             QColor(QStringLiteral("#e9d542")));
    QCOMPARE(ring->width(), button->width() + 8);
    QCOMPARE(ring->height(), button->height() + 8);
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

    // Once with Windows' frame and once with the flags `main.qml` sets for its own.
    const Qt::WindowFlags framed = Qt::Window;
    const Qt::WindowFlags frameless = Qt::Window | Qt::FramelessWindowHint
                                      | Qt::WindowMinMaxButtonsHint | Qt::WindowSystemMenuHint;
    for (const Qt::WindowFlags flags : { framed, frameless }) {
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
        window.setFlags(flags);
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
    QCOMPARE(qobject_cast<QQuickItem*>(pill)->height(), 34.0);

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

    // The menu: a 34px account button named `Menu`, the only tab stop in the header (the balance is data),
    // three items in order named by their words; the external-link mark is not read out.
    QObject* menu = header->findChild<QObject*>(QStringLiteral("seatHubMenu"));
    QVERIFY(menu);
    QObject* trigger = menu->property("trigger").value<QObject*>();
    QVERIFY(trigger);
    QCOMPARE(spokenName(trigger), QStringLiteral("Menu"));
    QCOMPARE(qobject_cast<QQuickItem*>(trigger)->height(), 34.0);
    COMPARE_TABS( QStringList{ QStringLiteral("Menu") });
    // The arrow beside the name is decoration only.
    QObject* menuGlyph = menu->findChild<QObject*>(QStringLiteral("menuGlyph"));
    QVERIFY(menuGlyph);
    QVERIFY(accessibleIgnored(menuGlyph));
    const QStringList items = { QStringLiteral("menuItemHome"), QStringLiteral("menuItemProfile"),
                                QStringLiteral("menuItemTopUp"), QStringLiteral("menuItemSettings"),
                                QStringLiteral("menuItemSupport"), QStringLiteral("menuItemWebsite"),
                                QStringLiteral("menuItemSignOut") };
    const QStringList itemNames = { QStringLiteral("Home"), QStringLiteral("Profile"),
                                    QStringLiteral("Top up"), QStringLiteral("Settings"),
                                    QStringLiteral("Contact support"), QStringLiteral("Open the website"),
                                    QStringLiteral("Sign out") };
    for (int i = 0; i < items.size(); ++i) {
        QObject* menuItem = menu->findChild<QObject*>(items.at(i));
        QVERIFY2(menuItem, qPrintable(items.at(i)));
        QCOMPARE(spokenName(menuItem), itemNames.at(i));
        QCOMPARE(accessibleRole(menuItem), int(QAccessible::MenuItem));
    }
    QObject* topUpItem = menu->findChild<QObject*>(QStringLiteral("menuItemTopUp"));
    {
        // The external-link mark on Top up is decoration, not read out.
        const QList<QObject*> rowGlyphs = deepChildren(topUpItem, QStringLiteral("rowGlyph"));
        QVERIFY2(!rowGlyphs.isEmpty(), qPrintable(where));
        for (QObject* glyph : rowGlyphs) {
            QVERIFY2(accessibleIgnored(glyph), "the external-link mark is decoration");
        }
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
        QScopedPointer<QObject> owner;
        QString error;
        QQuickWindow* window = hostQml(engine,
            "import QtQuick.Window\n"
            "Window { width: 960; height: 640; SignedOutNotice {} }\n",
            owner, &error);
        QVERIFY2(window, qPrintable(error));
        QObject* panel = window->findChild<QObject*>(QStringLiteral("signedOutPanel"));
        QVERIFY(panel);
        QVERIFY(panel->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
        QVERIFY(!isShown(panel));
        client.setSignedOutNotice(true);
        QTRY_VERIFY(isShown(panel));
        QObject* card = window->findChild<QObject*>(QStringLiteral("dialogCard"));
        QVERIFY(card);
        QCOMPARE(accessibleName(card), QStringLiteral("You were signed out"));
        QCOMPARE(accessibleRole(card), int(QAccessible::Dialog));
        QObject* button = window->findChild<QObject*>(QStringLiteral("signedOutSignIn"));
        QVERIFY(button);
        QCOMPARE(accessibleName(button), QStringLiteral("Sign in"));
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

void TstUiScreens::theLookHasTheContractsValues()
{
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    QObject* look = engine.singletonInstance<QObject*>("SeatHub.Tokens", "Look");
    QVERIFY2(look, "Look is not registered");

    QCOMPARE(look->property("page").value<QColor>(), QColor(QStringLiteral("#08090b")));
    QCOMPARE(look->property("accent").value<QColor>(), QColor(QStringLiteral("#e9d542")));
    QCOMPARE(look->property("danger").value<QColor>(), QColor(QStringLiteral("#ea4f4f")));
    // QML reads a name that starts with `on` as a signal handler where it is assigned, so these two
    // are checked to arrive as plain colours.
    QCOMPARE(look->property("onAccent").value<QColor>(), QColor(QStringLiteral("#08090b")));
    QCOMPARE(look->property("onPrimary").value<QColor>(), QColor(QStringLiteral("#08090b")));
    QCOMPARE(look->property("radiusCard").toInt(), 12);
    QCOMPARE(look->property("buttonHeight").toInt(), 44);

    QVariant points;
    QVERIFY(QMetaObject::invokeMethod(look, "pt", Q_RETURN_ARG(QVariant, points),
                                      Q_ARG(QVariant, QVariant(14.5))));
    QCOMPARE(points.toDouble(), 10.875);
}

void TstUiScreens::theFiguresOverThePictureKeepTheirColours()
{
    // The figures drawn over the streamed picture read `Tokens`, not `Look`, and keep their colours.
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    QObject* tokens = engine.singletonInstance<QObject*>("SeatHub.Tokens", "Tokens");
    QVERIFY(tokens);
    QCOMPARE(tokens->property("destructiveDefault").value<QColor>(),
             QColor(QStringLiteral("#ef4444")));
}

void TstUiScreens::missingFontsFallBackWithoutAnError()
{
    const QByteArray named = qgetenv("SEATHUB_FONTS_DIR");
    qunsetenv("SEATHUB_FONTS_DIR");
    const auto restore = qScopeGuard([&named]() {
        if (!named.isEmpty()) {
            qputenv("SEATHUB_FONTS_DIR", named);
        }
    });

    QQmlEngine engine;
    registerTokenSingletons(&engine);
    QObject* look = engine.singletonInstance<QObject*>("SeatHub.Tokens", "Look");
    QVERIFY2(look, "Look is not registered");

    QTemporaryDir empty;
    QVERIFY(empty.isValid());
    LookFonts::apply(look, empty.path());

    QCOMPARE(look->property("titleFamily").toString(), QStringLiteral("Segoe UI"));
    QCOMPARE(look->property("textFamily").toString(), QStringLiteral("Segoe UI"));
    QCOMPARE(look->property("monoFamily").toString(), QStringLiteral("Consolas"));
}

void TstUiScreens::noFontFileIsInTheRepository()
{
    // D-10: the new fonts are fetched and compiled in by the build, never committed.
    const QStringList names = { QStringLiteral("Satoshi"), QStringLiteral("Cabinet"),
                                QStringLiteral("GeistMono"), QStringLiteral("Chillax"),
                                QStringLiteral("Bespoke") };
    QDirIterator files(QDir::cleanPath(guiDir() + QStringLiteral("/..")), QDir::Files,
                       QDirIterator::Subdirectories);
    int seen = 0;
    while (files.hasNext()) {
        files.next();
        ++seen;
        for (const QString& name : names) {
            QVERIFY2(!files.fileName().contains(name, Qt::CaseInsensitive),
                     qPrintable(files.filePath()));
        }
    }
    QVERIFY2(seen > 100, "app/ was not walked");
}

void TstUiScreens::buttonsHaveTheDrawnSizes()
{
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    QScopedPointer<QObject> owner;
    QString error;
    QQuickWindow* window = hostQml(engine,
        "Window { width: 960; height: 640\n"
        "  Column {\n"
        "    SeatHubButton { objectName: 'normal'; text: 'Play' }\n"
        "    SeatHubButton { objectName: 'large'; size: 'large'; text: 'Sign in' }\n"
        "    SeatHubButton { objectName: 'small'; size: 'small'; text: 'Try now' }\n"
        "    SeatHubButton { objectName: 'off'; enabled: false; text: 'Play' }\n"
        "  }\n"
        "}\n", owner, &error);
    QVERIFY2(window, qPrintable(error));

    struct Drawn { const char* name; qreal height; qreal side; };
    for (const Drawn& drawn : { Drawn{ "normal", 44, 20 }, Drawn{ "large", 50, 20 },
                                Drawn{ "small", 36, 14 } }) {
        auto* button = window->findChild<QQuickItem*>(QLatin1String(drawn.name));
        QVERIFY2(button, drawn.name);
        auto* content = button->property("contentItem").value<QQuickItem*>();
        QVERIFY2(content, drawn.name);
        QCOMPARE(button->height(), drawn.height);
        QCOMPARE(button->property("leftPadding").toReal(), drawn.side);
        QCOMPARE(button->property("rightPadding").toReal(), drawn.side);
        QCOMPARE(button->implicitWidth(), content->implicitWidth() + 2 * drawn.side);
        QCOMPARE(button->opacity(), 1.0);
    }

    auto* off = window->findChild<QQuickItem*>(QStringLiteral("off"));
    QVERIFY(off);
    QCOMPARE(off->opacity(), 0.45);
}

void TstUiScreens::aDialogKeepsTheFocusInsideAndReturnsIt()
{
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    QScopedPointer<QObject> owner;
    QString error;
    QQuickWindow* window = hostQml(engine,
        "Window { width: 960; height: 640\n"
        "  SeatHubButton { objectName: 'outside'; text: 'Outside' }\n"
        "  SeatHubDialog {\n"
        "    objectName: 'dialog'; title: 'Sign out?'; text: 'You can sign in again at any time.'\n"
        "    actions: [\n"
        "      SeatHubButton { objectName: 'first'; text: 'Sign out' },\n"
        "      SeatHubButton { objectName: 'second'; text: 'Cancel'; variant: 'cancel' }\n"
        "    ]\n"
        "  }\n"
        "}\n", owner, &error);
    QVERIFY2(window, qPrintable(error));

    auto* outside = window->findChild<QQuickItem*>(QStringLiteral("outside"));
    QObject* dialog = window->findChild<QObject*>(QStringLiteral("dialog"));
    auto* first = window->findChild<QQuickItem*>(QStringLiteral("first"));
    auto* second = window->findChild<QQuickItem*>(QStringLiteral("second"));
    QVERIFY(outside && dialog && first && second);
    QVERIFY(!dialog->property("visible").toBool());

    outside->forceActiveFocus(Qt::TabFocusReason);
    QTRY_COMPARE(window->activeFocusItem(), outside);
    QSignalSpy dismissed(dialog, SIGNAL(dismissed()));

    dialog->setProperty("open", true);
    QVERIFY(dialog->property("visible").toBool());
    QTRY_COMPARE(window->activeFocusItem(), first);

    // Its dark ground starts below the title bar.
    auto* ground = window->findChild<QQuickItem*>(QStringLiteral("dialogBackdrop"));
    QVERIFY(ground);
    QCOMPARE(ground->mapToScene(QPointF(0, 0)).y(), 34.0);
    QCOMPARE(ground->width(), 960.0);
    QCOMPARE(ground->height(), 606.0);

    for (QQuickItem* expected : { second, first, second }) {
        QTest::keyClick(window, Qt::Key_Tab);
        QTRY_COMPARE(window->activeFocusItem(), expected);
    }
    for (QQuickItem* expected : { first, second }) {
        QTest::keyClick(window, Qt::Key_Backtab, Qt::ShiftModifier);
        QTRY_COMPARE(window->activeFocusItem(), expected);
    }

    QTest::keyClick(window, Qt::Key_Escape);
    QCOMPARE(dismissed.count(), 1);

    dialog->setProperty("open", false);
    QVERIFY(!dialog->property("visible").toBool());
    QTRY_COMPARE(window->activeFocusItem(), outside);

    dialog->setProperty("open", true);
    QVERIFY(dialog->property("visible").toBool());
    QTRY_COMPARE(window->activeFocusItem(), first);
}

void TstUiScreens::aReferenceIsCopiedAndSaysSo()
{
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;
    engine.rootContext()->setContextProperty(QStringLiteral("fake"), &client);
    QScopedPointer<QObject> owner;
    QString error;
    QQuickWindow* window = hostQml(engine,
        "Window { width: 960; height: 640\n"
        "  ReferenceRow { objectName: 'row'; client: fake; reference: 'SH-4F7KQ2' }\n"
        "}\n", owner, &error);
    QVERIFY2(window, qPrintable(error));

    auto* row = window->findChild<QQuickItem*>(QStringLiteral("row"));
    QObject* copy = window->findChild<QObject*>(QStringLiteral("copyReference"));
    QObject* code = window->findChild<QObject*>(QStringLiteral("referenceCode"));
    QVERIFY(row && copy && code);
    QCOMPARE(accessibleName(copy), QStringLiteral("Copy reference"));
    QCOMPARE(copy->property("width").toReal(), 28.0);
    QCOMPARE(copy->property("height").toReal(), 28.0);
    QCOMPARE(code->property("text").toString(), QStringLiteral("SH-4F7KQ2"));
    const qreal width = row->width();

    QVERIFY(QMetaObject::invokeMethod(copy, "clicked"));
    QCOMPARE(client.copied(), QStringList{ QStringLiteral("SH-4F7KQ2") });
    QCOMPARE(code->property("text").toString(), QStringLiteral("Copied"));
    QCOMPARE(row->width(), width);

    QTest::qWait(1500);
    QCOMPARE(code->property("text").toString(), QStringLiteral("Copied"));
    QTRY_COMPARE_WITH_TIMEOUT(code->property("text").toString(), QStringLiteral("SH-4F7KQ2"), 1500);
    QCOMPARE(row->width(), width);
}

void TstUiScreens::aToastShowsItsTextAndGoes()
{
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    QScopedPointer<QObject> owner;
    QString error;
    QQuickWindow* window = hostQml(engine,
        "Window { width: 960; height: 640\n"
        "  SeatHubButton { objectName: 'outside'; text: 'Outside' }\n"
        "  SeatHubToast { objectName: 'toast' }\n"
        "}\n", owner, &error);
    QVERIFY2(window, qPrintable(error));

    auto* outside = window->findChild<QQuickItem*>(QStringLiteral("outside"));
    QObject* toast = window->findChild<QObject*>(QStringLiteral("toast"));
    QObject* words = window->findChild<QObject*>(QStringLiteral("toastText"));
    QVERIFY(outside && toast && words);
    QVERIFY(!effectivelyVisible(words));
    outside->forceActiveFocus(Qt::TabFocusReason);
    QTRY_COMPARE(window->activeFocusItem(), outside);

    QVERIFY(QMetaObject::invokeMethod(toast, "show", Q_ARG(QVariant, QStringLiteral("Signed out"))));
    QVERIFY(effectivelyVisible(words));
    QCOMPARE(words->property("text").toString(), QStringLiteral("Signed out"));
    QCOMPARE(window->activeFocusItem(), outside);

    // A second text replaces the first and gets its own full stay.
    QTest::qWait(1000);
    QVERIFY(QMetaObject::invokeMethod(toast, "show", Q_ARG(QVariant, QStringLiteral("PC placed on hold"))));
    QCOMPARE(words->property("text").toString(), QStringLiteral("PC placed on hold"));
    QTest::qWait(1900);
    QVERIFY(effectivelyVisible(words));
    QTRY_VERIFY_WITH_TIMEOUT(!effectivelyVisible(words), 2000);
    QCOMPARE(window->activeFocusItem(), outside);
}

void TstUiScreens::theTitleBarMovesAndSizesTheWindow()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    QScopedPointer<QObject> owner;
    QString error;
    QQuickWindow* window = hostQml(engine,
        "import QtQuick.Window\n"
        "Window { id: win; width: 960; height: 640\n"
        "  flags: Qt.Window | Qt.FramelessWindowHint | Qt.WindowMinMaxButtonsHint\n"
        "  TitleBar { objectName: 'bar'; window: win; anchors.left: parent.left; anchors.right: parent.right }\n"
        "}\n",
        owner, &error);
    QVERIFY2(window, qPrintable(error));

    auto* bar = window->findChild<QQuickItem*>(QStringLiteral("bar"));
    auto* minimise = window->findChild<QQuickItem*>(QStringLiteral("minimiseButton"));
    auto* maximise = window->findChild<QQuickItem*>(QStringLiteral("maximiseButton"));
    auto* close = window->findChild<QQuickItem*>(QStringLiteral("closeButton"));
    QVERIFY(bar && minimise && maximise && close);
    QCOMPARE(bar->height(), 34.0);
    QCOMPARE(accessibleName(minimise), QStringLiteral("Minimise"));
    QCOMPARE(accessibleName(maximise), QStringLiteral("Maximise"));
    QCOMPARE(accessibleName(close), QStringLiteral("Close"));

    auto press = [&](QQuickItem* item) {
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                          item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint());
    };

    press(maximise);
    QTRY_COMPARE_WITH_TIMEOUT(window->visibility(), QWindow::Maximized, 5000);
    QTRY_COMPARE(accessibleName(maximise), QStringLiteral("Restore"));
    QVERIFY(!window->grabWindow().isNull());
    press(maximise);
    QTRY_COMPARE_WITH_TIMEOUT(window->visibility(), QWindow::Windowed, 5000);

    // A double click on the bar does the same, both ways.
    QVERIFY(!window->grabWindow().isNull());
    QTest::mouseDClick(window, Qt::LeftButton, Qt::NoModifier, QPoint(window->width() / 2, 17));
    QTRY_COMPARE_WITH_TIMEOUT(window->visibility(), QWindow::Maximized, 5000);
    QVERIFY(!window->grabWindow().isNull());
    QTest::qWait(QGuiApplication::styleHints()->mouseDoubleClickInterval() + 50);
    QTest::mouseDClick(window, Qt::LeftButton, Qt::NoModifier, QPoint(window->width() / 2, 17));
    QTRY_COMPARE_WITH_TIMEOUT(window->visibility(), QWindow::Windowed, 5000);

    window->showFullScreen();
    QTRY_VERIFY_WITH_TIMEOUT(!bar->isVisible(), 5000);
    window->showNormal();
    QTRY_VERIFY_WITH_TIMEOUT(bar->isVisible(), 5000);

    QVERIFY(!window->grabWindow().isNull());
    press(minimise);
    QTRY_COMPARE_WITH_TIMEOUT(window->visibility(), QWindow::Minimized, 5000);
    window->showNormal();
    QTRY_COMPARE_WITH_TIMEOUT(window->visibility(), QWindow::Windowed, 5000);

    QVERIFY(!window->grabWindow().isNull());
    press(close);
    QTRY_VERIFY_WITH_TIMEOUT(!window->isVisible(), 5000);
}

void TstUiScreens::theTitleBarWorksWhileAnUpdateIsRequired()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeUpdates updates;
    QScopedPointer<QObject> owner;
    QString error;
    QQuickWindow* window = hostQml(engine,
        "import QtQuick.Window\n"
        "Window { id: win; width: 960; height: 640; property int reached: 0\n"
        "  flags: Qt.Window | Qt.FramelessWindowHint | Qt.WindowMinMaxButtonsHint\n"
        "  MouseArea { anchors.fill: parent; onClicked: win.reached++ }\n"
        "  TitleBar { window: win; anchors.left: parent.left; anchors.right: parent.right }\n"
        "  ForcedUpdateModal { objectName: 'modal' }\n"
        "}\n",
        owner, &error);
    QVERIFY2(window, qPrintable(error));

    auto* modal = window->findChild<QQuickItem*>(QStringLiteral("modal"));
    QVERIFY(modal);
    QVERIFY(modal->setProperty("updates", QVariant::fromValue(static_cast<QObject*>(&updates))));
    updates.offerUpdate();
    QTRY_VERIFY(modal->isVisible());
    QVERIFY(!window->grabWindow().isNull());

    // Below the bar nothing behind the update window is reached.
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, QPoint(40, 200));
    QCOMPARE(window->property("reached").toInt(), 0);

    auto press = [&](const char* name) {
        auto* item = window->findChild<QQuickItem*>(QString::fromLatin1(name));
        QVERIFY2(item, name);
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                          item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint());
    };
    press("minimiseButton");
    QTRY_COMPARE_WITH_TIMEOUT(window->visibility(), QWindow::Minimized, 5000);
    window->showNormal();
    QTRY_COMPARE_WITH_TIMEOUT(window->visibility(), QWindow::Windowed, 5000);
    QVERIFY(!window->grabWindow().isNull());
    press("closeButton");
    QTRY_VERIFY_WITH_TIMEOUT(!window->isVisible(), 5000);
}

void TstUiScreens::aWaitingAccountGetsItsOwnScreenWithoutAHeader()
{
    // `main.qml` needs the real facade type, so the routing is read as source.
    const QString main = readSource(guiDir() + QStringLiteral("/main.qml"));
    // Decided before the switch, so neither Settings nor the profile can stand in for it.
    const QRegularExpression waiting(QStringLiteral(
        "if \\(state === \"home\" && seatHub\\.accountWaiting\\)\\s+return waitingComponent\\s+switch"));
    QVERIFY(main.contains(waiting));
    QVERIFY(main.contains(QStringLiteral("!(seatHub.appState === \"home\" && seatHub.accountWaiting)")));
    QVERIFY(main.contains(QStringLiteral("function onAccountWaitingChanged()")));
    QVERIFY(main.contains(QStringLiteral("WaitingScreen {")));

    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;
    // Without a username the screen still reads the account and shows nothing yet.
    client.setAccount(QStringLiteral("player1"), QStringLiteral("player1@example.com"),
                      QStringLiteral("+962 79 000 0000"), true);
    engine.rootContext()->setContextProperty(QStringLiteral("fake"), &client);

    QScopedPointer<QObject> owner;
    QString error;
    QQuickWindow* window = hostQml(engine,
        "import QtQuick.Window\n"
        "Window { width: 960; height: 640; WaitingScreen { anchors.fill: parent; client: fake } }\n",
        owner, &error);
    QVERIFY2(window, qPrintable(error));
    QCOMPARE(client.callCount(QStringLiteral("loadContact")), 1);
    for (const char* words : { "Your account is waiting for activation",
                               "This page opens by itself when your account is active." }) {
        QVERIFY2(findVisibleTextItem(window, QString::fromLatin1(words)), words);
    }
    QObject* message = window->findChild<QObject*>(QStringLiteral("waitingMessage"));
    QObject* signOut = window->findChild<QObject*>(QStringLiteral("waitingSignOut"));
    QVERIFY(message && signOut);
    QCOMPARE(message->property("text").toString(), QStringLiteral("Message us on WhatsApp"));
    QCOMPARE(signOut->property("text").toString(), QStringLiteral("Sign out"));
    QVERIFY(QMetaObject::invokeMethod(message, "clicked"));
    QCOMPARE(client.activationOpens(), 1);
    QVERIFY(QMetaObject::invokeMethod(signOut, "clicked"));
    QCOMPARE(client.signOuts(), 1);
}

void TstUiScreens::aBlockedAccountGetsItsOwnScreen()
{
    const QString main = readSource(guiDir() + QStringLiteral("/main.qml"));
    QVERIFY(main.contains(QRegularExpression(QStringLiteral("case \"blocked\":\\s+return blockedComponent"))));
    QVERIFY(main.contains(QStringLiteral("BlockedScreen {")));
    const QRegularExpression rule(
        QStringLiteral("function showsHeader\\(state, signedIn\\) \\{(.*?)\\n    \\}"),
        QRegularExpression::DotMatchesEverythingOption);
    QVERIFY(!rule.match(main).captured(1).contains(QStringLiteral("blocked")));

    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;
    client.setBlocked(QStringLiteral("<b>Shared password</b>"), QStringLiteral("SH-7D3MKE"));
    engine.rootContext()->setContextProperty(QStringLiteral("fake"), &client);

    QScopedPointer<QObject> owner;
    QString error;
    QQuickWindow* window = hostQml(engine,
        "import QtQuick.Window\n"
        "Window { width: 960; height: 640; BlockedScreen { anchors.fill: parent; client: fake } }\n",
        owner, &error);
    QVERIFY2(window, qPrintable(error));
    // The server's reason is shown as it was sent, never as markup.
    for (const char* words : { "This account is blocked", "<b>Shared password</b>", "SH-7D3MKE",
                               "If you think this is a mistake, contact RentaPC support." }) {
        QVERIFY2(findVisibleTextItem(window, QString::fromLatin1(words)), words);
    }
    QObject* reason = window->findChild<QObject*>(QStringLiteral("blockedReason"));
    QVERIFY(reason);
    QCOMPARE(reason->property("textFormat").toInt(), int(Qt::PlainText));

    QObject* support = window->findChild<QObject*>(QStringLiteral("blockedSupport"));
    QObject* other = window->findChild<QObject*>(QStringLiteral("blockedOtherAccount"));
    QVERIFY(support && other);
    QCOMPARE(support->property("text").toString(), QStringLiteral("Contact support"));
    QCOMPARE(other->property("text").toString(), QStringLiteral("Use another account"));
    QVERIFY(QMetaObject::invokeMethod(support, "clicked"));
    QCOMPARE(client.supportOpens(), 1);
    QVERIFY(QMetaObject::invokeMethod(other, "clicked"));
    QCOMPARE(client.callCount(QStringLiteral("useAnotherAccount")), 1);
}

// The frame, the header and one dialog in the whole window, at the usual and the smallest size. The
// pictures are saved only when SEATHUB_LOOK_DIR names a folder. Name and numbers are made up.
void TstUiScreens::theWindowFrameHeaderAndADialogDraw()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    const QList<QSize> sizes{ QSize(1100, 720), QSize(960, 640) };
    const QStringList states{ QStringLiteral("frame"), QStringLiteral("header"), QStringLiteral("dialog") };

    for (const QSize& size : sizes) {
        for (const QString& state : states) {
            QQmlEngine engine;
            registerTokenSingletons(&engine);
            FakeShellClient client;
            client.setIdentity(QStringLiteral("player"));
            client.setAccount(QStringLiteral("player"), QStringLiteral("player@example.com"), QString(), true);
            client.setBalance(135, QStringLiteral("2 h 15 min"), false);

            const QByteArray screen = state == QLatin1String("dialog")
                ? QByteArray("SeatHubDialog {\n"
                             "  title: 'You were signed out'\n"
                             "  text: 'You were signed out from another device or by RentaPC. Sign in again to continue.'\n"
                             "  actions: [ SeatHubButton { text: 'Sign in' } ]\n"
                             "  open: true\n"
                             "}")
                : QByteArray();

            LookWindow host;
            QVERIFY2(host.show(engine, &client, screen, state != QLatin1String("frame"), size),
                     qPrintable(host.error));

            auto* titleBar = host.window->findChild<QQuickItem*>(QStringLiteral("titleBar"));
            QVERIFY(titleBar);
            QCOMPARE(titleBar->height(), 34.0);
            QCOMPARE(titleBar->width(), qreal(size.width()));

            if (state != QLatin1String("frame")) {
                auto* header = host.window->findChild<QQuickItem*>(QStringLiteral("appHeader"));
                QVERIFY(header);
                QCOMPARE(header->height(), 64.0);
                QCOMPARE(header->mapToScene(QPointF(0, 0)).y(), 34.0);
            }
            if (state == QLatin1String("dialog")) {
                auto* card = host.window->findChild<QQuickItem*>(QStringLiteral("dialogCard"));
                auto* backdrop = host.window->findChild<QQuickItem*>(QStringLiteral("dialogBackdrop"));
                QVERIFY(card && backdrop);
                QTRY_COMPARE(backdrop->mapToScene(QPointF(0, 0)).y(), 34.0);
                QTRY_COMPARE(card->width(), 420.0);
            }

            savePicture(host.window, state);
        }
    }
}

// The app's own window draws its frame itself: `main.qml` instantiates the real SeatHubClient, so its
// source is read rather than loaded.
void TstUiScreens::theMainWindowHasItsOwnFrame()
{
    const QString source = readSource(guiDir() + QStringLiteral("/main.qml"));
    QVERIFY2(!source.isEmpty(), "main.qml must be readable");
    QVERIFY(source.contains(QStringLiteral("Qt.FramelessWindowHint")));
    QVERIFY(source.contains(QStringLiteral("Qt.WindowMinMaxButtonsHint")));
    QCOMPARE(source.count(QStringLiteral("TitleBar {")), 1);
    QCOMPARE(source.count(QStringLiteral("ResizeEdges {")), 1);
    QVERIFY(source.contains(QStringLiteral("property alias shellContent: shellArea")));

    const QString qrcText = readSource(guiDir() + QStringLiteral("/../qml.qrc"));
    QVERIFY(qrcText.contains(QStringLiteral("gui/TitleBar.qml")));
    QVERIFY(qrcText.contains(QStringLiteral("gui/ResizeEdges.qml")));
}

QTEST_MAIN(TstUiScreens)

#include "tst_ui_screens.moc"
