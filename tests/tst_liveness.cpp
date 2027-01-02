/*****************************************************************************
 * SeatHub fork - unit tests for liveness and the billing-safety horizon (Plan 03-03 Task 2,
 * D-31/D-33/D-34, ADR-0041).
 *
 * The most important assertion in this file is a negative one: a failed liveness report must
 * NOT end the session. The media path runs straight from the rig to this PC and never through
 * the control plane, so an undeliverable heartbeat says nothing about whether the stream works
 * - and ending a working stream because a *report* about it failed would turn a control-plane
 * outage into a customer-visible one. What actually stops a session locally is the token's
 * `authorized_through` horizon, which is the second half of this file.
 *
 * Nothing here waits 10 seconds. The interval and the grace window are injectable, and both
 * `tick()` and the horizon's `hardStop()` are callable, so the whole timer story is
 * deterministic.
 *****************************************************************************/

#include <QtTest>
#include <QBuffer>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSignalSpy>
#include <QTimer>

#include "seathub/authorized_through_timer.h"
#include "seathub/liveness_timer.h"
#include "seathub/port_test_result.h"

namespace {

const char* kSessionId = "aaaabbbb-cccc-dddd-eeee-ffff00001111";

class FakeReply : public QNetworkReply
{
    Q_OBJECT

public:
    FakeReply(int httpStatus, const QByteArray& body, QObject* parent)
        : QNetworkReply(parent)
    {
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, QVariant(httpStatus));
        m_buffer.setData(body);
        m_buffer.open(QIODevice::ReadOnly);
        open(QIODevice::ReadOnly);
        QTimer::singleShot(0, this, [this]() {
            setFinished(true);
            emit finished();
        });
    }

    void abort() override {}
    qint64 readData(char* data, qint64 maxSize) override
    {
        return m_buffer.read(data, maxSize);
    }
    qint64 bytesAvailable() const override
    {
        return m_buffer.size() + QNetworkReply::bytesAvailable();
    }

private:
    QBuffer m_buffer;
};

class FakeNetworkAccessManager : public QNetworkAccessManager
{
    Q_OBJECT

public:
    int status = 200;
    QByteArray body;
    QStringList paths;
    QList<QByteArray> postedBodies;
    int calls = 0;

protected:
    QNetworkReply* createRequest(Operation, const QNetworkRequest& request,
                                 QIODevice* outgoingData) override
    {
        paths.append(request.url().path());
        // The liveness payload is the thing under test, so it is kept.
        postedBodies.append(outgoingData != nullptr ? outgoingData->readAll() : QByteArray());
        ++calls;
        return new FakeReply(status, body, this);
    }
};

QByteArray sessionBody()
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), QLatin1String(kSessionId));
    object.insert(QStringLiteral("state"), QStringLiteral("ACTIVE"));
    object.insert(QStringLiteral("quality_profile"), QStringLiteral("1080p60"));
    object.insert(QStringLiteral("minutes_billed"), 7);
    object.insert(QStringLiteral("reconnect_count"), 0);
    object.insert(QStringLiteral("requested_at"), QStringLiteral("2026-09-19T00:00:00Z"));
    object.insert(QStringLiteral("authorized_through"), QStringLiteral("2026-09-19T02:00:00Z"));
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QJsonObject lastPostedObject(const FakeNetworkAccessManager& fake)
{
    if (fake.postedBodies.isEmpty()) {
        return QJsonObject();
    }
    return QJsonDocument::fromJson(fake.postedBodies.last()).object();
}

} // namespace

class TstLiveness : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        qRegisterMetaType<SeatHubFailure>("SeatHubFailure");
    }

    // --- the locked values -----------------------------------------------------------------

    void constants_areTheFrozenValues()
    {
        // D-31: report every 10 s, 30 s of grace on the control-plane side.
        QCOMPARE(LivenessTimer::kIntervalMs, 10000);
        QCOMPARE(LivenessTimer::kGraceMs, 30000);
    }

    // --- reporting -------------------------------------------------------------------------

    void tick_postsToTheDocumentedRouteWithStateAndErrorCode()
    {
        LivenessTimer timer;
        auto* client = new ControlPlaneClient(&timer);
        auto* fake = new FakeNetworkAccessManager;
        fake->body = sessionBody();
        client->setNetworkAccessManager(fake);
        timer.setControlPlane(client);
        timer.setReportedState(QStringLiteral("streaming"));
        timer.setErrorCode(QStringLiteral("SH-4F7KQ2"));

        timer.start(QString::fromLatin1(kSessionId));

        QTRY_VERIFY(!fake->postedBodies.isEmpty());
        QCOMPARE(fake->paths.last(),
                 QString(QStringLiteral("/api/sessions/%1/liveness").arg(QLatin1String(kSessionId))));

        // ADR-0041 (1.6.0): the report carries `state` and `error_code`.
        const QJsonObject payload = lastPostedObject(*fake);
        QCOMPARE(payload.value(QStringLiteral("state")).toString(), QStringLiteral("streaming"));
        QCOMPARE(payload.value(QStringLiteral("error_code")).toString(),
                 QStringLiteral("SH-4F7KQ2"));
    }

    void malformedErrorCode_isDroppedRatherThanSent()
    {
        // The schema pattern is `^SH-[0-9A-HJ-KM-NP-TV-Z]{6}$`. Sending something else would be
        // a 422 at best and a wrong support key at worst.
        LivenessTimer timer;
        auto* client = new ControlPlaneClient(&timer);
        auto* fake = new FakeNetworkAccessManager;
        fake->body = sessionBody();
        client->setNetworkAccessManager(fake);
        timer.setControlPlane(client);
        timer.setReportedState(QStringLiteral("streaming"));
        timer.setErrorCode(QStringLiteral("sh-4f7kq2"));

        timer.start(QString::fromLatin1(kSessionId));

        QTRY_VERIFY(!fake->postedBodies.isEmpty());
        const QJsonObject payload = lastPostedObject(*fake);
        QVERIFY(!payload.contains(QStringLiteral("error_code")));
        QCOMPARE(payload.value(QStringLiteral("state")).toString(), QStringLiteral("streaming"));
    }

    void onlyTheThreeDocumentedStatesAreReportable()
    {
        // D-11: `start()` no longer forces `state` to "streaming" (it now runs at session begin,
        // well before the media path exists), so an invalid value set beforehand is simply left
        // out of the wire payload rather than swapped for something valid.
        LivenessTimer timer;
        auto* client = new ControlPlaneClient(&timer);
        auto* fake = new FakeNetworkAccessManager;
        fake->body = sessionBody();
        client->setNetworkAccessManager(fake);
        timer.setControlPlane(client);
        timer.setReportedState(QStringLiteral("ACTIVE")); // an engine state name, not a report

        timer.start(QString::fromLatin1(kSessionId));

        QTRY_VERIFY(!fake->postedBodies.isEmpty());
        const QJsonObject payload = lastPostedObject(*fake);
        QVERIFY(!payload.contains(QStringLiteral("state")));
    }

    // --- D-11/3.1.0: SeatHub's own stage, from session begin -------------------------------

    void start_reportsPreparingRigWithNoStateKeyYet()
    {
        LivenessTimer timer;
        auto* client = new ControlPlaneClient(&timer);
        auto* fake = new FakeNetworkAccessManager;
        fake->body = sessionBody();
        client->setNetworkAccessManager(fake);
        timer.setControlPlane(client);

        timer.start(QString::fromLatin1(kSessionId));

        QTRY_VERIFY(!fake->postedBodies.isEmpty());
        const QJsonObject payload = lastPostedObject(*fake);
        QCOMPARE(payload.value(QStringLiteral("stage")).toString(), QStringLiteral("preparing_rig"));
        QVERIFY(!payload.contains(QStringLiteral("state")));
    }

    void otherStageChangesKeepTheirCadence()
    {
        LivenessTimer timer;
        auto* client = new ControlPlaneClient(&timer);
        auto* fake = new FakeNetworkAccessManager;
        fake->body = sessionBody();
        client->setNetworkAccessManager(fake);
        timer.setControlPlane(client);
        // Long enough that the scheduled tick could not possibly fire during this test's wait -
        // any post seen would have to be the immediate report this test asserts does NOT happen.
        timer.setIntervalMs(100000);

        timer.start(QString::fromLatin1(kSessionId));
        QTRY_VERIFY(!fake->postedBodies.isEmpty());
        const int callsAfterStart = fake->calls;

        timer.setStage(QStringLiteral("pairing"));
        QTest::qWait(200);
        QCOMPARE(fake->calls, callsAfterStart);
        QCOMPARE(timer.stage(), QStringLiteral("pairing"));
    }

    void noteTerminationZeroIsGraceful()
    {
        // ML_ERROR_GRACEFUL_TERMINATION (0) must still be recorded like any other code - the
        // facade's own `isReconnectEligible()` gate reads it as "not eligible", never as "no
        // code was ever set" - and it must not be treated as a report failure: the POST itself
        // succeeds (the fake answers 200 by default), so nothing here should look like a
        // liveness failure.
        LivenessTimer timer;
        auto* client = new ControlPlaneClient(&timer);
        auto* fake = new FakeNetworkAccessManager;
        fake->body = sessionBody();
        client->setNetworkAccessManager(fake);
        timer.setControlPlane(client);

        QSignalSpy failures(&timer, &LivenessTimer::livenessFailed);
        QSignalSpy warnings(&timer, &LivenessTimer::livenessWarning);

        timer.start(QString::fromLatin1(kSessionId));
        QTRY_VERIFY(!fake->postedBodies.isEmpty());

        timer.noteTermination(0);
        QTRY_COMPARE(lastPostedObject(*fake).value(QStringLiteral("stage")).toString(),
                     QStringLiteral("ending"));
        QVERIFY(lastPostedObject(*fake).contains(QStringLiteral("engine_error")));
        QCOMPARE(lastPostedObject(*fake).value(QStringLiteral("engine_error")).toInt(), 0);
        QCOMPARE(failures.count(), 0);
        QCOMPARE(warnings.count(), 0);
    }

    void setStage_ignoresAStageOutsideThe3_1_0List()
    {
        LivenessTimer timer;
        auto* client = new ControlPlaneClient(&timer);
        auto* fake = new FakeNetworkAccessManager;
        fake->body = sessionBody();
        client->setNetworkAccessManager(fake);
        timer.setControlPlane(client);
        timer.setIntervalMs(100000);

        timer.start(QString::fromLatin1(kSessionId));
        QTRY_VERIFY(!fake->postedBodies.isEmpty());
        const int callsAfterStart = fake->calls;

        timer.setStage(QStringLiteral("bogus_stage"));
        QTest::qWait(20);
        QCOMPARE(fake->calls, callsAfterStart);
        QCOMPARE(timer.stage(), QStringLiteral("preparing_rig"));
    }

    void reportFailure_withNoCode_omitsEngineErrorAndFailingPorts()
    {
        LivenessTimer timer;
        auto* client = new ControlPlaneClient(&timer);
        auto* fake = new FakeNetworkAccessManager;
        fake->body = sessionBody();
        client->setNetworkAccessManager(fake);
        timer.setControlPlane(client);

        timer.start(QString::fromLatin1(kSessionId));
        QTRY_VERIFY(!fake->postedBodies.isEmpty());
        const int callsBefore = fake->calls;

        timer.reportFailure(QStringLiteral("pairing"));
        QTRY_VERIFY(fake->calls > callsBefore);
        const QJsonObject payload = lastPostedObject(*fake);
        QCOMPARE(payload.value(QStringLiteral("stage")).toString(), QStringLiteral("failed"));
        QCOMPARE(payload.value(QStringLiteral("engine_stage")).toString(), QStringLiteral("pairing"));
        QVERIFY(!payload.contains(QStringLiteral("engine_error")));
        QVERIFY(!payload.contains(QStringLiteral("failing_ports")));
    }

    void reportFailure_withACode_includesEngineErrorAndFailingPorts()
    {
        LivenessTimer timer;
        auto* client = new ControlPlaneClient(&timer);
        auto* fake = new FakeNetworkAccessManager;
        fake->body = sessionBody();
        client->setNetworkAccessManager(fake);
        timer.setControlPlane(client);

        timer.start(QString::fromLatin1(kSessionId));
        QTRY_VERIFY(!fake->postedBodies.isEmpty());
        const int callsBefore = fake->calls;

        timer.reportFailure(QStringLiteral("RTSP handshake"), 10060, QStringLiteral("48010"));
        QTRY_VERIFY(fake->calls > callsBefore);
        const QJsonObject payload = lastPostedObject(*fake);
        QCOMPARE(payload.value(QStringLiteral("stage")).toString(), QStringLiteral("failed"));
        QCOMPARE(payload.value(QStringLiteral("engine_stage")).toString(),
                 QStringLiteral("RTSP handshake"));
        QCOMPARE(payload.value(QStringLiteral("engine_error")).toInt(), 10060);
        QCOMPARE(payload.value(QStringLiteral("failing_ports")).toString(), QStringLiteral("48010"));
        // ADR-0104: no port test was relayed for this failure, so the key is absent.
        QVERIFY(!payload.contains(QStringLiteral("port_test")));
    }

    void reportFailure_withAPortTest_sendsPortTestBesideFailingPorts()
    {
        LivenessTimer timer;
        auto* client = new ControlPlaneClient(&timer);
        auto* fake = new FakeNetworkAccessManager;
        fake->body = sessionBody();
        client->setNetworkAccessManager(fake);
        timer.setControlPlane(client);

        timer.start(QString::fromLatin1(kSessionId));
        QTRY_VERIFY(!fake->postedBodies.isEmpty());
        int callsBefore = fake->calls;

        PortTestResult failed;
        failed.outcome = PortTestResult::Outcome::Failed;
        failed.failedMask = 0x10;
        timer.reportFailure(QStringLiteral("RTSP handshake"), 10060, QStringLiteral("48010"),
                            portTestJson(failed));
        QTRY_VERIFY(fake->calls > callsBefore);
        QJsonObject payload = lastPostedObject(*fake);
        QCOMPARE(payload.value(QStringLiteral("failing_ports")).toString(), QStringLiteral("48010"));
        QCOMPARE(payload.value(QStringLiteral("port_test")).toObject(), portTestJson(failed));
        QCOMPARE(payload.value(QStringLiteral("port_test")).toObject()
                     .value(QStringLiteral("outcome")).toString(),
                 QStringLiteral("failed"));
        QCOMPARE(payload.value(QStringLiteral("port_test")).toObject()
                     .value(QStringLiteral("failed_mask")).toInt(),
                 0x10);

        // A clean test carries no mask; a not-run test (empty object) omits the key entirely.
        callsBefore = fake->calls;
        PortTestResult clean;
        clean.outcome = PortTestResult::Outcome::Clean;
        timer.reportFailure(QStringLiteral("RTSP handshake"), 10060, QStringLiteral("48010"),
                            portTestJson(clean));
        QTRY_VERIFY(fake->calls > callsBefore);
        payload = lastPostedObject(*fake);
        QJsonObject expectedClean;
        expectedClean.insert(QStringLiteral("outcome"), QStringLiteral("clean"));
        QCOMPARE(payload.value(QStringLiteral("port_test")).toObject(), expectedClean);

        callsBefore = fake->calls;
        timer.reportFailure(QStringLiteral("RTSP handshake"), 10060, QStringLiteral("48010"),
                            portTestJson(PortTestResult()));
        QTRY_VERIFY(fake->calls > callsBefore);
        QVERIFY(!lastPostedObject(*fake).contains(QStringLiteral("port_test")));
    }

    void noteTermination_carriesThePortTestSetBeforeIt()
    {
        LivenessTimer timer;
        auto* client = new ControlPlaneClient(&timer);
        auto* fake = new FakeNetworkAccessManager;
        fake->body = sessionBody();
        client->setNetworkAccessManager(fake);
        timer.setControlPlane(client);

        timer.start(QString::fromLatin1(kSessionId));
        QTRY_VERIFY(!fake->postedBodies.isEmpty());
        const int callsBefore = fake->calls;

        PortTestResult inconclusive;
        inconclusive.outcome = PortTestResult::Outcome::Inconclusive;
        timer.setPortTest(portTestJson(inconclusive));
        timer.noteTermination(-100);
        QTRY_VERIFY(fake->calls > callsBefore);
        const QJsonObject payload = lastPostedObject(*fake);
        QCOMPARE(payload.value(QStringLiteral("engine_error")).toInt(), -100);
        QJsonObject expectedInconclusive;
        expectedInconclusive.insert(QStringLiteral("outcome"), QStringLiteral("inconclusive"));
        QCOMPARE(payload.value(QStringLiteral("port_test")).toObject(), expectedInconclusive);
    }

    void noteTermination_reportsAtOnceAndAQueuedStopDoesNotSuppressIt()
    {
        LivenessTimer timer;
        auto* client = new ControlPlaneClient(&timer);
        auto* fake = new FakeNetworkAccessManager;
        fake->body = sessionBody();
        client->setNetworkAccessManager(fake);
        timer.setControlPlane(client);

        timer.start(QString::fromLatin1(kSessionId));
        QTRY_VERIFY(!fake->postedBodies.isEmpty());
        const int callsBefore = fake->calls;

        timer.noteTermination(-100);
        timer.stop(); // queued right after: must not suppress the termination post
        QTRY_VERIFY(fake->calls > callsBefore);
        const QJsonObject payload = lastPostedObject(*fake);
        QCOMPARE(payload.value(QStringLiteral("stage")).toString(), QStringLiteral("ending"));
        QCOMPARE(payload.value(QStringLiteral("engine_error")).toInt(), -100);
    }

    void noteTermination_zeroIsARealCodeNotAnAbsentOne()
    {
        // ML_ERROR_GRACEFUL_TERMINATION is 0. It must still appear in the payload, not be treated
        // as "no code was ever set".
        LivenessTimer timer;
        auto* client = new ControlPlaneClient(&timer);
        auto* fake = new FakeNetworkAccessManager;
        fake->body = sessionBody();
        client->setNetworkAccessManager(fake);
        timer.setControlPlane(client);

        timer.start(QString::fromLatin1(kSessionId));
        QTRY_VERIFY(!fake->postedBodies.isEmpty());
        const int callsBefore = fake->calls;

        timer.noteTermination(0);
        QTRY_VERIFY(fake->calls > callsBefore);
        const QJsonObject payload = lastPostedObject(*fake);
        QVERIFY(payload.contains(QStringLiteral("engine_error")));
        QCOMPARE(payload.value(QStringLiteral("engine_error")).toInt(), 0);
    }

    // --- 261228-gny: the reconnect wait's liveness stage and its clear on return -------------

    void reconnectStage_isOneOfTheSeatHubStages()
    {
        // Stage values outside kSeatHubStages are dropped silently. reconnecting must be one of
        // them, or the server never sees the report that starts its disconnect grace.
        LivenessTimer timer;
        timer.setStage(QStringLiteral("reconnecting"));
        QCOMPARE(timer.stage(), QStringLiteral("reconnecting"));
    }

    void noteReconnecting_reportsStageReconnectingAtOnce()
    {
        LivenessTimer timer;
        auto* client = new ControlPlaneClient(&timer);
        auto* fake = new FakeNetworkAccessManager;
        fake->body = sessionBody();
        client->setNetworkAccessManager(fake);
        timer.setControlPlane(client);

        timer.start(QString::fromLatin1(kSessionId));
        QTRY_VERIFY(!fake->postedBodies.isEmpty());
        timer.setReportedState(QStringLiteral("streaming"));
        timer.setStage(QStringLiteral("streaming"));
        const int callsBefore = fake->calls;

        timer.noteReconnecting();
        QTRY_VERIFY(fake->calls > callsBefore);
        const QJsonObject payload = lastPostedObject(*fake);
        QCOMPARE(payload.value(QStringLiteral("stage")).toString(), QStringLiteral("reconnecting"));
        QCOMPARE(timer.stage(), QStringLiteral("reconnecting"));
        QCOMPARE(timer.reportedState(), QStringLiteral("reconnecting"));
    }

    void noteReconnected_clearsTheDropsEngineErrorFromTheNextReport()
    {
        // Pin (ADR-0096): after a successful return the next liveness report carries no engine
        // error, failing ports or port test left over from the drop, so the rental does not later
        // read "connection lost".
        LivenessTimer timer;
        auto* client = new ControlPlaneClient(&timer);
        auto* fake = new FakeNetworkAccessManager;
        fake->body = sessionBody();
        client->setNetworkAccessManager(fake);
        timer.setControlPlane(client);

        timer.start(QString::fromLatin1(kSessionId));
        QTRY_VERIFY(!fake->postedBodies.isEmpty());
        timer.setReportedState(QStringLiteral("streaming"));
        timer.setStage(QStringLiteral("streaming"));

        PortTestResult inconclusive;
        inconclusive.outcome = PortTestResult::Outcome::Inconclusive;
        timer.setFailingPorts(QStringLiteral("47989"));
        timer.setPortTest(portTestJson(inconclusive));
        timer.noteTermination(-1);
        timer.noteReconnecting();
        QTRY_VERIFY(lastPostedObject(*fake).value(QStringLiteral("stage")).toString()
                    == QStringLiteral("reconnecting"));

        const int callsBefore = fake->calls;
        timer.noteReconnected();
        QTRY_VERIFY(fake->calls > callsBefore);
        const QJsonObject payload = lastPostedObject(*fake);
        QCOMPARE(payload.value(QStringLiteral("stage")).toString(), QStringLiteral("streaming"));
        QVERIFY2(!payload.contains(QStringLiteral("engine_error")),
                 "a drop's engine_error must not ride the report after the return");
        QVERIFY2(!payload.contains(QStringLiteral("failing_ports")),
                 "a drop's failing_ports must not ride the report after the return");
        QVERIFY2(!payload.contains(QStringLiteral("port_test")),
                 "a drop's port_test must not ride the report after the return");
        QVERIFY(!timer.hasEngineError());
        QCOMPARE(timer.engineError(), 0);
        QCOMPARE(timer.stage(), QStringLiteral("streaming"));
        QCOMPARE(timer.reportedState(), QStringLiteral("streaming"));
    }

    void stop_endsReporting()
    {
        LivenessTimer timer;
        auto* client = new ControlPlaneClient(&timer);
        auto* fake = new FakeNetworkAccessManager;
        fake->body = sessionBody();
        client->setNetworkAccessManager(fake);
        timer.setControlPlane(client);

        timer.start(QString::fromLatin1(kSessionId));
        QTRY_VERIFY(fake->calls > 0);
        timer.stop();

        QVERIFY(!timer.isRunning());
        const int callsAtStop = fake->calls;
        QTest::qWait(20);
        QCOMPARE(fake->calls, callsAtStop);
    }

    // --- the answer to a report carries the session ------------------------------------------

    void aGoodAnswerIsHandedOn()
    {
        LivenessTimer timer;
        auto* client = new ControlPlaneClient(&timer);
        auto* fake = new FakeNetworkAccessManager;
        fake->body = sessionBody();
        client->setNetworkAccessManager(fake);
        timer.setControlPlane(client);
        timer.setIntervalMs(100000);
        QSignalSpy reported(&timer, &LivenessTimer::livenessReported);
        QSignalSpy answered(&timer, &LivenessTimer::sessionAnswered);

        timer.start(QString::fromLatin1(kSessionId));

        QTRY_COMPARE(reported.count(), 1);
        QCOMPARE(answered.count(), 1);
        const SessionInfo session = qvariant_cast<SessionInfo>(answered.at(0).at(0));
        QCOMPARE(session.id, QString::fromLatin1(kSessionId));
        QCOMPARE(session.state, QStringLiteral("ACTIVE"));
        QCOMPARE(session.authorizedThrough, QStringLiteral("2026-09-19T02:00:00Z"));
    }

    void anErrorOrUnreadableAnswerIsNotHandedOn_data()
    {
        QTest::addColumn<int>("status");
        QTest::addColumn<QByteArray>("body");
        // The error rows carry a whole session, so only their status can keep it back.
        QTest::newRow("404") << 404 << sessionBody();
        QTest::newRow("500") << 500 << sessionBody();
        QTest::newRow("no connection") << 0 << QByteArray();
        QTest::newRow("200 with broken JSON") << 200 << QByteArrayLiteral("{\"id\":\"aaaa");
        QTest::newRow("200 that is not a session") << 200 << QByteArrayLiteral("{\"state\":\"FAILED\"}");
    }

    void anErrorOrUnreadableAnswerIsNotHandedOn()
    {
        QFETCH(int, status);
        QFETCH(QByteArray, body);
        LivenessTimer timer;
        auto* client = new ControlPlaneClient(&timer);
        auto* fake = new FakeNetworkAccessManager;
        fake->status = status;
        fake->body = body;
        client->setNetworkAccessManager(fake);
        timer.setControlPlane(client);
        timer.setIntervalMs(100000);
        QSignalSpy reported(&timer, &LivenessTimer::livenessReported);
        QSignalSpy failed(&timer, &LivenessTimer::livenessFailed);
        QSignalSpy answered(&timer, &LivenessTimer::sessionAnswered);

        timer.start(QString::fromLatin1(kSessionId));

        QTRY_COMPARE(reported.count() + failed.count(), 1);
        QCOMPARE(answered.count(), 0);
    }

    // --- D-33: a failed report is never a session end ---------------------------------------

    void failureBeforeTheGraceWindow_isNotAWarningYet()
    {
        LivenessTimer timer;
        auto* client = new ControlPlaneClient(&timer);
        auto* fake = new FakeNetworkAccessManager;
        fake->status = 0; // transport failure
        client->setNetworkAccessManager(fake);
        timer.setControlPlane(client);
        timer.setIntervalMs(10);
        timer.setGraceMs(30);

        QSignalSpy warnings(&timer, &LivenessTimer::livenessWarning);
        QSignalSpy failures(&timer, &LivenessTimer::livenessFailed);

        timer.start(QString::fromLatin1(kSessionId));
        QVERIFY(timer.isRunning());
        timer.tick();
        QTRY_COMPARE(failures.count(), 2);
        QCOMPARE(timer.consecutiveFailures(), 2);
        // Two failures at 10 ms each is 20 ms - inside the 30 ms window.
        QCOMPARE(warnings.count(), 0);
    }

    void graceWindowElapsed_raisesANonFatalWarningAndKeepsRetrying()
    {
        LivenessTimer timer;
        auto* client = new ControlPlaneClient(&timer);
        auto* fake = new FakeNetworkAccessManager;
        fake->status = 0;
        client->setNetworkAccessManager(fake);
        timer.setControlPlane(client);
        timer.setIntervalMs(10);
        timer.setGraceMs(30);

        QSignalSpy warnings(&timer, &LivenessTimer::livenessWarning);
        QSignalSpy failures(&timer, &LivenessTimer::livenessFailed);

        timer.start(QString::fromLatin1(kSessionId));
        QVERIFY(timer.isRunning());
        timer.tick(); // 1
        QTRY_COMPARE(failures.count(), 2);
        timer.tick(); // 2 - 20 ms
        timer.tick(); // 3 - 30 ms: the window has elapsed
        QTRY_COMPARE(warnings.count(), 1);

        // THE assertion for D-33: the timer did not stop, and no session-ending error exists to
        // be raised. The stream is untouched.
        QVERIFY2(timer.isRunning(), "a liveness failure must never stop the timer");
        QVERIFY(timer.warnedSinceLastSuccess());

        // It warns once, not once per tick.
        timer.tick();
        timer.tick();
        QTRY_VERIFY(failures.count() >= 5);
        QCOMPARE(warnings.count(), 1);
    }

    void aSuccessfulReport_clearsTheWarningState()
    {
        LivenessTimer timer;
        auto* client = new ControlPlaneClient(&timer);
        auto* fake = new FakeNetworkAccessManager;
        fake->status = 0;
        client->setNetworkAccessManager(fake);
        timer.setControlPlane(client);
        timer.setIntervalMs(10);
        timer.setGraceMs(30);

        QSignalSpy warnings(&timer, &LivenessTimer::livenessWarning);
        QSignalSpy reported(&timer, &LivenessTimer::livenessReported);

        timer.start(QString::fromLatin1(kSessionId));
        QVERIFY(timer.isRunning());
        timer.tick();
        QTRY_COMPARE(timer.consecutiveFailures(), 2);
        timer.tick();
        QTRY_COMPARE(warnings.count(), 1);

        // The control plane comes back.
        fake->status = 200;
        fake->body = sessionBody();
        timer.tick();
        QTRY_COMPARE(reported.count(), 1);
        QCOMPARE(timer.consecutiveFailures(), 0);
        QVERIFY(!timer.warnedSinceLastSuccess());

        // And the next outage warns again rather than being suppressed by the earlier one.
        fake->status = 0;
        timer.tick();
        QTRY_COMPARE(timer.consecutiveFailures(), 1);
        QTest::qWait(20);
        timer.tick();
        timer.tick();
        QTRY_VERIFY(warnings.count() >= 2);
    }

    // --- D-33: the horizon is the only locally enforced stop --------------------------------

    void msUntil_isPlainArithmetic()
    {
        const QDateTime now = QDateTime::fromString(QStringLiteral("2026-09-19T01:00:00Z"),
                                                    Qt::ISODate);
        QCOMPARE(AuthorizedThroughTimer::msUntil(
                     now, QDateTime::fromString(QStringLiteral("2026-09-19T01:00:30Z"),
                                                Qt::ISODate)),
                 30000LL);
        // A horizon already behind us is non-positive, not a wrapped-around positive. The exact
        // magnitude is deliberately not asserted: `remainingMs()` is a signed "time to horizon",
        // and `schedule()` treats anything <= 0 as "fire now" - which `anElapsedHorizon_...`
        // below proves end to end. What matters here is that it can never come back positive.
        QVERIFY(AuthorizedThroughTimer::msUntil(
                    now, QDateTime::fromString(QStringLiteral("2026-09-19T00:59:00Z"),
                                               Qt::ISODate))
                <= 0LL);
        QCOMPARE(AuthorizedThroughTimer::msUntil(now, QDateTime()), 0LL);
        QCOMPARE(AuthorizedThroughTimer::msUntil(QDateTime(), now), 0LL);
    }

    void nullHorizon_isNotAHorizon()
    {
        // `Session.authorized_through` is nullable. Null means the control plane has not named a
        // horizon, which is not a reason to invent one.
        AuthorizedThroughTimer horizon;
        QSignalSpy reached(&horizon, &AuthorizedThroughTimer::horizonReached);

        horizon.arm(QString());
        QVERIFY(!horizon.isArmed());
        horizon.arm(QStringLiteral("not a timestamp"));
        QVERIFY(!horizon.isArmed());

        QTest::qWait(10);
        QCOMPARE(reached.count(), 0);
    }

    void aFutureHorizon_armsTheTimer()
    {
        AuthorizedThroughTimer horizon;
        horizon.arm(QDateTime::currentDateTimeUtc().addSecs(600).toString(Qt::ISODate));

        QVERIFY(horizon.isArmed());
        QVERIFY(horizon.remainingMs() > 0);
        QVERIFY(!horizon.horizon().isEmpty());
    }

    void anElapsedHorizon_stopsLocallyAtOnce()
    {
        AuthorizedThroughTimer horizon;
        QSignalSpy reached(&horizon, &AuthorizedThroughTimer::horizonReached);

        horizon.arm(QDateTime::currentDateTimeUtc().addSecs(-5).toString(Qt::ISODate));
        QTRY_COMPARE(reached.count(), 1);
    }

    void aLaterHorizon_rearmsRatherThanEndingTheSession()
    {
        // The control plane extends the session by moving `authorized_through` forward. That is
        // the extension path, and it must not race the old horizon into a stop.
        AuthorizedThroughTimer horizon;
        horizon.arm(QDateTime::currentDateTimeUtc().addSecs(1).toString(Qt::ISODate));
        const qint64 first = horizon.remainingMs();

        horizon.extend(QDateTime::currentDateTimeUtc().addSecs(600).toString(Qt::ISODate));
        QVERIFY(horizon.isArmed());
        QVERIFY2(horizon.remainingMs() > first, "an extension must move the horizon forward");

        QSignalSpy reached(&horizon, &AuthorizedThroughTimer::horizonReached);
        QTest::qWait(1200);
        QCOMPARE(reached.count(), 0);
    }

    void hardStop_firesImmediatelyAndDisarms()
    {
        AuthorizedThroughTimer horizon;
        horizon.arm(QDateTime::currentDateTimeUtc().addSecs(600).toString(Qt::ISODate));
        QSignalSpy reached(&horizon, &AuthorizedThroughTimer::horizonReached);

        horizon.hardStop();
        QCOMPARE(reached.count(), 1);
        QVERIFY(!horizon.isArmed());
    }

    void disarm_isIdempotent()
    {
        AuthorizedThroughTimer horizon;
        horizon.disarm();
        QVERIFY(!horizon.isArmed());
        horizon.arm(QDateTime::currentDateTimeUtc().addSecs(600).toString(Qt::ISODate));
        horizon.disarm();
        QVERIFY(!horizon.isArmed());
        horizon.disarm();
        QVERIFY(!horizon.isArmed());
    }
};

QTEST_MAIN(TstLiveness)

#include "tst_liveness.moc"
