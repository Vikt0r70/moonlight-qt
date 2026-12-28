/*****************************************************************************
 * SeatHub fork - the facade's own tests (the phase verifier's W2).
 *
 * Before this suite, no binary in this tree compiled `app/seathub/seathub_client.cpp` or
 * `moonlight_engine_session.cpp`. The app build was the only thing that ever saw them, which is
 * how three compile errors - a missing `<QThread>` include, a call to the private
 * `NvComputer::sortAppList()`, and a non-const `NvApp::isInitialized()` called through a const
 * reference - reached a tree that was passing every test suite it had (03-06 closure, N2).
 *
 * Two translation units the facade needs cannot come with it, and both are substituted at their
 * own seam rather than faked inside the facade:
 *
 *   * `moonlight_engine_session.cpp` builds upstream's `Session` and drags the whole engine in
 *     with it. Its factory is replaced here with one that returns null - which is the facade's
 *     documented fail-closed contract - and the engine itself is injected the way the fork's seam
 *     already allows: `SeatHubClient::session()` is public, so a test attaches its own
 *     `EngineSession` and the *real* facade drives it.
 *   * `pairing_handshake.cpp` needs a live Sunshine host. Its entry point is replaced with one
 *     that fails, which is also its documented behaviour when no host answers.
 *
 * What this suite proves that nothing else could:
 *
 *   1. The facade compiles and links at all, and constructs in its restore state (Phase 5 plan 02).
 *   2. The composite runs: the facade drives the attached engine (Play, D-02 interrupt, the
 *      streaming/home transition on the lifecycle's signals) - the hop the gap-closure report
 *      could only read.
 *   3. `readyForDeletion` at the facade starts the documented teardown sequence, once per
 *      session, and the second session tears down exactly like the first (defect F-9, whose
 *      guard used to read `TeardownController::stage()` - a stage that is sticky at `Done`).
 *      `tst_teardown` proves the controller works when called; nothing proved the facade called
 *      it. This does.
 *
 * Build recipe:
 *   call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
 *   set PATH=C:\Qt\6.11.2\msvc2022_64\bin;%PATH%
 *   cd tests && qmake tst_facade_wiring.pro && jom && tst_facade_wiring.exe -o tst_facade_wiring-out.txt,txt
 *****************************************************************************/

// 08-09: this suite now includes the end dialog header (whose `SDL.h` would otherwise rename this
// binary's own `main` to `SDL_main`), so the flag every other SDL-linking suite sets comes first.
#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif

#include <QtTest>
#include "seathub/pairing_seam.h"
#include <QBuffer>
#include <openssl/evp.h>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QSet>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <limits>
#include <QMutexLocker>
#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>
#include <QGuiApplication>
#include <QJSEngine>
#include <QJSValue>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QScopedPointer>
#include <QSemaphore>
#include <QSignalSpy>
#include <QSettings>
#include <QStringList>
#include <QTemporaryDir>
#include <QThread>
#include <QTimeZone>
#include <QTimer>
#include <QUrlQuery>
#include <QWindow>

#include <atomic>
#include <chrono>
#include <cstring>
#include <functional>
#include <future>
#include <memory>
#include <thread>

#include "seathub/control_plane_client.h"
#include "seathub/countries.h"
#include "seathub/duration_text.h"
#include "seathub/end_choice_dialog.h"
#include "seathub/engine_session.h"
#include "seathub/evidence_journal.h"
#include "seathub/jordan_time.h"
#include "seathub/moonlight_engine_session.h"
#include "seathub/pairing_handshake.h"
#include "seathub/port_test_relay.h"
#include "seathub/quality_outbox.h"
#include "seathub/release_signature.h"
#include "seathub/reporting_consent.h"
#include "seathub/seathub_client.h"
#include "seathub/session_lifecycle.h"
#include "seathub/teardown_controller.h"
#include "seathub/telemetry.h"
#include "seathub/token_store.h"
#include "seathub/update_feed_client.h"
#include "seathub/web_origin.h"
#include "settings/streamingpreferences.h"

// ---------------------------------------------------------------- the two stitched seams -------
//
// These are the definitions of the two translation units this binary deliberately does not link.
// Both are unreachable-by-construction in this test (no host is ever paired, no engine is ever
// built), and both report the fail-closed answer their production counterparts document for
// exactly this situation.

// 06.6-18 (T-06.6-52): `create()` always returns null below, so a real engine can never be
// observed as attached in this binary - but whether `handleHostResolved()` even REACHED `create()`
// is exactly what a stale, session-mismatched host must never do. This counts calls so a test can
// tell "dropped before create()" from "reached create() and failed closed the ordinary way" - the
// two things `handleHostResolved()`'s session-id check must tell apart.
int g_engineCreateCalls = 0;
EngineLaunchReason g_engineCreateReason = EngineLaunchReason::CreateFailed;
std::function<void()> g_engineFactoryHook;

MoonlightEngineSession* MoonlightEngineSession::create(const PairedHostPtr&, QObject* parent,
                                                       EngineLaunchReason* reason)
{
    Q_UNUSED(parent);
    ++g_engineCreateCalls;
    if (reason != nullptr) {
        *reason = g_engineCreateReason;
    }
    if (g_engineFactoryHook) {
        g_engineFactoryHook();
    }
    // The production factory returns null when the host is not a `MoonlightPairedHost` or its
    // application list does not name a single application, and the caller then fails closed
    // instead of substituting a stub. Returning null here is that same answer: no host is paired
    // in this test environment.
    return nullptr;
}

// Phase 5 plan 12 (CUST-17): `create()` above always returns null, so `handleHostResolved()`
// never reaches a real `MoonlightEngineSession` to call this on - it is unreachable-by-
// construction in this binary, exactly like `create()` itself. Defined only so this translation
// unit links without pulling in the real engine (`moonlight_engine_session.cpp`, deliberately not
// part of this suite - see this file's own header).
void MoonlightEngineSession::setDebugLineFilter(const QStringList&)
{
}

// Plan 14 (D-09/D-13): the same unreachable-by-construction reasoning as `setDebugLineFilter()`
// above - `create()` always returns null, so `handleHostResolved()` never reaches a real
// `MoonlightEngineSession` to call `setTextRasterizer()` on. Defined only so this translation
// unit links without pulling in the real engine (Rule 3, `<shared_tree_rules>`: not in Plan 14's
// own `files_modified`, added the same way 06.3-15 and 06.3-30 added their own link-only stubs
// here - see those plans' SUMMARYs).
void MoonlightEngineSession::setTextRasterizer(Overlay::OverlayManager::TextRasterizer, void*)
{
}

// CUST-22 / ADR-0176: declared in `engine_session.h` and defined in the real adapter, which this
// suite deliberately does not link. Every facade test that asks reaches a `FakeEngineSession`
// whose `requestEndChoice()` succeeds, so these definitions are reached only by the facade's
// engine-free routes (connecting/pairing); they count those calls so the dismissal sites can be
// asserted, and pretend the question opened so the route's return value is the real one.
namespace seathub {
int g_showEndChoiceCalls = 0;
int g_dismissEndChoiceCalls = 0;
bool g_showEndChoiceRefuse = false;
/// 08-09 (H11): the stream context the last route handed the (stubbed) dialog, so a test can tell
/// whether it would have drawn the active-stream cost line or the free-ending one.
bool g_showEndChoiceActive = false;
/// 04-29 T2: the last answer a route handed the (stubbed) End question, so a test can answer it the
/// way the dialog does after the customer has chosen.
std::function<void(const EndChoiceAnswer&)> g_endChoiceAnswer;
bool showEndChoiceOnQtOwner(QWindow*, bool activeStream, const std::function<void(const EndChoiceAnswer&)>& answer)
{
    ++g_showEndChoiceCalls;
    g_showEndChoiceActive = activeStream;
    g_endChoiceAnswer = answer;
    return !g_showEndChoiceRefuse;
}
void dismissEndChoice()
{
    ++g_dismissEndChoiceCalls;
}
bool g_endChoiceOpen = false;
bool endChoiceOpen()
{
    return g_endChoiceOpen;
}
} // namespace seathub

// Plan 09 correction: the facade's own recovered-pairing record is produced through the REAL
// production route (the seam's clear-and-retry, the controller, then the facade), and the only
// part of that route a test binary cannot run is upstream's handshake against a live Sunshine.
// Armed by `aRecoveredPairingEmitsExactlyOneInfoPlayStepWithTheFrozenRecord` alone: every other
// test in this suite keeps the original always-fail answer (and, because no other test grants a
// pairing target, none of them ever reaches this function at all).
bool g_recoveredHandshakeArmed = false;
bool g_noAppHandshakeArmed = false;
bool g_failedRetryHandshakeArmed = false;
// T093: a first attempt that fails with the conflict tag, then a retry that blocks (and says so) until
// the test releases it. The seam has published the first failure by the time the retry is entered.
bool g_blockedRetryHandshakeArmed = false;
QSemaphore g_blockedRetryEntered;
QSemaphore g_blockedRetryGate;
int g_handshakeCalls = 0;
// ADR-0074 W03: how many times the seam fell back to (or started with) the normal handshake, in any
// mode. `g_handshakeCalls` above counts only the armed retry scenarios.
int g_plainHandshakeRuns = 0;

PairingHandshakeResult runUpstreamPairingHandshake(const PairingTarget&)
{
    ++g_plainHandshakeRuns;
    if (g_noAppHandshakeArmed) {
        PairingHandshakeResult paired;
        paired.ok = true;
        paired.clientIdentity = QStringLiteral("no-app-identity");
        paired.host = std::make_shared<PairedHost>();
        return paired;
    }
    if (g_blockedRetryHandshakeArmed) {
        ++g_handshakeCalls;
        if (g_handshakeCalls == 1) {
            PairingHandshakeResult conflict;
            conflict.attemptStep = QStringLiteral("pair_server_info");
            conflict.stepClass = QStringLiteral("http_4xx");
            conflict.pairingConflict = true;
            conflict.engineError = QStringLiteral("fixture conflict before blocked retry");
            return conflict;
        }
        g_blockedRetryEntered.release();
        g_blockedRetryGate.tryAcquire(1, 30000);
        // A late, proper worker result: after a cancel it must reach nobody.
        PairingHandshakeResult late;
        late.ok = true;
        late.clientIdentity = QStringLiteral("cancelled-late-identity");
        late.host = std::make_shared<PairedHost>();
        return late;
    }
    if (g_failedRetryHandshakeArmed) {
        ++g_handshakeCalls;
        if (g_handshakeCalls == 1) {
            PairingHandshakeResult conflict;
            conflict.attemptStep = QStringLiteral("pair_server_info");
            conflict.stepClass = QStringLiteral("http_4xx");
            conflict.pairingConflict = true;
            conflict.engineError = QStringLiteral("fixture conflict before retry");
            return conflict;
        }
        PairingHandshakeResult rejected;
        rejected.attemptStep = QStringLiteral("pair_handshake");
        rejected.stepClass = QStringLiteral("pin_rejected");
        rejected.engineError = QStringLiteral("fixture retry rejection text");
        return rejected;
    }
    if (g_recoveredHandshakeArmed) {
        ++g_handshakeCalls;
        if (g_handshakeCalls == 1) {
            // Exactly what production builds for the rig's HTTP 409 on getservercert
            // (`pairing_handshake.cpp`): the conflict tag is what makes the seam clear the rig's
            // pending session and retry once. Its own step/class are the mapper's - the recovered
            // record the ADR freezes is the seam's to produce.
            PairingHandshakeResult conflict;
            conflict.attemptStep = QStringLiteral("pair_server_info");
            conflict.stepClass = QStringLiteral("http_4xx");
            conflict.pairingConflict = true;
            conflict.engineError = QStringLiteral(
                "the rig did not answer the server-info request (HTTP 409)");
            return conflict;
        }
        PairingHandshakeResult paired;
        paired.ok = true;
        paired.clientIdentity = QStringLiteral("recovered-identity");
        paired.host = std::make_shared<PairedHost>();
        return paired;
    }

    PairingHandshakeResult result;
    result.ok = false;
    result.engineError = QStringLiteral("no Sunshine host exists in this test environment");
    return result;
}

// ADR-0074 W03 / X02: the other two entry points of `pairing_handshake.cpp`, substituted the same
// way. The warm-return check answers "paired" only when a test arms it, and counts every call; the
// client certificate fingerprint is empty (so a Play body stays `{}`) unless a test sets one.
bool g_warmCheckArmed = false;
int g_warmChecks = 0;
QString g_ownCertFingerprint;

PairingHandshakeResult runUpstreamWarmReturnCheck(const PairingTarget&, const QByteArray&)
{
    ++g_warmChecks;
    PairingHandshakeResult result;
    if (g_warmCheckArmed) {
        result.ok = true;
        result.clientIdentity = QStringLiteral("warm-identity");
        result.host = std::make_shared<PairedHost>();
    }
    return result;
}

QString ownClientCertificateFingerprint()
{
    return g_ownCertFingerprint;
}

namespace {

const char* kAccessToken = "opaque-access-token";
const char* kPlaintextMarker = "sb_rt_PLAINTEXT-MARKER-4F7K";

// REL-06: the suite's own Ed25519 key (RFC 8032 test vector 1). The feed rows this suite writes
// are signed exactly as the release pipeline signs them, and the client is handed this public key
// through setReleasePublicKeyForTesting(). The real private key exists only in Infisical.
const char* const kReleaseTestSeedHex =
    "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60";

QByteArray releaseTestPublicKey()
{
    return QByteArray::fromHex("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a");
}

QString signReleaseRow(const QString& version, const QString& url, const QString& sha256)
{
    const QByteArray payload = ReleaseSignature::payload(version, url, sha256);
    const QByteArray seed = QByteArray::fromHex(kReleaseTestSeedHex);
    EVP_PKEY* key = EVP_PKEY_new_raw_private_key(
        EVP_PKEY_ED25519, nullptr, reinterpret_cast<const unsigned char*>(seed.constData()),
        size_t(seed.size()));
    QByteArray signature;
    if (key) {
        EVP_MD_CTX* ctx = EVP_MD_CTX_new();
        if (ctx) {
            unsigned char out[64];
            size_t outLen = sizeof(out);
            if (EVP_DigestSignInit(ctx, nullptr, nullptr, nullptr, key) == 1
                && EVP_DigestSign(ctx, out, &outLen,
                                  reinterpret_cast<const unsigned char*>(payload.constData()),
                                  size_t(payload.size())) == 1) {
                signature = QByteArray(reinterpret_cast<const char*>(out), int(outLen));
            }
        }
        EVP_MD_CTX_free(ctx);
        EVP_PKEY_free(key);
    }
    return QString::fromLatin1(signature.toBase64());
}

/// Plan 09 correction: stops the process-wide `LogShipper` on EVERY exit path of the test that
/// starts it (a `QVERIFY` failure returns early), so its worker - and the lambda it captured
/// from that test's locals - never outlives the test. Declared last in the test so it runs
/// first, before the capture locals it must not outlive are destroyed.
struct StopShipperOnScopeExit
{
    ~StopShipperOnScopeExit() { LogShipper::instance().stop(); }
};

class FakeReply : public QNetworkReply
{
    Q_OBJECT

public:
    FakeReply(int httpStatus, const QByteArray& body, QObject* parent, int delayMs = 0)
        : QNetworkReply(parent)
    {
        if (httpStatus == 0) {
            // The transport never produced a response: an unreachable control plane.
            setError(QNetworkReply::HostNotFoundError, QStringLiteral("no route to control plane"));
        }
        else {
            setAttribute(QNetworkRequest::HttpStatusCodeAttribute, QVariant(httpStatus));
        }
        m_buffer.setData(body);
        m_buffer.open(QIODevice::ReadOnly);
        open(QIODevice::ReadOnly);
        QTimer::singleShot(delayMs, this, [this]() { complete(); });
    }

    /// Answer a held request with a different status than the one it was created with.
    void setHttpStatus(int httpStatus)
    {
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, QVariant(httpStatus));
        if (httpStatus == 0) {
            setError(QNetworkReply::HostNotFoundError, QStringLiteral("host not found"));
        }
    }

    /// Finish the reply now, once. Used by the R7 F2 case to release an End that was deliberately
    /// held open, without waiting for its timer.
    void complete()
    {
        if (m_completed) {
            return;
        }
        m_completed = true;
        setFinished(true);
        emit finished();
    }

    void abort() override {}
    qint64 readData(char* data, qint64 maxSize) override { return m_buffer.read(data, maxSize); }
    qint64 bytesAvailable() const override
    {
        return m_buffer.size() + QNetworkReply::bytesAvailable();
    }

private:
    QBuffer m_buffer;
    bool m_completed = false;
};

/// The control plane as the facade's teardown sees it: `POST /end` succeeds, `GET
/// /api/sessions/{id}` reports the session terminal, and the pairing poll is refused (there is no
/// rig). Answers by path rather than by call position, because the pairing controller polls while
/// teardown runs and the two must not be confused.
class FakeControlPlane : public QNetworkAccessManager
{
    Q_OBJECT

    /// One hold a test asked for (`holdNext...`/`holdEndOccurrence`) and the reply meant for it.
    /// A release before the reply is stored marks the slot released; the request that arrives binds
    /// to that slot and is answered at once, so an early release is never lost.
    struct HoldSlot
    {
        QString route;
        FakeReply* reply = nullptr;
        bool released = false;
        bool hasStatus = false;
        int status = 0;
        bool occurrenceHeld = false;
        QString boundPath;
        int boundStatus = 0;
        QByteArray boundBody;
    };
    struct ReleaseAction
    {
        FakeReply* reply = nullptr;
        bool hasStatus = false;
        int status = 0;
    };

public:
    explicit FakeControlPlane(QObject* parent) : QNetworkAccessManager(parent) {}
    ~FakeControlPlane() override
    {
        QMutexLocker lock(&m_mutex);
        QStringList unmatched;
        const auto collect = [&unmatched](const QList<HoldSlot>& holds) {
            for (const HoldSlot& slot : holds) {
                if (slot.released && !slot.reply) {
                    unmatched.append(slot.route);
                }
            }
        };
        collect(m_walletHolds);
        collect(m_cancelHolds);
        collect(m_resumeHolds);
        collect(m_sessionGetHolds);
        collect(m_endHolds);
        if (!unmatched.isEmpty()) {
            QMutexLocker registryLock(&unmatchedReleaseMutex());
            unmatchedReleases().append(unmatched);
        }
    }

    /// Early releases still waiting for their request when their fake was destroyed. The test's
    /// cleanup() reads these on the test thread and fails the test naming the route.
    static QStringList takeUnmatchedReleases()
    {
        QMutexLocker lock(&unmatchedReleaseMutex());
        const QStringList out = unmatchedReleases();
        unmatchedReleases().clear();
        return out;
    }

    QStringList requestPaths() const
    {
        QMutexLocker lock(&m_mutex);
        return m_paths;
    }

    int countOfPathEndingWith(const QString& suffix) const
    {
        QMutexLocker lock(&m_mutex);
        int count = 0;
        for (const QString& path : m_paths) {
            if (path.endsWith(suffix)) {
                ++count;
            }
        }
        return count;
    }

    // What `GET /api/me`, `GET /api/wallet` and `POST /api/auth/logout` answer. Status 0 is a
    // transport failure.
    void answerMe(int status, const QByteArray& body)
    {
        QMutexLocker lock(&m_mutex);
        m_meStatus = status;
        m_meBody = body;
    }
    void answerWallet(int status, const QByteArray& body)
    {
        QMutexLocker lock(&m_mutex);
        m_walletStatus = status;
        m_walletBody = body;
    }
    /// 04-18 T2 (DS WR-03): keep the next `/api/wallet` answer pending until `releaseHeldWallet()`,
    /// so a test can stand at the seed point with the balance not yet known.
    void holdNextWalletAnswer()
    {
        QMutexLocker lock(&m_mutex);
        HoldSlot slot;
        slot.route = QStringLiteral("/api/wallet");
        m_walletHolds.append(slot);
    }
    void releaseHeldWallet()
    {
        releaseOneShot(m_walletHolds, QStringLiteral("releaseHeldWallet"),
                       QStringLiteral("/api/wallet"));
    }
    void answerLogout(int status)
    {
        QMutexLocker lock(&m_mutex);
        m_logoutStatus = status;
    }
    /// What `POST /api/sessions` (Play) answers. Status 0 is a transport failure.
    void answerPlay(int status, const QByteArray& body)
    {
        QMutexLocker lock(&m_mutex);
        m_playStatus = status;
        m_playBody = body;
    }
    /// Answers for the next `POST /api/sessions` requests, one each and in the order queued. Once they
    /// are used up `answerPlay()`'s answer applies again.
    void queuePlay(int status, const QByteArray& body)
    {
        QMutexLocker lock(&m_mutex);
        m_playQueue.append(qMakePair(status, body));
    }
    /// 04-29 T2 (D8): answers for the next `GET /api/me` reads, one each and in the order queued.
    /// Used up, `answerMe()`'s answer applies again - the restore that fails and the retry that
    /// follows it need two different answers.
    void queueMe(int status, const QByteArray& body)
    {
        QMutexLocker lock(&m_mutex);
        m_meQueue.append(qMakePair(status, body));
    }
    /// The `Idempotency-Key` of every `POST /api/sessions` so far, in order.
    QList<QByteArray> playIdempotencyKeys() const
    {
        QMutexLocker lock(&m_mutex);
        return m_playKeys;
    }

    /// Every Resume `Idempotency-Key`, in request order. A press is one key; a transport retry of
    /// that same press reuses it.
    QList<QByteArray> resumeKeys() const
    {
        QMutexLocker lock(&m_mutex);
        return m_resumeKeys;
    }

    /// The body every Resume `POST` carried, in request order - so a test can prove what actually
    /// left the client, not what a builder returns in isolation.
    QList<QByteArray> resumeBodies() const
    {
        QMutexLocker lock(&m_mutex);
        return m_resumeBodies;
    }
    /// What `POST /api/auth/login` answers (status 0 is a transport failure).
    void answerLogin(int status, const QByteArray& body)
    {
        QMutexLocker lock(&m_mutex);
        m_loginStatus = status;
        m_loginBody = body;
    }

    /// What `GET /api/sessions/{id}/pairing` answers. The default is the documented refusal (no rig is
    /// assigned), which stops pairing at once; 409 is "the rig is not ready yet", which keeps the poll
    /// going - and with it the session read that rides every tick.
    void answerPairing(int status, const QByteArray& body = QByteArray())
    {
        QMutexLocker lock(&m_mutex);
        m_pairingStatus = status;
        m_pairingBody = body;
        m_pairingCustom = true;
    }

    /// What `POST /api/sessions/{id}/end` answers. The default (never called) is 200
    /// `{"status":true}` - CR-02's own tests override it to a transport failure.
    void answerEnd(int status, const QByteArray& body = QByteArrayLiteral("{\"status\":true}"),
                   int delayMs = 0)
    {
        QMutexLocker lock(&m_mutex);
        m_endStatus = status;
        m_endBody = body;
        m_endDefaultBody = (body == QByteArrayLiteral("{\"status\":true}"));
        m_endDelay = delayMs;
    }

    /// What `POST /api/sessions/{id}/cancel` answers (3.53.0, ADR-0187 AD-1): 200 confirms, a 404
    /// is followed by the authoritative GET, and any 409 means the session became ACTIVE first.
    void answerCancel(int status, const QByteArray& body = QByteArrayLiteral("{\"status\":true}"))
    {
        QMutexLocker lock(&m_mutex);
        m_cancelStatus = status;
        m_cancelBody = body;
    }

    /// 08-04 T1 / ADR-0203 AD-8: what `POST /api/sessions/{id}/seat-hold` answers. 200 is the
    /// session read carrying `seat_hold` (idempotent), 404 is a server older than the route, 409 is
    /// the closed `seat_hold_not_offered` refusal.
    void answerSeatHold(int status, const QByteArray& body = QByteArray())
    {
        QMutexLocker lock(&m_mutex);
        m_seatHoldStatus = status;
        m_seatHoldBody = body;
    }

    /// 04-28-FIX F1 (CR-01): keep the next `/cancel` answer pending until `releaseHeldCancel()`,
    /// so a test can deliver a competing callback between the tap and the confirmation.
    void holdNextCancelAnswer()
    {
        QMutexLocker lock(&m_mutex);
        HoldSlot slot;
        slot.route = QStringLiteral("POST /api/sessions/{id}/cancel");
        m_cancelHolds.append(slot);
    }
    void releaseHeldCancel(int status)
    {
        releaseOneShot(m_cancelHolds, QStringLiteral("releaseHeldCancel"),
                       QStringLiteral("POST /api/sessions/{id}/cancel"), true, status);
    }

    /// ADR-0187 AD-2: the customer hold routes.
    void answerResume(int status, const QByteArray& body = QByteArray())
    {
        QMutexLocker lock(&m_mutex);
        m_resumeStatus = status;
        m_resumeBody = body;
    }
    /// One answer per Resume request, in order, so a transport failure can be followed by its retry.
    void queueResume(int status, const QByteArray& body = QByteArray())
    {
        QMutexLocker lock(&m_mutex);
        m_resumeQueue.append(qMakePair(status, body));
    }
    /// 04-30 T8 (row 1): keep the next `/resume` answer pending until `releaseHeldResume()`, so a
    /// test can press End hold (or a Play) while the first Resume request is still in flight.
    void holdNextResumeAnswer()
    {
        QMutexLocker lock(&m_mutex);
        HoldSlot slot;
        slot.route = QStringLiteral("POST /api/holds/{id}/resume");
        m_resumeHolds.append(slot);
    }
    bool hasHeldResume()
    {
        QMutexLocker lock(&m_mutex);
        for (const HoldSlot& slot : m_resumeHolds) {
            if (slot.reply && !slot.released) {
                return true;
            }
        }
        return false;
    }
    void releaseHeldResume()
    {
        releaseOneShot(m_resumeHolds, QStringLiteral("releaseHeldResume"),
                       QStringLiteral("POST /api/holds/{id}/resume"));
    }
    void answerEndHold(int status, const QByteArray& body = QByteArray())
    {
        QMutexLocker lock(&m_mutex);
        m_endHoldStatus = status;
        m_endHoldBody = body;
    }

    /// One answer per `/end` request, in order (both End routes share the request count), so a
    /// pending 200 on the first send can be followed by an accepted retry while both stay tellable
    /// apart. Without a queued answer the request uses `answerEnd`'s single status/body as before.
    void queueEnd(int status, const QByteArray& body = QByteArrayLiteral("{\"status\":true}"))
    {
        QMutexLocker lock(&m_mutex);
        m_endQueue.append(qMakePair(status, body));
    }
    /// Hold the `/end` reply for this 1-based End request occurrence until it is released by
    /// `releaseHeldEndAt`, so two same-byte sends can each be answered at the moment a test picks.
    void holdEndOccurrence(int occurrence)
    {
        QMutexLocker lock(&m_mutex);
        m_holdEndOccurrences.append(occurrence);
        HoldSlot slot;
        slot.route = QStringLiteral("POST /api/sessions/{id}/end");
        slot.occurrenceHeld = true;
        m_endHolds.append(slot);
    }
    int heldEndCount()
    {
        QMutexLocker lock(&m_mutex);
        int count = 0;
        for (const HoldSlot& slot : m_endHolds) {
            if (slot.occurrenceHeld && slot.reply) {
                ++count;
            }
        }
        return count;
    }
    /// Every `/end` or `/end-before-stream` request the fake has answered so far, so a test can
    /// hold the next one without hard-coding how many earlier teardown attempts sent.
    int endRequestCount()
    {
        QMutexLocker lock(&m_mutex);
        return m_endRequests;
    }
    /// Finish the held End reply at `index` (0 is the first one held), on its own thread.
    void releaseHeldEndAt(int index)
    {
        ReleaseAction action;
        bool found = false;
        QString failure;
        {
            QMutexLocker lock(&m_mutex);
            QList<HoldSlot*> held;
            for (HoldSlot& slot : m_endHolds) {
                if (slot.occurrenceHeld) {
                    held.append(&slot);
                }
            }
            if (index < 0 || index >= held.size()) {
                failure = QStringLiteral("releaseHeldEndAt(%1): no held %2 request at that index")
                              .arg(index)
                              .arg(QStringLiteral("POST /api/sessions/{id}/end"));
            }
            else if (held.at(index)->released) {
                failure = QStringLiteral("releaseHeldEndAt(%1): %2 was already released")
                              .arg(index)
                              .arg(held.at(index)->route);
            }
            else {
                HoldSlot& slot = *held.at(index);
                slot.released = true;
                action.reply = slot.reply;
                found = true;
            }
        }
        if (!found) {
            failRelease(failure);
            return;
        }
        deliverRelease(action);
    }

    /// Slice 3 / Task 2: hold the next `GET /api/sessions/{id}` (the owned read a POST 404 is
    /// reconciled through) until `releaseHeldSessionGetAt(0)`, so a test can inspect the intent,
    /// Home and Play while the read is in flight and then answer it. One shot: the next owned read
    /// only, and never a list, a pairing or a verify request. The answer body is the one configured
    /// when the request arrives (`answerSession`/`answerSessionBody`), exactly as an unheld read.
    void holdNextSessionGet()
    {
        QMutexLocker lock(&m_mutex);
        HoldSlot slot;
        slot.route = QStringLiteral("GET /api/sessions/{id}");
        m_sessionGetHolds.append(slot);
    }
    int heldSessionGetCount() const
    {
        QMutexLocker lock(&m_mutex);
        int count = 0;
        for (const HoldSlot& slot : m_sessionGetHolds) {
            if (slot.reply) {
                ++count;
            }
        }
        return count;
    }
    QString heldSessionGetPath(int index) const
    {
        QMutexLocker lock(&m_mutex);
        if (index < 0 || index >= m_sessionGetHolds.size()) {
            return QString();
        }
        return m_sessionGetHolds.at(index).boundPath;
    }
    int heldSessionGetStatus(int index) const
    {
        QMutexLocker lock(&m_mutex);
        if (index < 0 || index >= m_sessionGetHolds.size()) {
            return 0;
        }
        return m_sessionGetHolds.at(index).boundStatus;
    }
    QByteArray heldSessionGetBody(int index) const
    {
        QMutexLocker lock(&m_mutex);
        if (index < 0 || index >= m_sessionGetHolds.size()) {
            return QByteArray();
        }
        return m_sessionGetHolds.at(index).boundBody;
    }
    /// Finish the held owned read at `index` (0 is the first one held), on its own thread.
    void releaseHeldSessionGetAt(int index)
    {
        ReleaseAction action;
        bool found = false;
        QString failure;
        {
            QMutexLocker lock(&m_mutex);
            if (index < 0 || index >= m_sessionGetHolds.size()) {
                failure = QStringLiteral("releaseHeldSessionGetAt(%1): no held %2 request at that index")
                              .arg(index)
                              .arg(QStringLiteral("GET /api/sessions/{id}"));
            }
            else {
                HoldSlot& slot = m_sessionGetHolds[index];
                if (slot.released) {
                    failure = QStringLiteral("releaseHeldSessionGetAt(%1): %2 was already released")
                                  .arg(index)
                                  .arg(slot.route);
                }
                else {
                    slot.released = true;
                    action.reply = slot.reply;
                    found = true;
                }
            }
        }
        if (!found) {
            failRelease(failure);
            return;
        }
        deliverRelease(action);
    }

    /// R7 F2: finish the most recent stored `/end` reply now, on its own thread, so a test can hold
    /// an End open and then release it without waiting for the delay. With an older End still open,
    /// a release goes to that one; a test with two open Ends uses `releaseHeldEndAt`. A release
    /// that arrives before a delayed End reply is stored waits for it.
    void releaseHeldEnd()
    {
        ReleaseAction action;
        QString failure;
        {
            QMutexLocker lock(&m_mutex);
            bool done = false;
            for (int i = m_endHolds.size() - 1; i >= 0 && !done; --i) {
                HoldSlot& slot = m_endHolds[i];
                if (slot.reply && !slot.released) {
                    slot.released = true;
                    action.reply = slot.reply;
                    done = true;
                }
            }
            for (HoldSlot& slot : m_endHolds) {
                if (!done && !slot.reply && !slot.released) {
                    slot.released = true;
                    done = true;
                }
            }
            if (!done) {
                if (m_endDelay > 0) {
                    HoldSlot slot;
                    slot.route = QStringLiteral("POST /api/sessions/{id}/end");
                    slot.released = true;
                    m_endHolds.append(slot);
                }
                else {
                    failure = QStringLiteral("releaseHeldEnd: no held or delayed %1 request to release")
                                  .arg(QStringLiteral("POST /api/sessions/{id}/end"));
                }
            }
        }
        if (!failure.isEmpty()) {
            failRelease(failure);
            return;
        }
        deliverRelease(action);
    }

    /// V-OUTBOX ordering probe: run as the next `/end` request arrives, before any answer, so a test
    /// can prove the durable record already existed on disk before the first POST was sent.
    /// Installing the probe resets the count, so `/end` traffic before it does not consume it.
    void setEndProbe(std::function<bool()> probe)
    {
        QMutexLocker lock(&m_mutex);
        m_endProbe = std::move(probe);
        m_endRequests = 0;
        m_endOutboxExistedAtFirstEnd = false;
    }

    bool endOutboxExistedAtFirstEnd() const
    {
        QMutexLocker lock(&m_mutex);
        return m_endOutboxExistedAtFirstEnd;
    }

    /// What `POST /api/sessions/{id}/quality` answers. The default (never called) is 200
    /// `{"status":true}`.
    void answerQuality(int status, const QByteArray& body = QByteArrayLiteral("{\"status\":true}"))
    {
        QMutexLocker lock(&m_mutex);
        m_qualityStatus = status;
        m_qualityBody = body;
    }
    /// What `POST /api/sessions/{id}/evidence` (ADR-0105) answers. The default (never called) is 200
    /// with the documented stored/duplicates/rejected counts.
    void answerEvidence(int status,
                        const QByteArray& body = QByteArrayLiteral(
                            "{\"stored\":1,\"duplicates\":0,\"rejected\":0}"))
    {
        QMutexLocker lock(&m_mutex);
        m_evidenceStatus = status;
        m_evidenceBody = body;
    }
    /// CR-03: every `/quality` reply arrives this many milliseconds after it was asked for, so a
    /// test can sign out (and a different account sign in) while an earlier account's send is
    /// still in flight.
    void delayQuality(int milliseconds)
    {
        QMutexLocker lock(&m_mutex);
        m_qualityDelay = milliseconds;
    }

    /// What `GET /api/sessions/{id}` answers: the session in `state`, under `id`, with an end reason
    /// and a billed-minutes count when given. The default is a terminal session under another id,
    /// which teardown's verification wants and the connecting stages ignore. `endBlame` and
    /// `endReference` (06.1's ADR item 4, J-22) ride the same optional-when-empty rule as
    /// `endReason` - a session with no blame at all sends neither.
    void answerSession(const QString& id, const QString& state, const QString& endReason = QString(),
                       int minutesBilled = 0, const QString& endBlame = QString(),
                       const QString& endReference = QString(),
                       const QString& startPath = QString())
    {
        QMutexLocker lock(&m_mutex);
        QJsonObject object;
        object.insert(QStringLiteral("id"), id);
        object.insert(QStringLiteral("state"), state);
        object.insert(QStringLiteral("quality_profile"), QStringLiteral("1080p60"));
        object.insert(QStringLiteral("minutes_billed"), minutesBilled);
        object.insert(QStringLiteral("reconnect_count"), 0);
        object.insert(QStringLiteral("requested_at"), QStringLiteral("2026-09-19T00:00:00Z"));
        if (!startPath.isEmpty()) {
            object.insert(QStringLiteral("start_path"), startPath);
        }
        if (!endReason.isEmpty()) {
            object.insert(QStringLiteral("end_reason"), endReason);
        }
        if (!endBlame.isEmpty()) {
            object.insert(QStringLiteral("end_blame"), endBlame);
        }
        if (!endReference.isEmpty()) {
            object.insert(QStringLiteral("end_reference"), endReference);
        }
        m_sessionBody = QJsonDocument(object).toJson(QJsonDocument::Compact);
    }

    /// What `GET /api/sessions/{id}` answers, verbatim. H12 needs the answer to carry the session's
    /// own `seat_hold`, which `answerSession` above does not build (`heldSessionBody` does).
    void answerSessionBody(const QByteArray& body)
    {
        QMutexLocker lock(&m_mutex);
        m_sessionBody = body;
    }

    /// The status every owned `GET /api/sessions/{id}` answers with (default 200). The body comes
    /// from `answerSession`/`answerSessionBody`, so a canonical or bare 404 can be driven too.
    void answerSessionReadStatus(int status)
    {
        QMutexLocker lock(&m_mutex);
        m_sessionReadStatus = status;
    }

    /// What a profile list route answers for the page at `cursor` (empty for the first page). `path` is
    /// the route (`/api/sessions`, `/api/wallet/history`, `/api/topup-notices`). Status 0 is a
    /// transport failure. A page nobody answered for is an empty last page.
    void answerList(const QString& path, const QString& cursor, int status, const QByteArray& body)
    {
        QMutexLocker lock(&m_mutex);
        m_lists.insert(path + QLatin1Char('|') + cursor, qMakePair(status, body));
    }
    /// What `GET /api/usage` answers.
    void answerUsage(int status, const QByteArray& body)
    {
        QMutexLocker lock(&m_mutex);
        m_usageStatus = status;
        m_usageBody = body;
    }
    /// What `GET /api/account-state` answers (06.4/ADR-0067, the D-06 fallback read).
    void answerAccountState(int status, const QByteArray& body)
    {
        QMutexLocker lock(&m_mutex);
        m_accountStateStatus = status;
        m_accountStateBody = body;
    }
    /// What `GET /api/content` answers (04-06/CUST-26, the anonymous public content read).
    void answerContent(int status, const QByteArray& body)
    {
        QMutexLocker lock(&m_mutex);
        m_contentStatus = status;
        m_contentBody = body;
    }
    /// The last `X-Stream-Fallback` header a request for `path` carried, or empty for a request
    /// that carried none (an ordinary, non-fallback read).
    QByteArray streamFallbackHeaderFor(const QString& path) const
    {
        QMutexLocker lock(&m_mutex);
        return m_streamFallbackHeaders.value(path);
    }
    /// Every list reply arrives this many milliseconds after it was asked for, so a test can ask a
    /// second time while the first is still in flight.
    void delayLists(int milliseconds)
    {
        QMutexLocker lock(&m_mutex);
        m_listDelay = milliseconds;
    }
    /// The query of every request `path` has received, in order (`limit=15&cursor=...`).
    QStringList queriesFor(const QString& path) const
    {
        QMutexLocker lock(&m_mutex);
        return m_queries.value(path);
    }

    /// The body the last request for `path` carried.
    QByteArray bodyFor(const QString& path) const
    {
        QMutexLocker lock(&m_mutex);
        return m_bodies.value(path);
    }

    /// Every body a request for `path` has carried, in order. `bodyFor()` keeps only the last one
    /// - 06.1-19/J-07's own reconnect tests need the whole sequence of liveness reports a drop and
    /// a return post, not just the most recent.
    QList<QByteArray> bodiesFor(const QString& path) const
    {
        QMutexLocker lock(&m_mutex);
        return m_bodyHistory.value(path);
    }

    /// The `Authorization` header the last request for `path` carried.
    QByteArray authorizationFor(const QString& path) const
    {
        QMutexLocker lock(&m_mutex);
        return m_auth.value(path);
    }

    /// D-27: the `traceparent` header of every request, in order (empty when the request carried
    /// none) - so a test can tell "no trace id was set" from "the trace id changed between two
    /// Plays" without needing the span, which is fresh per request by design.
    QList<QByteArray> traceparents() const
    {
        QMutexLocker lock(&m_mutex);
        return m_traceparents;
    }

protected:
    /// The reply an End request gets: its queued answer for this occurrence when one was queued,
    /// held open when this occurrence is in `m_holdEndOccurrences`, so a test can answer two
    /// identical End sends one at a time.
    FakeReply* makeEndReply(int status, const QByteArray& body, const QString& route)
    {
        ReleaseAction action;
        FakeReply* reply = nullptr;
        {
            QMutexLocker lock(&m_mutex);
            const int occurrence = m_endRequests;
            int replyStatus = status;
            QByteArray replyBody = body;
            if (!m_endQueue.isEmpty()) {
                const QPair<int, QByteArray> queued = m_endQueue.takeFirst();
                replyStatus = queued.first;
                replyBody = queued.second;
            }
            const bool hold = m_holdEndOccurrences.removeOne(occurrence);
            reply = new FakeReply(replyStatus, replyBody, this, hold ? 600000 : m_endDelay);
            HoldSlot* slot = nullptr;
            if (hold) {
                for (HoldSlot& candidate : m_endHolds) {
                    if (candidate.occurrenceHeld && !candidate.reply) {
                        slot = &candidate;
                        break;
                    }
                }
                if (!slot) {
                    HoldSlot fresh;
                    fresh.occurrenceHeld = true;
                    m_endHolds.append(fresh);
                    slot = &m_endHolds.last();
                }
            }
            else {
                for (HoldSlot& candidate : m_endHolds) {
                    if (!candidate.occurrenceHeld && !candidate.reply) {
                        slot = &candidate;
                        break;
                    }
                }
                if (!slot && m_endDelay > 0) {
                    HoldSlot fresh;
                    fresh.route = route;
                    fresh.reply = reply;
                    m_endHolds.append(fresh);
                    return reply;
                }
            }
            if (slot) {
                slot->reply = reply;
                slot->route = route;
                if (slot->released) {
                    action.reply = reply;
                }
            }
        }
        deliverRelease(action);
        return reply;
    }

    QNetworkReply* createRequest(Operation operation, const QNetworkRequest& request,
                                 QIODevice* outgoing) override
    {
        const QString path = request.url().path();
        const bool isGet = operation == QNetworkAccessManager::GetOperation;
        const bool isList = isGet && (path == QLatin1String("/api/sessions")
                                      || path == QLatin1String("/api/wallet/history")
                                      || path == QLatin1String("/api/topup-notices"));
        const QString cursor = QUrlQuery(request.url()).queryItemValue(
            QStringLiteral("cursor"), QUrl::FullyDecoded);
        int meStatus, walletStatus, logoutStatus, loginStatus, playStatus;
        int pairingStatus, endStatus, qualityStatus, qualityDelay, evidenceStatus;
        bool pairingCustom;
        QByteArray meBody, walletBody, loginBody, playBody, pairingBody, sessionBody, endBody,
            qualityBody, evidenceBody;
        {
            QMutexLocker lock(&m_mutex);
            m_paths.append(path);
            m_queries[path].append(request.url().query(QUrl::FullyEncoded));
            m_auth.insert(path, request.rawHeader("Authorization"));
            m_traceparents.append(request.rawHeader("traceparent"));
            m_streamFallbackHeaders.insert(path, request.rawHeader("X-Stream-Fallback"));
            if (outgoing) {
                const QByteArray body = outgoing->peek(outgoing->size());
                m_bodies.insert(path, body);
                m_bodyHistory[path].append(body);
            }
            loginStatus = m_loginStatus;
            loginBody = m_loginBody;
            playStatus = m_playStatus;
            playBody = m_playBody;
            if (path == QLatin1String("/api/sessions") && !isGet) {
                m_playKeys.append(request.rawHeader("Idempotency-Key"));
                if (!m_playQueue.isEmpty()) {
                    const QPair<int, QByteArray> queued = m_playQueue.takeFirst();
                    playStatus = queued.first;
                    playBody = queued.second;
                }
            }
            meStatus = m_meStatus;
            meBody = m_meBody;
            if (path == QLatin1String("/api/me") && !m_meQueue.isEmpty()) {
                const QPair<int, QByteArray> queued = m_meQueue.takeFirst();
                meStatus = queued.first;
                meBody = queued.second;
            }
            walletStatus = m_walletStatus;
            walletBody = m_walletBody;
            logoutStatus = m_logoutStatus;
            pairingStatus = m_pairingStatus;
            pairingBody = m_pairingBody;
            pairingCustom = m_pairingCustom;
            sessionBody = m_sessionBody;
            endStatus = m_endStatus;
            endBody = m_endBody;
            if (m_endDefaultBody) {
                // Contract 3.60.2: the default answer is the real acceptance shape - a matching
                // session already CANCELLED. Tests that pin a pending or refused answer pass
                // their own body.
                const QString id = path.section(QLatin1Char('/'), -2, -2);
                QJsonObject accepted;
                accepted.insert(QStringLiteral("id"), id);
                accepted.insert(QStringLiteral("state"), QStringLiteral("CANCELLED"));
                endBody = QJsonDocument(accepted).toJson(QJsonDocument::Compact);
            }
            qualityStatus = m_qualityStatus;
            qualityBody = m_qualityBody;
            qualityDelay = m_qualityDelay;
            evidenceStatus = m_evidenceStatus;
            evidenceBody = m_evidenceBody;
        }

        if (isList) {
            QPair<int, QByteArray> answer;
            int delay;
            {
                QMutexLocker lock(&m_mutex);
                delay = m_listDelay;
                answer = m_lists.value(path + QLatin1Char('|') + cursor, qMakePair(200, QByteArray()));
            }
            if (answer.second.isEmpty()) {
                const char* member = path.endsWith(QLatin1String("history")) ? "entries"
                                     : path.endsWith(QLatin1String("notices")) ? "notices"
                                                                               : "sessions";
                answer.second = QStringLiteral("{\"%1\":[],\"next_cursor\":null}")
                                    .arg(QLatin1String(member)).toUtf8();
            }
            return new FakeReply(answer.first, answer.second, this, delay);
        }
        if (isGet && path == QLatin1String("/api/usage")) {
            int usageStatus;
            QByteArray usageBody;
            {
                QMutexLocker lock(&m_mutex);
                usageStatus = m_usageStatus;
                usageBody = m_usageBody;
            }
            return new FakeReply(usageStatus, usageBody, this);
        }
        if (isGet && path == QLatin1String("/api/account-state")) {
            int accountStateStatus;
            QByteArray accountStateBody;
            {
                QMutexLocker lock(&m_mutex);
                accountStateStatus = m_accountStateStatus;
                accountStateBody = m_accountStateBody;
            }
            return new FakeReply(accountStateStatus, accountStateBody, this);
        }
        if (isGet && path == QLatin1String("/api/content")) {
            int contentStatus;
            QByteArray contentBody;
            {
                QMutexLocker lock(&m_mutex);
                contentStatus = m_contentStatus;
                contentBody = m_contentBody;
            }
            return new FakeReply(contentStatus, contentBody, this);
        }
        if (path == QLatin1String("/api/me")) {
            return new FakeReply(meStatus, meBody, this);
        }
        if (path == QLatin1String("/api/wallet")) {
            bool hold = false;
            {
                QMutexLocker lock(&m_mutex);
                hold = hasPendingHoldLocked(m_walletHolds);
            }
            auto* reply = new FakeReply(walletStatus, walletBody, this, hold ? 600000 : 0);
            ReleaseAction deliver;
            if (hold) {
                QMutexLocker lock(&m_mutex);
                bindHoldLocked(m_walletHolds, reply, path, &deliver);
            }
            deliverRelease(deliver);
            return reply;
        }
        if (path == QLatin1String("/api/sessions")) {
            return new FakeReply(playStatus, playBody, this);
        }
        if (path == QLatin1String("/api/auth/logout")) {
            return new FakeReply(logoutStatus, QByteArray(), this);
        }
        if (path == QLatin1String("/api/auth/login")) {
            return new FakeReply(loginStatus, loginBody, this);
        }

        if (path.endsWith(QLatin1String("/seat-hold"))) {
            int seatHoldStatus;
            QByteArray seatHoldBody;
            {
                QMutexLocker lock(&m_mutex);
                seatHoldStatus = m_seatHoldStatus;
                seatHoldBody = m_seatHoldBody;
            }
            return new FakeReply(seatHoldStatus, seatHoldBody, this);
        }

        if (path.endsWith(QLatin1String("/cancel"))) {
            int cancelStatus;
            QByteArray cancelBody;
            bool hold = false;
            {
                QMutexLocker lock(&m_mutex);
                cancelStatus = m_cancelStatus;
                cancelBody = m_cancelBody;
                hold = hasPendingHoldLocked(m_cancelHolds);
            }
            auto* reply = new FakeReply(cancelStatus, cancelBody, this, hold ? 600000 : 0);
            ReleaseAction deliver;
            if (hold) {
                QMutexLocker lock(&m_mutex);
                bindHoldLocked(m_cancelHolds, reply, path, &deliver);
            }
            deliverRelease(deliver);
            return reply;
        }

        if (path.startsWith(QLatin1String("/api/holds/"))) {
            int status;
            QByteArray body;
            bool hold = false;
            {
                QMutexLocker lock(&m_mutex);
                if (path.endsWith(QLatin1String("/resume"))) {
                    m_resumeKeys.append(request.rawHeader("Idempotency-Key"));
                    m_resumeBodies.append(m_bodies.value(path));
                    if (!m_resumeQueue.isEmpty()) {
                        const QPair<int, QByteArray> queued = m_resumeQueue.takeFirst();
                        status = queued.first;
                        body = queued.second;
                    }
                    else {
                        status = m_resumeStatus;
                        body = m_resumeBody;
                    }
                    hold = hasPendingHoldLocked(m_resumeHolds);
                }
                else {
                    status = m_endHoldStatus;
                    body = m_endHoldBody;
                }
            }
            auto* reply = new FakeReply(status, body, this, hold ? 600000 : 0);
            ReleaseAction deliver;
            if (hold) {
                QMutexLocker lock(&m_mutex);
                bindHoldLocked(m_resumeHolds, reply, path, &deliver);
            }
            deliverRelease(deliver);
            return reply;
        }

        if (path.endsWith(QLatin1String("/end-before-stream"))) {
            {
                QMutexLocker lock(&m_mutex);
                if (++m_endRequests == 1 && m_endProbe) {
                    m_endOutboxExistedAtFirstEnd = m_endProbe();
                }
                m_endRequestsBySession[path.section(QLatin1Char('/'), 3, 3)] += 1;
            }
            return makeEndReply(endStatus, endBody, path);
        }

        if (path.endsWith(QLatin1String("/end"))) {
            {
                QMutexLocker lock(&m_mutex);
                if (++m_endRequests == 1 && m_endProbe) {
                    m_endOutboxExistedAtFirstEnd = m_endProbe();
                }
                m_endRequestsBySession[path.section(QLatin1Char('/'), 3, 3)] += 1;
            }
            return makeEndReply(endStatus, endBody, path);
        }
        if (path.endsWith(QLatin1String("/evidence"))) {
            return new FakeReply(evidenceStatus, evidenceBody, this);
        }
        if (path.endsWith(QLatin1String("/quality"))) {
            return new FakeReply(qualityStatus, qualityBody, this, qualityDelay);
        }
        if (path.endsWith(QLatin1String("/pairing")) && pairingCustom) {
            return new FakeReply(pairingStatus, pairingBody, this);
        }
        if (!isGet && path.startsWith(QLatin1String("/api/sessions/"))
                && path.count(QLatin1Char('/')) == 3 && !sessionBody.isEmpty()) {
            return new FakeReply(200, sessionBody, this);
        }
        if (isGet && path.startsWith(QLatin1String("/api/sessions/"))
                && path.count(QLatin1Char('/')) == 3) {
            // The owned session read. A held reply keeps the drain's follow-up GET pending so the
            // test can see the intent/Home/Play before answering it; otherwise the configured
            // `answerSession`/`answerSessionBody` (or this session's own terminal default) answers
            // at once. The default carries the id the path names: a terminal read is proof only for
            // its own session (CR-06).
            const QString readSessionId =
                path.mid(QStringLiteral("/api/sessions/").size());
            // Before any End for this session it is still live: a poll must not see a terminal
            // state the server never sent. After its End, the default is the terminal read CR-06
            // accepts; tests that need another state call `answerSession`/`answerSessionBody`.
            bool ended = false;
            {
                QMutexLocker lock(&m_mutex);
                ended = m_endRequestsBySession.value(readSessionId, 0) > 0;
            }
            const QByteArray readBody = !sessionBody.isEmpty()
                ? sessionBody
                : (ended ? terminalSessionBody(readSessionId)
                         : liveSessionBody(readSessionId));
            bool hold = false;
            int readStatus = 200;
            {
                QMutexLocker lock(&m_mutex);
                hold = hasPendingHoldLocked(m_sessionGetHolds);
                readStatus = m_sessionReadStatus;
            }
            auto* reply = new FakeReply(readStatus, readBody, this, hold ? 600000 : 0);
            ReleaseAction deliver;
            if (hold) {
                QMutexLocker lock(&m_mutex);
                HoldSlot* slot = bindHoldLocked(m_sessionGetHolds, reply, path, &deliver);
                if (slot) {
                    slot->boundPath = path;
                    slot->boundStatus = readStatus;
                    slot->boundBody = readBody;
                }
            }
            deliverRelease(deliver);
            return reply;
        }
        if (path.endsWith(QLatin1String("/pairing"))) {
            // No host was assigned to this session: the documented refusal, so pairing stops.
            QJsonObject body;
            body.insert(QStringLiteral("status"), false);
            body.insert(QStringLiteral("error"), QStringLiteral("no rig is assigned"));
            body.insert(QStringLiteral("reference"), QStringLiteral("SH-9K2XQ1"));
            return new FakeReply(404, QJsonDocument(body).toJson(QJsonDocument::Compact), this);
        }
        return new FakeReply(200, terminalSessionBody(QStringLiteral("session")), this);
    }

private:
    /// Hand a release to the reply on the thread that owns it, so a status override and complete()
    /// both run there in the same queued call.
    static void deliverRelease(const ReleaseAction& action)
    {
        FakeReply* reply = action.reply;
        if (!reply) {
            return;
        }
        const bool hasStatus = action.hasStatus;
        const int status = action.status;
        QMetaObject::invokeMethod(
            reply,
            [reply, hasStatus, status]() {
                if (hasStatus) {
                    reply->setHttpStatus(status);
                }
                reply->complete();
            },
            Qt::QueuedConnection);
    }

    static bool hasPendingHoldLocked(const QList<HoldSlot>& holds)
    {
        for (const HoldSlot& slot : holds) {
            if (!slot.reply) {
                return true;
            }
        }
        return false;
    }

    /// Bind `reply` to the first hold slot still waiting for its request. Returns that slot and
    /// fills `deliver` when the test released the slot before the request arrived.
    static HoldSlot* bindHoldLocked(QList<HoldSlot>& holds, FakeReply* reply, const QString& route,
                                    ReleaseAction* deliver)
    {
        for (HoldSlot& slot : holds) {
            if (!slot.reply) {
                slot.reply = reply;
                slot.route = route;
                if (slot.released) {
                    deliver->reply = reply;
                    deliver->hasStatus = slot.hasStatus;
                    deliver->status = slot.status;
                }
                return &slot;
            }
        }
        return nullptr;
    }

    /// Release the newest stored, unreleased hold of one one-shot kind, or else the oldest hold
    /// still waiting for its request. Fails the test when there is neither.
    void releaseOneShot(QList<HoldSlot>& holds, const QString& who, const QString& route,
                        bool hasStatus = false, int status = 0)
    {
        ReleaseAction action;
        bool found = false;
        QString shownRoute = route;
        {
            QMutexLocker lock(&m_mutex);
            for (int i = holds.size() - 1; i >= 0; --i) {
                HoldSlot& slot = holds[i];
                if (slot.reply && !slot.released) {
                    slot.released = true;
                    slot.hasStatus = hasStatus;
                    slot.status = status;
                    action.reply = slot.reply;
                    action.hasStatus = hasStatus;
                    action.status = status;
                    shownRoute = slot.route;
                    found = true;
                    break;
                }
            }
            if (!found) {
                for (HoldSlot& slot : holds) {
                    if (!slot.reply && !slot.released) {
                        slot.released = true;
                        slot.hasStatus = hasStatus;
                        slot.status = status;
                        shownRoute = slot.route;
                        found = true;
                        break;
                    }
                }
            }
            if (!found && !holds.isEmpty()) {
                shownRoute = holds.last().route;
            }
        }
        if (!found) {
            failRelease(QStringLiteral("%1: no unreleased held %2 request to release")
                            .arg(who, shownRoute));
            return;
        }
        deliverRelease(action);
    }

    static void failRelease(const QString& message)
    {
        QTest::qFail(qPrintable(message), __FILE__, __LINE__);
    }

    static QMutex& unmatchedReleaseMutex()
    {
        static QMutex mutex;
        return mutex;
    }

    static QStringList& unmatchedReleases()
    {
        static QStringList list;
        return list;
    }

    /// The default read before this session's End: a body for no session this facade owns, so an
    /// ordinary poll neither resolves nor advances the attached session (the historical default).
    static QByteArray liveSessionBody(const QString&)
    {
        QJsonObject object;
        object.insert(QStringLiteral("id"), QStringLiteral("session"));
        object.insert(QStringLiteral("state"), QStringLiteral("ACTIVE"));
        object.insert(QStringLiteral("quality_profile"), QStringLiteral("1080p60"));
        object.insert(QStringLiteral("minutes_billed"), 0);
        object.insert(QStringLiteral("reconnect_count"), 0);
        object.insert(QStringLiteral("requested_at"), QStringLiteral("2026-09-19T00:00:00Z"));
        return QJsonDocument(object).toJson(QJsonDocument::Compact);
    }

    static QByteArray terminalSessionBody(const QString& sessionId)
    {
        QJsonObject object;
        object.insert(QStringLiteral("id"), sessionId);
        object.insert(QStringLiteral("state"), QStringLiteral("COMPLETED"));
        object.insert(QStringLiteral("quality_profile"), QStringLiteral("1080p60"));
        object.insert(QStringLiteral("minutes_billed"), 7);
        object.insert(QStringLiteral("reconnect_count"), 0);
        object.insert(QStringLiteral("requested_at"), QStringLiteral("2026-09-19T00:00:00Z"));
        return QJsonDocument(object).toJson(QJsonDocument::Compact);
    }

    mutable QMutex m_mutex;
    QStringList m_paths;
    QHash<QString, QStringList> m_queries;
    QHash<QString, QPair<int, QByteArray>> m_lists;
    int m_listDelay = 0;
    int m_usageStatus = 200;
    QByteArray m_usageBody = QByteArrayLiteral("{\"minutes_played\":0,\"balance_minutes\":0}");
    int m_accountStateStatus = 200;    QByteArray m_accountStateBody = QByteArrayLiteral(
        "{\"topic\":\"account:acc-1\",\"at\":\"2026-09-27T00:00:00Z\","
        "\"account\":{\"wallet\":{\"balance_minutes\":0},\"live_session_id\":\"\","
        "\"open_topup_notice\":null,\"signup_stage\":\"complete\"}}");
    int m_contentStatus = 200;
    QByteArray m_contentBody = QByteArrayLiteral(
        "{\"slots\":{\"client.support_hours\":{\"is_open\":true,"
        "\"next_change_at\":\"2026-11-30T01:00:00+03:00\"}},\"faq\":[]}");
    QHash<QString, QByteArray> m_streamFallbackHeaders;
    QHash<QString, QByteArray> m_auth;
    QList<QByteArray> m_traceparents;
    QHash<QString, QByteArray> m_bodies;
    QHash<QString, QList<QByteArray>> m_bodyHistory;
    int m_cancelStatus = 200;
    QByteArray m_cancelBody = QByteArrayLiteral("{\"status\":true}");

    // 08-04 T1: `POST /api/sessions/{id}/seat-hold` (ADR-0203 AD-8). A 200 is the session read
    // carrying `seat_hold`; a 404 is a server older than the route; a 409 `seat_hold_not_offered`
    // is the refusal envelope.
    int m_seatHoldStatus = 200;
    QByteArray m_seatHoldBody;
    QList<HoldSlot> m_cancelHolds;
    int m_resumeStatus = 201;
    QByteArray m_resumeBody;
    QList<QPair<int, QByteArray>> m_resumeQueue;
    QList<QByteArray> m_resumeKeys;
    QList<QByteArray> m_resumeBodies;
    QList<HoldSlot> m_resumeHolds;
    int m_endHoldStatus = 204;
    QByteArray m_endHoldBody;
    int m_loginStatus = 200;
    QByteArray m_loginBody;
    int m_playStatus = 201;
    QByteArray m_playBody;
    QList<QPair<int, QByteArray>> m_playQueue;
    QList<QPair<int, QByteArray>> m_meQueue;
    QList<QByteArray> m_playKeys;
    int m_meStatus = 200;
    QByteArray m_meBody;
    int m_walletStatus = 200;
    QByteArray m_walletBody;
    QList<HoldSlot> m_walletHolds;
    int m_logoutStatus = 204;
    int m_pairingStatus = 404;
    QByteArray m_pairingBody;
    bool m_pairingCustom = false;
    QByteArray m_sessionBody;
    int m_sessionReadStatus = 200;
    int m_endStatus = 200;
    int m_endDelay = 0;
    QByteArray m_endBody = QByteArrayLiteral("{\"status\":true}");
    bool m_endDefaultBody = true;
    std::function<bool()> m_endProbe;
    bool m_endOutboxExistedAtFirstEnd = false;
    int m_endRequests = 0;
    QHash<QString, int> m_endRequestsBySession;
    /// One answer per End request occurrence, consumed in order; empty uses `m_endStatus`/`m_endBody`.
    QList<QPair<int, QByteArray>> m_endQueue;
    /// 1-based End request occurrences whose reply stays pending until released by the test.
    QList<int> m_holdEndOccurrences;
    /// End holds and delayed replies, in request/hold order. `occurrenceHeld` marks the slots
    /// created by `holdEndOccurrence()`; the others belong to `releaseHeldEnd()`.
    QList<HoldSlot> m_endHolds;
    /// Slice 3: one-shot holds for the next owned `GET /api/sessions/{id}`, with the answers each
    /// was created with so the test can tell what it released.
    QList<HoldSlot> m_sessionGetHolds;
    int m_evidenceStatus = 200;
    QByteArray m_evidenceBody = QByteArrayLiteral("{\"stored\":1,\"duplicates\":0,\"rejected\":0}");
    int m_qualityStatus = 200;
    QByteArray m_qualityBody = QByteArrayLiteral("{\"status\":true}");
    int m_qualityDelay = 0;
};

/// An `EngineSession` that records what the facade asked it to do. Engine-free by construction:
/// this is what `app/seathub/engine_session.h` exists for.
class FakeEngineSession : public EngineSession
{
    Q_OBJECT

public:
    using EngineSession::EngineSession;

    void run(QWindow* window) override
    {
        runs.append(window);
        if (duringRun) {
            duringRun();
        }
    }
    void interrupt() override { ++interrupts; }
    bool requestEndChoice(QWindow* owner) override
    {
        ++endChoiceRequests;
        lastEndChoiceOwner = owner;
        return !refuseEndChoice;
    }
    /// 08-09 (H11): the route the facade takes when the server itself confirmed an ACTIVE stream
    /// (CancelLostToActive). Counted apart so a test can tell the two contexts apart.
    bool requestEndChoiceConfirmedActive(QWindow* owner) override
    {
        ++confirmedActiveRequests;
        lastConfirmedActiveOwner = owner;
        return !refuseEndChoice;
    }
    void stopAfterEndDispatched() override
    {
        // F8: run the caller's check BEFORE the stop is counted, so a stop that preceded the saved
        // End is recorded as such.
        if (atStop) {
            atStop();
        }
        ++stops;
    }
    bool publishOverlaySurface(SDL_Surface*) override { return true; }
    /// ADR-0190 AD-1/AD-2: records the combo letter the facade asked the engine to press, so a test
    /// can observe the action the way the real matcher would (finding 10).
    void sendSpecialCombo(char letter) override
    {
        comboLetters.append(QString(QChar::fromLatin1(letter)));
    }
    /// The facade's one answer connection, counted from inside the subclass: `receivers()` is
    /// protected in Qt, so the test asks through the fake.
    int answerReceiverCount() const { return receivers(SIGNAL(endChoiceAnswered(EndChoiceAnswer))); }

public slots:
    /// ADR-0169/ADR-0176: the slot `seathub::queueEndChoice()` invokes by name on the engine's own
    /// thread. The production adapter opens the one question here; the fake answers it the same way.
    void openEndChoiceOverStream() { requestEndChoice(nullptr); }

public:
    QList<QWindow*> runs;
    /// ADR-0190 AD-1/AD-2: every `sendSpecialCombo` letter, in order.
    QStringList comboLetters;
    std::atomic<int> interrupts{0}; // atomic: read from test threads
    std::atomic<int> endChoiceRequests{0};
    std::atomic<int> confirmedActiveRequests{0};
    std::atomic<int> stops{0};
    QWindow* lastEndChoiceOwner = nullptr;
    QWindow* lastConfirmedActiveOwner = nullptr;
    /// F8: called at the moment the facade asks for the stop, before the stop is counted.
    std::function<void()> atStop;
    /// 04-28-FIX F1: called from inside `run()`, after the run is recorded, so a test can deliver a
    /// network reply while the lifecycle's start is on the stack.
    std::function<void()> duringRun;
    /// F16: lets a case make the prompt refuse, as the adapter does when the native window
    /// cannot be created.
    bool refuseEndChoice = false;
};

/// Waits for `condition` WITHOUT running this thread's event loop, and says whether it came true.
///
/// This is the point of the in-stream tests below. The facade's own thread is suspended for the whole
/// of a stream (`session.cpp:1965-1966`), so anything a stream must do has to happen without it; a
/// `QTRY_*` spins the event loop and would let a queued hop to this thread rescue a design that is
/// dead in production. Here the loop is never run, so only what the network thread does by itself
/// can make the condition true.
bool waitWithoutTheEventLoop(const std::function<bool()>& condition, int timeoutMs = 10000)
{
    QElapsedTimer clock;
    clock.start();
    while (!condition()) {
        if (clock.elapsed() > timeoutMs) {
            return false;
        }
        QThread::msleep(5);
    }
    return true;
}

/// Fires the real engine's own end-of-stream "Global video stats" block through the real `LogTee`
/// singleton (CR-02, WR-04, WR-06 facade tests below), exactly the two `SDL_LogInfo()` calls
/// `FFmpegVideoDecoder::logVideoStats()` makes (`app/streaming/video/ffmpeg.cpp:858-870`,
/// read-only) - the dashes line is in the second call's OWN format string, not the body, matching
/// production. `StatsWatcher` is a process-wide `LogTee` sink (installed by whichever
/// `SeatHubClient` was constructed first in this binary), so this reaches every attached facade's
/// own `handleVideoStatsParsed()` synchronously, on this (the test) thread, exactly as a
/// same-thread dispatch does for a real decoder destroyed on the SDL/main thread.
void emitStatsBlock(double renderedFps)
{
    // IN-08 (code review 06.3-REVIEW-fork.md, second review pass): the "Host processing
    // latency..." line a Sunshine host's own encode latency adds
    // (`app/streaming/video/ffmpeg.cpp:811-819`, gated on `framesWithHostProcessingLatency > 0`)
    // between `Rendering frame rate:` and the drop lines, matching production - see
    // `tst_stream_stats.cpp`'s own `productionStatsBlock()` comment for the same fix.
    const QByteArray body = QStringLiteral(
                                 "Incoming frame rate from network: 60.00 FPS\n"
                                 "Decoding frame rate: 59.98 FPS\n"
                                 "Rendering frame rate: %1 FPS\n"
                                 "Host processing latency min/max/average: 0.8/3.4/1.6 ms\n"
                                 "Frames dropped by your network connection: 0.42%\n"
                                 "Frames dropped due to network jitter: 0.10%\n"
                                 "Average network latency: 23 ms (variance: 4 ms)\n"
                                 "Average decoding time: 3.21 ms\n"
                                 "Average frame queue delay: 1.05 ms\n"
                                 "Average rendering time (including monitor V-sync latency): 2.77 ms\n")
                                 .arg(renderedFps, 0, 'f', 2)
                                 .toUtf8();
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Global video stats");
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "----------------------------------------------------------\n%s", body.constData());
}

/// T073 (ADR-0101 amendment 2026-10-19): the two start lines the real engine logs once per Play,
/// byte for byte as `app/streaming/session.cpp:339` (`Session::drSetup`) and `:664-666`
/// (`Session::initialize`) print them, read-only, through the real `LogTee` singleton.
void emitVideoStreamLine(int width, int height, int frameRate, unsigned videoFormat)
{
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Video stream is %dx%dx%d (format 0x%x)", width,
                height, frameRate, videoFormat);
}

void emitVideoBitrateLine(int kbps)
{
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Video bitrate: %d kbps", kbps);
}

/// Fires upstream's own termination log line through the real `LogTee` singleton (06.1-19/J-07,
/// `engine_termination.h`), exactly the one `SDL_LogError()` call `Session::clConnectionTerminated`
/// makes - the one route to the engine's own code, unconditionally, on every ending including `0`
/// (`ML_ERROR_GRACEFUL_TERMINATION`). Reaches every attached facade's own termination sink
/// synchronously, on this (the test) thread, the same way `emitStatsBlock()` above does for the
/// stats sink.
void emitConnectionTerminated(int code)
{
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Connection terminated: %d", code);
}

/// Collects every line the process-wide `LogShipper` hands out for the lifetime of one test, and
/// stops the shipper before the collected list goes away (the worker must not outlive it).
class PlayCapture
{
public:
    PlayCapture()
    {
        LogShipper::instance().setSpoolDirectoryForTests(m_spool.path());
        LogShipper::instance().start([this](const ShippedLine& line) {
            QMutexLocker lock(&m_mutex);
            m_records.append(line);
            return true;
        });
        LogShipper::instance().setCanShip(true);
    }
    ~PlayCapture() { LogShipper::instance().stop(); }

    QList<ShippedLine> named(const QString& body) const
    {
        QMutexLocker lock(&m_mutex);
        QList<ShippedLine> result;
        for (const ShippedLine& line : m_records) {
            if (line.body == body) {
                result.append(line);
            }
        }
        return result;
    }

private:
    QTemporaryDir m_spool;
    mutable QMutex m_mutex;
    QList<ShippedLine> m_records;
};

/// T063: collects every line the `seathub.*` logging categories write while it lives, from any
/// thread (the outbox lines are written on the network thread and the facade's thread), and puts the
/// previous message handler back. It records the message text only - the same string a log sink sees.
class LogLineCapture
{
public:
    struct Line
    {
        QString category;
        QString text;
    };

    LogLineCapture()
    {
        State& s = state();
        QMutexLocker lock(&s.mutex);
        s.active = this;
        s.previous = qInstallMessageHandler(&LogLineCapture::handle);
    }
    ~LogLineCapture()
    {
        State& s = state();
        QMutexLocker lock(&s.mutex);
        qInstallMessageHandler(s.previous);
        s.active = nullptr;
    }

    QStringList texts(const QString& category) const
    {
        QMutexLocker lock(&m_mutex);
        QStringList found;
        for (const Line& line : m_lines) {
            if (line.category == category) found.append(line.text);
        }
        return found;
    }
    QList<Line> all() const
    {
        QMutexLocker lock(&m_mutex);
        return m_lines;
    }

private:
    struct State
    {
        QMutex mutex;
        LogLineCapture* active = nullptr;
        QtMessageHandler previous = nullptr;
    };
    static State& state()
    {
        static State s;
        return s;
    }
    static void handle(QtMsgType type, const QMessageLogContext& context, const QString& message)
    {
        State& s = state();
        QMutexLocker lock(&s.mutex);
        if (s.active && context.category) {
            QMutexLocker mine(&s.active->m_mutex);
            s.active->m_lines.append({QString::fromLatin1(context.category), message});
        }
        if (s.previous) s.previous(type, context, message);
    }

    mutable QMutex m_mutex;
    QList<Line> m_lines;
};

} // namespace

// --- T070 / A2: a diagnostic line held across an account change, read off the SDK's own payload ---
//
// The in-process tests above stop at the hand-off seam. This role goes through the REAL
// `SeatHubTelemetry::logShipperHandOff()` into a REAL `sentry_init()`, so it needs its own process
// (a second `sentry_init()` in the test process would leak into every other slot). The parent
// listens on a loopback DSN and reads the `user.id` attribute the SDK stamped on the envelope.
namespace account_race {

const char* const kChildFlag = "--account-race-child";
const char* const kHeldBody = "held.line";

struct LogItem
{
    QString body;
    QJsonObject attributes;
};

QList<LogItem> logItemsOf(const QByteArray& envelope)
{
    QList<LogItem> items;
    int pos = envelope.indexOf('\n');
    if (pos < 0) return items;
    pos += 1;
    while (pos < envelope.size()) {
        const int headerEnd = envelope.indexOf('\n', pos);
        if (headerEnd < 0) break;
        QJsonParseError error;
        const QJsonObject header = QJsonDocument::fromJson(envelope.mid(pos, headerEnd - pos), &error).object();
        if (error.error != QJsonParseError::NoError) break;
        const int length = header.value(QStringLiteral("length")).toInt();
        pos = headerEnd + 1;
        const QByteArray payload = envelope.mid(pos, length);
        pos += length;
        if (pos < envelope.size() && envelope.at(pos) == '\n') ++pos;
        if (header.value(QStringLiteral("type")).toString() != QLatin1String("log")) continue;
        const QJsonArray entries
            = QJsonDocument::fromJson(payload).object().value(QStringLiteral("items")).toArray();
        for (const QJsonValue& entry : entries) {
            const QJsonObject log = entry.toObject();
            items.append({ log.value(QStringLiteral("body")).toString(),
                           log.value(QStringLiteral("attributes")).toObject() });
        }
    }
    return items;
}

/// Answers every request `200 {}` once its whole body (per Content-Length) has arrived and keeps
/// each body. This fork's pinned sentry-native build never gzips envelopes.
void collectEnvelopes(QTcpServer* server, QList<QByteArray>* envelopes)
{
    QObject::connect(server, &QTcpServer::newConnection, server, [server, envelopes]() {
        while (QTcpSocket* socket = server->nextPendingConnection()) {
            auto buffer = std::make_shared<QByteArray>();
            auto responded = std::make_shared<bool>(false);
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket, buffer, responded, envelopes]() {
                *buffer += socket->readAll();
                if (*responded) return;
                const int headerEnd = buffer->indexOf("\r\n\r\n");
                if (headerEnd < 0) return;
                qint64 contentLength = 0;
                for (const QByteArray& line : buffer->left(headerEnd).split('\n')) {
                    const QByteArray trimmed = line.trimmed();
                    if (trimmed.toLower().startsWith("content-length:")) {
                        contentLength = trimmed.mid(trimmed.indexOf(':') + 1).trimmed().toLongLong();
                        break;
                    }
                }
                const int bodyStart = headerEnd + 4;
                if (buffer->size() - bodyStart < contentLength) return;
                envelopes->append(buffer->mid(bodyStart, static_cast<int>(contentLength)));
                *responded = true;
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                              "Content-Length: 2\r\nConnection: close\r\n\r\n{}");
                socket->flush();
                socket->disconnectFromHost();
            });
            QObject::connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
        }
    });
}

/// `tst_facade_wiring --account-race-child <switch|clear> <dsn> <db> <handler> <spool> <A> <B>`:
/// signs in as A, holds A's diagnostic line inside the hand-off (just after the shipper's account
/// check), then changes the account to B (`switch`) or signs out (`clear`) from another thread
/// while the line is held, and releases it. An unfixed shipper lets the change land first, so the
/// SDK stamps B (or nobody) on A's line.
int runChild(int argc, char* argv[])
{
    if (argc < 9) return 2;
    QCoreApplication app(argc, argv);
    const QString scenario = QString::fromLocal8Bit(argv[2]);
    const QString accountA = QString::fromLocal8Bit(argv[7]);
    const QString accountB = QString::fromLocal8Bit(argv[8]);

    reporting_consent_store::Record record;
    record.recorded = true;
    record.send = true;
    record.noticeVersion = reporting_consent_store::kCurrentNoticeVersion;
    ReportingConsent::setStateForTests(true, record);

    SeatHubTelemetry::Options options;
    options.dsn = QString::fromLocal8Bit(argv[3]);
    options.databaseDir = QString::fromLocal8Bit(argv[4]);
    options.handlerPath = QString::fromLocal8Bit(argv[5]);
    options.environment = QStringLiteral("test");
    options.release = QStringLiteral("tst_facade_wiring@0.0.0");

    std::promise<void> entered;
    std::promise<void> release;
    const std::shared_future<void> released = release.get_future().share();
    std::atomic<bool> first{ true };
    const HandOff real = SeatHubTelemetry::logShipperHandOff();

    LogShipper::instance().setSpoolDirectoryForTests(QString::fromLocal8Bit(argv[6]));
    LogShipper::instance().start([&](const ShippedLine& line) {
        if (line.body == QLatin1String(kHeldBody) && first.exchange(false)) {
            entered.set_value();
            released.wait_for(std::chrono::seconds(20));
        }
        return real(line);
    });
    if (!SeatHubTelemetry::startWith(options)) return 3;
    SeatHubTelemetry::setSession(QStringLiteral("session-race-child"), QString());
    SeatHubTelemetry::setUser(accountA);
    // `applyHandout()` refuses a loopback DSN in this build (no SEATHUB_TEST_ALLOW_LOOPBACK_DSN),
    // so the gate the handout would open is opened directly. The later `setUser()` / `clearUser()`
    // recompute it, which is the real behaviour under test.
    LogShipper::instance().setCanShip(true);

    SeatHubTelemetry::emitDiagnostic(QString::fromLatin1(kHeldBody), LogLevel::Info, { { "k", "v" } });
    if (entered.get_future().wait_for(std::chrono::seconds(10)) != std::future_status::ready) return 4;

    std::thread change([&]() {
        if (scenario == QLatin1String("switch")) SeatHubTelemetry::setUser(accountB);
        else SeatHubTelemetry::clearUser();
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(500)); // the change has had its chance
    release.set_value();
    change.join();

    LogShipper::instance().drainBeforeSignOut();
    SeatHubTelemetry::flush(3000);
    // `sentry_flush()` does not drain the logs batcher; its own interval is 5 s.
    std::this_thread::sleep_for(std::chrono::seconds(6));
    LogShipper::instance().stop();
    return 0;
}

} // namespace account_race

class TstFacadeWiring : public QObject
{
    Q_OBJECT

private:
    QScopedPointer<QTemporaryDir> m_dir;
    QScopedPointer<QTemporaryDir> m_backupRoot;
    FakeControlPlane* m_fake = nullptr;
    /// T063: the status `/evidence` answers once the fake exists (0 = the fake's own default). The
    /// fake is only created inside `reachHome()`, so a test that must keep its capsules on disk
    /// states the answer here first.
    int m_evidenceStatusAtArm = 0;

    /// The control-plane client only lives on the network thread the facade moves it to, so the
    /// fake answers from there. A blocking invocation keeps the main thread from racing it.
    void armControlPlane(SeatHubClient& client)
    {
        ControlPlaneClient* plane = client.controlPlane();
        if (plane->thread() == QThread::currentThread()) {
            m_fake = new FakeControlPlane(plane);
            plane->setNetworkAccessManager(m_fake);
            if (m_evidenceStatusAtArm != 0) m_fake->answerEvidence(m_evidenceStatusAtArm);
            return;
        }
        QMetaObject::invokeMethod(
            plane,
            [this, plane]() {
                m_fake = new FakeControlPlane(plane);
                plane->setNetworkAccessManager(m_fake);
                if (m_evidenceStatusAtArm != 0) m_fake->answerEvidence(m_evidenceStatusAtArm);
            },
            Qt::BlockingQueuedConnection);
    }

    /// A real stored credential, so "teardown leaves the sign-in alone" is a statement about the
    /// disk and not about a flag. The value is a marker, never a credential.
    ///
    /// The store is pointed at the scratch directory AND its update-backup root at another scratch
    /// directory: `recoverAtStartup()` looks in the user's real temporary directory by default, and
    /// a customer's real `SeatHub-sign-in-*` backup must never be a thing a test can consume.
    bool storeACredential(SeatHubClient& client, QString* pathOut)
    {
        TokenStore* store = client.credentialStore();
        store->setDirectory(m_dir->path());
        store->setBackupRoot(m_backupRoot->path());
        if (!store->storeToken(TokenStore::accessTokenName(),
                               QString::fromLatin1(kPlaintextMarker))) {
            return false;
        }
        *pathOut = store->pathFor(TokenStore::accessTokenName());
        return QFile::exists(*pathOut);
    }

    /// Points a fresh facade's store at the scratch directories without storing anything.
    void isolateStore(SeatHubClient& client)
    {
        client.credentialStore()->setDirectory(m_dir->path());
        client.credentialStore()->setBackupRoot(m_backupRoot->path());
        client.setEndOutboxDirectory(m_dir->path() + QStringLiteral("/end-outbox"));
        client.setEvidenceJournalDirectory(m_dir->path() + QStringLiteral("/evidence-journal"));
    }

    /// Gives the next independent case the same fresh state `init()` gives each test: new scratch
    /// folders, no fake, and cleared process-global state. The folders must only be swapped after
    /// the previous client is destroyed, so no live client still uses them.
    void freshCaseStorage()
    {
        m_dir.reset(new QTemporaryDir);
        QVERIFY(m_dir->isValid());
        m_backupRoot.reset(new QTemporaryDir);
        QVERIFY(m_backupRoot->isValid());
        m_fake = nullptr;
        m_evidenceStatusAtArm = 0;

        // Plan 15: SeatHubTelemetry's identity is process-global state (this suite never calls
        // start(), so there is no SDK scope to reset instead) - clear it before every test so an
        // earlier test's sign-in/session/trace never leaks into this one.
        SeatHubTelemetry::clearUser();
        SeatHubTelemetry::clearSession();
        SeatHubTelemetry::clearTrace();
        // ADR-0107: the covered-upload switch is process-global; every test starts unloaded.
        ReportingConsent::setStateForTests(false, reporting_consent_store::Record{});
        // The engine's own start-up state for its Debug (stats) overlay (upstream default: hidden).
        StreamingPreferences::get()->showPerformanceOverlay = false;
    }

    /// Every evidence entry (ADR-0105) on disk for this test, across every capsule, in capsule order.
    QList<QJsonObject> evidenceEntries(const QString& kind = QString()) const
    {
        QList<QJsonObject> found;
        const QDir dir(m_dir->path() + QStringLiteral("/evidence-journal"));
        const QStringList names = dir.entryList({QStringLiteral("evj-*.json")}, QDir::Files, QDir::Name);
        for (const QString& name : names) {
            QFile file(dir.filePath(name));
            if (!file.open(QIODevice::ReadOnly)) continue;
            const QJsonArray entries = QJsonDocument::fromJson(file.readAll()).object()
                                           .value(QStringLiteral("entries")).toArray();
            for (const QJsonValue& value : entries) {
                const QJsonObject entry = value.toObject();
                if (kind.isEmpty() || entry.value(QStringLiteral("kind")).toString() == kind) {
                    found.append(entry);
                }
            }
        }
        return found;
    }

    /// Every entry of one kind in the capsule(s) on disk for `sessionId` (ADR-0105), in capsule order.
    QList<QJsonObject> evidenceEntriesFor(const QString& sessionId, const QString& kind) const
    {
        QList<QJsonObject> found;
        const QDir dir(m_dir->path() + QStringLiteral("/evidence-journal"));
        for (const QString& name : dir.entryList({QStringLiteral("evj-*.json")}, QDir::Files, QDir::Name)) {
            QFile file(dir.filePath(name));
            if (!file.open(QIODevice::ReadOnly)) continue;
            const QJsonObject capsule = QJsonDocument::fromJson(file.readAll()).object();
            if (capsule.value(QStringLiteral("session_id")).toString() != sessionId) continue;
            for (const QJsonValue& value : capsule.value(QStringLiteral("entries")).toArray()) {
                const QJsonObject entry = value.toObject();
                if (entry.value(QStringLiteral("kind")).toString() == kind) found.append(entry);
            }
        }
        return found;
    }

    /// Feeds one real stats sample through the compositor's stats tap, the same route the engine's
    /// video-stats overlay takes, so the facade's sampler receives it from this (the render) thread.
    static void feedOneSample(SeatHubClient& client)
    {
        SDL_Surface* surface = OsdCompositor::rasterize(
            Overlay::OverlayDebug,
            "Rendering frame rate: 59.00 FPS\nAverage network latency: 23 ms (variance: 1 ms)",
            true, SDL_Color{255, 255, 255, 255}, &client.hud()->compositor());
        if (surface) SDL_FreeSurface(surface);
    }

    /// T063: the two accounts these tests sign in as (the first is what `accountBody()` answers).
    static QString accountAId() { return QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e"); }
    static QString accountBId() { return QStringLiteral("77777777-7777-7777-7777-777777777777"); }

    /// Leaves one closed evidence capsule on disk for `accountId`, the way an earlier run that died
    /// before the server had it would. It is written by a second journal on the same folder, so the
    /// file is the product's own format.
    void plantCapsule(const QString& sessionId, const QString& accountId)
    {
        EvidenceJournal earlier(m_dir->path() + QStringLiteral("/evidence-journal"));
        QVERIFY(earlier.open(sessionId, accountId));
        earlier.record(EvidenceJournal::stallWindow(2, 120000));
        earlier.close();
    }

    bool capsuleOnDisk(const QString& sessionId) const
    {
        const QDir dir(m_dir->path() + QStringLiteral("/evidence-journal"));
        for (const QString& name : dir.entryList({QStringLiteral("evj-*.json")}, QDir::Files)) {
            QFile file(dir.filePath(name));
            if (!file.open(QIODevice::ReadOnly)) continue;
            if (QJsonDocument::fromJson(file.readAll()).object()
                    .value(QStringLiteral("session_id")).toString() == sessionId) {
                return true;
            }
        }
        return false;
    }

    /// One outbox log line is `<prefix> event=<closed> answer=<closed> session=<id|-|none> count=<n>`.
    static bool outboxLineIsClosed(const QString& prefix, const QString& text)
    {
        const QRegularExpression pattern(QStringLiteral(
            "^%1 event=(put|drain|delivered|kept|dropped|unreadable) "
            "answer=(2xx|400|401|403|404|422|5xx|transport|none) session=[A-Za-z0-9_-]+ "
            "count=[1-9][0-9]*$").arg(prefix));
        return pattern.match(text).hasMatch();
    }

    /// The account and wallet the control plane answers for a signed-in customer.
    static QByteArray accountBody()
    {
        return QByteArrayLiteral(
            "{\"id\":\"6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e\",\"display_name\":\"Lina\","
            "\"username\":\"lina\",\"email\":\"lina@example.com\",\"phone_e164\":\"+962790000000\","
            "\"role\":\"customer\",\"signup_stage\":\"complete\",\"email_verified\":true,"
            "\"phone_verified\":true,\"created_at\":\"2026-09-01T00:00:00Z\"}");
    }
    static QByteArray walletBody(int minutes)
    {
        return QStringLiteral("{\"balance_minutes\":%1,\"updated_at\":\"2026-09-21T10:00:00Z\"}")
            .arg(minutes).toUtf8();
    }
    static QByteArray refusedBody()
    {
        return QByteArrayLiteral(
            "{\"error\":\"Please sign in again.\",\"reference\":\"SH-3K2XQ1\"}");
    }

    static QList<int> stagesSeen(const QSignalSpy& spy)
    {
        QList<int> seen;
        for (const QList<QVariant>& emission : spy) {
            seen.append(emission.at(0).toInt());
        }
        return seen;
    }

    /// A signed-in facade on Home with `minutes` in the wallet, its control plane faked and pointed at
    /// an address that resolves nowhere (a session's channel opens against it and simply fails).
    void reachHome(SeatHubClient& client, int minutes)
    {
        isolateStore(client);
        client.controlPlane()->setBaseUrl(QStringLiteral("https://control.invalid"));
        armControlPlane(client);
        m_fake->answerMe(200, accountBody());
        m_fake->answerWallet(200, walletBody(minutes));
        QVERIFY(client.credentialStore()->storeToken(TokenStore::accessTokenName(),
                                                     QString::fromLatin1(kAccessToken)));
        client.restoreSession();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        // An unknown balance also reads 0 (ADR-0075: no number stands for "unknown"), so a first
        // read of 0 is told apart only by the text.
        QTRY_VERIFY_WITH_TIMEOUT(!client.balanceText().isEmpty(), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.balanceMinutes(), qint64(minutes), 15000);
    }

    static QByteArray playRefusalBody(const QString& sentence, const QString& reference,
                                      const QString& failure = QString())
    {
        QJsonObject body;
        body.insert(QStringLiteral("status"), false);
        body.insert(QStringLiteral("error"), sentence);
        body.insert(QStringLiteral("reference"), reference);
        if (!failure.isEmpty()) {
            body.insert(QStringLiteral("failure"), failure);
        }
        return QJsonDocument(body).toJson(QJsonDocument::Compact);
    }

    /// The server's canonical 409 `Error` (E-02/CR-02): a bare/HTML/proxy 409, or this body with a
    /// wrong/missing `status_code` or reference, is not the guarded conflict.
    static QByteArray playConflictBody(const QString& sentence, const QString& reference)
    {
        QJsonObject body;
        body.insert(QStringLiteral("status_code"), 409);
        body.insert(QStringLiteral("status"), false);
        body.insert(QStringLiteral("error"), sentence);
        body.insert(QStringLiteral("reference"), reference);
        return QJsonDocument(body).toJson(QJsonDocument::Compact);
    }

    /// The server's canonical `Error` for a failed owned read (contract 3.60.2): the envelope the
    /// drain's reconcile path accepts as proof the session is gone.
    static QByteArray canonicalErrorBody(int statusCode, const QString& reference)
    {
        QJsonObject body;
        body.insert(QStringLiteral("status_code"), statusCode);
        body.insert(QStringLiteral("status"), false);
        body.insert(QStringLiteral("error"), QStringLiteral("No such session."));
        body.insert(QStringLiteral("reference"), reference);
        return QJsonDocument(body).toJson(QJsonDocument::Compact);
    }

    // --- Phase 5 plan 09: builders for the profile's pages -----------------------------------------

    static QByteArray pageBody(const char* member, const QJsonArray& rows, const QString& next)
    {
        QJsonObject body;
        body.insert(QLatin1String(member), rows);
        body.insert(QStringLiteral("next_cursor"),
                    next.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(next));
        return QJsonDocument(body).toJson(QJsonDocument::Compact);
    }

    /// One finished session as the contract's `CustomerSessionRow` has it. `host_id` and `host_name`
    /// are NOT part of that row: they are put on the wire here on purpose, to prove a client that
    /// were handed a rig's identity would still never show it.
    static QJsonObject sessionRow(const QString& id, int minutes,
                                  const QString& endReason = QStringLiteral("CUSTOMER_ENDED"),
                                  const QString& requestedAt = QStringLiteral("2026-09-12T18:40:00Z"))
    {
        QJsonObject row;
        row.insert(QStringLiteral("id"), id);
        row.insert(QStringLiteral("state"), QStringLiteral("COMPLETED"));
        row.insert(QStringLiteral("minutes_billed"), minutes);
        row.insert(QStringLiteral("requested_at"), requestedAt);
        row.insert(QStringLiteral("end_reason"), endReason);
        row.insert(QStringLiteral("host_id"), QStringLiteral("rig-7-secret-id"));
        row.insert(QStringLiteral("host_name"), QStringLiteral("Rig 07 Secret Name"));
        return row;
    }

    static QJsonObject ledgerRowJson(const QString& id, const QString& kind, int amount,
                                     const QString& createdAt = QStringLiteral("2026-09-12T18:40:00Z"))
    {
        QJsonObject row;
        row.insert(QStringLiteral("id"), id);
        row.insert(QStringLiteral("kind"), kind);
        row.insert(QStringLiteral("amount_minutes"), amount);
        row.insert(QStringLiteral("created_at"), createdAt);
        return row;
    }

    /// An open notice when `creditedAt` is empty (both credited members null), a closed one otherwise.
    static QJsonObject noticeRow(const QString& id, const QString& sentAt, const QString& creditedAt,
                                 int creditedMinutes)
    {
        QJsonObject row;
        row.insert(QStringLiteral("id"), id);
        row.insert(QStringLiteral("sent_at"), sentAt);
        row.insert(QStringLiteral("credited_at"),
                   creditedAt.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(creditedAt));
        row.insert(QStringLiteral("credited_minutes"),
                   creditedAt.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(creditedMinutes));
        return row;
    }

    static QByteArray usageBody(int played, int balance)
    {
        return QStringLiteral("{\"minutes_played\":%1,\"balance_minutes\":%2}")
            .arg(played).arg(balance).toUtf8();
    }

    static QByteArray errorJson(const QString& sentence, const QString& reference)
    {
        return QStringLiteral("{\"error\":\"%1\",\"reference\":\"%2\"}").arg(sentence, reference)
            .toUtf8();
    }

    /// A signed-in facade on Home with the profile open and the totals and identity read.
    void reachProfile(SeatHubClient& client, int minutes = 90)
    {
        reachHome(client, minutes);
        m_fake->answerUsage(200, usageBody(135, minutes));
        client.openProfile();
        QVERIFY(client.inProfile());
        QTRY_COMPARE_WITH_TIMEOUT(client.totalsStatus(), QStringLiteral("ready"), 15000);
    }

    static QString cell(CustomerListModel* list, int row, int role)
    {
        return list->index(row, 0).data(role).toString();
    }

    /// `app/seathub`, found from the test binary's own directory the way the other suites find it.
    static QString seathubSourceDir()
    {
        QDir dir(QCoreApplication::applicationDirPath());
        for (int depth = 0; depth < 8; ++depth) {
            const QString candidate = dir.filePath(QStringLiteral("app/seathub"));
            if (QFile::exists(candidate + QStringLiteral("/customer_lists.cpp"))) {
                return candidate;
            }
            if (!dir.cdUp()) {
                break;
            }
        }
        return QString();
    }

    /// One in-stream wallet answer, as counted on the network thread. Counted with direct connections,
    /// because the main thread's event loop is deliberately never run while these tests wait.
    struct WalletTicks
    {
        std::atomic<int> read{0};
        std::atomic<int> failed{0};
        std::atomic<qint64> lastBalance{-1};
    };

    /// A facade streaming under a control-plane session, its HUD begun and its liveness reporter
    /// running on the network thread, with `walletMinutes` as what the wallet answers. The pre-stream
    /// balance (what Home showed) is `homeMinutes`.
    /// ADR-0190 AD-2: one `session.command` frame exactly as the control plane re-emits it on this
    /// account's own `session:{id}` topic - the command object, and the session it belongs to
    /// beside it (finding 5). `issued_at` is evidence only.
    static QByteArray sessionCommandFrame(const QString& sessionId, const QString& id,
                                          const QString& kind)
    {
        QJsonObject command;
        command.insert(QStringLiteral("id"), id);
        command.insert(QStringLiteral("kind"), kind);
        command.insert(QStringLiteral("issued_at"), QStringLiteral("2026-12-07T10:00:00Z"));
        QJsonObject data;
        data.insert(QStringLiteral("command"), command);
        data.insert(QStringLiteral("session_id"), sessionId);
        return QByteArrayLiteral("event: session.command\ndata: ")
               + QJsonDocument(data).toJson(QJsonDocument::Compact) + QByteArrayLiteral("\n\n");
    }

    void beginStreaming(SeatHubClient& client, FakeEngineSession* engine, WalletTicks* ticks,
                        int homeMinutes, int walletMinutes)
    {        reachHome(client, homeMinutes);
        QVERIFY(!QTest::currentTestFailed());
        client.session()->attachSession(engine);
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        m_fake->answerWallet(200, walletBody(walletMinutes));

        // Counted where the liveness reporter emits them: on its own thread, as the HUD receives them.
        connect(client.liveness(), &LivenessTimer::walletRead, &client,
                [ticks](qint64 minutes) {
                    ticks->lastBalance.store(minutes);
                    ticks->read.fetch_add(1);
                },
                Qt::DirectConnection);
        connect(client.liveness(), &LivenessTimer::walletReadFailed, &client,
                [ticks]() { ticks->failed.fetch_add(1); }, Qt::DirectConnection);

        client.beginSession(QStringLiteral("s-live"));
        emit engine->connectionStarted();
        QCOMPARE(client.appState(), QStringLiteral("streaming"));
    }

    /// Runs one more liveness tick and waits, without the event loop, for its wallet answer to have
    /// been dealt with (read or failed).
    bool tickAndWait(SeatHubClient& client, WalletTicks* ticks)
    {
        const int before = ticks->read.load() + ticks->failed.load();
        client.liveness()->tick();
        return waitWithoutTheEventLoop(
            [&]() { return ticks->read.load() + ticks->failed.load() > before; });
    }

    /// Waits, without the event loop, for the session's opening wallet answer, then drives one tick
    /// inside the stream and waits for that tick's answer too. Every in-stream test calls this before
    /// it reads the HUD or samples a counter.
    ///
    /// Why (06.3 test-race fix): since D-11 (Plan 06.3-06) liveness starts at `beginSession()`, and
    /// its immediate first tick reads the wallet there - before `handleConnectionStarted()` has begun
    /// the HUD's session. Whether that answer lands before or after `HudOverlay::beginSession()` is up
    /// to the network thread; one that lands before is dropped by design (`noteCreditMinutes`: not a
    /// session) and the HUD shows the seed until the next tick. The move to stage `streaming` is one
    /// more report, with no wallet read (`reportNow()`), queued to the network thread with nothing
    /// ordering it against that first answer. So the first answer is not a read the HUD is sure to
    /// get, and a counter sampled right after it may or may not include the stage report.
    ///
    /// The tick driven here settles both. It is queued behind the stage report (events posted to one
    /// thread at one priority run in the order posted), and its read is made inside the HUD's session.
    /// When this returns, every report the session start made has been sent, no wallet answer is in
    /// flight, and the HUD has had one real read - all without this thread's event loop running.
    bool settleIntoTheStream(SeatHubClient& client, WalletTicks* ticks)
    {
        if (!waitWithoutTheEventLoop(
                [ticks]() { return ticks->read.load() + ticks->failed.load() >= 1; })) {
            return false;
        }
        return tickAndWait(client, ticks);
    }

    static void endStreaming(SeatHubClient& client, FakeEngineSession* engine)
    {
        client.session()->attachSession(nullptr);
        delete engine;
    }

    // --- a short network drop is reconnected (plan 261228-gny) ----------------------------------

    /// The pairing answer for the rig's own session.
    static QByteArray reconnectAuthBody(const QString& state, bool warmReturn)
    {
        QJsonObject ports;
        ports.insert(QStringLiteral("https"), 47984);
        ports.insert(QStringLiteral("control"), 47989);
        ports.insert(QStringLiteral("rtsp"), 48010);
        QJsonObject body;
        body.insert(QStringLiteral("session_id"), QStringLiteral("s-live"));
        body.insert(QStringLiteral("pairing_pin"), QStringLiteral("4821"));
        body.insert(QStringLiteral("host_address"), QStringLiteral("127.0.0.1"));
        body.insert(QStringLiteral("ports"), ports);
        body.insert(QStringLiteral("state"), state);
        body.insert(QStringLiteral("warm_return"), warmReturn);
        return QJsonDocument(body).toJson(QJsonDocument::Compact);
    }

    /// The engines one Play may build, handed out one per engine build. Declare it before the client.
    struct ReconnectRig
    {
        ReconnectRig()
        {
            g_warmCheckArmed = true;
            g_warmChecks = 0;
            g_plainHandshakeRuns = 0;
            g_engineCreateReason = EngineLaunchReason::Started;
        }
        ~ReconnectRig()
        {
            g_engineFactoryHook = {};
            g_engineCreateReason = EngineLaunchReason::CreateFailed;
            g_warmCheckArmed = false;
            g_warmChecks = 0;
            g_plainHandshakeRuns = 0;
            HeldRigTrust::clear();
        }
        FakeEngineSession* engine(int i) const { return engines[i].get(); }

        std::unique_ptr<FakeEngineSession> engines[4] = {
            std::make_unique<FakeEngineSession>(), std::make_unique<FakeEngineSession>(),
            std::make_unique<FakeEngineSession>(), std::make_unique<FakeEngineSession>()};
        int built = 0;
    };

    /// One Play through the real chain, to a stream that has drawn a picture.
    void beginPictureStream(SeatHubClient& client, ReconnectRig& rig)
    {
        HeldRigTrust::remember(QByteArrayLiteral("pinned earlier in this run"));
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        g_engineFactoryHook = [&client, &rig]() {
            client.session()->attachSession(rig.engine(rig.built));
            ++rig.built;
        };
        m_fake->answerPairing(200, reconnectAuthBody(QStringLiteral("READY"), true));
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-live\"}"));
        client.beginSession(QStringLiteral("s-live"));
        QTRY_VERIFY_WITH_TIMEOUT(!rig.engine(0)->runs.isEmpty(), 20000);
        emit rig.engine(0)->connectionStarted();
        emitStatsBlock(60.0);
        QCOMPARE(client.appState(), QStringLiteral("streaming"));
    }

    /// A stream ending as the real engine ends it after losing the connection with `code`.
    static void loseTheStream(FakeEngineSession* engine, int code)
    {
        emit engine->displayLaunchError(QStringLiteral("Connection terminated"));
        emitConnectionTerminated(code);
        emit engine->sessionFinished(0);
        emit engine->readyForDeletion();
    }

    int endRequests() const
    {
        return m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-live/end"));
    }

    bool savedEndOnDisk() const
    {
        const QDir outbox(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")));
        return !outbox.entryList({QStringLiteral("s-live.*")}, QDir::Files).isEmpty();
    }

private slots:
    void onePlaySummaryPerExitPath_data()
    {
        QTest::addColumn<int>("exit");
        QTest::addColumn<QString>("token");
        QTest::addColumn<QString>("outcome");
        QTest::addColumn<bool>("liveFrame");
        const char* tokens[] = {"refused", "pair_failed", "stage_failed", "launch_failed",
            "start_refused", "cancelled", "server_ended_pre", "ended", "terminated",
            "server_ended", "horizon", "signed_out", "app_quit"};
        for (int i = 0; i < 13; ++i) {
            // E7 (server_ended_pre): an outside CUSTOMER_ENDED while connecting is a cancel, not a
            // failed start (E16), so its outcome is neutral; the End the facade sends is unchanged.
            const QString outcome = i < 5 || i == 8
                ? QStringLiteral("failed") : (i == 5 || i == 6 || i >= 11 ? QStringLiteral("cancelled")
                                                                       : QStringLiteral("ok"));
            QTest::newRow(qPrintable(QStringLiteral("E%1-%2").arg(i + 1).arg(tokens[i])))
                << i + 1 << QString::fromLatin1(tokens[i]) << outcome << false;
        }
    }

    void onePlaySummaryPerExitPath()
    {
        QFETCH(int, exit);
        QFETCH(QString, token);
        QFETCH(QString, outcome);
        QFETCH(bool, liveFrame);
        QTemporaryDir spool;
        QMutex mutex;
        QList<ShippedLine> records;
        QString userAtSummary;
        auto engine = std::make_unique<FakeEngineSession>();
        auto client = std::make_unique<SeatHubClient>();
        if (exit == 1) reachHome(*client, 90);
        else beginStagedSession(*client);
        QVERIFY(!QTest::currentTestFailed());
        client->teardown()->setVerifyIntervalMs(1);
        LogShipper::instance().setSpoolDirectoryForTests(spool.path());
        LogShipper::instance().start([&](const ShippedLine& line) {
            QMutexLocker lock(&mutex);
            records.append(line);
            if (line.body == QLatin1String("play.summary")) userAtSummary = SeatHubTelemetry::currentUserId();
            return true;
        });
        LogShipper::instance().setCanShip(true);
        StopShipperOnScopeExit guard;
        if (exit >= 8) {
            client->session()->attachSession(engine.get());
            client->session()->start(nullptr);
            emit engine->connectionStarted();
            if (liveFrame) {
                auto& compositor = client->hud()->compositor();
                SDL_Surface* surface = OsdCompositor::rasterize(Overlay::OverlayDebug,
                    "Rendering frame rate: 59.00 FPS\nAverage network latency: 23 ms (variance: 1 ms)",
                    true, SDL_Color{255, 255, 255, 255}, &compositor);
                if (surface) SDL_FreeSurface(surface);
                QTest::qWait(5);
                emitStatsBlock(59.0);
            }
        }
        switch (exit) {
        case 1:
            m_fake->answerPlay(402, playRefusalBody(QStringLiteral("refused"), QStringLiteral("SH-TEST")));
            client->start();
            QTRY_COMPARE(client->homeStatus(), QStringLiteral("refused"));
            break;
        case 2: emit client->pairing()->pairingFailed(SeatHubFailure::generic()); break;
        case 3:
            client->session()->attachSession(engine.get());
            client->session()->start(nullptr);
            emit engine->stageFailed(QStringLiteral("RTSP handshake"), -1, QString()); break;
        case 4:
            client->session()->attachSession(engine.get());
            client->session()->start(nullptr);
            emit engine->displayLaunchError(QStringLiteral("local-only diagnostic")); break;
        case 5: emit client->pairing()->pairingCompleted(QStringLiteral("fixture-client")); break;
        case 6: client->interrupt(); break;
        case 7: case 10: {
            SessionInfo over = sessionIn(QStringLiteral("COMPLETED"), QStringLiteral("s-stages"));
            over.endReason = QStringLiteral("CUSTOMER_ENDED");
            report(*client, over); break;
        }
        case 8: emitConnectionTerminated(0); emit engine->readyForDeletion(); break;
        case 9:
            emitConnectionTerminated(-102);
            emit engine->displayLaunchError(QStringLiteral("local-only diagnostic"));
            emit engine->readyForDeletion(); break;
        case 11: QVERIFY(QMetaObject::invokeMethod(client.get(), "handleHorizonReached", Qt::DirectConnection)); break;
        case 12: client->signOut(); break;
        case 13: client.reset(); break;
        }
        // Duplicate teardown/exit notifications must not produce another summary.
        if (client && exit >= 8) emit engine->readyForDeletion();
        auto summaries = [&]() {
            QMutexLocker lock(&mutex);
            QList<ShippedLine> result;
            for (const auto& line : records) if (line.body == QLatin1String("play.summary")) result.append(line);
            return result;
        };
        QTRY_COMPARE_WITH_TIMEOUT(summaries().size(), 1, 10000);
        LogShipper::instance().drainBeforeSignOut();
        const auto summary = summaries().first();
        QCOMPARE(summary.attrs.value("exit_path").toString(), token);
        QCOMPARE(summary.attrs.value("outcome").toString(), outcome);
        QCOMPARE(summaries().size(), 1);
        if (exit == 1) {
            QVERIFY(summary.attrs.contains("t_allocate_ms"));
            QVERIFY(summary.sessionId.isEmpty());
            QVERIFY(!summary.attrs.contains("stream_s"));
            QVERIFY(!summary.attrs.contains("rollups"));
            QVERIFY(!summary.attrs.contains("cfg_res"));
        }
        if (exit >= 8) {
            QVERIFY(summary.attrs.contains("stream_s"));
            QVERIFY(summary.attrs.contains("rollups"));
            QVERIFY(summary.attrs.contains("cfg_res"));
            QVERIFY(summary.attrs.contains("cfg_fps"));
            QVERIFY(summary.attrs.contains("cfg_bitrate_kbps"));
            QVERIFY(summary.attrs.contains("bad_episodes"));
            QVERIFY(summary.attrs.contains("bad_seconds"));
            QVERIFY(summary.attrs.contains("sampling_gap_s"));
            if (liveFrame) {
                QVERIFY(summary.attrs.contains("t_first_frame_ms"));
                QCOMPARE(summary.attrs.value("last_step").toString(), QStringLiteral("stream"));
                QCOMPARE(summary.attrs.value("fps_avg").toDouble(), 59.0);
            }
            else {
                QCOMPARE(summary.attrs.value("last_step").toString(), QStringLiteral("first_frame"));
                QCOMPARE(summary.attrs.value("failure_class").toString(), QStringLiteral("no_first_frame"));
                QVERIFY(!summary.attrs.contains("t_first_frame_ms"));
            }
        }
        if (exit == 3) QVERIFY(summary.attrs.contains("t_engine_connect_ms"));
        if (exit == 12 || exit == 13) QVERIFY(!userAtSummary.isEmpty());
        if (exit == 12) QVERIFY(SeatHubTelemetry::currentUserId().isEmpty());
        if (client) client->session()->attachSession(nullptr);
    }

    void aPlayNeverSummarisesTwice_data()
    {
        QTest::addColumn<int>("exit");
        QTest::addColumn<QString>("token");
        QTest::addColumn<QString>("outcome");
        QTest::addColumn<bool>("liveFrame");
        QTest::newRow("server-end-then-engine-deletion") << 10 << QStringLiteral("server_ended")
            << QStringLiteral("ok") << true;
    }
    void aPlayNeverSummarisesTwice() { onePlaySummaryPerExitPath(); }

    void signOutSummarisesBeforeTheDrain_data()
    {
        QTest::addColumn<int>("exit");
        QTest::addColumn<QString>("token");
        QTest::addColumn<QString>("outcome");
        QTest::addColumn<bool>("liveFrame");
        QTest::newRow("signed-out") << 12 << QStringLiteral("signed_out") << QStringLiteral("cancelled") << true;
        QTest::newRow("quit") << 13 << QStringLiteral("app_quit") << QStringLiteral("cancelled") << true;
    }
    void signOutSummarisesBeforeTheDrain() { onePlaySummaryPerExitPath(); }

    void theSummaryCarriesThePerStepTimingsAndTheConfiguredValues_data()
    {
        QTest::addColumn<int>("exit");
        QTest::addColumn<QString>("token");
        QTest::addColumn<QString>("outcome");
        QTest::addColumn<bool>("liveFrame");
        QTest::newRow("live-frame-and-final-decoder-stats") << 8 << QStringLiteral("ended")
            << QStringLiteral("ok") << true;
    }
    void theSummaryCarriesThePerStepTimingsAndTheConfiguredValues() { onePlaySummaryPerExitPath(); }

    void initTestCase()
    {
        qRegisterMetaType<SeatHubFailure>("SeatHubFailure");
        qRegisterMetaType<TeardownStage>("TeardownStage");
    }

    void init()
    {
        freshCaseStorage();
    }

    void cleanup()
    {
        m_fake = nullptr;
        m_dir.reset();
        m_backupRoot.reset();
        const QStringList unmatched = FakeControlPlane::takeUnmatchedReleases();
        if (!unmatched.isEmpty()) {
            QFAIL(qPrintable(QStringLiteral("released a held request that was never sent: %1")
                                 .arg(unmatched.join(QStringLiteral(", ")))));
        }
    }

    // --- the facade compiles, links and starts in the right state ------------------------------

    void theFacadeLinksAndConstructsInTheRestoreState()
    {
        SeatHubClient client;

        // Constructed in "restoring", not "signed_out": the sign-in form must never be shown while
        // the stored credential is being checked (CUST-08). `restoreSession()` resolves it.
        QCOMPARE(client.appState(), QStringLiteral("restoring"));
        QCOMPARE(client.balanceMinutes(), qint64(0));
        QVERIFY(client.balanceText().isEmpty());
        QVERIFY(!client.balanceStale());
        QVERIFY(client.identity().isEmpty());
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));
        QVERIFY(client.session() != nullptr);
        QVERIFY(client.teardown() != nullptr);
        QVERIFY(client.credentialStore() != nullptr);
        QVERIFY(client.failure().isEmpty());
        QVERIFY(client.reference().isEmpty());
        QCOMPARE(client.session()->active(), false);
        QVERIFY(client.session()->upstreamSession() == nullptr);
    }

    void theNoticeVersionGatesTheProperty()
    {
        const QString organization = QCoreApplication::organizationName();
        const QString application = QCoreApplication::applicationName();
        const auto format = QSettings::defaultFormat();
        auto restore = qScopeGuard([&]() {
            QCoreApplication::setOrganizationName(organization);
            QCoreApplication::setApplicationName(application);
            QSettings::setDefaultFormat(format);
        });
        QCoreApplication::setOrganizationName("SeatHubTest");
        QCoreApplication::setApplicationName("DiagnosticsNoticeTest");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_dir->path());
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, m_dir->path());
        QSettings settings;
        const QString key = QStringLiteral("diagnosticsNoticeVersion");
        QVERIFY(!settings.contains(key));
        {
            SeatHubClient client;
            QVERIFY2(client.metaObject()->indexOfProperty("diagnosticsNoticePending") >= 0,
                     "the facade lacks the version-gated diagnostics notice property");
            QVERIFY(!client.property("diagnosticsNoticePending").toBool());
            reachHome(client, 90); QVERIFY(!QTest::currentTestFailed());
            QVERIFY(client.property("diagnosticsNoticePending").toBool());
            const QString feedPath = m_dir->path() + "/feed/api/releases";
            QVERIFY(QDir().mkpath(feedPath));
            client.updates()->setBaseUrl(QUrl::fromLocalFile(m_dir->path() + "/feed").toString());
            client.updates()->setInstalledVersion("2.0.0");
            client.updates()->setReleasePublicKeyForTesting(releaseTestPublicKey());
            client.updates()->setRetryStatePath(m_dir->path() + "/retry.json");
            client.updates()->setJournalFolder(m_dir->path() + "/journal");
            client.openSettings(); QVERIFY(!client.property("diagnosticsNoticePending").toBool());
            client.closeSettings(); QVERIFY(client.property("diagnosticsNoticePending").toBool());
            client.openProfile(); QVERIFY(client.property("diagnosticsNoticePending").toBool());
            client.closeProfile();
            QTemporaryDir spool;
            QMutex shippedMutex;
            QStringList shipped;
            LogShipper::instance().setSpoolDirectoryForTests(spool.path());
            LogShipper::instance().start([&](const ShippedLine& line) {
                QMutexLocker lock(&shippedMutex); shipped.append(line.body); return true;
            });
            LogShipper::instance().setCanShip(true);
            StopShipperOnScopeExit stopShipper;
            auto* engine = new FakeEngineSession;
            client.session()->attachSession(engine);
            m_fake->answerPairing(409, playRefusalBody("The rig is not ready yet.", "SH-2K2XQ1"));
            client.beginSession("s-notice");
            QVERIFY(!client.property("diagnosticsNoticePending").toBool());
            emit engine->connectionStarted();
            QCOMPARE(client.appState(), QStringLiteral("streaming"));
            QVERIFY(!client.property("diagnosticsNoticePending").toBool());
            m_fake->answerSession("s-notice", "CANCELLED", "CUSTOMER_ENDED");
            client.interrupt(); emit engine->sessionFinished(0); emit engine->readyForDeletion();
            QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
            QVERIFY(client.property("diagnosticsNoticePending").toBool());
            LogShipper::instance().drainBeforeSignOut();
            {
                QMutexLocker lock(&shippedMutex);
                QVERIFY2(shipped.contains("play.summary"), "actual diagnostic hand-off must not wait for OK");
            }
            QVERIFY(!QSettings().contains(key));
            // Drive actual feed replies. ADR-0077: every offer is mandatory, so a feed row that
            // still carries an old min_version is mandatory too (the floor is the newest release).
            for (const bool withMinVersion : {false, true}) {
                const QString setupUrl = QStringLiteral("https://example.invalid/setup.exe");
                const QString digest =
                    QStringLiteral("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
                QJsonObject row;
                row.insert("version", "3.0.0");
                row.insert("url", setupUrl);
                row.insert("sha256", digest);
                if (withMinVersion)
                    row.insert("min_version", "1.0.0");
                row.insert("signature", signReleaseRow("3.0.0", setupUrl, digest));
                QFile feed(feedPath + "/client"); QVERIFY(feed.open(QIODevice::WriteOnly));
                feed.write(QJsonDocument(row).toJson());
                feed.close();
                QSignalSpy checked(client.updates(), &UpdateFeedClient::checkFinished);
                QTRY_VERIFY(client.updates()->state() != QStringLiteral("checking"));
                checked.clear(); // exclude the stream-end check that was already in flight
                QVERIFY(client.updates()->checkForUpdates());
                QTRY_VERIFY(!checked.isEmpty());
                QVERIFY(client.updates()->mandatory());
                QVERIFY(!client.property("diagnosticsNoticePending").toBool());
                QVERIFY(feed.open(QIODevice::WriteOnly)); feed.write("{\"version\":\"2.0.0\"}"); feed.close();
                checked.clear(); QVERIFY(client.updates()->checkForUpdates());
                QTRY_VERIFY(!checked.isEmpty());
                QVERIFY(client.property("diagnosticsNoticePending").toBool());
            }
            QVERIFY(QMetaObject::invokeMethod(&client, "acknowledgeDiagnosticsNotice"));
            QVERIFY(!client.property("diagnosticsNoticePending").toBool());
            QSettings disk; QCOMPARE(disk.value(key, 0).toInt(), 1);
            QCOMPARE(disk.value(key).metaType(), QMetaType::fromType<int>());
            QVERIFY(QFile::exists(disk.fileName()));
            client.signOut(); QCOMPARE(QSettings().value(key, 0).toInt(), 1);
        }
        {
            SeatHubClient updated;
            reachHome(updated, 90); QVERIFY(!QTest::currentTestFailed());
            QVERIFY(!updated.property("diagnosticsNoticePending").toBool());
        }
        settings.setValue(key, 0); settings.sync();
        {
            SeatHubClient newerWording;
            reachHome(newerWording, 90); QVERIFY(!QTest::currentTestFailed());
            QVERIFY(newerWording.property("diagnosticsNoticePending").toBool());
            newerWording.signOut(); QCOMPARE(QSettings().value(key).toInt(), 0);
        }
    }

    void theFacadeDrivesTheAttachedEngineAndInterruptReachesIt()
    {
        auto* engine = new FakeEngineSession;
        {
            SeatHubClient client;
            client.session()->attachSession(engine);
            QVERIFY(client.session()->upstreamSession() != nullptr);

            // No access token and no control plane: the lifecycle is asked to run and the
            // attached session - not a tracer - is what gets driven.
            client.start();
            QCOMPARE(client.appState(), QStringLiteral("connecting"));
            QCOMPARE(engine->runs.size(), 1);
            QCOMPARE(client.session()->active(), true);
            QCOMPARE(client.failure().isEmpty(), true);

            // The engine's own stage name never becomes the customer's line (D-51).
            emit engine->stageStarting(QStringLiteral("RTSP handshake"));
            QVERIFY(!client.stageText().contains(QStringLiteral("RTSP")));

            emit engine->connectionStarted();
            QCOMPARE(client.appState(), QStringLiteral("streaming"));

            // D-02 reaches the engine through the facade.
            client.interrupt();
            QCOMPARE(engine->interrupts.load(), 1);

            emit engine->sessionFinished(0);
            emit engine->readyForDeletion();
            QCOMPARE(client.appState(), QStringLiteral("signed_out"));
            QCOMPARE(client.session()->active(), false);
            QVERIFY(client.session()->upstreamSession() == nullptr);
            QVERIFY(client.failure().isEmpty());
        }
        delete engine;
    }

    // --- teardown, at the facade, for the first session and the second -------------------------

    void theFirstSessionTearsDownThroughTheFacade()
    {
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        client.controlPlane()->setBaseUrl(QStringLiteral("https://control.invalid"));
        client.controlPlane()->setAccessToken(QString::fromLatin1(kAccessToken));
        client.teardown()->setVerifyIntervalMs(1);

        QString tokenPath;
        QVERIFY(storeACredential(client, &tokenPath));

        armControlPlane(client);
        // The rig never answers in this test either way; keep the background pairing poll from
        // resolving on its own - D-05/C2 would otherwise end this session before the test's own
        // `readyForDeletion` gets a chance to.
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));

        client.beginSession(QStringLiteral("session-one"));
        emit engine->connectionStarted();
        QVERIFY2(!client.attachedSessionId().isEmpty(), "a session that has streamed stays attached");

        QSignalSpy completed(client.teardown(), &TeardownController::teardownCompleted);
        QSignalSpy failed(client.teardown(), &TeardownController::teardownFailed);
        QSignalSpy stages(client.teardown(), &TeardownController::stageEntered);
        QSignalSpy lifecycleEnded(client.session(), &SessionLifecycle::readyForDeletion);

        // The engine's own signal, arriving the way the engine delivers it.
        emit engine->readyForDeletion();

        QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 15000);
        QCOMPARE(failed.count(), 0);
        QTRY_VERIFY2_WITH_TIMEOUT(client.attachedSessionId().isEmpty(),
                                  "a session that has been torn down is no longer attached", 15000);

        // Step 1 went out on the documented route, for this session.
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 1);
        QVERIFY(m_fake->requestPaths().contains(QStringLiteral("/api/sessions/session-one/end")));

        // All five stages, in the required order and never backwards.
        const QList<int> seen = stagesSeen(stages);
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
        QCOMPARE(client.teardown()->stage(), TeardownStage::Done);

        // On the disk: teardown does not sign the customer out (CUST-08). The client stores no rig,
        // address or pairing (STREAM-10), so the credential is the only thing there, and it stays.
        QVERIFY2(QFile::exists(tokenPath), "teardown must not remove the sign-in credential");
        QCOMPARE(client.credentialStore()->retrieveToken(TokenStore::accessTokenName()),
                 QString::fromLatin1(kPlaintextMarker));

        // The whole composite ran: the engine's signal, through the lifecycle, through the facade,
        // into the teardown controller - not just the controller on its own (tst_teardown) and not
        // just the seam (tst_engine_seam).
        QCOMPARE(lifecycleEnded.count(), 1);

        // Detach before destroying: the lifecycle outlives this statement and must not be holding a
        // pointer to a session that no longer exists.
        client.session()->attachSession(nullptr);
        delete engine;
    }

    void theSecondSessionTearsDownToo()
    {
        // Defect F-9: the guard that decided whether to start teardown read
        // `TeardownController::stage() != TeardownStage::Done`, and that stage is sticky at `Done`
        // once one teardown has completed. Session two therefore never tore down at all: no
        // `POST /end`, no rig-side disable or unpair, no local clear, no `teardownCompleted()`.
        // The facade's own per-session flag replaced it; this is the regression test for that.
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        client.controlPlane()->setBaseUrl(QStringLiteral("https://control.invalid"));
        client.controlPlane()->setAccessToken(QString::fromLatin1(kAccessToken));
        client.teardown()->setVerifyIntervalMs(1);

        QString firstTokenPath;
        QVERIFY(storeACredential(client, &firstTokenPath));

        client.beginSession(QStringLiteral("session-one"));
        armControlPlane(client);

        QSignalSpy completed(client.teardown(), &TeardownController::teardownCompleted);
        QSignalSpy failed(client.teardown(), &TeardownController::teardownFailed);
        QSignalSpy stages(client.teardown(), &TeardownController::stageEntered);
        QSignalSpy lifecycleEnded(client.session(), &SessionLifecycle::readyForDeletion);

        emit engine->readyForDeletion();
        QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 15000);
        QCOMPARE(failed.count(), 0);
        QCOMPARE(client.teardown()->stage(), TeardownStage::Done);
        QVERIFY(QFile::exists(firstTokenPath));

        // Session two. A fresh credential on disk, and a fresh engine: the lifecycle detached the
        // first one when its session ended (the W1 fix clears `active` and disconnects there), and
        // in production `handleHostResolved()` attaches a new `MoonlightEngineSession` for the next
        // launch. Re-emitting from the first engine would prove nothing - by design nothing is
        // listening to it any more.
        QString secondTokenPath;
        QVERIFY(storeACredential(client, &secondTokenPath));

        auto* secondEngine = new FakeEngineSession;
        client.beginSession(QStringLiteral("session-two"));
        client.session()->attachSession(secondEngine);
        QVERIFY(client.session()->upstreamSession() != nullptr);

        emit secondEngine->readyForDeletion();

        QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 2, 15000);
        QCOMPARE(failed.count(), 0);
        QCOMPARE(lifecycleEnded.count(), 2);

        // The step that F-9 removed entirely, and the one that proves the sequence completed
        // rather than merely started.
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 2);
        QVERIFY(m_fake->requestPaths().contains(QStringLiteral("/api/sessions/session-two/end")));

        const QList<int> seen = stagesSeen(stages);
        QCOMPARE(seen.count(static_cast<int>(TeardownStage::Disable)), 2);
        QCOMPARE(seen.count(static_cast<int>(TeardownStage::Unpair)), 2);
        QCOMPARE(seen.count(static_cast<int>(TeardownStage::Clear)), 2);
        QCOMPARE(seen.count(static_cast<int>(TeardownStage::Done)), 2);

        QVERIFY2(QFile::exists(secondTokenPath),
                 "the second session must not sign the customer out either");
        QCOMPARE(client.credentialStore()->retrieveToken(TokenStore::accessTokenName()),
                 QString::fromLatin1(kPlaintextMarker));

        client.session()->attachSession(nullptr);
        delete secondEngine;
        delete engine;
    }

    // --- Phase 5 plan 02: launch, real balance, real sign-out -----------------------------------
    //
    // The phase tracer, driven end to end at the facade with a stubbed control plane: a stored
    // credential is read, confirmed with GET /api/me, Home opens, the wallet is read and drawn in
    // the hours-and-minutes format, and sign-out revokes it on the server.

    void aStoredCredentialOpensHomeWithTheIdentityAndTheRealBalance()
    {
        SeatHubClient client;
        QString tokenPath;
        QVERIFY(storeACredential(client, &tokenPath));
        // A credential of a shape a real one has, replacing the marker: the header must carry it.
        QVERIFY(client.credentialStore()->storeToken(TokenStore::accessTokenName(),
                                                     QStringLiteral("opaque-access-token")));
        armControlPlane(client);
        m_fake->answerMe(200, accountBody());
        m_fake->answerWallet(200, walletBody(135));

        QCOMPARE(client.appState(), QStringLiteral("restoring"));
        client.restoreSession();

        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.balanceText(), QStringLiteral("2 h 15 min"), 15000);

        // Confirmed against the control plane, with the credential, before Home opened.
        QVERIFY(m_fake->requestPaths().contains(QStringLiteral("/api/me")));
        QCOMPARE(m_fake->authorizationFor(QStringLiteral("/api/me")),
                 QByteArrayLiteral("Bearer opaque-access-token"));

        // The identity comes from the account, and the balance is the server's number, formatted
        // - never computed here.
        QCOMPARE(client.identity(), QStringLiteral("+962790000000"));
        QCOMPARE(client.account().value(QStringLiteral("display_name")).toString(),
                 QStringLiteral("Lina"));
        QCOMPARE(client.account().value(QStringLiteral("email")).toString(),
                 QStringLiteral("lina@example.com"));
        QCOMPARE(client.balanceMinutes(), qint64(135));
        QVERIFY(!client.balanceStale());
        QVERIFY(m_fake->requestPaths().contains(QStringLiteral("/api/wallet")));
        QCOMPARE(m_fake->authorizationFor(QStringLiteral("/api/wallet")),
                 QByteArrayLiteral("Bearer opaque-access-token"));

        // Still stored: launching signs nobody out.
        QVERIFY(client.credentialStore()->hasToken(TokenStore::accessTokenName()));
    }

    void restoreDoesNotShowTheSignInFormWhileTheCredentialIsBeingChecked()
    {
        SeatHubClient client;
        QString tokenPath;
        QVERIFY(storeACredential(client, &tokenPath));
        armControlPlane(client);
        m_fake->answerMe(200, accountBody());
        m_fake->answerWallet(200, walletBody(5));

        QStringList states;
        QObject::connect(&client, &SeatHubClient::appStateChanged,
                         [&client, &states]() { states.append(client.appState()); });

        client.restoreSession();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);

        // restoring -> home, and never through signed_out on the way.
        QVERIFY2(!states.contains(QStringLiteral("signed_out")),
                 qPrintable(QStringLiteral("states seen: %1").arg(states.join(QLatin1Char(',')))));
        QCOMPARE(states.first(), QStringLiteral("home"));
    }

    void aRefusedCredentialClearsTheStoreAndLandsOnSignIn()
    {
        SeatHubClient client;
        QString tokenPath;
        QVERIFY(storeACredential(client, &tokenPath));
        armControlPlane(client);
        m_fake->answerMe(401, refusedBody());

        client.restoreSession();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("signed_out"), 15000);

        QVERIFY2(!QFile::exists(tokenPath), "a credential the server refused is not kept");
        QCOMPARE(QDir(m_dir->path()).entryList(QDir::Files).size(), 0);
        QVERIFY(!client.controlPlane()->hasAccessToken());
        QVERIFY(client.identity().isEmpty());
        // Nothing to read a balance for.
        QVERIFY(!m_fake->requestPaths().contains(QStringLiteral("/api/wallet")));
    }

    void noStoredCredentialLandsOnSignInWithoutAskingTheNetwork()
    {
        SeatHubClient client;
        isolateStore(client);
        armControlPlane(client);

        client.restoreSession();
        QCOMPARE(client.appState(), QStringLiteral("signed_out"));
        QVERIFY(m_fake->requestPaths().isEmpty());
    }

    void anUnreachableControlPlaneKeepsTheCustomerSignedInAndOffline()
    {
        SeatHubClient client;
        QString tokenPath;
        QVERIFY(storeACredential(client, &tokenPath));
        armControlPlane(client);
        m_fake->answerMe(0, QByteArray());
        m_fake->answerWallet(0, QByteArray());

        client.restoreSession();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);

        // Signed in, and Home says the control plane cannot be reached rather than signing out.
        QCOMPARE(client.homeStatus(), QStringLiteral("offline"));
        QVERIFY2(QFile::exists(tokenPath), "a lost network must never delete the credential");
        QVERIFY(client.controlPlane()->hasAccessToken());

        // The wallet could not be read either, and no read has ever succeeded: nothing to show.
        QTRY_VERIFY_WITH_TIMEOUT(client.balanceStale(), 15000);
        QCOMPARE(client.balanceMinutes(), qint64(0));
        QVERIFY(client.balanceText().isEmpty());
    }

    void aFailedWalletReadKeepsTheLastKnownBalanceAndSignsNobodyOut()
    {
        SeatHubClient client;
        QString tokenPath;
        QVERIFY(storeACredential(client, &tokenPath));
        armControlPlane(client);
        m_fake->answerMe(200, accountBody());
        m_fake->answerWallet(200, walletBody(45));

        client.restoreSession();
        QTRY_COMPARE_WITH_TIMEOUT(client.balanceText(), QStringLiteral("45 min"), 15000);

        // The next read fails - a transport failure, then a 401, then a 500. None of them may blank
        // the balance, and none of them may sign the customer out.
        for (int status : { 0, 401, 500 }) {
            m_fake->answerWallet(status, status == 401 ? refusedBody() : QByteArray());
            client.refreshBalance();
            QTRY_VERIFY_WITH_TIMEOUT(client.balanceStale(), 15000);

            QCOMPARE(client.balanceText(), QStringLiteral("45 min"));
            QCOMPARE(client.balanceMinutes(), qint64(45));
            QCOMPARE(client.appState(), QStringLiteral("home"));
            QVERIFY(QFile::exists(tokenPath));

            // And a later good read clears the label and takes the new number.
            m_fake->answerWallet(200, walletBody(45));
            client.refreshBalance();
            QTRY_VERIFY_WITH_TIMEOUT(!client.balanceStale(), 15000);
        }

        m_fake->answerWallet(200, walletBody(60));
        client.refreshBalance();
        QTRY_COMPARE_WITH_TIMEOUT(client.balanceText(), QStringLiteral("1 h 00 min"), 15000);
    }

    void aCredentialWrittenBy014IsRestoredFromItsOldSlot()
    {
        // 0.1.4 stored the credential under the refresh-token slot name. An install that updates
        // to this build must open on Home, not on sign-in (Pitfall 6, WINDOWS #22).
        SeatHubClient client;
        isolateStore(client);
        QVERIFY(client.credentialStore()->storeToken(TokenStore::refreshTokenName(),
                                                     QStringLiteral("opaque-access-token")));
        armControlPlane(client);
        m_fake->answerMe(200, accountBody());
        m_fake->answerWallet(200, walletBody(30));

        client.restoreSession();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);

        QCOMPARE(m_fake->authorizationFor(QStringLiteral("/api/me")),
                 QByteArrayLiteral("Bearer opaque-access-token"));
        QVERIFY(client.credentialStore()->hasToken(TokenStore::accessTokenName()));
        QVERIFY2(!client.credentialStore()->hasToken(TokenStore::refreshTokenName()),
                 "the old slot is emptied once the credential is carried across");
    }

    // --- Phase 5 plan 06: the email-and-password route and the website links --------------------

    static QByteArray refusalBody(const QString& sentence, const QString& reference)
    {
        QJsonObject body;
        body.insert(QStringLiteral("error"), sentence);
        body.insert(QStringLiteral("reference"), reference);
        return QJsonDocument(body).toJson(QJsonDocument::Compact);
    }

    void aPasswordSignInStoresTheCredentialAndReachesHome()
    {
        SeatHubClient client;
        isolateStore(client);
        armControlPlane(client);
        m_fake->answerLogin(200, QByteArrayLiteral("{\"access_token\":\"sb_at_from_login\"}"));
        m_fake->answerWallet(200, walletBody(45));
        // A 0.1.x install left a credential in the old slot: two at rest would let a later launch
        // restore the wrong one.
        QVERIFY(client.credentialStore()->storeToken(TokenStore::refreshTokenName(),
                                                     QStringLiteral("sb_rt_OLD-SLOT")));

        QSignalSpy accepted(&client, &SeatHubClient::passwordSignInAccepted);
        QSignalSpy rejected(&client, &SeatHubClient::passwordSignInRejected);

        // Surrounding space is not part of an identifier; nothing else is normalised.
        client.signInWithPassword(QStringLiteral("  Lina@Example.com "),
                                  QStringLiteral("correct horse battery"));
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);

        QCOMPARE(accepted.count(), 1);
        QCOMPARE(rejected.count(), 0);

        // The account sign-in route, unauthenticated, with the identifier as typed.
        QVERIFY(m_fake->requestPaths().contains(QStringLiteral("/api/auth/login")));
        QVERIFY(m_fake->authorizationFor(QStringLiteral("/api/auth/login")).isEmpty());
        const QJsonObject sent = QJsonDocument::fromJson(
            m_fake->bodyFor(QStringLiteral("/api/auth/login"))).object();
        QCOMPARE(sent.value(QStringLiteral("identifier")).toString(),
                 QStringLiteral("Lina@Example.com"));
        QCOMPARE(sent.value(QStringLiteral("password")).toString(),
                 QStringLiteral("correct horse battery"));

        // The credential is stored in the access slot, nothing in the old refresh slot, and the
        // same bearer is used on the next request.
        QCOMPARE(client.credentialStore()->retrieveToken(TokenStore::accessTokenName()),
                 QStringLiteral("sb_at_from_login"));
        QVERIFY(!client.credentialStore()->hasToken(TokenStore::refreshTokenName()));
        QCOMPARE(client.identity(), QStringLiteral("Lina@Example.com"));
        QTRY_COMPARE_WITH_TIMEOUT(client.balanceText(), QStringLiteral("45 min"), 15000);
        QCOMPARE(m_fake->authorizationFor(QStringLiteral("/api/wallet")),
                 QByteArrayLiteral("Bearer sb_at_from_login"));

        // The password is nowhere on disk in the clear (the store holds DPAPI blobs only).
        const QStringList files = QDir(m_dir->path()).entryList(QDir::Files);
        for (const QString& name : files) {
            QFile blob(QDir(m_dir->path()).filePath(name));
            QVERIFY(blob.open(QIODevice::ReadOnly));
            const QByteArray bytes = blob.readAll();
            QVERIFY(!bytes.contains("correct horse battery"));
            QVERIFY(!bytes.contains("sb_at_from_login"));
        }
    }

    /// 04-30 T6 (Finding 2): an interactive sign-in used to leave `accountStatus` at "loading" -
    /// `adoptSignIn()`'s `fetchMe` callback filled `m_accountId` by hand and never called
    /// `setAccount()` - so Home kept Play disabled until the app was restarted. A valid `/api/me`
    /// now settles the store through the same method a launch restore uses.
    void aPasswordSignInFillsTheAccountSoPlayIsNotLeftLoading()
    {
        SeatHubClient client;
        isolateStore(client);
        // The account stream opens on its own manager (not the fake), as in `reachHome()`; an
        // address that resolves nowhere keeps the real network out of this test.
        client.controlPlane()->setBaseUrl(QStringLiteral("https://control.invalid"));
        armControlPlane(client);
        m_fake->answerLogin(200, QByteArrayLiteral("{\"access_token\":\"sb_at_from_login\"}"));
        m_fake->answerMe(200, accountBody());
        m_fake->answerWallet(200, walletBody(45));

        QSignalSpy accountSpy(&client, &SeatHubClient::accountStatusChanged);
        // Lesson 590: record the state at the transition under test, inside the signal itself.
        QString errorWhenReady;
        QObject::connect(&client, &SeatHubClient::accountStatusChanged, &client,
                         [&client, &errorWhenReady]() {
                             if (client.accountStatus() == QStringLiteral("ready")) {
                                 errorWhenReady = client.accountError();
                             }
                         });

        client.signInWithPassword(QStringLiteral("lina@example.com"),
                                  QStringLiteral("correct horse battery"));
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.accountStatus(), QStringLiteral("ready"), 15000);

        QVERIFY(accountSpy.count() >= 1);
        QVERIFY(!client.account().isEmpty());
        QCOMPARE(client.account().value(QStringLiteral("email")).toString(),
                 QStringLiteral("lina@example.com"));
        // `setAccount()` normalises the shown identity to the account's phone-first identity, as a
        // launch restore does; the typed address is still the account's email.
        QCOMPARE(client.identity(), QStringLiteral("+962790000000"));
        QVERIFY2(errorWhenReady.isEmpty(), qPrintable(errorWhenReady));
        QVERIFY(client.accountError().isEmpty());
        QVERIFY(client.accountErrorReference().isEmpty());
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/me")), 1);
    }

    /// 04-30 T6 (Finding 2): a `/api/me` that fails at sign-in must unlock Home as `error` (with the
    /// sentence and reference), never leave it "loading", and never sign the customer out.
    void aPasswordSignInWhoseAccountReadFailsUnlocksPlayAsError()
    {
        {
            SeatHubClient client;
            isolateStore(client);
            client.controlPlane()->setBaseUrl(QStringLiteral("https://control.invalid"));
            armControlPlane(client);
            m_fake->answerLogin(200, QByteArrayLiteral("{\"access_token\":\"sb_at_from_login\"}"));
            m_fake->answerMe(0, QByteArray());
            m_fake->answerWallet(200, walletBody(45));

            client.signInWithPassword(QStringLiteral("lina@example.com"),
                                      QStringLiteral("correct horse battery"));
            QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
            QTRY_COMPARE_WITH_TIMEOUT(client.accountStatus(), QStringLiteral("error"), 15000);
            QCOMPARE(client.accountError(), SeatHubFailure::offlineSentence());
            QVERIFY(client.accountErrorReference().isEmpty());
            QVERIFY(client.signedIn());
            QVERIFY(!client.credentialStore()->retrieveToken(TokenStore::accessTokenName())
                         .isEmpty());
            QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/me")), 1);
        }
        m_fake = nullptr;
        {
            SeatHubClient client;
            isolateStore(client);
            client.controlPlane()->setBaseUrl(QStringLiteral("https://control.invalid"));
            armControlPlane(client);
            m_fake->answerLogin(200, QByteArrayLiteral("{\"access_token\":\"sb_at_from_login\"}"));
            m_fake->answerMe(500, errorJson(QStringLiteral("Try again."),
                                            QStringLiteral("SH-4F7KQ2")));
            m_fake->answerWallet(200, walletBody(45));

            client.signInWithPassword(QStringLiteral("lina@example.com"),
                                      QStringLiteral("correct horse battery"));
            QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
            QTRY_COMPARE_WITH_TIMEOUT(client.accountStatus(), QStringLiteral("error"), 15000);
            QCOMPARE(client.accountError(), QStringLiteral("Try again."));
            QCOMPARE(client.accountErrorReference(), QStringLiteral("SH-4F7KQ2"));
            QVERIFY(client.signedIn());
            QVERIFY(!client.credentialStore()->retrieveToken(TokenStore::accessTokenName())
                         .isEmpty());
        }
    }

    /// 04-30 T7 (Finding 1): a pushed `account.state` after a lost control plane is the first
    /// successful answer, so it must end Home's offline notice - not only `Try now`.
    void anAccountStateFrameAfterReconnectClearsTheOfflineLabel()
    {
        SeatHubClient client;
        QString tokenPath;
        QVERIFY(storeACredential(client, &tokenPath));
        // The account stream opens on its own manager (not the fake); an address that resolves
        // nowhere keeps the real network out of this test.
        client.controlPlane()->setBaseUrl(QStringLiteral("https://control.invalid"));
        armControlPlane(client);
        m_fake->answerMe(0, QByteArray());
        m_fake->answerWallet(0, QByteArray());

        client.restoreSession();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.accountStatus(), QStringLiteral("error"), 15000);
        QCOMPARE(client.homeStatus(), QStringLiteral("offline"));

        QSignalSpy statusSpy(&client, &SeatHubClient::homeStatusChanged);
        QString statusWhenAnnounced;
        QObject::connect(&client, &SeatHubClient::homeStatusChanged, &client,
                         [&client, &statusWhenAnnounced]() {
                             statusWhenAnnounced = client.homeStatus();
                         });

        AccountStateInfo state;
        state.balanceMinutes = 45;
        QVERIFY(QMetaObject::invokeMethod(&client, "handleAccountState", Qt::DirectConnection,
                                          Q_ARG(AccountStateInfo, state)));

        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ready"), 15000);
        QCOMPARE(client.balanceText(), QStringLiteral("45 min"));
        QVERIFY(!client.balanceStale());
        QVERIFY(statusSpy.count() >= 1);
        QCOMPARE(statusWhenAnnounced, QStringLiteral("ready"));
    }

    /// 04-30 T7 (Finding 1, LEARNINGS lesson 587: its own test per writer): the paused-stream
    /// fallback read is a successful answer too, so it ends the offline notice.
    void aFallbackAccountStateReadAfterReconnectClearsTheOfflineLabel()
    {
        SeatHubClient client;
        QString tokenPath;
        QVERIFY(storeACredential(client, &tokenPath));
        client.controlPlane()->setBaseUrl(QStringLiteral("https://control.invalid"));
        armControlPlane(client);
        client.setAccountFallbackMs(50);
        m_fake->answerMe(0, QByteArray());
        m_fake->answerWallet(0, QByteArray());

        client.restoreSession();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.accountStatus(), QStringLiteral("error"), 15000);
        QCOMPARE(client.homeStatus(), QStringLiteral("offline"));

        m_fake->answerAccountState(200, QByteArrayLiteral(
                                            "{\"topic\":\"account:acc-1\","
                                            "\"at\":\"2026-09-27T00:00:00Z\","
                                            "\"account\":{\"wallet\":{\"balance_minutes\":77},"
                                            "\"live_session_id\":\"\",\"open_topup_notice\":null,"
                                            "\"signup_stage\":\"complete\"}}"));
        emit client.sse()->pausedChanged(true);

        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ready"), 15000);
        QCOMPARE(client.balanceText(), QStringLiteral("1 h 17 min"));
        QVERIFY(!client.balanceStale());
        emit client.sse()->pausedChanged(false);
    }

    /// 04-30 T7 (Finding 1b): a pushed frame after a failed start re-reads `/api/me` once, so
    /// `accountStatus` settles and Home's hold card restores `End hold`.
    void anAccountStateFrameAfterAFailedStartReReadsTheAccount()
    {
        SeatHubClient client;
        QString tokenPath;
        QVERIFY(storeACredential(client, &tokenPath));
        client.controlPlane()->setBaseUrl(QStringLiteral("https://control.invalid"));
        armControlPlane(client);
        m_fake->queueMe(0, QByteArray());
        m_fake->queueMe(0, QByteArray());
        m_fake->answerMe(200, accountBody());
        m_fake->answerWallet(0, QByteArray());

        client.restoreSession();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.accountStatus(), QStringLiteral("error"), 15000);
        QCOMPARE(client.homeStatus(), QStringLiteral("offline"));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/me")), 2);

        AccountStateInfo state;
        state.balanceMinutes = 35;
        state.returnHold.holdId = QStringLiteral("h-reconnect");
        state.returnHold.kind = QStringLiteral("free");
        state.returnHold.expiresAt = QStringLiteral("2026-12-07T23:00:00Z");
        QVERIFY(QMetaObject::invokeMethod(&client, "handleAccountState", Qt::DirectConnection,
                                          Q_ARG(AccountStateInfo, state)));

        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/api/me")), 3,
                                  15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.accountStatus(), QStringLiteral("ready"), 15000);
        QVERIFY(client.hasReturnHold());
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));
        QVERIFY(!client.account().isEmpty());

        // Once populated, a second frame must not start a duplicate read.
        QMetaObject::invokeMethod(&client, "handleAccountState", Qt::DirectConnection,
                                  Q_ARG(AccountStateInfo, state));
        QTest::qWait(100);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/me")), 3);
    }

    /// 04-30 T7 (Finding 1): `Try now` is the customer's own recovery, so it must read the wallet
    /// and clear the offline state even when the stream is up and no fallback timer is running.
    void tryNowAfterAnOfflinePlayReadsTheWalletAndClearsTheState()
    {
        SeatHubClient client;
        reachHome(client, 90);

        m_fake->answerPlay(0, QByteArray());
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("offline"), 15000);

        const int walletBefore = m_fake->countOfPathEndingWith(QStringLiteral("/api/wallet"));
        m_fake->answerWallet(200, walletBody(85));
        client.retryNow();
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/api/wallet")),
                                  walletBefore + 1, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ready"), 15000);
        QCOMPARE(client.balanceText(), QStringLiteral("1 h 25 min"));
    }

    void aPhoneSignsInWithThePasswordThroughLogin()
    {
        // A-ID / C-SIGNIN: a phone number signs in through the same call as an email. The client sends
        // exactly what was typed and the picked ISO region; it never builds E.164 or a dial code, and
        // no code step exists.
        SeatHubClient client;
        isolateStore(client);
        armControlPlane(client);
        m_fake->answerLogin(200, QByteArrayLiteral("{\"access_token\":\"sb_at_from_login\"}"));
        m_fake->answerWallet(200, walletBody(90));

        QSignalSpy accepted(&client, &SeatHubClient::passwordSignInAccepted);
        QSignalSpy rejected(&client, &SeatHubClient::passwordSignInRejected);

        // How a customer in Amman writes it: separators, a trunk zero, and a lower-case region.
        client.signInWithPassword(QStringLiteral(" (079) 000-0000 "), QStringLiteral("a password"),
                                  QStringLiteral("jo"));
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QCOMPARE(accepted.count(), 1);
        QCOMPARE(rejected.count(), 0);

        const QJsonObject sent = QJsonDocument::fromJson(
            m_fake->bodyFor(QStringLiteral("/api/auth/login"))).object();
        QCOMPARE(sent.value(QStringLiteral("identifier")).toString(),
                 QStringLiteral("(079) 000-0000"));
        QCOMPARE(sent.value(QStringLiteral("password")).toString(), QStringLiteral("a password"));
        QCOMPARE(sent.value(QStringLiteral("region")).toString(), QStringLiteral("JO"));
        QCOMPARE(sent.size(), 3);
        QVERIFY2(!QString::fromUtf8(m_fake->bodyFor(QStringLiteral("/api/auth/login")))
                      .contains(QStringLiteral("962")),
                 "the client never puts a dial code in front of what was typed");

        // The same credential handling as an email, and no code route was ever asked.
        QCOMPARE(client.credentialStore()->retrieveToken(TokenStore::accessTokenName()),
                 QStringLiteral("sb_at_from_login"));
        QTRY_COMPARE_WITH_TIMEOUT(client.balanceText(), QStringLiteral("1 h 30 min"), 15000);
        QCOMPARE(m_fake->authorizationFor(QStringLiteral("/api/wallet")),
                 QByteArrayLiteral("Bearer sb_at_from_login"));
        for (const QString& path : m_fake->requestPaths()) {
            QVERIFY2(!path.contains(QStringLiteral("/otp")), qPrintable(path));
        }

        // A number written with its own country code is sent as typed too; the region is only the
        // picked country, the server decides which one wins.
        client.signOut();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("signed_out"), 15000);
        client.signInWithPassword(QStringLiteral("+44 7911 123456"), QStringLiteral("a password"),
                                  QStringLiteral("JO"));
        QTRY_COMPARE_WITH_TIMEOUT(accepted.count(), 2, 15000);
        const QJsonObject second = QJsonDocument::fromJson(
            m_fake->bodyFor(QStringLiteral("/api/auth/login"))).object();
        QCOMPARE(second.value(QStringLiteral("identifier")).toString(), QStringLiteral("+44 7911 123456"));
        QCOMPARE(second.value(QStringLiteral("region")).toString(), QStringLiteral("JO"));
    }

    void noAccountOffersTheWebsiteSignUp()
    {
        // C-SIGNIN: when the server answers that no account uses that email or phone, the screen is
        // told so (the third argument) and offers the website's sign-up page. SeatHub never creates an
        // account: nothing here asks any route that could.
        SeatHubClient client;
        isolateStore(client);
        armControlPlane(client);
        const QString sentence = QStringLiteral("No account uses that email or phone.");
        QJsonObject refusal;
        refusal.insert(QStringLiteral("status"), false);
        refusal.insert(QStringLiteral("error"), sentence);
        refusal.insert(QStringLiteral("reference"), QStringLiteral("SH-3K2XQ1"));
        refusal.insert(QStringLiteral("kind"), QStringLiteral("account.login.no_account"));
        m_fake->answerLogin(401, QJsonDocument(refusal).toJson(QJsonDocument::Compact));

        QSignalSpy rejected(&client, &SeatHubClient::passwordSignInRejected);
        client.signInWithPassword(QStringLiteral("0790000000"), QStringLiteral("a password"),
                                  QStringLiteral("JO"));
        QTRY_COMPARE_WITH_TIMEOUT(rejected.count(), 1, 15000);
        QCOMPARE(rejected.at(0).at(0).toString(), sentence);
        QCOMPARE(rejected.at(0).at(1).toString(), QStringLiteral("SH-3K2XQ1"));
        QVERIFY2(rejected.at(0).at(2).toBool(), "the refusal is flagged as no account");

        // Every other refusal is not.
        m_fake->answerLogin(401, refusalBody(QStringLiteral("That password is wrong."),
                                             QStringLiteral("SH-4F7KQ2")));
        client.signInWithPassword(QStringLiteral("0790000000"), QStringLiteral("a password"),
                                  QStringLiteral("JO"));
        QTRY_COMPARE_WITH_TIMEOUT(rejected.count(), 2, 15000);
        QVERIFY(!rejected.at(1).at(2).toBool());
        // An unreachable control plane says nothing about whether an account exists.
        m_fake->answerLogin(0, QByteArray());
        client.signInWithPassword(QStringLiteral("0790000000"), QStringLiteral("a password"),
                                  QStringLiteral("JO"));
        QTRY_COMPARE_WITH_TIMEOUT(rejected.count(), 3, 15000);
        QVERIFY(!rejected.at(2).at(2).toBool());

        // The offer opens the website's sign-up page, and only that page.
        QList<QUrl> opened;
        client.setUrlOpener([&opened](const QUrl& url) {
            opened.append(url);
            return true;
        });
        QVERIFY(client.openWebsite(QStringLiteral("signup")));
        QCOMPARE(opened.size(), 1);
        QCOMPARE(opened.first().toString(), QStringLiteral("https://rentapc.online/login?mode=signup"));
        QVERIFY(opened.first().userInfo().isEmpty());

        // Nothing was signed in and no route that makes an account was asked.
        QVERIFY(!client.credentialStore()->hasToken(TokenStore::accessTokenName()));
        for (const QString& path : m_fake->requestPaths()) {
            QVERIFY2(path == QLatin1String("/api/auth/login"), qPrintable(path));
        }
    }

    void eachPasswordRefusalIsShownVerbatimWithItsReference_data()
    {
        QTest::addColumn<int>("status");
        QTest::addColumn<QString>("sentence");
        QTest::addColumn<QString>("reference");

        QTest::newRow("no-account") << 404
                                    << QStringLiteral("No account uses that email or phone.")
                                    << QStringLiteral("SH-3K2XQ1");
        QTest::newRow("wrong-password") << 401 << QStringLiteral("That password is wrong.")
                                        << QStringLiteral("SH-4F7KQ2");
        QTest::newRow("disabled")
            << 403 << QString::fromUtf16(u"That account is disabled \u2014 contact support.")
            << QStringLiteral("SH-5M8NP3");
    }

    void eachPasswordRefusalIsShownVerbatimWithItsReference()
    {
        QFETCH(int, status);
        QFETCH(QString, sentence);
        QFETCH(QString, reference);

        SeatHubClient client;
        isolateStore(client);
        armControlPlane(client);
        m_fake->answerLogin(status, refusalBody(sentence, reference));

        QSignalSpy accepted(&client, &SeatHubClient::passwordSignInAccepted);
        QSignalSpy rejected(&client, &SeatHubClient::passwordSignInRejected);

        client.signInWithPassword(QStringLiteral("lina@example.com"), QStringLiteral("hunter22hunter"));
        QTRY_COMPARE_WITH_TIMEOUT(rejected.count(), 1, 15000);

        QCOMPARE(rejected.first().at(0).toString(), sentence);
        QCOMPARE(rejected.first().at(1).toString(), reference);
        // Only the no-account refusal asks the screen to offer the website's sign-up page.
        QCOMPARE(rejected.first().at(2).toBool(),
                 sentence == QStringLiteral("No account uses that email or phone."));
        QCOMPARE(accepted.count(), 0);
        // A refusal signs nobody in and stores nothing.
        QVERIFY(client.appState() != QStringLiteral("home"));
        QVERIFY(!client.credentialStore()->hasToken(TokenStore::accessTokenName()));
        QVERIFY(!client.controlPlane()->hasAccessToken());
    }

    void aPasswordSignInThatNeverReachesTheServerSaysTheOfflineSentence()
    {
        SeatHubClient client;
        isolateStore(client);
        armControlPlane(client);
        m_fake->answerLogin(0, QByteArray());

        QSignalSpy rejected(&client, &SeatHubClient::passwordSignInRejected);
        client.signInWithPassword(QStringLiteral("lina@example.com"), QStringLiteral("hunter22hunter"));
        QTRY_COMPARE_WITH_TIMEOUT(rejected.count(), 1, 15000);

        QCOMPARE(rejected.first().at(0).toString(),
                 QStringLiteral("We couldn't reach RentaPC. Try again in a moment."));
        QVERIFY(rejected.first().at(1).toString().isEmpty());
        QVERIFY(!client.credentialStore()->hasToken(TokenStore::accessTokenName()));
    }

    void anEmptyIdentifierOrPasswordIsNamedBeforeAnythingIsSent()
    {
        SeatHubClient client;
        isolateStore(client);
        armControlPlane(client);

        QSignalSpy rejected(&client, &SeatHubClient::passwordSignInRejected);
        client.signInWithPassword(QStringLiteral("   "), QStringLiteral("hunter22hunter"));
        client.signInWithPassword(QStringLiteral("lina@example.com"), QString());

        QCOMPARE(rejected.count(), 2);
        QCOMPARE(rejected.at(0).at(0).toString(), QStringLiteral("Enter your email or phone number."));
        QCOMPARE(rejected.at(1).at(0).toString(), QStringLiteral("Enter your password."));
        QVERIFY2(!m_fake->requestPaths().contains(QStringLiteral("/api/auth/login")),
                 "a field-level mistake must not cost a round trip");
    }

    void theWebsiteLinksAreTheSpecsAddressesAndCarryNoCredential()
    {
        SeatHubClient client;
        isolateStore(client);
        armControlPlane(client);
        m_fake->answerMe(200, accountBody());
        m_fake->answerWallet(200, walletBody(10));
        client.credentialStore()->storeToken(TokenStore::accessTokenName(),
                                             QStringLiteral("opaque-access-token"));
        client.restoreSession();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);

        QCOMPARE(client.websiteUrl(QStringLiteral("signup")),
                 QStringLiteral("https://rentapc.online/login?mode=signup"));
        QCOMPARE(client.websiteUrl(QStringLiteral("reset")),
                 QStringLiteral("https://rentapc.online/forgot-password"));
        QCOMPARE(client.websiteUrl(QStringLiteral("topup")),
                 QStringLiteral("https://rentapc.online/topup"));
        QVERIFY(client.websiteUrl(QStringLiteral("anywhere-else")).isEmpty());

        // What would open is recorded, not launched.
        QList<QUrl> opened;
        client.setUrlOpener([&opened](const QUrl& url) {
            opened.append(url);
            return true;
        });
        QVERIFY(client.openWebsite(QStringLiteral("signup")));
        QVERIFY(client.openWebsite(QStringLiteral("reset")));
        QVERIFY(!client.openWebsite(QStringLiteral("anywhere-else")));
        QCOMPARE(opened.size(), 2);

        // Signed in, with a credential in memory and on disk - and no address holds any of it: no
        // token, no identity, and no query beyond the one `signup` path the spec records.
        for (const QUrl& url : opened) {
            const QString text = url.toString();
            QVERIFY2(!text.contains(QStringLiteral("opaque-access-token")), qPrintable(text));
            QVERIFY2(!text.contains(QStringLiteral("lina")), qPrintable(text));
            QVERIFY2(!text.contains(QStringLiteral("6f1c6f5e")), qPrintable(text));
            QVERIFY2(!text.contains(QStringLiteral("token"), Qt::CaseInsensitive), qPrintable(text));
        }
        QCOMPARE(opened.at(0).query(), QStringLiteral("mode=signup"));
        QVERIFY(opened.at(1).query().isEmpty());
    }

    // --- Phase 5 plan 07: the header's two facade needs -----------------------------------------

    void theTopUpInvokableOpensTheSpecsExactAddressAndNothingElse()
    {
        // The menu's `Top up` and Home's quiet top-up control both call this and nothing else: the
        // view holds no address and spells no target (T-05-31).
        SeatHubClient client;
        isolateStore(client);
        armControlPlane(client);
        m_fake->answerMe(200, accountBody());
        m_fake->answerWallet(200, walletBody(10));
        client.credentialStore()->storeToken(TokenStore::accessTokenName(),
                                             QStringLiteral("opaque-access-token"));
        client.restoreSession();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);

        QList<QUrl> opened;
        client.setUrlOpener([&opened](const QUrl& url) {
            opened.append(url);
            return true;
        });

        QVERIFY(client.openTopUp());
        QCOMPARE(opened.size(), 1);
        QCOMPARE(opened.at(0).toString(), QStringLiteral("https://rentapc.online/topup"));

        // Signed in, with a credential in memory and on disk, and the address carries none of it: no
        // query, no fragment, no identity, no token.
        QVERIFY(opened.at(0).query().isEmpty());
        QVERIFY(opened.at(0).fragment().isEmpty());
        const QString text = opened.at(0).toString();
        QVERIFY2(!text.contains(QStringLiteral("opaque-access-token")), qPrintable(text));
        QVERIFY2(!text.contains(QStringLiteral("lina")), qPrintable(text));
        QVERIFY2(!text.contains(QStringLiteral("6f1c6f5e")), qPrintable(text));

        // It is the same address `websiteUrl("topup")` gives, so the two cannot drift apart.
        QCOMPARE(opened.at(0).toString(), client.websiteUrl(QStringLiteral("topup")));

        // A browser that could not be started reports it, and nothing else happens.
        client.setUrlOpener([](const QUrl&) { return false; });
        QVERIFY(!client.openTopUp());
    }

    void signedInIsTrueFromConfirmationToSignOutAndSaysSoWhenItChanges()
    {
        // The shell puts the header on a view only while this holds, so it has to follow every way a
        // customer becomes signed in (a confirmed restore, an offline restore) and signed out.
        SeatHubClient client;
        isolateStore(client);
        armControlPlane(client);
        m_fake->answerMe(200, accountBody());
        m_fake->answerWallet(200, walletBody(90));
        client.credentialStore()->storeToken(TokenStore::accessTokenName(),
                                             QStringLiteral("opaque-access-token"));

        QVERIFY(!client.signedIn());
        QSignalSpy changes(&client, &SeatHubClient::signedInChanged);

        client.restoreSession();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QVERIFY(client.signedIn());
        QCOMPARE(changes.count(), 1);

        client.signOut();
        QVERIFY(!client.signedIn());
        QCOMPARE(changes.count(), 2);
        QCOMPARE(client.appState(), QStringLiteral("signed_out"));
    }

    void anOfflineRestoreIsStillSignedInSoTheHeaderShowsItsLastKnownBalance()
    {
        SeatHubClient client;
        isolateStore(client);
        armControlPlane(client);
        m_fake->answerMe(0, QByteArray());
        m_fake->answerWallet(0, QByteArray());
        client.credentialStore()->storeToken(TokenStore::accessTokenName(),
                                             QStringLiteral("opaque-access-token"));

        client.restoreSession();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QVERIFY(client.signedIn());
        // The wallet read failed and none ever succeeded: the header's word is `Unavailable`.
        QTRY_VERIFY_WITH_TIMEOUT(client.balanceStale(), 15000);
        QCOMPARE(client.balanceMinutes(), qint64(0));
        QVERIFY(client.balanceText().isEmpty());
    }

    void aRefusedCredentialIsNeverSignedIn()
    {
        SeatHubClient client;
        isolateStore(client);
        armControlPlane(client);
        m_fake->answerMe(401, refusedBody());
        client.credentialStore()->storeToken(TokenStore::accessTokenName(),
                                             QStringLiteral("opaque-access-token"));

        client.restoreSession();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("signed_out"), 15000);
        QVERIFY(!client.signedIn());
    }

    // --- Phase 5 plan 07: what Home needs from the facade ----------------------------------------

    void aRefusalFromTheServerIsShownOnHomeInItsOwnWordsAndAnythingElseIsAnError_data()
    {
        QTest::addColumn<int>("status");
        QTest::addColumn<QString>("failure");
        QTest::addColumn<QString>("expectedHome");
        QTest::addColumn<QString>("expectedApp");

        // The balance floor and a session the customer already has: the server said no, in words.
        QTest::newRow("the balance floor (402)")
            << 402 << QString() << "refused" << "home";
        QTest::newRow("a session already live (409)")
            << 409 << "USER_HAS_NONTERMINAL_SESSION" << "refused" << "home";
        // Nothing free is its own line, not a refusal.
        QTest::newRow("nothing free (409)")
            << 409 << "NO_HOST_AVAILABLE" << "busy" << "home";
        // Anything else is a real failure and keeps the error view.
        QTest::newRow("an unknown profile (400)") << 400 << QString() << "ready" << "error";
        QTest::newRow("the server broke (500)") << 500 << QString() << "ready" << "error";
        QTest::newRow("a refused credential (401)") << 401 << QString() << "ready" << "error";
        // A request that never arrived is the offline line.
        QTest::newRow("no route to the control plane") << 0 << QString() << "offline" << "home";
    }

    void aRefusalFromTheServerIsShownOnHomeInItsOwnWordsAndAnythingElseIsAnError()
    {
        QFETCH(int, status);
        QFETCH(QString, failure);
        QFETCH(QString, expectedHome);
        QFETCH(QString, expectedApp);

        SeatHubClient client;
        // A balance of nothing: the client must still ask, because it has no rule of its own about
        // whether a customer may play - only the server refuses (CUST-10, T-05-32).
        reachHome(client, 0);
        QVERIFY(!QTest::currentTestFailed());

        const QString sentence = QStringLiteral("The server's own sentence, exactly as written.");
        m_fake->answerPlay(status, playRefusalBody(sentence, QStringLiteral("SH-4F7KQ2"), failure));

        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus() == QLatin1String("checking"), false, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), expectedApp, 15000);
        QCOMPARE(client.homeStatus(), expectedHome);

        // It asked, once, whatever the balance.
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions")), 1);

        if (expectedHome == QLatin1String("refused")) {
            // The sentence and the reference are the server's, unchanged, and readable while Home is
            // showing; the client did not turn the refusal into a failure screen.
            QCOMPARE(client.failure().value(QStringLiteral("error")).toString(), sentence);
            QCOMPARE(client.reference(), QStringLiteral("SH-4F7KQ2"));
            QVERIFY(client.attachedSessionId().isEmpty());
        }
        if (expectedHome == QLatin1String("busy") || expectedHome == QLatin1String("offline")) {
            QVERIFY(client.failure().isEmpty());
        }
        if (expectedApp == QLatin1String("error")) {
            QVERIFY(!client.failure().isEmpty());
        }

        // Pressing Play again asks again, and clears whatever was on screen from the last answer.
        m_fake->answerPlay(500, playRefusalBody(sentence, QStringLiteral("SH-9K2XQ1")));
        client.dismissError();
        QCOMPARE(client.appState(), QStringLiteral("home"));
    }

    // D-05/C2: a failed step before the stream starts ends the session at once rather than leaving
    // it attached for Play to find later. This test used to be named the other way around
    // ("...IsLiveAndPlayResumesItInsteadOfAskingForAnother") when the pre-D-05 contract left a
    // failed, never-streamed session attached and resumable; D-05 replaces that, and UD-04 R14
    // removes Resume altogether.
    void aSessionThatFailsBeforeStreamingIsEndedAndPlayStartsAFreshOne()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        QVERIFY(client.attachedSessionId().isEmpty());
        m_fake->answerSession(QStringLiteral("session-live"), QStringLiteral("CANCELLED"));
        client.teardown()->setVerifyIntervalMs(1);

        // A session is attached (Play's allocation returned it), but it never streams: the rig has
        // no answer in this test, so pairing fails - and D-05/C2 ends the session at once.
        client.beginSession(QStringLiteral("session-live"));
        QCOMPARE(client.attachedSessionId(), QStringLiteral("session-live"));
        QTRY_VERIFY_WITH_TIMEOUT(client.connectFailed(), 15000);
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/session-live/end")),
            15000);

        // Back on Home, Play is a fresh Play: the ended session is detached and never asked to
        // resume.
        client.dismissError();
        QCOMPARE(client.appState(), QStringLiteral("home"));
        QTRY_VERIFY_WITH_TIMEOUT(client.attachedSessionId().isEmpty(), 15000);

        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"session-live-2\"}"));
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 15000);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions")), 1);
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/session-live-2/pairing")),
            15000);

        // Sign-out forgets it either way: the next customer on this PC inherits no session.
        client.signOut();
        QVERIFY(client.attachedSessionId().isEmpty());
    }

    // --- A-LC / C-SAMEPLAY: the Play that answers PREVIOUS_SESSION_ENDING is repeated ----------------

    void aReplacedPlayRepeatsWithTheSameKeyUntilItGetsASession()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        // No jitter, so the repeats land on the schedule (V9: 1 s, then x1.6).
        client.setReconnectJitterProvider([]() { return 0.0; });
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));

        const QByteArray ending = playRefusalBody(
            QStringLiteral("Your previous session is still ending."), QStringLiteral("SH-7K2XQ1"),
            QStringLiteral("PREVIOUS_SESSION_ENDING"));
        m_fake->queuePlay(409, ending);
        m_fake->queuePlay(409, ending);
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-replaced\"}"));

        QStringList statuses;
        QObject::connect(&client, &SeatHubClient::homeStatusChanged,
                         [&]() { statuses.append(client.homeStatus()); });
        client.start();

        // The busy Play stays and says what is happening: no failure, no refusal, still Home.
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("previous_ending"), 15000);
        QCOMPARE(client.appState(), QStringLiteral("home"));
        QVERIFY(client.failure().isEmpty());
        // A second press while it waits is the same Play, not a new one.
        client.start();
        QCOMPARE(m_fake->playIdempotencyKeys().size(), 1);

        // Then the session arrives, on the third ask.
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 30000);
        QCOMPARE(client.attachedSessionId(), QStringLiteral("s-replaced"));
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions")), 3);
        const QList<QByteArray> keys = m_fake->playIdempotencyKeys();
        QCOMPARE(keys.size(), 3);
        QVERIFY(!keys.at(0).isEmpty());
        QCOMPARE(keys.at(1), keys.at(0));
        QCOMPARE(keys.at(2), keys.at(0));
        // The wait is one stretch of the busy state, then ready - never a refusal or an error.
        QVERIFY2(!statuses.contains(QStringLiteral("refused")), qPrintable(statuses.join(',')));
        QVERIFY2(!statuses.contains(QStringLiteral("busy")), qPrintable(statuses.join(',')));
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));
        QVERIFY(client.failure().isEmpty());
    }

    void aRepeatedPlayStopsAtTheFirstOtherAnswerAndTheNextPlayHasAFreshKey()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        client.setReconnectJitterProvider([]() { return 0.0; });

        m_fake->queuePlay(409, playRefusalBody(QStringLiteral("Your previous session is still ending."),
                                               QStringLiteral("SH-7K2XQ1"),
                                               QStringLiteral("PREVIOUS_SESSION_ENDING")));
        // `NO_HOST_AVAILABLE` keeps its own branch: the empty state, not an error and not a repeat.
        m_fake->answerPlay(409, playRefusalBody(QStringLiteral("None available."),
                                                QStringLiteral("SH-8K2XQ1"),
                                                QStringLiteral("NO_HOST_AVAILABLE")));
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("busy"), 30000);
        QCOMPARE(m_fake->playIdempotencyKeys().size(), 2);
        QCOMPARE(m_fake->playIdempotencyKeys().at(1), m_fake->playIdempotencyKeys().at(0));
        // Nothing repeats after an answer that is not the retryable one.
        QTest::qWait(2500);
        QCOMPARE(m_fake->playIdempotencyKeys().size(), 2);

        // The next press is a new Play with a new key.
        m_fake->answerPlay(402, playRefusalBody(QStringLiteral("Not enough credit."),
                                                QStringLiteral("SH-3K2XQ1")));
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("refused"), 15000);
        QCOMPARE(m_fake->playIdempotencyKeys().size(), 3);
        QVERIFY(m_fake->playIdempotencyKeys().at(2) != m_fake->playIdempotencyKeys().at(0));

        // `USER_HAS_NONTERMINAL_SESSION` is another answer too: it is shown, not repeated.
        m_fake->answerPlay(409, playRefusalBody(QStringLiteral("You already have a session."),
                                                QStringLiteral("SH-9K2XQ1"),
                                                QStringLiteral("USER_HAS_NONTERMINAL_SESSION")));
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->playIdempotencyKeys().size(), 4, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("refused"), 15000);
        QTest::qWait(1500);
        QCOMPARE(m_fake->playIdempotencyKeys().size(), 4);
    }

    void aSignOutEndsTheWaitingPlayRepeat()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        client.setReconnectJitterProvider([]() { return 0.0; });
        m_fake->answerPlay(409, playRefusalBody(QStringLiteral("Your previous session is still ending."),
                                                QStringLiteral("SH-7K2XQ1"),
                                                QStringLiteral("PREVIOUS_SESSION_ENDING")));
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("previous_ending"), 15000);
        QCOMPARE(m_fake->playIdempotencyKeys().size(), 1);

        client.signOut();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("signed_out"), 15000);
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));
        // The armed repeat finds nothing to repeat for.
        QTest::qWait(2500);
        QCOMPARE(m_fake->playIdempotencyKeys().size(), 1);
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));
    }

    // --- R6A: Profile and Settings over Connecting and Error ----------------------------------------

    void menuSettingsOverConnectingShowsAtOnceAndBackReturns()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        QCOMPARE(client.attachedSessionId(), QStringLiteral("s-stages"));

        // Settings from the menu on the Connecting view: shown at once, over it. The state and the
        // session underneath are exactly where they were.
        QSignalSpy settingsChanges(&client, &SeatHubClient::inSettingsChanged);
        client.openSettings();
        QVERIFY(client.inSettings());
        QCOMPARE(settingsChanges.count(), 1);
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
        QCOMPARE(client.attachedSessionId(), QStringLiteral("s-stages"));

        // Back returns to Connecting, not to Home.
        client.closeSettings();
        QVERIFY(!client.inSettings());
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
        QCOMPARE(client.attachedSessionId(), QStringLiteral("s-stages"));

        // Profile opens there too, replaces Settings (only one shows), and Back returns the same way.
        client.openProfile();
        QVERIFY(client.inProfile());
        QVERIFY(!client.inSettings());
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
        client.openSettings();
        QVERIFY(client.inSettings());
        QVERIFY(!client.inProfile());
        client.openProfile();
        QVERIFY(client.inProfile() && !client.inSettings());
        client.closeProfile();
        QVERIFY(!client.inProfile() && !client.inSettings());
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
        QCOMPARE(client.attachedSessionId(), QStringLiteral("s-stages"));
    }

    void menuSettingsOverTheErrorViewShowsAtOnceAndBackReturns()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("CANCELLED"));
        // No engine is attached, so pairing completing has nothing to start a stream with: the error view.
        emit client.pairing()->pairingCompleted(QStringLiteral("aa:bb:cc:dd:ee:ff"));
        QCOMPARE(client.appState(), QStringLiteral("error"));
        const QVariantMap failure = client.failure();
        QVERIFY(!failure.isEmpty());

        client.openSettings();
        QVERIFY(client.inSettings());
        QCOMPARE(client.appState(), QStringLiteral("error"));
        QCOMPARE(client.failure(), failure);
        client.closeSettings();
        QVERIFY(!client.inSettings());
        QCOMPARE(client.appState(), QStringLiteral("error"));
        QCOMPARE(client.failure(), failure);

        client.openProfile();
        QVERIFY(client.inProfile());
        QCOMPARE(client.appState(), QStringLiteral("error"));
        client.closeProfile();
        QVERIFY(!client.inProfile());
        QCOMPARE(client.appState(), QStringLiteral("error"));
        QCOMPARE(client.failure(), failure);

        // Try again leaves the menu's view behind with the error: it re-runs the step that failed.
        client.openSettings();
        client.retry();
        QVERIFY(!client.inSettings());
        QVERIFY(!client.inProfile());
    }

    void aMenuViewDoesNotSurviveTheStreamStartingOrASignOut()
    {
        auto* engine = new FakeEngineSession;
        {
            SeatHubClient client;
            client.session()->attachSession(engine);
            beginStagedSession(client);
            QVERIFY(!QTest::currentTestFailed());
            PairingController* pairing = client.pairing();
            QMetaObject::invokeMethod(
                pairing, [pairing]() { pairing->cancel(); }, Qt::BlockingQueuedConnection);

            client.openSettings();
            QVERIFY(client.inSettings());
            emit engine->connectionStarted();
            QCOMPARE(client.appState(), QStringLiteral("streaming"));
            // The stream hides this window; nothing of the menu's view is left to come back to.
            QVERIFY(!client.inSettings());
            QVERIFY(!client.inProfile());

            client.session()->attachSession(nullptr);
        }
        delete engine;
    }

    void aSessionTheServerReportsOverIsEndedAndPlayAsksForANewOne()
    {
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        // Keep the background pairing poll from resolving on its own (C2 would otherwise end this
        // session before it ever streams); the test drives the engine directly instead.
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("session-live"), QStringLiteral("COMPLETED"),
                             QStringLiteral("BALANCE_EXHAUSTED"));

        client.beginSession(QStringLiteral("session-live"));
        emit engine->connectionStarted();
        QCOMPARE(client.appState(), QStringLiteral("streaming"));
        QVERIFY2(!client.attachedSessionId().isEmpty(), "a session that streamed stays attached");

        // The control plane says it is over (the wallet ran out, an operator ended it). It arrives on
        // the session channel, on the network thread, and reaches the facade the way it does in
        // production: queued.
        SessionInfo info;
        info.id = QStringLiteral("session-live");
        info.state = QStringLiteral("COMPLETED");
        info.endReason = QStringLiteral("BALANCE_EXHAUSTED");
        SessionWebSocket* channel = client.sessionChannel();
        QMetaObject::invokeMethod(
            channel, [channel, info]() { emit channel->sessionStateReceived(info); },
            Qt::BlockingQueuedConnection);
        // The facade has handled the server's ending: it marked the session ended and said why.
        QTRY_VERIFY_WITH_TIMEOUT(!client.endReasonText().isEmpty(), 15000);

        // The engine acknowledges the interrupt the way it does in production: SDL finishes
        // tearing down and the lifecycle reports `readyForDeletion`, which is what actually
        // carries the customer back to Home.
        emit engine->readyForDeletion();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);

        // C-ENDING (screens.md §23): the End this session wrote is unconfirmed until the server
        // answers, so Home is not ready to Play over it - the outbox re-sends it and the teardown's
        // own terminal read confirms the session is over, at which point Home returns to ready.
        QTRY_VERIFY_WITH_TIMEOUT(!client.hasSavedEnd(), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ready"), 15000);

        // So Play is Play again, and pressing it asks the server for a new session.
        m_fake->answerPlay(402, playRefusalBody(QStringLiteral("Not enough credit."),
                                            QStringLiteral("SH-3K2XQ1")));
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("refused"), 15000);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions")), 1);

        client.session()->attachSession(nullptr);
        delete engine;
    }

    void aSessionThatEndsAndTearsDownIsDetached()
    {
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        client.controlPlane()->setBaseUrl(QStringLiteral("https://control.invalid"));
        client.controlPlane()->setAccessToken(QString::fromLatin1(kAccessToken));
        client.teardown()->setVerifyIntervalMs(1);
        QString tokenPath;
        QVERIFY(storeACredential(client, &tokenPath));

        armControlPlane(client);
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));

        client.beginSession(QStringLiteral("session-one"));
        emit engine->connectionStarted();
        QVERIFY(!client.attachedSessionId().isEmpty());

        QSignalSpy completed(client.teardown(), &TeardownController::teardownCompleted);
        emit engine->readyForDeletion();
        QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 15000);
        QTRY_VERIFY_WITH_TIMEOUT(client.attachedSessionId().isEmpty(), 15000);

        client.session()->attachSession(nullptr);
        delete engine;
    }

    // --- D-27: one trace id per Play --------------------------------------------------------

    void oneTraceIdPerPlayMintedAtSessionCreateAndClearedAtTeardown()
    {
        // Everything a Play does over its lifetime: the session create and its pairing polls all
        // carry the same trace id (only the span differs); teardown completing clears it, so a
        // request outside any Play carries none. (That a fresh Play mints a *different* trace id
        // is not re-proven end to end here - `randomTraceId()` draws fresh bits from
        // `QRandomGenerator::system()` on every call, and `tst_control_plane.cpp`'s
        // `traceparent_afterSetTraceId_carriesItOnEveryRequestWithAFreshSpan` already covers the
        // "no two draws are ever compared equal" shape of that same call. Reusing one
        // `FakeEngineSession` across a second full Play+teardown cycle - something no production
        // path or existing test in this file does; every real Play resolves a fresh engine
        // session through `handleHostResolved()` - fights this harness rather than this feature.)
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);

        // `reachHome` itself already made trace-id-less requests (the restore's `/api/me`,
        // `/api/wallet`); everything from here on is indexed relative to a snapshot taken right
        // before each Play, not from the start of the whole list, so an earlier request - or a
        // later Play's - is never mistaken for this one's.
        const int beforeFirstPlay = m_fake->requestPaths().size();
        // Keep the pairing poll from resolving on its own (C2 would otherwise end this session
        // before it ever streams); the test drives the engine's own `connectionStarted` directly.
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-trace-1\"}"));
        client.start();

        // Wait for at least one pairing poll of this session, so there is a second request of
        // this Play to compare the session-create's trace id against.
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-trace-1/pairing")) >= 1,
            15000);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions")), 1);
        emit engine->connectionStarted();
        QVERIFY2(!client.attachedSessionId().isEmpty(), "a session that streamed stays attached");

        // Every request of this Play carries the same trace id - the session create itself
        // first of all - and only the span differs (D-27, ADR-0060 item 10).
        {
            const QStringList paths = m_fake->requestPaths();
            const QList<QByteArray> traceparents = m_fake->traceparents();
            QVERIFY(paths.size() > beforeFirstPlay);
            QCOMPARE(paths.at(beforeFirstPlay), QStringLiteral("/api/sessions"));
            const QByteArray firstTraceparent = traceparents.at(beforeFirstPlay);
            QVERIFY2(firstTraceparent.startsWith("00-"),
                     "the session create itself must carry traceparent");
            const QByteArray tracePrefix = firstTraceparent.left(36); // "00-<32 lowercase hex>-"
            int matchingSpans = 0;
            for (int i = beforeFirstPlay; i < paths.size(); ++i) {
                QVERIFY2(traceparents.at(i).startsWith(tracePrefix),
                         "every request of one Play carries the same trace id");
                if (traceparents.at(i) == firstTraceparent) {
                    ++matchingSpans;
                }
            }
            QVERIFY2(matchingSpans < paths.size() - beforeFirstPlay,
                     "the span differs between two requests of the same Play");
        }
        const QByteArray firstTracePrefix = m_fake->traceparents().at(beforeFirstPlay).left(36);

        QSignalSpy completed(client.teardown(), &TeardownController::teardownCompleted);
        emit engine->readyForDeletion();
        QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 15000);
        QTRY_VERIFY_WITH_TIMEOUT(client.attachedSessionId().isEmpty(), 15000);

        // A request outside any Play, once teardown has completed, carries no traceparent - the
        // id this Play used is gone (`handleTeardownCompleted`).
        const int beforeReload = m_fake->requestPaths().size();
        m_fake->answerMe(200, accountBody());
        client.reloadAccount();
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->requestPaths().size() > beforeReload, 15000);
        QCOMPARE(m_fake->requestPaths().at(beforeReload), QStringLiteral("/api/me"));
        QVERIFY2(m_fake->traceparents().at(beforeReload).isEmpty(),
                 "a request after teardown, outside any Play, carries no traceparent");
        QVERIFY2(!firstTracePrefix.isEmpty(), "sanity: the first Play's own trace id was captured");

        client.session()->attachSession(nullptr);
        delete engine;
    }

    void twoRefusedPlaysMintTwoDifferentTraceIds()
    {
        // A refused Play never leaves Home (`applyPlayFailure`), so this needs neither an
        // engine nor a session - just two `client.start()` calls back to back, the same pattern
        // `aRefusalFromTheServerIsShownOnHomeInItsOwnWordsAndAnythingElseIsAnError` already uses.
        SeatHubClient client;
        reachHome(client, 0);
        QVERIFY(!QTest::currentTestFailed());

        m_fake->answerPlay(402, playRefusalBody(QStringLiteral("Not enough credit."),
                                                 QStringLiteral("SH-3K2XQ1")));
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("refused"), 15000);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions")), 1);
        const QByteArray firstTraceparent = m_fake->traceparents().last();
        QVERIFY2(firstTraceparent.startsWith("00-"), "even a refused Play's request carries a trace id");

        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->requestPaths().count(QStringLiteral("/api/sessions")), 2, 15000);
        const QByteArray secondTraceparent = m_fake->traceparents().last();
        QVERIFY2(!secondTraceparent.isEmpty(), "the second Play carries a trace id too");
        QVERIFY2(secondTraceparent.left(36) != firstTraceparent.left(36),
                 "each Play mints its own trace id, refused or not");
    }

    void aBalanceRefusalEmitsExactlyOneAllocateStep()
    {
        SeatHubClient client;
        reachHome(client, 0);
        QVERIFY(!QTest::currentTestFailed());

        QTemporaryDir spoolDir;
        QVERIFY(spoolDir.isValid());
        QMutex captureMutex;
        QList<ShippedLine> captured;
        LogShipper::instance().setSpoolDirectoryForTests(spoolDir.path());
        LogShipper::instance().start([&captureMutex, &captured](const ShippedLine& line) {
            QMutexLocker lock(&captureMutex);
            captured.append(line);
            return true;
        });
        LogShipper::instance().setCanShip(true);
        StopShipperOnScopeExit stopGuard;
        const auto playStepCount = [&captureMutex, &captured]() {
            QMutexLocker lock(&captureMutex);
            return static_cast<int>(std::count_if(captured.cbegin(), captured.cend(),
                [](const ShippedLine& line) { return line.body == QLatin1String("play.step"); }));
        };

        m_fake->answerPlay(402, playRefusalBody(QStringLiteral("Not enough credit."),
                                                QStringLiteral("SH-3K2XQ1")));
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("refused"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(playStepCount(), 1, 15000);

        LogShipper::instance().stop();
        QMutexLocker lock(&captureMutex);
        const auto record = std::find_if(captured.cbegin(), captured.cend(),
            [](const ShippedLine& line) { return line.body == QLatin1String("play.step"); });
        QVERIFY(record != captured.cend());
        QCOMPARE(record->attrs.value(QStringLiteral("step")).toString(), QStringLiteral("allocate"));
        QCOMPARE(record->attrs.value(QStringLiteral("outcome")).toString(), QStringLiteral("failed"));
        QCOMPARE(record->attrs.value(QStringLiteral("failure_class")).toString(),
                 QStringLiteral("refused_balance"));
    }

    // --- WR-01: every Play-end path clears the trace id (06.3-REVIEW-fork.md) ---------------------

    void aRefusedPlayLeavesNoTraceIdOnALaterNonPlayRequest()
    {
        SeatHubClient client;
        reachHome(client, 0);
        QVERIFY(!QTest::currentTestFailed());

        m_fake->answerPlay(402, playRefusalBody(QStringLiteral("Not enough credit."),
                                                 QStringLiteral("SH-3K2XQ1")));
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("refused"), 15000);

        const int beforeReload = m_fake->requestPaths().size();
        m_fake->answerMe(200, accountBody());
        client.reloadAccount();
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->requestPaths().size() > beforeReload, 15000);
        QCOMPARE(m_fake->requestPaths().at(beforeReload), QStringLiteral("/api/me"));
        QVERIFY2(m_fake->traceparents().at(beforeReload).isEmpty(),
                 "a refused Play must not leak its trace id onto a later, unrelated request");
    }

    // WR-01 and WR-02 together: `handlePairingFailed()` calls `reportFailure()`/`stop()` (which
    // self-marshal onto the network thread, since this handler runs on the facade thread) and
    // then clears the trace id - a plain, synchronous clear there would very likely beat the
    // still-queued failure report to the wire (the same "queue, then clear" race CR-02 closed for
    // the quality POST, on a different call site). This proves both halves at once: the failure
    // report itself still carries the Play's id, liveness genuinely stops, and a later request
    // carries none.
    void aPairingFailureStopsLivenessAndClearsTheTraceIdWithoutLosingItsOwnFailureReport()
    {
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        // The default answerPairing (no rig assigned) fails pairing at once.

        const int beforePlay = m_fake->requestPaths().size();
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"aaaaaaaa-1111-1111-1111-111111111111\"}"));
        client.start();
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().count(QStringLiteral("/api/sessions/aaaaaaaa-1111-1111-1111-111111111111/pairing")) >= 1,
            15000);
        QTRY_VERIFY_WITH_TIMEOUT(!client.liveness()->isRunning(), 15000); // WR-02

        const QByteArray sessionCreateTrace = m_fake->traceparents().at(beforePlay).left(36);
        QVERIFY2(!sessionCreateTrace.isEmpty(), "sanity: the session create minted a trace id");

        int livenessIndex = -1;
        {
            const QStringList paths = m_fake->requestPaths();
            for (int i = beforePlay; i < paths.size(); ++i) {
                if (paths.at(i).endsWith(QStringLiteral("/liveness"))) {
                    livenessIndex = i;
                }
            }
        }
        QVERIFY2(livenessIndex >= 0, "the pairing-failure liveness report must have been sent");
        QVERIFY2(m_fake->traceparents().at(livenessIndex).startsWith(sessionCreateTrace),
                 "the failed liveness report must still carry this Play's own trace id");

        // WR-02: liveness has genuinely stopped - no further /liveness requests arrive.
        const int livenessCountAfterFailure = m_fake->countOfPathEndingWith(QStringLiteral("/liveness"));
        QTest::qWait(300);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/liveness")), livenessCountAfterFailure);

        // WR-01: the id is cleared - a later, unrelated request carries none.
        const int beforeReload = m_fake->requestPaths().size();
        m_fake->answerMe(200, accountBody());
        client.reloadAccount();
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->requestPaths().size() > beforeReload, 15000);
        QVERIFY2(m_fake->traceparents().at(beforeReload).isEmpty(),
                 "a pairing failure must not leak its trace id onto a later request");

        client.session()->attachSession(nullptr);
        delete engine;
    }

    void aTeardownFailureClearsTheTraceIdToo()
    {
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);

        QTemporaryDir spoolDir;
        QVERIFY(spoolDir.isValid());
        QMutex captureMutex;
        QList<ShippedLine> captured;
        LogShipper::instance().setSpoolDirectoryForTests(spoolDir.path());
        LogShipper::instance().start([&captureMutex, &captured](const ShippedLine& line) {
            QMutexLocker lock(&captureMutex);
            captured.append(line);
            return true;
        });
        LogShipper::instance().setCanShip(true);
        StopShipperOnScopeExit stopGuard;

        // `beginSession()` skips `beginPlayRequest()` (the teardown tests' own established
        // pattern), so it mints no trace id of its own - set one directly, standing in for the
        // Play that would have minted it in production.
        client.controlPlane()->setTraceId(QStringLiteral("fedcbafedcbafedcbafedcbafedcbafe"));
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        client.beginSession(QStringLiteral("aaaaaaaa-2222-2222-2222-222222222222"));
        emit engine->connectionStarted();
        QVERIFY2(!client.attachedSessionId().isEmpty(), "a session that streamed stays attached");

        m_fake->answerEnd(401);
        QSignalSpy failed(client.teardown(), &TeardownController::teardownFailed);
        emit engine->readyForDeletion();
        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 15000);
        const auto teardownDiagnosticCount = [&captureMutex, &captured]() {
            QMutexLocker lock(&captureMutex);
            return std::count_if(captured.cbegin(), captured.cend(),
                [](const ShippedLine& line) {
                    return line.body == QLatin1String("play.step")
                        && line.attrs.value(QStringLiteral("step")).toString()
                            == QLatin1String("teardown");
                });
        };
        QTRY_COMPARE_WITH_TIMEOUT(teardownDiagnosticCount(), 1, 15000);
        LogShipper::instance().stop();
        QMutexLocker captureLock(&captureMutex);
        const auto teardownRecord = std::find_if(captured.cbegin(), captured.cend(),
            [](const ShippedLine& line) {
                return line.body == QLatin1String("play.step")
                    && line.attrs.value(QStringLiteral("step")).toString()
                        == QLatin1String("teardown");
            });
        QVERIFY(teardownRecord != captured.cend());
        QCOMPARE(teardownRecord->attrs.value(QStringLiteral("failure_class")).toString(),
                 QStringLiteral("failed_auth"));
        QCOMPARE(std::count_if(captured.cbegin(), captured.cend(),
            [](const ShippedLine& line) {
                return line.body == QLatin1String("play.step")
                    && line.attrs.value(QStringLiteral("step")).toString()
                        == QLatin1String("teardown");
            }), 1);
        captureLock.unlock();

        const int beforeReload = m_fake->requestPaths().size();
        m_fake->answerMe(200, accountBody());
        client.reloadAccount();
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->requestPaths().size() > beforeReload, 15000);
        QVERIFY2(m_fake->traceparents().at(beforeReload).isEmpty(),
                 "a failed teardown must not leak its trace id onto a later request");

        client.session()->attachSession(nullptr);
        delete engine;
    }

    void signOutClearsTheTraceIdToo()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        m_fake->answerPlay(402, playRefusalBody(QStringLiteral("Not enough credit."),
                                                 QStringLiteral("SH-3K2XQ1")));
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("refused"), 15000);

        // The refused Play itself already clears its own id (the test above); set a fresh one
        // directly so this test is not just re-proving that one.
        client.controlPlane()->setTraceId(QStringLiteral("abcdefabcdefabcdefabcdefabcdefab"));

        client.signOut();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("signed_out"), 15000);

        m_fake->answerLogin(200, QByteArrayLiteral("{\"access_token\":\"sb_at_after_signout\"}"));
        client.signInWithPassword(QStringLiteral("lina@example.com"), QStringLiteral("a password"));
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/auth/login")), 15000);
        QVERIFY2(m_fake->traceparents().last().isEmpty(),
                 "signing out must not leave a Play's trace id on the next sign-in's own requests");
    }

    // --- CR-02: a quality report is never lost to teardown or a sign-out (06.3-REVIEW-fork.md) ----

    void aTeardownPostFailureStoresThePendingQualityReportUnderItsOwnSessionAndAccount()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));

        client.beginSession(QStringLiteral("aaaaaaaa-3333-3333-3333-333333333333"));
        emit engine->connectionStarted();
        QVERIFY2(!client.attachedSessionId().isEmpty(), "a session that streamed stays attached");

        emitStatsBlock(42.0);

        // The exact CR-02 scenario: a dropped connection at stream end.
        m_fake->answerEnd(0);
        QSignalSpy failed(client.teardown(), &TeardownController::teardownFailed);
        emit engine->readyForDeletion();
        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 15000);

        const QString outboxPath =
            QDir(m_dir->path()).filePath(QStringLiteral("quality-outbox/aaaaaaaa-3333-3333-3333-333333333333.json"));
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(outboxPath), 15000);

        QFile file(outboxPath);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject envelope = QJsonDocument::fromJson(file.readAll()).object();
        QCOMPARE(envelope.value(QStringLiteral("account_id")).toString(),
                 QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e"));
        QCOMPARE(envelope.value(QStringLiteral("report")).toObject()
                     .value(QStringLiteral("rendered_fps")).toDouble(),
                 42.0);
        // Never attempted a second POST for a connection that just failed to reach the control
        // plane once already.
        QVERIFY2(!m_fake->requestPaths().contains(QStringLiteral("/api/sessions/aaaaaaaa-3333-3333-3333-333333333333/quality")),
                 "handleTeardownFailed() must store straight to the outbox, not post again");

        client.session()->attachSession(nullptr);
        delete engine;
    }

    void signOutWithAPendingQualityReportStoresItUnderTheSigningOutAccount()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));

        client.beginSession(QStringLiteral("aaaaaaaa-4444-4444-4444-444444444444"));
        emit engine->connectionStarted();
        QVERIFY2(!client.attachedSessionId().isEmpty(), "a session that streamed stays attached");

        emitStatsBlock(55.0);

        // Signed out before teardown ever ran (before the engine's own readyForDeletion arrived) -
        // the report is still only held in memory at this point.
        client.signOut();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("signed_out"), 15000);

        const QString outboxPath =
            QDir(m_dir->path()).filePath(QStringLiteral("quality-outbox/aaaaaaaa-4444-4444-4444-444444444444.json"));
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(outboxPath), 15000);
        QFile file(outboxPath);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject envelope = QJsonDocument::fromJson(file.readAll()).object();
        QCOMPARE(envelope.value(QStringLiteral("account_id")).toString(),
                 QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e"));

        client.session()->attachSession(nullptr);
        delete engine;
    }

    // --- CR-03: a drain in flight is never sent under a different account's token -----------------

    void aSignOutMidDrainNeverSendsTheRemainingFileUnderTheNextAccountsToken()
    {
        SeatHubClient client;
        isolateStore(client);
        client.controlPlane()->setBaseUrl(QStringLiteral("https://control.invalid"));
        armControlPlane(client);

        const QString accountA = QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e"); // accountBody()
        const QString accountB = QStringLiteral("77777777-7777-7777-7777-777777777777");
        const QString sessionA1 = QStringLiteral("11111111-1111-1111-1111-111111111111");
        const QString sessionA2 = QStringLiteral("22222222-2222-2222-2222-222222222222");
        const QString sessionB1 = QStringLiteral("33333333-3333-3333-3333-333333333333");

        QDir(m_dir->path()).mkpath(QStringLiteral("quality-outbox"));
        auto writeOutboxFile = [&](const QString& sessionId, const QString& accountId) {
            QJsonObject envelope;
            envelope.insert(QStringLiteral("account_id"), accountId);
            QJsonObject report;
            report.insert(QStringLiteral("rendered_fps"), 30.0);
            envelope.insert(QStringLiteral("report"), report);
            QFile file(QDir(m_dir->path())
                           .filePath(QStringLiteral("quality-outbox/%1.json").arg(sessionId)));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(QJsonDocument(envelope).toJson(QJsonDocument::Compact));
        };
        writeOutboxFile(sessionA1, accountA);
        writeOutboxFile(sessionA2, accountA);
        writeOutboxFile(sessionB1, accountB);

        // Held open long enough to sign out and sign back in as a different account while the
        // first file's own send is still in flight.
        m_fake->answerQuality(200);
        m_fake->delayQuality(2000);

        m_fake->answerMe(200, accountBody());
        m_fake->answerWallet(200, walletBody(90));
        QVERIFY(client.credentialStore()->storeToken(TokenStore::accessTokenName(),
                                                      QString::fromLatin1(kAccessToken)));
        client.restoreSession();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);

        // The first file's send is in flight (held open by delayQuality); the second must not have
        // been attempted yet.
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(
                QStringLiteral("/api/sessions/%1/quality").arg(sessionA1)),
            15000);
        QVERIFY2(!m_fake->requestPaths().contains(
                     QStringLiteral("/api/sessions/%1/quality").arg(sessionA2)),
                 "the second file must not be sent while the first is still in flight");

        client.signOut();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("signed_out"), 15000);

        // Sign in as B while A's held-open reply is still pending.
        QByteArray bAccountBody = QByteArrayLiteral(
            "{\"id\":\"77777777-7777-7777-7777-777777777777\",\"display_name\":\"Omar\","
            "\"username\":\"omar\",\"email\":\"omar@example.com\",\"phone_e164\":\"+962790000001\","
            "\"role\":\"customer\",\"signup_stage\":\"complete\",\"email_verified\":true,"
            "\"phone_verified\":true,\"created_at\":\"2026-09-01T00:00:00Z\"}");
        m_fake->answerMe(200, bAccountBody);
        m_fake->answerWallet(200, walletBody(45));
        m_fake->answerLogin(200, QByteArrayLiteral("{\"access_token\":\"sb_at_for_b\"}"));
        client.signInWithPassword(QStringLiteral("omar@example.com"), QStringLiteral("irrelevant"));
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);

        // B's own queued report is sent during B's sign-in.
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(
                QStringLiteral("/api/sessions/%1/quality").arg(sessionB1)),
            15000);
        QCOMPARE(m_fake->authorizationFor(QStringLiteral("/api/sessions/%1/quality").arg(sessionB1)),
                 QByteArrayLiteral("Bearer sb_at_for_b"));

        // A's held-open reply finally lands; give the event loop time to process it.
        QTest::qWait(2200);

        // CR-03's own guarantee: A's second (never-yet-attempted) file was never POSTed at all
        // once a different account had signed in - neither under A's stale token (the drain that
        // queued it aborted, via the epoch check, without ever calling postFn for it) nor under
        // B's (IN-05's own, separately-decided design deletes a foreign-tagged file locally,
        // before it ever reaches postFn, the moment B's own drain scans across it - see the WARN
        // line this produces). Either way, no HTTP request for this session ever went out under
        // the wrong account's credential, which is what T-06.3-51 asks for.
        QVERIFY2(!m_fake->requestPaths().contains(
                     QStringLiteral("/api/sessions/%1/quality").arg(sessionA2)),
                 "A's remaining file must never be sent once a different account has signed in");
        // Likewise A's first (in-flight) file: its own reply, once it lands, is treated as
        // Outcome::Aborted by the stale generation check rather than acted on - it must not have
        // been re-sent a second time under B's token either.
        QCOMPARE(m_fake->requestPaths().count(
                     QStringLiteral("/api/sessions/%1/quality").arg(sessionA1)),
                 1);
    }

    // --- CR-03 (r4): a drain in flight never reconciles under the next account's token -----------

    void anOldAccountsDetachedEndSurvivesASignInAsAnother()
    {
        // CR-03: the 404 reconcile read is launched under whatever credential is current at launch.
        // A record sent while A was signed in must not be proved gone - and deleted - after B signs
        // in. A's file keeps its exact bytes; no read goes out for it.
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        const QString accountA = QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e");
        const QString outboxDir = QDir(m_dir->path()).filePath(QStringLiteral("end-outbox"));
        const QString outboxFile = QDir(outboxDir).filePath(QStringLiteral("s-old.json"));
        QVERIFY(QDir().mkpath(outboxDir));
        const QByteArray record = QJsonDocument(QJsonObject{
            { QStringLiteral("account_id"), accountA },
            { QStringLiteral("session_id"), QStringLiteral("s-old") },
            { QStringLiteral("failed"), false },
        }).toJson(QJsonDocument::Compact);
        {
            QFile file(outboxFile);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write(record);
        }

        // A's drain sends the record; its End answer is held on the wire until B is signed in.
        m_fake->answerEnd(404);
        m_fake->holdEndOccurrence(m_fake->endRequestCount() + 1);
        QMetaObject::invokeMethod(&client, "onNetworkBack");
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->heldEndCount(), 1, 15000);

        client.signOut();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("signed_out"), 15000);

        const QByteArray bAccountBody = QByteArrayLiteral(
            "{\"id\":\"77777777-7777-7777-7777-777777777777\",\"display_name\":\"Omar\","
            "\"username\":\"omar\",\"email\":\"omar@example.com\",\"phone_e164\":\"+962790000001\","
            "\"role\":\"customer\",\"signup_stage\":\"complete\",\"email_verified\":true,"
            "\"phone_verified\":true,\"created_at\":\"2026-09-01T00:00:00Z\"}");
        m_fake->answerMe(200, bAccountBody);
        m_fake->answerWallet(200, walletBody(45));
        m_fake->answerLogin(200, QByteArrayLiteral("{\"access_token\":\"sb_at_for_b\"}"));
        client.signInWithPassword(QStringLiteral("omar@example.com"), QStringLiteral("irrelevant"));
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);

        // The 404 answer now lands and asks for the owned read. The read may stay unlaunched (the
        // fence) or be held (the pre-fix path); either way nothing may prove A's record gone.
        m_fake->answerSessionReadStatus(404);
        m_fake->answerSessionBody(canonicalErrorBody(404, QStringLiteral("SH-0000A1")));
        m_fake->holdNextSessionGet();
        m_fake->releaseHeldEndAt(0);
        QElapsedTimer window;
        window.start();
        while (m_fake->heldSessionGetCount() == 0 && window.elapsed() < 1500) {
            QTest::qWait(25);
        }
        if (m_fake->heldSessionGetCount() > 0) {
            m_fake->releaseHeldSessionGetAt(0);
        }
        QTest::qWait(300);

        QFile kept(outboxFile);
        QVERIFY2(kept.exists(), "another account's sign-in must never delete A's End");
        QVERIFY(kept.open(QIODevice::ReadOnly));
        QCOMPARE(kept.readAll(), record);
        QVERIFY2(client.homeStatus() != QStringLiteral("ending"),
                 "A's ending state is not B's");
    }

    // --- B2 (r1/r4): an owned read that proves the session gone ends the attached attempt --------

    void aProvenAbsentEndAfterTryAgainStartsTheFreshPlayOnce()
    {
        // B2: a 404 answer is reconciled by the authenticated owned read. When that read proves the
        // session missing, the attached attempt must end exactly as the controller's own accepted
        // completion does: detach, release Try again's wait, and start its one fresh Play.
        const QString session = QStringLiteral("s-stages");
        const QString path = QStringLiteral("/api/sessions/s-stages");
        const QString endPath = path + QStringLiteral("/end-before-stream");
        const QString playsPath = QStringLiteral("/api/sessions");
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        m_fake->answerSession(session, QStringLiteral("ACTIVE"));
        client.teardown()->setVerifyIntervalMs(1);
        client.teardown()->setTeardownGraceMs(1);
        client.beginSession(session);
        emit engine->displayLaunchError(QStringLiteral("boom"));
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("error"), 15000);
        client.dismissError();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.attachedSessionId(), session, 15000);

        // The launch-error End is durable and unresolved. Try again waits for it; the next sends
        // answer READY (still the server's unchanged session), then 404 (owned read).
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-fresh\"}"));
        m_fake->queueEnd(200, QByteArrayLiteral("{\"id\":\"s-stages\",\"state\":\"READY\"}"));
        m_fake->queueEnd(404);
        m_fake->answerSessionReadStatus(404);
        m_fake->answerSessionBody(canonicalErrorBody(404, QStringLiteral("SH-0000A1")));
        m_fake->holdNextSessionGet();

        const int playsBefore = m_fake->countOfPathEndingWith(playsPath);
        client.retry();
        QVERIFY(client.retryBusy());
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->heldSessionGetCount(), 1, 15000);
        QCOMPARE(m_fake->countOfPathEndingWith(playsPath), playsBefore);
        QVERIFY(client.retryBusy());

        m_fake->releaseHeldSessionGetAt(0);
        QTRY_VERIFY_WITH_TIMEOUT(!client.retryBusy(), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(playsPath), playsBefore + 1, 15000);
        QVERIFY(!client.hasSavedEnd());

        // A send already on the wire when the read resolves may still land. Count only sends that
        // start after the outbox is quiet: the resolution must leave no retry loop behind.
        int endsSettled = m_fake->countOfPathEndingWith(endPath);
        QElapsedTimer settle;
        settle.start();
        while (settle.elapsed() < 5000) {
            QTest::qWait(150);
            const int now = m_fake->countOfPathEndingWith(endPath);
            if (now == endsSettled) {
                break;
            }
            endsSettled = now;
        }
        QTest::qWait(700);
        QCOMPARE(m_fake->countOfPathEndingWith(endPath), endsSettled);
        endStreaming(client, engine);
    }

    // --- r3 B3 (CR-06): a dispatch notice from another send never stops the live engine ----------

    void aDispatchFromAnotherSendNeverStopsTheLiveEngine()
    {
        // CR-06: the dispatch notice identifies the send that produced it. A notice with no token
        // (a synthetic or stale one) must not stop the live engine; the real send stops it once,
        // after its POST is on the wire.
        const QString endPath = QStringLiteral("/api/sessions/s-live/end");
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 10, 10);
        QVERIFY(!QTest::currentTestFailed());
        m_fake->answerEnd(200, QByteArrayLiteral("{\"status\":true}"), 300000);

        int postsAtStop = -1;
        engine->atStop = [&] { postsAtStop = m_fake->countOfPathEndingWith(endPath); };

        const int stopsBefore = engine->stops.load();
        emit engine->endChoiceAnswered(EndChoiceAnswer{false, -1, true});
        // No event loop runs between the answer and this notice: the real dispatch cannot have
        // arrived, so any stop here is the notice's own.
        emit client.teardown()->endDispatched(QStringLiteral("s-live"));
        QCOMPARE(engine->stops.load(), stopsBefore);

        QTRY_COMPARE_WITH_TIMEOUT(engine->stops.load(), stopsBefore + 1, 15000);
        QCOMPARE(postsAtStop, 1);
        m_fake->releaseHeldEnd();
        QTest::qWait(200);
        endStreaming(client, engine);
    }

    // --- WR-06: a fresh sign-in's own first session is never dropped for lack of an account id ----

    void aFreshSignInsFirstSessionQualityReportIsStoredUnderTheRealAccountId()
    {
        SeatHubClient client;
        isolateStore(client);
        client.controlPlane()->setBaseUrl(QStringLiteral("https://control.invalid"));
        armControlPlane(client);
        m_fake->answerMe(200, accountBody());
        m_fake->answerWallet(200, walletBody(90));

        // A fresh sign-in, first time - the outbox is empty, so the pre-WR-06 code never even
        // asked for the account id.
        m_fake->answerLogin(200, QByteArrayLiteral("{\"access_token\":\"sb_at_for_first\"}"));
        client.signInWithPassword(QStringLiteral("+962790000000"), QStringLiteral("a password"),
                                  QStringLiteral("JO"));
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->requestPaths().contains(QStringLiteral("/api/me")), 15000);

        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        client.beginSession(QStringLiteral("aaaaaaaa-5555-5555-5555-555555555555"));
        emit engine->connectionStarted();
        QVERIFY2(!client.attachedSessionId().isEmpty(), "a session that streamed stays attached");

        emitStatsBlock(48.0);
        m_fake->answerQuality(503); // Retryable - kept, never dropped
        QSignalSpy completed(client.teardown(), &TeardownController::teardownCompleted);
        emit engine->readyForDeletion();
        QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 15000);

        const QString outboxPath =
            QDir(m_dir->path()).filePath(QStringLiteral("quality-outbox/aaaaaaaa-5555-5555-5555-555555555555.json"));
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(outboxPath), 15000);
        QFile file(outboxPath);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject envelope = QJsonDocument::fromJson(file.readAll()).object();
        QCOMPARE(envelope.value(QStringLiteral("account_id")).toString(),
                 QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e"));

        client.session()->attachSession(nullptr);
        delete engine;
    }

    // --- CR-04 (code review 06.3-REVIEW-fork.md, second review pass): a late reply to an
    // untagged report is never re-tagged under whichever epoch happens to be current when it
    // lands -----------------------------------------------------------------------------------

    // The WR-06 fix's own regression: A's `/api/me` fails at sign-in (`m_accountId` stays empty
    // for A's whole session, WR-06's own held-not-dropped path), A's `/quality` POST stalls past
    // both a sign-out AND a different account's sign-in, and only THEN lands. Before this fix the
    // stalled reply's handler read `m_authEpoch` at REPLY time (whatever is current then, B's),
    // not at the moment the report was actually posted (A's own, already gone) - so a later
    // `reloadAccount()` tagged and sent A's report as B's, under B's bearer token, reaching the
    // same threat (T-06.3-51) CR-03 already closed for the outbox's own drain, by a different
    // path. RED on the pre-fix code: this test's own `2>1` occurrence count and outbox-existence
    // assertions below both fail on `2cf61ab4` (a second POST for A's session, under B's token,
    // and an outbox file for A's session tagged `account_id: B`) and pass once the epoch is
    // captured at post time instead.
    void aLateReplyToAnUntaggedReportIsDroppedNeverReTaggedUnderALaterAccount()
    {
        SeatHubClient client;
        isolateStore(client);
        client.controlPlane()->setBaseUrl(QStringLiteral("https://control.invalid"));
        armControlPlane(client);

        const QString sessionA = QStringLiteral("aaaaaaaa-7777-7777-7777-777777777777");
        const QString qualityPathA =
            QStringLiteral("/api/sessions/%1/quality").arg(sessionA);

        // A signs in fresh; `/api/me` (the `fetchMe` `adoptSignIn()` always runs, WR-06) fails,
        // so `m_accountId` stays empty for the whole of A's session - CR-04's own precondition
        // (the finding's own "Failed /api/me at sign-in" case).
        m_fake->answerMe(503, QByteArray());
        m_fake->answerWallet(200, walletBody(90));
        m_fake->answerLogin(200, QByteArrayLiteral("{\"access_token\":\"sb_at_for_a\"}"));
        client.signInWithPassword(QStringLiteral("+962790000002"), QStringLiteral("a password"),
                                  QStringLiteral("JO"));
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->requestPaths().contains(QStringLiteral("/api/me")), 15000);

        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        client.beginSession(sessionA);
        emit engine->connectionStarted();
        QVERIFY2(!client.attachedSessionId().isEmpty(), "a session that streamed stays attached");

        emitStatsBlock(48.0);

        // The reply stays in flight (delayed) well past the sign-out and the next sign-in below -
        // exactly the window CR-04's own finding names ("the time A's `/quality` request stays in
        // flight ... a stalled POST can outlast a sign-out and a sign-in").
        m_fake->answerQuality(503); // Retryable once it finally answers
        m_fake->delayQuality(2500);
        QSignalSpy completed(client.teardown(), &TeardownController::teardownCompleted);
        emit engine->readyForDeletion();
        QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 15000);

        // The POST itself already went out, under A's own token, before any of what follows.
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->requestPaths().contains(qualityPathA), 15000);
        QCOMPARE(m_fake->requestPaths().count(qualityPathA), 1);

        client.signOut();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("signed_out"), 15000);

        // B signs in - a distinct, distinguishable bearer token (unlike OTP verify, which always
        // answers the same fixed token - see `FakeControlPlane::createRequest()`), the same way
        // `aSignOutMidDrainNeverSendsTheRemainingFileUnderTheNextAccountsToken` (CR-03) does.
        QByteArray bAccountBody = QByteArrayLiteral(
            "{\"id\":\"77777777-7777-7777-7777-777777777777\",\"display_name\":\"Omar\","
            "\"username\":\"omar\",\"email\":\"omar@example.com\",\"phone_e164\":\"+962790000001\","
            "\"role\":\"customer\",\"signup_stage\":\"complete\",\"email_verified\":true,"
            "\"phone_verified\":true,\"created_at\":\"2026-09-01T00:00:00Z\"}");
        m_fake->answerMe(200, bAccountBody);
        m_fake->answerWallet(200, walletBody(45));
        m_fake->answerLogin(200, QByteArrayLiteral("{\"access_token\":\"sb_at_for_b\"}"));
        client.signInWithPassword(QStringLiteral("omar@example.com"), QStringLiteral("irrelevant"));
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->requestPaths().count(QStringLiteral("/api/me")) >= 2, 15000);
        // B's own `fetchMe` reply is undelayed; give its callback a moment to fill `m_accountId`
        // before A's own delayed reply (below) lands.
        QTest::qWait(200);

        // A's held-open reply finally lands, well after both the sign-out and B's own sign-in.
        QTest::qWait(2700);

        // The trigger the finding's own fix steps name: a later account read that flushes
        // whatever is still held in `m_untaggedQualityReports`.
        client.reloadAccount();
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->requestPaths().count(QStringLiteral("/api/me")) >= 3, 15000);
        // Give `setAccount()`'s own `flushUntaggedQualityReports()`/`drainQualityOutbox()` call a
        // moment to run (or, pre-fix, to write and send the mis-tagged file).
        QTest::qWait(300);

        // CR-04's own guarantee: A's report is dropped once the epoch that posted it is no
        // longer current - never re-tagged and sent as B's. Exactly one attempt for A's session
        // ever happened (the original, under A's own token); no second one, under B's, followed
        // the reload.
        QCOMPARE(m_fake->requestPaths().count(qualityPathA), 1);
        QVERIFY2(m_fake->authorizationFor(qualityPathA) != QByteArrayLiteral("Bearer sb_at_for_b"),
                 "A's session must never be sent under B's bearer token");

        const QString outboxPathA =
            QDir(m_dir->path()).filePath(QStringLiteral("quality-outbox/%1.json").arg(sessionA));
        QVERIFY2(!QFile::exists(outboxPathA),
                 "a dropped, never-re-tagged report must not be written to the outbox under a "
                 "later account either");

        client.session()->attachSession(nullptr);
        delete engine;
    }

    // --- WR-04: a decoder recreation mid-session aggregates, rather than overwrites ----------------

    void aDecoderRecreationMidSessionAggregatesBothSegmentsRatherThanReportingOnlyTheLast()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        client.beginSession(QStringLiteral("aaaaaaaa-6666-6666-6666-666666666666"));

        // The moment the stream truly begins - starts the aggregator's clock, and (C1/C5) is what
        // makes this session live.
        emit client.session()->connectionStarted();
        QVERIFY2(!client.attachedSessionId().isEmpty(), "a session that streamed stays attached");

        QThread::msleep(50);
        emitStatsBlock(30.0); // segment 1 (a decoder that ran ~50 ms)
        QThread::msleep(150);
        emitStatsBlock(60.0); // segment 2, after a fullscreen toggle recreated the decoder

        QSignalSpy completed(client.teardown(), &TeardownController::teardownCompleted);
        emit engine->readyForDeletion();
        QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 15000);

        // The quality report is its own request and may reach the fake after the teardown completes,
        // so wait for a body that carries the measurement before reading it: read too early, the
        // frame rate parses as 0 under load.
        const QString qualityPath =
            QStringLiteral("/api/sessions/aaaaaaaa-6666-6666-6666-666666666666/quality");
        QTRY_VERIFY_WITH_TIMEOUT(
            QJsonDocument::fromJson(m_fake->bodyFor(qualityPath)).object().contains(
                QStringLiteral("rendered_fps")),
            15000);
        const QByteArray body = m_fake->bodyFor(qualityPath);
        const double renderedFps =
            QJsonDocument::fromJson(body).object().value(QStringLiteral("rendered_fps")).toDouble();
        QVERIFY2(renderedFps > 30.0 && renderedFps < 60.0,
                 qPrintable(QStringLiteral(
                                "rendered_fps was %1, expected strictly between 30 and 60 - "
                                "today's code posts exactly the last segment's 60")
                                .arg(renderedFps)));

        client.session()->attachSession(nullptr);
        delete engine;
    }

    // --- the connecting stages are the session's own state (CUST-12, ADR-0055) ------------------------

    /// A session as the pairing poll would hand it to the facade.
    static SessionInfo sessionIn(const QString& state, const QString& id = QStringLiteral("s-stages"))
    {
        SessionInfo info;
        info.id = id;
        info.state = state;
        return info;
    }

    /// Reports `info` the way a poll tick does: a signal of the pairing controller, which the facade
    /// listens to. Emitted from here it reaches the facade directly, in order, with no timing.
    static void report(SeatHubClient& client, const SessionInfo& info)
    {
        emit client.pairing()->sessionRead(info);
    }

    /// A facade that has begun `s-stages` and whose rig is never ready: pairing keeps polling (409)
    /// so the poll's own session read has something to ride on.
    void beginStagedSession(SeatHubClient& client)
    {
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        client.beginSession(QStringLiteral("s-stages"));
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
    }

    void beginningASessionNeverOpensTheSessionSocket()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        QSignalSpy channelState(client.sessionChannel(), &SessionWebSocket::stateChanged);
        QSignalSpy dropped(client.sessionChannel(), &SessionWebSocket::dropped);

        // Long enough for several poll ticks - and for a socket that had been opened to have tried,
        // failed against the unresolvable base address and scheduled its first reconnect.
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-stages/pairing")) >= 3, 15000);

        QVERIFY(!client.sessionChannel()->isOpen());
        QCOMPARE(client.sessionChannel()->reconnectAttempts(), 0);
        QCOMPARE(channelState.count(), 0);
        QCOMPARE(dropped.count(), 0);
        // The session is read over HTTP instead, on that same tick.
        QVERIFY(m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-stages")));
        QVERIFY(!m_fake->requestPaths().contains(QStringLiteral("/ws/session/s-stages")));
    }

    void noStageIsDoneBeforeTheFirstAnswerAboutTheSession()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        // Nothing has been read: no stage reached, no line, nothing marked done.
        QCOMPARE(client.connectStage(), 0);
        QVERIFY(client.stageText().isEmpty());
    }

    void aSessionWalkingTheRealStatesAdvancesTheStepperInOrder()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        QSignalSpy stages(&client, &SeatHubClient::connectStageChanged);

        report(client, sessionIn(QStringLiteral("ALLOCATED")));
        QCOMPARE(client.connectStage(), 1);
        QCOMPARE(client.stageText(), QStringLiteral("Preparing the rig"));

        report(client, sessionIn(QStringLiteral("PREPARING")));
        QCOMPARE(client.connectStage(), 1);

        report(client, sessionIn(QStringLiteral("READY")));
        QCOMPARE(client.connectStage(), 2);
        QCOMPARE(client.stageText(), QStringLiteral("Preparing the stream"));

        report(client, sessionIn(QStringLiteral("ACTIVE")));
        QCOMPARE(client.connectStage(), 3);
        QCOMPARE(client.stageText(), QStringLiteral("Streaming"));

        // Three moves, each announced once, in order.
        QCOMPARE(stages.count(), 3);
    }

    void aServerEndedFailureStillPostsOneEndWithTheStep()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        QTemporaryDir spoolDir;
        QVERIFY(spoolDir.isValid());
        QMutex captureMutex;
        QList<ShippedLine> captured;
        LogShipper::instance().setSpoolDirectoryForTests(spoolDir.path());
        LogShipper::instance().start([&captureMutex, &captured](const ShippedLine& line) {
            QMutexLocker lock(&captureMutex);
            captured.append(line);
            return true;
        });
        LogShipper::instance().setCanShip(true);
        StopShipperOnScopeExit stopGuard;

        report(client, sessionIn(QStringLiteral("PREPARING")));
        client.teardown()->setVerifyIntervalMs(1);

        SessionInfo over = sessionIn(QStringLiteral("FAILED"));
        over.endReason = QStringLiteral("READINESS_TIMEOUT");
        report(client, over);

        const auto hasPlayStep = [&captureMutex, &captured]() {
            QMutexLocker lock(&captureMutex);
            return std::any_of(captured.cbegin(), captured.cend(),
                [](const ShippedLine& line) { return line.body == QLatin1String("play.step"); });
        };
        QTRY_VERIFY_WITH_TIMEOUT(hasPlayStep(), 15000);

        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-stages/end")), 15000);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-stages/end")), 1);
        const QJsonObject body = QJsonDocument::fromJson(
            m_fake->bodyFor(QStringLiteral("/api/sessions/s-stages/end"))).object();
        QCOMPARE(body.value(QStringLiteral("failed")).toBool(), true);
        QCOMPARE(body.value(QStringLiteral("attempt_step")).toString(), QStringLiteral("rig_wait"));

        LogShipper::instance().stop();
        QMutexLocker lock(&captureMutex);
        int playSteps = 0;
        const ShippedLine* record = nullptr;
        for (const ShippedLine& line : captured) {
            if (line.body == QLatin1String("play.step")) {
                ++playSteps;
                record = &line;
            }
        }
        QCOMPARE(playSteps, 1);
        QVERIFY(record != nullptr);
        QCOMPARE(record->attrs.value(QStringLiteral("step")).toString(),
                 QStringLiteral("rig_wait"));
        QCOMPARE(record->attrs.value(QStringLiteral("failure_class")).toString(),
                 QStringLiteral("server_ended"));
        QCOMPARE(record->attrs.value(QStringLiteral("end_reason")).toString(),
                 QStringLiteral("READINESS_TIMEOUT"));
        lock.unlock();

        report(client, over);
        QTest::qWait(25);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-stages/end")), 1);
    }

    void aLateReplyCarryingAnEarlierStateChangesNothing()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        report(client, sessionIn(QStringLiteral("READY")));
        QCOMPARE(client.connectStage(), 2);
        QSignalSpy stages(&client, &SeatHubClient::connectStageChanged);
        QSignalSpy lines(&client, &SeatHubClient::stageTextChanged);

        // The same tick's slower reply, or last tick's, arriving second.
        report(client, sessionIn(QStringLiteral("PREPARING")));
        report(client, sessionIn(QStringLiteral("ALLOCATED")));

        QCOMPARE(client.connectStage(), 2);
        QCOMPARE(client.stageText(), QStringLiteral("Preparing the stream"));
        QCOMPARE(stages.count(), 0);
        QCOMPARE(lines.count(), 0);
    }

    void twoStatesSeenInOneTickLandOnTheLaterStageWithoutShowingTheEarlierOneTwice()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        QSignalSpy stages(&client, &SeatHubClient::connectStageChanged);

        // A tick that brings two answers at once: the rig was preparing and is already ready.
        report(client, sessionIn(QStringLiteral("PREPARING")));
        report(client, sessionIn(QStringLiteral("READY")));
        QCOMPARE(client.connectStage(), 2);
        QCOMPARE(stages.count(), 2);
    }

    void aFirstAnswerAlreadyPastTheFirstStageGoesStraightThere()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        QSignalSpy stages(&client, &SeatHubClient::connectStageChanged);

        // The earlier stage is never shown as if it had been waited on.
        report(client, sessionIn(QStringLiteral("READY")));
        QCOMPARE(client.connectStage(), 2);
        QCOMPARE(stages.count(), 1);
    }

    void aTickThatReportsNoChangeLeavesTheStepperExactlyAsItWas()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        report(client, sessionIn(QStringLiteral("PREPARING")));
        QSignalSpy stages(&client, &SeatHubClient::connectStageChanged);
        QSignalSpy lines(&client, &SeatHubClient::stageTextChanged);

        report(client, sessionIn(QStringLiteral("PREPARING")));
        report(client, sessionIn(QStringLiteral("PREPARING")));
        // A state that belongs to no stage moves nothing either: a value this client does not know is
        // never turned into progress.
        report(client, sessionIn(QStringLiteral("SOMETHING_NEW")));
        report(client, sessionIn(QString()));

        QCOMPARE(client.connectStage(), 1);
        QCOMPARE(stages.count(), 0);
        QCOMPARE(lines.count(), 0);
    }

    void anAnswerAboutAnotherSessionIsNotThisOnesToSpeakFor()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        report(client, sessionIn(QStringLiteral("READY"), QStringLiteral("some-other-session")));
        QCOMPARE(client.connectStage(), 0);
    }

    void theSessionIsReadOnThePairingPollAndTheStagesFollowIt()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        QSignalSpy stages(&client, &SeatHubClient::connectStageChanged);

        // The control plane's answer changes between ticks, as a real session's does.
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("PREPARING"));
        QTRY_COMPARE_WITH_TIMEOUT(client.connectStage(), 1, 15000);

        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("READY"));
        QTRY_COMPARE_WITH_TIMEOUT(client.connectStage(), 2, 15000);

        // Later ticks that bring the same answer change nothing.
        QTest::qWait(800);
        QCOMPARE(client.connectStage(), 2);
        QCOMPARE(stages.count(), 2);

        // The read rides the poll the pairing controller already runs: for every authorization poll
        // there is at most one session read, and there is no timer of the facade's own.
        const int polls =
            m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-stages/pairing"));
        const int reads = m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-stages"));
        QVERIFY2(reads >= 1 && reads <= polls, "one session read per poll tick, at most");
    }

    void theEnginesOwnStagesStayInsideTheSecondStageAndOnlyTheStreamStartingReachesTheThird()
    {
        auto* engine = new FakeEngineSession;
        {
            SeatHubClient client;
            client.session()->attachSession(engine);

            client.start();
            QCOMPARE(client.appState(), QStringLiteral("connecting"));
            QCOMPARE(client.connectStage(), 0);

            // Any of the engine's own stages is the second stage under way, and never past it; its own
            // name for the stage is not what the customer reads.
            emit engine->stageStarting(QStringLiteral("RTSP handshake"));
            QCOMPARE(client.connectStage(), 2);
            QCOMPARE(client.stageText(), QStringLiteral("Preparing the stream"));
            emit engine->stageStarting(QStringLiteral("Audio stream initialization"));
            QCOMPARE(client.connectStage(), 2);

            emit engine->connectionStarted();
            QCOMPARE(client.connectStage(), 3);
            QCOMPARE(client.stageText(), QStringLiteral("Streaming"));

            emit engine->sessionFinished(0);
            emit engine->readyForDeletion();
            QCOMPARE(client.appState(), QStringLiteral("signed_out"));
        }
        delete engine;
    }

    void aNewSessionStartsItsStagesAgainFromNothing()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        report(client, sessionIn(QStringLiteral("READY")));
        QCOMPARE(client.connectStage(), 2);

        client.beginSession(QStringLiteral("s-stages"));
        QCOMPARE(client.connectStage(), 0);
        QVERIFY(client.stageText().isEmpty());
    }

    // --- a stall names its step and says what the server decided (CUST-13) --------------------------------

    /// What the customer must never read anywhere on a stalled connect: an internal state, an end-reason
    /// key, or a stage string of the engine's.
    static void verifyNoInternalNameIsShown(const SeatHubClient& client)
    {
        const QStringList shown = {client.stalledStepText(), client.stalledReasonText(),
                                   client.failure().value(QStringLiteral("error")).toString(),
                                   client.stageText()};
        const QStringList internal = {
            QStringLiteral("READINESS_TIMEOUT"), QStringLiteral("CONNECT_TIMEOUT"),
            QStringLiteral("MODE_BOOT_TIMEOUT"),  QStringLiteral("BALANCE_EXHAUSTED"),
            QStringLiteral("HOST_LOST"),          QStringLiteral("CLIENT_SILENT"),
            QStringLiteral("SESSION_LOST"),       QStringLiteral("SOMETHING_NEW"),
            QStringLiteral("PREPARING"),          QStringLiteral("ALLOCATED"),
            QStringLiteral("EXPIRED"),            QStringLiteral("FAILED"),
            QStringLiteral("RTSP"),               QStringLiteral("STAGE_")};
        for (const QString& text : shown) {
            for (const QString& name : internal) {
                QVERIFY2(!text.contains(name), qPrintable(QStringLiteral("'%1' shows '%2'").arg(text, name)));
            }
        }
    }

    void aStalledConnectNamesItsStepAndSaysWhatTheServerDecided_data()
    {
        QTest::addColumn<QString>("reachedState");
        QTest::addColumn<QString>("state");
        QTest::addColumn<QString>("endReason");
        QTest::addColumn<int>("minutes");
        QTest::addColumn<QString>("step");
        QTest::addColumn<QString>("plain");
        QTest::addColumn<QString>("styled");

        const QString rig = QStringLiteral("Stopped at: Preparing the rig");
        const QString stream = QStringLiteral("Stopped at: Preparing the stream");
        const QString mono = QStringLiteral("<font face=\"Geist Mono\">%1</font>");

        QTest::newRow("the rig did not come back (no charge)")
            << "PREPARING" << "FAILED" << "READINESS_TIMEOUT" << 0 << rig
            << "This rig didn't come back in time. You were not charged."
            << "This rig didn't come back in time. You were not charged.";
        QTest::newRow("a mode boot that ran out (no charge)")
            << "PREPARING" << "FAILED" << "MODE_BOOT_TIMEOUT" << 0 << rig
            << "This rig didn't come back in time. You were not charged."
            << "This rig didn't come back in time. You were not charged.";
        QTest::newRow("the customer never started streaming (no charge)")
            << "READY" << "EXPIRED" << "CONNECT_TIMEOUT" << 0 << stream
            << "You didn't start streaming in time, so the session was released. You were not charged."
            << "You didn't start streaming in time, so the session was released. You were not charged.";
        QTest::newRow("the rig was lost, with minutes charged")
            << "READY" << "FAILED" << "HOST_LOST" << 3 << stream
            << "We lost contact with this rig, so the session ended. You were charged for 3 minutes."
            << QStringLiteral("We lost contact with this rig, so the session ended. You were charged "
                              "for %1 minutes.").arg(mono.arg(3));
        // D-18 (08-04): a waiting window replaced by the customer's own newer Play no longer shows
        // the failure view; `aReplacedWaitingWindowGoesHomeQuietly` and
        // `aSeatHeldSessionLeavesTheWaitingWindowOnHome` below pin that in place of this row.
        QTest::newRow("support ended it")
            << "ALLOCATED" << "CANCELLED" << "OPERATOR_FORCED" << 0 << rig
            << "Support ended this session. You were charged for 0 minutes."
            << QStringLiteral("Support ended this session. You were charged for %1 minutes.")
                   .arg(mono.arg(0));
        QTest::newRow("the balance ran out")
            << "READY" << "COMPLETED" << "BALANCE_EXHAUSTED" << 12 << stream
            << "Your balance ran out, so the session ended."
            << "Your balance ran out, so the session ended.";
    }

    void aStalledConnectNamesItsStepAndSaysWhatTheServerDecided()
    {
        QFETCH(QString, reachedState);
        QFETCH(QString, state);
        QFETCH(QString, endReason);
        QFETCH(int, minutes);
        QFETCH(QString, step);
        QFETCH(QString, plain);
        QFETCH(QString, styled);

        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        report(client, sessionIn(reachedState));
        const int reached = client.connectStage();
        QSignalSpy stalls(&client, &SeatHubClient::connectFailedChanged);
        QVERIFY(!client.connectFailed());

        SessionInfo over = sessionIn(state);
        over.endReason = endReason;
        over.minutesBilled = minutes;
        report(client, over);

        // Still the connecting view: the stage that was active is what failed, and it says so.
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
        QVERIFY(client.connectFailed());
        QCOMPARE(stalls.count(), 1);
        QCOMPARE(client.stalledStepText(), step);
        QCOMPARE(client.stalledReasonText(), styled);
        QCOMPARE(client.failure().value(QStringLiteral("error")).toString(), plain);
        // The stepper is frozen where it stopped; a later answer does not move it.
        QCOMPARE(client.connectStage(), reached);
        report(client, sessionIn(QStringLiteral("ACTIVE")));
        QCOMPARE(client.connectStage(), reached);
        // A second failure while this one is showing does not rewrite what the customer read.
        emit client.pairing()->pairingFailed(SeatHubFailure::local(QStringLiteral("Something else.")));
        QCOMPARE(client.stalledReasonText(), styled);
        QCOMPARE(stalls.count(), 1);

        verifyNoInternalNameIsShown(client);
        QVERIFY(client.reference().isEmpty());

        // The pairing poll stopped with the session: nothing keeps asking for a pairing that cannot
        // happen.
        QTest::qWait(400);
        const int polls = m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-stages/pairing"));
        QTest::qWait(600);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-stages/pairing")), polls);
    }

    void aFailureTheServerGaveNoReasonForStillNamesTheStepAndFallsBackToTheGenericSentence_data()
    {
        QTest::addColumn<QString>("state");
        QTest::addColumn<QString>("endReason");

        QTest::newRow("no reason at all") << "FAILED" << QString();
        // Reasons the deck has no line for fall back the same way, and are never shown as a bare key.
        QTest::newRow("a reason the deck has no line for") << "FAILED" << "SESSION_LOST";
        QTest::newRow("a reason this client has never heard of") << "EXPIRED" << "SOMETHING_NEW";
    }

    void aFailureTheServerGaveNoReasonForStillNamesTheStepAndFallsBackToTheGenericSentence()
    {
        QFETCH(QString, state);
        QFETCH(QString, endReason);

        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        report(client, sessionIn(QStringLiteral("PREPARING")));

        SessionInfo over = sessionIn(state);
        over.endReason = endReason;
        report(client, over);

        QVERIFY(client.connectFailed());
        QCOMPARE(client.stalledStepText(), QStringLiteral("Stopped at: Preparing the rig"));
        // The generic sentence, never blank and never a bare code. It has no reference: the client
        // does not make one up (ADR-0008), and the server named none for this.
        QCOMPARE(client.stalledReasonText(), QStringLiteral("Something went wrong on our side."));
        QCOMPARE(client.failure().value(QStringLiteral("error")).toString(),
                 QStringLiteral("Something went wrong on our side."));
        QVERIFY(client.reference().isEmpty());
        verifyNoInternalNameIsShown(client);
    }

    void aLostPairingPollThroughTheFacadeKeepsTheWait()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        const int handshakes = g_plainHandshakeRuns;
        const int engineCreates = g_engineCreateCalls;
        QSignalSpy failed(client.pairing(), &PairingController::pairingFailed);
        QSignalSpy stepFailed(client.pairing(), &PairingController::stepFailed);
        m_fake->answerPairing(0);
        int deadline = 0;
        auto* pairing = client.pairing();
        QMetaObject::invokeMethod(pairing, [&]() { deadline = pairing->deadlineMs(); },
                                  Qt::BlockingQueuedConnection);
        QCOMPARE(deadline, 30000);
        client.beginSession(QStringLiteral("s-stages"));

        // FIX-01: the first poll is lost. Through the real facade wiring the boot wait survives
        // it - nothing is blamed on the rig, no failure is raised, and no session_refused end is
        // sent on the strength of one dropped request.
        const QString poll = QStringLiteral("/api/sessions/s-stages/pairing");
        const QString end = QStringLiteral("/api/sessions/s-stages/end");
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->requestPaths().count(poll) >= 1, 5000);
        QTest::qWait(250); // the controller's own turn to act on the lost answer
        QCOMPARE(failed.size(), 0);
        QCOMPARE(stepFailed.size(), 0);
        QVERIFY(!client.connectFailed());
        QVERIFY2(!m_fake->bodyFor(end).contains("session_refused"),
                 "a lost poll must never end the session as a refusal");

        // The next poll is asked for on the normal interval, and a READY answer keeps the wait
        // alive as it always did. No PIN: this test sets up no engine seam, so a PIN would reach
        // for one that is not there (the technique `theClientsOwnPairingDeadlineIsAStallToo` uses).
        m_fake->answerPairing(200, QByteArrayLiteral(
            "{\"session_id\":\"s-stages\",\"state\":\"READY\",\"pairing_pin\":null}"));
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->requestPaths().count(poll) >= 2, 3000);
        QCOMPARE(failed.size(), 0);
        QCOMPARE(stepFailed.size(), 0);
        QVERIFY(!client.connectFailed());
        QVERIFY(!m_fake->bodyFor(end).contains("session_refused"));
        QCOMPARE(g_plainHandshakeRuns, handshakes);
        QCOMPARE(g_engineCreateCalls, engineCreates);
        verifyNoInternalNameIsShown(client);
    }

    void theClientsOwnPairingDeadlineIsAStallToo()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        QTemporaryDir spoolDir;
        QVERIFY(spoolDir.isValid());
        QMutex captureMutex;
        QList<ShippedLine> captured;
        LogShipper::instance().setSpoolDirectoryForTests(spoolDir.path());
        LogShipper::instance().start([&captureMutex, &captured](const ShippedLine& line) {
            QMutexLocker lock(&captureMutex);
            captured.append(line);
            return true;
        });
        LogShipper::instance().setCanShip(true);
        StopShipperOnScopeExit stopGuard;
        const auto playStepCount = [&captureMutex, &captured]() {
            QMutexLocker lock(&captureMutex);
            return static_cast<int>(std::count_if(captured.cbegin(), captured.cend(),
                [](const ShippedLine& line) { return line.body == QLatin1String("play.step"); }));
        };

        // Real READY/null-PIN waiting spends the deadline; 409/PREPARING reset it and an
        // unusable API transport now refuses immediately instead of blaming a rig deadline.
        m_fake->answerPairing(200, QByteArrayLiteral(
            "{\"session_id\":\"s-stages\",\"state\":\"READY\",\"pairing_pin\":null}"));

        // The deadline is measured by the pairing controller, on its own thread: shorten it there, then
        // let a real pairing wait for a rig that never becomes ready.
        PairingController* pairing = client.pairing();
        QMetaObject::invokeMethod(
            pairing, [pairing]() { pairing->setDeadlineMs(400); }, Qt::BlockingQueuedConnection);
        client.beginSession(QStringLiteral("s-stages"));

        QTRY_VERIFY_WITH_TIMEOUT(client.connectFailed(), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(playStepCount(), 1, 15000);
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
        // Nothing was read about the session, so it stopped at the stage every session begins at.
        QCOMPARE(client.stalledStepText(), QStringLiteral("Stopped at: Preparing the rig"));
        // The client's own sentence, from the copy it already had; no reference, because none exists.
        QCOMPARE(client.stalledReasonText(), QStringLiteral("The rig didn't finish connecting. Try again."));
        QVERIFY(client.reference().isEmpty());
        // D-05/C2: the client's own pairing deadline ends the session at once - it is never left
        // for Try again to find.
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-stages/end")), 15000);
        QVERIFY(m_fake->bodyFor(QStringLiteral("/api/sessions/s-stages/end"))
                    .contains(QByteArrayLiteral("\"attempt_step\":\"pair_authorize\"")));
        LogShipper::instance().stop();
        QMutexLocker lock(&captureMutex);
        const auto record = std::find_if(captured.cbegin(), captured.cend(),
            [](const ShippedLine& line) { return line.body == QLatin1String("play.step"); });
        QVERIFY(record != captured.cend());
        QCOMPARE(record->attrs.value(QStringLiteral("step")).toString(),
                 QStringLiteral("pair_authorize"));
        QCOMPARE(record->attrs.value(QStringLiteral("outcome")).toString(), QStringLiteral("failed"));
        QCOMPARE(record->attrs.value(QStringLiteral("failure_class")).toString(),
                  QStringLiteral("deadline"));
        verifyNoInternalNameIsShown(client);
    }

    void aRefusalOfTheConnectReadIsTheServersOwnSentenceWithItsReference()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        // The default answer for a session's pairing read: "no rig is assigned", with a reference.
        client.beginSession(QStringLiteral("session-refused"));

        QTRY_VERIFY_WITH_TIMEOUT(client.connectFailed(), 15000);
        QCOMPARE(client.stalledReasonText(), QStringLiteral("no rig is assigned"));
        QCOMPARE(client.reference(), QStringLiteral("SH-9K2XQ1"));
        QCOMPARE(client.failure().value(QStringLiteral("error")).toString(), QStringLiteral("no rig is assigned"));
    }

    // A-68 / D-06 reversal, contract 3.3.0 (ADR-0064): a Play sends no quality field at all, and
    // an authorization that carries one anyway is parsed and ignored - the customer's saved
    // Settings are the only decider of stream quality.
    void playSendsNoQualityAndAppliesNone()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        // The customer's saved Settings, deliberately not any of "1080p120"'s own values, so an
        // accidental application would be unmistakable.
        QVERIFY(client.settings()->setValue(QStringLiteral("width"), 2560));
        QVERIFY(client.settings()->setValue(QStringLiteral("height"), 1440));
        QVERIFY(client.settings()->setValue(QStringLiteral("fps"), 30));

        // An authorization that carries a quality profile - parsed, and never applied. `pairing_pin`
        // is left absent so the controller keeps polling rather than reaching for an engine seam
        // this test never sets up (matching `theClientsOwnPairingDeadlineIsAStallToo`'s own
        // technique for the same reason).
        QJsonObject authBody;
        authBody.insert(QStringLiteral("session_id"), QStringLiteral("s-quality"));
        authBody.insert(QStringLiteral("quality_profile"), QStringLiteral("1080p120"));
        m_fake->answerPairing(200, QJsonDocument(authBody).toJson(QJsonDocument::Compact));
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-quality\"}"));

        client.start();

        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions")), 15000);
        QCOMPARE(m_fake->bodyFor(QStringLiteral("/api/sessions")), QByteArrayLiteral("{}"));

        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-quality/pairing")), 15000);

        // The saved values stand, exactly as set - nothing applied "1080p120".
        QCOMPARE(client.settings()->getValue(QStringLiteral("width")).toInt(), 2560);
        QCOMPARE(client.settings()->getValue(QStringLiteral("height")).toInt(), 1440);
        QCOMPARE(client.settings()->getValue(QStringLiteral("fps")).toInt(), 30);
    }

    // Plan 09 correction, ADR-0072 item 2 / `docs/spec/client.md` "Play diagnostics - Rules": a
    // pairing that succeeds only after the rig's 409 was cleared emits ONE `play.step` at INFO
    // with `step=pair_handshake outcome=ok failure_class=in_progress attempt=2` - produced here by
    // the real production route (the seam's clear-and-retry, the controller's completion, the
    // facade's own emission into the shipper), never constructed by the test.
    void aRecoveredPairingEmitsExactlyOneInfoPlayStepWithTheFrozenRecord()
    {
        g_recoveredHandshakeArmed = true;
        g_handshakeCalls = 0;
        auto disarm = qScopeGuard([]() {
            g_recoveredHandshakeArmed = false;
            g_handshakeCalls = 0;
        });

        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        auto engine = std::make_unique<FakeEngineSession>();
        g_engineCreateReason = EngineLaunchReason::Started;
        g_engineFactoryHook = [&client, enginePtr = engine.get()]() {
            client.session()->attachSession(enginePtr);
        };
        auto clearFactoryHook = qScopeGuard([]() {
            g_engineFactoryHook = {};
            g_engineCreateReason = EngineLaunchReason::CreateFailed;
        });

        // This suite never installs the LogTee and never calls `SeatHubTelemetry::start()`, so a
        // shipper started here sees exactly one kind of line: the diagnostics the facade itself
        // emits. Started AFTER `reachHome()`, whose identity changes run `updateCanShip()` -
        // `setCanShip(true)` afterwards is what stands for the rest of this test.
        QTemporaryDir spoolDir;
        QVERIFY(spoolDir.isValid());
        QMutex captureMutex;
        QList<ShippedLine> captured;
        LogShipper::instance().setSpoolDirectoryForTests(spoolDir.path());
        LogShipper::instance().start([&captureMutex, &captured](const ShippedLine& line) {
            QMutexLocker lock(&captureMutex);
            captured.append(line);
            return true;
        });
        LogShipper::instance().setCanShip(true);
        StopShipperOnScopeExit stopGuard;

        const auto capturedBodyCount = [&](const QString& body) {
            QMutexLocker lock(&captureMutex);
            int count = 0;
            for (const ShippedLine& line : captured) {
                if (line.body == body) {
                    ++count;
                }
            }
            return count;
        };

        // A real authorization, so the controller reaches the production seam - whose first
        // handshake run is the rig's 409 (see the armed stub above). 127.0.0.1 keeps the seam's
        // rig-side clear on the loopback, where nothing answers and the call returns at once.
        QJsonObject ports;
        ports.insert(QStringLiteral("https"), 47984);
        ports.insert(QStringLiteral("control"), 47989);
        ports.insert(QStringLiteral("rtsp"), 48010);
        QJsonObject authBody;
        authBody.insert(QStringLiteral("session_id"), QStringLiteral("s-recovered"));
        authBody.insert(QStringLiteral("pairing_pin"), QStringLiteral("4821"));
        authBody.insert(QStringLiteral("host_address"), QStringLiteral("127.0.0.1"));
        authBody.insert(QStringLiteral("ports"), ports);
        authBody.insert(QStringLiteral("state"), QStringLiteral("READY"));
        m_fake->answerPairing(200, QJsonDocument(authBody).toJson(QJsonDocument::Compact));
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-recovered\"}"));

        client.beginSession(QStringLiteral("s-recovered"));

        // The record arrives through the real route.
        QTRY_VERIFY_WITH_TIMEOUT(capturedBodyCount(QStringLiteral("play.step")) == 1, 20000);

        // Stop the worker before reading the capture: the final assertions must not race it.
        LogShipper::instance().stop();

        // ONE line this run DIAGNOSED - `LogShipper::start()` installs the LogTee, so the
        // capture also holds this suite's ordinary local log lines, and those are not emissions
        // of the record under test.
        QMutexLocker lock(&captureMutex);
        int diagnostics = 0;
        const ShippedLine* record = nullptr;
        int playSteps = 0;
        for (const ShippedLine& line : captured) {
            if (line.diagnostic) {
                ++diagnostics;
                record = &line;
            }
            if (line.body == QLatin1String("play.step")) {
                ++playSteps;
            }
        }
        QCOMPARE(diagnostics, 1);
        QVERIFY(record != nullptr);
        QVERIFY2(!record->body.isEmpty(), "the one diagnostic must be the play.step record");

        // Exactly ONE `play.step`, and it is the ADR's frozen record - not a WARN, not a second
        // emission of any kind (the recovery makes this one line and nothing else).
        QCOMPARE(playSteps, 1);
        QCOMPARE(record->body, QStringLiteral("play.step"));
        QCOMPARE(record->level, LogLevel::Info);
        QCOMPARE(record->attrs.value(QStringLiteral("step")).toString(),
                 QStringLiteral("pair_handshake"));
        QCOMPARE(record->attrs.value(QStringLiteral("outcome")).toString(), QStringLiteral("ok"));
        QCOMPARE(record->attrs.value(QStringLiteral("failure_class")).toString(),
                 QStringLiteral("in_progress"));
        QCOMPARE(record->attrs.value(QStringLiteral("attempt")).toInt(), 2);

        // No PIN, no address and no diagnostic text anywhere in what was emitted
        // (ADR-0072 item 2, T-06.7-35): the 409 sentence and the PIN stay where they were.
        const QByteArray serialised = QJsonDocument(record->attrs).toJson(QJsonDocument::Compact);
        QVERIFY2(!serialised.contains("4821"), qPrintable(QString::fromUtf8(serialised)));
        QVERIFY2(!serialised.contains("409"),
                 qPrintable(QStringLiteral("the local diagnostic leaked: %1")
                                .arg(QString::fromUtf8(serialised))));
        QVERIFY(!record->body.contains(QStringLiteral("4821")));
        lock.unlock();

        // Let the successful fake engine complete so ordinary teardown runs. The recovered
        // pairing itself must not fail the Play or add an attempt step to /end.
        emit engine->readyForDeletion();

        // Nothing extra went to the server for the recovery (ADR-0072 item 2: "nothing extra is
        // sent ... on a recovered pairing"): the successful stream's ordinary `/end` carries no
        // `attempt_step` - a step the Play did NOT fail at never travels.
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-recovered/end")), 15000);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-recovered/end")), 1);
        QVERIFY2(!m_fake->bodyFor(QStringLiteral("/api/sessions/s-recovered/end"))
                      .contains("attempt_step"),
                  "a recovered pairing must add nothing to the /end body");
    }

    void aFailedPairingRetryEmitsOneWarnWithTheLastClassAndEndsAtPairing()
    {
        g_failedRetryHandshakeArmed = true;
        g_handshakeCalls = 0;
        auto disarm = qScopeGuard([]() {
            g_failedRetryHandshakeArmed = false;
            g_handshakeCalls = 0;
        });

        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        QTemporaryDir spoolDir;
        QVERIFY(spoolDir.isValid());
        QMutex captureMutex;
        QList<ShippedLine> captured;
        LogShipper::instance().setSpoolDirectoryForTests(spoolDir.path());
        LogShipper::instance().start([&captureMutex, &captured](const ShippedLine& line) {
            QMutexLocker lock(&captureMutex);
            captured.append(line);
            return true;
        });
        LogShipper::instance().setCanShip(true);
        StopShipperOnScopeExit stopGuard;

        QJsonObject ports;
        ports.insert(QStringLiteral("https"), 47984);
        ports.insert(QStringLiteral("control"), 47989);
        ports.insert(QStringLiteral("rtsp"), 48010);
        QJsonObject authBody;
        authBody.insert(QStringLiteral("session_id"), QStringLiteral("s-retry-failed"));
        authBody.insert(QStringLiteral("pairing_pin"), QStringLiteral("4821"));
        authBody.insert(QStringLiteral("host_address"), QStringLiteral("127.0.0.1"));
        authBody.insert(QStringLiteral("ports"), ports);
        authBody.insert(QStringLiteral("state"), QStringLiteral("READY"));
        m_fake->answerPairing(200, QJsonDocument(authBody).toJson(QJsonDocument::Compact));
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-retry-failed\"}"));

        client.beginSession(QStringLiteral("s-retry-failed"));
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-retry-failed/end")),
            20000);
        const auto diagnosticCount = [&captureMutex, &captured]() {
            QMutexLocker lock(&captureMutex);
            return std::count_if(captured.cbegin(), captured.cend(),
                [](const ShippedLine& line) { return line.body == QLatin1String("play.step"); });
        };
        QTRY_COMPARE_WITH_TIMEOUT(diagnosticCount(), 1, 15000);
        LogShipper::instance().stop();

        QMutexLocker lock(&captureMutex);
        const auto record = std::find_if(captured.cbegin(), captured.cend(),
            [](const ShippedLine& line) { return line.body == QLatin1String("play.step"); });
        QVERIFY(record != captured.cend());
        QCOMPARE(record->level, LogLevel::Warning);
        QCOMPARE(record->attrs.value(QStringLiteral("step")).toString(),
                 QStringLiteral("pair_handshake"));
        QCOMPARE(record->attrs.value(QStringLiteral("outcome")).toString(),
                 QStringLiteral("failed"));
        QCOMPARE(record->attrs.value(QStringLiteral("failure_class")).toString(),
                 QStringLiteral("pin_rejected"));
        QCOMPARE(record->attrs.value(QStringLiteral("attempt")).toInt(), 2);
        const QByteArray attrs = QJsonDocument(record->attrs).toJson(QJsonDocument::Compact);
        QVERIFY(!attrs.contains("4821"));
        QVERIFY(!attrs.contains("fixture retry rejection text"));
        const QJsonObject endBody = QJsonDocument::fromJson(
            m_fake->bodyFor(QStringLiteral("/api/sessions/s-retry-failed/end"))).object();
        QCOMPARE(endBody.value(QStringLiteral("failed")).toBool(), true);
        QCOMPARE(endBody.value(QStringLiteral("attempt_step")).toString(),
                 QStringLiteral("pair_handshake"));
    }

    // T093 (SC18/SC13): a first pairing failure and a retry that is still blocked when the customer
    // cancels reach the evidence capsule BEFORE the Play closes it, on every production path that
    // cancels pairing. The seam is the real one; only upstream's handshake is the fixture above.
    void cancelBeforeJournalCloseRetainsFirstFailure_data()
    {
        QTest::addColumn<int>("path");
        QTest::newRow("customer cancel") << 0;
        QTest::newRow("sign-out") << 1;
        QTest::newRow("server-ended while connecting") << 2;
    }

    void cancelBeforeJournalCloseRetainsFirstFailure()
    {
        QFETCH(int, path);
        // 503 keeps the capsule on disk after its delivery attempt, so it can be read back.
        m_evidenceStatusAtArm = 503;
        const QString sessionId = QStringLiteral("s-cancel-journal");
        g_blockedRetryHandshakeArmed = true;
        g_handshakeCalls = 0;
        g_blockedRetryEntered.acquire(g_blockedRetryEntered.available());
        g_blockedRetryGate.acquire(g_blockedRetryGate.available());
        auto disarm = qScopeGuard([]() {
            g_blockedRetryHandshakeArmed = false;
            g_handshakeCalls = 0;
        });
        // Declared before the client, so it runs after the client is gone: a replacement Play's
        // worker must not outlive this row and reach the next row's armed fixture.
        auto drainWorkers = qScopeGuard([]() { QThreadPool::globalInstance()->waitForDone(30000); });

        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        // Declared after the client, so the blocked worker is freed before the client is destroyed.
        auto freeWorker = qScopeGuard([]() { g_blockedRetryGate.release(10); });

        QJsonObject ports;
        ports.insert(QStringLiteral("https"), 47984);
        ports.insert(QStringLiteral("control"), 47989);
        ports.insert(QStringLiteral("rtsp"), 48010);
        QJsonObject authBody;
        authBody.insert(QStringLiteral("session_id"), sessionId);
        authBody.insert(QStringLiteral("pairing_pin"), QStringLiteral("4821"));
        authBody.insert(QStringLiteral("host_address"), QStringLiteral("127.0.0.1"));
        authBody.insert(QStringLiteral("ports"), ports);
        authBody.insert(QStringLiteral("state"), QStringLiteral("READY"));
        m_fake->answerPairing(200, QJsonDocument(authBody).toJson(QJsonDocument::Compact));
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-cancel-journal\"}"));

        client.beginSession(sessionId);
        QVERIFY2(g_blockedRetryEntered.tryAcquire(1, 20000), "the retry must be entered and blocked");
        QVERIFY(evidenceEntriesFor(sessionId, QStringLiteral("pairing_attempt")).isEmpty());

        switch (path) {
        case 0: client.interrupt(); break;
        case 1: client.signOut(); break;
        case 2: {
            SessionInfo over = sessionIn(QStringLiteral("COMPLETED"), sessionId);
            over.endReason = QStringLiteral("CUSTOMER_ENDED");
            report(client, over);
            break;
        }
        }

        // The cancel has returned, and the capsule the Play closed already holds the first failure.
        const auto assertFirstFailureKeptOnce = [&]() {
            const QList<QJsonObject> attempts =
                evidenceEntriesFor(sessionId, QStringLiteral("pairing_attempt"));
            int first = 0;
            for (const QJsonObject& entry : attempts) {
                if (entry.value(QStringLiteral("attempt")).toInt() != 1) continue;
                ++first;
                QCOMPARE(entry.value(QStringLiteral("outcome")).toString(), QStringLiteral("failure"));
                QCOMPARE(entry.value(QStringLiteral("engine_step")).toString(),
                         QStringLiteral("pair_server_info"));
                QCOMPARE(entry.value(QStringLiteral("engine_class")).toString(),
                         QStringLiteral("http_4xx"));
                QVERIFY(entry.value(QStringLiteral("retried")).toBool());
                QVERIFY(!entry.value(QStringLiteral("retry_reason")).toString().isEmpty());
            }
            // The cancelled retry never finished, so the first failure is the whole record: once,
            // and no invented second attempt.
            QCOMPARE(first, 1);
            QCOMPARE(attempts.size(), 1);
        };
        assertFirstFailureKeptOnce();
        if (QTest::currentTestFailed()) return;

        // The same record went out with the capsule's delivery.
        const QString evidencePath = QStringLiteral("/api/sessions/%1/evidence").arg(sessionId);
        QTRY_VERIFY_WITH_TIMEOUT(!m_fake->bodiesFor(evidencePath).isEmpty(), 15000);
        QVERIFY(m_fake->bodiesFor(evidencePath).last().contains("http_4xx"));

        // The visible result stays neutral: Home (or the signed-out state), and no retry or reconnect.
        if (path == 1) {
            QVERIFY(!client.signedIn());
        } else {
            QCOMPARE(client.appState(), QStringLiteral("home"));
        }

        // The late worker finishes: nothing more reaches the record, and it never retries again.
        g_blockedRetryGate.release();
        QVERIFY(QThreadPool::globalInstance()->waitForDone(15000));
        QTest::qWait(100);
        QCOMPARE(g_handshakeCalls, 2);
        assertFirstFailureKeptOnce();
        if (QTest::currentTestFailed()) return;

        // A replacement Play does not touch the closed capsule either.
        if (path != 1) {
            g_blockedRetryHandshakeArmed = false;
            client.beginSession(QStringLiteral("s-cancel-journal-2"));
            QTest::qWait(200);
            assertFirstFailureKeptOnce();
            QVERIFY(evidenceEntriesFor(QStringLiteral("s-cancel-journal-2"),
                                       QStringLiteral("pairing_attempt")).size() <= 1);
        }
    }

    void aNoLaunchableAppEmitsOneClassifiedStepAndEndsWithThatStep()
    {
        g_noAppHandshakeArmed = true;
        g_engineCreateReason = EngineLaunchReason::NoApp;
        auto disarm = qScopeGuard([]() {
            g_noAppHandshakeArmed = false;
            g_engineCreateReason = EngineLaunchReason::CreateFailed;
        });

        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        QTemporaryDir spoolDir;
        QVERIFY(spoolDir.isValid());
        QMutex captureMutex;
        QList<ShippedLine> captured;
        LogShipper::instance().setSpoolDirectoryForTests(spoolDir.path());
        LogShipper::instance().start([&captureMutex, &captured](const ShippedLine& line) {
            QMutexLocker lock(&captureMutex);
            captured.append(line);
            return true;
        });
        LogShipper::instance().setCanShip(true);
        StopShipperOnScopeExit stopGuard;

        QJsonObject ports;
        ports.insert(QStringLiteral("https"), 47984);
        ports.insert(QStringLiteral("control"), 47989);
        ports.insert(QStringLiteral("rtsp"), 48010);
        QJsonObject authBody;
        authBody.insert(QStringLiteral("session_id"), QStringLiteral("s-no-app"));
        authBody.insert(QStringLiteral("pairing_pin"), QStringLiteral("4821"));
        authBody.insert(QStringLiteral("host_address"), QStringLiteral("127.0.0.1"));
        authBody.insert(QStringLiteral("ports"), ports);
        authBody.insert(QStringLiteral("state"), QStringLiteral("READY"));
        m_fake->answerPairing(200, QJsonDocument(authBody).toJson(QJsonDocument::Compact));
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-no-app\"}"));

        client.beginSession(QStringLiteral("s-no-app"));

        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-no-app/end")),
            20000);
        LogShipper::instance().stop();

        QMutexLocker lock(&captureMutex);
        int diagnostics = 0;
        int playSteps = 0;
        int summaries = 0;
        const ShippedLine* record = nullptr;
        for (const ShippedLine& line : captured) {
            if (line.diagnostic) {
                ++diagnostics;
            }
            if (line.body == QLatin1String("play.step")) {
                ++playSteps;
                record = &line;
            }
            if (line.body == QLatin1String("play.summary")) {
                ++summaries;
                QCOMPARE(line.attrs.value("exit_path").toString(), QStringLiteral("start_refused"));
                QCOMPARE(line.attrs.value("failure_class").toString(), QStringLiteral("no_app"));
            }
        }
        QCOMPARE(diagnostics, 2);
        QCOMPARE(playSteps, 1);
        QCOMPARE(summaries, 1);
        QVERIFY(record != nullptr);
        QCOMPARE(record->level, LogLevel::Warning);
        QCOMPARE(record->attrs.value(QStringLiteral("step")).toString(),
                 QStringLiteral("engine_prepare"));
        QCOMPARE(record->attrs.value(QStringLiteral("outcome")).toString(),
                 QStringLiteral("failed"));
        QCOMPARE(record->attrs.value(QStringLiteral("failure_class")).toString(),
                 QStringLiteral("no_app"));
        lock.unlock();

        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-no-app/end")),
            15000);
        const QJsonObject endBody = QJsonDocument::fromJson(
            m_fake->bodyFor(QStringLiteral("/api/sessions/s-no-app/end"))).object();
        QCOMPARE(endBody.value(QStringLiteral("failed")).toBool(), true);
        QCOMPARE(endBody.value(QStringLiteral("attempt_step")).toString(),
                 QStringLiteral("engine_prepare"));
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-no-app/end")), 1);
    }

    void anEngineFailureBeforeTheStreamStartsIsAStallAtTheSecondStage()
    {
        auto* engine = new FakeEngineSession;
        {
            SeatHubClient client;
            client.session()->attachSession(engine);
            beginStagedSession(client);
            QVERIFY(!QTest::currentTestFailed());

            emit engine->stageStarting(QStringLiteral("RTSP handshake"));
            QCOMPARE(client.connectStage(), 2);
            emit engine->stageFailed(QStringLiteral("RTSP handshake"), -1, QString());

            QCOMPARE(client.appState(), QStringLiteral("connecting"));
            QVERIFY(client.connectFailed());
            QCOMPARE(client.stalledStepText(), QStringLiteral("Stopped at: Preparing the stream"));
            // ADR-0091: the engine's own stage text is the sentence, as Moonlight composes it.
            QCOMPARE(client.stalledReasonText(), QStringLiteral("Starting RTSP handshake failed: Error -1"));

            client.session()->attachSession(nullptr);
        }
        delete engine;
    }

    void aStallOffersTryAgainAndBackToHomeAndNeitherIsAnotherRig()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        report(client, sessionIn(QStringLiteral("PREPARING")));
        SessionInfo over = sessionIn(QStringLiteral("FAILED"));
        over.endReason = QStringLiteral("READINESS_TIMEOUT");
        report(client, over);
        QVERIFY(client.connectFailed());

        // Try again asks the server for a session, exactly as Play does: the server chooses the rig
        // (CUST-03). The client names none and offers none.
        m_fake->answerPlay(402, playRefusalBody(QStringLiteral("Not enough credit."),
                                            QStringLiteral("SH-3K2XQ1")));
        client.retry();
        QVERIFY(!client.connectFailed());
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("refused"), 15000);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions")), 1);
        const QByteArray sent = m_fake->bodyFor(QStringLiteral("/api/sessions"));
        QVERIFY2(!sent.contains("host"), "the request names no rig");
    }

    // --- D-05/D-23: every pre-stream failure ends the session, once (06.6-17) ----------------------

    void pairingFailureEndsTheSession()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("CANCELLED"));

        emit client.pairing()->pairingFailed(
            SeatHubFailure::local(QStringLiteral("The rig didn't finish connecting. Try again.")));

        QVERIFY(client.connectFailed());
        QCOMPARE(client.appState(), QStringLiteral("connecting"));

        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-stages/end")), 15000);
        // 06.1's ADR item 4 / J-22: the end body now also carries the stage this failed at -
        // `aPairingFailureReportsItsStage()` is the dedicated test for that; this only needs
        // `failed` still there, unaffected by the addition.
        const QJsonObject endBody = QJsonDocument::fromJson(
            m_fake->bodyFor(QStringLiteral("/api/sessions/s-stages/end"))).object();
        QCOMPARE(endBody.value(QStringLiteral("failed")).toBool(), true);

        // The connecting failure view stays on screen: the teardown completing does not carry the
        // customer away from what they are reading (C2's own contract).
        QTRY_VERIFY_WITH_TIMEOUT(client.attachedSessionId().isEmpty(), 15000);
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
        QVERIFY(client.connectFailed());
    }

    void aNoEngineStartEndsTheSession()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("CANCELLED"));

        // No engine is attached (`beginStagedSession` never attaches one), so pairing completing
        // finds nothing to start a stream with - the no-engine branch of `handlePairingCompleted`.
        emit client.pairing()->pairingCompleted(QStringLiteral("aa:bb:cc:dd:ee:ff"));

        QCOMPARE(client.appState(), QStringLiteral("error"));
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-stages/end")), 15000);
        // 06.1's ADR item 4 / J-22: the end body now also carries the stage this failed at
        // ("connecting" - pairing itself succeeded); `failed` is unaffected by the addition.
        const QJsonObject endBody = QJsonDocument::fromJson(
            m_fake->bodyFor(QStringLiteral("/api/sessions/s-stages/end"))).object();
        QCOMPARE(endBody.value(QStringLiteral("failed")).toBool(), true);
        QTRY_VERIFY_WITH_TIMEOUT(client.attachedSessionId().isEmpty(), 15000);
    }

    // --- 06.1's ADR item 4 / J-22: the report goes up, the blame comes back ---------------------

    void aPairingFailureReportsItsStage()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("CANCELLED"));

        emit client.pairing()->pairingFailed(
            SeatHubFailure::local(QStringLiteral("The rig didn't finish connecting. Try again.")));

        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-stages/end")), 15000);
        const QJsonObject sent = QJsonDocument::fromJson(
            m_fake->bodyFor(QStringLiteral("/api/sessions/s-stages/end"))).object();
        QCOMPARE(sent.value(QStringLiteral("failed")).toBool(), true);
        QCOMPARE(sent.value(QStringLiteral("stage")).toString(), QStringLiteral("pairing"));
    }

    // CUST-22 / T-04-07: the answer the dialog produced is the only thing the durable outbox
    // stores, so a replay - same run, or after a restart - is the identical decision. An entry
    // written before the choice existed reads back as no answer and keeps replaying as legacy.
    void anEndChoiceSurvivesTheOutboxUnchanged()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        EndOutbox outbox(dir.path());

        EndReport stop;
        stop.hasHold = true;
        stop.hold = false;
        QVERIFY(outbox.put(QStringLiteral("s-choice-stop"), QStringLiteral("acct-choice"), false, stop));

        // A hold with no chosen length (an entry from before lengths existed, or a length the dialog
        // never read) posts only `hold: true`, so the server keeps its plain 5-minute charged hold.
        EndReport hold;
        hold.hasHold = true;
        hold.hold = true;
        hold.holdMinutes = -1;
        QVERIFY(outbox.put(QStringLiteral("s-choice-hold"), QStringLiteral("acct-choice"), false, hold));

        // ADR-0203 (08-04): the chosen length round-trips through the outbox, so a retried End (same
        // run, or after a restart) keeps the length the customer chose instead of degrading to the
        // plain 5-minute charged hold. Asserted on the rebuilt body, so a `reportToJson` that drops
        // the key fails here rather than passing on `entry.report` alone.
        EndReport hour;
        hour.hasHold = true;
        hour.hold = true;
        hour.holdMinutes = 60;
        QVERIFY(outbox.put(QStringLiteral("s-choice-hour"), QStringLiteral("acct-choice"), false, hour));

        EndReport noLimit;
        noLimit.hasHold = true;
        noLimit.hold = true;
        noLimit.holdMinutes = 0;
        QVERIFY(outbox.put(QStringLiteral("s-choice-nolimit"), QStringLiteral("acct-choice"), false, noLimit));

        // 08-09 (H11, ADR-0203 AM-3): the disclosure round-trips beside the length, so a replay of this
        // End keeps the minimum the customer confirmed instead of degrading to a plain `hold: true`.
        EndReport disclosed;
        disclosed.hasHold = true;
        disclosed.hold = true;
        disclosed.holdMinutes = 10;
        disclosed.holdMinimumDisclosed = true;
        QVERIFY(outbox.put(QStringLiteral("s-choice-disclosed"), QStringLiteral("acct-choice"), false,
                           disclosed));

        EndReport legacy;
        QVERIFY(outbox.put(QStringLiteral("s-choice-legacy"), QStringLiteral("acct-choice"), false, legacy));

        const QList<EndOutbox::Entry> entries = outbox.entriesForAccount(QStringLiteral("acct-choice"));
        QCOMPARE(entries.size(), 6);
        for (const EndOutbox::Entry& entry : entries) {
            const QJsonObject body = QJsonDocument::fromJson(
                ControlPlaneClient::buildEndRequest(entry.failed, entry.report)).object();
            if (entry.sessionId == QLatin1String("s-choice-stop")) {
                QVERIFY2(entry.report.hasHold,
                         "an explicit Stop must not read back as no answer");
                QVERIFY2(!entry.report.hold, "an explicit Stop must not read back as Hold");
                QCOMPARE(body.value(QStringLiteral("hold")), QJsonValue(false));
                QVERIFY2(!body.contains(QStringLiteral("hold_minutes")),
                         "a Stop carries no hold length");
            } else if (entry.sessionId == QLatin1String("s-choice-hold")) {
                QVERIFY(entry.report.hasHold);
                QVERIFY(entry.report.hold);
                QCOMPARE(entry.report.holdMinutes, -1);
                QCOMPARE(body.value(QStringLiteral("hold")), QJsonValue(true));
                QVERIFY2(!body.contains(QStringLiteral("hold_minutes")),
                         "a hold with no chosen length must post no hold_minutes");
            } else if (entry.sessionId == QLatin1String("s-choice-hour")) {
                QVERIFY(entry.report.hasHold);
                QVERIFY(entry.report.hold);
                QCOMPARE(entry.report.holdMinutes, 60);
                QCOMPARE(body.value(QStringLiteral("hold_minutes")).toInt(), 60);
                QVERIFY2(!body.contains(QStringLiteral("hold_minimum_disclosed")),
                         "a Hold from before the disclosure must not gain it on replay");
            } else if (entry.sessionId == QLatin1String("s-choice-nolimit")) {
                QVERIFY(entry.report.hasHold);
                QVERIFY(entry.report.hold);
                QCOMPARE(entry.report.holdMinutes, 0);
                QCOMPARE(body.value(QStringLiteral("hold_minutes")).toString(),
                         QStringLiteral("no_limit"));
            } else if (entry.sessionId == QLatin1String("s-choice-disclosed")) {
                QVERIFY(entry.report.hasHold);
                QVERIFY(entry.report.hold);
                QVERIFY2(entry.report.holdMinimumDisclosed,
                         "the disclosure must survive the outbox, not read back as absent");
                QCOMPARE(entry.report.holdMinutes, 10);
                QCOMPARE(body.value(QStringLiteral("hold_minimum_disclosed")), QJsonValue(true));
                QCOMPARE(body.value(QStringLiteral("hold_minutes")).toInt(), 10);
            } else {
                QVERIFY2(!entry.report.hasHold,
                         "an older entry has no answer, and must keep replaying as legacy");
                QVERIFY2(ControlPlaneClient::buildEndRequest(entry.failed, entry.report).isEmpty(),
                         "a legacy End still posts no body");
            }
        }

        // Slice 3 journal round trip: a fresh reader classifies each written shape identically.
        // No-choice Legacy (failure or not) stays Legacy; Protected and Active keep their mode.
        const QString matrix = QStringLiteral("s-choice-matrix");
        EndReport none;
        QVERIFY(outbox.put(matrix + QStringLiteral("-legacy-ok"), QStringLiteral("acct-choice"),
                           false, none, EndDelivery::Legacy));
        QVERIFY(outbox.put(matrix + QStringLiteral("-legacy-failed"),
                           QStringLiteral("acct-choice"), true, none, EndDelivery::Legacy));
        QVERIFY(outbox.put(matrix + QStringLiteral("-protected"), QStringLiteral("acct-choice"),
                           false, none, EndDelivery::Protected));
        // The real Active writer stores the customer's explicit answer beside the marker
        // (`end_outbox.cpp`); an Active record with no answer is not a shape the writer produces.
        EndReport active;
        active.activeTerms = true;
        active.hasHold = true;
        active.hold = false;
        QVERIFY(outbox.put(matrix + QStringLiteral("-active"), QStringLiteral("acct-choice"),
                           false, active, EndDelivery::Active));
        EndOutbox fresh(dir.path());
        const QList<EndOutbox::Entry> reread =
            fresh.entriesForAccount(QStringLiteral("acct-choice"));
        const auto deliveryFor = [&](const QString& id) {
            for (const EndOutbox::Entry& entry : reread) {
                if (entry.sessionId == id) {
                    return entry.delivery;
                }
            }
            return EndDelivery::Legacy;
        };
        QVERIFY(deliveryFor(matrix + QStringLiteral("-legacy-ok")) == EndDelivery::Legacy);
        QVERIFY(deliveryFor(matrix + QStringLiteral("-legacy-failed")) == EndDelivery::Legacy);
        QVERIFY(deliveryFor(matrix + QStringLiteral("-protected")) == EndDelivery::Protected);
        QVERIFY(deliveryFor(matrix + QStringLiteral("-active")) == EndDelivery::Active);
    }

    // --- T026 / E20: a pre-stream End that the network drops is retried, not lost -------------------

    void aPreStreamEndIsRetriedUntilTheServerConfirmsIt()
    {
        const QString endPath = QStringLiteral("/api/sessions/s-stages/end");
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("CANCELLED"));
        m_fake->answerEnd(0);

        emit client.pairing()->pairingFailed(
            SeatHubFailure::local(QStringLiteral("The rig didn't finish connecting. Try again.")));

        // The blip: every attempt fails, and the End stays on disk and is posted again.
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->bodiesFor(endPath).size() >= 2, 30000);
        QVERIFY(client.hasSavedEnd());

        m_fake->answerEnd(200);
        QTRY_VERIFY_WITH_TIMEOUT(!client.hasSavedEnd(), 30000);

        // Every attempt carried the identical payload: a retry is a re-send, never a new End.
        const QList<QByteArray> bodies = m_fake->bodiesFor(endPath);
        for (const QByteArray& body : bodies) {
            QCOMPARE(body, bodies.first());
        }
        const QJsonObject sent = QJsonDocument::fromJson(bodies.first()).object();
        QCOMPARE(sent.value(QStringLiteral("failed")).toBool(), true);
        QCOMPARE(sent.value(QStringLiteral("stage")).toString(), QStringLiteral("pairing"));

        // Confirmed: nothing is posted again.
        QTest::qWait(300);
        const int confirmed = m_fake->bodiesFor(endPath).size();
        QTest::qWait(3000);
        QCOMPARE(m_fake->bodiesFor(endPath).size(), confirmed);
    }

    void anAnswerTravelsWithTheEndItWasGivenFor()
    {
        // CUST-22 / ADR-0176: the End action asks the engine's one question; the answer is emitted
        // once, carried on the End persisted before any stop, and the first POST goes out before the
        // adapter is told to stop the stream.
        const QString endPath = QStringLiteral("/api/sessions/s-live/end");
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        bool stopSawSavedEnd = false;
        engine->atStop = [&] { stopSawSavedEnd = client.hasSavedEnd(); };
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 10, 10);
        QVERIFY(!QTest::currentTestFailed());
        m_fake->answerSession(QStringLiteral("s-live"), QStringLiteral("CANCELLED"),
                              QStringLiteral("CUSTOMER_ENDED"));
        m_fake->answerEnd(200);

        QWindow owner;
        QVERIFY2(client.requestEndChoice(&owner), "the facade must ask the attached engine");
        QCOMPARE(engine->endChoiceRequests.load(), 1);
        QCOMPARE(engine->lastEndChoiceOwner, &owner);
        QVERIFY(m_fake->bodiesFor(endPath).isEmpty()); // nothing sent before an answer
        QCOMPARE(engine->stops.load(), 0);             // and the stream is still running

        emit engine->endChoiceAnswered(EndChoiceAnswer{false, -1, true});

        QTRY_VERIFY_WITH_TIMEOUT(!m_fake->bodiesFor(endPath).isEmpty(), 30000);
        QCOMPARE(m_fake->bodiesFor(endPath).first(),
                 QByteArrayLiteral("{\"active_end_confirmed\":true,\"hold\":false}"));
        QTRY_COMPARE_WITH_TIMEOUT(engine->stops.load(), 1, 15000);
        QVERIFY2(stopSawSavedEnd,
                 "the durable End must be saved before the adapter is told to stop the stream");

        // The engine's own termination after the stop: the cleanup must not claim or send a second
        // End (the attempt was already claimed by the answer).
        emit engine->sessionFinished(0);
        emit engine->readyForDeletion();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QCOMPARE(m_fake->bodiesFor(endPath).size(), 1);
        endStreaming(client, engine);
    }

    void anAnswerAfterAFailedEndDoesNotSpendTheRetryClaim()
    {
        // CUST-22 / ADR-0176 (R7 F3): the no-second-POST pin. A second answer after this attempt's
        // End already failed is dropped: it must not send another End, change the body or spend the
        // retry claim. Caveat (recorded, not a proof): the :1314 flag-first clause, the :1336
        // early return, and the retry calling `endSession` directly at :1676-1679 (the timer bypasses
        // the facade guard) mean this case passes even if the clause order were swapped.
        const QString endPath = QStringLiteral("/api/sessions/s-live/end");
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 10, 10);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-live"), QStringLiteral("CANCELLED"),
                              QStringLiteral("CUSTOMER_ENDED"));
        m_fake->answerEnd(0);

        QSignalSpy failed(client.teardown(), &TeardownController::teardownFailed);
        emit engine->endChoiceAnswered(EndChoiceAnswer{false, -1, true});
        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 15000);
        QVERIFY(client.hasSavedEnd());

        m_fake->answerEnd(200);
        const int bodiesBefore = m_fake->bodiesFor(endPath).size();
        emit engine->endChoiceAnswered(EndChoiceAnswer{false, -1, true});
        QTest::qWait(200);
        QCOMPARE(m_fake->bodiesFor(endPath).size(), bodiesBefore);

        QTRY_VERIFY_WITH_TIMEOUT(m_fake->bodiesFor(endPath).size() > bodiesBefore, 5000);
        QCOMPARE(m_fake->bodiesFor(endPath).first(),
                 QByteArrayLiteral("{\"active_end_confirmed\":true,\"hold\":false}"));
        endStreaming(client, engine);
    }

    void theAnswerHasExactlyOneReceiver()
    {
        // CUST-22 / ADR-0176 (R4 F7): the engine's one answer reaches the facade through exactly
        // one connection per attempt. A duplicate connection would adopt the same answer twice.
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 10, 10);
        QVERIFY(!QTest::currentTestFailed());
        QCOMPARE(engine->answerReceiverCount(), 1);
        endStreaming(client, engine);
    }

    void aPairingTimeAnswerNeverStartsTheStream()
    {
        // CUST-22 / ADR-0176 (R4 F1): an answer given while connecting is carried on the guarded
        // End dispatched then, and the pairing completion that arrives afterwards must not start
        // the engine the customer just ended.
        const QString endPath = QStringLiteral("/api/sessions/s-stages/end-before-stream");
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        client.session()->attachSession(engine);
        m_fake->answerEnd(200);

        emit engine->endChoiceAnswered(EndChoiceAnswer{false, -1, false});
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->bodiesFor(endPath).size() >= 1, 30000);
        QCOMPARE(engine->runs.size(), 0);

        emit client.pairing()->pairingCompleted(QStringLiteral("aa:bb:cc:dd:ee:ff"));
        QTest::qWait(300);
        QCOMPARE(engine->runs.size(), 0);
        QCOMPARE(engine->stops.load(), 0);
        QCOMPARE(m_fake->bodiesFor(endPath).first(), QByteArrayLiteral("{\"hold\":false}"));
        endStreaming(client, engine);
    }

    void anAnsweredEndDuringConnectingKeepsHomeEnding()
    {
        // CUST-22 / ADR-0176 (R7 F2, WR-32): an answer given while the engine is still connecting
        // dispatches the End and then interrupts the attempt. That interrupt must not leave Home
        // showing "ready" while the End is still on the wire; it stays "ending" until the server
        // answers, then becomes "ready".
        const QString endPath = QStringLiteral("/api/sessions/s-stages/end-before-stream");
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        client.session()->attachSession(engine);
        m_fake->answerEnd(200, QByteArrayLiteral("{\"id\":\"s-stages\",\"state\":\"CANCELLED\"}"),
                          300000);

        emit engine->endChoiceAnswered(EndChoiceAnswer{false, -1, false});
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->bodiesFor(endPath).size() >= 1, 30000);
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ending"), 15000);

        m_fake->releaseHeldEnd();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ready"), 15000);
        endStreaming(client, engine);
    }

    void anAnswerAfterAnIndependentEndIsDroppedNotAdopted()
    {
        // CUST-22 / ADR-0176 (R4 F12/R7 F4): after this attempt's independent End, a later answer is
        // not adopted; the later question goes to the Qt-owner fallback. The End POST is held open
        // through the case so the attempt keeps its control-plane session.
        const QString endPath = QStringLiteral("/api/sessions/s-live/end");
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 10, 10);
        QVERIFY(!QTest::currentTestFailed());
        m_fake->answerSession(QStringLiteral("s-live"), QStringLiteral("COMPLETED"),
                              QStringLiteral("HORIZON_REACHED"));
        m_fake->answerEnd(200, QByteArrayLiteral("{\"status\":true}"), 300000);

        QVERIFY(QMetaObject::invokeMethod(&client, "handleHorizonReached", Qt::DirectConnection));
        QTest::qWait(200);
        emit engine->readyForDeletion();
        QTest::qWait(300);
        const int stopsBefore = engine->stops.load();
        const int bodiesBefore = m_fake->bodiesFor(endPath).size();
        // Deletion detaches the engine before this signal, so the answer cannot reach the facade
        // through the engine; the Qt-owner fallback assertion below is what checks non-adoption.
        emit engine->endChoiceAnswered(EndChoiceAnswer{false, -1, false});
        QTest::qWait(300);
        QCOMPARE(engine->stops.load(), stopsBefore);
        QCOMPARE(m_fake->bodiesFor(endPath).size(), bodiesBefore);

        seathub::g_showEndChoiceCalls = 0;
        QVERIFY2(client.requestEndChoice(nullptr), "a later attempt must still be able to ask");
        // `readyForDeletion` detaches the engine from the lifecycle, so the later question is asked
        // through the Qt-owner fallback. If the late answer had been adopted, `m_endChoiceHas`
        // would return true above without ever reaching that fallback.
        QCOMPARE(seathub::g_showEndChoiceCalls, 1);
        QCOMPARE(engine->endChoiceRequests.load(), 0);
        seathub::dismissEndChoice();
        m_fake->answerEnd(200);
        endStreaming(client, engine);
    }

    void aPairingFailureDismissesTheQuestionAtOnce()
    {
        // CUST-22 / ADR-0176 (R4 F13, R5 F3): a question opened while connecting is dismissed the
        // moment the attempt ends, before the next screen can show stale options.
        seathub::g_showEndChoiceCalls = 0;
        seathub::g_dismissEndChoiceCalls = 0;
        {
            SeatHubClient client;
            beginStagedSession(client);
            QVERIFY(!QTest::currentTestFailed());
            QVERIFY(client.requestEndChoice(nullptr));
            QCOMPARE(seathub::g_showEndChoiceCalls, 1);
            const int beforeDismiss = seathub::g_dismissEndChoiceCalls;
            emit client.pairing()->pairingFailed(
                SeatHubFailure::local(QStringLiteral("The rig didn't finish connecting. Try again.")));
            QCOMPARE(seathub::g_dismissEndChoiceCalls, beforeDismiss + 1);
        }
        {
            // The other end of the same attempt: pairing completes with no engine attached (the
            // adapter's own refusal, `R6 F1`), and the question is dismissed there too.
            SeatHubClient client;
            beginStagedSession(client);
            QVERIFY(!QTest::currentTestFailed());
            QVERIFY(client.requestEndChoice(nullptr));
            const int beforeDismiss = seathub::g_dismissEndChoiceCalls;
            emit client.pairing()->pairingCompleted(QStringLiteral("aa:bb:cc:dd:ee:ff"));
            QCOMPARE(seathub::g_dismissEndChoiceCalls, beforeDismiss + 1);
        }
    }

    void aQuestionFromTheLastAttemptIsDismissedBeforeTheNextPlay()
    {
        // CUST-22 / ADR-0176 (R4 F13, R5 F3): `beginSession` dismisses a question left over from
        // the previous attempt without adopting it: no End body, no stop for the new session.
        const QString endPath = QStringLiteral("/api/sessions/s-next/end");
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        QVERIFY(client.requestEndChoice(nullptr));
        const int beforeDismiss = seathub::g_dismissEndChoiceCalls;
        const int bodiesBefore = m_fake->bodiesFor(endPath).size();

        client.beginSession(QStringLiteral("s-next"));
        QCOMPARE(seathub::g_dismissEndChoiceCalls, beforeDismiss + 1);
        QTest::qWait(200);
        QCOMPARE(m_fake->bodiesFor(endPath).size(), bodiesBefore);
    }

    void theShellCloseCoversTheWholeControlPlaneSession()
    {
        // CUST-22 / ADR-0176 (R4 F2): the close is decided for the whole control-plane session, not
        // only while `session.active` is true (which it is not while connecting). H12 / ADR-0203
        // AM-4 adds the one settled case - a seat already kept - and keeps every other close on the
        // one question. `requestShellClose()` is the single entry point the shell calls; the tests
        // that evaluate `main.qml`'s handler with the real facade prove the handler reaches it.
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        QVERIFY(!client.session()->property("active").toBool());
        const int questions = seathub::g_showEndChoiceCalls;
        bool questionOpened = false;
        QWindow* owner = nullptr;
        QVERIFY(QMetaObject::invokeMethod(&client, "requestShellClose", Qt::DirectConnection,
                                          Q_RETURN_ARG(bool, questionOpened),
                                          Q_ARG(QWindow*, owner)));
        QCOMPARE(questionOpened, true);
        QCOMPARE(seathub::g_showEndChoiceCalls, questions + 1);
    }

    /// ADR-0211 item 4a/5: an attached attempt whose strict Cancel the server confirmed has
    /// already ended, so closing asks nothing and sends nothing; the session id stays for a
    /// retried End.
    void closingAfterAConfirmedCancelClosesAtOnceWithoutAQuestion()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        m_fake->answerCancel(200);

        seathub::g_showEndChoiceCalls = 0;
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QCOMPARE(client.attachedSessionId(), QStringLiteral("s-stages"));
        QCOMPARE(seathub::g_showEndChoiceCalls, 0);

        bool questionOpened = true;
        QWindow* owner = nullptr;
        QVERIFY(QMetaObject::invokeMethod(&client, "requestShellClose", Qt::DirectConnection,
                                          Q_RETURN_ARG(bool, questionOpened),
                                          Q_ARG(QWindow*, owner)));
        QCOMPARE(questionOpened, false);
        bool accepted = false;
        QVERIFY(evaluateShellClose(client, &accepted));
        QCOMPARE(accepted, true);
        QCOMPARE(seathub::g_showEndChoiceCalls, 0);
        QCOMPARE(client.attachedSessionId(), QStringLiteral("s-stages"));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
    }

    /// LEARNINGS 592: every setter of m_sessionEnded gets its own close assertion. A pre-engine
    /// interrupt, a pre-stream engine stage failure, a terminal session read, a start-refused
    /// pairing completion and a pairing failure all end the attempt; closing asks nothing.
    void closingAfterEachEndedSetterPathClosesAtOnceWithoutAQuestion()
    {
        // 1. interrupt() before any engine (endAttachedSessionBeforeStream, setter 1596).
        {
            freshCaseStorage();
            SeatHubClient client;
            beginStagedSession(client);
            QVERIFY2(!QTest::currentTestFailed(), "interrupt pre-engine");
            seathub::g_showEndChoiceCalls = 0;
            client.interrupt();
            QCOMPARE(client.appState(), QStringLiteral("home"));
            QCOMPARE(client.attachedSessionId(), QStringLiteral("s-stages"));
            bool questionOpened = true;
            QWindow* owner = nullptr;
            QVERIFY(QMetaObject::invokeMethod(&client, "requestShellClose", Qt::DirectConnection,
                                              Q_RETURN_ARG(bool, questionOpened),
                                              Q_ARG(QWindow*, owner)));
            QCOMPARE(questionOpened, false);
            QCOMPARE(seathub::g_showEndChoiceCalls, 0);
            bool accepted = false;
            QVERIFY(evaluateShellClose(client, &accepted));
            QCOMPARE(accepted, true);
        }
        // 2. an engine stage failure while connecting (setter 5356).
        {
            freshCaseStorage();
            FakeEngineSession engine;
            SeatHubClient client;
            client.session()->attachSession(&engine);
            beginStagedSession(client);
            QVERIFY2(!QTest::currentTestFailed(), "stage failure");
            seathub::g_showEndChoiceCalls = 0;
            emit engine.stageFailed(QStringLiteral("RTSP handshake"), -1, QString());
            QCOMPARE(client.attachedSessionId(), QStringLiteral("s-stages"));
            bool questionOpened = true;
            QWindow* owner = nullptr;
            QVERIFY(QMetaObject::invokeMethod(&client, "requestShellClose", Qt::DirectConnection,
                                              Q_RETURN_ARG(bool, questionOpened),
                                              Q_ARG(QWindow*, owner)));
            QCOMPARE(questionOpened, false);
            QCOMPARE(seathub::g_showEndChoiceCalls, 0);
            bool accepted = false;
            QVERIFY(evaluateShellClose(client, &accepted));
            QCOMPARE(accepted, true);
            client.session()->attachSession(nullptr);
        }
        // 3. a terminal session frame while connecting (setter 6004).
        {
            freshCaseStorage();
            SeatHubClient client;
            beginStagedSession(client);
            QVERIFY2(!QTest::currentTestFailed(), "terminal frame");
            seathub::g_showEndChoiceCalls = 0;
            SessionInfo over = sessionIn(QStringLiteral("CANCELLED"));
            over.endReason = QStringLiteral("CUSTOMER_ENDED");
            report(client, over);
            QCOMPARE(client.attachedSessionId(), QStringLiteral("s-stages"));
            bool questionOpened = true;
            QWindow* owner = nullptr;
            QVERIFY(QMetaObject::invokeMethod(&client, "requestShellClose", Qt::DirectConnection,
                                              Q_RETURN_ARG(bool, questionOpened),
                                              Q_ARG(QWindow*, owner)));
            QCOMPARE(questionOpened, false);
            QCOMPARE(seathub::g_showEndChoiceCalls, 0);
            bool accepted = false;
            QVERIFY(evaluateShellClose(client, &accepted));
            QCOMPARE(accepted, true);
        }
        // 4. pairing completes with no engine attached (setter 6641).
        {
            freshCaseStorage();
            SeatHubClient client;
            beginStagedSession(client);
            QVERIFY2(!QTest::currentTestFailed(), "pairing completion without engine");
            seathub::g_showEndChoiceCalls = 0;
            emit client.pairing()->pairingCompleted(QStringLiteral("fixture-client"));
            QCOMPARE(client.attachedSessionId(), QStringLiteral("s-stages"));
            bool questionOpened = true;
            QWindow* owner = nullptr;
            QVERIFY(QMetaObject::invokeMethod(&client, "requestShellClose", Qt::DirectConnection,
                                              Q_RETURN_ARG(bool, questionOpened),
                                              Q_ARG(QWindow*, owner)));
            QCOMPARE(questionOpened, false);
            QCOMPARE(seathub::g_showEndChoiceCalls, 0);
            bool accepted = false;
            QVERIFY(evaluateShellClose(client, &accepted));
            QCOMPARE(accepted, true);
        }
        // 5. pairing failed while connecting (setter 6846).
        {
            freshCaseStorage();
            SeatHubClient client;
            beginStagedSession(client);
            QVERIFY2(!QTest::currentTestFailed(), "pairing failed");
            seathub::g_showEndChoiceCalls = 0;
            emit client.pairing()->pairingFailed(
                SeatHubFailure::local(QStringLiteral("The rig didn't finish connecting. Try again.")));
            QCOMPARE(client.attachedSessionId(), QStringLiteral("s-stages"));
            bool questionOpened = true;
            QWindow* owner = nullptr;
            QVERIFY(QMetaObject::invokeMethod(&client, "requestShellClose", Qt::DirectConnection,
                                              Q_RETURN_ARG(bool, questionOpened),
                                              Q_ARG(QWindow*, owner)));
            QCOMPARE(questionOpened, false);
            QCOMPARE(seathub::g_showEndChoiceCalls, 0);
            bool accepted = false;
            QVERIFY(evaluateShellClose(client, &accepted));
            QCOMPARE(accepted, true);
        }
    }

    /// While a live wait or stream is attached closing still asks; after a Cancel a fresh Play
    /// into Connecting asks again (beginSession resets the ended state).
    void closingWhileLiveStillAsksAndANewPlayAfterACancelAsksAgain()
    {
        {
            // Live wait: still asks (no engine attached: the Qt-owner question).
            SeatHubClient client;
            beginStagedSession(client);
            QVERIFY2(!QTest::currentTestFailed(), "live wait");
            const int questions = seathub::g_showEndChoiceCalls;
            bool accepted = true;
            QVERIFY(evaluateShellClose(client, &accepted));
            QCOMPARE(accepted, false);
            QCOMPARE(seathub::g_showEndChoiceCalls, questions + 1);
            seathub::dismissEndChoice();
        }
        {
            // Live stream: still asks through the attached engine.
            SeatHubClient client;
            auto* engine = new FakeEngineSession;
            WalletTicks ticks;
            beginStreaming(client, engine, &ticks, 10, 10);
            QVERIFY2(!QTest::currentTestFailed(), "live stream");
            const int engineRequests = engine->endChoiceRequests.load();
            bool accepted = true;
            QVERIFY(evaluateShellClose(client, &accepted));
            QCOMPARE(accepted, false);
            QCOMPARE(engine->endChoiceRequests.load(), engineRequests + 1);
            endStreaming(client, engine);
        }
        {
            // Cancel, then a fresh Play into Connecting: the close asks again.
            SeatHubClient client;
            beginStagedSession(client);
            QVERIFY2(!QTest::currentTestFailed(), "new play after cancel");
            m_fake->answerCancel(200);
            client.cancelConnecting(nullptr);
            QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
            QCOMPARE(client.attachedSessionId(), QStringLiteral("s-stages"));

            m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-next\"}"));
            m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                       QStringLiteral("SH-2K2XQ1")));
            m_fake->answerSession(QStringLiteral("s-next"), QStringLiteral("PREPARING"), QString(),
                                  0, QString(), QString(), QStringLiteral("fast"));
            client.start();
            QTRY_COMPARE_WITH_TIMEOUT(client.attachedSessionId(), QStringLiteral("s-next"), 15000);
            QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 15000);

            const int questions = seathub::g_showEndChoiceCalls;
            bool accepted = true;
            QVERIFY(evaluateShellClose(client, &accepted));
            QCOMPARE(accepted, false);
            QCOMPARE(seathub::g_showEndChoiceCalls, questions + 1);
            seathub::dismissEndChoice();
        }
    }

    /// After the server confirmed the customer's End, the attempt is over: closing sends no
    /// question and no second End.
    void closingAfterAConfirmedEndClosesAtOnceWithoutAQuestion()
    {
        const QString endPath = QStringLiteral("/api/sessions/s-live/end");
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 10, 10);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-live"), QStringLiteral("CANCELLED"),
                              QStringLiteral("CUSTOMER_ENDED"));
        m_fake->answerEnd(200);
        seathub::g_showEndChoiceCalls = 0;

        emit engine->endChoiceAnswered(EndChoiceAnswer{false, -1, true});
        QTRY_VERIFY_WITH_TIMEOUT(!m_fake->bodiesFor(endPath).isEmpty(), 30000);
        emit engine->sessionFinished(0);
        emit engine->readyForDeletion();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(client.attachedSessionId().isEmpty(), 15000);

        bool questionOpened = true;
        QWindow* owner = nullptr;
        QVERIFY(QMetaObject::invokeMethod(&client, "requestShellClose", Qt::DirectConnection,
                                          Q_RETURN_ARG(bool, questionOpened),
                                          Q_ARG(QWindow*, owner)));
        QCOMPARE(questionOpened, false);
        QCOMPARE(seathub::g_showEndChoiceCalls, 0);
        QCOMPARE(m_fake->bodiesFor(endPath).size(), 1);
        endStreaming(client, engine);
    }

    void everyMethodQmlCallsOnSeatHubIsPubliclyInvokable()
    {
        // 0.1.41 defect: `inControlPlaneSession()` was Q_INVOKABLE in SeatHubClient's private
        // section. QML cannot call a private invokable, so `main.qml`'s onClosing threw
        // "qrc:/gui/main.qml:44: TypeError: Property 'inControlPlaneSession' ... is not a
        // function" (recorded in the log of probe run 46466382532, a non-live run) and the close
        // guard never ran. The close-guard test above uses QMetaObject::invokeMethod, which reaches
        // private methods, so no C++ test could see it: this one reads the QML call sites instead.
        QDir dir(QCoreApplication::applicationDirPath());
        QString guiDir;
        for (int depth = 0; depth < 8; ++depth) {
            if (QFile::exists(dir.filePath(QStringLiteral("app/gui/main.qml")))) {
                guiDir = dir.filePath(QStringLiteral("app/gui"));
                break;
            }
            if (!dir.cdUp()) {
                break;
            }
        }
        QVERIFY2(!guiDir.isEmpty(), "app/gui/main.qml not found above the test binary");

        QSet<QString> called;
        QDirIterator it(guiDir, QStringList() << QStringLiteral("*.qml"), QDir::Files,
                        QDirIterator::Subdirectories);
        const QRegularExpression call(QStringLiteral("\\bseatHub\\.([A-Za-z_]\\w*)\\s*\\("));
        while (it.hasNext()) {
            const QString path = it.next();
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly)) {
                continue;
            }
            const QString text = QString::fromUtf8(file.readAll());
            for (auto match = call.globalMatch(text); match.hasNext();) {
                called.insert(match.next().captured(1));
            }
        }

        // Guard against a silently empty scan: main.qml's close handler calls this (CUST-22, then
        // H12 / ADR-0203 AM-4 moved the whole decision behind it).
        QVERIFY2(called.contains(QStringLiteral("requestShellClose")),
                 "the QML scan found no seatHub.requestShellClose() call");

        QSet<QString> publicMethods;
        const QMetaObject* meta = &SeatHubClient::staticMetaObject;
        for (int i = 0; i < meta->methodCount(); ++i) {
            const QMetaMethod method = meta->method(i);
            if (method.access() == QMetaMethod::Public
                && method.methodType() != QMetaMethod::Signal) {
                publicMethods.insert(QString::fromLatin1(method.name()));
            }
        }

        for (const QString& name : called) {
            QVERIFY2(publicMethods.contains(name),
                     qPrintable(QStringLiteral("QML calls seatHub.%1() but SeatHubClient has no "
                                               "public invokable method of that name").arg(name)));
        }
    }

    void aRefusedOpenLeavesNoQuestionPending()
    {
        // CUST-22 / ADR-0176 (R4 F16): when the engine cannot open its window the facade falls back
        // to the Qt-owner dialog; when that refuses too, QML must hear false and nothing may be
        // remembered. A refusal is not a sticky state: the next ask can still open the one question.
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        client.session()->attachSession(engine);
        const int engineCallsBefore = engine->endChoiceRequests.load();
        const int stubCallsBefore = seathub::g_showEndChoiceCalls;

        engine->refuseEndChoice = true;
        seathub::g_showEndChoiceRefuse = true;
        QVERIFY2(!client.requestEndChoice(nullptr),
                 "a refused prompt must not be reported as an open question");
        QCOMPARE(engine->endChoiceRequests.load(), engineCallsBefore + 1);
        QCOMPARE(seathub::g_showEndChoiceCalls, stubCallsBefore + 1);
        QVERIFY(!client.hasSavedEnd());

        engine->refuseEndChoice = false;
        seathub::g_showEndChoiceRefuse = false;
        QVERIFY2(client.requestEndChoice(nullptr), "a later ask must still open the question");
        QCOMPARE(engine->endChoiceRequests.load(), engineCallsBefore + 2);
        QVERIFY(!client.hasSavedEnd());
        seathub::dismissEndChoice();
        engine->deleteLater();
    }

    void anAnsweredEndThatTheServerRefusesStillExitsAndReplaysTheSameBody()
    {
        // CUST-22 / ADR-0176 / threat T-04-28: a failed End POST never keeps the customer in a
        // stream they ended. The answer is saved, the local exit happens, and the outbox replays
        // exactly the same body until the server confirms.
        const QString endPath = QStringLiteral("/api/sessions/s-live/end");
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 10, 10);
        QVERIFY(!QTest::currentTestFailed());
        m_fake->answerSession(QStringLiteral("s-live"), QStringLiteral("CANCELLED"),
                              QStringLiteral("CUSTOMER_ENDED"));
        m_fake->answerEnd(500);

        QVERIFY(client.requestEndChoice(nullptr));
        emit engine->endChoiceAnswered(EndChoiceAnswer{true, -1, true});

        QTRY_VERIFY_WITH_TIMEOUT(client.hasSavedEnd(), 30000);
        QTRY_COMPARE_WITH_TIMEOUT(engine->stops.load(), 1, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->bodiesFor(endPath).size() >= 2, 30000);
        for (const QByteArray& body : m_fake->bodiesFor(endPath)) {
            // 08-23 (B7): a fresh active Hold confirms with `active_end_confirmed` alone; the
            // retired `hold_minimum_disclosed` marker is never minted for a fresh answer.
            QCOMPARE(body, QByteArrayLiteral(
                "{\"active_end_confirmed\":true,\"hold\":true}"));
        }

        m_fake->answerEnd(200);
        QTRY_VERIFY_WITH_TIMEOUT(!client.hasSavedEnd(), 30000);
        emit engine->sessionFinished(0);
        emit engine->readyForDeletion();
        endStreaming(client, engine);
    }

    // --- T026 / ADR-0096: only observed evidence reaches the Play summary or the End text -----------

    void aStreamedPlayKeepsOnlyTheEvidenceItObserved_data()
    {
        QTest::addColumn<QStringList>("steps");
        QTest::addColumn<QString>("presentation");
        QTest::addColumn<bool>("manualObserved");
        QTest::addColumn<int>("nativeCode");

        constexpr int none = (std::numeric_limits<int>::min)();
        QTest::newRow("generic quit, nothing observed")
            << QStringList() << "unknown" << false << none;
        QTest::newRow("graceful termination code only")
            << QStringList{"code:0"} << "unknown" << false << 0;
        QTest::newRow("native no-video-traffic")
            << QStringList{"code:-100"} << "connection_lost" << false << -100;
        QTest::newRow("native early termination alone is not supported loss evidence")
            << QStringList{"code:-102"} << "unknown" << false << -102;
        QTest::newRow("native no-video-frame")
            << QStringList{"code:-101"} << "connection_lost" << false << -101;
        QTest::newRow("control connection broke")
            << QStringList{"code:-1"} << "connection_lost" << false << -1;
        QTest::newRow("broken control connection then manual End keeps the fault")
            << QStringList{"code:-1", "manual"} << "connection_lost" << true << -1;
        QTest::newRow("manual End then a broken control connection is not a fault")
            << QStringList{"manual", "code:-1"} << "unknown" << true << none;
        QTest::newRow("native fault then manual End keeps the fault")
            << QStringList{"code:-100", "manual"} << "connection_lost" << true << -100;
        QTest::newRow("native early termination then manual End stays unknown")
            << QStringList{"code:-102", "manual"} << "unknown" << true << -102;
        QTest::newRow("manual End then a later code is not a fault")
            << QStringList{"manual", "code:-102"} << "unknown" << true << none;
        QTest::newRow("manual End only")
            << QStringList{"manual"} << "unknown" << true << none;
        QTest::newRow("protected content is not a lost connection")
            << QStringList{"code:-103"} << "unknown" << false << -103;
    }

    void aStreamedPlayKeepsOnlyTheEvidenceItObserved()
    {
        QFETCH(QStringList, steps);
        QFETCH(QString, presentation);
        QFETCH(bool, manualObserved);
        QFETCH(int, nativeCode);
        constexpr int none = (std::numeric_limits<int>::min)();
        const QString endPath = QStringLiteral("/api/sessions/s-stages/end");

        auto* engine = new FakeEngineSession;
        {
            SeatHubClient client;
            beginStagedSession(client);
            QVERIFY(!QTest::currentTestFailed());
            client.teardown()->setVerifyIntervalMs(1);
            // Started after sign-in: the shipper is only open to a Play once the client is home.
            PlayCapture capture;
            client.session()->attachSession(engine);
            client.session()->start(nullptr);
            // The poll's own read must not end the Play before the scripted evidence arrives.
            PairingController* pairing = client.pairing();
            QMetaObject::invokeMethod(
                pairing, [pairing]() { pairing->cancel(); }, Qt::BlockingQueuedConnection);
            emit engine->connectionStarted();
            QCOMPARE(client.appState(), QStringLiteral("streaming"));

            m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("COMPLETED"),
                                  QStringLiteral("CUSTOMER_ENDED"), 15);
            for (const QString& step : steps) {
                if (step == QLatin1String("manual")) {
                    client.interrupt();
                }
                else {
                    emitConnectionTerminated(step.mid(5).toInt());
                }
            }

            QSignalSpy completed(client.teardown(), &TeardownController::teardownCompleted);
            emit engine->readyForDeletion();
            emit engine->readyForDeletion();  // repeated cleanup
            QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 15000);
            QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
            QTRY_COMPARE_WITH_TIMEOUT(capture.named(QStringLiteral("play.summary")).size(), 1, 10000);

            const ShippedLine summary = capture.named(QStringLiteral("play.summary")).first();
            QCOMPARE(summary.attrs.value("end_presentation").toString(), presentation);
            QCOMPARE(summary.attrs.contains("manual_end_observed"), manualObserved);
            if (nativeCode == none) {
                QVERIFY(!summary.attrs.contains("native_fault_code"));
            }
            else {
                QCOMPARE(summary.attrs.value("native_fault_code").toInt(), nativeCode);
            }

            // The End the server saw is the unchanged one: no new field carries the presentation or
            // an intent, and cleanup answering 200 is not evidence of anything.
            QTRY_COMPARE_WITH_TIMEOUT(m_fake->bodiesFor(endPath).size(), 1, 15000);
            const QJsonObject sent = QJsonDocument::fromJson(m_fake->bodyFor(endPath)).object();
            QVERIFY(!sent.contains(QStringLiteral("end_presentation")));
            QVERIFY(!sent.contains(QStringLiteral("manual")));
            QVERIFY(!sent.contains(QStringLiteral("intent")));
            QCOMPARE(sent.value(QStringLiteral("failed")).toBool(), false);

            if (presentation == QLatin1String("connection_lost")) {
                // The whole sentence, so a missing or fixed charge fails: the session's own 15
                // billed minutes, in mono. It names no side, because either end can break.
                QTRY_COMPARE_WITH_TIMEOUT(
                    client.endReasonText(),
                    QStringLiteral("The connection to the rig was lost, so the session ended. "
                                   "You were charged for <font face=\"Geist Mono\">15</font> "
                                   "minutes."),
                    10000);
            }
            else {
                // A raw CUSTOMER_ENDED never claims who ended it. The text is set by the async
                // session read after teardown, so wait on that effect itself.
                QTRY_COMPARE_WITH_TIMEOUT(
                    client.endReasonText(),
                    QStringLiteral("The session ended. Unused minutes stay in your account."),
                    10000);
            }
            QCOMPARE(capture.named(QStringLiteral("play.summary")).size(), 1);

            client.session()->attachSession(nullptr);
        }
        delete engine;
    }

    // T075 / F5: the shared counterexample of the server's
    // `test_absent_ambiguous_or_generic_evidence_is_unknown_never_manual` (tests/test_end_outcomes.py):
    // completed CUSTOMER_ENDED, stage streaming, engine_error -102 and no independent supported loss
    // evidence is `unknown`. ADR-0096 / timeline.py limit native loss to {-100, -101}, so the client
    // must not present -102 alone as `connection_lost`.
    void nativeMinus102MatchesServerUnknown()
    {
        const QString endPath = QStringLiteral("/api/sessions/s-stages/end");

        auto* engine = new FakeEngineSession;
        {
            SeatHubClient client;
            beginStagedSession(client);
            QVERIFY(!QTest::currentTestFailed());
            client.teardown()->setVerifyIntervalMs(1);
            PlayCapture capture;
            client.session()->attachSession(engine);
            client.session()->start(nullptr);
            PairingController* pairing = client.pairing();
            QMetaObject::invokeMethod(
                pairing, [pairing]() { pairing->cancel(); }, Qt::BlockingQueuedConnection);
            emit engine->connectionStarted();
            QCOMPARE(client.appState(), QStringLiteral("streaming"));

            m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("COMPLETED"),
                                  QStringLiteral("CUSTOMER_ENDED"), 15);
            emitConnectionTerminated(-102);

            QSignalSpy completed(client.teardown(), &TeardownController::teardownCompleted);
            emit engine->readyForDeletion();
            QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 15000);
            QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
            QTRY_COMPARE_WITH_TIMEOUT(capture.named(QStringLiteral("play.summary")).size(), 1, 10000);

            // The observed native code is still recorded as the first native evidence, but it is not
            // supported loss evidence, so the presentation is unknown.
            const ShippedLine summary = capture.named(QStringLiteral("play.summary")).first();
            QCOMPARE(summary.attrs.value("end_presentation").toString(), QStringLiteral("unknown"));
            QCOMPARE(summary.attrs.value("native_fault_code").toInt(), -102);
            QVERIFY(!summary.attrs.contains("manual_end_observed"));

            // The final text never claims a lost connection.
            QTRY_COMPARE_WITH_TIMEOUT(
                client.endReasonText(),
                QStringLiteral("The session ended. Unused minutes stay in your account."), 10000);

            // The outbound End is the unchanged ordinary one: sent once, not failed, no new field.
            QTRY_COMPARE_WITH_TIMEOUT(m_fake->bodiesFor(endPath).size(), 1, 15000);
            const QJsonObject sent = QJsonDocument::fromJson(m_fake->bodyFor(endPath)).object();
            QVERIFY(!sent.contains(QStringLiteral("end_presentation")));
            QVERIFY(!sent.contains(QStringLiteral("manual")));
            QVERIFY(!sent.contains(QStringLiteral("intent")));
            QVERIFY(!sent.contains(QStringLiteral("engine_error")));
            QCOMPARE(sent.value(QStringLiteral("failed")).toBool(), false);
            QCOMPARE(capture.named(QStringLiteral("play.summary")).size(), 1);

            client.session()->attachSession(nullptr);
        }
        delete engine;
    }

    void aSecondPlayDoesNotInheritTheFirstPlaysEvidence()
    {
        auto* engine = new FakeEngineSession;
        {
            SeatHubClient client;
            beginStagedSession(client);
            QVERIFY(!QTest::currentTestFailed());
            client.teardown()->setVerifyIntervalMs(1);
            PlayCapture capture;
            client.session()->attachSession(engine);
            client.session()->start(nullptr);
            PairingController* pairing = client.pairing();
            QMetaObject::invokeMethod(
                pairing, [pairing]() { pairing->cancel(); }, Qt::BlockingQueuedConnection);
            emit engine->connectionStarted();
            emitConnectionTerminated(-102);
            m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("COMPLETED"),
                                  QStringLiteral("CUSTOMER_ENDED"), 15);
            QSignalSpy completed(client.teardown(), &TeardownController::teardownCompleted);
            emit engine->readyForDeletion();
            QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 15000);
            QTRY_COMPARE_WITH_TIMEOUT(capture.named(QStringLiteral("play.summary")).size(), 1, 10000);
            client.session()->attachSession(nullptr);

            // The next Play, outside-cancelled while connecting, carries none of the first one's code.
            m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                       QStringLiteral("SH-2K2XQ1")));
            client.beginSession(QStringLiteral("s-second"));
            QCOMPARE(client.appState(), QStringLiteral("connecting"));
            SessionInfo over = sessionIn(QStringLiteral("COMPLETED"), QStringLiteral("s-second"));
            over.endReason = QStringLiteral("CUSTOMER_ENDED");
            report(client, over);
            QTRY_COMPARE_WITH_TIMEOUT(capture.named(QStringLiteral("play.summary")).size(), 2, 10000);

            const ShippedLine second = capture.named(QStringLiteral("play.summary")).last();
            QCOMPARE(second.attrs.value("end_presentation").toString(), QStringLiteral("cancelled"));
            QVERIFY(!second.attrs.contains("native_fault_code"));
            QVERIFY(!second.attrs.contains("manual_end_observed"));
        }
        delete engine;
    }

    // --- T026 / E16: an outside cancel while connecting is neutral, never the failure screen --------

    void anOutsideCancelWhileConnectingIsNeutral()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        PlayCapture capture;
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("CANCELLED"),
                              QStringLiteral("CUSTOMER_ENDED"));

        SessionInfo over = sessionIn(QStringLiteral("COMPLETED"));
        over.endReason = QStringLiteral("CUSTOMER_ENDED");
        report(client, over);

        QVERIFY(!client.connectFailed());
        QCOMPARE(client.appState(), QStringLiteral("home"));
        QCOMPARE(client.endReasonText(), QStringLiteral("Cancelled. You were not charged."));

        QTRY_COMPARE_WITH_TIMEOUT(capture.named(QStringLiteral("play.summary")).size(), 1, 10000);
        const ShippedLine summary = capture.named(QStringLiteral("play.summary")).first();
        QCOMPARE(summary.attrs.value("outcome").toString(), QStringLiteral("cancelled"));
        QCOMPARE(summary.attrs.value("end_presentation").toString(), QStringLiteral("cancelled"));
        QVERIFY(!summary.attrs.contains("manual_end_observed"));
        QVERIFY(!summary.attrs.contains("native_fault_code"));

        // The End still goes up once, as the failed-start End it always was.
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->bodiesFor(QStringLiteral("/api/sessions/s-stages/end")).size() >= 1, 15000);
        const QJsonObject sent = QJsonDocument::fromJson(
            m_fake->bodyFor(QStringLiteral("/api/sessions/s-stages/end"))).object();
        QCOMPARE(sent.value(QStringLiteral("failed")).toBool(), true);
        QCOMPARE(sent.value(QStringLiteral("stage")).toString(), QStringLiteral("connecting"));
    }

    // --- D-18 (08-04): a window that was still waiting steps aside quietly ----------------------

    void aReplacedWaitingWindowGoesHomeQuietly()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);

        // The customer pressed Resume in a second window: the server ended this one's session with
        // its own reason while this window was still waiting (no engine, no stream).
        SessionInfo over = sessionIn(QStringLiteral("CANCELLED"));
        over.endReason = QStringLiteral("REPLACED_BY_PLAY");
        report(client, over);

        QVERIFY(!client.connectFailed());
        QCOMPARE(client.appState(), QStringLiteral("home"));
        QCOMPARE(client.endReasonText(), QString());
        QVERIFY(client.failure().value(QStringLiteral("error")).toString().isEmpty());
        // The server already ended it with its own reason, so this window posts no second End: a
        // replaced session is never relabelled a failed start.
        QTest::qWait(150);
        QVERIFY(!m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-stages/end")));
    }

    void aSeatHeldSessionLeavesTheWaitingWindowOnHome()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);

        SessionInfo over = sessionIn(QStringLiteral("CANCELLED"));
        over.endReason = QStringLiteral("SEAT_HELD");
        report(client, over);

        QVERIFY(!client.connectFailed());
        QCOMPARE(client.appState(), QStringLiteral("home"));
        // copy.md § Session end reasons: `SEAT_HELD` carries no bespoke sentence - what the customer
        // sees is the converted return hold on Home, not an ended-session line.
        QCOMPARE(client.endReasonText(), QString());
        QTest::qWait(150);
        QVERIFY(!m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-stages/end")));
    }

    void aStageFailureReportsItsEngineCodeAndPorts()
    {
        auto* engine = new FakeEngineSession;
        {
            SeatHubClient client;
            client.session()->attachSession(engine);
            beginStagedSession(client);
            QVERIFY(!QTest::currentTestFailed());
            client.teardown()->setVerifyIntervalMs(1);
            m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("CANCELLED"));

            QTemporaryDir spoolDir;
            QVERIFY(spoolDir.isValid());
            QMutex captureMutex;
            QList<ShippedLine> captured;
            LogShipper::instance().setSpoolDirectoryForTests(spoolDir.path());
            LogShipper::instance().start([&captureMutex, &captured](const ShippedLine& line) {
                QMutexLocker lock(&captureMutex);
                captured.append(line);
                return true;
            });
            LogShipper::instance().setCanShip(true);
            StopShipperOnScopeExit stopGuard;

            emit engine->stageStarting(QStringLiteral("RTSP handshake"));
            emit engine->stageFailed(QStringLiteral("RTSP handshake"), -102,
                                     QStringLiteral("UDP 47998"));

            QVERIFY(client.connectFailed());
            QTRY_VERIFY_WITH_TIMEOUT(
                m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-stages/end")), 15000);
            const QJsonObject sent = QJsonDocument::fromJson(
                m_fake->bodyFor(QStringLiteral("/api/sessions/s-stages/end"))).object();
            QCOMPARE(sent.value(QStringLiteral("failed")).toBool(), true);
            // D-11: the stage is `connecting` here, not the engine's own stage name - pairing
            // already succeeded for the engine to have started at all.
            QCOMPARE(sent.value(QStringLiteral("stage")).toString(), QStringLiteral("connecting"));
            QCOMPARE(sent.value(QStringLiteral("engine_stage")).toString(),
                     QStringLiteral("RTSP handshake"));
            QCOMPARE(sent.value(QStringLiteral("engine_error")).toInt(), -102);
            QCOMPARE(sent.value(QStringLiteral("failing_ports")).toString(),
                     QStringLiteral("UDP 47998"));
            // ADR-0104: no port test was relayed for this Play, so the End carries no `port_test`.
            QVERIFY(!sent.contains(QStringLiteral("port_test")));
            const auto playStepCount = [&captureMutex, &captured]() {
                QMutexLocker lock(&captureMutex);
                return std::count_if(captured.cbegin(), captured.cend(),
                    [](const ShippedLine& line) {
                        return line.body == QLatin1String("play.step");
                    });
            };
            QTRY_COMPARE_WITH_TIMEOUT(playStepCount(), 1, 15000);
            LogShipper::instance().stop();
            QMutexLocker lock(&captureMutex);
            const auto record = std::find_if(captured.cbegin(), captured.cend(),
                [](const ShippedLine& line) { return line.body == QLatin1String("play.step"); });
            QVERIFY(record != captured.cend());
            QCOMPARE(std::count_if(captured.cbegin(), captured.cend(),
                [](const ShippedLine& line) { return line.body == QLatin1String("play.step"); }), 1);
            QCOMPARE(record->attrs.value(QStringLiteral("step")).toString(),
                     QStringLiteral("engine_connect"));
            QCOMPARE(record->attrs.value(QStringLiteral("failure_class")).toString(),
                     QStringLiteral("rtsp_handshake"));
            QCOMPARE(sent.value(QStringLiteral("attempt_step")).toString(),
                     QStringLiteral("engine_connect"));
            // ADR-0091 supersedes D-51 for the sentence: Moonlight's own stage text is shown as
            // given, and the stage name also rides the diagnostic end body the server sees.
            QVERIFY(client.stalledReasonPlain());

            client.session()->attachSession(nullptr);
        }
        delete engine;
    }

    void aNoVideoFrameFailureEmitsTheStreamStepClass()
    {
        auto* engine = new FakeEngineSession;
        {
            SeatHubClient client;
            client.session()->attachSession(engine);
            beginStagedSession(client);
            QVERIFY(!QTest::currentTestFailed());
            emit engine->connectionStarted();
            QVERIFY(!client.attachedSessionId().isEmpty());

            QTemporaryDir spoolDir;
            QVERIFY(spoolDir.isValid());
            QMutex captureMutex;
            QList<ShippedLine> captured;
            LogShipper::instance().setSpoolDirectoryForTests(spoolDir.path());
            LogShipper::instance().start([&captureMutex, &captured](const ShippedLine& line) {
                QMutexLocker lock(&captureMutex);
                captured.append(line);
                return true;
            });
            LogShipper::instance().setCanShip(true);
            StopShipperOnScopeExit stopGuard;

            emitConnectionTerminated(-101);
            emit engine->displayLaunchError(QStringLiteral("fixture-only engine error text"));

            const auto playStepCount = [&captureMutex, &captured]() {
                QMutexLocker lock(&captureMutex);
                return std::count_if(captured.cbegin(), captured.cend(),
                    [](const ShippedLine& line) {
                        return line.body == QLatin1String("play.step");
                    });
            };
            QTRY_COMPARE_WITH_TIMEOUT(playStepCount(), 1, 15000);

            QMutexLocker lock(&captureMutex);
            const auto record = std::find_if(captured.cbegin(), captured.cend(),
                [](const ShippedLine& line) { return line.body == QLatin1String("play.step"); });
            QVERIFY(record != captured.cend());
            QCOMPARE(record->attrs.value(QStringLiteral("step")).toString(),
                     QStringLiteral("stream"));
            QCOMPARE(record->attrs.value(QStringLiteral("failure_class")).toString(),
                     QStringLiteral("no_video_frame"));
        }
        delete engine;
    }

    void theFailureScreenShowsTheServersBlameAndReference()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);

        // The client's own best guess, shown at once when connecting stopped.
        emit client.pairing()->pairingFailed(
            SeatHubFailure::local(QStringLiteral("The rig didn't finish connecting. Try again.")));
        QVERIFY(client.connectFailed());

        // The server's verdict, arriving on the terminal read teardown ends on: this exact
        // CONNECT_FAILED ending, blamed on the connection, with the server's own reference.
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("CANCELLED"),
                             QStringLiteral("CONNECT_FAILED"), 0, QStringLiteral("connection"),
                             QStringLiteral("SH-4F7KQ2"));

        QTRY_COMPARE_WITH_TIMEOUT(
            client.failure().value(QStringLiteral("error")).toString(),
            QStringLiteral("Your connection couldn't reach the rig, so the stream didn't start. "
                           "You were not charged."),
            15000);
        QCOMPARE(client.reference(), QStringLiteral("SH-4F7KQ2"));
        // The view still reads the same two properties `ConnectingScreen.qml` renders.
        QCOMPARE(client.stalledReasonText(),
                 QStringLiteral("Your connection couldn't reach the rig, so the stream didn't start. "
                                "You were not charged."));
    }

    void aSecondFailureDoesNotEndTwice()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        // Kept ENDING (never terminal) for the whole test: the guard - not a lucky race against
        // the verify poll reaching a terminal read - is what keeps the second failure from
        // starting its own `/end`.
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("ENDING"));

        emit client.pairing()->pairingFailed(SeatHubFailure::local(QStringLiteral("first")));
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-stages/end")), 15000);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-stages/end")), 1);

        emit client.pairing()->pairingFailed(SeatHubFailure::local(QStringLiteral("second")));
        QTest::qWait(200);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-stages/end")), 1);
    }

    // --- D-05/C4a: a late pairing result cannot hijack the customer's next session (06.6-18) --------

    void aLateHostFromACancelledSessionIsIgnored()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        // "Cancelled": the same D-05/C3 path Cancel-before-the-engine uses (06.6-23). `m_sessionId`
        // is left attached to `s-stages` by `interrupt()` itself (it never clears it) until a fresh
        // Play attaches a different one, exactly the window a late host from the old handshake would
        // otherwise land in.
        client.interrupt();
        client.beginSession(QStringLiteral("s-fresh"));

        const int before = g_engineCreateCalls;
        const bool invoked = QMetaObject::invokeMethod(
            &client, "handleHostResolved", Q_ARG(QString, QStringLiteral("s-stages")),
            Q_ARG(PairedHostPtr, std::make_shared<PairedHost>()));
        QVERIFY2(invoked, "handleHostResolved must accept the session id it is resolving for");

        // The stale session's own late host never reaches the engine seam at all - it is dropped
        // before `MoonlightEngineSession::create()` is ever called, not merely failed closed the
        // ordinary way once there.
        QCOMPARE(g_engineCreateCalls, before);
    }

    // 06.6-REVIEW CR-01: a late host from a session Cancel already ended, with NO fresh Play in
    // between, must be dropped too. Unlike `aLateHostFromACancelledSessionIsIgnored()` above -
    // where a fresh `beginSession("s-fresh")` changes `m_sessionId` and the id check alone catches
    // the stale host - `interrupt()`'s pre-engine Cancel branch never clears `m_sessionId` at all
    // (only `setAttachedSessionEnded(true)` runs). A late `hostResolved` for that SAME session id
    // must still be refused, or a live engine attaches to a session the server has already been
    // told is over (CR-01).
    void aLateHostFromTheSameCancelledSessionIsIgnored()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        client.interrupt();
        QCOMPARE(client.appState(), QStringLiteral("home"));

        const int before = g_engineCreateCalls;
        const bool invoked = QMetaObject::invokeMethod(
            &client, "handleHostResolved", Q_ARG(QString, QStringLiteral("s-stages")),
            Q_ARG(PairedHostPtr, std::make_shared<PairedHost>()));
        QVERIFY2(invoked, "handleHostResolved must accept the session id it is resolving for");

        // Still the same session id as before Cancel - the id check alone would let this through.
        // `m_sessionEnded` is what must drop it: no engine is ever built for it.
        QCOMPARE(g_engineCreateCalls, before);
    }

    void aHostForTheAttachedSessionIsUsed()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        const int before = g_engineCreateCalls;
        const bool invoked = QMetaObject::invokeMethod(
            &client, "handleHostResolved", Q_ARG(QString, QStringLiteral("s-stages")),
            Q_ARG(PairedHostPtr, std::make_shared<PairedHost>()));
        QVERIFY2(invoked, "handleHostResolved must accept the session id it is resolving for");

        // A host resolved for the session actually attached is used as today: the facade goes on to
        // try building the engine from it.
        QCOMPARE(g_engineCreateCalls, before + 1);
    }

    // --- D-05/C3: Cancel before the engine ends the session and goes Home (06.6-23) ----------------

    void cancelBeforeEngineEndsTheSession()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("CANCELLED"));

        client.interrupt();

        // Cancel is not a failure: it returns Home at once, without waiting on the network - a
        // customer stuck on this screen while the server answers is exactly what T-06.6-49 exists
        // to close (`screens.md` §24).
        QCOMPARE(client.appState(), QStringLiteral("home"));
        QVERIFY(!client.connectFailed());

        // The pairing poll actually stops - it does not keep failing quietly in the background.
        QTRY_COMPARE_WITH_TIMEOUT(client.pairing()->state(), QStringLiteral("idle"), 15000);

        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-stages/end")), 15000);
        QCOMPARE(m_fake->bodyFor(QStringLiteral("/api/sessions/s-stages/end")),
                 QByteArrayLiteral("{}"));
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-stages/end")), 1);
    }

    void cancelWhileStreamingIsUnchanged()
    {
        auto* engine = new FakeEngineSession;
        {
            SeatHubClient client;
            client.session()->attachSession(engine);

            // The local path (no access token) is the one place this suite can make
            // `SessionLifecycle::start()` genuinely run the attached engine, so `session()->active()`
            // is really true here - not the `emit engine->connectionStarted()` shortcut most
            // streaming-state tests use, which never touches `m_active` at all.
            client.start();
            QCOMPARE(client.session()->active(), true);
            emit engine->connectionStarted();
            QCOMPARE(client.appState(), QStringLiteral("streaming"));

            client.interrupt();

            // D-05/C3: the engine is active, so Cancel keeps today's quit-key path - it pushes the
            // interrupt and posts nothing itself; the appState only moves once the engine's own
            // teardown sequence (`readyForDeletion`) says so, never fast-forwarded to Home the way
            // the not-yet-active branch above is.
            QCOMPARE(engine->interrupts.load(), 1);
            QCOMPARE(client.appState(), QStringLiteral("streaming"));

            emit engine->sessionFinished(0);
            emit engine->readyForDeletion();
            QCOMPARE(client.appState(), QStringLiteral("signed_out"));

            client.session()->attachSession(nullptr);
        }
        delete engine;
    }

    // --- D-05/C4/C5: Try again is always a fresh Play; Resume only after the stream started --------

    void tryAgainIsAFreshPlay()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        // The old session's own teardown (from the pairing failure, C2) must still be in flight
        // when `retry()` runs, or this never observes `retryBusy` - it would just find the session
        // already gone.
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("ENDING"));

        emit client.pairing()->pairingFailed(SeatHubFailure::local(QStringLiteral("failed")));
        QVERIFY(client.connectFailed());

        client.retry();
        QVERIFY2(client.retryBusy(), "Try again waits for the old session's own teardown (C4)");
        QVERIFY(!client.connectFailed());

        // While the old session is still ENDING, no fresh Play has gone out.
        QTest::qWait(100);
        QVERIFY(client.retryBusy());
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions")), 0);

        // A second Play pressed during the wait must not race the one `retry()` already promised -
        // it would otherwise post a second `POST /api/sessions`, which the old session's own
        // teardown (arriving after) would then tear back down as though it had never streamed.
        client.start();
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions")), 0);
        QVERIFY(client.retryBusy());

        // The old session reaches CANCELLED (D-05/D-23): the wait ends and a fresh Play goes out.
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-fresh\"}"));
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("CANCELLED"));

        QTRY_VERIFY_WITH_TIMEOUT(!client.retryBusy(), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->requestPaths().count(QStringLiteral("/api/sessions")), 1,
                                  15000);
        // The request is counted before its reply moves the app on, so wait on the state itself.
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 15000);
        // Pairing polls the NEW session, never the old one again - proof this was a fresh Play,
        // never a reattachment (which would have addressed "s-stages").
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-fresh/pairing")), 15000);
    }

    // --- D-05/C4/C7: Play ends a never-streamed attached session first, same as Try again ---------

    void playAfterANeverStreamedSessionEndsItFirst()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);

        // C2's own end attempt cannot reach the server (C7): the session stays attached and its
        // teardown claim is released, ready for the next attempt to ask again.
        m_fake->answerEnd(0);
        QSignalSpy failed(client.teardown(), &TeardownController::teardownFailed);
        emit client.pairing()->pairingFailed(SeatHubFailure::local(QStringLiteral("failed")));
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-stages/end")), 15000);
        // The claim is released by the facade's handler of this failure on this thread. That
        // connection is older than the spy's, so its queued call is posted before the spy counts;
        // run it, or `start()` below can find the claim still spent and never ask a second time.
        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 15000);
        QCoreApplication::processEvents();
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-stages/end")), 1);
        QVERIFY(!client.retryBusy());

        // Back to home, then Play - not Try again. This is C4's second half.
        client.dismissError();
        QCOMPARE(client.appState(), QStringLiteral("home"));

        m_fake->answerEnd(200);
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("ENDING"));
        client.start();
        QVERIFY2(client.retryBusy(), "Play ends the never-streamed session first (C4/C7)");
        QTRY_COMPARE_WITH_TIMEOUT(
            m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-stages/end")), 2, 15000);

        // While the old session is still ENDING, no fresh Play has gone out.
        QTest::qWait(100);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions")), 0);

        // The old session reaches CANCELLED: the wait ends and a fresh Play goes out.
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-fresh\"}"));
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("CANCELLED"));

        QTRY_VERIFY_WITH_TIMEOUT(!client.retryBusy(), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->requestPaths().count(QStringLiteral("/api/sessions")), 1,
                                  15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-fresh/pairing")), 15000);
    }

    void tryAgainShowsBusyUntilTheOldSessionEnds()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("ENDING"));

        emit client.pairing()->pairingFailed(SeatHubFailure::local(QStringLiteral("failed")));
        QVERIFY(client.connectFailed());
        // C2's own end for the pairing failure must actually have reached the network thread
        // before `retry()` runs, or the count below observes zero requests by pure timing luck
        // rather than proving anything about `retry()` itself.
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-stages/end")), 15000);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-stages/end")), 1);

        client.retry();
        QVERIFY2(client.retryBusy(), "Try again shows busy from the very first press");
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-stages/end")), 1);

        // A second Try again press while the old session is still ending must post nothing.
        client.retry();
        QVERIFY(client.retryBusy());
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-stages/end")), 1);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions")), 0);

        // The old session reaches its terminal read: the busy state clears and a fresh Play goes out.
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-fresh-2\"}"));
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("CANCELLED"));

        QTRY_VERIFY_WITH_TIMEOUT(!client.retryBusy(), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->requestPaths().count(QStringLiteral("/api/sessions")), 1,
                                  15000);
    }

    // `TeardownController::cancel()` (what `signOut()` calls) emits neither `teardownCompleted` nor
    // `teardownFailed` - a `retry()` wait abandoned by a sign-out must still clear `retryBusy`
    // itself, or the NEXT, unrelated session's ordinary teardown would find it still set and fire
    // an unrequested fresh Play for a customer who is no longer signed in.
    void signOutDuringTheWaitClearsRetryBusy()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("ENDING"));

        emit client.pairing()->pairingFailed(SeatHubFailure::local(QStringLiteral("failed")));
        client.retry();
        QVERIFY(client.retryBusy());

        client.signOut();
        QVERIFY2(!client.retryBusy(), "a sign-out mid-wait must not leave the flag stuck");
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("signed_out"), 15000);
    }

    // UD-04 R14, RS01 (SC2): there is no customer Resume. A process that dies mid-session leaves the
    // session with the server; the relaunched app, signed in again, offers Play only, reattaches
    // nothing, and a Play it makes meets the server's own refusal for the session still held.
    void noCustomerResumeAfterRestart()
    {
        const QString sentence = QStringLiteral("The server's own sentence about the session it holds.");

        // Process one: the stream starts, then the process dies before anything ends the session.
        {
            auto* engine = new FakeEngineSession;
            {
                SeatHubClient first;
                first.session()->attachSession(engine);
                beginStagedSession(first);
                QVERIFY(!QTest::currentTestFailed());
                emit engine->connectionStarted();
                QCOMPARE(first.appState(), QStringLiteral("streaming"));
                QCOMPARE(first.attachedSessionId(), QStringLiteral("s-stages"));
                first.session()->attachSession(nullptr);
            }
            delete engine;
            m_fake = nullptr;
        }

        // Process two: the same customer signs in again (a stored credential restores it).
        SeatHubClient second;
        reachHome(second, 90);
        QVERIFY(!QTest::currentTestFailed());
        QCOMPARE(second.appState(), QStringLiteral("home"));
        QVERIFY2(second.attachedSessionId().isEmpty(), "a restart reattaches no session");

        // Play is the only way on, and the server still holds the earlier session.
        m_fake->answerPlay(409, playRefusalBody(sentence, QStringLiteral("SH-4F7KQ2"),
                                                QStringLiteral("USER_HAS_NONTERMINAL_SESSION")));
        second.start();
        QTRY_COMPARE_WITH_TIMEOUT(second.homeStatus(), QStringLiteral("refused"), 15000);
        QCOMPARE(second.appState(), QStringLiteral("home"));

        // LK01: the server's own sentence and reference, unchanged, on Home.
        QCOMPARE(second.failure().value(QStringLiteral("error")).toString(), sentence);
        QCOMPARE(second.reference(), QStringLiteral("SH-4F7KQ2"));

        // A NEW session was asked for, once. Nothing addressed the earlier one: no pairing, no read,
        // no end - a session route would show here, and none does.
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions")), 1);
        for (const QString& path : m_fake->requestPaths()) {
            // T063 / ADR-0105: the dead process left its evidence capsule on disk, and the next
            // sign-in delivers it. That upload only hands the server the earlier run's record; it
            // addresses no pairing, read or end of the session and attaches nothing. It is the one
            // session route allowed here, and only for exactly that session.
            if (path == QStringLiteral("/api/sessions/s-stages/evidence")) {
                continue;
            }
            QVERIFY2(!path.startsWith(QStringLiteral("/api/sessions/")), qPrintable(path));
        }
        QVERIFY(second.attachedSessionId().isEmpty());
    }

    // The same rule inside one process: a streamed session whose end could not reach the server is
    // still held there, and Play asks for a new session instead of picking it up again.
    void playNeverReattachesAStreamedSessionTheServerStillHolds()
    {
        const QString sentence = QStringLiteral("The server's own sentence about the session it holds.");
        auto* engine = new FakeEngineSession;
        {
            SeatHubClient client;
            client.session()->attachSession(engine);
            beginStagedSession(client);
            QVERIFY(!QTest::currentTestFailed());
            client.teardown()->setVerifyIntervalMs(1);
            emit engine->connectionStarted();
            QCOMPARE(client.appState(), QStringLiteral("streaming"));

            // The stream ends and the end cannot reach the server: the session stays held there.
            m_fake->answerEnd(0);
            QSignalSpy failed(client.teardown(), &TeardownController::teardownFailed);
            emit engine->readyForDeletion();
            QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 15000);
            QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
            // C-ENDING: the End could not be confirmed, so the durable record stands and Home shows
            // the ending state (Play not ready) instead of an error screen.
            QCOMPARE(client.homeStatus(), QStringLiteral("ending"));
            // C-ENDING: Play is not ready while the End is unconfirmed. Once the server confirms it,
            // Play asks for a new session of its own.
            m_fake->answerEnd(200);
            QTRY_VERIFY_WITH_TIMEOUT(!client.hasSavedEnd(), 15000);
            client.dismissError();
            QCOMPARE(client.appState(), QStringLiteral("home"));
            QCOMPARE(client.attachedSessionId(), QStringLiteral("s-stages"));

            m_fake->answerPlay(409, playRefusalBody(sentence, QStringLiteral("SH-4F7KQ2"),
                                                    QStringLiteral("USER_HAS_NONTERMINAL_SESSION")));
            client.start();
            QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("refused"), 15000);

            // Home, with the server's sentence: a pick-up of the held session would be `connecting`.
            QCOMPARE(client.appState(), QStringLiteral("home"));
            QCOMPARE(client.failure().value(QStringLiteral("error")).toString(), sentence);
            QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions")), 1);

            client.session()->attachSession(nullptr);
        }
        delete engine;
    }

    // UD-04 O01: a customer's own quit is not a reported failure. The server's ending a session as
    // `CONNECT_FAILED` blames a rig, so a quit - which blames nothing - must not look like one.
    void theInStreamQuitShortcutBeforeActiveIsNotReportedFailed()
    {
        auto* engine = new FakeEngineSession;
        {
            SeatHubClient client;
            client.session()->attachSession(engine);
            beginStagedSession(client);
            QVERIFY(!QTest::currentTestFailed());
            client.teardown()->setVerifyIntervalMs(1);
            m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("CANCELLED"));

            // The rig was still being prepared when the session was last read, which records the
            // progress marker `rig_wait`; the stream then starts arriving, and the customer quits
            // with the in-stream shortcut before the server marks the session ACTIVE.
            report(client, sessionIn(QStringLiteral("PREPARING")));
            emit engine->connectionStarted();
            QCOMPARE(client.appState(), QStringLiteral("streaming"));
            emit engine->readyForDeletion();

            QTRY_VERIFY_WITH_TIMEOUT(
                m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-stages/end")),
                15000);
            const QJsonObject sent = QJsonDocument::fromJson(
                m_fake->bodyFor(QStringLiteral("/api/sessions/s-stages/end"))).object();
            QVERIFY2(!sent.value(QStringLiteral("failed")).toBool(),
                     "a quit once the stream arrived must not be reported as a failure");
            QVERIFY(!sent.contains(QStringLiteral("attempt_step")));

            client.session()->attachSession(nullptr);
        }
        delete engine;
    }

    void aCancelWhileTheEngineConnectsIsNotReportedFailed()
    {
        auto* engine = new FakeEngineSession;
        {
            SeatHubClient client;
            client.session()->attachSession(engine);
            beginStagedSession(client);
            QVERIFY(!QTest::currentTestFailed());
            client.teardown()->setVerifyIntervalMs(1);

            // The engine is running (its connect stage), and the customer presses Cancel. The one
            // question is asked (the fake answers at once), the End is saved and its first POST is
            // issued before the engine is stopped; the interrupted connection then surfaces as a
            // stage failure - which here is the customer's own quit, not a connection failure.
            QVERIFY(client.session()->start(nullptr));
            QVERIFY(client.requestEndChoice(nullptr));
            QCOMPARE(engine->endChoiceRequests.load(), 1);
            emit engine->endChoiceAnswered(EndChoiceAnswer{false, -1, false});

            QTRY_VERIFY_WITH_TIMEOUT(
                m_fake->requestPaths().contains(
                    QStringLiteral("/api/sessions/s-stages/end-before-stream")),
                15000);
            QTRY_COMPARE_WITH_TIMEOUT(engine->interrupts.load(), 1, 15000);
            // Only now is the session's terminal answer staged: a routine read before this point
            // cannot stop the already-active engine a second time, so the count of 1 above proves
            // the customer's own End stopped it. Teardown still gets its terminal answer below.
            m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("CANCELLED"));
            emit engine->stageFailed(QStringLiteral("RTSP handshake"), -1, QString());

            const QJsonObject sent = QJsonDocument::fromJson(
                m_fake->bodyFor(QStringLiteral("/api/sessions/s-stages/end-before-stream"))).object();
            QVERIFY2(!sent.value(QStringLiteral("failed")).toBool(),
                     "a Cancel must not be reported as a connection failure");
            QCOMPARE(sent.value(QStringLiteral("hold")).toBool(), false);
            QVERIFY(!sent.contains(QStringLiteral("attempt_step")));

            emit engine->readyForDeletion();
            client.session()->attachSession(nullptr);
        }
        delete engine;
    }

    // R06: the teardown of a session that has ended finishes after a newer session was attached. It
    // must not stop, detach or end anything of the newer one.
    void aLateTeardownOfAnEndedSessionNeverActsOnTheNewerSession()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        QCOMPARE(client.attachedSessionId(), QStringLiteral("s-stages"));

        // A newer session is attached (its pairing polls run), then the older one's teardown ends.
        client.beginSession(QStringLiteral("s-newer"));
        QCOMPARE(client.attachedSessionId(), QStringLiteral("s-newer"));
        QCOMPARE(client.appState(), QStringLiteral("connecting"));

        SessionInfo old = sessionIn(QStringLiteral("COMPLETED"), QStringLiteral("s-stages"));
        old.endReason = QStringLiteral("CUSTOMER_ENDED");
        emit client.teardown()->teardownCompleted(old, QStringLiteral("s-stages"));
        emit client.teardown()->teardownFailed(SeatHubFailure::local(QStringLiteral("late")),
                                               QStringLiteral("s-stages"));
        QTest::qWait(30);

        QCOMPARE(client.attachedSessionId(), QStringLiteral("s-newer"));
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
        QVERIFY(client.failure().isEmpty());
    }

    void backToHomeLeavesTheStalledViewAndForgetsIt()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        report(client, sessionIn(QStringLiteral("READY")));
        SessionInfo over = sessionIn(QStringLiteral("EXPIRED"));
        over.endReason = QStringLiteral("CONNECT_TIMEOUT");
        report(client, over);
        QVERIFY(client.connectFailed());
        QSignalSpy stalls(&client, &SeatHubClient::connectFailedChanged);

        client.dismissError();

        QCOMPARE(client.appState(), QStringLiteral("home"));
        QVERIFY(!client.connectFailed());
        QVERIFY(client.stalledStepText().isEmpty());
        QVERIFY(client.stalledReasonText().isEmpty());
        QVERIFY(client.failure().isEmpty());
        QCOMPARE(stalls.count(), 1);
    }

    // --- the end reason on Home comes from the session itself (CUST-15, D-21) -----------------------------

    void aFinishedSessionTellsHomeWhyItEndedFromTheSessionReadAfterTeardown_data()
    {
        QTest::addColumn<QString>("endReason");
        QTest::addColumn<int>("minutes");
        QTest::addColumn<QString>("expected");

        const QString mono = QStringLiteral("<font face=\"Geist Mono\">%1</font>");
        // The one CUST-15 asks for.
        QTest::newRow("the balance ran out")
            << "BALANCE_EXHAUSTED" << 42 << "Your balance ran out, so the session ended.";
        // ADR-0096: with no observed evidence the line makes no claim about who ended it.
        QTest::newRow("the session ended, nobody observed")
            << "CUSTOMER_ENDED" << 15
            << "The session ended. Unused minutes stay in your account.";
        // A sentence with a number in it takes the session's own billed minutes, in mono.
        QTest::newRow("the rig was lost, with a number")
            << "HOST_LOST" << 23
            << QStringLiteral("We lost contact with this rig, so the session ended. You were charged "
                              "for %1 minutes.").arg(mono.arg(23));
        // C-SAMEPLAY: the customer's own Play ended the held session.
        QTest::newRow("the customer's new Play replaced it")
            << "REPLACED_BY_PLAY" << 23
            << QStringLiteral("Ended by your new Play. You were charged for %1 minutes.")
                   .arg(mono.arg(23));
        // Every `You were charged for {minutes}.` sentence says `1 minute` in the singular.
        QTest::newRow("the new Play replaced it, one minute")
            << "REPLACED_BY_PLAY" << 1
            << QStringLiteral("Ended by your new Play. You were charged for %1 minute.")
                   .arg(mono.arg(1));
        QTest::newRow("the rig was lost, one minute")
            << "HOST_LOST" << 1
            << QStringLiteral("We lost contact with this rig, so the session ended. You were charged "
                              "for %1 minute.").arg(mono.arg(1));
        QTest::newRow("the connection dropped too often, one minute")
            << "RECONNECT_LIMIT" << 1
            << QStringLiteral("Your connection dropped too many times, so the session ended. You were "
                              "charged for %1 minute.").arg(mono.arg(1));
        QTest::newRow("support ended it, one minute")
            << "OPERATOR_FORCED" << 1
            << QStringLiteral("Support ended this session. You were charged for %1 minute.")
                   .arg(mono.arg(1));
        // No reason: Home says nothing rather than something invented.
        QTest::newRow("no reason at all") << QString() << 5 << QString();
    }

    void aFinishedSessionTellsHomeWhyItEndedFromTheSessionReadAfterTeardown()
    {
        QFETCH(QString, endReason);
        QFETCH(int, minutes);
        QFETCH(QString, expected);

        auto* engine = new FakeEngineSession;
        {
            SeatHubClient client;
            client.session()->attachSession(engine);
            beginStagedSession(client);
            QVERIFY(!QTest::currentTestFailed());
            client.teardown()->setVerifyIntervalMs(1);

            // The stream ran: the pairing poll is over, so what happens next is the session's end and
            // the read teardown makes.
            PairingController* pairing = client.pairing();
            QMetaObject::invokeMethod(
                pairing, [pairing]() { pairing->cancel(); }, Qt::BlockingQueuedConnection);
            QSignalSpy channelDropped(client.sessionChannel(), &SessionWebSocket::dropped);
            emit engine->connectionStarted();
            QCOMPARE(client.appState(), QStringLiteral("streaming"));
            QVERIFY(client.endReasonText().isEmpty());

            m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("COMPLETED"), endReason,
                                  minutes);
            QSignalSpy completed(client.teardown(), &TeardownController::teardownCompleted);
            emit engine->sessionFinished(0);
            emit engine->readyForDeletion();
            QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 15000);

            QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
            // The text arrives with the session read, which can land just after Home does.
            QTRY_COMPARE_WITH_TIMEOUT(client.endReasonText(), expected, 15000);
            // Fed by the session read, not by a socket: none was ever opened (ending a session closes
            // the channel, which is not opening it).
            QVERIFY(!client.sessionChannel()->isOpen());
            QCOMPARE(client.sessionChannel()->reconnectAttempts(), 0);
            QCOMPARE(channelDropped.count(), 0);
            QVERIFY(client.sessionChannel()->state() != QLatin1String("connecting"));

            // The next Play forgets it.
            client.session()->attachSession(nullptr);
        }
        delete engine;
    }

    void theEndReasonIsForgottenWhenTheNextSessionBegins()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        SessionInfo over = sessionIn(QStringLiteral("FAILED"));
        over.endReason = QStringLiteral("READINESS_TIMEOUT");
        report(client, over);
        QVERIFY(!client.endReasonText().isEmpty());

        client.beginSession(QStringLiteral("s-stages"));
        QVERIFY(client.endReasonText().isEmpty());
        QVERIFY(!client.connectFailed());
    }

    // --- D-23: the CONNECT_FAILED sentence on Home (06.6-18) -----------------------------------------

    void connectFailedSaysTheStreamDidNotStart()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        SessionInfo over = sessionIn(QStringLiteral("FAILED"));
        over.endReason = QStringLiteral("CONNECT_FAILED");
        report(client, over);

        QCOMPARE(client.endReasonText(),
                 QStringLiteral("The stream didn't start. You were not charged."));
    }

    void theFacadeHandsTheScreenTheBundledCountriesAndARegionThatIsOneOfThem()
    {
        SeatHubClient client;
        QCOMPARE(client.countries().size(), SeatHubCountries::all().size());
        QVERIFY(client.countries().size() > 0);
        QVERIFY(SeatHubCountries::contains(client.defaultCountryCode()));
        // C-SIGNIN: Jordan is the default for every sign-in, whatever region this machine is set to.
        QCOMPARE(client.defaultCountryCode(), QStringLiteral("JO"));
        QCOMPARE(SeatHubCountries::find(client.defaultCountryCode())
                     .value(QStringLiteral("dial")).toString(),
                 QStringLiteral("+962"));
    }

    void signOutRevokesOnTheServerThenClearsTheStore()
    {
        SeatHubClient client;
        QString tokenPath;
        QVERIFY(storeACredential(client, &tokenPath));
        QVERIFY(client.credentialStore()->storeToken(TokenStore::accessTokenName(),
                                                     QStringLiteral("opaque-access-token")));
        armControlPlane(client);
        m_fake->answerMe(200, accountBody());
        m_fake->answerWallet(200, walletBody(135));

        client.restoreSession();
        QTRY_COMPARE_WITH_TIMEOUT(client.balanceText(), QStringLiteral("2 h 15 min"), 15000);

        client.signOut();

        // The revoke was attempted, with the credential, on the documented route.
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->requestPaths().contains(QStringLiteral("/api/auth/logout")),
                                 15000);
        QCOMPARE(m_fake->authorizationFor(QStringLiteral("/api/auth/logout")),
                 QByteArrayLiteral("Bearer opaque-access-token"));

        // And nothing usable is left anywhere.
        QCOMPARE(client.appState(), QStringLiteral("signed_out"));
        QVERIFY(client.identity().isEmpty());
        QVERIFY(client.account().isEmpty());
        QCOMPARE(client.balanceMinutes(), qint64(0));
        QVERIFY(client.balanceText().isEmpty());
        QVERIFY(!QFile::exists(tokenPath));
        QCOMPARE(QDir(m_dir->path()).entryList(QDir::Files).size(), 0);
        QTRY_VERIFY_WITH_TIMEOUT(!client.controlPlane()->hasAccessToken(), 15000);
    }

    void signOutStillClearsEverythingWhenTheServerCannotBeReached()
    {
        SeatHubClient client;
        QString tokenPath;
        QVERIFY(storeACredential(client, &tokenPath));
        armControlPlane(client);
        m_fake->answerMe(200, accountBody());
        m_fake->answerWallet(200, walletBody(20));
        m_fake->answerLogout(0);

        client.restoreSession();
        QTRY_COMPARE_WITH_TIMEOUT(client.balanceText(), QStringLiteral("20 min"), 15000);

        client.signOut();

        QTRY_VERIFY_WITH_TIMEOUT(m_fake->requestPaths().contains(QStringLiteral("/api/auth/logout")),
                                 15000);
        QCOMPARE(client.appState(), QStringLiteral("signed_out"));
        QVERIFY2(!QFile::exists(tokenPath),
                 "an offline sign-out still removes the credential from this machine");
        QCOMPARE(QDir(m_dir->path()).entryList(QDir::Files).size(), 0);
        // The reply failed and the in-memory copy is still dropped once it arrives.
        QTRY_VERIFY_WITH_TIMEOUT(!client.controlPlane()->hasAccessToken(), 15000);

        // A wallet answer that lands after sign-out is not the next customer's to see.
        QVERIFY(client.balanceText().isEmpty());
    }

    void aSessionThatEndsHandsTheSignedInCustomerBackToHomeAndRereadsTheBalance()
    {
        // The return to Home after a stream reads the wallet again (CUST-06), and the credential
        // is still stored - so the next launch opens on Home too (CUST-08).
        SeatHubClient client;
        QString tokenPath;
        QVERIFY(storeACredential(client, &tokenPath));
        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        armControlPlane(client);
        m_fake->answerMe(200, accountBody());
        m_fake->answerWallet(200, walletBody(40));

        client.restoreSession();
        QTRY_COMPARE_WITH_TIMEOUT(client.balanceText(), QStringLiteral("40 min"), 15000);

        // The stream ran and used fifteen minutes; only the server knows that.
        m_fake->answerWallet(200, walletBody(25));
        QVERIFY(client.session()->start(nullptr));
        emit engine->connectionStarted();
        QCOMPARE(client.appState(), QStringLiteral("streaming"));
        emit engine->sessionFinished(0);
        emit engine->readyForDeletion();

        QCOMPARE(client.appState(), QStringLiteral("home"));
        QTRY_COMPARE_WITH_TIMEOUT(client.balanceText(), QStringLiteral("25 min"), 15000);
        QVERIFY2(QFile::exists(tokenPath), "playing once must not sign the customer out");

        client.session()->attachSession(nullptr);
        delete engine;
    }

    // --- Phase 5 plan 09: the profile ---------------------------------------------------------------

    void theProfileIsAViewInsideHomeThatReadsTheTotalsAndTheIdentityAndNoListYet()
    {
        SeatHubClient client;
        reachHome(client, 45);
        m_fake->answerUsage(200, usageBody(135, 45));
        QSignalSpy changes(&client, &SeatHubClient::inProfileChanged);
        const int meReadsBefore = m_fake->countOfPathEndingWith(QStringLiteral("/api/me"));

        client.openProfile();

        // A view inside Home, like Settings: it keeps the header and is not a state of its own.
        QVERIFY(client.inProfile());
        QCOMPARE(changes.count(), 1);
        QCOMPARE(client.appState(), QStringLiteral("home"));

        // The two totals are the server's numbers, formatted and nothing more.
        QTRY_COMPARE_WITH_TIMEOUT(client.totalsStatus(), QStringLiteral("ready"), 15000);
        QCOMPARE(client.hoursPlayedText(), QStringLiteral("2 h 15 min"));
        QCOMPARE(client.creditLeftText(), QStringLiteral("45 min"));
        QCOMPARE(client.accountStatus(), QStringLiteral("ready"));

        // The identity is read afresh on every visit (the in-session sign-ins never fill it).
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/api/me")),
                                  meReadsBefore + 1, 15000);
        QCOMPARE(client.account().value(QStringLiteral("username")).toString(), QStringLiteral("lina"));

        // Lazy: the lists are asked for by the view, one at a time as their tab is opened.
        QCOMPARE(m_fake->queriesFor(QStringLiteral("/api/sessions")).size(), 0);
        QCOMPARE(m_fake->queriesFor(QStringLiteral("/api/wallet/history")).size(), 0);
        QCOMPARE(m_fake->queriesFor(QStringLiteral("/api/topup-notices")).size(), 0);
        QCOMPARE(client.sessionHistory()->status(), QStringLiteral("idle"));
        QCOMPARE(client.creditHistory()->status(), QStringLiteral("idle"));
        QCOMPARE(client.topupHistory()->status(), QStringLiteral("idle"));

        client.closeProfile();
        QVERIFY(!client.inProfile());
        QCOMPARE(changes.count(), 2);
        QCOMPARE(client.totalsStatus(), QStringLiteral("idle"));
        QVERIFY(client.hoursPlayedText().isEmpty());
    }

    void theProfileOpensOnlyForASignedInCustomerOnHome()
    {
        SeatHubClient client;
        // Constructed in "restoring": nobody is signed in and no view is Home yet.
        client.openProfile();
        QVERIFY(!client.inProfile());

        // Signed out.
        isolateStore(client);
        client.restoreSession();
        QCOMPARE(client.appState(), QStringLiteral("signed_out"));
        client.openProfile();
        QVERIFY(!client.inProfile());

        // The list calls do nothing either: there is no credential to ask with.
        client.loadFirstPage(QStringLiteral("sessions"));
        client.loadNextPage(QStringLiteral("sessions"));
        client.reloadList(QStringLiteral("sessions"));
        QCOMPARE(client.sessionHistory()->status(), QStringLiteral("idle"));
    }

    void settingsThenProfileFromTheMenuShowsProfileAtOnce()
    {
        // F-LIVE-2 / R6: Settings open, the menu's Profile replaces it instead of staying hidden under it.
        SeatHubClient client;
        reachHome(client, 45);
        QVERIFY(!QTest::currentTestFailed());

        client.openSettings();
        QVERIFY(client.inSettings());
        QVERIFY(!client.inProfile());

        client.openProfile();
        QVERIFY(client.inProfile());
        QVERIFY(!client.inSettings());
        QCOMPARE(client.appState(), QStringLiteral("home"));

        // Back from Profile returns to Home, not to a Settings page left underneath.
        client.closeProfile();
        QVERIFY(!client.inProfile());
        QVERIFY(!client.inSettings());
        QCOMPARE(client.appState(), QStringLiteral("home"));
    }

    void profileThenSettingsFromTheMenuShowsSettingsAndBackReturnsHome()
    {
        // R6: Profile open, the menu's Settings replaces it, and Back from Settings is Home, not Profile.
        SeatHubClient client;
        reachHome(client, 45);
        QVERIFY(!QTest::currentTestFailed());

        client.openProfile();
        QVERIFY(client.inProfile());
        QVERIFY(!client.inSettings());

        client.openSettings();
        QVERIFY(client.inSettings());
        QVERIFY(!client.inProfile());
        QCOMPARE(client.appState(), QStringLiteral("home"));
        // The Profile visit is over: nothing of it is left to show as current later.
        QCOMPARE(client.totalsStatus(), QStringLiteral("idle"));

        client.closeSettings();
        QVERIFY(!client.inSettings());
        QVERIFY(!client.inProfile());
        QCOMPARE(client.appState(), QStringLiteral("home"));

        // Alternating repeatedly never leaves both set.
        for (int i = 0; i < 3; ++i) {
            client.openSettings();
            client.openProfile();
            QVERIFY(client.inProfile() && !client.inSettings());
            client.openSettings();
            QVERIFY(client.inSettings() && !client.inProfile());
        }
        client.closeSettings();
        QVERIFY(!client.inSettings() && !client.inProfile());
    }

    void anUnknownListNameIsANoOp()
    {
        SeatHubClient client;
        reachProfile(client);
        client.loadFirstPage(QStringLiteral("rigs"));
        client.loadNextPage(QStringLiteral("rigs"));
        client.reloadList(QStringLiteral("rigs"));
        QTest::qWait(150);
        QCOMPARE(m_fake->queriesFor(QStringLiteral("/api/sessions")).size(), 0);
        QCOMPARE(m_fake->queriesFor(QStringLiteral("/api/wallet/history")).size(), 0);
        QCOMPARE(m_fake->queriesFor(QStringLiteral("/api/topup-notices")).size(), 0);
    }

    // The six paging behaviours (CUST-14, D-14) ------------------------------------------------------

    void theFirstPageFillsTheListWithRowsThatAreAlreadyDisplayText()
    {
        SeatHubClient client;
        reachProfile(client);
        m_fake->answerList(QStringLiteral("/api/sessions"), QString(), 200,
                           pageBody("sessions",
                                    { sessionRow(QStringLiteral("a"), 135),
                                      sessionRow(QStringLiteral("b"), 45,
                                                 QStringLiteral("BALANCE_EXHAUSTED")),
                                      sessionRow(QStringLiteral("c"), 0, QStringLiteral("CONNECT_TIMEOUT"),
                                                 QStringLiteral("2026-09-11T10:00:00Z")) },
                                    QStringLiteral("c1")));

        SessionListModel* list = client.sessionHistory();
        client.loadFirstPage(QStringLiteral("sessions"));
        QCOMPARE(list->status(), QStringLiteral("loading"));
        QTRY_COMPARE_WITH_TIMEOUT(list->status(), QStringLiteral("ready"), 15000);

        QCOMPARE(list->count(), 3);
        QVERIFY(list->hasMore());
        QVERIFY(!list->loadingMore());
        QVERIFY(list->errorText().isEmpty());

        // Date and time in Jordan time, how it ended in the deck's short words, and the length.
        QCOMPARE(cell(list, 0, CustomerListModel::WhenRole), QStringLiteral("Sat 12 Sep, 21:40"));
        QCOMPARE(cell(list, 0, CustomerListModel::KindRole), QStringLiteral("You ended it"));
        QCOMPARE(cell(list, 0, CustomerListModel::AmountRole), QStringLiteral("2 h 15 min"));
        QCOMPARE(cell(list, 1, CustomerListModel::KindRole), QStringLiteral("Balance ran out"));
        QCOMPARE(cell(list, 1, CustomerListModel::AmountRole), QStringLiteral("45 min"));
        QCOMPARE(cell(list, 2, CustomerListModel::WhenRole), QStringLiteral("Fri 11 Sep, 13:00"));
        QCOMPARE(cell(list, 2, CustomerListModel::KindRole),
                 QStringLiteral("Not started in time, not charged"));
        QCOMPARE(cell(list, 2, CustomerListModel::AmountRole), QStringLiteral("0 min"));

        // The first page: a page of fifteen and no cursor at all.
        QCOMPARE(CustomerListModel::kPageSize, 15);
        QCOMPARE(m_fake->queriesFor(QStringLiteral("/api/sessions")),
                 QStringList{ QStringLiteral("limit=15") });
        QCOMPARE(m_fake->authorizationFor(QStringLiteral("/api/sessions")),
                 QByteArrayLiteral("Bearer opaque-access-token"));
    }

    void reachingTheEndWithACursorLoadsTheNextPageAndAppendsItWithoutRefetching()
    {
        SeatHubClient client;
        reachProfile(client);
        m_fake->answerList(QStringLiteral("/api/sessions"), QString(), 200,
                           pageBody("sessions",
                                    { sessionRow(QStringLiteral("a"), 10), sessionRow(QStringLiteral("b"), 20) },
                                    QStringLiteral("c1")));
        m_fake->answerList(QStringLiteral("/api/sessions"), QStringLiteral("c1"), 200,
                           pageBody("sessions",
                                    { sessionRow(QStringLiteral("c"), 30), sessionRow(QStringLiteral("d"), 40) },
                                    QString()));

        SessionListModel* list = client.sessionHistory();
        client.loadFirstPage(QStringLiteral("sessions"));
        QTRY_COMPARE_WITH_TIMEOUT(list->status(), QStringLiteral("ready"), 15000);
        QCOMPARE(list->count(), 2);
        QVERIFY(list->hasMore());

        QSignalSpy inserted(list, &QAbstractItemModel::rowsInserted);
        client.loadNextPage(QStringLiteral("sessions"));
        QVERIFY(list->loadingMore());
        QTRY_COMPARE_WITH_TIMEOUT(list->count(), 4, 15000);

        QVERIFY(!list->loadingMore());
        QVERIFY(!list->hasMore());
        // Appended after the two already there, in the order the server gave them.
        QCOMPARE(cell(list, 0, CustomerListModel::AmountRole), QStringLiteral("10 min"));
        QCOMPARE(cell(list, 1, CustomerListModel::AmountRole), QStringLiteral("20 min"));
        QCOMPARE(cell(list, 2, CustomerListModel::AmountRole), QStringLiteral("30 min"));
        QCOMPARE(cell(list, 3, CustomerListModel::AmountRole), QStringLiteral("40 min"));
        // Two rows arrived, once: what was on screen was not asked for again.
        QCOMPARE(inserted.count(), 1);
        QCOMPARE(m_fake->queriesFor(QStringLiteral("/api/sessions")),
                 (QStringList{ QStringLiteral("limit=15"), QStringLiteral("limit=15&cursor=c1") }));
    }

    void reachingTheEndWithNoCursorLeftAsksForNothing()
    {
        SeatHubClient client;
        reachProfile(client);
        m_fake->answerList(QStringLiteral("/api/sessions"), QString(), 200,
                           pageBody("sessions", { sessionRow(QStringLiteral("a"), 10) }, QString()));

        SessionListModel* list = client.sessionHistory();

        // Before the first page has been asked for there is nothing to page.
        client.loadNextPage(QStringLiteral("sessions"));
        QCOMPARE(list->status(), QStringLiteral("idle"));
        QCOMPARE(m_fake->queriesFor(QStringLiteral("/api/sessions")).size(), 0);

        client.loadFirstPage(QStringLiteral("sessions"));
        QTRY_COMPARE_WITH_TIMEOUT(list->status(), QStringLiteral("ready"), 15000);
        QVERIFY(!list->hasMore());

        // The last page: reaching the end again and again asks for nothing.
        for (int i = 0; i < 3; ++i) {
            client.loadNextPage(QStringLiteral("sessions"));
        }
        QTest::qWait(200);
        QCOMPARE(list->count(), 1);
        QVERIFY(!list->loadingMore());
        QCOMPARE(m_fake->queriesFor(QStringLiteral("/api/sessions")).size(), 1);
    }

    void aPageThatFailsKeepsTheRowsAlreadyLoadedAndRecordsWhy()
    {
        SeatHubClient client;
        reachProfile(client);
        m_fake->answerList(QStringLiteral("/api/sessions"), QString(), 200,
                           pageBody("sessions",
                                    { sessionRow(QStringLiteral("a"), 10), sessionRow(QStringLiteral("b"), 20) },
                                    QStringLiteral("c1")));
        m_fake->answerList(QStringLiteral("/api/sessions"), QStringLiteral("c1"), 500,
                           errorJson(QStringLiteral("We couldn't load that page."),
                                     QStringLiteral("SH-4F7KQ2")));

        SessionListModel* list = client.sessionHistory();
        client.loadFirstPage(QStringLiteral("sessions"));
        QTRY_COMPARE_WITH_TIMEOUT(list->status(), QStringLiteral("ready"), 15000);

        client.loadNextPage(QStringLiteral("sessions"));
        QTRY_VERIFY_WITH_TIMEOUT(list->moreFailed(), 15000);

        // The rows on screen stay; the list is still "ready", not "error" (that is the first page's
        // state); the server's own sentence and reference are kept for the footer row.
        QCOMPARE(list->status(), QStringLiteral("ready"));
        QCOMPARE(list->count(), 2);
        QVERIFY(!list->loadingMore());
        QVERIFY2(list->hasMore(), "the cursor is kept so the same page can be asked for again");
        QCOMPARE(list->errorText(), QStringLiteral("We couldn't load that page."));
        QCOMPARE(list->errorReference(), QStringLiteral("SH-4F7KQ2"));

        // Try again asks for that same page, and the rows arrive after the two that were kept.
        m_fake->answerList(QStringLiteral("/api/sessions"), QStringLiteral("c1"), 200,
                           pageBody("sessions", { sessionRow(QStringLiteral("c"), 30) }, QString()));
        client.loadNextPage(QStringLiteral("sessions"));
        QTRY_COMPARE_WITH_TIMEOUT(list->count(), 3, 15000);
        QVERIFY(!list->moreFailed());
        QVERIFY(list->errorText().isEmpty());
        QCOMPARE(cell(list, 2, CustomerListModel::AmountRole), QStringLiteral("30 min"));
    }

    void aPageThatNeverArrivedSaysTheDecksOfflineSentenceAndKeepsTheRows()
    {
        SeatHubClient client;
        reachProfile(client);
        m_fake->answerList(QStringLiteral("/api/sessions"), QString(), 200,
                           pageBody("sessions", { sessionRow(QStringLiteral("a"), 10) },
                                    QStringLiteral("c1")));
        m_fake->answerList(QStringLiteral("/api/sessions"), QStringLiteral("c1"), 0, QByteArray());

        SessionListModel* list = client.sessionHistory();
        client.loadFirstPage(QStringLiteral("sessions"));
        QTRY_COMPARE_WITH_TIMEOUT(list->status(), QStringLiteral("ready"), 15000);
        client.loadNextPage(QStringLiteral("sessions"));
        QTRY_VERIFY_WITH_TIMEOUT(list->moreFailed(), 15000);

        QCOMPARE(list->errorText(), SeatHubFailure::offlineSentence());
        QVERIFY2(list->errorReference().isEmpty(), "a request that never arrived has no reference");
        QCOMPARE(list->count(), 1);
    }

    void aSecondRequestWhileOneIsInFlightIsIgnored()
    {
        SeatHubClient client;
        reachProfile(client);
        m_fake->answerList(QStringLiteral("/api/sessions"), QString(), 200,
                           pageBody("sessions",
                                    { sessionRow(QStringLiteral("a"), 10), sessionRow(QStringLiteral("b"), 20) },
                                    QStringLiteral("c1")));
        m_fake->answerList(QStringLiteral("/api/sessions"), QStringLiteral("c1"), 200,
                           pageBody("sessions", { sessionRow(QStringLiteral("c"), 30) }, QString()));
        m_fake->delayLists(400);

        SessionListModel* list = client.sessionHistory();

        // The first page, asked for three times while the first is still out: one request.
        client.loadFirstPage(QStringLiteral("sessions"));
        client.loadFirstPage(QStringLiteral("sessions"));
        client.loadNextPage(QStringLiteral("sessions"));
        QTRY_COMPARE_WITH_TIMEOUT(list->status(), QStringLiteral("ready"), 15000);
        QCOMPARE(m_fake->queriesFor(QStringLiteral("/api/sessions")).size(), 1);
        QCOMPARE(list->count(), 2);

        // The next page, asked for four times while the first is still out: one request, one append.
        for (int i = 0; i < 4; ++i) {
            client.loadNextPage(QStringLiteral("sessions"));
        }
        QVERIFY(list->loadingMore());
        QTRY_COMPARE_WITH_TIMEOUT(list->count(), 3, 15000);
        QTest::qWait(700);
        QCOMPARE(list->count(), 3);
        QCOMPARE(m_fake->queriesFor(QStringLiteral("/api/sessions")).size(), 2);
    }

    void eachListAndTheTotalsFailOnTheirOwn()
    {
        SeatHubClient client;
        reachProfile(client);
        // Sessions fails; credit history and top-ups answer; the totals are already in.
        m_fake->answerList(QStringLiteral("/api/sessions"), QString(), 500,
                           errorJson(QStringLiteral("We couldn't load your sessions."),
                                     QStringLiteral("SH-4F7KQ2")));
        m_fake->answerList(QStringLiteral("/api/wallet/history"), QString(), 200,
                           pageBody("entries",
                                    { ledgerRowJson(QStringLiteral("l1"), QStringLiteral("topup_credit"), 300) },
                                    QString()));
        m_fake->answerList(QStringLiteral("/api/topup-notices"), QString(), 200,
                           pageBody("notices",
                                    { noticeRow(QStringLiteral("n1"), QStringLiteral("2026-09-13T09:00:00Z"),
                                                QString(), 0) },
                                    QString()));

        client.loadFirstPage(QStringLiteral("sessions"));
        client.loadFirstPage(QStringLiteral("credit"));
        client.loadFirstPage(QStringLiteral("topups"));

        QTRY_COMPARE_WITH_TIMEOUT(client.sessionHistory()->status(), QStringLiteral("error"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.creditHistory()->status(), QStringLiteral("ready"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.topupHistory()->status(), QStringLiteral("ready"), 15000);

        // The failed list says why, in the server's words, and has no rows; the others and the totals
        // and the identity rows are intact.
        QCOMPARE(client.sessionHistory()->errorText(), QStringLiteral("We couldn't load your sessions."));
        QCOMPARE(client.sessionHistory()->errorReference(), QStringLiteral("SH-4F7KQ2"));
        QCOMPARE(client.sessionHistory()->count(), 0);
        QCOMPARE(client.creditHistory()->count(), 1);
        QVERIFY(client.creditHistory()->errorText().isEmpty());
        QCOMPARE(client.topupHistory()->count(), 1);
        QCOMPARE(client.totalsStatus(), QStringLiteral("ready"));
        QCOMPARE(client.accountStatus(), QStringLiteral("ready"));

        // Loading a failed list again neither refetches the others nor needs them.
        client.loadFirstPage(QStringLiteral("sessions"));
        QTest::qWait(150);
        QCOMPARE(m_fake->queriesFor(QStringLiteral("/api/sessions")).size(), 1);

        m_fake->answerList(QStringLiteral("/api/sessions"), QString(), 200,
                           pageBody("sessions", { sessionRow(QStringLiteral("a"), 10) }, QString()));
        client.reloadList(QStringLiteral("sessions"));
        QCOMPARE(client.sessionHistory()->status(), QStringLiteral("loading"));
        QTRY_COMPARE_WITH_TIMEOUT(client.sessionHistory()->status(), QStringLiteral("ready"), 15000);
        QCOMPARE(client.sessionHistory()->count(), 1);
        QVERIFY(client.sessionHistory()->errorText().isEmpty());
        QCOMPARE(m_fake->queriesFor(QStringLiteral("/api/wallet/history")).size(), 1);
        QCOMPARE(m_fake->queriesFor(QStringLiteral("/api/topup-notices")).size(), 1);
    }

    void aReloadStartsAgainFromTheTopAndDropsTheRowsAndAnyReplyStillOnItsWay()
    {
        SeatHubClient client;
        reachProfile(client);
        m_fake->answerList(QStringLiteral("/api/sessions"), QString(), 200,
                           pageBody("sessions",
                                    { sessionRow(QStringLiteral("a"), 10), sessionRow(QStringLiteral("b"), 20) },
                                    QStringLiteral("c1")));
        m_fake->answerList(QStringLiteral("/api/sessions"), QStringLiteral("c1"), 200,
                           pageBody("sessions", { sessionRow(QStringLiteral("c"), 30) }, QString()));

        SessionListModel* list = client.sessionHistory();
        client.loadFirstPage(QStringLiteral("sessions"));
        QTRY_COMPARE_WITH_TIMEOUT(list->status(), QStringLiteral("ready"), 15000);

        // A next page is on its way when the customer reloads: the reply belongs to the list that was
        // reset, so it must never be appended to the new one.
        m_fake->delayLists(300);
        client.loadNextPage(QStringLiteral("sessions"));
        QVERIFY(list->loadingMore());
        client.reloadList(QStringLiteral("sessions"));
        QCOMPARE(list->count(), 0);
        QCOMPARE(list->status(), QStringLiteral("loading"));
        QVERIFY(!list->loadingMore());

        QTRY_COMPARE_WITH_TIMEOUT(list->status(), QStringLiteral("ready"), 15000);
        QTest::qWait(600);
        QCOMPARE(list->count(), 2);
        QCOMPARE(cell(list, 0, CustomerListModel::AmountRole), QStringLiteral("10 min"));
        QCOMPARE(cell(list, 1, CustomerListModel::AmountRole), QStringLiteral("20 min"));
    }

    // The other two lists' rows (D-15) -----------------------------------------------------------------

    void aSessionRowEndedByANewPlaySaysSoInShortWords()
    {
        SeatHubClient client;
        reachProfile(client);
        m_fake->answerList(
            QStringLiteral("/api/sessions"), QString(), 200,
            pageBody("sessions",
                     { sessionRow(QStringLiteral("a"), 12, QStringLiteral("REPLACED_BY_PLAY")),
                       sessionRow(QStringLiteral("b"), 1, QStringLiteral("REPLACED_BY_PLAY")) },
                     QString()));

        SessionListModel* list = client.sessionHistory();
        client.loadFirstPage(QStringLiteral("sessions"));
        QTRY_COMPARE_WITH_TIMEOUT(list->status(), QStringLiteral("ready"), 15000);
        QCOMPARE(list->count(), 2);
        QCOMPARE(cell(list, 0, CustomerListModel::KindRole), QStringLiteral("Ended by your new Play"));
        QCOMPARE(cell(list, 1, CustomerListModel::KindRole), QStringLiteral("Ended by your new Play"));
        QCOMPARE(cell(list, 0, CustomerListModel::AmountRole), QStringLiteral("12 min"));
        QCOMPARE(cell(list, 1, CustomerListModel::AmountRole), QStringLiteral("1 min"));
    }

    void creditHistoryRowsSayThePlainKindAndTheSignedAmount()
    {
        SeatHubClient client;
        reachProfile(client);
        m_fake->answerList(
            QStringLiteral("/api/wallet/history"), QString(), 200,
            pageBody("entries",
                     { ledgerRowJson(QStringLiteral("l1"), QStringLiteral("topup_credit"), 300),
                       ledgerRowJson(QStringLiteral("l2"), QStringLiteral("first_bonus"), 60),
                       ledgerRowJson(QStringLiteral("l3"), QStringLiteral("session_debit"), -1),
                       ledgerRowJson(QStringLiteral("l4"), QStringLiteral("refund"), 45),
                       ledgerRowJson(QStringLiteral("l5"), QStringLiteral("adjustment"), -90),
                       ledgerRowJson(QStringLiteral("l6"), QStringLiteral("shortfall"), -5),
                       // A-LC / L11: the extra minutes a held rental returns, in its own row.
                       ledgerRowJson(QStringLiteral("l7"), QStringLiteral("held_return"), 7),
                        // The one-minute charge a charged hold takes, never a streamed play.
                        ledgerRowJson(QStringLiteral("l8"), QStringLiteral("hold_debit"), -1) },
                     QString()));

        CreditHistoryModel* list = client.creditHistory();
        client.loadFirstPage(QStringLiteral("credit"));
        QTRY_COMPARE_WITH_TIMEOUT(list->status(), QStringLiteral("ready"), 15000);
        QCOMPARE(list->count(), 8);

        const QStringList kinds = { QStringLiteral("Top-up"), QStringLiteral("First top-up bonus"),
                                    QStringLiteral("Played"), QStringLiteral("Refund"),
                                    QStringLiteral("Adjustment by support"),
                                    QStringLiteral("Unpaid minutes"),
                                    QStringLiteral("Minutes returned"),
                                    QStringLiteral("Held the PC") };
        const QStringList amounts = { QStringLiteral("+5 h 00 min"), QStringLiteral("+1 h 00 min"),
                                      QStringLiteral("-1 min"), QStringLiteral("+45 min"),
                                      QStringLiteral("-1 h 30 min"), QStringLiteral("-5 min"),
                                      QStringLiteral("+7 min"), QStringLiteral("-1 min") };
        for (int row = 0; row < 8; ++row) {
            QCOMPARE(cell(list, row, CustomerListModel::WhenRole), QStringLiteral("Sat 12 Sep, 21:40"));
            QCOMPARE(cell(list, row, CustomerListModel::KindRole), kinds.at(row));
            QCOMPARE(cell(list, row, CustomerListModel::AmountRole), amounts.at(row));
            QVERIFY(cell(list, row, CustomerListModel::ToneRole).isEmpty());
        }
    }

    void topupRowsSayWaitingOrCreditedAndShowMinutesOnlyOnceCredited()
    {
        SeatHubClient client;
        reachProfile(client);
        m_fake->answerList(
            QStringLiteral("/api/topup-notices"), QString(), 200,
            pageBody("notices",
                     { noticeRow(QStringLiteral("n1"), QStringLiteral("2026-09-13T09:00:00Z"), QString(), 0),
                       noticeRow(QStringLiteral("n2"), QStringLiteral("2026-09-10T09:00:00Z"),
                                 QStringLiteral("2026-09-10T09:30:00Z"), 300) },
                     QString()));

        TopupListModel* list = client.topupHistory();
        client.loadFirstPage(QStringLiteral("topups"));
        QTRY_COMPARE_WITH_TIMEOUT(list->status(), QStringLiteral("ready"), 15000);
        QCOMPARE(list->count(), 2);

        QCOMPARE(cell(list, 0, CustomerListModel::WhenRole), QStringLiteral("Sun 13 Sep, 12:00"));
        QCOMPARE(cell(list, 0, CustomerListModel::KindRole), QStringLiteral("Waiting"));
        QCOMPARE(cell(list, 0, CustomerListModel::ToneRole), QStringLiteral("waiting"));
        QVERIFY2(cell(list, 0, CustomerListModel::AmountRole).isEmpty(),
                 "no minutes are shown while the notice is open");

        QCOMPARE(cell(list, 1, CustomerListModel::KindRole), QStringLiteral("Credited"));
        QCOMPARE(cell(list, 1, CustomerListModel::ToneRole), QStringLiteral("credited"));
        QCOMPARE(cell(list, 1, CustomerListModel::AmountRole), QStringLiteral("+5 h 00 min"));
    }

    void noRowNamesARigEvenWhenTheBodyHandsOneOver()
    {
        // The rows above carry `host_id` and `host_name` on the wire (see `sessionRow`). Nothing the
        // model exposes - through any role of any row - holds them (CUST-01, T-05-37).
        SeatHubClient client;
        reachProfile(client);
        m_fake->answerList(QStringLiteral("/api/sessions"), QString(), 200,
                           pageBody("sessions",
                                    { sessionRow(QStringLiteral("a"), 10), sessionRow(QStringLiteral("b"), 20) },
                                    QString()));
        SessionListModel* list = client.sessionHistory();
        client.loadFirstPage(QStringLiteral("sessions"));
        QTRY_COMPARE_WITH_TIMEOUT(list->status(), QStringLiteral("ready"), 15000);

        QCOMPARE(list->count(), 2);
        const QHash<int, QByteArray> roles = list->roleNames();
        QCOMPARE(roles.size(), 4);
        for (int row = 0; row < list->count(); ++row) {
            for (auto it = roles.constBegin(); it != roles.constEnd(); ++it) {
                const QString text = cell(list, row, it.key());
                QVERIFY2(!text.contains(QStringLiteral("rig-7")), qPrintable(text));
                QVERIFY2(!text.contains(QStringLiteral("Rig 07")), qPrintable(text));
                QVERIFY2(!text.contains(QStringLiteral("Secret")), qPrintable(text));
            }
        }

        // And the source that turns a page into rows never names one.
        const QString dir = seathubSourceDir();
        QVERIFY2(!dir.isEmpty(), "app/seathub could not be located from the test binary");
        QFile file(dir + QStringLiteral("/customer_lists.cpp"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QString source = QString::fromUtf8(file.readAll());
        for (const QString& forbidden : { QStringLiteral("host_id"), QStringLiteral("hostName"),
                                          QStringLiteral("host_name") }) {
            QVERIFY2(!source.contains(forbidden), qPrintable(forbidden));
        }
    }

    void theListModelsDoNoArithmeticOnAMinuteTheServerSent()
    {
        // T-05-39: every number a row shows is the server's, printed as it came. There is no adding
        // up, counting or inferring in the code that builds a row.
        const QString dir = seathubSourceDir();
        QVERIFY2(!dir.isEmpty(), "app/seathub could not be located from the test binary");
        QFile file(dir + QStringLiteral("/customer_lists.cpp"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QString source = QString::fromUtf8(file.readAll());
        for (const QString& forbidden :
             { QStringLiteral("+="), QStringLiteral("-="), QStringLiteral("accumulate"),
               QStringLiteral("std::reduce"), QStringLiteral("qSum"), QStringLiteral("minutesBilled +"),
               QStringLiteral("amountMinutes +"), QStringLiteral("creditedMinutes +") }) {
            QVERIFY2(!source.contains(forbidden), qPrintable(forbidden));
        }
    }

    // The totals (CUST-14, D-13) -----------------------------------------------------------------------

    void theTotalsAreTheServersOwnNumbersAndAFailureIsNeverAZero()
    {
        SeatHubClient client;
        reachHome(client, 90);
        m_fake->answerUsage(500, errorJson(QStringLiteral("We couldn't total that."),
                                           QStringLiteral("SH-4F7KQ2")));
        client.openProfile();
        QCOMPARE(client.totalsStatus(), QStringLiteral("loading"));
        QTRY_COMPARE_WITH_TIMEOUT(client.totalsStatus(), QStringLiteral("error"), 15000);

        QCOMPARE(client.totalsError(), QStringLiteral("We couldn't total that."));
        QCOMPARE(client.totalsErrorReference(), QStringLiteral("SH-4F7KQ2"));
        QVERIFY2(client.hoursPlayedText().isEmpty() && client.creditLeftText().isEmpty(),
                 "a failed read shows no total, and certainly not zero");

        // A 2xx that is not the totals is the deck's generic sentence and no reference, still no zero.
        m_fake->answerUsage(200, QByteArrayLiteral("{}"));
        client.reloadTotals();
        QTRY_COMPARE_WITH_TIMEOUT(client.totalsError(), SeatHubFailure::generic().error, 15000);
        QCOMPARE(client.totalsStatus(), QStringLiteral("error"));
        QVERIFY(client.totalsErrorReference().isEmpty());
        QVERIFY(client.hoursPlayedText().isEmpty());

        // Zero really played is a real answer, and reads as zero.
        m_fake->answerUsage(200, usageBody(0, 0));
        client.reloadTotals();
        QTRY_COMPARE_WITH_TIMEOUT(client.totalsStatus(), QStringLiteral("ready"), 15000);
        QCOMPARE(client.hoursPlayedText(), QStringLiteral("0 min"));
        QCOMPARE(client.creditLeftText(), QStringLiteral("0 min"));
        QVERIFY(client.totalsError().isEmpty());

        // The lists never noticed any of it.
        QCOMPARE(client.sessionHistory()->status(), QStringLiteral("idle"));
    }

    void aFailedTotalsReadLeavesTheListsAndTheIdentityAlone()
    {
        SeatHubClient client;
        reachHome(client, 90);
        m_fake->answerUsage(500, errorJson(QStringLiteral("We couldn't total that."),
                                           QStringLiteral("SH-4F7KQ2")));
        m_fake->answerList(QStringLiteral("/api/sessions"), QString(), 200,
                           pageBody("sessions", { sessionRow(QStringLiteral("a"), 10) }, QString()));
        client.openProfile();
        client.loadFirstPage(QStringLiteral("sessions"));

        QTRY_COMPARE_WITH_TIMEOUT(client.totalsStatus(), QStringLiteral("error"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.sessionHistory()->status(), QStringLiteral("ready"), 15000);
        QCOMPARE(client.sessionHistory()->count(), 1);
        QCOMPARE(client.accountStatus(), QStringLiteral("ready"));
    }

    // The identity rows (CUST-08) -----------------------------------------------------------------------

    void theIdentityRowsHaveTheirOwnLoadingAndErrorStatesAndAFailedRefreshNeverBlanksThem()
    {
        // An offline restore keeps the customer signed in and reads no account, so the profile has
        // nothing to draw until its own read succeeds.
        SeatHubClient client;
        isolateStore(client);
        client.controlPlane()->setBaseUrl(QStringLiteral("https://control.invalid"));
        armControlPlane(client);
        m_fake->answerMe(0, QByteArray());
        m_fake->answerWallet(200, walletBody(90));
        QVERIFY(client.credentialStore()->storeToken(TokenStore::accessTokenName(),
                                                     QString::fromLatin1(kAccessToken)));
        client.restoreSession();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QVERIFY(client.account().isEmpty());

        client.openProfile();
        QCOMPARE(client.accountStatus(), QStringLiteral("loading"));
        QTRY_COMPARE_WITH_TIMEOUT(client.accountStatus(), QStringLiteral("error"), 15000);
        QCOMPARE(client.accountError(), SeatHubFailure::offlineSentence());
        QVERIFY(client.accountErrorReference().isEmpty());

        // Try again reads it again on its own and the rows fill in.
        m_fake->answerMe(200, accountBody());
        client.reloadAccount();
        QTRY_COMPARE_WITH_TIMEOUT(client.accountStatus(), QStringLiteral("ready"), 15000);
        QVERIFY(client.accountError().isEmpty());
        const QVariantMap account = client.account();
        QCOMPARE(account.value(QStringLiteral("username")).toString(), QStringLiteral("lina"));
        QCOMPARE(account.value(QStringLiteral("email")).toString(), QStringLiteral("lina@example.com"));
        QCOMPARE(account.value(QStringLiteral("phone")).toString(), QStringLiteral("+962790000000"));
        QVERIFY(account.value(QStringLiteral("email_verified")).toBool());

        // A later refresh that fails never blanks what was already read.
        const int reads = m_fake->countOfPathEndingWith(QStringLiteral("/api/me"));
        m_fake->answerMe(500, errorJson(QStringLiteral("Try again."), QStringLiteral("SH-4F7KQ2")));
        client.reloadAccount();
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/api/me")), reads + 1,
                                  15000);
        QTest::qWait(200);
        QCOMPARE(client.accountStatus(), QStringLiteral("ready"));
        QCOMPARE(client.account().value(QStringLiteral("username")).toString(), QStringLiteral("lina"));
    }

    // A rejected credential anywhere, and sign-out (CUST-08) ---------------------------------------------

    void aRejectedCredentialOnAListClearsItAndLandsOnSignIn()
    {
        SeatHubClient client;
        reachProfile(client);
        m_fake->answerList(QStringLiteral("/api/sessions"), QString(), 401,
                           errorJson(QStringLiteral("Please sign in again."), QStringLiteral("SH-3K2XQ1")));

        client.loadFirstPage(QStringLiteral("sessions"));
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("signed_out"), 15000);

        QVERIFY(!client.signedIn());
        QVERIFY(!client.inProfile());
        QVERIFY2(client.credentialStore()->retrieveToken(TokenStore::accessTokenName()).isEmpty(),
                 "a refused credential is removed from this machine");
        QCOMPARE(client.sessionHistory()->status(), QStringLiteral("idle"));
        QCOMPARE(client.sessionHistory()->count(), 0);
        QCOMPARE(client.totalsStatus(), QStringLiteral("idle"));
        QTRY_VERIFY_WITH_TIMEOUT(!client.controlPlane()->hasAccessToken(), 15000);
    }

    void aRejectedCredentialOnTheTotalsOrTheIdentityDoesTheSame()
    {
        {
            SeatHubClient client;
            reachHome(client, 90);
            m_fake->answerUsage(401, errorJson(QStringLiteral("Please sign in again."),
                                               QStringLiteral("SH-3K2XQ1")));
            client.openProfile();
            QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("signed_out"), 15000);
            QVERIFY(client.credentialStore()->retrieveToken(TokenStore::accessTokenName()).isEmpty());
        }
        m_fake = nullptr;
        {
            SeatHubClient client;
            reachHome(client, 90);
            m_fake->answerMe(401, errorJson(QStringLiteral("Please sign in again."),
                                            QStringLiteral("SH-3K2XQ1")));
            client.openProfile();
            QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("signed_out"), 15000);
            QVERIFY(client.credentialStore()->retrieveToken(TokenStore::accessTokenName()).isEmpty());
        }
    }

    void aFailureOtherThanARejectionNeverSignsAnybodyOut()
    {
        SeatHubClient client;
        reachProfile(client);
        m_fake->answerList(QStringLiteral("/api/sessions"), QString(), 503,
                           errorJson(QStringLiteral("Try again later."), QStringLiteral("SH-4F7KQ2")));
        m_fake->answerList(QStringLiteral("/api/wallet/history"), QString(), 0, QByteArray());
        client.loadFirstPage(QStringLiteral("sessions"));
        client.loadFirstPage(QStringLiteral("credit"));
        QTRY_COMPARE_WITH_TIMEOUT(client.sessionHistory()->status(), QStringLiteral("error"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.creditHistory()->status(), QStringLiteral("error"), 15000);
        QVERIFY(client.signedIn());
        QCOMPARE(client.appState(), QStringLiteral("home"));
        QVERIFY(!client.credentialStore()->retrieveToken(TokenStore::accessTokenName()).isEmpty());
    }

    void signingOutForgetsTheHistoryTheTotalsAndAnyReplyStillOnItsWay()
    {
        SeatHubClient client;
        reachProfile(client);
        m_fake->answerList(QStringLiteral("/api/sessions"), QString(), 200,
                           pageBody("sessions", { sessionRow(QStringLiteral("a"), 10) }, QString()));
        client.loadFirstPage(QStringLiteral("sessions"));
        QTRY_COMPARE_WITH_TIMEOUT(client.sessionHistory()->status(), QStringLiteral("ready"), 15000);
        QCOMPARE(client.sessionHistory()->count(), 1);

        // Another list is still out when the customer signs out: its reply is nobody's to show.
        m_fake->answerList(QStringLiteral("/api/wallet/history"), QString(), 200,
                           pageBody("entries",
                                    { ledgerRowJson(QStringLiteral("l1"), QStringLiteral("topup_credit"), 300) },
                                    QString()));
        m_fake->delayLists(300);
        client.loadFirstPage(QStringLiteral("credit"));
        client.signOut();

        QCOMPARE(client.appState(), QStringLiteral("signed_out"));
        QVERIFY(!client.inProfile());
        QCOMPARE(client.sessionHistory()->status(), QStringLiteral("idle"));
        QCOMPARE(client.sessionHistory()->count(), 0);
        QCOMPARE(client.creditHistory()->status(), QStringLiteral("idle"));
        QCOMPARE(client.totalsStatus(), QStringLiteral("idle"));
        QVERIFY(client.hoursPlayedText().isEmpty());
        QVERIFY(client.creditLeftText().isEmpty());

        QTest::qWait(700);
        QCOMPARE(client.creditHistory()->status(), QStringLiteral("idle"));
        QCOMPARE(client.creditHistory()->count(), 0);
    }

    void aVisitStartsCleanNothingFromTheLastOneIsShownAsCurrent()
    {
        SeatHubClient client;
        reachProfile(client);
        m_fake->answerList(QStringLiteral("/api/sessions"), QString(), 200,
                           pageBody("sessions", { sessionRow(QStringLiteral("a"), 10) }, QString()));
        client.loadFirstPage(QStringLiteral("sessions"));
        QTRY_COMPARE_WITH_TIMEOUT(client.sessionHistory()->status(), QStringLiteral("ready"), 15000);

        client.closeProfile();
        QCOMPARE(client.sessionHistory()->status(), QStringLiteral("idle"));
        QCOMPARE(client.sessionHistory()->count(), 0);

        // The next visit asks for the first page again, and it is the new answer that shows.
        m_fake->answerList(QStringLiteral("/api/sessions"), QString(), 200,
                           pageBody("sessions",
                                    { sessionRow(QStringLiteral("z"), 99), sessionRow(QStringLiteral("a"), 10) },
                                    QString()));
        m_fake->answerUsage(200, usageBody(200, 30));
        client.openProfile();
        client.loadFirstPage(QStringLiteral("sessions"));
        QTRY_COMPARE_WITH_TIMEOUT(client.sessionHistory()->count(), 2, 15000);
        QCOMPARE(cell(client.sessionHistory(), 0, CustomerListModel::AmountRole),
                 QStringLiteral("1 h 39 min"));
        QTRY_COMPARE_WITH_TIMEOUT(client.hoursPlayedText(), QStringLiteral("3 h 20 min"), 15000);
    }

    void theFacadeAndTheListModelsExposeExactlyWhatTheProfileScreenReads()
    {
        // `tst_ui_screens` drives the profile with stand-ins for the facade and the list models. This
        // is the other half: the real ones have every property, role and invokable those stand-ins
        // have, under the same names, so a rename on either side fails a suite instead of a customer.
        SeatHubClient client;

        const QMetaObject* facade = client.metaObject();
        for (const char* name : { "inProfile", "account", "accountStatus", "accountError",
                                  "accountErrorReference", "totalsStatus", "hoursPlayedText",
                                  "creditLeftText", "totalsError", "totalsErrorReference",
                                  "sessionHistory", "creditHistory", "topupHistory" }) {
            QVERIFY2(facade->indexOfProperty(name) >= 0, name);
        }
        for (const char* signature : { "openProfile()", "closeProfile()", "loadFirstPage(QString)",
                                       "loadNextPage(QString)", "reloadList(QString)", "reloadTotals()",
                                       "reloadAccount()", "signOut()", "openTopUp()",
                                       "openWebsite(QString)" }) {
            QVERIFY2(facade->indexOfMethod(signature) >= 0, signature);
        }

        const QList<CustomerListModel*> lists = { client.sessionHistory(), client.creditHistory(),
                                                  client.topupHistory() };
        for (CustomerListModel* list : lists) {
            const QMetaObject* meta = list->metaObject();
            for (const char* name : { "status", "loadingMore", "moreFailed", "hasMore", "errorText",
                                      "errorReference", "count" }) {
                QVERIFY2(meta->indexOfProperty(name) >= 0, name);
            }
            const QHash<int, QByteArray> roles = list->roleNames();
            QCOMPARE(roles.size(), 4);
            QCOMPARE(roles.value(CustomerListModel::WhenRole), QByteArrayLiteral("whenText"));
            QCOMPARE(roles.value(CustomerListModel::KindRole), QByteArrayLiteral("kindText"));
            QCOMPARE(roles.value(CustomerListModel::AmountRole), QByteArrayLiteral("amountText"));
            QCOMPARE(roles.value(CustomerListModel::ToneRole), QByteArrayLiteral("tone"));
        }
    }

    // The words and the dates (D-15) ----------------------------------------------------------------------

    void endReasonShortText_data()
    {
        QTest::addColumn<QString>("key");
        QTest::addColumn<QString>("text");

        QTest::newRow("CUSTOMER_ENDED") << "CUSTOMER_ENDED" << "You ended it";
        QTest::newRow("REPLACED_BY_PLAY") << "REPLACED_BY_PLAY" << "Ended by your new Play";
        QTest::newRow("SEAT_HELD") << "SEAT_HELD" << "Seat held";
        QTest::newRow("CONNECT_FAILED") << "CONNECT_FAILED" << "Didn't start, not charged";
        QTest::newRow("BALANCE_EXHAUSTED") << "BALANCE_EXHAUSTED" << "Balance ran out";
        QTest::newRow("HOST_LOST") << "HOST_LOST" << "Lost contact with the rig";
        QTest::newRow("CLIENT_SILENT") << "CLIENT_SILENT" << "Lost contact with your device";
        QTest::newRow("CONNECT_TIMEOUT") << "CONNECT_TIMEOUT" << "Not started in time, not charged";
        QTest::newRow("READINESS_TIMEOUT") << "READINESS_TIMEOUT" << "Rig wasn't ready, not charged";
        QTest::newRow("MODE_BOOT_TIMEOUT") << "MODE_BOOT_TIMEOUT" << "Rig didn't come back, not charged";
        QTest::newRow("GRACE_EXPIRED") << "GRACE_EXPIRED" << "Couldn't reconnect";
        QTest::newRow("RECONNECT_LIMIT") << "RECONNECT_LIMIT" << "Dropped too often";
        QTest::newRow("CLIENT_ABSENT") << "CLIENT_ABSENT" << "Lost contact before start, not charged";
        QTest::newRow("OWNER_RESERVATION") << "OWNER_RESERVATION" << "Owner reserved the rig";
        QTest::newRow("TEARDOWN_TIMEOUT") << "TEARDOWN_TIMEOUT" << "Closed after a problem";
        QTest::newRow("OPERATOR_FORCED") << "OPERATOR_FORCED" << "Ended by support";
        QTest::newRow("a reason the deck has no form for") << "SESSION_LOST" << "Ended";
        QTest::newRow("no reason at all") << "" << "Ended";
    }

    void endReasonShortText()
    {
        QFETCH(QString, key);
        QFETCH(QString, text);
        QCOMPARE(::endReasonShortText(key), text);
        // The key itself is never what a customer reads.
        QVERIFY(key.isEmpty() || ::endReasonShortText(key) != key);
    }

    void ledgerKindText_data()
    {
        QTest::addColumn<QString>("key");
        QTest::addColumn<QString>("text");

        QTest::newRow("topup_credit") << "topup_credit" << "Top-up";
        QTest::newRow("first_bonus") << "first_bonus" << "First top-up bonus";
        QTest::newRow("session_debit") << "session_debit" << "Played";
        QTest::newRow("refund") << "refund" << "Refund";
        QTest::newRow("adjustment") << "adjustment" << "Adjustment by support";
        QTest::newRow("shortfall") << "shortfall" << "Unpaid minutes";
        QTest::newRow("held_return") << "held_return" << "Minutes returned";
        QTest::newRow("hold_debit") << "hold_debit" << "Held the PC";
        QTest::newRow("cancel_minimum_debit") << "cancel_minimum_debit" << "Cancel minimum";
        // The deck has no word for a kind it does not list, and a guess would be an invented string.
        QTest::newRow("a kind the deck does not list") << "chargeback" << "";
    }

    void ledgerKindText()
    {
        QFETCH(QString, key);
        QFETCH(QString, text);
        QCOMPARE(::ledgerKindText(key), text);
    }

    void jordanTimeReadsAnInstantInJordanTimeInEnglishWhateverTheMachineIs_data()
    {
        QTest::addColumn<QString>("instant");
        QTest::addColumn<QString>("text");

        // Jordan has been on UTC+3 all year since 28 October 2022.
        QTest::newRow("a summer evening") << "2026-09-12T18:40:00Z" << "Sat 12 Sep, 21:40";
        QTest::newRow("a winter noon") << "2026-01-15T10:00:00Z" << "Thu 15 Jan, 13:00";
        QTest::newRow("across midnight") << "2026-09-12T21:30:00Z" << "Sun 13 Sep, 00:30";
        QTest::newRow("no leading zero on the day") << "2026-03-05T05:07:00Z" << "Thu 5 Mar, 08:07";
        QTest::newRow("fractional seconds") << "2026-09-12T18:40:00.123456Z" << "Sat 12 Sep, 21:40";
        // The same instant, said with another offset, reads the same.
        QTest::newRow("an offset of +00:00") << "2026-09-12T18:40:00+00:00" << "Sat 12 Sep, 21:40";
        QTest::newRow("already Jordan's own offset") << "2026-09-12T21:40:00+03:00" << "Sat 12 Sep, 21:40";
        QTest::newRow("another zone's offset") << "2026-09-12T14:40:00-04:00" << "Sat 12 Sep, 21:40";
        // A timestamp with no zone at all is read as UTC, which is what every stored instant is.
        QTest::newRow("no zone at all") << "2026-09-12T18:40:00" << "Sat 12 Sep, 21:40";
        QTest::newRow("empty") << "" << "";
        QTest::newRow("not a time") << "yesterday" << "";
    }

    void jordanTimeReadsAnInstantInJordanTimeInEnglishWhateverTheMachineIs()
    {
        QFETCH(QString, instant);
        QFETCH(QString, text);
        QCOMPARE(jordanDateTimeText(instant), text);
    }

    void jordanTimeUsesTheJordanZoneItselfWhereTheMachineHasIt()
    {
        // Not a check of the fallback: on a machine whose zone data has Jordan in it, the answer is the
        // zone's own. A winter before Jordan gave up daylight saving was UTC+2.
        const QTimeZone amman(QByteArrayLiteral("Asia/Amman"));
        if (!amman.isValid()) {
            QSKIP("this machine has no Asia/Amman zone data; the fixed +03:00 fallback answers instead");
        }
        QCOMPARE(jordanDateTimeText(QStringLiteral("2020-01-15T10:00:00Z")),
                 QStringLiteral("Wed 15 Jan, 12:00"));
        QCOMPARE(jordanDateTimeText(QStringLiteral("2020-07-15T10:00:00Z")),
                 QStringLiteral("Wed 15 Jul, 13:00"));
    }

    void theProfilesWebsiteLinkOpensTheOriginItselfAndNothingElse()
    {
        SeatHubClient client;
        reachHome(client, 10);

        QCOMPARE(client.websiteUrl(QStringLiteral("home")), QStringLiteral("https://rentapc.online"));

        QList<QUrl> opened;
        client.setUrlOpener([&opened](const QUrl& url) {
            opened.append(url);
            return true;
        });
        QVERIFY(client.openWebsite(QStringLiteral("home")));
        QCOMPARE(opened.size(), 1);
        QCOMPARE(opened.at(0).toString(), QStringLiteral("https://rentapc.online"));
        QVERIFY(opened.at(0).path().isEmpty());
        QVERIFY(opened.at(0).query().isEmpty());
        const QString text = opened.at(0).toString();
        QVERIFY2(!text.contains(QStringLiteral("opaque-access-token")), qPrintable(text));
        QVERIFY2(!text.contains(QStringLiteral("lina")), qPrintable(text));
    }

    // --- the one hours-and-minutes formatter (OD-01) ---------------------------------------------

    void durationText_isHoursAndMinutesAndNeverARawMinuteCount_data()
    {
        QTest::addColumn<qint64>("minutes");
        QTest::addColumn<QString>("plain");
        QTest::addColumn<QString>("signedText");

        QTest::newRow("zero") << qint64(0) << QStringLiteral("0 min") << QStringLiteral("0 min");
        QTest::newRow("under an hour") << qint64(45) << QStringLiteral("45 min")
                                       << QStringLiteral("+45 min");
        QTest::newRow("one minute") << qint64(1) << QStringLiteral("1 min")
                                    << QStringLiteral("+1 min");
        QTest::newRow("59 minutes") << qint64(59) << QStringLiteral("59 min")
                                    << QStringLiteral("+59 min");
        QTest::newRow("a whole hour keeps its minutes") << qint64(60) << QStringLiteral("1 h 00 min")
                                                        << QStringLiteral("+1 h 00 min");
        QTest::newRow("three whole hours") << qint64(180) << QStringLiteral("3 h 00 min")
                                           << QStringLiteral("+3 h 00 min");
        QTest::newRow("two and a quarter") << qint64(135) << QStringLiteral("2 h 15 min")
                                           << QStringLiteral("+2 h 15 min");
        QTest::newRow("minutes are two digits from one hour up") << qint64(65)
                                                                 << QStringLiteral("1 h 05 min")
                                                                 << QStringLiteral("+1 h 05 min");
        QTest::newRow("a long balance") << qint64(6000) << QStringLiteral("100 h 00 min")
                                        << QStringLiteral("+100 h 00 min");
        QTest::newRow("a debit") << qint64(-45) << QStringLiteral("-45 min")
                                 << QStringLiteral("-45 min");
        QTest::newRow("a debit over an hour") << qint64(-65) << QStringLiteral("-1 h 05 min")
                                              << QStringLiteral("-1 h 05 min");
    }

    // --- Phase 5 plan 10: the credit and the low-balance warnings, on the liveness tick -------------------

    void theWalletIsReadOnTheLivenessTickAndReachesTheHudWhileTheFacadesThreadIsSuspended()
    {
        // The whole of this rests on this: nothing in the client knew the balance during a stream,
        // and the one thread that is stopped for the stream is the facade's. The reads are made and
        // Time left is fed on the network thread; this test never runs its own event loop, so a
        // design that hopped to the facade's thread to update it would leave the value at the seed.
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, /*home*/ 40, /*wallet*/ 7);
        QVERIFY(!QTest::currentTestFailed());

        // At the first frame: the seed Home read is on the HUD (D-16: never shown, but recorded).
        QVERIFY(client.hud()->creditMinutes() >= 0);

        // A liveness tick inside the stream reads the wallet; the server's answer replaces the seed
        // and, at seven minutes, arms the D-11 reminder. The session's opening read (made at
        // `beginSession()`, before the HUD's session began) may or may not have reached the HUD, so
        // one tick is driven and waited for (`settleIntoTheStream`). The HUD's own direct connection
        // was made in the facade's constructor, ahead of the counter this waits on, so the value is
        // on the HUD by the time the wait returns - read here with no event loop having run.
        QVERIFY2(settleIntoTheStream(client, &ticks), "no wallet answer came back on the tick");
        QCOMPARE(client.hud()->creditMinutes(), qint64(7));
        client.hud()->tick();
        QVERIFY2(!client.hud()->compositor().composedBottom().isNull(),
                 "seven minutes must show Time left (D-11)");

        // The facade's own properties have not moved: they are marshalled to its thread, which has
        // not run. They catch up when it does - and the value they end on is the server's.
        QCOMPARE(client.balanceMinutes(), qint64(40));
        QTRY_COMPARE_WITH_TIMEOUT(client.balanceMinutes(), qint64(7), 15000);
        QCOMPARE(client.balanceText(), QStringLiteral("7 min"));

        endStreaming(client, engine);
    }

    void theWalletIsReadOnTheExistingTickAndNowhereElse()
    {
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 90, 90);
        QVERIFY(!QTest::currentTestFailed());

        // D-11: the stage moving to "streaming" inside `beginStreaming` (`handleConnectionStarted`)
        // reports at once, the same way any stage change does, and that report carries no wallet
        // read. It is queued to the network thread with nothing ordering it against the opening
        // read's answer, so the totals are captured only once it has certainly been sent: after
        // `settleIntoTheStream`, whose tick runs behind it. Sampled earlier, it could land between
        // the two samples and be counted as a third report with no read (06.3 test-race fix).
        QVERIFY(settleIntoTheStream(client, &ticks));
        const int reportsBeforeTicks = m_fake->countOfPathEndingWith(QStringLiteral("/liveness"));
        const int readsBeforeTicks = ticks.read.load() + ticks.failed.load();
        const int walletGetsBeforeTicks = m_fake->countOfPathEndingWith(QStringLiteral("/api/wallet"));

        // Two more ticks, and each is one liveness report and one wallet read: the read has no
        // cadence of its own. A tick sends its report in the same call that sends its read, before
        // either can be answered, so both counts are final once the read's answer is in. The read is
        // counted twice over: as the reporter's own answer, and as a `GET /api/wallet` on the wire -
        // the second is what would see a read that came from anywhere but a tick.
        QVERIFY(tickAndWait(client, &ticks));
        QVERIFY(tickAndWait(client, &ticks));
        const int reports =
            m_fake->countOfPathEndingWith(QStringLiteral("/liveness")) - reportsBeforeTicks;
        const int reads = ticks.read.load() + ticks.failed.load() - readsBeforeTicks;
        const int walletGets =
            m_fake->countOfPathEndingWith(QStringLiteral("/api/wallet")) - walletGetsBeforeTicks;
        QCOMPARE(reports, 2);
        QCOMPARE(reads, reports);
        QCOMPARE(walletGets, reports);

        // And the source agrees: the reporter still has its two locked constants and no third.
        // (`kIntervalMs` is D-31's 10 seconds; the grace is the server's 30.)
        const QString dir = seathubSourceDir();
        QVERIFY2(!dir.isEmpty(), "app/seathub could not be found from the test binary");
        QFile header(dir + QStringLiteral("/liveness_timer.h"));
        QVERIFY(header.open(QIODevice::ReadOnly));
        const QString text = QString::fromUtf8(header.readAll());
        QCOMPARE(text.count(QStringLiteral("static const int k")), 2);
        QVERIFY(text.contains(QStringLiteral("kIntervalMs = 10000")));
        QFile hud(dir + QStringLiteral("/hud_overlay.cpp"));
        QVERIFY(hud.open(QIODevice::ReadOnly));
        QVERIFY2(!QString::fromUtf8(hud.readAll()).contains(QStringLiteral("SDL_AddTimer(kWallet")),
                 "the HUD must not run a wallet timer of its own");

        endStreaming(client, engine);
    }

    void aFailedWalletReadKeepsTheHudsLastValueAndFiresNothing()
    {
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 90, 30);
        QVERIFY(!QTest::currentTestFailed());
        // A read inside the stream first, so the HUD's last value is the server's 30 and not the
        // seed, and no answer is in flight to be counted against the failures below.
        QVERIFY(settleIntoTheStream(client, &ticks));
        QCOMPARE(client.hud()->creditMinutes(), qint64(30));

        struct Failure { int status; QByteArray body; const char* what; };
        const Failure failures[] = {
            { 0, QByteArray(), "the control plane is unreachable" },
            { 500, errorJson(QStringLiteral("Something went wrong."), QStringLiteral("SH-9K2XQ1")),
              "a server error" },
            { 200, QByteArrayLiteral("{}"), "an answer with no balance in it" },
            { 401, refusedBody(), "a rejected credential" },
        };
        for (const Failure& failure : failures) {
            m_fake->answerWallet(failure.status, failure.body);
            const int failedBefore = ticks.failed.load();
            QVERIFY2(tickAndWait(client, &ticks), failure.what);
            QCOMPARE(ticks.failed.load(), failedBefore + 1);

            // Nothing changed: the last value stays, and Time left shows nothing (thirty is above
            // the reminder).
            QCOMPARE(client.hud()->creditMinutes(), qint64(30));
            client.hud()->tick();
            QVERIFY(client.hud()->compositor().composedBottom().isNull());
        }

        // Not even a rejected credential ends the stream or signs anybody out from a wallet read.
        QCOMPARE(client.appState(), QStringLiteral("streaming"));
        QVERIFY(client.signedIn());

        // A later read that succeeds is taken up as if nothing had happened.
        m_fake->answerWallet(200, walletBody(9));
        QVERIFY(tickAndWait(client, &ticks));
        QCOMPARE(client.hud()->creditMinutes(), qint64(9));
        client.hud()->tick();
        QVERIFY2(!client.hud()->compositor().composedBottom().isNull(),
                 "nine minutes must show Time left (D-11)");

        endStreaming(client, engine);
    }

    // [Renamed from `eachThresholdFiresExactlyOnceAcrossASession` (D-12/D-21): the CUST-15 once-
    // per-session cards this test used to pin are retired by Plan 22's D-11 rule, whose reminder
    // is armed once per top-up-or-session, not once per session outright - the top-up assertion at
    // the end is the rule change, not a bent test.]
    void theReminderArmsAtTenCriticalHoldsFromFiveAndATopUpReArms()
    {
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 90, 90);
        QVERIFY(!QTest::currentTestFailed());
        // The seed is also 90, so the HUD's value alone cannot say a read has landed; the settle's
        // tick can, and it leaves no earlier answer in flight to arrive one step late in the loop.
        QVERIFY(settleIntoTheStream(client, &ticks));
        QCOMPARE(client.hud()->creditMinutes(), qint64(90));
        client.hud()->tick();
        QVERIFY2(client.hud()->compositor().composedBottom().isNull(), "ninety minutes shows nothing");

        // One minute at a time, past both D-11 thresholds and to zero, and a read repeated at each.
        for (int minutes = 15; minutes >= 0; --minutes) {
            m_fake->answerWallet(200, walletBody(minutes));
            QVERIFY(tickAndWait(client, &ticks));
            QVERIFY(tickAndWait(client, &ticks));   // the same balance again changes nothing
            QCOMPARE(client.hud()->creditMinutes(), qint64(minutes));
            client.hud()->tick();

            // Robust assertion points only: the reminder's own one-minute window runs on the real
            // monotonic clock here (the facade injects none), so only the boundary readings - the
            // reminder's own arming point, and everything at or below the final threshold - are
            // guaranteed regardless of how much real time this loop takes.
            if (minutes == 10) {
                QVERIFY2(!client.hud()->compositor().composedBottom().isNull(),
                         "ten minutes arms the reminder");
            }
            if (minutes <= 5) {
                QVERIFY2(!client.hud()->compositor().composedBottom().isNull(),
                         qPrintable(QStringLiteral("%1 min must show Time left (D-11 final)")
                                        .arg(minutes)));
            }
        }

        // A top-up mid-stream re-arms the rule (D-21): still above ten (sixty) hides it, and the
        // descent to eight - inside the 6-10 band - shows the reminder again, unlike the retired
        // once-per-session cards this test used to assert.
        m_fake->answerWallet(200, walletBody(60));
        QVERIFY(tickAndWait(client, &ticks));
        client.hud()->tick();
        QVERIFY2(client.hud()->compositor().composedBottom().isNull(), "a top-up above ten hides it");
        m_fake->answerWallet(200, walletBody(8));
        QVERIFY(tickAndWait(client, &ticks));
        client.hud()->tick();
        QVERIFY2(!client.hud()->compositor().composedBottom().isNull(),
                 "D-21: a top-up into 6-10 re-arms the reminder");

        endStreaming(client, engine);
    }

    // [Renamed from `aSessionThatBeginsUnderTwoMinutesFiresOnlyTheLowerWarning` (D-11): the
    // once-per-session "lower warning" this test used to pin is retired - the state machine has no
    // "warnings" to fire independently any more, only Critical from any state.]
    void aSessionThatBeginsAtOrBelowFiveShowsCriticalAtOnce()
    {
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 90, 1);
        QVERIFY(!QTest::currentTestFailed());
        // The opening read may have landed before the HUD's session began (and been dropped); the
        // settle's tick is a read inside it.
        QVERIFY(settleIntoTheStream(client, &ticks));
        QCOMPARE(client.hud()->creditMinutes(), qint64(1));

        client.hud()->tick();
        QVERIFY2(!client.hud()->compositor().composedBottom().isNull(),
                 "one minute shows Time left at once (D-11 Critical)");

        endStreaming(client, engine);
    }

    // T057 / ADR-0080: a warm-return session may now start below the 15-minute Play floor, so the
    // first in-stream read at 6-10 minutes must arm the white reminder at once - through the real
    // client path (liveness report -> wallet read -> HUD), never from the pre-stream balance. The
    // one-minute window and the red final run on the HUD's injected clock (`tst_hud_bitmap`).
    void aWarmReturnThatBeginsBetweenSixAndTenShowsTheReminderAtOnce()
    {
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        WalletTicks ticks;
        // Home showed forty minutes before the stream; the first in-stream read says eight.
        beginStreaming(client, engine, &ticks, 40, 8);
        QVERIFY(!QTest::currentTestFailed());
        QVERIFY(settleIntoTheStream(client, &ticks));
        QCOMPARE(client.hud()->creditMinutes(), qint64(8));

        client.hud()->tick();
        const QImage frame = client.hud()->compositor().composedBottom();
        QVERIFY2(!frame.isNull(), "an eight-minute first read shows Time left at once");

        int white = 0;
        int red = 0;
        for (int y = 0; y < frame.height(); ++y) {
            for (int x = 0; x < frame.width(); ++x) {
                const QRgb pixel = frame.pixel(x, y);
                if (qAlpha(pixel) != 255) {
                    continue;
                }
                white += (pixel == kOsdValue) ? 1 : 0;
                red += (pixel == kOsdDestructive) ? 1 : 0;
            }
        }
        QVERIFY2(white > 0, "the reminder is white (osdValueDefault)");
        QCOMPARE(red, 0);   // not Critical: eight is above the five-minute final threshold

        endStreaming(client, engine);
    }

    void theFirstReadFailingLeavesTheSeedOnTheHudAndFiresNothing()
    {
        // Home said one minute a moment ago; the wallet cannot be reached now. A warning built on a
        // balance that may be stale would spend a threshold the real one has not reached, so the seed
        // is shown and nothing fires until a read has actually answered.
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        WalletTicks ticks;
        reachHome(client, 1);
        QVERIFY(!QTest::currentTestFailed());
        client.session()->attachSession(engine);
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        m_fake->answerWallet(0, QByteArray());
        connect(client.liveness(), &LivenessTimer::walletReadFailed, &client,
                [&ticks]() { ticks.failed.fetch_add(1); }, Qt::DirectConnection);

        client.beginSession(QStringLiteral("s-live"));
        emit engine->connectionStarted();
        // The opening read fails at `beginSession()`, which may be before the HUD's session began and
        // so prove nothing about the HUD. The settle's tick is a failed read inside the stream.
        QVERIFY(settleIntoTheStream(client, &ticks));
        QCOMPARE(ticks.failed.load(), 2);

        QCOMPARE(client.hud()->creditMinutes(), qint64(1));
        client.hud()->tick();
        QVERIFY2(client.hud()->compositor().composedBottom().isNull(),
                 "the seed alone must not show Time left (D-16) - a failed read fires nothing");

        endStreaming(client, engine);
    }

    void theRemainingCreditIsNeverDerivedFromTheLeasesHorizon()
    {
        // The horizon (`authorized_through`) is advisory: the facade arms its stop from it (D-33) and
        // nothing else reads it. The HUD and the liveness reporter's code, which is where the credit
        // comes from, name it nowhere. (The reporter's header explains the horizon in a comment, as the
        // backstop this report is not, so it is the code that is checked, not that page.)
        const QString dir = seathubSourceDir();
        QVERIFY2(!dir.isEmpty(), "app/seathub could not be found from the test binary");
        for (const char* name : {"hud_overlay.cpp", "hud_overlay.h", "liveness_timer.cpp"}) {
            QFile file(dir + QLatin1Char('/') + QLatin1String(name));
            QVERIFY(file.open(QIODevice::ReadOnly));
            const QString text = QString::fromUtf8(file.readAll());
            QVERIFY2(!text.contains(QStringLiteral("authorized_through"))
                         && !text.contains(QStringLiteral("authorizedThrough")),
                     name);
        }
    }

    void durationText_isHoursAndMinutesAndNeverARawMinuteCount()
    {
        QFETCH(qint64, minutes);
        QFETCH(QString, plain);
        QFETCH(QString, signedText);

        QCOMPARE(durationText(minutes), plain);
        QCOMPARE(signedDurationText(minutes), signedText);
    }

    // --- Plan 15 (Task 2): the facade's own telemetry identity wiring --------------------------

    void identityAfterInteractiveSignInSetsUserAndIssuesOneTelemetryRequest()
    {
        SeatHubClient client;
        isolateStore(client);
        armControlPlane(client);
        m_fake->answerLogin(200, QByteArrayLiteral("{\"access_token\":\"sb_at_identity\"}"));
        m_fake->answerMe(200, accountBody());
        m_fake->answerWallet(200, walletBody(10));
        const int telemetryBefore = m_fake->countOfPathEndingWith(QStringLiteral("/api/me/telemetry"));

        QSignalSpy accepted(&client, &SeatHubClient::passwordSignInAccepted);
        client.signInWithPassword(QStringLiteral("lina@example.com"), QStringLiteral("hunter22hunter"));
        QTRY_COMPARE_WITH_TIMEOUT(accepted.count(), 1, 15000);

        QTRY_COMPARE_WITH_TIMEOUT(SeatHubTelemetry::currentUserId(),
                                  QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e"), 15000);
        QVERIFY(SeatHubTelemetry::signedIn());
        QTRY_COMPARE_WITH_TIMEOUT(
            m_fake->countOfPathEndingWith(QStringLiteral("/api/me/telemetry")),
            telemetryBefore + 1, 15000);
    }

    void identityAfterRestoreSetsUserAndIssuesOneTelemetryRequest()
    {
        SeatHubClient client;
        isolateStore(client);
        const int telemetryBefore = m_fake ? m_fake->countOfPathEndingWith(QStringLiteral("/api/me/telemetry")) : 0;

        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        QCOMPARE(SeatHubTelemetry::currentUserId(),
                 QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e"));
        QVERIFY(SeatHubTelemetry::signedIn());
        QTRY_COMPARE_WITH_TIMEOUT(
            m_fake->countOfPathEndingWith(QStringLiteral("/api/me/telemetry")),
            telemetryBefore + 1, 15000);
    }

    void restore401ClearsUser()
    {
        SeatHubClient client;
        QString tokenPath;
        QVERIFY(storeACredential(client, &tokenPath));
        armControlPlane(client);
        m_fake->answerMe(401, refusedBody());

        // A user identity first, the way a previous process's own restore would have left it -
        // otherwise "cleared" is indistinguishable from "never set".
        SeatHubTelemetry::setUser(QStringLiteral("stale-account-id"));

        client.restoreSession();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("signed_out"), 15000);

        QVERIFY(SeatHubTelemetry::currentUserId().isEmpty());
        QVERIFY(!SeatHubTelemetry::signedIn());
    }

    void beginSessionSetsSessionIdAndSessionStateAddsHostId()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        QCOMPARE(SeatHubTelemetry::currentSessionId(), QStringLiteral("s-stages"));
        QVERIFY(SeatHubTelemetry::currentHostId().isEmpty());

        SessionInfo info = sessionIn(QStringLiteral("PREPARING"));
        info.hostId = QStringLiteral("host-42");
        report(client, info);

        QCOMPARE(SeatHubTelemetry::currentHostId(), QStringLiteral("host-42"));
        QCOMPARE(SeatHubTelemetry::currentSessionId(), QStringLiteral("s-stages"));
    }

    void beginPlayRequestSetsTraceIdAndIssuesOneTelemetryRequest()
    {
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        const int telemetryBefore = m_fake->countOfPathEndingWith(QStringLiteral("/api/me/telemetry"));
        const int beforePlay = m_fake->requestPaths().size();

        // The rig stays "not ready" (409) rather than failing pairing outright (the default 404):
        // this Play's trace id must still be in place a moment later, which a failed pairing
        // would already have cleared (`clearThisPlaysTraceIdAfterAnyQueuedLivenessReport()`).
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-telemetry-play\"}"));
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 15000);
        emit engine->connectionStarted();
        QVERIFY2(!client.attachedSessionId().isEmpty(), "a session that streamed stays attached");

        QVERIFY(!SeatHubTelemetry::currentTraceId().isEmpty());
        // The session create is still the first request a Play makes (the existing trace-id tests
        // index requests the same way) - the telemetry refresh rides right after it.
        QVERIFY(m_fake->requestPaths().size() > beforePlay);
        QCOMPARE(m_fake->requestPaths().at(beforePlay), QStringLiteral("/api/sessions"));
        QTRY_COMPARE_WITH_TIMEOUT(
            m_fake->countOfPathEndingWith(QStringLiteral("/api/me/telemetry")),
            telemetryBefore + 1, 15000);
    }

    void signOutClearsUserSessionAndTrace()
    {
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        // Kept pending (409), not failed (the default 404): the trace id this Play minted must
        // still be current when sign-out clears it, not already cleared by a failed pairing.
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-signout\"}"));
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 15000);
        emit engine->connectionStarted();
        QVERIFY2(!client.attachedSessionId().isEmpty(), "a session that streamed stays attached");

        QVERIFY(!SeatHubTelemetry::currentUserId().isEmpty());
        QCOMPARE(SeatHubTelemetry::currentSessionId(), QStringLiteral("s-signout"));
        QVERIFY(!SeatHubTelemetry::currentTraceId().isEmpty());
        QVERIFY(SeatHubTelemetry::signedIn());

        client.signOut();

        QVERIFY(SeatHubTelemetry::currentUserId().isEmpty());
        QVERIFY(SeatHubTelemetry::currentSessionId().isEmpty());
        QVERIFY(SeatHubTelemetry::currentTraceId().isEmpty());
        QVERIFY(!SeatHubTelemetry::signedIn());
    }

    void teardownClearsSessionAndTrace()
    {
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        client.controlPlane()->setBaseUrl(QStringLiteral("https://control.invalid"));
        client.controlPlane()->setAccessToken(QString::fromLatin1(kAccessToken));
        client.teardown()->setVerifyIntervalMs(1);

        QString tokenPath;
        QVERIFY(storeACredential(client, &tokenPath));

        client.beginSession(QStringLiteral("session-td"));
        SeatHubTelemetry::setTrace(QStringLiteral("11111111111111111111111111111111"));
        armControlPlane(client);

        QSignalSpy completed(client.teardown(), &TeardownController::teardownCompleted);
        emit engine->readyForDeletion();
        QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 15000);

        // The clearing is an effect of the teardown finishing, not of the signal itself: wait on it.
        QTRY_VERIFY_WITH_TIMEOUT(SeatHubTelemetry::currentSessionId().isEmpty(), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(SeatHubTelemetry::currentHostId().isEmpty(), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(SeatHubTelemetry::currentTraceId().isEmpty(), 15000);
    }

    // --- 06.1-19/J-07: a dropped stream comes back on the same session ---------------------------

    void aGracefulQuitStillEnds()
    {
        auto* engine = new FakeEngineSession;
        SeatHubClient client;
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 90, 80);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-live"), QStringLiteral("COMPLETED"),
                              QStringLiteral("CUSTOMER_ENDED"));

        emitConnectionTerminated(0); // ML_ERROR_GRACEFUL_TERMINATION - a real code, not "no error"
        emit engine->displayLaunchError(QStringLiteral("Connection terminated"));
        QCOMPARE(client.appState(), QStringLiteral("streaming")); // Moonlight's own message stays; no SeatHub error view

        emit engine->readyForDeletion();
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-live/end")), 15000);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-live/end")), 1);
    }

    void anOfflineEndIsSavedAndResentUntilConfirmed()
    {
        FakeEngineSession engine;
        WalletTicks ticks;
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        beginStreaming(client, &engine, &ticks, 90, 80);
        client.teardown()->setVerifyIntervalMs(1);

        const QString outboxFile =
            QDir(m_dir->path()).filePath(QStringLiteral("end-outbox/s-live.json"));
        QVERIFY(!QFile::exists(outboxFile));

        // The control plane is unreachable for this End.
        m_fake->answerEnd(0);

        emitConnectionTerminated(0);
        emit engine.displayLaunchError(QStringLiteral("Connection terminated"));
        emit engine.readyForDeletion();

        // The End is on disk, tagged to the account, even though no POST could be answered.
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(outboxFile), 5000);
        QVERIFY(client.hasSavedEnd());
        QCOMPARE(client.homeStatus(), QStringLiteral("ending"));
        {
            QFile file(outboxFile);
            QVERIFY(file.open(QIODevice::ReadOnly));
            const QJsonObject entry = QJsonDocument::fromJson(file.readAll()).object();
            QCOMPARE(entry.value(QStringLiteral("account_id")).toString(),
                     QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e"));
            QCOMPARE(entry.value(QStringLiteral("session_id")).toString(), QStringLiteral("s-live"));
        }

        // The server answers 2xx; the next attempt drops the record and Home is ready again.
        m_fake->answerEnd(200);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(outboxFile), 10000);
        QVERIFY(!client.hasSavedEnd());
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));
    }

    void aSavedEndSurvivesARestartAndIsSentBeforePlay()
    {
        // Exactly the record a crashed run leaves behind on disk - the real protected writer shape
        // (`<session>.protected`, delivery + report), written before this run starts.
        const QString outboxDir = QDir(m_dir->path()).filePath(QStringLiteral("end-outbox"));
        const QString outboxFile = QDir(outboxDir).filePath(QStringLiteral("s-live.protected"));
        QVERIFY(QDir().mkpath(outboxDir));
        {
            QJsonObject report;
            report.insert(QStringLiteral("hold"), false);
            QJsonObject object;
            object.insert(QStringLiteral("account_id"),
                          QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e"));
            object.insert(QStringLiteral("session_id"), QStringLiteral("s-live"));
            object.insert(QStringLiteral("failed"), false);
            object.insert(QStringLiteral("delivery"), QStringLiteral("protected"));
            object.insert(QStringLiteral("report"), report);
            QFile file(outboxFile);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write(QJsonDocument(object).toJson(QJsonDocument::Compact));
        }

        // The restart: a fresh client signs in and finds the saved End on the way in.
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);

        // It was re-sent and confirmed as part of signing in, before any Play.
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(outboxFile), 10000);
        QVERIFY(!client.hasSavedEnd());
        QVERIFY(m_fake->countOfPathEndingWith(QStringLiteral("/end-before-stream")) >= 1);

        // Nothing is re-sent at Play: the record was already confirmed before it.
        const int endsBeforePlay =
            m_fake->countOfPathEndingWith(QStringLiteral("/end-before-stream"));
        client.start();
        QTest::qWait(200);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end-before-stream")),
                 endsBeforePlay);
    }

    /// Task 3 pin (post-code): a fresh facade started on a written journal row posts it once on
    /// the row's own route with the mode-specific builder's exact body, never on the alternative,
    /// and keeps Home ending until the answer arrives. The outbox-level reader matrix is pinned
    /// separately in `anEndChoiceSurvivesTheOutboxUnchanged`; this is its facade half.
    void aFreshFacadePostsEachSavedJournalRowOnItsOwnRoute()
    {
        struct Row
        {
            const char* name;
            const char* fileName;
            const char* delivery;  // nullptr for an unmarked historical record
            bool failed;
            const char* report;    // compact JSON object
            bool protectedRoute;
        };
        const QList<Row> rows = {
            { "legacy ok", "s-journal.json", nullptr, false, "{}", false },
            { "legacy failed", "s-journal.json", nullptr, true,
              "{\"stage\":\"connecting\",\"port_test\":{\"failed_mask\":16,"
              "\"outcome\":\"failed\"}}", false },
            { "protected", "s-journal.protected", "protected", false, "{\"hold\":true}", true },
            { "active", "s-journal.protected", "active", false,
              "{\"hold\":true,\"hold_minutes\":10,\"hold_minimum_disclosed\":true}", false },
            { "unmarked historical hold", "s-journal.json", nullptr, false, "{\"hold\":true}",
              true },
            { "unmarked historical hold failed", "s-journal.json", nullptr, true,
              "{\"hold\":true}", true },
            { "unmarked explicit stop", "s-journal.json", nullptr, false, "{\"hold\":false}",
              true },
            { "unmarked explicit stop failed", "s-journal.json", nullptr, true,
              "{\"hold\":false}", true },
        };
        const QString account = QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e");
        const QString outboxDir = QDir(m_dir->path()).filePath(QStringLiteral("end-outbox"));
        QVERIFY(QDir().mkpath(outboxDir));

        for (const Row& row : rows) {
            const QString rowName = QString::fromLatin1(row.name);
            // Arm the fake before anything touches it (the suite's own crash rule), then seed the
            // row's record after sign-in so only this row's journal can be drained.
            SeatHubClient client;
            client.setReconnectJitterProvider([]() { return 0.0; });
            reachHome(client, 90);
            QVERIFY2(!QTest::currentTestFailed(), qPrintable(rowName));

            // One record only: a row must not inherit the previous row's journal or holds.
            for (const QString& stale : { QStringLiteral("s-journal.json"),
                                          QStringLiteral("s-journal.protected") }) {
                QFile::remove(QDir(outboxDir).filePath(stale));
            }
            QJsonObject object;
            object.insert(QStringLiteral("account_id"), account);
            object.insert(QStringLiteral("session_id"), QStringLiteral("s-journal"));
            object.insert(QStringLiteral("failed"), row.failed);
            object.insert(QStringLiteral("report"),
                          QJsonDocument::fromJson(QByteArray(row.report)).object());
            if (row.delivery) {
                object.insert(QStringLiteral("delivery"), QString::fromLatin1(row.delivery));
                if (QLatin1String(row.delivery) == QLatin1String("active")) {
                    object.insert(QStringLiteral("active_end_confirmed"), true);
                }
            }
            const QString recordPath = QDir(outboxDir).filePath(QString::fromLatin1(row.fileName));
            {
                QFile file(recordPath);
                QVERIFY2(file.open(QIODevice::WriteOnly | QIODevice::Truncate), qPrintable(rowName));
                file.write(QJsonDocument(object).toJson(QJsonDocument::Compact));
            }
            const auto readBytes = [recordPath]() {
                QFile file(recordPath);
                return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
            };
            const QByteArray savedBytes = readBytes();

            // Wake the drain; hold its one reply so the row can inspect the single send.
            m_fake->setEndProbe([]() { return true; });
            m_fake->holdEndOccurrence(1);
            const QString endPath = QStringLiteral("/api/sessions/s-journal/end");
            const QString protectedPath = QStringLiteral("/api/sessions/s-journal/end-before-stream");
            const int endBefore = m_fake->countOfPathEndingWith(endPath);
            const int protectedBefore = m_fake->countOfPathEndingWith(protectedPath);
            QMetaObject::invokeMethod(&client, "onNetworkBack");

            const QString routePath = row.protectedRoute ? protectedPath : endPath;
            QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(routePath),
                                      (row.protectedRoute ? protectedBefore : endBefore) + 1, 10000);
            QCOMPARE(m_fake->countOfPathEndingWith(row.protectedRoute ? endPath : protectedPath),
                     row.protectedRoute ? endBefore : protectedBefore);

            EndOutbox reader(outboxDir);
            const QList<EndOutbox::Entry> entries = reader.entriesForAccount(account);
            QCOMPARE(entries.size(), 1);
            const EndOutbox::Entry entry = entries.first();
            QByteArray expected;
            switch (entry.delivery) {
            case EndDelivery::Protected:
                expected = ControlPlaneClient::buildProtectedEndRequest(entry.failed, entry.report);
                break;
            case EndDelivery::Active:
                expected = ControlPlaneClient::buildActiveEndRequest(entry.failed, entry.report);
                break;
            case EndDelivery::Legacy:
                expected = ControlPlaneClient::buildEndRequest(entry.failed, entry.report);
                break;
            }
            const QJsonObject wireObject =
                QJsonDocument::fromJson(m_fake->bodyFor(routePath)).object();
            const QJsonObject expectedObject =
                expected.isEmpty() ? QJsonObject() : QJsonDocument::fromJson(expected).object();
            QCOMPARE(wireObject, expectedObject);
            if (entry.delivery == EndDelivery::Active) {
                QVERIFY2(wireObject.value(QStringLiteral("active_end_confirmed")).toBool(false),
                         qPrintable(rowName));
                QVERIFY2(wireObject.value(QStringLiteral("hold_minimum_disclosed")).toBool(false),
                         qPrintable(rowName));
            }
            else {
                QVERIFY2(!wireObject.contains(QStringLiteral("active_end_confirmed")),
                         qPrintable(rowName + QStringLiteral(": no inferred active marker")));
                QVERIFY2(!wireObject.contains(QStringLiteral("hold_minimum_disclosed")),
                         qPrintable(rowName + QStringLiteral(": no inferred disclosure")));
            }
            QCOMPARE(client.homeStatus(), QStringLiteral("ending"));
            QCOMPARE(readBytes(), savedBytes);

            m_fake->releaseHeldEnd();
            QTRY_VERIFY_WITH_TIMEOUT(!client.hasSavedEnd(), 10000);
            QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(recordPath), 10000);
        }
    }

    // 08-23 (B7, ADR-0203 AM-14): a saved 0.1.50 End record that carries the retired
    // `hold_minimum_disclosed` marker is replayed unchanged on the active route, marker included,
    // and its bytes on disk never change while the server holds the reply. A fresh answer no longer
    // mints that marker; only the stored record keeps it.
    void aSavedDisclosedHoldRecordReplaysByteForByte()
    {
        const QString account = accountAId();
        const QString session = QStringLiteral("s-saved-0150");
        const QString outboxDir = QDir(m_dir->path()).filePath(QStringLiteral("end-outbox"));
        QVERIFY(QDir().mkpath(outboxDir));

        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        QJsonObject report;
        report.insert(QStringLiteral("customer_quit"), true);
        report.insert(QStringLiteral("hold"), true);
        report.insert(QStringLiteral("hold_minutes"), 20);
        report.insert(QStringLiteral("hold_minimum_disclosed"), true);
        QJsonObject object;
        object.insert(QStringLiteral("account_id"), account);
        object.insert(QStringLiteral("session_id"), session);
        object.insert(QStringLiteral("failed"), false);
        object.insert(QStringLiteral("report"), report);
        object.insert(QStringLiteral("delivery"), QStringLiteral("active"));
        object.insert(QStringLiteral("active_end_confirmed"), true);
        const QString recordPath =
            QDir(outboxDir).filePath(session + QStringLiteral(".protected"));
        {
            QFile file(recordPath);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write(QJsonDocument(object).toJson(QJsonDocument::Compact));
        }
        const auto readBytes = [recordPath]() {
            QFile file(recordPath);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        const QByteArray savedBytes = readBytes();
        QVERIFY(!savedBytes.isEmpty());

        m_fake->setEndProbe([]() { return true; });
        m_fake->holdEndOccurrence(1);
        const QString endPath = QStringLiteral("/api/sessions/%1/end").arg(session);
        const int endBefore = m_fake->countOfPathEndingWith(endPath);
        QMetaObject::invokeMethod(&client, "onNetworkBack");
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(endPath), endBefore + 1, 10000);

        QCOMPARE(QByteArray(m_fake->bodyFor(endPath)),
                 QByteArrayLiteral("{\"active_end_confirmed\":true,\"hold\":true,"
                                   "\"hold_minimum_disclosed\":true,\"hold_minutes\":20}"));
        QCOMPARE(client.homeStatus(), QStringLiteral("ending"));
        QCOMPARE(readBytes(), savedBytes);

        m_fake->releaseHeldEnd();
        QTRY_VERIFY_WITH_TIMEOUT(!client.hasSavedEnd(), 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(recordPath), 10000);
    }

    // 04-26 T2 / ADR-0187 AD-1: Connecting's Cancel is a strict cancel, not the End question. It
    // posts `/cancel` once, never `/end`, never opens the dialog, and returns Home.
    void cancelConnectingBeforeTheEngineCancelsOnceAndReturnsHome()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);
        m_fake->answerCancel(200);

        seathub::g_showEndChoiceCalls = 0;
        client.cancelConnecting(nullptr);

        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        QCOMPARE(seathub::g_showEndChoiceCalls, 0);
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));

        // SOL2-05 / 08-17: a queue/fast Cancel stays immediate and carries no boot Cancel marker.
        const QJsonObject sent = QJsonDocument::fromJson(
            m_fake->bodyFor(QStringLiteral("/api/sessions/s-stages/cancel"))).object();
        QVERIFY2(!sent.contains(QStringLiteral("boot_cancel_minimum_disclosed")),
                 "an immediate queue Cancel must stay unmarked");

        // A confirmed cancel leaves no journal record behind.
        const QString journal =
            QDir(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")))
                .filePath(QStringLiteral("cancel/6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e/"
                                         "s-stages.json"));
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(journal), 10000);
    }

    // A Cancel that lost the race to ACTIVE drops its strict record and opens the one End dialog;
    // only the customer's answer there may send an End.
    void cancelThatLosesTheRaceDropsTheStrictEntryAndOpensTheEndDialog()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);
        m_fake->answerCancel(409,
                             playConflictBody(QStringLiteral("You already have a session running."),
                                             QStringLiteral("SH-4K2XQ1")));

        const QString journal =
            QDir(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")))
                .filePath(QStringLiteral("cancel/6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e/"
                                         "s-stages.json"));

        seathub::g_showEndChoiceCalls = 0;
        client.cancelConnecting(nullptr);

        QTRY_COMPARE_WITH_TIMEOUT(seathub::g_showEndChoiceCalls, 1, 15000);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(journal), 10000);

        // F1: a Lost race is not a strict cancel. A later pairing answer for the same attempt is
        // not refused: the marker was cleared and the session may still start.
        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        QVERIFY(QMetaObject::invokeMethod(
            &client, "handlePairingCompleted", Q_ARG(QString, QStringLiteral("late-lost"))));
        QCOMPARE(engine->runs.size(), 1);
        emit engine->readyForDeletion();
        client.session()->attachSession(nullptr);
        delete engine;
    }

    // --- 08-09 / H11: the dialog's answer carries whether it disclosed the stream's cost ----------

    // The lost Cancel is the one route that asks before this attempt's own stream started, so the
    // dialog must be told the stream is live from the server's ACTIVE word, not from `m_streamStarted`.
    void theLostCancelAsksOverAStream()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);
        m_fake->answerCancel(409,
                             playConflictBody(QStringLiteral("You already have a session running."),
                                             QStringLiteral("SH-4K2XQ1")));
        seathub::g_showEndChoiceCalls = 0;
        seathub::g_showEndChoiceActive = false;

        client.cancelConnecting(nullptr);

        QTRY_COMPARE_WITH_TIMEOUT(seathub::g_showEndChoiceCalls, 1, 15000);
        QVERIFY2(seathub::g_showEndChoiceActive,
                 "the server's ACTIVE word puts the stream's cost line on the dialog");
    }

    // With an adapter attached, the same route asks through the confirmed-ACTIVE entry point, never
    // the plain one, so the adapter draws the stream's cost line for the same reason.
    void theLostCancelAsksTheEngineForTheConfirmedActiveContext()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);
        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        m_fake->answerCancel(409,
                             playConflictBody(QStringLiteral("You already have a session running."),
                                             QStringLiteral("SH-4K2XQ1")));

        client.cancelConnecting(nullptr);

        QTRY_COMPARE_WITH_TIMEOUT(engine->confirmedActiveRequests.load(), 1, 15000);
        QCOMPARE(engine->endChoiceRequests.load(), 0);
        client.session()->attachSession(nullptr);
        delete engine;
    }

    // A question asked while the attempt is still connecting is not over a stream: the dialog draws
    // the free-ending line, so a Hold answered there can carry no disclosure.
    void aConnectingQuestionIsNotOverAStream()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);
        seathub::g_showEndChoiceCalls = 0;
        seathub::g_showEndChoiceActive = true;

        QVERIFY(client.requestEndChoice(nullptr));

        QCOMPARE(seathub::g_showEndChoiceCalls, 1);
        QVERIFY2(!seathub::g_showEndChoiceActive,
                 "connecting has no stream whose minimum could apply");
    }

    // An answer belongs to its attempt: a new attempt must not inherit the previous dialog's length,
    // nor its disclosure.
    void beginningAnAttemptForgetsTheLastDialogAnswer()
    {
        seathub::end_choice_detail::g_lastHoldMinutes = 30;
        seathub::end_choice_detail::g_lastHoldDisclosed = true;
        SeatHubClient client;
        isolateStore(client);
        beginStagedSession(client);

        QCOMPARE(seathub::EndChoiceDialog::chosenHoldMinutes(), -1);
        QVERIFY2(!seathub::EndChoiceDialog::chosenHoldDisclosed(),
                 "a new attempt must not inherit the previous dialog's disclosure");
    }

    // A Hold that never passed the disclosed dialog carries neither a length nor the disclosure. A
    // free-deck answer taken while the server may be ACTIVE is guarded, so the server can refuse it
    // and the customer re-answers on the active deck.
    void aGenericHoldOverAStreamCarriesNeitherLengthNorDisclosure()
    {
        const QString endPath = QStringLiteral("/api/sessions/s-live/end-before-stream");
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 10, 10);
        QVERIFY(!QTest::currentTestFailed());
        m_fake->answerSession(QStringLiteral("s-live"), QStringLiteral("CANCELLED"),
                              QStringLiteral("CUSTOMER_ENDED"));
        m_fake->answerEnd(200);

        QVERIFY(client.requestEndChoice(nullptr));
        QCOMPARE(seathub::EndChoiceDialog::chosenHoldMinutes(), -1);
        emit engine->endChoiceAnswered(EndChoiceAnswer{true, -1, false});

        QTRY_VERIFY_WITH_TIMEOUT(!m_fake->bodiesFor(endPath).isEmpty(), 30000);
        const QJsonObject sent =
            QJsonDocument::fromJson(m_fake->bodiesFor(endPath).first()).object();
        QCOMPARE(sent.value(QStringLiteral("hold")), QJsonValue(true));
        QVERIFY2(!sent.contains(QStringLiteral("hold_minutes")),
                 "a Hold with no dialog behind it must post no length");
        QVERIFY2(!sent.contains(QStringLiteral("hold_minimum_disclosed")),
                 "a Hold with no disclosed cost line must post no disclosure");
        emit engine->sessionFinished(0);
        emit engine->readyForDeletion();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        endStreaming(client, engine);
    }

    // 08-23 (B7, ADR-0203 AM-14): a fresh active Hold given on the active-stream End deck describes
    // its terms and confirms with `active_end_confirmed` alone. The dialog's retired disclosure
    // fact stays true, but the facade never turns it into `hold_minimum_disclosed` on a fresh
    // answer; that marker belongs only to an older saved record replayed unchanged.
    void aFreshActiveHoldSendsOnlyTheActiveConfirmation()
    {
        const QString endPath = QStringLiteral("/api/sessions/s-live/end");
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 10, 10);
        QVERIFY(!QTest::currentTestFailed());
        m_fake->answerSession(QStringLiteral("s-live"), QStringLiteral("CANCELLED"),
                              QStringLiteral("CUSTOMER_ENDED"));
        m_fake->answerEnd(200);

        QVERIFY(client.requestEndChoice(nullptr));
        // The real dialog has just read its length and drawn the active-stream cost line.
        seathub::end_choice_detail::g_lastHoldMinutes = 20;
        seathub::end_choice_detail::g_lastHoldDisclosed = true;
        emit engine->endChoiceAnswered(EndChoiceAnswer{true, 20, true});

        QTRY_VERIFY_WITH_TIMEOUT(!m_fake->bodiesFor(endPath).isEmpty(), 30000);
        const QByteArray body = m_fake->bodiesFor(endPath).first();
        const QJsonObject sent = QJsonDocument::fromJson(body).object();
        QCOMPARE(sent.value(QStringLiteral("hold")), QJsonValue(true));
        QCOMPARE(sent.value(QStringLiteral("hold_minutes")).toInt(), 20);
        QCOMPARE(sent.value(QStringLiteral("active_end_confirmed")), QJsonValue(true));
        QVERIFY2(!sent.contains(QStringLiteral("hold_minimum_disclosed")),
                 "a fresh active Hold must not send the retired hold_minimum_disclosed marker");
        QCOMPARE(QByteArray(body), QByteArrayLiteral(
            "{\"active_end_confirmed\":true,\"hold\":true,\"hold_minutes\":20}"));
        emit engine->sessionFinished(0);
        emit engine->readyForDeletion();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        endStreaming(client, engine);
    }

    // The server could not be reached: the sentence shows, the app stays on Connecting, and the
    // strict record is kept for the next launch. It never posts `/end` on its own.
    void cancelConnectingThatCannotBeConfirmedKeepsTheJournalAndShowsTheLine()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);
        m_fake->answerCancel(0);

        seathub::g_showEndChoiceCalls = 0;
        client.cancelConnecting(nullptr);

        QTRY_VERIFY_WITH_TIMEOUT(client.cancelUnconfirmed(), 15000);
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        QCOMPARE(seathub::g_showEndChoiceCalls, 0);

        const QString journal =
            QDir(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")))
                .filePath(QStringLiteral("cancel/6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e/"
                                         "s-stages.json"));
        QVERIFY(QFile::exists(journal));
    }

    // A crash between the Cancel tap and its confirmation leaves the record on disk; the relaunch
    // replays it through `/cancel` and removes it only once the server confirms.
    void aJournalledCancelIsReplayedOnRelaunchAndDeletedOnlyWhenConfirmed()
    {
        const QString journal =
            QDir(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")))
                .filePath(QStringLiteral("cancel/6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e/"
                                         "s-live.json"));
        QVERIFY(QDir().mkpath(QFileInfo(journal).absolutePath()));
        {
            QFile file(journal);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write(QJsonDocument(QJsonObject{
                { QStringLiteral("account_id"),
                  QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e") },
                { QStringLiteral("session_id"), QStringLiteral("s-live") },
            }).toJson(QJsonDocument::Compact));
        }

        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);

        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(journal), 10000);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        const QJsonObject replayed = QJsonDocument::fromJson(
            m_fake->bodyFor(QStringLiteral("/api/sessions/s-live/cancel"))).object();
        QVERIFY2(!replayed.contains(QStringLiteral("boot_cancel_minimum_disclosed")),
                 "an old journal record without a marker stays unmarked when replayed");
    }

    /// 08-17 / B7: a matching boot Cancel confirmation sends exactly one strict Cancel carrying the
    /// boot Cancel marker, never an End, and removes its journal record once the server confirms.
    void confirmBootCancelSendsOneMarkedStrictCancel()
    {
        SeatHubClient client;
        reachConnectingWithStartPath(client, QStringLiteral("boot"));
        QVERIFY(!QTest::currentTestFailed());
        m_fake->answerCancel(200);

        seathub::g_showEndChoiceCalls = 0;
        client.confirmBootCancel(nullptr, QStringLiteral("s-hold"), true);

        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        QCOMPARE(seathub::g_showEndChoiceCalls, 0);
        const QJsonObject sent =
            QJsonDocument::fromJson(m_fake->bodyFor(QStringLiteral("/api/sessions/s-hold/cancel")))
                .object();
        QCOMPARE(sent.value(QStringLiteral("boot_cancel_minimum_disclosed")), QJsonValue(true));
        QCOMPARE(sent.size(), 1);

        const QString journal =
            QDir(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")))
                .filePath(QStringLiteral("cancel/6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e/"
                                         "s-hold.json"));
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(journal), 10000);
    }

    /// 08-17 / B7: a boot Cancel the server could not confirm keeps its journal record with the
    /// marker recorded beside the session it was bound to.
    void confirmBootCancelThatCannotBeConfirmedKeepsTheMarkedJournal()
    {
        SeatHubClient client;
        reachConnectingWithStartPath(client, QStringLiteral("boot"));
        QVERIFY(!QTest::currentTestFailed());
        m_fake->answerCancel(0);

        seathub::g_showEndChoiceCalls = 0;
        client.confirmBootCancel(nullptr, QStringLiteral("s-hold"), true);

        QTRY_VERIFY_WITH_TIMEOUT(client.cancelUnconfirmed(), 15000);
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        QCOMPARE(seathub::g_showEndChoiceCalls, 0);

        const QString journal =
            QDir(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")))
                .filePath(QStringLiteral("cancel/6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e/"
                                         "s-hold.json"));
        QVERIFY2(QFile::exists(journal), "an unconfirmed boot Cancel keeps its journal record");
        const QJsonObject record = QJsonDocument::fromJson(readAll(journal)).object();
        QCOMPARE(record.value(QStringLiteral("session_id")).toString(), QStringLiteral("s-hold"));
        QCOMPARE(record.value(QStringLiteral("boot_cancel_minimum_disclosed")),
                 QJsonValue(true));
    }

    /// 08-29 T1 (CR-02): a marked boot Cancel whose journal record cannot be saved sends nothing.
    /// The attempt stays on Connecting with the existing unconfirmed line, so the customer can
    /// press Cancel again; once the outbox is writable the retry saves first, then sends exactly one
    /// marked `/cancel`. The failing save is a regular file planted where the real outbox's
    /// `cancel/<account>` directory must go, so `mkpath` and the save both fail.
    void confirmBootCancelThatCannotBeSavedSendsNothingAndRetries()
    {
        SeatHubClient client;
        reachConnectingWithStartPath(client, QStringLiteral("boot"));
        QVERIFY(!QTest::currentTestFailed());
        m_fake->answerCancel(200);

        const QString accountDir =
            QDir(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")))
                .filePath(QStringLiteral("cancel/6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e"));
        const QString journal = QDir(accountDir).filePath(QStringLiteral("s-hold.json"));
        QVERIFY(QDir().mkpath(QFileInfo(accountDir).absolutePath()));
        {
            QFile blocker(accountDir);
            QVERIFY(blocker.open(QIODevice::WriteOnly | QIODevice::Truncate));
            blocker.write("not a directory");
        }

        seathub::g_showEndChoiceCalls = 0;
        client.confirmBootCancel(nullptr, QStringLiteral("s-hold"), true);

        QTRY_VERIFY_WITH_TIMEOUT(client.cancelUnconfirmed(), 5000);
        QTest::qWait(200);
        QVERIFY2(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")) == 0,
                 "a marked Cancel must not POST before its journal record is saved");
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
        QCOMPARE(seathub::g_showEndChoiceCalls, 0);
        QVERIFY2(!QFile::exists(journal), "no journal record exists after the failed save");

        // The outbox is writable again: the next press saves first, then sends one marked Cancel.
        QVERIFY(QFile::remove(accountDir));
        client.confirmBootCancel(nullptr, QStringLiteral("s-hold"), true);

        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        QCOMPARE(seathub::g_showEndChoiceCalls, 0);
        const QJsonObject sent =
            QJsonDocument::fromJson(m_fake->bodyFor(QStringLiteral("/api/sessions/s-hold/cancel")))
                .object();
        QCOMPARE(sent.value(QStringLiteral("boot_cancel_minimum_disclosed")), QJsonValue(true));
        QCOMPARE(sent.size(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(journal), 10000);
    }

    /// 08-17 / B7: a relaunch replays a marked boot Cancel record with the marker it recorded,
    /// through `/cancel`, and removes it only once the server confirms.
    void aMarkedCancelRecordReplaysWithItsMarkerOnRelaunch()
    {
        const QString journal =
            QDir(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")))
                .filePath(QStringLiteral("cancel/6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e/"
                                         "s-live.json"));
        QVERIFY(QDir().mkpath(QFileInfo(journal).absolutePath()));
        {
            QFile file(journal);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write(QJsonDocument(QJsonObject{
                { QStringLiteral("account_id"),
                  QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e") },
                { QStringLiteral("session_id"), QStringLiteral("s-live") },
                { QStringLiteral("boot_cancel_minimum_disclosed"), true },
            }).toJson(QJsonDocument::Compact));
        }

        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);

        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(journal), 10000);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        const QJsonObject sent =
            QJsonDocument::fromJson(m_fake->bodyFor(QStringLiteral("/api/sessions/s-live/cancel")))
                .object();
        QCOMPARE(sent.value(QStringLiteral("boot_cancel_minimum_disclosed")), QJsonValue(true));
    }

    /// 08-17 / B7: a boot Cancel that loses the ACTIVE race still drops its strict record and
    /// hands off to the ordinary End dialog, where nothing is sent until the customer answers.
    void confirmBootCancelThatLosesTheRaceOpensTheEndDialog()
    {
        SeatHubClient client;
        reachConnectingWithStartPath(client, QStringLiteral("boot"));
        QVERIFY(!QTest::currentTestFailed());
        m_fake->answerCancel(409,
                             playConflictBody(QStringLiteral("You already have a session running."),
                                              QStringLiteral("SH-4K2XQ1")));
        const QString journal =
            QDir(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")))
                .filePath(QStringLiteral("cancel/6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e/"
                                         "s-hold.json"));

        seathub::g_showEndChoiceCalls = 0;
        seathub::g_showEndChoiceActive = false;
        client.confirmBootCancel(nullptr, QStringLiteral("s-hold"), true);

        QTRY_COMPARE_WITH_TIMEOUT(seathub::g_showEndChoiceCalls, 1, 15000);
        QVERIFY2(seathub::g_showEndChoiceActive,
                 "the server's ACTIVE word puts the stream's cost line on the dialog");
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(journal), 10000);
        const QJsonObject sent =
            QJsonDocument::fromJson(m_fake->bodyFor(QStringLiteral("/api/sessions/s-hold/cancel")))
                .object();
        QCOMPARE(sent.value(QStringLiteral("boot_cancel_minimum_disclosed")), QJsonValue(true));
    }

    /// 08-17 / B7: a boot Cancel confirmation runs only for the attempt the confirmation names;
    /// an empty or different session id changes no state, sends nothing and writes no record.
    void confirmBootCancelRefusesANonMatchingAttempt()
    {
        SeatHubClient client;
        reachConnectingWithStartPath(client, QStringLiteral("boot"));
        QVERIFY(!QTest::currentTestFailed());
        m_fake->answerCancel(200);

        client.confirmBootCancel(nullptr, QString(), true);
        client.confirmBootCancel(nullptr, QStringLiteral("s-stages"), true);
        client.confirmBootCancel(nullptr, QStringLiteral("s-other"), true);
        QTest::qWait(200);

        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 0);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
        QCOMPARE(client.cancelUnconfirmed(), false);
        const QString journal =
            QDir(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")))
                .filePath(QStringLiteral("cancel/6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e/"
                                         "s-hold.json"));
        QVERIFY2(!QFile::exists(journal),
                 "a refused boot confirmation must write no outbox record");
    }

    /// 08-17 / B7 + 3.68.0/ADR-0212 item 2, as amended by 08-62 (W-1): a start-path change to a
    /// boot path (no server fee fact, so the fee applies by fallback) refuses a confirmation shown
    /// free, while the ordinary queue Cancel stays immediate, strict and unmarked.
    void confirmBootCancelRefusesAChangedStartPath()
    {
        SeatHubClient client;
        reachConnectingWithStartPath(client, QStringLiteral("queue"));
        QVERIFY(!QTest::currentTestFailed());
        m_fake->answerCancel(200);
        QVERIFY2(!client.property("cancelMinimumApplies").toBool(),
                 "a queue start with no server value falls back to free");

        // The start path changed to boot while the server sent no fee fact: the fallback now
        // charges the fee, so a confirmation shown free must send nothing.
        SessionInfo bootRead = sessionIn(QStringLiteral("PREPARING"), QStringLiteral("s-hold"));
        bootRead.startPath = QStringLiteral("boot");
        report(client, bootRead);
        QTRY_COMPARE_WITH_TIMEOUT(client.property("cancelMinimumApplies").toBool(), true, 5000);

        const QString journal =
            QDir(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")))
                .filePath(QStringLiteral("cancel/6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e/"
                                         "s-hold.json"));
        client.confirmBootCancel(nullptr, QStringLiteral("s-hold"), false);
        QTest::qWait(150);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 0);
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
        QVERIFY2(!QFile::exists(journal),
                 "a confirmation shown free for a charged attempt must write no record");

        seathub::g_showEndChoiceCalls = 0;
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        QCOMPARE(seathub::g_showEndChoiceCalls, 0);
        const QJsonObject sent =
            QJsonDocument::fromJson(m_fake->bodyFor(QStringLiteral("/api/sessions/s-hold/cancel")))
                .object();
        QVERIFY2(!sent.contains(QStringLiteral("boot_cancel_minimum_disclosed")),
                 "a queue Cancel carries no boot Cancel marker");
    }

    /// SOL2-05 / 08-17: a fast Cancel is immediate, strict, unmarked and asks no dialog.
    void fastCancelIsImmediateAndUnmarked()
    {
        SeatHubClient client;
        reachConnectingWithStartPath(client, QStringLiteral("fast"));
        QVERIFY(!QTest::currentTestFailed());
        m_fake->answerCancel(200);

        seathub::g_showEndChoiceCalls = 0;
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        QCOMPARE(seathub::g_showEndChoiceCalls, 0);
        const QJsonObject sent =
            QJsonDocument::fromJson(m_fake->bodyFor(QStringLiteral("/api/sessions/s-hold/cancel")))
                .object();
        QVERIFY2(!sent.contains(QStringLiteral("boot_cancel_minimum_disclosed")),
                 "a fast Cancel carries no boot Cancel marker");
    }

    /// 3.68.0/ADR-0212 item 2 (B2-08): `Session.cancel_minimum_applies` is read on every session
    /// read, independently of whether `start_path` changed: a queue -> queue read flips the fact.
    /// resetConnecting and a new beginSession clear it; an unknown value falls back to today's
    /// rule (a `boot` start).
    void theFeeFlagFollowsEverySessionReadWithAnUnchangedStartPath()
    {
        SeatHubClient client;
        reachConnectingWithStartPath(client, QStringLiteral("queue"));
        QVERIFY(!QTest::currentTestFailed());
        QVERIFY2(client.metaObject()->indexOfProperty("cancelMinimumApplies") >= 0,
                 "QML reads cancelMinimumApplies, so it must be a Q_PROPERTY");
        QVERIFY2(!client.property("cancelMinimumApplies").toBool(),
                 "a queue start with no server value falls back to free");

        auto queueRead = [](int flag) {
            SessionInfo info = sessionIn(QStringLiteral("PREPARING"), QStringLiteral("s-hold"));
            info.startPath = QStringLiteral("queue");
            if (flag >= 0) {
                info.hasCancelMinimumApplies = true;
                info.cancelMinimumApplies = flag != 0;
            }
            return info;
        };

        // Same start_path (`queue`) on both reads: the flag alone flips the property (B2-08).
        report(client, queueRead(0));
        QCOMPARE(client.property("cancelMinimumApplies").toBool(), false);
        report(client, queueRead(1));
        QTRY_COMPARE_WITH_TIMEOUT(client.property("cancelMinimumApplies").toBool(), true, 5000);
        report(client, queueRead(0));
        QTRY_COMPARE_WITH_TIMEOUT(client.property("cancelMinimumApplies").toBool(), false, 5000);

        // resetConnecting clears the stored server value, not only the start path: the next queue
        // read with no server fact falls back to free instead of keeping the old true.
        report(client, queueRead(1));
        QTRY_COMPARE_WITH_TIMEOUT(client.property("cancelMinimumApplies").toBool(), true, 5000);
        client.interrupt(); // pre-engine path: resetConnecting
        QCOMPARE(client.property("cancelMinimumApplies").toBool(), false);
        report(client, queueRead(-1));
        QTRY_COMPARE_WITH_TIMEOUT(client.property("cancelMinimumApplies").toBool(), false, 5000);

        // beginSession resets it too: a fresh attempt starts unknown.
        report(client, queueRead(1));
        QTRY_COMPARE_WITH_TIMEOUT(client.property("cancelMinimumApplies").toBool(), true, 5000);
        client.beginSession(QStringLiteral("s-next"));
        QCOMPARE(client.property("cancelMinimumApplies").toBool(), false);
        SessionInfo nextQueue =
            sessionIn(QStringLiteral("PREPARING"), QStringLiteral("s-next"));
        nextQueue.startPath = QStringLiteral("queue");
        report(client, nextQueue);
        QTRY_COMPARE_WITH_TIMEOUT(client.property("cancelMinimumApplies").toBool(), false, 5000);
    }

    /// 3.68.0/ADR-0212 item 2: an attributed queue wake makes the server's fact true whatever the
    /// start path; the shown confirmation sends the one marked strict Cancel.
    void anAttributedQueueConfirmationSendsOneMarkedStrictCancel()
    {
        SeatHubClient client;
        reachConnectingWithStartPath(client, QStringLiteral("queue"));
        QVERIFY(!QTest::currentTestFailed());
        m_fake->answerCancel(200);

        SessionInfo queueWake =
            sessionIn(QStringLiteral("PREPARING"), QStringLiteral("s-hold"));
        queueWake.startPath = QStringLiteral("queue");
        queueWake.hasCancelMinimumApplies = true;
        queueWake.cancelMinimumApplies = true;
        report(client, queueWake);
        QTRY_COMPARE_WITH_TIMEOUT(client.property("cancelMinimumApplies").toBool(), true, 5000);

        seathub::g_showEndChoiceCalls = 0;
        client.confirmBootCancel(nullptr, QStringLiteral("s-hold"), true);

        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        QCOMPARE(seathub::g_showEndChoiceCalls, 0);
        const QJsonObject sent =
            QJsonDocument::fromJson(m_fake->bodyFor(QStringLiteral("/api/sessions/s-hold/cancel")))
                .object();
        QCOMPARE(sent.value(QStringLiteral("boot_cancel_minimum_disclosed")), QJsonValue(true));
        QCOMPARE(sent.size(), 1);
        const QString journal =
            QDir(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")))
                .filePath(QStringLiteral("cancel/6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e/"
                                         "s-hold.json"));
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(journal), 10000);
    }

    /// 3.68.0/ADR-0212 item 2, as amended by 08-62 (W-1): the confirmation showed the fee and the
    /// fee no longer applies - via an explicit false read or a start-path change while the value
    /// was unknown (the fallback follows the path). It sends the one strict Cancel, unmarked.
    void aFeeFlagThatTurnedFalseSendsTheConfirmationUnmarked()
    {
        {
            SeatHubClient client;
            reachConnectingWithStartPath(client, QStringLiteral("queue"));
            QVERIFY(!QTest::currentTestFailed());
            m_fake->answerCancel(200);

            SessionInfo queueTrue =
                sessionIn(QStringLiteral("PREPARING"), QStringLiteral("s-hold"));
            queueTrue.startPath = QStringLiteral("queue");
            queueTrue.hasCancelMinimumApplies = true;
            queueTrue.cancelMinimumApplies = true;
            report(client, queueTrue);
            QTRY_COMPARE_WITH_TIMEOUT(client.property("cancelMinimumApplies").toBool(), true, 5000);

            SessionInfo queueFalse = queueTrue;
            queueFalse.cancelMinimumApplies = false;
            report(client, queueFalse);
            QTRY_COMPARE_WITH_TIMEOUT(client.property("cancelMinimumApplies").toBool(), false, 5000);

            client.confirmBootCancel(nullptr, QStringLiteral("s-hold"), true);
            QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
            QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1);
            QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
            QCOMPARE(client.cancelUnconfirmed(), false);
            const QJsonObject sent = QJsonDocument::fromJson(
                m_fake->bodyFor(QStringLiteral("/api/sessions/s-hold/cancel"))).object();
            QVERIFY2(!sent.contains(QStringLiteral("boot_cancel_minimum_disclosed")),
                     "a fee that no longer applies must not be sent as disclosed");
            const QString journal =
                QDir(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")))
                    .filePath(QStringLiteral("cancel/6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e/"
                                             "s-hold.json"));
            QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(journal), 10000);
        }
        {
            // The start path changed from boot to queue while the value was unknown: the fallback
            // the popup showed (boot -> true) no longer applies (queue -> false).
            SeatHubClient client;
            reachConnectingWithStartPath(client, QStringLiteral("boot"));
            QVERIFY(!QTest::currentTestFailed());
            m_fake->answerCancel(200);
            QVERIFY(client.property("cancelMinimumApplies").toBool());
            SessionInfo queueUnknown =
                sessionIn(QStringLiteral("PREPARING"), QStringLiteral("s-hold"));
            queueUnknown.startPath = QStringLiteral("queue");
            report(client, queueUnknown);
            QTRY_COMPARE_WITH_TIMEOUT(client.property("cancelMinimumApplies").toBool(), false, 5000);

            client.confirmBootCancel(nullptr, QStringLiteral("s-hold"), true);
            QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
            QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1);
            QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
            QCOMPARE(client.cancelUnconfirmed(), false);
            const QJsonObject sent = QJsonDocument::fromJson(
                m_fake->bodyFor(QStringLiteral("/api/sessions/s-hold/cancel"))).object();
            QVERIFY2(!sent.contains(QStringLiteral("boot_cancel_minimum_disclosed")),
                     "a fee that no longer applies must not be sent as disclosed");
        }
    }

    /// ADR-0212 item 1 (ruling 1): once RentaPC's own pairing completed, Cancel is hidden and no
    /// strict Cancel may be sent on any start path. `confirmBootCancel` before the stream returns
    /// with nothing sent; it never opens the End question either until the stream is live.
    void pairedConfirmBootCancelBeforeTheStreamSendsNothing()
    {
        for (const QString& path :
             { QStringLiteral("queue"), QStringLiteral("fast"), QStringLiteral("boot") }) {
            // 08-35: the live paired attempt has a started engine (`active()` true) and no stream
            // yet. Without an attached engine `start()` fails closed and the attempt this test
            // means to cover never exists.
            FakeEngineSession engine;
            SeatHubClient client;
            reachConnectingWithStartPath(client, path);
            QVERIFY2(!QTest::currentTestFailed(), qPrintable(path));
            m_fake->answerCancel(200);

            QVERIFY2(client.metaObject()->indexOfProperty("renterPaired") >= 0,
                     "QML reads renterPaired, so it must be a Q_PROPERTY");
            QVERIFY2(!client.property("renterPaired").toBool(), qPrintable(path));

            client.session()->attachSession(&engine);
            seathub::g_showEndChoiceCalls = 0;
            // RentaPC's own pairing completes for this live attempt and starts the engine.
            emit client.pairing()->pairingCompleted(QStringLiteral("fixture-client"));
            QVERIFY2(client.property("renterPaired").toBool(), qPrintable(path));
            QVERIFY2(client.session()->active(),
                     "the engine started: this is the live paired attempt");
            QCOMPARE(engine.runs.size(), 1);
            QVERIFY2(client.appState() != QStringLiteral("error"), qPrintable(path));
            QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 0);

            // A confirmation for another attempt sends nothing.
            client.confirmBootCancel(nullptr, QStringLiteral("s-other"),
                                     client.property("cancelMinimumApplies").toBool());
            QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 0);
            QCOMPARE(engine.endChoiceRequests.load(), 0);

            // The shown attempt's confirmation sends nothing at all after pairing, before stream:
            // no strict Cancel, no journal record, no End question and no End.
            const QString journal =
                QDir(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")))
                    .filePath(QStringLiteral("cancel/6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e/"
                                             "s-hold.json"));
            client.confirmBootCancel(nullptr, QStringLiteral("s-hold"),
                                     client.property("cancelMinimumApplies").toBool());
            QTest::qWait(300);
            QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 0);
            QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
            QCOMPARE(engine.endChoiceRequests.load(), 0);
            QCOMPARE(engine.confirmedActiveRequests.load(), 0);
            QCOMPARE(seathub::g_showEndChoiceCalls, 0);
            QVERIFY2(!QFile::exists(journal), qPrintable(path));
            client.session()->attachSession(nullptr);
        }
    }

    /// ADR-0212 item 1: once pairing completed, `cancelConnecting` is the ordinary End question,
    /// never a strict Cancel. Pin of the existing active-engine route.
    void pairedCancelConnectingAsksTheEndQuestionAndSendsNoCancel()
    {
        FakeEngineSession engine;
        SeatHubClient client;
        reachConnectingWithStartPath(client, QStringLiteral("queue"));
        QVERIFY(!QTest::currentTestFailed());
        m_fake->answerCancel(200);
        client.session()->attachSession(&engine);
        emit client.pairing()->pairingCompleted(QStringLiteral("fixture-client"));
        QVERIFY(client.property("renterPaired").toBool());
        QVERIFY2(client.session()->active(), "the engine started: this is the live paired attempt");
        seathub::g_showEndChoiceCalls = 0;

        client.cancelConnecting(nullptr);

        QTRY_COMPARE_WITH_TIMEOUT(engine.endChoiceRequests.load(), 1, 10000);
        QTest::qWait(300);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 0);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        QCOMPARE(engine.confirmedActiveRequests.load(), 0);
        client.session()->attachSession(nullptr);
    }

    /// 3.68.0/ADR-0212 item 1: an unpaired strict Cancel answered by the server's canonical 409
    /// (the session became ACTIVE first, or is paired on its current assignment) drops its strict
    /// record and opens the one End question exactly once; nothing else is sent.
    void aCancelThatLosesToPairingOpensTheEndQuestionOnce()
    {
        SeatHubClient client;
        reachConnectingWithStartPath(client, QStringLiteral("boot"));
        QVERIFY(!QTest::currentTestFailed());
        m_fake->answerCancel(409,
                             playConflictBody(QStringLiteral("You already have a session running."),
                                             QStringLiteral("SH-4K2XQ1")));
        seathub::g_showEndChoiceCalls = 0;
        seathub::g_showEndChoiceActive = false;
        client.confirmBootCancel(nullptr, QStringLiteral("s-hold"), true);

        QTRY_COMPARE_WITH_TIMEOUT(seathub::g_showEndChoiceCalls, 1, 15000);
        QVERIFY2(seathub::g_showEndChoiceActive,
                 "the server's ACTIVE word puts the stream's cost line on the dialog");
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        const QJsonObject sent = QJsonDocument::fromJson(
                                     m_fake->bodyFor(QStringLiteral("/api/sessions/s-hold/cancel")))
                                     .object();
        QCOMPARE(sent.value(QStringLiteral("boot_cancel_minimum_disclosed")), QJsonValue(true));
        const QString journal =
            QDir(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")))
                .filePath(QStringLiteral("cancel/6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e/"
                                         "s-hold.json"));
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(journal), 10000);
        QTest::qWait(200);
        QCOMPARE(seathub::g_showEndChoiceCalls, 1);
    }

    /// 08-35: once this attempt's stream has started, the paired confirmation is the End question
    /// (the stream is live), never a strict Cancel.
    void pairedConfirmationAfterTheStreamStartedAsksTheEndQuestionAndSendsNoCancel()
    {
        FakeEngineSession engine;
        SeatHubClient client;
        reachConnectingWithStartPath(client, QStringLiteral("fast"));
        QVERIFY(!QTest::currentTestFailed());
        client.session()->attachSession(&engine);
        emit client.pairing()->pairingCompleted(QStringLiteral("fixture-client"));
        QVERIFY(client.property("renterPaired").toBool());
        QVERIFY2(client.session()->active(), "the engine started: this is the live paired attempt");

        emit engine.connectionStarted();
        QCOMPARE(client.appState(), QStringLiteral("streaming"));
        QVERIFY2(client.property("renterPaired").toBool(),
                 "the paired fact survives the stream start, so the guard reaches the redirect");
        client.confirmBootCancel(nullptr, QStringLiteral("s-hold"), false);

        QTRY_COMPARE_WITH_TIMEOUT(engine.endChoiceRequests.load(), 1, 10000);
        QTest::qWait(300);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 0);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        client.session()->attachSession(nullptr);
    }

    /// 08-35: an attempt that already ended (here the engine could not be built, so the paired
    /// start was refused and the attempt was ended with the server) takes no late confirmation:
    /// nothing is journalled or sent for it.
    void pairedConfirmationForAnAlreadyEndedAttemptSendsNothing()
    {
        SeatHubClient client;
        reachConnectingWithStartPath(client, QStringLiteral("fast"));
        QVERIFY(!QTest::currentTestFailed());
        m_fake->answerCancel(200);
        QVERIFY2(!client.session()->active(), "no engine is attached in this case");
        // No engine attached: `start()` fails closed, the attempt is ended and the client errors.
        emit client.pairing()->pairingCompleted(QStringLiteral("fixture-client"));
        QCOMPARE(client.appState(), QStringLiteral("error"));
        QVERIFY2(client.property("renterPaired").toBool(),
                 "the pairing fact is still set, so only the ended guard can stop the confirmation");
        const int cancelsBefore = m_fake->countOfPathEndingWith(QStringLiteral("/cancel"));

        const QString journal =
            QDir(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")))
                .filePath(QStringLiteral("cancel/6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e/"
                                         "s-hold.json"));
        client.confirmBootCancel(nullptr, QStringLiteral("s-hold"), false);
        QTest::qWait(500);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), cancelsBefore);
        QVERIFY(!QFile::exists(journal));
    }

    /// ADR-0211 item 4a: renterPaired is false at Play, true after the live pairing, and cleared by
    /// a session read before READY (the READY-timeout retry), resetConnecting and a new beginSession.
    void renterPairedFollowsTheLivePairingAndClearsBeforeReadyOrOnReset()
    {
        {
            FakeEngineSession engine;
            SeatHubClient client;
            reachConnectingWithStartPath(client, QStringLiteral("queue"));
            QVERIFY2(!QTest::currentTestFailed(), "reach connecting");
            QVERIFY(client.metaObject()->indexOfProperty("renterPaired") >= 0);
            QVERIFY(!client.property("renterPaired").toBool());

            client.session()->attachSession(&engine);
            emit client.pairing()->pairingCompleted(QStringLiteral("fixture-client"));
            QVERIFY(client.property("renterPaired").toBool());

            // READY keeps it; a read that moves the session back before READY clears it.
            report(client, sessionIn(QStringLiteral("READY"), QStringLiteral("s-hold")));
            QVERIFY(client.property("renterPaired").toBool());
            report(client, sessionIn(QStringLiteral("PREPARING"), QStringLiteral("s-hold")));
            QVERIFY(!client.property("renterPaired").toBool());
        }
        {
            FakeEngineSession engine;
            SeatHubClient client;
            reachConnectingWithStartPath(client, QStringLiteral("queue"));
            QVERIFY2(!QTest::currentTestFailed(), "reach connecting second block");
            client.session()->attachSession(&engine);
            emit client.pairing()->pairingCompleted(QStringLiteral("fixture-client"));
            QVERIFY(client.property("renterPaired").toBool());
            report(client, sessionIn(QStringLiteral("ALLOCATED"), QStringLiteral("s-hold")));
            QVERIFY(!client.property("renterPaired").toBool());
        }
        {
            // resetConnecting (the pre-engine interrupt path) clears it too.
            SeatHubClient client;
            reachConnectingWithStartPath(client, QStringLiteral("queue"));
            QVERIFY2(!QTest::currentTestFailed(), "reach connecting third block");
            emit client.pairing()->pairingCompleted(QStringLiteral("fixture-client"));
            QVERIFY(client.property("renterPaired").toBool());
            client.interrupt();
            QVERIFY(!client.property("renterPaired").toBool());
        }
        {
            // A new Play's beginSession starts with no pairing yet.
            FakeEngineSession engine;
            SeatHubClient client;
            reachConnectingWithStartPath(client, QStringLiteral("queue"));
            QVERIFY2(!QTest::currentTestFailed(), "reach connecting fourth block");
            client.session()->attachSession(&engine);
            emit client.pairing()->pairingCompleted(QStringLiteral("fixture-client"));
            QVERIFY(client.property("renterPaired").toBool());
            client.beginSession(QStringLiteral("s-next"));
            QVERIFY(!client.property("renterPaired").toBool());
            QCOMPARE(client.attachedSessionId(), QStringLiteral("s-next"));
        }
    }

    void homeEndHoldSendsOnlyTheHoldRoute()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);

        ReturnHoldInfo hold;
        hold.holdId = QStringLiteral("h-1111");
        hold.kind = QStringLiteral("free");
        client.setReturnHoldForTests(hold);
        QVERIFY(client.hasReturnHold());

        m_fake->answerEndHold(204);
        client.endHold();

        QTRY_VERIFY_WITH_TIMEOUT(!client.hasReturnHold(), 10000);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/holds/h-1111/end")), 1);
        for (const QString& path : m_fake->requestPaths()) {
            QVERIFY2(!(path.startsWith(QStringLiteral("/api/sessions/"))
                       && path.endsWith(QStringLiteral("/end"))),
                     "End hold must never post a session End");
        }
        const QJsonObject body = QJsonDocument::fromJson(
                                     m_fake->bodyFor(QStringLiteral("/api/holds/h-1111/end")))
                                     .object();
        QVERIFY2(!body.contains(QStringLiteral("cancel_minimum_disclosed")),
                 "an ordinary End hold sends no disclosure marker");
    }

    /// ADR-0211 item 4b (contract 3.67.0): the account frame's
    /// `return_hold.cancel_minimum_applies` decides the Home End hold popup. Absent and false read
    /// false, true reads true, and a frame that changes only the flag still emits returnHoldChanged.
    void returnHoldFlagFollowsTheAccountFrameAndEmitsOnFlagOnlyChange()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        QVERIFY2(client.metaObject()->indexOfProperty("returnHoldCancelMinimum") >= 0,
                 "QML reads returnHoldCancelMinimum, so it must be a Q_PROPERTY");
        QVERIFY2(client.metaObject()->indexOfProperty("returnHoldId") >= 0,
                 "QML reads returnHoldId, so it must be a Q_PROPERTY");

        // The 3.67.0 served CustomerReturnHold shape (docs/spec/openapi.yaml:8683-8717).
        auto frame = [](const QString& holdId, const QByteArray& flagField) {
            return QByteArrayLiteral("event: account.state\ndata: {\"topic\":\"account:acc-1\","
                                     "\"at\":\"2026-12-20T00:00:00Z\",\"account\":{"
                                     "\"wallet\":{\"balance_minutes\":90},"
                                     "\"live_session_id\":\"\",\"open_topup_notice\":null,"
                                     "\"signup_stage\":\"complete\",\"return_hold\":{"
                                     "\"hold_id\":\"")
                   + holdId.toUtf8()
                   + QByteArrayLiteral("\",\"kind\":\"charged\","
                                       "\"expires_at\":\"2026-12-21T00:00:00Z\",\"paused\":false")
                   + flagField + QByteArrayLiteral("}}}\n\n");
        };
        const QByteArray absent = frame(QStringLiteral("h-1"), QByteArray());
        const QByteArray falseFlag =
            frame(QStringLiteral("h-1"), QByteArrayLiteral(",\"cancel_minimum_applies\":false"));
        const QByteArray trueFlag =
            frame(QStringLiteral("h-1"), QByteArrayLiteral(",\"cancel_minimum_applies\":true"));

        client.sse()->feed(absent);
        QTRY_COMPARE_WITH_TIMEOUT(client.property("returnHoldId").toString(),
                                  QStringLiteral("h-1"), 15000);
        QCOMPARE(client.property("returnHoldCancelMinimum").toBool(), false);

        client.sse()->feed(falseFlag);
        QTest::qWait(100);
        QCOMPARE(client.property("returnHoldCancelMinimum").toBool(), false);

        QSignalSpy holdSpy(&client, &SeatHubClient::returnHoldChanged);
        client.sse()->feed(trueFlag);
        QTRY_COMPARE_WITH_TIMEOUT(client.property("returnHoldCancelMinimum").toBool(), true, 15000);
        QVERIFY2(holdSpy.count() >= 1,
                 "a frame that changes only cancel_minimum_applies must emit returnHoldChanged");

        holdSpy.clear();
        client.sse()->feed(falseFlag);
        QTRY_COMPARE_WITH_TIMEOUT(client.property("returnHoldCancelMinimum").toBool(), false, 15000);
        QVERIFY2(holdSpy.count() >= 1, "clearing the flag emits returnHoldChanged");

        // An unchanged frame emits nothing.
        holdSpy.clear();
        client.sse()->feed(falseFlag);
        QTest::qWait(150);
        QCOMPARE(holdSpy.count(), 0);
    }

    /// ADR-0211 item 4b: the disclosed End hold sends `{"cancel_minimum_disclosed":true}` once for
    /// the shown hold only: a replaced hold, a cleared flag and a signed-out client send nothing.
    void endHoldDisclosedSendsConsentOnlyForTheShownHold()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        QVERIFY2(client.metaObject()->indexOfProperty("returnHoldCancelMinimum") >= 0,
                 "QML reads returnHoldCancelMinimum, so it must be a Q_PROPERTY");
        QVERIFY2(client.metaObject()->indexOfProperty("returnHoldId") >= 0,
                 "QML reads returnHoldId, so it must be a Q_PROPERTY");

        auto feedHold = [&client](const QString& holdId, bool flag) {
            const QByteArray data =
                QByteArrayLiteral("event: account.state\ndata: {\"topic\":\"account:acc-1\","
                                  "\"at\":\"2026-12-20T00:00:00Z\",\"account\":{"
                                  "\"wallet\":{\"balance_minutes\":90},"
                                  "\"live_session_id\":\"\",\"open_topup_notice\":null,"
                                  "\"signup_stage\":\"complete\",\"return_hold\":{"
                                  "\"hold_id\":\"")
                + holdId.toUtf8()
                + QByteArrayLiteral("\",\"kind\":\"charged\","
                                    "\"expires_at\":\"2026-12-21T00:00:00Z\",\"paused\":false,"
                                    "\"cancel_minimum_applies\":")
                + (flag ? "true" : "false") + QByteArrayLiteral("}}}\n\n");
            client.sse()->feed(data);
        };
        auto holdEndCount = [this]() {
            int count = 0;
            for (const QString& path : m_fake->requestPaths()) {
                if (path.startsWith(QStringLiteral("/api/holds/"))
                    && path.endsWith(QStringLiteral("/end"))) {
                    ++count;
                }
            }
            return count;
        };

        feedHold(QStringLiteral("h-1"), true);
        QTRY_VERIFY_WITH_TIMEOUT(client.property("returnHoldCancelMinimum").toBool(), 15000);
        QCOMPARE(client.property("returnHoldId").toString(), QStringLiteral("h-1"));

        // The matching hold with the flag sends one disclosed POST and no session /end.
        m_fake->answerEndHold(204);
        QVERIFY2(QMetaObject::invokeMethod(&client, "endHoldDisclosed", Qt::DirectConnection,
                                           Q_ARG(QString, QStringLiteral("h-1"))),
                 "endHoldDisclosed must be a public Q_INVOKABLE (QML calls it)");
        QTRY_COMPARE_WITH_TIMEOUT(holdEndCount(), 1, 15000);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/holds/h-1/end")), 1);
        const QJsonObject sent = QJsonDocument::fromJson(
                                     m_fake->bodyFor(QStringLiteral("/api/holds/h-1/end")))
                                     .object();
        QCOMPARE(sent.value(QStringLiteral("cancel_minimum_disclosed")), QJsonValue(true));
        QCOMPARE(sent.size(), 1);
        for (const QString& path : m_fake->requestPaths()) {
            QVERIFY2(!(path.startsWith(QStringLiteral("/api/sessions/"))
                       && path.endsWith(QStringLiteral("/end"))),
                     "End hold must never post a session End");
        }
        QTRY_VERIFY_WITH_TIMEOUT(!client.hasReturnHold(), 15000);

        // A replaced hold: the old id never sends.
        feedHold(QStringLiteral("h-2"), true);
        QTRY_COMPARE_WITH_TIMEOUT(client.property("returnHoldId").toString(),
                                  QStringLiteral("h-2"), 15000);
        int before = holdEndCount();
        QVERIFY(QMetaObject::invokeMethod(&client, "endHoldDisclosed", Qt::DirectConnection,
                                          Q_ARG(QString, QStringLiteral("h-1"))));
        QTest::qWait(200);
        QCOMPARE(holdEndCount(), before);

        // A flag that went false: no consent, nothing sent.
        feedHold(QStringLiteral("h-2"), false);
        QTRY_COMPARE_WITH_TIMEOUT(client.property("returnHoldCancelMinimum").toBool(), false, 15000);
        before = holdEndCount();
        QVERIFY(QMetaObject::invokeMethod(&client, "endHoldDisclosed", Qt::DirectConnection,
                                          Q_ARG(QString, QStringLiteral("h-2"))));
        QTest::qWait(200);
        QCOMPARE(holdEndCount(), before);

        // Signed out: nothing sent even for a previously disclosed hold.
        feedHold(QStringLiteral("h-3"), true);
        QTRY_VERIFY_WITH_TIMEOUT(client.property("returnHoldCancelMinimum").toBool(), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.property("returnHoldId").toString(),
                                  QStringLiteral("h-3"), 15000);
        client.signOut();
        before = holdEndCount();
        QVERIFY(QMetaObject::invokeMethod(&client, "endHoldDisclosed", Qt::DirectConnection,
                                          Q_ARG(QString, QStringLiteral("h-3"))));
        QTest::qWait(200);
        QCOMPARE(holdEndCount(), before);
    }

    void aResumeRefusalNeverStartsAnOrdinaryPlayOrEnd()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);

        ReturnHoldInfo hold;
        hold.holdId = QStringLiteral("h-1111");
        hold.kind = QStringLiteral("charged");
        client.setReturnHoldForTests(hold);

        m_fake->answerResume(409, QByteArrayLiteral(
            "{\"status_code\":409,\"status\":false,\"error\":\"You already have a session "
            "running.\",\"reference\":\"SH-9K2XQ1\",\"failure\":\"user_has_nonterminal_session\"}"));
        client.resumeHold();

        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("refused"), 10000);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/holds/h-1111/resume")), 1);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions")), 0);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        QVERIFY2(client.hasReturnHold(), "a refused Resume keeps the hold");
        QVERIFY(client.failure().value(QStringLiteral("error")).toString().contains(
            QStringLiteral("already have a session")));
    }

    void aResumeThatIsAcceptedEntersConnectingAndNeverPlays()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);

        ReturnHoldInfo hold;
        hold.holdId = QStringLiteral("h-1111");
        hold.kind = QStringLiteral("free");
        client.setReturnHoldForTests(hold);

        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        m_fake->answerResume(201, QByteArrayLiteral(
            "{\"id\":\"s-resumed\",\"state\":\"ALLOCATED\",\"minutes_billed\":0,"
            "\"reconnect_count\":0,\"requested_at\":\"2026-09-27T00:00:00Z\","
            "\"return_hold_id\":\"h-1111\"}"));
        client.resumeHold();

        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 10000);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/holds/h-1111/resume")), 1);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions")), 0);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
    }

    // ADR-0187 amendment (04-30, lesson 572): a Resume starts a session, so the request names the
    // fingerprint Play names - `ownClientCertificateFingerprint()`. Without it the server stored no
    // `sessions.client_cert_sha256`, the next hold had no warm renter, and the rig refused the
    // following Resume's PIN with `no_fingerprint`.
    void aResumeSendsTheFingerprintPlaySends()
    {
        g_ownCertFingerprint = QStringLiteral(
            "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
        const auto reset = qScopeGuard([]() { g_ownCertFingerprint.clear(); });

        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        ReturnHoldInfo hold;
        hold.holdId = QStringLiteral("h-1111");
        hold.kind = QStringLiteral("free");
        client.setReturnHoldForTests(hold);

        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        m_fake->answerResume(201, QByteArrayLiteral(
            "{\"id\":\"s-resumed\",\"state\":\"ALLOCATED\",\"minutes_billed\":0,"
            "\"reconnect_count\":0,\"requested_at\":\"2026-09-27T00:00:00Z\","
            "\"return_hold_id\":\"h-1111\"}"));
        client.resumeHold();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 10000);

        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/resume")), 1);
        const QList<QByteArray> bodies = m_fake->resumeBodies();
        QCOMPARE(bodies.size(), 1);
        const QJsonObject sent = QJsonDocument::fromJson(bodies.at(0)).object();
        QCOMPARE(sent.size(), 1);  // the fingerprint and nothing else
        const QString wire = sent.value(QStringLiteral("client_cert_sha256")).toString();
        QCOMPARE(wire, ownClientCertificateFingerprint());
        QVERIFY2(QRegularExpression(QStringLiteral("\\A[0-9a-f]{64}\\z")).match(wire).hasMatch(),
                 "the wire value is the contract's lowercase 64-hex fingerprint");
    }

    void aSecondResumeAfterCancelSendsADifferentKey()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        reachHome(client, 90);

        ReturnHoldInfo hold;
        hold.holdId = QStringLiteral("h-1111");
        hold.kind = QStringLiteral("free");
        client.setReturnHoldForTests(hold);

        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        m_fake->answerResume(201, QByteArrayLiteral(
            "{\"id\":\"s-first\",\"state\":\"ALLOCATED\",\"minutes_billed\":0,"
            "\"reconnect_count\":0,\"requested_at\":\"2026-09-27T00:00:00Z\","
            "\"return_hold_id\":\"h-1111\"}"));
        client.resumeHold();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 10000);

        m_fake->answerCancel(200, QByteArrayLiteral("{\"status\":true}"));
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 10000);
        QVERIFY2(client.hasReturnHold(), "Keep hold leaves the hold in place");

        m_fake->answerResume(201, QByteArrayLiteral(
            "{\"id\":\"s-second\",\"state\":\"ALLOCATED\",\"minutes_billed\":0,"
            "\"reconnect_count\":0,\"requested_at\":\"2026-09-27T00:00:00Z\","
            "\"return_hold_id\":\"h-1111\"}"));
        client.resumeHold();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 10000);

        const QList<QByteArray> keys = m_fake->resumeKeys();
        QCOMPARE(keys.size(), 2);
        QVERIFY2(keys.at(0) != keys.at(1), "each Resume press gets its own key (CR-01)");
        const QRegularExpression shape(
            QStringLiteral("^hold-resume:h-1111:[0-9a-fA-F-]{36}$"));
        QVERIFY(shape.match(QString::fromUtf8(keys.at(0))).hasMatch());
        QVERIFY(shape.match(QString::fromUtf8(keys.at(1))).hasMatch());
    }

    // 04-28 / ADR-0189 AD-4, DEF-01: a confirmed Cancel ends the attempt. A host or pairing answer
    // that arrives afterwards belongs to that ended attempt and must never build an engine.
    void aLatePairingAfterAConfirmedCancelNeverStartsTheEngine()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);
        m_fake->answerCancel(200);

        seathub::g_showEndChoiceCalls = 0;
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));

        const int before = g_engineCreateCalls;
        const bool hostInvoked = QMetaObject::invokeMethod(
            &client, "handleHostResolved", Q_ARG(QString, QStringLiteral("s-stages")),
            Q_ARG(PairedHostPtr, std::make_shared<PairedHost>()));
        QVERIFY2(hostInvoked, "handleHostResolved must accept the session id it is resolving for");
        const bool pairingInvoked = QMetaObject::invokeMethod(
            &client, "handlePairingCompleted", Q_ARG(QString, QStringLiteral("late-uuid")));
        QVERIFY2(pairingInvoked, "handlePairingCompleted must accept a pairing result");

        QCOMPARE(g_engineCreateCalls, before);
        QCOMPARE(client.appState(), QStringLiteral("home"));
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        QCOMPARE(seathub::g_showEndChoiceCalls, 0);
        QCOMPARE(client.attachedSessionId(), QStringLiteral("s-stages"));
    }

    void aNewPlayAfterAConfirmedCancelStillStartsItsEngine()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);
        m_fake->answerCancel(200);
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);

        m_fake->answerPlay(201, QByteArrayLiteral(
            "{\"id\":\"s-new\",\"state\":\"ALLOCATED\",\"minutes_billed\":1,"
            "\"reconnect_count\":0,\"requested_at\":\"2026-09-27T00:00:00Z\"}"));
        const int before = g_engineCreateCalls;
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 15000);

        QVERIFY(QMetaObject::invokeMethod(
            &client, "handleHostResolved", Q_ARG(QString, QStringLiteral("s-new")),
            Q_ARG(PairedHostPtr, std::make_shared<PairedHost>())));
        QCOMPARE(g_engineCreateCalls, before + 1);

        // IN-01 (04-28-FIX): the new Play must be able to complete its pairing and start its engine
        // after a confirmed Cancel ended the previous attempt.
        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        QVERIFY(QMetaObject::invokeMethod(
            &client, "handlePairingCompleted", Q_ARG(QString, QStringLiteral("uuid-new"))));
        QCOMPARE(engine->runs.size(), 1);
        emit engine->readyForDeletion();
        client.session()->attachSession(nullptr);
        delete engine;
    }

    // 04-28-FIX F1 (CR-01): from the tap, the attempt is marked. A host answer, a pairing completion
    // or a stream start that arrives before the /cancel confirmation may not build or start anything.
    void aPairingCompletedWhileCancelIsInFlightNeverStartsTheEngine()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-inflight\"}"));
        client.beginSession(QStringLiteral("s-inflight"));
        QCOMPARE(client.appState(), QStringLiteral("connecting"));

        m_fake->holdNextCancelAnswer();
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1, 15000);

        const int before = g_engineCreateCalls;
        QVERIFY(QMetaObject::invokeMethod(
            &client, "handleHostResolved", Q_ARG(QString, QStringLiteral("s-inflight")),
            Q_ARG(PairedHostPtr, std::make_shared<PairedHost>())));
        QVERIFY(QMetaObject::invokeMethod(
            &client, "handlePairingCompleted", Q_ARG(QString, QStringLiteral("late-uuid"))));

        QCOMPARE(g_engineCreateCalls, before);
        QCOMPARE(engine->runs.size(), 0);

        m_fake->releaseHeldCancel(200);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);

        client.session()->attachSession(nullptr);
        delete engine;
    }

    void aHostResolvedWhileCancelIsInFlightAttachesNoEngine()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);

        m_fake->holdNextCancelAnswer();
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1, 15000);

        const int before = g_engineCreateCalls;
        QVERIFY(QMetaObject::invokeMethod(
            &client, "handleHostResolved", Q_ARG(QString, QStringLiteral("s-stages")),
            Q_ARG(PairedHostPtr, std::make_shared<PairedHost>())));
        QCOMPARE(g_engineCreateCalls, before);

        m_fake->releaseHeldCancel(200);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
    }

    // --- 04-29 T2: Play after a Cancel (D1, T-04-84) ------------------------------------------

    void aPlayAfterAConfirmedCancelSendsNoEnd()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        m_fake->answerCancel(200);
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));

        // Play right after: the attempt the customer cancelled is over. Asking for a new session
        // must not re-end it, which would post a stray `/end` for a live allocation (D1).
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-after-cancel\"}"));
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 15000);
        QCOMPARE(client.attachedSessionId(), QStringLiteral("s-after-cancel"));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
    }

    void aPlayAfterACancelledFrameSendsNoEnd()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        // The Cancel is still in flight when the server's own terminal frame arrives: the frame is
        // the proof the attempt ended, so a later Play has nothing to end.
        m_fake->holdNextCancelAnswer();
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1, 15000);
        QVERIFY(QMetaObject::invokeMethod(&client, "handleSessionState", Qt::DirectConnection,
                                          Q_ARG(SessionInfo, sessionIn(QStringLiteral("CANCELLED")))));
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        m_fake->releaseHeldCancel(409);
        QTest::qWait(200);

        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-after-frame\"}"));
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 15000);
        QCOMPARE(client.attachedSessionId(), QStringLiteral("s-after-frame"));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
    }

    void anUnconfirmedCancelKeepsConnectingAndPlayAsksForNothing()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        // The server never answered the Cancel, so it may still own `s-stages`. Play must not
        // slip past that: the attempt is unresolved, and the new flag may never open this gate.
        m_fake->answerCancel(0);
        client.cancelConnecting(nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(client.cancelUnconfirmed(), 15000);

        m_fake->answerEnd(200);
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-after-unconfirmed\"}"));
        client.start();
        QTest::qWait(500);
        // The unconfirmed Cancel leaves Connecting up with its own line; Play is a no-op there.
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
        QVERIFY2(m_fake->playIdempotencyKeys().isEmpty(),
                 "an unresolved Cancel must keep Play from asking for a second session");
    }

    void aPlayAfterAnUnconfirmedCancelAndAnUnsentEndResendsThatEndFirst()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        m_fake->answerCancel(0);
        client.cancelConnecting(nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(client.cancelUnconfirmed(), 15000);

        // The customer's way off the unconfirmed Cancel: the End question, answered "Stop now".
        // Its End cannot reach the server, so it is saved for the next Play to re-send first.
        m_fake->answerEnd(0);
        QVERIFY(client.requestEndChoice(nullptr));
        QVERIFY(seathub::g_endChoiceAnswer);
        seathub::g_endChoiceAnswer(EndChoiceAnswer{false, -1, false});
        QTRY_VERIFY_WITH_TIMEOUT(client.hasSavedEnd(), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);

        // The saved End goes out before this Play's allocation, in the fake's own request order.
        m_fake->answerEnd(200);
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-after-the-saved-end\"}"));
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 15000);
        QCOMPARE(client.attachedSessionId(), QStringLiteral("s-after-the-saved-end"));

        const QStringList paths = m_fake->requestPaths();
        const int endIndex =
            paths.lastIndexOf(QStringLiteral("/api/sessions/s-stages/end-before-stream"));
        const int playIndex = paths.lastIndexOf(QStringLiteral("/api/sessions"));
        QVERIFY2(endIndex >= 0, "the saved End must be re-sent");
        QVERIFY2(playIndex > endIndex,
                 "the saved End must be sent before the Play asks for a new session");
    }

    void anUnchangedReadyAnswerKeepsTheSavedEndForRetry()
    {
        // Contract 3.60.2's failed-return pin, on the client side: the server may answer the
        // unchanged READY session with HTTP 200 while the source rig lock defers the credit. That
        // is not acceptance, so the durable intent must survive and the facade must stay in the
        // ending state. The old drain removed the record on any 2xx.
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        const QString session = QStringLiteral("s-stages");
        const QString dirPath = m_dir->path() + QStringLiteral("/end-outbox");
        QVERIFY(QDir().mkpath(dirPath));
        QJsonObject report;
        report.insert(QStringLiteral("stage"), QStringLiteral("connecting"));
        report.insert(QStringLiteral("attempt_step"), QStringLiteral("pairing"));
        report.insert(QStringLiteral("customer_quit"), false);
        QJsonObject entry;
        entry.insert(QStringLiteral("account_id"), accountAId());
        entry.insert(QStringLiteral("session_id"), session);
        entry.insert(QStringLiteral("failed"), true);
        entry.insert(QStringLiteral("report"), report);
        const QString path = QDir(dirPath).filePath(session + QStringLiteral(".json"));
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write(QJsonDocument(entry).toJson(QJsonDocument::Compact));
        }

        m_fake->answerEnd(200, QByteArrayLiteral("{\"id\":\"s-stages\",\"state\":\"READY\"}"));
        client.retryNow();
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->countOfPathEndingWith(QStringLiteral("/end")) >= 1, 15000);
        QTest::qWait(80);
        QVERIFY2(QFile::exists(path),
                 "an unchanged 200 READY must not retire the saved failed-return End");
        QVERIFY2(client.hasSavedEnd(), "Home must keep the ending gate while the answer is pending");

        // The same intent, once the server reports it CANCELLED, is accepted and retired once.
        m_fake->answerEnd(200, QByteArrayLiteral("{\"id\":\"s-stages\",\"state\":\"CANCELLED\"}"));
        client.retryNow();
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(path), 15000);
        QVERIFY(!client.hasSavedEnd());
    }

    /// 08-62 (W-4/I6-1): a strict Cancel saved by an earlier run for another session holds Play
    /// the way a saved End does: Play sends that Cancel and no Play request, Home shows the
    /// ending state. Once the server answers 200 or 409, Home is ready and the next Play is sent.
    void aSavedCancelForAnotherSessionHoldsPlayUntilItsAnswer_data()
    {
        QTest::addColumn<int>("status");
        QTest::newRow("answered 200") << 200;
        QTest::newRow("answered 409") << 409;
    }

    void aSavedCancelForAnotherSessionHoldsPlayUntilItsAnswer()
    {
        QFETCH(int, status);
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        seathub::g_showEndChoiceCalls = 0;

        // A saved strict Cancel for an earlier session, still unanswered on disk.
        const QString journal =
            QDir(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")))
                .filePath(QStringLiteral("cancel/6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e/s-old.json"));
        QVERIFY(QDir().mkpath(QFileInfo(journal).absolutePath()));
        {
            QFile file(journal);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write(QJsonDocument(QJsonObject{
                { QStringLiteral("account_id"),
                  QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e") },
                { QStringLiteral("session_id"), QStringLiteral("s-old") },
            }).toJson(QJsonDocument::Compact));
        }

        if (status == 409) {
            m_fake->answerCancel(409, playConflictBody(
                                          QStringLiteral("You already have a session running."),
                                          QStringLiteral("SH-4K2XQ1")));
        } else {
            m_fake->answerCancel(200);
        }
        m_fake->holdNextCancelAnswer();
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-next\"}"));

        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ending"), 15000);
        QTest::qWait(300);
        QVERIFY2(m_fake->playIdempotencyKeys().isEmpty(),
                 "Play waits for the saved Cancel's answer before asking for a session");
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/sessions")), 0);
        QVERIFY(client.attachedSessionId().isEmpty());
        QCOMPARE(client.appState(), QStringLiteral("home"));
        const QJsonObject sent = QJsonDocument::fromJson(
            m_fake->bodyFor(QStringLiteral("/api/sessions/s-old/cancel"))).object();
        QVERIFY(!sent.contains(QStringLiteral("boot_cancel_minimum_disclosed")));

        // Answered: the record retires, Home is ready again and the next Play is sent.
        m_fake->releaseHeldCancel(status);
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ready"), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(journal), 10000);
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 15000);
        QCOMPARE(client.attachedSessionId(), QStringLiteral("s-next"));
        QCOMPARE(m_fake->playIdempotencyKeys().size(), 1);
        QCOMPARE(seathub::g_showEndChoiceCalls, 0);
    }

    /// 08-62 (W-4/I6-1): a saved Cancel that gets no answer (transport failure or 5xx) stays on
    /// disk, is retried, and Play still waits for its answer.
    void aSavedCancelThatCannotBeConfirmedIsKeptAndPlayStillWaits_data()
    {
        QTest::addColumn<int>("status");
        QTest::newRow("no answer") << 0;
        QTest::newRow("5xx") << 503;
    }

    void aSavedCancelThatCannotBeConfirmedIsKeptAndPlayStillWaits()
    {
        QFETCH(int, status);
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        const QString journal =
            QDir(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")))
                .filePath(QStringLiteral("cancel/6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e/s-old.json"));
        QVERIFY(QDir().mkpath(QFileInfo(journal).absolutePath()));
        {
            QFile file(journal);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write(QJsonDocument(QJsonObject{
                { QStringLiteral("account_id"),
                  QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e") },
                { QStringLiteral("session_id"), QStringLiteral("s-old") },
            }).toJson(QJsonDocument::Compact));
        }

        m_fake->answerCancel(status);
        m_fake->holdNextCancelAnswer();
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-next\"}"));

        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ending"), 15000);
        m_fake->releaseHeldCancel(status);
        QTest::qWait(200);
        QVERIFY2(QFile::exists(journal), "an unconfirmed saved Cancel must stay on disk");
        QVERIFY(m_fake->playIdempotencyKeys().isEmpty());
        QCOMPARE(client.appState(), QStringLiteral("home"));

        // The outbox retries the saved Cancel on its own, and Play still waits.
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")) >= 2, 8000);
        QVERIFY(m_fake->playIdempotencyKeys().isEmpty());
        QCOMPARE(client.homeStatus(), QStringLiteral("ending"));

        // Once the server confirms it, the record retires, Home is ready and Play is sent.
        m_fake->answerCancel(200);
        client.retryNow();
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(journal), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ready"), 15000);
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 15000);
        QCOMPARE(client.attachedSessionId(), QStringLiteral("s-next"));
    }

    /// 08-62 (WR-04): a saved Cancel whose request is still unanswered when the customer signs
    /// out and back in is sent again for the new sign-in, and Home becomes ready once it is
    /// confirmed. It is not sent again forever.
    void aSavedCancelIsResentAfterSignOutAndInWhileItsRequestIsUnanswered()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        seathub::g_showEndChoiceCalls = 0;

        const QString journal =
            QDir(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")))
                .filePath(QStringLiteral("cancel/6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e/s-old.json"));
        QVERIFY(QDir().mkpath(QFileInfo(journal).absolutePath()));
        {
            QFile file(journal);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write(QJsonDocument(QJsonObject{
                { QStringLiteral("account_id"),
                  QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e") },
                { QStringLiteral("session_id"), QStringLiteral("s-old") },
            }).toJson(QJsonDocument::Compact));
        }

        m_fake->answerCancel(200);
        m_fake->holdNextCancelAnswer();
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-next\"}"));

        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ending"), 15000);

        // Sign out and back in while the saved Cancel's request is still unanswered.
        client.signOut();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("signed_out"), 15000);
        m_fake->answerMe(200, accountBody());
        m_fake->answerWallet(200, walletBody(90));
        m_fake->answerLogin(200, QByteArrayLiteral("{\"access_token\":\"sb_at_for_a_again\"}"));
        client.signInWithPassword(QStringLiteral("lina@example.com"), QStringLiteral("irrelevant"));
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.accountStatus(), QStringLiteral("ready"), 15000);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1);

        // Play still waits for the saved Cancel while the old request is unanswered.
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ending"), 15000);
        QVERIFY(m_fake->playIdempotencyKeys().isEmpty());

        // The old sign-in's held answer lands with no clear answer. The record is sent again under
        // the new sign-in's token, retires on 200, and Home becomes ready.
        m_fake->releaseHeldCancel(0);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 2, 15000);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(journal), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ready"), 15000);
        QCOMPARE(m_fake->authorizationFor(QStringLiteral("/api/sessions/s-old/cancel")),
                 QByteArrayLiteral("Bearer sb_at_for_a_again"));

        // Confirmed once: no endless re-send, and no Play was sent while it was owed.
        QTest::qWait(1500);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 2);
        QVERIFY(m_fake->playIdempotencyKeys().isEmpty());
        QCOMPARE(seathub::g_showEndChoiceCalls, 0);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);

        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 15000);
        QCOMPARE(client.attachedSessionId(), QStringLiteral("s-next"));
        QCOMPARE(m_fake->playIdempotencyKeys().size(), 1);
    }

    /// 08-62 (WR-04): an answer for a saved Cancel that lands after the customer signed out is
    /// ignored: nothing is sent for a signed-out account and the record stays for its owner.
    void aSavedCancelsLateAnswerAfterSignOutSendsNothing()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        const QString journal =
            QDir(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")))
                .filePath(QStringLiteral("cancel/6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e/s-old.json"));
        QVERIFY(QDir().mkpath(QFileInfo(journal).absolutePath()));
        {
            QFile file(journal);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write(QJsonDocument(QJsonObject{
                { QStringLiteral("account_id"),
                  QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e") },
                { QStringLiteral("session_id"), QStringLiteral("s-old") },
            }).toJson(QJsonDocument::Compact));
        }

        m_fake->answerCancel(200);
        m_fake->holdNextCancelAnswer();
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ending"), 15000);

        client.signOut();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("signed_out"), 15000);
        QVERIFY(client.homeStatus() != QStringLiteral("ending"));

        // The old request's 200 lands while signed out: it changed accounts, so it neither sends
        // anything nor retires A's record.
        m_fake->releaseHeldCancel(200);
        QTest::qWait(1500);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1);
        QVERIFY2(QFile::exists(journal), "an old account's answer must not retire the record");
        QCOMPARE(client.appState(), QStringLiteral("signed_out"));
        QVERIFY(client.homeStatus() != QStringLiteral("ending"));

        QVERIFY(QMetaObject::invokeMethod(&client, "onNetworkBack"));
        QTest::qWait(300);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1);
        QVERIFY(QFile::exists(journal));
    }

    /// 08-62 (WR-04): signing in as another account while a saved Cancel's request is unanswered
    /// never sends or deletes that account's record; the owner's record waits and is not Home's.
    void anotherAccountsSignInNeverSendsTheSavedCancel()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        const QString journal =
            QDir(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")))
                .filePath(QStringLiteral("cancel/6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e/s-old.json"));
        QVERIFY(QDir().mkpath(QFileInfo(journal).absolutePath()));
        {
            QFile file(journal);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write(QJsonDocument(QJsonObject{
                { QStringLiteral("account_id"),
                  QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e") },
                { QStringLiteral("session_id"), QStringLiteral("s-old") },
            }).toJson(QJsonDocument::Compact));
        }

        m_fake->answerCancel(200);
        m_fake->holdNextCancelAnswer();
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-next-b\"}"));
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ending"), 15000);

        client.signOut();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("signed_out"), 15000);
        const QByteArray bAccountBody = QByteArrayLiteral(
            "{\"id\":\"77777777-7777-7777-7777-777777777777\",\"display_name\":\"Omar\","
            "\"username\":\"omar\",\"email\":\"omar@example.com\",\"phone_e164\":\"+962790000001\","
            "\"role\":\"customer\",\"signup_stage\":\"complete\",\"email_verified\":true,"
            "\"phone_verified\":true,\"created_at\":\"2026-09-01T00:00:00Z\"}");
        m_fake->answerMe(200, bAccountBody);
        m_fake->answerWallet(200, walletBody(45));
        m_fake->answerLogin(200, QByteArrayLiteral("{\"access_token\":\"sb_at_for_b\"}"));
        client.signInWithPassword(QStringLiteral("omar@example.com"), QStringLiteral("irrelevant"));
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.accountStatus(), QStringLiteral("ready"), 15000);

        // A's held request answers late: no send for B, no delete of A's record, no ending for B.
        m_fake->releaseHeldCancel(0);
        QTest::qWait(1500);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1);
        QVERIFY2(QFile::exists(journal), "another account's sign-in must not delete A's saved Cancel");
        QVERIFY2(client.homeStatus() != QStringLiteral("ending"), "A's saved Cancel is not B's");

        // B's Play goes through under B's token; A's Cancel is never sent under it.
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 15000);
        QCOMPARE(client.attachedSessionId(), QStringLiteral("s-next-b"));
        QCOMPARE(m_fake->authorizationFor(QStringLiteral("/api/sessions")),
                 QByteArrayLiteral("Bearer sb_at_for_b"));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1);
        QVERIFY(QFile::exists(journal));
    }

    void aGuardedEndConflictOnTheDrainAsksAgainOnce()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        m_fake->queueEnd(200, QByteArrayLiteral("{\"id\":\"s-stages\",\"state\":\"READY\"}"));
        m_fake->queueEnd(409, playConflictBody(QStringLiteral("You already have a session running."),
                                             QStringLiteral("SH-4K2XQ1")));
        QVERIFY(client.requestEndChoice(nullptr));
        QVERIFY(seathub::g_endChoiceAnswer);
        const int questions = seathub::g_showEndChoiceCalls;
        seathub::g_endChoiceAnswer(EndChoiceAnswer{false, -1, false});
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/end-before-stream")), 2, 20000);
        QTRY_COMPARE_WITH_TIMEOUT(seathub::g_showEndChoiceCalls, questions + 1, 5000);
        QTest::qWait(150);
        QCOMPARE(seathub::g_showEndChoiceCalls, questions + 1);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end-before-stream")), 2);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
    }

    void aGuardedEndAcceptedOnTheDrainStopsAndObservesOnce()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        client.teardown()->setVerifyIntervalMs(1);
        m_fake->queueEnd(200, QByteArrayLiteral("{\"id\":\"s-stages\",\"state\":\"READY\"}"));
        m_fake->queueEnd(200, QByteArrayLiteral("{\"id\":\"s-stages\",\"state\":\"ENDING\"}"));
        m_fake->holdEndOccurrence(2);
        QSignalSpy completed(client.teardown(), &TeardownController::teardownCompleted);
        QVERIFY(client.requestEndChoice(nullptr));
        QVERIFY(seathub::g_endChoiceAnswer);
        seathub::g_endChoiceAnswer(EndChoiceAnswer{false, -1, false});
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->heldEndCount(), 1, 20000);
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
        const QString path = QStringLiteral("/api/sessions/s-stages");
        const int reads = m_fake->countOfPathEndingWith(path);
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("COMPLETED"));
        m_fake->releaseHeldEndAt(0);

        QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 5000);
        // teardownCompleted is counted on the network thread; handleTeardownCompleted and the
        // session-id clear run queued on the main thread, so wait for that main-thread state first.
        QTRY_VERIFY_WITH_TIMEOUT(client.attachedSessionId().isEmpty(), 15000);
        QVERIFY(client.appState() != QStringLiteral("connecting"));
        QCOMPARE(m_fake->countOfPathEndingWith(path), reads + 1);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end-before-stream")), 2);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
    }

    void aProtectedRecordOnDiskIsReplayedOnTheGuardedRoute()
    {
        // The upgrade path: a new guarded record is `<session>.protected` beside the old
        // `<session>.json`. The new client must read it, send it to the guarded route, and retire
        // it only on acceptance. The old reader must keep enumerating zero of these.
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        const QString session = QStringLiteral("s-stages");
        const QString dirPath = m_dir->path() + QStringLiteral("/end-outbox");
        QVERIFY(QDir().mkpath(dirPath));
        QJsonObject report;
        report.insert(QStringLiteral("customer_quit"), false);
        QJsonObject entry;
        entry.insert(QStringLiteral("account_id"), accountAId());
        entry.insert(QStringLiteral("session_id"), session);
        entry.insert(QStringLiteral("failed"), false);
        entry.insert(QStringLiteral("report"), report);
        const QString path = QDir(dirPath).filePath(session + QStringLiteral(".protected"));
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write(QJsonDocument(entry).toJson(QJsonDocument::Compact));
        }

        m_fake->answerEnd(200, QByteArrayLiteral("{\"id\":\"s-stages\",\"state\":\"CANCELLED\"}"));
        client.retryNow();
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->countOfPathEndingWith(QStringLiteral("/end-before-stream")) >= 1, 15000);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(path), 15000);
        QVERIFY(!client.hasSavedEnd());
    }

    void aDelayedProtectedConflictNeverRetiresANewerActiveRecord()
    {
        // A protected intent is on the wire when a newer, explicitly active intent becomes
        // durable for the same session. The delayed 409 answers the older protected intent only:
        // it must not delete the newer active record, schedule a stale re-ask or touch another
        // attempt. A restart then replays the active record on `/end` with its marker.
        const QString session = QStringLiteral("s-stages");
        const QString path = QDir(m_dir->path() + QStringLiteral("/end-outbox"))
                                 .filePath(session + QStringLiteral(".protected"));
        {
            SeatHubClient client;
            client.setReconnectJitterProvider([]() { return 0.0; });
            isolateStore(client);
            beginStagedSession(client);
            QVERIFY(!QTest::currentTestFailed());

            // Hold the protected request open, then answer it 409 after the newer record is durable.
            m_fake->answerEnd(409, playConflictBody(QStringLiteral("You already have a session running."),
                                                  QStringLiteral("SH-4K2XQ1")),
                              300000);
            QVERIFY(client.requestEndChoice(nullptr));
            QVERIFY(seathub::g_endChoiceAnswer);
            seathub::g_endChoiceAnswer(EndChoiceAnswer{false, -1, false});
            QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(path), 15000);
            // Count the guarded End before reading the before-count or replacing the record.
            QTRY_COMPARE_WITH_TIMEOUT(
                m_fake->countOfPathEndingWith(QStringLiteral("/end-before-stream")), 1, 15000);

            QJsonObject laterReport;
            laterReport.insert(QStringLiteral("customer_quit"), false);
            laterReport.insert(QStringLiteral("hold"), false);
            QJsonObject later;
            later.insert(QStringLiteral("account_id"), accountAId());
            later.insert(QStringLiteral("session_id"), session);
            later.insert(QStringLiteral("failed"), false);
            later.insert(QStringLiteral("delivery"), QStringLiteral("active"));
            later.insert(QStringLiteral("active_end_confirmed"), true);
            later.insert(QStringLiteral("report"), laterReport);
            const QByteArray activeBytes =
                QJsonDocument(later).toJson(QJsonDocument::Compact);
            {
                QFile file(path);
                QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
                file.write(activeBytes);
            }

            const int reasksBefore = seathub::g_showEndChoiceCalls;
            const int guardedBefore =
                m_fake->countOfPathEndingWith(QStringLiteral("/end-before-stream"));
            m_fake->releaseHeldEnd();
            QTRY_VERIFY_WITH_TIMEOUT(client.homeStatus() == QStringLiteral("ending"), 15000);
            QTest::qWait(200);

            QVERIFY2(QFile::exists(path),
                     "a delayed protected 409 must not retire a newer active record");
            {
                QFile file(path);
                QVERIFY(file.open(QIODevice::ReadOnly));
                QCOMPARE(file.readAll(), activeBytes);
            }
            QVERIFY(client.hasSavedEnd());
            QCOMPARE(seathub::g_showEndChoiceCalls, reasksBefore);
            QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end-before-stream")),
                     guardedBefore);

            // A delayed answer for a different attempt/session leaves this record and this attempt
            // alone.
            QVERIFY(QMetaObject::invokeMethod(
                &client, "handleTeardownEndAnswered", Q_ARG(QString, QStringLiteral("s-other")),
                Q_ARG(quint64, quint64(1)), Q_ARG(int, 409),
                Q_ARG(int, static_cast<int>(EndAnswerKind::Conflict)),
                Q_ARG(QString, QStringLiteral("ACTIVE"))));
            QTest::qWait(80);
            QVERIFY(QFile::exists(path));
            QCOMPARE(seathub::g_showEndChoiceCalls, reasksBefore);
        }

        // Restart: the old client is gone, so only the fresh client can drain the saved record.
        // A fresh fake answers End 200 by default and has no earlier requests of its own.
        SeatHubClient replay;
        replay.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(replay, 90);
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->countOfPathEndingWith(QStringLiteral("/end")) >= 1, 15000);
        const QList<QByteArray> bodies = m_fake->bodiesFor(
            QStringLiteral("/api/sessions/s-stages/end"));
        QVERIFY(!bodies.isEmpty());
        QVERIFY2(bodies.last().contains(QByteArrayLiteral("\"active_end_confirmed\":true")),
                 "the restarted client must replay the active record's marker");
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(path), 15000);
        QVERIFY(!replay.hasSavedEnd());
    }

    /// B1 (Slice 3 Task 1 row 4): a drain reply belongs to the send that made it. A newer intent
    /// that rewrites the same account, route and bytes - including a same-ID `beginSession()` - is
    /// not retired by the older reply, and Home cannot go ready while the newer End is unconfirmed.
    void aStaleDrainReplyCannotRetireAByteIdenticalSameIdReplacement()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        const QString session = QStringLiteral("s-stages");
        const QString path = QDir(m_dir->path() + QStringLiteral("/end-outbox"))
                                 .filePath(session + QStringLiteral(".protected"));
        const QByteArray accepted =
            QByteArrayLiteral("{\"id\":\"s-stages\",\"state\":\"CANCELLED\"}");
        const QByteArray ready = QByteArrayLiteral("{\"id\":\"s-stages\",\"state\":\"READY\"}");

        // Send #1: the guarded Stop's own POST answers a matching READY 200, which is pending and
        // arms the paced drain. Send #2: that drain retry is held and will be accepted. Send #3:
        // the second attempt's own POST is held too.
        m_fake->queueEnd(200, ready);
        m_fake->queueEnd(200, accepted);
        m_fake->queueEnd(200, accepted);
        m_fake->holdEndOccurrence(2);
        m_fake->holdEndOccurrence(3);

        QVERIFY(client.requestEndChoice(nullptr));
        QVERIFY(seathub::g_endChoiceAnswer);
        seathub::g_endChoiceAnswer(EndChoiceAnswer{false, -1, false});
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(path), 15000);
        QByteArray firstBytes;
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::ReadOnly));
            firstBytes = file.readAll();
        }
        QVERIFY(!firstBytes.isEmpty());

        QTRY_COMPARE_WITH_TIMEOUT(m_fake->heldEndCount(), 1, 20000);

        // A new attempt for the same session id answers the same guarded Stop. Its intent is new;
        // the bytes it writes are identical.
        client.beginSession(session);
        QVERIFY(client.requestEndChoice(nullptr));
        seathub::g_endChoiceAnswer(EndChoiceAnswer{false, -1, false});
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->heldEndCount(), 2, 20000);
        QCOMPARE(client.homeStatus(), QStringLiteral("ending"));
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(file.readAll(), firstBytes);
        }

        // Release only the OLDER drain reply: it must not retire the newer record, reveal Home, or
        // let Play allocate.
        m_fake->releaseHeldEndAt(0);
        QTest::qWait(400);
        QVERIFY2(QFile::exists(path),
                 "a stale drain reply must not retire a byte-identical newer record");
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(file.readAll(), firstBytes);
        }
        QCOMPARE(client.homeStatus(), QStringLiteral("ending"));
        QVERIFY(client.hasSavedEnd());
        const int playsBefore = m_fake->countOfPathEndingWith(QStringLiteral("/api/sessions"));
        client.start();
        QTest::qWait(200);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/sessions")), playsBefore);
        QVERIFY(client.appState() != QStringLiteral("streaming"));

        // The newer intent's own reply retires its own record.
        m_fake->releaseHeldEndAt(1);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(path), 15000);
        QVERIFY(!client.hasSavedEnd());
    }

    void aCancelledFrameWhileTheEngineRunsStopsItOnceAndGoesHome()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);

        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        auto cleanup = qScopeGuard([&]() {
            emit engine->readyForDeletion();
            client.session()->attachSession(nullptr);
            delete engine;
        });

        m_fake->holdNextCancelAnswer();
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1, 15000);
        QVERIFY(client.session()->start(nullptr));
        QCOMPARE(engine->runs.size(), 1);

        // The server's terminal frame lands before the Cancel's own answer, with the engine
        // running. That frame is the cancelled attempt ending: stop it once, go Home, and never
        // raise the `server_ended` failure over the Cancel the customer just pressed.
        QVERIFY(QMetaObject::invokeMethod(&client, "handleSessionState", Qt::DirectConnection,
                                          Q_ARG(SessionInfo, sessionIn(QStringLiteral("CANCELLED")))));
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QCOMPARE(engine->interrupts.load(), 1);
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        m_fake->releaseHeldCancel(200);
    }

    // --- 04-29 T2: a failed restore must not leave Play loading (D8) --------------------------

    void aFailedRestoreRetriesTheAccountSoPlayIsNotStuckLoading()
    {
        SeatHubClient client;
        QString tokenPath;
        QVERIFY(storeACredential(client, &tokenPath));
        // The account stream opens on its own manager and would reach the real base URL (04-30 T6).
        client.controlPlane()->setBaseUrl(QStringLiteral("https://control.invalid"));
        armControlPlane(client);
        // The restore's own read fails, the retry answers: Play unlocks with an identity.
        m_fake->queueMe(0, QByteArray());
        m_fake->queueMe(200, accountBody());
        // A control-plane-only outage: the wallet read answers no too, so Home went offline and the
        // retry's success is also what clears that label (04-30 T8, subq BL-02).
        m_fake->answerWallet(0, QByteArray());

        client.restoreSession();
        QTRY_COMPARE_WITH_TIMEOUT(client.accountStatus(), QStringLiteral("ready"), 15000);
        QCOMPARE(client.appState(), QStringLiteral("home"));
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/me")), 2);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/wallet")), 1);
    }

    void aFailedRestoreWhoseRetryAlsoFailsUnlocksPlayAsError()
    {
        SeatHubClient client;
        QString tokenPath;
        QVERIFY(storeACredential(client, &tokenPath));
        armControlPlane(client);
        m_fake->queueMe(0, QByteArray());
        m_fake->queueMe(0, QByteArray());
        m_fake->answerWallet(0, QByteArray());

        client.restoreSession();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        // Error, never loading: a Read that failed both times must not keep the Play control busy.
        QTRY_COMPARE_WITH_TIMEOUT(client.accountStatus(), QStringLiteral("error"), 15000);
        QCOMPARE(client.homeStatus(), QStringLiteral("offline"));
    }

    void aFailedRestoreStartsTheAccountStreamSoAKnownHoldBecomesResume()
    {
        SeatHubClient client;
        QString tokenPath;
        QVERIFY(storeACredential(client, &tokenPath));
        armControlPlane(client);
        m_fake->answerMe(0, QByteArray());

        client.restoreSession();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        // The account channel is opened on the offline branch exactly as on the confirmed one.
        QTRY_COMPARE_WITH_TIMEOUT(client.sse()->state(), QStringLiteral("connecting"), 15000);

        // And a hold the server already knows about, arriving on that channel, becomes Resume.
        AccountStateInfo state;
        state.balanceMinutes = 20;
        state.returnHold.holdId = QStringLiteral("h-known");
        state.returnHold.kind = QStringLiteral("free");
        state.returnHold.expiresAt = QStringLiteral("2026-12-07T23:00:00Z");
        QVERIFY(QMetaObject::invokeMethod(&client, "handleAccountState", Qt::DirectConnection,
                                          Q_ARG(AccountStateInfo, state)));
        QTRY_VERIFY_WITH_TIMEOUT(client.hasReturnHold(), 15000);
    }

    void aPairingDuringCancelIsRefusedBeforeStart()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-during-start\"}"));
        client.beginSession(QStringLiteral("s-during-start"));
        QCOMPARE(client.appState(), QStringLiteral("connecting"));

        m_fake->holdNextCancelAnswer();
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1, 15000);
        QVERIFY(QMetaObject::invokeMethod(
            &client, "handlePairingCompleted", Q_ARG(QString, QStringLiteral("late-uuid"))));
        m_fake->releaseHeldCancel(200);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);

        // The pairing answer never reached the engine: it was refused before `start()`.
        QCOMPARE(engine->runs.size(), 0);
        QCOMPARE(engine->interrupts.load(), 0);
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);

        emit engine->readyForDeletion();
        client.session()->attachSession(nullptr);
        delete engine;
    }

    void aConfirmedCancelStopsAnEngineThatIsAlreadyRunning()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);

        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        auto cleanup = qScopeGuard([&]() {
            emit engine->readyForDeletion();
            client.session()->attachSession(nullptr);
            delete engine;
        });

        m_fake->holdNextCancelAnswer();
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1, 15000);
        QVERIFY(client.session()->start(nullptr));
        QCOMPARE(engine->runs.size(), 1);

        m_fake->releaseHeldCancel(200);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QCOMPARE(engine->interrupts.load(), 1);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
    }

    // WR-01 (04-28-FIX review): a stream start that reaches the facade after the Cancel tap is the
    // last backstop. It must stop the engine, not just log, or the SDL window stays open unbilled.
    void aStreamStartAfterTheCancelTapStopsTheEngine()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);

        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        auto cleanup = qScopeGuard([&]() {
            emit engine->readyForDeletion();
            client.session()->attachSession(nullptr);
            delete engine;
        });

        m_fake->holdNextCancelAnswer();
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1, 15000);
        QVERIFY(client.session()->start(nullptr));
        QCOMPARE(engine->runs.size(), 1);

        emit engine->connectionStarted();
        const int interruptedAtStreamStart = engine->interrupts.load();
        QCOMPARE(client.appState(), QStringLiteral("connecting"));

        m_fake->releaseHeldCancel(200);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QCOMPARE(interruptedAtStreamStart, 1);
        QCOMPARE(engine->interrupts.load(), 1);
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
    }

    void anUnconfirmedCancelNeverStartsAStream()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);

        m_fake->holdNextCancelAnswer();
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1, 15000);
        m_fake->releaseHeldCancel(0);
        QTRY_VERIFY_WITH_TIMEOUT(client.cancelUnconfirmed(), 15000);

        const int before = g_engineCreateCalls;
        QVERIFY(QMetaObject::invokeMethod(
            &client, "handleHostResolved", Q_ARG(QString, QStringLiteral("s-stages")),
            Q_ARG(PairedHostPtr, std::make_shared<PairedHost>())));
        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        QVERIFY(QMetaObject::invokeMethod(
            &client, "handlePairingCompleted", Q_ARG(QString, QStringLiteral("late-uuid"))));

        QCOMPARE(g_engineCreateCalls, before);
        QCOMPARE(engine->runs.size(), 0);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);

        const QString journal =
            QDir(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")))
                .filePath(QStringLiteral("cancel/6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e/"
                                         "s-stages.json"));
        QVERIFY(QFile::exists(journal));

        emit engine->readyForDeletion();
        client.session()->attachSession(nullptr);
        delete engine;
    }

    void aCancelledFrameWhileCancelIsInFlightPostsNoEnd()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);

        m_fake->holdNextCancelAnswer();
        client.cancelConnecting(nullptr);

        SessionInfo over = sessionIn(QStringLiteral("CANCELLED"));
        over.endReason = QStringLiteral("CUSTOMER_ENDED");
        report(client, over);
        m_fake->releaseHeldCancel(200);

        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QVERIFY2(client.failure().isEmpty(), "a cancelled frame is not a failure");
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
    }

    void aFailureWhileCancelIsInFlightShowsNoFailure_data()
    {
        QTest::addColumn<int>("failure");
        QTest::newRow("pairing") << 0;
        QTest::newRow("stage") << 1;
        QTest::newRow("display") << 2;
    }

    void aFailureWhileCancelIsInFlightShowsNoFailure()
    {
        QFETCH(int, failure);
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-failure-inflight\"}"));
        client.beginSession(QStringLiteral("s-failure-inflight"));
        QCOMPARE(client.appState(), QStringLiteral("connecting"));

        m_fake->holdNextCancelAnswer();
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1, 15000);

        switch (failure) {
        case 0: emit client.pairing()->pairingFailed(SeatHubFailure::generic()); break;
        case 1: emit engine->stageFailed(QStringLiteral("RTSP handshake"), -1, QString()); break;
        default:
            emit engine->displayLaunchError(QStringLiteral("fixture-only engine error text"));
            break;
        }
        m_fake->releaseHeldCancel(200);

        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QVERIFY2(client.failure().isEmpty(), "a failure after the cancel tap is not shown");
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);

        client.session()->attachSession(nullptr);
        delete engine;
    }

    void aNewPlayAfterACancelStartsWithAFreshMarker()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);
        m_fake->answerCancel(200);
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);

        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-after-cancel\"}"));
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 15000);
        QVERIFY(QMetaObject::invokeMethod(
            &client, "handlePairingCompleted", Q_ARG(QString, QStringLiteral("uuid-new"))));
        QCOMPARE(engine->runs.size(), 1);

        emit engine->readyForDeletion();
        client.session()->attachSession(nullptr);
        delete engine;
    }

    // Pin (RED: n/a): a stream the SERVER ends still runs its full teardown. Guarding
    // `handleReadyForDeletion()` on `m_sessionEnded` would skip disable, unpair and `/end`.
    void aServerEndedStreamStillTearsDownOnce()
    {
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-server-end"), QStringLiteral("COMPLETED"),
                              QStringLiteral("BALANCE_EXHAUSTED"));
        client.beginSession(QStringLiteral("s-server-end"));
        emit engine->connectionStarted();
        QCOMPARE(client.appState(), QStringLiteral("streaming"));

        QSignalSpy completed(client.teardown(), &TeardownController::teardownCompleted);
        QSignalSpy stages(client.teardown(), &TeardownController::stageEntered);

        SessionInfo info;
        info.id = QStringLiteral("s-server-end");
        info.state = QStringLiteral("COMPLETED");
        info.endReason = QStringLiteral("BALANCE_EXHAUSTED");
        SessionWebSocket* channel = client.sessionChannel();
        QMetaObject::invokeMethod(
            channel, [channel, info]() { emit channel->sessionStateReceived(info); },
            Qt::BlockingQueuedConnection);
        QTRY_VERIFY_WITH_TIMEOUT(!client.endReasonText().isEmpty(), 15000);

        emit engine->readyForDeletion();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 15000);

        QList<int> seen;
        for (const QList<QVariant>& row : stages) {
            seen.append(row.at(0).toInt());
        }
        QCOMPARE(seen.count(static_cast<int>(TeardownStage::Disable)), 1);
        QCOMPARE(seen.count(static_cast<int>(TeardownStage::Unpair)), 1);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 1);

        client.session()->attachSession(nullptr);
        delete engine;
    }

    // Pin (RED: n/a): a Cancel press after `start()` returned finds the engine active and routes to
    // the End question, without setting the marker or posting a strict `/cancel`.
    void aCancelAfterStartReturnedOpensTheEndQuestionAndPostsNoCancel()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-active\"}"));
        client.beginSession(QStringLiteral("s-active"));
        QVERIFY(QMetaObject::invokeMethod(
            &client, "handlePairingCompleted", Q_ARG(QString, QStringLiteral("uuid-active"))));
        QCOMPARE(engine->runs.size(), 1);

        seathub::g_showEndChoiceCalls = 0;
        const int cancelsBefore = m_fake->countOfPathEndingWith(QStringLiteral("/cancel"));
        client.cancelConnecting(nullptr);
        QCOMPARE(engine->endChoiceRequests.load(), 1);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), cancelsBefore);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);

        emit engine->endChoiceAnswered(EndChoiceAnswer{false, -1, false});
        emit engine->readyForDeletion();
        QTRY_COMPARE_WITH_TIMEOUT(
            m_fake->countOfPathEndingWith(QStringLiteral("/end-before-stream")), 1, 15000);

        client.session()->attachSession(nullptr);
        delete engine;
    }

    // F2/WR-01: the engine can fail its initialization inside the blocking `start()` and emit
    // `readyForDeletion` before `start()` returns. The id must be recorded first so that end is
    // recognised as this attempt's, released, and lands Home instead of leaving Connecting.
    void anEngineThatFailsInitializationInsideStartStillLandsHome()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        reachHome(client, 90);

        auto* engine = new FakeEngineSession;
        engine->duringRun = [engine]() { emit engine->readyForDeletion(); };
        client.session()->attachSession(engine);
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-start-fails\"}"));
        client.beginSession(QStringLiteral("s-start-fails"));
        QCOMPARE(client.appState(), QStringLiteral("connecting"));

        QVERIFY(QMetaObject::invokeMethod(&client, "handlePairingCompleted", Qt::DirectConnection,
                                          Q_ARG(QString, QStringLiteral("u-start-fails"))));

        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(client.homeStatus() != QStringLiteral("ending"), 15000);
        QCOMPARE(client.session()->active(), false);
        QVERIFY2(client.failure().isEmpty(),
                 qPrintable(QJsonDocument::fromVariant(client.failure()).toJson()));

        client.session()->attachSession(nullptr);
        delete engine;
    }

    // F2/IN-02: a pairing result refused because the attempt was cancelled still consumes its
    // classification and keeps the UUID the Sunshine entry was created with, so the next Play
    // cannot inherit the old step and cleanup has the identifier it needs.
    void aRefusedPairingConsumesItsClassificationAndKeepsItsClientUuid()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);

        PairingHandshakeResult classification;
        classification.attemptStep = QStringLiteral("pair_handshake");
        classification.stepClass = QStringLiteral("in_progress");
        classification.attempts = 2;
        emit client.pairingSeam()->handshakeClassified(classification);
        QCOMPARE(client.pairingClassification().attemptStep, QStringLiteral("pair_handshake"));

        m_fake->answerCancel(200);
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);

        QVERIFY(QMetaObject::invokeMethod(&client, "handlePairingCompleted", Qt::DirectConnection,
                                          Q_ARG(QString, QStringLiteral("u-old"))));
        QCOMPARE(client.attachedClientUuid(), QStringLiteral("u-old"));
        QVERIFY2(client.pairingClassification().attemptStep.isEmpty(),
                 "a refused pairing still consumes its classification");

        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-next\"}"));
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 15000);
        QVERIFY2(client.pairingClassification().attemptStep.isEmpty(),
                 "the refused attempt's step must not reach the next Play");
    }

    // WR-02 (04-28-FIX review): a pairing failure that arrives during the Cancel still consumes its
    // classification, exactly like a pairing completion. Otherwise the next Play's first pairing
    // result emits the cancelled attempt's step and class as its own.
    void aCancelledPairingFailureConsumesItsClassification()
    {
        QTemporaryDir spoolDir;
        QVERIFY(spoolDir.isValid());
        QMutex captureMutex;
        QList<ShippedLine> captured;
        LogShipper::instance().setSpoolDirectoryForTests(spoolDir.path());
        LogShipper::instance().start([&captureMutex, &captured](const ShippedLine& line) {
            QMutexLocker lock(&captureMutex);
            captured.append(line);
            return true;
        });
        LogShipper::instance().setCanShip(true);
        StopShipperOnScopeExit stopGuard;

        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);

        PairingHandshakeResult classification;
        classification.attemptStep = QStringLiteral("pair_handshake");
        classification.stepClass = QStringLiteral("timeout");
        classification.attempts = 2;
        emit client.pairingSeam()->handshakeClassified(classification);
        QCOMPARE(client.pairingClassification().attemptStep, QStringLiteral("pair_handshake"));

        m_fake->holdNextCancelAnswer();
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1, 15000);
        emit client.pairing()->pairingFailed(SeatHubFailure::local(QStringLiteral("late failure")));
        m_fake->releaseHeldCancel(200);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QVERIFY2(client.pairingClassification().attemptStep.isEmpty(),
                 "a cancelled pairing failure must not leave its classification for the next Play");

        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-next\"}"));
        QMutexLocker lock(&captureMutex);
        const int firstNewPlayLine = captured.size();
        lock.unlock();
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 15000);

        emit client.pairing()->pairingFailed(SeatHubFailure::local(QStringLiteral("new failure")));
        QTRY_VERIFY_WITH_TIMEOUT(!client.failure().isEmpty(), 15000);
        LogShipper::instance().stop();

        QMutexLocker finalLock(&captureMutex);
        int oldSteps = 0;
        int newPlaySteps = 0;
        for (int i = firstNewPlayLine; i < captured.size(); ++i) {
            const ShippedLine& line = captured.at(i);
            if (line.body != QLatin1String("play.step")) {
                continue;
            }
            ++newPlaySteps;
            if (line.attrs.value(QStringLiteral("step")).toString()
                    == classification.attemptStep
                && line.attrs.value(QStringLiteral("failure_class")).toString()
                    == classification.stepClass) {
                ++oldSteps;
            }
        }
        QCOMPARE(newPlaySteps, 0);
        QCOMPARE(oldSteps, 0);
        QVERIFY2(client.pairingClassification().attemptStep.isEmpty(),
                 "a cancelled pairing failure still consumes its classification");
    }

    /// 08-62 (W-3): a pairing result that arrives while the strict Cancel is unanswered is kept
    /// for this attempt. When the Cancel loses the race (409), the End question opens once, before
    /// the engine is built (starting blocks); the kept classification, paired PC and completion
    /// are then applied through their own handlers, in that order, with no `/end` sent. Closing
    /// the question without answering leaves the stream running.
    void aCancelThatLosesToPairingAppliesTheKeptPairing()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        const int createsBefore = g_engineCreateCalls;
        auto engine = std::make_unique<FakeEngineSession>();
        FakeEngineSession* enginePtr = engine.get();
        bool questionOpenAtCreate = false;
        g_engineCreateReason = EngineLaunchReason::Started;
        g_engineFactoryHook = [&client, &questionOpenAtCreate, enginePtr]() {
            questionOpenAtCreate = seathub::g_showEndChoiceActive;
            client.session()->attachSession(enginePtr);
        };
        auto clearFactoryHook = qScopeGuard([]() {
            g_engineFactoryHook = {};
            g_engineCreateReason = EngineLaunchReason::CreateFailed;
        });
        auto detachEngine = qScopeGuard([&client, &engine, enginePtr]() {
            if (client.session()->upstreamSession() == enginePtr) {
                emit enginePtr->readyForDeletion();
                for (int i = 0; i < 1500 && client.session()->upstreamSession() != nullptr; ++i) {
                    QTest::qWait(10);
                }
            }
            if (client.session()->upstreamSession() == enginePtr) {
                client.session()->attachSession(nullptr);
            }
            engine.reset();
        });

        m_fake->answerCancel(409, playConflictBody(
                                      QStringLiteral("You already have a session running."),
                                      QStringLiteral("SH-4K2XQ1")));
        m_fake->holdNextCancelAnswer();
        PairingHandshakeResult classification;
        classification.attemptStep = QStringLiteral("pair_handshake");
        classification.stepClass = QStringLiteral("timeout");
        classification.attempts = 2;
        emit client.pairingSeam()->handshakeClassified(classification);

        seathub::g_showEndChoiceCalls = 0;
        seathub::g_showEndChoiceActive = false;
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1, 15000);

        // Pairing resolves while the Cancel is still unanswered: nothing may be built yet.
        QVERIFY(QMetaObject::invokeMethod(
            &client, "handleHostResolved", Q_ARG(QString, QStringLiteral("s-stages")),
            Q_ARG(PairedHostPtr, std::make_shared<PairedHost>())));
        QVERIFY(QMetaObject::invokeMethod(
            &client, "handlePairingCompleted", Q_ARG(QString, QStringLiteral("uuid-kept"))));
        QTest::qWait(150);
        QCOMPARE(g_engineCreateCalls, createsBefore);
        QCOMPARE(engine->runs.size(), 0);
        QCOMPARE(seathub::g_showEndChoiceCalls, 0);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);

        // The server's 409 says the session is active: the End question opens first, then the
        // kept result builds and starts the engine from that PC, and no End is sent.
        m_fake->releaseHeldCancel(409);
        QTRY_COMPARE_WITH_TIMEOUT(seathub::g_showEndChoiceCalls, 1, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(g_engineCreateCalls, createsBefore + 1, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(engine->runs.size(), 1, 15000);
        QVERIFY2(questionOpenAtCreate,
                 "the End question must be open before the engine is built and started");
        QCOMPARE(client.attachedClientUuid(), QStringLiteral("uuid-kept"));
        QVERIFY2(client.pairingClassification().attemptStep.isEmpty(),
                 "the kept classification is consumed by its own attempt");
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);

        // Closing the End question without an answer leaves the stream running.
        QTest::qWait(300);
        QCOMPARE(seathub::g_showEndChoiceCalls, 1);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        QCOMPARE(engine->runs.size(), 1);
        QCOMPARE(engine->interrupts.load(), 0);
        QCOMPARE(engine->stops.load(), 0);
        QCOMPARE(client.appState(), QStringLiteral("connecting"));

        // Let the fake engine report that it is gone so the lifecycle releases it before the test
        // objects are destroyed.
        emit engine->readyForDeletion();
        QTRY_VERIFY_WITH_TIMEOUT(client.session()->upstreamSession() == nullptr, 15000);
    }

    /// 08-62 (W-3): a pairing failure that arrived while the strict Cancel was unanswered is kept
    /// too. When the Cancel loses the race (409), the app shows today's pairing failure and sends
    /// today's failed End, with no End question and no classification left behind.
    void aCancelThatLosesToPairingShowsTheKeptPairingFailure()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        m_fake->answerEnd(200);
        m_fake->answerCancel(409, playConflictBody(
                                      QStringLiteral("You already have a session running."),
                                      QStringLiteral("SH-4K2XQ1")));
        m_fake->holdNextCancelAnswer();
        PairingHandshakeResult classification;
        classification.attemptStep = QStringLiteral("pair_handshake");
        classification.stepClass = QStringLiteral("timeout");
        classification.attempts = 2;
        emit client.pairingSeam()->handshakeClassified(classification);

        seathub::g_showEndChoiceCalls = 0;
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1, 15000);
        emit client.pairing()->pairingFailed(SeatHubFailure::local(QStringLiteral("late failure")));
        QTest::qWait(150);
        QVERIFY2(client.failure().isEmpty(), "no failure is shown while the Cancel is unanswered");
        QCOMPARE(seathub::g_showEndChoiceCalls, 0);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);

        m_fake->releaseHeldCancel(409);
        QTRY_VERIFY_WITH_TIMEOUT(!client.failure().isEmpty(), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 1, 15000);
        QCOMPARE(seathub::g_showEndChoiceCalls, 0);
        QVERIFY2(client.pairingClassification().attemptStep.isEmpty(),
                 "the kept failure consumes its classification");
        const QJsonObject sent = QJsonDocument::fromJson(
            m_fake->bodyFor(QStringLiteral("/api/sessions/s-stages/end"))).object();
        QCOMPARE(sent.value(QStringLiteral("stage")).toString(), QStringLiteral("pairing"));
        QCOMPARE(sent.value(QStringLiteral("attempt_step")).toString(),
                 QStringLiteral("pair_handshake"));
        QTRY_VERIFY_WITH_TIMEOUT(client.connectFailed(), 15000);
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
    }

    /// 08-62 (W-3 pin): a kept pairing result is dropped, and nothing starts, when the Cancel is
    /// confirmed, gets no clear answer, the customer signs out, the session ends, or a new Play
    /// begins.
    void aKeptPairingIsDroppedWhenTheCancelDoesNotLose()
    {
        for (int row = 0; row < 5; ++row) {
            freshCaseStorage();
            SeatHubClient client;
            client.setReconnectJitterProvider([]() { return 0.0; });
            isolateStore(client);
            beginStagedSession(client);
            QVERIFY2(!QTest::currentTestFailed(), qPrintable(QString::number(row)));

            const int createsBefore = g_engineCreateCalls;
            auto engine = std::make_unique<FakeEngineSession>();
            FakeEngineSession* enginePtr = engine.get();
            g_engineCreateReason = EngineLaunchReason::Started;
            g_engineFactoryHook = [&client, enginePtr]() {
                client.session()->attachSession(enginePtr);
            };
            auto clearFactoryHook = qScopeGuard([]() {
                g_engineFactoryHook = {};
                g_engineCreateReason = EngineLaunchReason::CreateFailed;
            });
            auto detachEngine = qScopeGuard([&client, &engine]() {
                if (client.session()->upstreamSession() == engine.get()) {
                    client.session()->attachSession(nullptr);
                }
                engine.reset();
            });

            m_fake->answerCancel(409, playConflictBody(
                                          QStringLiteral("You already have a session running."),
                                          QStringLiteral("SH-4K2XQ1")));
            m_fake->holdNextCancelAnswer();
            PairingHandshakeResult classification;
            classification.attemptStep = QStringLiteral("pair_handshake");
            classification.stepClass = QStringLiteral("timeout");
            classification.attempts = 2;
            emit client.pairingSeam()->handshakeClassified(classification);
            seathub::g_showEndChoiceCalls = 0;
            client.cancelConnecting(nullptr);
            QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1,
                                      15000);
            QVERIFY(QMetaObject::invokeMethod(
                &client, "handleHostResolved", Q_ARG(QString, QStringLiteral("s-stages")),
                Q_ARG(PairedHostPtr, std::make_shared<PairedHost>())));
            QVERIFY(QMetaObject::invokeMethod(
                &client, "handlePairingCompleted", Q_ARG(QString, QStringLiteral("uuid-kept"))));
            QTest::qWait(120);
            QCOMPARE(g_engineCreateCalls, createsBefore);
            QCOMPARE(engine->runs.size(), 0);

            if (row == 0) {
                // Cancel confirmed (200): the kept result is dropped.
                m_fake->releaseHeldCancel(200);
                QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
            } else if (row == 1) {
                // Cancel with no clear answer (transport failure): the kept result is dropped.
                m_fake->releaseHeldCancel(0);
                QTRY_VERIFY_WITH_TIMEOUT(client.cancelUnconfirmed(), 15000);
            } else if (row == 2) {
                // Customer signs out: the kept result is dropped.
                client.signOut();
                m_fake->releaseHeldCancel(409);
                QTest::qWait(250);
            } else if (row == 3) {
                // WR-01: the session ends before the held 409 arrives, and no new Play begins: the
                // kept result is dropped and the late 409 opens no End question over Home.
                QVERIFY(QMetaObject::invokeMethod(&client, "handleSessionState",
                                                  Q_ARG(SessionInfo,
                                                        sessionIn(QStringLiteral("CANCELLED")))));
                QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
                m_fake->releaseHeldCancel(409);
                QTest::qWait(200);
            } else {
                // The attempt ends and a new Play begins: the kept result is dropped and the late
                // 409 for the old session changes nothing.
                QVERIFY(QMetaObject::invokeMethod(&client, "handleSessionState",
                                                  Q_ARG(SessionInfo,
                                                        sessionIn(QStringLiteral("CANCELLED")))));
                QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
                m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-after-kept\"}"));
                client.start();
                QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 15000);
                QTest::qWait(150);
                m_fake->releaseHeldCancel(409);
                QTest::qWait(200);
            }
            QTest::qWait(200);
            QVERIFY2(g_engineCreateCalls == createsBefore,
                     qPrintable(QStringLiteral("row %1 built an engine").arg(row)));
            QCOMPARE(engine->runs.size(), 0);
            QCOMPARE(seathub::g_showEndChoiceCalls, 0);
            QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        }
    }

    /// 08-62 (WR-02): two Cancel presses while the first answer is unanswered. The second press's
    /// 409 starts the kept stream; the first press's late Unconfirmed answer changes nothing.
    void aSecondCancelAnswerDoesNotStopTheKeptStream()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        const int createsBefore = g_engineCreateCalls;
        auto engine = std::make_unique<FakeEngineSession>();
        FakeEngineSession* enginePtr = engine.get();
        g_engineCreateReason = EngineLaunchReason::Started;
        g_engineFactoryHook = [&client, enginePtr]() {
            client.session()->attachSession(enginePtr);
        };
        auto clearFactoryHook = qScopeGuard([]() {
            g_engineFactoryHook = {};
            g_engineCreateReason = EngineLaunchReason::CreateFailed;
        });
        auto detachEngine = qScopeGuard([&client, &engine, enginePtr]() {
            if (client.session()->upstreamSession() == enginePtr) {
                emit enginePtr->readyForDeletion();
                for (int i = 0; i < 1500 && client.session()->upstreamSession() != nullptr; ++i) {
                    QTest::qWait(10);
                }
            }
            if (client.session()->upstreamSession() == enginePtr) {
                client.session()->attachSession(nullptr);
            }
            engine.reset();
        });

        m_fake->answerCancel(409, playConflictBody(
                                      QStringLiteral("You already have a session running."),
                                      QStringLiteral("SH-4K2XQ1")));
        m_fake->holdNextCancelAnswer();
        PairingHandshakeResult classification;
        classification.attemptStep = QStringLiteral("pair_handshake");
        classification.stepClass = QStringLiteral("timeout");
        classification.attempts = 2;
        emit client.pairingSeam()->handshakeClassified(classification);
        seathub::g_showEndChoiceCalls = 0;
        seathub::g_showEndChoiceActive = false;
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1, 15000);
        QVERIFY(QMetaObject::invokeMethod(
            &client, "handleHostResolved", Q_ARG(QString, QStringLiteral("s-stages")),
            Q_ARG(PairedHostPtr, std::make_shared<PairedHost>())));
        QVERIFY(QMetaObject::invokeMethod(
            &client, "handlePairingCompleted", Q_ARG(QString, QStringLiteral("uuid-kept"))));
        QTest::qWait(120);
        QCOMPARE(g_engineCreateCalls, createsBefore);

        // Second press: its 409 answers first and applies the kept pairing.
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 2, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(g_engineCreateCalls, createsBefore + 1, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(enginePtr->runs.size(), 1, 15000);
        QCOMPARE(seathub::g_showEndChoiceCalls, 1);

        // The first press's late Unconfirmed answer arrives after the stream started: it must not
        // stop the stream, and the record stays retired.
        m_fake->releaseHeldCancel(0);
        QTest::qWait(300);
        QCOMPARE(enginePtr->interrupts.load(), 0);
        QCOMPARE(enginePtr->runs.size(), 1);
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
        QCOMPARE(seathub::g_showEndChoiceCalls, 1);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 2);
        const QString cancelRecord =
            QDir(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")))
                .filePath(QStringLiteral("cancel/6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e/s-stages.json"));
        QVERIFY2(!QFile::exists(cancelRecord),
                 "the first 409 still retires the outbox record on the early return");
        QVERIFY(!client.cancelUnconfirmed());

        emit engine->readyForDeletion();
        QTRY_VERIFY_WITH_TIMEOUT(client.session()->upstreamSession() == nullptr, 15000);
    }

    /// 08-62 (WR-02): a second Cancel press's late 409, after the End question was closed without
    /// an answer, does not open the question again or stop the kept stream.
    void aSecondCancel409AfterTheQuestionClosedDoesNotOpenItAgain()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        const int createsBefore = g_engineCreateCalls;
        auto engine = std::make_unique<FakeEngineSession>();
        FakeEngineSession* enginePtr = engine.get();
        g_engineCreateReason = EngineLaunchReason::Started;
        g_engineFactoryHook = [&client, enginePtr]() {
            client.session()->attachSession(enginePtr);
        };
        auto clearFactoryHook = qScopeGuard([]() {
            g_engineFactoryHook = {};
            g_engineCreateReason = EngineLaunchReason::CreateFailed;
        });
        auto detachEngine = qScopeGuard([&client, &engine, enginePtr]() {
            if (client.session()->upstreamSession() == enginePtr) {
                emit enginePtr->readyForDeletion();
                for (int i = 0; i < 1500 && client.session()->upstreamSession() != nullptr; ++i) {
                    QTest::qWait(10);
                }
            }
            if (client.session()->upstreamSession() == enginePtr) {
                client.session()->attachSession(nullptr);
            }
            engine.reset();
        });

        m_fake->answerCancel(409, playConflictBody(
                                      QStringLiteral("You already have a session running."),
                                      QStringLiteral("SH-4K2XQ1")));
        m_fake->holdNextCancelAnswer();
        PairingHandshakeResult classification;
        classification.attemptStep = QStringLiteral("pair_handshake");
        classification.stepClass = QStringLiteral("timeout");
        classification.attempts = 2;
        emit client.pairingSeam()->handshakeClassified(classification);
        seathub::g_showEndChoiceCalls = 0;
        seathub::g_showEndChoiceActive = false;
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1, 15000);
        QVERIFY(QMetaObject::invokeMethod(
            &client, "handleHostResolved", Q_ARG(QString, QStringLiteral("s-stages")),
            Q_ARG(PairedHostPtr, std::make_shared<PairedHost>())));
        QVERIFY(QMetaObject::invokeMethod(
            &client, "handlePairingCompleted", Q_ARG(QString, QStringLiteral("uuid-kept"))));
        QTest::qWait(120);

        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 2, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(g_engineCreateCalls, createsBefore + 1, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(enginePtr->runs.size(), 1, 15000);
        QCOMPARE(seathub::g_showEndChoiceCalls, 1);

        // The question was closed without an answer; the first press's late 409 must not reopen it.
        m_fake->releaseHeldCancel(409);
        QTest::qWait(300);
        QCOMPARE(seathub::g_showEndChoiceCalls, 1);
        QCOMPARE(enginePtr->confirmedActiveRequests.load(), 0);
        QCOMPARE(enginePtr->endChoiceRequests.load(), 0);
        QCOMPARE(enginePtr->interrupts.load(), 0);
        QCOMPARE(enginePtr->runs.size(), 1);
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);

        emit engine->readyForDeletion();
        QTRY_VERIFY_WITH_TIMEOUT(client.session()->upstreamSession() == nullptr, 15000);
    }

    /// 08-62 (WR-02 pin): a Confirmed second answer still behaves as today: it ends the attempt
    /// and stops the kept stream.
    void aSecondCancelConfirmedStillStopsTheKeptStream()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        const int createsBefore = g_engineCreateCalls;
        auto engine = std::make_unique<FakeEngineSession>();
        FakeEngineSession* enginePtr = engine.get();
        g_engineCreateReason = EngineLaunchReason::Started;
        g_engineFactoryHook = [&client, enginePtr]() {
            client.session()->attachSession(enginePtr);
        };
        auto clearFactoryHook = qScopeGuard([]() {
            g_engineFactoryHook = {};
            g_engineCreateReason = EngineLaunchReason::CreateFailed;
        });
        auto detachEngine = qScopeGuard([&client, &engine, enginePtr]() {
            if (client.session()->upstreamSession() == enginePtr) {
                emit enginePtr->readyForDeletion();
                for (int i = 0; i < 1500 && client.session()->upstreamSession() != nullptr; ++i) {
                    QTest::qWait(10);
                }
            }
            if (client.session()->upstreamSession() == enginePtr) {
                client.session()->attachSession(nullptr);
            }
            engine.reset();
        });

        m_fake->answerCancel(409, playConflictBody(
                                      QStringLiteral("You already have a session running."),
                                      QStringLiteral("SH-4K2XQ1")));
        m_fake->holdNextCancelAnswer();
        PairingHandshakeResult classification;
        classification.attemptStep = QStringLiteral("pair_handshake");
        classification.stepClass = QStringLiteral("timeout");
        classification.attempts = 2;
        emit client.pairingSeam()->handshakeClassified(classification);
        seathub::g_showEndChoiceCalls = 0;
        seathub::g_showEndChoiceActive = false;
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1, 15000);
        QVERIFY(QMetaObject::invokeMethod(
            &client, "handleHostResolved", Q_ARG(QString, QStringLiteral("s-stages")),
            Q_ARG(PairedHostPtr, std::make_shared<PairedHost>())));
        QVERIFY(QMetaObject::invokeMethod(
            &client, "handlePairingCompleted", Q_ARG(QString, QStringLiteral("uuid-kept"))));
        QTest::qWait(120);

        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 2, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(g_engineCreateCalls, createsBefore + 1, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(enginePtr->runs.size(), 1, 15000);
        QCOMPARE(seathub::g_showEndChoiceCalls, 1);

        m_fake->releaseHeldCancel(200);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(enginePtr->interrupts.load(), 1, 15000);
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));
        QCOMPARE(enginePtr->runs.size(), 1);
        QCOMPARE(seathub::g_showEndChoiceCalls, 1);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        const QString cancelRecord =
            QDir(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")))
                .filePath(QStringLiteral("cancel/6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e/s-stages.json"));
        QVERIFY(!QFile::exists(cancelRecord));

        emit engine->readyForDeletion();
        QTRY_VERIFY_WITH_TIMEOUT(client.session()->upstreamSession() == nullptr, 15000);
    }

    /// 08-62 (WR-03): when the End question cannot open, the kept pairing is still applied after
    /// the question was asked. The question is still asked first.
    void aKeptPairingStillAppliesWhenTheEndQuestionCannotOpen()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        const int createsBefore = g_engineCreateCalls;
        auto engine = std::make_unique<FakeEngineSession>();
        FakeEngineSession* enginePtr = engine.get();
        int callsAtCreate = -1;
        g_engineCreateReason = EngineLaunchReason::Started;
        g_engineFactoryHook = [&client, &callsAtCreate, enginePtr]() {
            callsAtCreate = seathub::g_showEndChoiceCalls;
            client.session()->attachSession(enginePtr);
        };
        auto clearFactoryHook = qScopeGuard([]() {
            g_engineFactoryHook = {};
            g_engineCreateReason = EngineLaunchReason::CreateFailed;
        });
        auto detachEngine = qScopeGuard([&client, &engine, enginePtr]() {
            if (client.session()->upstreamSession() == enginePtr) {
                emit enginePtr->readyForDeletion();
                for (int i = 0; i < 1500 && client.session()->upstreamSession() != nullptr; ++i) {
                    QTest::qWait(10);
                }
            }
            if (client.session()->upstreamSession() == enginePtr) {
                client.session()->attachSession(nullptr);
            }
            engine.reset();
        });
        seathub::g_showEndChoiceRefuse = true;
        auto resetRefuse = qScopeGuard([]() { seathub::g_showEndChoiceRefuse = false; });

        m_fake->answerCancel(409, playConflictBody(
                                      QStringLiteral("You already have a session running."),
                                      QStringLiteral("SH-4K2XQ1")));
        m_fake->holdNextCancelAnswer();
        PairingHandshakeResult classification;
        classification.attemptStep = QStringLiteral("pair_handshake");
        classification.stepClass = QStringLiteral("timeout");
        classification.attempts = 2;
        emit client.pairingSeam()->handshakeClassified(classification);
        seathub::g_showEndChoiceCalls = 0;
        seathub::g_showEndChoiceActive = false;
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 1, 15000);
        QVERIFY(QMetaObject::invokeMethod(
            &client, "handleHostResolved", Q_ARG(QString, QStringLiteral("s-stages")),
            Q_ARG(PairedHostPtr, std::make_shared<PairedHost>())));
        QVERIFY(QMetaObject::invokeMethod(
            &client, "handlePairingCompleted", Q_ARG(QString, QStringLiteral("uuid-kept"))));
        QTest::qWait(120);
        QCOMPARE(g_engineCreateCalls, createsBefore);

        m_fake->releaseHeldCancel(409);
        QTRY_COMPARE_WITH_TIMEOUT(seathub::g_showEndChoiceCalls, 1, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(g_engineCreateCalls, createsBefore + 1, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(enginePtr->runs.size(), 1, 15000);
        QCOMPARE(callsAtCreate, 1);
        QCOMPARE(client.attachedClientUuid(), QStringLiteral("uuid-kept"));
        QVERIFY2(client.pairingClassification().attemptStep.isEmpty(),
                 "the kept classification is consumed by its own attempt");
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        QCOMPARE(enginePtr->interrupts.load(), 0);

        emit engine->readyForDeletion();
        QTRY_VERIFY_WITH_TIMEOUT(client.session()->upstreamSession() == nullptr, 15000);
    }

    void connectingFromHoldIsSetOnlyByAnAnsweredResume()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        reachHome(client, 90);
        QCOMPARE(client.connectingFromHold(), false);

        ReturnHoldInfo hold;
        hold.holdId = QStringLiteral("h-1111");
        hold.kind = QStringLiteral("free");
        client.setReturnHoldForTests(hold);

        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        m_fake->answerResume(201, QByteArrayLiteral(
            "{\"id\":\"s-first\",\"state\":\"ALLOCATED\",\"minutes_billed\":0,"
            "\"reconnect_count\":0,\"requested_at\":\"2026-09-27T00:00:00Z\","
            "\"return_hold_id\":\"h-1111\"}"));
        client.resumeHold();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 10000);
        QCOMPARE(client.connectingFromHold(), true);

        // IN-03: a plain Play pressed while already connecting is refused, so the Resume origin
        // stays: Keep hold and End hold must not turn into Cancel because of a no-op press.
        client.start();
        QCOMPARE(client.connectingFromHold(), true);

        // Leaving connecting for Home clears it.
        m_fake->answerCancel(200);
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QCOMPARE(client.connectingFromHold(), false);
    }

    // DEF-02: an engine that ends while the attempt is still on Connecting must land Home, not
    // leave the customer on a Connecting screen whose engine is gone.
    void anEngineThatEndsWhileStillConnectingReturnsHome()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        reachHome(client, 90);

        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        m_fake->answerSession(QStringLiteral("s-engine"), QStringLiteral("COMPLETED"),
                            QStringLiteral("CUSTOMER_ENDED"));
        client.beginSession(QStringLiteral("s-engine"));
        QCOMPARE(client.appState(), QStringLiteral("connecting"));

        // The pairing answer starts the engine, recorded against this attempt.
        QVERIFY(QMetaObject::invokeMethod(&client, "handlePairingCompleted", Qt::DirectConnection,
                                          Q_ARG(QString, QStringLiteral("late-uuid"))));
        QCOMPARE(engine->runs.size(), 1);
        QCOMPARE(client.appState(), QStringLiteral("connecting"));

        QSignalSpy teardownDone(client.teardown(), &TeardownController::teardownCompleted);
        emit engine->readyForDeletion();
        // Wait without QTRY: the RED run must still reach the detach below, or the lifecycle holds
        // a destroyed engine when this test's client goes away.
        QElapsedTimer clock;
        clock.start();
        while (client.appState() != QStringLiteral("home") && clock.elapsed() < 15000) {
            QTest::qWait(10);
        }
        const QString landedOn = client.appState();
        client.session()->attachSession(nullptr);
        delete engine;

        QCOMPARE(landedOn, QStringLiteral("home"));
        QCOMPARE(client.connectingFromHold(), false);
        QTRY_COMPARE_WITH_TIMEOUT(teardownDone.count(), 1, 15000);
    }

    // A newer attempt is connecting while an older engine shuts down: the older teardown must not
    // pull the newer attempt off Connecting (the guard is the session id, not the state alone).
    void anOlderEngineEndingWhileANewerAttemptConnectsLeavesItAlone()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        reachHome(client, 90);

        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        client.beginSession(QStringLiteral("s-old"));
        QVERIFY(QMetaObject::invokeMethod(&client, "handlePairingCompleted", Qt::DirectConnection,
                                          Q_ARG(QString, QStringLiteral("old-uuid"))));
        QCOMPARE(engine->runs.size(), 1);

        client.beginSession(QStringLiteral("s-newer"));
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
        QCOMPARE(client.attachedSessionId(), QStringLiteral("s-newer"));

        // The older engine signals its own end while the newer attempt is connecting. Go through
        // the lifecycle, which clears its active state before the facade sees it.
        emit engine->readyForDeletion();
        QTest::qWait(30);
        const QString stateAfter = client.appState();
        const QString attachedAfter = client.attachedSessionId();
        client.session()->attachSession(nullptr);
        delete engine;

        QCOMPARE(stateAfter, QStringLiteral("connecting"));
        QCOMPARE(attachedAfter, QStringLiteral("s-newer"));
    }

    void aSecondPlayAfterAConnectingEndStarts()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        reachHome(client, 90);

        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        m_fake->answerSession(QStringLiteral("s-engine"), QStringLiteral("COMPLETED"),
                            QStringLiteral("CUSTOMER_ENDED"));
        client.beginSession(QStringLiteral("s-engine"));
        QVERIFY(QMetaObject::invokeMethod(&client, "handlePairingCompleted", Qt::DirectConnection,
                                          Q_ARG(QString, QStringLiteral("late-uuid"))));
        emit engine->readyForDeletion();
        QElapsedTimer clock;
        clock.start();
        while (client.appState() != QStringLiteral("home") && clock.elapsed() < 15000) {
            QTest::qWait(10);
        }
        const QString landedOn = client.appState();
        client.session()->attachSession(nullptr);
        delete engine;
        QCOMPARE(landedOn, QStringLiteral("home"));

        m_fake->answerPlay(201, QByteArrayLiteral(
            "{\"id\":\"s-second\",\"state\":\"ALLOCATED\",\"minutes_billed\":1,"
            "\"reconnect_count\":0,\"requested_at\":\"2026-09-27T00:00:00Z\"}"));
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 15000);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions")), 1);
    }

    void aResumeTransportRetryReusesThatPressesKey()
    {
        {
            QSettings settings;
            settings.remove(QStringLiteral("resumeClientUuid"));
            settings.sync();
        }
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        reachHome(client, 90);

        ReturnHoldInfo hold;
        hold.holdId = QStringLiteral("h-1111");
        hold.kind = QStringLiteral("free");
        client.setReturnHoldForTests(hold);

        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        m_fake->queueResume(0, QByteArray());
        m_fake->queueResume(201, QByteArrayLiteral(
            "{\"id\":\"s-retried\",\"state\":\"ALLOCATED\",\"minutes_billed\":0,"
            "\"reconnect_count\":0,\"requested_at\":\"2026-09-27T00:00:00Z\","
            "\"return_hold_id\":\"h-1111\"}"));

        client.resumeHold();
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/resume")), 1, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!client.failure().isEmpty(), 10000);

        client.resumeHold();
        QTRY_COMPARE_WITH_TIMEOUT(
            m_fake->countOfPathEndingWith(QStringLiteral("/resume")), 2, 10000);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 10000);

        m_fake->answerCancel(200, QByteArrayLiteral("{\"status\":true}"));
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 10000);

        m_fake->queueResume(409, QByteArrayLiteral(
            "{\"status_code\":409,\"status\":false,\"error\":\"You already have a session "
            "running.\",\"reference\":\"SH-9K2XQ1\",\"failure\":\"user_has_nonterminal_session\"}"));
        client.resumeHold();
        QTRY_COMPARE_WITH_TIMEOUT(
            m_fake->countOfPathEndingWith(QStringLiteral("/resume")), 3, 10000);

        const QList<QByteArray> keys = m_fake->resumeKeys();
        QCOMPARE(keys.size(), 3);
        QCOMPARE(keys.at(0), keys.at(1));
        QVERIFY2(keys.at(2) != keys.at(0), "a completed press never reuses its key");
        QSettings settings;
        QVERIFY2(!settings.contains(QStringLiteral("resumeClientUuid")),
                 "a per-press key is never written to QSettings (CR-01)");
    }

    void aResumeServerErrorReusesThatPressesKey()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        reachHome(client, 90);

        ReturnHoldInfo hold;
        hold.holdId = QStringLiteral("h-1111");
        hold.kind = QStringLiteral("free");
        client.setReturnHoldForTests(hold);

        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        m_fake->queueResume(500, QByteArrayLiteral("{\"status_code\":500}"));
        m_fake->queueResume(201, QByteArrayLiteral(
            "{\"id\":\"s-after-500\",\"state\":\"ALLOCATED\",\"minutes_billed\":0,"
            "\"reconnect_count\":0,\"requested_at\":\"2026-09-27T00:00:00Z\","
            "\"return_hold_id\":\"h-1111\"}"));

        client.resumeHold();
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/resume")), 1, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!client.failure().isEmpty(), 10000);

        client.resumeHold();
        QTRY_COMPARE_WITH_TIMEOUT(
            m_fake->countOfPathEndingWith(QStringLiteral("/resume")), 2, 10000);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 10000);

        m_fake->answerCancel(200, QByteArrayLiteral("{\"status\":true}"));
        client.cancelConnecting(nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 10000);

        m_fake->queueResume(409, QByteArrayLiteral(
            "{\"status_code\":409,\"status\":false,\"error\":\"You already have a session "
            "running.\",\"reference\":\"SH-9K2XQ1\",\"failure\":\"user_has_nonterminal_session\"}"));
        client.resumeHold();
        QTRY_COMPARE_WITH_TIMEOUT(
            m_fake->countOfPathEndingWith(QStringLiteral("/resume")), 3, 10000);

        const QList<QByteArray> keys = m_fake->resumeKeys();
        QCOMPARE(keys.size(), 3);
        QCOMPARE(keys.at(0), keys.at(1));
        QVERIFY2(keys.at(2) != keys.at(0), "a refusal proves the server answered; the next press is new");
    }

    void resumeRefusalsMapByFailure()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        reachHome(client, 90);

        ReturnHoldInfo hold;
        hold.holdId = QStringLiteral("h-1111");
        hold.kind = QStringLiteral("free");
        client.setReturnHoldForTests(hold);

        struct Case
        {
            const char* failure;
            const char* sentence;
            bool clearsHold;
        };
        const Case cases[] = {
            { "user_has_nonterminal_session", "You already have a session running.", false },
            { "previous_session_ending",
              "Your previous session is still ending. Try again in a moment.", false },
            { "idempotency_key_conflict",
              "This request has already been used for a different session.", false },
            // An unknown or missing `failure` is a refusal, never a busy wait (04-30 T8).
            { "something_else", "Something else went wrong. Try again.", false },
            { "hold_expired", "This hold has ended. No new session was started.", true },
        };

        int expected = 0;
        for (const Case& item : cases) {
            ++expected;
            m_fake->answerResume(
                409,
                QByteArrayLiteral("{\"status_code\":409,\"status\":false,\"error\":\"")
                    + QByteArray(item.sentence) + QByteArrayLiteral(
                          "\",\"reference\":\"SH-9K2XQ1\",\"failure\":\"")
                    + QByteArray(item.failure) + QByteArrayLiteral("\"}"));
            client.resumeHold();
            QTRY_COMPARE_WITH_TIMEOUT(
                m_fake->countOfPathEndingWith(QStringLiteral("/resume")), expected, 10000);
            QTRY_COMPARE_WITH_TIMEOUT(client.failure().value(QStringLiteral("error")).toString(),
                                      QString::fromUtf8(item.sentence), 10000);
            QCOMPARE(client.failure().value(QStringLiteral("reference")).toString(),
                     QStringLiteral("SH-9K2XQ1"));
            QCOMPARE(client.homeStatus(), QStringLiteral("refused"));
            QCOMPARE(client.hasReturnHold(), !item.clearsHold);
        }
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions")), 0);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
    }

    // --- 04-30 T3 (screens.md §24, C-SAMEPLAY for Resume): a Resume answered `hold_busy` waits on
    // Home and repeats with the same key ----------------------------------------------------------

    void aBusyResumeWaitsOnHomeAndRepeatsWithTheSameKey()
    {
        // Declared before the client so the `homeStatusChanged` lambda below captures locals that
        // outlive every signal (04-30 T8, review WR-01: capture order).
        QStringList statuses;
        // The wait is judged at the instant Home leaves `previous_ending`: the Resume has succeeded
        // there, and whatever the session's own pairing later reports is not this Resume's failure.
        QVariantMap failureWhenTheWaitEnded;
        QString lastStatus;
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        // No jitter, so the repeat lands on the schedule (V9: 1 s, then x1.6).
        client.setReconnectJitterProvider([]() { return 0.0; });
        ReturnHoldInfo hold;
        hold.holdId = QStringLiteral("h-1111");
        hold.kind = QStringLiteral("free");
        client.setReturnHoldForTests(hold);

        const QByteArray busy = QByteArrayLiteral(
            "{\"status_code\":409,\"status\":false,\"error\":\"Your PC is not ready yet. Try "
            "again or end the hold.\",\"reference\":\"SH-9K2XQ1\",\"failure\":\"hold_busy\"}");
        m_fake->queueResume(409, busy);
        m_fake->answerResume(201, QByteArrayLiteral(
            "{\"id\":\"s-resumed\",\"state\":\"ALLOCATED\",\"minutes_billed\":0,"
            "\"reconnect_count\":0,\"requested_at\":\"2026-09-27T00:00:00Z\","
            "\"return_hold_id\":\"h-1111\"}"));

        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        QObject::connect(&client, &SeatHubClient::homeStatusChanged, [&]() {
            const QString status = client.homeStatus();
            statuses.append(status);
            if (lastStatus == QStringLiteral("previous_ending")
                && status != QStringLiteral("previous_ending")) {
                failureWhenTheWaitEnded = client.failure();
            }
            lastStatus = status;
        });
        client.resumeHold();

        // The busy Resume stays and says what is happening: no failure, no refusal, still Home.
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("previous_ending"), 15000);
        QCOMPARE(client.appState(), QStringLiteral("home"));
        QVERIFY(client.failure().isEmpty());
        // A second press while it waits is the same press, not a new one.
        client.resumeHold();
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/resume")), 1);
        // Then the repeat lands and connects, on the same key.
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 15000);
        QCOMPARE(client.attachedSessionId(), QStringLiteral("s-resumed"));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/resume")), 2);
        const QList<QByteArray> keys = m_fake->resumeKeys();
        QCOMPARE(keys.size(), 2);
        QVERIFY(!keys.at(0).isEmpty());
        QCOMPARE(keys.at(1), keys.at(0));
        QVERIFY2(!statuses.contains(QStringLiteral("refused")), qPrintable(statuses.join(',')));
        QVERIFY2(failureWhenTheWaitEnded.isEmpty(),
                 qPrintable(QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(
                                                  failureWhenTheWaitEnded))
                                                  .toJson(QJsonDocument::Compact))));
        // And the successful repeat never leaves the busy sentence behind (nothing stale survives).
        QVERIFY2(!client.failure().value(QStringLiteral("error")).toString().contains(
                     QStringLiteral("not ready yet")),
                 qPrintable(client.failure().value(QStringLiteral("error")).toString()));
        // 04-30 T8 (review WR-01): with the session's own pairing answered (409, refused before
        // start) instead of the fake's transport default, the answered Resume leaves Home ready and
        // clean - and neither the wait nor the session behind it turned into a Play or an End.
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));
        QVERIFY(client.failure().isEmpty());
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions")), 0);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
    }

    void endHoldDuringABusyResumeStopsTheRepeat()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        client.setReconnectJitterProvider([]() { return 0.0; });
        ReturnHoldInfo hold;
        hold.holdId = QStringLiteral("h-1111");
        hold.kind = QStringLiteral("free");
        client.setReturnHoldForTests(hold);

        m_fake->answerResume(409, QByteArrayLiteral(
            "{\"status_code\":409,\"status\":false,\"error\":\"Your PC is not ready yet. Try "
            "again or end the hold.\",\"reference\":\"SH-9K2XQ1\",\"failure\":\"hold_busy\"}"));
        client.resumeHold();
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("previous_ending"), 15000);

        // End hold is the way out of the wait: the repeat is abandoned with it.
        m_fake->answerEndHold(204);
        client.endHold();
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ready"), 15000);
        const int sent = m_fake->countOfPathEndingWith(QStringLiteral("/resume"));
        QTest::qWait(3000);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/resume")), sent);
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));
    }

    void signOutDuringABusyResumeStopsTheRepeat()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        client.setReconnectJitterProvider([]() { return 0.0; });
        ReturnHoldInfo hold;
        hold.holdId = QStringLiteral("h-1111");
        hold.kind = QStringLiteral("free");
        client.setReturnHoldForTests(hold);

        m_fake->answerResume(409, QByteArrayLiteral(
            "{\"status_code\":409,\"status\":false,\"error\":\"Your PC is not ready yet. Try "
            "again or end the hold.\",\"reference\":\"SH-9K2XQ1\",\"failure\":\"hold_busy\"}"));
        client.resumeHold();
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("previous_ending"), 15000);

        const int sent = m_fake->countOfPathEndingWith(QStringLiteral("/resume"));
        client.signOut();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("signed_out"), 15000);
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));
        // The armed repeat finds nothing to repeat for.
        QTest::qWait(2500);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/resume")), sent);
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));
    }

    void aBusyResumeEndsWithTheHoldEndedSentenceWhenTheHoldRunsOut()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        client.setReconnectJitterProvider([]() { return 0.0; });
        ReturnHoldInfo hold;
        hold.holdId = QStringLiteral("h-1111");
        hold.kind = QStringLiteral("free");
        client.setReturnHoldForTests(hold);

        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        m_fake->queueResume(409, QByteArrayLiteral(
            "{\"status_code\":409,\"status\":false,\"error\":\"Your PC is not ready yet. Try "
            "again or end the hold.\",\"reference\":\"SH-9K2XQ1\",\"failure\":\"hold_busy\"}"));
        m_fake->answerResume(404, QByteArrayLiteral(
            "{\"status_code\":404,\"status\":false,\"error\":\"Not found.\","
            "\"reference\":\"SH-4K2XQ1\"}"));
        client.resumeHold();
        QTRY_COMPARE_WITH_TIMEOUT(
            client.failure().value(QStringLiteral("error")).toString(),
            QStringLiteral("This hold has ended. No new session was started."), 15000);
        QCOMPARE(client.hasReturnHold(), false);

        // The next press is a new hold, and it carries a new key.
        QTest::qWait(500);
        hold.holdId = QStringLiteral("h-2222");
        client.setReturnHoldForTests(hold);
        m_fake->answerResume(201, QByteArrayLiteral(
            "{\"id\":\"s-second\",\"state\":\"ALLOCATED\",\"minutes_billed\":0,"
            "\"reconnect_count\":0,\"requested_at\":\"2026-09-27T00:00:00Z\","
            "\"return_hold_id\":\"h-2222\"}"));
        client.resumeHold();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 15000);
        const QList<QByteArray> keys = m_fake->resumeKeys();
        QCOMPARE(keys.size(), 3);
        QCOMPARE(keys.at(1), keys.at(0));
        QVERIFY(keys.at(2).startsWith(QByteArrayLiteral("hold-resume:h-2222:")));
        QVERIFY(keys.at(2) != keys.at(0));
    }

    // --- 04-30 T8 (two-seat review): every Resume abandon/failure path ends on Home with a working
    // control, and the account store recovers a failed read --------------------------------

    /// Row 1 (subq BL-01 = neon CR-02): End hold while the FIRST Resume request is in flight must
    /// leave Home usable, not stranded on "Checking availability.".
    void endHoldDuringTheFirstResumeRequestLeavesHomeReady()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);

        ReturnHoldInfo hold;
        hold.holdId = QStringLiteral("h-1111");
        hold.kind = QStringLiteral("free");
        client.setReturnHoldForTests(hold);

        m_fake->answerResume(201, QByteArrayLiteral(
            "{\"id\":\"s-resumed\",\"state\":\"ALLOCATED\",\"minutes_billed\":0,"
            "\"reconnect_count\":0,\"requested_at\":\"2026-09-27T00:00:00Z\","
            "\"return_hold_id\":\"h-1111\"}"));
        m_fake->holdNextResumeAnswer();
        client.resumeHold();
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("checking"), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->hasHeldResume(), 15000);

        m_fake->answerEndHold(204);
        client.endHold();
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));
        QTRY_VERIFY_WITH_TIMEOUT(!client.hasReturnHold(), 15000);

        // The late 201 must not start a session the customer already ended.
        m_fake->releaseHeldResume();
        QTest::qWait(200);
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));
        QCOMPARE(client.appState(), QStringLiteral("home"));
        QVERIFY(client.attachedSessionId().isEmpty());
    }

    /// Rows 2-3 (subq WR-01 = neon CR-03): a hold that vanishes (or is replaced) while a Resume
    /// waits ends the wait - it never strands Home and never resumes a hold nobody pressed.
    void aBusyResumeLeavesTheWaitWhenTheHoldDisappears()
    {
        {
            SeatHubClient client;
            client.setReconnectJitterProvider([]() { return 0.0; });
            reachHome(client, 90);

            ReturnHoldInfo hold;
            hold.holdId = QStringLiteral("h-1111");
            hold.kind = QStringLiteral("free");
            client.setReturnHoldForTests(hold);

            m_fake->answerResume(409, QByteArrayLiteral(
                "{\"status_code\":409,\"status\":false,\"error\":\"Your PC is not ready yet. Try "
                "again or end the hold.\",\"reference\":\"SH-9K2XQ1\",\"failure\":\"hold_busy\"}"));
            client.resumeHold();
            QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("previous_ending"), 15000);

            AccountStateInfo state;
            state.balanceMinutes = 45;
            QVERIFY(QMetaObject::invokeMethod(&client, "handleAccountState", Qt::DirectConnection,
                                              Q_ARG(AccountStateInfo, state)));

            QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("refused"), 15000);
            QVERIFY(!client.hasReturnHold());
            QCOMPARE(client.failure().value(QStringLiteral("error")).toString(),
                     QStringLiteral("This hold has ended. No new session was started."));
            QTest::qWait(3000);
            QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/resume")), 1);
        }

        m_fake = nullptr;

        {
            SeatHubClient client;
            client.setReconnectJitterProvider([]() { return 0.0; });
            reachHome(client, 90);

            ReturnHoldInfo hold;
            hold.holdId = QStringLiteral("h-1111");
            hold.kind = QStringLiteral("free");
            client.setReturnHoldForTests(hold);

            m_fake->answerResume(409, QByteArrayLiteral(
                "{\"status_code\":409,\"status\":false,\"error\":\"Your PC is not ready yet. Try "
                "again or end the hold.\",\"reference\":\"SH-9K2XQ1\",\"failure\":\"hold_busy\"}"));
            m_fake->holdNextResumeAnswer();
            client.resumeHold();
            QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("checking"), 15000);
            QTRY_VERIFY_WITH_TIMEOUT(m_fake->hasHeldResume(), 15000);

            // The hold disappears while the first request is still in flight.
            AccountStateInfo state;
            state.balanceMinutes = 45;
            QVERIFY(QMetaObject::invokeMethod(&client, "handleAccountState", Qt::DirectConnection,
                                              Q_ARG(AccountStateInfo, state)));

            QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("refused"), 15000);
            QCOMPARE(client.failure().value(QStringLiteral("error")).toString(),
                     QStringLiteral("This hold has ended. No new session was started."));

            // A late `hold_busy` after that must not re-enter the wait.
            m_fake->releaseHeldResume();
            QTest::qWait(200);
            QCOMPARE(client.homeStatus(), QStringLiteral("refused"));
            QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/resume")), 1);
        }
    }

    void aHoldReplacedDuringTheBusyResumeEndsTheWaitWithoutResumingIt()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);

        ReturnHoldInfo hold;
        hold.holdId = QStringLiteral("h-1111");
        hold.kind = QStringLiteral("free");
        client.setReturnHoldForTests(hold);

        m_fake->answerResume(409, QByteArrayLiteral(
            "{\"status_code\":409,\"status\":false,\"error\":\"Your PC is not ready yet. Try "
            "again or end the hold.\",\"reference\":\"SH-9K2XQ1\",\"failure\":\"hold_busy\"}"));
        client.resumeHold();
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("previous_ending"), 15000);

        AccountStateInfo state;
        state.balanceMinutes = 45;
        state.returnHold.holdId = QStringLiteral("h-2222");
        state.returnHold.kind = QStringLiteral("free");
        state.returnHold.expiresAt = QStringLiteral("2026-12-07T23:00:00Z");
        QVERIFY(QMetaObject::invokeMethod(&client, "handleAccountState", Qt::DirectConnection,
                                          Q_ARG(AccountStateInfo, state)));

        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ready"), 15000);
        QVERIFY(client.hasReturnHold());
        QTest::qWait(3000);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/resume")), 1);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/holds/h-2222/resume")), 0);
    }

    /// Row 4 (neon CR-04): a repeat that fails leaves Home ready, so `Try again` starts a Play
    /// instead of landing on a permanently disabled Home.
    void aBusyResumeWhoseRepeatFailsLeavesTryAgainWorking()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);

        ReturnHoldInfo hold;
        hold.holdId = QStringLiteral("h-1111");
        hold.kind = QStringLiteral("free");
        client.setReturnHoldForTests(hold);

        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-retry-play\"}"));
        m_fake->queueResume(409, QByteArrayLiteral(
            "{\"status_code\":409,\"status\":false,\"error\":\"Your PC is not ready yet. Try "
            "again or end the hold.\",\"reference\":\"SH-9K2XQ1\",\"failure\":\"hold_busy\"}"));
        m_fake->answerResume(0, QByteArray());

        client.resumeHold();
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("previous_ending"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("error"), 15000);
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));

        client.retry();
        QTRY_COMPARE_WITH_TIMEOUT(
            m_fake->requestPaths().count(QStringLiteral("/api/sessions")), 1, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 15000);
        QCOMPARE(client.attachedSessionId(), QStringLiteral("s-retry-play"));
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));
    }

    /// Row 8 (neon WR-02): a Play pressed while a Resume request is in flight abandons that Resume;
    /// its late 201 must never attach over the Play's session.
    void aPlayPressDuringALiveResumeAbandonsIt()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);

        ReturnHoldInfo hold;
        hold.holdId = QStringLiteral("h-1111");
        hold.kind = QStringLiteral("free");
        client.setReturnHoldForTests(hold);

        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-play\"}"));
        m_fake->answerResume(201, QByteArrayLiteral(
            "{\"id\":\"s-resumed\",\"state\":\"ALLOCATED\",\"minutes_billed\":0,"
            "\"reconnect_count\":0,\"requested_at\":\"2026-09-27T00:00:00Z\","
            "\"return_hold_id\":\"h-1111\"}"));
        m_fake->holdNextResumeAnswer();

        client.resumeHold();
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("checking"), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->hasHeldResume(), 15000);

        client.retry();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.attachedSessionId(), QStringLiteral("s-play"), 15000);

        m_fake->releaseHeldResume();
        QTest::qWait(200);
        QCOMPARE(client.attachedSessionId(), QStringLiteral("s-play"));
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
        QVERIFY(!client.connectingFromHold());
    }

    /// Row 9 (neon WR-03, fallback writer): on a paused stream the 10 s fallback read is the first
    /// successful answer, so it must also re-read a failed empty account and restore `End hold`.
    void aFallbackReadAfterAFailedStartReReadsTheAccountAndRestoresEndHold()
    {
        SeatHubClient client;
        QString tokenPath;
        QVERIFY(storeACredential(client, &tokenPath));
        client.controlPlane()->setBaseUrl(QStringLiteral("https://control.invalid"));
        armControlPlane(client);
        client.setAccountFallbackMs(50);
        m_fake->queueMe(0, QByteArray());
        m_fake->queueMe(0, QByteArray());
        m_fake->answerMe(200, accountBody());
        m_fake->answerWallet(0, QByteArray());

        client.restoreSession();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.accountStatus(), QStringLiteral("error"), 15000);
        QCOMPARE(client.homeStatus(), QStringLiteral("offline"));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/me")), 2);

        m_fake->answerAccountState(200, QByteArrayLiteral(
                                            "{\"topic\":\"account:acc-1\","
                                            "\"at\":\"2026-09-27T00:00:00Z\","
                                            "\"account\":{\"wallet\":{\"balance_minutes\":35},"
                                            "\"live_session_id\":\"\",\"open_topup_notice\":null,"
                                            "\"signup_stage\":\"complete\","
                                            "\"return_hold\":{\"hold_id\":\"h-fallback\","
                                            "\"kind\":\"free\","
                                            "\"expires_at\":\"2026-12-07T23:00:00Z\","
                                            "\"paused\":false}}}"));
        emit client.sse()->pausedChanged(true);

        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/api/me")), 3,
                                  15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.accountStatus(), QStringLiteral("ready"), 15000);
        QVERIFY(client.hasReturnHold());
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));
        QVERIFY(!client.account().isEmpty());

        // At most one re-read: the fallback keeps ticking, the account is filled.
        QTest::qWait(150);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/me")), 3);
        emit client.sse()->pausedChanged(false);
    }

    /// Row 9 (neon WR-03, `Try now`): the customer's own recovery re-reads a failed empty account.
    void tryNowAfterAFailedStartReReadsTheAccount()
    {
        SeatHubClient client;
        QString tokenPath;
        QVERIFY(storeACredential(client, &tokenPath));
        client.controlPlane()->setBaseUrl(QStringLiteral("https://control.invalid"));
        armControlPlane(client);
        m_fake->queueMe(0, QByteArray());
        m_fake->queueMe(0, QByteArray());
        m_fake->answerMe(200, accountBody());
        m_fake->answerWallet(0, QByteArray());

        client.restoreSession();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.accountStatus(), QStringLiteral("error"), 15000);
        QCOMPARE(client.homeStatus(), QStringLiteral("offline"));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/me")), 2);

        m_fake->answerWallet(200, walletBody(45));
        client.retryNow();
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/api/me")), 3,
                                  15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.accountStatus(), QStringLiteral("ready"), 15000);
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));
        QVERIFY(!client.account().isEmpty());

        client.retryNow();
        QTest::qWait(100);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/me")), 3);
    }

    /// Row 11 (subq IN-02 = neon IN-01): a sign-in whose account read is refused (401) signs out,
    /// exactly as a refused profile read does - it never shows a signed-in error.
    void aSignInWhoseAccountReadIsRefusedLandsOnSignIn()
    {
        SeatHubClient client;
        isolateStore(client);
        client.controlPlane()->setBaseUrl(QStringLiteral("https://control.invalid"));
        armControlPlane(client);
        m_fake->answerLogin(200, QByteArrayLiteral("{\"access_token\":\"sb_at_from_login\"}"));
        m_fake->answerMe(401, refusedBody());
        m_fake->answerWallet(200, walletBody(45));

        client.signInWithPassword(QStringLiteral("lina@example.com"),
                                  QStringLiteral("correct horse battery"));

        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("signed_out"), 15000);
        QVERIFY(!client.signedIn());
        QVERIFY(client.credentialStore()->retrieveToken(TokenStore::accessTokenName()).isEmpty());
    }

    void cancelUnconfirmedClearsOnNewPlay()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        isolateStore(client);
        beginStagedSession(client);
        m_fake->answerCancel(0);
        QSignalSpy cleared(&client, &SeatHubClient::cancelUnconfirmedChanged);

        client.cancelConnecting(nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(client.cancelUnconfirmed(), 10000);
        const int before = cleared.size();

        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        client.beginSession(QStringLiteral("s-next"));
        QTRY_COMPARE_WITH_TIMEOUT(client.cancelUnconfirmed(), false, 10000);
        QVERIFY2(cleared.size() > before, "clearing the unconfirmed Cancel emits its signal");
    }

    void endHoldBusyShowsTheServerSentence()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);

        ReturnHoldInfo hold;
        hold.holdId = QStringLiteral("h-1111");
        hold.kind = QStringLiteral("free");
        client.setReturnHoldForTests(hold);

        m_fake->answerEndHold(409, QByteArrayLiteral(
            "{\"status_code\":409,\"status\":false,\"error\":\"Your PC is not ready yet. Try "
            "again or end the hold.\",\"reference\":\"SH-9K2XQ1\",\"failure\":\"hold_busy\"}"));
        client.endHold();

        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("refused"), 10000);
        QCOMPARE(client.failure().value(QStringLiteral("error")).toString(),
                 QStringLiteral("Your PC is not ready yet. Try again or end the hold."));
        QCOMPARE(client.failure().value(QStringLiteral("reference")).toString(),
                 QStringLiteral("SH-9K2XQ1"));
        QVERIFY2(client.hasReturnHold(), "a busy End hold keeps the card");
    }

    void resumeHoldNotFoundShowsTheHoldEndedSentence()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);
        ReturnHoldInfo hold;
        hold.holdId = QStringLiteral("h-3333");
        hold.kind = QStringLiteral("free");
        client.setReturnHoldForTests(hold);

        m_fake->answerResume(404, QByteArrayLiteral(
            "{\"status_code\":404,\"status\":false,\"error\":\"We couldn't find that "
            "hold.\",\"reference\":\"SH-5B8N1C\"}"));
        client.resumeHold();

        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("refused"), 10000);
        QVERIFY2(!client.hasReturnHold(), "a missing hold clears the card");
        QCOMPARE(client.failure().value(QStringLiteral("error")).toString(),
                 QStringLiteral("This hold has ended. No new session was started."));
        QCOMPARE(client.failure().value(QStringLiteral("reference")).toString(),
                 QStringLiteral("SH-5B8N1C"));
    }

    void resumeHoldExpiredShowsTheHoldEndedSentence()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);
        ReturnHoldInfo hold;
        hold.holdId = QStringLiteral("h-4444");
        hold.kind = QStringLiteral("free");
        client.setReturnHoldForTests(hold);

        m_fake->answerResume(409, QByteArrayLiteral(
            "{\"status_code\":409,\"status\":false,\"error\":\"This hold has ended. No new "
            "session was started.\",\"reference\":\"SH-2D6F9G\",\"failure\":\"hold_expired\"}"));
        client.resumeHold();

        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("refused"), 10000);
        QVERIFY(!client.hasReturnHold());
        QCOMPARE(client.failure().value(QStringLiteral("error")).toString(),
                 QStringLiteral("This hold has ended. No new session was started."));
        QCOMPARE(client.failure().value(QStringLiteral("reference")).toString(),
                 QStringLiteral("SH-2D6F9G"));
    }

    void resumeBelowFloorShowsTheServerSentence()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);
        ReturnHoldInfo hold;
        hold.holdId = QStringLiteral("h-5555");
        hold.kind = QStringLiteral("free");
        client.setReturnHoldForTests(hold);

        m_fake->answerResume(402, QByteArrayLiteral(
            "{\"status_code\":402,\"status\":false,\"error\":\"You need at least 1 minute in "
            "your wallet to resume this PC.\",\"reference\":\"SH-1A3E7H\"}"));
        client.resumeHold();

        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("refused"), 10000);
        QVERIFY2(client.hasReturnHold(), "the one-minute refusal keeps the hold");
        QCOMPARE(client.failure().value(QStringLiteral("error")).toString(),
                 QStringLiteral("You need at least 1 minute in your wallet to resume this PC."));
        QCOMPARE(client.failure().value(QStringLiteral("reference")).toString(),
                 QStringLiteral("SH-1A3E7H"));
    }

    void aRestoredEndBlocksPlayAndFollowsTheOutboxAnswers()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);

        // A record a crashed run left behind, standing in for the restart (written after sign-in so
        // the server can withhold its answer).
        const QString outboxDir = QDir(m_dir->path()).filePath(QStringLiteral("end-outbox"));
        const QString outboxFile = QDir(outboxDir).filePath(QStringLiteral("s-live.json"));
        QVERIFY(QDir().mkpath(outboxDir));
        {
            QFile file(outboxFile);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write(QJsonDocument(QJsonObject{
                { QStringLiteral("account_id"),
                  QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e") },
                { QStringLiteral("session_id"), QStringLiteral("s-live") },
                { QStringLiteral("failed"), false },
            }).toJson(QJsonDocument::Compact));
        }

        // The server withholds its answer; a network return starts the send at once, not after the
        // backoff the cadence would otherwise have reached.
        m_fake->answerEnd(0);
        QMetaObject::invokeMethod(&client, "onNetworkBack");
        QTRY_VERIFY_WITH_TIMEOUT(client.hasSavedEnd(), 10000);
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ending"), 10000);

        // Play while the End is unconfirmed asks the server for nothing.
        const int playsBefore = m_fake->countOfPathEndingWith(QStringLiteral("/api/sessions"));
        client.start();
        QTest::qWait(200);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/sessions")), playsBefore);
        QCOMPARE(client.homeStatus(), QStringLiteral("ending"));

        // 401 is not a confirmation: the record stays and Home stays ending.
        m_fake->answerEnd(401);
        QTest::qWait(1500);
        QVERIFY(client.hasSavedEnd());
        QCOMPARE(client.homeStatus(), QStringLiteral("ending"));

        // The POST 404 is not proof by itself: the authenticated GET for s-live confirms the
        // termination, then the record is done and Home is ready.
        m_fake->answerSession(QStringLiteral("s-live"), QStringLiteral("CANCELLED"));
        m_fake->answerEnd(404);
        const int endsBefore =
            m_fake->countOfPathEndingWith(QStringLiteral("/end"));
        QMetaObject::invokeMethod(&client, "onNetworkBack");
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->countOfPathEndingWith(QStringLiteral("/end")) > endsBefore, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!client.hasSavedEnd(), 15000);
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));
    }

    void anOwnedReadMustMatchTheSessionAndBeTerminalOrCanonical404()
    {
        // E-01 / Slice 3, all eight rows: a POST 404 is reconciled only by an authenticated GET for
        // the same session that is a valid 200 ENDING/terminal, or a canonical authenticated 404.
        // Every other answer leaves the exact intent on disk and Home ending. Each row runs a fresh
        // facade, holds the read open, checks intent/Home/Play while it is in flight, then releases
        // it. A fresh facade per row also keeps one row's retry timer out of the next row's waking.
        struct Row
        {
            const char* name;
            int status;
            const char* state;      // 200 session state, or nullptr for a raw body
            const char* rawBody;    // used when state is nullptr
            bool retired;
        };
        const QByteArray account =
            QByteArrayLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e");
        const QByteArray canonical = QByteArrayLiteral(
            "{\"status\":false,\"status_code\":404,\"error\":\"No such session\","
            "\"reference\":\"SH-2K2XQ1\"}");
        const QByteArray canonicalBadRef = QByteArrayLiteral(
            "{\"status\":false,\"status_code\":404,\"error\":\"No such session\","
            "\"reference\":\"sh-2k2xq1\"}");
        const QList<Row> rows = {
            { "wrong-id terminal", 200, nullptr,
              "{\"id\":\"session\",\"state\":\"COMPLETED\",\"quality_profile\":\"1080p60\","
              "\"minutes_billed\":7,\"reconnect_count\":0,"
              "\"requested_at\":\"2026-09-19T00:00:00Z\"}", false },
            { "bare 404", 404, nullptr, "{}", false },
            { "canonical 404 with a bad reference", 404, nullptr, canonicalBadRef.constData(), false },
            { "same-id READY", 200, "READY", nullptr, false },
            { "same-id ACTIVE", 200, "ACTIVE", nullptr, false },
            { "non-200 success", 204, nullptr, "{}", false },
            { "same-id ENDING", 200, "ENDING", nullptr, true },
            { "same-id terminal", 200, "COMPLETED", nullptr, true },
            { "canonical authenticated 404", 404, nullptr, canonical.constData(), true },
        };

        for (const Row& row : rows) {
            const QString rowName = QString::fromLatin1(row.name);
            freshCaseStorage();
            SeatHubClient client;
            client.setReconnectJitterProvider([]() { return 0.0; });
            reachHome(client, 90);
            QVERIFY2(!QTest::currentTestFailed(), qPrintable(rowName));

            const QString outboxDir = QDir(m_dir->path()).filePath(QStringLiteral("end-outbox"));
            QVERIFY2(QDir().mkpath(outboxDir), qPrintable(rowName));
            const QString recordPath =
                QDir(outboxDir).filePath(QStringLiteral("s-live.protected"));
            QFile::remove(recordPath);
            {
                QJsonObject object;
                object.insert(QStringLiteral("account_id"), QString::fromLatin1(account));
                object.insert(QStringLiteral("session_id"), QStringLiteral("s-live"));
                object.insert(QStringLiteral("failed"), false);
                QFile file(recordPath);
                QVERIFY2(file.open(QIODevice::WriteOnly | QIODevice::Truncate), qPrintable(rowName));
                file.write(QJsonDocument(object).toJson(QJsonDocument::Compact));
            }

            if (row.state) {
                m_fake->answerSession(QStringLiteral("s-live"), QString::fromLatin1(row.state));
            }
            else {
                m_fake->answerSessionBody(QByteArray(row.rawBody));
            }
            m_fake->answerSessionReadStatus(row.status);
            m_fake->holdNextSessionGet();
            m_fake->answerEnd(404);

            const QString endPath = QStringLiteral("/api/sessions/s-live/end-before-stream");
            const int endsBefore = m_fake->countOfPathEndingWith(endPath);
            QMetaObject::invokeMethod(&client, "onNetworkBack");
            QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(endPath), endsBefore + 1, 10000);
            QTRY_COMPARE_WITH_TIMEOUT(m_fake->heldSessionGetCount(), 1, 10000);
            QCOMPARE(m_fake->heldSessionGetPath(0), QStringLiteral("/api/sessions/s-live"));
            QCOMPARE(m_fake->heldSessionGetStatus(0), row.status);
            QVERIFY2(!m_fake->authorizationFor(QStringLiteral("/api/sessions/s-live")).isEmpty(),
                     qPrintable(rowName + QStringLiteral(": the owned read carries the bearer")));
            if (!row.state) {
                QCOMPARE(m_fake->heldSessionGetBody(0), QByteArray(row.rawBody));
            }

            // Before the read resolves: the exact intent is still saved, Home is ending and Play
            // has sent nothing. A row that resolves retires only after its proof arrives.
            QVERIFY2(client.hasSavedEnd(), qPrintable(rowName));
            QCOMPARE(client.homeStatus(), QStringLiteral("ending"));
            QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/sessions")), 0);

            m_fake->releaseHeldSessionGetAt(0);
            if (row.retired) {
                QTRY_VERIFY_WITH_TIMEOUT(!client.hasSavedEnd(), 10000);
                QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ready"), 10000);
                QVERIFY2(!QFile::exists(recordPath), qPrintable(rowName));
                QCOMPARE(m_fake->countOfPathEndingWith(endPath), endsBefore + 1);
            }
            else {
                // The read was processed and kept the intent: the paced retry posts the same exact
                // record again (one more POST, same route), so the row cannot pass by never
                // reaching its callback.
                QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(endPath), endsBefore + 2,
                                          10000);
                QVERIFY2(client.hasSavedEnd(), qPrintable(rowName));
                QCOMPARE(client.homeStatus(), QStringLiteral("ending"));
                QVERIFY2(QFile::exists(recordPath), qPrintable(rowName));
            }
        }
    }

    /// Slice 3 / Task 2 Action: the 404 reconcile GET is part of the drain's in-flight lifetime.
    /// While it is held open a wake must not post the same record again; its terminal proof retires
    /// exactly that intent and recovers Home.
    void aHeldOwnedReadKeepsTheEndInFlightAndAWakeAddsNoPost()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        const QString outboxDir = QDir(m_dir->path()).filePath(QStringLiteral("end-outbox"));
        QVERIFY(QDir().mkpath(outboxDir));
        const QString recordPath = QDir(outboxDir).filePath(QStringLiteral("s-live.protected"));
        {
            QJsonObject object;
            object.insert(QStringLiteral("account_id"),
                          QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e"));
            object.insert(QStringLiteral("session_id"), QStringLiteral("s-live"));
            object.insert(QStringLiteral("failed"), false);
            QFile file(recordPath);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write(QJsonDocument(object).toJson(QJsonDocument::Compact));
        }
        const QByteArray savedBytes = [recordPath]() {
            QFile file(recordPath);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        }();
        QVERIFY(!savedBytes.isEmpty());

        const QString endPath = QStringLiteral("/api/sessions/s-live/end-before-stream");
        const int endsBefore = m_fake->countOfPathEndingWith(endPath);
        m_fake->answerSession(QStringLiteral("s-live"), QStringLiteral("ENDING"));
        m_fake->holdNextSessionGet();
        m_fake->answerEnd(404);
        QMetaObject::invokeMethod(&client, "onNetworkBack");
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(endPath), endsBefore + 1, 10000);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->heldSessionGetCount(), 1, 10000);
        QCOMPARE(m_fake->heldSessionGetPath(0), QStringLiteral("/api/sessions/s-live"));
        QVERIFY(!m_fake->authorizationFor(QStringLiteral("/api/sessions/s-live")).isEmpty());
        QVERIFY(client.hasSavedEnd());
        QCOMPARE(client.homeStatus(), QStringLiteral("ending"));

        // A wake while the read is in flight must not send the same End again. The fixed wait is
        // the absence proof: past the 1 s retry pace, a wrongly admitted drain would have posted.
        m_fake->answerEnd(200);
        QMetaObject::invokeMethod(&client, "onNetworkBack");
        QTest::qWait(1200);
        QCOMPARE(m_fake->countOfPathEndingWith(endPath), endsBefore + 1);
        QVERIFY(QFile::exists(recordPath));

        m_fake->releaseHeldSessionGetAt(0);
        QTRY_VERIFY_WITH_TIMEOUT(!client.hasSavedEnd(), 10000);
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ready"), 10000);
        QCOMPARE(m_fake->countOfPathEndingWith(endPath), endsBefore + 1);
        QVERIFY(!QFile::exists(recordPath));
    }

    /// Slice 3 / Task 2 (the matrix's newer-generation row): a held owned read that belongs to an
    /// older record must neither retire nor suppress a newer record written at the same path while
    /// the read was in flight. The replacement stays eligible, is sent once, and its own answer
    /// retires it.
    void aHeldOwnedReadCannotRetireOrSuppressANewerSameRouteRecord()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        const QString outboxDir = QDir(m_dir->path()).filePath(QStringLiteral("end-outbox"));
        QVERIFY(QDir().mkpath(outboxDir));
        const QString recordPath = QDir(outboxDir).filePath(QStringLiteral("s-live.protected"));
        const auto writeRecord = [recordPath](const QJsonObject& report) {
            QJsonObject object;
            object.insert(QStringLiteral("account_id"),
                          QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e"));
            object.insert(QStringLiteral("session_id"), QStringLiteral("s-live"));
            object.insert(QStringLiteral("failed"), false);
            object.insert(QStringLiteral("report"), report);
            QFile file(recordPath);
            if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                return false;
            }
            file.write(QJsonDocument(object).toJson(QJsonDocument::Compact));
            return true;
        };
        const auto readBytes = [recordPath]() {
            QFile file(recordPath);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        QVERIFY(writeRecord(QJsonObject()));
        const QByteArray oldBytes = readBytes();

        const QString endPath = QStringLiteral("/api/sessions/s-live/end-before-stream");
        m_fake->holdNextSessionGet();
        m_fake->answerSessionReadStatus(404);
        m_fake->answerSessionBody(
            QByteArrayLiteral("{\"status\":false,\"status_code\":404,\"error\":\"No such session\","
                              "\"reference\":\"SH-2K2XQ1\"}"));
        m_fake->answerEnd(404);
        const int endsBefore = m_fake->countOfPathEndingWith(endPath);
        QMetaObject::invokeMethod(&client, "onNetworkBack");
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(endPath), endsBefore + 1, 10000);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->heldSessionGetCount(), 1, 10000);

        // A newer generation owns the path now, with different bytes, while the read is held.
        QJsonObject newerReport;
        newerReport.insert(QStringLiteral("hold"), true);
        QVERIFY(writeRecord(newerReport));
        const QByteArray newerBytes = readBytes();
        QVERIFY(newerBytes != oldBytes);

        m_fake->releaseHeldSessionGetAt(0);  // the old intent's own canonical-404 proof
        QTest::qWait(300);
        // The stale proof may not remove the replacement, nor reveal Home, nor post anything.
        QCOMPARE(readBytes(), newerBytes);
        QVERIFY(client.hasSavedEnd());
        QCOMPARE(client.homeStatus(), QStringLiteral("ending"));
        QCOMPARE(m_fake->countOfPathEndingWith(endPath), endsBefore + 1);

        // The replacement is still its own eligible intent: one more wake sends it once.
        m_fake->answerEnd(200);
        QMetaObject::invokeMethod(&client, "onNetworkBack");
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(endPath), endsBefore + 2, 15000);
        QCOMPARE(QByteArray(m_fake->bodyFor(endPath)), QByteArray("{\"hold\":true}"));
        QTRY_VERIFY_WITH_TIMEOUT(!client.hasSavedEnd(), 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(recordPath), 10000);
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ready"), 10000);
    }

    void anEndIsOnDiskBeforeTheFirstEndRequestIsSent()
    {
        // V-OUTBOX: the durable record exists on disk before the first End POST leaves the machine.
        // Play ends a never-streamed session before allocating, and that caller writes the record
        // first too - the probe reads the disk as the request arrives, before any answer.
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        // Keep pairing from resolving, and let the pre-stream teardown time out, so the session stays
        // attached on Home: the Play below is the caller that must end it before it allocates.
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("ACTIVE"));
        client.teardown()->setVerifyIntervalMs(1);
        client.teardown()->setTeardownGraceMs(1);
        client.beginSession(QStringLiteral("s-stages"));
        emit engine->displayLaunchError(QStringLiteral("boom"));
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("error"), 15000);
        client.dismissError();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.attachedSessionId(), QStringLiteral("s-stages"), 15000);

        const QString outboxFile =
            QDir(m_dir->path()).filePath(QStringLiteral("end-outbox/s-stages.protected"));
        m_fake->setEndProbe([outboxFile]() { return QFile::exists(outboxFile); });
        m_fake->answerEnd(0);  // the server never answers; the probe is what this test reads

        const int endsBefore =
            m_fake->countOfPathEndingWith(QStringLiteral("/end-before-stream"));
        client.start();
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->countOfPathEndingWith(QStringLiteral("/end-before-stream")) > endsBefore, 15000);
        QVERIFY(m_fake->endOutboxExistedAtFirstEnd());
        QVERIFY(QFile::exists(outboxFile));
        QVERIFY(client.hasSavedEnd());
        // Nothing was allocated while the End is unconfirmed.
        QCOMPARE(client.homeStatus(), QStringLiteral("ending"));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/sessions")), 0);

        // Pin (post-code, Task 3): the durable wrapper's own report, serialized through the
        // Protected builder, is exactly the body the POST carried; the saved bytes do not change
        // while the reply is unresolved, and no Legacy record appears beside it.
        EndOutbox reader(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")));
        const QList<EndOutbox::Entry> savedEntries =
            reader.entriesForAccount(QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e"));
        QCOMPARE(savedEntries.size(), 1);
        const EndOutbox::Entry savedEntry = savedEntries.first();
        QCOMPARE(savedEntry.sessionId, QStringLiteral("s-stages"));
        QCOMPARE(savedEntry.failed, false);
        // This free pre-Play End has no optional report field; the nonempty disk-versus-wire
        // equality is the Legacy replay pin (`aSavedPreStreamFailureIsReplayedBeforePlayExactly
        // AsSaved`), which carries the port-test object. Here the builder's body and the wire must
        // describe the same object, with the transport's `{}` spelling of an empty body allowed.
        const QByteArray expectedWire =
            ControlPlaneClient::buildProtectedEndRequest(savedEntry.failed, savedEntry.report);
        const QJsonObject expectedObject =
            expectedWire.isEmpty() ? QJsonObject() : QJsonDocument::fromJson(expectedWire).object();
        const QList<QByteArray> wireBodies =
            m_fake->bodiesFor(QStringLiteral("/end-before-stream"));
        // A free pre-Play End has an empty body; Qt records no outgoing data for it, so absence is
        // the empty object here. Any recorded body must still parse to the builder's object.
        const QByteArray wireBody = wireBodies.isEmpty() ? QByteArray() : wireBodies.last();
        QCOMPARE(QJsonDocument::fromJson(wireBody).object(), expectedObject);
        for (const QByteArray& body : wireBodies) {
            QCOMPARE(QJsonDocument::fromJson(body).object(), expectedObject);
        }
        const auto readSavedBytes = [outboxFile]() {
            QFile file(outboxFile);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        const QByteArray savedBefore = readSavedBytes();
        QTest::qWait(300);
        QCOMPARE(readSavedBytes(), savedBefore);
        QVERIFY(!QFile::exists(
            QDir(m_dir->path()).filePath(QStringLiteral("end-outbox/s-stages.json"))));
    }

    /// Task 3 pin (post-code): a pre-stream failure already saved for this session is replayed
    /// before Play exactly as it was saved, including the port-test field; the wire equals the
    /// saved report, the bytes stay put while unresolved, and no other route is used.
    void aSavedPreStreamFailureIsReplayedBeforePlayExactlyAsSaved()
    {
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("ACTIVE"));
        client.teardown()->setVerifyIntervalMs(1);
        client.teardown()->setTeardownGraceMs(1);
        client.beginSession(QStringLiteral("s-stages"));
        emit engine->displayLaunchError(QStringLiteral("boom"));
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("error"), 15000);
        client.dismissError();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.attachedSessionId(), QStringLiteral("s-stages"), 15000);

        const QString outboxDir = QDir(m_dir->path()).filePath(QStringLiteral("end-outbox"));
        const QString legacyPath = QDir(outboxDir).filePath(QStringLiteral("s-stages.json"));
        const QString protectedPath =
            QDir(outboxDir).filePath(QStringLiteral("s-stages.protected"));
        // The failed attempt's own End is answered by the fake's default 200 and retires it.
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(legacyPath) && !QFile::exists(protectedPath),
                                 10000);

        // Exactly what an earlier run saved for this session: a failed pre-stream report with the
        // real port-test field. Written after sign-in, so only the pre-Play path can send it.
        {
            QJsonObject portTest;
            portTest.insert(QStringLiteral("outcome"), QStringLiteral("failed"));
            portTest.insert(QStringLiteral("failed_mask"), 16);
            QJsonObject report;
            report.insert(QStringLiteral("stage"), QStringLiteral("connecting"));
            report.insert(QStringLiteral("attempt_step"), QStringLiteral("engine_connect"));
            report.insert(QStringLiteral("port_test"), portTest);
            QJsonObject object;
            object.insert(QStringLiteral("account_id"),
                          QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e"));
            object.insert(QStringLiteral("session_id"), QStringLiteral("s-stages"));
            object.insert(QStringLiteral("failed"), true);
            object.insert(QStringLiteral("report"), report);
            QFile file(legacyPath);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write(QJsonDocument(object).toJson(QJsonDocument::Compact));
        }
        const auto readBytes = [legacyPath]() {
            QFile file(legacyPath);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        const QByteArray savedBytes = readBytes();
        QVERIFY(!savedBytes.isEmpty());

        m_fake->setEndProbe([]() { return true; });  // resets the End request count
        m_fake->holdEndOccurrence(1);
        const int endsBefore = m_fake->countOfPathEndingWith(QStringLiteral("/end"));
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/end")),
                                  endsBefore + 1, 15000);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end-before-stream")), 0);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/sessions")), 0);
        QCOMPARE(client.homeStatus(), QStringLiteral("ending"));
        QCOMPARE(QByteArray(m_fake->bodyFor(QStringLiteral("/api/sessions/s-stages/end"))),
                 QByteArray("{\"attempt_step\":\"engine_connect\",\"failed\":true,"
                            "\"port_test\":{\"failed_mask\":16,\"outcome\":\"failed\"},"
                            "\"stage\":\"connecting\"}"));
        QCOMPARE(readBytes(), savedBytes);

        m_fake->releaseHeldEndAt(0);
        QTRY_VERIFY_WITH_TIMEOUT(!client.hasSavedEnd(), 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(legacyPath), 10000);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), endsBefore + 1);
    }

    void anUnwritableEndOutboxKeepsTheEndUnconfirmedAndBlocksPlay()
    {
        // If the End cannot be written to disk the app must not claim it saved, and Play must not
        // allocate while the session is un-ended: the failure reaches the customer through the
        // ordinary failure screen, never a ready Home.
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("ACTIVE"));
        client.teardown()->setVerifyIntervalMs(1);
        client.teardown()->setTeardownGraceMs(1);
        client.beginSession(QStringLiteral("s-stages"));
        emit engine->displayLaunchError(QStringLiteral("boom"));
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("error"), 15000);
        client.dismissError();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.attachedSessionId(), QStringLiteral("s-stages"), 15000);

        // A regular file where the outbox directory should be: nothing can be written under it.
        const QString blocker = QDir(m_dir->path()).filePath(QStringLiteral("blocked"));
        {
            QFile file(blocker);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write("not a directory");
        }
        client.setEndOutboxDirectory(QDir(blocker).filePath(QStringLiteral("end-outbox")));
        m_fake->answerEnd(0);

        const int playsBefore = m_fake->countOfPathEndingWith(QStringLiteral("/api/sessions"));
        client.start();

        // The teardown raises the failure the customer sees; Home is never ready.
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("error"), 15000);
        QVERIFY(!client.hasSavedEnd());
        QVERIFY(client.homeStatus() != QStringLiteral("ready"));
        QTest::qWait(200);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/sessions")), playsBefore);
    }

    void tryAgainNeverSendsASecondEndWhileTheFirstIsUnresolved()
    {
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        const QString session = QStringLiteral("s-stages");
        const QString path = QStringLiteral("/api/sessions/s-stages");
        const QString endPath = path + QStringLiteral("/end-before-stream");
        const QString playsPath = QStringLiteral("/api/sessions");
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                  QStringLiteral("SH-2K2XQ1")));
        m_fake->answerSession(session, QStringLiteral("ACTIVE"));
        client.teardown()->setVerifyIntervalMs(1);
        client.teardown()->setTeardownGraceMs(1);
        client.beginSession(session);
        emit engine->displayLaunchError(QStringLiteral("boom"));
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("error"), 15000);
        client.dismissError();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QCOMPARE(client.attachedSessionId(), session);

        const QString blocker = QDir(m_dir->path()).filePath(QStringLiteral("blocked"));
        QFile file(blocker);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write("not a directory");
        file.close();
        client.setEndOutboxDirectory(QDir(blocker).filePath(QStringLiteral("end-outbox")));
        m_fake->answerEnd(0);
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("error"), 15000);

        // The launch-error teardown above already sent its own End; the blocked Play's lost End is
        // the next request. Hold the drain that follows, whatever those two counted to.
        m_fake->holdEndOccurrence(m_fake->endRequestCount() + 1);
        m_fake->answerEnd(200, QByteArrayLiteral("{\"id\":\"s-stages\",\"state\":\"ENDING\"}"));
        m_fake->answerSession(session, QStringLiteral("COMPLETED"));
        QVERIFY(QMetaObject::invokeMethod(&client, "onNetworkBack"));
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->heldEndCount(), 1, 20000);
        const int plays = m_fake->countOfPathEndingWith(playsPath);
        const int endsOnWire = m_fake->countOfPathEndingWith(endPath);
        client.retry();
        QTest::qWait(150);
        QCOMPARE(m_fake->countOfPathEndingWith(endPath), endsOnWire);
        QVERIFY(client.retryBusy());

        // The observation the drain starts is a fresh attempt: give its verify read a real window
        // (the first teardown's 1 ms grace was for failing fast, not for completing). The
        // controller's own terminal result is what releases Try again's Play; the drain's redundant
        // read does not hold it.
        client.teardown()->setTeardownGraceMs(5000);
        m_fake->releaseHeldEndAt(0);
        QTRY_VERIFY_WITH_TIMEOUT(!client.retryBusy(), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(playsPath), plays + 1, 5000);
        QCOMPARE(m_fake->countOfPathEndingWith(endPath), endsOnWire);
    }

    void anEndAnswerOnlyClearsTheRecordItAnswers()
    {
        // The acknowledgement is scoped to the session it names: a late answer for another session
        // (or another account's record) must not clear the End this account is still waiting on.
        LogLineCapture log;
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        const QString outboxDir = QDir(m_dir->path()).filePath(QStringLiteral("end-outbox"));
        QVERIFY(QDir().mkpath(outboxDir));
        {
            QFile file(QDir(outboxDir).filePath(QStringLiteral("s-live.json")));
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write(QJsonDocument(QJsonObject{
                { QStringLiteral("account_id"),
                  QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e") },
                { QStringLiteral("session_id"), QStringLiteral("s-live") },
                { QStringLiteral("failed"), false },
            }).toJson(QJsonDocument::Compact));
        }

        m_fake->answerEnd(0);
        QMetaObject::invokeMethod(&client, "onNetworkBack");
        QTRY_VERIFY_WITH_TIMEOUT(client.hasSavedEnd(), 10000);
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ending"), 10000);

        // An answer for a different session leaves this account's record and Home alone.
        QMetaObject::invokeMethod(&client, "handleTeardownEndAnswered",
                                  Q_ARG(QString, QStringLiteral("s-other")), Q_ARG(quint64, quint64(1)),
                                  Q_ARG(int, 200),
                                  Q_ARG(int, static_cast<int>(EndAnswerKind::Accepted)),
                                  Q_ARG(QString, QStringLiteral("CANCELLED")));
        QVERIFY(client.hasSavedEnd());
        QCOMPARE(client.homeStatus(), QStringLiteral("ending"));

        // The real drain owns the sent entry: a 200 answer for s-live retires exactly that record.
        // Wait on the outbox's own kept line for the first transport failure, not a fixed delay, so
        // a missed second wake can never pass on timing; then require the retry's own POST before
        // asserting retirement.
        QTRY_VERIFY_WITH_TIMEOUT(
            log.texts(QStringLiteral("seathub.end_outbox"))
                .contains(QStringLiteral(
                    "end_outbox event=kept answer=transport session=s-live count=1")),
            10000);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/sessions/s-live/end")), 1);
        m_fake->answerEnd(200);
        const int endsBefore =
            m_fake->countOfPathEndingWith(QStringLiteral("/api/sessions/s-live/end"));
        QMetaObject::invokeMethod(&client, "onNetworkBack");
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->countOfPathEndingWith(QStringLiteral("/api/sessions/s-live/end")) > endsBefore,
            10000);
        QTRY_VERIFY_WITH_TIMEOUT(!client.hasSavedEnd(), 10000);
    }

    void anUnwritableEndOutboxOnAStreamedSessionKeepsPlayBlocked()
    {
        // V-OUTBOX/C-ENDING (AC3): the ordinary streamed quit path. When the End cannot be written
        // to disk it is remembered for this run only; the failed send surfaces the ordinary failure
        // screen, and dismissing it must not make Play ready over a session the server may still
        // hold. A repaired destination makes the End durable again and unblocks Home on the answer.
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        client.setReconnectJitterProvider([]() { return 0.0; });
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 90, 80);
        QVERIFY(!QTest::currentTestFailed());
        QCOMPARE(client.appState(), QStringLiteral("streaming"));

        // A regular file where the outbox directory should be: nothing can be written under it.
        const QString blocker = QDir(m_dir->path()).filePath(QStringLiteral("blocked-streamed"));
        {
            QFile file(blocker);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write("not a directory");
        }
        client.setEndOutboxDirectory(QDir(blocker).filePath(QStringLiteral("end-outbox")));
        m_fake->answerEnd(0);

        emitConnectionTerminated(0);
        emit engine->displayLaunchError(QStringLiteral("Connection terminated"));
        emit engine->readyForDeletion();

        // The End never reached the server, so the teardown failed and the customer sees the ordinary
        // failure screen - and no durable record exists, only the in-memory intent.
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("error"), 15000);
        QVERIFY(!client.hasSavedEnd());

        client.dismissError();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QCOMPARE(client.homeStatus(), QStringLiteral("ending"));

        // Play is pressed over and over while the End is unconfirmed: no new session is allocated.
        const int playsBefore = m_fake->countOfPathEndingWith(QStringLiteral("/api/sessions"));
        client.start();
        QTest::qWait(300);
        client.start();
        QTest::qWait(300);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/sessions")), playsBefore);
        QVERIFY(client.appState() != QStringLiteral("connecting"));
        QVERIFY(client.homeStatus() != QStringLiteral("ready"));

        // The destination is repaired and the network returns: the intent becomes durable, is sent,
        // and the server's 200 confirms it - only then is Home ready again.
        client.setEndOutboxDirectory(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")));
        const int endsBefore = m_fake->countOfPathEndingWith(QStringLiteral("/end"));
        m_fake->answerEnd(200);
        QMetaObject::invokeMethod(&client, "onNetworkBack");
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/end")) > endsBefore, 15000);
        QTRY_VERIFY_WITH_TIMEOUT(!client.hasSavedEnd(), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ready"), 15000);
    }

    void aHostSideCodeStillEnds()
    {
        auto* engine = new FakeEngineSession;
        SeatHubClient client;
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 90, 80);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-live"), QStringLiteral("COMPLETED"),
                              QStringLiteral("HOST_LOST"));

        emitConnectionTerminated(-102); // ML_ERROR_UNEXPECTED_EARLY_TERMINATION - host-side
        emit engine->displayLaunchError(QStringLiteral("Connection terminated"));
        QCOMPARE(client.appState(), QStringLiteral("streaming")); // Moonlight's own message stays; no SeatHub error view

        emit engine->readyForDeletion();
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-live/end")), 15000);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-live/end")), 1);
    }

    // --- 06.4-15 Task 1: the SseClient's lifecycle and account.state wiring ------------------------

    void theStreamStartsAfterSignInAndStopsAtSignOut()
    {
        SeatHubClient client;
        reachHome(client, 90);

        // 06.4/ADR-0067, D-01: opened the moment sign-in (here, a confirmed restore) is confirmed.
        QTRY_VERIFY_WITH_TIMEOUT(client.sse()->state() != QStringLiteral("idle"), 15000);

        client.signOut();

        // `stop()` sets the state to "idle" and aborts any open reply - no stream request survives
        // a sign-out.
        QTRY_COMPARE_WITH_TIMEOUT(client.sse()->state(), QStringLiteral("idle"), 15000);
    }

    void aPushedAccountStateUpdatesTheBalance()
    {
        SeatHubClient client;
        reachHome(client, 90);

        QSignalSpy balanceSpy(&client, &SeatHubClient::balanceChanged);

        // `feed()` is the test seam and the production entry point alike (sse_client.h's own
        // header comment): a whole `account.state` frame, fed directly.
        client.sse()->feed(QByteArrayLiteral(
            "event: account.state\n"
            "data: {\"topic\":\"account:acc-1\",\"at\":\"2026-09-27T00:00:00Z\","
            "\"account\":{\"wallet\":{\"balance_minutes\":125},\"live_session_id\":\"\","
            "\"open_topup_notice\":null,\"signup_stage\":\"complete\"}}\n"
            "\n"));

        QTRY_COMPARE_WITH_TIMEOUT(client.balanceMinutes(), qint64(125), 15000);
        QCOMPARE(client.balanceText(), QStringLiteral("2 h 05 min"));
        QVERIFY(!client.balanceStale());
        QCOMPARE(balanceSpy.count(), 1);
    }

    void signedBalanceRendersMinus()
    {
        // INTENT SC25, ADR-0075: a balance below zero is a real number, drawn with a leading minus
        // in the same hours-and-minutes shape as a positive one - never `0 min`, never "unknown".
        SeatHubClient client;

        // Before any read: unknown, which reads 0 with no text.
        QCOMPARE(client.balanceMinutes(), qint64(0));
        QVERIFY(client.balanceText().isEmpty());

        // A real -1 is a balance, not the unknown state (the old -1 sentinel is gone).
        reachHome(client, -1);
        QVERIFY(!QTest::currentTestFailed());
        QCOMPARE(client.balanceMinutes(), qint64(-1));
        QCOMPARE(client.balanceText(), QStringLiteral("-1 min"));
        QVERIFY(!client.balanceStale());

        // Wallet reads: -3, -75, 0 and 27 minutes.
        struct Case { int minutes; const char* text; };
        const Case cases[] = { { -3, "-3 min" }, { -75, "-1 h 15 min" }, { 0, "0 min" },
                               { 27, "27 min" } };
        for (const Case& c : cases) {
            m_fake->answerWallet(200, walletBody(c.minutes));
            client.refreshBalance();
            QTRY_COMPARE_WITH_TIMEOUT(client.balanceText(), QString::fromLatin1(c.text), 15000);
            QCOMPARE(client.balanceMinutes(), qint64(c.minutes));
            QVERIFY(!client.balanceStale());
        }

        // A pushed `account.state` carries the negative balance unclamped.
        client.sse()->feed(QByteArrayLiteral(
            "event: account.state\n"
            "data: {\"topic\":\"account:acc-1\",\"at\":\"2026-09-27T00:00:00Z\","
            "\"account\":{\"wallet\":{\"balance_minutes\":-3},\"live_session_id\":\"\","
            "\"open_topup_notice\":null,\"signup_stage\":\"complete\"}}\n"
            "\n"));
        QTRY_COMPARE_WITH_TIMEOUT(client.balanceText(), QStringLiteral("-3 min"), 15000);
        QCOMPARE(client.balanceMinutes(), qint64(-3));

        // So does the fallback `GET /api/account-state` read.
        client.setAccountFallbackMs(50);
        m_fake->answerAccountState(200, QByteArrayLiteral(
            "{\"topic\":\"account:acc-1\",\"at\":\"2026-09-27T00:00:00Z\","
            "\"account\":{\"wallet\":{\"balance_minutes\":-75},\"live_session_id\":\"\","
            "\"open_topup_notice\":null,\"signup_stage\":\"complete\"}}"));
        emit client.sse()->pausedChanged(true);
        QTRY_COMPARE_WITH_TIMEOUT(client.balanceText(), QStringLiteral("-1 h 15 min"), 15000);
        QCOMPARE(client.balanceMinutes(), qint64(-75));
        emit client.sse()->pausedChanged(false);

        // Signing out forgets it: the next customer never sees this one's debt.
        client.signOut();
        QCOMPARE(client.balanceMinutes(), qint64(0));
        QVERIFY(client.balanceText().isEmpty());
    }

    void aChangedTopupNoticeReloadsTheProfileLists()
    {
        SeatHubClient client;
        reachProfile(client, 90);

        const int topupsBefore =
            m_fake->countOfPathEndingWith(QStringLiteral("/api/topup-notices"));
        const int usageBefore = m_fake->countOfPathEndingWith(QStringLiteral("/api/usage"));

        const QByteArray noticeOpen = QByteArrayLiteral(
            "event: account.state\n"
            "data: {\"topic\":\"account:acc-1\",\"at\":\"2026-09-27T00:00:00Z\","
            "\"account\":{\"wallet\":{\"balance_minutes\":90},\"live_session_id\":\"\","
            "\"open_topup_notice\":{\"id\":\"notice-1\"},\"signup_stage\":\"complete\"}}\n"
            "\n");
        client.sse()->feed(noticeOpen);

        QTRY_COMPARE_WITH_TIMEOUT(
            m_fake->countOfPathEndingWith(QStringLiteral("/api/topup-notices")),
            topupsBefore + 1, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(
            m_fake->countOfPathEndingWith(QStringLiteral("/api/usage")), usageBefore + 1, 15000);

        // The identical notice again reloads nothing a second time.
        client.sse()->feed(noticeOpen);
        QTest::qWait(50);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/topup-notices")),
                 topupsBefore + 1);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/usage")), usageBefore + 1);
    }

    // --- 06.4-15 Task 2: the connecting wake-up, the paused fallback read, and the revoked -------
    // --- notice-then-sign-out (deferred during a stream) -------------------------------------------

    void aSessionStateWakesThePairingPollAtOnce()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        // The first poll (from `start()`) has already landed; a very long interval means only
        // `pollNow()` could produce another one inside this test's own window.
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-stages/pairing")),
            15000);
        client.pairing()->setPollIntervalMs(60000);
        const int pairingBefore = m_fake->countOfPathEndingWith(QStringLiteral("/pairing"));

        // A session.state for a different session does not wake it.
        emit client.sse()->sessionState(
            sessionIn(QStringLiteral("PREPARING"), QStringLiteral("not-s-stages")));
        QTest::qWait(100);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/pairing")), pairingBefore);

        // A session.state for the session being connected wakes it at once.
        emit client.sse()->sessionState(
            sessionIn(QStringLiteral("PREPARING"), QStringLiteral("s-stages")));
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/pairing")),
                                  pairingBefore + 1, 15000);
    }

    void aPausedStreamReadsTheAccountEveryTenSecondsWithTheMarker()
    {
        SeatHubClient client;
        reachHome(client, 90);
        client.setAccountFallbackMs(50);

        QSignalSpy pausedSpy(&client, &SeatHubClient::liveUpdatesPausedChanged);

        m_fake->answerAccountState(200, QByteArrayLiteral(
            "{\"topic\":\"account:acc-1\",\"at\":\"2026-09-27T00:00:00Z\","
            "\"account\":{\"wallet\":{\"balance_minutes\":77},\"live_session_id\":\"\","
            "\"open_topup_notice\":null,\"signup_stage\":\"complete\"}}"));

        // The fallback read runs on the channel's L5 trigger without showing the indicator (R7).
        emit client.sse()->pausedChanged(true);
        QCOMPARE(pausedSpy.count(), 0);
        QVERIFY(!client.liveUpdatesPaused());

        QTRY_COMPARE_WITH_TIMEOUT(client.balanceMinutes(), qint64(77), 15000);
        QCOMPARE(m_fake->streamFallbackHeaderFor(QStringLiteral("/api/account-state")),
                 QByteArrayLiteral("seathub"));

        // The indicator follows the channel's own "no hello" loss signal, not the fallback trigger.
        emit client.sse()->liveUpdatesLostChanged(true);
        QCOMPARE(pausedSpy.count(), 1);
        QVERIFY(client.liveUpdatesPaused());
        emit client.sse()->liveUpdatesLostChanged(false);
        QCOMPARE(pausedSpy.count(), 2);
        QVERIFY(!client.liveUpdatesPaused());

        // Live again: the reads stop.
        const int readsBeforeLive =
            m_fake->countOfPathEndingWith(QStringLiteral("/api/account-state"));
        emit client.sse()->pausedChanged(false);
        QTest::qWait(150);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/account-state")),
                 readsBeforeLive);

        // A 401 on the fallback read starts the signed-out sequence, not an immediate sign-out.
        client.setSignedOutNoticeMs(60000);
        m_fake->answerAccountState(401, refusedBody());
        emit client.sse()->pausedChanged(true);
        QTRY_VERIFY_WITH_TIMEOUT(client.signedOutNotice(), 15000);
        QVERIFY2(client.signedIn(), "the 401 must start the notice, not sign out at once");
    }

    void aRevokedStreamShowsTheNoticeThenSignsOut()
    {
        SeatHubClient client;
        reachHome(client, 90);
        client.setSignedOutNoticeMs(200);

        QSignalSpy noticeSpy(&client, &SeatHubClient::signedOutNoticeChanged);
        emit client.sse()->revoked();

        QVERIFY2(client.signedOutNotice(), "the notice must show right after revoked()");
        QVERIFY2(client.signedIn(), "the client must still be signed in during the notice");

        // A second revoked() during the wait starts no second sign-out.
        emit client.sse()->revoked();
        QVERIFY(client.signedIn());

        QTRY_VERIFY_WITH_TIMEOUT(!client.signedIn(), 15000);
        QVERIFY(!client.signedOutNotice());
        QCOMPARE(client.appState(), QStringLiteral("signed_out"));
        // The notice's own property goes true once, then false once - never a second true.
        QCOMPARE(noticeSpy.count(), 2);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/auth/logout")), 1);
    }

    void aRevokedStreamDuringAStreamWaitsForItsEnd()
    {
        auto* engine = new FakeEngineSession;
        SeatHubClient client;
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 90, 80);
        QVERIFY(!QTest::currentTestFailed());
        client.setSignedOutNoticeMs(200);
        m_fake->answerSession(QStringLiteral("s-live"), QStringLiteral("CANCELLED"),
                              QStringLiteral("CUSTOMER_ENDED"));

        emit client.sse()->revoked();
        QTest::qWait(100);
        QVERIFY2(!client.signedOutNotice(), "the notice must wait for the stream to end");
        QVERIFY2(client.signedIn(), "revoked() must not sign out mid-stream");

        client.interrupt();
        emit engine->sessionFinished(0);
        emit engine->readyForDeletion();

        // The same delayed sequence now runs once: the notice, then - after L9 - the sign-out.
        // Never immediately, even once the stream has ended.
        QVERIFY2(client.signedIn(), "must not sign out the instant the stream ends either");
        QTRY_VERIFY_WITH_TIMEOUT(!client.signedIn(), 15000);
        QCOMPARE(client.appState(), QStringLiteral("signed_out"));
    }

    void aSignOutDuringTheNoticeCancelsIt()
    {
        SeatHubClient client;
        reachHome(client, 90);
        client.setSignedOutNoticeMs(200);

        emit client.sse()->revoked();
        QVERIFY(client.signedOutNotice());

        const int logoutsBefore =
            m_fake->requestPaths().count(QStringLiteral("/api/auth/logout"));
        client.signOut();

        QVERIFY(!client.signedOutNotice());
        QCOMPARE(client.appState(), QStringLiteral("signed_out"));

        // Past where the notice would have elapsed on its own: no second sign-out follows.
        QTest::qWait(400);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/auth/logout")),
                 logoutsBefore + 1);
    }

    // --- ADR-0074 X02: the Play request names the client certificate ---------------------------

    void thePlayRequestNamesTheClientCertificateTheAppPairsWith()
    {
        g_ownCertFingerprint = QStringLiteral("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
        const auto reset = qScopeGuard([]() { g_ownCertFingerprint.clear(); });

        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-x02\"}"));

        client.start();
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->requestPaths().contains(QStringLiteral("/api/sessions")), 15000);

        const QJsonObject sent =
            QJsonDocument::fromJson(m_fake->bodyFor(QStringLiteral("/api/sessions"))).object();
        QCOMPARE(sent.value(QStringLiteral("client_cert_sha256")).toString(), g_ownCertFingerprint);
        QCOMPARE(sent.size(), 1); // no quality, no rig, nothing else
    }

    // --- ADR-0074 W03: the warm return ---------------------------------------------------------

    void aWarmReturnAuthorizationSkipsTheHandshakeAndStillStartsTheStream()
    {
        g_warmCheckArmed = true;
        g_noAppHandshakeArmed = true; // if the normal handshake runs, it too pairs: the counters tell
        g_warmChecks = 0;
        g_plainHandshakeRuns = 0;
        const auto disarm = qScopeGuard([]() {
            g_warmCheckArmed = false;
            g_noAppHandshakeArmed = false;
            g_warmChecks = 0;
            g_plainHandshakeRuns = 0;
            HeldRigTrust::clear();
        });
        HeldRigTrust::remember(QByteArrayLiteral("pinned earlier in this run"));

        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        auto engine = std::make_unique<FakeEngineSession>();
        g_engineCreateReason = EngineLaunchReason::Started;
        g_engineFactoryHook = [&client, enginePtr = engine.get()]() {
            client.session()->attachSession(enginePtr);
        };
        const auto clearFactoryHook = qScopeGuard([]() {
            g_engineFactoryHook = {};
            g_engineCreateReason = EngineLaunchReason::CreateFailed;
        });

        QJsonObject ports;
        ports.insert(QStringLiteral("https"), 47984);
        ports.insert(QStringLiteral("control"), 47989);
        ports.insert(QStringLiteral("rtsp"), 48010);
        QJsonObject authBody;
        authBody.insert(QStringLiteral("session_id"), QStringLiteral("s-warm"));
        authBody.insert(QStringLiteral("pairing_pin"), QStringLiteral("4821"));
        authBody.insert(QStringLiteral("host_address"), QStringLiteral("127.0.0.1"));
        authBody.insert(QStringLiteral("ports"), ports);
        authBody.insert(QStringLiteral("state"), QStringLiteral("READY"));
        authBody.insert(QStringLiteral("warm_return"), true);
        m_fake->answerPairing(200, QJsonDocument(authBody).toJson(QJsonDocument::Compact));
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-warm\"}"));

        client.beginSession(QStringLiteral("s-warm"));

        // The stream starts (the fake engine was run), through the warm path alone.
        QTRY_VERIFY_WITH_TIMEOUT(!engine->runs.isEmpty(), 20000);
        QCOMPARE(g_warmChecks, 1);
        QCOMPARE(g_plainHandshakeRuns, 0);

        // The fake engine finishes, so the ordinary teardown runs and the lifecycle lets go of it.
        emit engine->readyForDeletion();
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-warm/end")), 15000);
    }

    void aWarmReturnIndicationWithNoHeldTrustPairsNormally()
    {
        g_warmCheckArmed = true;
        g_noAppHandshakeArmed = true;
        g_warmChecks = 0;
        g_plainHandshakeRuns = 0;
        const auto disarm = qScopeGuard([]() {
            g_warmCheckArmed = false;
            g_noAppHandshakeArmed = false;
            g_warmChecks = 0;
            g_plainHandshakeRuns = 0;
        });
        HeldRigTrust::clear(); // a restart, or a sign-out, left nothing

        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        auto engine = std::make_unique<FakeEngineSession>();
        g_engineCreateReason = EngineLaunchReason::Started;
        g_engineFactoryHook = [&client, enginePtr = engine.get()]() {
            client.session()->attachSession(enginePtr);
        };
        const auto clearFactoryHook = qScopeGuard([]() {
            g_engineFactoryHook = {};
            g_engineCreateReason = EngineLaunchReason::CreateFailed;
        });

        QJsonObject ports;
        ports.insert(QStringLiteral("https"), 47984);
        ports.insert(QStringLiteral("control"), 47989);
        ports.insert(QStringLiteral("rtsp"), 48010);
        QJsonObject authBody;
        authBody.insert(QStringLiteral("session_id"), QStringLiteral("s-cold"));
        authBody.insert(QStringLiteral("pairing_pin"), QStringLiteral("4821"));
        authBody.insert(QStringLiteral("host_address"), QStringLiteral("127.0.0.1"));
        authBody.insert(QStringLiteral("ports"), ports);
        authBody.insert(QStringLiteral("state"), QStringLiteral("READY"));
        authBody.insert(QStringLiteral("warm_return"), true);
        m_fake->answerPairing(200, QJsonDocument(authBody).toJson(QJsonDocument::Compact));
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-cold\"}"));

        client.beginSession(QStringLiteral("s-cold"));

        QTRY_VERIFY_WITH_TIMEOUT(!engine->runs.isEmpty(), 20000);
        QCOMPARE(g_warmChecks, 0);       // nothing held, so the rig is not even asked
        QCOMPARE(g_plainHandshakeRuns, 1);

        emit engine->readyForDeletion();
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-cold/end")), 15000);
    }

    void aSignOutForgetsTheHeldRigTrustSoTheNextPlayPairsNormally()
    {
        const auto cleanup = qScopeGuard([]() { HeldRigTrust::clear(); });
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        HeldRigTrust::remember(QByteArrayLiteral("pinned earlier in this run"));
        client.signOut();
        QVERIFY2(HeldRigTrust::held().isEmpty(), "the held pin must not outlive the sign-in");
    }

    void aRefusedRestoreForgetsTheHeldRigTrust()
    {
        const auto cleanup = qScopeGuard([]() { HeldRigTrust::clear(); });
        SeatHubClient client;
        isolateStore(client);
        client.controlPlane()->setBaseUrl(QStringLiteral("https://control.invalid"));
        armControlPlane(client);
        m_fake->answerMe(401, refusedBody());
        QVERIFY(client.credentialStore()->storeToken(TokenStore::accessTokenName(),
                                                     QString::fromLatin1(kAccessToken)));
        HeldRigTrust::remember(QByteArrayLiteral("pinned earlier in this run"));

        client.restoreSession();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("signed_out"), 15000);
        QVERIFY(HeldRigTrust::held().isEmpty());
    }

    // --- ADR-0074 HI02 / HI06: delivered stream time -------------------------------------------

    void aStreamedSessionDeliversItsOwnMeasuredTimeToItsOwnSessionAtTeardown()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));

        const QString session = QStringLiteral("aaaaaaaa-8888-8888-8888-888888888888");
        const QString path = QStringLiteral("/api/sessions/%1/stream-time").arg(session);
        client.beginSession(session);
        emit engine->connectionStarted();
        QTest::qWait(150);
        // The engine's own quit line, through the real LogTee: the segment ends here, with no
        // statistics overlay anywhere in the picture.
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Quit event received");

        QSignalSpy completed(client.teardown(), &TeardownController::teardownCompleted);
        emit engine->readyForDeletion();
        QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 15000);
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->requestPaths().contains(path), 15000);

        // Every report for this stream went to this session's own route, under the customer token,
        // and says the same closed segment 1: a resend adds nothing.
        const QList<QByteArray> bodies = m_fake->bodiesFor(path);
        QVERIFY(!bodies.isEmpty());
        qint64 firstDelivered = -1;
        for (const QByteArray& raw : bodies) {
            const QJsonObject sent = QJsonDocument::fromJson(raw).object();
            QCOMPARE(sent.size(), 3);
            QCOMPARE(sent.value(QStringLiteral("segment_no")).toInt(), 1);
            const qint64 delivered = sent.value(QStringLiteral("delivered_ms")).toInteger();
            if (sent.value(QStringLiteral("closed")).toBool()) {
                if (firstDelivered < 0) {
                    firstDelivered = delivered;
                }
                QCOMPARE(delivered, firstDelivered);
            }
        }
        QVERIFY2(firstDelivered >= 100 && firstDelivered < 10000, qPrintable(QString::number(firstDelivered)));
        QCOMPARE(m_fake->authorizationFor(path),
                 QByteArray("Bearer ") + QByteArray(kAccessToken));
        QVERIFY2(!m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-newer/stream-time")),
                 "no other session was named");

        // The control plane took it, so nothing is left in the record.
        const QString recordPath =
            QDir(m_dir->path()).filePath(QStringLiteral("stream-time-outbox/%1.json").arg(session));
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(recordPath), 15000);

        client.session()->attachSession(nullptr);
        delete engine;
    }

    void aLostConnectionTakesTheEnginesTenSecondWaitOffTheDeliveredTime()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));

        const QString session = QStringLiteral("aaaaaaaa-9999-9999-9999-999999999999");
        const QString path = QStringLiteral("/api/sessions/%1/stream-time").arg(session);
        client.beginSession(session);
        emit engine->connectionStarted();
        QTest::qWait(120);
        // The engine's own account of a lost connection, through the real LogTee: the disconnect
        // line, then the termination, then the quit event. The stream lasted far less than the
        // engine's 10 s wait, so none of it was delivered.
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Control stream received unexpected disconnect event");
        emitConnectionTerminated(-1);
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Quit event received");

        QSignalSpy completed(client.teardown(), &TeardownController::teardownCompleted);
        emit engine->readyForDeletion();
        QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 15000);
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->requestPaths().contains(path), 15000);

        for (const QByteArray& raw : m_fake->bodiesFor(path)) {
            const QJsonObject sent = QJsonDocument::fromJson(raw).object();
            if (sent.value(QStringLiteral("closed")).toBool()) {
                QCOMPARE(sent.value(QStringLiteral("delivered_ms")).toInteger(), qint64(0));
            }
        }

        client.session()->attachSession(nullptr);
        delete engine;
    }

    void aKilledRunsRecordedStreamTimeIsReplayedAfterRelaunchToTheSameSessionAndAccountOnly()
    {
        // What a killed run left on disk: a record for one session of THIS account, and one for a
        // session of another account on the same PC.
        const QString dir = QDir(m_dir->path()).filePath(QStringLiteral("stream-time-outbox"));
        const QString ownSession = QStringLiteral("aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa");
        const QString otherSession = QStringLiteral("bbbbbbbb-bbbb-bbbb-bbbb-bbbbbbbbbbbb");
        const QString ownAccount = QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e"); // accountBody()'s id
        {
            StreamTimeOutbox left(dir);
            left.put(ownSession, ownAccount, StreamSegmentReport{ 1, 20000, false });
            left.put(otherSession, QStringLiteral("someone-else"), StreamSegmentReport{ 1, 99000, true });
        }
        const QString ownRecord = QDir(dir).filePath(ownSession + QStringLiteral(".json"));
        const QString otherRecord = QDir(dir).filePath(otherSession + QStringLiteral(".json"));
        QVERIFY(QFile::exists(ownRecord));
        QVERIFY(QFile::exists(otherRecord));

        SeatHubClient client;
        reachHome(client, 90); // the relaunch: restore, then `setAccount()` drains
        QVERIFY(!QTest::currentTestFailed());

        const QString ownPath = QStringLiteral("/api/sessions/%1/stream-time").arg(ownSession);
        const QString otherPath = QStringLiteral("/api/sessions/%1/stream-time").arg(otherSession);
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->requestPaths().contains(ownPath), 15000);

        const QJsonObject sent =
            QJsonDocument::fromJson(m_fake->bodiesFor(ownPath).first()).object();
        QCOMPARE(sent.value(QStringLiteral("segment_no")).toInt(), 1);
        QCOMPARE(sent.value(QStringLiteral("delivered_ms")).toInteger(), qint64(20000));
        QCOMPARE(sent.value(QStringLiteral("closed")).toBool(), false); // replayed as recorded
        QCOMPARE(m_fake->authorizationFor(ownPath), QByteArray("Bearer ") + QByteArray(kAccessToken));

        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(ownRecord), 15000);
        // Another account's record is neither sent under this token nor deleted.
        QTest::qWait(200);
        QVERIFY2(!m_fake->requestPaths().contains(otherPath), "another account's record was sent");
        QVERIFY(QFile::exists(otherRecord));
        QCOMPARE(m_fake->requestPaths().count(ownPath), 1);
    }

    void aSignOutForgetsTheDeliveredTimeClocksSession()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        const QString session = QStringLiteral("aaaaaaaa-cccc-cccc-cccc-cccccccccccc");
        client.beginSession(session);
        emit engine->connectionStarted();
        QVERIFY(client.streamTime()->hasOpenSegment());

        client.signOut();
        QVERIFY2(client.streamTime()->sessionId().isEmpty(),
                 "the clock must not carry a signed-out account's session");
        QVERIFY(!client.streamTime()->hasOpenSegment());

        client.session()->attachSession(nullptr);
        delete engine;
    }

    // --- R06 (carried from wave 3): a late teardown posts only its own session's report -------------

    void aLateTeardownPostsOnlyItsOwnSessionsQualityReportNeverTheNewerAttemptsOne()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));

        const QString oldSession = QStringLiteral("aaaaaaaa-d1d1-d1d1-d1d1-d1d1d1d1d1d1");
        const QString newSession = QStringLiteral("aaaaaaaa-e2e2-e2e2-e2e2-e2e2e2e2e2e2");
        const QString oldQuality = QStringLiteral("/api/sessions/%1/quality").arg(oldSession);
        const QString newQuality = QStringLiteral("/api/sessions/%1/quality").arg(newSession);

        // The old session streamed and its stats block is held; then a newer attempt is attached and
        // ITS stats block replaces the held one (the report is always the latest parsed).
        client.beginSession(oldSession);
        emit engine->connectionStarted();
        client.beginSession(newSession);
        emit engine->connectionStarted();
        emitStatsBlock(44.0); // bound to the newer session, the one attached now

        SessionInfo old = sessionIn(QStringLiteral("COMPLETED"), oldSession);
        old.endReason = QStringLiteral("CUSTOMER_ENDED");

        // The OLD session's teardown finishes late: it is not the newer attempt's to post for.
        emit client.teardown()->teardownCompleted(old, oldSession);
        emit client.teardown()->teardownFailed(SeatHubFailure::local(QStringLiteral("late")), oldSession);
        QTest::qWait(300);
        QVERIFY2(!m_fake->requestPaths().contains(newQuality),
                 "a late teardown of an ended session posted the newer attempt's quality report");
        QVERIFY(!m_fake->requestPaths().contains(oldQuality));
        // The old session has no report left behind, and the old teardown did not drain newSession's write-ahead report
        QVERIFY(!QFile::exists(QDir(m_dir->path()).filePath(
            QStringLiteral("quality-outbox/%1.json").arg(oldSession))));

        // The newer attempt's own teardown still posts it, once.
        SessionInfo current = sessionIn(QStringLiteral("COMPLETED"), newSession);
        emit client.teardown()->teardownCompleted(current, newSession);
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->requestPaths().contains(newQuality), 15000);
        QCOMPARE(m_fake->requestPaths().count(newQuality), 1);

        client.session()->attachSession(nullptr);
        delete engine;
    }

    void aLateTeardownStillPostsTheEndedSessionsOwnQualityReport()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        auto* engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));

        const QString oldSession = QStringLiteral("aaaaaaaa-f3f3-f3f3-f3f3-f3f3f3f3f3f3");
        const QString newSession = QStringLiteral("aaaaaaaa-a4a4-a4a4-a4a4-a4a4a4a4a4a4");
        const QString oldQuality = QStringLiteral("/api/sessions/%1/quality").arg(oldSession);

        client.beginSession(oldSession);
        emit engine->connectionStarted();
        emitStatsBlock(47.0); // bound to the old session
        client.beginSession(newSession);

        SessionInfo old = sessionIn(QStringLiteral("COMPLETED"), oldSession);
        emit client.teardown()->teardownCompleted(old, oldSession);
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->requestPaths().contains(oldQuality), 15000);
        QCOMPARE(m_fake->requestPaths().count(oldQuality), 1);

        client.session()->attachSession(nullptr);
        delete engine;
    }

    // --- Moonlight ends the stream (SC30, ADR-0090) ----------------------------------------------
    // SeatHub starts no reconnect, draws no text of its own, and ends the rental once through the
    // existing End path.

    void aDroppedConnectionIsReconnectedToTheSamePcWithOneNewStreamAndNoEnd()
    {
        ReconnectRig rig;
        SeatHubClient client;
        beginPictureStream(client, rig);
        QVERIFY(!QTest::currentTestFailed());

        // The network comes back to the same session on the same PC.
        m_fake->answerPairing(200, reconnectAuthBody(QStringLiteral("ACTIVE"), false));
        loseTheStream(rig.engine(0), -1);

        QCOMPARE(client.appState(), QStringLiteral("reconnecting"));
        QTRY_VERIFY_WITH_TIMEOUT(!rig.engine(1)->runs.isEmpty(), 20000);
        emit rig.engine(1)->connectionStarted();

        QCOMPARE(client.appState(), QStringLiteral("streaming"));
        QCOMPARE(client.attachedSessionId(), QStringLiteral("s-live"));
        QCOMPARE(rig.built, 2);
        QCOMPARE(g_warmChecks, 2);
        QCOMPARE(g_plainHandshakeRuns, 0);
        QCOMPARE(endRequests(), 0);
        QVERIFY(!savedEndOnDisk());
    }

    void aMoonlightEndedStreamQueuesOneEndAndReturnsToPlay()
    {
        auto* engine = new FakeEngineSession;
        SeatHubClient client;
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 90, 80);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-live"), QStringLiteral("COMPLETED"),
                              QStringLiteral("HOST_LOST"));

        emitConnectionTerminated(-1); // ENet's own "unexpected disconnect"
        emit engine->displayLaunchError(QStringLiteral("Connection terminated"));
        emit engine->readyForDeletion();

        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-live/end")), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-live/end")), 1);
        // No reconnect was entered: no second pairing round for the same session.
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-live/pairing")), 1);
    }

    void aStartOfStreamNoVideoErrorEndsThroughTheEndPath()
    {
        auto* engine = new FakeEngineSession;
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("CANCELLED"));
        client.session()->attachSession(engine);
        client.session()->start(nullptr);

        emitConnectionTerminated(-100); // ML_ERROR_NO_VIDEO_TRAFFIC, before the first frame
        emit engine->displayLaunchError(QStringLiteral("No video received from host."));
        emit engine->readyForDeletion();

        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-stages/end")), 15000);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-stages/end")), 1);
    }

    void moonlightsOwnEndMessageIsNotReplacedBySeatHubText()
    {
        const QString text = QStringLiteral(
            "Your network connection isn't performing well. Reduce your video bitrate setting or "
            "try a faster connection.");
        auto* engine = new FakeEngineSession;
        SeatHubClient client;
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 90, 80);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-live"), QStringLiteral("COMPLETED"),
                              QStringLiteral("HOST_LOST"));
        const QString endPath = QStringLiteral("/api/sessions/s-live/end");
        const QString outboxFile =
            QDir(m_dir->path()).filePath(QStringLiteral("end-outbox/s-live.json"));
        m_fake->setEndProbe([outboxFile]() { return QFile::exists(outboxFile); });

        emitConnectionTerminated(-101); // ML_ERROR_NO_VIDEO_FRAME
        emit engine->displayLaunchError(text);

        // SeatHub raises no error view and no failure text of its own; Moonlight's message is held.
        QVERIFY(client.failure().isEmpty());
        QVERIFY(!client.connectFailed());
        QCOMPARE(client.engineEndMessage(), text);
        emit engine->readyForDeletion();

        QTRY_VERIFY_WITH_TIMEOUT(m_fake->requestPaths().contains(endPath), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QCOMPARE(m_fake->requestPaths().count(endPath), 1);
        QVERIFY(m_fake->endOutboxExistedAtFirstEnd());
        QCOMPARE(client.engineEndMessage(), text);
        QVERIFY(client.failure().isEmpty());
    }

    void aStartOfStreamNoVideoAfterConnectionStartedShowsMoonlightsTextAndQueuesOneEnd()
    {
        auto* engine = new FakeEngineSession;
        SeatHubClient client;
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 90, 80);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-live"), QStringLiteral("COMPLETED"),
                              QStringLiteral("HOST_LOST"));

        emitConnectionTerminated(-100); // ML_ERROR_NO_VIDEO_TRAFFIC
        emit engine->displayLaunchError(QStringLiteral("No video received from host."));
        emit engine->readyForDeletion();

        // Home is set synchronously on readyForDeletion, while the End is posted from the network
        // thread, so wait for the request before counting it (as the sibling test above does).
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-live/end")), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QCOMPARE(client.engineEndMessage(), QStringLiteral("No video received from host."));
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-live/end")), 1);
    }

    void aPortTestResultDoesNotReplaceMoonlightsEndMessage()
    {
        auto* engine = new FakeEngineSession;
        SeatHubClient client;
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 90, 80);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-live"), QStringLiteral("COMPLETED"),
                              QStringLiteral("HOST_LOST"));

        emitConnectionTerminated(-100);
        emit engine->displayLaunchError(QStringLiteral("No video received from host."));
        emit engine->sessionFinished(1); // the engine's port test found a blocked port
        emit engine->readyForDeletion();

        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QVERIFY(client.failure().isEmpty());
        QCOMPARE(client.engineEndMessage(), QStringLiteral("No video received from host."));
    }

    void aDeliberateQuitShowsNoEngineEndMessage()
    {
        auto* engine = new FakeEngineSession;
        SeatHubClient client;
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 90, 80);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-live"), QStringLiteral("COMPLETED"),
                              QStringLiteral("CUSTOMER_ENDED"));

        emitConnectionTerminated(0);
        emit engine->readyForDeletion();

        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QVERIFY(client.engineEndMessage().isEmpty());
    }

    void aNewSessionClearsTheEngineEndMessage()
    {
        auto* engine = new FakeEngineSession;
        SeatHubClient client;
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 90, 80);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-live"), QStringLiteral("COMPLETED"),
                              QStringLiteral("HOST_LOST"));
        emitConnectionTerminated(-100);
        emit engine->displayLaunchError(QStringLiteral("No video received from host."));
        emit engine->readyForDeletion();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QVERIFY(!client.engineEndMessage().isEmpty());

        client.beginSession(QStringLiteral("s-next"));
        QVERIFY(client.engineEndMessage().isEmpty());
    }

    void aPreStreamEngineLaunchErrorShowsMoonlightsTextVerbatim()
    {
        auto* engine = new FakeEngineSession;
        SeatHubClient client;
        client.session()->attachSession(engine);
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("CANCELLED"),
                              QStringLiteral("CONNECT_FAILED"), 0, QStringLiteral("connection"),
                              QStringLiteral("SH-4F7KQ2"));

        emit engine->displayLaunchError(QStringLiteral("Host returned error: 503"));

        QVERIFY(client.connectFailed());
        QCOMPARE(client.stalledReasonText(), QStringLiteral("Host returned error: 503"));
        QVERIFY(client.stalledReasonPlain());
        QTRY_COMPARE_WITH_TIMEOUT(client.reference(), QStringLiteral("SH-4F7KQ2"), 15000);
        // The server's verdict supplied the reference only; the sentence is still Moonlight's.
        QCOMPARE(client.stalledReasonText(), QStringLiteral("Host returned error: 503"));
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-stages/end")), 15000);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-stages/end")), 1);
        client.session()->attachSession(nullptr);
        delete engine;
    }

    void aPreStreamEngineStageFailureShowsMoonlightsStageText()
    {
        auto* engine = new FakeEngineSession;
        SeatHubClient client;
        client.session()->attachSession(engine);
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("CANCELLED"));

        // ADR-0104: the engine's connection thread relays the conclusive port-test result of this
        // Play (flag 1 requested, mask 0x10 failed) before it emits the stage failure.
        seathub::PortTestRelay::publish(1u, 0x10u);
        emit engine->stageStarting(QStringLiteral("RTSP handshake"));
        emit engine->stageFailed(QStringLiteral("RTSP handshake"), 10060, QStringLiteral("TCP 48010"));

        QVERIFY(client.connectFailed());
        QCOMPARE(client.stalledReasonText(),
                 QStringLiteral("Starting RTSP handshake failed: Error 10060\n\nCheck your firewall "
                                "and port forwarding rules for port(s): TCP 48010"));
        QVERIFY(client.stalledReasonPlain());
        client.session()->attachSession(nullptr);
        delete engine;
    }

    void aPreStreamStageFailureWithoutAConclusiveTestShowsNoFirewallSentence()
    {
        // ADR-0104: a clean or inconclusive port test, or none at all, must not blame the firewall.
        struct Case { const char* name; bool publish; unsigned flags; unsigned result; };
        const Case cases[] = {
            { "not run", false, 0u, 0u },
            { "clean", true, 1u, 0u },
            { "inconclusive", true, 1u, seathub::kPortTestInconclusive },
        };
        for (const Case& c : cases) {
            QTest::qWait(0);
            auto* engine = new FakeEngineSession;
            SeatHubClient client;
            client.session()->attachSession(engine);
            beginStagedSession(client);
            QVERIFY2(!QTest::currentTestFailed(), c.name);
            client.teardown()->setVerifyIntervalMs(1);
            m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("CANCELLED"));
            if (c.publish) {
                seathub::PortTestRelay::publish(c.flags, c.result);
            }
            emit engine->stageFailed(QStringLiteral("RTSP handshake"), 10060,
                                     QStringLiteral("TCP 48010"));
            QVERIFY2(client.connectFailed(), c.name);
            QCOMPARE(client.stalledReasonText(),
                     QStringLiteral("Starting RTSP handshake failed: Error 10060"));
            client.session()->attachSession(nullptr);
            delete engine;
        }
    }

    void aStageFailureSendsItsPlaysPortTestOnEndAndLiveness()
    {
        auto* engine = new FakeEngineSession;
        SeatHubClient client;
        client.session()->attachSession(engine);
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("CANCELLED"));

        seathub::PortTestRelay::publish(1u, 0x10u);
        emit engine->stageFailed(QStringLiteral("RTSP handshake"), 10060, QStringLiteral("TCP 48010"));

        const QJsonObject expected {
            { QStringLiteral("outcome"), QStringLiteral("failed") },
            { QStringLiteral("failed_mask"), 16 },
        };
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-stages/end")), 15000);
        const QJsonObject end = QJsonDocument::fromJson(
            m_fake->bodyFor(QStringLiteral("/api/sessions/s-stages/end"))).object();
        QCOMPARE(end.value(QStringLiteral("port_test")).toObject(), expected);
        QCOMPARE(end.value(QStringLiteral("failing_ports")).toString(), QStringLiteral("TCP 48010"));

        // The liveness failure report of the same Play carries the same result.
        const QList<QByteArray> reports =
            m_fake->bodiesFor(QStringLiteral("/api/sessions/s-stages/liveness"));
        bool sawFailureReport = false;
        for (const QByteArray& body : reports) {
            const QJsonObject report = QJsonDocument::fromJson(body).object();
            if (report.value(QStringLiteral("stage")).toString() == QLatin1String("failed")) {
                sawFailureReport = true;
                QCOMPARE(report.value(QStringLiteral("port_test")).toObject(), expected);
            }
        }
        QVERIFY(sawFailureReport);
        client.session()->attachSession(nullptr);
        delete engine;
    }

    void anEarlierPlaysPortTestIsNeverAttachedToALaterPlay()
    {
        auto* engine = new FakeEngineSession;
        SeatHubClient client;
        client.session()->attachSession(engine);
        // A result left behind by an earlier Play: beginSession of the next Play must discard it.
        seathub::PortTestRelay::publish(1u, 0x10u);
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("CANCELLED"));

        emit engine->stageFailed(QStringLiteral("RTSP handshake"), 10060, QStringLiteral("TCP 48010"));

        QVERIFY(client.connectFailed());
        QCOMPARE(client.stalledReasonText(),
                 QStringLiteral("Starting RTSP handshake failed: Error 10060"));
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-stages/end")), 15000);
        const QJsonObject end = QJsonDocument::fromJson(
            m_fake->bodyFor(QStringLiteral("/api/sessions/s-stages/end"))).object();
        QVERIFY(!end.contains(QStringLiteral("port_test")));
        client.session()->attachSession(nullptr);
        delete engine;
    }

    void aRetriedPreStreamEndCarriesTheSamePortTest()
    {
        // ADR-0104: the End's first POST fails, so it is retried from the disk outbox - by the same
        // client, and by a fresh client after a restart - and every attempt carries the same result.
        const QString outboxFile =
            QDir(m_dir->path()).filePath(QStringLiteral("end-outbox/s-stages.json"));
        const QJsonObject expected {
            { QStringLiteral("outcome"), QStringLiteral("failed") },
            { QStringLiteral("failed_mask"), 16 },
        };
        const QString endPath = QStringLiteral("/api/sessions/s-stages/end");

        {
            auto* engine = new FakeEngineSession;
            SeatHubClient client;
            client.session()->attachSession(engine);
            beginStagedSession(client);
            QVERIFY(!QTest::currentTestFailed());
            client.teardown()->setVerifyIntervalMs(1);
            client.teardown()->setTeardownGraceMs(1);
            // The server has not seen the session end, so only the saved End can confirm it.
            m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("ACTIVE"));
            m_fake->answerEnd(0);  // the control plane is unreachable for every attempt below

            seathub::PortTestRelay::publish(1u, 0x10u);
            emit engine->stageFailed(QStringLiteral("RTSP handshake"), 10060,
                                     QStringLiteral("TCP 48010"));

            QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(outboxFile), 15000);
            // The same client retries it from the outbox: wait for a second attempt.
            QTRY_VERIFY_WITH_TIMEOUT(m_fake->bodiesFor(endPath).size() >= 2, 20000);
            QVERIFY(client.hasSavedEnd());
            for (const QByteArray& body : m_fake->bodiesFor(endPath)) {
                QCOMPARE(QJsonDocument::fromJson(body).object()
                             .value(QStringLiteral("port_test")).toObject(),
                         expected);
            }
            {
                QFile file(outboxFile);
                QVERIFY(file.open(QIODevice::ReadOnly));
                const QJsonObject report = QJsonDocument::fromJson(file.readAll()).object()
                                               .value(QStringLiteral("report")).toObject();
                QCOMPARE(report.value(QStringLiteral("port_test")).toObject(), expected);
            }
            client.session()->attachSession(nullptr);
            delete engine;
        }

        // The restart: the old client is gone, so only the fresh client on the same outbox
        // directory can re-send the saved record. Its fake answers End 200 by default.
        SeatHubClient restarted;
        restarted.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(restarted, 90);
        QVERIFY(!QTest::currentTestFailed());
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(outboxFile), 15000);
        const QList<QByteArray> bodies = m_fake->bodiesFor(endPath);
        // reachHome() armed the restarted client with a fresh fake control plane, so this history
        // holds only what the restarted client sent: the re-sent End.
        QVERIFY(!bodies.isEmpty());
        for (const QByteArray& body : bodies) {
            QCOMPARE(QJsonDocument::fromJson(body).object()
                         .value(QStringLiteral("port_test")).toObject(),
                     expected);
        }
    }

    void aRetriedEndWithoutAPortTestIsRetriedWithoutTheKey()
    {
        // An End whose Play ran no port test, and an old outbox entry written before ADR-0104, both
        // read back and are re-sent with no `port_test` key at all.
        const QString outboxDir = QDir(m_dir->path()).filePath(QStringLiteral("end-outbox"));
        const QString outboxFile = QDir(outboxDir).filePath(QStringLiteral("s-old.json"));
        QVERIFY(QDir().mkpath(outboxDir));
        {
            QFile file(outboxFile);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write(QJsonDocument(QJsonObject{
                { QStringLiteral("account_id"),
                  QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e") },
                { QStringLiteral("session_id"), QStringLiteral("s-old") },
                { QStringLiteral("failed"), true },
                { QStringLiteral("report"), QJsonObject{
                    { QStringLiteral("stage"), QStringLiteral("connecting") },
                    { QStringLiteral("failing_ports"), QStringLiteral("TCP 48010") },
                    { QStringLiteral("attempt_step"), QStringLiteral("engine_connect") },
                } },
            }).toJson(QJsonDocument::Compact));
        }

        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(outboxFile), 15000);
        const QJsonObject end = QJsonDocument::fromJson(
            m_fake->bodyFor(QStringLiteral("/api/sessions/s-old/end"))).object();
        QCOMPARE(end.value(QStringLiteral("failed")).toBool(), true);
        QCOMPARE(end.value(QStringLiteral("failing_ports")).toString(), QStringLiteral("TCP 48010"));
        QVERIFY(!end.contains(QStringLiteral("port_test")));
    }

    void aSeatHubOwnPreStreamFailureKeepsSeatHubCopy()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);

        emit client.pairing()->pairingFailed(
            SeatHubFailure::local(QStringLiteral("The rig didn't finish connecting. Try again.")));
        QVERIFY(client.connectFailed());
        QVERIFY(!client.stalledReasonPlain());
        QVERIFY(!client.stalledReasonText().isEmpty());

        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("CANCELLED"),
                              QStringLiteral("CONNECT_FAILED"), 0, QStringLiteral("rig"),
                              QStringLiteral("SH-4F7KQ2"));
        const QString rigSentence = mapEndBlame(QStringLiteral("rig"), QString()).error;
        QTRY_COMPARE_WITH_TIMEOUT(client.stalledReasonText(), rigSentence.toHtmlEscaped(), 15000);
        QVERIFY(!client.stalledReasonPlain());
    }

    void aDeliberateQuitStillEndsWithoutAnError()
    {
        auto* engine = new FakeEngineSession;
        SeatHubClient client;
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 90, 80);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-live"), QStringLiteral("COMPLETED"),
                              QStringLiteral("CUSTOMER_ENDED"));

        emitConnectionTerminated(0); // ML_ERROR_GRACEFUL_TERMINATION: Ctrl+Alt+Shift+Q
        emit engine->readyForDeletion();

        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-live/end")), 15000);
        QVERIFY(client.failure().isEmpty());
        QVERIFY(!client.connectFailed());
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-live/end")), 1);
    }

    void aSecondEndSourceAfterAnEngineEndQueuesNoSecondIntent()
    {
        auto* engine = new FakeEngineSession;
        SeatHubClient client;
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 90, 80);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-live"), QStringLiteral("COMPLETED"),
                              QStringLiteral("HOST_LOST"));

        emitConnectionTerminated(-102);
        emit engine->displayLaunchError(QStringLiteral("Connection terminated"));
        emit engine->readyForDeletion();
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-live/end")), 15000);

        // A server-terminal read and a repeat ready-for-deletion arrive after the engine's end.
        SessionInfo over = sessionIn(QStringLiteral("COMPLETED"), QStringLiteral("s-live"));
        over.endReason = QStringLiteral("HOST_LOST");
        report(client, over);
        emit engine->readyForDeletion();
        QTest::qWait(300);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-live/end")), 1);
    }

    void aFrozenPictureStartsNoSeatHubTimerOrEnd()
    {
        auto* engine = new FakeEngineSession;
        SeatHubClient client;
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 90, 80);
        QVERIFY(!QTest::currentTestFailed());

        // No frame statistics ever arrive; SeatHub owns no freeze deadline, so nothing interrupts
        // the engine, ends the session or starts a reconnect.
        QTest::qWait(500);
        QCOMPARE(engine->interrupts.load(), 0);
        QCOMPARE(client.appState(), QStringLiteral("streaming"));
        QVERIFY(!m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-live/end")));
        emit engine->readyForDeletion();
    }

    // --- the start-of-stream hint (SC13, ADR-0190 AD-7) -----------------------------------------

    /// ADR-0190 AD-7 (supersedes ADR-0172): the facade never turns the hint on, at the stream's
    /// start, during it, or at its end. The compositor's own hint API stays for other callers and
    /// is asserted by its own suite; this is the facade's negative pin.
    void theStartHintNeverShowsDuringAStream()
    {
        auto* engine = new FakeEngineSession;
        SeatHubClient client;
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 90, 80);
        QVERIFY(!QTest::currentTestFailed());

        QVERIFY(!client.hud()->compositor().isStartHintActive());
        client.hud()->tick();
        QVERIFY(!client.hud()->compositor().isStartHintActive());

        emit engine->sessionFinished(0);
        QVERIFY(!client.hud()->compositor().isStartHintActive());

        client.session()->attachSession(nullptr);
        delete engine;
    }

    // -----------------------------------------------------------------------------------------
    // T063 / ADR-0105: the stall window rides the sampler's thread, never the facade's.
    // -----------------------------------------------------------------------------------------

    void emptyWindowsThenARollupRecordOneStallWhileTheMainThreadIsHeld()
    {
        // 503 keeps the capsule on disk, so the entry can be read back after the delivery attempt.
        m_evidenceStatusAtArm = 503;
        auto* engine = new FakeEngineSession;
        SeatHubClient client;
        WalletTicks ticks;
        client.setSamplerWindowMsForTests(40);
        beginStreaming(client, engine, &ticks, 90, 80);
        QVERIFY(!QTest::currentTestFailed());
        QVERIFY(settleIntoTheStream(client, &ticks));
        const int before = m_fake->countOfPathEndingWith(QStringLiteral("/evidence"));

        // From here this thread runs no event loop - the state it is in during a real stream - so
        // only the sampler's own thread can record the stall and start the delivery.
        QThread::msleep(220); // several full windows with no sample
        feedOneSample(client); // the first non-empty rollup follows
        QVERIFY2(waitWithoutTheEventLoop([&]() {
                     return !evidenceEntries(QStringLiteral("stall_window")).isEmpty()
                         && m_fake->countOfPathEndingWith(QStringLiteral("/evidence")) > before;
                 }),
                 "the stall must be on disk and delivered while the main thread is held");

        const QList<QJsonObject> stalls = evidenceEntries(QStringLiteral("stall_window"));
        QCOMPARE(stalls.size(), 1);
        const int windows = stalls.first().value(QStringLiteral("windows")).toInt();
        QVERIFY2(windows >= 2, "consecutive empty windows coalesce into one entry");
        QCOMPARE(stalls.first().value(QStringLiteral("duration_ms")).toInt(), windows * 40);

        QThread::msleep(100);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/evidence")), before + 1);
        const QList<QByteArray> sent =
            m_fake->bodiesFor(QStringLiteral("/api/sessions/s-live/evidence"));
        QVERIFY(!sent.isEmpty());
        QVERIFY(sent.last().contains("stall_window"));

        endStreaming(client, engine);
    }

    void stoppingAfterEmptyWindowsOnlyKeepsThePendingStallInThatPlaysCapsule()
    {
        m_evidenceStatusAtArm = 503;
        auto* engine = new FakeEngineSession;
        SeatHubClient client;
        WalletTicks ticks;
        client.setSamplerWindowMsForTests(40);
        beginStreaming(client, engine, &ticks, 90, 80);
        QVERIFY(!QTest::currentTestFailed());
        QVERIFY(settleIntoTheStream(client, &ticks));

        QThread::msleep(220); // empty windows only: no non-empty rollup ever follows
        QVERIFY(evidenceEntries(QStringLiteral("stall_window")).isEmpty());

        emit engine->sessionFinished(0);
        emit engine->readyForDeletion();

        // finishPlay recorded the pending stall before it closed the capsule.
        const QList<QJsonObject> stalls = evidenceEntries(QStringLiteral("stall_window"));
        QCOMPARE(stalls.size(), 1);
        const int windows = stalls.first().value(QStringLiteral("windows")).toInt();
        QVERIFY(windows >= 2);
        QCOMPARE(stalls.first().value(QStringLiteral("duration_ms")).toInt(), windows * 40);

        endStreaming(client, engine);
    }

    void anEarlierPlaysStallNeverAppearsInALaterPlaysCapsule()
    {
        m_evidenceStatusAtArm = 503;
        auto* first = new FakeEngineSession;
        SeatHubClient client;
        WalletTicks ticks;
        client.setSamplerWindowMsForTests(40);
        beginStreaming(client, first, &ticks, 90, 80);
        QVERIFY(!QTest::currentTestFailed());
        QVERIFY(settleIntoTheStream(client, &ticks));
        QThread::msleep(220);
        emit first->sessionFinished(0);
        emit first->readyForDeletion();
        QCOMPARE(evidenceEntries(QStringLiteral("stall_window")).size(), 1);
        endStreaming(client, first);

        // A second Play, with a window too long to end during the test: no empty window, no stall.
        client.setSamplerWindowMsForTests(60000);
        auto* second = new FakeEngineSession;
        client.session()->attachSession(second);
        client.beginSession(QStringLiteral("s-live-2"));
        emit second->connectionStarted();
        QCOMPARE(client.appState(), QStringLiteral("streaming"));
        QThread::msleep(150);
        emit second->sessionFinished(0);
        emit second->readyForDeletion();

        // Read each capsule apart: the stall is in the first Play's capsule and not in the second's.
        QMap<QString, QStringList> kindsBySession;
        const QDir dir(m_dir->path() + QStringLiteral("/evidence-journal"));
        for (const QString& name : dir.entryList({QStringLiteral("evj-*.json")}, QDir::Files)) {
            QFile file(dir.filePath(name));
            QVERIFY(file.open(QIODevice::ReadOnly));
            const QJsonObject capsule = QJsonDocument::fromJson(file.readAll()).object();
            for (const QJsonValue& entry : capsule.value(QStringLiteral("entries")).toArray()) {
                kindsBySession[capsule.value(QStringLiteral("session_id")).toString()]
                    << entry.toObject().value(QStringLiteral("kind")).toString();
            }
        }
        QVERIFY2(kindsBySession.contains(QStringLiteral("s-live-2")),
                 "the later Play has a capsule, so the absence below is not vacuous");
        QVERIFY(kindsBySession.value(QStringLiteral("s-live")).contains(QStringLiteral("stall_window")));
        QVERIFY(!kindsBySession.value(QStringLiteral("s-live-2")).contains(QStringLiteral("stall_window")));

        endStreaming(client, second);
    }

    // T063 / ADR-0105: a capsule exists only while a Play is open.
    void nothingIsRecordedWhileIdle()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        QThread::msleep(100);
        const QDir dir(m_dir->path() + QStringLiteral("/evidence-journal"));
        QVERIFY2(dir.entryList({QStringLiteral("evj-*.json")}, QDir::Files).isEmpty(),
                 "no Play is open, so no capsule may exist");
    }

    // T063 / ADR-0105: a conclusive port test and the engine stage failure reach the capsule as
    // closed values only; the address, port text and a sentinel path never do.
    void aPreStreamFailureRecordsClosedEvidenceAndNoSentinel()
    {
        m_evidenceStatusAtArm = 503;
        auto* engine = new FakeEngineSession;
        SeatHubClient client;
        client.session()->attachSession(engine);
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("CANCELLED"));

        seathub::PortTestRelay::publish(1u, 0x10u);
        emit engine->stageStarting(QStringLiteral("RTSP handshake"));
        emit engine->stageFailed(QStringLiteral("RTSP handshake"), 10060,
                                 QStringLiteral("TCP 48010 at 203.0.113.9 C:\\Users\\sentinel"));

        QVERIFY(!evidenceEntries(QStringLiteral("engine_failure")).isEmpty());
        QVERIFY(!evidenceEntries(QStringLiteral("port_test")).isEmpty());

        const QDir dir(m_dir->path() + QStringLiteral("/evidence-journal"));
        for (const QString& name : dir.entryList({QStringLiteral("evj-*.json")}, QDir::Files)) {
            QFile file(dir.filePath(name));
            QVERIFY(file.open(QIODevice::ReadOnly));
            const QByteArray raw = file.readAll();
            QVERIFY(!raw.contains("203.0.113.9"));
            QVERIFY(!raw.contains("sentinel"));
            QVERIFY(!raw.contains("48010"));
        }
        client.session()->attachSession(nullptr);
        delete engine;
    }

    // T063 / ADR-0105: an offline delivery keeps the capsule; it never reaches the customer.
    void anOfflineDeliveryKeepsTheCapsule()
    {
        m_evidenceStatusAtArm = 503;
        auto* engine = new FakeEngineSession;
        SeatHubClient client;
        client.session()->attachSession(engine);
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("CANCELLED"));
        emit engine->stageStarting(QStringLiteral("RTSP handshake"));
        emit engine->stageFailed(QStringLiteral("RTSP handshake"), 10060, QString());

        QTRY_VERIFY_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/evidence")) >= 1, 10000);
        QVERIFY2(!evidenceEntries().isEmpty(), "a 503 answer keeps the entries on disk");
        client.session()->attachSession(nullptr);
        delete engine;
    }

    // T063 / ADR-0105: a capsule belongs to the account that played it. Another account's capsule is
    // neither sent nor dropped by the current account, and goes out when its own account is current.
    void aCapsuleOfAnotherAccountWaitsForThatAccount()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        plantCapsule(QStringLiteral("s-old-a"), accountAId());
        plantCapsule(QStringLiteral("s-old-b"), accountBId());
        QVERIFY(!QTest::currentTestFailed());
        QVERIFY(capsuleOnDisk(QStringLiteral("s-old-a")));
        QVERIFY(capsuleOnDisk(QStringLiteral("s-old-b")));

        QMetaObject::invokeMethod(&client, "onNetworkBack");
        QTRY_VERIFY_WITH_TIMEOUT(!capsuleOnDisk(QStringLiteral("s-old-a")), 15000);
        QTest::qWait(500);
        QVERIFY(m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-old-a/evidence")));
        QVERIFY2(!m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-old-b/evidence")),
                 "account A must never send account B's capsule");
        QVERIFY2(capsuleOnDisk(QStringLiteral("s-old-b")), "account A must never drop B's capsule");
        QCOMPARE(evidenceEntries(QStringLiteral("stall_window")).size(), 1);

        // B signs in: its own capsule is now the one that goes out, under B's own token.
        client.signOut();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("signed_out"), 15000);
        m_fake->answerMe(200, QByteArrayLiteral(
            "{\"id\":\"77777777-7777-7777-7777-777777777777\",\"display_name\":\"Omar\","
            "\"username\":\"omar\",\"email\":\"omar@example.com\",\"phone_e164\":\"+962790000001\","
            "\"role\":\"customer\",\"signup_stage\":\"complete\",\"email_verified\":true,"
            "\"phone_verified\":true,\"created_at\":\"2026-09-01T00:00:00Z\"}"));
        m_fake->answerWallet(200, walletBody(45));
        m_fake->answerLogin(200, QByteArrayLiteral("{\"access_token\":\"sb_at_for_b\"}"));
        client.signInWithPassword(QStringLiteral("omar@example.com"), QStringLiteral("irrelevant"));
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);

        QTRY_VERIFY_WITH_TIMEOUT(!capsuleOnDisk(QStringLiteral("s-old-b")), 15000);
        QVERIFY(m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-old-b/evidence")));
        QCOMPARE(m_fake->authorizationFor(QStringLiteral("/api/sessions/s-old-b/evidence")),
                 QByteArrayLiteral("Bearer sb_at_for_b"));
    }

    // T063 / ADR-0105: an offline delivery keeps the capsule; a network return then sends it once.
    void aNetworkReturnDrainsAnOfflineCapsuleExactlyOnce()
    {
        const QString path = QStringLiteral("/api/sessions/s-offline/evidence");
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        m_fake->answerEvidence(0, QByteArray()); // transport failure
        plantCapsule(QStringLiteral("s-offline"), accountAId());
        QVERIFY(!QTest::currentTestFailed());

        QMetaObject::invokeMethod(&client, "onNetworkBack");
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->requestPaths().count(path) >= 1, 15000);
        QTest::qWait(200);
        QVERIFY2(capsuleOnDisk(QStringLiteral("s-offline")), "a transport failure keeps the capsule");

        m_fake->answerEvidence(200);
        QMetaObject::invokeMethod(&client, "onNetworkBack");
        QTRY_VERIFY_WITH_TIMEOUT(!capsuleOnDisk(QStringLiteral("s-offline")), 15000);

        // Delivered: nothing is sent again, not by a second trigger and not by the retry timer.
        const int delivered = m_fake->requestPaths().count(path);
        QMetaObject::invokeMethod(&client, "onNetworkBack");
        QTest::qWait(3500);
        QCOMPARE(m_fake->requestPaths().count(path), delivered);
    }

    // T063 / ADR-0105: with no network-return hint at all, the End outbox's paced timer drains it.
    void theRetryTimerDrainsAnOfflineCapsuleExactlyOnce()
    {
        const QString path = QStringLiteral("/api/sessions/s-timer/evidence");
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        m_fake->answerEvidence(503);
        plantCapsule(QStringLiteral("s-timer"), accountAId());
        QVERIFY(!QTest::currentTestFailed());

        QMetaObject::invokeMethod(&client, "onNetworkBack");
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->requestPaths().count(path) >= 1, 15000);
        QTest::qWait(200);
        QVERIFY2(capsuleOnDisk(QStringLiteral("s-timer")), "a 5xx answer keeps the capsule");

        m_fake->answerEvidence(200);
        QTRY_VERIFY_WITH_TIMEOUT(!capsuleOnDisk(QStringLiteral("s-timer")), 20000);
        const int delivered = m_fake->requestPaths().count(path);
        QTest::qWait(3500);
        QCOMPARE(m_fake->requestPaths().count(path), delivered);
    }

    // ADR-0107: evidence capsules are a covered upload. With reporting off nothing is posted and the
    // capsule stays pending; sign-in (a functional call) is unaffected; switching it on sends it.
    void aCapsuleStaysPendingWhileReportingIsOffAndIsSentWhenItIsSwitchedOn()
    {
        const QString path = QStringLiteral("/api/sessions/s-consent/evidence");
        reporting_consent_store::Record record;
        record.recorded = true;
        record.send = false;
        record.noticeVersion = reporting_consent_store::kCurrentNoticeVersion;
        ReportingConsent::setStateForTests(true, record);

        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90); // sign-in, /api/me and the wallet still work with reporting off
        QVERIFY(!QTest::currentTestFailed());
        QVERIFY(m_fake->requestPaths().contains(QStringLiteral("/api/me")));
        m_fake->answerEvidence(200);
        plantCapsule(QStringLiteral("s-consent"), accountAId());
        QVERIFY(!QTest::currentTestFailed());

        QMetaObject::invokeMethod(&client, "onNetworkBack");
        QTest::qWait(500);
        QCOMPARE(m_fake->requestPaths().count(path), 0);
        QVERIFY2(capsuleOnDisk(QStringLiteral("s-consent")), "a capsule stays pending while off");

        record.send = true;
        ReportingConsent::setStateForTests(true, record);
        QMetaObject::invokeMethod(&client, "onNetworkBack");
        // The answer deletes the capsule on the network thread within a millisecond or two. Polling
        // capsuleOnDisk() opens that file, and Windows refuses the delete while it is open, which
        // left the capsule behind and made the client send it a second time. Let the post and its
        // answer settle before the first poll.
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->requestPaths().count(path), 1, 15000);
        QTest::qWait(300);
        QTRY_VERIFY_WITH_TIMEOUT(!capsuleOnDisk(QStringLiteral("s-consent")), 15000);
        QCOMPARE(m_fake->requestPaths().count(path), 1);
    }

    // ADR-0107: the quality outbox sends nothing while off, keeps its files, and a switch-off in the
    // middle of a drain stops the rest of the chain at once.
    void theQualityOutboxSendsNothingWhileReportingIsOffAndKeepsItsFiles()
    {
        const QString account = QStringLiteral("6f1c6f5e-3a1e-4b1e-9f2e-0f1a2b3c4d5e");
        QualityOutbox outbox;
        outbox.setDirectory(m_dir->path() + QStringLiteral("/quality-consent"));
        outbox.put(QStringLiteral("aaaaaaaa-1111-1111-1111-111111111111"), account,
                   QJsonObject{ { QStringLiteral("rtt_ms"), 12 } });
        outbox.put(QStringLiteral("bbbbbbbb-2222-2222-2222-222222222222"), account,
                   QJsonObject{ { QStringLiteral("rtt_ms"), 14 } });

        reporting_consent_store::Record record;
        record.recorded = true;
        record.send = false;
        record.noticeVersion = reporting_consent_store::kCurrentNoticeVersion;
        ReportingConsent::setStateForTests(true, record);

        int posts = 0;
        bool switchOffAfterFirst = false;
        const auto post = [&](const QString&, const QJsonObject&, ControlPlaneClient::Callback callback) {
            ++posts;
            if (switchOffAfterFirst) {
                reporting_consent_store::Record off = record;
                off.send = false;
                ReportingConsent::setStateForTests(true, off);
            }
            ControlPlaneResult delivered;
            delivered.ok = true;
            delivered.statusCode = 200;
            callback(delivered);
        };

        outbox.drain(QStringLiteral("gen-1"), account, post);
        QCOMPARE(posts, 0);
        QVERIFY2(outbox.hasQueuedReports(), "off: the files stay queued");

        record.send = true;
        ReportingConsent::setStateForTests(true, record);
        switchOffAfterFirst = true;
        outbox.drain(QStringLiteral("gen-1"), account, post);
        QCOMPARE(posts, 1); // the second file is not sent once the choice flips mid-drain
        QVERIFY2(outbox.hasQueuedReports(), "the unsent file is still queued");

        switchOffAfterFirst = false;
        record.send = true;
        ReportingConsent::setStateForTests(true, record);
        outbox.drain(QStringLiteral("gen-1"), account, post);
        QCOMPARE(posts, 2);
        QVERIFY(!outbox.hasQueuedReports());
    }

    // T023 / R4: a diagnostic line held (spooled) while account A was signed in must not reach Sentry
    // under account B after sign-out and sign-in. Real SeatHubTelemetry identity and real LogShipper;
    // the hand-off is the same seam the tests around it read (sentry-native is not initialised in this
    // suite), and it records which account the telemetry facade names at the moment of hand-off.
    void aLineHeldAcrossSignOutIsNotShippedUnderTheNextAccount()
    {
        QTemporaryDir spool;
        QMutex mutex;
        QList<ShippedLine> records;
        QStringList usersAtHandOff;
        const qint64 droppedBefore = LogShipper::instance().droppedAccountCount();
        reporting_consent_store::Record record;
        record.recorded = true;
        record.send = true;
        record.noticeVersion = reporting_consent_store::kCurrentNoticeVersion;
        ReportingConsent::setStateForTests(true, record);
        LogShipper::instance().setSpoolDirectoryForTests(spool.path());
        LogShipper::instance().start([&](const ShippedLine& line) {
            QMutexLocker lock(&mutex);
            records.append(line);
            usersAtHandOff.append(SeatHubTelemetry::currentUserId());
            return true;
        });
        StopShipperOnScopeExit guard;
        const auto handedOver = [&](const QString& body) {
            QMutexLocker lock(&mutex);
            for (const ShippedLine& line : records) {
                if (line.body == body) return true;
            }
            return false;
        };

        SeatHubTelemetry::setUser(accountAId());
        LogShipper::instance().setCanShip(false); // this suite has logs disabled; the test owns it
        SeatHubTelemetry::emitDiagnostic(QStringLiteral("held.line"), LogLevel::Info, {{"k", "v"}});
        LogShipper::instance().drainBeforeSignOut(); // the line is now spooled under account A
        QVERIFY(!handedOver(QStringLiteral("held.line")));

        SeatHubTelemetry::clearUser();
        SeatHubTelemetry::setUser(accountBId());
        LogShipper::instance().setCanShip(true);
        SeatHubTelemetry::emitDiagnostic(QStringLiteral("b.line"), LogLevel::Info, {{"k", "v"}});
        QTRY_VERIFY_WITH_TIMEOUT(handedOver(QStringLiteral("b.line")), 10000);
        LogShipper::instance().drainBeforeSignOut();

        QVERIFY2(!handedOver(QStringLiteral("held.line")),
                 "account A's held line must not be shipped while account B is signed in");
        QMutexLocker lock(&mutex);
        for (const QString& user : usersAtHandOff) QCOMPARE(user, accountBId());
        for (const ShippedLine& line : records) QCOMPARE(line.accountId, accountBId());
        QCOMPARE(LogShipper::instance().droppedAccountCount() - droppedBefore, qint64(1));
    }

    // The same account signing back in still ships what it held.
    void aLineHeldAcrossSignOutShipsWhenTheSameAccountSignsBackIn()
    {
        QTemporaryDir spool;
        QMutex mutex;
        QList<ShippedLine> records;
        const qint64 droppedBefore = LogShipper::instance().droppedAccountCount();
        reporting_consent_store::Record record;
        record.recorded = true;
        record.send = true;
        record.noticeVersion = reporting_consent_store::kCurrentNoticeVersion;
        ReportingConsent::setStateForTests(true, record);
        LogShipper::instance().setSpoolDirectoryForTests(spool.path());
        LogShipper::instance().start([&](const ShippedLine& line) {
            QMutexLocker lock(&mutex);
            records.append(line);
            return true;
        });
        StopShipperOnScopeExit guard;

        SeatHubTelemetry::setUser(accountAId());
        LogShipper::instance().setCanShip(false);
        SeatHubTelemetry::emitDiagnostic(QStringLiteral("held.line"), LogLevel::Info, {{"k", "v"}});
        LogShipper::instance().drainBeforeSignOut();

        SeatHubTelemetry::clearUser();
        SeatHubTelemetry::setUser(accountAId());
        LogShipper::instance().setCanShip(true);
        QTRY_VERIFY_WITH_TIMEOUT(
            [&]() {
                QMutexLocker lock(&mutex);
                for (const ShippedLine& line : records) {
                    if (line.body == QLatin1String("held.line")) return true;
                }
                return false;
            }(),
            10000);
        QMutexLocker lock(&mutex);
        QCOMPARE(records.first().accountId, accountAId());
        QCOMPARE(LogShipper::instance().droppedAccountCount() - droppedBefore, qint64(0));
    }

    // T095 / SC19: the quality rollup reaches the hand-off through the production chain only - the
    // facade's stats tap, the real sampler (real clock, 40 ms window), SeatHubTelemetry, the LogTee and
    // the process-wide LogShipper - with no prebuilt rollup injected. The hand-off here is the same
    // seam every other test in this file reads; it sees the line exactly as it would leave the machine.
    void facadeQualityDeliveryUsesProductionShipper()
    {
        QTemporaryDir spool;
        QMutex mutex;
        QList<ShippedLine> records;
        QStringList usersAtRollup;
        const QString utf8Secret = QStringLiteral("rig-secret-ß-م");
        LogShipper::instance().setSpoolDirectoryForTests(spool.path());
        const auto startShipper = [&]() {
            LogShipper::instance().start([&](const ShippedLine& line) {
                QMutexLocker lock(&mutex);
                records.append(line);
                if (line.body == QLatin1String("stream.rollup")) {
                    usersAtRollup.append(SeatHubTelemetry::currentUserId());
                }
                return true;
            });
        };
        const auto named = [&](const QString& body) {
            QMutexLocker lock(&mutex);
            QList<ShippedLine> result;
            for (const ShippedLine& line : records) {
                if (line.body == body) result.append(line);
            }
            return result;
        };
        const auto feedRendered = [](SeatHubClient& client, const char* text) {
            SDL_Surface* surface = OsdCompositor::rasterize(Overlay::OverlayDebug, text, true,
                                                             SDL_Color{255, 255, 255, 255},
                                                             &client.hud()->compositor());
            if (surface) SDL_FreeSurface(surface);
        };
        const auto finishPlay = [&](SeatHubClient& client, FakeEngineSession* engine, int summaries) {
            emit engine->sessionFinished(0);
            emit engine->readyForDeletion();
            QTRY_COMPARE_WITH_TIMEOUT(named(QStringLiteral("play.summary")).size(), summaries, 10000);
            LogShipper::instance().drainBeforeSignOut();
            endStreaming(client, engine);
        };
        startShipper();
        LogShipper::instance().setCanShip(true);
        StopShipperOnScopeExit guard;

        // Play 1 - complete windows: the observed rendered rate and latency are carried, the engine
        // rates nobody reported are absent (not zero), and a genuine observed 0 fps is present.
        {
            auto* engine = new FakeEngineSession;
            SeatHubClient client;
            WalletTicks ticks;
            client.setSamplerWindowMsForTests(40);
            beginStreaming(client, engine, &ticks, 90, 80);
            QVERIFY(!QTest::currentTestFailed());
            QVERIFY(settleIntoTheStream(client, &ticks));
            LogShipper::instance().setCanShip(true); // sign-in recomputed it; the test owns it here
            LogShipper::instance().setRedactions({utf8Secret}); // and it resets the redaction list

            qInfo().noquote() << QStringLiteral("ملاحظة ") + utf8Secret;
            feedRendered(client, "Rendering frame rate: 59.00 FPS\nAverage network latency: 23 ms (variance: 1 ms)");
            QTRY_VERIFY_WITH_TIMEOUT(!named(QStringLiteral("stream.rollup")).isEmpty(), 10000);
            const ShippedLine complete = named(QStringLiteral("stream.rollup")).first();
            QVERIFY(complete.diagnostic);
            QCOMPARE(complete.sessionId, QStringLiteral("s-live"));
            QCOMPARE(complete.attrs.value(QStringLiteral("partial")).toBool(), false);
            QVERIFY(complete.attrs.value(QStringLiteral("n")).toInt() >= 1);
            QCOMPARE(complete.attrs.value(QStringLiteral("fps_avg")).toDouble(), 59.0);
            QVERIFY(!complete.attrs.contains(QStringLiteral("incoming_fps_avg")));
            QVERIFY(!complete.attrs.contains(QStringLiteral("decoded_fps_avg")));
            QCOMPARE(complete.attrs.value(QStringLiteral("recent_n")).toInt(), 1);
            QVERIFY(complete.attrs.contains(QStringLiteral("last_sample_age_ms")));
            QCOMPARE(usersAtRollup.first(), accountAId());

            feedRendered(client, "Rendering frame rate: 0.00 FPS\nAverage network latency: 23 ms (variance: 1 ms)");
            QTRY_VERIFY_WITH_TIMEOUT(
                [&]() {
                    for (const ShippedLine& line : named(QStringLiteral("stream.rollup"))) {
                        if (line.attrs.contains(QStringLiteral("fps_avg"))
                            && line.attrs.value(QStringLiteral("fps_avg")).toDouble() == 0.0) {
                            return true;
                        }
                    }
                    return false;
                }(),
                10000);
            for (const ShippedLine& line : named(QStringLiteral("stream.rollup"))) {
                QVERIFY(!line.attrs.contains(QStringLiteral("incoming_fps_avg")));
                QVERIFY(!line.attrs.contains(QStringLiteral("decoded_fps_avg")));
            }
            finishPlay(client, engine, 1);
        }

        // UTF-8 redaction reaches the production chain: the body loses the secret, the rest survives.
        {
            QMutexLocker lock(&mutex);
            bool sawArabic = false;
            for (const ShippedLine& line : records) {
                QVERIFY2(!line.body.contains(utf8Secret), qPrintable(line.body));
                if (line.body.contains(QStringLiteral("ملاحظة"))) sawArabic = true;
            }
            QVERIFY2(sawArabic, "the Arabic text around the redacted value still ships");
        }
        LogShipper::instance().clearRedactions();

        // Play 2 - finish: a window cut short by the end ships once as a partial rollup, ahead of the
        // Play summary (flush ordering), with the same session and account.
        const int rollupsBefore = named(QStringLiteral("stream.rollup")).size();
        {
            // The first client's destructor stopped the shipper (its quit-time drain); start it again.
            startShipper();
            auto* engine = new FakeEngineSession;
            SeatHubClient client;
            WalletTicks ticks;
            client.setSamplerWindowMsForTests(60000);
            beginStreaming(client, engine, &ticks, 90, 80);
            QVERIFY(!QTest::currentTestFailed());
            QVERIFY(settleIntoTheStream(client, &ticks));
            LogShipper::instance().setCanShip(true);
            feedRendered(client, "Rendering frame rate: 58.00 FPS\nAverage network latency: 23 ms (variance: 1 ms)");
            QTest::qWait(50);
            finishPlay(client, engine, 2);
        }
        // The first Play's own summary is already in the list, so the second sits after it.
        const QList<ShippedLine> rollups = named(QStringLiteral("stream.rollup"));
        QCOMPARE(rollups.size(), rollupsBefore + 1);
        const ShippedLine partial = rollups.last();
        QCOMPARE(partial.attrs.value(QStringLiteral("partial")).toBool(), true);
        QCOMPARE(partial.attrs.value(QStringLiteral("fps_avg")).toDouble(), 58.0);
        QCOMPARE(partial.sessionId, QStringLiteral("s-live"));
        QCOMPARE(usersAtRollup.last(), accountAId());
        {
            QMutexLocker lock(&mutex);
            int lastRollup = -1;
            int lastSummary = -1;
            for (int i = 0; i < records.size(); ++i) {
                if (records.at(i).body == QLatin1String("stream.rollup")) lastRollup = i;
                if (records.at(i).body == QLatin1String("play.summary")) lastSummary = i;
            }
            QVERIFY2(lastRollup >= 0 && lastRollup < lastSummary,
                     "the finish rollup is handed over before the Play summary");
        }

        // Account and Play replacement inside one client: A signs out, B signs in, and a new Play
        // starts. Every rollup handed over after the switch carries B and the new Play's session id;
        // none of them is attributed to A or to the previous Play.
        {
            startShipper(); // the previous client's destructor stopped the shipper
            const int rollupsBeforeSwitch = named(QStringLiteral("stream.rollup")).size();
            const int summariesBeforeSwitch = named(QStringLiteral("play.summary")).size();
            auto* engine = new FakeEngineSession;
            SeatHubClient client;
            WalletTicks ticks;
            client.setSamplerWindowMsForTests(40);
            reachHome(client, 90);
            QVERIFY(!QTest::currentTestFailed());
            QCOMPARE(SeatHubTelemetry::currentUserId(), accountAId());
            client.signOut();
            QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("signed_out"), 15000);
            m_fake->answerMe(200, QByteArrayLiteral(
                "{\"id\":\"77777777-7777-7777-7777-777777777777\",\"display_name\":\"Omar\","
                "\"username\":\"omar\",\"email\":\"omar@example.com\",\"phone_e164\":\"+962790000001\","
                "\"role\":\"customer\",\"signup_stage\":\"complete\",\"email_verified\":true,"
                "\"phone_verified\":true,\"created_at\":\"2026-09-01T00:00:00Z\"}"));
            m_fake->answerWallet(200, walletBody(90));
            m_fake->answerLogin(200, QByteArrayLiteral("{\"access_token\":\"sb_at_for_b\"}"));
            client.signInWithPassword(QStringLiteral("omar@example.com"), QStringLiteral("irrelevant"));
            QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
            QTRY_COMPARE_WITH_TIMEOUT(SeatHubTelemetry::currentUserId(), accountBId(), 15000);

            client.session()->attachSession(engine);
            m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                       QStringLiteral("SH-2K2XQ1")));
            m_fake->answerWallet(200, walletBody(80));
            connect(client.liveness(), &LivenessTimer::walletRead, &client,
                    [&ticks](qint64 minutes) {
                        ticks.lastBalance.store(minutes);
                        ticks.read.fetch_add(1);
                    },
                    Qt::DirectConnection);
            connect(client.liveness(), &LivenessTimer::walletReadFailed, &client,
                    [&ticks]() { ticks.failed.fetch_add(1); }, Qt::DirectConnection);
            client.beginSession(QStringLiteral("s-live-b"));
            emit engine->connectionStarted();
            QCOMPARE(client.appState(), QStringLiteral("streaming"));
            QVERIFY(settleIntoTheStream(client, &ticks));
            LogShipper::instance().setCanShip(true);
            feedRendered(client, "Rendering frame rate: 56.00 FPS\nAverage network latency: 23 ms (variance: 1 ms)");
            QTRY_VERIFY_WITH_TIMEOUT(named(QStringLiteral("stream.rollup")).size() > rollupsBeforeSwitch, 10000);
            finishPlay(client, engine, summariesBeforeSwitch + 1);

            const QList<ShippedLine> after = named(QStringLiteral("stream.rollup")).mid(rollupsBeforeSwitch);
            QVERIFY(!after.isEmpty());
            for (const ShippedLine& line : after) {
                QCOMPARE(line.sessionId, QStringLiteral("s-live-b"));
            }
            QMutexLocker lock(&mutex);
            QVERIFY(usersAtRollup.size() >= rollupsBeforeSwitch + after.size());
            for (int i = rollupsBeforeSwitch; i < usersAtRollup.size(); ++i) {
                QCOMPARE(usersAtRollup.at(i), accountBId());
            }
        }

        // Consent: with no choice recorded, and with the choice recorded Off, a Play's rollup is held
        // in the spool and never handed over. After a kill (a spool left by another process) and a
        // restart under consent it ships exactly once, and a further restart finds nothing to resend.
        for (int pass = 0; pass < 2; ++pass) {
            LogShipper::instance().stop();
            {
                QMutexLocker lock(&mutex);
                records.clear();
                usersAtRollup.clear();
            }
            reporting_consent_store::Record record;
            record.recorded = (pass == 1);
            record.send = false;
            record.noticeVersion = reporting_consent_store::kCurrentNoticeVersion;
            ReportingConsent::setStateForTests(true, record);
            startShipper();
            LogShipper::instance().setCanShip(true);

            auto* engine = new FakeEngineSession;
            SeatHubClient client;
            WalletTicks ticks;
            client.setSamplerWindowMsForTests(60000);
            beginStreaming(client, engine, &ticks, 90, 80);
            QVERIFY(!QTest::currentTestFailed());
            QVERIFY(settleIntoTheStream(client, &ticks));
            LogShipper::instance().setCanShip(true);
            feedRendered(client, "Rendering frame rate: 57.00 FPS\nAverage network latency: 23 ms (variance: 1 ms)");
            QTest::qWait(50);
            emit engine->sessionFinished(0);
            emit engine->readyForDeletion();
            QTRY_VERIFY_WITH_TIMEOUT(LogShipper::instance().backlogSpoolLines() >= 1, 10000);
            QTest::qWait(300);
            QCOMPARE(named(QStringLiteral("stream.rollup")).size(), 0);
            QCOMPARE(named(QStringLiteral("play.summary")).size(), 0);
            endStreaming(client, engine);

            LogShipper::instance().stop();
            QDir dir(spool.path());
            const QStringList files = dir.entryList({QStringLiteral("spool-*.jsonl")}, QDir::Files);
            QVERIFY(!files.isEmpty());
            for (const QString& file : files) {
                QVERIFY(QFile::rename(dir.filePath(file),
                                      dir.filePath(QStringLiteral("spool-2147%1-%2.jsonl").arg(pass).arg(file.size()))));
            }
            record.recorded = true;
            record.send = true;
            ReportingConsent::setStateForTests(true, record);
            startShipper();
            LogShipper::instance().setCanShip(true);
            QTRY_COMPARE_WITH_TIMEOUT(named(QStringLiteral("stream.rollup")).size(), 1, 10000);
            QCOMPARE(named(QStringLiteral("stream.rollup")).first().attrs.value(QStringLiteral("fps_avg")).toDouble(), 57.0);

            LogShipper::instance().stop();
            {
                QMutexLocker lock(&mutex);
                records.clear();
            }
            startShipper();
            LogShipper::instance().setCanShip(true);
            QTest::qWait(400);
            QCOMPARE(named(QStringLiteral("stream.rollup")).size(), 0);
        }
    }

    // T073 / ADR-0107 + ADR-0101: the held quality report is a covered upload at the IMMEDIATE send
    // boundary too. With reporting off, or no choice recorded, a Play whose stream produced stats and
    // whose End/teardown completed sends zero quality requests, yet the account-bound write-ahead file
    // stays on disk; switching reporting on sends it exactly once and only then removes the file.
    void qualityTeardownHonorsConsentOffAndNoChoice()
    {
        for (int pass = 0; pass < 2; ++pass) {
            const bool choiceRecorded = (pass == 1); // pass 0: no choice recorded, pass 1: recorded Off
            const QString sessionId = QStringLiteral("aaaaaaaa-c0c0-c0c0-c0c0-c0c0c0c0c0c%1").arg(pass);
            const QString qualityPath = QStringLiteral("/api/sessions/%1/quality").arg(sessionId);
            const QString endPath = QStringLiteral("/api/sessions/%1/end").arg(sessionId);
            const QString outboxPath =
                QDir(m_dir->path()).filePath(QStringLiteral("quality-outbox/%1.json").arg(sessionId));

            reporting_consent_store::Record record;
            record.recorded = choiceRecorded;
            record.send = false;
            record.noticeVersion = reporting_consent_store::kCurrentNoticeVersion;
            ReportingConsent::setStateForTests(true, record);

            SeatHubClient client;
            reachHome(client, 90);
            QVERIFY(!QTest::currentTestFailed());
            auto* engine = new FakeEngineSession;
            client.session()->attachSession(engine);
            client.teardown()->setVerifyIntervalMs(1);
            m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                       QStringLiteral("SH-2K2XQ1")));
            client.beginSession(sessionId);
            emit engine->connectionStarted();
            emitStatsBlock(42.0);

            QSignalSpy completed(client.teardown(), &TeardownController::teardownCompleted);
            emit engine->readyForDeletion();
            QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 15000);
            QTRY_VERIFY_WITH_TIMEOUT(m_fake->requestPaths().contains(endPath), 15000);
            QTest::qWait(500);
            QCOMPARE(m_fake->requestPaths().count(qualityPath), 0);

            QVERIFY2(QFile::exists(outboxPath), "the write-ahead report stays durable while off");
            {
                QFile file(outboxPath);
                QVERIFY(file.open(QIODevice::ReadOnly));
                const QJsonObject envelope = QJsonDocument::fromJson(file.readAll()).object();
                QCOMPARE(envelope.value(QStringLiteral("account_id")).toString(), accountAId());
                QCOMPARE(envelope.value(QStringLiteral("report")).toObject()
                             .value(QStringLiteral("rendered_fps")).toDouble(),
                         42.0);
            }

            record.recorded = true;
            record.send = true;
            ReportingConsent::setStateForTests(true, record);
            QMetaObject::invokeMethod(&client, "onNetworkBack");
            QTRY_COMPARE_WITH_TIMEOUT(m_fake->requestPaths().count(qualityPath), 1, 15000);
            QTest::qWait(300);
            QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(outboxPath), 15000);
            QTest::qWait(500);
            QCOMPARE(m_fake->requestPaths().count(qualityPath), 1);

            client.session()->attachSession(nullptr);
            delete engine;
        }
    }

    // T073 / ADR-0101 amendment 2026-10-19: the six stream-start fields (width, height, target_fps,
    // codec, hdr, configured_bitrate_kbps) survive parse, write-ahead, teardown, restart and replay
    // under their own Play and account; a Play with no start lines keeps them null (no borrowing from
    // the Play before it); a legacy file without them still drains; another account's file never does.
    void streamStartQualitySurvivesTeardownAndRestart()
    {
        const QString playA = QStringLiteral("aaaaaaaa-d1d1-d1d1-d1d1-d1d1d1d1d1d1");
        const QString playB = QStringLiteral("aaaaaaaa-d2d2-d2d2-d2d2-d2d2d2d2d2d2");
        const QString legacy = QStringLiteral("aaaaaaaa-d3d3-d3d3-d3d3-d3d3d3d3d3d3");
        const QString foreign = QStringLiteral("aaaaaaaa-d4d4-d4d4-d4d4-d4d4d4d4d4d4");
        const auto qualityPath = [](const QString& id) {
            return QStringLiteral("/api/sessions/%1/quality").arg(id);
        };
        const auto outboxPath = [this](const QString& id) {
            return QDir(m_dir->path()).filePath(QStringLiteral("quality-outbox/%1.json").arg(id));
        };
        const auto readEnvelope = [](const QString& path) {
            QFile file(path);
            return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object()
                                                  : QJsonObject();
        };
        const QStringList startKeys{ QStringLiteral("width"), QStringLiteral("height"),
                                     QStringLiteral("target_fps"), QStringLiteral("codec"),
                                     QStringLiteral("hdr"), QStringLiteral("configured_bitrate_kbps") };

        reporting_consent_store::Record record;
        record.recorded = true;
        record.send = false;
        record.noticeVersion = reporting_consent_store::kCurrentNoticeVersion;
        ReportingConsent::setStateForTests(true, record);

        {
            SeatHubClient client;
            reachHome(client, 90);
            QVERIFY(!QTest::currentTestFailed());
            auto* engine = new FakeEngineSession;
            client.session()->attachSession(engine);
            client.teardown()->setVerifyIntervalMs(1);
            m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                       QStringLiteral("SH-2K2XQ1")));

            // Play A: 1920x1080 at 60 FPS, HEVC 8-bit (0x0100), 20000 kbps configured.
            client.beginSession(playA);
            emit engine->connectionStarted();
            emitVideoStreamLine(1920, 1080, 60, 0x0100);
            emitVideoBitrateLine(20000);
            emitStatsBlock(55.0);

            // Play B replaces it and prints no start lines at all: nothing is borrowed from A.
            client.beginSession(playB);
            emitStatsBlock(33.0);

            emit client.teardown()->teardownCompleted(sessionIn(QStringLiteral("COMPLETED"), playA), playA);
            emit client.teardown()->teardownCompleted(sessionIn(QStringLiteral("COMPLETED"), playB), playB);
            QTest::qWait(500);
            QCOMPARE(m_fake->requestPaths().count(qualityPath(playA)), 0);
            QCOMPARE(m_fake->requestPaths().count(qualityPath(playB)), 0);

            QVERIFY(QFile::exists(outboxPath(playA)));
            QVERIFY(QFile::exists(outboxPath(playB)));
            const QJsonObject a = readEnvelope(outboxPath(playA));
            QCOMPARE(a.value(QStringLiteral("account_id")).toString(), accountAId());
            const QJsonObject reportA = a.value(QStringLiteral("report")).toObject();
            QCOMPARE(reportA.value(QStringLiteral("rendered_fps")).toDouble(), 55.0);
            QCOMPARE(reportA.value(QStringLiteral("width")).toInt(), 1920);
            QCOMPARE(reportA.value(QStringLiteral("height")).toInt(), 1080);
            QCOMPARE(reportA.value(QStringLiteral("target_fps")).toDouble(), 60.0);
            QCOMPARE(reportA.value(QStringLiteral("codec")).toString(), QStringLiteral("h265"));
            QVERIFY(reportA.value(QStringLiteral("hdr")).isBool());
            QCOMPARE(reportA.value(QStringLiteral("hdr")).toBool(), false);
            QCOMPARE(reportA.value(QStringLiteral("configured_bitrate_kbps")).toInt(), 20000);

            const QJsonObject reportB = readEnvelope(outboxPath(playB)).value(QStringLiteral("report")).toObject();
            QCOMPARE(reportB.value(QStringLiteral("rendered_fps")).toDouble(), 33.0);
            for (const QString& key : startKeys)
                QVERIFY2(reportB.value(key).isNull(), qPrintable(key + " must stay null for a Play with no start lines"));

            client.session()->attachSession(nullptr);
            delete engine;
        }

        // A legacy file (no start fields) and another account's file are planted beside the two.
        QualityOutbox planted;
        planted.setDirectory(QDir(m_dir->path()).filePath(QStringLiteral("quality-outbox")));
        planted.put(legacy, accountAId(), QJsonObject{ { QStringLiteral("rendered_fps"), 41.0 } });
        planted.put(foreign, QStringLiteral("99999999-9999-9999-9999-999999999999"),
                    QJsonObject{ { QStringLiteral("rendered_fps"), 22.0 } });

        // Restart: a new client, reporting now on. Each file is sent once, with its own payload.
        record.send = true;
        ReportingConsent::setStateForTests(true, record);
        SeatHubClient restarted;
        reachHome(restarted, 90);
        QVERIFY(!QTest::currentTestFailed());

        QTRY_COMPARE_WITH_TIMEOUT(m_fake->requestPaths().count(qualityPath(playA)), 1, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->requestPaths().count(qualityPath(playB)), 1, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->requestPaths().count(qualityPath(legacy)), 1, 15000);
        const QJsonObject sentA = QJsonDocument::fromJson(m_fake->bodyFor(qualityPath(playA))).object();
        QCOMPARE(sentA.value(QStringLiteral("width")).toInt(), 1920);
        QCOMPARE(sentA.value(QStringLiteral("height")).toInt(), 1080);
        QCOMPARE(sentA.value(QStringLiteral("target_fps")).toDouble(), 60.0);
        QCOMPARE(sentA.value(QStringLiteral("codec")).toString(), QStringLiteral("h265"));
        QCOMPARE(sentA.value(QStringLiteral("hdr")).toBool(true), false);
        QCOMPARE(sentA.value(QStringLiteral("configured_bitrate_kbps")).toInt(), 20000);
        const QJsonObject sentB = QJsonDocument::fromJson(m_fake->bodyFor(qualityPath(playB))).object();
        const QJsonObject sentLegacy = QJsonDocument::fromJson(m_fake->bodyFor(qualityPath(legacy))).object();
        for (const QString& key : startKeys) {
            QVERIFY2(sentB.value(key).isNull(), qPrintable(key + " must stay null in Play B's wire body"));
            // A legacy file never had the start keys: ADR-0101 treats omitted and null alike, and
            // either way no value may be borrowed from another Play.
            QVERIFY2(!sentLegacy.contains(key) || sentLegacy.value(key).isNull(),
                     qPrintable(key + " must stay unobserved for a legacy file"));
        }
        QCOMPARE(sentLegacy.value(QStringLiteral("rendered_fps")).toDouble(), 41.0);

        QTest::qWait(300);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(outboxPath(playA)), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(outboxPath(playB)), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(outboxPath(legacy)), 15000);
        QTest::qWait(500);
        QCOMPARE(m_fake->requestPaths().count(qualityPath(playA)), 1);
        QCOMPARE(m_fake->requestPaths().count(qualityPath(playB)), 1);
        QCOMPARE(m_fake->requestPaths().count(qualityPath(legacy)), 1);
        QCOMPARE(m_fake->requestPaths().count(qualityPath(foreign)), 0);
    }

    // T063 / ADR-0105: every End-outbox step is one closed log line; the payload, the retry and the
    // idempotence of the End itself are what they were.
    void theEndOutboxLogsPutDrainKeptAndDroppedAsClosedLines()
    {
        LogLineCapture log;
        const QString endPath = QStringLiteral("/api/sessions/s-stages/end");
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("CANCELLED"));
        m_fake->answerEnd(0);

        emit client.pairing()->pairingFailed(
            SeatHubFailure::local(QStringLiteral("The rig didn't finish connecting. Try again.")));
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->bodiesFor(endPath).size() >= 3, 30000);
        QVERIFY(client.hasSavedEnd());

        m_fake->answerEnd(404); // the server holds no such session: the record is done
        QTRY_VERIFY_WITH_TIMEOUT(!client.hasSavedEnd(), 30000);
        QTest::qWait(300);

        const QStringList lines = log.texts(QStringLiteral("seathub.end_outbox"));
        QVERIFY(!lines.isEmpty());
        for (const QString& line : lines) {
            QVERIFY2(outboxLineIsClosed(QStringLiteral("end_outbox"), line), qPrintable(line));
        }
        QVERIFY(lines.contains(QStringLiteral("end_outbox event=put answer=none session=s-stages count=1")));
        QVERIFY(lines.contains(QStringLiteral("end_outbox event=drain answer=none session=- count=1")));
        QVERIFY(lines.contains(
            QStringLiteral("end_outbox event=kept answer=transport session=s-stages count=1")));
        QVERIFY(lines.contains(
            QStringLiteral("end_outbox event=kept answer=404 session=s-stages count=1")));

        // Unchanged: every attempt carried the identical payload, and a finished End is never re-sent.
        const QList<QByteArray> bodies = m_fake->bodiesFor(endPath);
        for (const QByteArray& body : bodies) {
            QCOMPARE(body, bodies.first());
        }
        const int lineCount = lines.size();
        const int sends = bodies.size();
        QTest::qWait(3000);
        QCOMPARE(m_fake->bodiesFor(endPath).size(), sends);
        QCOMPARE(log.texts(QStringLiteral("seathub.end_outbox")).size(), lineCount);
    }

    /// G1 (Slice 3): a reply that resolved an End whose bytes the disk will not remove is never
    /// sent twice. Cleanup retries on the drain pace, Home stays ending until it succeeds, and the
    /// End POST count stays one.
    void aResolvedEndWhoseSiblingCleanupFailsIsNotSentTwiceAndRecovers()
    {
        const QString account = accountAId();
        const QString session = QStringLiteral("s-g1");
        const QString outboxDir = QDir(m_dir->path()).filePath(QStringLiteral("end-outbox"));
        QDir().mkpath(outboxDir);
        const QString rootPath = QDir(outboxDir).filePath(session + QStringLiteral(".json"));
        const QString protectedPath =
            QDir(outboxDir).filePath(session + QStringLiteral(".protected"));
        {
            QFile root(rootPath);
            QVERIFY(root.open(QIODevice::WriteOnly | QIODevice::Truncate));
            root.write(QStringLiteral(
                           "{\"account_id\":\"%1\",\"session_id\":\"%2\",\"failed\":false}")
                           .arg(account, session)
                           .toUtf8());
        }
        {
            QFile guarded(protectedPath);
            QVERIFY(guarded.open(QIODevice::WriteOnly | QIODevice::Truncate));
            guarded.write(
                QStringLiteral("{\"account_id\":\"%1\",\"session_id\":\"%2\",\"failed\":false,"
                               "\"delivery\":\"protected\",\"report\":{\"hold\":false}}")
                    .arg(account, session)
                    .toUtf8());
        }
        // Windows refuses this sibling's deletion while it is open, so the cleanup genuinely fails.
        QFile heldSibling(rootPath);
        QVERIFY(heldSibling.open(QIODevice::ReadOnly));

        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        const QString endPath = QStringLiteral("/api/sessions/s-g1/end-before-stream");
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->bodiesFor(endPath).size() == 1, 20000);
        QTest::qWait(300);
        QVERIFY2(QFile::exists(protectedPath), "a failed sibling cleanup keeps the winner");
        QVERIFY(QFile::exists(rootPath));
        QCOMPARE(client.homeStatus(), QStringLiteral("ending"));
        QVERIFY(client.hasSavedEnd());

        // One wake, no new answer: the resolved intent is cleaned up, never POSTed again.
        heldSibling.close();
        QVERIFY(QMetaObject::invokeMethod(&client, "onNetworkBack"));
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(protectedPath) && !QFile::exists(rootPath), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ready"), 15000);
        QVERIFY(!client.hasSavedEnd());
        QCOMPARE(m_fake->bodiesFor(endPath).size(), 1);
    }

    // CR-06/B3: a verify 404 keeps a newer End; a completed verify holds Home and Try again until
    // the newer record resolves. Both share one attached never-streamed setup.
    void attachNeverStreamedStagesForANewerEnd(SeatHubClient& client, FakeEngineSession*& engine)
    {
        engine = new FakeEngineSession;
        client.session()->attachSession(engine);
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);
        if (QTest::currentTestFailed()) {
            return;
        }
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("ACTIVE"));
        client.teardown()->setVerifyIntervalMs(1);
        client.teardown()->setTeardownGraceMs(1);
        client.beginSession(QStringLiteral("s-stages"));
        emit engine->displayLaunchError(QStringLiteral("boom"));
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("error"), 15000);
        client.dismissError();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.attachedSessionId(), QStringLiteral("s-stages"), 15000);
        // The 1 ms grace only forces the setup's own teardown to time out; once attached, the
        // verify below is held, so let the controller wait on it (LEARNINGS: a second verify
        // attempt needs a real grace).
        client.teardown()->setTeardownGraceMs(5000);
    }

    void aVerify404KeepsANewerEndAndShowsNoError()
    {
        const QString protectedPath =
            QDir(m_dir->path()).filePath(QStringLiteral("end-outbox/s-stages.protected"));
        SeatHubClient client;
        FakeEngineSession* engine = nullptr;
        attachNeverStreamedStagesForANewerEnd(client, engine);
        QVERIFY(!QTest::currentTestFailed());

        m_fake->answerEnd(
            200, QByteArrayLiteral("{\"id\":\"s-stages\",\"state\":\"ENDING\"}"));
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("COMPLETED"));
        m_fake->answerSessionBody(canonicalErrorBody(404, QStringLiteral("SH-0000A1")));
        m_fake->answerSessionReadStatus(404);
        m_fake->holdNextSessionGet();
        client.retry();
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->heldSessionGetCount(), 1, 30000);
        QTRY_VERIFY_WITH_TIMEOUT(!client.hasSavedEnd(), 15000);

        QByteArray replacementBytes;
        {
            EndOutbox writer(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")));
            EndReport report;
            report.hasHold = true;
            report.hold = true;
            EndOutbox::Entry saved;
            QVERIFY(writer.put(QStringLiteral("s-stages"), accountAId(), false, report,
                               EndDelivery::Protected, &saved));
            QFile writtenFile(protectedPath);
            QVERIFY(writtenFile.open(QIODevice::ReadOnly));
            replacementBytes = writtenFile.readAll();
        }
        m_fake->answerEnd(0);

        const int playsBefore = m_fake->countOfPathEndingWith(QStringLiteral("/api/sessions"));
        m_fake->releaseHeldSessionGetAt(0);
        QTest::qWait(500);
        QFile replacement(protectedPath);
        QVERIFY2(replacement.open(QIODevice::ReadOnly), "the newer record must survive the 404");
        QCOMPARE(replacement.readAll(), replacementBytes);
        QCOMPARE(client.homeStatus(), QStringLiteral("ending"));
        QVERIFY2(client.appState() != QStringLiteral("error"),
                 "a stale verify 404 must not raise the error screen");
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/sessions")), playsBefore);

        engine->deleteLater();
    }

    void aVerifiedEndDoesNotPlayPastANewerUnresolvedEnd()
    {
        const QString protectedPath =
            QDir(m_dir->path()).filePath(QStringLiteral("end-outbox/s-stages.protected"));
        SeatHubClient client;
        FakeEngineSession* engine = nullptr;
        attachNeverStreamedStagesForANewerEnd(client, engine);
        QVERIFY(!QTest::currentTestFailed());

        m_fake->answerEnd(
            200, QByteArrayLiteral("{\"id\":\"s-stages\",\"state\":\"ENDING\"}"));
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("COMPLETED"));
        m_fake->holdNextSessionGet();
        client.retry();
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->heldSessionGetCount(), 1, 30000);
        QTRY_VERIFY_WITH_TIMEOUT(!client.hasSavedEnd(), 15000);

        QByteArray replacementBytes;
        {
            EndOutbox writer(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")));
            EndReport report;
            report.hasHold = true;
            report.hold = true;
            EndOutbox::Entry saved;
            QVERIFY(writer.put(QStringLiteral("s-stages"), accountAId(), false, report,
                               EndDelivery::Protected, &saved));
            QFile writtenFile(protectedPath);
            QVERIFY(writtenFile.open(QIODevice::ReadOnly));
            replacementBytes = writtenFile.readAll();
        }
        m_fake->answerEnd(0);

        const int playsBefore = m_fake->countOfPathEndingWith(QStringLiteral("/api/sessions"));
        m_fake->releaseHeldSessionGetAt(0);
        QTest::qWait(500);
        QByteArray survived;
        {
            QFile replacement(protectedPath);
            QVERIFY2(replacement.open(QIODevice::ReadOnly),
                     "a completed verify must not delete a newer End");
            survived = replacement.readAll();
        }
        QCOMPARE(survived, replacementBytes);
        QCOMPARE(client.homeStatus(), QStringLiteral("ending"));
        QVERIFY2(client.retryBusy(), "Try again must keep waiting on the newer record");
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/sessions")), playsBefore);

        // The newer record's own drain answer resolves it; the wait then continues with one Play.
        m_fake->answerEnd(
            200, QByteArrayLiteral("{\"id\":\"s-stages\",\"state\":\"ENDING\"}"));
        QVERIFY(QMetaObject::invokeMethod(&client, "onNetworkBack"));
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/api/sessions")),
                                  playsBefore + 1, 30000);
        QTRY_VERIFY_WITH_TIMEOUT(!client.retryBusy(), 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(protectedPath), 15000);

        engine->deleteLater();
    }

    void aResolvedEndWhoseSiblingCleanupFailsRecoversOnTheTimer()
    {
        const QString account = accountAId();
        const QString session = QStringLiteral("s-g1");
        const QString outboxDir = QDir(m_dir->path()).filePath(QStringLiteral("end-outbox"));
        QDir().mkpath(outboxDir);
        const QString rootPath = QDir(outboxDir).filePath(session + QStringLiteral(".json"));
        const QString protectedPath =
            QDir(outboxDir).filePath(session + QStringLiteral(".protected"));
        {
            QFile root(rootPath);
            QVERIFY(root.open(QIODevice::WriteOnly | QIODevice::Truncate));
            root.write(QStringLiteral(
                           "{\"account_id\":\"%1\",\"session_id\":\"%2\",\"failed\":false}")
                           .arg(account, session)
                           .toUtf8());
        }
        {
            QFile guarded(protectedPath);
            QVERIFY(guarded.open(QIODevice::WriteOnly | QIODevice::Truncate));
            guarded.write(
                QStringLiteral("{\"account_id\":\"%1\",\"session_id\":\"%2\",\"failed\":false,"
                               "\"delivery\":\"protected\",\"report\":{\"hold\":false}}")
                    .arg(account, session)
                    .toUtf8());
        }
        QFile heldSibling(rootPath);
        QVERIFY(heldSibling.open(QIODevice::ReadOnly));

        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        const QString endPath = QStringLiteral("/api/sessions/s-g1/end-before-stream");
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->bodiesFor(endPath).size() == 1, 20000);
        QTest::qWait(300);
        QVERIFY2(QFile::exists(protectedPath), "a failed sibling cleanup keeps the winner");
        QVERIFY(QFile::exists(rootPath));
        QCOMPARE(client.homeStatus(), QStringLiteral("ending"));

        // CR-07: no manual wake. The pending cleanup must arm its own paced retry.
        heldSibling.close();
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(protectedPath) && !QFile::exists(rootPath),
                                 25000);
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ready"), 15000);
        QVERIFY(!client.hasSavedEnd());
        QCOMPARE(m_fake->bodiesFor(endPath).size(), 1);
    }

    void aProtectedRecordWithAStrayMarkerReplaysOnTheGuardedRoute()
    {
        // CR-08 post-code pin (LEARNINGS 107): the reader decides the route from `delivery`, never
        // from stray legacy markers. A `.protected` record with only report markers must replay on
        // the guarded route with a clean body.
        const QString session = QStringLiteral("s-pin");
        const QString outboxDir = QDir(m_dir->path()).filePath(QStringLiteral("end-outbox"));
        QDir().mkpath(outboxDir);
        QJsonObject report;
        report.insert(QStringLiteral("hold"), false);
        report.insert(QStringLiteral("active_end_confirmed"), true);
        report.insert(QStringLiteral("hold_minimum_disclosed"), true);
        QJsonObject entry;
        entry.insert(QStringLiteral("account_id"), accountAId());
        entry.insert(QStringLiteral("session_id"), session);
        entry.insert(QStringLiteral("failed"), false);
        entry.insert(QStringLiteral("report"), report);
        const QString path = QDir(outboxDir).filePath(session + QStringLiteral(".protected"));
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write(QJsonDocument(entry).toJson(QJsonDocument::Compact));
        }

        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        m_fake->answerEnd(
            200, QByteArrayLiteral("{\"id\":\"s-pin\",\"state\":\"CANCELLED\"}"));
        client.retryNow();
        const QString protectedPath =
            QStringLiteral("/api/sessions/s-pin/end-before-stream");
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(protectedPath), 1, 20000);
        const QByteArray body = QByteArray(m_fake->bodyFor(protectedPath));
        QVERIFY2(!body.contains(QByteArrayLiteral("active_end_confirmed")),
                 "a stray marker must not reach the guarded body");
        QVERIFY2(!body.contains(QByteArrayLiteral("hold_minimum_disclosed")),
                 "a stray marker must not reach the guarded body");
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/sessions/s-pin/end")), 0);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(path), 15000);
    }

    /// E-01 (Slice 3): an attached pre-stream End whose save fails is remembered and retried byte
    /// for byte through the same route, with the outbox's own dropped line at both attempts and the
    /// predecessor's bytes untouched.
    void anAttachedPreStreamEndThatCannotBeSavedIsRememberedAndRetried()
    {
        LogLineCapture log;
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        const QString session = QStringLiteral("s-stages");
        const QString endPath = QStringLiteral("/api/sessions/s-stages/end");
        const QString outboxDir = QDir(m_dir->path()).filePath(QStringLiteral("end-outbox"));
        QDir().mkpath(outboxDir);
        const QString predecessor = QDir(outboxDir).filePath(session + QStringLiteral(".json"));
        const QByteArray predecessorBytes =
            QStringLiteral("{\"account_id\":\"%1\",\"session_id\":\"%2\",\"failed\":true,"
                           "\"report\":{\"stage\":\"older-record\"}}")
                .arg(accountAId(), session)
                .toUtf8();
        {
            QFile seed(predecessor);
            QVERIFY(seed.open(QIODevice::WriteOnly | QIODevice::Truncate));
            seed.write(predecessorBytes);
        }
        // Held without share-delete for the duration, so every save attempt for this session fails.
        QFile held(predecessor);
        QVERIFY(held.open(QIODevice::ReadOnly));

        m_fake->answerEnd(0); // a transport failure: the first attempt is kept and paced
        client.interrupt();
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->bodiesFor(endPath).size() >= 2, 30000);

        const QString dropped =
            QStringLiteral("end_outbox event=dropped answer=none session=s-stages count=1");
        const QStringList lines = log.texts(QStringLiteral("seathub.end_outbox"));
        QVERIFY2(lines.contains(dropped), "each failed save attempt logs its own dropped line");
        QCOMPARE(lines.count(dropped), 2);

        // The predecessor is untouched and the retry carries exactly the first body.
        {
            QFile after(predecessor);
            QVERIFY(after.open(QIODevice::ReadOnly));
            QCOMPARE(after.readAll(), predecessorBytes);
        }
        const QList<QByteArray> bodies = m_fake->bodiesFor(endPath);
        QCOMPARE(bodies.size(), 2);
        QCOMPARE(bodies.at(1), bodies.at(0));
        QVERIFY2(!bodies.at(1).contains(QByteArrayLiteral("older-record")),
                 "the retry must carry the new intent, never the older record");
        held.close();
    }

    /// CR-05 (r3 B2): a volatile intent accepted by its POST proves nothing about the durable
    /// record it shadowed. Only the authenticated owned read may retire that exact predecessor,
    /// and it must stay the capture's subject on later drains - never become a POST again.
    void anAcceptedVolatileEndRetiresOnlyItsCapturedPredecessor()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        const QString session = QStringLiteral("s-stages");
        const QString endPath = QStringLiteral("/api/sessions/s-stages/end");
        const QString outboxDir = QDir(m_dir->path()).filePath(QStringLiteral("end-outbox"));
        QDir().mkpath(outboxDir);
        const QString predecessor = QDir(outboxDir).filePath(session + QStringLiteral(".json"));
        const QByteArray predecessorBytes =
            QStringLiteral("{\"account_id\":\"%1\",\"session_id\":\"%2\",\"failed\":true,"
                           "\"report\":{\"stage\":\"older-record\"}}")
                .arg(accountAId(), session)
                .toUtf8();
        {
            QFile seed(predecessor);
            QVERIFY(seed.open(QIODevice::WriteOnly | QIODevice::Truncate));
            seed.write(predecessorBytes);
        }
        QFile held(predecessor);
        QVERIFY(held.open(QIODevice::ReadOnly));

        // Hold the first send open, choose the retry's answers, then release it as a transport
        // failure. The retry gets the matching ENDING answer, so the volatile intent is accepted
        // while its save is still blocked by the held file.
        m_fake->holdEndOccurrence(1);
        m_fake->answerEnd(0);
        client.interrupt();
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->heldEndCount(), 1, 30000);
        m_fake->queueEnd(200, QByteArrayLiteral("{\"id\":\"s-stages\",\"state\":\"ENDING\"}"));
        m_fake->answerSession(session, QStringLiteral("ACTIVE"));
        m_fake->holdNextSessionGet();
        m_fake->releaseHeldEndAt(0);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->heldSessionGetCount(), 1, 30000);
        QCOMPARE(m_fake->heldSessionGetPath(0), QStringLiteral("/api/sessions/s-stages"));

        const int bodiesAtAcceptance = m_fake->bodiesFor(endPath).size();
        for (const QByteArray& body : m_fake->bodiesFor(endPath)) {
            QVERIFY2(!body.contains(QByteArrayLiteral("older-record")),
                     "the predecessor is never this run's POST");
        }

        // The read is inconclusive (ACTIVE). The capture stays and the next drain does a
        // cleanup-only owned read for it - no POST of the predecessor.
        m_fake->holdNextSessionGet();
        m_fake->releaseHeldSessionGetAt(0);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->heldSessionGetCount(), 2, 30000);
        QCOMPARE(m_fake->bodiesFor(endPath).size(), bodiesAtAcceptance);
        {
            QFile after(predecessor);
            QVERIFY(after.open(QIODevice::ReadOnly));
            QCOMPARE(after.readAll(), predecessorBytes);
        }

        // The conclusive read retires exactly the captured predecessor, and Home recovers.
        held.close();
        m_fake->answerSession(session, QStringLiteral("COMPLETED"));
        m_fake->releaseHeldSessionGetAt(1);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(predecessor), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ready"), 15000);
        QVERIFY(!client.hasSavedEnd());
        QCOMPARE(m_fake->bodiesFor(endPath).size(), bodiesAtAcceptance);
    }

    /// CR-05 (r3 B2): while the volatile intent's owned read is held, a replacement is written at
    /// the same path with different bytes and no live owner. The old proof may not rescan and
    /// retire the replacement.
    void aHeldVolatileProofNeverRetiresAReplacedPredecessor()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        const QString session = QStringLiteral("s-stages");
        const QString endPath = QStringLiteral("/api/sessions/s-stages/end");
        const QString outboxDir = QDir(m_dir->path()).filePath(QStringLiteral("end-outbox"));
        QDir().mkpath(outboxDir);
        const QString predecessor = QDir(outboxDir).filePath(session + QStringLiteral(".json"));
        const QByteArray predecessorBytes =
            QStringLiteral("{\"account_id\":\"%1\",\"session_id\":\"%2\",\"failed\":true,"
                           "\"report\":{\"stage\":\"older-record\"}}")
                .arg(accountAId(), session)
                .toUtf8();
        {
            QFile seed(predecessor);
            QVERIFY(seed.open(QIODevice::WriteOnly | QIODevice::Truncate));
            seed.write(predecessorBytes);
        }
        QFile held(predecessor);
        QVERIFY(held.open(QIODevice::ReadOnly));

        m_fake->holdEndOccurrence(1);
        m_fake->answerEnd(0);
        client.interrupt();
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->heldEndCount(), 1, 30000);
        m_fake->queueEnd(200, QByteArrayLiteral("{\"id\":\"s-stages\",\"state\":\"ENDING\"}"));
        m_fake->answerSessionReadStatus(404);
        m_fake->answerSessionBody(canonicalErrorBody(404, QStringLiteral("SH-0000A1")));
        m_fake->holdNextSessionGet();
        m_fake->releaseHeldEndAt(0);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->heldSessionGetCount(), 1, 30000);
        QCOMPARE(m_fake->heldSessionGetPath(0), QStringLiteral("/api/sessions/s-stages"));
        QCOMPARE(m_fake->heldSessionGetStatus(0), 404);

        // A replacement appears at the same path while the proof is in flight: different bytes,
        // no live owner (the direct writer never registers an intent).
        held.close();
        EndOutbox outbox(outboxDir);
        EndReport replacementReport;
        replacementReport.stage = QStringLiteral("replacement");
        EndOutbox::Entry written;
        QVERIFY(outbox.put(session, accountAId(), false, replacementReport, EndDelivery::Legacy,
                           &written));
        QByteArray replacementBytes;
        {
            QFile replacement(predecessor);
            QVERIFY(replacement.open(QIODevice::ReadOnly));
            replacementBytes = replacement.readAll();
        }
        QVERIFY(!replacementBytes.isEmpty());
        QVERIFY(replacementBytes != predecessorBytes);

        m_fake->releaseHeldSessionGetAt(0);
        QTest::qWait(600);
        QVERIFY2(QFile::exists(predecessor), "a replacement must survive the old proof");
        {
            QFile after(predecessor);
            QVERIFY(after.open(QIODevice::ReadOnly));
            QCOMPARE(after.readAll(), replacementBytes);
        }
    }

    /// CR-07 (r3 B2): the winner's acceptance must skip a same-byte sibling whose path owner
    /// changed since the send. The pre-engine Legacy write rewrites the root byte-identically
    /// under a new intent, which is exactly what a byte-only cleanup cannot see.
    void aSameByteSiblingRewrittenUnderANewOwnerSurvivesTheOldAcceptance()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        const QString session = QStringLiteral("s-stages");
        const QString rootPath =
            QDir(m_dir->path()).filePath(QStringLiteral("end-outbox/s-stages.json"));
        const QString winnerPath =
            QDir(m_dir->path()).filePath(QStringLiteral("end-outbox/s-stages.protected"));
        QDir().mkpath(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")));

        // The pre-engine Legacy writer's own report for this attempt.
        EndReport report;
        report.customerQuit = true;
        EndOutbox outbox(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")));
        QVERIFY(outbox.put(session, accountAId(), false, report, EndDelivery::Legacy));
        QVERIFY(outbox.put(session, accountAId(), false, report, EndDelivery::Protected));
        QByteArray rootBytes;
        {
            QFile root(rootPath);
            QVERIFY(root.open(QIODevice::ReadOnly));
            rootBytes = root.readAll();
        }
        QVERIFY(!rootBytes.isEmpty());

        const QString endPath = QStringLiteral("/api/sessions/s-stages/end-before-stream");
        const int first = m_fake->endRequestCount() + 1;
        m_fake->holdEndOccurrence(first);
        m_fake->holdEndOccurrence(first + 1);
        // Occurrence 1 (detached winner) is accepted; occurrence 2 (the root) stays pending.
        m_fake->queueEnd(200, QByteArrayLiteral("{\"id\":\"s-stages\",\"state\":\"CANCELLED\"}"));
        m_fake->queueEnd(200, QByteArrayLiteral("{\"status\":true}"));

        client.retryNow();
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->heldEndCount(), 1, 20000);

        // The pre-engine quit writes the same root bytes again under a new owner and sends it.
        client.interrupt();
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->heldEndCount(), 2, 20000);
        {
            QFile root(rootPath);
            QVERIFY(root.open(QIODevice::ReadOnly));
            QCOMPARE(root.readAll(), rootBytes);
        }

        // The old winner's acceptance retires only the winner; the root's owner changed since the
        // send, so the sibling skip leaves it alone for its own intent.
        m_fake->releaseHeldEndAt(0);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(winnerPath), 15000);
        QVERIFY2(QFile::exists(rootPath), "a sibling rewritten under a new owner must survive");
        {
            QFile root(rootPath);
            QVERIFY(root.open(QIODevice::ReadOnly));
            QCOMPARE(root.readAll(), rootBytes);
        }
        m_fake->releaseHeldEndAt(1);
    }

    /// Final review Blocker 1: the captured-predecessor cleanup read may not run while the
    /// volatile End is unsent or in flight. The volatile POST itself fails, is retried, and only
    /// its own acceptance may start the cleanup read for the record it shadows.
    void aFailedVolatileEndIsRetriedBeforeItsCapturedPredecessorIsRead()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        const QString session = QStringLiteral("s-stages");
        const QString endPath = QStringLiteral("/api/sessions/s-stages/end");
        const QString outboxDir = QDir(m_dir->path()).filePath(QStringLiteral("end-outbox"));
        QDir().mkpath(outboxDir);
        const QString predecessor = QDir(outboxDir).filePath(session + QStringLiteral(".json"));
        const QByteArray predecessorBytes =
            QStringLiteral("{\"account_id\":\"%1\",\"session_id\":\"%2\",\"failed\":true,"
                           "\"report\":{\"stage\":\"older-record\"}}")
                .arg(accountAId(), session)
                .toUtf8();
        {
            QFile seed(predecessor);
            QVERIFY(seed.open(QIODevice::WriteOnly | QIODevice::Truncate));
            seed.write(predecessorBytes);
        }
        // The held handle makes this run's own save fail, so its End is volatile; the durable
        // record it shadows is exactly the capture this test is about.
        QFile held(predecessor);
        QVERIFY(held.open(QIODevice::ReadOnly));

        // The volatile End's own POST fails at transport level. The drain must retry that POST
        // before it issues any session read: a cleanup read here would retire the very bytes the
        // retry still needs and would hide the retry behind a GET. The pairing poll's own read
        // (taken before the End exists) is the baseline.
        m_fake->answerEnd(0);
        const int sessionReadsBefore =
            m_fake->countOfPathEndingWith(QStringLiteral("/api/sessions/s-stages"));
        client.interrupt();
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->bodiesFor(endPath).size() >= 2, 30000);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/sessions/s-stages")),
                 sessionReadsBefore);

        // Accept the retry. That acceptance is the first event allowed to start the cleanup read,
        // and the read is held so the wire order is provable: the End POST, then the session GET.
        m_fake->answerEnd(200,
                          QByteArrayLiteral("{\"id\":\"s-stages\",\"state\":\"ENDING\"}"));
        m_fake->answerSession(session, QStringLiteral("COMPLETED"));
        m_fake->holdNextSessionGet();
        QVERIFY(QMetaObject::invokeMethod(&client, "onNetworkBack"));
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->bodiesFor(endPath).size() == 3
                                     || m_fake->heldSessionGetCount() > 0,
                                 15000);
        QVERIFY2(m_fake->bodiesFor(endPath).size() == 3,
                 "the captured predecessor was read before the volatile End was retried");
        for (const QByteArray& body : m_fake->bodiesFor(endPath)) {
            QVERIFY2(!body.contains(QByteArrayLiteral("older-record")),
                     "the predecessor is never this run's POST");
        }

        // The accepted retry's own cleanup read is the held GET. Close the held handle first so
        // its Windows removal can succeed, then prove the shadowed record retires.
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->heldSessionGetCount(), 1, 15000);
        held.close();
        m_fake->releaseHeldSessionGetAt(0);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(predecessor), 15000);
    }

    /// Final review Blocker 2: a sign-out ends the process's ownership of every End intent it
    /// held. The saved record is still replayed after signing back in, with no stale token.
    void aSavedEndSurvivesASignOutAndReSignIn()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        const QString endPath = QStringLiteral("/api/sessions/s-stages/end");
        const QString outboxFile =
            QDir(m_dir->path()).filePath(QStringLiteral("end-outbox/s-stages.json"));
        m_fake->answerEnd(0);
        client.interrupt();
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(outboxFile), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->bodiesFor(endPath).size(), 1, 15000);

        client.signOut();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("signed_out"), 15000);

        // The same account signs back in; its own record is still owed.
        m_fake->answerMe(200, accountBody());
        m_fake->answerWallet(200, walletBody(90));
        m_fake->answerLogin(200, QByteArrayLiteral("{\"access_token\":\"sb_at_for_a_again\"}"));
        m_fake->answerEnd(200,
                          QByteArrayLiteral("{\"id\":\"s-stages\",\"state\":\"CANCELLED\"}"));
        client.signInWithPassword(QStringLiteral("lina@example.com"), QStringLiteral("irrelevant"));
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("home"), 15000);
        QVERIFY(QMetaObject::invokeMethod(&client, "onNetworkBack"));

        QTRY_VERIFY_WITH_TIMEOUT(!client.hasSavedEnd(), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(outboxFile), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ready"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->bodiesFor(endPath).size(), 2, 15000);
    }

    /// Final review Blocker 4: the route saved with the intent is the one its confirmation must
    /// clear. A Protected volatile End confirmed by the server must stop being unconfirmed, even
    /// though the facade's generic `m_endDelivery` default is Legacy.
    void anUnwritablePreStreamEndClearsAfterTheEndIsConfirmed()
    {
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        client.session()->attachSession(engine);

        const QString session = QStringLiteral("s-stages");
        const QString endPath = QStringLiteral("/api/sessions/s-stages/end-before-stream");
        const QString blocker = QDir(m_dir->path()).filePath(QStringLiteral("blocked"));
        {
            QFile blockerFile(blocker);
            QVERIFY(blockerFile.open(QIODevice::WriteOnly | QIODevice::Truncate));
            blockerFile.write("not a directory");
        }
        client.setEndOutboxDirectory(QDir(blocker).filePath(QStringLiteral("end-outbox")));

        m_fake->answerEnd(200,
                          QByteArrayLiteral("{\"id\":\"s-stages\",\"state\":\"ENDING\"}"));
        m_fake->answerSession(session, QStringLiteral("CANCELLED"));
        client.teardown()->setVerifyIntervalMs(1);
        client.teardown()->setTeardownGraceMs(5000);

        // Blocker 4: the pre-Play End is captured with its own Protected delivery, but
        // `endAttachedSessionBeforePlay()` never sets `m_endDelivery`, so every clear site using
        // the member compares the confirmed intent against the attempt's default (Legacy) and
        // leaves the volatile record in place. A fresh Play must not stay blocked after the server
        // confirmed this End.
        client.retry();
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->endRequestCount(), 1, 15000);
        QTRY_VERIFY_WITH_TIMEOUT(!client.hasUnconfirmedEndForAccount(), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ready"), 15000);
        QCOMPARE(m_fake->countOfPathEndingWith(endPath), 1);
        endStreaming(client, engine);
    }

    /// Final review Major 7: the detached 404 owned read retires the winner and its superseded
    /// siblings only while the sibling still maps to the owner snapshot taken when the intent was
    /// sent. A sibling rewritten under a new owner must survive.
    void aDetached404ReadKeepsASiblingRewrittenUnderANewOwner()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        const QString session = QStringLiteral("s-stages");
        const QString rootPath =
            QDir(m_dir->path()).filePath(QStringLiteral("end-outbox/s-stages.json"));
        const QString winnerPath =
            QDir(m_dir->path()).filePath(QStringLiteral("end-outbox/s-stages.protected"));
        QDir().mkpath(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")));

        EndReport report;
        report.customerQuit = true;
        EndOutbox outbox(QDir(m_dir->path()).filePath(QStringLiteral("end-outbox")));
        QVERIFY(outbox.put(session, accountAId(), false, report, EndDelivery::Legacy));
        QVERIFY(outbox.put(session, accountAId(), false, report, EndDelivery::Protected));
        QByteArray rootBytes;
        {
            QFile root(rootPath);
            QVERIFY(root.open(QIODevice::ReadOnly));
            rootBytes = root.readAll();
        }
        QVERIFY(!rootBytes.isEmpty());

        // The detached winner's POST is answered 404, so its reconcile read is the only proof.
        m_fake->answerEnd(404);
        m_fake->answerSessionReadStatus(404);
        m_fake->answerSessionBody(canonicalErrorBody(404, QStringLiteral("SH-0000A1")));
        m_fake->holdNextSessionGet();
        client.retryNow();
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->heldSessionGetCount(), 1, 20000);
        QCOMPARE(m_fake->heldSessionGetPath(0), QStringLiteral("/api/sessions/s-stages"));

        // While the read is held, the pre-engine quit rewrites the root byte-identically under a
        // new owner. Its own End stays held so it cannot resolve first.
        m_fake->holdEndOccurrence(m_fake->endRequestCount() + 1);
        client.interrupt();
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->heldEndCount(), 1, 20000);
        {
            QFile root(rootPath);
            QVERIFY(root.open(QIODevice::ReadOnly));
            QCOMPARE(root.readAll(), rootBytes);
        }

        m_fake->releaseHeldSessionGetAt(0);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(winnerPath), 15000);
        QVERIFY2(QFile::exists(rootPath), "a sibling rewritten under a new owner must survive");
        {
            QFile root(rootPath);
            QVERIFY(root.open(QIODevice::ReadOnly));
            QCOMPARE(root.readAll(), rootBytes);
        }
        m_fake->releaseHeldEndAt(0);
    }

    void theEndOutboxLogsDeliveredAndAnUnreadableFileAsClosedLines()
    {
        LogLineCapture log;
        const QString endPath = QStringLiteral("/api/sessions/s-live/end");
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        const QString outboxDir = QDir(m_dir->path()).filePath(QStringLiteral("end-outbox"));
        QVERIFY(QDir().mkpath(outboxDir));
        {
            QFile file(QDir(outboxDir).filePath(QStringLiteral("s-live.json")));
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write(QJsonDocument(QJsonObject{
                { QStringLiteral("account_id"), accountAId() },
                { QStringLiteral("session_id"), QStringLiteral("s-live") },
                { QStringLiteral("failed"), false },
            }).toJson(QJsonDocument::Compact));
        }
        const QString junk = QDir(outboxDir).filePath(QStringLiteral("junk.json"));
        {
            QFile file(junk);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write("{not json");
        }
        m_fake->answerEnd(200);
        QMetaObject::invokeMethod(&client, "onNetworkBack");
        QTRY_VERIFY_WITH_TIMEOUT(!client.hasSavedEnd(), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("ready"), 15000);
        QTest::qWait(300);

        const QStringList lines = log.texts(QStringLiteral("seathub.end_outbox"));
        for (const QString& line : lines) {
            QVERIFY2(outboxLineIsClosed(QStringLiteral("end_outbox"), line), qPrintable(line));
        }
        QVERIFY(lines.contains(
            QStringLiteral("end_outbox event=delivered answer=2xx session=s-live count=1")));
        QVERIFY(lines.contains(QStringLiteral("end_outbox event=unreadable answer=none session=- count=1")));
        QVERIFY2(QFile::exists(junk), "an unreadable file is counted and logged, never deleted");
        QCOMPARE(m_fake->bodiesFor(endPath).size(), 1);
    }

    // T063 / ADR-0105: no log line the outbox, the quality outbox, the live-updates stream or the
    // facade writes carries an address, a Wi-Fi name, a path, a user name or a PIN, even when the
    // engine's own failure text is full of them.
    void noOutboxLogLineCarriesAnAddressNetworkNamePathUserOrPin()
    {
        LogLineCapture log;
        const QString endPath = QStringLiteral("/api/sessions/s-stages/end");
        m_evidenceStatusAtArm = 503;
        auto* engine = new FakeEngineSession;
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        client.session()->attachSession(engine);
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        client.teardown()->setVerifyIntervalMs(1);
        m_fake->answerSession(QStringLiteral("s-stages"), QStringLiteral("CANCELLED"));
        m_fake->answerEnd(0);
        m_fake->answerQuality(503);

        // A quality report and an unreadable file waiting in the quality outbox.
        QVERIFY(QDir(m_dir->path()).mkpath(QStringLiteral("quality-outbox")));
        {
            QJsonObject envelope;
            envelope.insert(QStringLiteral("account_id"), accountAId());
            envelope.insert(QStringLiteral("report"), QJsonObject{{QStringLiteral("rendered_fps"), 30.0}});
            QFile file(QDir(m_dir->path()).filePath(QStringLiteral("quality-outbox/s-q1.json")));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(QJsonDocument(envelope).toJson(QJsonDocument::Compact));
        }
        {
            QFile file(QDir(m_dir->path()).filePath(QStringLiteral("quality-outbox/junk.json")));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("{not json");
        }

        seathub::PortTestRelay::publish(1u, 0x10u);
        emit engine->stageStarting(QStringLiteral("RTSP handshake"));
        emit engine->stageFailed(
            QStringLiteral("RTSP handshake"), 10060,
            QStringLiteral("TCP 48010 at 203.0.113.9 on SentinelWifi-5G C:\\Users\\sentinel-user "
                           "PIN 4821 for lina lina@example.com +962790000000"));
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->bodiesFor(endPath).size() >= 2, 30000);
        QMetaObject::invokeMethod(&client, "onNetworkBack");
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-q1/quality")), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/evidence")) >= 1, 15000);
        QTest::qWait(300);

        const QStringList quality = log.texts(QStringLiteral("seathub.quality_outbox"));
        QVERIFY(!quality.isEmpty());
        for (const QString& line : quality) {
            QVERIFY2(outboxLineIsClosed(QStringLiteral("quality_outbox"), line), qPrintable(line));
        }
        const QStringList sentinels = {
            QStringLiteral("203.0.113.9"), QStringLiteral("sentinelwifi"), QStringLiteral("c:\\users"),
            QStringLiteral("sentinel"), QStringLiteral("4821"), QStringLiteral("48010"),
            QStringLiteral("lina"), QStringLiteral("example.com"), QStringLiteral("962790000"),
        };
        int checked = 0;
        for (const LogLineCapture::Line& line : log.all()) {
            if (!line.category.startsWith(QLatin1String("seathub."))) continue;
            ++checked;
            for (const QString& sentinel : sentinels) {
                QVERIFY2(!line.text.toLower().contains(sentinel),
                         qPrintable(line.category + QLatin1String(": ") + line.text));
            }
        }
        QVERIFY2(checked > 0, "the sentinel scan must have read log lines");

        client.session()->attachSession(nullptr);
        delete engine;
    }

    // T070 / A2 (P1 privacy): a diagnostic line the shipper has already checked against account A
    // must reach the SDK under A even when the account changes (another sign-in, or a sign-out -
    // the refused-restore path calls the same clearUser()) before the hand-off completes. The
    // answer is read from the log item the real SDK sent, not from the hand-off seam.
    void aHeldLineKeepsItsAccountOnTheSdkPayloadWhenTheAccountChanges_data()
    {
        QTest::addColumn<QString>("scenario");
        QTest::newRow("sign-in as another account") << QStringLiteral("switch");
        QTest::newRow("sign-out or refused restore") << QStringLiteral("clear");
    }

    void aHeldLineKeepsItsAccountOnTheSdkPayloadWhenTheAccountChanges()
    {
        QFETCH(QString, scenario);
        QString sentryDir = qEnvironmentVariable("SEATHUB_SENTRY_DIR");
        if (sentryDir.isEmpty()) {
            sentryDir = QDir(QCoreApplication::applicationDirPath())
                            .absoluteFilePath(QStringLiteral("../build/sentry-native-0.17.1/install"));
        }
        const QString handlerSource = sentryDir + QStringLiteral("/bin/crashpad_handler.exe");
        QVERIFY2(QFileInfo::exists(handlerSource), qPrintable(handlerSource));
        QTemporaryDir handlerDir;
        QTemporaryDir databaseDir;
        QTemporaryDir spoolDir;
        QVERIFY(handlerDir.isValid() && databaseDir.isValid() && spoolDir.isValid());
        const QString handler = handlerDir.filePath(QStringLiteral("crashpad_handler.exe"));
        QVERIFY(QFile::copy(handlerSource, handler));

        QTcpServer server;
        QList<QByteArray> envelopes;
        QVERIFY2(server.listen(QHostAddress::LocalHost, 0), "the fake Sentry listener must bind 127.0.0.1:0");
        account_race::collectEnvelopes(&server, &envelopes);
        const QString dsn = QStringLiteral("http://publickey@127.0.0.1:%1/1").arg(server.serverPort());

        QProcess child;
        child.setProcessChannelMode(QProcess::ForwardedChannels);
        child.start(QCoreApplication::applicationFilePath(),
                    { QString::fromLatin1(account_race::kChildFlag), scenario, dsn, databaseDir.path(),
                      handler, spoolDir.path(), accountAId(), accountBId() });
        QVERIFY(child.waitForStarted(10000));
        QTRY_VERIFY_WITH_TIMEOUT(child.state() == QProcess::NotRunning, 90000);
        QCOMPARE(child.exitStatus(), QProcess::NormalExit);
        QCOMPARE(child.exitCode(), 0);

        bool found = false;
        QString userId;
        const auto heldLineArrived = [&]() {
            found = false;
            userId.clear();
            for (const QByteArray& envelope : envelopes) {
                for (const account_race::LogItem& item : account_race::logItemsOf(envelope)) {
                    if (item.body != QLatin1String(account_race::kHeldBody)) continue;
                    found = true;
                    userId = item.attributes.value(QStringLiteral("user.id")).toObject()
                                 .value(QStringLiteral("value")).toString();
                }
            }
            return found;
        };
        QTRY_VERIFY_WITH_TIMEOUT(heldLineArrived(), 5000);
        QVERIFY2(found, "the held line must reach the SDK payload");
        QCOMPARE(userId, accountAId());
    }

    // --- v2.0 03-06 (REQ-CUST01): the startup outcomes, from the shared spec fixture ----------------
    //
    // `tests/fixtures/outcomes/startup-outcomes.json` is a byte copy of Seven Hills
    // `docs/spec/fixtures/outcomes/startup-outcomes.json`, which the server suite proves against its
    // real producers. A missing file fails here; it never skips.

    static QJsonObject startupOutcome(const QString& key)
    {
        const QString path = QFINDTESTDATA("fixtures/outcomes/startup-outcomes.json");
        QFile file(path);
        if (path.isEmpty() || !file.open(QIODevice::ReadOnly)) {
            return QJsonObject();
        }
        const QJsonArray all = QJsonDocument::fromJson(file.readAll()).object()
                                   .value(QStringLiteral("outcomes")).toArray();
        for (const QJsonValue& value : all) {
            if (value.toObject().value(QStringLiteral("key")).toString() == key) {
                return value.toObject();
            }
        }
        return QJsonObject();
    }

    static SessionInfo endedWaitFrom(const QJsonObject& outcome)
    {
        const QJsonObject body = outcome.value(QStringLiteral("body")).toObject();
        SessionInfo info;
        info.id = QStringLiteral("s-stages");
        info.state = body.value(QStringLiteral("state")).toString();
        info.endReason = body.value(QStringLiteral("end_reason")).toString();
        return info;
    }

    void theStartupOutcomeFixtureIsPresentAndComplete()
    {
        for (const char* key : {"RIG_RESET_FAILED", "STARTUP_UNAVAILABLE", "OPERATOR_REMOVED_WAIT",
                                "STARTUP_UNAVAILABLE_PLAY", "NO_HOST_AVAILABLE_PLAY", "WAITING"}) {
            QVERIFY2(!startupOutcome(QString::fromLatin1(key)).isEmpty(), key);
        }
    }

    void aWaitThatEndedShowsItsApprovedSentenceInBothLanguagesWithTheRightActions_data()
    {
        QTest::addColumn<QString>("key");
        QTest::newRow("PC problem, no other PC free") << "RIG_RESET_FAILED";
        QTest::newRow("cannot start a PC") << "STARTUP_UNAVAILABLE";
        QTest::newRow("removed by an operator") << "OPERATOR_REMOVED_WAIT";
    }

    void aWaitThatEndedShowsItsApprovedSentenceInBothLanguagesWithTheRightActions()
    {
        QFETCH(QString, key);
        const QJsonObject outcome = startupOutcome(key);
        QVERIFY2(!outcome.isEmpty(), "fixture entry missing");
        const QJsonObject copy = outcome.value(QStringLiteral("copy")).toObject();

        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        report(client, endedWaitFrom(outcome));

        QVERIFY(client.connectFailed());
        QCOMPARE(client.stalledReasonText(), copy.value(QStringLiteral("en_long")).toString());
        QCOMPARE(client.endReasonTextArabic(), copy.value(QStringLiteral("ar_long")).toString());
        QCOMPARE(client.contactSupportVisible(),
                 outcome.value(QStringLiteral("contact_support")).toBool());
        // The same reason reaches the Home line, in both languages.
        QCOMPARE(client.endReasonText(), copy.value(QStringLiteral("en_long")).toString());
    }

    void aPlayRefusedForStartupShowsTheApprovedSentenceInBothLanguagesWithoutContactSupport()
    {
        const QJsonObject outcome = startupOutcome(QStringLiteral("STARTUP_UNAVAILABLE_PLAY"));
        QVERIFY2(!outcome.isEmpty(), "fixture entry missing");
        const QJsonObject copy = outcome.value(QStringLiteral("copy")).toObject();
        const QJsonObject body = outcome.value(QStringLiteral("body")).toObject();

        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        // The 409 `error` is the production server's sentence (customer.py:700-702) and the fixture's
        // body carries it verbatim; the facade shows the server's text as sent.
        m_fake->answerPlay(409, playRefusalBody(body.value(QStringLiteral("error")).toString(),
                                                body.value(QStringLiteral("reference")).toString(),
                                                body.value(QStringLiteral("failure")).toString()));
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("refused"), 15000);
        QCOMPARE(client.failure().value(QStringLiteral("error")).toString(),
                 copy.value(QStringLiteral("en_long")).toString());
        QCOMPARE(client.endReasonTextArabic(), copy.value(QStringLiteral("ar_long")).toString());
        QVERIFY(!client.contactSupportVisible());
    }

    void aPlayRefusedForNoFreePcStaysTheBusyHomeStateWithNoFailedStartSentence()
    {
        const QJsonObject outcome = startupOutcome(QStringLiteral("NO_HOST_AVAILABLE_PLAY"));
        QVERIFY2(!outcome.isEmpty(), "fixture entry missing");
        const QJsonObject body = outcome.value(QStringLiteral("body")).toObject();

        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        m_fake->answerPlay(409, playRefusalBody(body.value(QStringLiteral("error")).toString(),
                                                body.value(QStringLiteral("reference")).toString(),
                                                body.value(QStringLiteral("failure")).toString()));
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("busy"), 15000);
        QVERIFY(client.failure().isEmpty());
        QVERIFY(client.endReasonTextArabic().isEmpty());
        QVERIFY(client.endReasonText().isEmpty());
        QVERIFY(!client.contactSupportVisible());
        // CUST-21: a Play refused for no free PC is the whole message - never a place line.
        QVERIFY(client.queuePlaceText().isEmpty());
        QVERIFY(client.queuePlaceTextArabic().isEmpty());
    }

    void aHostlessWaitShowsTheGettingReadyStageAndNoQueueInformation()
    {
        const QJsonObject outcome = startupOutcome(QStringLiteral("WAITING"));
        QVERIFY2(!outcome.isEmpty(), "fixture entry missing");

        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        report(client, endedWaitFrom(outcome));

        QCOMPARE(client.connectStage(), 1);
        QVERIFY(!client.connectFailed());
        QVERIFY(client.stalledReasonText().isEmpty());
        QVERIFY(client.endReasonTextArabic().isEmpty());
        QVERIFY(!client.contactSupportVisible());
        const QRegularExpression queueWords(
            QStringLiteral("position|in line|queue|ETA|\\d"), QRegularExpression::CaseInsensitiveOption);
        QVERIFY2(!queueWords.match(client.stageText()).hasMatch(), qPrintable(client.stageText()));
    }

    // CUST-21/ADR-0171: the place is the server's own, read from the latest answer, and shown in
    // both approved languages. It may fall (someone ahead started) or rise (an operator moved
    // someone ahead); the client keeps no ordering of its own and never caches a number.
    void aHostlessWaitShowsTheServersPlaceFromTheLatestAnswerInBothLanguages()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        SessionInfo wait = sessionIn(QStringLiteral("REQUESTED"), QStringLiteral("s-stages"));
        wait.queuePlace = 2;
        report(client, wait);
        QCOMPARE(client.queuePlaceText(), QStringLiteral("You are number 2 in line."));
        QCOMPARE(client.queuePlaceTextArabic(), QStringLiteral("أنت رقم 2 في قائمة الانتظار."));
        // The stage names progress only; the number is its own property (copy.md:666-669).
        QCOMPARE(client.stageText(), QStringLiteral("Preparing the rig"));

        // Someone ahead started: the next answer is one lower.
        wait.queuePlace = 1;
        report(client, wait);
        QCOMPARE(client.queuePlaceText(), QStringLiteral("You are number 1 in line."));
        QCOMPARE(client.queuePlaceTextArabic(), QStringLiteral("أنت رقم 1 في قائمة الانتظار."));

        // An operator move can raise it legitimately; the server's latest place wins.
        wait.queuePlace = 2;
        report(client, wait);
        QCOMPARE(client.queuePlaceText(), QStringLiteral("You are number 2 in line."));

        // A null place (the session left the live queue) clears both languages.
        wait.queuePlace = 0;
        report(client, wait);
        QVERIFY(client.queuePlaceText().isEmpty());
        QVERIFY(client.queuePlaceTextArabic().isEmpty());

        // An answer about a different session is not this session's to speak for.
        SessionInfo other = sessionIn(QStringLiteral("REQUESTED"), QStringLiteral("s-other"));
        other.queuePlace = 5;
        report(client, other);
        QVERIFY(client.queuePlaceText().isEmpty());
    }

    // copy.md:668-669: the line disappears the moment the session is assigned or ends.
    void thePlaceIsClearedWhenTheWaitEnds()
    {
        const QString line3 = QStringLiteral("You are number 3 in line.");

        // Assigned: the answer that carries the rig no longer carries a place.
        {
            freshCaseStorage();
            SeatHubClient client;
            beginStagedSession(client);
            QVERIFY(!QTest::currentTestFailed());
            SessionInfo wait = sessionIn(QStringLiteral("REQUESTED"), QStringLiteral("s-stages"));
            wait.queuePlace = 3;
            report(client, wait);
            QCOMPARE(client.queuePlaceText(), line3);
            report(client, sessionIn(QStringLiteral("READY"), QStringLiteral("s-stages")));
            QVERIFY(client.queuePlaceText().isEmpty());
            QVERIFY(client.queuePlaceTextArabic().isEmpty());
        }

        // Confirmed Cancel before the stream: the local stop takes the line with it.
        {
            freshCaseStorage();
            SeatHubClient client;
            beginStagedSession(client);
            QVERIFY(!QTest::currentTestFailed());
            SessionInfo wait = sessionIn(QStringLiteral("REQUESTED"), QStringLiteral("s-stages"));
            wait.queuePlace = 3;
            report(client, wait);
            QCOMPARE(client.queuePlaceText(), line3);
            client.interrupt();
            QVERIFY(client.queuePlaceText().isEmpty());
        }

        // A local wait-ending error: the pairing refusal is the only thing that stops connecting -
        // no session answer arrives, so only raiseConnectFailure()'s own clear can remove the
        // number (WR-02: the old FAILED-with-place-0 row cleared at the session answer first and
        // passed with the error-path clear deleted).
        {
            freshCaseStorage();
            SeatHubClient client;
            beginStagedSession(client);
            QVERIFY(!QTest::currentTestFailed());
            SessionInfo wait = sessionIn(QStringLiteral("REQUESTED"), QStringLiteral("s-stages"));
            wait.queuePlace = 3;
            report(client, wait);
            QCOMPARE(client.queuePlaceText(), line3);
            emit client.pairing()->pairingFailed(
                SeatHubFailure::local(QStringLiteral("The rig didn't finish connecting. Try again.")));
            QVERIFY(client.connectFailed());
            QVERIFY(client.queuePlaceText().isEmpty());
            QVERIFY(client.queuePlaceTextArabic().isEmpty());
        }

        // Another attempt never inherits the last one's place.
        {
            freshCaseStorage();
            SeatHubClient client;
            beginStagedSession(client);
            QVERIFY(!QTest::currentTestFailed());
            SessionInfo wait = sessionIn(QStringLiteral("REQUESTED"), QStringLiteral("s-stages"));
            wait.queuePlace = 3;
            report(client, wait);
            QCOMPARE(client.queuePlaceText(), line3);
            client.beginSession(QStringLiteral("s-stages"));
            QVERIFY(client.queuePlaceText().isEmpty());
            QVERIFY(client.queuePlaceTextArabic().isEmpty());
        }
    }

    // CR-01: authorization is the client's proof that the session has a pairing target - it has
    // left the queue. The number must go then, not at the next session answer (which pairing may
    // stop delivering), and a read already in flight must not put it back.
    void thePlaceIsClearedWhenAuthorizationConfirmsAssignment()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        SessionInfo wait = sessionIn(QStringLiteral("REQUESTED"), QStringLiteral("s-stages"));
        wait.queuePlace = 3;
        report(client, wait);
        QCOMPARE(client.queuePlaceText(), QStringLiteral("You are number 3 in line."));
        QCOMPARE(client.queuePlaceTextArabic(), QStringLiteral("أنت رقم 3 في قائمة الانتظار."));

        // A real authorization is served only for a session with a pairing target
        // (customer.py:1311-1328): the wait is over before any session reply has to arrive.
        emit client.pairing()->authorizationGranted();
        QVERIFY2(client.queuePlaceText().isEmpty(), "authorization must clear the place");
        QVERIFY(client.queuePlaceTextArabic().isEmpty());

        // A read issued before the assignment, arriving after the client knows, must not restore it.
        report(client, wait);
        QVERIFY2(client.queuePlaceText().isEmpty(), "a late positive must not restore the place");
        QVERIFY(client.queuePlaceTextArabic().isEmpty());

        // A new attempt starts a new wait: the reset reopens the latch (DeepSeek IN-R2-01).
        client.beginSession(QStringLiteral("s-stages"));
        SessionInfo next = sessionIn(QStringLiteral("PREPARING"), QStringLiteral("s-stages"));
        next.queuePlace = 2;
        report(client, next);
        QCOMPARE(client.queuePlaceText(), QStringLiteral("You are number 2 in line."));
    }

    // CR-01 (remaining), Sol R2: the single-OS attach keeps the session PREPARING and stamps
    // `started_at` without a queue place (lifecycle.py:815-829). That is an assignment, not a
    // lapsed wait, so the place goes then - before authorization - and a positive read issued
    // before the attach must not restore it.
    void aSingleOsAssignmentStopsThePlaceBeforeTheNextAnswer()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        SessionInfo wait = sessionIn(QStringLiteral("PREPARING"), QStringLiteral("s-stages"));
        wait.queuePlace = 3;
        report(client, wait);
        QCOMPARE(client.queuePlaceText(), QStringLiteral("You are number 3 in line."));
        QCOMPARE(client.queuePlaceTextArabic(), QStringLiteral("أنت رقم 3 في قائمة الانتظار."));

        SessionInfo assigned = sessionIn(QStringLiteral("PREPARING"), QStringLiteral("s-stages"));
        assigned.startedAt = QStringLiteral("2026-11-29T00:00:00Z");
        report(client, assigned);
        QVERIFY2(client.queuePlaceText().isEmpty(), "assignment must clear the place");
        QVERIFY(client.queuePlaceTextArabic().isEmpty());

        // A read issued before the attach, arriving after it: still no number.
        report(client, wait);
        QVERIFY2(client.queuePlaceText().isEmpty(), "a late positive must not restore the place");
        QVERIFY(client.queuePlaceTextArabic().isEmpty());
    }

    // CR-01: after a terminal answer the facade knows the wait is over. The controller already
    // drops reads once pairing finishes (pairing_controller.cpp:178-189,283); this pins the
    // facade's own guard, which is what a read already queued on the UI thread meets.
    void aTerminalAnswerKeepsThePlaceClearedAgainstALatePositive()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        SessionInfo wait = sessionIn(QStringLiteral("REQUESTED"), QStringLiteral("s-stages"));
        wait.queuePlace = 3;
        report(client, wait);
        QCOMPARE(client.queuePlaceText(), QStringLiteral("You are number 3 in line."));

        SessionInfo failed = sessionIn(QStringLiteral("FAILED"), QStringLiteral("s-stages"));
        failed.endReason = QStringLiteral("RIG_RESET_FAILED");
        report(client, failed);
        QVERIFY(client.connectFailed());
        QVERIFY(client.queuePlaceText().isEmpty());
        QVERIFY(client.queuePlaceTextArabic().isEmpty());

        report(client, wait);
        QVERIFY2(client.queuePlaceText().isEmpty(), "a late positive must stay cleared");
        QVERIFY(client.queuePlaceTextArabic().isEmpty());
    }

    void contactSupportOpensTheWebsiteHomeOnceAndNothingTheServerSent()
    {
        SeatHubClient client;
        QList<QUrl> opened;
        client.setUrlOpener([&opened](const QUrl& url) {
            opened.append(url);
            return true;
        });
        client.openSupport();
        QCOMPARE(opened.size(), 1);
        QCOMPARE(opened.first(), SeatHubWeb::homeUrl());
    }

    void theArabicRunAndContactSupportAreForgottenWhenTheNextSessionBegins()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        report(client, endedWaitFrom(startupOutcome(QStringLiteral("RIG_RESET_FAILED"))));
        QVERIFY(client.contactSupportVisible());
        QVERIFY(!client.endReasonTextArabic().isEmpty());

        client.beginSession(QStringLiteral("s-stages"));
        QVERIFY(client.endReasonTextArabic().isEmpty());
        QVERIFY(!client.contactSupportVisible());
        QVERIFY(client.endReasonText().isEmpty());
    }

    // --- 04-06 T2: Home's live public content (CUST-26, CONT-02) ---------------------------------

    static QJsonObject localizedPair(const QString& en, const QString& ar)
    {
        QJsonObject pair;
        pair.insert(QStringLiteral("en"), en);
        pair.insert(QStringLiteral("ar"), ar);
        return pair;
    }

    static QByteArray publicContentBody(const QJsonObject& slotValues)
    {
        QJsonObject body;
        body.insert(QStringLiteral("slots"), slotValues);
        body.insert(QStringLiteral("faq"), QJsonArray());
        return QJsonDocument(body).toJson(QJsonDocument::Compact);
    }

    static QJsonObject publicSupportHours(bool open, const QString& nextChange)
    {
        QJsonObject hours;
        hours.insert(QStringLiteral("is_open"), open);
        hours.insert(QStringLiteral("next_change_at"), nextChange);
        return hours;
    }

    void homeShowsTheLivePublicGreetingNoticeAndSupportHours()
    {
        SeatHubClient client;
        reachHome(client, 90);
        // Entering Home is the only thing that asks: no timer, no poll and no read during restore.
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/content")), 0);

        QJsonObject contentSlots;
        contentSlots.insert(QStringLiteral("client.greeting"),
                     localizedPair(QStringLiteral("Welcome back."),
                                    QString::fromUtf8("مرحبا بعودتك.")));
        // Present and authored-empty: intentional, and it must stay empty.
        contentSlots.insert(QStringLiteral("client.notice"), localizedPair(QString(), QString()));
        QJsonObject hours = publicSupportHours(false, QStringLiteral("2026-11-30T10:00:00+03:00"));
        hours.insert(QStringLiteral("copy"),
                     localizedPair(QStringLiteral("Support opens at 09:00."),
                                    QString::fromUtf8("الدعم يفتح الساعة 09:00.")));
        hours.insert(QStringLiteral("holiday_override"),
                     localizedPair(QStringLiteral("Holiday hours apply today."),
                                    QString::fromUtf8("تطبق ساعات العطلة اليوم.")));
        contentSlots.insert(QStringLiteral("client.support_hours"), hours);
        m_fake->answerContent(200, publicContentBody(contentSlots));

        client.refreshPublicContent();
        QTRY_COMPARE(client.publicContentStatus(), QStringLiteral("ready"));
        QCOMPARE(client.publicGreetingText(), QStringLiteral("Welcome back."));
        QCOMPARE(client.publicGreetingTextArabic(), QString::fromUtf8("مرحبا بعودتك."));
        QVERIFY(client.publicGreetingVisible());
        QVERIFY(client.publicNoticeVisible());
        QVERIFY(client.publicNoticeText().isEmpty());
        QVERIFY(client.publicNoticeTextArabic().isEmpty());
        QCOMPARE(client.supportAvailabilityText(),
                 QStringLiteral("Support is closed until 10:00 - leave a message."));
        QCOMPARE(client.supportCopyText(), QStringLiteral("Support opens at 09:00."));
        QCOMPARE(client.supportHolidayText(), QStringLiteral("Holiday hours apply today."));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/content")), 1);
        QVERIFY2(m_fake->authorizationFor(QStringLiteral("/api/content")).isEmpty(),
                 "the public content route is anonymous: no credential is attached");
    }

    void anAbsentPublicSlotIsEmptyAndNeverBecomesFallbackText()
    {
        SeatHubClient client;
        reachHome(client, 90);

        QJsonObject contentSlots;
        contentSlots.insert(QStringLiteral("client.support_hours"),
                     publicSupportHours(true, QStringLiteral("2026-11-30T01:00:00+03:00")));
        m_fake->answerContent(200, publicContentBody(contentSlots));

        client.refreshPublicContent();
        QTRY_COMPARE(client.publicContentStatus(), QStringLiteral("ready"));
        QVERIFY2(!client.publicGreetingVisible(), "an absent slot is no content, not a default greeting");
        QVERIFY(client.publicGreetingText().isEmpty());
        QVERIFY(!client.publicNoticeVisible());
        QVERIFY(client.publicNoticeText().isEmpty());
        QCOMPARE(client.supportAvailabilityText(), QStringLiteral("Support is open until 01:00."));
        QVERIFY(client.supportCopyText().isEmpty());
        QVERIFY(client.supportHolidayText().isEmpty());
    }

    void aFreshPublicContentReadReplacesTheEditedText()
    {
        SeatHubClient client;
        reachHome(client, 90);

        QJsonObject first;
        first.insert(QStringLiteral("client.greeting"),
                     localizedPair(QStringLiteral("Welcome back."),
                                    QString::fromUtf8("مرحبا بعودتك.")));
        first.insert(QStringLiteral("client.support_hours"),
                     publicSupportHours(true, QStringLiteral("2026-11-30T01:00:00+03:00")));
        m_fake->answerContent(200, publicContentBody(first));
        client.refreshPublicContent();
        QTRY_COMPARE(client.publicGreetingText(), QStringLiteral("Welcome back."));

        QJsonObject second;
        second.insert(QStringLiteral("client.greeting"),
                      localizedPair(QStringLiteral("Good evening."),
                                     QString::fromUtf8("مساء الخير.")));
        second.insert(QStringLiteral("client.support_hours"),
                      publicSupportHours(true, QStringLiteral("2026-11-30T01:00:00+03:00")));
        m_fake->answerContent(200, publicContentBody(second));
        client.refreshPublicContent();
        QTRY_COMPARE(client.publicGreetingText(), QStringLiteral("Good evening."));
        QCOMPARE(client.publicGreetingTextArabic(), QString::fromUtf8("مساء الخير."));
        QCOMPARE(client.publicContentStatus(), QStringLiteral("ready"));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/api/content")), 2);
    }

    void aFailedPublicContentReadClearsTheTextAndLeavesPlayUsable()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QJsonObject contentSlots;
        contentSlots.insert(QStringLiteral("client.greeting"),
                     localizedPair(QStringLiteral("Welcome back."),
                                    QString::fromUtf8("مرحبا بعودتك.")));
        contentSlots.insert(QStringLiteral("client.support_hours"),
                     publicSupportHours(true, QStringLiteral("2026-11-30T01:00:00+03:00")));
        m_fake->answerContent(200, publicContentBody(contentSlots));
        client.refreshPublicContent();
        QTRY_COMPARE(client.publicGreetingText(), QStringLiteral("Welcome back."));

        // Unreachable: yesterday's text must not be shown as current, and Play must survive.
        m_fake->answerContent(0, QByteArray());
        client.refreshPublicContent();
        QTRY_COMPARE(client.publicContentStatus(), QStringLiteral("error"));
        QVERIFY2(client.publicGreetingText().isEmpty(),
                 "a failed read must not leave text looking current");
        QVERIFY(client.publicGreetingTextArabic().isEmpty());
        QVERIFY(!client.publicGreetingVisible());
        QVERIFY(client.supportAvailabilityText().isEmpty());
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));
        QVERIFY(!client.balanceText().isEmpty());
    }

    void aMalformedPublicContentIsNeverDrawnAsFact()
    {
        SeatHubClient client;
        reachHome(client, 90);
        m_fake->answerContent(200, QByteArrayLiteral("{\"slots\":[]}"));
        client.refreshPublicContent();
        QTRY_COMPARE(client.publicContentStatus(), QStringLiteral("error"));
        QVERIFY(client.publicGreetingText().isEmpty());
        QVERIFY(client.supportAvailabilityText().isEmpty());
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));
    }

    void aMalformedSupportTimeLeavesThePublicCopyInItsErrorState()
    {
        SeatHubClient client;
        reachHome(client, 90);

        QJsonObject contentSlots;
        contentSlots.insert(QStringLiteral("client.greeting"),
                     localizedPair(QStringLiteral("Welcome back."),
                                    QString::fromUtf8("مرحبا بعودتك.")));
        contentSlots.insert(QStringLiteral("client.support_hours"),
                     publicSupportHours(true, QStringLiteral("2026-11-30T25:61:00+03:00")));
        m_fake->answerContent(200, publicContentBody(contentSlots));
        client.refreshPublicContent();
        QTRY_COMPARE(client.publicContentStatus(), QStringLiteral("error"));
        QVERIFY2(client.publicGreetingText().isEmpty(),
                 "a malformed support time fails the read rather than showing part of it");
        QVERIFY(client.supportAvailabilityText().isEmpty());
        QCOMPARE(client.homeStatus(), QStringLiteral("ready"));
    }

    // --- ADR-0190 AD-2/AD-3: the customer controls the facade acts on -------------------------------

    void aSessionCommandActsOnceForItsOwnSession()
    {
        // T-07-18 (findings 5 and 10): the frame names the session it belongs to, so a command for
        // another rental does nothing even while this facade has an attempt running; one id is
        // acted on once however often the wake re-delivers it; `end_question` opens the one
        // question through the adapter's own queued hop, and an unknown kind is ignored.
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 10, 10);
        QVERIFY(!QTest::currentTestFailed());

        // Another session's command does nothing at all: not the combo, not the question.
        client.sse()->feed(sessionCommandFrame(QStringLiteral("s-other"), QStringLiteral("c-other"),
                                               QStringLiteral("minimize")));
        QVERIFY(engine->comboLetters.isEmpty());
        QCOMPARE(engine->endChoiceRequests.load(), 0);

        // This session's command pushes its combo letter once...
        client.sse()->feed(sessionCommandFrame(QStringLiteral("s-live"), QStringLiteral("c-1"),
                                               QStringLiteral("minimize")));
        QCOMPARE(engine->comboLetters, QStringList{QStringLiteral("D")});

        // ...and the same id delivered again is not re-acted.
        client.sse()->feed(sessionCommandFrame(QStringLiteral("s-live"), QStringLiteral("c-1"),
                                               QStringLiteral("minimize")));
        QCOMPARE(engine->comboLetters, QStringList{QStringLiteral("D")});

        // End opens the existing question through the adapter's queued hop and sends no key.
        client.sse()->feed(sessionCommandFrame(QStringLiteral("s-live"), QStringLiteral("c-2"),
                                               QStringLiteral("end_question")));
        QTRY_COMPARE_WITH_TIMEOUT(engine->endChoiceRequests.load(), 1, 15000);
        QCOMPARE(engine->comboLetters, QStringList{QStringLiteral("D")});
        client.sse()->feed(sessionCommandFrame(QStringLiteral("s-live"), QStringLiteral("c-2"),
                                               QStringLiteral("end_question")));
        QTest::qWait(100);
        QCOMPARE(engine->endChoiceRequests.load(), 1);

        // A kind this build does not know is ignored, never guessed at.
        client.sse()->feed(sessionCommandFrame(QStringLiteral("s-live"), QStringLiteral("c-3"),
                                               QStringLiteral("reboot")));
        QTest::qWait(100);
        QCOMPARE(engine->comboLetters, QStringList{QStringLiteral("D")});
        QCOMPARE(engine->endChoiceRequests.load(), 1);
        endStreaming(client, engine);
    }

    void aRepeatAfterThirtyTwoCommandsIsStillIgnored()
    {
        // T-07-18 (finding 4): the act-once set is bounded by time, not by a count, so a wake
        // re-delivering the first id after many other commands is still ignored.
        SeatHubClient client;
        auto* engine = new FakeEngineSession;
        WalletTicks ticks;
        beginStreaming(client, engine, &ticks, 10, 10);
        QVERIFY(!QTest::currentTestFailed());

        for (int i = 0; i < 33; ++i) {
            client.sse()->feed(sessionCommandFrame(
                QStringLiteral("s-live"), QStringLiteral("c-%1").arg(i),
                QStringLiteral("minimize")));
        }
        QCOMPARE(engine->comboLetters.size(), 33);

        // The server may legitimately re-send every live row on the next wake; the first id is
        // still inside its 11 s life, so it must be ignored even though 32 ids arrived after it.
        client.sse()->feed(sessionCommandFrame(QStringLiteral("s-live"), QStringLiteral("c-0"),
                                               QStringLiteral("minimize")));
        QCOMPARE(engine->comboLetters.size(), 33);

        // Time, not a count, forgets an id: past the 11 s command life the receipt is pruned, so
        // the map is bounded however long a rental runs. A synthetic clock keeps this from sleeping.
        const qint64 pastTheCommandLife = std::chrono::duration_cast<std::chrono::milliseconds>(
                                              std::chrono::steady_clock::now().time_since_epoch())
                                              .count()
                                          + SeatHubClient::COMMAND_ID_TTL_MS + 1000;
        client.pruneActedIds(pastTheCommandLife);
        client.sse()->feed(sessionCommandFrame(QStringLiteral("s-live"), QStringLiteral("c-0"),
                                               QStringLiteral("minimize")));
        QCOMPARE(engine->comboLetters.size(), 34);
        endStreaming(client, engine);
    }

    // --- 08-04 T1: Hold my seat (ADR-0203 AD-8, 3.59.0) -------------------------------------------

    /// Reaches the connecting screen on a session whose `start_path` is `path`, with pairing polling
    /// so the session read keeps riding every tick. Returns the session id.
    void reachConnectingWithStartPath(SeatHubClient& client, const QString& path)
    {
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());
        m_fake->answerPairing(409, playRefusalBody(QStringLiteral("The rig is not ready yet."),
                                                   QStringLiteral("SH-2K2XQ1")));
        m_fake->answerSession(QStringLiteral("s-hold"), QStringLiteral("PREPARING"), QString(),
                              0, QString(), QString(), path);
        m_fake->answerPlay(201, QByteArrayLiteral("{\"id\":\"s-hold\"}"));
        client.start();
        QTRY_COMPARE_WITH_TIMEOUT(client.appState(), QStringLiteral("connecting"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.startPath(), path, 15000);
    }

    /// A 200 session read whose `seat_hold` is the one the server keeps: one of 10/30/60 with the
    /// boot's press as `billing_from`, or `no_limit` with null billing. `startPath` is `boot`
    /// unless a test asks for a queue wait.
    static QByteArray heldSessionBody(const QString& id, const QJsonObject& seatHold,
                                      const QString& startPath = QStringLiteral("boot"),
                                      int cancelMinimumApplies = -1)
    {
        QJsonObject object;
        object.insert(QStringLiteral("id"), id);
        object.insert(QStringLiteral("state"), QStringLiteral("PREPARING"));
        object.insert(QStringLiteral("start_path"), startPath);
        object.insert(QStringLiteral("seat_hold"), seatHold);
        if (cancelMinimumApplies >= 0) {
            object.insert(QStringLiteral("cancel_minimum_applies"), cancelMinimumApplies != 0);
        }
        return QJsonDocument(object).toJson(QJsonDocument::Compact);
    }

    /// The chosen length leaves as the contract's `SeatHoldRequest` - one of 10/30/60 - and nothing
    /// else goes with it: no cost, no cap, no length the customer did not press (T-08-13/14).
    void aSeatHoldPressSendsTheChosenLengthAndShowsTheHeldSeat()
    {
        SeatHubClient client;
        reachConnectingWithStartPath(client, QStringLiteral("boot"));
        QVERIFY(!QTest::currentTestFailed());

        QJsonObject seatHold;
        seatHold.insert(QStringLiteral("minutes"), 30);
        seatHold.insert(QStringLiteral("no_limit"), false);
        seatHold.insert(QStringLiteral("billing_from"), QStringLiteral("2026-12-07T10:00:00Z"));
        m_fake->answerSeatHold(200, heldSessionBody(QStringLiteral("s-hold"), seatHold));

        client.requestSeatHold(30);
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-hold/seat-hold")),
            15000);

        const QJsonObject sent = QJsonDocument::fromJson(
                                     m_fake->bodyFor(QStringLiteral("/api/sessions/s-hold/seat-hold")))
                                     .object();
        QCOMPARE(sent.size(), 1);
        QCOMPARE(sent.value(QStringLiteral("minutes")).toInt(), 30);

        QTRY_COMPARE_WITH_TIMEOUT(client.seatHold().value(QStringLiteral("held")).toBool(), true,
                                  15000);
        QCOMPARE(client.seatHold().value(QStringLiteral("minutes")).toInt(), 30);
        QCOMPARE(client.seatHold().value(QStringLiteral("noLimit")).toBool(), false);
        QCOMPARE(client.seatHold().value(QStringLiteral("text")).toString(),
                 QStringLiteral("30 minutes"));
        QCOMPARE(client.seatHold().value(QStringLiteral("textArabic")).toString(),
                 QString::fromUtf8("30 دقيقة"));
        QCOMPARE(client.seatHold().value(QStringLiteral("billingFrom")).toString(),
                 QStringLiteral("2026-12-07T10:00:00Z"));
        QVERIFY(client.seatHold().value(QStringLiteral("error")).toString().isEmpty());

        // Holding a seat is not ending the session: no `/end`, and the screen stays where it was.
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
    }

    /// `No limit` is the contract's string `no_limit`, never 0 and never a large number.
    void aNoLimitSeatHoldSendsTheStringAndReadsItBack()
    {
        SeatHubClient client;
        reachConnectingWithStartPath(client, QStringLiteral("queue"));
        QVERIFY(!QTest::currentTestFailed());

        QJsonObject seatHold;
        seatHold.insert(QStringLiteral("minutes"), QJsonValue::Null);
        seatHold.insert(QStringLiteral("no_limit"), true);
        seatHold.insert(QStringLiteral("billing_from"), QJsonValue::Null);
        m_fake->answerSeatHold(200, heldSessionBody(QStringLiteral("s-hold"), seatHold));

        client.requestSeatHoldNoLimit();
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-hold/seat-hold")),
            15000);

        const QJsonObject sent = QJsonDocument::fromJson(
                                     m_fake->bodyFor(QStringLiteral("/api/sessions/s-hold/seat-hold")))
                                     .object();
        QCOMPARE(sent.size(), 1);
        QCOMPARE(sent.value(QStringLiteral("minutes")).toString(), QStringLiteral("no_limit"));

        QTRY_COMPARE_WITH_TIMEOUT(client.seatHold().value(QStringLiteral("held")).toBool(), true,
                                  15000);
        QCOMPARE(client.seatHold().value(QStringLiteral("noLimit")).toBool(), true);
        QCOMPARE(client.seatHold().value(QStringLiteral("text")).toString(),
                 QStringLiteral("No limit"));
        QCOMPARE(client.seatHold().value(QStringLiteral("textArabic")).toString(),
                 QString::fromUtf8("بلا حد"));
    }

    /// A refusal keeps the customer on the screen with the server's own sentence and reference, and
    /// nothing changes underneath (the session is not ended, no hold is recorded).
    void aSeatHoldRefusalShowsTheServersSentenceAndChangesNothing()
    {
        SeatHubClient client;
        reachConnectingWithStartPath(client, QStringLiteral("boot"));
        QVERIFY(!QTest::currentTestFailed());

        m_fake->answerSeatHold(409, playRefusalBody(QStringLiteral("This seat can't be held."),
                                                    QStringLiteral("SH-5H0LD1"),
                                                    QStringLiteral("seat_hold_not_offered")));
        client.requestSeatHold(10);
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-hold/seat-hold")),
            15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.seatHold().value(QStringLiteral("error")).toString(),
                                  QStringLiteral("This seat can't be held."), 15000);
        QCOMPARE(client.seatHold().value(QStringLiteral("reference")).toString(),
                 QStringLiteral("SH-5H0LD1"));
        QCOMPARE(client.seatHold().value(QStringLiteral("held")).toBool(), false);
        QCOMPARE(client.seatHold().value(QStringLiteral("busy")).toBool(), false);
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
        QVERIFY(client.failure().isEmpty());
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
    }

    /// D-22: 0.1.49 ships before the server, where the route does not exist yet. A 404 is the
    /// existing generic failure sentence, never a raw status, and the screen is unchanged.
    void aSeatHold404OnAnOlderServerShowsTheGenericFailure()
    {
        SeatHubClient client;
        reachConnectingWithStartPath(client, QStringLiteral("queue"));
        QVERIFY(!QTest::currentTestFailed());

        m_fake->answerSeatHold(404, QByteArray());
        client.requestSeatHold(60);
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-hold/seat-hold")),
            15000);
        QTRY_COMPARE_WITH_TIMEOUT(client.seatHold().value(QStringLiteral("busy")).toBool(), false,
                                  15000);
        const QString shown = client.seatHold().value(QStringLiteral("error")).toString();
        QVERIFY(!shown.isEmpty());
        QCOMPARE(client.seatHold().value(QStringLiteral("held")).toBool(), false);
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
    }

    // --- H12 / ADR-0203 AM-4: closing with a confirmed waiting seat, and reopening the wait ------

    /// The real close handler from `app/gui/main.qml`, evaluated on a QML/JS engine against the real
    /// facade, so a private or missing invokable, a wrong branch or an access failure fails here.
    /// `accepted` receives the close's `accepted` flag; false is returned when the handler could not
    /// run at all (an error result), which is never a pass.
    static bool evaluateShellClose(SeatHubClient& client, bool* accepted)
    {
        const QString source = guiSource(QStringLiteral("main.qml"));
        if (source.isEmpty()) {
            return false;
        }
        const int marker = source.indexOf(QStringLiteral("onClosing:"));
        if (marker < 0) {
            return false;
        }
        const int functionAt = source.indexOf(QStringLiteral("function(close)"), marker);
        if (functionAt < 0) {
            return false;
        }
        const int open = source.indexOf(QLatin1Char('{'), functionAt);
        if (open < 0) {
            return false;
        }
        int depth = 0;
        int close = -1;
        for (int i = open; i < source.size(); ++i) {
            if (source.at(i) == QLatin1Char('{')) {
                ++depth;
            } else if (source.at(i) == QLatin1Char('}')) {
                --depth;
                if (depth == 0) {
                    close = i;
                    break;
                }
            }
        }
        if (close < 0) {
            return false;
        }
        const QString handler = source.mid(functionAt, close - functionAt + 1);

        QJSEngine engine;
        QJSValue closeObject = engine.newObject();
        closeObject.setProperty(QStringLiteral("accepted"), true);
        // `window` is the ApplicationWindow in the real shell; the facade only hands it to the
        // native question and falls back to its own host window, so null is the same path here.
        engine.globalObject().setProperty(QStringLiteral("window"), QJSValue::NullValue);
        // The facade is a stack object: its lifetime stays with C++, never with the JS engine.
        QJSEngine::setObjectOwnership(&client, QJSEngine::CppOwnership);
        engine.globalObject().setProperty(QStringLiteral("seatHub"), engine.newQObject(&client));
        engine.globalObject().setProperty(QStringLiteral("close"), closeObject);
        const QJSValue result = engine.evaluate(QStringLiteral("(") + handler + QStringLiteral(")(close)"));
        if (result.isError()) {
            qWarning("main.qml close handler failed: %s", qPrintable(result.toString()));
            return false;
        }
        *accepted = closeObject.property(QStringLiteral("accepted")).toBool();
        return true;
    }

    /// `app/gui/<name>`, found the way the public-invokable scan finds it: walk up from the test
    /// binary until the QML source tree is in reach.
    static QString guiSource(const QString& name)
    {
        QDir dir(QCoreApplication::applicationDirPath());
        for (int i = 0; i < 8; ++i) {
            const QString candidate = dir.filePath(QStringLiteral("app/gui/") + name);
            if (QFile::exists(candidate)) {
                return QString::fromUtf8(readAll(candidate));
            }
            if (!dir.cdUp()) {
                break;
            }
        }
        return QString();
    }

    static QByteArray readAll(const QString& path)
    {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            return QByteArray();
        }
        return file.readAll();
    }

    /// H12 / ADR-0203 AM-4: the customer already answered this attempt's question when they kept a
    /// seat while waiting. Closing is not a second choice - accepted, no question, and no End or
    /// Cancel posted or journalled, so the hold and its billing continue.
    void closingWithAConfirmedWaitingHoldAsksNothingAndSendsNothing()
    {
        SeatHubClient client;
        reachConnectingWithStartPath(client, QStringLiteral("boot"));
        QVERIFY(!QTest::currentTestFailed());

        QJsonObject seatHold;
        seatHold.insert(QStringLiteral("minutes"), 60);
        seatHold.insert(QStringLiteral("no_limit"), false);
        seatHold.insert(QStringLiteral("billing_from"), QStringLiteral("request"));
        m_fake->answerSeatHold(200, heldSessionBody(QStringLiteral("s-hold"), seatHold));
        client.requestSeatHold(60);
        QTRY_COMPARE_WITH_TIMEOUT(client.seatHold().value(QStringLiteral("held")).toBool(), true,
                                  15000);

        const int questions = seathub::g_showEndChoiceCalls;
        bool accepted = false;
        QVERIFY(evaluateShellClose(client, &accepted));
        QCOMPARE(accepted, true);
        QCOMPARE(seathub::g_showEndChoiceCalls, questions);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 0);
        // The screen is untouched: the stream was never started and nothing was torn down.
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
        QCOMPARE(client.seatHold().value(QStringLiteral("held")).toBool(), true);
    }

    /// The same close without a confirmed hold still asks the one question and refuses the close,
    /// which is the behaviour every other exit keeps (CUST-22/ADR-0176).
    void closingWithoutAConfirmedWaitingHoldStillAsksTheOneQuestion()
    {
        SeatHubClient client;
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());

        const int questions = seathub::g_showEndChoiceCalls;
        bool accepted = true;
        QVERIFY(evaluateShellClose(client, &accepted));
        QCOMPARE(accepted, false);
        QCOMPARE(seathub::g_showEndChoiceCalls, questions + 1);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
    }

    /// H12: a fresh launch has no memory of the Play that kept this seat. The account's own live
    /// session and that session's `seat_hold` are the whole source, and reading them starts nothing:
    /// no Play, no pairing, no presence and no ending.
    void aFreshLaunchReadsTheWaitingHoldAndStartsNothing()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        QJsonObject seatHold;
        seatHold.insert(QStringLiteral("minutes"), 30);
        seatHold.insert(QStringLiteral("no_limit"), false);
        seatHold.insert(QStringLiteral("billing_from"), QStringLiteral("ready"));
        m_fake->answerSessionBody(heldSessionBody(QStringLiteral("s-waiting"), seatHold));

        AccountStateInfo account;
        account.balanceMinutes = 90;
        account.liveSessionId = QStringLiteral("s-waiting");
        emit client.sse()->accountState(account);

        QTRY_COMPARE_WITH_TIMEOUT(
            client.heldWait().value(QStringLiteral("active")).toBool(), true, 15000);
        QCOMPARE(client.heldWait().value(QStringLiteral("sessionId")).toString(),
                 QStringLiteral("s-waiting"));
        QCOMPARE(client.heldWait().value(QStringLiteral("minutes")).toInt(), 30);
        QCOMPARE(client.heldWait().value(QStringLiteral("startPath")).toString(),
                 QStringLiteral("boot"));
        QCOMPARE(client.heldWait().value(QStringLiteral("text")).toString(),
                 QStringLiteral("30 minutes"));
        QCOMPARE(client.heldWait().value(QStringLiteral("heldText")).toString(),
                 QStringLiteral("Your seat is held."));
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
        // Nothing was started or ended to get here.
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 0);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-waiting/pairing")), 0);
        QVERIFY(m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-waiting")));
    }

    /// H12/T-08-22: the account no longer names that session (it converted, ended, or another
    /// device's attempt took over), and the read that still carries the old seat must not restore a
    /// waiting view the account has moved past.
    void aWaitingSeatTheAccountNoLongerNamesIsNotRestored()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        QJsonObject seatHold;
        seatHold.insert(QStringLiteral("minutes"), 10);
        seatHold.insert(QStringLiteral("no_limit"), false);
        seatHold.insert(QStringLiteral("billing_from"), QStringLiteral("ready"));
        m_fake->answerSessionBody(heldSessionBody(QStringLiteral("s-old"), seatHold));

        AccountStateInfo account;
        account.balanceMinutes = 90;
        account.liveSessionId = QStringLiteral("s-old");
        emit client.sse()->accountState(account);
        QTRY_COMPARE_WITH_TIMEOUT(
            client.heldWait().value(QStringLiteral("active")).toBool(), true, 15000);
        QCOMPARE(client.heldWait().value(QStringLiteral("sessionId")).toString(),
                 QStringLiteral("s-old"));

        // The same answer body, but the account now names another session.
        account.liveSessionId = QStringLiteral("s-new");
        emit client.sse()->accountState(account);
        QTRY_COMPARE_WITH_TIMEOUT(
            client.heldWait().value(QStringLiteral("active")).toBool(), false, 15000);
        QCOMPARE(client.appState(), QStringLiteral("home"));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
    }

    /// H12: a wait that converted arrives as a return hold. Home shows it, and the pre-READY view is
    /// gone - the same live session id in the frame never re-opens the waiting view over it.
    void aConvertedWaitLeavesTheSeatToHome()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        QJsonObject seatHold;
        seatHold.insert(QStringLiteral("minutes"), 30);
        seatHold.insert(QStringLiteral("no_limit"), false);
        seatHold.insert(QStringLiteral("billing_from"), QStringLiteral("ready"));
        m_fake->answerSessionBody(heldSessionBody(QStringLiteral("s-waiting"), seatHold));

        AccountStateInfo account;
        account.balanceMinutes = 90;
        account.liveSessionId = QStringLiteral("s-waiting");
        emit client.sse()->accountState(account);
        QTRY_COMPARE_WITH_TIMEOUT(
            client.heldWait().value(QStringLiteral("active")).toBool(), true, 15000);

        account.returnHold.holdId = QStringLiteral("h-converted");
        account.returnHold.kind = QStringLiteral("charged");
        account.returnHold.expiresAt = QStringLiteral("2026-12-10T19:00:00Z");
        emit client.sse()->accountState(account);

        QTRY_COMPARE_WITH_TIMEOUT(client.hasReturnHold(), true, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(
            client.heldWait().value(QStringLiteral("active")).toBool(), false, 15000);
        QCOMPARE(client.appState(), QStringLiteral("home"));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);

        // B7: a release confirmation that still names the wait the popup showed arrives after
        // READY converted it. It belongs to Home's hold card, sends nothing, and writes no record.
        client.releaseHeldWait(QStringLiteral("s-waiting"), QStringLiteral("boot"), 30, false,
                               QStringLiteral("ready"), true);
        QTest::qWait(150);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 0);
        QCOMPARE(client.hasReturnHold(), true);
        QCOMPARE(client.heldWait().value(QStringLiteral("active")).toBool(), false);
        QCOMPARE(client.appState(), QStringLiteral("home"));
    }

    /// H12/B3 + 08-17/B7: the recovered boot wait is releasable, and only on the customer's own
    /// press for the exact seat, path, length, no-limit flag and billing origin the popup showed.
    /// One owned session End carrying `hold: true` beside the boot Cancel marker (the customer
    /// approved the five-minute fee), with no length and no H11 disclosure; never a strict Cancel.
    /// The server settles a boot hold's whole minutes or gives up the free queue place.
    void theRecoveredWaitingHoldIsReleasedByOneHoldEnd()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        QJsonObject seatHold;
        seatHold.insert(QStringLiteral("minutes"), 60);
        seatHold.insert(QStringLiteral("no_limit"), false);
        seatHold.insert(QStringLiteral("billing_from"), QStringLiteral("request"));
        m_fake->answerSessionBody(heldSessionBody(QStringLiteral("s-waiting"), seatHold));

        AccountStateInfo account;
        account.balanceMinutes = 90;
        account.liveSessionId = QStringLiteral("s-waiting");
        emit client.sse()->accountState(account);
        QTRY_COMPARE_WITH_TIMEOUT(
            client.heldWait().value(QStringLiteral("active")).toBool(), true, 15000);

        const QString recordPath = QDir(m_dir->path() + QStringLiteral("/end-outbox"))
                                       .filePath(QStringLiteral("s-waiting.waiting-release"));
        m_fake->setEndProbe([recordPath]() { return QFile::exists(recordPath); });
        m_fake->answerEnd(200);
        client.releaseHeldWait(QStringLiteral("s-waiting"), QStringLiteral("boot"), 60, false,
                               QStringLiteral("request"), true);
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-waiting/end")), 15000);

        QVERIFY2(m_fake->endOutboxExistedAtFirstEnd(),
                 "the .waiting-release record must be on disk before the first POST");
        const QJsonObject body =
            QJsonDocument::fromJson(m_fake->bodyFor(QStringLiteral("/api/sessions/s-waiting/end")))
                .object();
        QCOMPARE(body.value(QStringLiteral("hold")).toBool(), true);
        QCOMPARE(body.value(QStringLiteral("boot_cancel_minimum_disclosed")), QJsonValue(true));
        QVERIFY(!body.contains(QStringLiteral("hold_minutes")));
        QVERIFY(!body.contains(QStringLiteral("length")));
        QVERIFY(!body.contains(QStringLiteral("hold_minimum_disclosed")));
        QVERIFY(!body.contains(QStringLiteral("active_end_confirmed")));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 0);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 1);

        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(recordPath), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(
            client.heldWait().value(QStringLiteral("active")).toBool(), false, 15000);
        QCOMPARE(client.appState(), QStringLiteral("home"));
        QVERIFY(!client.hasSavedEnd());
    }

    /// 08-17/B7 + SOL2-05: a recovered queue wait is released unmarked through the same hold End:
    /// ending a queue place is free, so no boot Cancel marker and no H11 disclosure go with it.
    void theRecoveredQueueWaitIsReleasedFreeAndUnmarked()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        QJsonObject seatHold;
        seatHold.insert(QStringLiteral("minutes"), 10);
        seatHold.insert(QStringLiteral("no_limit"), false);
        seatHold.insert(QStringLiteral("billing_from"), QStringLiteral("ready"));
        m_fake->answerSessionBody(
            heldSessionBody(QStringLiteral("s-queue"), seatHold, QStringLiteral("queue")));

        AccountStateInfo account;
        account.balanceMinutes = 90;
        account.liveSessionId = QStringLiteral("s-queue");
        emit client.sse()->accountState(account);
        QTRY_COMPARE_WITH_TIMEOUT(
            client.heldWait().value(QStringLiteral("active")).toBool(), true, 15000);
        QCOMPARE(client.heldWait().value(QStringLiteral("startPath")).toString(),
                 QStringLiteral("queue"));

        const QString recordPath = QDir(m_dir->path() + QStringLiteral("/end-outbox"))
                                       .filePath(QStringLiteral("s-queue.waiting-release"));
        m_fake->setEndProbe([recordPath]() { return QFile::exists(recordPath); });
        m_fake->answerEnd(200);
        client.releaseHeldWait(QStringLiteral("s-queue"), QStringLiteral("queue"), 10, false,
                               QStringLiteral("ready"), false);
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-queue/end")), 15000);

        QVERIFY2(m_fake->endOutboxExistedAtFirstEnd(),
                 "the .waiting-release record must be on disk before the first POST");
        const QJsonObject body =
            QJsonDocument::fromJson(m_fake->bodyFor(QStringLiteral("/api/sessions/s-queue/end")))
                .object();
        QCOMPARE(body.value(QStringLiteral("hold")), QJsonValue(true));
        QVERIFY2(!body.contains(QStringLiteral("boot_cancel_minimum_disclosed")),
                 "a free queue release carries no boot Cancel marker");
        QVERIFY(!body.contains(QStringLiteral("hold_minutes")));
        QVERIFY(!body.contains(QStringLiteral("hold_minimum_disclosed")));
        QVERIFY(!body.contains(QStringLiteral("active_end_confirmed")));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 0);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 1);

        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(recordPath), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(
            client.heldWait().value(QStringLiteral("active")).toBool(), false, 15000);
        QCOMPARE(client.appState(), QStringLiteral("home"));
        QVERIFY(!client.hasSavedEnd());
    }

    /// 3.68.0/ADR-0212 item 2: a recovered queue wait whose server fact says the fee applies (an
    /// attributed queue wake) carries the flag and its confirmed release sends the marker, whatever
    /// the start path; a confirmation whose shown flag differs sends nothing.
    void aHeldQueueWaitReleaseWithTheFeeShownCarriesTheMarker()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        QJsonObject seatHold;
        seatHold.insert(QStringLiteral("minutes"), 10);
        seatHold.insert(QStringLiteral("no_limit"), false);
        seatHold.insert(QStringLiteral("billing_from"), QStringLiteral("ready"));
        m_fake->answerSessionBody(
            heldSessionBody(QStringLiteral("s-queue"), seatHold, QStringLiteral("queue"), 1));

        AccountStateInfo account;
        account.balanceMinutes = 90;
        account.liveSessionId = QStringLiteral("s-queue");
        emit client.sse()->accountState(account);
        QTRY_COMPARE_WITH_TIMEOUT(
            client.heldWait().value(QStringLiteral("active")).toBool(), true, 15000);
        QCOMPARE(client.heldWait().value(QStringLiteral("startPath")).toString(),
                 QStringLiteral("queue"));
        QVERIFY2(client.heldWait().value(QStringLiteral("cancelMinimumApplies")).toBool(),
                 "the held wait carries the server's fee flag");

        // The popup showed the fee; a confirmation whose shown flag differs sends nothing.
        client.releaseHeldWait(QStringLiteral("s-queue"), QStringLiteral("queue"), 10, false,
                               QStringLiteral("ready"), false);
        QTest::qWait(200);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);

        m_fake->answerEnd(200);
        client.releaseHeldWait(QStringLiteral("s-queue"), QStringLiteral("queue"), 10, false,
                               QStringLiteral("ready"), true);
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().contains(QStringLiteral("/api/sessions/s-queue/end")), 15000);
        const QJsonObject body =
            QJsonDocument::fromJson(m_fake->bodyFor(QStringLiteral("/api/sessions/s-queue/end")))
                .object();
        QCOMPARE(body.value(QStringLiteral("hold")).toBool(), true);
        QCOMPARE(body.value(QStringLiteral("boot_cancel_minimum_disclosed")), QJsonValue(true));
        QVERIFY(!body.contains(QStringLiteral("hold_minutes")));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 0);
    }

    /// 3.68.0/ADR-0212 item 2 + 08-39: the SSE session doorbell wakes a passive held wait to
    /// re-read its session, so a queue wake accepted while the popup is closed updates the fee.
    void aRecoveredHeldWaitLearnsTheFeeFromTheSessionDoorbell()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        QJsonObject seatHold;
        seatHold.insert(QStringLiteral("minutes"), 10);
        seatHold.insert(QStringLiteral("no_limit"), false);
        seatHold.insert(QStringLiteral("billing_from"), QStringLiteral("ready"));
        m_fake->answerSessionBody(
            heldSessionBody(QStringLiteral("s-waiting"), seatHold, QStringLiteral("queue"), 0));

        AccountStateInfo account;
        account.balanceMinutes = 90;
        account.liveSessionId = QStringLiteral("s-waiting");
        emit client.sse()->accountState(account);
        QTRY_COMPARE_WITH_TIMEOUT(
            client.heldWait().value(QStringLiteral("active")).toBool(), true, 15000);
        QVERIFY2(!client.heldWait().value(QStringLiteral("cancelMinimumApplies")).toBool(),
                 "the recovered queue wait starts free");

        const int readsBefore =
            m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-waiting"));
        // A frame for another session changes nothing and causes no read.
        emit client.sse()->sessionState(
            sessionIn(QStringLiteral("PREPARING"), QStringLiteral("s-other")));
        QTest::qWait(150);
        QCOMPARE(m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-waiting")),
                 readsBefore);

        // The server rings this session after a wake was accepted: the re-read carries the fee.
        m_fake->answerSessionBody(
            heldSessionBody(QStringLiteral("s-waiting"), seatHold, QStringLiteral("queue"), 1));
        emit client.sse()->sessionState(
            sessionIn(QStringLiteral("PREPARING"), QStringLiteral("s-waiting")));
        QTRY_VERIFY_WITH_TIMEOUT(
            client.heldWait().value(QStringLiteral("cancelMinimumApplies")).toBool(), 15000);
        QVERIFY(m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-waiting"))
                > readsBefore);
        QCOMPARE(client.heldWait().value(QStringLiteral("sessionId")).toString(),
                 QStringLiteral("s-waiting"));
    }

    /// 08-62 (W-2): a held seat already showing stays on screen when one re-read of its session
    /// fails, answers 5xx, or cannot be parsed. The customer keeps the held seat and its End hold
    /// control instead of being dropped to Home while the server still holds the seat.
    void aFailedHeldSeatReadKeepsTheSeatOnScreen_data()
    {
        QTest::addColumn<int>("status");
        QTest::addColumn<QByteArray>("body");
        QTest::newRow("transport failure") << 0 << QByteArray();
        QTest::newRow("5xx") << 503 << QByteArrayLiteral("{\"error\":\"upstream down\"}");
        QTest::newRow("unreadable 200") << 200 << QByteArrayLiteral("not-json");
    }

    void aFailedHeldSeatReadKeepsTheSeatOnScreen()
    {
        QFETCH(int, status);
        QFETCH(QByteArray, body);
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        QJsonObject seatHold;
        seatHold.insert(QStringLiteral("minutes"), 10);
        seatHold.insert(QStringLiteral("no_limit"), false);
        seatHold.insert(QStringLiteral("billing_from"), QStringLiteral("request"));
        m_fake->answerSessionBody(heldSessionBody(QStringLiteral("s-waiting"), seatHold));
        AccountStateInfo account;
        account.balanceMinutes = 90;
        account.liveSessionId = QStringLiteral("s-waiting");
        emit client.sse()->accountState(account);
        QTRY_COMPARE_WITH_TIMEOUT(
            client.heldWait().value(QStringLiteral("active")).toBool(), true, 15000);
        QCOMPARE(client.appState(), QStringLiteral("connecting"));

        const int readsBefore =
            m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-waiting"));
        m_fake->answerSessionReadStatus(status);
        m_fake->answerSessionBody(body);
        emit client.sse()->sessionState(
            sessionIn(QStringLiteral("PREPARING"), QStringLiteral("s-waiting")));
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-waiting")) > readsBefore,
            15000);
        QTest::qWait(200);
        QVERIFY(client.heldWait().value(QStringLiteral("active")).toBool());
        QCOMPARE(client.heldWait().value(QStringLiteral("sessionId")).toString(),
                 QStringLiteral("s-waiting"));
        QCOMPARE(client.heldWait().value(QStringLiteral("minutes")).toInt(), 10);
        QVERIFY(!client.heldWait().value(QStringLiteral("busy")).toBool());
        QCOMPARE(client.appState(), QStringLiteral("connecting"));
    }

    /// 08-62 (W-2 pin): a 404, a final session, a session without a hold, and a session with
    /// another id each still clear the recovered seat.
    void aHeldSeatReadThatSaysItIsOverClearsIt()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        QJsonObject seatHold;
        seatHold.insert(QStringLiteral("minutes"), 10);
        seatHold.insert(QStringLiteral("no_limit"), false);
        seatHold.insert(QStringLiteral("billing_from"), QStringLiteral("request"));
        AccountStateInfo account;
        account.balanceMinutes = 90;
        account.liveSessionId = QStringLiteral("s-waiting");

        const auto showSeat = [&]() {
            m_fake->answerSessionReadStatus(200);
            m_fake->answerSessionBody(heldSessionBody(QStringLiteral("s-waiting"), seatHold));
            emit client.sse()->accountState(account);
            QTRY_COMPARE_WITH_TIMEOUT(
                client.heldWait().value(QStringLiteral("active")).toBool(), true, 15000);
        };
        const auto ring = [&]() {
            const int readsBefore =
                m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-waiting"));
            emit client.sse()->sessionState(
                sessionIn(QStringLiteral("PREPARING"), QStringLiteral("s-waiting")));
            QTRY_VERIFY_WITH_TIMEOUT(
                m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-waiting")) > readsBefore,
                15000);
            QTRY_COMPARE_WITH_TIMEOUT(
                client.heldWait().value(QStringLiteral("active")).toBool(), false, 15000);
            QCOMPARE(client.appState(), QStringLiteral("home"));
        };

        showSeat();
        m_fake->answerSessionBody(canonicalErrorBody(404, QStringLiteral("SH-0000A1")));
        m_fake->answerSessionReadStatus(404);
        ring();

        showSeat();
        m_fake->answerSession(QStringLiteral("s-waiting"), QStringLiteral("CANCELLED"));
        m_fake->answerSessionReadStatus(200);
        ring();

        showSeat();
        m_fake->answerSession(QStringLiteral("s-waiting"), QStringLiteral("ACTIVE"));
        m_fake->answerSessionReadStatus(200);
        ring();

        showSeat();
        m_fake->answerSessionBody(heldSessionBody(QStringLiteral("s-other"), seatHold));
        m_fake->answerSessionReadStatus(200);
        ring();
    }

    /// 08-62 (W-1): a held-seat popup that showed the fee, when the fee no longer applies, still
    /// sends the one End hold, without the fee marker.
    void aHeldWaitShownWithTheFeeSendsAnUnmarkedEndWhenItIsFreeNow()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        QJsonObject seatHold;
        seatHold.insert(QStringLiteral("minutes"), 60);
        seatHold.insert(QStringLiteral("no_limit"), false);
        seatHold.insert(QStringLiteral("billing_from"), QStringLiteral("request"));
        m_fake->answerSessionBody(
            heldSessionBody(QStringLiteral("s-waiting"), seatHold, QStringLiteral("queue"), 1));

        AccountStateInfo account;
        account.balanceMinutes = 90;
        account.liveSessionId = QStringLiteral("s-waiting");
        emit client.sse()->accountState(account);
        QTRY_COMPARE_WITH_TIMEOUT(
            client.heldWait().value(QStringLiteral("active")).toBool(), true, 15000);
        QVERIFY2(client.heldWait().value(QStringLiteral("cancelMinimumApplies")).toBool(),
                 "the popup the customer saw included the fee");

        // The server's next read says the fee no longer applies.
        m_fake->answerSessionBody(
            heldSessionBody(QStringLiteral("s-waiting"), seatHold, QStringLiteral("queue"), 0));
        emit client.sse()->sessionState(
            sessionIn(QStringLiteral("PREPARING"), QStringLiteral("s-waiting")));
        QTRY_VERIFY_WITH_TIMEOUT(
            !client.heldWait().value(QStringLiteral("cancelMinimumApplies")).toBool(), 15000);

        m_fake->answerEnd(200);
        client.releaseHeldWait(QStringLiteral("s-waiting"), QStringLiteral("queue"), 60, false,
                               QStringLiteral("request"), true);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 1, 15000);
        const QJsonObject sent = QJsonDocument::fromJson(
            m_fake->bodyFor(QStringLiteral("/api/sessions/s-waiting/end"))).object();
        QCOMPARE(sent.value(QStringLiteral("hold")).toBool(), true);
        QVERIFY2(!sent.value(QStringLiteral("boot_cancel_minimum_disclosed")).toBool(),
                 "an End hold the customer started free must not claim a fee was disclosed");
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 0);
    }

    /// 08-62 (W-1): a held-seat popup that showed no fee, when the fee now applies, sends nothing
    /// and asks for the popup to reopen with the fee. Once the reopened popup is confirmed with
    /// the fee, the marked End is sent.
    void aHeldWaitShownFreeSendsNothingAndAsksAgainWhenTheFeeApplies()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        QJsonObject seatHold;
        seatHold.insert(QStringLiteral("minutes"), 60);
        seatHold.insert(QStringLiteral("no_limit"), false);
        seatHold.insert(QStringLiteral("billing_from"), QStringLiteral("request"));
        m_fake->answerSessionBody(
            heldSessionBody(QStringLiteral("s-waiting"), seatHold, QStringLiteral("queue"), 0));

        AccountStateInfo account;
        account.balanceMinutes = 90;
        account.liveSessionId = QStringLiteral("s-waiting");
        emit client.sse()->accountState(account);
        QTRY_COMPARE_WITH_TIMEOUT(
            client.heldWait().value(QStringLiteral("active")).toBool(), true, 15000);
        QVERIFY2(!client.heldWait().value(QStringLiteral("cancelMinimumApplies")).toBool(),
                 "the popup the customer saw showed no fee");

        m_fake->answerSessionBody(
            heldSessionBody(QStringLiteral("s-waiting"), seatHold, QStringLiteral("queue"), 1));
        emit client.sse()->sessionState(
            sessionIn(QStringLiteral("PREPARING"), QStringLiteral("s-waiting")));
        QTRY_VERIFY_WITH_TIMEOUT(
            client.heldWait().value(QStringLiteral("cancelMinimumApplies")).toBool(), 15000);

        QSignalSpy feeAppeared(&client, SIGNAL(heldWaitFeeAppeared()));
        m_fake->answerEnd(200);
        client.releaseHeldWait(QStringLiteral("s-waiting"), QStringLiteral("queue"), 60, false,
                               QStringLiteral("request"), false);
        QTest::qWait(200);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 0);
        QVERIFY2(client.heldWait().value(QStringLiteral("active")).toBool(),
                 "a confirmation shown free must leave the seat with the customer");
        QVERIFY2(!client.heldWait().value(QStringLiteral("busy")).toBool(),
                 "nothing was sent, so the seat is not busy");
        QTRY_COMPARE_WITH_TIMEOUT(feeAppeared.count(), 1, 5000);

        // The reopened popup now shows the fee and sends the marked End.
        client.releaseHeldWait(QStringLiteral("s-waiting"), QStringLiteral("queue"), 60, false,
                               QStringLiteral("request"), true);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 1, 15000);
        const QJsonObject sent = QJsonDocument::fromJson(
            m_fake->bodyFor(QStringLiteral("/api/sessions/s-waiting/end"))).object();
        QCOMPARE(sent.value(QStringLiteral("boot_cancel_minimum_disclosed")), QJsonValue(true));
    }

    /// 08-17/B7: a release confirmation whose snapshot does not match the current held wait (wrong
    /// attempt, path, length, no-limit flag or billing origin) sends nothing and leaves the seat
    /// active and not busy.
    void aStaleRecoveredReleaseSendsNothing()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        QJsonObject seatHold;
        seatHold.insert(QStringLiteral("minutes"), 60);
        seatHold.insert(QStringLiteral("no_limit"), false);
        seatHold.insert(QStringLiteral("billing_from"), QStringLiteral("request"));
        m_fake->answerSessionBody(heldSessionBody(QStringLiteral("s-waiting"), seatHold));

        AccountStateInfo account;
        account.balanceMinutes = 90;
        account.liveSessionId = QStringLiteral("s-waiting");
        emit client.sse()->accountState(account);
        QTRY_COMPARE_WITH_TIMEOUT(
            client.heldWait().value(QStringLiteral("active")).toBool(), true, 15000);

        client.releaseHeldWait(QStringLiteral("s-other"), QStringLiteral("boot"), 60, false,
                               QStringLiteral("request"), true);
        client.releaseHeldWait(QStringLiteral("s-waiting"), QStringLiteral("queue"), 60, false,
                               QStringLiteral("request"), true);
        client.releaseHeldWait(QStringLiteral("s-waiting"), QStringLiteral("boot"), 30, false,
                               QStringLiteral("request"), true);
        client.releaseHeldWait(QStringLiteral("s-waiting"), QStringLiteral("boot"), 60, true,
                               QStringLiteral("request"), true);
        client.releaseHeldWait(QStringLiteral("s-waiting"), QStringLiteral("boot"), 60, false,
                               QStringLiteral("ready"), true);
        client.releaseHeldWait(QString(), QStringLiteral("boot"), 60, false,
                               QStringLiteral("request"), true);
        // The same matching snapshot with the fee flag wrong (the boot wait carries true): refused.
        client.releaseHeldWait(QStringLiteral("s-waiting"), QStringLiteral("boot"), 60, false,
                               QStringLiteral("request"), false);
        QTest::qWait(200);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end")), 0);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 0);
        QCOMPARE(client.heldWait().value(QStringLiteral("active")).toBool(), true);
        QCOMPARE(client.heldWait().value(QStringLiteral("busy")).toBool(), false);
    }

    /// A release the server never confirmed keeps the seat on screen with its own sentence and
    /// reference; the same press may be made again.
    void anUnconfirmedWaitingReleaseKeepsTheSeat()
    {
        SeatHubClient client;
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        QJsonObject seatHold;
        seatHold.insert(QStringLiteral("minutes"), 10);
        seatHold.insert(QStringLiteral("no_limit"), false);
        seatHold.insert(QStringLiteral("billing_from"), QStringLiteral("request"));
        m_fake->answerSessionBody(heldSessionBody(QStringLiteral("s-waiting"), seatHold));

        AccountStateInfo account;
        account.balanceMinutes = 90;
        account.liveSessionId = QStringLiteral("s-waiting");
        emit client.sse()->accountState(account);
        QTRY_COMPARE_WITH_TIMEOUT(
            client.heldWait().value(QStringLiteral("active")).toBool(), true, 15000);

        m_fake->answerEnd(0);
        client.releaseHeldWait(QStringLiteral("s-waiting"), QStringLiteral("boot"), 10, false,
                               QStringLiteral("request"), true);
        QTRY_COMPARE_WITH_TIMEOUT(client.heldWait().value(QStringLiteral("busy")).toBool(), false,
                                  15000);
        QCOMPARE(client.heldWait().value(QStringLiteral("active")).toBool(), true);
        QVERIFY(!client.heldWait().value(QStringLiteral("error")).toString().isEmpty());
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 0);
        // 08-27 T2 (WR-02): the unconfirmed transport failure keeps the exact intent on disk for
        // retry (and for the next launch) while the seat stays shown with its error sentence.
        QVERIFY2(QFile::exists(QDir(m_dir->path() + QStringLiteral("/end-outbox"))
                                   .filePath(QStringLiteral("s-waiting.waiting-release"))),
                 "an unconfirmed waiting release keeps its .waiting-release record");
        QVERIFY(client.hasSavedEnd());
    }

    /// 08-27 T2 (WR-02): the recovered waiting seat's confirmed End hold is crash-durable. The
    /// record is written before the first POST, survives the app exiting after a transport
    /// failure, and a relaunched client signed in as the same account replays the identical
    /// `/end` body once until the server confirms it.
    void theRecoveredWaitingReleaseSurvivesRelaunchAndReplaysOnce()
    {
        const QString sessionId = QStringLiteral("s-waiting");
        const QString endPath = QStringLiteral("/api/sessions/s-waiting/end");
        const QString recordPath = QDir(m_dir->path() + QStringLiteral("/end-outbox"))
                                       .filePath(QStringLiteral("s-waiting.waiting-release"));
        QByteArray firstBody;
        {
            SeatHubClient client;
            client.setReconnectJitterProvider([]() { return 0.0; });
            reachHome(client, 90);
            QVERIFY(!QTest::currentTestFailed());

            QJsonObject seatHold;
            seatHold.insert(QStringLiteral("minutes"), 60);
            seatHold.insert(QStringLiteral("no_limit"), false);
            seatHold.insert(QStringLiteral("billing_from"), QStringLiteral("request"));
            m_fake->answerSessionBody(heldSessionBody(sessionId, seatHold));
            AccountStateInfo account;
            account.balanceMinutes = 90;
            account.liveSessionId = sessionId;
            emit client.sse()->accountState(account);
            QTRY_COMPARE_WITH_TIMEOUT(
                client.heldWait().value(QStringLiteral("active")).toBool(), true, 15000);

            m_fake->setEndProbe([recordPath]() { return QFile::exists(recordPath); });
            m_fake->answerEnd(0); // the first POST never reaches the server
            client.releaseHeldWait(sessionId, QStringLiteral("boot"), 60, false,
                                   QStringLiteral("request"), true);
            QTRY_VERIFY_WITH_TIMEOUT(
                m_fake->countOfPathEndingWith(QStringLiteral("/end")) >= 1, 15000);
            QVERIFY2(m_fake->endOutboxExistedAtFirstEnd(),
                     "the .waiting-release record is durable before the first POST");
            QVERIFY(QFile::exists(recordPath));
            firstBody = m_fake->bodyFor(endPath);
            const QJsonObject sent = QJsonDocument::fromJson(firstBody).object();
            QCOMPARE(sent.value(QStringLiteral("hold")).toBool(), true);
            QCOMPARE(sent.value(QStringLiteral("boot_cancel_minimum_disclosed")),
                     QJsonValue(true));
            QVERIFY(!sent.contains(QStringLiteral("hold_minutes")));
            QVERIFY(!sent.contains(QStringLiteral("active_end_confirmed")));
            // The transport failure is shown and the seat stays while the record remains queued.
            QTRY_COMPARE_WITH_TIMEOUT(client.heldWait().value(QStringLiteral("busy")).toBool(),
                                      false, 15000);
            QCOMPARE(client.heldWait().value(QStringLiteral("active")).toBool(), true);
            QVERIFY(QFile::exists(recordPath));
        }
        // The relaunch: a fresh client on the same outbox directory signs in as the same account.
        // reachHome() arms the restarted client with a fresh fake control plane, so its history
        // holds only what the replay sent: one identical `/end` request.
        SeatHubClient restarted;
        restarted.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(restarted, 90);
        QVERIFY(!QTest::currentTestFailed());
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(recordPath), 15000);
        const QList<QByteArray> replayed = m_fake->bodiesFor(endPath);
        QCOMPARE(replayed.size(), 1);
        QCOMPARE(replayed.first(), firstBody);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end-before-stream")), 0);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 0);
        QVERIFY(!restarted.hasSavedEnd());
    }

    /// 08-27 T2 (WR-02): a recovered waiting release is retired only on proof. A bare 404 (with an
    /// owned read that still shows the PREPARING waiting seat) and a malformed 2xx leave the
    /// record queued; a matching 200 Session in ENDING accepts and retires it.
    void aRecoveredWaitingReleaseIsNotRetiredByBare404OrMalformed2xx()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        QJsonObject seatHold;
        seatHold.insert(QStringLiteral("minutes"), 10);
        seatHold.insert(QStringLiteral("no_limit"), false);
        seatHold.insert(QStringLiteral("billing_from"), QStringLiteral("request"));
        m_fake->answerSessionBody(heldSessionBody(QStringLiteral("s-waiting"), seatHold));
        AccountStateInfo account;
        account.balanceMinutes = 90;
        account.liveSessionId = QStringLiteral("s-waiting");
        emit client.sse()->accountState(account);
        QTRY_COMPARE_WITH_TIMEOUT(
            client.heldWait().value(QStringLiteral("active")).toBool(), true, 15000);

        const QString recordPath = QDir(m_dir->path() + QStringLiteral("/end-outbox"))
                                       .filePath(QStringLiteral("s-waiting.waiting-release"));
        m_fake->answerEnd(404, QByteArrayLiteral("<html>404</html>"));
        client.releaseHeldWait(QStringLiteral("s-waiting"), QStringLiteral("boot"), 10, false,
                               QStringLiteral("request"), true);
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->countOfPathEndingWith(QStringLiteral("/end")) >= 1, 15000);
        // The bare 404 sends the authenticated owned read; its PREPARING body is not proof.
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->requestPaths().count(QStringLiteral("/api/sessions/s-waiting")) >= 2, 15000);
        QTest::qWait(200);
        QVERIFY2(QFile::exists(recordPath), "a bare 404 must not retire the waiting-release record");
        QVERIFY(client.hasSavedEnd());
        QCOMPARE(client.heldWait().value(QStringLiteral("active")).toBool(), true);

        // A malformed matching 2xx (no Session object) stays pending and is queued again. (The
        // fake's exact `{"status":true}` triggers its default accepted Session body, so a
        // distinct body is needed to stay malformed.)
        m_fake->answerEnd(200, QByteArrayLiteral("{\"status\":true,\"note\":\"no session\"}"));
        const int endsBefore = m_fake->countOfPathEndingWith(QStringLiteral("/end"));
        client.retryNow();
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/end")) > endsBefore,
                                 15000);
        QTest::qWait(200);
        QVERIFY2(QFile::exists(recordPath), "a malformed 2xx must not retire the waiting-release record");
        QVERIFY(client.hasSavedEnd());
        QCOMPARE(client.heldWait().value(QStringLiteral("active")).toBool(), true);

        // A matching 200 Session already ENDING accepts: the record retires and the seat clears.
        m_fake->answerEnd(200, QByteArrayLiteral("{\"id\":\"s-waiting\",\"state\":\"ENDING\"}"));
        client.retryNow();
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(recordPath), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(
            client.heldWait().value(QStringLiteral("active")).toBool(), false, 15000);
        QCOMPARE(client.appState(), QStringLiteral("home"));
        QVERIFY(!client.hasSavedEnd());
    }

    /// 08-27 T2 (WR-02): a bare 404 followed by the authenticated owned read proving the session
    /// is canonically missing retires the waiting-release record and clears the recovered seat.
    void aRecoveredWaitingReleaseRetiresOnCertifiedOwnedReadAfterBare404()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        QJsonObject seatHold;
        seatHold.insert(QStringLiteral("minutes"), 10);
        seatHold.insert(QStringLiteral("no_limit"), false);
        seatHold.insert(QStringLiteral("billing_from"), QStringLiteral("request"));
        m_fake->answerSessionBody(heldSessionBody(QStringLiteral("s-waiting"), seatHold));
        AccountStateInfo account;
        account.balanceMinutes = 90;
        account.liveSessionId = QStringLiteral("s-waiting");
        emit client.sse()->accountState(account);
        QTRY_COMPARE_WITH_TIMEOUT(
            client.heldWait().value(QStringLiteral("active")).toBool(), true, 15000);

        const QString recordPath = QDir(m_dir->path() + QStringLiteral("/end-outbox"))
                                       .filePath(QStringLiteral("s-waiting.waiting-release"));
        m_fake->answerSessionBody(canonicalErrorBody(404, QStringLiteral("SH-0000A1")));
        m_fake->answerSessionReadStatus(404);
        m_fake->answerEnd(404, QByteArrayLiteral("<html>404</html>"));
        client.releaseHeldWait(QStringLiteral("s-waiting"), QStringLiteral("boot"), 10, false,
                               QStringLiteral("request"), true);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(recordPath), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(
            client.heldWait().value(QStringLiteral("active")).toBool(), false, 15000);
        QCOMPARE(client.appState(), QStringLiteral("home"));
        QVERIFY(!client.hasSavedEnd());
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end-before-stream")), 0);
    }

    /// 08-27 T2 (WR-02): a canonical 409 ACTIVE refusal on the waiting release retires the
    /// pre-stream record, never sends `active_end_confirmed`, refreshes account state, and opens
    /// the active End dialog only when the same session is the currently attached attempt. This
    /// case is the recovered wait with no attached attempt: no dialog opens.
    void aRecoveredWaitingReleaseConflictRetiresWithoutAnEndDialog()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        reachHome(client, 90);
        QVERIFY(!QTest::currentTestFailed());

        QJsonObject seatHold;
        seatHold.insert(QStringLiteral("minutes"), 10);
        seatHold.insert(QStringLiteral("no_limit"), false);
        seatHold.insert(QStringLiteral("billing_from"), QStringLiteral("request"));
        m_fake->answerSessionBody(heldSessionBody(QStringLiteral("s-waiting"), seatHold));
        AccountStateInfo account;
        account.balanceMinutes = 90;
        account.liveSessionId = QStringLiteral("s-waiting");
        emit client.sse()->accountState(account);
        QTRY_COMPARE_WITH_TIMEOUT(
            client.heldWait().value(QStringLiteral("active")).toBool(), true, 15000);

        const QString recordPath = QDir(m_dir->path() + QStringLiteral("/end-outbox"))
                                       .filePath(QStringLiteral("s-waiting.waiting-release"));
        const int meBefore = m_fake->countOfPathEndingWith(QStringLiteral("/api/me"));
        seathub::g_showEndChoiceCalls = 0;
        m_fake->answerEnd(409, playConflictBody(
                                  QStringLiteral("You already have a session running."),
                                  QStringLiteral("SH-4K2XQ1")));
        client.releaseHeldWait(QStringLiteral("s-waiting"), QStringLiteral("boot"), 10, false,
                               QStringLiteral("request"), true);
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->countOfPathEndingWith(QStringLiteral("/end")) >= 1, 15000);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(recordPath), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(
            client.heldWait().value(QStringLiteral("active")).toBool(), false, 15000);
        QCOMPARE(client.appState(), QStringLiteral("home"));
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end-before-stream")), 0);
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/cancel")), 0);
        const QJsonObject sent =
            QJsonDocument::fromJson(m_fake->bodyFor(QStringLiteral("/api/sessions/s-waiting/end")))
                .object();
        QCOMPARE(sent.value(QStringLiteral("hold")).toBool(), true);
        QCOMPARE(sent.value(QStringLiteral("boot_cancel_minimum_disclosed")), QJsonValue(true));
        QVERIFY(!sent.contains(QStringLiteral("active_end_confirmed")));
        QTest::qWait(200);
        QCOMPARE(seathub::g_showEndChoiceCalls, 0);
        QTRY_VERIFY_WITH_TIMEOUT(m_fake->countOfPathEndingWith(QStringLiteral("/api/me")) > meBefore,
                                 15000);
        QVERIFY(!client.hasSavedEnd());
    }

    /// 08-27 T2 (WR-02): the same canonical 409 ACTIVE refusal opens the active End question only
    /// when the released session is the currently attached attempt (never fabricating consent).
    void aWaitingReleaseConflictOpensTheActiveEndDialogForTheAttachedSession()
    {
        SeatHubClient client;
        client.setReconnectJitterProvider([]() { return 0.0; });
        beginStagedSession(client);
        QVERIFY(!QTest::currentTestFailed());
        QCOMPARE(client.attachedSessionId(), QStringLiteral("s-stages"));

        const QString dirPath = m_dir->path() + QStringLiteral("/end-outbox");
        QVERIFY(QDir().mkpath(dirPath));
        const QString recordPath = QDir(dirPath).filePath(QStringLiteral("s-stages.waiting-release"));
        {
            QJsonObject report;
            report.insert(QStringLiteral("customer_quit"), true);
            report.insert(QStringLiteral("hold"), true);
            QJsonObject record;
            record.insert(QStringLiteral("account_id"), accountAId());
            record.insert(QStringLiteral("session_id"), QStringLiteral("s-stages"));
            record.insert(QStringLiteral("failed"), false);
            record.insert(QStringLiteral("delivery"), QStringLiteral("waiting_release"));
            record.insert(QStringLiteral("report"), report);
            QFile file(recordPath);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write(QJsonDocument(record).toJson(QJsonDocument::Compact));
        }

        seathub::g_showEndChoiceCalls = 0;
        seathub::g_showEndChoiceActive = false;
        m_fake->answerEnd(409, playConflictBody(
                                  QStringLiteral("You already have a session running."),
                                  QStringLiteral("SH-4K2XQ1")));
        client.retryNow();
        QTRY_VERIFY_WITH_TIMEOUT(
            m_fake->countOfPathEndingWith(QStringLiteral("/end")) >= 1, 15000);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(recordPath), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(seathub::g_showEndChoiceCalls, 1, 15000);
        QVERIFY2(seathub::g_showEndChoiceActive,
                 "the 409 ACTIVE refusal opens the active End question for the attached attempt");
        QCOMPARE(m_fake->countOfPathEndingWith(QStringLiteral("/end-before-stream")), 0);
        const QList<QByteArray> sent =
            m_fake->bodiesFor(QStringLiteral("/api/sessions/s-stages/end"));
        QVERIFY(!sent.isEmpty());
        for (const QByteArray& body : sent) {
            QVERIFY2(!QJsonDocument::fromJson(body).object().contains(
                         QStringLiteral("active_end_confirmed")),
                     "a waiting-release conflict never fabricates active_end_confirmed");
        }
        QVERIFY(!client.hasSavedEnd());
    }

    /// A Play refused for a cooldown shows the server's sentence and, beneath it, the approved
    /// Arabic for that cause and that length, in both units the server uses (T-08-14). Nothing
    /// counts down on the client and no rate is rendered.
    void aPlayRefusedForCooldownShowsHowLongInBothLanguages()
    {
        struct Case
        {
            const char* sentence;
            const char* arabic;
            int retryAfterSeconds;
        };
        const Case cases[] = {
            { "Play reopens in 30 seconds.",
              "يمكنك البدء مرة أخرى خلال 30 ثانية.", 30 },
            { "Play reopens in 5 minutes.",
              "يمكنك البدء مرة أخرى خلال 5 دقيقة.", 300 },
            { "Too many stops in a row. Play reopens in 10 minutes.",
              "أوقفت الطلب مرات كثيرة متتالية. يمكنك البدء مرة أخرى خلال 10 دقيقة.", 600 },
        };
        for (const Case& one : cases) {
            SeatHubClient client;
            reachHome(client, 90);
            QVERIFY(!QTest::currentTestFailed());
            QJsonObject body;
            body.insert(QStringLiteral("status"), false);
            body.insert(QStringLiteral("error"), QString::fromUtf8(one.sentence));
            body.insert(QStringLiteral("reference"), QStringLiteral("SH-C00LQ1"));
            body.insert(QStringLiteral("failure"), QStringLiteral("PLAY_COOLDOWN"));
            body.insert(QStringLiteral("retry_after_seconds"), one.retryAfterSeconds);
            m_fake->answerPlay(409, QJsonDocument(body).toJson(QJsonDocument::Compact));

            client.start();
            QTRY_COMPARE_WITH_TIMEOUT(client.homeStatus(), QStringLiteral("refused"), 15000);
            QCOMPARE(client.failure().value(QStringLiteral("error")).toString(),
                     QString::fromUtf8(one.sentence));
            QCOMPARE(client.endReasonTextArabic(), QString::fromUtf8(one.arabic));
            QVERIFY(!client.contactSupportVisible());
            QCOMPARE(client.appState(), QStringLiteral("home"));
        }
    }
};

// Not QTEST_MAIN: the A2 test re-runs this binary as a child process (account_race::runChild)
// before any Qt test application exists.
int main(int argc, char* argv[])
{
    if (argc > 1 && std::strcmp(argv[1], account_race::kChildFlag) == 0) {
        return account_race::runChild(argc, argv);
    }
    QGuiApplication app(argc, argv);
    app.setAttribute(Qt::AA_Use96Dpi, true);
    TstFacadeWiring tc;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&tc, argc, argv);
}

#include "tst_facade_wiring.moc"
