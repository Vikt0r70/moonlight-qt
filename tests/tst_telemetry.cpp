/*****************************************************************************
 * SeatHub fork - sentry-native crash reporting tests (06.3.1 D-01, D-02, D-05).
 *
 * This suite exercises the real sentry-native + crashpad stack, not a mock of it: a child
 * process crashes for real (a null write through a volatile pointer), and the parent's own fake
 * Sentry endpoint (a plain QTcpServer) receives the minidump POST crashpad's out-of-process
 * handler sends. The two things this suite substitutes for the real thing are the ingest
 * endpoint (a loopback listener instead of sentry.io) and the handler folder (a temp copy
 * holding crashpad_handler.exe alone, so these tests never register a WER helper-module value on
 * the machine that runs them - see theTestHandlerFolderHasNoWerModule() below).
 *
 * This process runs in two different roles, chosen by its own first argument:
 *   - `tst_telemetry --crash-child <dsn> <db> <handler>`: calls SeatHubTelemetry::startWith()
 *     with those exact values, then crashes with a null write. Used for the "a real crash reaches
 *     the listener" and "a no-DSN crash stays pending" halves of the behaviour list.
 *   - `tst_telemetry --start-child <dsn> <db> <handler>`: calls startWith() with a DSN against an
 *     EXISTING database directory (one a `--crash-child` run with no DSN already crashed into),
 *     then stays alive for a few seconds before exiting normally - long enough for the pending
 *     report's upload to complete before its own handler exits with it (crashpad_handler.exe does
 *     not outlive its app, SPIKE T8a).
 *   - no matching argument: the normal QTest run.
 *
 * Neither child branch constructs a QCoreApplication, matching the production call site
 * (app/main.cpp calls SeatHubTelemetry::start() before QCoreApplication exists). Neither child
 * branch, nor the parent test process, ever calls SeatHubTelemetry::start() itself - only
 * startWith(), with explicit test-only Options - so the real %LOCALAPPDATA%\Seven Hills\SeatHub\
 * crash-db and the real %TEMP%\SeatHub-*.dmp legacy dumps are never touched by this suite.
 *
 * Build recipe (nothing is on PATH machine-wide - Qt and MSVC are both absolute):
 *   call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
 *   set PATH=C:\Qt\6.11.2\msvc2022_64\bin;%PATH%
 *   cd tests && qmake tst_telemetry.pro && jom && tst_telemetry.exe -o tst_telemetry-out.txt,txt
 *****************************************************************************/

#include <QtTest>
#include "seathub/update_retry_state.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSettings>
#include <QStandardPaths>
#include <QStringList>
#include <QSet>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

#include <cstdio>
#include <cstring>
#include <memory>
#include <stdexcept>

#include "seathub/token_store.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

// Plan 21: `telemetry.h` now includes `log_shipper.h`, which includes `log_tee.h`, which includes
// <SDL.h> - and <SDL.h> otherwise `#define`s `main` to `SDL_main` on Windows, which would rename
// this file's own `main()` (below) out from under the linker (the same fix `tst_log_tee.cpp` and
// `tst_log_shipper.cpp` use for the same reason - neither of THOSE files pulled SDL in through
// telemetry.h before this plan, so this file never needed the fix until now).
#define SDL_MAIN_HANDLED

#include "seathub/telemetry.h"
#include "seathub/stream_quality_sampler.h"
#include <QEventLoop>
#include <QTimer>
#include "seathub/pairing_controller.h"
#include "seathub/error_map.h"
#include "hostile_fixtures.h"

#ifndef SEATHUB_SENTRY_BIN_DIR
#error "SEATHUB_SENTRY_BIN_DIR must be defined by the .pro file (the sentry-native install's bin folder)"
#endif
#ifndef FORK_ROOT
#error "FORK_ROOT must be defined by the .pro file (the fork's repository root)"
#endif

namespace {

// --- the two child roles ------------------------------------------------------------------

/// Builds the Options a child call uses from its own argv, so both child roles share one parser.
SeatHubTelemetry::Options optionsFromChildArgs(int argc, char* argv[])
{
    SeatHubTelemetry::Options options;
    // argv[0] = exe, argv[1] = "--crash-child" or "--start-child",
    // argv[2] = dsn (may be empty), argv[3] = db dir, argv[4] = handler path.
    options.dsn = argc > 2 ? QString::fromLocal8Bit(argv[2]) : QString();
    options.databaseDir = argc > 3 ? QString::fromLocal8Bit(argv[3]) : QString();
    options.handlerPath = argc > 4 ? QString::fromLocal8Bit(argv[4]) : QString();
    options.environment = QStringLiteral("test");
    options.release = QStringLiteral("tst_telemetry@0.0.0");
    return options;
}

int runCrashChild(int argc, char* argv[])
{
    // A child whose handler failed to launch must never raise a WER dialog that hangs the test
    // runner - crashpad's own filter still catches the crash regardless of this flag.
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);

    const SeatHubTelemetry::Options options = optionsFromChildArgs(argc, argv);
    SeatHubTelemetry::startWith(options);

    volatile int* crashPointer = nullptr;
    *crashPointer = 42;
    return 0; // unreachable
}

int runStartChild(int argc, char* argv[])
{
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);

    const SeatHubTelemetry::Options options = optionsFromChildArgs(argc, argv);
    SeatHubTelemetry::startWith(options);

    // The handler does not outlive its app (SPIKE T8a: about 1 s after the app dies). Stay alive
    // long enough for the pending report's upload to finish first.
    ::Sleep(8000);
    return 0;
}

// --- Plan 15's own two child roles ---------------------------------------------------------
//
// Both share `optionsFromChildArgs()`'s db/handler positions, but always start with an EMPTY dsn
// (the scenario both behaviours are about: "a process started without a DSN"), and drive the DSN
// in only through `SeatHubTelemetry::applyHandout()`, exactly as `SeatHubClient` will in Task 2.

/// `tst_telemetry --handout-child <db> <handler> <dsn> <environment>`: starts with no DSN, applies
/// one handout (the one re-init this process ever performs), then crashes. Proves the tracer's
/// whole chain: no-DSN start -> handout -> re-init -> cache written -> crash uploads through the
/// new handler.
int runHandoutChild(int argc, char* argv[])
{
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);

    SeatHubTelemetry::Options options;
    options.databaseDir = argc > 2 ? QString::fromLocal8Bit(argv[2]) : QString();
    options.handlerPath = argc > 3 ? QString::fromLocal8Bit(argv[3]) : QString();
    options.environment = QStringLiteral("test");
    options.release = QStringLiteral("tst_telemetry@0.0.0");
    options.dsn = QString(); // the scenario: this process starts with no DSN at all.
    SeatHubTelemetry::startWith(options);

    SeatHubTelemetry::Handout handout;
    handout.dsn = argc > 4 ? QString::fromLocal8Bit(argv[4]) : QString();
    handout.environment = argc > 5 ? QString::fromLocal8Bit(argv[5]) : QStringLiteral("test");
    handout.logs = true;
    SeatHubTelemetry::applyHandout(handout);

    volatile int* crashPointer = nullptr;
    *crashPointer = 42;
    return 0; // unreachable
}

/// `tst_telemetry --rotation-child <db> <handler> <dsn1> <dsn2>`: starts with no DSN, adopts
/// `dsn1` (the one re-init), then applies `dsn2` (a rotation - only the cache changes), prints
/// `INIT_COUNT=<n> CLOSE_COUNT=<n>` to stdout, then crashes. Proves there is no second re-init and
/// no second `sentry_close()` for a later handout in the same run (C.3 rule 2, prohibition 1).
int runRotationChild(int argc, char* argv[])
{
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);

    SeatHubTelemetry::Options options;
    options.databaseDir = argc > 2 ? QString::fromLocal8Bit(argv[2]) : QString();
    options.handlerPath = argc > 3 ? QString::fromLocal8Bit(argv[3]) : QString();
    options.environment = QStringLiteral("test");
    options.release = QStringLiteral("tst_telemetry@0.0.0");
    options.dsn = QString();
    SeatHubTelemetry::startWith(options);

    SeatHubTelemetry::Handout first;
    first.dsn = argc > 4 ? QString::fromLocal8Bit(argv[4]) : QString();
    first.environment = QStringLiteral("test");
    first.logs = true;
    SeatHubTelemetry::applyHandout(first);

    SeatHubTelemetry::Handout second;
    second.dsn = argc > 5 ? QString::fromLocal8Bit(argv[5]) : QString();
    second.environment = QStringLiteral("test");
    second.logs = true;
    SeatHubTelemetry::applyHandout(second);

    std::fprintf(stdout, "INIT_COUNT=%d CLOSE_COUNT=%d\n", SeatHubTelemetry::initCallCount(),
                 SeatHubTelemetry::closeCallCount());
    std::fflush(stdout);

    volatile int* crashPointer = nullptr;
    *crashPointer = 42;
    return 0; // unreachable
}

/// `tst_telemetry --identity-reinit-child <db> <handler> <dsn> <environment>`: starts with no DSN,
/// sets every identity value (user/session/host/trace) BEFORE applying the handout - CR-01's exact
/// scenario (a customer's first Play on a fresh install, where setUser()/setSession()/setTrace()
/// all ran before the first accepted DSN handout triggers `adoptFirstDsn()`'s
/// `sentry_close()`/`sentry_init()`) - then captures a plain test message event (never a crash: a
/// crash's own minidump upload is gzipped/msgpack-encoded by crashpad's OUT-OF-PROCESS handler,
/// which this suite cannot decode; a plain `sentry_capture_event()` goes out through the SDK's own
/// envelope transport instead, uncompressed in this fork's pinned build, exactly like the log
/// envelope tests above).
int runIdentityReinitChild(int argc, char* argv[])
{
    SeatHubTelemetry::Options options;
    options.databaseDir = argc > 2 ? QString::fromLocal8Bit(argv[2]) : QString();
    options.handlerPath = argc > 3 ? QString::fromLocal8Bit(argv[3]) : QString();
    options.environment = QStringLiteral("test");
    options.release = QStringLiteral("tst_telemetry@0.0.0");
    options.dsn = QString(); // the scenario: this process starts with no DSN at all.
    SeatHubTelemetry::startWith(options);

    SeatHubTelemetry::setUser(QStringLiteral("acct-reinit-test"));
    SeatHubTelemetry::setSession(QStringLiteral("session-reinit-test"),
                                 QStringLiteral("host-reinit-test"));
    SeatHubTelemetry::setTrace(QStringLiteral("trace-reinit-test"));

    SeatHubTelemetry::Handout handout;
    handout.dsn = argc > 4 ? QString::fromLocal8Bit(argv[4]) : QString();
    handout.environment = argc > 5 ? QString::fromLocal8Bit(argv[5]) : QStringLiteral("test");
    handout.logs = true;
    SeatHubTelemetry::applyHandout(handout); // triggers the one re-init (adoptFirstDsn()).

    SeatHubTelemetry::captureTestMessageForTests(QStringLiteral("identity-reinit-marker"));

    // There is no sentry_flush() available outside telemetry.cpp (the one TU with sentry.h) - stay
    // alive long enough for the SDK's own background transport to send the envelope before exit.
    ::Sleep(3000);
    return 0;
}

/// `tst_telemetry --test-crash-child <db> <handler> <dsn>`: starts with `dsn` already in place
/// (Task 3 is about the switch, not the handout path Task 1 already covers), then calls
/// `SeatHubTelemetry::maybeTestCrash()` exactly once. `SEATHUB_TEST_CRASH` is read from this
/// process's own environment - the parent sets or removes it explicitly before starting this
/// child (`QProcess::setProcessEnvironment()`), so a developer's own shell can never make this
/// test flaky. Returns 0 when the switch does not crash this process (unset, empty, or any value
/// other than `1`/`fastfail`/`qfatal`).
int runTestCrashChild(int argc, char* argv[])
{
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);

    SeatHubTelemetry::Options options;
    options.databaseDir = argc > 2 ? QString::fromLocal8Bit(argv[2]) : QString();
    options.handlerPath = argc > 3 ? QString::fromLocal8Bit(argv[3]) : QString();
    options.dsn = argc > 4 ? QString::fromLocal8Bit(argv[4]) : QString();
    options.environment = QStringLiteral("test");
    options.release = QStringLiteral("tst_telemetry@0.0.0");
    SeatHubTelemetry::startWith(options);

    SeatHubTelemetry::maybeTestCrash();
    return 0; // reached whenever the switch does not crash this process
}

// --- Plan 21 (D-14): the real LogShipper hand-off, against a loopback DSN -------------------

/// `tst_telemetry --logs-child <dsn> <db> <handler> <spool-dir> <gate>`: wires the REAL
/// production hand-off (`SeatHubTelemetry::logShipperHandOff()`) onto a `LogShipper` this child
/// drives itself - `startWith()`, unlike `start()`, never touches `LogShipper`
/// (`logShipperHandOff()`'s own header comment), so this role does that wiring by hand, against a
/// temp spool directory the parent's `QTemporaryDir` owns. `gate` is `"signed-in"` (calls
/// `setUser()` before the handout, so `canShip` - `signedIn() && logsEnabled()` - goes true) or
/// `"signed-out"` (never signs in, so `canShip` stays false even though the handout's `dsn` and
/// `logs: true` are otherwise identical) - proving the SAME gating `SeatHubClient` relies on,
/// through the real `setUser()`/`applyHandout()` calls, not a direct `LogShipper::setCanShip()`
/// bypass. Stays alive past the logs batcher's own 5000ms flush interval
/// (`sentry_logs.c`'s `SENTRY_BATCHER_FLUSH_INTERVAL_MS`) only for the signed-in gate - there is
/// no `sentry_flush()` call available outside `telemetry.cpp`, the one translation unit that
/// includes `sentry.h`.
int runLogsChild(int argc, char* argv[])
{
    const SeatHubTelemetry::Options options = optionsFromChildArgs(argc, argv);
    const QString spoolDir = argc > 5 ? QString::fromLocal8Bit(argv[5]) : QString();
    const QString gate = argc > 6 ? QString::fromLocal8Bit(argv[6]) : QStringLiteral("signed-in");

    LogTee::install();
    LogShipper::instance().setSpoolDirectoryForTests(spoolDir);
    LogShipper::instance().start(SeatHubTelemetry::logShipperHandOff());
    SeatHubTelemetry::startWith(options);
    SeatHubTelemetry::setSession(QStringLiteral("session-logs-child"), QString());

    if (gate == QStringLiteral("signed-in")) {
        SeatHubTelemetry::setUser(QStringLiteral("acct-logs-child"));
    }
    // Either way: a DSN already in use (via `startWith()` above) and a `logs: true` handout - the
    // gate's only variable is whether `setUser()` ran.
    SeatHubTelemetry::Handout handout;
    handout.dsn = options.dsn;
    handout.environment = QStringLiteral("test");
    handout.logs = true;
    SeatHubTelemetry::applyHandout(handout);

    qInfo() << "logs-child-line-marker";

    LogShipper::instance().drainBeforeSignOut();
    if (gate == QStringLiteral("signed-in")) {
        ::Sleep(6000);
    }
    LogShipper::instance().stop();
    return 0;
}

// --- Plan 09 (ADR-0072): the diagnostic lane's own child role -----------------------------

/// `tst_telemetry --diag-child <scenario> <dsn> <db> <handler> <spool-dir> <run-state-dir>`:
/// one fresh process per scenario, so each assertion below is about a new SDK, a new shipper and
/// a new gate - the state the three kill switches and the launch record are actually about.
///
/// Scenarios: `play-step` (one structured `play.step`, with the PIN sentinel present ONLY in a
/// local `engineError`-shaped string the emission never receives), `step-metric` (one
/// `seathub.play.step_result` + `seathub.play.step_duration` while signed in with a session, a
/// host and a trace), `flush` (one line, then a timed `flush(2000)` reported on stdout),
/// `launch` (the `client.telemetry` launch record), and the three `kill-*` scenarios, which emit
/// a line AND a metric that must produce no envelope at all.
int runDiagChild(int argc, char* argv[])
{
    QCoreApplication application(argc, argv);
    const QString scenario = argc > 2 ? QString::fromLocal8Bit(argv[2]) : QString();
    const QString dsn = argc > 3 ? QString::fromLocal8Bit(argv[3]) : QString();
    const QString dbDir = argc > 4 ? QString::fromLocal8Bit(argv[4]) : QString();
    const QString handler = argc > 5 ? QString::fromLocal8Bit(argv[5]) : QString();
    const QString spoolDir = argc > 6 ? QString::fromLocal8Bit(argv[6]) : QString();
    const QString runStateDir = argc > 7 ? QString::fromLocal8Bit(argv[7]) : QString();

    if (scenario.startsWith(QLatin1String("sdk-offline-"))) {
        // AppDataLocation has no production override. Give this test child a
        // path-valued application suffix that resolves into its own temp profile,
        // and verify the result before any cache write; never touch the shared sandbox.
        const QString profile = runStateDir + QStringLiteral("/profile");
        const QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        QCoreApplication::setApplicationName(QCoreApplication::applicationName()
            + QLatin1Char('/') + QDir(base).relativeFilePath(profile));
        if (QDir::cleanPath(TokenStore::defaultDirectory()) != QDir::cleanPath(profile)) return 3;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, profile);
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, profile);
    }

    SeatHubTelemetry::Options options;
    options.databaseDir = dbDir;
    options.handlerPath = handler;
    options.environment = QStringLiteral("test");
    options.release = QStringLiteral("seathub@0.0.0-diag");
    // The `kill-no-dsn` scenario is the control plane's handout turning telemetry OFF: an empty
    // DSN from the start, which is what an off handout looks like to `startWith()`.
    options.dsn = scenario == QLatin1String("kill-no-dsn") ? QString() : dsn;

    LogTee::install();
    LogShipper::instance().setSpoolDirectoryForTests(spoolDir);
    LogShipper::instance().start(SeatHubTelemetry::logShipperHandOff());
    SeatHubTelemetry::setRunStateDirectoryForTests(runStateDir);
    SeatHubTelemetry::startWith(options);
    SeatHubTelemetry::setSession(QStringLiteral("session-diag-child"),
                                 QStringLiteral("host-diag-child"));

    SeatHubTelemetry::Handout handout;
    handout.dsn = options.dsn;
    handout.environment = QStringLiteral("test");
    handout.logs = scenario != QLatin1String("kill-logs-false");
    SeatHubTelemetry::applyHandout(handout);

    if (scenario != QLatin1String("kill-signed-out")
        && scenario != QLatin1String("offline-queue")) {
        SeatHubTelemetry::setUser(QStringLiteral("acct-diag-child"));
    }

    QJsonObject stepAttributes;
    stepAttributes.insert(QStringLiteral("step"), QStringLiteral("pair_handshake"));
    stepAttributes.insert(QStringLiteral("outcome"), QStringLiteral("failed"));
    stepAttributes.insert(QStringLiteral("failure_class"), QStringLiteral("pin_rejected"));
    stepAttributes.insert(QStringLiteral("attempt"), 1);

    const auto emitStep = [](const QString& step, const QString& outcome,
                             const QString& failureClass, int attempt = 1,
                             const QString& endReason = QString(), int numericDetail = 0) {
        QJsonObject attributes;
        attributes.insert(QStringLiteral("step"), step);
        attributes.insert(QStringLiteral("outcome"), outcome);
        attributes.insert(QStringLiteral("failure_class"), failureClass);
        attributes.insert(QStringLiteral("elapsed_ms"), 23);
        if (attempt > 0) {
            attributes.insert(QStringLiteral("attempt"), attempt);
        }
        if (!endReason.isEmpty()) {
            attributes.insert(QStringLiteral("end_reason"), endReason);
        }
        if (step == QLatin1String("allocate")) {
            attributes.insert(QStringLiteral("http_status"), numericDetail);
        } else if (step == QLatin1String("stream")) {
            attributes.insert(QStringLiteral("engine_error"), numericDetail);
        }
        SeatHubTelemetry::emitDiagnostic(QStringLiteral("play.step"),
                                         outcome == QLatin1String("ok") ? LogLevel::Info
                                                                          : LogLevel::Warning,
                                         attributes);
        SeatHubTelemetry::emitStepMetric(step, outcome, failureClass, 23.0);
    };

    const auto emitStreamDiagnostics = []() {
        qint64 now = 0;
        StreamQualitySampler sampler(nullptr, [&]() { return now; });
        sampler.start(QStringLiteral("diagnostic-play"));
        VideoStats stats;
        stats.renderedFps = OptionalMetric::of(59.0);
        stats.networkDroppedFramePct = OptionalMetric::of(0.42);
        stats.jitterDroppedFramePct = OptionalMetric::of(0.10);
        stats.rttMs = OptionalMetric::of(23.0);
        stats.decodeTimeMs = OptionalMetric::of(3.21);
        stats.queueTimeMs = OptionalMetric::of(1.05);
        stats.renderTimeMs = OptionalMetric::of(2.77);
        stats.hostProcessingAvgMs = OptionalMetric::of(1.6);
        stats.videoWidth = OptionalMetric::of(1920); stats.videoHeight = OptionalMetric::of(1080);
        for (int i = 0; i < 60; ++i) { now = i * 1000; sampler.feed(stats); }
        sampler.noteConnectionStatus(1);
        now = 60000;
        sampler.noteConnectionStatus(0);
        sampler.finish();
        SeatHubTelemetry::emitDiagnostic(QStringLiteral("play.summary"), LogLevel::Info,
            {{"exit_path", "ended"}, {"outcome", "ok"}, {"last_step", "stream"},
             {"failure_class", "graceful"}, {"t_first_frame_ms", 23}, {"stream_s", 60},
             {"rollups", sampler.rollups()}, {"bad_episodes", sampler.badEpisodes()},
             {"bad_seconds", sampler.badSeconds()}, {"sampling_gap_s", sampler.samplingGapS()},
             {"reconnects", 0}, {"cfg_res", "1920x1080"}, {"cfg_fps", 60}, {"cfg_bitrate_kbps", 20000}});
    };

    if (scenario == QLatin1String("rollup") || scenario == QLatin1String("rollup-no-rtt")) {
        StreamQualitySampler sampler;
        sampler.setWindowMs(40);
        sampler.start(QStringLiteral("session-diag-child"));
        VideoStats stats;
        const QString block = QStringLiteral(
            "Video stream: 1920x1080 60.00 FPS (Codec: H264)\n"
            "Incoming frame rate from network: 60.00 FPS\n"
            "Decoding frame rate: 59.98 FPS\n"
            "Rendering frame rate: 59.96 FPS\n"
            "Host processing latency min/max/average: 1.0/2.0/1.6 ms\n"
            "Frames dropped by your network connection: 0.42%\n"
            "Frames dropped due to network jitter: 0.10%\n"
            "Average network latency: %1\n"
            "Average decoding time: 3.21 ms\n"
            "Average frame queue delay: 1.05 ms\n"
            "Average rendering time (including monitor V-sync latency): 2.77 ms\n")
            .arg(scenario == QLatin1String("rollup") ? QStringLiteral("23 ms (variance: 4 ms)")
                                                       : QStringLiteral("N/A"));
        if (!parseVideoStatsBlock(block, &stats)) return 2;
        sampler.feed(stats);
        QEventLoop loop;
        QObject::connect(&sampler, &StreamQualitySampler::rollupEmitted, &loop, &QEventLoop::quit);
        QTimer::singleShot(5000, &loop, &QEventLoop::quit);
        loop.exec();
        sampler.finish();
        if (sampler.rollups() != 1) return 3;
    }
    else if (scenario == QLatin1String("rig-tee")) {
        LogShipper::setRedactions({QStringLiteral("203.0.113.77")});
        qInfo() << "Executing request: https://203.0.113.77:47984/serverinfo";
        qWarning() << "Host 203.0.113.77 not found (Error 3)";
        qInfo() << "Connecting to 203.0.113.77:47989";
        LogShipper::clearRedactions();
    }
    else if (scenario == QLatin1String("customer-address")) {
        // T020/SC7: the customer's own address, with no rig literal set at all - the ordinary
        // case, where the client dials someone else's rig. Body forms and attribute forms both
        // reach the real Sentry envelope, which is the copy that leaves the machine.
        qInfo() << "Executing request: https://203.0.113.7:47984/serverinfo";
        qInfo() << "peer [2001:db8::5]:47989 session session-cust-1";
        QJsonObject attributes = stepAttributes;
        attributes.insert(QStringLiteral("address"), QStringLiteral("203.0.113.7"));
        attributes.insert(QStringLiteral("endpoint"), QStringLiteral("203.0.113.7:47984"));
        attributes.insert(QStringLiteral("peer"), QStringLiteral("2001:db8::5"));
        attributes.insert(QStringLiteral("port"), 47989);
        SeatHubTelemetry::emitDiagnostic(QStringLiteral("play.step from 203.0.113.7"),
                                         LogLevel::Warning, attributes);
    }
    else if (scenario == QLatin1String("play-step")) {
        // ADR-0072 item 2: the local diagnostic a real failure would carry, PIN and all. It is
        // built HERE and handed to nothing - the emission below receives only vocabulary tokens
        // and numbers, which is exactly what the assertion on the other side proves.
        const QString engineError = QStringLiteral("the rig rejected the pairing PIN 4821");
        QJsonObject attributes = stepAttributes;
        attributes.insert(QStringLiteral("elapsed_ms"), 812);
        SeatHubTelemetry::emitDiagnostic(QStringLiteral("play.step"), LogLevel::Warning,
                                         attributes);
        if (engineError.isEmpty()) { // never true: keeps the sentinel in scope, not in the emission
            return 1;
        }
    }
    else if (scenario == QLatin1String("step-metric")) {
        SeatHubTelemetry::setTrace(QStringLiteral("trace-diag-child"));
        SeatHubTelemetry::emitStepMetric(QStringLiteral("pair_handshake"),
                                         QStringLiteral("failed"),
                                         QStringLiteral("pin_rejected"), 812.0);
    }
    else if (scenario == QLatin1String("flush")) {
        SeatHubTelemetry::emitDiagnostic(QStringLiteral("play.step"), LogLevel::Warning,
                                         stepAttributes);
    }
    else if (scenario == QLatin1String("launch")) {
        SeatHubTelemetry::noteLaunch();
    }
    else if (scenario == QLatin1String("hostile-all")) {
        PairingTarget target;
        target.sessionId = QStringLiteral("session-hostile");
        target.hostAddress = QString::fromLatin1(HostileFixtures::RigAddress);
        target.httpsPort = 48010;
        target.pairingPin = QString::fromLatin1(HostileFixtures::Pin);
        SeatHubFailure failure;
        failure.error = QStringLiteral("Host %1 not found").arg(target.hostAddress);
        failure.diagnostic = QStringLiteral("PIN %1, %2, %3")
                                 .arg(target.pairingPin, QString::fromLatin1(HostileFixtures::Email),
                                      QString::fromLatin1(HostileFixtures::Phone));
        const QString rawNetworkText = QStringLiteral("Host %1 not found").arg(target.hostAddress);
        const QString pem = QString::fromLatin1(HostileFixtures::PemHeader);
        const QString pairingSecret = QString::fromLatin1(HostileFixtures::PairingSecret);
        const QString responseFragment = QString::fromLatin1(HostileFixtures::ResponseFragment);
        const std::runtime_error exception(
            QStringLiteral("Bearer %1").arg(QString::fromLatin1(HostileFixtures::Bearer))
                .toUtf8().constData());
        if (target.hostAddress != QString::fromLatin1(HostileFixtures::RigAddress)
            || target.httpsPort != 48010 || failure.diagnostic.isEmpty()
            || !rawNetworkText.contains(target.hostAddress) || pem.isEmpty()
            || pairingSecret.isEmpty() || responseFragment.isEmpty()
            || !QString::fromUtf8(exception.what()).contains(QString::fromLatin1(HostileFixtures::Bearer))) {
            return 2;
        }

        SeatHubTelemetry::setTrace(QStringLiteral("trace-hostile"));
        const QList<QPair<QString, QString>> outcomes = {
            {QStringLiteral("allocate"), QStringLiteral("refused_balance")},
            {QStringLiteral("rig_wait"), QStringLiteral("server_ended")},
            {QStringLiteral("pair_authorize"), QStringLiteral("unreachable_deadline")},
            {QStringLiteral("pair_server_info"), QStringLiteral("net_timeout")},
            {QStringLiteral("pair_handshake"), QStringLiteral("pin_rejected")},
            {QStringLiteral("engine_prepare"), QStringLiteral("no_app")},
            {QStringLiteral("engine_connect"), QStringLiteral("rtsp_handshake")},
            {QStringLiteral("stream"), QStringLiteral("no_video_frame")},
            {QStringLiteral("teardown"), QStringLiteral("failed_auth")},
        };
        for (const auto& item : outcomes) {
            emitStep(item.first, QStringLiteral("failed"), item.second, 1,
                     item.first == QLatin1String("rig_wait")
                         ? QStringLiteral("READINESS_TIMEOUT") : QString(),
                     item.first == QLatin1String("allocate") ? 402
                         : item.first == QLatin1String("stream") ? -101 : 0);
        }
        emitStep(QStringLiteral("pair_handshake"), QStringLiteral("ok"),
                 QStringLiteral("in_progress"), 2);
        emitStreamDiagnostics();
        SeatHubTelemetry::noteLaunch();
    }
    else if (scenario == QLatin1String("offline-queue")
             || scenario == QLatin1String("sdk-offline-queue")) {
        QElapsedTimer emission;
        emission.start();
        emitStep(QStringLiteral("pair_handshake"), QStringLiteral("failed"),
                 QStringLiteral("pin_rejected"));
        emitStreamDiagnostics();
        fprintf(stdout, "EMISSION_MS=%lld\n", static_cast<long long>(emission.elapsed()));
    }
    else if (scenario == QLatin1String("offline-drain")
             || scenario == QLatin1String("sdk-offline-drain")) {
        // Startup adopts the previous process's spool before this scenario reaches the exit drain.
        SeatHubTelemetry::noteLaunch();
    }
    else if (scenario.startsWith(QLatin1String("kill-"))) {
        // Both lanes at once: the kill switch has to reach the diagnostic line (the shipper's
        // own gate) and the metric (`before_send_metric`'s atomic gate) or one of them would
        // still report while telemetry is off.
        SeatHubTelemetry::emitDiagnostic(QStringLiteral("play.step"), LogLevel::Warning,
                                         stepAttributes);
        SeatHubTelemetry::emitStepMetric(QStringLiteral("pair_handshake"),
                                         QStringLiteral("failed"),
                                         QStringLiteral("pin_rejected"), 812.0);
        emitStreamDiagnostics();
    }

    LogShipper::instance().drainBeforeSignOut();
    // The SDK-offline scenarios need one real, FAILED WinHTTP request to finish before this process
    // exits. The send to a closed loopback port takes ~2.1 s (four measured runs: 2163, 2187, 2205 ms
    // until db/cache appeared) before `WinHttpSendRequest` reports the failure, because the client
    // opens with WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
    // (build/sentry-native-0.17.1/src/src/transports/sentry_http_transport_winhttp.c:128) and that
    // proxy resolution costs about that long here; its own resolve/connect timeouts are 15 s (:148).
    // At the old 2000 ms budget `flush()` expired every time, and the cache write - the
    // `sentry__retry_enqueue()` that lands `db/cache/<ts>-00-<uuid>.envelope`
    // (src/sentry_retry.c:345-367) - only happened because the child lingered a few tens of ms past
    // the flush. This child never calls `sentry_close()` (the product never does, telemetry.cpp:936),
    // so an envelope still in flight when it exits is lost, and a second envelope is sent only after
    // the first returns. 15000 covers the transport's own timeouts; the parent requires FLUSH_OK=1.
    const bool offlineSdk = scenario == QLatin1String("sdk-offline-queue")
        || scenario == QLatin1String("sdk-offline-drain");
    const uint64_t flushBudgetMs = offlineSdk ? 15000 : 2000;
    const qint64 flushStartedAt = QDateTime::currentMSecsSinceEpoch();
    const bool flushed = SeatHubTelemetry::flush(flushBudgetMs);
    const qint64 flushElapsed = QDateTime::currentMSecsSinceEpoch() - flushStartedAt;
    // The parent reads this for every scenario: `flush` must return inside its 2000 ms budget, and
    // the offline scenarios must return true before the cache is read.
    fprintf(stdout, "FLUSH_MS=%lld FLUSH_OK=%d\n", static_cast<long long>(flushElapsed),
            flushed ? 1 : 0);
    fflush(stdout);
    LogShipper::instance().stop();
    // A marker after the one call that can block on another thread, so a parent that reports a
    // child "still running" can tell where it stopped rather than guessing.
    fprintf(stdout, "STOPPED=1\n");
    fflush(stdout);
    return 0;
}

// --- the fake Sentry endpoint --------------------------------------------------------------

/// The loopback port the offline tests point a DSN at: nothing accepts a connection on it now, and
/// nothing can appear on it while the child runs. The candidates sit below the Windows dynamic port
/// range (49152-65535 by default), so no other process's `listen(0)` is handed one in between.
/// `listen(0)` + `close()`, the shape the older offline test uses, returns its port to that dynamic
/// range: a process that claims it in the gap turns the expected network failure into an HTTP
/// answer, which caches nothing (`cache_keep` is unset), or into a silent listener that stalls the
/// send past the flush budget. Only "nothing accepts the connect" is checked, never the error code:
/// this Qt/Windows build answers a refused loopback connect with `SocketTimeoutError`, so the code
/// proves nothing about the peer.
bool findUnusedLoopbackPort(quint16* port)
{
    for (quint16 candidate = 4711; candidate <= 4781; ++candidate) {
        QTcpSocket probe;
        probe.connectToHost(QHostAddress::LocalHost, candidate);
        const bool connected = probe.waitForConnected(500);
        probe.abort();
        if (!connected) {
            *port = candidate;
            return true;
        }
    }
    return false;
}

/// Wires `server` to answer every request with `200 {}` and record the request line's path in
/// `receivedPaths`. Only the request line is parsed - crashpad's real POST bodies are chunked and
/// gzip-encoded envelopes/multipart, and this suite only needs to know which endpoint the handler
/// reached, not to decode what it sent.
void wireFakeSentryListener(QTcpServer* server, QStringList* receivedPaths)
{
    QObject::connect(server, &QTcpServer::newConnection, server, [server, receivedPaths]() {
        while (QTcpSocket* socket = server->nextPendingConnection()) {
            auto buffer = std::make_shared<QByteArray>();
            auto responded = std::make_shared<bool>(false);
            QObject::connect(socket, &QTcpSocket::readyRead, socket,
                              [socket, buffer, responded, receivedPaths]() {
                *buffer += socket->readAll();
                if (*responded) {
                    return;
                }
                const int headerEnd = buffer->indexOf("\r\n\r\n");
                if (headerEnd < 0) {
                    return;
                }
                const int lineEnd = buffer->indexOf("\r\n");
                const QString requestLine = QString::fromLatin1(buffer->left(lineEnd));
                const QStringList parts = requestLine.split(QLatin1Char(' '));
                if (parts.size() >= 2) {
                    receivedPaths->append(parts.at(1));
                }
                *responded = true;
                static const QByteArray body = QByteArrayLiteral("{}");
                QByteArray response = QByteArrayLiteral("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                                                         "Content-Length: ") + QByteArray::number(body.size())
                    + QByteArrayLiteral("\r\nConnection: close\r\n\r\n") + body;
                socket->write(response);
                socket->flush();
                socket->disconnectFromHost();
            });
            QObject::connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
        }
    });
}

/// Wires `server` to answer every request `200 {}` only once the FULL body (per its own
/// `Content-Length` header) has arrived, and stores it in `*envelopeBody` -
/// `wireFakeSentryListener()` above answers as soon as the headers end, which would truncate an
/// envelope this suite actually needs to parse. Safe to parse directly, never gzipped: this
/// fork's pinned sentry-native build has `SENTRY_TRANSPORT_COMPRESSION:BOOL=OFF`
/// (`build/sentry-native-0.17.1/build/CMakeCache.txt`).
void wireLogEnvelopeListener(QTcpServer* server, QByteArray* envelopeBody)
{
    QObject::connect(server, &QTcpServer::newConnection, server, [server, envelopeBody]() {
        while (QTcpSocket* socket = server->nextPendingConnection()) {
            auto buffer = std::make_shared<QByteArray>();
            auto responded = std::make_shared<bool>(false);
            QObject::connect(socket, &QTcpSocket::readyRead, socket,
                              [socket, buffer, responded, envelopeBody]() {
                *buffer += socket->readAll();
                if (*responded) {
                    return;
                }
                const int headerEnd = buffer->indexOf("\r\n\r\n");
                if (headerEnd < 0) {
                    return;
                }
                qint64 contentLength = 0;
                for (const QByteArray& line : buffer->left(headerEnd).split('\n')) {
                    const QByteArray trimmed = line.trimmed();
                    if (trimmed.toLower().startsWith("content-length:")) {
                        contentLength = trimmed.mid(trimmed.indexOf(':') + 1).trimmed().toLongLong();
                        break;
                    }
                }
                const int bodyStart = headerEnd + 4;
                if (buffer->size() - bodyStart < contentLength) {
                    return; // more body still to arrive
                }
                *envelopeBody = buffer->mid(bodyStart, static_cast<int>(contentLength));
                *responded = true;
                static const QByteArray body = QByteArrayLiteral("{}");
                QByteArray response = QByteArrayLiteral("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                                                         "Content-Length: ") + QByteArray::number(body.size())
                    + QByteArrayLiteral("\r\nConnection: close\r\n\r\n") + body;
                socket->write(response);
                socket->flush();
                socket->disconnectFromHost();
            });
            QObject::connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
        }
    });
}

/// One "log" envelope item's first entry, per `sentry__envelope_add_logs()`
/// (`sentry_envelope.c`/`sentry_logs.c`): the envelope is `{envelope headers}\n{item
/// headers}\n{item payload}` (repeated per item, `SENTRY_TRANSPORT_COMPRESSION` off means never
/// gzipped in this build), the item header's own `length` field is exactly the payload's byte
/// count, and the payload itself is `{"items":[{...one log object per sentry_log() call batched
/// into this envelope...}]}`.
struct ParsedLogItem
{
    bool found = false;
    QString body;
    QString level;
    QJsonObject attributes;
    QJsonValue timestamp;
};

ParsedLogItem parseFirstLogItem(const QByteArray& envelopeBody)
{
    ParsedLogItem result;
    int pos = envelopeBody.indexOf('\n');
    if (pos < 0) {
        return result;
    }
    pos += 1; // past the envelope's own header line

    while (pos < envelopeBody.size()) {
        const int headerLineEnd = envelopeBody.indexOf('\n', pos);
        if (headerLineEnd < 0) {
            break;
        }
        QJsonParseError error;
        const QJsonObject itemHeader =
            QJsonDocument::fromJson(envelopeBody.mid(pos, headerLineEnd - pos), &error).object();
        if (error.error != QJsonParseError::NoError) {
            break;
        }
        const qint64 length = itemHeader.value(QStringLiteral("length")).toVariant().toLongLong();
        const QString type = itemHeader.value(QStringLiteral("type")).toString();
        pos = headerLineEnd + 1;
        const QByteArray payload = envelopeBody.mid(pos, static_cast<int>(length));
        pos += static_cast<int>(length);
        if (pos < envelopeBody.size() && envelopeBody.at(pos) == '\n') {
            ++pos; // the next item's own leading newline
        }

        if (type == QStringLiteral("log")) {
            const QJsonObject logsObject = QJsonDocument::fromJson(payload).object();
            const QJsonArray items = logsObject.value(QStringLiteral("items")).toArray();
            if (!items.isEmpty()) {
                const QJsonObject firstLog = items.first().toObject();
                result.found = true;
                result.body = firstLog.value(QStringLiteral("body")).toString();
                result.level = firstLog.value(QStringLiteral("level")).toString();
                result.attributes = firstLog.value(QStringLiteral("attributes")).toObject();
                return result;
            }
        }
    }
    return result;
}

/// Like `wireLogEnvelopeListener()` but keeps EVERY envelope instead of the last one written:
/// plan 09's runs send more than one (the launch record, the `play.step` and the metrics can
/// each arrive as their own request), and a test that has to prove "zero envelopes" or find one
/// item among several cannot do it through a single overwritten buffer. Same body-complete rule,
/// same `Connection: close` answer - one request per connection, so nothing is ever concatenated.
void wireEnvelopeCollector(QTcpServer* server, QList<QByteArray>* envelopes,
                           QList<QByteArray>* requestHeaders = nullptr)
{
    QObject::connect(server, &QTcpServer::newConnection, server,
                     [server, envelopes, requestHeaders]() {
        while (QTcpSocket* socket = server->nextPendingConnection()) {
            auto buffer = std::make_shared<QByteArray>();
            auto responded = std::make_shared<bool>(false);
            QObject::connect(socket, &QTcpSocket::readyRead, socket,
                              [socket, buffer, responded, envelopes, requestHeaders]() {
                                 *buffer += socket->readAll();
                                 if (*responded) {
                                     return;
                                 }
                                 const int headerEnd = buffer->indexOf("\r\n\r\n");
                                 if (headerEnd < 0) {
                                     return;
                                 }
                                 qint64 contentLength = 0;
                                 for (const QByteArray& line : buffer->left(headerEnd).split('\n')) {
                                     const QByteArray trimmed = line.trimmed();
                                     if (trimmed.toLower().startsWith("content-length:")) {
                                         contentLength = trimmed.mid(trimmed.indexOf(':') + 1)
                                                             .trimmed()
                                                             .toLongLong();
                                         break;
                                     }
                                 }
                                 const int bodyStart = headerEnd + 4;
                                 if (buffer->size() - bodyStart < contentLength) {
                                     return;
                                 }
                                  envelopes->append(
                                      buffer->mid(bodyStart, static_cast<int>(contentLength)));
                                  if (requestHeaders) {
                                      requestHeaders->append(buffer->left(headerEnd));
                                  }
                                 *responded = true;
                                 static const QByteArray body = QByteArrayLiteral("{}");
                                 QByteArray response
                                     = QByteArrayLiteral("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                                                        "Content-Length: ")
                                     + QByteArray::number(body.size())
                                     + QByteArrayLiteral("\r\nConnection: close\r\n\r\n") + body;
                                 socket->write(response);
                                 socket->flush();
                                 socket->disconnectFromHost();
                             });
            QObject::connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
        }
    });
}

/// Every `log` item in one envelope - the same walk `parseFirstLogItem()` does, kept going past
/// the first item so a run whose envelope batches several lines can still be searched by body.
QList<ParsedLogItem> parseLogItems(const QByteArray& envelopeBody)
{
    QList<ParsedLogItem> items;
    int pos = envelopeBody.indexOf('\n');
    if (pos < 0) {
        return items;
    }
    pos += 1;
    while (pos < envelopeBody.size()) {
        const int headerLineEnd = envelopeBody.indexOf('\n', pos);
        if (headerLineEnd < 0) {
            break;
        }
        QJsonParseError error;
        const QJsonObject itemHeader =
            QJsonDocument::fromJson(envelopeBody.mid(pos, headerLineEnd - pos), &error).object();
        if (error.error != QJsonParseError::NoError) {
            break;
        }
        const qint64 length = itemHeader.value(QStringLiteral("length")).toVariant().toLongLong();
        const QString type = itemHeader.value(QStringLiteral("type")).toString();
        pos = headerLineEnd + 1;
        const QByteArray payload = envelopeBody.mid(pos, static_cast<int>(length));
        pos += static_cast<int>(length);
        if (pos < envelopeBody.size() && envelopeBody.at(pos) == '\n') {
            ++pos;
        }
        if (type != QLatin1String("log")) {
            continue;
        }
        const QJsonArray entries =
            QJsonDocument::fromJson(payload).object().value(QStringLiteral("items")).toArray();
        for (const QJsonValue& entry : entries) {
            const QJsonObject log = entry.toObject();
            ParsedLogItem parsed;
            parsed.found = true;
            parsed.body = log.value(QStringLiteral("body")).toString();
            parsed.level = log.value(QStringLiteral("level")).toString();
            parsed.attributes = log.value(QStringLiteral("attributes")).toObject();
            parsed.timestamp = log.value(QStringLiteral("timestamp"));
            items.append(parsed);
        }
    }
    return items;
}

/// One `trace_metric` entry (ADR-0072 item 6): the item type is `trace_metric`, its payload is
/// the same `{items: [...]}` shape the log item uses (`sentry__envelope_add_metrics` ->
/// `add_telemetry()` in the pinned `sentry_envelope.c`), and each entry carries `name`, `type`,
/// `value`, its `attributes` object and - when the Play's trace is live - a top-level `trace_id`
/// (P-3: a field of the metric, never one of its attributes).
struct ParsedMetric
{
    QString name;
    QString type;
    QString unit;
    double value = 0;
    QJsonObject attributes;
    QString traceId;
};

QList<ParsedMetric> parseMetricItems(const QByteArray& envelopeBody)
{
    QList<ParsedMetric> metrics;
    int pos = envelopeBody.indexOf('\n');
    if (pos < 0) {
        return metrics;
    }
    pos += 1;
    while (pos < envelopeBody.size()) {
        const int headerLineEnd = envelopeBody.indexOf('\n', pos);
        if (headerLineEnd < 0) {
            break;
        }
        QJsonParseError error;
        const QJsonObject itemHeader =
            QJsonDocument::fromJson(envelopeBody.mid(pos, headerLineEnd - pos), &error).object();
        if (error.error != QJsonParseError::NoError) {
            break;
        }
        const qint64 length = itemHeader.value(QStringLiteral("length")).toVariant().toLongLong();
        const QString type = itemHeader.value(QStringLiteral("type")).toString();
        pos = headerLineEnd + 1;
        const QByteArray payload = envelopeBody.mid(pos, static_cast<int>(length));
        pos += static_cast<int>(length);
        if (pos < envelopeBody.size() && envelopeBody.at(pos) == '\n') {
            ++pos;
        }
        if (type != QLatin1String("trace_metric")) {
            continue;
        }
        const QJsonArray entries =
            QJsonDocument::fromJson(payload).object().value(QStringLiteral("items")).toArray();
        for (const QJsonValue& entry : entries) {
            const QJsonObject metric = entry.toObject();
            ParsedMetric parsed;
            parsed.name = metric.value(QStringLiteral("name")).toString();
            parsed.type = metric.value(QStringLiteral("type")).toString();
            parsed.unit = metric.value(QStringLiteral("unit")).toString();
            parsed.value = metric.value(QStringLiteral("value")).toDouble();
            parsed.attributes = metric.value(QStringLiteral("attributes")).toObject();
            parsed.traceId = metric.value(QStringLiteral("trace_id")).toString();
            metrics.append(parsed);
        }
    }
    return metrics;
}

/// Everything a run sent, flattened across every captured envelope.
struct EnvelopeScan
{
    QList<ParsedLogItem> logs;
    QList<ParsedMetric> metrics;
};

EnvelopeScan scanEnvelopes(const QList<QByteArray>& envelopes)
{
    EnvelopeScan scan;
    for (const QByteArray& envelope : envelopes) {
        scan.logs.append(parseLogItems(envelope));
        scan.metrics.append(parseMetricItems(envelope));
    }
    return scan;
}

/// The first log whose body is exactly `body`, or a default-constructed (not found) item.
ParsedLogItem findLog(const EnvelopeScan& scan, const QString& body)
{
    for (const ParsedLogItem& item : scan.logs) {
        if (item.body == body) {
            return item;
        }
    }
    return ParsedLogItem();
}

/// The first metric with this name, or `nullptr`.
const ParsedMetric* findMetric(const EnvelopeScan& scan, const QString& name)
{
    for (const ParsedMetric& metric : scan.metrics) {
        if (metric.name == name) {
            return &metric;
        }
    }
    return nullptr;
}

/// Convenience predicates over the whole capture - a `QTRY_` on these also gives the event loop
/// the time it needs to read an envelope that the child sent just before it exited (the listener
/// only ever reads on the event loop, and `QProcess::waitForFinished()` blocks it).
bool hasLog(const QList<QByteArray>& envelopes, const QString& body)
{
    return findLog(scanEnvelopes(envelopes), body).found;
}

bool hasMetric(const QList<QByteArray>& envelopes, const QString& name)
{
    return findMetric(scanEnvelopes(envelopes), name) != nullptr;
}

/// Writes one line into a DEAD process's spool file in `directory`, in the shape the release
/// before this one wrote it (no `attrs`, no `diagnostic` key) - a leftover that `adoptLeftovers()`
/// reclaims when the child's own `LogShipper::start()` runs, before `noteLaunch()` reads the
/// launch record's counters.
void writeLeftoverSpoolLine(const QString& directory, qint64 deadPid, const QString& body,
                            double loggedAt)
{
    QDir().mkpath(directory);
    QJsonObject object;
    object.insert(QStringLiteral("level"), static_cast<int>(LogLevel::Info));
    object.insert(QStringLiteral("body"), body);
    object.insert(QStringLiteral("logged_at"), loggedAt);
    object.insert(QStringLiteral("session_id"), QString());
    object.insert(QStringLiteral("host_id"), QString());
    object.insert(QStringLiteral("trace_id"), QString());

    QFile file(QDir(directory).filePath(QStringLiteral("spool-%1.jsonl").arg(deadPid)));
    file.open(QIODevice::Append | QIODevice::Text);
    file.write(QJsonDocument(object).toJson(QJsonDocument::Compact));
    file.write("\n");
}

/// One "event" envelope item (CR-01 regression: `captureTestMessageForTests()`'s plain message
/// event, never a crash). Same envelope shape `parseFirstLogItem()` above already parses - only
/// the item `type` and the payload's own top-level keys differ: a message event's body lives at
/// `message.formatted` (`sentry_value_new_message_event_n()`'s own shape, verified against the
/// vendored `sentry_value.c`), and the scope's live user/tags/trace are merged onto the event's
/// own `user`/`tags`/`contexts.trace.trace_id` keys (verified against the vendored
/// `sentry_scope.c`'s `sentry__scope_apply_to_event()`).
struct ParsedEventItem
{
    bool found = false;
    QJsonObject json;
    QString body;
    QJsonObject tags;
    QJsonObject user;
    QString traceId;
};

ParsedEventItem parseFirstEventItem(const QByteArray& envelopeBody)
{
    ParsedEventItem result;
    int pos = envelopeBody.indexOf('\n');
    if (pos < 0) {
        return result;
    }
    pos += 1; // past the envelope's own header line

    while (pos < envelopeBody.size()) {
        const int headerLineEnd = envelopeBody.indexOf('\n', pos);
        if (headerLineEnd < 0) {
            break;
        }
        QJsonParseError error;
        const QJsonObject itemHeader =
            QJsonDocument::fromJson(envelopeBody.mid(pos, headerLineEnd - pos), &error).object();
        if (error.error != QJsonParseError::NoError) {
            break;
        }
        const qint64 length = itemHeader.value(QStringLiteral("length")).toVariant().toLongLong();
        const QString type = itemHeader.value(QStringLiteral("type")).toString();
        pos = headerLineEnd + 1;
        const QByteArray payload = envelopeBody.mid(pos, static_cast<int>(length));
        pos += static_cast<int>(length);
        if (pos < envelopeBody.size() && envelopeBody.at(pos) == '\n') {
            ++pos; // the next item's own leading newline
        }

        if (type == QStringLiteral("event")) {
            const QJsonObject event = QJsonDocument::fromJson(payload).object();
            result.found = true;
            result.json = event;
            result.tags = event.value(QStringLiteral("tags")).toObject();
            result.user = event.value(QStringLiteral("user")).toObject();
            result.body = event.value(QStringLiteral("message")).toObject()
                              .value(QStringLiteral("formatted")).toString();
            result.traceId = event.value(QStringLiteral("contexts")).toObject()
                                  .value(QStringLiteral("trace")).toObject()
                                  .value(QStringLiteral("trace_id")).toString();
            return result;
        }
    }
    return result;
}

bool anyStartsWith(const QStringList& list, const QString& prefix)
{
    for (const QString& entry : list) {
        if (entry.startsWith(prefix)) {
            return true;
        }
    }
    return false;
}

bool hasAnyDumpFile(const QString& databaseDir)
{
    QDir reportsDir(databaseDir + QStringLiteral("/reports"));
    return !reportsDir.entryList(QStringList(QStringLiteral("*.dmp")), QDir::Files).isEmpty();
}

} // namespace

class TstTelemetry : public QObject
{
    Q_OBJECT

private slots:
    void anInstallerFailureBecomesOneMessageEventAndIsDeduplicated_data()
    {
        QTest::addColumn<QString>("outcome"); QTest::addColumn<QString>("level");
        QTest::newRow("failed") << QString("failed") << QString("error");
        QTest::newRow("recovered") << QString("recovered") << QString("warning");
    }
    void anInstallerFailureBecomesOneMessageEventAndIsDeduplicated()
    {
        QFETCH(QString, outcome); QFETCH(QString, level);
        QTemporaryDir journal, db, state;
        QVERIFY(journal.isValid() && db.isValid() && state.isValid());
        const QString id = "0123456789abcdef";
        const auto now = QDateTime::currentDateTimeUtc();
        QJsonObject row{{"v", 1}, {"attempt", id}, {"from", "0.1.24"}, {"to", "0.1.25"},
            {"mode", "staged"}, {"started", now.addSecs(-100).toString(Qt::ISODate)},
            {"ended", now.addSecs(-10).toString(Qt::ISODate)}, {"outcome", outcome},
            {"step", "swap_aside"}, {"class", "installer.locked_file"}, {"code", 5},
            {"rollback", "not_needed"}, {"state", "old_intact"},
            {"ms", QJsonObject{{"stage", 2}, {"swap", 3}, {"total", 5}}}, {"elevated", true},
            {"private_path", "C:/Users/DO_NOT_SHIP"}};
        QFile file(journal.filePath("attempt-" + id + ".end.json"));
        QVERIFY(file.open(QIODevice::WriteOnly)); file.write(QJsonDocument(row).toJson()); file.close();
        const auto mtime = QFileInfo(file).lastModified(); const auto bytes = QFileInfo(file).size();
        QTcpServer server; QList<QByteArray> envelopes;
        wireEnvelopeCollector(&server, &envelopes);
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        const QString dsn = QString("http://publickey@127.0.0.1:%1/1").arg(server.serverPort());
        const QString retry = state.filePath("retry-state.json");
        for (int run = 0; run < 2; ++run) {
            QProcess child; child.setProgram(m_appPath);
            child.setArguments({"--installer-child", dsn, db.path(), m_handlerPath,
                                journal.path(), retry});
            child.start(); QVERIFY(child.waitForStarted(5000));
            QTRY_VERIFY_WITH_TIMEOUT(child.state() != QProcess::Running, 15000);
            QCOMPARE(child.exitCode(), 0);
        }
        QList<ParsedEventItem> events;
        for (const auto& envelope : envelopes) {
            const auto item = parseFirstEventItem(envelope);
            if (item.found) events.append(item);
            QVERIFY(!envelope.contains("DO_NOT_SHIP"));
        }
        QCOMPARE(events.size(), 1);
        const auto event = events.first();
        QCOMPARE(event.json.value("level").toString(), level);
        QCOMPARE(event.tags.value("kind").toString(), QString("installer_update"));
        QCOMPARE(event.tags.value("step").toString(), QString("swap_aside"));
        QCOMPARE(event.tags.value("class").toString(), QString("installer.locked_file"));
        QCOMPARE(event.tags.value("mode").toString(), QString("staged"));
        QCOMPARE(event.tags.value("from").toString(), QString("0.1.24"));
        QCOMPARE(event.tags.value("to").toString(), QString("0.1.25"));
        QCOMPARE(event.json.value("fingerprint").toArray(),
                 QJsonArray({"installer-update", "swap_aside", "installer.locked_file"}));
        QCOMPARE(UpdateRetryState::load(retry).reportedIds, QStringList{id});
        QCOMPARE(QFileInfo(file).lastModified(), mtime); QCOMPARE(QFileInfo(file).size(), bytes);
    }
    void noDsnKeepsTheFilesAndSendsNothing()
    {
        QTemporaryDir journal, db, state;
        QFile sentinel(journal.filePath("attempt-0123456789abcdef.end.json"));
        QVERIFY(sentinel.open(QIODevice::WriteOnly)); sentinel.write("unread sentinel"); sentinel.close();
        const auto mtime = QFileInfo(sentinel).lastModified();
        const QString retry = state.filePath("retry-state.json");
        QProcess child; child.setProgram(m_appPath);
        child.setArguments({"--installer-child", "", db.path(), m_handlerPath, journal.path(), retry});
        child.start(); QVERIFY(child.waitForStarted(5000));
        QTRY_VERIFY_WITH_TIMEOUT(child.state() != QProcess::Running, 15000);
        QCOMPARE(child.exitCode(), 0);
        QVERIFY(!QFileInfo::exists(retry));
        QCOMPARE(QFileInfo(sentinel).lastModified(), mtime);
        QCOMPARE(QFileInfo(sentinel).size(), qint64(15));
    }
    void retryStateRoundTripsAndCapsTheLastSixteenIds()
    {
        QTemporaryDir dir; const QString path = dir.filePath("retry-state.json");
        UpdateRetryState state; state.target = "0.1.25"; state.attemptsFailed = 3; state.declines = 2;
        state.firstFailedAt = QDateTime::currentDateTimeUtc().addSecs(-30);
        state.lastFailedAt = state.firstFailedAt.addSecs(10); state.nextAllowedAt = state.lastFailedAt.addSecs(3600);
        state.lastClass = "installer.locked_file"; state.exhaustedReported = true; state.launched = true;
        for (int i = 0; i < 20; ++i) state.rememberReport(QString::number(i, 16).rightJustified(16, '0'));
        QVERIFY(state.save(path));
        const auto loaded = UpdateRetryState::load(path);
        QCOMPARE(loaded.target, state.target); QCOMPARE(loaded.attemptsFailed, 3); QCOMPARE(loaded.declines, 2);
        QCOMPARE(loaded.firstFailedAt.toSecsSinceEpoch(), state.firstFailedAt.toSecsSinceEpoch());
        QCOMPARE(loaded.lastFailedAt.toSecsSinceEpoch(), state.lastFailedAt.toSecsSinceEpoch());
        QCOMPARE(loaded.nextAllowedAt.toSecsSinceEpoch(), state.nextAllowedAt.toSecsSinceEpoch());
        QCOMPARE(loaded.lastClass, state.lastClass); QVERIFY(loaded.exhaustedReported && loaded.launched);
        QCOMPARE(loaded.reportedIds.size(), 16); QCOMPARE(loaded.reportedIds.first(), QString("0000000000000004"));
        QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly)); file.write("corrupt"); file.close();
        QVERIFY(UpdateRetryState::load(path).reportedIds.isEmpty());
    }
    void initTestCase()
    {
        // Behaviour 4: the handler folder these tests use is a temp copy holding
        // crashpad_handler.exe ALONE - crashpad_wer.dll never sits beside it, so sentry_init
        // never registers a WER helper-module value in this machine's HKCU
        // (RuntimeExceptionHelperModules) while these tests run.
        QVERIFY(m_handlerDir.isValid());
        const QString sourceHandler =
            QStringLiteral(SEATHUB_SENTRY_BIN_DIR "/crashpad_handler.exe");
        QVERIFY2(QFileInfo(sourceHandler).isFile(),
                 qPrintable(QStringLiteral("sentry-native install not found: %1 "
                                           "(build scripts/build-seathub.ps1 first)")
                                .arg(sourceHandler)));
        m_handlerPath = m_handlerDir.filePath(QStringLiteral("crashpad_handler.exe"));
        QVERIFY(QFile::copy(sourceHandler, m_handlerPath));

        m_appPath = QCoreApplication::applicationFilePath();
        QVERIFY(QFileInfo(m_appPath).isFile());
    }

    // Plan 15's cache tests use the REAL `SeatHubTelemetry::cachePath()` /
    // `TokenStore::defaultDirectory()` (there is no override for either - see `cachePath()`'s own
    // comment), which `main()` redirects into a `qttest`-sandboxed folder before this test binary
    // does anything else (`QStandardPaths::setTestModeEnabled(true)`, set beside the org/app names
    // `token_store.cpp` documents - both roles and this parent process need the SAME two names to
    // resolve the SAME sandboxed directory). That sandbox persists across runs, so every test that
    // touches it starts and ends with nothing left over.
    void init()
    {
        SeatHubTelemetry::deleteCache();
    }

    void cleanup()
    {
        SeatHubTelemetry::deleteCache();
    }

    // --- behaviour 4: the test handler folder carries no WER module ---------------------------

    void theTestHandlerFolderHasNoWerModule()
    {
        const QStringList entries = QDir(m_handlerDir.path()).entryList(QDir::Files);
        QCOMPARE(entries.size(), 1);
        QCOMPARE(entries.first(), QStringLiteral("crashpad_handler.exe"));
        QVERIFY(!QFileInfo(m_handlerDir.filePath(QStringLiteral("crashpad_wer.dll"))).exists());
    }

    // --- behaviour 1: a real crash reaches the fake Sentry endpoint ---------------------------

    void crashChildReachesTheMinidumpEndpoint()
    {
        QTemporaryDir dbDir;
        QVERIFY(dbDir.isValid());

        QTcpServer server;
        QStringList receivedPaths;
        wireFakeSentryListener(&server, &receivedPaths);
        QVERIFY2(server.listen(QHostAddress::LocalHost, 0), "the fake Sentry listener must bind 127.0.0.1:0");

        const QString dsn = QStringLiteral("http://publickey@127.0.0.1:%1/1").arg(server.serverPort());

        QProcess child;
        child.setProgram(m_appPath);
        child.setArguments({ QStringLiteral("--crash-child"), dsn, dbDir.path(), m_handlerPath });
        child.start();
        QVERIFY2(child.waitForStarted(5000), "the crash-child process must start");

        QTRY_VERIFY_WITH_TIMEOUT(anyStartsWith(receivedPaths, QStringLiteral("/api/1/minidump/")), 15000);

        // QProcess::waitForFinished() returns false for a process that terminated abnormally
        // (its own documented behaviour: a crash is reported through the Crashed QProcess::
        // ProcessError, and that error is exactly what makes waitForFinished() report failure
        // here) - so its return value is not the crash signal to check. QProcess::NotRunning
        // plus QProcess::CrashExit together are.
        child.waitForFinished(10000);
        QTRY_COMPARE_WITH_TIMEOUT(child.state(), QProcess::NotRunning, 10000);
        QCOMPARE(child.exitStatus(), QProcess::CrashExit);

        // Give crashpad_handler.exe (a separate process) a moment to exit before the temp
        // directories are torn down (SPIKE T8a: it exits about 1 s after the app it serves dies).
        QTest::qWait(1500);
    }

    // --- behaviour 2: a no-DSN crash stays pending; a later DSN init uploads it ----------------

    void pendingReportUploadsAtTheNextDsnInit()
    {
        QTemporaryDir dbDir;
        QVERIFY(dbDir.isValid());

        // Step 1: a no-DSN crash. sentry_init is not fatal with an empty DSN (SPIKE C.1 fact 1);
        // the handler starts, and the crash is written to the crashpad database but stays
        // pending - there is no URL to upload it to yet.
        QProcess firstChild;
        firstChild.setProgram(m_appPath);
        firstChild.setArguments({ QStringLiteral("--crash-child"), QString(), dbDir.path(), m_handlerPath });
        firstChild.start();
        QVERIFY2(firstChild.waitForStarted(5000), "the first (no-DSN) crash-child process must start");
        QVERIFY(firstChild.waitForFinished(5000));

        QTRY_VERIFY_WITH_TIMEOUT(hasAnyDumpFile(dbDir.path()), 10000);

        // Step 2: a later process, on the SAME database, with a DSN. It does not crash - it just
        // starts, which is enough for crashpad's upload thread to scan pending reports and send
        // the one step 1 left behind (SPIKE T5a/T5b).
        QTcpServer server;
        QStringList receivedPaths;
        wireFakeSentryListener(&server, &receivedPaths);
        QVERIFY2(server.listen(QHostAddress::LocalHost, 0), "the fake Sentry listener must bind 127.0.0.1:0");
        const QString dsn = QStringLiteral("http://publickey@127.0.0.1:%1/1").arg(server.serverPort());

        QProcess secondChild;
        secondChild.setProgram(m_appPath);
        secondChild.setArguments({ QStringLiteral("--start-child"), dsn, dbDir.path(), m_handlerPath });
        secondChild.start();
        QVERIFY2(secondChild.waitForStarted(5000), "the second (DSN) start-child process must start");

        QTRY_VERIFY_WITH_TIMEOUT(anyStartsWith(receivedPaths, QStringLiteral("/api/1/minidump/")), 15000);

        QVERIFY(secondChild.waitForFinished(15000));
        QCOMPARE(secondChild.exitCode(), 0);

        QTest::qWait(1500);
    }

    // --- behaviour 3: removeLegacyDumps ---------------------------------------------------------

    void removeLegacyDumpsDeletesOnlyTheDmpFiles()
    {
        QTemporaryDir logDir;
        QVERIFY(logDir.isValid());

        const QString dmp1 = logDir.filePath(QStringLiteral("SeatHub-1.dmp"));
        const QString dmp2 = logDir.filePath(QStringLiteral("SeatHub-2.dmp"));
        const QString keptLog = logDir.filePath(QStringLiteral("SeatHub-1.log"));
        for (const QString& path : { dmp1, dmp2, keptLog }) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("x");
        }

        SeatHubTelemetry::removeLegacyDumps(logDir.path());

        QVERIFY(!QFileInfo(dmp1).exists());
        QVERIFY(!QFileInfo(dmp2).exists());
        QVERIFY(QFileInfo(keptLog).exists());
    }

    // --- Plan 21 (D-14): the real LogShipper hand-off -----------------------------------------

    void signedInAndLogsTrueSendsAnEnvelopeCarryingTheLineWithSessionAndOriginalTime()
    {
        QTemporaryDir dbDir;
        QVERIFY(dbDir.isValid());
        QTemporaryDir spoolDir;
        QVERIFY(spoolDir.isValid());

        QTcpServer server;
        QList<QByteArray> envelopes;
        wireEnvelopeCollector(&server, &envelopes);
        QVERIFY2(server.listen(QHostAddress::LocalHost, 0),
                 "the fake Sentry listener must bind 127.0.0.1:0");
        const QString dsn = QStringLiteral("http://publickey@127.0.0.1:%1/1").arg(server.serverPort());

        const double beforeLog =
            static_cast<double>(QDateTime::currentMSecsSinceEpoch()) / 1000.0;

        QProcess child;
        child.setProgram(m_appPath);
        child.setArguments({ QStringLiteral("--logs-child"), dsn, dbDir.path(), m_handlerPath,
                             spoolDir.path(), QStringLiteral("signed-in") });
        child.start();
        QVERIFY2(child.waitForStarted(5000), "the logs-child process must start");

        // Plan 09: this run also emits `seathub.client.launch`, whose `trace_metric` envelope can
        // arrive before (and in any case separately from) the log envelope - so wait for the
        // envelope that actually carries the marker line, across every envelope captured.
        QTRY_VERIFY_WITH_TIMEOUT(
            findLog(scanEnvelopes(envelopes), QStringLiteral("logs-child-line-marker")).found,
            15000);

        QVERIFY(child.waitForFinished(10000));
        QCOMPARE(child.exitCode(), 0);

        const ParsedLogItem item =
            findLog(scanEnvelopes(envelopes), QStringLiteral("logs-child-line-marker"));
        QVERIFY2(item.found, "no log item found in the captured envelope");
        QVERIFY2(item.body.contains(QStringLiteral("logs-child-line-marker")),
                 qPrintable(QStringLiteral("unexpected log body: %1").arg(item.body)));

        QVERIFY2(item.attributes.contains(QStringLiteral("session_id")),
                 "the log's attributes must carry session_id");
        QCOMPARE(item.attributes.value(QStringLiteral("session_id")).toObject()
                     .value(QStringLiteral("value")).toString(),
                 QStringLiteral("session-logs-child"));

        QVERIFY2(item.attributes.contains(QStringLiteral("seathub.logged_at")),
                 "the log's attributes must carry seathub.logged_at");
        const double loggedAt = item.attributes.value(QStringLiteral("seathub.logged_at"))
                                     .toObject().value(QStringLiteral("value")).toDouble();
        QVERIFY2(loggedAt >= beforeLog - 2.0 && loggedAt <= beforeLog + 10.0,
                 "seathub.logged_at was not close to when the line was actually logged");
    }

    void withNoSignInSetCanShipStaysFalseAndNothingReachesTheSdk()
    {
        QTemporaryDir dbDir;
        QVERIFY(dbDir.isValid());
        QTemporaryDir spoolDir;
        QVERIFY(spoolDir.isValid());

        QTcpServer server;
        QByteArray envelopeBody;
        wireLogEnvelopeListener(&server, &envelopeBody);
        QVERIFY2(server.listen(QHostAddress::LocalHost, 0),
                 "the fake Sentry listener must bind 127.0.0.1:0");
        const QString dsn = QStringLiteral("http://publickey@127.0.0.1:%1/1").arg(server.serverPort());

        QProcess child;
        child.setProgram(m_appPath);
        // Same DSN, same `logs: true` handout as the signed-in test above - the only difference
        // is this role never calls `setUser()` (SeatHubTelemetry::signedIn() stays false), which
        // must be enough on its own to keep `canShip` - and therefore every hand-off - false.
        child.setArguments({ QStringLiteral("--logs-child"), dsn, dbDir.path(), m_handlerPath,
                             spoolDir.path(), QStringLiteral("signed-out") });
        child.start();
        QVERIFY2(child.waitForStarted(5000), "the logs-child process must start");
        QVERIFY(child.waitForFinished(10000));
        QCOMPARE(child.exitCode(), 0);

        QVERIFY2(envelopeBody.isEmpty(),
                 "a line reached the SDK despite no sign-in - canShip must have been true");
    }

    // --- Task 3: the hook order is guarded by a test, not just by the code review -------------

    void hookOrderPutsSeatHubTelemetryAfterUpstreamsFilterWithAFallback()
    {
        QFile file(QStringLiteral(FORK_ROOT "/app/main.cpp"));
        QVERIFY2(file.open(QIODevice::ReadOnly | QIODevice::Text), "app/main.cpp must be readable");
        const QString text = QString::fromUtf8(file.readAll());

        const int blockStart =
            text.indexOf(QStringLiteral("#ifdef Q_OS_WIN32\n    // Create a crash dump"));
        QVERIFY2(blockStart >= 0, "the Q_OS_WIN32 crash-dump block was not found in app/main.cpp");
        const int blockEnd = text.indexOf(QStringLiteral("#endif"), blockStart);
        QVERIFY2(blockEnd > blockStart, "no matching #endif found for the Q_OS_WIN32 crash-dump block");
        const QString block = text.mid(blockStart, blockEnd - blockStart);

        const int upstreamIndex =
            block.indexOf(QStringLiteral("SetUnhandledExceptionFilter(UnhandledExceptionHandler);"));
        QVERIFY2(upstreamIndex >= 0, "upstream's SetUnhandledExceptionFilter call was not found");

        const int seatHubIndex = block.indexOf(QStringLiteral("SeatHubTelemetry::start()"), upstreamIndex);
        QVERIFY2(seatHubIndex > upstreamIndex,
                 "SeatHubTelemetry::start() must come after upstream's SetUnhandledExceptionFilter "
                 "call - the reverse order loses every SEH crash to crashpad (SPIKE T2 vs T3)");

        // The fallback: a second SetUnhandledExceptionFilter(UnhandledExceptionHandler) call,
        // after SeatHubTelemetry::start(), inside the guarded if - SPIKE T14: a handler file that
        // exists but cannot launch otherwise leaves crashpad's filter in place and every crash of
        // that session self-terminates with no dump anywhere.
        const int fallbackIndex = block.indexOf(
            QStringLiteral("SetUnhandledExceptionFilter(UnhandledExceptionHandler);"), seatHubIndex);
        QVERIFY2(fallbackIndex > seatHubIndex,
                 "no fallback SetUnhandledExceptionFilter(UnhandledExceptionHandler) re-install "
                 "found after SeatHubTelemetry::start() (SPIKE T14)");
    }

    // --- Plan 15: parseHandout ------------------------------------------------------------------

    void parseHandoutReadsNullDsnAsEmpty()
    {
        QJsonObject body;
        body.insert(QStringLiteral("dsn"), QJsonValue());
        body.insert(QStringLiteral("environment"), QStringLiteral("production"));
        body.insert(QStringLiteral("logs"), true);

        const std::optional<SeatHubTelemetry::Handout> handout = SeatHubTelemetry::parseHandout(body);
        QVERIFY(handout.has_value());
        QVERIFY(handout->dsn.isEmpty());
        QCOMPARE(handout->environment, QStringLiteral("production"));
        QVERIFY(handout->logs);
    }

    void parseHandoutRejectsABodyMissingLogs()
    {
        QJsonObject body;
        body.insert(QStringLiteral("dsn"), QJsonValue());
        body.insert(QStringLiteral("environment"), QStringLiteral("production"));
        // "logs" deliberately absent - a malformed handout, never a reason to change anything.

        QVERIFY(!SeatHubTelemetry::parseHandout(body).has_value());
    }

    // --- Plan 15: acceptDsn ----------------------------------------------------------------------

    void acceptDsnChecksSchemeAndHost()
    {
        QVERIFY(!SeatHubTelemetry::acceptDsn(QStringLiteral("http://k@o1.ingest.de.sentry.io/1")));
        QVERIFY(!SeatHubTelemetry::acceptDsn(QStringLiteral("https://k@evil.example/1")));
        QVERIFY(SeatHubTelemetry::acceptDsn(QStringLiteral("https://k@o1.ingest.de.sentry.io/2")));
    }

    // --- Plan 15: applyHandout's cache and logsEnabled(), all in-process -------------------------
    //
    // SeatHubTelemetry::started() is false for the whole life of this parent test process (only
    // the child roles above ever call start()/startWith()), so applyHandout() never reaches the
    // SDK here - only the cache file and logsEnabled() change, which is exactly what these prove.

    void applyHandoutCachesAnAcceptedDsnAndTogglesLogsEnabled()
    {
        QVERIFY(!SeatHubTelemetry::started());

        SeatHubTelemetry::Handout on;
        on.dsn = QStringLiteral("https://k@o1.ingest.de.sentry.io/2");
        on.environment = QStringLiteral("development");
        on.logs = true;
        SeatHubTelemetry::applyHandout(on);

        QVERIFY(QFileInfo(SeatHubTelemetry::cachePath()).exists());
        const std::optional<SeatHubTelemetry::Handout> cached = SeatHubTelemetry::readCache();
        QVERIFY(cached.has_value());
        QCOMPARE(cached->dsn, on.dsn);
        QCOMPARE(cached->environment, on.environment);
        QVERIFY(cached->logs);
        QVERIFY(SeatHubTelemetry::logsEnabled());

        const int closesBefore = SeatHubTelemetry::closeCallCount();

        SeatHubTelemetry::Handout off;
        off.dsn = QString();
        off.environment = QStringLiteral("development");
        off.logs = true;
        SeatHubTelemetry::applyHandout(off);

        QVERIFY(!QFileInfo(SeatHubTelemetry::cachePath()).exists());
        QVERIFY(!SeatHubTelemetry::logsEnabled());
        // Prohibition 1: an "off" handout never calls sentry_close().
        QCOMPARE(SeatHubTelemetry::closeCallCount(), closesBefore);
    }

    void applyHandoutIgnoresARejectedDsnAndLeavesTheCacheAlone()
    {
        SeatHubTelemetry::Handout baseline;
        baseline.dsn = QStringLiteral("https://k@o1.ingest.de.sentry.io/2");
        baseline.environment = QStringLiteral("production");
        baseline.logs = true;
        SeatHubTelemetry::applyHandout(baseline);
        QVERIFY(SeatHubTelemetry::logsEnabled());

        SeatHubTelemetry::Handout rejected;
        rejected.dsn = QStringLiteral("https://k@evil.example/1");
        rejected.environment = QStringLiteral("production");
        rejected.logs = false;
        SeatHubTelemetry::applyHandout(rejected);

        const std::optional<SeatHubTelemetry::Handout> cached = SeatHubTelemetry::readCache();
        QVERIFY(cached.has_value());
        QCOMPARE(cached->dsn, baseline.dsn);
        QVERIFY(SeatHubTelemetry::logsEnabled()); // untouched - still whatever the baseline set.
    }

    void aRejectedDsnIsNeverWrittenToALogLine()
    {
        static QByteArray s_capturedMessages;
        s_capturedMessages.clear();
        const QtMessageHandler previous = qInstallMessageHandler(
            [](QtMsgType, const QMessageLogContext&, const QString& message) {
                s_capturedMessages += message.toUtf8();
                s_capturedMessages += '\n';
            });

        const QString secretKey = QStringLiteral("SECRET-MARKER-4F7K9Q");
        SeatHubTelemetry::Handout rejected;
        rejected.dsn = QStringLiteral("https://%1@evil.example/1").arg(secretKey);
        rejected.environment = QStringLiteral("production");
        rejected.logs = true;
        SeatHubTelemetry::applyHandout(rejected);

        qInstallMessageHandler(previous);

        QVERIFY2(!s_capturedMessages.contains(secretKey.toUtf8()),
                 "a rejected DSN's own text must never reach a log line (prohibition 2)");
    }

    // --- Plan 15: TokenStore::clearAll() leaves telemetry.json in place --------------------------

    void tokenStoreClearAllLeavesTelemetryJsonInPlace()
    {
        TokenStore store; // default directory - the SAME directory cachePath() resolves to.
        QVERIFY(store.storeToken(TokenStore::accessTokenName(), QStringLiteral("a-credential")));

        SeatHubTelemetry::Handout handout;
        handout.dsn = QStringLiteral("https://k@o1.ingest.de.sentry.io/2");
        handout.environment = QStringLiteral("production");
        handout.logs = true;
        SeatHubTelemetry::writeCache(handout);
        QVERIFY(QFileInfo(SeatHubTelemetry::cachePath()).exists());

        QVERIFY(store.clearAll());

        QVERIFY(!store.hasToken(TokenStore::accessTokenName()));
        QVERIFY2(QFileInfo(SeatHubTelemetry::cachePath()).exists(),
                 "TokenStore::clearAll() must never sweep telemetry.json - it only sweeps *.dpapi");

        store.clearToken(TokenStore::accessTokenName());
    }

    // --- Task 1 tracer: no-DSN start -> handout -> re-init -> cache -> crash uploads -------------

    void handoutChildReInitsOnceCachesTheHandoutAndUploadsAfterACrash()
    {
        QTemporaryDir dbDir;
        QVERIFY(dbDir.isValid());

        QTcpServer server;
        QStringList receivedPaths;
        wireFakeSentryListener(&server, &receivedPaths);
        QVERIFY2(server.listen(QHostAddress::LocalHost, 0),
                 "the fake Sentry listener must bind 127.0.0.1:0");
        const QString dsn = QStringLiteral("http://publickey@127.0.0.1:%1/1").arg(server.serverPort());
        const QString environment = QStringLiteral("development");

        QProcess child;
        child.setProgram(m_appPath);
        child.setArguments({ QStringLiteral("--handout-child"), dbDir.path(), m_handlerPath, dsn,
                            environment });
        child.start();
        QVERIFY2(child.waitForStarted(5000), "the handout-child process must start");

        QTRY_VERIFY_WITH_TIMEOUT(anyStartsWith(receivedPaths, QStringLiteral("/api/1/minidump/")), 15000);

        child.waitForFinished(10000);
        QTRY_COMPARE_WITH_TIMEOUT(child.state(), QProcess::NotRunning, 10000);
        QCOMPARE(child.exitStatus(), QProcess::CrashExit);

        QTest::qWait(1500);

        const std::optional<SeatHubTelemetry::Handout> cached = SeatHubTelemetry::readCache();
        QVERIFY2(cached.has_value(),
                 "the handout-child's cache write must land at the SAME cachePath() this parent "
                 "resolves (same org/app name, same QStandardPaths test mode)");
        QCOMPARE(cached->dsn, dsn);
        QCOMPARE(cached->environment, environment);
        QVERIFY(cached->logs);
    }

    // --- rotation: no second re-init, no second sentry_close(), only the first DSN uploads -------

    void rotationChildNeverReInitsTwiceAndOnlyTheFirstDsnEverUploads()
    {
        QTemporaryDir dbDir;
        QVERIFY(dbDir.isValid());

        QTcpServer serverA;
        QStringList receivedA;
        wireFakeSentryListener(&serverA, &receivedA);
        QVERIFY2(serverA.listen(QHostAddress::LocalHost, 0), "fake Sentry listener A must bind");
        const QString dsnA = QStringLiteral("http://publickey@127.0.0.1:%1/1").arg(serverA.serverPort());

        QTcpServer serverB;
        QStringList receivedB;
        wireFakeSentryListener(&serverB, &receivedB);
        QVERIFY2(serverB.listen(QHostAddress::LocalHost, 0), "fake Sentry listener B must bind");
        const QString dsnB = QStringLiteral("http://publickey@127.0.0.1:%1/1").arg(serverB.serverPort());

        QProcess child;
        child.setProgram(m_appPath);
        child.setArguments({ QStringLiteral("--rotation-child"), dbDir.path(), m_handlerPath, dsnA,
                            dsnB });
        child.start();
        QVERIFY2(child.waitForStarted(5000), "the rotation-child process must start");

        QTRY_VERIFY_WITH_TIMEOUT(anyStartsWith(receivedA, QStringLiteral("/api/1/minidump/")), 15000);

        child.waitForFinished(10000);
        QTRY_COMPARE_WITH_TIMEOUT(child.state(), QProcess::NotRunning, 10000);
        QCOMPARE(child.exitStatus(), QProcess::CrashExit);

        const QByteArray stdoutText = child.readAllStandardOutput();
        QVERIFY2(stdoutText.contains("INIT_COUNT=2 CLOSE_COUNT=1"),
                 qPrintable(QStringLiteral("expected exactly one re-init (INIT_COUNT=2 "
                                          "CLOSE_COUNT=1), got: %1")
                                .arg(QString::fromUtf8(stdoutText))));

        // dsnB was only ever cached - never adopted in-process - so its own listener sees nothing.
        QTest::qWait(2000);
        QVERIFY2(receivedB.isEmpty(),
                 "a rotation never re-inits mid-run - the second DSN's listener must see nothing");

        const std::optional<SeatHubTelemetry::Handout> cached = SeatHubTelemetry::readCache();
        QVERIFY(cached.has_value());
        QCOMPARE(cached->dsn, dsnB); // the cache always holds the LATEST handout, adopted or not.
    }

    // --- CR-01 regression: identity survives adoptFirstDsn()'s one re-init ----------------------

    void identitySurvivesTheOneFirstDsnReInit()
    {
        QTemporaryDir dbDir;
        QVERIFY(dbDir.isValid());

        QTcpServer server;
        QByteArray envelopeBody;
        wireLogEnvelopeListener(&server, &envelopeBody);
        QVERIFY2(server.listen(QHostAddress::LocalHost, 0),
                 "the fake Sentry listener must bind 127.0.0.1:0");
        const QString dsn = QStringLiteral("http://publickey@127.0.0.1:%1/1").arg(server.serverPort());

        QProcess child;
        child.setProgram(m_appPath);
        child.setArguments({ QStringLiteral("--identity-reinit-child"), dbDir.path(), m_handlerPath,
                             dsn, QStringLiteral("test") });
        child.start();
        QVERIFY2(child.waitForStarted(5000), "the identity-reinit-child process must start");

        QTRY_VERIFY_WITH_TIMEOUT(!envelopeBody.isEmpty(), 15000);

        QVERIFY(child.waitForFinished(10000));
        QCOMPARE(child.exitCode(), 0);

        const ParsedEventItem item = parseFirstEventItem(envelopeBody);
        QVERIFY2(item.found, "no event item found in the captured envelope");
        QVERIFY2(item.body.contains(QStringLiteral("identity-reinit-marker")),
                 qPrintable(QStringLiteral("unexpected event body: %1").arg(item.body)));

        // CR-01: `adoptFirstDsn()`'s `sentry_close()`/`sentry_init()` wipes the whole scope.
        // Without the fix, NONE of these survive the re-init `applyHandout()` just performed -
        // even though the C++-side statics (setUser()/setSession()/setTrace() all ran BEFORE the
        // handout, exactly the "first Play on a fresh install" scenario) still report the right
        // values (the review's own point: the bug is invisible from the C++ side alone).
        QVERIFY2(item.user.contains(QStringLiteral("id")), "the event must carry a user id");
        QCOMPARE(item.user.value(QStringLiteral("id")).toString(), QStringLiteral("acct-reinit-test"));

        QCOMPARE(item.tags.value(QStringLiteral("signed_in")).toString(), QStringLiteral("true"));
        QCOMPARE(item.tags.value(QStringLiteral("session_id")).toString(),
                 QStringLiteral("session-reinit-test"));
        QCOMPARE(item.tags.value(QStringLiteral("host_id")).toString(),
                 QStringLiteral("host-reinit-test"));

        QCOMPARE(item.traceId, QStringLiteral("trace-reinit-test"));
    }

    // --- Task 3: the test crash switch -----------------------------------------------------------

    void testCrashChildCrashesWithSeatHubTestCrash1AndUploadsToTheListener()
    {
        QTemporaryDir dbDir;
        QVERIFY(dbDir.isValid());

        QTcpServer server;
        QStringList receivedPaths;
        wireFakeSentryListener(&server, &receivedPaths);
        QVERIFY2(server.listen(QHostAddress::LocalHost, 0),
                 "the fake Sentry listener must bind 127.0.0.1:0");
        const QString dsn = QStringLiteral("http://publickey@127.0.0.1:%1/1").arg(server.serverPort());

        QProcess child;
        child.setProgram(m_appPath);
        child.setArguments({ QStringLiteral("--test-crash-child"), dbDir.path(), m_handlerPath, dsn });
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("SEATHUB_TEST_CRASH"), QStringLiteral("1"));
        child.setProcessEnvironment(env);
        child.start();
        QVERIFY2(child.waitForStarted(5000), "the test-crash-child process must start");

        QTRY_VERIFY_WITH_TIMEOUT(anyStartsWith(receivedPaths, QStringLiteral("/api/1/minidump/")), 15000);

        child.waitForFinished(10000);
        QTRY_COMPARE_WITH_TIMEOUT(child.state(), QProcess::NotRunning, 10000);
        QCOMPARE(child.exitStatus(), QProcess::CrashExit);

        QTest::qWait(1500);
    }

    void testCrashChildExitsZeroWhenTheSwitchIsUnsetEmptyOrUnknown()
    {
        struct Case
        {
            QString label;
            bool setValue;
            QString value;
        };
        const QList<Case> cases = {
            { QStringLiteral("unset"), false, QString() },
            { QStringLiteral("empty"), true, QString() },
            { QStringLiteral("unknown"), true, QStringLiteral("banana") },
        };

        for (const Case& testCase : cases) {
            QTemporaryDir dbDir;
            QVERIFY(dbDir.isValid());

            QProcess child;
            child.setProgram(m_appPath);
            child.setArguments(
                { QStringLiteral("--test-crash-child"), dbDir.path(), m_handlerPath, QString() });
            QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
            if (testCase.setValue) {
                env.insert(QStringLiteral("SEATHUB_TEST_CRASH"), testCase.value);
            }
            else {
                env.remove(QStringLiteral("SEATHUB_TEST_CRASH"));
            }
            child.setProcessEnvironment(env);
            child.start();
            QVERIFY2(child.waitForStarted(5000),
                     qPrintable(QStringLiteral("the %1 case must start").arg(testCase.label)));
            QVERIFY2(child.waitForFinished(10000),
                     qPrintable(QStringLiteral("the %1 case must exit on its own").arg(testCase.label)));
            QCOMPARE(child.exitStatus(), QProcess::NormalExit);
            QCOMPARE(child.exitCode(), 0);
        }
    }

    void maybeTestCrashReadsTheSwitchOnlyOnceInThisProcess()
    {
        // Primed with a value that never crashes, so the FIRST call is the one that consumes the
        // one-shot check - exactly like a real process reading its own real environment once.
        qputenv("SEATHUB_TEST_CRASH", QByteArrayLiteral("banana"));
        SeatHubTelemetry::maybeTestCrash();

        // A second call, even with the variable now changed to a value that DOES crash, must be a
        // no-op: the switch was already read once in this process. Reaching the QVERIFY below at
        // all is the proof - "1" would otherwise have crashed this very test process.
        qputenv("SEATHUB_TEST_CRASH", QByteArrayLiteral("1"));
        SeatHubTelemetry::maybeTestCrash();

        QVERIFY(true);

        qunsetenv("SEATHUB_TEST_CRASH");
    }

    // --- Plan 09 (ADR-0072): the diagnostic lane end to end ---------------------------------

    void metricsCarryNoSessionHostOrUserIdAndKeepTheTraceId()
    {
        QTemporaryDir dbDir;
        QVERIFY(dbDir.isValid());
        QTemporaryDir spoolDir;
        QVERIFY(spoolDir.isValid());
        QTemporaryDir runStateDir;
        QVERIFY(runStateDir.isValid());

        QTcpServer server;
        QList<QByteArray> envelopes;
        wireEnvelopeCollector(&server, &envelopes);
        QVERIFY2(server.listen(QHostAddress::LocalHost, 0),
                 "the fake Sentry listener must bind 127.0.0.1:0");
        const QString dsn =
            QStringLiteral("http://publickey@127.0.0.1:%1/1").arg(server.serverPort());

        QProcess child;
        child.setProgram(m_appPath);
        child.setArguments({ QStringLiteral("--diag-child"), QStringLiteral("step-metric"), dsn,
                             dbDir.path(), m_handlerPath, spoolDir.path(), runStateDir.path() });
        child.start();
        QVERIFY2(child.waitForStarted(5000), "the diag-child process must start");
        QTRY_VERIFY_WITH_TIMEOUT(!envelopes.isEmpty(), 20000);
        // QTRY, never `waitForFinished()`: the latter blocks this process's event loop, and the
        // fake Sentry listener only ever reads ON that loop. A child waiting for its envelope to
        // be acknowledged would then be waiting for a parent that is waiting for it - the two
        // deadlocking until the timeout below. `state()` flips from the process's own notifier,
        // which the same event loop delivers, so this wait also lets every envelope in.
        QTRY_VERIFY_WITH_TIMEOUT(child.state() != QProcess::Running, 20000);
        QCOMPARE(child.exitCode(), 0);

        // The listener only reads on the event loop, which `waitForFinished()` just blocked -
        // give an envelope the child sent on its way out its turn to be read.
        QTRY_VERIFY_WITH_TIMEOUT(
            hasMetric(envelopes, QStringLiteral("seathub.play.step_result")), 10000);

        const EnvelopeScan scan = scanEnvelopes(envelopes);
        const ParsedMetric* result =
            findMetric(scan, QStringLiteral("seathub.play.step_result"));
        QVERIFY2(result != nullptr, "no seathub.play.step_result metric reached the listener");

        // Exactly `step`, `outcome`, `failure_class` plus the SDK's own `sentry.*` / `os.*`
        // (ADR-0072 item 6) - and above all none of the per-session identities the scope attaches
        // to every metric (item 7, T-06.7-36).
        const QStringList attributeKeys = result->attributes.keys();
        QVERIFY2(!attributeKeys.isEmpty(), "the metric carries no attributes at all");
        for (const QString& key : attributeKeys) {
            const bool named = key == QLatin1String("step") || key == QLatin1String("outcome")
                || key == QLatin1String("failure_class");
            const bool sdk = key.startsWith(QLatin1String("sentry."))
                || key.startsWith(QLatin1String("os."));
            QVERIFY2(named || sdk, qPrintable(QStringLiteral("metric attribute outside the allow-list: %1").arg(key)));
        }
        QVERIFY(result->attributes.contains(QStringLiteral("step")));
        QVERIFY(result->attributes.contains(QStringLiteral("outcome")));
        QVERIFY(result->attributes.contains(QStringLiteral("failure_class")));
        QVERIFY2(!result->attributes.contains(QStringLiteral("session_id")),
                 "session_id must never be a metric dimension");
        QVERIFY2(!result->attributes.contains(QStringLiteral("host_id")),
                 "host_id must never be a metric dimension");
        QVERIFY2(!result->attributes.contains(QStringLiteral("user.id")),
                 "user.id must never be a metric dimension");
        QVERIFY2(!result->traceId.isEmpty(),
                 "the top-level trace_id field is what links a fleet metric to its Play (P-3)");

        const ParsedMetric* duration =
            findMetric(scan, QStringLiteral("seathub.play.step_duration"));
        QVERIFY2(duration != nullptr, "no seathub.play.step_duration metric reached the listener");
        QCOMPARE(duration->type, QStringLiteral("distribution"));
        QVERIFY(duration->attributes.contains(QStringLiteral("step")));
        QVERIFY(duration->attributes.contains(QStringLiteral("outcome")));
        QVERIFY2(!duration->attributes.contains(QStringLiteral("failure_class")),
                 "the duration distribution is dimensioned by step and outcome only");
    }

    void theKillSwitchesAlsoStopMetricsAndDiagnosticLines()
    {
        const QStringList scenarios = { QStringLiteral("kill-no-dsn"),
                                         QStringLiteral("kill-logs-false"),
                                         QStringLiteral("kill-signed-out") };
        for (const QString& scenario : scenarios) {
            QTemporaryDir dbDir;
            QVERIFY(dbDir.isValid());
            QTemporaryDir spoolDir;
            QVERIFY(spoolDir.isValid());
            QTemporaryDir runStateDir;
            QVERIFY(runStateDir.isValid());

            QTcpServer server;
            QList<QByteArray> envelopes;
            wireEnvelopeCollector(&server, &envelopes);
            QVERIFY2(server.listen(QHostAddress::LocalHost, 0),
                     "the fake Sentry listener must bind 127.0.0.1:0");
            const QString dsn =
                QStringLiteral("http://publickey@127.0.0.1:%1/1").arg(server.serverPort());

            QProcess child;
            child.setProgram(m_appPath);
            child.setArguments({ QStringLiteral("--diag-child"), scenario, dsn, dbDir.path(),
                                 m_handlerPath, spoolDir.path(), runStateDir.path() });
            child.start();
            QVERIFY2(child.waitForStarted(5000), qPrintable(scenario + " must start"));
            // Event-loop wait for the same reason as everywhere else in this file: the listener
            // only reads on the loop (and these children send nothing to read, but a blocked loop
            // would still be the wrong way to wait for one).
            QTRY_VERIFY_WITH_TIMEOUT(child.state() != QProcess::Running, 30000);
            QCOMPARE(child.exitCode(), 0);

            // Anything the SDK was still going to send would be on the wire by the time the
            // child exits (its own `flush(2000)` runs before it does); a moment longer only
            // makes the negative claim harder to satisfy, never easier.
            QTest::qWait(1500);
            QVERIFY2(envelopes.isEmpty(),
                     qPrintable(QStringLiteral("%1 still shipped %2 envelope(s)")
                                    .arg(scenario)
                                    .arg(envelopes.size())));
        }
    }

    void flushDeliversTheLastLineWithinBudget()
    {
        QTemporaryDir dbDir;
        QVERIFY(dbDir.isValid());
        QTemporaryDir spoolDir;
        QVERIFY(spoolDir.isValid());
        QTemporaryDir runStateDir;
        QVERIFY(runStateDir.isValid());

        QTcpServer server;
        QList<QByteArray> envelopes;
        wireEnvelopeCollector(&server, &envelopes);
        QVERIFY2(server.listen(QHostAddress::LocalHost, 0),
                 "the fake Sentry listener must bind 127.0.0.1:0");
        const QString dsn =
            QStringLiteral("http://publickey@127.0.0.1:%1/1").arg(server.serverPort());

        QProcess child;
        child.setProgram(m_appPath);
        child.setArguments({ QStringLiteral("--diag-child"), QStringLiteral("flush"), dsn,
                             dbDir.path(), m_handlerPath, spoolDir.path(), runStateDir.path() });
        child.start();
        QVERIFY2(child.waitForStarted(5000), "the diag-child process must start");

        // The child exits immediately after its own `flush(2000)`, so an envelope can only be
        // here if the flush put it on the wire - the SDK's own 5 s batcher interval would fire
        // long after the process is gone (ADR-0072 item 9, V31).
        QTRY_VERIFY_WITH_TIMEOUT(!envelopes.isEmpty(), 20000);
        // QTRY, never `waitForFinished()`: the latter blocks this process's event loop, and the
        // fake Sentry listener only ever reads ON that loop. A child waiting for its envelope to
        // be acknowledged would then be waiting for a parent that is waiting for it - the two
        // deadlocking until the timeout below. `state()` flips from the process's own notifier,
        // which the same event loop delivers, so this wait also lets every envelope in.
        QTRY_VERIFY_WITH_TIMEOUT(child.state() != QProcess::Running, 20000);
        QCOMPARE(child.exitCode(), 0);

        const QString report = QString::fromUtf8(child.readAllStandardOutput());
        const QRegularExpressionMatch match =
            QRegularExpression(QStringLiteral("FLUSH_MS=(\\d+)")).match(report);
        QVERIFY2(match.hasMatch(), qPrintable(QStringLiteral("no flush timing in: %1").arg(report)));
        const qint64 flushMs = match.captured(1).toLongLong();
        QVERIFY2(flushMs <= 2500,
                 qPrintable(QStringLiteral("flush(2000) took %1 ms - outside its budget").arg(flushMs)));

        QTRY_VERIFY_WITH_TIMEOUT(hasLog(envelopes, QStringLiteral("play.step")), 10000);

        const EnvelopeScan scan = scanEnvelopes(envelopes);
        const ParsedLogItem item = findLog(scan, QStringLiteral("play.step"));
        QVERIFY2(item.found, "the line emitted before the flush never reached the listener");
    }

    void theLaunchRecordCarriesTheDeliveryHealthAttributes()
    {
        QTemporaryDir dbDir;
        QVERIFY(dbDir.isValid());
        QTemporaryDir spoolDir;
        QVERIFY(spoolDir.isValid());
        QTemporaryDir runStateDir;
        QVERIFY(runStateDir.isValid());

        // A dead process's leftover spool: one line past the 7-day cutoff and one fresh. The
        // child adopts both in its own `LogShipper::start()`, which runs BEFORE `noteLaunch()`
        // builds the record - so the snapshot the record carries must already know the aged one
        // is dead, and must count it exactly once.
        const double now = static_cast<double>(QDateTime::currentMSecsSinceEpoch()) / 1000.0;
        writeLeftoverSpoolLine(spoolDir.path(), 4194305, QStringLiteral("aged-leftover"),
                               now - 8.0 * 24.0 * 3600.0);
        writeLeftoverSpoolLine(spoolDir.path(), 4194305, QStringLiteral("fresh-leftover"), now);

        QTcpServer server;
        QList<QByteArray> envelopes;
        wireEnvelopeCollector(&server, &envelopes);
        QVERIFY2(server.listen(QHostAddress::LocalHost, 0),
                 "the fake Sentry listener must bind 127.0.0.1:0");
        const QString dsn =
            QStringLiteral("http://publickey@127.0.0.1:%1/1").arg(server.serverPort());

        QProcess child;
        child.setProgram(m_appPath);
        child.setArguments({ QStringLiteral("--diag-child"), QStringLiteral("launch"), dsn,
                             dbDir.path(), m_handlerPath, spoolDir.path(), runStateDir.path() });
        child.start();
        QVERIFY2(child.waitForStarted(5000), "the diag-child process must start");
        QTRY_VERIFY_WITH_TIMEOUT(!envelopes.isEmpty(), 20000);
        // QTRY, never `waitForFinished()`: the latter blocks this process's event loop, and the
        // fake Sentry listener only ever reads ON that loop. A child waiting for its envelope to
        // be acknowledged would then be waiting for a parent that is waiting for it - the two
        // deadlocking until the timeout below. `state()` flips from the process's own notifier,
        // which the same event loop delivers, so this wait also lets every envelope in.
        QTRY_VERIFY_WITH_TIMEOUT(child.state() != QProcess::Running, 20000);
        QCOMPARE(child.exitCode(), 0);

        QTRY_VERIFY_WITH_TIMEOUT(hasLog(envelopes, QStringLiteral("client.telemetry")), 10000);

        const EnvelopeScan scan = scanEnvelopes(envelopes);
        const ParsedLogItem item = findLog(scan, QStringLiteral("client.telemetry"));
        QVERIFY2(item.found, "the launch record never reached the listener");

        int records = 0;
        for (const ParsedLogItem& log : scan.logs) {
            if (log.body == QLatin1String("client.telemetry")) {
                ++records;
            }
        }
        QVERIFY2(records == 1, qPrintable(QStringLiteral("expected one launch record, found %1").arg(records)));

        const QStringList expected = {
            QStringLiteral("dsn_source"),           QStringLiteral("logs_enabled"),
            QStringLiteral("signed_in"),            QStringLiteral("crashed_last_run"),
            QStringLiteral("prev_exit"),            QStringLiteral("spool_lines_adopted"),
            QStringLiteral("retry_files"),          QStringLiteral("dropped_queue"),
            QStringLiteral("dropped_spool_age"),    QStringLiteral("cap_reached"),
        };
        for (const QString& key : expected) {
            QVERIFY2(item.attributes.contains(key),
                     qPrintable(QStringLiteral("the launch record is missing %1").arg(key)));
        }

        const auto value = [&item](const QString& key) {
            return item.attributes.value(key).toObject().value(QStringLiteral("value"));
        };
        const QString dsnSource = value(QStringLiteral("dsn_source")).toString();
        QVERIFY2(dsnSource == QLatin1String("cache") || dsnSource == QLatin1String("handout")
                     || dsnSource == QLatin1String("none"),
                 qPrintable(QStringLiteral("dsn_source is not one of the three: %1").arg(dsnSource)));
        QCOMPARE(value(QStringLiteral("prev_exit")).toString(), QStringLiteral("clean"));
        QVERIFY(value(QStringLiteral("logs_enabled")).toBool());
        QVERIFY(value(QStringLiteral("signed_in")).toBool());
        QVERIFY(!value(QStringLiteral("crashed_last_run")).toBool());
        // Both leftovers adopted, the aged one already counted as dropped at this snapshot, and
        // nothing else in the run has had a chance to drop anything yet.
        QCOMPARE(value(QStringLiteral("spool_lines_adopted")).toInt(), 2);
        QCOMPARE(value(QStringLiteral("dropped_spool_age")).toInt(), 1);
        QVERIFY(value(QStringLiteral("retry_files")).toInt() >= 0);
        QVERIFY(value(QStringLiteral("dropped_queue")).toInt() >= 0);
        QVERIFY(value(QStringLiteral("cap_reached")).toInt() >= 0);
    }

    void thePlayStepCarriesOnlyAllowListedAttributesAndNeverThePin()
    {
        QTemporaryDir dbDir;
        QVERIFY(dbDir.isValid());
        QTemporaryDir spoolDir;
        QVERIFY(spoolDir.isValid());
        QTemporaryDir runStateDir;
        QVERIFY(runStateDir.isValid());

        QTcpServer server;
        QList<QByteArray> envelopes;
        wireEnvelopeCollector(&server, &envelopes);
        QVERIFY2(server.listen(QHostAddress::LocalHost, 0),
                 "the fake Sentry listener must bind 127.0.0.1:0");
        const QString dsn =
            QStringLiteral("http://publickey@127.0.0.1:%1/1").arg(server.serverPort());

        QProcess child;
        child.setProgram(m_appPath);
        child.setArguments({ QStringLiteral("--diag-child"), QStringLiteral("play-step"), dsn,
                             dbDir.path(), m_handlerPath, spoolDir.path(), runStateDir.path() });
        child.start();
        QVERIFY2(child.waitForStarted(5000), "the diag-child process must start");
        QTRY_VERIFY_WITH_TIMEOUT(!envelopes.isEmpty(), 20000);
        // QTRY, never `waitForFinished()`: the latter blocks this process's event loop, and the
        // fake Sentry listener only ever reads ON that loop. A child waiting for its envelope to
        // be acknowledged would then be waiting for a parent that is waiting for it - the two
        // deadlocking until the timeout below. `state()` flips from the process's own notifier,
        // which the same event loop delivers, so this wait also lets every envelope in.
        QTRY_VERIFY_WITH_TIMEOUT(child.state() != QProcess::Running, 20000);
        QCOMPARE(child.exitCode(), 0);

        QTRY_VERIFY_WITH_TIMEOUT(hasLog(envelopes, QStringLiteral("play.step")), 10000);

        const EnvelopeScan scan = scanEnvelopes(envelopes);
        const ParsedLogItem item = findLog(scan, QStringLiteral("play.step"));
        QVERIFY2(item.found, "the one failed pair_handshake step never reached the listener");

        int steps = 0;
        for (const ParsedLogItem& log : scan.logs) {
            if (log.body == QLatin1String("play.step")) {
                ++steps;
            }
        }
        QVERIFY2(steps == 1, qPrintable(QStringLiteral("expected one play.step, found %1").arg(steps)));

        // Every key within the ADR-0072 allow-list (item 1/7): SeatHub's own, the keys the
        // shipper and the SDK attach, and nothing else.
        const QSet<QString> allowed = {
            QStringLiteral("step"),           QStringLiteral("outcome"),
            QStringLiteral("failure_class"),  QStringLiteral("http_status"),
            QStringLiteral("net_error"),      QStringLiteral("engine_error"),
            QStringLiteral("engine_stage"),   QStringLiteral("failing_ports"),
            QStringLiteral("elapsed_ms"),     QStringLiteral("attempt"),
            QStringLiteral("end_reason"),     QStringLiteral("exit_path"),
            QStringLiteral("last_step"),      QStringLiteral("reason"),
            QStringLiteral("session_id"),     QStringLiteral("host_id"),
            QStringLiteral("seathub.trace_id"), QStringLiteral("seathub.logged_at"),
            QStringLiteral("user.id"),
        };
        for (const QString& key : item.attributes.keys()) {
            QVERIFY2(allowed.contains(key) || key.startsWith(QLatin1String("sentry."))
                         || key.startsWith(QLatin1String("os.")),
                     qPrintable(QStringLiteral("play.step attribute outside the allow-list: %1").arg(key)));
        }
        QCOMPARE(item.attributes.value(QStringLiteral("step")).toObject()
                     .value(QStringLiteral("value")).toString(),
                 QStringLiteral("pair_handshake"));
        QCOMPARE(item.attributes.value(QStringLiteral("failure_class")).toObject()
                     .value(QStringLiteral("value")).toString(),
                 QStringLiteral("pin_rejected"));

        // The child built an `engineError` holding the PIN sentinel `4821`; the emission never
        // receives it, so neither the sentinel phrase nor the PIN may appear in what was sent
        // (ADR-0072 item 2, T-06.7-35). The key allow-list above cannot catch a value, so check
        // the decoded attribute values and the body, where a leak would actually ride. The raw
        // byte scan looks for the full phrase, not the bare digits: trace ids, timestamps and the
        // ephemeral port are random, and a four-digit coincidence failed release run 46475612553
        // on a healthy envelope. The wider hostile fixture over every emitter is plan 22.
        const QString pinPhrase = QStringLiteral("pairing PIN 4821");
        const auto attributeValue = [](const QJsonValue& attribute) {
            return attribute.toObject().value(QStringLiteral("value")).toVariant().toString();
        };
        for (auto it = item.attributes.constBegin(); it != item.attributes.constEnd(); ++it) {
            // The bare digits are safe here: attribute values are fixed tokens and counts, unlike
            // the envelope's hex trace id and decimal timestamps. `seathub.logged_at` is the one
            // wall-clock value, so it is the one value a bare-digit scan could collide with. The
            // shipper's scrub turns a PIN written as "PIN 4821" into "PIN REDACTED", so this
            // checks the digits that would survive it.
            if (it.key() == QLatin1String("seathub.logged_at")) {
                continue;
            }
            const QString value = attributeValue(it.value());
            QVERIFY2(!value.contains(QStringLiteral("4821")),
                     qPrintable(QStringLiteral("attribute %1 carries the PIN: %2")
                                    .arg(it.key(), value)));
        }
        QVERIFY2(!item.body.contains(QStringLiteral("4821")),
                 qPrintable(QStringLiteral("the play.step body carries the PIN: %1").arg(item.body)));
        for (int i = 0; i < envelopes.size(); ++i) {
            const int at = envelopes.at(i).indexOf(pinPhrase.toUtf8());
            QVERIFY2(at < 0,
                     qPrintable(QStringLiteral("the PIN phrase reached envelope %1 at byte %2")
                                    .arg(i).arg(at)));
        }
    }

    void aRollupReachesTheEnvelopeWithItsGauges()
    {
        for (const QString& scenario : {QStringLiteral("rollup"), QStringLiteral("rollup-no-rtt")}) {
            QTemporaryDir db, spool, runState;
            QTcpServer server;
            QList<QByteArray> envelopes, headers;
            wireEnvelopeCollector(&server, &envelopes, &headers);
            QVERIFY(server.listen(QHostAddress::LocalHost, 0));
            QProcess child;
            child.setProgram(m_appPath);
            child.setArguments({"--diag-child", scenario,
                QStringLiteral("http://publickey@127.0.0.1:%1/1").arg(server.serverPort()),
                db.path(), m_handlerPath, spool.path(), runState.path()});
            child.start();
            QVERIFY(child.waitForStarted(5000));
            QTRY_VERIFY_WITH_TIMEOUT(child.state() != QProcess::Running, 20000);
            QCOMPARE(child.exitCode(), 0);
            const auto scan = scanEnvelopes(envelopes);
            int logs = 0, gauges = 0;
            for (const auto& log : scan.logs) {
                if (log.body != QLatin1String("stream.rollup")) continue;
                ++logs;
                QVERIFY(log.attributes.contains("backlog_spool_lines"));
                QVERIFY(log.attributes.contains("backlog_retry_files"));
                if (scenario == QLatin1String("rollup-no-rtt")) {
                    QVERIFY(!log.attributes.contains("rtt_avg"));
                    QVERIFY(!log.attributes.contains("rtt_p95"));
                }
            }
            QSet<QString> names;
            for (const auto& metric : scan.metrics) {
                if (!metric.name.startsWith(QLatin1String("seathub.stream."))) continue;
                ++gauges; names.insert(metric.name);
                QCOMPARE(metric.type, QStringLiteral("gauge"));
                QVERIFY(!metric.attributes.contains("session_id"));
                QVERIFY(!metric.attributes.contains("host_id"));
                QVERIFY(!metric.attributes.contains("user.id"));
                const bool time = metric.name.contains(".rtt.") || metric.name.contains(".decode.")
                    || metric.name.contains(".queue.") || metric.name.contains(".render.")
                    || metric.name.contains(".host.");
                QCOMPARE(metric.unit, time ? QStringLiteral("millisecond") : QString());
                if (metric.name == QLatin1String("seathub.stream.samples")) QCOMPARE(metric.value, 1.0);
            }
            QCOMPARE(logs, 1);
            QCOMPARE(gauges, scenario == QLatin1String("rollup") ? 17 : 15);
            QCOMPARE(names.size(), gauges);
        }
    }

    void noRigAddressEverSurvivesTheRealTeeEnvelope()
    {
        QTemporaryDir db, spool, state;
        QTcpServer server;
        QList<QByteArray> envelopes;
        wireEnvelopeCollector(&server, &envelopes);
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        QProcess child;
        child.setProgram(m_appPath);
        child.setArguments({"--diag-child", "rig-tee",
            QStringLiteral("http://publickey@127.0.0.1:%1/1").arg(server.serverPort()),
            db.path(), m_handlerPath, spool.path(), state.path()});
        child.start();
        QVERIFY(child.waitForStarted(5000));
        QTRY_VERIFY_WITH_TIMEOUT(child.state() != QProcess::Running, 20000);
        QCOMPARE(child.exitCode(), 0);
        const auto scan = scanEnvelopes(envelopes);
        int rigLines = 0;
        for (const auto& envelope : envelopes) {
            QVERIFY(!envelope.contains("203.0.113.77"));
            QVERIFY(!envelope.contains("203.0.113.77:47984"));
        }
        for (const auto& log : scan.logs) if (log.body.contains(QStringLiteral("[rig]"))) ++rigLines;
        QCOMPARE(rigLines, 3);
    }

    void noCustomerAddressEscapesTheRealEnvelope()
    {
        // T020/SC7/N1: the ordinary case - a customer dialling someone else's rig - with the
        // real telemetry hand-off, a real envelope collected on the wire. Neither the body nor a
        // diagnostic attribute may carry the address; the port, session and step facts stay.
        QTemporaryDir db, spool, state;
        QTcpServer server;
        QList<QByteArray> envelopes;
        wireEnvelopeCollector(&server, &envelopes);
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        QProcess child;
        child.setProgram(m_appPath);
        child.setArguments({"--diag-child", "customer-address",
            QStringLiteral("http://publickey@127.0.0.1:%1/1").arg(server.serverPort()),
            db.path(), m_handlerPath, spool.path(), state.path()});
        child.start();
        QVERIFY(child.waitForStarted(5000));
        QTRY_VERIFY_WITH_TIMEOUT(child.state() != QProcess::Running, 20000);
        QCOMPARE(child.exitCode(), 0);
        QVERIFY(!envelopes.isEmpty());

        for (const auto& envelope : envelopes) {
            QVERIFY2(!envelope.contains("203.0.113.7"), "a customer IPv4 reached the envelope");
            QVERIFY2(!envelope.contains("2001:db8"), "a customer IPv6 reached the envelope");
        }

        const auto scan = scanEnvelopes(envelopes);
        const ParsedLogItem* step = nullptr;
        for (const auto& log : scan.logs) {
            if (log.body.startsWith(QStringLiteral("play.step"))) step = &log;
        }
        QVERIFY2(step != nullptr, "the diagnostic log never reached the envelope");
        // The Sentry log item carries each attribute in the SDK's own `{type, value}` wrapper.
        const auto attrText = [](const QJsonObject& attributes, const QString& key) {
            const QJsonValue wrapped = attributes.value(key);
            if (wrapped.isObject()) return wrapped.toObject().value(QStringLiteral("value"));
            return wrapped;
        };
        QVERIFY(!attrText(step->attributes, QStringLiteral("step")).toString().isEmpty());
        QVERIFY(!attrText(step->attributes, QStringLiteral("address")).toString()
                     .contains(QStringLiteral("203.0.113.7")));
        QVERIFY(!attrText(step->attributes, QStringLiteral("peer")).toString()
                     .contains(QStringLiteral("2001:db8")));
        QVERIFY(attrText(step->attributes, QStringLiteral("endpoint")).toString()
                    .endsWith(QStringLiteral(":47984")));
        QCOMPARE(attrText(step->attributes, QStringLiteral("port")).toInt(), 47989);
        // The retained-off-rig copy that carried this line is the spool the child held: prove the
        // child's own last spool write is clean too (drainBeforeSignOut rewrites it before exit).
        QDir spoolDir(spool.path());
        for (const QString& name : spoolDir.entryList(QDir::Files)) {
            QFile file(spoolDir.filePath(name));
            if (!file.open(QIODevice::ReadOnly)) continue;
            const QByteArray retained = file.readAll();
            QVERIFY2(!retained.contains("203.0.113.7"), "a retained spool copy kept the address");
            QVERIFY2(!retained.contains("2001:db8"), "a retained spool copy kept the IPv6 address");
        }
    }

    void hostileFixtureEmissionsReachTheRealEnvelopeCollector()
    {
        QTemporaryDir dbDir;
        QVERIFY(dbDir.isValid());
        QTemporaryDir spoolDir;
        QVERIFY(spoolDir.isValid());
        QTemporaryDir runStateDir;
        QVERIFY(runStateDir.isValid());

        QTcpServer server;
        QList<QByteArray> envelopes;
        QList<QByteArray> requestHeaders;
        wireEnvelopeCollector(&server, &envelopes, &requestHeaders);
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        const QString dsn =
            QStringLiteral("http://publickey@127.0.0.1:%1/1").arg(server.serverPort());

        QProcess child;
        child.setProgram(m_appPath);
        child.setArguments({ QStringLiteral("--diag-child"), QStringLiteral("hostile-all"), dsn,
                             dbDir.path(), m_handlerPath, spoolDir.path(), runStateDir.path() });
        child.start();
        QVERIFY2(child.waitForStarted(5000), "the hostile diag-child process must start");
        QTRY_VERIFY_WITH_TIMEOUT(child.state() != QProcess::Running, 20000);
        QCOMPARE(child.exitStatus(), QProcess::NormalExit);
        QCOMPARE(child.exitCode(), 0);
        QVERIFY2(!envelopes.isEmpty(), "hostile-all must send real diagnostic envelopes");
        QVERIFY2(requestHeaders.size() == envelopes.size(), "every envelope must have captured request headers");
        for (const QByteArray& headers : requestHeaders) {
            QVERIFY2(!headers.toLower().contains("content-encoding:"),
                     "diagnostic envelope unexpectedly used Content-Encoding");
        }

        const EnvelopeScan scan = scanEnvelopes(envelopes);
        QStringList emittedSteps;
        int recoveredPairingRecords = 0;
        for (const ParsedLogItem& log : scan.logs) {
            if (log.body != QLatin1String("play.step")) {
                continue;
            }
            const auto value = [&log](const QString& key) {
                return log.attributes.value(key).toObject().value(QStringLiteral("value"));
            };
            emittedSteps.append(value(QStringLiteral("step")).toString());
            if (value(QStringLiteral("step")).toString() == QLatin1String("pair_handshake")
                && value(QStringLiteral("outcome")).toString() == QLatin1String("ok")
                && value(QStringLiteral("failure_class")).toString() == QLatin1String("in_progress")
                && value(QStringLiteral("attempt")).toInt() == 2
                && log.level == QLatin1String("info")) {
                ++recoveredPairingRecords;
            }
        }
        for (const QString& step : { QStringLiteral("allocate"), QStringLiteral("rig_wait"),
                                     QStringLiteral("pair_authorize"),
                                     QStringLiteral("pair_server_info"),
                                     QStringLiteral("pair_handshake"),
                                     QStringLiteral("engine_prepare"),
                                     QStringLiteral("engine_connect"), QStringLiteral("stream"),
                                     QStringLiteral("teardown") }) {
            QVERIFY2(emittedSteps.contains(step),
                         qPrintable(QStringLiteral("hostile-all omitted play.step for %1").arg(step)));
        }
        QVERIFY2(!emittedSteps.contains(QStringLiteral("first_frame")),
                 "first_frame remains deferred to the quality sampler");

        const QHash<QString, QSet<QString>> closedClasses = {
            {QStringLiteral("allocate"), {QStringLiteral("no_host"), QStringLiteral("refused_balance"),
                QStringLiteral("refused_state"), QStringLiteral("unreachable"),
                QStringLiteral("server_error"), QStringLiteral("bad_response")}},
            {QStringLiteral("rig_wait"), {QStringLiteral("ok"), QStringLiteral("server_ended")}},
            {QStringLiteral("pair_authorize"), {QStringLiteral("deadline"), QStringLiteral("refused"),
                QStringLiteral("bad_response"), QStringLiteral("no_seam"),
                QStringLiteral("unreachable_deadline")}},
            {QStringLiteral("pair_server_info"), {QStringLiteral("no_address"), QStringLiteral("net_refused"),
                QStringLiteral("net_closed"), QStringLiteral("net_host_not_found"),
                QStringLiteral("net_timeout"), QStringLiteral("net_tls"), QStringLiteral("net_proxy"),
                QStringLiteral("net_other"), QStringLiteral("http_4xx"), QStringLiteral("http_5xx")}},
            {QStringLiteral("pair_handshake"), {QStringLiteral("pin_rejected"), QStringLiteral("in_progress"),
                QStringLiteral("failed"), QStringLiteral("net_refused"), QStringLiteral("net_closed"),
                QStringLiteral("net_host_not_found"), QStringLiteral("net_timeout"),
                QStringLiteral("net_tls"), QStringLiteral("net_proxy"), QStringLiteral("net_other"),
                QStringLiteral("http_4xx"), QStringLiteral("http_5xx"), QStringLiteral("crypto_init"),
                QStringLiteral("other")}},
            {QStringLiteral("engine_prepare"), {QStringLiteral("no_app"), QStringLiteral("app_count"),
                QStringLiteral("engine_create"), QStringLiteral("start_refused"),
                QStringLiteral("app_list_failed")}},
            {QStringLiteral("engine_connect"), {QStringLiteral("platform_init"),
                QStringLiteral("name_resolution"), QStringLiteral("audio_init"),
                QStringLiteral("rtsp_handshake"), QStringLiteral("control_init"),
                QStringLiteral("video_init"), QStringLiteral("input_init"),
                QStringLiteral("control_start"), QStringLiteral("video_start"),
                QStringLiteral("audio_start"), QStringLiteral("input_start"),
                QStringLiteral("launch_error")}},
            {QStringLiteral("stream"), {QStringLiteral("graceful"), QStringLiteral("no_video_traffic"),
                QStringLiteral("no_video_frame"), QStringLiteral("early_termination"),
                QStringLiteral("protected_content"), QStringLiteral("frame_conversion"),
                QStringLiteral("net_other")}},
            {QStringLiteral("teardown"), {QStringLiteral("failed_net"), QStringLiteral("failed_api"),
                QStringLiteral("failed_auth"), QStringLiteral("failed_local"), QStringLiteral("ok")}},
        };
        // The ADR-0101 sampler keys (operations.md:202-206) are listed by exact name: six fixed
        // keys plus recent_<i>_* for i = 0..9, built as literal strings, never matched by prefix.
        const QSet<QString> streamLogKeys = [] {
            QSet<QString> keys = {
                "n", "coverage_pct", "dropped_samples", "partial", "res", "fps_avg", "fps_min",
                "net_drop_avg", "net_drop_p95", "jitter_drop_avg", "jitter_drop_p95", "rtt_avg", "rtt_p95",
                "decode_avg", "decode_p95", "queue_avg", "queue_p95", "render_avg", "render_p95",
                "host_avg", "host_p95", "backlog_spool_lines", "backlog_retry_files", "bad_s",
                "stream_s", "reconnects", "rollups", "bad_episodes", "bad_seconds", "sampling_gap_s",
                "cfg_res", "cfg_fps", "cfg_bitrate_kbps", "t_first_frame_ms",
                "incoming_fps_avg", "incoming_fps_min", "decoded_fps_avg", "decoded_fps_min",
                "recent_n", "last_sample_age_ms"};
            for (int i = 0; i < 10; ++i) {
                keys.insert(QStringLiteral("recent_%1_elapsed_ms").arg(i));
                keys.insert(QStringLiteral("recent_%1_incoming_fps").arg(i));
                keys.insert(QStringLiteral("recent_%1_decoded_fps").arg(i));
                keys.insert(QStringLiteral("recent_%1_rendered_fps").arg(i));
            }
            return keys;
        }();
        const QSet<QString> allowedLogKeys = {
            QStringLiteral("step"), QStringLiteral("outcome"), QStringLiteral("failure_class"),
            QStringLiteral("http_status"), QStringLiteral("net_error"),
            QStringLiteral("engine_error"), QStringLiteral("engine_stage"),
            QStringLiteral("failing_ports"), QStringLiteral("elapsed_ms"),
            QStringLiteral("attempt"), QStringLiteral("end_reason"),
            QStringLiteral("exit_path"), QStringLiteral("last_step"),
            QStringLiteral("reason"), QStringLiteral("session_id"),
            QStringLiteral("host_id"), QStringLiteral("seathub.trace_id"),
            QStringLiteral("seathub.logged_at"), QStringLiteral("user.id")};
        const QSet<QString> closedEndReasons = {
            QStringLiteral("READINESS_TIMEOUT"), QStringLiteral("CONNECT_FAILED"),
            QStringLiteral("GRACE_EXPIRED"), QStringLiteral("RECONNECT_LIMIT"),
            QStringLiteral("HOST_LOST"), QStringLiteral("SESSION_LOST"),
            QStringLiteral("LEASE_GUARD_LOST"), QStringLiteral("OWNER_RESERVATION"),
            QStringLiteral("MODE_BOOT_TIMEOUT"), QStringLiteral("CONNECT_TIMEOUT"),
            QStringLiteral("CUSTOMER_ENDED"), QStringLiteral("WALLET_EMPTY"),
            QStringLiteral("OPERATOR_FORCED"), QStringLiteral("CLIENT_SILENT"),
            QStringLiteral("BALANCE_EXHAUSTED"), QStringLiteral("TEARDOWN_TIMEOUT"),
            QStringLiteral("CLIENT_ABSENT")};
        for (const ParsedLogItem& log : scan.logs) {
            if (log.body != QLatin1String("play.step")) {
                if (log.body == QLatin1String("stream.rollup") || log.body == QLatin1String("stream.quality_bad")
                    || log.body == QLatin1String("stream.quality_ok") || log.body == QLatin1String("play.summary")) {
                    for (const auto& key : log.attributes.keys()) {
                        QVERIFY2(allowedLogKeys.contains(key) || streamLogKeys.contains(key)
                            || key.startsWith("sentry.") || key.startsWith("os."), qPrintable(key));
                    }
                    if (log.body == QLatin1String("play.summary")) {
                        QCOMPARE(log.attributes.value("exit_path").toObject().value("value").toString(), QStringLiteral("ended"));
                        QCOMPARE(log.attributes.value("outcome").toObject().value("value").toString(), QStringLiteral("ok"));
                        QCOMPARE(log.attributes.value("last_step").toObject().value("value").toString(), QStringLiteral("stream"));
                        QCOMPARE(log.attributes.value("failure_class").toObject().value("value").toString(), QStringLiteral("graceful"));
                    }
                    if (log.body.startsWith("stream.quality_")) {
                        QCOMPARE(log.attributes.value("reason").toObject().value("value").toString(), QStringLiteral("engine_poor"));
                    }
                }
                continue;
            }
            for (const QString& key : log.attributes.keys()) {
                QVERIFY2(allowedLogKeys.contains(key) || key.startsWith(QLatin1String("sentry."))
                             || key.startsWith(QLatin1String("os.")),
                         qPrintable(QStringLiteral("play.step attribute outside closed set: %1").arg(key)));
            }
            const auto value = [&log](const QString& key) {
                return log.attributes.value(key).toObject().value(QStringLiteral("value")).toString();
            };
            const QString step = value(QStringLiteral("step"));
            const QString outcome = value(QStringLiteral("outcome"));
            const QString failureClass = value(QStringLiteral("failure_class"));
            QVERIFY2(closedClasses.contains(step), qPrintable(QStringLiteral("unknown step token: %1").arg(step)));
            QVERIFY2(closedClasses.value(step).contains(failureClass),
                     qPrintable(QStringLiteral("unknown %1 failure_class: %2").arg(step, failureClass)));
            QVERIFY(outcome == QLatin1String("failed") || outcome == QLatin1String("cancelled")
                    || outcome == QLatin1String("ok"));
            if (log.attributes.contains(QStringLiteral("attempt"))) {
                const int attempt = log.attributes.value(QStringLiteral("attempt")).toObject()
                                       .value(QStringLiteral("value")).toInt(-1);
                QVERIFY(attempt == 1 || attempt == 2);
            }
            if (log.attributes.contains(QStringLiteral("end_reason"))) {
                const QString endReason = log.attributes.value(QStringLiteral("end_reason")).toObject()
                                              .value(QStringLiteral("value")).toString();
                QVERIFY2(closedEndReasons.contains(endReason),
                         qPrintable(QStringLiteral("unknown end_reason token: %1").arg(endReason)));
            }
        }
        const QSet<QString> allowedMetricKeys = {QStringLiteral("step"), QStringLiteral("outcome"),
                                                  QStringLiteral("failure_class")};
        for (const ParsedMetric& metric : scan.metrics) {
            QVERIFY(metric.name == QLatin1String("seathub.play.step_result")
                    || metric.name == QLatin1String("seathub.play.step_duration")
                    || metric.name == QLatin1String("seathub.client.launch")
                    || metric.name.startsWith(QLatin1String("seathub.stream.")));
            for (const QString& key : metric.attributes.keys()) {
                QVERIFY2(allowedMetricKeys.contains(key) || key.startsWith(QLatin1String("sentry."))
                             || key.startsWith(QLatin1String("os.")),
                         qPrintable(QStringLiteral("metric dimension outside closed set: %1").arg(key)));
            }
            QVERIFY(!metric.attributes.contains(QStringLiteral("session_id")));
            QVERIFY(!metric.attributes.contains(QStringLiteral("host_id")));
            QVERIFY(!metric.attributes.contains(QStringLiteral("user.id")));
            if (metric.attributes.contains(QStringLiteral("step"))) {
                const QString step = metric.attributes.value(QStringLiteral("step")).toObject()
                                         .value(QStringLiteral("value")).toString();
                QVERIFY(closedClasses.contains(step));
            }
            if (metric.attributes.contains(QStringLiteral("failure_class"))) {
                const QString step = metric.attributes.value(QStringLiteral("step")).toObject()
                                         .value(QStringLiteral("value")).toString();
                const QString failureClass = metric.attributes.value(QStringLiteral("failure_class"))
                                                 .toObject().value(QStringLiteral("value")).toString();
                QVERIFY(closedClasses.value(step).contains(failureClass));
            }
        }
        QCOMPARE(recoveredPairingRecords, 1);
        QVERIFY2(findLog(scan, QStringLiteral("client.telemetry")).found,
                 "hostile-all omitted client.telemetry");
        QVERIFY2(findMetric(scan, QStringLiteral("seathub.play.step_result")) != nullptr,
                 "hostile-all omitted step-result metrics");
        QVERIFY2(findMetric(scan, QStringLiteral("seathub.play.step_duration")) != nullptr,
                 "hostile-all omitted step-duration metrics");
        int recoveredMetrics = 0;
        for (const ParsedMetric& metric : scan.metrics) {
            if (metric.name != QLatin1String("seathub.play.step_result")) {
                continue;
            }
            const auto value = [&metric](const QString& key) {
                return metric.attributes.value(key).toObject().value(QStringLiteral("value")).toString();
            };
            if (value(QStringLiteral("step")) == QLatin1String("pair_handshake")
                && value(QStringLiteral("outcome")) == QLatin1String("ok")
                && value(QStringLiteral("failure_class")) == QLatin1String("in_progress")) {
                ++recoveredMetrics;
            }
        }
        QCOMPARE(recoveredMetrics, 1);
        for (const QString& body : {QStringLiteral("stream.rollup"), QStringLiteral("stream.quality_bad"),
                                   QStringLiteral("stream.quality_ok"), QStringLiteral("play.summary")}) {
            QVERIFY2(findLog(scan, body).found, qPrintable(QStringLiteral("hostile-all omitted %1").arg(body)));
        }
        QVERIFY(findMetric(scan, QStringLiteral("seathub.stream.fps.avg")) != nullptr);

        const QList<QByteArray> hostileValues = {
            QByteArray(HostileFixtures::RigAddress), QByteArray(HostileFixtures::RigAddressWithPort),
            QByteArray(HostileFixtures::Bearer),
            QByteArray(HostileFixtures::PemHeader), QByteArray(HostileFixtures::Email),
            QByteArray(HostileFixtures::Phone), QByteArray(HostileFixtures::PairingSecret),
            QByteArray(HostileFixtures::ResponseFragment),
        };
        for (const QByteArray& envelope : envelopes) {
            for (const QByteArray& hostile : hostileValues) {
                QVERIFY2(!envelope.contains(hostile),
                         qPrintable(QStringLiteral("hostile value reached a Sentry envelope: %1")
                                        .arg(QString::fromLatin1(hostile))));
            }
        }

        // The PIN is four raw digits, so a byte scan over serialized JSON can match a random
        // duration or trace fragment (LEARNINGS 168). Check only decoded string fields, where a
        // real leak would appear as a value.
        const QString pin = QString::fromLatin1(HostileFixtures::Pin);
        bool pinLeaked = false;
        for (const ParsedLogItem& log : scan.logs) {
            if (log.body.contains(pin) || log.level.contains(pin)) {
                pinLeaked = true;
            }
            for (auto it = log.attributes.constBegin(); it != log.attributes.constEnd(); ++it) {
                const QJsonValue value = it.value().toObject().value(QStringLiteral("value"));
                if (value.isString() && value.toString().contains(pin)) {
                    pinLeaked = true;
                }
            }
        }
        for (const ParsedMetric& metric : scan.metrics) {
            if (metric.name.contains(pin)) {
                pinLeaked = true;
            }
            for (auto it = metric.attributes.constBegin(); it != metric.attributes.constEnd(); ++it) {
                const QJsonValue value = it.value().toObject().value(QStringLiteral("value"));
                if (value.isString() && value.toString().contains(pin)) {
                    pinLeaked = true;
                }
            }
        }
        QVERIFY2(!pinLeaked, "hostile PIN reached a decoded diagnostics string");
    }

    void signedInOfflineSdkDiagnosticsSurviveAndDrainAfterRestart()
    {
        QTemporaryDir db, spool, runState;
        QVERIFY(db.isValid() && spool.isValid() && runState.isValid());
        QTcpServer collector;
        // Real failed WinHTTP transport, no mock SDK hand-off - and a port that is guaranteed to
        // refuse the child's connect when it flushes (see findUnusedLoopbackPort).
        quint16 port = 0;
        QVERIFY2(findUnusedLoopbackPort(&port),
                 "every candidate loopback DSN port accepts a connection");
        const QString dsn = QStringLiteral("http://publickey@127.0.0.1:%1/1").arg(port);
        const auto arguments = [&](const QString& scenario) {
            return QStringList{QStringLiteral("--diag-child"), scenario, dsn,
                               db.path(), m_handlerPath, spool.path(), runState.path()};
        };
        QProcess offline;
        offline.setProgram(m_appPath);
        offline.setArguments(arguments(QStringLiteral("sdk-offline-queue")));
        offline.start();
        QVERIFY(offline.waitForStarted(5000));
        QTRY_COMPARE_WITH_TIMEOUT(offline.state(), QProcess::NotRunning, 30000);
        QCOMPARE(offline.exitStatus(), QProcess::NormalExit);
        QVERIFY2(offline.exitCode() == 0, offline.readAllStandardError().constData());
        const QByteArray offlineReport = offline.readAllStandardOutput();
        QVERIFY(offlineReport.contains("EMISSION_MS="));
        // The child's own flush result, not a hopeful wait: only FLUSH_OK=1 says its failed send
        // classified (and wrote the cache) before the process exited. The child never calls
        // `sentry_close()`, so anything still in flight when it exits is gone.
        const QRegularExpressionMatch flushMatch =
            QRegularExpression(QStringLiteral("FLUSH_OK=(\\d+)")).match(QString::fromUtf8(offlineReport));
        QVERIFY2(flushMatch.hasMatch(),
                 qPrintable(QStringLiteral("no flush result in: %1").arg(QString::fromUtf8(offlineReport))));
        QCOMPARE(flushMatch.captured(1), QStringLiteral("1"));
        QVERIFY(QFile::exists(runState.path() + QStringLiteral("/profile/telemetry.json")));

        QList<QByteArray> persisted;
        QDir cache(db.path() + QStringLiteral("/cache"));
        QStringList originals;
        // FLUSH_OK=1 already guarantees the write completed before the child exited; the bounded
        // retry only covers filesystem visibility of a file written moments earlier.
        QTRY_VERIFY_WITH_TIMEOUT(
            !(originals = cache.entryList({QStringLiteral("*.envelope")}, QDir::Files)).isEmpty(), 2000);
        QVERIFY2(!originals.isEmpty(), "signed-in network failure must persist actual SDK envelopes");
        for (const QString& fileName : originals) {
            QFile file(cache.filePath(fileName));
            QVERIFY(file.open(QIODevice::ReadOnly));
            persisted.append(file.readAll());
        }
        const EnvelopeScan before = scanEnvelopes(persisted);
        QByteArray cacheEvidence;
        for (const QByteArray& envelope : persisted) cacheEvidence += envelope.left(1200) + '\n';
        const QStringList bodies{QStringLiteral("play.step"), QStringLiteral("stream.rollup"),
                                 QStringLiteral("play.summary")};
        for (const QString& body : bodies) {
            const ParsedLogItem original = findLog(before, body);
            QVERIFY2(original.found, qPrintable(body + QStringLiteral(" must be in SDK disk cache: ")
                                               + QString::fromUtf8(cacheEvidence)));
            QCOMPARE(original.attributes.value("user.id").toObject().value("value").toString(),
                     QStringLiteral("acct-diag-child"));
            QVERIFY(original.attributes.value("seathub.logged_at").toObject().value("value").toDouble() > 0);
            QVERIFY(original.timestamp.toDouble() > 0);
        }
        // These originals have left LogShipper: replay must not be rescued by the
        // signed-out JSONL path that the older offline test exercises.
        for (const QString& fileName : QDir(spool.path()).entryList({QStringLiteral("*.jsonl")}, QDir::Files)) {
            QFile file(QDir(spool.path()).filePath(fileName));
            QVERIFY(file.open(QIODevice::ReadOnly));
            const QByteArray lines = file.readAll();
            for (const QString& body : bodies) QVERIFY(!lines.contains(body.toUtf8()));
        }

        QList<QByteArray> delivered;
        wireEnvelopeCollector(&collector, &delivered);
        QVERIFY(collector.listen(QHostAddress::LocalHost, port)); // SAME DSN after restart
        QProcess online;
        online.setProgram(m_appPath);
        online.setArguments(arguments(QStringLiteral("sdk-offline-drain")));
        online.start();
        QVERIFY(online.waitForStarted(5000));
        QTRY_COMPARE_WITH_TIMEOUT(online.state(), QProcess::NotRunning, 30000);
        QCOMPARE(online.exitStatus(), QProcess::NormalExit);
        QCOMPARE(online.exitCode(), 0);
        // Same guarantee on the way back: the drain's own flush completed before it exited, so an
        // undelivered original below is a real drain failure, not a process that quit too early.
        const QByteArray onlineReport = online.readAllStandardOutput();
        QVERIFY2(onlineReport.contains("FLUSH_OK=1"),
                 qPrintable(QStringLiteral("drain flush did not complete: %1")
                                .arg(QString::fromUtf8(onlineReport))));
        for (const QString& body : bodies) QTRY_VERIFY_WITH_TIMEOUT(hasLog(delivered, body), 15000);
        const EnvelopeScan after = scanEnvelopes(delivered);
        for (const QString& body : bodies) {
            const ParsedLogItem original = findLog(before, body);
            const ParsedLogItem replayed = findLog(after, body);
            QCOMPARE(replayed.body, original.body);
            QCOMPARE(replayed.level, original.level);
            QCOMPARE(replayed.attributes, original.attributes); // includes original logged_at and identity
            QCOMPARE(replayed.timestamp, original.timestamp);
        }
        for (const QString& fileName : originals) QVERIFY(!QFile::exists(cache.filePath(fileName)));
    }

    void offlineDiagnosticsAreDeliveredByTheNextProcess()
    {
        QTemporaryDir dbDir;
        QVERIFY(dbDir.isValid());
        QTemporaryDir spoolDir;
        QVERIFY(spoolDir.isValid());
        QTemporaryDir runStateDir;
        QVERIFY(runStateDir.isValid());

        QTcpServer closedPort;
        QVERIFY(closedPort.listen(QHostAddress::LocalHost, 0));
        const quint16 unavailablePort = closedPort.serverPort();
        closedPort.close();
        const QString offlineDsn =
            QStringLiteral("http://publickey@127.0.0.1:%1/1").arg(unavailablePort);
        QProcess offlineChild;
        offlineChild.setProgram(m_appPath);
        offlineChild.setArguments({QStringLiteral("--diag-child"), QStringLiteral("offline-queue"),
                                   offlineDsn, dbDir.path(), m_handlerPath, spoolDir.path(),
                                   runStateDir.path()});
        offlineChild.start();
        QVERIFY(offlineChild.waitForStarted(5000));
        QTRY_VERIFY_WITH_TIMEOUT(offlineChild.state() != QProcess::Running, 20000);
        QCOMPARE(offlineChild.exitStatus(), QProcess::NormalExit);
        QCOMPARE(offlineChild.exitCode(), 0);
        const QByteArray offlineOutput = offlineChild.readAllStandardOutput();
        const QRegularExpression emitted(QStringLiteral("EMISSION_MS=(\\d+)"));
        const auto emissionMatch = emitted.match(QString::fromUtf8(offlineOutput));
        QVERIFY(emissionMatch.hasMatch());
        QVERIFY(emissionMatch.captured(1).toLongLong() < 2000);
        const QStringList queuedFiles =
            QDir(spoolDir.path()).entryList({QStringLiteral("spool-*.jsonl")}, QDir::Files);
        QVERIFY2(!queuedFiles.isEmpty(),
                 "the offline process must persist its diagnostic before exiting");
        QFile queuedFile(QDir(spoolDir.path()).filePath(queuedFiles.first()));
        QVERIFY(queuedFile.open(QIODevice::ReadOnly));
        const QByteArray queued = queuedFile.readAll();
        QVERIFY2(queued.contains("play.step"),
                 "the persisted offline line must be the expected diagnostic");
        QVERIFY(queued.contains("stream.rollup"));
        QVERIFY(queued.contains("play.summary"));

        QTcpServer server;
        QList<QByteArray> envelopes;
        wireEnvelopeCollector(&server, &envelopes);
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        const QString onlineDsn =
            QStringLiteral("http://publickey@127.0.0.1:%1/1").arg(server.serverPort());
        QProcess drainChild;
        drainChild.setProgram(m_appPath);
        drainChild.setArguments({QStringLiteral("--diag-child"), QStringLiteral("offline-drain"),
                                 onlineDsn, dbDir.path(), m_handlerPath, spoolDir.path(),
                                 runStateDir.path()});
        drainChild.start();
        QVERIFY(drainChild.waitForStarted(5000));
        QTRY_VERIFY_WITH_TIMEOUT(!envelopes.isEmpty(), 20000);
        QTRY_VERIFY_WITH_TIMEOUT(drainChild.state() != QProcess::Running, 20000);
        QCOMPARE(drainChild.exitStatus(), QProcess::NormalExit);
        QCOMPARE(drainChild.exitCode(), 0);
        const ParsedLogItem launch = findLog(scanEnvelopes(envelopes), QStringLiteral("client.telemetry"));
        QVERIFY2(launch.found, "the drain process must report its adoption snapshot");
        const int adopted = launch.attributes.value(QStringLiteral("spool_lines_adopted"))
                                .toObject().value(QStringLiteral("value")).toInt();
        QVERIFY2(adopted >= 1, "the second process must adopt the prior spool file");
        QVERIFY2(hasLog(envelopes, QStringLiteral("play.step")),
                 "the next process did not deliver the prior offline play.step");
        QVERIFY(hasLog(envelopes, QStringLiteral("stream.rollup")));
        QVERIFY(hasLog(envelopes, QStringLiteral("play.summary")));
    }

private:
    QTemporaryDir m_handlerDir;
    QString m_handlerPath;
    QString m_appPath;
};

int main(int argc, char* argv[])
{
    // Plan 15: `SeatHubTelemetry::cachePath()`/`TokenStore::defaultDirectory()` have no override -
    // production relies on them resolving the real per-user profile directory, so tests instead
    // redirect QStandardPaths itself, before anything in this process (either child role, or the
    // parent QTest role below) can call either one. `setOrganizationName`/`setApplicationName` are
    // static and work with no QCoreApplication instance - required here, because the crash-child
    // roles never construct one (matching the production call site, which runs before
    // QCoreApplication exists too) - and both names must match `app/main.cpp`'s real ones exactly,
    // so every role in this binary (and the parent test process) resolves the SAME sandboxed
    // directory.
    QCoreApplication::setOrganizationName(QStringLiteral("Seven Hills"));
    QCoreApplication::setApplicationName(QStringLiteral("SeatHub"));
    QStandardPaths::setTestModeEnabled(true);

    if (argc > 1 && std::strcmp(argv[1], "--installer-child") == 0) {
        QCoreApplication app(argc, argv);
        SeatHubTelemetry::deleteCache();
        SeatHubTelemetry::Options options;
        options.dsn = QString::fromLocal8Bit(argv[2]);
        options.databaseDir = QString::fromLocal8Bit(argv[3]);
        options.handlerPath = QString::fromLocal8Bit(argv[4]);
        options.environment = "test"; options.release = "seathub@0.0.0-installer";
        if (!options.dsn.isEmpty()) SeatHubTelemetry::writeCache({options.dsn, "test", false});
        if (!SeatHubTelemetry::startWith(options)) return 2;
        const QString folder = QString::fromLocal8Bit(argv[5]);
        const QString retry = QString::fromLocal8Bit(argv[6]);
        SeatHubTelemetry::adoptInstallerJournal(folder, retry, QDateTime::currentDateTimeUtc());
        SeatHubTelemetry::adoptInstallerJournal(folder, retry, QDateTime::currentDateTimeUtc());
        SeatHubTelemetry::captureTestMessageForTests("ordinary-nonfatal-must-not-arrive", false);
        SeatHubTelemetry::flush(2000);
        return 0;
    }

    if (argc > 1 && std::strcmp(argv[1], "--crash-child") == 0) {
        return runCrashChild(argc, argv);
    }
    if (argc > 1 && std::strcmp(argv[1], "--start-child") == 0) {
        return runStartChild(argc, argv);
    }
    if (argc > 1 && std::strcmp(argv[1], "--handout-child") == 0) {
        return runHandoutChild(argc, argv);
    }
    if (argc > 1 && std::strcmp(argv[1], "--rotation-child") == 0) {
        return runRotationChild(argc, argv);
    }
    if (argc > 1 && std::strcmp(argv[1], "--identity-reinit-child") == 0) {
        return runIdentityReinitChild(argc, argv);
    }
    if (argc > 1 && std::strcmp(argv[1], "--test-crash-child") == 0) {
        return runTestCrashChild(argc, argv);
    }
    if (argc > 1 && std::strcmp(argv[1], "--logs-child") == 0) {
        return runLogsChild(argc, argv);
    }
    if (argc > 1 && std::strcmp(argv[1], "--diag-child") == 0) {
        return runDiagChild(argc, argv);
    }

    QCoreApplication app(argc, argv);
    TstTelemetry testCase;
    return QTest::qExec(&testCase, argc, argv);
}

#include "tst_telemetry.moc"
