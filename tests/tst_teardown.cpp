/*****************************************************************************
 * SeatHub fork - unit tests for teardown (Plan 03-03 Task 2, STREAM-10).
 *
 * Two properties are worth more than a live server here, and both are assertable:
 *
 *   1. The order. Disable, then remove, then verify - never removal first, because removing the
 *      record does not stop a live stream (Pitfall 5). The controller encodes the order as a
 *      stage enum it advances through, so the property is enforced rather than commented.
 *   2. Teardown does not sign the customer out. STREAM-10 ends with "the client keeps no stored
 *      rig, address or pairing of its own", which holds because the client stores none of the
 *      three; the one thing the DPAPI store does hold is the sign-in credential, and CUST-08 (a
 *      customer who plays once is still signed in at the next launch) makes teardown leave it
 *      alone. The test stores a real token, runs teardown, and checks it is intact. (Until Phase 5
 *      plan 02 this case asserted the opposite - teardown deleted the credential - which signed
 *      every customer out after their first session.)
 *****************************************************************************/

#include <QtTest>
#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QScopedPointer>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

#include "seathub/end_outbox.h"
#include "seathub/teardown_controller.h"
#include "seathub/teardown_guard.h"
#include "seathub/token_store.h"

namespace {

const char* kSessionId = "aaaabbbb-cccc-dddd-eeee-ffff00001111";
const char* kClientUuid = "9f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e";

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
    QList<int> statuses;
    QList<QByteArray> bodies;
    QStringList paths;
    /// The outgoing body of every request, in order - what `theEndBodyCarriesTheReport()` reads to
    /// prove the exact wire shape `ControlPlaneClient::sendOnOwningThread()` posted.
    QList<QByteArray> requestBodies;
    int calls = 0;

protected:
    QNetworkReply* createRequest(Operation, const QNetworkRequest& request,
                                 QIODevice* outgoing) override
    {
        const int index = qMax(0, qMin(calls, statuses.size() - 1));
        const int status = statuses.isEmpty() ? 200 : statuses.at(index);
        const QByteArray body = bodies.isEmpty() ? QByteArray() : bodies.at(index);
        paths.append(request.url().path());
        requestBodies.append(outgoing ? outgoing->peek(outgoing->size()) : QByteArray());
        ++calls;
        return new FakeReply(status, body, this);
    }
};

QByteArray sessionBody(const QString& state)
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), QLatin1String(kSessionId));
    object.insert(QStringLiteral("state"), state);
    object.insert(QStringLiteral("quality_profile"), QStringLiteral("1080p60"));
    object.insert(QStringLiteral("minutes_billed"), 7);
    object.insert(QStringLiteral("reconnect_count"), 0);
    object.insert(QStringLiteral("requested_at"), QStringLiteral("2026-09-19T00:00:00Z"));
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QByteArray refusedBody(const QString& error, const QString& reference)
{
    QJsonObject object;
    object.insert(QStringLiteral("status_code"), 200);
    object.insert(QStringLiteral("status"), false);
    object.insert(QStringLiteral("error"), error);
    object.insert(QStringLiteral("reference"), reference);
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

// The same session body for any session id, so a reply can be told to belong to one session.
QByteArray sessionBodyFor(const QString& id, const QString& state)
{
    QJsonObject object = QJsonDocument::fromJson(sessionBody(state)).object();
    object.insert(QStringLiteral("id"), id);
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

// A reply that stays open until the test answers it, so a late reply can be made to arrive after a
// newer teardown has begun - the order a real network produces and a canned one cannot.
class HeldReply : public QNetworkReply
{
    Q_OBJECT

public:
    explicit HeldReply(QObject* parent)
        : QNetworkReply(parent)
    {
        open(QIODevice::ReadOnly);
    }

    void answer(int httpStatus, const QByteArray& body)
    {
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, QVariant(httpStatus));
        m_buffer.setData(body);
        m_buffer.open(QIODevice::ReadOnly);
        setFinished(true);
        emit finished();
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

class HeldNetworkAccessManager : public QNetworkAccessManager
{
    Q_OBJECT

public:
    QStringList paths;
    QList<HeldReply*> replies;

protected:
    QNetworkReply* createRequest(Operation, const QNetworkRequest& request, QIODevice*) override
    {
        auto* reply = new HeldReply(this);
        paths.append(request.url().path());
        replies.append(reply);
        return reply;
    }
};

} // namespace

class TstTeardown : public QObject
{
    Q_OBJECT

private:
    QScopedPointer<QTemporaryDir> m_dir;

private slots:
    void initTestCase()
    {
        qRegisterMetaType<SeatHubFailure>("SeatHubFailure");
        qRegisterMetaType<TeardownStage>("TeardownStage");
    }

    void init()
    {
        m_dir.reset(new QTemporaryDir);
        QVERIFY(m_dir->isValid());
    }

    void cleanup()
    {
        m_dir.reset();
    }

    // 04-26 T2 / ADR-0187 AD-1: the strict Cancel journal lives under `cancel/<account>/`, so the
    // 0.1.43 drain - which scans the root for `*.json` - never mistakes a Cancel for an End. The
    // root scan stays non-recursive and unchanged, and a legacy End beside it still drains.
    void aCancelJournalLivesInItsOwnSubdirectoryAndTheRootDrainIgnoresIt()
    {
        EndOutbox outbox(m_dir->path());
        const QString account = QStringLiteral("acct-cancel");
        const QString session = QStringLiteral("s-cancel");
        const QString legacy = QStringLiteral("s-legacy");

        QVERIFY(outbox.putCancel(session, account));
        const QString path = QDir(m_dir->path())
                                 .filePath(QStringLiteral("cancel/acct-cancel/s-cancel.json"));
        QVERIFY2(QFile::exists(path), qPrintable(path));
        QVERIFY(outbox.hasQueuedCancel(session, account));

        // The 0.1.43 root reader (`*.json`, non-recursive) sees nothing of it.
        QVERIFY(outbox.entriesForAccount(account).isEmpty());
        QCOMPARE(outbox.cancelEntriesForAccount(account).size(), 1);
        QCOMPARE(outbox.cancelEntriesForAccount(account).first().sessionId, session);

        // A legacy End written beside it still drains, and is the only entry the root read finds.
        QVERIFY(outbox.put(legacy, account, false, EndReport()));
        const QList<EndOutbox::Entry> legacyEntries = outbox.entriesForAccount(account);
        QCOMPARE(legacyEntries.size(), 1);
        QCOMPARE(legacyEntries.first().sessionId, legacy);

        // Another account's Cancel is not this account's to send.
        QVERIFY(outbox.cancelEntriesForAccount(QStringLiteral("acct-other")).isEmpty());

        outbox.removeCancel(session, account);
        QVERIFY(!QFile::exists(path));
        QVERIFY(!outbox.hasQueuedCancel(session, account));
        QVERIFY(outbox.hasQueued(legacy));
    }

    // --- the order is the safety property --------------------------------------------------

    // Contract 3.60.2: new guarded records live in `<session>.protected`, so the old client's root
    // `*.json` reader enumerates zero of them. The new reader sees one intent, prefers the guarded
    // form, and reads an old explicit Stop/Hold as protected while a failure report stays legacy.
    void theOutboxUpgradeKeepsOldReadersBlindAndPrefersTheGuardedRecord()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        EndOutbox outbox(dir.path());
        const QString account = QStringLiteral("acct-upgrade");
        const QString session = QStringLiteral("s-guarded");

        EndReport stop;
        stop.hasHold = true;
        stop.hold = false;
        QVERIFY(outbox.put(session, account, false, stop, EndDelivery::Protected));

        // The old reader: the root, non-recursive, `*.json` only.
        const QStringList legacyNames = QDir(dir.path()).entryList(
            {QStringLiteral("*.json")}, QDir::Files, QDir::Name);
        QVERIFY2(legacyNames.isEmpty(), "an old reader must enumerate zero guarded records");
        QVERIFY(outbox.hasQueued(session));
        QList<EndOutbox::Entry> entries = outbox.entriesForAccount(account);
        QCOMPARE(entries.size(), 1);
        QVERIFY(entries.first().delivery == EndDelivery::Protected);

        // An old explicit Stop/Hold (legacy `.json`, no mode, no active marker) is replayed as
        // protected, never as a charge-capable `/end`.
        QVERIFY(outbox.put(session, account, false, stop, EndDelivery::Legacy));
        entries = outbox.entriesForAccount(account);
        QCOMPARE(entries.size(), 1);
        QVERIFY(entries.first().delivery == EndDelivery::Protected);

        // A fresh active answer wins over the ambiguous sibling, and is one intent.
        EndReport active = stop;
        active.activeTerms = true;
        QVERIFY(outbox.put(session, account, false, active, EndDelivery::Active));
        entries = outbox.entriesForAccount(account);
        QCOMPARE(entries.size(), 1);
        QVERIFY(entries.first().delivery == EndDelivery::Active);
        QVERIFY(entries.first().report.activeTerms);
        QCOMPARE(entries.first().supersededPaths.size(), 1);

        // Acceptance retires both forms for that intent.
        outbox.removeEntry(entries.first());
        QVERIFY(!outbox.hasQueued(session));
        QVERIFY(!QFile::exists(QDir(dir.path()).filePath(session + QStringLiteral(".json"))));
        QVERIFY(!QFile::exists(QDir(dir.path()).filePath(session + QStringLiteral(".protected"))));
    }

    void activeOutboxTermsRequireTheGuardedWriterShape_data()
    {
        QTest::addColumn<QString>("suffix");
        QTest::addColumn<QString>("mode");
        QTest::newRow("protected-mode") << QStringLiteral(".protected") << QStringLiteral("protected");
        QTest::newRow("root-json") << QStringLiteral(".json") << QStringLiteral("active");
    }

    void activeOutboxTermsRequireTheGuardedWriterShape()
    {
        QFETCH(QString, suffix);
        QFETCH(QString, mode);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString account = QStringLiteral("acct-upgrade");
        const QString session = QStringLiteral("s-guarded");
        QFile file(QDir(dir.path()).filePath(session + suffix));
        QVERIFY(file.open(QIODevice::WriteOnly));
        const QByteArray bytes = QJsonDocument(QJsonObject{
            {QStringLiteral("account_id"), account},
            {QStringLiteral("session_id"), session},
            {QStringLiteral("delivery"), mode},
            {QStringLiteral("active_end_confirmed"), true},
            {QStringLiteral("report"), QJsonObject{{QStringLiteral("hold"), true}}},
        }).toJson(QJsonDocument::Compact);
        QCOMPARE(file.write(bytes), bytes.size());
        file.close();

        const auto entries = EndOutbox(dir.path()).entriesForAccount(account);
        QCOMPARE(entries.size(), 1);
        QCOMPARE(static_cast<int>(entries.first().delivery), static_cast<int>(EndDelivery::Protected));
        QVERIFY(!entries.first().report.activeTerms);
    }

    // ADR-0203 / Slice 3: an unmarked historical root `.json` is classified by its Hold answer
    // (`hasHold`), never by `failed`. A no-choice End (failure or not) stays Legacy; an explicit
    // Stop or Hold stays guarded regardless of `failed`, and never gains active terms.
    void unmarkedHistoricalRecordsClassifyByHoldNotFailure()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        EndOutbox outbox(dir.path());
        const QString account = QStringLiteral("acct-hist");

        const auto entryFor = [&](const QString& id) {
            for (const EndOutbox::Entry& entry : outbox.entriesForAccount(account)) {
                if (entry.sessionId == id) {
                    return entry;
                }
            }
            return EndOutbox::Entry();
        };

        // New no-choice Legacy (failed false and true) reloads on `/end`.
        QVERIFY(outbox.put(QStringLiteral("s-legacy-ok"), account, false, EndReport(),
                           EndDelivery::Legacy));
        QVERIFY(outbox.put(QStringLiteral("s-legacy-failed"), account, true, EndReport(),
                           EndDelivery::Legacy));
        QVERIFY(entryFor(QStringLiteral("s-legacy-ok")).delivery == EndDelivery::Legacy);
        QVERIFY(entryFor(QStringLiteral("s-legacy-failed")).delivery == EndDelivery::Legacy);

        // Historical unmarked records: the `hold` key's presence, not `failed`, decides the route.
        const auto seed = [&](const QString& id, bool failed, const QJsonValue& hold) {
            QJsonObject report;
            if (!hold.isNull()) {
                report.insert(QStringLiteral("hold"), hold);
            }
            QJsonObject object;
            object.insert(QStringLiteral("account_id"), account);
            object.insert(QStringLiteral("session_id"), id);
            object.insert(QStringLiteral("failed"), failed);
            object.insert(QStringLiteral("report"), report);
            QFile file(QDir(dir.path()).filePath(id + QStringLiteral(".json")));
            if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                return false;
            }
            file.write(QJsonDocument(object).toJson(QJsonDocument::Compact));
            return true;
        };
        QVERIFY(seed(QStringLiteral("s-hold-failed"), true, QJsonValue(true)));
        QVERIFY(seed(QStringLiteral("s-stop-failed"), true, QJsonValue(false)));
        QVERIFY(seed(QStringLiteral("s-stop-ok"), false, QJsonValue(false)));
        QVERIFY(seed(QStringLiteral("s-nochoice-ok"), false, QJsonValue(QJsonValue::Null)));

        QVERIFY(entryFor(QStringLiteral("s-hold-failed")).delivery == EndDelivery::Protected);
        QVERIFY(entryFor(QStringLiteral("s-stop-failed")).delivery == EndDelivery::Protected);
        QVERIFY(entryFor(QStringLiteral("s-stop-ok")).delivery == EndDelivery::Protected);
        QVERIFY(entryFor(QStringLiteral("s-nochoice-ok")).delivery == EndDelivery::Legacy);
        QVERIFY(!entryFor(QStringLiteral("s-hold-failed")).report.activeTerms);
        QVERIFY(!entryFor(QStringLiteral("s-hold-failed")).report.holdMinimumDisclosed);
    }

    // WR-01 / Slice 3: matched siblings are removed before the winner; a failed sibling cleanup
    // retains the winner and reports failure. An absent sibling is not a failure; a replaced one is
    // never deleted.
    void removeIfMatchesRetainsTheWinnerWhenSiblingCleanupFails_data()
    {
        QTest::addColumn<QString>("blocked");
        QTest::newRow("held-sibling") << QStringLiteral("sibling");
        QTest::newRow("replaced-winner") << QStringLiteral("replaced");
#ifdef Q_OS_WIN
        QTest::newRow("unreadable-winner") << QStringLiteral("unreadable");
#endif
    }

    void removeIfMatchesRetainsTheWinnerWhenSiblingCleanupFails()
    {
        QFETCH(QString, blocked);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        EndOutbox outbox(dir.path());
        const QString account = QStringLiteral("acct-two");
        const QString session = QStringLiteral("s-two");

        EndReport stop;
        stop.hasHold = true;
        stop.hold = false;
        QVERIFY(outbox.put(session, account, false, stop, EndDelivery::Legacy));
        QVERIFY(outbox.put(session, account, false, stop, EndDelivery::Protected));

        QList<EndOutbox::Entry> entries = outbox.entriesForAccount(account);
        QCOMPARE(entries.size(), 1);
        const EndOutbox::Entry winner = entries.first();
        QVERIFY(winner.path.endsWith(QStringLiteral(".protected")));
        QCOMPARE(winner.supersededPaths.size(), 1);

        if (blocked == QStringLiteral("replaced")) {
            EndReport hold = stop;
            hold.hold = true;
            QVERIFY(outbox.put(session, account, false, hold, EndDelivery::Protected));
            QVERIFY(!outbox.removeIfMatches(winner));
            QVERIFY(QFile::exists(winner.path));
            QVERIFY2(QFile::exists(winner.supersededPaths.first()), "a replaced winner must leave its sibling alone");
            return;
        }

#ifdef Q_OS_WIN
        if (blocked == QStringLiteral("unreadable")) {
            // QFile's ordinary read handle blocks deletion but permits another reader.
            // Deny sharing here to exercise the unreadable-winner branch instead.
            const auto nativePath = QDir::toNativeSeparators(winner.path).toStdWString();
            const HANDLE held = CreateFileW(nativePath.c_str(), GENERIC_READ, 0, nullptr,
                                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            QVERIFY(held != INVALID_HANDLE_VALUE);
            QFile winnerRead(winner.path);
            const bool unreadable = !winnerRead.open(QIODevice::ReadOnly);
            winnerRead.close();
            const bool removed = outbox.removeIfMatches(winner);
            CloseHandle(held);
            QVERIFY(unreadable);
            QVERIFY2(!removed, "a present unreadable winner must report failure");
            QVERIFY(QFile::exists(winner.path));
            QVERIFY(QFile::exists(winner.supersededPaths.first()));
            return;
        }
#endif

        // Keep the sibling open: Windows refuses its deletion, so cleanup genuinely fails.
        QFile sibling(winner.supersededPaths.first());
        QVERIFY(sibling.open(QIODevice::ReadOnly));
        QVERIFY2(!outbox.removeIfMatches(winner), "a failed sibling cleanup must report failure");
        QVERIFY2(QFile::exists(winner.path), "the winner must survive a failed sibling cleanup");
        sibling.close();

        QVERIFY(outbox.removeIfMatches(winner));
        QVERIFY(!QFile::exists(winner.path));
        QVERIFY(!QFile::exists(winner.supersededPaths.first()));
    }

    // Post-code (disclosed): the writer returns the exact record it wrote, so a caller never has
    // to rescan by mode. A failed write leaves the out-parameter untouched.
    void putReturnsTheExactEntryForTheRecordItWrote()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        EndOutbox outbox(dir.path());
        const QString account = QStringLiteral("acct-exact");
        const QString session = QStringLiteral("s-exact");

        EndReport stop;
        stop.hasHold = true;
        stop.hold = false;
        EndOutbox::Entry written;
        QVERIFY(outbox.put(session, account, false, stop, EndDelivery::Protected, &written));
        QVERIFY(written.path.endsWith(QStringLiteral(".protected")));
        QCOMPARE(written.sessionId, session);
        QVERIFY(written.delivery == EndDelivery::Protected);
        QVERIFY(written.report.hasHold);
        QFile file(written.path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), written.fingerprint);

        EndOutbox::Entry untouched;
        untouched.sessionId = QStringLiteral("unchanged");
        QVERIFY(!outbox.put(QString(), account, false, stop, EndDelivery::Protected, &untouched));
        QCOMPARE(untouched.sessionId, QStringLiteral("unchanged"));
    }

    // Slice 3 calibration (Task 2): the failed-save fixture must really fail. A predecessor held
    // open by this process refuses the replacement, the writer's out-parameter stays untouched and
    // the predecessor's bytes are identical afterwards. If this ever passes, the attached
    // pre-stream test proves nothing.
    void putFailsWithoutTouchingAPredecessorHeldOpen()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        EndOutbox outbox(dir.path());
        const QString account = QStringLiteral("acct-held");
        const QString session = QStringLiteral("s-held");

        EndReport stop;
        stop.hasHold = true;
        stop.hold = false;
        QVERIFY(outbox.put(session, account, false, stop, EndDelivery::Legacy));
        const QString path = QDir(dir.path()).filePath(session + QStringLiteral(".json"));
        QByteArray bytes;
        {
            QFile seed(path);
            QVERIFY(seed.open(QIODevice::ReadOnly));
            bytes = seed.readAll();
        }

        QFile held(path);
        QVERIFY(held.open(QIODevice::ReadOnly));
        EndOutbox::Entry sentinel;
        sentinel.sessionId = QStringLiteral("unchanged");
        const bool wrote =
            outbox.put(session, account, true, EndReport(), EndDelivery::Legacy, &sentinel);
        QVERIFY2(!wrote, "a held predecessor must refuse the replacement");
        QCOMPARE(sentinel.sessionId, QStringLiteral("unchanged"));
        {
            QFile after(path);
            QVERIFY(after.open(QIODevice::ReadOnly));
            QCOMPARE(after.readAll(), bytes);
        }

        // Releasing it lets the same write succeed, so the failure was the hold and not the write.
        held.close();
        QVERIFY(outbox.put(session, account, true, EndReport(), EndDelivery::Legacy));
    }

    void stages_areOrderedDisableThenRemoveThenVerify()
    {
        // This is Pitfall 5 as an assertion. If a future edit reorders the enum, removal can be
        // reached before the disable step and this fails.
        QVERIFY(static_cast<int>(TeardownStage::Disable)
                < static_cast<int>(TeardownStage::Unpair));
        QVERIFY(static_cast<int>(TeardownStage::Unpair)
                < static_cast<int>(TeardownStage::Verify));
        QVERIFY(static_cast<int>(TeardownStage::Verify)
                < static_cast<int>(TeardownStage::Clear));
        QVERIFY(static_cast<int>(TeardownStage::Clear)
                < static_cast<int>(TeardownStage::Done));
    }

    void advanceIsStrictlyForward()
    {
        QVERIFY(TeardownController::isOrdered(TeardownStage::Idle, TeardownStage::Disable));
        QVERIFY(TeardownController::isOrdered(TeardownStage::Disable, TeardownStage::Unpair));
        QVERIFY(TeardownController::isOrdered(TeardownStage::Unpair, TeardownStage::Verify));

        // Backwards is refused - the whole point.
        QVERIFY(!TeardownController::isOrdered(TeardownStage::Unpair, TeardownStage::Disable));
        QVERIFY(!TeardownController::isOrdered(TeardownStage::Verify, TeardownStage::Unpair));
        QVERIFY(!TeardownController::isOrdered(TeardownStage::Done, TeardownStage::Disable));
        // And so is standing still.
        QVERIFY(!TeardownController::isOrdered(TeardownStage::Disable, TeardownStage::Disable));
    }

    void graceWindow_isTheFrozenThirtySeconds()
    {
        // `TEARDOWN_GRACE_SECONDS` (`docs/spec/timing.md`, D-13/D-16).
        QCOMPARE(TeardownController::kTeardownGraceMs, 30000);
    }

    // --- the happy path --------------------------------------------------------------------

    void teardown_endsTheSessionVerifiesItAndLeavesNothingBehind()
    {
        TeardownController controller;
        auto* client = new ControlPlaneClient(&controller);
        auto* fake = new FakeNetworkAccessManager;
        client->setNetworkAccessManager(fake);
        controller.setControlPlane(client);

        // The customer's stored sign-in credential. Teardown must leave it alone (CUST-08): a
        // customer who plays once is still signed in at the next launch.
        TokenStore store;
        store.setDirectory(m_dir->path());
        QVERIFY(store.storeToken(TokenStore::accessTokenName(),
                                 QStringLiteral("sb_at_SIGN-IN-MUST-SURVIVE")));
        const QString tokenPath = store.pathFor(TokenStore::accessTokenName());
        QVERIFY(QFile::exists(tokenPath));

        // POST /end, then the verification polls: still ENDING once, then terminal.
        fake->statuses = { 202, 200, 200 };
        fake->bodies = { sessionBody(QStringLiteral("ENDING")),
                         sessionBody(QStringLiteral("ENDING")),
                         sessionBody(QStringLiteral("COMPLETED")) };
        controller.setVerifyIntervalMs(1);

        QSignalSpy completed(&controller, &TeardownController::teardownCompleted);
        QSignalSpy failed(&controller, &TeardownController::teardownFailed);
        QSignalSpy stages(&controller, &TeardownController::stageEntered);

        controller.teardown(QString::fromLatin1(kSessionId), QString::fromLatin1(kClientUuid));
        QTRY_COMPARE(completed.count(), 1);
        QCOMPARE(failed.count(), 0);

        // Step 1 went out on the documented route.
        QVERIFY(!fake->paths.isEmpty());
        QCOMPARE(fake->paths.first(),
                 QString(QStringLiteral("/api/sessions/%1/end").arg(QLatin1String(kSessionId))));

        // The stages arrived in the required order and never went backwards.
        QList<int> seen;
        for (const QList<QVariant>& emission : stages) {
            seen.append(emission.at(0).toInt());
        }
        int previous = -1;
        for (int stage : seen) {
            QVERIFY2(stage > previous, "teardown stages must advance strictly forward");
            previous = stage;
        }
        QVERIFY(seen.contains(static_cast<int>(TeardownStage::Disable)));
        QVERIFY(seen.contains(static_cast<int>(TeardownStage::Unpair)));
        QVERIFY(seen.contains(static_cast<int>(TeardownStage::Verify)));
        QVERIFY(seen.contains(static_cast<int>(TeardownStage::Clear)));
        QVERIFY(seen.contains(static_cast<int>(TeardownStage::Done)));

        // On the disk: teardown removes no rig, address or pairing (this client stores none), and it
        // does not sign the customer out. The credential is exactly as it was.
        QVERIFY2(QFile::exists(tokenPath), "teardown must not remove the sign-in credential");
        QCOMPARE(store.retrieveToken(TokenStore::accessTokenName()),
                 QStringLiteral("sb_at_SIGN-IN-MUST-SURVIVE"));
        QCOMPARE(controller.stage(), TeardownStage::Done);
    }

    void teardownCompletion_carriesTheSessionsOwnEndReasonAndBilledMinutes()
    {
        // Home says why a session ended, and that comes from the terminal read teardown ends on - the
        // session itself, not a socket (CUST-15, ADR-0055).
        TeardownController controller;
        auto* client = new ControlPlaneClient(&controller);
        auto* fake = new FakeNetworkAccessManager;
        client->setNetworkAccessManager(fake);
        controller.setControlPlane(client);

        QJsonObject terminal = QJsonDocument::fromJson(sessionBody(QStringLiteral("COMPLETED"))).object();
        terminal.insert(QStringLiteral("end_reason"), QStringLiteral("BALANCE_EXHAUSTED"));
        terminal.insert(QStringLiteral("minutes_billed"), 42);

        fake->statuses = { 202, 200 };
        fake->bodies = { sessionBody(QStringLiteral("ENDING")),
                         QJsonDocument(terminal).toJson(QJsonDocument::Compact) };
        controller.setVerifyIntervalMs(1);

        QSignalSpy completed(&controller, &TeardownController::teardownCompleted);
        controller.teardown(QString::fromLatin1(kSessionId), QString::fromLatin1(kClientUuid));
        QTRY_COMPARE(completed.count(), 1);

        const SessionInfo finalSession = completed.at(0).at(0).value<SessionInfo>();
        QCOMPARE(finalSession.state, QStringLiteral("COMPLETED"));
        QCOMPARE(finalSession.endReason, QStringLiteral("BALANCE_EXHAUSTED"));
        QCOMPARE(finalSession.minutesBilled, 42);
    }

    void teardown_isIdempotentOnTheEndRequest()
    {
        // `POST /end` is documented idempotent, so a second End press is not an error.
        TeardownController controller;
        auto* client = new ControlPlaneClient(&controller);
        auto* fake = new FakeNetworkAccessManager;
        client->setNetworkAccessManager(fake);
        controller.setControlPlane(client);
        controller.setVerifyIntervalMs(1);

        fake->statuses = { 202, 200 };
        fake->bodies = { sessionBody(QStringLiteral("ENDING")),
                         sessionBody(QStringLiteral("CANCELLED")) };

        QSignalSpy completed(&controller, &TeardownController::teardownCompleted);
        controller.teardown(QString::fromLatin1(kSessionId), QString::fromLatin1(kClientUuid));
        QTRY_COMPARE(completed.count(), 1);
    }

    // --- 06.1's ADR (J-22): the failure goes up on /end, the blame and reference come back ------

    void theEndBodyCarriesTheReport()
    {
        // Straight through `ControlPlaneClient::endSession()`, not `buildEndRequest()` directly -
        // this proves the exact body a real end request posts.
        ControlPlaneClient client;
        auto* fake = new FakeNetworkAccessManager;
        client.setNetworkAccessManager(fake);
        fake->statuses = { 200 };
        fake->bodies = { sessionBody(QStringLiteral("CANCELLED")) };

        EndReport report;
        report.stage = QStringLiteral("pairing");
        report.hasEngineError = true;
        report.engineError = -102;
        report.failingPorts = QStringLiteral("UDP 47998");

        bool done = false;
        client.endSession(QString::fromLatin1(kSessionId), true, report,
                          [&done](const ControlPlaneResult&) { done = true; });
        QTRY_VERIFY(done);

        QCOMPARE(fake->calls, 1);
        const QJsonObject sent = QJsonDocument::fromJson(fake->requestBodies.first()).object();
        QCOMPARE(sent.value(QStringLiteral("failed")).toBool(), true);
        QCOMPARE(sent.value(QStringLiteral("stage")).toString(), QStringLiteral("pairing"));
        QCOMPARE(sent.value(QStringLiteral("engine_error")).toInt(), -102);
        QCOMPARE(sent.value(QStringLiteral("failing_ports")).toString(), QStringLiteral("UDP 47998"));
        // Unknown fields (`engineStage`, `errorCode`) are left out of the body entirely, not sent
        // as null or empty - the same "absence, not a placeholder" rule `SessionInfo::parse` reads.
        QVERIFY2(!sent.contains(QStringLiteral("engine_stage")), "unset engineStage must not be sent");
        QVERIFY2(!sent.contains(QStringLiteral("error_code")), "unset errorCode must not be sent");

        // `failed: false` still posts no body at all, whatever the report carries.
        const QJsonObject notFailed =
            QJsonDocument::fromJson(ControlPlaneClient::buildEndRequest(false, report)).object();
        QVERIFY2(notFailed.isEmpty(), "endSession(..., false, ...) must build no body at all");
    }

    void theTerminalReadCarriesBlameAndReference()
    {
        TeardownController controller;
        auto* client = new ControlPlaneClient(&controller);
        auto* fake = new FakeNetworkAccessManager;
        client->setNetworkAccessManager(fake);
        controller.setControlPlane(client);
        controller.setVerifyIntervalMs(1);

        QJsonObject terminal =
            QJsonDocument::fromJson(sessionBody(QStringLiteral("CANCELLED"))).object();
        terminal.insert(QStringLiteral("end_reason"), QStringLiteral("CONNECT_FAILED"));
        terminal.insert(QStringLiteral("end_blame"), QStringLiteral("rig"));
        terminal.insert(QStringLiteral("end_reference"), QStringLiteral("SH-4F7KQ2"));

        fake->statuses = { 202, 200 };
        fake->bodies = { sessionBody(QStringLiteral("ENDING")),
                         QJsonDocument(terminal).toJson(QJsonDocument::Compact) };

        QSignalSpy completed(&controller, &TeardownController::teardownCompleted);
        controller.teardown(QString::fromLatin1(kSessionId), QString::fromLatin1(kClientUuid), true);
        QTRY_COMPARE(completed.count(), 1);

        const SessionInfo finalSession = completed.at(0).at(0).value<SessionInfo>();
        QCOMPARE(finalSession.endBlame, QStringLiteral("rig"));
        QCOMPARE(finalSession.endReference, QStringLiteral("SH-4F7KQ2"));
    }

    void anOlderServersReadHasNeither()
    {
        // An older server's terminal read has neither field at all - absence, not an empty string
        // the client could mistake for a blame.
        TeardownController controller;
        auto* client = new ControlPlaneClient(&controller);
        auto* fake = new FakeNetworkAccessManager;
        client->setNetworkAccessManager(fake);
        controller.setControlPlane(client);
        controller.setVerifyIntervalMs(1);

        fake->statuses = { 202, 200 };
        fake->bodies = { sessionBody(QStringLiteral("ENDING")),
                         sessionBody(QStringLiteral("CANCELLED")) };

        QSignalSpy completed(&controller, &TeardownController::teardownCompleted);
        QSignalSpy failed(&controller, &TeardownController::teardownFailed);
        controller.teardown(QString::fromLatin1(kSessionId), QString::fromLatin1(kClientUuid));
        QTRY_COMPARE(completed.count(), 1);
        QCOMPARE(failed.count(), 0);

        const SessionInfo finalSession = completed.at(0).at(0).value<SessionInfo>();
        QVERIFY(finalSession.endBlame.isEmpty());
        QVERIFY(finalSession.endReference.isEmpty());
        QVERIFY(finalSession.graceDeadlineAt.isEmpty());
    }

    // --- failure modes ---------------------------------------------------------------------

    void sessionStuckEnding_failsWithTeardownTimeout()
    {
        TeardownController controller;
        auto* client = new ControlPlaneClient(&controller);
        auto* fake = new FakeNetworkAccessManager;
        client->setNetworkAccessManager(fake);
        controller.setControlPlane(client);
        controller.setVerifyIntervalMs(1);
        controller.setTeardownGraceMs(1);

        // The rig never finishes. `timing.md` makes this `TEARDOWN_TIMEOUT`, not a normal end.
        fake->statuses = { 202, 200 };
        fake->bodies = { sessionBody(QStringLiteral("ENDING")),
                         sessionBody(QStringLiteral("ENDING")) };

        QSignalSpy failed(&controller, &TeardownController::teardownFailed);
        QSignalSpy completed(&controller, &TeardownController::teardownCompleted);
        controller.teardown(QString::fromLatin1(kSessionId), QString::fromLatin1(kClientUuid));

        QTRY_COMPARE(failed.count(), 1);
        QCOMPARE(completed.count(), 0);

        const SeatHubFailure failure = failed.at(0).at(0).value<SeatHubFailure>();
        QCOMPARE(failure.failure, QStringLiteral("TEARDOWN_TIMEOUT"));
        // The deadline is the client's own clock, so there is no control-plane reference to show
        // (ADR-0008: the client may not generate one).
        QVERIFY2(failure.reference.isEmpty(),
                 "a local teardown deadline must not invent an ADR-0008 reference code");
        QVERIFY(!failure.error.isEmpty());
        QCOMPARE(controller.stage(), TeardownStage::Failed);
    }

    void controlPlaneRefusalOnHttp200_isAFailure()
    {
        TeardownController controller;
        auto* client = new ControlPlaneClient(&controller);
        auto* fake = new FakeNetworkAccessManager;
        client->setNetworkAccessManager(fake);
        controller.setControlPlane(client);

        // Pitfall 4 again, on the teardown path.
        fake->statuses = { 200 };
        fake->bodies = { refusedBody(QStringLiteral("That session has already ended."),
                                     QStringLiteral("SH-4F7KQ2")) };

        QSignalSpy failed(&controller, &TeardownController::teardownFailed);
        controller.teardown(QString::fromLatin1(kSessionId), QString::fromLatin1(kClientUuid));

        QTRY_COMPARE(failed.count(), 1);
        const SeatHubFailure failure = failed.at(0).at(0).value<SeatHubFailure>();
        QCOMPARE(failure.kind, FailureKind::Api);
        QCOMPARE(failure.reference, QStringLiteral("SH-4F7KQ2"));
    }

    void unchangedNonterminalOnHttp200_doesNotAdvanceOrComplete()
    {
        // Contract 3.60.2: a matching 200 Session is acceptance only in ENDING or a terminal
        // state. The server's failed-return path can answer the unchanged READY body with HTTP
        // 200 when the source rig lock defers the credit; the old code advanced on the status
        // alone, which reported a completed teardown for a session that never moved.
        TeardownController controller;
        auto* client = new ControlPlaneClient(&controller);
        auto* fake = new FakeNetworkAccessManager;
        client->setNetworkAccessManager(fake);
        controller.setControlPlane(client);
        controller.setVerifyIntervalMs(1);

        fake->statuses = { 200, 200 };
        fake->bodies = { sessionBody(QStringLiteral("READY")),
                         sessionBody(QStringLiteral("READY")) };

        QSignalSpy completed(&controller, &TeardownController::teardownCompleted);
        QSignalSpy failed(&controller, &TeardownController::teardownFailed);
        QSignalSpy stages(&controller, &TeardownController::stageEntered);

        controller.teardown(QString::fromLatin1(kSessionId), QString::fromLatin1(kClientUuid));

        QTRY_VERIFY_WITH_TIMEOUT(fake->calls >= 1, 5000);
        QTest::qWait(30);
        QCOMPARE(completed.count(), 0);
        QCOMPARE(failed.count(), 0);
        QCOMPARE(controller.stage(), TeardownStage::Disable);
        for (const QList<QVariant>& emission : stages) {
            QVERIFY2(emission.at(0).toInt() < static_cast<int>(TeardownStage::Unpair),
                     "an unchanged nonterminal 200 must not advance the teardown");
        }
    }

    void unreachableControlPlane_waitsRatherThanGuessing()
    {
        TeardownController controller;
        auto* client = new ControlPlaneClient(&controller);
        auto* fake = new FakeNetworkAccessManager;
        client->setNetworkAccessManager(fake);
        controller.setControlPlane(client);
        controller.setVerifyIntervalMs(1);
        controller.setTeardownGraceMs(10000);

        // Every verification poll fails at the transport. The controller cannot know whether the
        // rig-side removal happened, so it must not report either outcome.
        fake->statuses = { 202, 0 };
        fake->bodies = { sessionBody(QStringLiteral("ENDING")), QByteArray() };

        QSignalSpy failed(&controller, &TeardownController::teardownFailed);
        QSignalSpy completed(&controller, &TeardownController::teardownCompleted);
        controller.teardown(QString::fromLatin1(kSessionId), QString::fromLatin1(kClientUuid));

        QTRY_VERIFY_WITH_TIMEOUT(fake->calls > 2, 5000);
        QCOMPARE(failed.count(), 0);
        QCOMPARE(completed.count(), 0);
        QVERIFY2(fake->calls > 2, "the controller must keep verifying, not give up after one try");
    }

    void aVerifyReadMustBe200SameIdAndTerminal_data()
    {
        QTest::addColumn<int>("firstVerifyStatus");
        QTest::addColumn<QByteArray>("firstVerifyBody");
        QTest::newRow("bare-404") << 404 << QByteArray();
        QTest::newRow("wrong-id") << 200
            << sessionBodyFor(QStringLiteral("11111111-2222-3333-4444-555555555555"),
                              QStringLiteral("COMPLETED"));
    }

    void aVerifyReadMustBe200SameIdAndTerminal()
    {
        QFETCH(int, firstVerifyStatus);
        QFETCH(QByteArray, firstVerifyBody);
        TeardownController controller;
        auto* client = new ControlPlaneClient(&controller);
        auto* fake = new FakeNetworkAccessManager;
        client->setNetworkAccessManager(fake);
        controller.setControlPlane(client);
        controller.setVerifyIntervalMs(1);
        controller.setTeardownGraceMs(10000);

        fake->statuses = {202, firstVerifyStatus, 200, 200};
        fake->bodies = {sessionBody(QStringLiteral("ENDING")), firstVerifyBody,
                        sessionBodyFor(QStringLiteral("11111111-2222-3333-4444-555555555555"),
                                       QStringLiteral("COMPLETED")),
                        sessionBody(QStringLiteral("ENDING"))};
        QSignalSpy failed(&controller, &TeardownController::teardownFailed);
        QSignalSpy completed(&controller, &TeardownController::teardownCompleted);
        controller.teardown(QString::fromLatin1(kSessionId), QString::fromLatin1(kClientUuid));

        QTRY_VERIFY(fake->calls > 3 || !failed.isEmpty() || !completed.isEmpty());
        QCOMPARE(failed.count(), 0);
        QCOMPARE(completed.count(), 0);
        QVERIFY(fake->calls > 3);
    }

    void emptySessionId_failsImmediately()
    {
        TeardownController controller;
        QSignalSpy failed(&controller, &TeardownController::teardownFailed);
        controller.teardown(QString(), QString::fromLatin1(kClientUuid));
        QCOMPARE(failed.count(), 1);
    }

    void cancel_stopsTheSequence()
    {
        TeardownController controller;
        auto* client = new ControlPlaneClient(&controller);
        auto* fake = new FakeNetworkAccessManager;
        client->setNetworkAccessManager(fake);
        controller.setControlPlane(client);
        controller.setVerifyIntervalMs(1);

        fake->statuses = { 202, 200 };
        fake->bodies = { sessionBody(QStringLiteral("ENDING")),
                         sessionBody(QStringLiteral("ENDING")) };

        controller.teardown(QString::fromLatin1(kSessionId), QString::fromLatin1(kClientUuid));
        controller.cancel();

        const int callsAtCancel = fake->calls;
        QTest::qWait(20);
        QCOMPARE(fake->calls, callsAtCancel);
        QCOMPARE(controller.stage(), TeardownStage::Idle);
    }

    // --- defect F-9: a second session must tear down too ------------------------------------

    void aSecondSessionTearsDownEvenThoughTheStageStaysDone()
    {
        // The verifier's second blocker, as an assertion. `TeardownController::stage()` reaches
        // `Done` when a teardown finishes and stays there - `cancel()` is the only other writer and
        // only `signOut()` calls it. So the expression `SeatHubClient::handleReadyForDeletion()`
        // guarded session teardown with - `stage() != TeardownStage::Done` - is false from the
        // second session onward, and the second session (and every one after it) skipped
        // `POST /api/sessions/{id}/end`, the rig-side disable/unpair, the local clear and
        // `teardownCompleted()` entirely. That is how STREAM-10 went unmet: the client kept its
        // token, and nothing on the rig was disabled or unpaired.
        //
        // The replacement is a per-session flag the facade resets in `beginSession()` and claims
        // through `markStarted()`, so this test drives exactly that.
        TeardownController controller;
        auto* client = new ControlPlaneClient(&controller);
        auto* fake = new FakeNetworkAccessManager;
        client->setNetworkAccessManager(fake);
        controller.setControlPlane(client);

        TokenStore store;
        store.setDirectory(m_dir->path());

        controller.setVerifyIntervalMs(1);

        const QString endPath =
            QString(QStringLiteral("/api/sessions/%1/end").arg(QLatin1String(kSessionId)));

        // --- session one, driven to its end
        QVERIFY(store.storeToken(TokenStore::accessTokenName(),
                                 QStringLiteral("sb_at_SESSION-ONE")));
        const QString tokenPath = store.pathFor(TokenStore::accessTokenName());
        QVERIFY(QFile::exists(tokenPath));

        fake->statuses = { 202, 200 };
        fake->bodies = { sessionBody(QStringLiteral("ENDING")),
                         sessionBody(QStringLiteral("COMPLETED")) };

        SessionTeardownGuard guard;
        guard.reset();
        QVERIFY(guard.markStarted());

        QSignalSpy firstCompleted(&controller, &TeardownController::teardownCompleted);
        controller.teardown(QString::fromLatin1(kSessionId), QString::fromLatin1(kClientUuid));
        QTRY_COMPARE(firstCompleted.count(), 1);

        QCOMPARE(fake->paths.count(endPath), 1);
        QVERIFY2(QFile::exists(tokenPath), "session one must not sign the customer out");

        // The sticky state the old guard read. Asserting it is the point: it is the fact that made
        // a stage-based guard wrong, and nothing between two sessions resets it.
        QCOMPARE(controller.stage(), TeardownStage::Done);

        // --- session two begins, exactly as `SeatHubClient::beginSession()` marks it
        guard.reset();
        QVERIFY2(guard.markStarted(),
                 "the second session must be allowed to tear down even though the stage is Done");

        // The credential is still there for session two - and it is the one a sign-in would have
        // left, not a stale one.
        QCOMPARE(store.retrieveToken(TokenStore::accessTokenName()),
                 QStringLiteral("sb_at_SESSION-ONE"));

        QSignalSpy secondCompleted(&controller, &TeardownController::teardownCompleted);
        controller.teardown(QString::fromLatin1(kSessionId), QString::fromLatin1(kClientUuid));
        QTRY_COMPARE(secondCompleted.count(), 1);

        // The authorisation is not decoration on a path that then refuses: the request went out,
        // and the second teardown ran to its end too.
        QCOMPARE(fake->paths.count(endPath), 2);
        QVERIFY2(QFile::exists(tokenPath),
                 "the second teardown must not sign the customer out either");

        // And the flag is claimed exactly once, so a duplicate cannot re-run a teardown.
        QVERIFY2(!guard.markStarted(), "a session's teardown is claimed exactly once");
    }

    // PF14-c, UD-04 R06: an end or verify reply of one teardown arriving after a newer teardown
    // began is a late step of an ended session. It cannot advance, finish or fail the newer one,
    // and a teardown that was cancelled hears nothing from its own late reply either.
    void teardownCallbackFencedToAttempt()
    {
        const QString sessionA = QStringLiteral("session-a");
        const QString sessionB = QStringLiteral("session-b");
        const QString sessionC = QStringLiteral("session-c");
        const QString sessionD = QStringLiteral("session-d");
        const QString uuid = QString::fromLatin1(kClientUuid);

        TeardownController controller;
        auto* client = new ControlPlaneClient(&controller);
        auto* held = new HeldNetworkAccessManager;
        client->setNetworkAccessManager(held);
        controller.setControlPlane(client);
        controller.setVerifyIntervalMs(1);

        QSignalSpy completed(&controller, &TeardownController::teardownCompleted);
        QSignalSpy failed(&controller, &TeardownController::teardownFailed);

        // --- an END reply of A, arriving while B is the teardown that is running
        controller.teardown(sessionA, uuid);
        QTRY_COMPARE(held->replies.size(), 1);
        controller.teardown(sessionB, uuid);
        QTRY_COMPARE(held->replies.size(), 2);
        QCOMPARE(held->paths.at(1), QStringLiteral("/api/sessions/session-b/end"));

        held->replies.at(0)->answer(202, sessionBodyFor(sessionA, QStringLiteral("ENDING")));
        QTest::qWait(30);
        // B's own `POST /end` has not been answered: A's reply moved B nowhere and started no poll.
        QCOMPARE(controller.stage(), TeardownStage::Disable);
        QCOMPARE(held->replies.size(), 2);
        QCOMPARE(completed.count(), 0);
        QCOMPARE(failed.count(), 0);

        // B's own reply is the one that advances it, to a poll of B and of nothing else.
        held->replies.at(1)->answer(202, sessionBodyFor(sessionB, QStringLiteral("ENDING")));
        QTRY_COMPARE(held->replies.size(), 3);
        QCOMPARE(held->paths.at(2), QStringLiteral("/api/sessions/session-b"));
        QCOMPARE(controller.stage(), TeardownStage::Verify);

        // --- a VERIFY reply of B, arriving while C is the teardown that is running
        controller.teardown(sessionC, uuid);
        QTRY_COMPARE(held->replies.size(), 4);
        QCOMPARE(held->paths.at(3), QStringLiteral("/api/sessions/session-c/end"));

        // B's session is over, and says so - to a teardown that is no longer the current one.
        held->replies.at(2)->answer(200, sessionBodyFor(sessionB, QStringLiteral("COMPLETED")));
        QTest::qWait(30);
        QCOMPARE(completed.count(), 0);
        QCOMPARE(failed.count(), 0);
        QCOMPARE(controller.stage(), TeardownStage::Disable);
        QCOMPARE(held->replies.size(), 4);

        // C runs to its own end, and the result is reported for C - not for the session whose
        // reply came first, and not once per teardown that ever ran.
        held->replies.at(3)->answer(202, sessionBodyFor(sessionC, QStringLiteral("ENDING")));
        QTRY_COMPARE(held->replies.size(), 5);
        QCOMPARE(held->paths.at(4), QStringLiteral("/api/sessions/session-c"));
        held->replies.at(4)->answer(200, sessionBodyFor(sessionC, QStringLiteral("COMPLETED")));
        QTRY_COMPARE(completed.count(), 1);
        QCOMPARE(failed.count(), 0);
        QCOMPARE(completed.at(0).at(1).toString(), sessionC);
        QCOMPARE(completed.at(0).at(0).value<SessionInfo>().id, sessionC);
        QCOMPARE(controller.stage(), TeardownStage::Done);

        // --- a teardown that was cancelled hears nothing from its own late reply
        controller.teardown(sessionD, uuid);
        QTRY_COMPARE(held->replies.size(), 6);
        controller.cancel();
        held->replies.at(5)->answer(202, sessionBodyFor(sessionD, QStringLiteral("ENDING")));
        QTest::qWait(30);
        QCOMPARE(held->replies.size(), 6);
        QCOMPARE(controller.stage(), TeardownStage::Idle);
        QCOMPARE(completed.count(), 1);
        QCOMPARE(failed.count(), 0);
    }

    // --- 261228-gny: the reconnect wait's held-back mark on the End outbox ---------------------

    void holdBack_hidesTheRentalsRecordFromEveryRead()
    {
        EndOutbox outbox(m_dir->path());
        const QString account = QStringLiteral("acct-held-back");
        const QString rental = QStringLiteral("s-held");
        const QString other = QStringLiteral("s-other");
        QVERIFY(outbox.put(rental, account, false, EndReport(), EndDelivery::Legacy));
        QVERIFY(outbox.put(other, account, false, EndReport(), EndDelivery::Legacy));
        QVERIFY(outbox.hasQueued(rental));

        outbox.holdBack(rental);

        QVERIFY2(!outbox.hasQueued(rental), "a held-back record is hidden from hasQueued");
        const QList<EndOutbox::Entry> visible = outbox.entriesForAccount(account);
        QCOMPARE(visible.size(), 1);
        QCOMPARE(visible.first().sessionId, other);
        QVERIFY2(outbox.hasQueuedForAccount(account),
                 "another rental's record keeps the account's queue visible");
        QVERIFY2(QFile::exists(m_dir->filePath(QStringLiteral("s-held.json"))),
                 "the held-back record stays on disk for the next process");

        outbox.holdBack(QString());
        QVERIFY(outbox.hasQueued(rental));
        QCOMPARE(outbox.entriesForAccount(account).size(), 2);
    }

    void holdBack_hidesTheChosenProtectedRecordToo_andRemoveIfMatchesStillRetiresIt()
    {
        EndOutbox outbox(m_dir->path());
        const QString account = QStringLiteral("acct-held-protected");
        const QString rental = QStringLiteral("s-held-protected");
        QVERIFY(outbox.put(rental, account, false, EndReport(), EndDelivery::Protected));
        outbox.holdBack(rental);

        QVERIFY(!outbox.hasQueued(rental));
        QVERIFY(!outbox.hasQueuedForAccount(account));
        QVERIFY(outbox.entriesForAccount(account).isEmpty());

        // A fresh reader (the next process, with no mark) sees it and sends it once.
        EndOutbox reader(m_dir->path());
        const QList<EndOutbox::Entry> entries = reader.entriesForAccount(account);
        QCOMPARE(entries.size(), 1);

        // The mark must not block the return path's cleanup of the held-back record.
        QVERIFY(outbox.removeIfMatches(entries.first()));
        QVERIFY(!reader.hasQueued(rental));
    }

    void holdBack_movesWithTheNewestRental()
    {
        EndOutbox outbox(m_dir->path());
        const QString account = QStringLiteral("acct-held-two");
        const QString first = QStringLiteral("s-held-first");
        const QString second = QStringLiteral("s-held-second");
        QVERIFY(outbox.put(first, account, false, EndReport(), EndDelivery::Legacy));
        QVERIFY(outbox.put(second, account, false, EndReport(), EndDelivery::Legacy));

        outbox.holdBack(first);
        QCOMPARE(outbox.entriesForAccount(account).size(), 1);
        QCOMPARE(outbox.entriesForAccount(account).first().sessionId, second);

        // Only one rental can be waiting at a time: the mark moves to the newer rental, so the
        // older one is visible again and the newer one is hidden.
        outbox.holdBack(second);
        const QList<EndOutbox::Entry> remaining = outbox.entriesForAccount(account);
        QCOMPARE(remaining.size(), 1);
        QCOMPARE(remaining.first().sessionId, first);
        QVERIFY(outbox.hasQueuedForAccount(account));
        QVERIFY(outbox.hasQueued(first));
        QVERIFY(!outbox.hasQueued(second));
    }
};

QTEST_MAIN(TstTeardown)

#include "tst_teardown.moc"
