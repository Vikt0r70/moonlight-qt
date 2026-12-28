// The reconnect decision (which finished streams RentaPC may try to get back) and the one-try
// state (one new stream per try, late answers dropped).

#include <QtTest>

#include "seathub/stream_reconnect.h"

using seathub::LostStreamFacts;
using seathub::StreamReconnect;

namespace {

/// A stream that showed a picture and lost its connection, with nothing ending the rental.
LostStreamFacts lostStream()
{
    LostStreamFacts facts;
    facts.pictureShown = true;
    facts.terminationCode = -1;
    return facts;
}

} // namespace

class StreamReconnectTest : public QObject
{
    Q_OBJECT

private slots:
    void lostConnectionCodes_data()
    {
        QTest::addColumn<int>("code");
        QTest::addColumn<bool>("lost");

        QTest::newRow("generic -1") << -1 << true;
        QTest::newRow("first socket error") << 10000 << true;
        QTest::newRow("connection reset") << 10054 << true;
        QTest::newRow("timed out") << 10060 << true;
        QTest::newRow("last socket error") << 11999 << true;
        QTest::newRow("below the socket errors") << 9999 << false;
        QTest::newRow("above the socket errors") << 12000 << false;
        QTest::newRow("graceful") << 0 << false;
        QTest::newRow("no video traffic") << -100 << false;
        QTest::newRow("no video frame") << -101 << false;
        QTest::newRow("early termination") << -102 << false;
        QTest::newRow("protected content") << -103 << false;
        QTest::newRow("frame conversion") << -104 << false;
        QTest::newRow("no line at all") << seathub::kNoEngineTerminationCode << false;
    }

    void lostConnectionCodes()
    {
        QFETCH(int, code);
        QFETCH(bool, lost);

        QCOMPARE(seathub::isLostConnectionCode(code), lost);
    }

    void onlyALostStreamThatNothingEndedIsReconnected_data()
    {
        QTest::addColumn<int>("change");
        QTest::addColumn<bool>("reconnect");

        QTest::newRow("lost stream") << 0 << true;
        QTest::newRow("no picture") << 1 << false;
        QTest::newRow("moonlight's own ending") << 2 << false;
        QTest::newRow("quit logged before the code") << 3 << false;
        QTest::newRow("an ending was marked") << 4 << false;
        QTest::newRow("the End is already claimed") << 5 << false;
        QTest::newRow("the End question was open") << 6 << false;
        QTest::newRow("the session is over") << 7 << false;
    }

    void onlyALostStreamThatNothingEndedIsReconnected()
    {
        QFETCH(int, change);
        QFETCH(bool, reconnect);

        LostStreamFacts facts = lostStream();
        switch (change) {
        case 1: facts.pictureShown = false; break;
        case 2: facts.terminationCode = -101; break;
        case 3: facts.quitBeforeCode = true; break;
        case 4: facts.endMarked = true; break;
        case 5: facts.endClaimed = true; break;
        case 6: facts.questionOpen = true; break;
        case 7: facts.sessionOver = true; break;
        default: break;
        }

        QCOMPARE(seathub::shouldReconnect(facts), reconnect);
    }

    void aTryStartsOneStreamOnly()
    {
        StreamReconnect reconnect;
        QCOMPARE(reconnect.state(), StreamReconnect::State::Idle);

        const quint64 id = reconnect.begin();
        QCOMPARE(reconnect.state(), StreamReconnect::State::Waiting);
        QVERIFY(reconnect.current(id));

        QVERIFY(reconnect.claimStart(id));
        QCOMPARE(reconnect.state(), StreamReconnect::State::Starting);
        QVERIFY2(!reconnect.claimStart(id), "a second start for one try");
    }

    void anAnswerFromAnEndedTryIsDropped()
    {
        StreamReconnect reconnect;
        const quint64 first = reconnect.begin();
        reconnect.finish();

        QCOMPARE(reconnect.state(), StreamReconnect::State::Idle);
        QVERIFY(!reconnect.current(first));
        QVERIFY(!reconnect.claimStart(first));

        const quint64 second = reconnect.begin();
        QVERIFY(second != first);
        QVERIFY2(!reconnect.claimStart(first), "the earlier try's answer started a stream");
        QVERIFY(reconnect.claimStart(second));
    }
};

QTEST_GUILESS_MAIN(StreamReconnectTest)
#include "tst_stream_reconnect.moc"
