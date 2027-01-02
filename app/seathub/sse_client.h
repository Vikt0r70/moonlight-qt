#pragma once

// SeatHub's SSE frame reader for `/api/stream` (ADR-0062 decisions 1, 9, 10; ADR-0067 decisions
// 2-3; ADR-0044 confinement to `app/seathub/`).
//
// Hand-written, not a third-party library: the wire format here is `event:`/`data:`/`: comment`
// lines with no `Last-Event-ID` replay (ADR-0062 decision 4, `06.4-RESEARCH-FORK.md` "Don't
// Hand-Roll"), and Qt has no `EventSource` of its own. `feed()` is the test seam and the
// production entry point alike: it takes raw bytes exactly as `QNetworkReply::readyRead` would
// hand them, split anywhere a chunk boundary happens to fall, so the parser is asserted without a
// socket (Task 1). `ControlPlaneClient::openAccountStream()` is what actually opens the
// connection, owns the reply, and calls `feed()` (Task 2) - the bearer token never crosses into
// this object (D-35, T-06.4-45).
//
// Reuses `SessionInfo::parse` for `session.state` verbatim - one parser, never a second one
// (`06.4-RESEARCH-FORK.md` §1.2). `AccountStateInfo` is new: no existing fork struct carries
// `wallet` + `live_session_id` + `open_topup_notice` + `signup_stage` together.

#include <QByteArray>
#include <QDateTime>
#include <QElapsedTimer>
#include <QMetaType>
#include <QObject>
#include <QString>

#include <functional>

#include "control_plane_client.h"

class QJsonObject;
class QNetworkReply;
class QTimer;
class ControlPlaneClient;

/// `Account1.return_hold` (ADR-0187 AD-3): the customer's held PC as the account frame carries it.
/// Absent/null reads as no hold; the struct never carries a host id.
struct ReturnHoldInfo
{
    QString holdId;
    QString kind;
    QString expiresAt;
    bool paused = false;
    /// 3.67.0/ADR-0211 item 4b: true when the customer's End of this converted hold qualifies
    /// for the 5-minute Cancel minimum. Optional; absent reads false.
    bool cancelMinimumApplies = false;
};

/// `AccountStateEvent.account` (`docs/spec/openapi.yaml`): the `account:{user_id}` topic's
/// snapshot and `GET /api/account-state`'s body. Defensive like `SessionInfo::parse` - a
/// malformed or absent field reads empty/zero, never a crash (T-06.4-46).
struct AccountStateInfo
{
    /// `wallet.balance_minutes`, signed (ADR-0075: negative after a valid delayed debit exceeded the
    /// balance). A malformed/absent value reads 0.
    qint64 balanceMinutes = 0;
    /// `live_session_id`. Empty when the account has no live session.
    QString liveSessionId;
    /// `open_topup_notice`'s own `id`, when the notice object is present; empty when
    /// `open_topup_notice` is null (the common case).
    QString openTopupNoticeId;
    /// `SignupStage`: `email_pending` | `phone_pending` | `complete`.
    QString signupStage;
    /// `access_status` (`pending` for a waiting account), empty when the server sent none.
    QString accessStatus;
    /// The held PC, or an empty `holdId` when the account has none.
    ReturnHoldInfo returnHold;

    static bool parse(const QJsonObject& account, AccountStateInfo* out);
};
// Crosses a QSignalSpy/queued-connection boundary the same way `SessionInfo` already does.
Q_DECLARE_METATYPE(AccountStateInfo)

/// `session.command` (ADR-0190 AD-2): one customer control RentaHub sent, as the control plane
/// re-emits it on this customer's own live `session:{id}` topic. The frame is
/// `{"command":{"id","kind","issued_at"},"session_id"}`; `kind` is one of the five frozen values and
/// is left unvalidated here, because "which kinds this build acts on" belongs with the action, not
/// the wire parser. `session_id` is what lets the facade drop a command aimed at another attempt
/// (finding 5), so a frame without it is nothing to act on. Defensive like `SessionInfo::parse`: a
/// command with no id, no kind or no session reads as nothing to act on, never a crash.
struct SessionCommandInfo
{
    /// The server's own row id. RentaPC acts on one id once (ADR-0190 AD-3).
    QString id;
    /// `end_question` | `toggle_stats` | `toggle_fullscreen` | `minimize` | `release_input`.
    QString kind;
    /// The session the command was issued for, from the frame's `session_id` beside `command`.
    QString sessionId;
    /// The server's `issued_at`, evidence only; the client never compares it to its own clock.
    QString issuedAt;

    static bool parse(const QJsonObject& command, const QString& sessionId,
                      SessionCommandInfo* out);
};
Q_DECLARE_METATYPE(SessionCommandInfo)

/// One connection's frame reader and the connection's own state machine (Task 2: L3-L5,
/// ADR-0067). Owns no `QNetworkAccessManager` of its own - `openAccountStream()` on the
/// `ControlPlaneClient` given to `setControlPlane()` opens each attempt, on its own manager, so
/// the bearer never crosses into this object (D-35, T-06.4-45). `feed()` stays the test seam
/// (Task 1); `start()`/`stop()` are the production entry points that wire a real `QNetworkReply`
/// to it.
class SseClient : public QObject
{
    Q_OBJECT

    /// `idle` (never started, or `stop()` called) | `connecting` (a reply is open, not live yet)
    /// | `live` | `paused` (L5: not live for `pausedDelayMs`, shows the fallback indicator) |
    /// `stopped` (revoked, or a 401/403 - requests no further stream).
    Q_PROPERTY(QString state READ state NOTIFY stateChanged)

public:
    explicit SseClient(QObject* parent = nullptr);

    /// Raw bytes from the wire, in any chunking - a whole frame at once, or one byte at a time
    /// (`splitsFramesAtAnyByte`). Reassembles lines across calls (CR, LF or CRLF, split anywhere),
    /// ignores comment lines (`: ...`) and field names this build does not recognise, and
    /// dispatches one frame per blank line - SSE's own additive contract: an event type this
    /// build has no case for is a silent no-op, never an error.
    void feed(const QByteArray& chunk);

    /// The `ControlPlaneClient` whose `openAccountStream()`/`m_streamNetwork` opens every attempt
    /// this object makes. Must be set before `start()`.
    void setControlPlane(ControlPlaneClient* controlPlane);

    /// Opens the first attempt and arms the paused-fallback timer. A second call while already
    /// running is a no-op (mirrors `SessionWebSocket::open`'s own idempotence).
    void start();
    /// Closes deliberately: aborts any open reply, stops every timer, and - unlike a `revoked`
    /// closing - never reconnects and never emits `revoked()`. `idle`, not `stopped`: this is not
    /// the server saying no, it is the caller saying stop.
    void stop();

    QString state() const { return m_state; }

    /// ADR-0187 AD-3/B5: a counter incremented for every `account.state` frame this connection
    /// dispatches. The facade records it before an account GET and drops the answer if it moved, so
    /// a slower read can never restore a hold a newer frame already cleared. Monotonic for the life
    /// of the object, across reconnects.
    quint64 accountFrameSequence() const { return m_accountFrameSeq; }

    /// V-COUNTDOWN (ADR-0083 decision 7): whole seconds until this client's own scheduled
    /// reconnect fires, or -1 when no retry is armed (an attempt is in flight, or it is live or
    /// stopped). The facade takes the sooner of this and its own 10 s fallback read.
    int nextRetrySeconds() const;

    /// V-WAKE (ADR-0083 decision 3): a network-back wake-up hint. If a reconnect is armed, start it
    /// at once; otherwise nothing (an attempt in flight or a live stream is not interrupted).
    void wakeNow();

    /// L3: 45 000 ms by default (`docs/spec/timing.md` L3). Only enforced once a hello has named
    /// `alive_ms` - see `feed()`'s `hello` handling.
    void setDeadStreamTimeoutMs(int ms);
    /// V-L4 (ADR-0083 decision 4): 15 000 ms by default. A push-stream connection that has not
    /// received `stream.hello` this long after it opened is closed and retried (15 s is HostHub's
    /// existing connect timeout). `stream.alive` is not a substitute - only `stream.hello` stops
    /// this timer.
    void setHelloTimeoutMs(int ms);
    /// ADR-0179 (`docs/spec/timing.md` L4): 2 000 ms by default. Armed when 2xx response metadata
    /// arrives on an attempt; the first dispatched frame stops it (a comment line is not a frame).
    /// On expiry the connection is aborted and retried through the ordinary loss path.
    void setFirstFrameTimeoutMs(int ms);
    /// L5: 10 000 ms by default (`docs/spec/timing.md` L5) - not live this long starts the fallback
    /// read (`pausedChanged`); with no hello this long the live-updates indicator shows
    /// (`liveUpdatesLostChanged`, R7).
    void setPausedDelayMs(int ms);
    /// L4's `replaced` case: 30 000 ms by default (`docs/spec/timing.md` L4) - waits the cap
    /// rather than the ordinary schedule, so as not to fight the connection that just replaced
    /// this one.
    void setReconnectCapMs(int ms);
    /// Overrides the jitter term `reconnectDelayMs` reads by default (`QRandomGenerator`, `[0,
    /// 0.2]`) - the test seam for `reconnectDelayUsesTheScheduleWithJitter` and the paced-backoff
    /// tests above it.
    void setJitterProvider(std::function<double()> provider);

    /// `SessionWebSocket::reconnectDelayMs(attempt)` scaled by `1 + min(jitter, 0.2)` (L4/V15:
    /// "1 s doubling to a 30 s cap plus up to 20% jitter"). Pure, so the schedule is asserted
    /// without a socket - the reused schedule itself is `SessionWebSocket`'s (§1.2); this only
    /// adds the jitter term that schedule does not have.
    static int reconnectDelayMs(int attempt, double jitter);

signals:
    void stateChanged();
    /// V-COUNTDOWN (ADR-0083 decision 7): the whole seconds until this client's own scheduled
    /// reconnect fires, emitted on the owning (network) thread whenever the schedule is armed, once
    /// a second while it is pending, and with -1 when it is cleared (an attempt started, or
    /// `stop()`). The facade caches this through a queued connection and never reads
    /// `m_reconnectTimer` from another thread.
    void retrySecondsChanged(int seconds);
    /// L5's fallback-read trigger (D-04, D-06): `true` on the paused-delay's expiry while not live,
    /// `false` the moment the connection goes live again. Fires at most once per transition -
    /// `pausedAfterTheFallbackDelay` checks this, not just `state()`. It no longer drives the
    /// indicator (R7): see `liveUpdatesLostChanged`.
    void pausedChanged(bool paused);
    /// R7 (ADR-0067 amendment 2026-10-06): the live-updates indicator. `true` when no connection has
    /// received `stream.hello` for L5's 10 s, counted from the close of the last connection that had
    /// one, or from the first open; `false` the moment any connection receives `stream.hello` (or on
    /// `stop()`/revocation). Distinct from `pausedChanged`, which keeps driving the L5 fallback read:
    /// a routine reconnect whose hello arrives in time never raises this.
    void liveUpdatesLostChanged(bool lost);
    /// A `stream.hello` ended a loss that `liveUpdatesLostChanged(true)` had announced. A stop or a
    /// revocation also ends the loss and does not send this.
    void liveUpdatesBack();
    /// `stream.closing {reason: "revoked"}`, or a 401/403 answer to the stream request itself
    /// (§2.3: the same `handleCredentialRefused()` path a REST 401 already takes). Requests no
    /// further stream.
    void revoked();
    /// `stream.hello`. `aliveMs` is `alive_ms` when the hello named it, 0 when it did not (L3:
    /// the dead-stream timeout is enforced only when this is present).
    void hello(int aliveMs);

    /// `stream.hello`'s `server_time` (`openapi.yaml`), parsed as a UTC instant, emitted right
    /// after `hello()` and only when the hello carried a well-formed one. Evidence only
    /// (ADR-0105): the facade buckets its distance from the local clock and nothing else reads it.
    void serverTime(const QDateTime& serverUtc);
    /// `stream.alive` - the hub's own probe (ADR-0067 decision 2), distinct from the transport's
    /// `: ping` comment, which proves only TCP.
    void alive();
    /// `stream.resync` - the hub's LISTEN connection reconnected; every subscription's snapshot
    /// should be treated as dirty.
    void resync();
    /// `stream.closing`. `reason` is `revoked` | `shutdown` | `replaced`.
    void closing(const QString& reason);
    /// `account.state`, parsed by `AccountStateInfo::parse`.
    void accountState(const AccountStateInfo& account);
    /// `session.state`, parsed by the same `SessionInfo::parse` the REST routes use - one parser,
    /// so the two can never disagree.
    void sessionState(const SessionInfo& session);
    /// `session.command` (ADR-0190 AD-2, HUB-03/HUB-04): one customer control, emitted once per
    /// frame the server sends. The facade owns the session guard and the act-once rule.
    void sessionCommand(const SessionCommandInfo& command);

private:
    void processLine(const QByteArray& line);
    void dispatchFrame();

    /// Starts (or restarts, on reconnect) one connection attempt: resets the per-attempt hello
    /// state, moves to `connecting`, opens the reply and arms the paused timer.
    void beginConnection();
    void openStream();
    void scheduleReconnect(int delayMs);
    void setState(const QString& state);
    void markLive();
    /// Stops the R7 loss clock and, when the indicator was showing, hides it.
    void clearLiveUpdatesLost();
    /// V-COUNTDOWN: emits `retrySecondsChanged` with the current whole-second wait and starts or
    /// stops the 1 s tick that keeps it counting down while a retry is armed.
    void publishRetrySeconds();
    double jitterValue() const;

    void handleReadyRead();
    void handleMetaDataChanged();
    void handleFinished();
    void onHello(int aliveMs);
    void onAlive();
    void onClosing(const QString& reason);
    /// `resync`/`account.state`/`session.state` all do the same one thing here: restart the
    /// dead-stream timer when L3 enforces it. Connected to all three signals.
    void onNamedEvent();

    ControlPlaneClient* m_controlPlane = nullptr;
    QNetworkReply* m_reply = nullptr;

    QString m_state = QStringLiteral("idle");
    bool m_running = false;
    /// Set by `stop()` only - distinguishes a deliberate close (never reconnects, never emits
    /// `revoked()`) from every other way a connection ends.
    bool m_stopping = false;
    bool m_live = false;
    bool m_paused = false;
    /// True once the current attempt's `stream.hello` has named `alive_ms` - L3's dead-stream
    /// timeout is enforced only then, and clears at the start of every new attempt.
    bool m_helloNamedAliveMs = false;
    /// R7: true once the current attempt has received any `stream.hello`; clears at the start of every
    /// new attempt. A close of a connection with this set starts the loss clock.
    bool m_connectionHelloed = false;
    /// ADR-0179: true once 2xx metadata has armed this attempt's first-frame deadline, so later
    /// metadata signals (redirects, a second header block) cannot re-arm it.
    bool m_firstFrameArmed = false;
    /// ADR-0179: true once this attempt has dispatched a frame; a frame stops the deadline and no
    /// later metadata signal may arm it again.
    bool m_firstFrameSeen = false;
    /// ADR-0179: elapsed ms at 2xx metadata and at the first body bytes of this attempt, `-1` when
    /// absent; the loss line logs both as durations only.
    int m_headersMs = -1;
    int m_firstByteMs = -1;
    /// R7: the indicator is showing (`liveUpdatesLostChanged(true)` was the last one emitted).
    bool m_updatesLost = false;
    /// The `reason` from the most recent `stream.closing` frame on the current attempt, consumed
    /// (and cleared) by `handleFinished()` once the reply the server closed actually completes.
    QString m_lastCloseReason;
    /// Consecutive failed-to-stay-live attempts; feeds `reconnectDelayMs`'s exponential term and
    /// resets to 0 once a connection has stayed live 60 s (L4).
    int m_attempt = 0;
    /// Started by every `beginConnection()`; only the elapsed milliseconds in the log lines read it.
    QElapsedTimer m_connectionTimer;

    QTimer* m_deadStreamTimer = nullptr;
    QTimer* m_pausedTimer = nullptr;
    /// V-L4: single-shot, `m_helloTimeoutMs`; armed on every attempt, stopped by `stream.hello`.
    /// A connection that never hellos this long is aborted and retried.
    QTimer* m_helloTimer = nullptr;
    /// ADR-0179: single-shot, `m_firstFrameTimeoutMs`; armed once per attempt when 2xx response
    /// metadata arrives, stopped by the first dispatched frame. A headered connection that stays
    /// silent is aborted and retried through the ordinary loss path.
    QTimer* m_firstFrameTimer = nullptr;
    quint64 m_accountFrameSeq = 0;
    /// R7: single-shot, `m_pausedDelayMs` (L5's 10 s - the only duration); see `liveUpdatesLostChanged`.
    QTimer* m_lostTimer = nullptr;
    QTimer* m_reconnectTimer = nullptr;
    /// V-COUNTDOWN: repeating 1 s tick that re-publishes the reconnect wait while one is armed;
    /// runs only while `m_reconnectTimer` is active (the genuine schedule, not a standing poll).
    QTimer* m_retryTickTimer = nullptr;
    /// Single-shot, armed on every `markLive()`: 60 s of continuous liveness resets `m_attempt`
    /// (L4: "back to 1 s after a connection that stayed live 60 s").
    QTimer* m_liveResetTimer = nullptr;

    int m_deadStreamTimeoutMs = 45000;
    int m_pausedDelayMs = 10000;
    int m_reconnectCapMs = 30000;
    int m_helloTimeoutMs = 15000;
    int m_firstFrameTimeoutMs = 2000;
    std::function<double()> m_jitterProvider;

    static const int kLiveResetMs = 60000;

    /// Bytes of the line currently being assembled, across however many `feed()` calls it takes.
    QByteArray m_lineBuffer;
    /// True immediately after a bare `\r` was treated as a line terminator, so a `\n` that
    /// follows it - in this call or the next, since a chunk boundary can fall between them - is
    /// consumed as the second half of one CRLF pair rather than read as an empty line of its own.
    bool m_lastWasCR = false;
    /// The current frame's `event:` value. Cleared after every dispatch.
    QByteArray m_eventType;
    /// The current frame's `data:` lines, joined by `\n` (SSE's own multi-line `data` rule).
    /// Cleared after every dispatch.
    QByteArray m_dataBuffer;
    /// Whether at least one `data:` line has been seen for the frame in progress - a frame with
    /// no `data:` line at all dispatches nothing (SSE's own rule), distinct from a frame whose
    /// `data:` value is the empty string.
    bool m_hasData = false;

    /// T-06.4-46: SeatHub's own bound (mirrors the protocol crate's), not part of the SSE spec
    /// itself - a pending line this long is almost certainly a corrupt stream, not a real frame,
    /// and is dropped rather than let it grow unbounded.
    static const int kMaxLineBytes = 65536;
};
