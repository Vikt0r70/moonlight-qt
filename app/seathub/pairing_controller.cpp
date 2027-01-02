#include "pairing_controller.h"
#include <QPointer>
#include "log_shipper.h"

#include <QLoggingCategory>
#include <QSet>

Q_LOGGING_CATEGORY(seathubPairing, "seathub.pairing")

namespace {

const char* kStateIdle = "idle";
const char* kStateAuthorizing = "authorizing";
const char* kStatePairing = "pairing";
const char* kStateReady = "ready";
const char* kStateFailed = "failed";

// J-16 / 06.1's ADR item 3: the server answers 200 now, with one of these `SessionState` values,
// while the rig is still getting ready - replacing the 409 an older server still sends for the
// same thing. Either shape is a wait, not a failure: this set is checked in `handleAuthorization`
// right where the 409 branch already is, and handled exactly the same way (it costs nothing
// against the pairing deadline below, because that clock bounds a pairing resolving, not the rig
// getting ready).
const QSet<QString> kWaitingStates = {
    QStringLiteral("REQUESTED"),
    QStringLiteral("ALLOCATED"),
    QStringLiteral("PREPARING"),
};

// `docs/spec/copy.md` §Play flow. A pairing that does not resolve is a SeatHub failure with a
// reason and a retry, never a Moonlight error surface (ADR-0008, D-51). These are the local sentences;
// a control-plane refusal carries the control plane's own sentence and reference instead.
const char* kTimedOut = "The rig didn't finish connecting. Try again.";
const char* kNoAuthorization = "We couldn't get this session ready. Try again.";

// 409 from `GET /api/sessions/{id}/pairing` means the session is not in a state that has a
// pairing target yet - the host has not reached READY. That is a wait, not a failure.
const int kHttpConflict = 409;

// 412 from the same route: the control plane refused to start the session because it could not
// verify a path to the rig (M002 T011). Terminal, never retried; `kind` tells it apart from any
// other 412 a proxy might send.
const int kHttpPreconditionFailed = 412;
const char* kRefusalKind = "session.no_verified_path";
const char* kRefusalFailurePrefix = "session_refused.";

// `docs/spec/copy.md` "Refused starts", one sentence per closed `refusal_reason`. The server's own
// `error` text carries only the first clause; the second sentence ("You were not charged.") is the
// client's, so the whole sentence is built here from the reason alone and the server text never
// reaches the screen.
struct RefusalSentence {
    const char* reason;
    const char* sentence;
};
const RefusalSentence kRefusalSentences[] = {
    {"no_external_path",
      "We could not verify a usable connection from your network, so we did not start your "
      "session. You were not charged."},
    {"no_lease",
     "Your session has no connection permission yet, so we did not start it. You were not charged."},
    {"host_unknown",
     "We could not verify the address of your rig, so we did not start your session. You were not "
     "charged."},
    {"port_unverified",
     "We could not verify a working path to your rig, so we did not start your session. You were "
     "not charged."},
};

} // namespace

bool isSessionRefusal(const SeatHubFailure& failure)
{
    return failure.failure.startsWith(QLatin1String(kRefusalFailurePrefix));
}

QString pairingFailureStage(const SeatHubFailure& failure)
{
    return isSessionRefusal(failure) ? QStringLiteral("session_refused") : QStringLiteral("pairing");
}

void PairingController::setHelloClock(const QDateTime& serverUtc, const QDateTime& localUtc)
{
    m_helloServerUtc = serverUtc;
    m_helloLocalUtc = localUtc;
}

PairingController::PairingController(QObject* parent)
    : QObject(parent),
      m_state(QString::fromLatin1(kStateIdle)),
      m_pollTimer(new QTimer(this))
{
    m_pollTimer->setSingleShot(true);
    connect(m_pollTimer, &QTimer::timeout, this, &PairingController::pollAuthorization);
    // V9: the deadline's own timer. Unlike the poll-entry check, this fires even when a poll reply
    // never arrives (a stalled transport), which is exactly the case the own timer is for.
    m_deadlineTimer = new QTimer(this);
    m_deadlineTimer->setSingleShot(true);
    connect(m_deadlineTimer, &QTimer::timeout, this, &PairingController::deadlineExpired);
    connect(this, &QObject::destroyed, []() { LogShipper::clearRedactions(); });
}

void PairingController::setControlPlane(ControlPlaneClient* client)
{
    m_client = client;
}

PairingController::~PairingController()
{
    if (m_cancelAuthorization) m_cancelAuthorization();
}

void PairingController::setSeam(PairingSeam* seam)
{
    m_seam = seam;
}

void PairingController::setPollIntervalMs(int milliseconds)
{
    m_pollIntervalMs = qMax(1, milliseconds);
}

void PairingController::setDeadlineMs(int milliseconds)
{
    m_deadlineMs = qMax(1, milliseconds);
    if (m_deadlineTimer && m_deadlineTimer->isActive()) {
        m_deadlineTimer->start(m_deadlineMs);
    }
}

void PairingController::setState(const QString& state)
{
    if (m_state == state) {
        return;
    }
    m_state = state;
    emit stateChanged();
}

bool PairingController::deadlineExceeded() const
{
    return m_deadlineLimitApplies && m_clock.isValid() && m_clock.elapsed() >= m_deadlineMs;
}

void PairingController::start(const QString& sessionId)
{
    begin(sessionId, false);
}

void PairingController::startReconnect(const QString& sessionId, quint64 tag)
{
    m_reconnectTag = tag;
    begin(sessionId, true);
}

void PairingController::begin(const QString& sessionId, bool reconnect)
{
    LogShipper::clearRedactions();
    if (!reconnect) m_reconnectTag = 0;
    m_reconnect = reconnect;
    m_retryDelayMs = 0;
    // A new attempt: whatever the previous one still has in flight no longer belongs here.
    ++m_attempt;
    if (m_cancelAuthorization) m_cancelAuthorization();
    m_cancelAuthorization = {};
    if (sessionId.isEmpty()) {
        fail(SeatHubFailure::local(QString::fromLatin1(kNoAuthorization)));
        return;
    }

    m_sessionId = sessionId;
    m_clientUuid.clear();
    m_finished = false;
    m_pcConfirmed = false;
    m_sessionReadSeq = 0;
    m_polls = 0;
    m_conflictPolls = 0;
    m_transportFailureSeen = false;
    // A reconnect keeps the last target: the check after a bad end still needs the rig's address.
    if (!reconnect) {
        m_lastTarget = PairingTarget();
    }
    m_handshakeStarted = false;
    m_handshakeInFlight = false;
    m_inFlightSessionId.clear();
    m_clock.start();
    // 08-62: the 30 s limit counts only from the server's first READY answer, so the deadline
    // timer is not armed yet. The clock runs from here so a refusal record has a duration.
    m_deadlineLimitApplies = false;
    m_deadlineTimer->stop();

    qCInfo(seathubPairing) << "silent pairing started for session" << sessionId;

    // No PIN surface is created here or anywhere below. The customer is never asked for one
    // (STREAM-03): the PIN exists only between the control plane and the engine's handshake.
    setState(QString::fromLatin1(kStateAuthorizing));
    pollAuthorization();
}

void PairingController::cancel()
{
    // The attempt ends here: a poll reply or a handshake result still in flight for it is dropped
    // when it arrives, so it cannot finish, fail or pair a later attempt.
    ++m_attempt;
    if (m_cancelAuthorization) m_cancelAuthorization();
    m_cancelAuthorization = {};
    m_pollTimer->stop();
    m_deadlineTimer->stop();
    m_finished = true;
    m_pcConfirmed = false;
    m_deadlineLimitApplies = false;
    m_clock.invalidate();
    m_sessionId.clear();

    // G-06.2-2 teardown recovery: a handshake that ran leaves the rig holding a pending pairing
    // session keyed by the shared upstream uniqueid, and the next Play from any install would
    // collide with it (409). Ask the seam for the one rig-side clear - fire-and-forget, never a
    // rig wait here - exactly once, for the last target a handshake was actually started for. A
    // cancel before any handshake ran sends nothing: with no pending session of ours to clear,
    // the request could only hit a session another install is pairing.
    if (m_handshakeStarted) {
        if (m_seam != nullptr) {
            m_seam->clearPendingPairing(m_lastTarget);
        }
        m_handshakeStarted = false;
        m_handshakeInFlight = false;
    }
    setState(QString::fromLatin1(kStateIdle));
    LogShipper::clearRedactions();
}

void PairingController::pollNow()
{
    // A push after the same-PC check but before the engine starts must still get an authoritative
    // session read: the PC answer does not freeze the rental's state. Only a reconnect can ask
    // for that fresh read after its handshake finished. Every fresh read gets a sequence number so
    // an older reply cannot clear the permission a newer notification requested.
    if (m_reconnect && m_finished && !m_sessionId.isEmpty() && m_client != nullptr) {
        if (m_pcConfirmed) {
            requestFreshPostPcSessionRead();
            return;
        }
        const quint64 attempt = m_attempt;
        const quint64 read = ++m_sessionReadSeq;
        const QPointer<PairingController> guard(this);
        m_client->fetchSession(m_sessionId, [guard, attempt, read](const ControlPlaneResult& result) {
            if (guard && read == guard->m_sessionReadSeq) {
                guard->handleSessionRead(attempt, result);
            }
        });
        return;
    }
    m_pollTimer->stop();
    pollAuthorization();
}

void PairingController::requestFreshPostPcSessionRead()
{
    if (!m_reconnect || !m_client || m_sessionId.isEmpty() || !m_pcConfirmed) {
        return;
    }
    const quint64 attempt = m_attempt;
    const quint64 read = ++m_sessionReadSeq;
    const QString rental = m_sessionId;
    const QPointer<PairingController> guard(this);
    m_client->fetchSession(rental, [guard, attempt, read](const ControlPlaneResult& result) {
        if (guard && guard->m_attempt == attempt && guard->m_sessionReadSeq == read) {
            guard->handlePostPcSessionRead(attempt, read, result);
        }
    });
}

void PairingController::handlePostPcSessionRead(quint64 attempt, quint64 readSeq,
                                                const ControlPlaneResult& result)
{
    if (!m_reconnect || !m_pcConfirmed || attempt != m_attempt || readSeq != m_sessionReadSeq) {
        return;
    }
    if (!result.ok) {
        if (result.statusCode == 0 || result.statusCode >= 500) {
            scheduleNextPoll();
            return;
        }
        m_pcConfirmed = false;
        fail(result.toFailure(), result.statusCode >= 400 && result.statusCode < 500
                                     ? QStringLiteral("refused")
                                     : QStringLiteral("bad_response"));
        return;
    }
    SessionInfo info;
    if (!SessionInfo::parse(result.body, &info) || info.id.isEmpty() || info.id != m_sessionId) {
        m_pcConfirmed = false;
        fail(SeatHubFailure::local(QString::fromLatin1(kNoAuthorization)),
             QStringLiteral("bad_response"));
        return;
    }
    emit sessionRead(info);
    if (info.isTerminal() || info.state == QLatin1String("ENDING")) {
        // The facade's session-state handler vetoes the try and discards a saved End; no start.
        m_pcConfirmed = false;
        return;
    }
    if (info.state != QLatin1String("ACTIVE")) {
        m_pcConfirmed = false;
        fail(SeatHubFailure::local(QString::fromLatin1(kNoAuthorization)),
             QStringLiteral("not_ready"));
        return;
    }
    m_pcConfirmed = false;
    setState(QString::fromLatin1(kStateReady));
    qCInfo(seathubPairing) << "silent pairing complete";
    emit pairingCompleted(m_clientUuid);
    emit reconnectCompleted(m_reconnectTag, m_clientUuid);
    LogShipper::clearRedactions();
}

void PairingController::scheduleNextPoll()
{
    if (!m_reconnect) {
        m_pollTimer->start(m_pollIntervalMs);
        return;
    }
    const int maxDelay = m_pollIntervalMs * 5;
    const int delay = m_retryDelayMs > 0 ? m_retryDelayMs : m_pollIntervalMs;
    m_retryDelayMs = qMin(delay * 8 / 5, maxDelay);
    const int jittered = m_retryJitter ? m_retryJitter(delay) : delay;
    m_pollTimer->start(qBound(0, qMin(jittered, maxDelay), maxDelay));
}

void PairingController::deadlineExpired()
{
    // V9: the deadline's own timer. Guarded the same way the poll-entry check is, so a timer that
    // fires after the attempt already finished (or was cancelled) does nothing.
    if (m_finished || m_sessionId.isEmpty() || !m_deadlineLimitApplies) {
        return;
    }
    fail(SeatHubFailure::local(QString::fromLatin1(kTimedOut)),
         m_transportFailureSeen ? QStringLiteral("unreachable_deadline")
                                : QStringLiteral("deadline"));
}

void PairingController::pollAuthorization()
{
    if (m_reconnect && m_finished && m_pcConfirmed) {
        requestFreshPostPcSessionRead();
        return;
    }
    if (m_finished || m_sessionId.isEmpty()) {
        return;
    }

    if (deadlineExceeded()) {
        // D-08: nothing resolved inside 90 s. Fail closed. The host side cancels its own
        // pending request at the same horizon; this client's job is to stop waiting and say so
        // rather than leave a half-open handshake behind.
        fail(SeatHubFailure::local(QString::fromLatin1(kTimedOut)),
             m_transportFailureSeen ? QStringLiteral("unreachable_deadline")
                                    : QStringLiteral("deadline"));
        return;
    }

    if (m_client == nullptr) {
        fail(SeatHubFailure::local(QString::fromLatin1(kNoAuthorization)));
        return;
    }

    ++m_polls;
    const quint64 attempt = m_attempt;
    if (m_cancelAuthorization) m_cancelAuthorization();
    const quint64 read = ++m_authorizationRead;
    const QPointer<PairingController> guard(this);
    m_cancelAuthorization = m_client->fetchSessionAuthorization(
        m_sessionId,
        [guard, attempt, read](const ControlPlaneResult& result) {
            if (guard && read == guard->m_authorizationRead) {
                guard->m_cancelAuthorization = {};
                if (!result.wasAborted) guard->handleAuthorization(attempt, result);
            }
        });

    // The session itself, on the same tick (ADR-0055): the state the connecting stages come from.
    // Fire and forget - it never decides when the next poll is, so a slow or failed read cannot
    // slow pairing down or spend its deadline.
    const quint64 sessionRead = ++m_sessionReadSeq;
    m_client->fetchSession(m_sessionId, [guard, attempt, sessionRead](const ControlPlaneResult& result) {
        if (guard && sessionRead == guard->m_sessionReadSeq) {
            guard->handleSessionRead(attempt, result);
        }
    });
}

void PairingController::handleSessionRead(quint64 attempt, const ControlPlaneResult& result)
{
    // After pairing has finished (or was cancelled) the engine owns what the customer sees, and a
    // reply for an earlier attempt - an earlier session, or the same session started again - must
    // never speak for this one.
    if (attempt != m_attempt || (m_finished && !m_reconnect) || !result.ok) {
        return;
    }

    SessionInfo info;
    if (!SessionInfo::parse(result.body, &info)) {
        return;
    }
    emit sessionRead(info);
}

void PairingController::handleAuthorization(quint64 attempt, const ControlPlaneResult& result)
{
    // A reply issued for an earlier attempt is not this attempt's to act on: it would otherwise
    // reschedule this attempt's polls, spend its clock, or pair a PIN of the other attempt.
    if (attempt != m_attempt || m_finished) {
        return;
    }

    if (!result.ok) {
        if (result.statusCode == kHttpConflict) {
            if (m_reconnect) {
                // Reconnecting: a 409 means the rental ended or the server no longer knows this
                // client's address. That ends the try, never a retry.
                fail(result.toFailure(), QStringLiteral("refused"));
                return;
            }
            // No pairing target yet. This is the expected state for the first polls while the
            // host is still being prepared, so it is not logged as a problem.
            //
            // Nor does it spend D-08's 90 s, which bounds a pairing resolving, not the rig getting
            // ready: preparation has its own server deadline, and a session that deadline fails
            // arrives here as a terminal session read (`SeatHubClient::handleSessionState`).
            ++m_conflictPolls;
            m_transportFailureSeen = false;
            // 08-62: "not ready" never starts or restarts the 30 s limit; the clock awaits READY.
            m_deadlineLimitApplies = false;
            m_deadlineTimer->stop();
            scheduleNextPoll();
            return;
        }

        if (result.statusCode == 0 || (result.statusCode >= 500 && result.statusCode <= 599)) {
            // FIX-01: a poll that never reached the control plane (no status at all) or one the
            // server could not answer at all (5xx) is a lost poll, not a refused start. Ask again
            // on the normal interval; neither `m_clock` nor the deadline timer restarts here. A
            // status of 0 means nothing was reached, which is what the deadline reports as
            // `unreachable_deadline`; a 5xx means the server was reached.
            if (result.statusCode == 0) {
                m_transportFailureSeen = true;
            }
            scheduleNextPoll();
            return;
        }

        // While reconnecting, the path to the rig may simply not be verified again yet.
        if (m_reconnect && result.statusCode == kHttpPreconditionFailed
            && result.kind == QLatin1String(kRefusalKind)
            && result.refusalReason == QLatin1String("port_unverified")) {
            scheduleNextPoll();
            return;
        }

        if (result.statusCode == kHttpPreconditionFailed
            && result.kind == QLatin1String(kRefusalKind)) {
            // A refused start. Fail here, before any PairingTarget exists, so no port is dialled
            // and the customer sees the sentence at once instead of after the 30 s deadline. A
            // reason outside the closed set keeps the server's own sentence and the class
            // `unknown`: still a refusal, never a retry and never a "pairing" end.
            QString sentence = result.error;
            QString reason = QStringLiteral("unknown");
            const QString refusalReason = result.refusalReason;
            for (const RefusalSentence& known : kRefusalSentences) {
                if (refusalReason == QLatin1String(known.reason)) {
                    sentence = QString::fromLatin1(known.sentence);
                    reason = refusalReason;
                    break;
                }
            }
            AttemptRecord record;
            record.sessionId = m_sessionId;
            record.attempt = 1;
            record.outcome = QStringLiteral("refused");
            record.refusalClass = reason;
            record.durationMs = m_clock.elapsed();
            stampAttemptClock(&record, m_helloServerUtc, m_helloLocalUtc);
            logAttemptRecord(record);
            emit attemptRecorded(record);
            fail(SeatHubFailure::api(kHttpPreconditionFailed, sentence, result.reference,
                                     QLatin1String(kRefusalFailurePrefix) + reason));
            return;
        }

        fail(result.toFailure(), result.statusCode >= 400 && result.statusCode < 500
                                    ? QStringLiteral("refused")
                                    : QStringLiteral("bad_response"));
        return;
    }

    m_transportFailureSeen = false;

    SessionAuthorization authorization;
    if (!SessionAuthorization::parse(result.body, &authorization)) {
        fail(SeatHubFailure::local(QString::fromLatin1(kNoAuthorization)),
             QStringLiteral("bad_response"));
        return;
    }

    // Only the session that was streaming can be reconnected.
    if (m_reconnect
        && (authorization.state != QLatin1String("ACTIVE") || authorization.hostAddress.isEmpty())) {
        fail(SeatHubFailure::local(QString::fromLatin1(kNoAuthorization)),
             QStringLiteral("not_ready"));
        return;
    }

    if (kWaitingStates.contains(authorization.state)) {
        // J-16 / 06.1's ADR item 3: a 200 answer whose state is REQUESTED, ALLOCATED or
        // PREPARING is the rig still getting ready, told the modern way. Handled exactly like
        // the 409 branch above - it is not logged as a problem, it does not grant, and it does
        // not spend the pairing deadline: preparation has its own server deadline, and a session
        // that deadline fails arrives here as a terminal session read, not as this poll's answer.
        ++m_conflictPolls;
        m_transportFailureSeen = false;
        // 08-62: a waiting state is "not ready": it never starts or restarts the 30 s limit.
        m_deadlineLimitApplies = false;
        m_deadlineTimer->stop();
        scheduleNextPoll();
        return;
    }

    // 08-62: the 30 s pairing clock counts only from the server's first READY answer (any answer
    // that is not a waiting state). Until then a not-ready answer, a lost poll and a 5xx all poll
    // again with no limit. Set before the in-flight check so a Play the server has moved to a
    // pairing target stays limited as before; a later READY answer changes nothing while set.
    if (!m_reconnect && !m_deadlineLimitApplies) {
        m_deadlineLimitApplies = true;
        m_clock.restart();
        // V9: the deadline runs on its own timer from here, so a stalled poll cannot hide it.
        m_deadlineTimer->start(m_deadlineMs);
    }

    // A-68 / D-06 reversal: `authorization.qualityProfile` is parsed above but never forwarded -
    // nothing reads it any more.

    // Single-flight (G-06.2-2): while this session's handshake is still in flight, a stray tick or
    // a push-driven pollNow() that lands here must not start a second one - the customer's rig saw
    // three back-to-back getservercert sequences in one second, two of them 409s, because nothing
    // stopped the re-fire. One handshake at a time is the whole contract: one Play, one
    // getservercert sequence. The handshake in flight carries its own 90 s deadline, so this is
    // not a hang: it resolves (or times out) on its own, and the answer's `handleSeamResult`
    // decides what happens next. No reschedule here either - nothing is being waited on.
    const QString pairingSessionId =
        authorization.sessionId.isEmpty() ? m_sessionId : authorization.sessionId;
    if (m_handshakeInFlight && pairingSessionId == m_inFlightSessionId) {
        return;
    }

    // Not while reconnecting: the facade reads this as the start of a first pairing.
    if (!m_reconnect) {
        emit authorizationGranted();
    }

    if (!m_reconnect && authorization.pairingPin.isEmpty()) {
        // `pairing_pin` is null until the host is ready to pair. Poll again rather than seating
        // an empty PIN into the engine.
        scheduleNextPoll();
        return;
    }

    if (!authorization.isReady()) {
        fail(SeatHubFailure::local(QString::fromLatin1(kNoAuthorization)),
             QStringLiteral("not_ready"));
        return;
    }

    if (m_seam == nullptr) {
        // No engine pairing seam was supplied. Failing closed is the only safe answer: silently
        // reporting success here would tell the caller a rig was paired when nothing paired.
        fail(SeatHubFailure::local(QString::fromLatin1(kNoAuthorization)),
             QStringLiteral("no_seam"));
        return;
    }

    setState(QString::fromLatin1(kStatePairing));
    // The handshake now carries its own deadline; this controller's 30 s clock no longer applies.
    m_deadlineTimer->stop();

    PairingTarget target;
    target.sessionId = authorization.sessionId.isEmpty() ? m_sessionId : authorization.sessionId;
    target.hostAddress = authorization.hostAddress;
    target.httpsPort = authorization.httpsPort;
    target.controlPort = authorization.controlPort;
    target.rtspPort = authorization.rtspPort;
    target.pairingPin = authorization.pairingPin;
    // W03 / L07: carried as the control plane sent it, for a new session and for a same-session
    // reconnect alike. Only the seam acts on it, and only with trust this app run itself pinned
    // (`HeldRigTrust`); absent or false means the normal handshake, and a warm attempt that fails
    // falls back to it there. This controller starts one handshake per attempt
    // (`m_handshakeInFlight`).
    target.warmReturn = authorization.warmReturn;
    // SC18: the reconnect flow is the ACTIVE session, whatever `warm_return` says; a NEW session on
    // a free return hold also has `warmReturn` true and must keep the seam's one pairing retry.
    target.reconnecting = authorization.state == QLatin1String("ACTIVE");
    LogShipper::setRedactions({target.hostAddress});

    target.samePcOnly = m_reconnect;

    // The engine seam gets the address and the PIN. Nothing else in this process does.
    m_lastTarget = target;
    // A same-PC check leaves nothing pending on the rig, so cancel() has nothing to clear.
    m_handshakeStarted = !m_reconnect;
    m_handshakeInFlight = true;
    m_inFlightSessionId = target.sessionId;
    // `attempt` is the current one (checked at the top): the handshake's result is held to it.
    // The callback is owned by the seam and can outlive this controller (CR-10).
    const QPointer<PairingController> guard(this);
    m_seam->pair(target, [guard, attempt](bool ok, const QString& uuid,
                                          const QString& engineError) {
        if (guard) guard->handleSeamResult(attempt, ok, uuid, engineError);
    });
}

void PairingController::handleSeamResult(quint64 attempt, bool ok, const QString& clientUuid,
                                         const QString& engineError)
{
    // The handshake of an earlier attempt finishing late: it neither completes nor fails this one,
    // and it does not touch this attempt's in-flight flag, which belongs to its own handshake.
    if (attempt != m_attempt) {
        return;
    }

    if (m_finished) {
        m_handshakeInFlight = false;
        return;
    }

    m_handshakeInFlight = false;
    m_pollTimer->stop();
    m_deadlineTimer->stop();

    if (!ok && m_reconnect && engineError.isEmpty()) {
        // Nothing answered: ask again.
        setState(QString::fromLatin1(kStateAuthorizing));
        scheduleNextPoll();
        return;
    }

    if (!ok) {
        // The engine's own sentence is diagnostic only - it is never what the customer reads
        // (D-51, T-03-05). `local()` keeps it out of the rendered reason.
        SeatHubFailure failure = SeatHubFailure::local(QString::fromLatin1(kTimedOut));
        failure.diagnostic = engineError;
        fail(failure);
        return;
    }

    if (clientUuid.isEmpty()) {
        // Upstream reported success without an exact client UUID. The UUID is the only thing
        // that identifies this client (Pitfall 3, D-07) and teardown cannot verify a removal
        // without it, so an unidentified success is a failure (Pitfall 3, fail-closed).
        fail(SeatHubFailure::local(QString::fromLatin1(kNoAuthorization)));
        return;
    }

    m_finished = true;
    m_clientUuid = clientUuid;
    if (m_reconnect) {
        // CR-02: the PC answer alone does not allow a start. Require a fresh authoritative
        // session read for this rental, tied to this attempt and read sequence.
        m_pcConfirmed = true;
        setState(QString::fromLatin1(kStateReady));
        requestFreshPostPcSessionRead();
        return;
    }
    setState(QString::fromLatin1(kStateReady));
    qCInfo(seathubPairing) << "silent pairing complete";
    emit pairingCompleted(clientUuid);
    LogShipper::clearRedactions();
}

void PairingController::fail(const SeatHubFailure& failure, const QString& attemptFailureClass)
{
    m_pollTimer->stop();
    m_deadlineTimer->stop();
    m_finished = true;
    m_pcConfirmed = false;
    setState(QString::fromLatin1(kStateFailed));

    // Logged without the PIN and without the address. What support needs is the reference and
    // the fact that pairing did not resolve, not the credentials that were in flight.
    qCWarning(seathubPairing) << "silent pairing failed; reference" << failure.reference;

    if (!attemptFailureClass.isEmpty()) {
        emit stepFailed(QStringLiteral("pair_authorize"), attemptFailureClass,
                        m_clock.isValid() ? m_clock.elapsed() : -1);
    }
    emit pairingFailed(failure);
    if (m_reconnect) emit reconnectFailed(m_reconnectTag, failure);
    LogShipper::clearRedactions();
}
