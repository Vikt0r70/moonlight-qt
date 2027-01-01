/*****************************************************************************
 * SeatHub fork - engine-seam tests (Plan 03-06 gap closure).
 *
 * The verifier's first blocker: no real engine `Session` was ever attached, so every behaviour
 * downstream of that attach - the seven lifecycle signals, the HUD publish path, the D-01/D-03
 * window sequence - was unreachable in practice while the code looked correct in isolation.
 *
 * These tests assert the wiring itself, with a fake in place of upstream's `Session`. That is the
 * honest test without a Sunshine host: they cannot prove a stream works, and they do not claim to.
 * What they prove is that a session started through this lifecycle is driven, observed and
 * published to through an `EngineSession` rather than through a stand-in, and that with none
 * attached the client fails closed instead of quietly substituting one.
 *****************************************************************************/

#define SDL_MAIN_HANDLED
#include <QtTest>
#include <QCoreApplication>
#include <QPointer>
#include <QScopedPointer>
#include <QSignalSpy>
#include <QWindow>

#include <memory>

#include "seathub/engine_session.h"
#include "seathub/engine_status.h"
#include <SDL.h>
#include "seathub/pairing_seam.h"
#include "seathub/session_lifecycle.h"
#include "seathub/stream_window_name.h"

namespace {

/// An `EngineSession` that does nothing but record what it was asked to do. Engine-free: this is
/// the whole reason the seam exists.
class FakeEngineSession : public EngineSession
{
    Q_OBJECT

public:
    using EngineSession::EngineSession;

    void run(QWindow* window) override
    {
        runs.append(window);
        gamepadQuitAtRun = qgetenv("NO_GAMEPAD_QUIT");
    }

    void interrupt() override
    {
        ++interrupts;
    }

    bool publishOverlaySurface(SDL_Surface* surface) override
    {
        published.append(surface);
        // The real engine keeps an accepted surface and frees a refused one. This fake accepts
        // everything, which is what makes "the lifecycle kept its hands off the surface" visible:
        // nothing here frees, and nothing in the lifecycle may.
        return true;
    }

    QList<QWindow*> runs;
    QList<SDL_Surface*> published;
    QByteArray gamepadQuitAtRun;
    int interrupts = 0;
};

/// A fake that reports each destruction, so "released at the end of the session" and "destroyed
/// exactly once" are observable rather than asserted. Engine-free, like `FakeEngineSession`.
class CountingEngineSession : public EngineSession
{
    Q_OBJECT

public:
    explicit CountingEngineSession(int* destructions, QObject* parent = nullptr)
        : EngineSession(parent), m_destructions(destructions)
    {
    }

    ~CountingEngineSession() override
    {
        ++(*m_destructions);
    }

    void run(QWindow* window) override
    {
        runs.append(window);
    }

    void interrupt() override
    {
        ++interrupts;
    }

    bool publishOverlaySurface(SDL_Surface*) override
    {
        return false;
    }

    QList<QWindow*> runs;
    int interrupts = 0;

private:
    int* m_destructions;
};

/// The facade's ownership of the engine session, reduced to the one decision this file is about.
///
/// `SeatHubClient` holds the engine object and releases it in `releaseEngineSession()`
/// (`app/seathub/seathub_client.cpp:1068-1086`): it refuses while `SessionLifecycle::active()` is
/// true - an active lifecycle means the engine is inside `run()` and must not be destroyed under it
/// - and otherwise detaches it through `attachSession(nullptr)` and hands it to `deleteLater()`. No
/// suite links `seathub_client.cpp` (the verifier's W2: linking it means linking the engine), so
/// this mirror exists to hold the ordering contract to account. Whatever the lifecycle does on
/// `readyForDeletion`, the state a direct connection can see *at that signal* has to be state the
/// release is permitted in - because that is exactly when, and from where, the facade releases.
class FacadeRelease
{
public:
    explicit FacadeRelease(SessionLifecycle* lifecycle) : m_lifecycle(lifecycle) {}

    /// Attach an engine session the way `handleHostResolved()` does.
    void attach(EngineSession* engine)
    {
        m_engine = engine;
        m_lifecycle->attachSession(engine);
    }

    /// `releaseEngineSession()`, in full.
    void release()
    {
        if (m_engine == nullptr) {
            return;
        }
        if (m_lifecycle->active()) {
            // The facade's refusal branch: reached on every session end while the lifecycle
            // cleared its state after the emission rather than above it.
            ++refusals;
            return;
        }
        m_lifecycle->attachSession(nullptr);
        m_engine->deleteLater();
        m_engine = nullptr;
        ++releases;
    }

    EngineSession* engine() const { return m_engine; }
    int refusals = 0;
    int releases = 0;

private:
    SessionLifecycle* m_lifecycle;
    EngineSession* m_engine = nullptr;
};

/// A host record with no engine in it. `PairedHost` is opaque precisely so this compiles without
/// `app/backend/`.
class FakePairedHost : public PairedHost
{
};

PairingTarget targetForFakeHandshake()
{
    PairingTarget target;
    target.sessionId = QStringLiteral("aaaabbbb-cccc-dddd-eeee-ffff00001111");
    target.hostAddress = QStringLiteral("203.0.113.7");
    target.httpsPort = 47984;
    target.controlPort = 47989;
    target.pairingPin = QStringLiteral("4217");
    return target;
}

} // namespace

class TstEngineSeam : public QObject
{
    Q_OBJECT

private slots:
    void connectionStatusLineIsParsedExactly()
    {
        int status = 99;
        QVERIFY(parseConnectionStatusUpdate(SDL_LOG_CATEGORY_APPLICATION, SDL_LOG_PRIORITY_INFO,
                                             "Connection status update: 0", &status));
        QCOMPARE(status, 0);
        QVERIFY(parseConnectionStatusUpdate(SDL_LOG_CATEGORY_APPLICATION, SDL_LOG_PRIORITY_INFO,
                                             "Connection status update: 1", &status));
        QCOMPARE(status, 1);
        for (const char* line : {"Connection status update: ", "Connection status update: 2",
             "Connection status update: -1", "Connection status update: +1",
             "Connection status update: 01", "Connection status update:  1",
             "Connection status update: 1\n", "Connection status update: abc", "status update: 1"}) {
            status = 99;
            QVERIFY(!parseConnectionStatusUpdate(SDL_LOG_CATEGORY_APPLICATION, SDL_LOG_PRIORITY_INFO, line, &status));
            QCOMPARE(status, 99);
        }
        for (auto mismatch : {qMakePair(SDL_LOG_CATEGORY_APPLICATION, SDL_LOG_PRIORITY_ERROR),
                              qMakePair(SDL_LOG_CATEGORY_CUSTOM, SDL_LOG_PRIORITY_INFO)}) {
            status = 99;
            QVERIFY(!parseConnectionStatusUpdate(mismatch.first, mismatch.second,
                                                 "Connection status update: 1", &status));
            QCOMPARE(status, 99);
        }
        QVERIFY(!parseConnectionStatusUpdate(SDL_LOG_CATEGORY_APPLICATION, SDL_LOG_PRIORITY_INFO, nullptr, &status));
        QVERIFY(!parseConnectionStatusUpdate(SDL_LOG_CATEGORY_APPLICATION, SDL_LOG_PRIORITY_INFO, "Connection status update: 1", nullptr));
    }
    void theNeutralNameReachesTheComputerWhateverTheHostReports_data()
    {
        QTest::addColumn<QString>("reported");

        // Whatever the rig calls itself, including the shapes a customer must never read.
        QTest::newRow("a machine name") << QStringLiteral("DESKTOP-7QK2M4L");
        QTest::newRow("an owner's chosen name") << QStringLiteral("Viktor's gaming PC");
        QTest::newRow("a rig nickname") << QStringLiteral("Rig 07 - Amman");
        QTest::newRow("a name with the engine's own suffix") << QStringLiteral("HOST - SeatHub");
        QTest::newRow("Arabic") << QString::fromUtf8("\xd8\xac\xd9\x87\xd8\xa7\xd8\xb2 \xd8\xa7\xd9\x84\xd8\xb9\xd9\x8a\xd9\x86");
        QTest::newRow("nothing at all") << QString();
        QTest::newRow("the neutral word already") << QStringLiteral("Playing");
    }

    void theNeutralNameReachesTheComputerWhateverTheHostReports()
    {
        QFETCH(QString, reported);

        // The engine's computer record reduced to the one field its window title is built from
        // (`m_Computer->name + " - SeatHub"`, ADR-0046). No suite links the backend, so the record is
        // a stand-in: the assignment the bridge makes is what is under test, and it is generic on
        // purpose.
        struct FakeComputer
        {
            QString name;
        };
        FakeComputer computer;
        computer.name = reported;

        SeatHubStreamWindow::applyNeutralName(&computer);

        QCOMPARE(computer.name, QStringLiteral("Playing"));
        // What the engine then builds: the neutral word and its own suffix, nothing of the rig.
        QCOMPARE(computer.name + QStringLiteral(" - SeatHub"), QStringLiteral("Playing - SeatHub"));
    }

    void theBridgeAppliesTheNeutralNameWhereTheEnginesComputerIsBuilt()
    {
        // The seam is only as good as its call site, and the call site is in a file this binary cannot
        // build (it drags the engine in). So the file is read: the record is made in
        // `MoonlightPairedHost`'s constructor, and the neutral name is applied to it there, before
        // anything else can hand it to the engine. The engine's own title code is not edited -
        // `git diff v6.1.0..HEAD -- app/streaming` is the gate for that, and it names only the two
        // files ADR-0046 and ADR-0055 allow.
        QDir dir(QCoreApplication::applicationDirPath());
        QString source;
        for (int depth = 0; depth < 8 && source.isEmpty(); ++depth) {
            QFile file(dir.filePath(QStringLiteral("app/seathub/moonlight_engine_session.cpp")));
            if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
                source = QString::fromUtf8(file.readAll());
            }
            else if (!dir.cdUp()) {
                break;
            }
        }
        QVERIFY2(!source.isEmpty(), "moonlight_engine_session.cpp could not be located");

        const int constructor = source.indexOf(QStringLiteral("MoonlightPairedHost::MoonlightPairedHost("));
        QVERIFY(constructor >= 0);
        const int bodyEnd = source.indexOf(QStringLiteral("MoonlightPairedHost::~MoonlightPairedHost"));
        QVERIFY(bodyEnd > constructor);
        const QString constructorBody = source.mid(constructor, bodyEnd - constructor);
        QVERIFY2(constructorBody.contains(QStringLiteral("new NvComputer(http, serverInfo)")),
                 "the computer record is built here");
        QVERIFY2(constructorBody.contains(QStringLiteral("SeatHubStreamWindow::applyNeutralName(m_computer)")),
                 "and the neutral name is applied to it before anything else sees it");
        QVERIFY2(source.contains(QStringLiteral("stream_window_name.h")), "the seam's header is the source");

        // No line of the file hands the rig's own name to anything a customer could read.
        QVERIFY2(!source.contains(QStringLiteral("computer()->name")),
                 "nothing may read the rig's name back out of the record");
    }

    void theConfirmedActiveAnswerReachesAnAlreadyOpenQuestion()
    {
        // CR-02b (08-09 r3 repair): the adapter must not answer "a question is already open" from its
        // own `isOpen()`/`bringToFront()` branch, because that bypasses the dialog seam which applies
        // a newly confirmed ACTIVE context to the deck already on screen. The file is read as text
        // for the same reason as the row above: it drags the engine in, and this binary cannot build
        // it. `tst_stream_close` proves the seam itself upgrades an open question.
        QDir dir(QCoreApplication::applicationDirPath());
        QString source;
        for (int depth = 0; depth < 8 && source.isEmpty(); ++depth) {
            QFile file(dir.filePath(QStringLiteral("app/seathub/moonlight_engine_session.cpp")));
            if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
                source = QString::fromUtf8(file.readAll());
            }
            else if (!dir.cdUp()) {
                break;
            }
        }
        QVERIFY2(!source.isEmpty(), "moonlight_engine_session.cpp could not be located");

        const int start = source.indexOf(
            QStringLiteral("bool MoonlightEngineSession::requestEndChoiceWithContext("));
        QVERIFY(start >= 0);
        const int end = source.indexOf(
            QStringLiteral("void MoonlightEngineSession::openEndChoiceOverStream("));
        QVERIFY(end > start);
        const QString body = source.mid(start, end - start);
        QVERIFY2(body.contains(QStringLiteral("EndChoiceDialog::requestOverStream(activeStream)")),
                 "an already-open question must be answered through the dialog seam");
        QVERIFY2(!body.contains(QStringLiteral("bringToFront")),
                 "the adapter must not return from its own isOpen() branch");
    }

    void initTestCase()
    {
        qRegisterMetaType<PairedHostPtr>("PairedHostPtr");
    }

    // --- nothing attached: fail closed, never a stand-in -----------------------------------

    void withNoSessionAttachedStartFailsClosedInsteadOfFallingBack()
    {
        SessionLifecycle lifecycle;
        QVERIFY(lifecycle.upstreamSession() == nullptr);
        QVERIFY(!lifecycle.active());

        // The regression this test exists for: this used to start the Plan 03-02 tracer and return
        // true, so the facade reported a stream that was a timed fake.
        QVERIFY2(!lifecycle.start(nullptr),
                 "with no engine session attached, start() must refuse rather than substitute one");
        QVERIFY2(!lifecycle.active(), "a refused start must not leave the lifecycle active");

        // And nothing has become attachable behind the caller's back.
        QVERIFY(lifecycle.upstreamSession() == nullptr);
    }

    void theHudPublisherWithNoSessionRefusesAndKeepsItsHandsOff()
    {
        SessionLifecycle lifecycle;
        SDL_Surface* surface = reinterpret_cast<SDL_Surface*>(quintptr(0x1234));

        // False means "the engine did not take it", and the caller then owns the surface. The
        // lifecycle must not free it: it has no idea where it came from.
        QVERIFY(!lifecycle.publishOverlaySurface(surface));
    }

    // --- the eight engine signals reach SeatHub's own signals ------------------------------

    void everyEngineSignalReachesTheLifecyclesOwnSignals()
    {
        SessionLifecycle lifecycle;
        auto* engine = new FakeEngineSession;
        lifecycle.attachSession(engine);
        QCOMPARE(lifecycle.upstreamSession(), static_cast<QObject*>(engine));

        QSignalSpy starting(&lifecycle, &SessionLifecycle::stageStarting);
        QSignalSpy failed(&lifecycle, &SessionLifecycle::stageFailed);
        QSignalSpy started(&lifecycle, &SessionLifecycle::connectionStarted);
        QSignalSpy launchError(&lifecycle, &SessionLifecycle::displayLaunchError);
        QSignalSpy launchWarning(&lifecycle, &SessionLifecycle::displayLaunchWarning);
        QSignalSpy quitting(&lifecycle, &SessionLifecycle::quitStarting);
        QSignalSpy finished(&lifecycle, &SessionLifecycle::sessionFinished);
        QSignalSpy ready(&lifecycle, &SessionLifecycle::readyForDeletion);

        emit engine->stageStarting(QStringLiteral("RTSP handshake"));
        emit engine->stageFailed(QStringLiteral("RTSP handshake"), 2, QStringLiteral("47984"));
        emit engine->connectionStarted();
        emit engine->displayLaunchError(QStringLiteral("display mode refused"));
        emit engine->displayLaunchWarning(QStringLiteral("HDR ignored"));
        emit engine->quitStarting();
        emit engine->sessionFinished(0);

        QCOMPARE(starting.count(), 1);
        QCOMPARE(starting.at(0).at(0).toString(), QStringLiteral("RTSP handshake"));
        QCOMPARE(failed.count(), 1);
        QCOMPARE(failed.at(0).at(0).toString(), QStringLiteral("RTSP handshake"));
        QCOMPARE(failed.at(0).at(1).toInt(), 2);
        QCOMPARE(failed.at(0).at(2).toString(), QStringLiteral("47984"));
        QCOMPARE(started.count(), 1);
        QCOMPARE(launchError.count(), 1);
        QCOMPARE(launchWarning.count(), 1);
        QCOMPARE(quitting.count(), 1);
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished.at(0).at(0).toInt(), 0);

        // `readyForDeletion` is the release signal, and it is asserted separately below; it arrives
        // from the engine's cleanup task, not from the stream loop.
        QCOMPARE(ready.count(), 0);
    }

    // --- both directions: the lifecycle drives, and is driven ---------------------------------

    void startDrivesTheAttachedSessionAndInterruptReachesIt()
    {
        SessionLifecycle lifecycle;
        auto* engine = new FakeEngineSession;
        lifecycle.attachSession(engine);

        QSignalSpy activeChanged(&lifecycle, &SessionLifecycle::activeChanged);

        QVERIFY(lifecycle.start(nullptr));
        QCOMPARE(engine->runs.size(), 1);
        QCOMPARE(engine->runs.at(0), static_cast<QWindow*>(nullptr));
        QVERIFY(lifecycle.active());
        QVERIFY(activeChanged.count() >= 1);

        // A second start while one is running is refused, not queued.
        QVERIFY(!lifecycle.start(nullptr));
        QCOMPARE(engine->runs.size(), 1);

        lifecycle.interrupt();
        QCOMPARE(engine->interrupts, 1);
    }

    /// 999.6 #39: Start+Select+L1+R1 on a controller ends the picture unless `NO_GAMEPAD_QUIT` is
    /// `1`. The engine reads it at each button press, so it has to be set by the time it runs.
    void theControllerQuitIsOffBeforeTheEngineRuns()
    {
        qunsetenv("NO_GAMEPAD_QUIT");

        SessionLifecycle lifecycle;
        auto* engine = new FakeEngineSession;
        lifecycle.attachSession(engine);

        QVERIFY(lifecycle.start(nullptr));

        QCOMPARE(engine->runs.size(), 1);
        QCOMPARE(engine->gamepadQuitAtRun, QByteArray("1"));
    }

    void theHudPublisherReachesTheAttachedSession()
    {
        SessionLifecycle lifecycle;
        auto* engine = new FakeEngineSession;
        lifecycle.attachSession(engine);

        SDL_Surface* surface = reinterpret_cast<SDL_Surface*>(quintptr(0x5678));
        QVERIFY(lifecycle.publishOverlaySurface(surface));
        QCOMPARE(engine->published.size(), 1);
        QCOMPARE(engine->published.at(0), surface);

        // Hiding the overlay is a publish too - a null surface is the contract's "hide".
        QVERIFY(lifecycle.publishOverlaySurface(nullptr));
        QCOMPARE(engine->published.size(), 2);
        QCOMPARE(engine->published.at(1), static_cast<SDL_Surface*>(nullptr));
    }

    // --- release is not destruction -----------------------------------------------------------

    void readyForDeletionDetachesWithoutDestroyingTheSession()
    {
        SessionLifecycle lifecycle;
        auto* engine = new FakeEngineSession;
        QPointer<EngineSession> guard(engine);
        lifecycle.attachSession(engine);
        QVERIFY(lifecycle.start(nullptr));

        QSignalSpy ready(&lifecycle, &SessionLifecycle::readyForDeletion);
        QSignalSpy upstreamChanged(&lifecycle, &SessionLifecycle::upstreamSessionChanged);
        QSignalSpy activeChanged(&lifecycle, &SessionLifecycle::activeChanged);

        emit engine->readyForDeletion();

        QCOMPARE(ready.count(), 1);
        QVERIFY(!lifecycle.active());
        QVERIFY2(lifecycle.upstreamSession() == nullptr, "release must detach the session");
        QVERIFY(upstreamChanged.count() >= 1);
        QVERIFY(activeChanged.count() >= 1);

        // Crucial, and the reason the lifecycle does not own the session: this signal is emitted
        // from the engine's own cleanup task, so the object is still in use. Deleting it here - as
        // this class used to - would be a use-after-free. The facade destroys it later.
        QVERIFY2(!guard.isNull(), "the lifecycle must not destroy the session it was handed");

        // Detached means the next start refuses again: there is no session to run.
        QVERIFY(!lifecycle.start(nullptr));
        QCOMPARE(engine->runs.size(), 1);

        // The signals are disconnected too, so a late engine emission is not re-emitted for a
        // released session.
        emit engine->stageStarting(QStringLiteral("late"));
        QSignalSpy starting(&lifecycle, &SessionLifecycle::stageStarting);
        emit engine->stageStarting(QStringLiteral("late"));
        QCOMPARE(starting.count(), 0);

        delete engine;
    }

    void attachingIsRefusedWhileASessionIsRunning()
    {
        SessionLifecycle lifecycle;
        auto* first = new FakeEngineSession;
        lifecycle.attachSession(first);
        QVERIFY(lifecycle.start(nullptr));

        auto* second = new FakeEngineSession;
        lifecycle.attachSession(second);

        QCOMPARE(lifecycle.upstreamSession(), static_cast<QObject*>(first));

        // Detaching an idle lifecycle is allowed, and takes effect: the null start proves it.
        emit first->readyForDeletion();
        lifecycle.attachSession(nullptr);
        QVERIFY(lifecycle.upstreamSession() == nullptr);
        QVERIFY(!lifecycle.start(nullptr));

        delete first;
        delete second;
    }

    // --- the ordering the facade depends on ---------------------------------------------------

    void theSeamAnnouncesTheHostBeforeItReportsSuccess()
    {
        ProductionPairingSeam seam;
        seam.setHandshake([](const PairingTarget&) {
            PairingHandshakeResult result;
            result.ok = true;
            result.clientIdentity = QStringLiteral("fingerprint");
            result.host = std::make_shared<FakePairedHost>();
            return result;
        });

        int order = 0;
        int hostOrder = 0;
        int doneOrder = 0;

        // No context object: a direct connection, so the order below is the order of execution
        // inside `ProductionPairingSeam::finish()`.
        connect(&seam, &ProductionPairingSeam::hostResolved, &seam, [&]() { hostOrder = ++order; });

        QSignalSpy hosts(&seam, &ProductionPairingSeam::hostResolved);
        seam.pair(targetForFakeHandshake(), [&](bool ok, const QString&, const QString&) {
            QVERIFY(ok);
            doneOrder = ++order;
        });

        QTRY_VERIFY(doneOrder != 0);

        QCOMPARE(hostOrder, 1);
        QCOMPARE(doneOrder, 2);
        QVERIFY2(hostOrder < doneOrder,
                 "the host must arrive before the completion: handlePairingCompleted() starts the "
                 "stream, and it has to find the engine session already attached");
        QCOMPARE(hosts.count(), 1);
    }

    void theSeamAnnouncesNoHostOnAFailure()
    {
        ProductionPairingSeam seam;
        seam.setHandshake([](const PairingTarget&) {
            PairingHandshakeResult result;
            result.ok = false;
            result.engineError = QStringLiteral("PIN_WRONG");
            return result;
        });

        QSignalSpy hosts(&seam, &ProductionPairingSeam::hostResolved);

        int doneCalls = 0;
        bool sawOk = true;
        seam.pair(targetForFakeHandshake(), [&](bool ok, const QString&, const QString&) {
            ++doneCalls;
            sawOk = ok;
        });

        QTRY_COMPARE(doneCalls, 1);
        QVERIFY2(!sawOk, "a failed handshake must report failure, never a paired host");
        QCOMPARE(hosts.count(), 0);
    }

    // --- W1: the release is permitted when SeatHub's own readyForDeletion arrives -------------

    void theEngineSessionIsReleasedWhenSeatHubsReadySignalArrives()
    {
        SessionLifecycle lifecycle;
        int destructions = 0;
        FacadeRelease facade(&lifecycle);

        auto* engine = new CountingEngineSession(&destructions);
        QPointer<EngineSession> guard(engine);
        facade.attach(engine);
        QVERIFY(lifecycle.start(nullptr));

        // A direct same-thread connection, exactly as `SeatHubClient` connects at
        // `seathub_client.cpp:253`. The values recorded here are the ones `releaseEngineSession()`
        // reads when it decides whether the finished engine object may be released.
        bool activeWhenTheFacadeSeesTheSignal = true;
        bool attachedWhenTheFacadeSeesTheSignal = true;
        QObject facadeSlot;
        connect(&lifecycle, &SessionLifecycle::readyForDeletion, &facadeSlot, [&]() {
            activeWhenTheFacadeSeesTheSignal = lifecycle.active();
            attachedWhenTheFacadeSeesTheSignal = lifecycle.upstreamSession() != nullptr;
            facade.release();
        });

        emit engine->readyForDeletion();

        // Pre-fix this fails: `m_active` was cleared *after* the emission, so the facade saw an
        // active lifecycle, refused the release, and the finished engine object outlived the
        // session it belonged to.
        QVERIFY2(!activeWhenTheFacadeSeesTheSignal,
                 "readyForDeletion reaches a direct connection with the lifecycle still reporting "
                 "itself active; releaseEngineSession() refuses an active lifecycle, so the engine "
                 "object is retained past the end of the session");
        QVERIFY2(!attachedWhenTheFacadeSeesTheSignal,
                 "the session is over by the time this signal arrives; the lifecycle must already "
                 "have detached it");
        QCOMPARE(facade.refusals, 0);
        QCOMPARE(facade.releases, 1);

        // `deleteLater()` is the facade's own release, so the destruction belongs to the event
        // loop and never to the engine's own emission. Nothing is gone yet.
        QCOMPARE(destructions, 0);
        QVERIFY(!guard.isNull());

        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCOMPARE(destructions, 1);
        QVERIFY(guard.isNull());
    }

    void aSecondSessionGetsAFreshEngineAndTheFirstIsDestroyedExactlyOnce()
    {
        SessionLifecycle lifecycle;
        int firstDestructions = 0;
        int secondDestructions = 0;
        FacadeRelease facade(&lifecycle);

        auto* first = new CountingEngineSession(&firstDestructions);
        QPointer<EngineSession> firstGuard(first);
        facade.attach(first);
        QVERIFY(lifecycle.start(nullptr));

        QObject firstSlot;
        connect(&lifecycle, &SessionLifecycle::readyForDeletion, &firstSlot, [&]() {
            facade.release();
        });

        emit first->readyForDeletion();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

        // Between the two sessions: released at the end of its own session, not at the start of the
        // next one. Pre-fix this is the state that was never reached - the object stayed alive and
        // un-attached until the second session's host resolution released it.
        QVERIFY2(firstGuard.isNull(),
                 "the first session's engine must be released at the end of the first session, not "
                 "held until the second session's host resolution");
        QCOMPARE(firstDestructions, 1);
        QVERIFY(lifecycle.upstreamSession() == nullptr);
        QVERIFY(!lifecycle.active());

        // Session two starts from a clean lifecycle: a fresh engine is attached and driven, and the
        // facade's pointer is the new object, never the released one.
        auto* second = new CountingEngineSession(&secondDestructions);
        QPointer<EngineSession> secondGuard(second);
        facade.attach(second);
        QCOMPARE(facade.engine(), static_cast<EngineSession*>(second));
        QVERIFY(lifecycle.start(nullptr));
        QCOMPARE(lifecycle.upstreamSession(), static_cast<QObject*>(second));
        QCOMPARE(second->runs.size(), 1);

        emit second->readyForDeletion();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

        QCOMPARE(facade.releases, 2);
        QCOMPARE(facade.refusals, 0);
        QCOMPARE(secondDestructions, 1);
        QCOMPARE(firstDestructions, 1);   // exactly once: no re-release, no double-free
        QVERIFY(secondGuard.isNull());
    }
    // --- ADR-0190: the five customer command kinds map onto the engine's own combos ----------

    /// ADR-0190 AD-1: a customer command is the shortcut, so exactly these kinds send its letter.
    /// End is not here: it opens the end question through the facade and sends no key at all.
    void customerCommandKindsMapOntoTheEnginesOwnCombos_data()
    {
        QTest::addColumn<QString>("kind");
        QTest::addColumn<char>("letter");

        QTest::newRow("minimize") << QStringLiteral("minimize") << 'D';
        QTest::newRow("toggle_stats") << QStringLiteral("toggle_stats") << 'S';
        QTest::newRow("toggle_fullscreen") << QStringLiteral("toggle_fullscreen") << 'X';
        QTest::newRow("release_input") << QStringLiteral("release_input") << 'Z';
        // ADR-0190 AD-3: only the five kinds exist; End asks the question and sends no key.
        QTest::newRow("end_question sends no key") << QStringLiteral("end_question") << '\0';
        QTest::newRow("an unknown kind sends no key") << QStringLiteral("reboot") << '\0';
    }

    void customerCommandKindsMapOntoTheEnginesOwnCombos()
    {
        QFETCH(QString, kind);
        QFETCH(char, letter);
        QCOMPARE(seathub::specialComboLetterForCommand(kind), letter);
    }
};

QTEST_MAIN(TstEngineSeam)

#include "tst_engine_seam.moc"
