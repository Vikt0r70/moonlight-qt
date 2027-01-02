/*****************************************************************************
 * QML shell tests: Home, Starting (the connecting screen) and the error view.
 * The stand-ins and helpers are in `ui_fixture.h`.
 *****************************************************************************/

#include "ui_fixture.h"

#include <functional>

using namespace UiFixture;

// The members plan 10-05 adds to SeatHubClient, on top of the fixture's stand-in.
class PlayClient : public UiFixture::FakeShellClient
{
    Q_OBJECT
    Q_PROPERTY(QVariantMap errorCard READ errorCard NOTIFY playChanged)
    Q_PROPERTY(bool holdEndedByFault READ holdEndedByFault NOTIFY playChanged)
    Q_PROPERTY(bool holdEndedByFaultPaid READ holdEndedByFaultPaid NOTIFY playChanged)
    Q_PROPERTY(QVariantMap endHoldState READ endHoldState NOTIFY playChanged)
    Q_PROPERTY(bool cancelBusy READ cancelBusy NOTIFY playChanged)
    Q_PROPERTY(QString streamSummary READ streamSummary NOTIFY playChanged)
    Q_PROPERTY(QString returnHoldKind READ returnHoldKind NOTIFY playChanged)
    // The fixture's refusal has no status code. This one shadows it and adds the code.
    Q_PROPERTY(QVariantMap failure READ playFailure NOTIFY playFailureChanged)

public:
    PlayClient()
    {
        connect(this, &UiFixture::FakeShellClient::failureChanged, this,
                &PlayClient::playFailureChanged);
    }

    QVariantMap errorCard() const { return m_errorCard; }
    bool holdEndedByFault() const { return m_faultHold; }
    bool holdEndedByFaultPaid() const { return m_faultHoldPaid; }
    QVariantMap endHoldState() const { return m_endHoldState; }
    bool cancelBusy() const { return m_cancelBusy; }
    QString streamSummary() const { return m_streamSummary; }
    QString returnHoldKind() const { return m_returnHoldKind; }
    QStringList cardActions() const { return m_cardActions; }

    QVariantMap playFailure() const
    {
        QVariantMap map = failure();
        if (m_statusCode > 0) {
            map.insert(QStringLiteral("statusCode"), m_statusCode);
        }
        return map;
    }
    void setRefusal(const QString& message, const QString& reference, int statusCode)
    {
        m_statusCode = statusCode;
        setFailure(message, reference);
    }
    void setErrorCard(const QVariantMap& card)
    {
        m_errorCard = card;
        emit playChanged();
    }
    void setHoldEndedByFault(bool ended, bool paid)
    {
        m_faultHold = ended;
        m_faultHoldPaid = paid;
        emit playChanged();
    }
    void setEndHoldState(bool busy, const QString& error = QString(),
                         const QString& reference = QString())
    {
        m_endHoldState = {{QStringLiteral("busy"), busy},
                          {QStringLiteral("error"), error},
                          {QStringLiteral("reference"), reference}};
        emit playChanged();
    }
    void setCancelBusy(bool busy)
    {
        m_cancelBusy = busy;
        emit playChanged();
    }
    void setStreamSummary(const QString& summary)
    {
        m_streamSummary = summary;
        emit playChanged();
    }
    void setReturnHoldKind(const QString& kind)
    {
        m_returnHoldKind = kind;
        emit playChanged();
    }

    Q_INVOKABLE void errorCardAction(const QString& key) { m_cardActions.append(key); }

signals:
    void playChanged();
    void playFailureChanged();

private:
    QVariantMap m_errorCard;
    QVariantMap m_endHoldState{{QStringLiteral("busy"), false},
                               {QStringLiteral("error"), QString()},
                               {QStringLiteral("reference"), QString()}};
    QStringList m_cardActions;
    QString m_streamSummary;
    QString m_returnHoldKind = QStringLiteral("charged");
    int m_statusCode = 0;
    bool m_faultHold = false;
    bool m_faultHoldPaid = false;
    bool m_cancelBusy = false;
};

class TstUiPlay : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void reconnectingScreenShowsTheCopyAndStopTryingWorks();
    void homeScreenRendersEachHomeState();
    void homePlayNeverReadsResumeSessionWhateverTheFacadeClaims();
    void noCustomerResumeAfterRestart();
    void homeHoldActionsWorkWhileTheAccountLoadsIsReadyOrFailed();
    void homeResumeIsBusyAndEndHoldStaysPressableWhileAResumeWaits();
    void homePlayStartsANewSessionWithoutAHold();
    // 10-04: Home in the new look (10-UI-SPEC S6 and D3).
    void homeShowsTheDrawnPartForEachState();
    void onlyALowBalanceOffersTopUp();
    void aPlayPauseLocksPlay();
    void aFaultEndingShowsItsCardInsteadOfHome();
    void anEarlyPressOnPlayWaitsForTheAccount();
    void endHoldStaysOpenUntilTheServerAnswers();
    void theBottomLineShowsTheSettingsAndOpensThem();
    void homeShowsTheEnglishNewsOnly();
    void homePictures();
    void homePlayIsBusyWhileThePreviousSessionEnds();
    void homeResumeFitsTheSmallestWindow();
    void homeShowsTheServersRefusalVerbatimWithAQuietTopUpBeneathPlay();
    void noHomeStateRendersACountAQueuePositionOrANotifyControl();
    void homeWrapsLongSentencesAndNeverBreaksAReference();
    void homeScreenRendersTheSessionEndReason();
    void homeScreenShowsTheHeldPcWithResumeOnPlayAndEndHold();
    void homeEndHoldAsksFirstAndNeverSpeaksAboutPlay();
    void homeEndHoldMinimumPopupShowsMinimumAndSendsConsentForTheShownHold();
    void homeEndHoldPlainPopupIsBoundToItsShownHoldAndRejectsStaleValues();
    void cancelUnconfirmedIsVisible();
    void connectingShowsNoControlsForAResume();
    void connectingCancelStaysPutWhenTheQueueLineAppears();
    // 08-04 T1 / ADR-0203 AD-8: the controls each start path allows, the boot Cancel warning, the
    // seat-hold popup and its four lengths, the busy and error states, and the held seat.
    void connectingShowsExactlyTheControlsItsStartPathAllows();
    void connectingBootCancelWarnsFirstAndSendsNothingUntilConfirmed();
    void staleBootCancelConfirmationSendsNothing();
    void pairedStartHidesCancel();
    void pairingWhileTheWarningIsOpenClosesIt();
    void aFastStartShowsNoCancelBeforeOrAfterPairing();
    void aResumeShowsNoCancel();
    void anAttributedQueueWakeShowsTheFeeConfirmation();
    void aQueueWaitWithNoWakeCancelsWithoutAQuestion();
    void connectingSeatHoldPopupOffersTheFourLengthsAndSendsTheOnePressed();
    void recoveredWaitPopupBindsItsShownSnapshotAndRejectsStaleTerms();
    void theHeldQueueWaitReleaseShowsTheFeeWhenItApplies();
    void aHeldWaitPopupShownFreeReopensWithTheFeeWhenItApplies();
    void aPassiveRecoveredHeldWaitShowsOnlyEndHold();
    void connectingSeatHoldBusyDisablesCancelAndHold();
    void connectingSeatHeldReadsTheChosenLengthInBothLanguages();
    void connectingSeatHoldRefusalShowsTheServersSentenceAndStaysPut();
    void homePlayUnlocksWhenTheAccountReadFails();
    void homeShowsTheHoldEndedSentence();
    void homeShowsTheLivePublicContentAsPlainText();
    void homeHidesPriorPublicCopyWhileTheNextReadLoadsAndOnFailure();
    void homeKeepsPlayReachableAtTheMinimumSizeWithLongPublicCopy();
    void homeScrollBarDoesNotCoverWrappedCopy();
    void homeKeyboardScrollsOverflowCopyAndKeepsPlayReachable();
    void homeTabChainEntersOverflowCopyWithoutForcingIt();
    void homeFocusLeavesVanishingCopyForPlay();
    void connectFailureShowsMoonlightsTextVerbatim();
    // v2.0 03-06 (REQ-CUST01): the bilingual outcome and Contact support.
    void aFailedWaitShowsTheArabicLineUnmirroredWithContactSupport();
    void anOutageWaitOffersTryAgainAndNoContactSupport();
    void anEmptyArabicLineLeavesNoGap();
    void waitingShowsNoQueuePositionOrCount();
    void waitingShowsTheCustomersPlaceInBothLanguages();
    void homeNoLongerCarriesTheBalanceElement();
    void aRecoveredWaitingSeatOffersTheOneEndHold();
    void theStepperDrawsThreeStagesFromTheFacadesStageAndNothingElse();
    void theStepperMarksTheStageThatWasActiveFailedWithAMarkOfItsOwn();
    void connectingShowsCancelWhileItGoesAndTheNamedStallWhenItStops();
    void aReturnOverTheLimitOffersContactSupport();
    void theFailedScreenWithTheSentenceFitsEveryTextAtBothSizes();
    void theFailedScreenWithoutTheSentenceKeepsItsColumn();
    void aStalledConnectOffersTryAgainAndBackToHomeAndNoOtherRig();
    void aStalledConnectWrapsTheLongestSentenceAndNeverBreaksAReference();
    void theErrorViewShowsThreeKindsOfSentenceAsTheyAreAndDrawsNoBareReferenceLabel();
    void playScreensHaveSpecStates();

private:
    // The per-screen halves of the spec-states test, each run at both desktop sizes. A QVERIFY
    // inside one returns from it only, so the slot checks `currentTestFailed()` after each.
    void checkHomeAt(const QSize& size);
    void checkErrorViewAt(const QSize& size);
    void checkStartingAt(const QSize& size);
};

void TstUiPlay::initTestCase()
{
    QVERIFY2(!guiDir().isEmpty(), "app/gui could not be located from the test binary");
    QQuickStyle::setStyle(QStringLiteral("Basic"));
}

void TstUiPlay::reconnectingScreenShowsTheCopyAndStopTryingWorks()
{
    // Plan 261228-gny task 10: the reconnecting screen shows the exact English and Arabic lines
    // from copy.md (Reconnect), has one action, `Stop trying`, and no Cancel, Hold my seat or End
    // hold. It is the `reconnecting` state's own screen in main.qml: the stream window has gone,
    // and it disappears when the picture is back (the state returns to `streaming`).
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    client.setAppState(QStringLiteral("reconnecting"));
    const QString hostQml = QStringLiteral(
        "import QtQuick\n"
        "import QtQuick.Window\n"
        "import \"%1\"\n"
        "Window {\n"
        "    id: host\n"
        "    width: 960; height: 640; visible: true\n"
        "    property var shell: null\n"
        "    Loader {\n"
        "        id: viewLoader\n"
        "        objectName: \"realLoader\"\n"
        "        anchors.fill: parent\n"
        "        sourceComponent: host.shell && host.shell.appState === \"reconnecting\"\n"
        "                         ? (host.shell.inSettings ? settingsComponent\n"
        "                            : host.shell.inProfile ? profileComponent : reconnectingComponent)\n"
        "                         : streamingComponent\n"
        "    }\n"
        "    Component { id: reconnectingComponent; ReconnectingScreen { client: host.shell } }\n"
        "    Component { id: profileComponent; Item { objectName: \"profilePlaceholder\" } }\n"
        "    Component { id: settingsComponent; Item { objectName: \"settingsPlaceholder\" } }\n"
        "    Component { id: streamingComponent; Item { objectName: \"streamingPlaceholder\" } }\n"
        "}\n").arg(QUrl::fromLocalFile(guiDir()).toString());
    QQmlComponent hostComponent(&engine);
    hostComponent.setData(hostQml.toUtf8(), QUrl::fromLocalFile(guiDir() + QStringLiteral("/Host.qml")));
    QScopedPointer<QObject> host(hostComponent.create());
    QVERIFY2(host, qPrintable(hostComponent.errorString()));
    auto* hostWindow = qobject_cast<QQuickWindow*>(host.data());
    QVERIFY(hostWindow);
    hostWindow->show();
    hostWindow->requestActivate();
    QVERIFY(QTest::qWaitForWindowExposed(hostWindow));
    host->setProperty("shell", QVariant::fromValue(static_cast<QObject*>(&client)));
    QObject* loader = host->findChild<QObject*>(QStringLiteral("realLoader"));
    QVERIFY(loader);
    QObject* screen = nullptr;
    QTRY_VERIFY((screen = loader->property("item").value<QObject*>()) != nullptr);
    QVERIFY(screen);
    hostWindow->requestActivate();

    auto textOf = [&](const QString& name) {
        QObject* item = screen->findChild<QObject*>(name);
        return item ? item->property("text").toString() : QString();
    };
    QCOMPARE(textOf(QStringLiteral("reconnectingTitle")),
             QStringLiteral("Connection lost"));
    QCOMPARE(textOf(QStringLiteral("reconnectingTitleArabic")),
             QStringLiteral("انقطع الاتصال"));
    QCOMPARE(textOf(QStringLiteral("reconnectingBody")),
             QStringLiteral("Getting you back to your PC. This can take up to 2 minutes."));
    QCOMPARE(textOf(QStringLiteral("reconnectingBodyArabic")),
             QStringLiteral("نحاول إعادتك إلى جهازك. قد يستغرق ذلك حتى دقيقتين."));
    QCOMPARE(textOf(QStringLiteral("reconnectingNote")),
             QStringLiteral("If we get you back, this time counts as play."));
    QCOMPARE(textOf(QStringLiteral("reconnectingNoteArabic")),
             QStringLiteral("إذا عدت إلى اللعب، يُحتسب هذا الوقت ضمن وقت اللعب."));
    QCOMPARE(textOf(QStringLiteral("stopTryingButtonEnglish")),
             QStringLiteral("Stop trying"));
    QCOMPARE(textOf(QStringLiteral("stopTryingButtonArabic")),
             QStringLiteral("إيقاف المحاولة"));

    // One action only. No Cancel, Hold my seat or End hold, and no such wording anywhere.
    QObject* stopButton = buttonNamed(screen, QStringLiteral("stopTryingButton"));
    QVERIFY2(stopButton, "Reconnecting must carry Stop trying");
    QCOMPARE(visibleButtons(screen), QList<QObject*>({ stopButton }));
    QVERIFY2(!screen->findChild<QObject*>(QStringLiteral("cancelButton")),
             "Reconnecting must not carry a Cancel control");
    QVERIFY2(!screen->findChild<QObject*>(QStringLiteral("keepHoldButton")),
             "Reconnecting must not carry Hold my seat");
    QVERIFY2(!screen->findChild<QObject*>(QStringLiteral("endHoldButton")),
             "Reconnecting must not carry End hold");
    const QStringList forbidden = { QStringLiteral("Cancel"), QStringLiteral("Hold my seat"),
                                    QStringLiteral("End hold") };
    for (QObject* child : screen->findChildren<QObject*>()) {
        const QString text = child->property("text").toString();
        for (const QString& word : forbidden) {
            QVERIFY2(!text.contains(word, Qt::CaseInsensitive),
                     qPrintable(word + QStringLiteral(" must not appear on Reconnecting")));
        }
    }

    // main.qml gives `reconnecting` this screen under the signed-in header, and `streaming` its own
    // screen, so the view shows only while the state is reconnecting (not after the picture returns).
    QFile mainFile(guiDir() + QStringLiteral("/main.qml"));
    QVERIFY(mainFile.open(QIODevice::ReadOnly));
    const QString main = QString::fromUtf8(mainFile.readAll());
    QVERIFY2(main.contains(
                 QStringLiteral("case \"reconnecting\": return window.withMenuView(reconnectingComponent)")),
             "componentForState must route reconnecting to ReconnectingScreen");
    QVERIFY(main.contains(QStringLiteral("id: reconnectingComponent")));
    QVERIFY(main.contains(QStringLiteral("ReconnectingScreen {")));
    QVERIFY(main.contains(QStringLiteral("case \"streaming\":  return streamingComponent")));

    // Stop trying works by keyboard and by mouse in the real Loader-hosted screen.
    QTest::qWait(50);

    auto* buttonItem = qobject_cast<QQuickItem*>(stopButton);
    QVERIFY(buttonItem);
    QTRY_COMPARE(stopButton->property("visible").toBool(), true);
    QTRY_COMPARE(stopButton->property("enabled").toBool(), true);
    QVERIFY2(stopButton->property("activeFocusOnTab").toBool(),
             "Stop trying must be reachable by Tab");
    // WR-05: no forced focus and no direct slot call. The loaded screen focuses its one action;
    // keyboard Return/keypad Enter and a real mouse click at the visible button must all act.
    QTRY_VERIFY(buttonItem->hasActiveFocus());
    QTest::keyClick(hostWindow, Qt::Key_Space);
    QTRY_COMPARE(client.reconnectStops(), 1);
    QTest::keyClick(hostWindow, Qt::Key_Return);
    QTRY_COMPARE(client.reconnectStops(), 2);
    QTest::keyClick(hostWindow, Qt::Key_Enter);
    QTRY_COMPARE(client.reconnectStops(), 3);
    const QPoint clickPoint = buttonItem->mapToScene(
        QPointF(buttonItem->width() / 2.0, buttonItem->height() / 2.0)).toPoint();
    QTest::mouseClick(hostWindow, Qt::LeftButton, Qt::NoModifier, clickPoint);
    QTRY_COMPARE(client.reconnectStops(), 4);

    // REVIEW-4 CR-01: Profile and Settings replace the reconnect screen through the same Loader
    // route as main.qml's withMenuView. The Stop rectangle and its focus flag must be cleared while
    // another view covers it, then republished when the reconnect screen comes back.
    QTRY_VERIFY(!client.reconnectStopRect().isEmpty());
    QTRY_VERIFY(client.reconnectStopFocused());
    int expectedStops = 4;
    for (int pass = 0; pass < 2; ++pass) {
        const bool profile = pass == 0;
        const QByteArray placeholder = profile ? "profilePlaceholder" : "settingsPlaceholder";
        if (profile) {
            client.setInProfile(true);
        } else {
            client.setInSettings(true);
        }
        QTRY_VERIFY(host->findChild<QObject*>(QString::fromLatin1(placeholder)));
        QTRY_VERIFY(client.reconnectStopRect().isEmpty());
        QVERIFY(!client.reconnectStopFocused());
        if (profile) {
            client.setInProfile(false);
        } else {
            client.setInSettings(false);
        }
        QTRY_VERIFY(!client.reconnectStopRect().isEmpty());
        QTRY_VERIFY(client.reconnectStopFocused());
        QObject* reloaded = loader->property("item").value<QObject*>();
        QVERIFY(reloaded);
        QObject* stop = buttonNamed(reloaded, QStringLiteral("stopTryingButton"));
        QVERIFY(stop);
        auto* item = qobject_cast<QQuickItem*>(stop);
        QVERIFY(item);
        QTRY_VERIFY(stop->property("visible").toBool());
        QTRY_VERIFY(item->hasActiveFocus());
        QTest::keyClick(hostWindow, Qt::Key_Return);
        const int wanted = ++expectedStops;
        QTRY_COMPARE(client.reconnectStops(), wanted);
    }

    // The picture returning changes the state to `streaming`; the Loader drops the screen.
    client.setAppState(QStringLiteral("streaming"));
    QTRY_VERIFY(host->findChild<QObject*>(QStringLiteral("streamingPlaceholder")));
    QTRY_VERIFY(loader->property("item").value<QObject*>()
                == host->findChild<QObject*>(QStringLiteral("streamingPlaceholder")));
}

namespace {

// Every line Home used to hold that the copy deck no longer carries.
const QStringList kRetiredHomeLines = {
    QStringLiteral("Ready"),
    QStringLiteral("Open SeatHub and press Play."),
    QStringLiteral("All rigs are busy right now."),
    QStringLiteral("Notify me"),
};

// Where `object` sits in `column`'s stacking order, whichever of the column's own children it is or
// lives inside. A Column lays its children out in declaration order, and an item tree that is not on
// a screen has not been laid out yet, so the order is read from the tree rather than from `y`.
int stackIndexIn(QObject* object, QObject* column)
{
    QQuickItem* parentColumn = qobject_cast<QQuickItem*>(column);
    for (QQuickItem* item = qobject_cast<QQuickItem*>(object); item; item = item->parentItem()) {
        if (item->parentItem() == parentColumn) {
            return parentColumn->childItems().indexOf(item);
        }
    }
    return -1;
}

// Opens the End hold dialog from its button and presses its confirm, as a customer would.
bool pressEndHoldThroughTheDialog(QObject* screen, QObject* end)
{
    QObject* dialog = screen->findChild<QObject*>(QStringLiteral("endHoldDialog"));
    QObject* confirm = screen->findChild<QObject*>(QStringLiteral("endHoldConfirmButton"));
    return dialog && confirm && QMetaObject::invokeMethod(end, "clicked")
           && dialog->property("open").toBool()
           && QMetaObject::invokeMethod(confirm, "clicked");
}

} // namespace

void TstUiPlay::homeScreenRendersEachHomeState()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QVERIFY2(play, "Home's primary action must be a real button, reachable by keyboard (audit F3)");
    QVERIFY(play->inherits("QQuickButton"));
    QVERIFY(play->property("activeFocusOnTab").toBool());

    // ready: nothing but Play. The two lines the deck no longer carries are gone.
    client.setAccountState(QStringLiteral("ready"));
    client.setHomeStatus(QStringLiteral("ready"));
    QVERIFY(effectivelyVisible(play));
    QCOMPARE(play->property("text").toString(), QStringLiteral("Play"));
    QVERIFY(play->property("enabled").toBool());
    QVERIFY(!play->property("busy").toBool());
    QVERIFY(screen->findChild<QObject*>(QStringLiteral("stateLine"))->property("text")
                .toString().isEmpty());
    for (const QString& retired : kRetiredHomeLines) {
        QVERIFY2(!findVisibleTextItem(screen.data(), retired), qPrintable(retired));
    }

    // checking: the named loading state (copy.md section 5, "name the thing loading"), and Play is
    // busy so nothing on the page moves when work starts.
    client.setHomeStatus(QStringLiteral("checking"));
    QVERIFY2(findVisibleTextItem(screen.data(), QStringLiteral("Checking availability…")),
             "Home must render a named loading state while Play allocates");
    QVERIFY(play->property("busy").toBool());

    // busy: nothing is free. The deck's one sentence, verbatim, and Play is still pressable.
    client.setHomeStatus(QStringLiteral("busy"));
    QVERIFY2(findVisibleTextItem(screen.data(), QStringLiteral("None available right now.")),
             "Home must render the no-rig sentence from copy.md");
    QVERIFY(play->property("enabled").toBool());
    QVERIFY(!play->property("busy").toBool());
    QVERIFY2(!findVisibleTextItem(screen.data(), QStringLiteral("Checking availability…")),
             "the loading line must not outlive the state");
    for (const QString& retired : kRetiredHomeLines) {
        QVERIFY2(!findVisibleTextItem(screen.data(), retired), qPrintable(retired));
    }

    // offline: copy.md section Support & errors, the full sentence, verbatim. Play stays pressable
    // so a customer whose Wi-Fi came back can just press it.
    const QString offline =
        QStringLiteral("Can't reach RentaPC right now. Showing the last known balance.");
    client.setHomeStatus(QStringLiteral("offline"));
    QVERIFY2(findVisibleTextItem(screen.data(), offline),
             "Home must render the whole offline sentence from copy.md");
    QVERIFY(play->property("enabled").toBool());
    QVERIFY(effectivelyVisible(play));

    // refused has its own test. Back to ready: Play is the one action and no state line is left.
    client.setHomeStatus(QStringLiteral("ready"));
    QVERIFY(effectivelyVisible(play));
    QVERIFY2(!findVisibleTextItem(screen.data(), offline), "a state's line must not outlive the state");
}

void TstUiPlay::homePlayNeverReadsResumeSessionWhateverTheFacadeClaims()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QVERIFY(play);

    // A customer with no hold: Play starts a new session. (A hold changes Play to Resume, ADR-0189.)
    client.setReturnHold(false, false);
    QCOMPARE(play->property("text").toString(), QStringLiteral("Play"));

    // UD-04 R14 (copy.md: the `Resume session` string is retired): even a stand-in that claims a
    // live session leaves Play as Play, and it is still the one control.
    client.setLiveSession(true);
    QCOMPARE(play->property("text").toString(), QStringLiteral("Play"));
    QVERIFY(findVisibleTextItem(screen.data(), QStringLiteral("Play")));
    QVERIFY(!findVisibleTextItem(screen.data(), QStringLiteral("Resume session")));

    // Pressing it is the facade's `start()`, which always asks for a NEW session (the facade's own
    // tests assert that half).
    client.setAccountState(QStringLiteral("ready"));
    QVERIFY(QMetaObject::invokeMethod(play, "clicked"));
    QCOMPARE(client.starts(), 1);

    // The state lines are unchanged by it.
    client.setHomeStatus(QStringLiteral("busy"));
    QCOMPARE(play->property("text").toString(), QStringLiteral("Play"));

    client.setLiveSession(false);
    QCOMPARE(play->property("text").toString(), QStringLiteral("Play"));

    // Play is the large button: 50 high, taller than every other button.
    QCOMPARE(play->property("implicitHeight").toInt(), 50);
    for (QObject* button : visibleButtons(screen.data())) {
        if (button != play) {
            QVERIFY(button->property("implicitHeight").toInt() < 50);
        }
    }
}

// UD-04 R14, RS01 (SC2): the relaunched app. Whatever the server still holds for this customer,
// Home offers Play and nothing that reattaches it; if Play meets the server's refusal for the
// session it holds, the server's own sentence is what is read (LK01), under Play, with no Resume
// anywhere on screen.
void TstUiPlay::noCustomerResumeAfterRestart()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QVERIFY(play);

    // No hold: the no-reattach pin applies to a customer without one (LEARNINGS 205).
    client.setReturnHold(false, false);

    // Just launched and signed in: Play only.
    QCOMPARE(play->property("text").toString(), QStringLiteral("Play"));
    QVERIFY(!findVisibleTextItem(screen.data(), QStringLiteral("Resume session")));
    const QList<QObject*> buttons = visibleButtons(screen.data());
    QCOMPARE(buttons.size(), 1);
    QCOMPARE(buttons.first(), play);

    // Play meets the server's refusal for the session it still holds.
    const QString sentence = QStringLiteral("You already have a session. Wait for it to finish.");
    client.setFailure(sentence, QStringLiteral("SH-4F7KQ2"));
    client.setHomeStatus(QStringLiteral("refused"));
    QVERIFY2(findVisibleTextItem(screen.data(), sentence),
             "the server's own sentence for the session it holds is shown");
    QCOMPARE(play->property("text").toString(), QStringLiteral("Play"));
    QVERIFY(!findVisibleTextItem(screen.data(), QStringLiteral("Resume session")));
    for (QObject* button : visibleButtons(screen.data())) {
        QVERIFY2(!button->property("text").toString().contains(QStringLiteral("Resume"),
                                                              Qt::CaseInsensitive),
                 qPrintable(button->property("text").toString()));
    }
}

void TstUiPlay::homeShowsTheServersRefusalVerbatimWithAQuietTopUpBeneathPlay()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    PlayClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QObject* topUp = screen->findChild<QObject*>(QStringLiteral("topUpButton"));
    QVERIFY(play);
    QVERIFY(topUp);

    // A customer who knows the account already; the refusal is what this test is about.
    client.setAccountState(QStringLiteral("ready"));

    // Before a refusal there is no top-up control on Home: it is the menu's job until the server
    // says no.
    client.setHomeStatus(QStringLiteral("ready"));
    QVERIFY(!effectivelyVisible(topUp));

    // The server's own sentence and its reference, shown exactly as they came: the client neither
    // rewrites the sentence nor applies a balance rule of its own. 402 is the balance refusal.
    const QString sentence =
        QStringLiteral("You need at least 15 minutes of credit to start a session.");
    client.setRefusal(sentence, QStringLiteral("SH-4F7KQ2"), 402);
    client.setHomeStatus(QStringLiteral("refused"));

    QObject* sentenceItem = findVisibleTextItem(screen.data(), sentence);
    QVERIFY2(sentenceItem, "the refusal must be shown in the server's own words");
    QCOMPARE(sentenceItem->property("color").value<QColor>(), QColor(QStringLiteral("#ea4f4f")));
    QVERIFY2(findVisibleTextItem(screen.data(), QStringLiteral("◆")),
             "colour is never the only signal: the refusal carries a glyph");
    QObject* referenceItem = findVisibleTextItem(screen.data(), QStringLiteral("SH-4F7KQ2"));
    QVERIFY2(referenceItem, "the ADR-0008 reference must be rendered");
    QObject* look = engine.singletonInstance<QObject*>("SeatHub.Tokens", "Look");
    QVERIFY(look);
    QCOMPARE(referenceItem->property("font").value<QFont>().family(),
             look->property("monoFamily").toString());

    // A refusal is not the error view: Home still shows Play, pressable.
    QVERIFY(effectivelyVisible(play));
    QVERIFY(play->property("enabled").toBool());

    // A quiet top-up control under Play: ghost, with the external-link mark, and it asks the facade.
    QVERIFY(effectivelyVisible(topUp));
    QCOMPARE(topUp->property("variant").toString(), QStringLiteral("ghost"));
    QCOMPARE(topUp->property("glyph").toString(), QStringLiteral("↗"));
    QCOMPARE(topUp->property("text").toString(), QStringLiteral("Top up"));
    QObject* column = play->parent();
    QVERIFY2(stackIndexIn(topUp, column) > stackIndexIn(play, column),
             "the top-up control sits beneath Play");
    QVERIFY2(stackIndexIn(sentenceItem, column) >= 0
                 && stackIndexIn(sentenceItem, column) < stackIndexIn(play, column),
             "the refusal sits above Play");

    QVERIFY(QMetaObject::invokeMethod(topUp, "clicked"));
    QCOMPARE(client.topUps(), 1);

    // A different sentence from the server is shown as it is, not looked up in a table of the client's.
    const QString other = QStringLiteral("You already have a session running.");
    client.setRefusal(other, QStringLiteral("SH-9K2XQ1"), 409);
    QVERIFY(findVisibleTextItem(screen.data(), other));
    QVERIFY(!findVisibleTextItem(screen.data(), sentence));

    // Leaving the refused state takes the refusal and the top-up control away.
    client.setHomeStatus(QStringLiteral("ready"));
    QVERIFY(!findVisibleTextItem(screen.data(), other));
    QVERIFY(!findVisibleTextItem(screen.data(), QStringLiteral("SH-9K2XQ1")));
    QVERIFY(!effectivelyVisible(topUp));

    // The client holds no balance rule: this screen does not even read the balance.
    const QString source = readSource(guiDir() + QStringLiteral("/HomeScreen.qml"));
    QVERIFY2(!source.contains(QStringLiteral("balanceMinutes")),
             "Home must not read the balance: whether a customer may play is the server's answer");
}

void TstUiPlay::noHomeStateRendersACountAQueuePositionOrANotifyControl()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    // No identity, so the only digits that could be on screen are a fleet count or a queue position.
    client.setIdentity(QString());
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    const QStringList states = { QStringLiteral("ready"), QStringLiteral("checking"),
                                 QStringLiteral("busy"), QStringLiteral("offline") };
    const QStringList forbiddenWords = { QStringLiteral("notify"),   QStringLiteral("queue"),
                                         QStringLiteral("position"), QStringLiteral("estimate"),
                                         QStringLiteral("waiting"), QStringLiteral("ahead of"),
                                         QStringLiteral("machines"), QStringLiteral("rigs") };
    for (bool live : { false, true }) {
        client.setLiveSession(live);
        for (const QString& state : states) {
            client.setHomeStatus(state);

            // Nothing that names a number of machines, a place in a line or a notification: no digit
            // anywhere, and none of the words that would say so.
            // The region line is a fixed part of the drawing, not a count.
            for (QObject* item : textItems(screen.data())) {
                if (item->objectName() == QStringLiteral("regionLine") || !effectivelyVisible(item)) {
                    continue;
                }
                const QString text = item->property("text").toString();
                const QString where = state + QStringLiteral(": ") + text;
                QVERIFY2(!text.contains(QRegularExpression(QStringLiteral("[0-9]"))), qPrintable(where));
                for (const QString& word : forbiddenWords) {
                    QVERIFY2(!text.contains(word, Qt::CaseInsensitive), qPrintable(where));
                }
            }

            // Exactly one bright control, and it is Play: everything else is quiet.
            int bright = 0;
            for (QObject* button : visibleButtons(screen.data())) {
                const QString label = button->property("text").toString();
                QVERIFY2(!label.contains(QStringLiteral("Notify"), Qt::CaseInsensitive),
                         qPrintable(label));
                if (button->property("variant").toString() == QStringLiteral("primary")) {
                    ++bright;
                    QCOMPARE(label, state == QStringLiteral("checking") ? QStringLiteral("Checking…")
                                                                        : QStringLiteral("Play"));
                }
            }
            QCOMPARE(bright, 1);
        }
    }

    // The balance is data: it is not on Home at all, so it cannot compete with Play.
    QVERIFY(!screen->findChild<QObject*>(QStringLiteral("balancePill")));
}

void TstUiPlay::homeWrapsLongSentencesAndNeverBreaksAReference()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
    // The 960x640 minimum window: the column is 420px at most.
    QVERIFY(screen->setProperty("width", 960));
    QVERIFY(screen->setProperty("height", 640));

    const QString longSentence = QStringLiteral(
        "This is a much longer sentence than any the deck holds, written to prove that it wraps "
        "inside the column instead of running off the edge of the window or being clipped.");
    client.setFailure(longSentence, QStringLiteral("SH-4F7KQ2"));
    client.setHomeStatus(QStringLiteral("refused"));

    QObject* sentence = findVisibleTextItem(screen.data(), longSentence);
    QVERIFY(sentence);
    QVERIFY2(sentence->property("wrapMode").toInt() != 0, "a long sentence must wrap");
    QVERIFY2(sentence->property("lineCount").toInt() > 1, "the long sentence must have wrapped");
    QVERIFY2(sentence->property("width").toDouble() <= 420, "and stay inside the 420px column");

    // The reference is one line, always: a broken code cannot be read aloud or searched for.
    QObject* reference = screen->findChild<QObject*>(QStringLiteral("referenceCode"));
    QVERIFY(reference);
    QCOMPARE(reference->property("wrapMode").toInt(), 0); // Text.NoWrap
    QCOMPARE(reference->property("lineCount").toInt(), 1);

    // The one line of the other states wraps too.
    client.setHomeStatus(QStringLiteral("offline"));
    QObject* line = screen->findChild<QObject*>(QStringLiteral("offlineLine"));
    QVERIFY(line);
    QVERIFY(line->property("wrapMode").toInt() != 0);
}

void TstUiPlay::homeScreenRendersTheSessionEndReason()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    // copy.md §Session end reasons, `CUSTOMER_ENDED`, verbatim. This is the surface E10
    // asked for: before this pass no client window rendered an end reason at all.
    const QString ended = QStringLiteral("You ended the session. Unused minutes stay in your account.");
    client.setEndReasonText(ended);
    QVERIFY2(findVisibleTextItem(screen.data(), ended),
             "Home must render the session's end reason (audit E10)");

    // A long sentence must not break the layout: it wraps rather than clipping.
    QObject* reasonItem = findVisibleTextItem(screen.data(), ended);
    QVERIFY(reasonItem);
    const QMetaObject* metaObject = reasonItem->metaObject();
    if (metaObject->indexOfProperty("wrapMode") >= 0) {
        QVERIFY2(reasonItem->property("wrapMode").toInt() != 0,
                 "the end-reason sentence must wrap at the 960x640 minimum");
    }

    client.setEndReasonText(QString());
    QVERIFY2(!findVisibleTextItem(screen.data(), ended),
             "a cleared end reason must not stay on screen");
}

void TstUiPlay::homeScreenShowsTheHeldPcWithResumeOnPlayAndEndHold()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    // Empty: no hold, no card, and no separate Resume control anywhere (ADR-0189 AD-1).
    QObject* card = screen->findChild<QObject*>(QStringLiteral("returnHoldCard"));
    QVERIFY(card);
    QCOMPARE(card->property("visible").toBool(), false);
    QVERIFY2(screen->findChild<QObject*>(QStringLiteral("resumeHoldButton")) == nullptr,
             "the separate Resume control is gone; Play is Resume while a hold exists");

    // A free hold: the line and one ghost action, with no paid line.
    client.setAccountState(QStringLiteral("ready"));
    client.setReturnHold(true, false);
    QCOMPARE(card->property("visible").toBool(), true);
    QVERIFY(findVisibleTextItem(screen.data(), QStringLiteral("Your PC is on hold.")));
    QVERIFY(!findVisibleTextItem(screen.data(), QStringLiteral("Holding this PC uses your minutes.")));
    QVERIFY(findVisibleTextItem(screen.data(), QStringLiteral("This hold does not use your minutes.")));
    QVERIFY(findVisibleTextItem(screen.data(), QStringLiteral("Held")));
    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QVERIFY(play);
    QObject* end = screen->findChild<QObject*>(QStringLiteral("endHoldButton"));
    QVERIFY(end);
    QCOMPARE(play->property("text").toString(), QStringLiteral("Resume"));
    QCOMPARE(end->property("visible").toBool(), true);
    QCOMPARE(end->property("text").toString(), QStringLiteral("End hold"));
    QCOMPARE(play->property("implicitHeight").toInt(), 50);
    for (QObject* button : visibleButtons(screen.data())) {
        if (button != play) {
            QVERIFY(button->property("implicitHeight").toInt() < 50);
        }
    }

    // A charged hold adds the paid line.
    client.setReturnHold(true, true);
    QVERIFY(findVisibleTextItem(screen.data(), QStringLiteral("Holding this PC uses your minutes.")));

    // A failed account read keeps the last hold but hides End hold, and shows the reach-error line.
    client.setAccountState(QStringLiteral("error"), QStringLiteral("offline"),
                           QStringLiteral("SH-9K2XQ1"));
    QCOMPARE(card->property("visible").toBool(), true);
    QCOMPARE(end->property("visible").toBool(), false);
    QVERIFY(findVisibleTextItem(screen.data(),
                                QStringLiteral("We couldn't reach RentaPC. Try again in a moment.")));
}

void TstUiPlay::homeEndHoldAsksFirstAndNeverSpeaksAboutPlay()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    PlayClient client;
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openHome(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QObject* end = screen->findChild<QObject*>(QStringLiteral("endHoldButton"));
    QObject* dialog = screen->findChild<QObject*>(QStringLiteral("endHoldDialog"));
    QVERIFY(play && end && dialog);
    client.setAccountState(QStringLiteral("ready"));
    client.setReturnHold(true, false);
    client.setReturnHoldKind(QStringLiteral("free"));

    // The press asks first: nothing goes to the server until the dialog's own action is pressed.
    QVERIFY(QMetaObject::invokeMethod(end, "clicked"));
    QVERIFY(dialog->property("open").toBool());
    QCOMPARE(client.endHolds(), 0);
    QCOMPARE(play->property("enabled").toBool(), true);

    // The dialog's own words, and never a sentence about Play closing (D-08).
    QObject* title = dialog->findChild<QObject*>(QStringLiteral("dialogTitle"));
    QObject* body = dialog->findChild<QObject*>(QStringLiteral("dialogText"));
    QVERIFY(title && body);
    QCOMPARE(title->property("text").toString(), QStringLiteral("End your hold?"));
    QCOMPARE(body->property("text").toString(),
             QStringLiteral("Your PC will be released, and you can't get back files you left on it."));
    for (QObject* child : dialog->findChildren<QObject*>()) {
        const QString line = child->property("text").toString();
        QVERIFY2(!line.contains(QStringLiteral("Play")),
                 qPrintable(QStringLiteral("the End hold dialog must never speak about Play: ") + line));
    }

    // `Keep hold` closes with nothing sent and Play exactly as it was.
    QObject* keep = screen->findChild<QObject*>(QStringLiteral("endHoldKeepButton"));
    QVERIFY(keep);
    QCOMPARE(keep->property("text").toString(), QStringLiteral("Keep hold"));
    QVERIFY(QMetaObject::invokeMethod(keep, "clicked"));
    QVERIFY(!dialog->property("open").toBool());
    QCOMPARE(client.endHolds(), 0);
    QCOMPARE(play->property("enabled").toBool(), true);

    // The dialog's own confirm ends the hold, and Play is untouched.
    QVERIFY(pressEndHoldThroughTheDialog(screen.data(), end));
    QCOMPARE(client.endHolds(), 1);
    QCOMPARE(play->property("enabled").toBool(), true);
    client.setReturnHold(false, false);
    QVERIFY(!dialog->property("open").toBool());
}

void TstUiPlay::homeEndHoldMinimumPopupShowsMinimumAndSendsConsentForTheShownHold()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // ADR-0211 item 4b: when cancel_minimum_applies is true the dialog states the 5-minute minimum
    // and its action is `End hold (5 minutes)`; its confirm sends consent for the hold id it
    // captured at open.
    PlayClient client;
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openHome(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QObject* end = screen->findChild<QObject*>(QStringLiteral("endHoldButton"));
    QObject* dialog = screen->findChild<QObject*>(QStringLiteral("endHoldDialog"));
    QVERIFY(play && end && dialog);
    client.setAccountState(QStringLiteral("ready"));
    client.setReturnHold(true, true);
    client.setReturnHoldId(QStringLiteral("h-min"));
    client.setReturnHoldCancelMinimum(true);

    QVERIFY(QMetaObject::invokeMethod(end, "clicked"));
    QVERIFY(dialog->property("open").toBool());

    QObject* title = dialog->findChild<QObject*>(QStringLiteral("dialogTitle"));
    QObject* body = dialog->findChild<QObject*>(QStringLiteral("dialogText"));
    QVERIFY(title && body);
    QCOMPARE(title->property("text").toString(), QStringLiteral("End your hold?"));
    QCOMPARE(body->property("text").toString(), QStringLiteral(
        "Your PC will be released, and you can't get back files you left on it. "
        "This rental is charged at least 5 wallet minutes in total, limited to your balance, and "
        "Play is locked for 60 seconds; a second Cancel within 10 minutes locks it for 10 minutes. "
        "If we detect the PC could not start your stream, the minimum is not charged."));

    auto* confirm = screen->findChild<QQuickItem*>(QStringLiteral("endHoldConfirmButton"));
    auto* keep = screen->findChild<QQuickItem*>(QStringLiteral("endHoldKeepButton"));
    QVERIFY(confirm && keep);
    QCOMPARE(confirm->property("variant").toString(), QStringLiteral("destructive"));
    QCOMPARE(confirm->property("text").toString(), QStringLiteral("End hold (5 minutes)"));
    QCOMPARE(keep->property("text").toString(), QStringLiteral("Keep hold"));

    // With the longest End hold copy both actions stay inside the 960x640 window.
    for (QQuickItem* action : {confirm, keep}) {
        const auto inside = [&]() {
            window.grabWindow();
            const QRectF where = action->mapRectToScene(QRectF(0, 0, action->width(), action->height()));
            return action->height() > 0 && where.top() >= 0.0 && where.bottom() <= 640.0
                   && where.left() >= 0.0 && where.right() <= 960.0;
        };
        QTRY_VERIFY2(inside(), "the End hold actions must stay inside the 960x640 window");
    }

    // Keep hold closes with nothing sent.
    QVERIFY(QMetaObject::invokeMethod(keep, "clicked"));
    QVERIFY(!dialog->property("open").toBool());
    QCOMPARE(client.endHoldDisclosedCalls(), 0);
    QCOMPARE(client.endHolds(), 0);

    // Confirm sends consent for the id the dialog captured at open.
    QVERIFY(pressEndHoldThroughTheDialog(screen.data(), end));
    QCOMPARE(client.endHoldDisclosedCalls(), 1);
    QCOMPARE(client.lastEndHoldDisclosedHoldId(), QStringLiteral("h-min"));
    QCOMPARE(client.endHolds(), 0);
    QCOMPARE(play->property("enabled").toBool(), true);
}

void TstUiPlay::homeEndHoldPlainPopupIsBoundToItsShownHoldAndRejectsStaleValues()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // ADR-0211 item 4b / B5: a plain dialog is bound to the hold id and flag it showed too. When a
    // frame replaces the hold or flips the flag while the dialog is open, confirm sends nothing, the
    // dialog closes, and the next press reopens it with the current values.
    FakeShellClient client;
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openHome(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* end = screen->findChild<QObject*>(QStringLiteral("endHoldButton"));
    QObject* dialog = screen->findChild<QObject*>(QStringLiteral("endHoldDialog"));
    QVERIFY(end && dialog);
    client.setAccountState(QStringLiteral("ready"));
    client.setReturnHold(true, true);
    client.setReturnHoldId(QStringLiteral("h-A"));
    client.setReturnHoldCancelMinimum(false);

    QObject* body = dialog->findChild<QObject*>(QStringLiteral("dialogText"));
    QObject* confirm = screen->findChild<QObject*>(QStringLiteral("endHoldConfirmButton"));
    QVERIFY(body && confirm);
    const auto opens = [&]() {
        return QMetaObject::invokeMethod(end, "clicked") && dialog->property("open").toBool();
    };
    const auto confirms = [&]() {
        return QMetaObject::invokeMethod(confirm, "clicked") && !dialog->property("open").toBool();
    };

    // Opened for hold A with the flag false; the frame replaces it with B: confirm sends nothing.
    QVERIFY(opens());
    QCOMPARE(body->property("text").toString(), QStringLiteral(
        "Your PC will be released, and you can't get back files you left on it. "
        "Billing for the hold stops immediately."));
    QCOMPARE(confirm->property("text").toString(), QStringLiteral("End hold"));
    client.setReturnHoldId(QStringLiteral("h-B"));
    QVERIFY(confirms());
    QCOMPARE(client.endHolds(), 0);
    QCOMPARE(client.endHoldDisclosedCalls(), 0);

    // Opened for A with the flag false, then the flag flips true: confirm sends nothing.
    client.setReturnHoldId(QStringLiteral("h-A"));
    QVERIFY(opens());
    client.setReturnHoldCancelMinimum(true);
    QVERIFY(confirms());
    QCOMPARE(client.endHolds(), 0);
    QCOMPARE(client.endHoldDisclosedCalls(), 0);

    // The next press reopens with the current values (A, true) and confirm sends the consent.
    QVERIFY(opens());
    QCOMPARE(confirm->property("text").toString(), QStringLiteral("End hold (5 minutes)"));
    QVERIFY(confirms());
    QCOMPARE(client.endHoldDisclosedCalls(), 1);
    QCOMPARE(client.lastEndHoldDisclosedHoldId(), QStringLiteral("h-A"));
    QCOMPARE(client.endHolds(), 0);

    // Opened for A with the flag true, then the flag goes false: confirm sends nothing; the next
    // press reopens plain and confirms endHold().
    QVERIFY(opens());
    client.setReturnHoldCancelMinimum(false);
    QVERIFY(confirms());
    QCOMPARE(client.endHoldDisclosedCalls(), 1);
    QCOMPARE(client.endHolds(), 0);

    QVERIFY(opens());
    QCOMPARE(confirm->property("text").toString(), QStringLiteral("End hold"));
    QVERIFY(confirms());
    QCOMPARE(client.endHolds(), 1);
    QCOMPARE(client.endHoldDisclosedCalls(), 1);

    // Plain again from a fresh hold: opened for A, replaced by B, confirm sends nothing; the next
    // press reopens for B and confirms endHold().
    client.setReturnHoldId(QStringLiteral("h-A"));
    client.setReturnHoldCancelMinimum(false);
    QVERIFY(opens());
    client.setReturnHoldId(QStringLiteral("h-B"));
    QVERIFY(confirms());
    QCOMPARE(client.endHolds(), 1);
    QVERIFY(opens());
    QVERIFY(confirms());
    QCOMPARE(client.endHolds(), 2);
    QCOMPARE(client.endHoldDisclosedCalls(), 1);
}

void TstUiPlay::homeHoldActionsWorkWhileTheAccountLoadsIsReadyOrFailed()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openHome(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QVERIFY(play);
    QObject* end = screen->findChild<QObject*>(QStringLiteral("endHoldButton"));
    QVERIFY(end);

    client.setReturnHold(true, true);

    // Loading: Play is Resume and pressable, End hold is pressable too (ADR-0189 AD-2).
    client.setAccountState(QStringLiteral("loading"));
    QCOMPARE(play->property("text").toString(), QStringLiteral("Resume"));
    QCOMPARE(play->property("enabled").toBool(), true);
    QCOMPARE(end->property("visible").toBool(), true);
    QCOMPARE(end->property("enabled").toBool(), true);
    QVERIFY(QMetaObject::invokeMethod(play, "clicked"));
    QCOMPARE(client.resumeHolds(), 1);
    QCOMPARE(client.starts(), 0);
    QVERIFY(pressEndHoldThroughTheDialog(screen.data(), end));
    QCOMPARE(client.endHolds(), 1);

    // Ready: the same.
    client.setAccountState(QStringLiteral("ready"));
    QCOMPARE(play->property("text").toString(), QStringLiteral("Resume"));
    QCOMPARE(play->property("enabled").toBool(), true);
    QCOMPARE(end->property("visible").toBool(), true);
    QCOMPARE(end->property("enabled").toBool(), true);
    QVERIFY(QMetaObject::invokeMethod(play, "clicked"));
    QCOMPARE(client.resumeHolds(), 2);
    QVERIFY(pressEndHoldThroughTheDialog(screen.data(), end));
    QCOMPARE(client.endHolds(), 2);

    // Failed: End hold is hidden and the reach-error line explains the stale card.
    client.setAccountState(QStringLiteral("error"), QStringLiteral("offline"),
                           QStringLiteral("SH-9K2XQ1"));
    QCOMPARE(end->property("visible").toBool(), false);
    QVERIFY(findVisibleTextItem(screen.data(),
                                QStringLiteral("We couldn't reach RentaPC. Try again in a moment.")));
}

void TstUiPlay::homeResumeIsBusyAndEndHoldStaysPressableWhileAResumeWaits()
{
    // 04-30 T3 (screens.md §24 Resume, C-SAMEPLAY): a Resume answered `hold_busy` is waited out on
    // Home, so the busy Resume cannot be pressed again and `End hold` stays the way out.
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openHome(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));
    screen->setProperty("width", 960);
    screen->setProperty("height", 640);

    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QVERIFY(play);
    QObject* end = screen->findChild<QObject*>(QStringLiteral("endHoldButton"));
    QVERIFY(end);
    client.setAccountState(QStringLiteral("ready"));
    client.setReturnHold(true, false);

    // The wait: `Resume` is busy and disabled, and the gate is read before any press.
    client.setHomeStatus(QStringLiteral("previous_ending"));
    QCOMPARE(play->property("text").toString(), QStringLiteral("Resume"));
    QCOMPARE(play->property("enabled").toBool(), false);
    QCOMPARE(play->property("busy").toBool(), true);
    QCOMPARE(client.resumeHolds(), 0);

    // A press on the disabled control is dropped by the button (Qt refuses activation while
    // disabled), so the same activation path reaches `resumeHold()` only once the wait ends.
    QVERIFY(QMetaObject::invokeMethod(play, "accessiblePressAction"));
    QCOMPARE(client.resumeHolds(), 0);

    // End hold, the way out of the wait, stays visible and pressable.
    QCOMPARE(end->property("visible").toBool(), true);
    QCOMPARE(end->property("enabled").toBool(), true);
    QVERIFY(pressEndHoldThroughTheDialog(screen.data(), end));
    QCOMPARE(client.endHolds(), 1);

    // When the wait ends, the same button presses Resume again.
    client.setHomeStatus(QStringLiteral("ready"));
    QCOMPARE(play->property("text").toString(), QStringLiteral("Resume"));
    QCOMPARE(play->property("enabled").toBool(), true);
    QCOMPARE(play->property("busy").toBool(), false);
    QVERIFY(QMetaObject::invokeMethod(play, "accessiblePressAction"));
    QCOMPARE(client.resumeHolds(), 1);
}

void TstUiPlay::homePlayStartsANewSessionWithoutAHold()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QVERIFY(play);
    client.setReturnHold(false, false);
    client.setAccountState(QStringLiteral("ready"));
    QCOMPARE(play->property("text").toString(), QStringLiteral("Play"));
    QCOMPARE(play->property("enabled").toBool(), true);
    QVERIFY(QMetaObject::invokeMethod(play, "clicked"));
    QCOMPARE(client.starts(), 1);
    QCOMPARE(client.resumeHolds(), 0);
}

void TstUiPlay::homePlayIsBusyWhileThePreviousSessionEnds()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QVERIFY(play);
    client.setReturnHold(true, false);

    client.setHomeStatus(QStringLiteral("ending"));
    QCOMPARE(play->property("enabled").toBool(), false);
    QCOMPARE(play->property("busy").toBool(), false);
    QObject* endingLine = screen->findChild<QObject*>(QStringLiteral("endingLine"));
    QVERIFY(endingLine);
    QCOMPARE(endingLine->property("visible").toBool(), true);

    // A second press after the end is allowed (LEARNINGS 439).
    client.setHomeStatus(QStringLiteral("ready"));
    QCOMPARE(play->property("enabled").toBool(), true);
    QCOMPARE(play->property("busy").toBool(), false);
}

void TstUiPlay::homeResumeFitsTheSmallestWindow()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
    client.setReturnHold(true, true);

    auto* item = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(item);
    QQuickWindow window;
    window.resize(960, 640);
    item->setParentItem(window.contentItem());
    item->setPosition(QPointF(0, 64));
    item->setSize(QSizeF(960, 576));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    // Loading: both Resume (Play) and End hold are visible and inside the Home area.
    client.setAccountState(QStringLiteral("loading"));
    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QObject* end = screen->findChild<QObject*>(QStringLiteral("endHoldButton"));
    QVERIFY(play);
    QVERIFY(end);
    window.grabWindow();
    for (QObject* control : {play, end}) {
        auto* controlItem = qobject_cast<QQuickItem*>(control);
        QVERIFY(controlItem);
        QVERIFY(effectivelyVisible(control));
        const QRectF scene =
            controlItem->mapRectToScene(QRectF(0, 0, controlItem->width(), controlItem->height()));
        QVERIFY2(scene.top() >= 64.0 && scene.bottom() <= 640.0 && scene.left() >= 0.0
                     && scene.right() <= 960.0,
                 "a hold action must stay inside 960x640 under the header");
    }
    QVERIFY(findVisibleTextItem(screen.data(), QStringLiteral("Holding this PC uses your minutes.")));

    // Failed: Play still fits, and the reach-error line is visible with it.
    client.setAccountState(QStringLiteral("error"), QStringLiteral("offline"),
                           QStringLiteral("SH-9K2XQ1"));
    auto* playItem = qobject_cast<QQuickItem*>(play);
    QVERIFY(playItem);
    window.grabWindow();
    const QRectF playScene =
        playItem->mapRectToScene(QRectF(0, 0, playItem->width(), playItem->height()));
    QVERIFY2(playScene.top() >= 64.0 && playScene.bottom() <= 640.0,
             "Resume must stay inside Home at 960x640 on a failed read");
    QVERIFY(findVisibleTextItem(screen.data(),
                                QStringLiteral("We couldn't reach RentaPC. Try again in a moment.")));
}

void TstUiPlay::cancelUnconfirmedIsVisible()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(
        instantiate(&engine, QStringLiteral("ConnectingScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    QObject* line = screen->findChild<QObject*>(QStringLiteral("cancelUnconfirmed"));
    QVERIFY2(line, "Connecting must carry the unconfirmed-Cancel line");
    QCOMPARE(line->property("visible").toBool(), false);

    QVERIFY2(client.setProperty("cancelUnconfirmed", true),
             "the fake client mirrors the facade's cancelUnconfirmed property");
    QTRY_COMPARE(line->property("visible").toBool(), true);
    QCOMPARE(line->property("text").toString(),
             QStringLiteral("We couldn't confirm the cancellation."));

    QVERIFY2(client.setProperty("cancelUnconfirmed", false), "the property clears");
    QTRY_COMPARE(line->property("visible").toBool(), false);
}

void TstUiPlay::connectingShowsNoControlsForAResume()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // ADR-0202 AD-1: a warm Resume shows no control at all while it connects. A held PC is on, so
    // the attempt ends by its stream or by a named failure within seconds; there is nothing to
    // cancel and no hold choice to make. The hold card on Home keeps `End hold`.
    FakeShellClient client;
    client.setConnectingFromHold(true);
    QString error;
    QScopedPointer<QObject> screen(
        instantiate(&engine, QStringLiteral("ConnectingScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    auto* item = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(item);
    QQuickWindow window;
    window.resize(960, 640);
    item->setParentItem(window.contentItem());
    item->setSize(QSizeF(960, 640));
    window.show();
    window.requestActivate();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QTest::qWait(50);

    // Every stage the attempt can be on while it connects.
    for (int stage = 0; stage <= 2; ++stage) {
        client.setConnectStage(stage);
        QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
        QVERIFY2(cancel, "Connecting still carries Cancel for an ordinary Play");
        QTRY_COMPARE(cancel->property("visible").toBool(), false);
        QVERIFY2(!screen->findChild<QObject*>(QStringLiteral("keepHoldButton")),
                 "a Resume must not carry a Keep hold control");
        QVERIFY2(!screen->findChild<QObject*>(QStringLiteral("endHoldButton")),
                 "a Resume must not carry an End hold control");
        QObject* stepper = screen->findChild<QObject*>(QStringLiteral("stepper"));
        QVERIFY2(stepper, "a Resume still shows the stepper");
        QTRY_COMPARE(stepper->property("visible").toBool(), true);
    }

    // Play's Cancel is unchanged (ADR-0187 AD-1): visible and pressable on an ordinary attempt.
    client.setConnectingFromHold(false);
    client.setConnectStage(1);
    QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
    QVERIFY(cancel);
    QTRY_COMPARE(cancel->property("visible").toBool(), true);
    QTRY_COMPARE(cancel->property("enabled").toBool(), true);
}

void TstUiPlay::connectingCancelStaysPutWhenTheQueueLineAppears()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // D3 / ADR-0171: the queue line arrives under the stepper once the server names a place. The
    // column must already hold that line's room, so Cancel never moves when the text appears.
    FakeShellClient client;
    client.setConnectStage(1);
    QString error;
    QScopedPointer<QObject> screen(
        instantiate(&engine, QStringLiteral("ConnectingScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    auto* item = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(item);
    QQuickWindow window;
    window.resize(960, 640);
    item->setParentItem(window.contentItem());
    item->setSize(QSizeF(960, 640));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto* cancel = qobject_cast<QQuickItem*>(buttonNamed(screen.data(), QStringLiteral("cancelButton")));
    QVERIFY(cancel);
    QVERIFY(effectivelyVisible(cancel));
    auto cancelYAfterFrame = [&]() {
        window.grabWindow();
        return cancel->mapToScene(QPointF(0, 0)).y();
    };
    qreal before = -1.0;
    QTRY_VERIFY_WITH_TIMEOUT(([&]() {
        const qreal first = cancelYAfterFrame();
        const qreal second = cancelYAfterFrame();
        if (first > 0.0 && qAbs(second - first) < 0.5) {
            before = second;
            return true;
        }
        return false;
    })(), 5000);

    client.setQueuePlaceText(QStringLiteral("You're 2nd in line."),
                             QString::fromUtf8("أنت الثاني في الطابور."));
    QObject* row = screen->findChild<QObject*>(QStringLiteral("queuePlace"));
    QVERIFY(row);
    QTRY_COMPARE(row->property("visible").toBool(), true);
    window.grabWindow();

    const qreal after = cancel->mapToScene(QPointF(0, 0)).y();
    QVERIFY2(qAbs(after - before) < 0.5,
             qPrintable(QStringLiteral("Cancel moved %1 px when the queue line appeared")
                            .arg(after - before)));
    QVERIFY2(cancel->mapToScene(QPointF(0, cancel->height())).y() <= 640.0,
             "Cancel must stay inside the window");
}

namespace {

/// The Connecting screen at 960x640 with `client` behind it, exposed and laid out. Null when QML
/// would not load; `error` then carries why.
QObject* openConnecting(QQmlEngine& engine, QQuickWindow& window, FakeShellClient& client,
                        QString* error)
{
    QObject* screen = instantiate(&engine, QStringLiteral("ConnectingScreen.qml"), error);
    if (!screen) {
        return nullptr;
    }
    screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client)));
    auto* item = qobject_cast<QQuickItem*>(screen);
    if (!item) {
        return screen;
    }
    window.resize(960, 640);
    item->setParentItem(window.contentItem());
    item->setSize(QSizeF(960, 640));
    window.show();
    window.requestActivate();
    QTest::qWaitForWindowExposed(&window);
    QTest::qWait(50);
    // A fixed wait can end before the first frame; drawing one lays the screen out.
    window.grabWindow();
    return screen;
}

} // namespace

void TstUiPlay::connectingShowsExactlyTheControlsItsStartPathAllows()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // screens.md § 24: a fast start (the PC was already on) offers nothing, a boot start offers
    // `Cancel` and `Hold my seat`, and a queue start shows the customer's place as well. A path the
    // client has not read yet offers no seat to hold, and still offers Cancel.
    FakeShellClient client;
    client.setConnectStage(1);
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
    QObject* hold = buttonNamed(screen.data(), QStringLiteral("holdSeatButton"));
    QVERIFY2(cancel, "Connecting carries Cancel");
    QVERIFY2(hold, "Connecting carries Hold my seat");

    client.setStartPath(QString());  // the session read has not landed
    QTRY_COMPARE(cancel->property("visible").toBool(), true);
    QTRY_COMPARE(hold->property("visible").toBool(), false);

    client.setStartPath(QStringLiteral("fast"));
    QTRY_COMPARE(cancel->property("visible").toBool(), false);
    QTRY_COMPARE(hold->property("visible").toBool(), false);

    client.setStartPath(QStringLiteral("boot"));
    QTRY_COMPARE(cancel->property("visible").toBool(), true);
    QTRY_COMPARE(hold->property("visible").toBool(), true);

    client.setStartPath(QStringLiteral("queue"));
    client.setQueuePlaceText(QStringLiteral("You are number 3 in line."),
                             QString::fromUtf8("أنت رقم 3 في قائمة الانتظار."));
    QTRY_COMPARE(cancel->property("visible").toBool(), true);
    QTRY_COMPARE(hold->property("visible").toBool(), true);
    QObject* place = itemNamed(screen.data(), QStringLiteral("queuePlaceLine"));
    QVERIFY(place);
    QTRY_COMPARE(place->property("visible").toBool(), true);

    // A Resume shows neither, whatever the path says (ADR-0202 AD-1).
    client.setConnectingFromHold(true);
    QTRY_COMPARE(cancel->property("visible").toBool(), false);
    QTRY_COMPARE(hold->property("visible").toBool(), false);
}

void TstUiPlay::connectingBootCancelWarnsFirstAndSendsNothingUntilConfirmed()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // A Cancel on a boot start is the one whose seat is already spent: the warning comes first and
    // nothing reaches the server until it is confirmed. A queue start asks nothing (ADR-0187 AD-1).
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("boot"));
    client.setSessionId(QStringLiteral("s-boot"));
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
    QVERIFY(cancel);
    QTRY_COMPARE(cancel->property("visible").toBool(), true);

    QVERIFY(QMetaObject::invokeMethod(cancel, "clicked"));
    QCOMPARE(client.cancelCalls(), 0);
    QCOMPARE(client.confirmBootCancelCalls(), 0);

    QObject* warning = screen->findChild<QObject*>(QStringLiteral("bootCancelWarning"));
    QVERIFY2(warning, "a boot Cancel asks first");
    QTRY_COMPARE(warning->property("visible").toBool(), true);
    QQuickItem* warningContent = popupContent(screen.data(), QStringLiteral("bootCancelWarning"));
    QVERIFY2(warningContent, "the warning carries its own lines");
    QObject* warningLine = itemNamed(warningContent, QStringLiteral("bootCancelWarningLine"));
    QVERIFY(warningLine);
    QTRY_COMPARE(warningLine->property("text").toString(),
                 QStringLiteral("Your seat will be lost. Cancelling charges 5 wallet minutes, "
                                "limited to your balance, and Play is locked for 60 seconds; a "
                                "second Cancel within 10 minutes locks it for 10 minutes."));
    QObject* warningLineArabic =
        itemNamed(warningContent, QStringLiteral("bootCancelWarningLineArabic"));
    QVERIFY2(warningLineArabic, "the warning states the fee and the lock in Arabic too");
    QCOMPARE(warningLineArabic->property("text").toString(),
             QString::fromUtf8("ستفقد مقعدك. سيتم خصم 5 دقائق من رصيدك، في حدود رصيدك المتاح، "
                               "وسيُغلق زرّ اللعب لمدة 60 ثانية؛ والإلغاء الثاني خلال 10 دقائق "
                               "يغلقه لمدة 10 دقائق."));
    // WR-01: both actions carry the deck's English label with its Arabic label beneath it.
    const QString arabicFamily =
        qvariant_cast<QFont>(warningLineArabic->property("font")).family();
    // ADR-0211 item 4a: the waiver line, in EN and AR (copy.md:716-717), same non-mirrored layout.
    QObject* waiverLine = itemNamed(warningContent, QStringLiteral("bootCancelWaiverLine"));
    QVERIFY2(waiverLine, "the Cancel confirmation carries the waiver line");
    QCOMPARE(waiverLine->property("text").toString(),
             QStringLiteral("If we detect the PC could not start your stream, you are not charged."));
    QVERIFY(effectivelyVisible(waiverLine));
    QObject* waiverArabic =
        itemNamed(warningContent, QStringLiteral("bootCancelWaiverLineArabic"));
    QVERIFY2(waiverArabic, "the waiver line is shown in Arabic too");
    QCOMPARE(waiverArabic->property("text").toString(),
             QString::fromUtf8("إذا رصدنا تعذّر بدء البث على الجهاز، فلن يتم خصم أي مبلغ."));
    QVERIFY(effectivelyVisible(waiverArabic));
    QCOMPARE(qvariant_cast<QFont>(waiverArabic->property("font")).family(), arabicFamily);
    auto* waiverItem = qobject_cast<QQuickItem*>(waiverLine);
    auto* waiverArabicItem = qobject_cast<QQuickItem*>(waiverArabic);
    QVERIFY(waiverItem && waiverArabicItem);
    window.grabWindow();
    QCOMPARE(waiverArabicItem->mapToScene(QPointF(0, 0)).x(),
             waiverItem->mapToScene(QPointF(0, 0)).x());
    QObject* confirm = buttonNamed(warningContent, QStringLiteral("bootCancelConfirmButton"));
    QVERIFY(confirm);
    const QString confirmProblem = bilingualActionProblem(
        confirm, QStringLiteral("Cancel this Play (5 minutes)"),
        QString::fromUtf8("إلغاء التشغيل (5 دقائق)"), arabicFamily);
    QVERIFY2(confirmProblem.isEmpty(), qPrintable(confirmProblem));
    // With the longest Cancel copy the confirm action stays inside the 960x640 window.
    auto* confirmItem = qobject_cast<QQuickItem*>(confirm);
    QVERIFY(confirmItem);
    QTRY_VERIFY_WITH_TIMEOUT(confirmItem->height() > 0, 2000);
    const QRectF confirmScene =
        confirmItem->mapRectToScene(QRectF(0, 0, confirmItem->width(), confirmItem->height()));
    QVERIFY2(confirmScene.top() >= 0.0 && confirmScene.bottom() <= 640.0
                 && confirmScene.left() >= 0.0 && confirmScene.right() <= 960.0,
             "the confirm action must stay inside 960x640 with the longest Cancel copy");

    // Keep waiting dismisses it and sends nothing.
    QObject* keep = buttonNamed(warningContent, QStringLiteral("bootCancelKeepButton"));
    QVERIFY(keep);
    const QString keepProblem = bilingualActionProblem(
        keep, QStringLiteral("Keep waiting"), QString::fromUtf8("مواصلة الانتظار"), arabicFamily);
    QVERIFY2(keepProblem.isEmpty(), qPrintable(keepProblem));
    QVERIFY(QMetaObject::invokeMethod(keep, "clicked"));
    QTRY_COMPARE(warning->property("visible").toBool(), false);
    QCOMPARE(client.cancelCalls(), 0);
    QCOMPARE(client.confirmBootCancelCalls(), 0);

    // Confirming the warning sends the marked boot cancel, once, through its own entry point.
    QVERIFY(QMetaObject::invokeMethod(cancel, "clicked"));
    QTRY_COMPARE(warning->property("visible").toBool(), true);
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QCOMPARE(client.confirmBootCancelCalls(), 1);
    QCOMPARE(client.cancelCalls(), 0);
    QTRY_COMPARE(warning->property("visible").toBool(), false);

    // A queue start cancels at once and unmarked: no warning, nothing asked.
    client.setStartPath(QStringLiteral("queue"));
    client.setSessionId(QStringLiteral("s-queue"));
    QVERIFY(QMetaObject::invokeMethod(cancel, "clicked"));
    QCOMPARE(client.cancelCalls(), 1);
    QCOMPARE(client.confirmBootCancelCalls(), 1);
    QCOMPARE(warning->property("visible").toBool(), false);
}

void TstUiPlay::staleBootCancelConfirmationSendsNothing()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // B7, as amended by 08-62 (W-1): a confirmation whose attempt was replaced (a new session id)
    // sends nothing; a confirmation shown with the fee whose path is no longer `boot` (the fee no
    // longer applies) sends the one unmarked Cancel.
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("boot"));
    client.setSessionId(QStringLiteral("s-boot"));
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
    QVERIFY(cancel);
    QTRY_COMPARE(cancel->property("visible").toBool(), true);
    QObject* warning = screen->findChild<QObject*>(QStringLiteral("bootCancelWarning"));
    QVERIFY(warning);
    QQuickItem* warningContent = popupContent(screen.data(), QStringLiteral("bootCancelWarning"));
    QVERIFY(warningContent);
    QObject* confirm = buttonNamed(warningContent, QStringLiteral("bootCancelConfirmButton"));
    QVERIFY(confirm);

    // The dialog showed `s-boot`; a new attempt named `s-next` is now on screen.
    QVERIFY(QMetaObject::invokeMethod(cancel, "clicked"));
    QTRY_COMPARE(warning->property("visible").toBool(), true);
    client.setSessionId(QStringLiteral("s-next"));
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QTRY_COMPARE(warning->property("visible").toBool(), false);
    QCOMPARE(client.confirmBootCancelCalls(), 0);
    QCOMPARE(client.cancelCalls(), 0);

    // The dialog showed `boot` with the fee; the start path changed to `queue` (free now), so the
    // confirmation sends once, unmarked.
    client.setSessionId(QStringLiteral("s-boot"));
    QVERIFY(QMetaObject::invokeMethod(cancel, "clicked"));
    QTRY_COMPARE(warning->property("visible").toBool(), true);
    client.setStartPath(QStringLiteral("queue"));
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QTRY_COMPARE(warning->property("visible").toBool(), false);
    QCOMPARE(client.confirmBootCancelCalls(), 1);
    QCOMPARE(client.lastConfirmBootCancelFeeApplies(), false);
    QCOMPARE(client.cancelCalls(), 0);
}

void TstUiPlay::pairedStartHidesCancel()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // ADR-0212 item 1 / ruling 1 (copy.md:715-718): no Cancel after pairing. On boot and queue
    // starts Cancel is visible before pairing and hidden the moment RentaPC's own pairing
    // completes; the customer ends inside the stream instead.
    FakeShellClient client;
    client.setConnectStage(1);
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
    QVERIFY(cancel);
    for (const QString& path : { QStringLiteral("boot"), QStringLiteral("queue") }) {
        client.setRenterPaired(false);
        client.setStartPath(path);
        client.setSessionId(QStringLiteral("s-") + path);
        QTRY_COMPARE(cancel->property("visible").toBool(), true);
        client.setRenterPaired(true);
        QTRY_COMPARE(cancel->property("visible").toBool(), false);
    }
}

void TstUiPlay::pairingWhileTheWarningIsOpenClosesIt()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // ADR-0212 item 1: pairing completes while the fee warning is open. Cancel is gone, so the
    // warning must close with it and nothing is sent.
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("boot"));
    client.setSessionId(QStringLiteral("s-boot"));
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
    QVERIFY(cancel);
    QTRY_COMPARE(cancel->property("visible").toBool(), true);
    QObject* warning = screen->findChild<QObject*>(QStringLiteral("bootCancelWarning"));
    QVERIFY(warning);
    QVERIFY(QMetaObject::invokeMethod(cancel, "clicked"));
    QTRY_COMPARE(warning->property("visible").toBool(), true);

    client.setRenterPaired(true);
    QTRY_COMPARE(warning->property("visible").toBool(), false);
    QTRY_COMPARE(cancel->property("visible").toBool(), false);
    QCOMPARE(client.confirmBootCancelCalls(), 0);
    QCOMPARE(client.cancelCalls(), 0);
}

void TstUiPlay::aFastStartShowsNoCancelBeforeOrAfterPairing()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // QUIT-03 / ADR-0212 item 1: a fast start never offers Cancel, even with the fee fact set and
    // after pairing completes.
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("fast"));
    client.setCancelMinimumApplies(true);
    client.setSessionId(QStringLiteral("s-fast"));
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
    QVERIFY(cancel);
    QTRY_COMPARE(cancel->property("visible").toBool(), false);
    client.setRenterPaired(true);
    QTRY_COMPARE(cancel->property("visible").toBool(), false);
}

void TstUiPlay::aResumeShowsNoCancel()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // QUIT-03 / ADR-0212 item 1: a Resume never offers Cancel, whatever the path and fee fact say.
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("boot"));
    client.setCancelMinimumApplies(true);
    client.setSessionId(QStringLiteral("s-resumed"));
    client.setConnectingFromHold(true);
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
    QVERIFY(cancel);
    QTRY_COMPARE(cancel->property("visible").toBool(), false);
}

void TstUiPlay::anAttributedQueueWakeShowsTheFeeConfirmation()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // 3.68.0/ADR-0212 item 2: the server's own per-Play fact - not the start path - decides whether
    // Cancel asks first with the disclosed fee. A queue start with an attributed wake shows the
    // confirmation, captures the attempt and the flag, and sends only on confirm.
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("queue"));
    client.setCancelMinimumApplies(true);
    client.setSessionId(QStringLiteral("s-queue"));
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
    QVERIFY(cancel);
    QTRY_COMPARE(cancel->property("visible").toBool(), true);
    QObject* warning = screen->findChild<QObject*>(QStringLiteral("bootCancelWarning"));
    QVERIFY(warning);
    QQuickItem* warningContent = popupContent(screen.data(), QStringLiteral("bootCancelWarning"));
    QVERIFY(warningContent);
    QObject* warningLine = itemNamed(warningContent, QStringLiteral("bootCancelWarningLine"));
    QVERIFY(warningLine);
    QVERIFY2(warningLine->property("text").toString().contains(
                 QStringLiteral("Cancelling charges 5 wallet minutes")),
             "the confirmation states the fee the server says applies");
    QObject* confirm = buttonNamed(warningContent, QStringLiteral("bootCancelConfirmButton"));
    QVERIFY(confirm);

    QVERIFY(QMetaObject::invokeMethod(cancel, "clicked"));
    QTRY_COMPARE(warning->property("visible").toBool(), true);
    QCOMPARE(warning->property("shownSessionId").toString(), QStringLiteral("s-queue"));
    QVERIFY(warning->property("shownFeeApplies").toBool());
    QCOMPARE(client.cancelCalls(), 0);
    QCOMPARE(client.confirmBootCancelCalls(), 0);

    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QTRY_COMPARE(warning->property("visible").toBool(), false);
    QCOMPARE(client.confirmBootCancelCalls(), 1);
    QCOMPARE(client.lastConfirmBootCancelSessionId(), QStringLiteral("s-queue"));
    QVERIFY(client.lastConfirmBootCancelFeeApplies());
    QCOMPARE(client.cancelCalls(), 0);
}

void TstUiPlay::aQueueWaitWithNoWakeCancelsWithoutAQuestion()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // ADR-0212 item 2: a queue wait with no sent wake is free - the server's false sends the strict
    // Cancel at once with no fee warning.
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("queue"));
    client.setCancelMinimumApplies(false);
    client.setSessionId(QStringLiteral("s-queue"));
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
    QVERIFY(cancel);
    QTRY_COMPARE(cancel->property("visible").toBool(), true);
    QObject* warning = screen->findChild<QObject*>(QStringLiteral("bootCancelWarning"));
    QVERIFY(warning);

    QVERIFY(QMetaObject::invokeMethod(cancel, "clicked"));
    QTRY_COMPARE(client.cancelCalls(), 1);
    QCOMPARE(client.confirmBootCancelCalls(), 0);
    QCOMPARE(warning->property("visible").toBool(), false);
}

void TstUiPlay::connectingSeatHoldPopupOffersTheFourLengthsAndSendsTheOnePressed()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // copy.md § Play flow: one popup, the four lengths, the note that says where the time comes
    // from, and nothing else. The length pressed is the length asked for (T-08-13/T-08-14).
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("boot"));
    client.setSeatHoldState(false, false, 0, false, QString(), QString());
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* hold = buttonNamed(screen.data(), QStringLiteral("holdSeatButton"));
    QVERIFY(hold);
    QTRY_COMPARE(hold->property("visible").toBool(), true);
    QCOMPARE(hold->property("text").toString(), QStringLiteral("Hold my seat"));

    QVERIFY(QMetaObject::invokeMethod(hold, "clicked"));
    QObject* popup = screen->findChild<QObject*>(QStringLiteral("seatHoldPopup"));
    QVERIFY2(popup, "Hold my seat opens one popup");
    QTRY_COMPARE(popup->property("visible").toBool(), true);

    QQuickItem* holdLines = popupContent(screen.data(), QStringLiteral("seatHoldPopup"));
    QObject* body = itemNamed(holdLines, QStringLiteral("seatHoldBody"));
    QVERIFY(body);
    QTRY_COMPARE(body->property("text").toString(),
                 QStringLiteral("We can hold your seat until you come back. A PC will be switched "
                                "on and wait for you."));
    QObject* bodyArabic = itemNamed(holdLines, QStringLiteral("seatHoldBodyArabic"));
    QVERIFY2(bodyArabic, "the hold popup states its offer in Arabic too");
    QCOMPARE(bodyArabic->property("text").toString(),
             QString::fromUtf8("يمكننا الاحتفاظ بمقعدك حتى تعود. سيتم تشغيل جهاز كمبيوتر وينتظرك."));
    QObject* note = itemNamed(holdLines, QStringLiteral("seatHoldNote"));
    QVERIFY(note);
    QCOMPARE(note->property("text").toString(),
             QStringLiteral("Waiting is free. The time you choose is a limit, not an advance "
                            "charge: billing starts when your PC is ready, up to that time or "
                            "until your balance runs out."));
    QObject* noteArabic = itemNamed(holdLines, QStringLiteral("seatHoldNoteArabic"));
    QVERIFY2(noteArabic, "the READY-billing note is shown in Arabic too");
    QCOMPARE(noteArabic->property("text").toString(),
             QString::fromUtf8("الانتظار مجاني. المدة التي تختارها حدّ أقصى لا يُخصم مقدّمًا: "
                               "يبدأ الخصم من رصيدك عندما يصبح جهازك جاهزًا، إلى حدّ تلك المدة أو "
                               "حتى ينفد رصيدك."));

    // WR-01: each length and the dismissal carry the deck's English label with its Arabic beneath.
    struct Length
    {
        const char* button;
        const char* label;
        const char* arabic;
        int minutes;
    };
    const Length lengths[] = {
        { "seatHold10Button", "10 minutes", "10 دقائق", 10 },
        { "seatHold30Button", "30 minutes", "30 دقيقة", 30 },
        { "seatHold60Button", "1 hour", "ساعة واحدة", 60 },
        { "seatHoldNoLimitButton", "No limit", "بلا حد", 0 },
    };
    QVERIFY(holdLines);
    const QString arabicFamily =
        qvariant_cast<QFont>(noteArabic->property("font")).family();
    for (const Length& one : lengths) {
        QObject* button = buttonNamed(holdLines, QString::fromLatin1(one.button));
        QVERIFY2(button, one.button);
        QTRY_COMPARE(button->property("visible").toBool(), true);
        const QString problem = bilingualActionProblem(button, QString::fromLatin1(one.label),
                                                       QString::fromUtf8(one.arabic), arabicFamily);
        QVERIFY2(problem.isEmpty(), qPrintable(problem));
    }

    // Keep waiting dismisses the popup and asks for no hold.
    QObject* dismiss = buttonNamed(holdLines, QStringLiteral("seatHoldKeepButton"));
    QVERIFY2(dismiss, "the hold popup can be dismissed without choosing a length");
    const QString dismissProblem = bilingualActionProblem(
        dismiss, QStringLiteral("Keep waiting"), QString::fromUtf8("مواصلة الانتظار"), arabicFamily);
    QVERIFY2(dismissProblem.isEmpty(), qPrintable(dismissProblem));
    // The two-line labels fit the existing 40px ghost target, so the popup grows by nothing.
    for (const char* name : { "seatHold10Button", "seatHold30Button", "seatHold60Button",
                              "seatHoldNoLimitButton", "seatHoldKeepButton" }) {
        QObject* button = buttonNamed(holdLines, QString::fromLatin1(name));
        QVERIFY2(button && button->property("height").toReal() == 40.0,
                 qPrintable(QString::fromLatin1(name) + QStringLiteral(" is %1px tall")
                                .arg(button ? button->property("height").toReal() : -1)));
    }
    QVERIFY(QMetaObject::invokeMethod(dismiss, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), false);
    QVERIFY(client.seatHoldRequests().isEmpty());

    QVERIFY(QMetaObject::invokeMethod(hold, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), true);
    QVERIFY(QMetaObject::invokeMethod(
        buttonNamed(holdLines, QStringLiteral("seatHold30Button")), "clicked"));
    QCOMPARE(client.seatHoldRequests(), QList<int>{ 30 });
    QTRY_COMPARE(popup->property("visible").toBool(), false);

    QVERIFY(QMetaObject::invokeMethod(hold, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), true);
    QVERIFY(QMetaObject::invokeMethod(
        buttonNamed(holdLines, QStringLiteral("seatHoldNoLimitButton")), "clicked"));
    QCOMPARE(client.seatHoldRequests(), (QList<int>{ 30, 0 }));
}

void TstUiPlay::recoveredWaitPopupBindsItsShownSnapshotAndRejectsStaleTerms()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // B7 (reopened wait): End hold asks first with the deck's pre-READY body for the path, and
    // sends the customer's own release only when the snapshot the popup showed still names the
    // wait on screen (attempt, path, length, no-limit and billing origin). A stale confirmation
    // sends nothing; the queue wait keeps its free copy.
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("boot"));
    client.setSessionId(QStringLiteral("s-wait"));
    client.setHeldWaitState(true, QStringLiteral("s-wait"), QStringLiteral("boot"), 30, false,
                            QStringLiteral("ready"));
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* release = buttonNamed(screen.data(), QStringLiteral("releaseHeldWaitButton"));
    QVERIFY(release);
    QTRY_COMPARE(release->property("visible").toBool(), true);

    QObject* popup = screen->findChild<QObject*>(QStringLiteral("endHeldWaitPopup"));
    QVERIFY2(popup, "the recovered wait has its one End hold popup");
    QQuickItem* popupLines = popupContent(screen.data(), QStringLiteral("endHeldWaitPopup"));
    QVERIFY(popupLines);
    QObject* body = itemNamed(popupLines, QStringLiteral("endHeldWaitBody"));
    QVERIFY(body);
    QObject* bodyArabic = itemNamed(popupLines, QStringLiteral("endHeldWaitBodyArabic"));
    QVERIFY(bodyArabic);
    QObject* confirm = buttonNamed(popupLines, QStringLiteral("endHeldWaitConfirmButton"));
    QVERIFY(confirm);
    QObject* keep = buttonNamed(popupLines, QStringLiteral("endHeldWaitKeepButton"));
    QVERIFY(keep);
    const QString bootBody = QStringLiteral(
        "Ending it gives up your seat and stops the hold now. Cancelling charges 5 wallet "
        "minutes, limited to your balance, and Play is locked for 60 seconds; a second Cancel "
        "within 10 minutes locks it for 10 minutes.");
    const QString bootBodyArabic = QString::fromUtf8(
        "إنهاء الحجز يعني التخلي عن مقعدك وإيقافه الآن. سيتم خصم 5 دقائق من رصيدك، في حدود "
        "رصيدك المتاح، وسيُغلق زرّ اللعب لمدة 60 ثانية؛ والإلغاء الثاني خلال 10 دقائق يغلقه "
        "لمدة 10 دقائق.");

    // A reopened boot wait shows the fee before anything is sent.
    QVERIFY(QMetaObject::invokeMethod(release, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), true);
    QTRY_COMPARE(body->property("text").toString(), bootBody);
    QCOMPARE(bodyArabic->property("text").toString(), bootBodyArabic);
    // 08-35 (screens.md:1397, copy.md:716-717): a boot hold's fee warning carries the same waiver
    // line as the Cancel confirmation, English then Arabic, in the Arabic face.
    QObject* waiver = itemNamed(popupLines, QStringLiteral("endHeldWaitWaiver"));
    QVERIFY2(waiver, "the boot End hold carries the waiver line");
    QVERIFY(effectivelyVisible(waiver));
    QCOMPARE(waiver->property("text").toString(),
             QStringLiteral("If we detect the PC could not start your stream, you are not charged."));
    QObject* waiverArabic = itemNamed(popupLines, QStringLiteral("endHeldWaitWaiverArabic"));
    QVERIFY2(waiverArabic, "the boot End hold carries the Arabic waiver line");
    QVERIFY(effectivelyVisible(waiverArabic));
    QCOMPARE(waiverArabic->property("text").toString(),
             QString::fromUtf8("إذا رصدنا تعذّر بدء البث على الجهاز، فلن يتم خصم أي مبلغ."));
    QCOMPARE(qvariant_cast<QFont>(waiverArabic->property("font")).family(),
             qvariant_cast<QFont>(bodyArabic->property("font")).family());
    QTRY_COMPARE(confirm->property("text").toString(),
                 QStringLiteral("End hold (5 minutes)"));
    // WR-01: both actions carry the deck's English label with its Arabic label beneath it.
    const QString arabicFamily = qvariant_cast<QFont>(bodyArabic->property("font")).family();
    const QString bootConfirmProblem = bilingualActionProblem(
        confirm, QStringLiteral("End hold (5 minutes)"),
        QString::fromUtf8("إنهاء الحجز (5 دقائق)"), arabicFamily);
    QVERIFY2(bootConfirmProblem.isEmpty(), qPrintable(bootConfirmProblem));
    const QString keepProblem = bilingualActionProblem(
        keep, QStringLiteral("Keep it"), QString::fromUtf8("الإبقاء عليه"), arabicFamily);
    QVERIFY2(keepProblem.isEmpty(), qPrintable(keepProblem));

    // Keep it dismisses the popup and sends nothing.
    QVERIFY(QMetaObject::invokeMethod(keep, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), false);
    QCOMPARE(client.releaseHeldWaitCalls(), 0);

    // Confirming the unchanged snapshot sends the release once.
    QVERIFY(QMetaObject::invokeMethod(release, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), true);
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), false);
    QCOMPARE(client.releaseHeldWaitCalls(), 1);
    QCOMPARE(client.releaseHeldWaitStartPaths(), QStringList{ QStringLiteral("boot") });

    // The terms change after the popup opened: the same confirmation sends nothing.
    QVERIFY(QMetaObject::invokeMethod(release, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), true);
    client.setHeldWaitState(true, QStringLiteral("s-wait"), QStringLiteral("boot"), 60, false,
                            QStringLiteral("request"));
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), false);
    QCOMPARE(client.releaseHeldWaitCalls(), 1);

    // The waiting seat (a different attempt) replaces it: still nothing.
    QVERIFY(QMetaObject::invokeMethod(release, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), true);
    client.setHeldWaitState(true, QStringLiteral("s-other"), QStringLiteral("boot"), 60, false,
                            QStringLiteral("request"));
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), false);
    QCOMPARE(client.releaseHeldWaitCalls(), 1);

    // READY converts the wait: it belongs to Home, so the view leaves the held button and a stale
    // confirmation of the wait that used to be there sends nothing.
    QVERIFY(QMetaObject::invokeMethod(release, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), true);
    client.setHeldWaitState(false, QString(), QString(), 0, false, QString());
    QTRY_COMPARE(release->property("visible").toBool(), false);
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), false);
    QCOMPARE(client.releaseHeldWaitCalls(), 1);

    // A queue wait keeps its free copy and its own unmarked action.
    client.setHeldWaitState(true, QStringLiteral("s-queue"), QStringLiteral("queue"), 10, false,
                            QStringLiteral("ready"));
    QTRY_COMPARE(release->property("visible").toBool(), true);
    QVERIFY(QMetaObject::invokeMethod(release, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), true);
    QTRY_COMPARE(body->property("text").toString(),
                 QStringLiteral("Ending it gives up your place in line."));
    QCOMPARE(bodyArabic->property("text").toString(),
             QString::fromUtf8("إنهاؤه يعني التخلي عن مكانك في قائمة الانتظار."));
    // The queue hold is free, so there is no fee to waive and neither waiver line is shown.
    QVERIFY(!effectivelyVisible(waiver));
    QVERIFY(!effectivelyVisible(waiverArabic));
    QTRY_COMPARE(confirm->property("text").toString(), QStringLiteral("End hold"));
    const QString queueConfirmProblem = bilingualActionProblem(
        confirm, QStringLiteral("End hold"), QString::fromUtf8("إنهاء الحجز"), arabicFamily);
    QVERIFY2(queueConfirmProblem.isEmpty(), qPrintable(queueConfirmProblem));
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), false);
    QCOMPARE(client.releaseHeldWaitCalls(), 2);
    QCOMPARE(client.releaseHeldWaitStartPaths(),
             (QStringList{ QStringLiteral("boot"), QStringLiteral("queue") }));
}

void TstUiPlay::theHeldQueueWaitReleaseShowsTheFeeWhenItApplies()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // 3.68.0/ADR-0212 item 2 (B3-08): the held-wait End hold popup picks its fee or free body,
    // both waiver lines and both action labels from the server's flag, whatever the start path.
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("queue"));
    client.setSessionId(QStringLiteral("s-queue"));
    // A queue start with the server flag true: fee body, both waiver lines and the fee action.
    client.setHeldWaitState(true, QStringLiteral("s-queue"), QStringLiteral("queue"), 10, false,
                            QStringLiteral("ready"), false, 1);
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* release = buttonNamed(screen.data(), QStringLiteral("releaseHeldWaitButton"));
    QVERIFY(release);
    QObject* popup = screen->findChild<QObject*>(QStringLiteral("endHeldWaitPopup"));
    QVERIFY(popup);
    QQuickItem* popupLines = popupContent(screen.data(), QStringLiteral("endHeldWaitPopup"));
    QVERIFY(popupLines);
    QObject* body = itemNamed(popupLines, QStringLiteral("endHeldWaitBody"));
    QVERIFY(body);
    QObject* bodyArabic = itemNamed(popupLines, QStringLiteral("endHeldWaitBodyArabic"));
    QVERIFY(bodyArabic);
    QObject* waiver = itemNamed(popupLines, QStringLiteral("endHeldWaitWaiver"));
    QVERIFY(waiver);
    QObject* waiverArabic = itemNamed(popupLines, QStringLiteral("endHeldWaitWaiverArabic"));
    QVERIFY(waiverArabic);
    QObject* confirm = buttonNamed(popupLines, QStringLiteral("endHeldWaitConfirmButton"));
    QVERIFY(confirm);

    const QString feeBody = QStringLiteral(
        "Ending it gives up your seat and stops the hold now. Cancelling charges 5 wallet "
        "minutes, limited to your balance, and Play is locked for 60 seconds; a second Cancel "
        "within 10 minutes locks it for 10 minutes.");
    const QString feeBodyArabic = QString::fromUtf8(
        "إنهاء الحجز يعني التخلي عن مقعدك وإيقافه الآن. سيتم خصم 5 دقائق من رصيدك، في حدود "
        "رصيدك المتاح، وسيُغلق زرّ اللعب لمدة 60 ثانية؛ والإلغاء الثاني خلال 10 دقائق يغلقه "
        "لمدة 10 دقائق.");
    const QString freeBody = QStringLiteral("Ending it gives up your place in line.");
    const QString freeBodyArabic =
        QString::fromUtf8("إنهاؤه يعني التخلي عن مكانك في قائمة الانتظار.");

    QVERIFY(QMetaObject::invokeMethod(release, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), true);
    QTRY_COMPARE(body->property("text").toString(), feeBody);
    QCOMPARE(bodyArabic->property("text").toString(), feeBodyArabic);
    QVERIFY2(effectivelyVisible(waiver), "the fee popup shows the waiver line");
    QVERIFY2(effectivelyVisible(waiverArabic), "the fee popup shows the Arabic waiver line");
    QTRY_COMPARE(confirm->property("text").toString(), QStringLiteral("End hold (5 minutes)"));
    QCOMPARE(confirm->property("arabicText").toString(),
             QString::fromUtf8("إنهاء الحجز (5 دقائق)"));
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), false);
    QCOMPARE(client.releaseHeldWaitCalls(), 1);
    QCOMPARE(client.releaseHeldWaitFeeApplies().size(), 1);
    QCOMPARE(client.releaseHeldWaitFeeApplies().first(), true);

    // A boot start with the server flag false: free body, hidden waiver lines and the plain action,
    // proving all six bindings follow the flag, not the start path.
    client.setHeldWaitState(true, QStringLiteral("s-boot"), QStringLiteral("boot"), 30, false,
                            QStringLiteral("request"), false, 0);
    QVERIFY(QMetaObject::invokeMethod(release, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), true);
    QTRY_COMPARE(body->property("text").toString(), freeBody);
    QCOMPARE(bodyArabic->property("text").toString(), freeBodyArabic);
    QVERIFY(!effectivelyVisible(waiver));
    QVERIFY(!effectivelyVisible(waiverArabic));
    QTRY_COMPARE(confirm->property("text").toString(), QStringLiteral("End hold"));
    QCOMPARE(confirm->property("arabicText").toString(),
             QString::fromUtf8("إنهاء الحجز"));
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), false);
    QCOMPARE(client.releaseHeldWaitCalls(), 2);
    QCOMPARE(client.releaseHeldWaitFeeApplies().size(), 2);
    QCOMPARE(client.releaseHeldWaitFeeApplies().at(1), false);
}

void TstUiPlay::aHeldWaitPopupShownFreeReopensWithTheFeeWhenItApplies()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // 08-62 (W-1): the popup showed no fee; the fee now applies. Confirming sends nothing and
    // asks the popup to reopen, now showing the fee; the reopened confirmation sends the marked
    // release once.
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("queue"));
    client.setSessionId(QStringLiteral("s-queue"));
    client.setHeldWaitState(true, QStringLiteral("s-queue"), QStringLiteral("queue"), 10, false,
                            QStringLiteral("ready"), false, 0);
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* release = buttonNamed(screen.data(), QStringLiteral("releaseHeldWaitButton"));
    QVERIFY(release);
    QObject* popup = screen->findChild<QObject*>(QStringLiteral("endHeldWaitPopup"));
    QVERIFY(popup);
    QQuickItem* popupLines = popupContent(screen.data(), QStringLiteral("endHeldWaitPopup"));
    QVERIFY(popupLines);
    QObject* body = itemNamed(popupLines, QStringLiteral("endHeldWaitBody"));
    QVERIFY(body);
    QObject* confirm = buttonNamed(popupLines, QStringLiteral("endHeldWaitConfirmButton"));
    QVERIFY(confirm);

    QVERIFY(QMetaObject::invokeMethod(release, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), true);
    QTRY_COMPARE(body->property("text").toString(),
                 QStringLiteral("Ending it gives up your place in line."));

    // The fee now applies while the popup is open. Confirming sends nothing: the fake refuses
    // and asks the popup to reopen with the fee.
    client.setHeldWaitState(true, QStringLiteral("s-queue"), QStringLiteral("queue"), 10, false,
                            QStringLiteral("ready"), false, 1);
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), true);
    QTRY_COMPARE(body->property("text").toString(),
                 QStringLiteral("Ending it gives up your seat and stops the hold now. Cancelling "
                                "charges 5 wallet minutes, limited to your balance, and Play is "
                                "locked for 60 seconds; a second Cancel within 10 minutes locks it "
                                "for 10 minutes."));
    QTRY_COMPARE(confirm->property("text").toString(),
                 QStringLiteral("End hold (5 minutes)"));
    QCOMPARE(client.releaseHeldWaitCalls(), 0);

    // The reopened popup's confirmation sends the marked release once.
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), false);
    QCOMPARE(client.releaseHeldWaitCalls(), 1);
    QCOMPARE(client.releaseHeldWaitFeeApplies().size(), 1);
    QCOMPARE(client.releaseHeldWaitFeeApplies().first(), true);
}

void TstUiPlay::aPassiveRecoveredHeldWaitShowsOnlyEndHold()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // 3.68.0/ADR-0212 item 2 (B3-08): a recovered waiting seat is not this device's attempt, so
    // Cancel stays hidden and End hold is the only release; a second Hold my seat is not offered.
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("boot"));
    client.setHeldWaitState(true, QStringLiteral("s-wait"), QStringLiteral("queue"), 10, false,
                            QStringLiteral("ready"), false, 1);
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
    QObject* hold = buttonNamed(screen.data(), QStringLiteral("holdSeatButton"));
    QObject* release = buttonNamed(screen.data(), QStringLiteral("releaseHeldWaitButton"));
    QVERIFY(cancel);
    QVERIFY(hold);
    QVERIFY(release);
    QTRY_COMPARE(release->property("visible").toBool(), true);
    QTRY_COMPARE(cancel->property("visible").toBool(), false);
    QTRY_COMPARE(hold->property("visible").toBool(), false);
}

void TstUiPlay::connectingSeatHoldBusyDisablesCancelAndHold()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // While the request is out, neither control can send a second thing: Cancel is disabled and
    // Hold my seat shows its busy state (ui.md § 7: a loading button keeps its width).
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("queue"));
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
    QObject* hold = buttonNamed(screen.data(), QStringLiteral("holdSeatButton"));
    QVERIFY(cancel);
    QVERIFY(hold);
    QTRY_COMPARE(hold->property("visible").toBool(), true);
    QTRY_COMPARE(cancel->property("enabled").toBool(), true);

    client.setSeatHoldState(false, true, 0, false, QString(), QString());
    QTRY_COMPARE(cancel->property("enabled").toBool(), false);
    QTRY_COMPARE(hold->property("enabled").toBool(), false);
    QTRY_COMPARE(hold->property("busy").toBool(), true);

    client.setSeatHoldState(false, false, 0, false, QString(), QString());
    QTRY_COMPARE(cancel->property("enabled").toBool(), true);
    QTRY_COMPARE(hold->property("enabled").toBool(), true);
    QTRY_COMPARE(hold->property("busy").toBool(), false);
}

void TstUiPlay::connectingSeatHeldReadsTheChosenLengthInBothLanguages()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // copy.md § Play flow: once held, the screen says so and names the length in the deck's own
    // words, English above Arabic in one non-mirrored layout (ADR-0043). The length buttons are gone;
    // Cancel stays.
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("boot"));
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    client.setSeatHoldState(true, false, 60, false, QStringLiteral("1 hour"),
                           QString::fromUtf8("ساعة واحدة"));
    QObject* heldItem = itemNamed(screen.data(), QStringLiteral("seatHeld"));
    QVERIFY(heldItem);
    QTRY_COMPARE(heldItem->property("visible").toBool(), true);
    QObject* heldLine = itemNamed(screen.data(), QStringLiteral("seatHeldLine"));
    QVERIFY(heldLine);
    QCOMPARE(heldLine->property("text").toString(), QStringLiteral("Your seat is held."));
    QObject* length = itemNamed(screen.data(), QStringLiteral("seatHeldLength"));
    QVERIFY(length);
    QCOMPARE(length->property("text").toString(), QStringLiteral("1 hour"));
    QObject* arabic = itemNamed(screen.data(), QStringLiteral("seatHeldArabic"));
    QVERIFY(arabic);
    QCOMPARE(arabic->property("text").toString(), QString::fromUtf8("تم الاحتفاظ بمقعدك."));

    QObject* hold = buttonNamed(screen.data(), QStringLiteral("holdSeatButton"));
    QVERIFY(hold);
    QTRY_COMPARE(hold->property("visible").toBool(), false);
    QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
    QVERIFY(cancel);
    QTRY_COMPARE(cancel->property("visible").toBool(), true);
}

void TstUiPlay::connectingSeatHoldRefusalShowsTheServersSentenceAndStaysPut()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // A refusal is not a failure of the Play: the customer stays on this screen with the server's
    // own sentence and its reference, and both controls usable again.
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("boot"));
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    client.setSeatHoldState(false, false, 0, false, QString(), QString(),
                           QStringLiteral("This seat can't be held."),
                           QStringLiteral("SH-5H0LD1"));
    QObject* line = itemNamed(screen.data(), QStringLiteral("seatHoldErrorLine"));
    QVERIFY(line);
    QTRY_COMPARE(line->property("visible").toBool(), true);
    QCOMPARE(line->property("text").toString(), QStringLiteral("This seat can't be held."));
    QObject* reference = itemNamed(screen.data(), QStringLiteral("seatHoldErrorReference"));
    QVERIFY(reference);
    QCOMPARE(reference->property("text").toString(), QStringLiteral("SH-5H0LD1"));

    QObject* stalled = itemNamed(screen.data(), QStringLiteral("stalled"));
    QVERIFY(stalled);
    QCOMPARE(stalled->property("visible").toBool(), false);
    QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
    QVERIFY(cancel);
    QTRY_COMPARE(cancel->property("enabled").toBool(), true);
}

void TstUiPlay::homePlayUnlocksWhenTheAccountReadFails()
{
    // 04-29 T2 (D8, 04-28 live): a failed account read must end in `error`, never stay `loading`.
    // While the read is in flight Play waits; once it has failed, Play must be usable again.
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    auto* item = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(item);
    QQuickWindow window;
    window.resize(960, 640);
    item->setParentItem(window.contentItem());
    item->setPosition(QPointF(0, 64));
    item->setSize(QSizeF(960, 576));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QVERIFY(play);

    // The read is in flight: a press waits for it, and starts nothing yet.
    client.setAccountState(QStringLiteral("loading"));
    QVERIFY(play->property("enabled").toBool());
    QVERIFY(QMetaObject::invokeMethod(play, "clicked"));
    QVERIFY(play->property("busy").toBool());
    QVERIFY(!play->property("enabled").toBool());

    // The read failed: the identity is unknown for good, and the control is usable (its own
    // actions carry the refusal). Never `loading`, which would keep Play spinning forever.
    client.setAccountState(QStringLiteral("error"));
    QTRY_VERIFY2(play->property("enabled").toBool(),
                 "a failed account read must unlock Play as an error, not leave it loading");
    QVERIFY(!play->property("busy").toBool());
    QCOMPARE(client.starts(), 0);
    QVERIFY(QMetaObject::invokeMethod(play, "clicked"));
    QCOMPARE(client.starts(), 1);
}

void TstUiPlay::homeShowsTheHoldEndedSentence()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    const QString sentence = QStringLiteral("This hold has ended. No new session was started.");
    client.setFailure(sentence, QStringLiteral("SH-9K2XQ1"));
    client.setHomeStatus(QStringLiteral("refused"));

    QTRY_VERIFY(findVisibleTextItem(screen.data(), sentence));
    QVERIFY(findVisibleTextItem(screen.data(), QStringLiteral("SH-9K2XQ1")));
}

void TstUiPlay::homeNoLongerCarriesTheBalanceElement()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    client.setBalance(135, QStringLiteral("2 h 15 min"), false);

    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    // The balance moved to the header, which is on every signed-in screen (CUST-06, D-19). Two
    // pills on Home would be two sources of the same number.
    QVERIFY2(!screen->findChild<QObject*>(QStringLiteral("balancePill")),
             "Home must not carry its own balance element: the header does");
    QVERIFY(!findVisibleTextItem(screen.data(), QStringLiteral("2 h 15 min")));
}

void TstUiPlay::aRecoveredWaitingSeatOffersTheOneEndHold()
{
    // H12 / ADR-0203 AM-4 / B3: a seat recovered on a fresh launch (this device has no attempt of
    // its own) draws the held lines from the passive read and exactly one `End hold`. The action
    // asks first with the deck's pre-READY body for the start path (copy.md:721-727), then sends the
    // customer's own release. Closing the app sends nothing and keeps the hold, so this is the only
    // way out of the view. The screen is read as source, as above, because the real client and
    // window only exist in the application.
    const QString connecting = readSource(guiDir() + QStringLiteral("/ConnectingScreen.qml"));
    QVERIFY2(!connecting.isEmpty(), "ConnectingScreen.qml must be readable");

    QVERIFY2(connecting.contains(QStringLiteral("readonly property bool passiveWait")),
             "the screen must know when it shows a seat it only recovered");
    QVERIFY2(connecting.contains(QStringLiteral("objectName: \"releaseHeldWaitButton\"")),
             "the recovered wait needs its one action");
    QVERIFY2(connecting.contains(QStringLiteral(
                 "root.client.releaseHeldWait(endHeldWaitPopup.shownSessionId, "
                 "endHeldWaitPopup.shownStartPath, endHeldWaitPopup.shownMinutes, "
                 "endHeldWaitPopup.shownNoLimit, endHeldWaitPopup.shownBillingFrom, "
                 "endHeldWaitPopup.shownFeeApplies)")),
             "the action must hand the facade the snapshot the popup showed, not read it back");
    QVERIFY2(connecting.contains(QStringLiteral("objectName: \"endHeldWaitPopup\"")),
             "the release asks first (copy.md § End hold before READY)");
    QVERIFY2(connecting.contains(
                 QStringLiteral("Ending it gives up your place in line.")),
             "a queue wait says what ending it costs");
    QVERIFY2(connecting.contains(
                 QStringLiteral("إنهاؤه يعني التخلي عن مكانك في قائمة الانتظار.")),
             "the queue wait states it in Arabic too");
    QVERIFY2(connecting.contains(QStringLiteral(
                 "Ending it gives up your seat and stops the hold now. Cancelling charges 5 "
                 "wallet minutes, limited to your balance, and Play is locked for 60 seconds; a "
                 "second Cancel within 10 minutes locks it for 10 minutes.")),
             "a boot hold says what ending it costs (08-14 copy)");
    QVERIFY2(connecting.contains(QStringLiteral(
                 "إنهاء الحجز يعني التخلي عن مقعدك وإيقافه الآن. سيتم خصم 5 دقائق من رصيدك، "
                 "في حدود رصيدك المتاح، وسيُغلق زرّ اللعب لمدة 60 ثانية؛ والإلغاء الثاني خلال "
                 "10 دقائق يغلقه لمدة 10 دقائق.")),
             "the boot hold states the fee in Arabic too");
    QVERIFY2(connecting.contains(QStringLiteral("End hold (5 minutes)")),
             "the boot hold's destructive action names the five-minute fee");
    QVERIFY2(connecting.contains(QStringLiteral("text: qsTr(\"Keep it\")")),
             "the popup can be left alone, keeping the hold");

    // The recovered view is not an attempt of its own: no second Hold and no strict Cancel, and
    // nothing on this screen asks the server for a seat or opens the End question.
    QVERIFY2(connecting.contains(QStringLiteral("!root.passiveWait && !root.heldSeat")),
             "Hold my seat is hidden once the seat is kept, wherever it was kept");
    QVERIFY2(connecting.contains(QStringLiteral("!root.resumeFromHold && !root.passiveWait")),
             "Cancel is hidden on a recovered wait, which has no attempt to cancel");
    QVERIFY2(!connecting.contains(QStringLiteral("requestEndChoice")),
             "Connecting never opens the End question (ADR-0187 AD-1)");
}

namespace {

// Every text any item in `root`'s visual tree prints, delegates included.
void collectTexts(QQuickItem* item, QStringList* out)
{
    for (QQuickItem* child : item->childItems()) {
        if (child->metaObject()->indexOfProperty("text") >= 0
                && child->metaObject()->indexOfProperty("font") >= 0) {
            out->append(child->property("text").toString());
        }
        collectTexts(child, out);
    }
}

// What each of the stepper's three stages looks like, in order, read from the stage rows themselves.
QStringList stepperLooks(QObject* stepper)
{
    QStringList looks;
    for (int index = 0; index < 3; ++index) {
        QObject* row = itemNamed(stepper, QStringLiteral("stage%1").arg(index));
        looks.append(row ? row->property("look").toString() : QStringLiteral("<missing>"));
    }
    return looks;
}

// The stage names the stepper prints, in order.
QStringList stepperNames(QObject* stepper)
{
    QStringList names;
    for (QObject* item : itemsNamed(stepper, QStringLiteral("stageName"))) {
        names.append(item->property("text").toString());
    }
    return names;
}

} // namespace

void TstUiPlay::theStepperDrawsThreeStagesFromTheFacadesStageAndNothingElse()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;

    QString error;
    QScopedPointer<QObject> stepper(instantiate(&engine, QStringLiteral("SeatHubStepper.qml"), &error));
    QVERIFY2(stepper, qPrintable(error));
    stepper->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client)));

    // Three stages, in the copy deck's own words: not five, and none of the two the deck retired.
    QCOMPARE(stepperNames(stepper.data()),
             (QStringList{QStringLiteral("Preparing the rig"), QStringLiteral("Preparing the stream"),
                          QStringLiteral("Streaming")}));
    QStringList everything;
    collectTexts(qobject_cast<QQuickItem*>(stepper.data()), &everything);
    QVERIFY2(everything.contains(QStringLiteral("Preparing the stream")),
             "the walk over the stepper's items must see its delegates");
    QVERIFY(!everything.contains(QStringLiteral("Waiting for a free rig")));
    QVERIFY(!everything.contains(QStringLiteral("Ready")));
    QVERIFY(!everything.contains(QStringLiteral("Open SeatHub and press Play.")));

    // Before the first answer about the session nothing is marked done: the first stage is simply
    // where a session that exists begins.
    client.setConnectStage(0);
    QCOMPARE(stepperLooks(stepper.data()),
             (QStringList{QStringLiteral("active"), QStringLiteral("pending"), QStringLiteral("pending")}));

    // Each stage the facade reaches makes the earlier ones done and itself the one live signal.
    client.setConnectStage(1);
    QCOMPARE(stepperLooks(stepper.data()),
             (QStringList{QStringLiteral("active"), QStringLiteral("pending"), QStringLiteral("pending")}));
    client.setConnectStage(2);
    QCOMPARE(stepperLooks(stepper.data()),
             (QStringList{QStringLiteral("done"), QStringLiteral("active"), QStringLiteral("pending")}));
    client.setConnectStage(3);
    QCOMPARE(stepperLooks(stepper.data()),
             (QStringList{QStringLiteral("done"), QStringLiteral("done"), QStringLiteral("active")}));

    // Only the active stage carries its sentence, and the stepper never has a stage of its own to
    // advance: with nothing set on it, it draws whatever the facade says and no more.
    client.setConnectStage(2);
    QObject* sentenceOfSecond = itemNamed(itemNamed(stepper.data(), QStringLiteral("stage1")),
                                          QStringLiteral("stageSentence"));
    QVERIFY(sentenceOfSecond);
    QVERIFY(effectivelyVisible(sentenceOfSecond));
    QCOMPARE(sentenceOfSecond->property("text").toString(),
             QStringLiteral("Pairing your client with the rig. Usually a few seconds."));
    QObject* sentenceOfFirst = itemNamed(itemNamed(stepper.data(), QStringLiteral("stage0")),
                                         QStringLiteral("stageSentence"));
    QVERIFY(sentenceOfFirst);
    QVERIFY(!effectivelyVisible(sentenceOfFirst));
}

void TstUiPlay::theStepperMarksTheStageThatWasActiveFailedWithAMarkOfItsOwn()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;

    QString error;
    QScopedPointer<QObject> stepper(instantiate(&engine, QStringLiteral("SeatHubStepper.qml"), &error));
    QVERIFY2(stepper, qPrintable(error));
    stepper->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client)));

    // Stopped at the second stage: the first stays done, the second is failed, the third pending.
    client.setConnectStage(2);
    stepper->setProperty("failed", true);
    QCOMPARE(stepperLooks(stepper.data()),
             (QStringList{QStringLiteral("done"), QStringLiteral("failed"), QStringLiteral("pending")}));

    // The failed stage has a mark that is not a colour alone, in the destructive colour, and its
    // name is destructive too; nothing is breathing any more.
    QObject* failedRow = itemNamed(stepper.data(), QStringLiteral("stage1"));
    QVERIFY(failedRow);
    QObject* mark = itemNamed(failedRow, QStringLiteral("failedMark"));
    QVERIFY(mark);
    QVERIFY(effectivelyVisible(mark));
    QCOMPARE(mark->property("color").value<QColor>(), QColor(QStringLiteral("#ef4444")));
    QObject* name = itemNamed(failedRow, QStringLiteral("stageName"));
    QVERIFY(name);
    // The colour changes over the page duration (420ms), so it is read once it has settled.
    QTRY_COMPARE_WITH_TIMEOUT(name->property("color").value<QColor>(),
                              QColor(QStringLiteral("#ef4444")), 3000);
    for (int index = 0; index < 3; ++index) {
        QObject* row = itemNamed(stepper.data(), QStringLiteral("stage%1").arg(index));
        QVERIFY(row);
        QObject* dot = itemNamed(row, QStringLiteral("dot"));
        QVERIFY(dot);
        QTRY_VERIFY2_WITH_TIMEOUT(
            dot->property("color").value<QColor>() != QColor(QStringLiteral("#f59e0b")),
            "no stage is drawn as live once connecting has stopped", 3000);
    }

    // Stopped at the first stage before anything else was read: it is the one that failed.
    client.setConnectStage(0);
    QCOMPARE(stepperLooks(stepper.data()),
             (QStringList{QStringLiteral("failed"), QStringLiteral("pending"), QStringLiteral("pending")}));

    // Leaving the failed state draws the live stage again.
    stepper->setProperty("failed", false);
    QCOMPARE(stepperLooks(stepper.data()),
             (QStringList{QStringLiteral("active"), QStringLiteral("pending"), QStringLiteral("pending")}));
}

namespace {

// A connecting screen on a 960x640 window, with a stand-in facade attached.
QObject* connectingScreen(QQmlEngine* engine, FakeShellClient* client, QString* error)
{
    QObject* screen = instantiate(engine, QStringLiteral("ConnectingScreen.qml"), error);
    if (screen) {
        screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(client)));
        screen->setProperty("width", 960);
        screen->setProperty("height", 640);
    }
    return screen;
}

} // namespace

void TstUiPlay::homeShowsTheLivePublicContentAsPlainText()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    // A tag-like greeting proves the line renders as text, never markup or a link.
    client.setPublicGreeting(QStringLiteral("<b>Welcome back.</b>"),
                             QString::fromUtf8("مرحبا بعودتك."), true);
    client.setSupportHours(false, QStringLiteral("Support is closed."),
                           QStringLiteral("Support opens at 09:00."),
                           QString::fromUtf8("الدعم يفتح الساعة 09:00."));
    client.setPublicContentStatus(QStringLiteral("ready"));

    QObject* greeting = screen->findChild<QObject*>(QStringLiteral("publicGreetingLine"));
    QVERIFY2(greeting, "Home must show the operator's public greeting");
    QVERIFY(effectivelyVisible(greeting));
    QCOMPARE(greeting->property("text").toString(), QStringLiteral("<b>Welcome back.</b>"));
    QCOMPARE(greeting->property("textFormat").toInt(), 0); // Text.PlainText: the <b> is literal
    QVERIFY(!screen->findChild<QObject*>(QStringLiteral("publicNoticeLine"))
                 ->property("visible").toBool());

    // A failed read empties the region, leaves no stale line, and never touches Play.
    client.setPublicGreeting(QString(), QString(), false);
    client.setSupportHours(false, QString());
    client.setPublicContentStatus(QStringLiteral("error"));
    QVERIFY(!screen->findChild<QObject*>(QStringLiteral("publicGreetingLine"))
                 ->property("visible").toBool());
    QVERIFY(effectivelyVisible(screen->findChild<QObject*>(QStringLiteral("publicContentErrorLine"))));
    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    client.setAccountState(QStringLiteral("ready"));
    QVERIFY(play->property("enabled").toBool());

    // The entry read is wired to Home, not to a timer.
    const QString source = readSource(guiDir() + QStringLiteral("/HomeScreen.qml"));
    QVERIFY2(source.contains(QStringLiteral(
                 "Component.onCompleted: if (root.client) root.client.refreshPublicContent()")),
             "Home must read the public content when it is entered");
}

void TstUiPlay::homeHidesPriorPublicCopyWhileTheNextReadLoadsAndOnFailure()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    auto* item = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(item);
    QQuickWindow window;
    window.resize(960, 640);
    item->setParentItem(window.contentItem());
    item->setPosition(QPointF(0, 64));
    item->setSize(QSizeF(960, 576));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto* scroll = screen->findChild<QQuickItem*>(QStringLiteral("publicContentScroll"));
    QVERIFY(scroll);
    auto* greeting = screen->findChild<QQuickItem*>(QStringLiteral("publicGreetingLine"));
    auto* notice = screen->findChild<QQuickItem*>(QStringLiteral("publicNoticeLine"));
    auto* failed = screen->findChild<QQuickItem*>(QStringLiteral("publicContentErrorLine"));
    QVERIFY(greeting && notice && failed);

    // Nothing published yet: the region holds no copy and takes no space.
    window.grabWindow();
    QCOMPARE(scroll->height(), 0.0);
    QVERIFY(!effectivelyVisible(greeting));

    client.setPublicGreeting(QStringLiteral("Welcome back."),
                             QString::fromUtf8("مرحبا بعودتك."), true);
    client.setPublicNotice(QStringLiteral("Today's notice."),
                           QString::fromUtf8("إشعار اليوم."), true);
    client.setPublicContentStatus(QStringLiteral("ready"));

    window.grabWindow();
    QTRY_VERIFY2(scroll->height() > 1.0,
                 qPrintable(QStringLiteral("ready copy did not measure: content=%1 height=%2 window=%3 fixed=%4")
                                .arg(scroll->property("contentHeight").toReal())
                                .arg(scroll->height())
                                .arg(item->window() != nullptr)
                                .arg(screen->property("fixedControlsReady").toBool())));
    QVERIFY(effectivelyVisible(greeting));
    QVERIFY(effectivelyVisible(notice));

    // A fresh read is in flight. The fake still holds the previous answer, exactly as the facade
    // holds its last parsed content while loading - but no published copy may look current.
    client.setPublicContentStatus(QStringLiteral("loading"));
    window.grabWindow();
    QCOMPARE(client.publicGreetingText(), QStringLiteral("Welcome back."));
    QTRY_COMPARE(scroll->height(), 0.0);
    QVERIFY2(!effectivelyVisible(greeting),
             "a greeting from the previous read must be hidden while the next one loads");
    QVERIFY(!effectivelyVisible(notice));

    // Ready with replacement text shows the new copy and only the new copy.
    client.setPublicGreeting(QStringLiteral("Good evening."),
                             QString::fromUtf8("مساء الخير."), true);
    client.setPublicNotice(QStringLiteral("A new notice."),
                           QString::fromUtf8("إشعار جديد."), true);
    client.setPublicContentStatus(QStringLiteral("ready"));
    window.grabWindow();
    QTRY_VERIFY(scroll->height() > 1.0);
    QVERIFY(effectivelyVisible(greeting));
    QCOMPARE(greeting->property("text").toString(), QStringLiteral("Good evening."));
    QVERIFY(effectivelyVisible(notice));
    QCOMPARE(notice->property("text").toString(), QStringLiteral("A new notice."));

    // And a failed read hides it again, including the prior ready text, and says so.
    client.setPublicContentStatus(QStringLiteral("error"));
    window.grabWindow();
    QTRY_VERIFY(effectivelyVisible(failed));
    QVERIFY(!effectivelyVisible(greeting));
    QVERIFY(!effectivelyVisible(notice));
}

void TstUiPlay::homeKeepsPlayReachableAtTheMinimumSizeWithLongPublicCopy()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    const QString longEnglish =
        QStringLiteral("This published message is deliberately long, because the customer's own "
                       "window must stay usable whatever the operator writes. ").repeated(12);
    const QString longArabic = QString::fromUtf8("هذه رسالة منشورة طويلة عمدا. ").repeated(40);
    client.setPublicGreeting(longEnglish, longArabic, true);
    client.setPublicNotice(longEnglish, longArabic, true);
    client.setPublicContentStatus(QStringLiteral("ready"));

    // The real minimum window: 960x640, with the existing 64px shell header inset above Home.
    auto* item = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(item);
    QQuickWindow window;
    window.resize(960, 640);
    item->setParentItem(window.contentItem());
    item->setPosition(QPointF(0, 64));
    item->setSize(QSizeF(960, 576));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    QObject* scroll = screen->findChild<QObject*>(QStringLiteral("publicContentScroll"));
    QVERIFY2(scroll, "long published copy must live in its own bounded region");
    QVERIFY2(scroll->property("visible").toBool(), "the region holds content");
    window.grabWindow();
    QVERIFY2(scroll->property("height").toReal() > 1.0,
             "the region is a real viewport, not a one-pixel placeholder");
    QVERIFY2(scroll->property("contentHeight").toReal() > scroll->property("height").toReal(),
             "the region scrolls instead of pushing the controls off the window");

    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QVERIFY(play);
    auto* playItem = qobject_cast<QQuickItem*>(play);
    QVERIFY(playItem);
    QVERIFY(effectivelyVisible(play));
    client.setAccountState(QStringLiteral("ready"));
    QVERIFY(play->property("enabled").toBool());

    window.grabWindow();
    const QRectF playScene =
        playItem->mapRectToScene(QRectF(0, 0, playItem->width(), playItem->height()));
    QVERIFY2(playScene.top() >= 64.0 && playScene.bottom() <= 640.0,
             "Play must stay inside the Home area at 960x640, under the header");

    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier,
                      playScene.center().toPoint());
    QCOMPARE(client.starts(), 1);
}

void TstUiPlay::homeScrollBarDoesNotCoverWrappedCopy()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    const QString longEnglish =
        QStringLiteral("This published message is deliberately long, because the customer's own "
                       "window must stay usable whatever the operator writes. ").repeated(12);
    client.setPublicGreeting(longEnglish, QString(), true);
    client.setPublicContentStatus(QStringLiteral("ready"));

    auto* item = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(item);
    QQuickWindow window;
    window.resize(960, 640);
    item->setParentItem(window.contentItem());
    item->setPosition(QPointF(0, 64));
    item->setSize(QSizeF(960, 576));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto* scroll = screen->findChild<QQuickItem*>(QStringLiteral("publicContentScroll"));
    auto* column = screen->findChild<QQuickItem*>(QStringLiteral("publicContentColumn"));
    auto* bar = screen->findChild<QQuickItem*>(QStringLiteral("publicContentScrollBar"));
    QVERIFY(scroll && column && bar);
    window.grabWindow();
    QVERIFY2(scroll->property("contentHeight").toReal() > scroll->height(),
             "the copy must overflow for the bar to be shown");
    QVERIFY2(bar->property("visible").toBool(), "an overflowing region shows its scroll bar");
    QVERIFY2(bar->width() > 0, "the visible bar must have a real width");

    const QRectF columnScene =
        column->mapRectToScene(QRectF(0, 0, column->width(), column->height()));
    const QRectF barScene = bar->mapRectToScene(QRectF(0, 0, bar->width(), bar->height()));
    QVERIFY2(columnScene.right() <= barScene.left() + 0.5,
             qPrintable(QStringLiteral("wrapped copy ends at %1, bar starts at %2")
                            .arg(columnScene.right())
                            .arg(barScene.left())));
}

void TstUiPlay::homeKeyboardScrollsOverflowCopyAndKeepsPlayReachable()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    client.setAccountState(QStringLiteral("ready"));
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    const QString longEnglish =
        QStringLiteral("This published message is deliberately long, because the customer's own "
                       "window must stay usable whatever the operator writes. ").repeated(12);
    client.setPublicGreeting(longEnglish, QString(), true);
    client.setPublicNotice(QStringLiteral("Today's notice."), QString(), true);
    client.setPublicContentStatus(QStringLiteral("ready"));

    auto* item = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(item);
    QQuickWindow window;
    window.resize(960, 640);
    item->setParentItem(window.contentItem());
    item->setPosition(QPointF(0, 64));
    item->setSize(QSizeF(960, 576));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.requestActivate();
    QVERIFY(QTest::qWaitForWindowActive(&window));

    auto* scroll = screen->findChild<QQuickItem*>(QStringLiteral("publicContentScroll"));
    auto* noticeLine = screen->findChild<QQuickItem*>(QStringLiteral("publicNoticeLine"));
    auto* play = screen->findChild<QQuickItem*>(QStringLiteral("playButton"));
    QVERIFY(scroll && noticeLine && play);
    QVERIFY2(scroll->property("contentHeight").toReal() > scroll->height(),
             "the copy must overflow for keyboard scrolling to matter");

    const QRectF scrollScene = scroll->mapRectToScene(QRectF(0, 0, scroll->width(), scroll->height()));
    const QRectF noticeBefore = noticeLine->mapRectToScene(
        QRectF(0, 0, noticeLine->width(), noticeLine->height()));
    QVERIFY2(noticeBefore.top() > scrollScene.bottom(),
             "the notice line starts below the first screenful");

    scroll->forceActiveFocus();
    QTRY_VERIFY(scroll->hasActiveFocus());

    QTest::keyClick(&window, Qt::Key_PageDown);
    QTRY_VERIFY2(scroll->property("contentY").toReal() > 0,
                 "Page Down must scroll the focused published copy");

    auto* ring = screen->findChild<QQuickItem*>(QStringLiteral("publicContentFocusRing"));
    QVERIFY2(ring && ring->property("visible").toBool(),
             "the focused scroll region must show its focus ring");

    const QRectF noticeAfter = noticeLine->mapRectToScene(
        QRectF(0, 0, noticeLine->width(), noticeLine->height()));
    QVERIFY2(noticeAfter.bottom() > scrollScene.top() && noticeAfter.top() < scrollScene.bottom(),
             "Page Down brings the notice line into the viewport");

    QTest::keyClick(&window, Qt::Key_Home);
    QCOMPARE(scroll->property("contentY").toReal(), 0.0);
    QTest::keyClick(&window, Qt::Key_Down);
    QVERIFY2(scroll->property("contentY").toReal() > 0, "Down scrolls by one body line");
    QTest::keyClick(&window, Qt::Key_Up);
    QCOMPARE(scroll->property("contentY").toReal(), 0.0);

    // Play is not focused here: the keyboard traversal must reach it from the scroll region.
    QVERIFY(!play->hasActiveFocus());
    QTest::keyClick(&window, Qt::Key_Tab);
    QTRY_VERIFY(play->hasActiveFocus());
}

void TstUiPlay::homeTabChainEntersOverflowCopyWithoutForcingIt()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    client.setAccountState(QStringLiteral("ready"));
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    const QString longEnglish =
        QStringLiteral("This published message is deliberately long, because the customer's own "
                       "window must stay usable whatever the operator writes. ").repeated(12);
    client.setPublicGreeting(longEnglish, QString(), true);
    client.setPublicContentStatus(QStringLiteral("ready"));

    auto* item = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(item);
    QQuickWindow window;
    window.resize(960, 640);
    item->setParentItem(window.contentItem());
    item->setPosition(QPointF(0, 64));
    item->setSize(QSizeF(960, 576));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.requestActivate();
    QVERIFY(QTest::qWaitForWindowActive(&window));

    auto* scroll = screen->findChild<QQuickItem*>(QStringLiteral("publicContentScroll"));
    auto* play = screen->findChild<QQuickItem*>(QStringLiteral("playButton"));
    auto* ring = screen->findChild<QQuickItem*>(QStringLiteral("publicContentFocusRing"));
    QVERIFY(scroll && play && ring);
    QVERIFY2(scroll->property("contentHeight").toReal() > scroll->height(),
             "the copy must overflow for tab entry to matter");

    QVERIFY(!scroll->hasActiveFocus());
    QVERIFY(!play->hasActiveFocus());
    if (!window.activeFocusItem()) {
        window.contentItem()->forceActiveFocus();
    }
    QTRY_VERIFY(window.activeFocusItem() != nullptr);

    for (int press = 0; press < 4 && !scroll->hasActiveFocus(); ++press) {
        QTest::keyClick(&window, Qt::Key_Tab);
    }
    QVERIFY2(scroll->hasActiveFocus(), "Tab from the window must enter overflowing copy");

    QTest::keyClick(&window, Qt::Key_Tab);
    QTRY_VERIFY2(play->hasActiveFocus(), "the next Tab must reach Play");
    QTest::keyClick(&window, Qt::Key_Tab);
    QTRY_VERIFY2(scroll->hasActiveFocus(), "one more Tab must return to the copy");

    QTest::keyClick(&window, Qt::Key_PageDown);
    QTRY_VERIFY2(scroll->property("contentY").toReal() > 0,
                 "Page Down must scroll the copy reached by Tab");
    QVERIFY2(ring->property("visible").toBool(), "the tabbed-to copy must show its focus ring");

    // A naturally tabbed-in viewport that stops scrolling must leave the tab chain. Qt refuses the
    // activeFocusOnTab write while the item holds focus, so this fails until focus is handed off.
    client.setPublicGreeting(QStringLiteral("Welcome back."), QString(), true);
    client.setPublicNotice(QString(), QString(), false);
    window.grabWindow();
    QTRY_VERIFY2(scroll->property("contentHeight").toReal() <= scroll->height(),
                 "a short copy must fit without scrolling");
    QTRY_VERIFY2(!scroll->property("activeFocusOnTab").toBool(),
                 "a now-fitting copy must leave keyboard traversal");
}

void TstUiPlay::homeFocusLeavesVanishingCopyForPlay()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
    client.setAccountState(QStringLiteral("ready"));

    const QString mediumEnglish =
        QStringLiteral("This published message is deliberately long, because the customer's own "
                       "window must stay usable whatever the operator writes. ").repeated(12);
    client.setPublicGreeting(mediumEnglish, QString(), true);
    client.setPublicContentStatus(QStringLiteral("ready"));

    auto* item = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(item);
    QQuickWindow window;
    window.resize(960, 640);
    item->setParentItem(window.contentItem());
    item->setPosition(QPointF(0, 64));
    item->setSize(QSizeF(960, 576));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.requestActivate();
    QVERIFY(QTest::qWaitForWindowActive(&window));

    auto* scroll = screen->findChild<QQuickItem*>(QStringLiteral("publicContentScroll"));
    auto* play = screen->findChild<QQuickItem*>(QStringLiteral("playButton"));
    auto* ring = screen->findChild<QQuickItem*>(QStringLiteral("publicContentFocusRing"));
    auto* contactSupport = screen->findChild<QQuickItem*>(QStringLiteral("contactSupportButton"));
    QVERIFY(scroll && play && ring && contactSupport);
    QVERIFY2(scroll->property("contentHeight").toReal() > scroll->height(),
             "the copy must overflow before the first leg");

    // Enter the viewport only through a real Tab from Play. The viewport's own focus is never
    // forced here, so a viewport that fails to rejoin the tab chain after overflow returns also
    // fails this test.
    const auto enterFromPlay = [&]() {
        play->forceActiveFocus();
        QTRY_VERIFY(play->hasActiveFocus());
        QTest::keyClick(&window, Qt::Key_Tab);
        QTRY_VERIFY2(scroll->hasActiveFocus(), "Tab from Play must enter overflowing copy");
        QTRY_VERIFY2(ring->property("visible").toBool(),
                     "the tabbed-to copy must show its focus ring");
    };
    enterFromPlay();

    // Short ready copy: it fits, so focus must move to enabled Play before the tab stop goes.
    client.setPublicGreeting(QStringLiteral("Welcome back."), QString(), true);
    client.setPublicNotice(QString(), QString(), false);
    window.grabWindow();
    QTRY_VERIFY2(scroll->property("contentHeight").toReal() <= scroll->height(),
                 "a short copy must fit without scrolling");
    QTRY_VERIFY2(play->hasActiveFocus(), "short copy must hand focus to Play");
    QVERIFY(effectivelyVisible(play));
    QVERIFY(!ring->property("visible").toBool());
    QVERIFY(!scroll->property("activeFocusOnTab").toBool());

    // Loading: the fake still holds the old long text, but nothing stale may keep focus or a ring.
    client.setPublicGreeting(mediumEnglish, QString(), true);
    window.grabWindow();
    QTRY_VERIFY(scroll->property("contentHeight").toReal() > scroll->height());
    QTRY_VERIFY(scroll->property("activeFocusOnTab").toBool());
    enterFromPlay();
    client.setPublicContentStatus(QStringLiteral("loading"));
    window.grabWindow();
    // What must vanish is every published line, the tab stop and the ring.
    QTRY_VERIFY2(!screen->findChild<QObject*>(QStringLiteral("publicGreetingLine"))
                      ->property("visible").toBool(),
                 "loading must hide stale copy");
    QVERIFY(!ring->property("visible").toBool());
    QTRY_VERIFY2(play->hasActiveFocus(), "loading must hand focus to Play");
    QVERIFY(effectivelyVisible(play));
    QVERIFY(!ring->property("visible").toBool());

    // Error: one short line says so, which fits: same handoff, no stale outline.
    client.setPublicContentStatus(QStringLiteral("ready"));
    window.grabWindow();
    QTRY_VERIFY(scroll->property("contentHeight").toReal() > scroll->height());
    QTRY_VERIFY(scroll->property("activeFocusOnTab").toBool());
    enterFromPlay();
    client.setPublicContentStatus(QStringLiteral("error"));
    window.grabWindow();
    QTRY_VERIFY2(scroll->property("contentHeight").toReal() <= scroll->height(),
                 "error must hide stale copy");
    QTRY_VERIFY2(play->hasActiveFocus(), "error must hand focus to Play");
    QVERIFY(effectivelyVisible(play));
    QVERIFY(!ring->property("visible").toBool());

    // Resize: the same copy fits the taller window, so Play takes focus and traversal skips copy.
    client.setPublicContentStatus(QStringLiteral("ready"));
    window.grabWindow();
    QTRY_VERIFY(scroll->property("contentHeight").toReal() > scroll->height());
    QTRY_VERIFY(scroll->property("activeFocusOnTab").toBool());
    enterFromPlay();
    window.resize(1400, 1000);
    item->setSize(QSizeF(1400, 936));
    window.grabWindow();
    QTRY_VERIFY(scroll->property("contentHeight").toReal() <= scroll->height());
    QTRY_VERIFY2(play->hasActiveFocus(), "a window that fits the copy must hand focus to Play");
    QVERIFY(!ring->property("visible").toBool());
    QVERIFY(!scroll->property("activeFocusOnTab").toBool());
    QTest::keyClick(&window, Qt::Key_Tab, Qt::ShiftModifier);
    QTRY_VERIFY2(!scroll->hasActiveFocus(),
                 "Shift+Tab from Play must skip a viewport with nothing to scroll");

    // Checking: Play is busy and disabled. A customer who tabbed into overflowing copy must still
    // land on a visible enabled action when the copy stops scrolling; the ring may never vanish.
    window.resize(960, 640);
    item->setSize(QSizeF(960, 576));
    client.setPublicGreeting(mediumEnglish, QString(), true);
    client.setEndReasonText(QStringLiteral("You ended the session. Unused minutes stay in your account."));
    client.setHomeStatus(QStringLiteral("checking"));
    window.grabWindow();
    QTRY_VERIFY(scroll->property("contentHeight").toReal() > scroll->height());
    QTRY_VERIFY(scroll->property("activeFocusOnTab").toBool());
    QVERIFY(!play->property("enabled").toBool());
    QVERIFY2(effectivelyVisible(contactSupport),
             "the checking leg needs a visible enabled action to receive focus");

    window.contentItem()->forceActiveFocus();
    QTRY_VERIFY(!scroll->hasActiveFocus());
    QTest::keyClick(&window, Qt::Key_Tab);
    QTRY_VERIFY2(scroll->hasActiveFocus(), "Tab from the window must enter overflowing copy");
    QTRY_VERIFY(ring->property("visible").toBool());

    client.setPublicGreeting(QStringLiteral("Welcome back."), QString(), true);
    client.setPublicNotice(QString(), QString(), false);
    window.grabWindow();
    QTRY_VERIFY2(scroll->property("contentHeight").toReal() <= scroll->height(),
                 "the checking copy must stop scrolling");
    QTRY_VERIFY2(contactSupport->hasActiveFocus(),
                 "a busy Play must hand focus to the next visible enabled action");
    QVERIFY(effectivelyVisible(contactSupport));
    QVERIFY(contactSupport->property("enabled").toBool());
    QVERIFY(!ring->property("visible").toBool());
    QVERIFY(!scroll->property("activeFocusOnTab").toBool());
}

void TstUiPlay::connectFailureShowsMoonlightsTextVerbatim()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;

    QString error;
    QScopedPointer<QObject> screen(connectingScreen(&engine, &client, &error));
    QVERIFY2(screen, qPrintable(error));

    const QString text = QStringLiteral("Host returned error: 503 <b>x</b>");
    client.setConnectStage(1);
    client.setStalledPlain(QStringLiteral("Stopped at: Preparing the stream"), text);
    QVERIFY(effectivelyVisible(itemNamed(screen.data(), QStringLiteral("stalled"))));
    QCOMPARE(itemNamed(screen.data(), QStringLiteral("stalledStep"))->property("text").toString(),
             QStringLiteral("Stopped at: Preparing the stream"));
    QObject* reason = itemNamed(screen.data(), QStringLiteral("stalledReason"));
    QCOMPARE(reason->property("text").toString(), text);
    QCOMPARE(reason->property("textFormat").toInt(), 0); // Text.PlainText: the <b> renders literally
}

// v2.0 03-06 (REQ-CUST01, ADR-0147, ADR-0043): copy.md row 652 - the combined PC-problem outcome -
// in English with the approved Arabic beneath it and `Contact support` beside the two ways on.
void TstUiPlay::aFailedWaitShowsTheArabicLineUnmirroredWithContactSupport()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;

    QString error;
    QScopedPointer<QObject> screen(connectingScreen(&engine, &client, &error));
    QVERIFY2(screen, qPrintable(error));

    const QString english = QStringLiteral(
        "Your PC had a problem, and no other free PC is available right now. You were not charged. "
        "Contact support.");
    const QString arabic = QStringLiteral(
        "حدثت مشكلة في جهاز الكمبيوتر، ولا يوجد جهاز آخر متاح حاليًا. لم يتم خصم أي مبلغ منك. يرجى التواصل مع الدعم.");
    client.setConnectStage(1);
    client.setStalled(QStringLiteral("Stopped at: Preparing the rig"), english, QString());
    client.setOutcomeExtras(arabic, true);

    QObject* englishLine = itemNamed(screen.data(), QStringLiteral("stalledReason"));
    QObject* arabicLine = itemNamed(screen.data(), QStringLiteral("endReasonArabic"));
    QVERIFY(englishLine && arabicLine);
    QCOMPARE(englishLine->property("text").toString(), english);
    QCOMPARE(arabicLine->property("text").toString(), arabic);
    QVERIFY(effectivelyVisible(arabicLine));

    // The Arabic run uses the token's family, and sits on the same left edge as the English line:
    // one LTR layout carries both, never a mirrored copy (ADR-0043).
    QCOMPARE(arabicLine->property("font").value<QFont>().family(),
             QString::fromLatin1(kArabicFamily));
    QQuickItem* englishItem = qobject_cast<QQuickItem*>(englishLine);
    QQuickItem* arabicItem = qobject_cast<QQuickItem*>(arabicLine);
    QQuickItem* screenItem = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(englishItem && arabicItem && screenItem);
    QCOMPARE(arabicItem->mapToItem(screenItem, QPointF(0, 0)).x(),
             englishItem->mapToItem(screenItem, QPointF(0, 0)).x());

    // Contact support is offered beside Try again and Back to home, and it reaches the facade's own
    // openSupport() - the compiled website home, never a URL the server sent (T-03-16).
    QObject* support = buttonNamed(screen.data(), QStringLiteral("contactSupportButton"));
    QVERIFY(support);
    QVERIFY(effectivelyVisible(support));
    QCOMPARE(support->property("text").toString(), QStringLiteral("Contact support"));
    QVERIFY(effectivelyVisible(buttonNamed(screen.data(), QStringLiteral("tryAgainButton"))));
    QVERIFY(effectivelyVisible(buttonNamed(screen.data(), QStringLiteral("backButton"))));
    QMetaObject::invokeMethod(support, "clicked");
    QCOMPARE(client.supportOpens(), 1);
}

// copy.md row 653: the shared outage. Both languages, the two ways on, and no Contact support.
void TstUiPlay::anOutageWaitOffersTryAgainAndNoContactSupport()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;

    QString error;
    QScopedPointer<QObject> screen(connectingScreen(&engine, &client, &error));
    QVERIFY2(screen, qPrintable(error));

    const QString arabic = QStringLiteral(
        "لا يمكننا تشغيل جهاز كمبيوتر حاليًا. يرجى المحاولة لاحقًا. لم يتم خصم أي مبلغ منك.");
    client.setConnectStage(1);
    client.setStalled(QStringLiteral("Stopped at: Preparing the rig"),
                      QStringLiteral("We can't start a PC right now. Please try again later. "
                                     "You were not charged."),
                      QString());
    client.setOutcomeExtras(arabic, false);

    QObject* arabicLine = itemNamed(screen.data(), QStringLiteral("endReasonArabic"));
    QVERIFY(arabicLine);
    QCOMPARE(arabicLine->property("text").toString(), arabic);
    QVERIFY(!effectivelyVisible(buttonNamed(screen.data(), QStringLiteral("contactSupportButton"))));
    QVERIFY(effectivelyVisible(buttonNamed(screen.data(), QStringLiteral("tryAgainButton"))));
    QVERIFY(effectivelyVisible(buttonNamed(screen.data(), QStringLiteral("backButton"))));
}

// No Arabic text means no Arabic element: an empty Text would still take its gap in the column.
void TstUiPlay::anEmptyArabicLineLeavesNoGap()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;

    QString error;
    QScopedPointer<QObject> screen(connectingScreen(&engine, &client, &error));
    QVERIFY2(screen, qPrintable(error));
    client.setConnectStage(1);
    client.setStalled(QStringLiteral("Stopped at: Preparing the rig"),
                      QStringLiteral("The stream didn't start. You were not charged."), QString());
    client.setOutcomeExtras(QString(), false);

    QVERIFY(!effectivelyVisible(itemNamed(screen.data(), QStringLiteral("endReasonArabic"))));
    QVERIFY(!effectivelyVisible(buttonNamed(screen.data(), QStringLiteral("contactSupportButton"))));
}

// While waiting: the getting-ready stage and nothing that stands for a place in a line or a count.
void TstUiPlay::waitingShowsNoQueuePositionOrCount()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;

    QString error;
    QScopedPointer<QObject> screen(connectingScreen(&engine, &client, &error));
    QVERIFY2(screen, qPrintable(error));
    client.setConnectStage(1);
    client.setOutcomeExtras(QString(), false);

    QVERIFY(effectivelyVisible(buttonNamed(screen.data(), QStringLiteral("cancelButton"))));
    QVERIFY(!effectivelyVisible(buttonNamed(screen.data(), QStringLiteral("tryAgainButton"))));

    QStringList everything;
    collectTexts(qobject_cast<QQuickItem*>(screen.data()), &everything);
    const QString joined = everything.join(QLatin1Char('\n'));
    for (const QString& word : {QStringLiteral("position"), QStringLiteral("in line"),
                                QStringLiteral("ETA"), QStringLiteral("queue"),
                                QStringLiteral("ahead of")}) {
        QVERIFY2(!joined.contains(word, Qt::CaseInsensitive),
                 qPrintable(QStringLiteral("the wait says '%1'").arg(word)));
    }
    QVERIFY2(!joined.contains(QRegularExpression(QStringLiteral("[0-9]"))),
             qPrintable(QStringLiteral("the wait draws a count: %1").arg(joined)));
}

// CUST-21/ADR-0171: while the wait is open the customer's own place is drawn in both approved
// languages from the facade's properties; it follows the latest answer and leaves no row behind
// when it clears. The stage pin above still holds: the stage line itself never carries a number.
void TstUiPlay::waitingShowsTheCustomersPlaceInBothLanguages()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;

    QString error;
    QScopedPointer<QObject> screen(connectingScreen(&engine, &client, &error));
    QVERIFY2(screen, qPrintable(error));
    client.setConnectStage(1);
    client.setOutcomeExtras(QString(), false);

    const QString englishTwo = QStringLiteral("You are number 2 in line.");
    const QString englishOne = QStringLiteral("You are number 1 in line.");
    const QString arabicTwo = QStringLiteral("أنت رقم 2 في قائمة الانتظار.");
    const QString arabicOne = QStringLiteral("أنت رقم 1 في قائمة الانتظار.");

    client.setQueuePlaceText(englishTwo, arabicTwo);
    QVERIFY2(findVisibleTextItem(screen.data(), englishTwo), "Starting must show the place line");
    QObject* arabic = itemNamed(screen.data(), QStringLiteral("queuePlaceArabic"));
    QVERIFY2(arabic, "the Arabic line must exist under the English one");
    QVERIFY(effectivelyVisible(arabic));
    QCOMPARE(arabic->property("text").toString(), arabicTwo);
    QCOMPARE(arabic->property("font").value<QFont>().family(), QString::fromLatin1(kArabicFamily));
    QObject* row = itemNamed(screen.data(), QStringLiteral("queuePlace"));
    QVERIFY(row);
    QVERIFY(row->property("visible").toBool());

    // Someone ahead started: the latest answer replaces the number in both languages, and the old
    // line is gone rather than stacked.
    client.setQueuePlaceText(englishOne, arabicOne);
    QVERIFY(findVisibleTextItem(screen.data(), englishOne));
    QVERIFY(!findVisibleTextItem(screen.data(), englishTwo));
    QCOMPARE(arabic->property("text").toString(), arabicOne);

    // Assigned or ended: the line clears, and its row goes with it (no empty gap in the column).
    client.setQueuePlaceText(QString(), QString());
    QVERIFY(!findVisibleTextItem(screen.data(), englishOne));
    QVERIFY(!effectivelyVisible(arabic));
    QVERIFY(!row->property("visible").toBool());
}

void TstUiPlay::aReturnOverTheLimitOffersContactSupport()
{
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    client.setConnectStage(1);
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));
    auto* item = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(item);
    // The app's smallest window (main.qml, 960x640) less its header: nothing here scrolls.
    item->setSize(QSizeF(960, 640 - 64));

    const QString sentence = QStringLiteral(
        "Your time on this PC kept running during this try, and we did not give it back "
        "automatically. If the fault was ours, we will give back the time or minutes it cost you. "
        "Contact support and send us the reference SH-4F7KQ2.");
    client.setStalled(QStringLiteral("Stopped at: Getting your rig ready"),
                      QStringLiteral("The rig had a problem, so the stream didn't start."),
                      QStringLiteral("SH-4F7KQ2"));
    client.setReturnOverLimitText(sentence);

    QObject* line = itemNamed(screen.data(), QStringLiteral("returnOverLimitLine"));
    QVERIFY2(line, "no returnOverLimitLine on the Connecting screen");
    QObject* support = buttonNamed(screen.data(), QStringLiteral("contactSupportButton"));
    QObject* tryAgain = buttonNamed(screen.data(), QStringLiteral("tryAgainButton"));
    QObject* back = buttonNamed(screen.data(), QStringLiteral("backButton"));
    QVERIFY(support && tryAgain && back);
    QTRY_VERIFY(effectivelyVisible(line));
    QTRY_VERIFY(effectivelyVisible(support));
    QVERIFY(effectivelyVisible(tryAgain));
    QVERIFY(effectivelyVisible(back));
    QCOMPARE(line->property("text").toString(), sentence);
    QCOMPARE(line->property("textFormat").toInt(), static_cast<int>(Qt::PlainText));

    // All of it is inside the window, and Tab reaches each of the three ways on.
    auto* supportItem = qobject_cast<QQuickItem*>(support);
    auto* tryAgainItem = qobject_cast<QQuickItem*>(tryAgain);
    auto* backItem = qobject_cast<QQuickItem*>(back);
    auto* stepperItem = qobject_cast<QQuickItem*>(itemNamed(screen.data(), QStringLiteral("stepper")));
    QVERIFY(stepperItem);
    const auto inside = [&]() {
        return stepperItem->mapToItem(item, QPointF(0, 0)).y() >= 0
               && supportItem->mapToItem(item, QPointF(0, supportItem->height())).y()
                      <= item->height();
    };
    // Drawing a frame lays the column out; a fixed wait can end before the first one.
    window.grabWindow();
    QVERIFY2(inside(), "the failed screen does not fit the smallest window");

    tryAgainItem->forceActiveFocus(Qt::TabFocusReason);
    QTRY_COMPARE(window.activeFocusItem(), tryAgainItem);
    QSet<QQuickItem*> reached;
    for (int i = 0; i < 8; ++i) {
        QTest::keyClick(&window, Qt::Key_Tab);
        QTest::qWait(10);
        reached.insert(window.activeFocusItem());
    }
    QVERIFY(reached.contains(tryAgainItem));
    QVERIFY(reached.contains(backItem));
    QVERIFY(reached.contains(supportItem));

    // It still fits under the longest stage text Moonlight writes (ADR-0091).
    const QString stoppedAt = QStringLiteral("Stopped at: Getting your rig ready");
    const QString longText = QStringLiteral(
        "Starting control stream establishment failed: Error 10060\n\n"
        "Check your firewall and port forwarding rules for port(s): "
        "UDP 47998, UDP 47999, UDP 48000\n\n"
        "Your PC's network connection is blocking Moonlight. Streaming over the "
        "Internet may not work while connected to this network.");
    client.setStalledPlain(stoppedAt, longText);
    // The plain flag stays; the second call adds the reference row the app shows with it.
    client.setStalled(stoppedAt, longText, QStringLiteral("SH-4F7KQ2"));
    window.grabWindow();
    QVERIFY2(inside(), "the failed screen does not fit with Moonlight's own text");
    // Without the sentence neither it nor the button is there.
    client.setReturnOverLimitText(QString());
    QTRY_VERIFY(!effectivelyVisible(line));
    QTRY_VERIFY(!effectivelyVisible(support));
}

void TstUiPlay::theFailedScreenWithTheSentenceFitsEveryTextAtBothSizes()
{
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    client.setConnectStage(1);
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));
    auto* item = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(item);
    auto* stepper = qobject_cast<QQuickItem*>(itemNamed(screen.data(), QStringLiteral("stepper")));
    auto* tryAgain =
        qobject_cast<QQuickItem*>(buttonNamed(screen.data(), QStringLiteral("tryAgainButton")));
    auto* back =
        qobject_cast<QQuickItem*>(buttonNamed(screen.data(), QStringLiteral("backButton")));
    auto* support = qobject_cast<QQuickItem*>(
        buttonNamed(screen.data(), QStringLiteral("contactSupportButton")));
    QVERIFY(stepper && tryAgain && back && support);

    const QString reference = QStringLiteral("SH-4F7KQ2");
    const QString sentence = QStringLiteral(
        "Your time on this PC kept running during this try, and we did not give it back "
        "automatically. If the fault was ours, we will give back the time or minutes it cost you. "
        "Contact support and send us the reference SH-4F7KQ2.");
    const QString step = QStringLiteral("Stopped at: Getting your rig ready");
    struct Reason
    {
        const char* name;
        bool plain;
        QString text;
    };
    // Every plain text is one the app can draw there: engineStageMessage() (error_map.cpp) or a
    // displayLaunchError of session.cpp, except "long text":
    // RentaPC cannot show that one (only upstream's StreamSegue.qml adds its last sentence); it is a margin at scale 1.
    const QList<Reason> reasons = {
        {"our short text", false,
         QStringLiteral("The rig had a problem, so the stream didn't start.")},
        {"short port text", true,
         QStringLiteral("Starting control stream establishment failed: Error 10060\n\n"
                        "Check your firewall and port forwarding rules for port(s): UDP 47999")},
        {"long text", true,
         QStringLiteral("Starting control stream establishment failed: Error 10060\n\n"
                        "Check your firewall and port forwarding rules for port(s): "
                        "UDP 47998, UDP 47999, UDP 48000\n\n"
                        "Your PC's network connection is blocking Moonlight. Streaming over the "
                        "Internet may not work while connected to this network.")},
        {"longest port list", true,
         QStringLiteral("Starting RTSP handshake failed: Error -2147483648\n\n"
                        "Check your firewall and port forwarding rules for port(s): "
                        "TCP 48010, UDP 48000, UDP 48010")},
        {"host problem", true,
         QStringLiteral("Something went wrong on your host PC when starting the stream.\n\n"
                        "Make sure you don't have any DRM-protected content open on your host PC. "
                        "You can also try restarting your host PC.")},
        {"video encoding", true,
         QStringLiteral("The host PC reported a fatal video encoding error.\n\n"
                        "Try disabling HDR mode, changing the streaming resolution, or changing "
                        "your host PC's display resolution.")},
        {"GeForce version", true,
         QStringLiteral("The version of GeForce Experience on WWWWWWWWWWWWWWW is not supported by "
                        "this build of Moonlight. You must update Moonlight to stream from "
                        "WWWWWWWWWWWWWWW.")},
    };

    const auto rectOf = [&](QQuickItem* of) {
        return of->mapRectToItem(item, QRectF(0, 0, of->width(), of->height()));
    };
    // The app's smallest window and its normal one (main.qml), each less the 64px header.
    for (const QSize& size : {QSize(960, 640), QSize(1100, 720)}) {
        window.resize(size);
        item->setSize(QSizeF(size.width(), size.height() - 64));
        for (const Reason& reason : reasons) {
            const QByteArray where = QByteArray(reason.name) + " at "
                                     + QByteArray::number(size.width()) + " wide";
            client.clearStalled();
            if (reason.plain) {
                client.setStalledPlain(step, reason.text);
            }
            client.setStalled(step, reason.text, reference);
            client.setReturnOverLimitText(sentence);
            QTRY_VERIFY2(effectivelyVisible(support), where.constData());
            // Drawing a frame lays the column out; a fixed wait can end before the first one.
            window.grabWindow();

            QObject* line = itemNamed(screen.data(), QStringLiteral("stalledReason"));
            QVERIFY(line);
            QCOMPARE(line->property("text").toString(), reason.text);
            QCOMPARE(line->property("textFormat").toInt() == static_cast<int>(Qt::PlainText),
                     reason.plain);
            QVERIFY(effectivelyVisible(
                itemNamed(screen.data(), QStringLiteral("stalledReferenceRow"))));

            const QRectF screenRect(0, 0, item->width(), item->height());
            QVERIFY2(rectOf(stepper).top() >= 0, where.constData());
            for (QQuickItem* button : {tryAgain, back, support}) {
                QVERIFY2(button->height() > 0 && screenRect.contains(rectOf(button)),
                         where.constData());
            }
            QVERIFY2(!rectOf(tryAgain).intersects(rectOf(back)), where.constData());
            QVERIFY2(!rectOf(back).intersects(rectOf(support)), where.constData());
            QVERIFY2(!rectOf(tryAgain).intersects(rectOf(support)), where.constData());
            // One row, equal widths, under the wider column.
            QCOMPARE(stepper->width(), 720.0);
            QCOMPARE(rectOf(back).top(), rectOf(tryAgain).top());
            QCOMPARE(rectOf(support).top(), rectOf(tryAgain).top());
            QCOMPARE(back->width(), tryAgain->width());
            QCOMPARE(support->width(), tryAgain->width());

            auto* content = support->property("contentItem").value<QQuickItem*>();
            QVERIFY(content);
            QVERIFY2(content->implicitWidth() <= support->width(), where.constData());

            const int opens = client.supportOpens();
            QTest::mouseClick(
                &window, Qt::LeftButton, Qt::NoModifier,
                support->mapToScene(QPointF(support->width() / 2, support->height() / 2))
                    .toPoint());
            QCOMPARE(client.supportOpens(), opens + 1);

            tryAgain->forceActiveFocus(Qt::TabFocusReason);
            QTRY_COMPARE(window.activeFocusItem(), tryAgain);
            QTest::keyClick(&window, Qt::Key_Tab);
            QTRY_COMPARE(window.activeFocusItem(), back);
            QTest::keyClick(&window, Qt::Key_Tab);
            QTRY_COMPARE(window.activeFocusItem(), support);
        }
    }
}

void TstUiPlay::theFailedScreenWithoutTheSentenceKeepsItsColumn()
{
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    client.setConnectStage(1);
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));
    auto* item = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(item);
    item->setSize(QSizeF(960, 640 - 64));
    auto* stalled = qobject_cast<QQuickItem*>(itemNamed(screen.data(), QStringLiteral("stalled")));
    auto* tryAgain =
        qobject_cast<QQuickItem*>(buttonNamed(screen.data(), QStringLiteral("tryAgainButton")));
    auto* back =
        qobject_cast<QQuickItem*>(buttonNamed(screen.data(), QStringLiteral("backButton")));
    auto* support = qobject_cast<QQuickItem*>(
        buttonNamed(screen.data(), QStringLiteral("contactSupportButton")));
    QVERIFY(stalled && tryAgain && back && support);

    const auto rectOf = [&](QQuickItem* of) {
        return of->mapRectToItem(item, QRectF(0, 0, of->width(), of->height()));
    };
    client.setStalled(QStringLiteral("Stopped at: Getting your rig ready"),
                      QStringLiteral("The rig had a problem, so the stream didn't start."),
                      QStringLiteral("SH-4F7KQ2"));
    QTRY_VERIFY(effectivelyVisible(tryAgain));
    window.grabWindow();
    // A 420 column with the buttons below each other, 24px apart, each as wide as the column.
    QCOMPARE(stalled->width(), 420.0);
    QCOMPARE(tryAgain->width(), 420.0);
    QCOMPARE(back->width(), 420.0);
    QCOMPARE(rectOf(tryAgain).left(), rectOf(stalled).left());
    QCOMPARE(rectOf(back).left(), rectOf(stalled).left());
    QCOMPARE(rectOf(tryAgain).top(), rectOf(stalled).bottom() + 24);
    QCOMPARE(rectOf(back).top(), rectOf(tryAgain).bottom() + 24);
    QVERIFY(!effectivelyVisible(support));

    // The PC-problem ending offers support with no sentence: the same column.
    client.setOutcomeExtras(QString(), true);
    QTRY_VERIFY(effectivelyVisible(support));
    window.grabWindow();
    QCOMPARE(stalled->width(), 420.0);
    QCOMPARE(support->width(), 420.0);
    QCOMPARE(rectOf(support).left(), rectOf(stalled).left());
    QCOMPARE(rectOf(back).top(), rectOf(tryAgain).bottom() + 24);
    QCOMPARE(rectOf(support).top(), rectOf(back).bottom() + 24);
}

void TstUiPlay::connectingShowsCancelWhileItGoesAndTheNamedStallWhenItStops()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;

    QString error;
    QScopedPointer<QObject> screen(connectingScreen(&engine, &client, &error));
    QVERIFY2(screen, qPrintable(error));

    // Going: the stepper and the one way out of a wait. Nothing about a stall is drawn.
    client.setConnectStage(2);
    QVERIFY(effectivelyVisible(buttonNamed(screen.data(), QStringLiteral("cancelButton"))));
    QVERIFY(!effectivelyVisible(buttonNamed(screen.data(), QStringLiteral("tryAgainButton"))));
    QVERIFY(!effectivelyVisible(buttonNamed(screen.data(), QStringLiteral("backButton"))));
    QVERIFY(!effectivelyVisible(itemNamed(screen.data(), QStringLiteral("stalled"))));
    QObject* stepper = itemNamed(screen.data(), QStringLiteral("stepper"));
    QVERIFY(stepper);
    QCOMPARE(stepperLooks(stepper),
             (QStringList{QStringLiteral("done"), QStringLiteral("active"), QStringLiteral("pending")}));

    // Stopped: the stage that was active is failed, where it stopped and what the server decided are
    // printed under the stepper, in the deck's words, and the wait's own control is gone.
    client.setStalled(QStringLiteral("Stopped at: Preparing the stream"),
                      QStringLiteral("You didn't start streaming in time, so the session was released. "
                                     "You were not charged."),
                      QString());
    QVERIFY(effectivelyVisible(itemNamed(screen.data(), QStringLiteral("stalled"))));
    QCOMPARE(itemNamed(screen.data(), QStringLiteral("stalledStep"))->property("text").toString(),
             QStringLiteral("Stopped at: Preparing the stream"));
    QCOMPARE(itemNamed(screen.data(), QStringLiteral("stalledReason"))->property("text").toString(),
             QStringLiteral("You didn't start streaming in time, so the session was released. "
                            "You were not charged."));
    QCOMPARE(stepperLooks(stepper),
             (QStringList{QStringLiteral("done"), QStringLiteral("failed"), QStringLiteral("pending")}));
    QVERIFY(!effectivelyVisible(buttonNamed(screen.data(), QStringLiteral("cancelButton"))));

    // The sentence is drawn as styled text (a minute count is mono) - and the stalled step is not.
    QCOMPARE(itemNamed(screen.data(), QStringLiteral("stalledReason"))->property("textFormat").toInt(),
             4); // Text.StyledText
    QVERIFY(itemNamed(screen.data(), QStringLiteral("stalledStep"))->property("textFormat").toInt() != 4);
    // A failure with no reference draws no reference row: never a label with nothing after it.
    QVERIFY(!effectivelyVisible(itemNamed(screen.data(), QStringLiteral("stalledReferenceRow"))));

    // With a reference the row shows it, mono and unbroken.
    client.setStalled(QStringLiteral("Stopped at: Preparing the rig"), QStringLiteral("no rig is assigned"),
                      QStringLiteral("SH-9K2XQ1"));
    QVERIFY(effectivelyVisible(itemNamed(screen.data(), QStringLiteral("stalledReferenceRow"))));
    QObject* reference = itemNamed(screen.data(), QStringLiteral("stalledReference"));
    QCOMPARE(reference->property("text").toString(), QStringLiteral("SH-9K2XQ1"));
    QCOMPARE(reference->property("font").value<QFont>().family(), QString::fromLatin1(kMonoFamily));
    QCOMPARE(reference->property("wrapMode").toInt(), int(QQuickText_NoWrap));

    // Leaving the stall draws the wait again.
    client.clearStalled();
    QVERIFY(effectivelyVisible(buttonNamed(screen.data(), QStringLiteral("cancelButton"))));
    QVERIFY(!effectivelyVisible(itemNamed(screen.data(), QStringLiteral("stalled"))));
}

void TstUiPlay::aStalledConnectOffersTryAgainAndBackToHomeAndNoOtherRig()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;

    QString error;
    QScopedPointer<QObject> screen(connectingScreen(&engine, &client, &error));
    QVERIFY2(screen, qPrintable(error));
    client.setConnectStage(1);
    client.setStalled(QStringLiteral("Stopped at: Preparing the rig"),
                      QStringLiteral("This rig didn't come back in time. You were not charged."), QString());

    // Exactly two ways on, in the deck's words, and the retry is the primary one.
    QObject* tryAgain = buttonNamed(screen.data(), QStringLiteral("tryAgainButton"));
    QObject* back = buttonNamed(screen.data(), QStringLiteral("backButton"));
    QVERIFY(effectivelyVisible(tryAgain));
    QVERIFY(effectivelyVisible(back));
    QCOMPARE(tryAgain->property("text").toString(), QStringLiteral("Try again"));
    QCOMPARE(back->property("text").toString(), QStringLiteral("Back to home"));
    QCOMPARE(visibleButtons(screen.data()).size(), 2);

    // They reach the facade's own retry and dismissal, nothing else.
    QMetaObject::invokeMethod(tryAgain, "clicked");
    QCOMPARE(client.retries(), 1);
    QMetaObject::invokeMethod(back, "clicked");
    QCOMPARE(client.dismissals(), 1);
    QCOMPARE(client.interrupts(), 0);

    // No offer of a different rig, a list of rigs or a retry against a named machine (CUST-03): the
    // words on the screen say none of it.
    QStringList everything;
    collectTexts(qobject_cast<QQuickItem*>(screen.data()), &everything);
    const QString joined = everything.join(QLatin1Char('\n')).toLower();
    for (const QString& word : {QStringLiteral("another rig"), QStringLiteral("different rig"),
                                QStringLiteral("other rig"), QStringLiteral("choose"),
                                QStringLiteral("pick a rig"), QStringLiteral("try another"),
                                QStringLiteral("rig list"), QStringLiteral("notify")}) {
        QVERIFY2(!joined.contains(word), qPrintable(QStringLiteral("the screen says '%1'").arg(word)));
    }
}

void TstUiPlay::aStalledConnectWrapsTheLongestSentenceAndNeverBreaksAReference()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;

    QString error;
    QScopedPointer<QObject> screen(connectingScreen(&engine, &client, &error));
    QVERIFY2(screen, qPrintable(error));

    // The longest end-reason sentence, with its minute count in the mono family, under the longest
    // stalled-step line.
    client.setConnectStage(2);
    client.setStalled(
        QStringLiteral("Stopped at: Preparing the stream"),
        QStringLiteral("Something went wrong ending this session, so we closed it. You were charged for "
                       "the minutes you used, which was <font face=\"Geist Mono\">1234</font> minutes."),
        QStringLiteral("SH-9K2XQ1"));

    QObject* reason = itemNamed(screen.data(), QStringLiteral("stalledReason"));
    QObject* step = itemNamed(screen.data(), QStringLiteral("stalledStep"));
    QVERIFY(reason && step);
    // Wrapped, not clipped: the text wraps at the column's width and nothing is elided.
    QVERIFY(reason->property("wrapMode").toInt() != QQuickText_NoWrap);
    QVERIFY(step->property("wrapMode").toInt() != QQuickText_NoWrap);
    QVERIFY(reason->property("width").toDouble() <= 420.0);
    QVERIFY2(reason->property("contentWidth").toDouble() <= reason->property("width").toDouble() + 0.5,
             "the sentence is laid out inside its column");
    QVERIFY2(!reason->property("truncated").toBool(), "the sentence is not clipped");
    QVERIFY(reason->property("lineCount").toInt() >= 2);
    QCOMPARE(itemNamed(screen.data(), QStringLiteral("stalledReference"))->property("lineCount").toInt(), 1);
}

void TstUiPlay::theErrorViewShowsThreeKindsOfSentenceAsTheyAreAndDrawsNoBareReferenceLabel()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;

    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("ErrorScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client)));

    struct Case
    {
        QString sentence;
        QString reference;
    };
    const QList<Case> cases = {
        // The server's own sentence, verbatim, with the reference it named.
        {QStringLiteral("The server's own sentence, exactly as written."), QStringLiteral("SH-4F7KQ2")},
        // The deck's offline sentence in full: the request never arrived, so no reference exists.
        {QStringLiteral("Can't reach RentaPC right now. Showing the last known balance."), QString()},
        // The deck's generic sentence for something that began on this machine: no reference either.
        {QStringLiteral("Something went wrong on our side."), QString()},
    };

    for (const Case& c : cases) {
        client.setFailure(c.sentence, c.reference);
        QCOMPARE(screen->property("errorText").toString(), c.sentence);
        QVERIFY2(renderedTexts(screen.data()).contains(c.sentence), qPrintable(c.sentence));

        QObject* row = itemNamed(screen.data(), QStringLiteral("referenceRow"));
        QVERIFY(row);
        QCOMPARE(effectivelyVisible(row), !c.reference.isEmpty());
        if (!c.reference.isEmpty()) {
            QVERIFY(renderedTexts(screen.data()).contains(c.reference));
        }
        else {
            // Nothing that looks like a code, and no label waiting for one.
            for (QObject* item : textItems(screen.data())) {
                if (effectivelyVisible(item)) {
                    QVERIFY2(item->property("text").toString() != QStringLiteral("Reference"),
                             "a reference label with nothing after it");
                }
            }
        }
    }

    // The two ways on, and no other.
    QCOMPARE(visibleButtons(screen.data()).size(), 2);
    QStringList labels;
    for (QObject* button : visibleButtons(screen.data())) {
        labels.append(button->property("text").toString());
    }
    labels.sort();
    QCOMPARE(labels, (QStringList{QStringLiteral("Back to home"), QStringLiteral("Try again")}));
}

void TstUiPlay::checkHomeAt(const QSize& size)
{
    const QString where = QStringLiteral("Home at ") + sizeLabel(size);
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    PlayClient client;
    client.setAccountState(QStringLiteral("ready"));
    Hosted host;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
    QVERIFY2(host.show(screen.data(), size, kSignedInHeaderPx), qPrintable(where));

    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QVERIFY(play);
    QCOMPARE(spokenName(play), QStringLiteral("Play"));

    // Populated: Play alone, and the last session's end reason above it when there is one.
    client.setHomeStatus(QStringLiteral("ready"));
    COMPARE_TABS( QStringList{ QStringLiteral("Play") });
    const QString ended = QStringLiteral("You ended the session. Unused minutes stay in your account.");
    client.setEndReasonText(ended);
    QVERIFY2(seesText(screen.data(), ended), qPrintable(where));
    QTRY_VERIFY2(sceneTop(screen->findChild<QObject*>(QStringLiteral("endReasonLine"))) < sceneTop(play),
             qPrintable(where + QStringLiteral(": the end reason sits above Play")));
    COMPARE_TABS( (QStringList{ QStringLiteral("Contact support"), QStringLiteral("Play") }) );
    client.setEndReasonText(QString());

    // Loading: the named line above Play, and Play busy under its own loading word.
    client.setHomeStatus(QStringLiteral("checking"));
    QVERIFY2(seesText(screen.data(), QStringLiteral("Checking availability…")), qPrintable(where));
    QVERIFY(play->property("busy").toBool());
    QCOMPARE(spokenName(play), QStringLiteral("Checking…"));
    QTRY_VERIFY2(sceneTop(screen->findChild<QObject*>(QStringLiteral("stateLine"))) < sceneTop(play),
             qPrintable(where));

    // Empty (no rig is free): one line, and Play stays the one action.
    client.setHomeStatus(QStringLiteral("busy"));
    QVERIFY2(seesText(screen.data(), QStringLiteral("None available right now.")), qPrintable(where));
    COMPARE_TABS( QStringList{ QStringLiteral("Play") });

    // Offline: the full sentence, Play still pressable.
    client.setHomeStatus(QStringLiteral("offline"));
    QVERIFY2(seesText(screen.data(),
                      QStringLiteral("Can't reach RentaPC right now. Showing the last known balance.")),
             qPrintable(where));
    // C-RECONNECT: the offline state carries `Try now` beside Play.
    COMPARE_TABS( (QStringList{ QStringLiteral("Try now"), QStringLiteral("Play") }) );

    // Refused: the server's sentence, the reference in mono with its copy button, and a ghost Top up
    // under Play.
    const QString sentence = QStringLiteral("You need at least 15 minutes of credit to start a session.");
    client.setRefusal(sentence, QStringLiteral("SH-4F7KQ2"), 402);
    client.setHomeStatus(QStringLiteral("refused"));
    QVERIFY2(seesText(screen.data(), sentence), qPrintable(where));
    QObject* reference = findVisibleTextItem(screen.data(), QStringLiteral("SH-4F7KQ2"));
    QVERIFY2(reference, qPrintable(where));
    QObject* look = engine.singletonInstance<QObject*>("SeatHub.Tokens", "Look");
    QVERIFY(look);
    QCOMPARE(reference->property("font").value<QFont>().family(),
             look->property("monoFamily").toString());
    // WINDOWS #28: the top-up arrow at the ui.md §8 inline size.
    {
        QObject* topUp = screen->findChild<QObject*>(QStringLiteral("topUpButton"));
        QVERIFY2(topUp, qPrintable(where));
        QObject* arrow = deepChild(topUp, QStringLiteral("buttonGlyph"));
        QVERIFY2(arrow && isShown(arrow), qPrintable(where + QStringLiteral(": the top-up link carries its arrow")));
        expectInlineGlyph(arrow, where + QStringLiteral(", top-up arrow"),
                          qobject_cast<QQuickItem*>(topUp)->height());
    }
    QVERIFY2(!QTest::currentTestFailed(), qPrintable(where));
    COMPARE_TABS( (QStringList{ QStringLiteral("Copy reference"), QStringLiteral("Play"),
                                QStringLiteral("Top up") }));

    QVERIFY2(unnamedControls(screen.data(), true).isEmpty(), qPrintable(where));
    QVERIFY2(host.textsOutsideWindow(screen.data(), true).isEmpty(),
             qPrintable(where + QStringLiteral(": ") + host.textsOutsideWindow(screen.data(), true).join(" | ")));
    expectNoQualitySelector(screen.data(), where);
}

void TstUiPlay::checkErrorViewAt(const QSize& size)
{
    const QString where = QStringLiteral("Error view at ") + sizeLabel(size);
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // The server's sentence and its reference, then the way on.
    {
        FakeShellClient client;
        client.setFailure(QStringLiteral("The rig is busy right now."), QStringLiteral("SH-4F7KQ2"));
        Hosted host;
        QString error;
        QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("ErrorScreen.qml"), &error));
        QVERIFY2(screen, qPrintable(error));
        QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
        QVERIFY2(host.show(screen.data(), size, kSignedInHeaderPx), qPrintable(where));

        QVERIFY2(seesText(screen.data(), QStringLiteral("The rig is busy right now.")), qPrintable(where));
        QObject* reference = findVisibleTextItem(screen.data(), QStringLiteral("SH-4F7KQ2"));
        QVERIFY2(reference, qPrintable(where));
        QCOMPARE(reference->property("font").value<QFont>().family(), QString::fromLatin1(kMonoFamily));
        COMPARE_TABS(
                 (QStringList{ QStringLiteral("Try again"), QStringLiteral("Back to home") }));
        QVERIFY2(unnamedControls(screen.data(), true).isEmpty(), qPrintable(where));
        QVERIFY2(host.textsOutsideWindow(screen.data(), true).isEmpty(), qPrintable(where));
    }

    // A message with no mapping: the generic sentence and no reference row (the client never makes a
    // code up, ADR-0008), and the same two actions.
    {
        FakeShellClient client;
        Hosted host;
        QString error;
        QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("ErrorScreen.qml"), &error));
        QVERIFY2(screen, qPrintable(error));
        QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
        QVERIFY2(host.show(screen.data(), size, kSignedInHeaderPx), qPrintable(where));
        QVERIFY2(seesText(screen.data(), QStringLiteral("Something went wrong on our side.")),
                 qPrintable(where));
        QObject* row = screen->findChild<QObject*>(QStringLiteral("referenceRow"));
        QVERIFY(row);
        QVERIFY2(!isShown(row), "no reference row rather than a label with nothing after it");
        COMPARE_TABS(
                 (QStringList{ QStringLiteral("Try again"), QStringLiteral("Back to home") }));
    }
}

void TstUiPlay::checkStartingAt(const QSize& size)
{
    const QString where = QStringLiteral("Starting at ") + sizeLabel(size);
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    Hosted host;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("ConnectingScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
    QVERIFY2(host.show(screen.data(), size, kSignedInHeaderPx), qPrintable(where));

    QObject* stepper = screen->findChild<QObject*>(QStringLiteral("stepper"));
    QVERIFY(stepper);

    // Loading is the screen itself: three stages, each in the deck's words, and the one that is active
    // is the one the stepper names (one polite announcement), tied to the facade's real stage.
    const QStringList stages = { QStringLiteral("Preparing the rig"), QStringLiteral("Preparing the stream"),
                                 QStringLiteral("Streaming") };
    for (const QString& stage : stages) {
        QVERIFY2(seesText(screen.data(), stage), qPrintable(where + QStringLiteral(": ") + stage));
    }
    const QString rigSentence = QStringLiteral("Getting the rig ready.");
    const QString streamSentence = QStringLiteral("Pairing your client with the rig. Usually a few seconds.");
    for (int reached = 0; reached <= 3; ++reached) {
        client.setConnectStage(reached);
        QCOMPARE(accessibleName(stepper), stages.at(std::max(reached, 1) - 1));
        // The active stage carries its sentence (copy.md § Play flow); Streaming has none.
        QCOMPARE(seesText(screen.data(), rigSentence), reached <= 1);
        QCOMPARE(seesText(screen.data(), streamSentence), reached == 2);
        COMPARE_TABS( QStringList{ QStringLiteral("Cancel") });
    }
    QVERIFY2(!isShown(screen->findChild<QObject*>(QStringLiteral("stalled"))), qPrintable(where));

    // Error: where it stopped, the end-reason sentence, the reference (mono), and the two ways on.
    client.setConnectStage(2);
    client.setStalled(QStringLiteral("Stopped at: Preparing the stream"),
                      QStringLiteral("The stream didn't start. You were not charged."),
                      QStringLiteral("SH-4F7KQ2"));
    QVERIFY2(seesText(screen.data(), QStringLiteral("Stopped at: Preparing the stream")), qPrintable(where));
    QVERIFY2(seesText(screen.data(), QStringLiteral("The stream didn't start. You were not charged.")),
             qPrintable(where));
    QObject* reference = findVisibleTextItem(screen.data(), QStringLiteral("SH-4F7KQ2"));
    QVERIFY2(reference, qPrintable(where));
    QCOMPARE(reference->property("font").value<QFont>().family(), QString::fromLatin1(kMonoFamily));
    QVERIFY2(accessibleIgnored(screen->findChild<QObject*>(QStringLiteral("stalledMark"))),
             "the stage mark is not read out beside the stage");
    COMPARE_TABS(
             (QStringList{ QStringLiteral("Try again"), QStringLiteral("Back to home") }));
    QVERIFY2(host.textsOutsideWindow(screen.data(), true).isEmpty(),
             qPrintable(where + QStringLiteral(": ") + host.textsOutsideWindow(screen.data(), true).join(" | ")));
    // Without a reference the row is gone, not an empty label.
    client.setStalled(QStringLiteral("Stopped at: Preparing the rig"),
                      QStringLiteral("You didn't start streaming in time, so the session was released."),
                      QString());
    QVERIFY2(!isShown(screen->findChild<QObject*>(QStringLiteral("stalledReferenceRow"))),
             qPrintable(where));
    client.clearStalled();

    QVERIFY2(unnamedControls(screen.data(), true).isEmpty(), qPrintable(where));
    expectNoQualitySelector(screen.data(), where);
}

void TstUiPlay::playScreensHaveSpecStates()
{
    for (const QSize& size : customerDesktopSizes()) {
        checkHomeAt(size);
        QVERIFY2(!QTest::currentTestFailed(), "§23 Home");
        checkErrorViewAt(size);
        QVERIFY2(!QTest::currentTestFailed(), "§23 Error");
        checkStartingAt(size);
        QVERIFY2(!QTest::currentTestFailed(), "§24 Starting");
    }
}

void TstUiPlay::homeShowsTheDrawnPartForEachState()
{
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    PlayClient client;
    client.setAccountState(QStringLiteral("ready"));
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openHome(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));
    window.requestActivate();
    QVERIFY(QTest::qWaitForWindowActive(&window));

    auto* play = screen->findChild<QQuickItem*>(QStringLiteral("playButton"));
    auto* topUp = screen->findChild<QQuickItem*>(QStringLiteral("topUpButton"));
    auto* tryNow = screen->findChild<QQuickItem*>(QStringLiteral("offlineTryNow"));
    auto* end = screen->findChild<QQuickItem*>(QStringLiteral("endHoldButton"));
    auto* support = screen->findChild<QQuickItem*>(QStringLiteral("contactSupportButton"));
    QVERIFY(play && topUp && tryNow && end && support);
    const auto sees = [&](const QString& text) {
        return findVisibleTextItem(screen.data(), text) != nullptr;
    };
    const auto button = [&](const QString& label, bool enabled, bool busy) {
        return play->property("text").toString() == label && play->isEnabled() == enabled
               && play->property("busy").toBool() == busy;
    };

    // Ready.
    QVERIFY(button(QStringLiteral("Play"), true, false));
    QVERIFY(!topUp->isVisible() && !tryNow->isVisible() && !end->isVisible() && !support->isVisible());
    QVERIFY(QMetaObject::invokeMethod(screen.data(), "focusPrimaryAction"));
    QTRY_VERIFY(play->hasActiveFocus());

    client.setHomeStatus(QStringLiteral("checking"));
    QVERIFY(sees(QStringLiteral("Checking availability…")));
    QVERIFY(button(QStringLiteral("Checking…"), false, true));

    client.setHomeStatus(QStringLiteral("busy"));
    QVERIFY(sees(QStringLiteral("None available right now.")));
    QVERIFY(button(QStringLiteral("Play"), true, false));
    QTRY_VERIFY(play->hasActiveFocus());

    const QString refusal = QStringLiteral("You need at least 15 minutes of credit to start a session.");
    client.setRefusal(refusal, QStringLiteral("SH-4F7KQ2"), 402);
    client.setHomeStatus(QStringLiteral("refused"));
    QVERIFY(sees(refusal) && sees(QStringLiteral("SH-4F7KQ2")) && sees(QStringLiteral("Reference")));
    QVERIFY(button(QStringLiteral("Play"), true, false));
    QVERIFY(topUp->isVisible());
    QTRY_VERIFY(topUp->hasActiveFocus());

    const QString running = QStringLiteral("You already have a session running.");
    client.setRefusal(running, QStringLiteral("SH-9K2XQ1"), 409);
    QVERIFY(sees(running) && sees(QStringLiteral("SH-9K2XQ1")));
    QVERIFY(!topUp->isVisible());
    QTRY_VERIFY(play->hasActiveFocus());

    client.setRefusal(QStringLiteral("Play reopens in 30 seconds."), QString(), 429);
    client.setHomeStatus(QStringLiteral("paused"));
    QVERIFY(sees(QStringLiteral("Play reopens in 30 seconds.")));
    QVERIFY(button(QStringLiteral("Play"), false, false));
    QVERIFY(!sees(QStringLiteral("◆")));

    // The held PC, paid and then free.
    client.setHomeStatus(QStringLiteral("ready"));
    client.setReturnHold(true, true);
    QVERIFY(sees(QStringLiteral("Your PC is on hold.")) && sees(QStringLiteral("Held")));
    QVERIFY(sees(QStringLiteral("Holding this PC uses your minutes.")));
    QVERIFY(!sees(QStringLiteral("This hold does not use your minutes.")));
    QVERIFY(end->isVisible());
    QVERIFY(button(QStringLiteral("Resume"), true, false));
    QTRY_VERIFY(play->hasActiveFocus());
    client.setReturnHold(true, false);
    QVERIFY(sees(QStringLiteral("This hold does not use your minutes.")));
    QVERIFY(!sees(QStringLiteral("Holding this PC uses your minutes.")));

    // A Resume that waits keeps the card.
    client.setHomeStatus(QStringLiteral("previous_ending"));
    QVERIFY(sees(QStringLiteral("Your PC is on hold.")));
    QVERIFY(sees(QStringLiteral("Ending your previous session…")));
    QVERIFY(button(QStringLiteral("Resume"), false, true));
    client.setReturnHold(false, false);
    QVERIFY(button(QStringLiteral("Play"), false, true));

    client.setHomeStatus(QStringLiteral("ending"));
    QVERIFY(sees(QStringLiteral("Ending your session. It keeps running until RentaPC confirms the end.")));
    QVERIFY(button(QStringLiteral("Play"), false, false));

    // A hold we ended for our own fault.
    client.setHomeStatus(QStringLiteral("ready"));
    client.setHoldEndedByFault(true, false);
    const QString fault = QStringLiteral("We had to end your hold because of a fault on our side.");
    const QString notCharged = QStringLiteral("You were not charged after the fault showed.");
    QVERIFY(sees(fault));
    QVERIFY(!sees(notCharged));
    client.setHoldEndedByFault(true, true);
    QVERIFY(sees(fault) && sees(notCharged));
    QVERIFY(button(QStringLiteral("Play"), true, false));
    client.setHoldEndedByFault(false, false);

    client.setLiveRetrySeconds(12);
    client.setHomeStatus(QStringLiteral("offline"));
    QVERIFY(sees(QStringLiteral("Can't reach RentaPC right now. Showing the last known balance.")));
    QVERIFY(sees(QStringLiteral("Trying again in 12 s")));
    QVERIFY(tryNow->isVisible());
    QVERIFY(button(QStringLiteral("Play"), true, false));
    QTRY_VERIFY(tryNow->hasActiveFocus());
    client.setLiveRetrySeconds(0);
    QVERIFY(sees(QStringLiteral("Trying again soon")));

    // The last session, with the only support link on the page.
    client.setHomeStatus(QStringLiteral("ready"));
    const QString ended = QStringLiteral("You ended the session. Unused minutes stay in your account.");
    client.setEndReasonText(ended);
    QVERIFY(sees(ended));
    QVERIFY(support->isVisible());
    QVERIFY(QMetaObject::invokeMethod(support, "clicked"));
    QCOMPARE(client.supportOpens(), 1);
    client.setEndReasonText(QString());
    QVERIFY(!support->isVisible());

    // The first account read: Play as drawn, nothing else.
    client.setAccountState(QStringLiteral("loading"));
    QVERIFY(button(QStringLiteral("Play"), true, false));
}

void TstUiPlay::onlyALowBalanceOffersTopUp()
{
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    PlayClient client;
    client.setAccountState(QStringLiteral("ready"));
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openHome(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));
    window.requestActivate();
    QVERIFY(QTest::qWaitForWindowActive(&window));

    auto* play = screen->findChild<QQuickItem*>(QStringLiteral("playButton"));
    auto* topUp = screen->findChild<QQuickItem*>(QStringLiteral("topUpButton"));
    QVERIFY(play && topUp);

    client.setRefusal(QStringLiteral("You need more credit to start a session."),
                      QStringLiteral("SH-4F7KQ2"), 402);
    client.setHomeStatus(QStringLiteral("refused"));
    QVERIFY(topUp->isVisible());
    QCOMPARE(topUp->property("text").toString(), QStringLiteral("Top up"));
    QTRY_VERIFY(topUp->hasActiveFocus());
    QVERIFY(QMetaObject::invokeMethod(topUp, "clicked"));
    QCOMPARE(client.topUps(), 1);

    client.setRefusal(QStringLiteral("You already have a session running."),
                      QStringLiteral("SH-9K2XQ1"), 409);
    QVERIFY(!topUp->isVisible());
    QTRY_VERIFY(play->hasActiveFocus());
}

void TstUiPlay::aPlayPauseLocksPlay()
{
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    PlayClient client;
    client.setAccountState(QStringLiteral("ready"));
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openHome(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    auto* play = screen->findChild<QQuickItem*>(QStringLiteral("playButton"));
    auto* refusal = screen->findChild<QQuickItem*>(QStringLiteral("refusal"));
    QVERIFY(play && refusal);

    const QString pause = QStringLiteral("Play reopens in 30 seconds.");
    client.setRefusal(pause, QString(), 429);
    client.setHomeStatus(QStringLiteral("paused"));
    QObject* line = screen->findChild<QObject*>(QStringLiteral("stateLine"));
    QVERIFY(line);
    QCOMPARE(line->property("text").toString(), pause);
    QVERIFY2(!refusal->isVisible(), "a pause is not a red refusal");
    QVERIFY(!play->isEnabled());
    QVERIFY(QMetaObject::invokeMethod(play, "accessiblePressAction"));
    QCOMPARE(client.starts(), 0);

    client.setHomeStatus(QStringLiteral("ready"));
    QVERIFY(play->isEnabled());
}

void TstUiPlay::aFaultEndingShowsItsCardInsteadOfHome()
{
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    PlayClient client;
    client.setAccountState(QStringLiteral("ready"));
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openHome(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));
    window.requestActivate();
    QVERIFY(QTest::qWaitForWindowActive(&window));

    auto* play = screen->findChild<QQuickItem*>(QStringLiteral("playButton"));
    QObject* holder = screen->findChild<QObject*>(QStringLiteral("homeErrorCard"));
    QVERIFY(play && holder);
    QVERIFY(play->isVisible());

    client.setErrorCard({{QStringLiteral("title"), QStringLiteral("We had to end your session.")},
                         {QStringLiteral("primary"), QStringLiteral("home")}});
    QVERIFY(holder->property("active").toBool());
    QVERIFY(!play->isVisible());

    client.setErrorCard(QVariantMap());
    QVERIFY(!holder->property("active").toBool());
    QVERIFY(play->isVisible());
    QTRY_VERIFY(play->hasActiveFocus());
}

void TstUiPlay::anEarlyPressOnPlayWaitsForTheAccount()
{
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    PlayClient client;
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openHome(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));
    auto* play = screen->findChild<QQuickItem*>(QStringLiteral("playButton"));
    QVERIFY(play);

    const auto pressWhileLoading = [&]() {
        client.setAccountState(QStringLiteral("loading"));
        QVERIFY(QMetaObject::invokeMethod(play, "clicked"));
        QVERIFY(play->property("busy").toBool());
    };
    // The answer is acted on a turn later, so give it one before counting.
    const auto answer = [&]() {
        client.setAccountState(QStringLiteral("ready"));
        QTest::qWait(20);
    };

    pressWhileLoading();
    QCOMPARE(client.starts(), 0);
    answer();
    QCOMPARE(client.starts(), 1);
    QVERIFY(!play->property("busy").toBool());

    // The answer brings a held PC, a waiting account or a block: nothing starts.
    pressWhileLoading();
    client.setReturnHold(true, false);
    answer();
    QCOMPARE(client.starts(), 1);
    QCOMPARE(client.resumeHolds(), 0);
    client.setReturnHold(false, false);

    pressWhileLoading();
    client.setAccountWaiting(true);
    answer();
    QCOMPARE(client.starts(), 1);
    client.setAccountWaiting(false);

    // A card drops the press, and so does leaving Home or signing out.
    pressWhileLoading();
    client.setErrorCard({{QStringLiteral("title"), QStringLiteral("We had to end your session.")}});
    client.setErrorCard(QVariantMap());
    answer();
    QCOMPARE(client.starts(), 1);

    for (const QString& away : {QStringLiteral("settings"), QStringLiteral("signin")}) {
        pressWhileLoading();
        client.setAppState(away);
        client.setAppState(QStringLiteral("home"));
        answer();
        QCOMPARE(client.starts(), 1);
    }
}

void TstUiPlay::endHoldStaysOpenUntilTheServerAnswers()
{
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    PlayClient client;
    client.setAccountState(QStringLiteral("ready"));
    client.setReturnHold(true, true);
    client.setReturnHoldId(QStringLiteral("h-1"));
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openHome(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* end = screen->findChild<QObject*>(QStringLiteral("endHoldButton"));
    QObject* dialog = screen->findChild<QObject*>(QStringLiteral("endHoldDialog"));
    auto* confirm = screen->findChild<QQuickItem*>(QStringLiteral("endHoldConfirmButton"));
    QVERIFY(end && dialog && confirm);

    QVERIFY(pressEndHoldThroughTheDialog(screen.data(), end));
    QCOMPARE(client.endHolds(), 1);
    QVERIFY2(dialog->property("open").toBool(), "the dialog waits for the server");

    client.setEndHoldState(true);
    QVERIFY(confirm->property("busy").toBool());
    QVERIFY(!confirm->isEnabled());

    client.setEndHoldState(false, QStringLiteral("rig_unreachable"), QStringLiteral("SH-4F7KQ2"));
    QVERIFY(dialog->property("open").toBool());
    QVERIFY(confirm->isEnabled());
    QVERIFY(findVisibleTextItem(dialog, QStringLiteral("We couldn't end this hold, so try again in a moment.")));
    QVERIFY(findVisibleTextItem(dialog, QStringLiteral("SH-4F7KQ2")));

    client.setReturnHold(false, false);
    QVERIFY(!dialog->property("open").toBool());
}

void TstUiPlay::theBottomLineShowsTheSettingsAndOpensThem()
{
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    PlayClient client;
    client.setAccountState(QStringLiteral("ready"));
    client.setStreamSummary(QStringLiteral("1440p · 144 Hz · 45 Mbps"));
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openHome(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    auto* pill = screen->findChild<QQuickItem*>(QStringLiteral("streamPill"));
    QVERIFY(pill && pill->isVisible());
    QVERIFY(findVisibleTextItem(screen.data(), QStringLiteral("1440p · 144 Hz · 45 Mbps")));
    QVERIFY(findVisibleTextItem(screen.data(), QStringLiteral("Jordan · <20ms")));
    QVERIFY(QMetaObject::invokeMethod(pill, "clicked"));
    QCOMPARE(client.settingsOpens(), 1);

    client.setStreamSummary(QString());
    QVERIFY(!pill->isVisible());
}

void TstUiPlay::homeShowsTheEnglishNewsOnly()
{
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    PlayClient client;
    client.setAccountState(QStringLiteral("ready"));
    const QString arabic = QString::fromUtf8("مرحبا");
    client.setPublicGreeting(QStringLiteral("<b>Welcome back.</b>"), arabic, true);
    client.setPublicNotice(QStringLiteral("Two new PCs this week."), arabic, true);
    client.setPublicContentStatus(QStringLiteral("ready"));
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openHome(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* greeting = findVisibleTextItem(screen.data(), QStringLiteral("<b>Welcome back.</b>"));
    QVERIFY(greeting);
    QCOMPARE(greeting->property("textFormat").toInt(), 0); // Text.PlainText
    QVERIFY(findVisibleTextItem(screen.data(), QStringLiteral("Two new PCs this week.")));
    QVERIFY(!findVisibleTextItem(screen.data(), arabic));

    client.setPublicContentStatus(QStringLiteral("error"));
    QVERIFY(findVisibleTextItem(screen.data(), QStringLiteral("We couldn't load the news.")));
    QVERIFY(!findVisibleTextItem(screen.data(), QStringLiteral("Two new PCs this week.")));
}

// Every drawn state of S6 and D3 at both sizes, saved for the owner to look at.
void TstUiPlay::homePictures()
{
    const auto ended = [](const QString& sentence) {
        return [sentence](PlayClient& client) { client.setEndReasonText(sentence); };
    };
    const auto refused = [](const QString& sentence, int code, const QString& status) {
        return [sentence, code, status](PlayClient& client) {
            client.setRefusal(sentence, status == QStringLiteral("paused") ? QString()
                                                                          : QStringLiteral("SH-4F7KQ2"),
                              code);
            client.setHomeStatus(status);
        };
    };
    const auto held = [](bool paid, const QString& status) {
        return [paid, status](PlayClient& client) {
            client.setReturnHold(true, paid);
            client.setReturnHoldKind(paid ? QStringLiteral("charged") : QStringLiteral("free"));
            client.setHomeStatus(status);
        };
    };
    const auto status = [](const QString& value) {
        return [value](PlayClient& client) { client.setHomeStatus(value); };
    };
    const auto news = [](const QString& state) {
        return [state](PlayClient& client) {
            client.setPublicGreeting(QStringLiteral("Good evening."), QString(), true);
            client.setPublicNotice(QStringLiteral("Two new PCs are ready to play."), QString(), true);
            client.setPublicContentStatus(state);
        };
    };

    struct Picture
    {
        const char* name;
        std::function<void(PlayClient&)> set;
        const char* dialog;
    };
    const QList<Picture> pictures = {
        {"s6-ready", status(QStringLiteral("ready")), ""},
        {"s6-news", news(QStringLiteral("ready")), ""},
        {"s6-news-failed", news(QStringLiteral("error")), ""},
        {"s6-checking", status(QStringLiteral("checking")), ""},
        {"s6-none", status(QStringLiteral("busy")), ""},
        {"s6-low", refused(QStringLiteral("You need at least 15 minutes of credit to start a session."),
                           402, QStringLiteral("refused")), ""},
        {"s6-refused", refused(QStringLiteral("You already have a session running."),
                               409, QStringLiteral("refused")), ""},
        {"s6-pause-s", refused(QStringLiteral("Play reopens in 30 seconds."), 429,
                               QStringLiteral("paused")), ""},
        {"s6-pause-m", refused(QStringLiteral("Play reopens in 9 minutes."), 429,
                               QStringLiteral("paused")), ""},
        {"s6-pause-many", refused(QStringLiteral("Too many cancels. Play reopens in 10 minutes."), 429,
                                  QStringLiteral("paused")), ""},
        {"s6-held-free", held(false, QStringLiteral("ready")), ""},
        {"s6-held-paid", held(true, QStringLiteral("ready")), ""},
        {"s6-resume-wait", held(true, QStringLiteral("previous_ending")), ""},
        {"s6-ending", status(QStringLiteral("ending")), ""},
        {"s6-prev-wait", status(QStringLiteral("previous_ending")), ""},
        {"s6-offline", [](PlayClient& client) {
             client.setLiveRetrySeconds(12);
             client.setHomeStatus(QStringLiteral("offline"));
         }, ""},
        {"s6-loading", [](PlayClient& client) {
             client.setAccountState(QStringLiteral("loading"));
         }, ""},
        {"s6-end-ended", ended(QStringLiteral("The session ended. Your unused minutes are still yours.")), ""},
        {"s6-end-cancelfree", ended(QStringLiteral("Cancelled. You were not charged.")), ""},
        {"s6-end-cancelcost", ended(QStringLiteral("Cancelled. Any charge is in your credit history.")), ""},
        {"s6-end-balance", ended(QStringLiteral("Your balance ran out, so top up to play again.")), ""},
        {"s6-end-forced", ended(QStringLiteral("Support ended this session. You were charged for 12 minutes.")), ""},
        {"s6-end-replaced", ended(QStringLiteral("Your new Play ended this session. You were charged for 12 minutes.")), ""},
        {"s6-end-removed", ended(QStringLiteral("Our team cancelled your request for a PC. You were not charged.")), ""},
        {"d3-heldcost", [](PlayClient& client) {
             client.setReturnHold(true, true);
             client.setReturnHoldCancelMinimum(true);
         }, "open"},
        {"d3-heldpaid", held(true, QStringLiteral("ready")), "open"},
        {"d3-heldfree", held(false, QStringLiteral("ready")), "open"},
        {"d3-sending", held(true, QStringLiteral("ready")), "sending"},
        {"d3-refused", held(true, QStringLiteral("ready")), "refused"},
    };

    for (const QSize& size : customerDesktopSizes()) {
        for (const Picture& picture : pictures) {
            QQmlEngine engine;
            registerTokenSingletons(&engine);
            PlayClient client;
            client.setAccountState(QStringLiteral("ready"));
            client.setStreamSummary(QStringLiteral("1440p · 144 Hz · 45 Mbps"));
            LookWindow look;
            QVERIFY2(look.show(engine, &client, "HomeScreen { anchors.fill: parent; client: fake }", true, size),
                     qPrintable(look.error));
            picture.set(client);

            const QString dialog = QString::fromLatin1(picture.dialog);
            if (!dialog.isEmpty()) {
                QObject* end = look.window->findChild<QObject*>(QStringLiteral("endHoldButton"));
                QVERIFY2(end, picture.name);
                QVERIFY(QMetaObject::invokeMethod(end, "clicked"));
                if (dialog == QStringLiteral("sending")) {
                    client.setEndHoldState(true);
                } else if (dialog == QStringLiteral("refused")) {
                    client.setEndHoldState(false, QStringLiteral("rig_unreachable"),
                                           QStringLiteral("SH-4F7KQ2"));
                }
            }
            look.window->grabWindow();
            QTest::qWait(20);
            savePicture(look.window, QString::fromLatin1(picture.name));
        }
    }
}

QTEST_MAIN(TstUiPlay)

#include "tst_ui_play.moc"
