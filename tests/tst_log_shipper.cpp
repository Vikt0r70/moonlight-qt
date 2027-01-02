/*****************************************************************************
 * SeatHub fork - LogShipper/LogSpool (06.3.1 D-14, D-09, SC-5, Plan 21): SeatHub's own log
 * shipper - a bounded in-memory queue, a bounded on-disk spool that holds lines until the SDK
 * may take them, and a scrub pass, sitting behind LogTee. A stub HandOff stands in for
 * telemetry.cpp's real one throughout - this suite never links sentry-native (that is
 * tst_telemetry.pro's job).
 *
 * This process runs in two roles, chosen by its own first argument:
 *   - `tst_log_shipper --leftover-child <spool-dir>`: constructs a real LogSpool pointed at
 *     <spool-dir>, appends one line, then `_exit(0)`s WITHOUT running destructors - leaving the
 *     spool file's companion QLockFile on disk with this process's own (now-dead) pid, exactly
 *     what a real crash would leave. Used by the "leftover from a dead process" test below.
 *   - no matching argument: the normal QTest run.
 *
 * Build recipe (nothing is on PATH machine-wide - Qt and MSVC are both absolute):
 *   call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
 *   set PATH=C:\Qt\6.11.2\msvc2022_64\bin;C:\Qt\Tools\Ninja;%PATH%
 *   cd tests && qmake tst_log_shipper.pro && jom && tst_log_shipper.exe -o tst_log_shipper-out.txt,txt
 *****************************************************************************/

#include <QtTest>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QProcess>
#include <QStringList>
#include <QTemporaryDir>
#include <QVector>

#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

// This file defines `main()` below. `<SDL.h>` otherwise `#define`s `main` to `SDL_main` - the
// same fix `tst_log_tee.cpp` uses for the same reason (log_tee.cpp needs SDL2).
#define SDL_MAIN_HANDLED
#include <SDL.h>

#include "seathub/log_shipper.h"
#include "seathub/log_tee.h"
#include "seathub/reporting_consent.h"

namespace {

/// Captures everything a stub `HandOff` receives, thread-safely (the worker thread calls it).
class StubHandOff
{
public:
    /// `answer` is returned for every line; `false` leaves the caller's own line in the spool.
    explicit StubHandOff(bool answer = true)
        : m_answer(answer)
    {
    }

    bool operator()(const ShippedLine& line)
    {
        QMutexLocker locker(&m_mutex);
        m_received.append(line);
        return m_answer;
    }

    QVector<ShippedLine> received() const
    {
        QMutexLocker locker(&m_mutex);
        return m_received;
    }

    int countMatching(const QString& marker) const
    {
        QMutexLocker locker(&m_mutex);
        int count = 0;
        for (const ShippedLine& line : m_received) {
            if (line.body.contains(marker)) {
                ++count;
            }
        }
        return count;
    }

    void setAnswer(bool answer)
    {
        QMutexLocker locker(&m_mutex);
        m_answer = answer;
    }

private:
    mutable QMutex m_mutex;
    QVector<ShippedLine> m_received;
    bool m_answer;
};

/// Every `HandOff` a test below builds captures `&stub` (and every other test-function local) BY
/// REFERENCE, and the worker thread keeps calling it until `stop()` joins that thread. Declaring
/// one of these as the LAST local in a test function makes it destruct FIRST on the way out
/// (reverse declaration order) - on EVERY exit path, including a `QVERIFY`/`QCOMPARE` failure's
/// own early `return` - so the worker is always stopped before `stub`/`dir` go away, never after.
struct StopShipperOnScopeExit
{
    ~StopShipperOnScopeExit() { LogShipper::instance().stop(); }
};

double epochSecondsNow()
{
    return static_cast<double>(QDateTime::currentMSecsSinceEpoch()) / 1000.0;
}

/// `spool-<ownpid>.jsonl` in `directory` - the exact naming `log_shipper.cpp` uses, so a test can
/// inject a line directly onto disk (the 7-day age-out test) without a public API for it.
QString ownSpoolFilePath(const QString& directory)
{
    return QDir(directory).filePath(
        QStringLiteral("spool-%1.jsonl").arg(QCoreApplication::applicationPid()));
}

void appendRawSpoolLine(const QString& directory, const QString& body, double loggedAt)
{
    QDir().mkpath(directory);
    QJsonObject obj;
    obj.insert(QStringLiteral("level"), static_cast<int>(LogLevel::Info));
    obj.insert(QStringLiteral("body"), body);
    obj.insert(QStringLiteral("logged_at"), loggedAt);
    obj.insert(QStringLiteral("session_id"), QString());
    obj.insert(QStringLiteral("host_id"), QString());
    obj.insert(QStringLiteral("trace_id"), QString());

    QFile file(ownSpoolFilePath(directory));
    file.open(QIODevice::Append | QIODevice::Text);
    file.write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
    file.write("\n");
}

/// The same line written for ANOTHER pid - a leftover spool file from a process that is no longer
/// running, which `LogSpool::adoptLeftovers()` reclaims at the next `start()`. The pid is chosen
/// so it can never be this process's own (which `adoptLeftovers()` skips by construction) and
/// cannot be a live one either; no `.lock` companion is written, so the adoption's `tryLock()`
/// takes a fresh lock exactly as it does for a real leftover whose owner died.
void appendLeftoverSpoolLine(const QString& directory, qint64 deadPid, const QString& body,
                             double loggedAt, const QJsonObject& attrs = QJsonObject())
{
    QDir().mkpath(directory);
    QJsonObject obj;
    obj.insert(QStringLiteral("level"), static_cast<int>(LogLevel::Info));
    obj.insert(QStringLiteral("body"), body);
    obj.insert(QStringLiteral("logged_at"), loggedAt);
    obj.insert(QStringLiteral("session_id"), QString());
    obj.insert(QStringLiteral("host_id"), QString());
    obj.insert(QStringLiteral("trace_id"), QString());
    // T020: an old build's spool may carry the diagnostic lane's own attributes, address included.
    if (!attrs.isEmpty()) {
        obj.insert(QStringLiteral("attrs"), attrs);
        obj.insert(QStringLiteral("diagnostic"), true);
    }

    QFile file(QDir(directory).filePath(QStringLiteral("spool-%1.jsonl").arg(deadPid)));
    file.open(QIODevice::Append | QIODevice::Text);
    file.write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
    file.write("\n");
}

// --- the leftover-child role -------------------------------------------------------------------

int runLeftoverChild(const QString& directory)
{
    // Constructed on the stack so its destructor WOULD run on a normal return - but `_exit()`
    // below skips that deliberately, leaving the spool file and its companion `QLockFile` behind
    // with this (about-to-be-dead) process's own pid, exactly like a real crash would.
    LogSpool spool(directory);
    ShippedLine line;
    line.level = LogLevel::Info;
    line.body = QStringLiteral("leftover-child-line");
    line.loggedAt = epochSecondsNow();
    spool.append(line);

    fflush(nullptr);
    _exit(0); // unreachable after this
}

} // namespace

class TstLogShipper : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        m_appPath = QCoreApplication::applicationFilePath();
        QVERIFY(QFileInfo(m_appPath).isFile());
        LogTee::install();
        // Never the customer's real key: this suite records a choice, so it gets its own.
        reporting_consent_store::setKeyPathForTests(
            L"Software\\Seven Hills\\SeatHubLogShipperTest-"
            + std::to_wstring(QCoreApplication::applicationPid()) + L"\\Reporting");
    }

    void cleanupTestCase()
    {
        reporting_consent_store::clear();
    }

    void cleanup()
    {
        // Resets every per-run counter and the queue; the sink registration itself is left alone
        // (LogShipper never removes its own sink - D-16's contract, mirrored in log_shipper.cpp).
        LogShipper::instance().stop();
        // CR-02: a test that shortened pauseHandOff()'s bounded wait must not leak that override
        // into a later, unrelated test.
        LogShipper::instance().setPauseTimeoutForTests(-1);
        // Back to "state not loaded" so no test leaks a recorded choice into another.
        ReportingConsent::setStateForTests(false, reporting_consent_store::Record{});
    }

    // --- the tracer: hold, then drain in order with the original time and session -------------

    void linesWaitInTheSpoolUntilSignedInThenShipInOrderWithOriginalTimeAndSession()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        StubHandOff stub;
        StopShipperOnScopeExit stopGuard;
        const QString marker = QStringLiteral("tracer-marker");

        LogShipper::instance().setSpoolDirectoryForTests(dir.path());
        LogShipper::instance().start([&stub](const ShippedLine& line) { return stub(line); });
        LogShipper::instance().publishIds(QStringLiteral("session-tracer"), QString(), QString());
        LogShipper::instance().setCanShip(false);

        const double beforeLog = epochSecondsNow();
        for (int i = 0; i < 3; ++i) {
            qInfo() << marker << i;
        }

        // Give the worker a moment to make its decision (spool, since canShip is false) before
        // asserting nothing reached the stub yet.
        QTest::qWait(300);
        QCOMPARE(stub.countMatching(marker), 0);
        QVERIFY(QFileInfo::exists(ownSpoolFilePath(dir.path())));

        LogShipper::instance().setCanShip(true);
        QTRY_COMPARE_WITH_TIMEOUT(stub.countMatching(marker), 3, 5000);

        const QVector<ShippedLine> received = stub.received();
        int seen = 0;
        for (const ShippedLine& line : received) {
            if (!line.body.contains(marker)) {
                continue;
            }
            QVERIFY2(line.body.contains(QString::number(seen)),
                     "lines did not arrive in the order they were logged");
            QCOMPARE(line.sessionId, QStringLiteral("session-tracer"));
            QVERIFY2(line.loggedAt >= beforeLog - 1.0 && line.loggedAt <= beforeLog + 5.0,
                     "loggedAt was not the original capture time");
            ++seen;
        }
        QCOMPARE(seen, 3);
    }

    // --- ADR-0107: reporting off keeps lines spooled, switching it on ships them ----------------

    void linesStaySpooledWhileReportingIsOffAndShipWhenItIsSwitchedOn()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        StubHandOff stub;
        StopShipperOnScopeExit stopGuard;
        const QString marker = QStringLiteral("reporting-off-marker");

        reporting_consent_store::Record off;
        off.recorded = true;
        off.send = false;
        off.noticeVersion = reporting_consent_store::kCurrentNoticeVersion;
        ReportingConsent::setStateForTests(true, off);

        LogShipper::instance().setSpoolDirectoryForTests(dir.path());
        LogShipper::instance().start([&stub](const ShippedLine& line) { return stub(line); });
        LogShipper::instance().setCanShip(true); // signed in, handout says logs: only consent is off

        for (int i = 0; i < 3; ++i) {
            qInfo() << marker << i;
        }
        QTest::qWait(300);
        QCOMPARE(stub.countMatching(marker), 0);
        // Spooled, not dropped: the lines wait on disk for a later choice.
        QVERIFY(QFileInfo::exists(ownSpoolFilePath(dir.path())));

        QVERIFY(ReportingConsent::recordChoice(true));
        // The worker re-checks the switch on its next pass; a new line wakes it.
        qInfo() << marker << "wake";
        QTRY_VERIFY_WITH_TIMEOUT(stub.countMatching(marker) >= 3, 5000);
    }

    // --- a debug line never reaches the queue or the spool -------------------------------------

    void aDebugLineNeverReachesTheQueueOrSpool()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        StubHandOff stub;
        StopShipperOnScopeExit stopGuard;
        const QString marker = QStringLiteral("debug-filter-marker");

        LogShipper::instance().setSpoolDirectoryForTests(dir.path());
        LogShipper::instance().start([&stub](const ShippedLine& line) { return stub(line); });
        LogShipper::instance().setCanShip(true);

        qDebug() << marker;
        qInfo() << marker << "info-sentinel";

        QTRY_COMPARE_WITH_TIMEOUT(stub.countMatching(QStringLiteral("info-sentinel")), 1, 5000);
        QCOMPARE(stub.countMatching(marker), 1); // only the info line, not the debug one
    }

    // --- the queue keeps the newest kQueueLines while held --------------------------------------

    void theQueueKeepsTheNewestLinesWhenMoreArriveWhileHeld()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        StubHandOff stub;
        StopShipperOnScopeExit stopGuard;
        const QString marker = QStringLiteral("burst-marker");

        LogShipper::instance().setSpoolDirectoryForTests(dir.path());
        LogShipper::instance().start([&stub](const ShippedLine& line) { return stub(line); });
        LogShipper::instance().setCanShip(true);
        LogShipper::instance().holdWorkerForTests(true);

        const int total = 1200;
        for (int i = 0; i < total; ++i) {
            qInfo().noquote() << QStringLiteral("%1 %2").arg(marker).arg(i);
        }

        LogShipper::instance().holdWorkerForTests(false);
        QTRY_COMPARE_WITH_TIMEOUT(stub.countMatching(marker), LogShipper::kQueueLines, 10000);

        // The survivors are the NEWEST kQueueLines - indexes [total - kQueueLines, total).
        bool sawOldest = false;
        int lowestSurviving = total;
        for (const ShippedLine& line : stub.received()) {
            if (!line.body.contains(marker)) {
                continue;
            }
            const QStringList parts = line.body.split(QLatin1Char(' '));
            const int index = parts.last().toInt();
            lowestSurviving = std::min(lowestSurviving, index);
            if (index < total - LogShipper::kQueueLines) {
                sawOldest = true;
            }
        }
        QVERIFY2(!sawOldest, "an old line that should have been dropped survived");
        QCOMPARE(lowestSurviving, total - LogShipper::kQueueLines);
    }

    // --- the spool file never exceeds its cap; oldest first -------------------------------------

    void theSpoolFileNeverExceedsItsCapAndDropsTheOldestFirst()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        StubHandOff stub;
        StopShipperOnScopeExit stopGuard;

        // Seed ~2.5 MiB directly on disk (bypassing the queue/worker entirely - no race with a
        // burst still being appended one line at a time) - past the 2 MiB cap before this
        // process's own `LogSpool` ever appends a single line of its own.
        const QString padding(100 * 1024, QLatin1Char('x')); // ~100 KiB per line
        const int seeded = 25; // ~2.5 MiB
        const double now = epochSecondsNow();
        for (int i = 0; i < seeded; ++i) {
            appendRawSpoolLine(dir.path(), QStringLiteral("seed-%1-%2").arg(i).arg(padding), now);
        }

        LogShipper::instance().setSpoolDirectoryForTests(dir.path());
        LogShipper::instance().start([&stub](const ShippedLine& line) { return stub(line); });
        LogShipper::instance().setCanShip(false); // this one new line also spools

        qInfo().noquote() << "prune-trigger";
        // Waits for exactly this ONE queued line to be processed - deterministic, since nothing
        // here can be dropped by the queue's own 1000-line cap.
        LogShipper::instance().drainBeforeSignOut();

        const QString path = ownSpoolFilePath(dir.path());
        QVERIFY(QFileInfo::exists(path));
        QVERIFY(QFileInfo(path).size() <= LogShipper::kSpoolBytes);
        QVERIFY(QFileInfo(path).size() > 0);

        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        bool sawSeedZero = false;
        bool sawPruneTrigger = false;
        int survivingSeedLines = 0;
        while (!file.atEnd()) {
            const QByteArray raw = file.readLine();
            if (raw.trimmed().isEmpty()) {
                continue;
            }
            const QJsonObject obj = QJsonDocument::fromJson(raw).object();
            const QString body = obj.value(QStringLiteral("body")).toString();
            if (body.startsWith(QStringLiteral("seed-0-"))) {
                sawSeedZero = true;
            }
            if (body.startsWith(QStringLiteral("seed-"))) {
                ++survivingSeedLines;
            }
            if (body == QStringLiteral("prune-trigger")) {
                sawPruneTrigger = true;
            }
        }
        QVERIFY2(!sawSeedZero, "the oldest seeded line survived the cap");
        QVERIFY2(survivingSeedLines < seeded, "no seeded lines were dropped despite exceeding the cap");
        QVERIFY2(sawPruneTrigger, "the newest line - the one that triggered pruning - must survive");
    }

    // --- a spooled line older than kSpoolMaxAgeDays is dropped at drain -------------------------

    void aSpooledLineOlderThanSevenDaysIsDroppedAtDrain()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        StubHandOff stub;
        StopShipperOnScopeExit stopGuard;

        const double old = epochSecondsNow() - (LogShipper::kSpoolMaxAgeDays + 1) * 24.0 * 3600.0;
        appendRawSpoolLine(dir.path(), QStringLiteral("stale-spooled-line"), old);

        LogShipper::instance().setSpoolDirectoryForTests(dir.path());
        LogShipper::instance().start([&stub](const ShippedLine& line) { return stub(line); });
        LogShipper::instance().setCanShip(true);

        qInfo() << "fresh-drain-trigger";
        QTRY_COMPARE_WITH_TIMEOUT(stub.countMatching(QStringLiteral("fresh-drain-trigger")), 1, 5000);

        QCOMPARE(stub.countMatching(QStringLiteral("stale-spooled-line")), 0);
    }

    // --- a stub answering false keeps the line in the spool --------------------------------------

    void aStubHandOffAnsweringFalseKeepsTheLineInTheSpool()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        StubHandOff stub(false);
        StopShipperOnScopeExit stopGuard;
        const QString marker = QStringLiteral("refused-marker");

        LogShipper::instance().setSpoolDirectoryForTests(dir.path());
        LogShipper::instance().start([&stub](const ShippedLine& line) { return stub(line); });
        LogShipper::instance().setCanShip(true);

        qInfo() << marker;
        QTRY_VERIFY_WITH_TIMEOUT(stub.countMatching(marker) >= 1, 5000);

        // The refusal has been observed. The drain thread re-spools the line immediately after the
        // hand-off returns false, but it can be descheduled between the two, and the spool write
        // itself can stall on a loaded machine; a fixed 200 ms wait failed a 0.1.42 30-suite run
        // (release run 46475612553's job, `a line the stub refused never landed back in the
        // spool`). Wait for the line to land, and assert its content, not just the file.
        const QString spoolPath = ownSpoolFilePath(dir.path());
        const auto spoolHoldsTheLine = [&spoolPath, &marker]() {
            QFile file(spoolPath);
            return file.open(QIODevice::ReadOnly | QIODevice::Text)
                && file.readAll().contains(marker.toUtf8());
        };
        QTRY_VERIFY2_WITH_TIMEOUT(spoolHoldsTheLine(),
                                  "a line the stub refused never landed back in the spool", 5000);
    }

    // --- drainBeforeSignOut: everything captured before it ships before it returns --------------

    void drainBeforeSignOutHandsOverEveryCapturedLineBeforeReturning()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        StubHandOff stub;
        StopShipperOnScopeExit stopGuard;
        const QString marker = QStringLiteral("signout-marker");

        LogShipper::instance().setSpoolDirectoryForTests(dir.path());
        LogShipper::instance().start([&stub](const ShippedLine& line) { return stub(line); });
        LogShipper::instance().setCanShip(true);

        for (int i = 0; i < 5; ++i) {
            qInfo() << marker << i;
        }
        LogShipper::instance().drainBeforeSignOut();

        QCOMPARE(stub.countMatching(marker), 5);
    }

    // --- pauseHandOff spools until resumeHandOff --------------------------------------------------

    void pauseHandOffSpoolsUntilResumeHandOff()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        StubHandOff stub;
        StopShipperOnScopeExit stopGuard;
        const QString marker = QStringLiteral("pause-marker");

        LogShipper::instance().setSpoolDirectoryForTests(dir.path());
        LogShipper::instance().start([&stub](const ShippedLine& line) { return stub(line); });
        LogShipper::instance().setCanShip(true);

        LogShipper::instance().pauseHandOff();
        qInfo() << marker << "while-paused";
        QTest::qWait(300);
        QCOMPARE(stub.countMatching(marker), 0);

        LogShipper::instance().resumeHandOff();
        QTRY_COMPARE_WITH_TIMEOUT(stub.countMatching(marker), 1, 5000);
    }

    // --- CR-02 regression: pauseHandOff()'s notify no longer races a lost wakeup -----------------

    void pauseHandOffReturnsPromptlyOnceAnInFlightHandOffFinishes()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        std::mutex blockMutex;
        std::condition_variable blockCv;
        bool release = false;
        std::atomic<bool> entered{ false };
        auto handOff = [&](const ShippedLine&) {
            entered.store(true);
            std::unique_lock<std::mutex> lock(blockMutex);
            blockCv.wait(lock, [&] { return release; });
            return true;
        };

        // Declared LAST (see the comment on StopShipperOnScopeExit above the class) so its own
        // destructor - which joins the worker - runs FIRST on every exit path, before the
        // blockMutex/blockCv/release/entered locals the worker's captured lambda references go
        // away.
        StopShipperOnScopeExit stopGuard;

        LogShipper::instance().setSpoolDirectoryForTests(dir.path());
        LogShipper::instance().start(handOff);
        LogShipper::instance().setCanShip(true);

        qInfo() << "pause-race-marker";
        QTRY_VERIFY_WITH_TIMEOUT(entered.load(), 5000);

        QElapsedTimer timer;
        timer.start();
        std::thread pauser([] { LogShipper::instance().pauseHandOff(); });

        // Give pauseHandOff() a moment to actually reach its own wait before the in-flight
        // hand-off finishes - the exact interleaving CR-02 is about (the notify racing the
        // waiter's own lock-check-block sequence).
        QTest::qWait(200);
        {
            std::lock_guard<std::mutex> lock(blockMutex);
            release = true;
        }
        blockCv.notify_all();

        pauser.join();
        QVERIFY2(timer.elapsed() < 2000,
                 "pauseHandOff() did not return promptly once the in-flight hand-off finished - "
                 "this is CR-02's lost-wakeup regression, or its bounded-timeout fallback firing "
                 "when it should not have to");

        LogShipper::instance().resumeHandOff();
    }

    void pauseHandOffProceedsAfterItsBoundedTimeoutWhenAHandOffNeverFinishes()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        std::mutex blockMutex;
        std::condition_variable blockCv;
        bool release = false;
        std::atomic<bool> entered{ false };
        auto handOff = [&](const ShippedLine&) {
            entered.store(true);
            // "Wedged": only unblocks once the test itself releases it, well after
            // pauseHandOff()'s own bounded wait below has already timed out and returned.
            std::unique_lock<std::mutex> lock(blockMutex);
            blockCv.wait(lock, [&] { return release; });
            return true;
        };

        StopShipperOnScopeExit stopGuard; // see the comment above - destructs FIRST.

        // CR-02: shortens pauseHandOff()'s bounded wait (production: 5000ms) so this test does
        // not have to wait the full 5s to prove the fallback fires.
        LogShipper::instance().setPauseTimeoutForTests(300);
        LogShipper::instance().setSpoolDirectoryForTests(dir.path());
        LogShipper::instance().start(handOff);
        LogShipper::instance().setCanShip(true);

        qInfo() << "pause-timeout-marker";
        QTRY_VERIFY_WITH_TIMEOUT(entered.load(), 5000);

        QElapsedTimer timer;
        timer.start();
        LogShipper::instance().pauseHandOff(); // the hand-off above is still wedged right now.
        const qint64 elapsed = timer.elapsed();
        QVERIFY2(elapsed >= 250,
                 "pauseHandOff() returned before its own bounded timeout could have fired");
        QVERIFY2(elapsed < 2000,
                 "pauseHandOff() did not proceed after its bounded timeout - CR-02's fallback "
                 "did not fire and the calling thread was left hanging");

        // Let the wedged hand-off finish so the worker (and StopShipperOnScopeExit's stop() call)
        // can actually join cleanly.
        {
            std::lock_guard<std::mutex> lock(blockMutex);
            release = true;
        }
        blockCv.notify_all();
        LogShipper::instance().resumeHandOff();
    }

    // --- a leftover spool file from a dead process is adopted and drained -----------------------

    void aLeftoverSpoolFileFromADeadProcessIsAdoptedAndDrained()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        QProcess child;
        child.setProgram(m_appPath);
        child.setArguments({ QStringLiteral("--leftover-child"), dir.path() });
        child.start();
        QVERIFY2(child.waitForStarted(5000), "the leftover-child process must start");
        QVERIFY2(child.waitForFinished(10000), "the leftover-child process never finished");

        StubHandOff stub;
        StopShipperOnScopeExit stopGuard;
        LogShipper::instance().setSpoolDirectoryForTests(dir.path());
        LogShipper::instance().start([&stub](const ShippedLine& line) { return stub(line); });
        LogShipper::instance().setCanShip(true);

        qInfo() << "adopt-drain-trigger";
        QTRY_COMPARE_WITH_TIMEOUT(stub.countMatching(QStringLiteral("leftover-child-line")), 1, 5000);
    }

    // --- scrub -----------------------------------------------------------------------------------

    void scrubRemovesSecretsAndTheCustomerAddress()
    {
        const QString scrubbed = LogShipper::scrub(QStringLiteral(
            "GET /launch?&rikey=abc123&rikeyid=45-67 from 203.0.113.7 "
            "Authorization: Bearer sk-real-token-value "
            "pin: 4321 "
            "pair?devicename=roth&updateState=1&salt=aa11&clientcert=deadbeef"
            "&clientchallenge=beadfeed&serverchallengeresp=cafef00d&clientpairingsecret=f00dcafe "
            "-----BEGIN CERTIFICATE-----\nMIIBabc\n-----END CERTIFICATE-----"));

        QVERIFY(!scrubbed.contains(QStringLiteral("abc123")));
        QVERIFY(!scrubbed.contains(QStringLiteral("45-67")));
        QVERIFY(!scrubbed.contains(QStringLiteral("sk-real-token-value")));
        QVERIFY(!scrubbed.contains(QStringLiteral("4321")));
        QVERIFY(!scrubbed.contains(QStringLiteral("aa11")));
        QVERIFY(!scrubbed.contains(QStringLiteral("deadbeef")));
        QVERIFY(!scrubbed.contains(QStringLiteral("beadfeed")));
        QVERIFY(!scrubbed.contains(QStringLiteral("cafef00d")));
        QVERIFY(!scrubbed.contains(QStringLiteral("f00dcafe")));
        QVERIFY(!scrubbed.contains(QStringLiteral("MIIBabc")));
        // T020/SC7: a customer address is a diagnostic fact we no longer publish or retain off
        // the rig. The old D-09 expectation ("the customer's public IP must survive scrubbing")
        // is superseded by INTENT N1 (owner correction C3 narrows it to the rig's own file log
        // only, which never goes through this function).
        QVERIFY2(!scrubbed.contains(QStringLiteral("203.0.113.7")),
                 "the customer's address must not survive scrubbing");
        QVERIFY(scrubbed.contains(QStringLiteral("[address]")));
    }

    // --- T020/SC7: customer addresses in diagnostics and retained copies ---------------------------

    /// The sanitized fixtures this file proves, emitted as a stable digest so the task's evidence
    /// receipt can name a real artifact instead of a claim. When `SEATHUB_PRIVACY_DIGEST_FILE` is
    /// set, the lines are appended there (`tests/verify-m003-privacy.cmd` collects them and refuses
    /// a receipt whose digests do not match a live run); otherwise they go to the console.
    static void printPrivacyDigest(const QString& id, const QString& sanitized)
    {
        const QByteArray digest
            = QCryptographicHash::hash(sanitized.toUtf8(), QCryptographicHash::Sha256).toHex();
        const QString line = QStringLiteral("PRIVACY_DIGEST %1 %2")
                                 .arg(id, QString::fromLatin1(digest));
        const QString path = qEnvironmentVariable("SEATHUB_PRIVACY_DIGEST_FILE");
        if (!path.isEmpty()) {
            QFile file(path);
            if (file.open(QIODevice::Append | QIODevice::Text)) {
                file.write(line.toUtf8());
                file.write("\n");
                file.close();
                return;
            }
        }
        qInfo().noquote() << line;
    }

    void customerAddressesAreScrubbedButAuthorityFactsSurvive()
    {
        const QString raw = QStringLiteral(
            "dial target 203.0.113.7:47984 session session-abc123 host host-42 trace trace-7f "
            "peer [2001:db8::5]:47989 version seathub@0.1.37 port 48010");
        const QString scrubbed = LogShipper::scrub(raw);

        QVERIFY2(!scrubbed.contains(QStringLiteral("203.0.113.7")), "customer IPv4 survived");
        QVERIFY2(!scrubbed.contains(QStringLiteral("2001:db8::5")), "customer IPv6 survived");
        // Everything that is not the customer's address is a fact we keep, byte for byte.
        QVERIFY(scrubbed.contains(QStringLiteral(":47984")));
        QVERIFY(scrubbed.contains(QStringLiteral(":47989")));
        QVERIFY(scrubbed.contains(QStringLiteral("session-abc123")));
        QVERIFY(scrubbed.contains(QStringLiteral("host-42")));
        QVERIFY(scrubbed.contains(QStringLiteral("trace-7f")));
        QVERIFY(scrubbed.contains(QStringLiteral("seathub@0.1.37")));
        QVERIFY(scrubbed.contains(QStringLiteral("48010")));
        QCOMPARE(scrubbed, QStringLiteral(
            "dial target [address]:47984 session session-abc123 host host-42 trace trace-7f "
            "peer [address]:47989 version seathub@0.1.37 port 48010"));

        // Local endpoints are not the customer's address: loopback and the wildcard stay exact, so
        // a URL, a DSN and a bind fact remain readable.
        const QStringList kept = {
            QStringLiteral("connecting to 127.0.0.1:48010"),
            QStringLiteral("bound 0.0.0.0:47984"),
            QStringLiteral("dsn http://publickey@127.0.0.1:9/1"),
            QStringLiteral("listening on [::1]:47984"),
            QStringLiteral("any [::]:47984")
        };
        for (const auto& fixture : kept) QCOMPARE(LogShipper::scrub(fixture), fixture);

        // Non-address lookalikes must never be mistaken for one.
        const QStringList lookalikes = {
            QStringLiteral("12:30:45"),
            QStringLiteral("aa:bb:cc:dd:ee:ff"),
            QStringLiteral("0.1.37"),
            QStringLiteral("attempt 3 of 5"),
            QStringLiteral("received 1234 bytes in 203 ms"),
            QStringLiteral("ssrc 1234567 payload 96")
        };
        for (const auto& fixture : lookalikes) QCOMPARE(LogShipper::scrub(fixture), fixture);

        printPrivacyDigest(QStringLiteral("body-embedded-v4-v6"), scrubbed);
    }

    void escapedAndEmbeddedAddressFormsAreAllRemoved()
    {
        const QStringList fixtures = {
            QStringLiteral("Executing request: https://user:pw@203.0.113.7:47984/serverinfo"),
            QStringLiteral("Host 203.0.113.7 not found (Error 3)"),
            QStringLiteral("GET /launch?host=203.0.113.7&port=47984"),
            QStringLiteral("pattern 203\\.0\\.113\\.7"),
            QStringLiteral("{\"address\":\"203.0.113.7\",\"port\":47984}"),
            QStringLiteral("peer=[2001:db8::5]:47989"),
            QStringLiteral("{\"address\":\"2001:db8::5\"}"),
            QStringLiteral("relay 2001:db8:0:0:0:0:0:5:47989"),
            QStringLiteral("mapped ::ffff:203.0.113.7")
        };
        for (const auto& raw : fixtures) {
            const QString scrubbed = LogShipper::scrub(raw);
            QVERIFY2(!scrubbed.contains(QStringLiteral("203.0.113.7")),
                     qPrintable(QStringLiteral("IPv4 survived in: ") + raw));
            QVERIFY2(!scrubbed.contains(QStringLiteral("2001:db8")),
                     qPrintable(QStringLiteral("IPv6 survived in: ") + raw));
            QVERIFY2(scrubbed.contains(QStringLiteral("[address]")),
                     qPrintable(QStringLiteral("nothing was redacted in: ") + raw));
            // Idempotent: a second pass (the SDK's own) changes nothing further.
            QCOMPARE(LogShipper::scrub(scrubbed), scrubbed);
        }
        printPrivacyDigest(QStringLiteral("body-escaped-forms"),
                           LogShipper::scrub(fixtures.join(QLatin1Char('\n'))));
    }

    void diagnosticAttributesAreScrubbedBeforeTheyAreRetainedOrSent()
    {
        QTemporaryDir spoolDir;
        QVERIFY(spoolDir.isValid());
        LogShipper::instance().setSpoolDirectoryForTests(spoolDir.path());
        StubHandOff stub;
        LogShipper::instance().start([&stub](const ShippedLine& line) { return stub(line); });
        StopShipperOnScopeExit stopOnExit;

        QJsonObject nested;
        nested.insert(QStringLiteral("peer"), QStringLiteral("2001:db8::5"));
        nested.insert(QStringLiteral("port"), 47989);
        QJsonObject attrs;
        attrs.insert(QStringLiteral("step"), QStringLiteral("pair_handshake"));
        attrs.insert(QStringLiteral("address"), QStringLiteral("203.0.113.7"));
        attrs.insert(QStringLiteral("endpoint"), QStringLiteral("203.0.113.7:47984"));
        attrs.insert(QStringLiteral("attempt"), 2);
        attrs.insert(QStringLiteral("nested"), nested);

        // Part 1: shipped nowhere yet - the retained copy on disk must already be sanitized.
        LogShipper::instance().setCanShip(false);
        LogShipper::instance().enqueueDiagnostic(QStringLiteral("play.step from 203.0.113.7"),
                                                LogLevel::Warning, attrs);
        LogShipper::instance().drainBeforeSignOut();
        QVERIFY(LogShipper::instance().backlogSpoolLines() >= 1);
        {
            QFile file(ownSpoolFilePath(spoolDir.path()));
            QVERIFY(file.open(QIODevice::ReadOnly));
            const QByteArray onDisk = file.readAll();
            QVERIFY2(!onDisk.contains("203.0.113.7"), "the retained copy kept the address");
            QVERIFY2(!onDisk.contains("2001:db8"), "the retained copy kept the IPv6 address");
            QVERIFY(onDisk.contains("pair_handshake"));
            QVERIFY(onDisk.contains("47984"));
        }

        // Part 2: the same retained line, drained and shipped - sanitized on the way out too.
        LogShipper::instance().setCanShip(true);
        LogShipper::instance().drainBeforeSignOut();
        QTRY_COMPARE_WITH_TIMEOUT(stub.received().size(), 1, 5000);
        const ShippedLine line = stub.received().constFirst();
        QVERIFY(!line.body.contains(QStringLiteral("203.0.113.7")));
        const QJsonObject shipped = line.attrs;
        QCOMPARE(shipped.value(QStringLiteral("step")).toString(),
                 QStringLiteral("pair_handshake"));
        QCOMPARE(shipped.value(QStringLiteral("attempt")).toInt(), 2);
        QVERIFY(!shipped.value(QStringLiteral("address")).toString()
                     .contains(QStringLiteral("203.0.113.7")));
        QVERIFY(shipped.value(QStringLiteral("endpoint")).toString().endsWith(QStringLiteral(":47984")));
        QVERIFY(!shipped.value(QStringLiteral("nested")).toObject()
                     .value(QStringLiteral("peer")).toString()
                     .contains(QStringLiteral("2001:db8")));
        QCOMPARE(shipped.value(QStringLiteral("nested")).toObject()
                     .value(QStringLiteral("port")).toInt(), 47989);
        printPrivacyDigest(QStringLiteral("attrs-sanitized"),
                           QString::fromUtf8(QJsonDocument(shipped).toJson(QJsonDocument::Compact)));
    }

    void anAlreadyRetainedSpoolCopyIsSanitisedOnRewriteAndOnDrain()
    {
        QTemporaryDir spoolDir;
        QVERIFY(spoolDir.isValid());
        const qint64 deadPid = 4194306;

        // An old build's spool: a customer address in the body AND in the retained attributes.
        QJsonObject oldAttrs;
        oldAttrs.insert(QStringLiteral("address"), QStringLiteral("203.0.113.7"));
        oldAttrs.insert(QStringLiteral("step"), QStringLiteral("pair_handshake"));
        appendLeftoverSpoolLine(spoolDir.path(), deadPid,
                                QStringLiteral("old-release-line from 203.0.113.7:47984"),
                                epochSecondsNow(), oldAttrs);

        LogShipper::instance().setSpoolDirectoryForTests(spoolDir.path());
        StubHandOff stub;
        LogShipper::instance().start([&stub](const ShippedLine& line) { return stub(line); });
        LogShipper::instance().setCanShip(true);
        StopShipperOnScopeExit stopOnExit;

        QTRY_COMPARE_WITH_TIMEOUT(stub.countMatching(QStringLiteral("old-release-line")), 1, 5000);
        for (const ShippedLine& line : stub.received()) {
            QVERIFY2(!line.body.contains(QStringLiteral("203.0.113.7")),
                     "a re-sent retained copy still carried the address");
            QVERIFY2(!line.attrs.value(QStringLiteral("address")).toString()
                          .contains(QStringLiteral("203.0.113.7")),
                     "a re-sent retained copy still carried the address in its attributes");
        }
        printPrivacyDigest(QStringLiteral("retained-copy-replay"),
                           stub.received().constFirst().body);
    }

    void theCurrentRigAddressIsScrubbedAtBothPasses()
    {
        const QString rig = QStringLiteral("203.0.113.77");
        const QStringList fixtures = {
            QStringLiteral("Executing request: https://203.0.113.77:47984/serverinfo"),
            QStringLiteral("Host 203.0.113.77 not found (Error 3)"),
            QStringLiteral("Connecting to 203.0.113.77:47989")
        };
        LogShipper::setRedactions({rig});
        for (const auto& raw : fixtures) {
            const QString first = LogShipper::scrub(raw);
            QVERIFY(!first.contains(rig));
            QVERIFY(first.contains(QStringLiteral("[rig]")));
            QCOMPARE(LogShipper::scrub(first), first);
        }
        // T020: a customer address is scrubbed whether or not it is the current rig's, so the
        // address rule no longer depends on `setRedactions()`. A non-address remainder stays
        // exact, and clearing the rig literal only stops the `[rig]` substitution.
        const QString customer = QStringLiteral("Customer 198.51.100.12 at 47984");
        QCOMPARE(LogShipper::scrub(customer),
                 QStringLiteral("Customer [address] at 47984"));
        LogShipper::clearRedactions();
        for (const auto& raw : fixtures) {
            const QString afterClear = LogShipper::scrub(raw);
            QVERIFY(!afterClear.contains(rig));
            QVERIFY(afterClear.contains(QStringLiteral("[address]")));
        }
    }

    void concurrentReadersNeverSeeATornRedactionList()
    {
        std::atomic<bool> failed{false};
        std::vector<std::thread> readers;
        for (int i = 0; i < 4; ++i) readers.emplace_back([&]() {
            for (int n = 0; n < 1000; ++n) {
                const QString result = LogShipper::scrub(QStringLiteral("203.0.113.77 203.0.113.78"));
                // T020: an address is always scrubbed now, so the only acceptable results are the
                // fully-redacted pair, or - while the rig literal is set - that same pair after
                // the rig substitution ran first. A torn redaction list would show one of each.
                if (result != QLatin1String("[address] [address]")
                    && result != QLatin1String("[rig] [rig]")) failed.store(true);
            }
        });
        for (int n = 0; n < 1000; ++n) {
            LogShipper::setRedactions({QStringLiteral("203.0.113.77"), QStringLiteral("203.0.113.78")});
            LogShipper::clearRedactions();
        }
        for (auto& reader : readers) reader.join();
        QVERIFY(!failed.load());
    }

    // --- the per-run shipped-bytes cap ------------------------------------------------------------

    void afterTheShippedBytesCapOneCapReachedLineShipsAndNothingMore()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        StubHandOff stub;
        StopShipperOnScopeExit stopGuard;

        LogShipper::instance().setSpoolDirectoryForTests(dir.path());
        LogShipper::instance().start([&stub](const ShippedLine& line) { return stub(line); });
        LogShipper::instance().setCanShip(true);

        // ~500 KB per line; 17 lines is ~8.5 MB, comfortably past the 8 MiB cap without ever
        // approaching the 1000-line queue cap.
        const QString bigBody(500 * 1024, QLatin1Char('y'));
        const int lineCount = 17;
        for (int i = 0; i < lineCount; ++i) {
            qInfo().noquote() << QStringLiteral("big-line-%1 %2").arg(i).arg(bigBody);
        }
        qInfo() << "after-cap-marker";

        QTRY_VERIFY_WITH_TIMEOUT(stub.countMatching(QStringLiteral("log cap reached")) >= 1, 10000);
        QTest::qWait(500); // let anything still in flight settle

        QCOMPARE(stub.countMatching(QStringLiteral("log cap reached")), 1);
        QCOMPARE(stub.countMatching(QStringLiteral("after-cap-marker")), 0);
        QVERIFY(LogShipper::instance().shippedBytesForTests() <= LogShipper::kShippedBytesPerRun);
    }

    void diagnosticLinesSurviveTheSpoolWithAttributesAndOldLinesStillRead()
    {
        // (1) The diagnostic lane's own fields survive the spool, and a line written by the
        // release BEFORE this one - no `attrs`, no `diagnostic` key, which is exactly what
        // `appendRawSpoolLine()` writes - still reads back as the ordinary line it is.
        QTemporaryDir spoolDir;
        QVERIFY(spoolDir.isValid());
        {
            LogSpool spool(spoolDir.path());
            ShippedLine diagnostic;
            diagnostic.level = LogLevel::Warning;
            diagnostic.body = QStringLiteral("play.step");
            diagnostic.loggedAt = epochSecondsNow();
            diagnostic.diagnostic = true;
            diagnostic.attrs.insert(QStringLiteral("step"), QStringLiteral("pair_handshake"));
            diagnostic.attrs.insert(QStringLiteral("attempt"), 2);
            spool.append(diagnostic);
        }
        appendRawSpoolLine(spoolDir.path(), QStringLiteral("old-release-line"), epochSecondsNow());

        {
            LogSpool spool(spoolDir.path());
            const QList<ShippedLine> lines = spool.takeAll();
            QCOMPARE(lines.size(), 2);

            const ShippedLine& diagnostic = lines.at(0);
            QVERIFY2(diagnostic.diagnostic, "the diagnostic flag did not survive the spool");
            QCOMPARE(diagnostic.body, QStringLiteral("play.step"));
            QCOMPARE(diagnostic.attrs.value(QStringLiteral("step")).toString(),
                     QStringLiteral("pair_handshake"));
            QCOMPARE(diagnostic.attrs.value(QStringLiteral("attempt")).toInt(), 2);

            const ShippedLine& old = lines.at(1);
            QVERIFY2(!old.diagnostic, "a line from the previous release must not read as a diagnostic");
            QVERIFY(old.attrs.isEmpty());
            QCOMPARE(old.body, QStringLiteral("old-release-line"));
        }

        // (2) Past the 8 MiB byte cap an ordinary line is dropped in silence - a diagnostic line
        // is exempt: it was already bounded by count at enqueue, and the byte cap would silence
        // exactly the structured record of what failed.
        {
            QTemporaryDir capDir;
            QVERIFY(capDir.isValid());
            StubHandOff stub;
            StopShipperOnScopeExit stopGuard;

            LogShipper::instance().setSpoolDirectoryForTests(capDir.path());
            LogShipper::instance().start([&stub](const ShippedLine& line) { return stub(line); });
            LogShipper::instance().setCanShip(true);

            const QString bigBody(500 * 1024, QLatin1Char('y'));
            for (int i = 0; i < 17; ++i) {
                qInfo().noquote() << QStringLiteral("big-line-%1 %2").arg(i).arg(bigBody);
            }
            qInfo() << "after-byte-cap";
            QTRY_VERIFY_WITH_TIMEOUT(stub.countMatching(QStringLiteral("log cap reached")) >= 1,
                                     10000);
            QCOMPARE(stub.countMatching(QStringLiteral("after-byte-cap")), 0);
            QCOMPARE(LogShipper::instance().capReachedCount(), 1);

            QJsonObject attributes;
            attributes.insert(QStringLiteral("step"), QStringLiteral("pair_handshake"));
            attributes.insert(QStringLiteral("failure_class"), QStringLiteral("pin_rejected"));
            LogShipper::instance().enqueueDiagnostic(QStringLiteral("play.step"),
                                                     LogLevel::Warning, attributes);

            QTRY_VERIFY_WITH_TIMEOUT(
                stub.countMatching(QStringLiteral("play.step")) == 1, 5000);
        }

        // (3) The lane's own per-run bound: 1,000 diagnostics, then silence, with the trip
        // counted once - the launch record's `cap_reached` is what a reader sees (V30).
        {
            QTemporaryDir capDir;
            QVERIFY(capDir.isValid());
            StubHandOff stub;
            StopShipperOnScopeExit stopGuard;

            LogShipper::instance().setSpoolDirectoryForTests(capDir.path());
            LogShipper::instance().start([&stub](const ShippedLine& line) { return stub(line); });
            LogShipper::instance().setCanShip(true);
            // Hold the worker so the whole burst is enqueued before a single line is handled -
            // the cap is an ENQUEUE bound, and this is the only way to see it trip at once.
            LogShipper::instance().holdWorkerForTests(true);

            QJsonObject attributes;
            attributes.insert(QStringLiteral("step"), QStringLiteral("pair_handshake"));
            for (int i = 0; i < 1005; ++i) {
                LogShipper::instance().enqueueDiagnostic(QStringLiteral("play.step"),
                                                         LogLevel::Warning, attributes);
            }
            QCOMPARE(LogShipper::instance().capReachedCount(), 1);

            LogShipper::instance().holdWorkerForTests(false);
            QTRY_VERIFY_WITH_TIMEOUT(stub.countMatching(QStringLiteral("play.step")) >= 1000,
                                     20000);
            QTest::qWait(300);
            QCOMPARE(stub.countMatching(QStringLiteral("play.step")), 1000);
        }
    }

    // T095 / SC19: a quality rollup is a diagnostic line, so it rides the production shipper's own
    // guarantees. This pins the ones a quality report depends on: it is held while shipping is off,
    // survives a restart and a kill exactly once, keeps its attributes whole (UTF-8, oversized),
    // never reaches the hand-off past the cap sentinel out of order, and leaves redaction to bodies.
    void qualityRollupLinesSurviveRestartKillAndTheCapSentinelInOrder()
    {
        const QJsonObject rollup{
            {QStringLiteral("n"), 3},
            {QStringLiteral("dropped_samples"), 2},
            {QStringLiteral("recent_n"), 0},
            {QStringLiteral("partial"), true},
            {QStringLiteral("note"), QStringLiteral("ملاحظة ✓")},
        };
        const auto rollups = [](const StubHandOff& stub) {
            QVector<ShippedLine> found;
            for (const ShippedLine& line : stub.received()) {
                if (line.body == QLatin1String("stream.rollup")) found.append(line);
            }
            return found;
        };

        // (1) Shipping off: held in the spool, never handed over. A stop is a restart; the file left
        // behind by a killed process (another pid) is adopted and ships exactly once.
        {
            QTemporaryDir dir;
            QVERIFY(dir.isValid());
            StopShipperOnScopeExit stopGuard;
            StubHandOff first;
            LogShipper::instance().setSpoolDirectoryForTests(dir.path());
            LogShipper::instance().start([&first](const ShippedLine& line) { return first(line); });
            LogShipper::instance().setCanShip(false);
            LogShipper::instance().enqueueDiagnostic(QStringLiteral("stream.rollup"), LogLevel::Info, rollup);
            QTRY_VERIFY_WITH_TIMEOUT(LogShipper::instance().backlogSpoolLines() >= 1, 5000);
            QTest::qWait(200);
            QCOMPARE(rollups(first).size(), 0);
            LogShipper::instance().stop();
            QVERIFY(QFile::rename(ownSpoolFilePath(dir.path()),
                                  QDir(dir.path()).filePath(QStringLiteral("spool-2147483.jsonl"))));

            StubHandOff second;
            LogShipper::instance().start([&second](const ShippedLine& line) { return second(line); });
            LogShipper::instance().setCanShip(true);
            QTRY_COMPARE_WITH_TIMEOUT(rollups(second).size(), 1, 10000);
            const ShippedLine shipped = rollups(second).first();
            QVERIFY(shipped.diagnostic);
            QCOMPARE(shipped.attrs, rollup);
            LogShipper::instance().stop();

            StubHandOff third; // a later restart finds nothing left to resend
            LogShipper::instance().start([&third](const ShippedLine& line) { return third(line); });
            LogShipper::instance().setCanShip(true);
            QTest::qWait(400);
            QCOMPARE(rollups(third).size(), 0);
        }

        // (2) Redaction is for bodies: a UTF-8 body loses the redacted literal and keeps the rest,
        // and the rollup's attributes are left exactly as the sampler wrote them.
        {
            QTemporaryDir dir;
            QVERIFY(dir.isValid());
            StopShipperOnScopeExit stopGuard;
            StubHandOff stub;
            LogShipper::instance().setSpoolDirectoryForTests(dir.path());
            LogShipper::instance().setRedactions({QStringLiteral("rig-secret-ß")});
            LogShipper::instance().start([&stub](const ShippedLine& line) { return stub(line); });
            LogShipper::instance().setCanShip(true);
            qInfo().noquote() << QStringLiteral("ملاحظة rig-secret-ß ✓");
            LogShipper::instance().enqueueDiagnostic(QStringLiteral("stream.rollup"), LogLevel::Info, rollup);
            QTRY_COMPARE_WITH_TIMEOUT(rollups(stub).size(), 1, 10000);
            QTRY_VERIFY_WITH_TIMEOUT(stub.countMatching(QStringLiteral("ملاحظة")) >= 1, 5000);
            for (const ShippedLine& line : stub.received()) {
                QVERIFY2(!line.body.contains(QStringLiteral("rig-secret-ß")), qPrintable(line.body));
            }
            QCOMPARE(rollups(stub).first().attrs, rollup);
            LogShipper::instance().clearRedactions();
        }

        // (3) Past the 8 MiB byte cap one sentinel ships, then a rollup still follows it - in that
        // order - and an oversized attribute reaches the hand-off whole.
        {
            QTemporaryDir dir;
            QVERIFY(dir.isValid());
            StopShipperOnScopeExit stopGuard;
            StubHandOff stub;
            LogShipper::instance().setSpoolDirectoryForTests(dir.path());
            LogShipper::instance().start([&stub](const ShippedLine& line) { return stub(line); });
            LogShipper::instance().setCanShip(true);
            const QString bigBody(500 * 1024, QLatin1Char('y'));
            for (int i = 0; i < 17; ++i) {
                qInfo().noquote() << QStringLiteral("big-line-%1 %2").arg(i).arg(bigBody);
            }
            QTRY_VERIFY_WITH_TIMEOUT(stub.countMatching(QStringLiteral("log cap reached")) >= 1, 10000);
            QJsonObject oversized = rollup;
            const QString big(300 * 1024, QLatin1Char('z'));
            oversized.insert(QStringLiteral("note"), big);
            LogShipper::instance().enqueueDiagnostic(QStringLiteral("stream.rollup"), LogLevel::Info, oversized);
            QTRY_COMPARE_WITH_TIMEOUT(rollups(stub).size(), 1, 10000);
            QCOMPARE(stub.countMatching(QStringLiteral("log cap reached")), 1);
            int sentinelAt = -1;
            int rollupAt = -1;
            const QVector<ShippedLine> all = stub.received();
            for (int i = 0; i < all.size(); ++i) {
                if (all.at(i).body.contains(QLatin1String("log cap reached"))) sentinelAt = i;
                if (all.at(i).body == QLatin1String("stream.rollup")) rollupAt = i;
            }
            QVERIFY(sentinelAt >= 0 && rollupAt > sentinelAt);
            QCOMPARE(rollups(stub).first().attrs.value(QStringLiteral("note")).toString().size(), big.size());
        }
    }

    void agedLeftoverLinesAreDroppedAndCountedWhenStartAdoptsThem()
    {
        // The launch record's `dropped_spool_age` is read immediately after
        // `LogShipper::start()` runs (telemetry's `noteLaunch()` comes later in the same
        // `SeatHubTelemetry::start()` chain), so a leftover line that is ALREADY older than
        // `LogSpool::kSpoolMaxAgeDays` has to be counted where it is adopted - otherwise the
        // record reports 0 while startup is holding lines that will never ship, and
        // `spool_lines_adopted` counts them as though they were alive. The rule itself is the
        // existing one: the same 7-day cutoff `takeAll()` has always applied at drain
        // (`log_shipper.h` kSpoolMaxAgeDays), applied here at the earliest moment the line is
        // known dead - no new clock policy, no extra scan.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        // Eight days old - past the 7-day cutoff - and a fresh one beside it, both in one dead
        // process's spool file (4194305 can never be this process's own pid, and no `.lock`
        // companion exists, so adoption takes a fresh lock exactly as for a real leftover).
        appendLeftoverSpoolLine(dir.path(), 4194305, QStringLiteral("aged-leftover-line"),
                                epochSecondsNow() - 8.0 * 24.0 * 3600.0);
        appendLeftoverSpoolLine(dir.path(), 4194305, QStringLiteral("fresh-leftover-line"),
                                epochSecondsNow());

        StubHandOff stub;
        StopShipperOnScopeExit stopGuard;
        LogShipper::instance().setSpoolDirectoryForTests(dir.path());
        LogShipper::instance().start([&stub](const ShippedLine& line) { return stub(line); });

        // Both are adopted, and the aged one is already counted as dropped the moment start()
        // returns - before any drain has run.
        QCOMPARE(LogShipper::instance().adoptedSpoolLines(), 2);
        QCOMPARE(LogShipper::instance().droppedSpoolAgeCount(), 1);

        // The fresh leftover still ships; the aged one never does.
        LogShipper::instance().setCanShip(true);
        QTRY_VERIFY_WITH_TIMEOUT(stub.countMatching(QStringLiteral("fresh-leftover-line")) == 1,
                                 10000);
        QTest::qWait(300);
        QCOMPARE(stub.countMatching(QStringLiteral("aged-leftover-line")), 0);

        // And the counter never counts the same line twice (the aged one is not in the spool for
        // a later drain to drop again).
        QCOMPARE(LogShipper::instance().droppedSpoolAgeCount(), 1);
    }

private:
    QString m_appPath;
};

int main(int argc, char* argv[])
{
    if (argc > 2 && std::strcmp(argv[1], "--leftover-child") == 0) {
        return runLeftoverChild(QString::fromLocal8Bit(argv[2]));
    }

    QCoreApplication app(argc, argv);
    TstLogShipper testCase;
    return QTest::qExec(&testCase, argc, argv);
}

#include "tst_log_shipper.moc"
