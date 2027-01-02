#pragma once

// The control-plane HTTP client (D-29: Qt Networking).
//
// Every network call this client makes goes to the control plane at
// `docs/spec/openapi.yaml` `servers[0].url` - the same host the release feed reads
// (ADR-0018). It never calls Sunshine, and it never holds a Sunshine admin credential:
// the seven Sunshine admin routes (`GET /api/pin`, `POST /api/pin`,
// `POST /api/clients/update`, `POST /api/clients/unpair`, `GET /api/clients/list`,
// `POST /api/clients/unpair-all`, `GET /serverinfo`) belong to the Node Agent and are not
// on the control-plane contract at all. `COVERAGE.md` is explicit: "The client (fork)
// itself never calls any of these endpoints directly - all seven are Node Agent-only."
//
// The routes this client does own (`docs/spec/openapi.yaml`, version 1.8.0):
//
//   POST /api/auth/login                       email/phone + password    -> TokenPair
//                                              ({identifier, password, region?}, A-ID)
//   POST /api/auth/logout                      revoke the credential     -> 204
//   GET  /api/me                               who the credential is     -> Account
//   GET  /api/wallet                           the balance in minutes    -> Wallet
//   GET  /api/sessions                         finished sessions, paged  -> CustomerSessionPage
//   GET  /api/wallet/history                   the ledger, paged         -> LedgerPage
//   GET  /api/topup-notices                    the top-up notices, paged -> TopupNoticePage
//   GET  /api/usage                            hours played + balance    -> Usage
//   POST /api/sessions                         Play (D-35)               -> Session
//   GET  /api/sessions/{session_id}            state + billing facts     -> Session
//   GET  /api/sessions/{session_id}/pairing    the session authorization -> SessionAuthorization
//   POST /api/sessions/{session_id}/liveness   10s liveness (D-31, D-34)
//   POST /api/sessions/{session_id}/end        End session (idempotent)
//   GET  /api/content                          the public content slots     -> PublicContent
//                                              (anonymous, no-store: CONT-02, ADR-0160)
//
// Two rules the shape of this class exists to hold:
//
//   * Pitfall 4: an HTTP 200 whose JSON body says `status:false` is a FAILURE. The control
//     plane's `Error` and `AllocationRefused` schemas are both exactly that. Transport
//     success is never operation success, and `ok` is only ever set from the body.
//   * D-35: nothing here hands a token, a header or a JSON payload to QML. Callers get
//     typed structs; the bearer token never leaves this object.
//
// Threading (see `moveToOwnThread`): upstream `Session::exec()` hijacks the calling thread
// to be the SDL main thread and suspends all Qt processing for the whole stream
// (`app/streaming/session.cpp:1965-1966`). A QNetworkAccessManager - and a QTimer, and a
// QWebSocket - on the Qt main thread therefore cannot complete a single request while a
// stream is running, which is precisely the interval liveness exists to cover. This object
// is moved onto a thread with its own running event loop for the duration of a stream; the
// accessors below are safe to call from any thread.

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QMutex>
#include <QObject>
#include <QString>
#include <atomic>
#include <functional>
#include <memory>
#include <QHostInfo>
#include <QNetworkRequest>

struct PairingRequestState;

#include "error_map.h"

class QNetworkAccessManager;
class QNetworkReply;
class QThread;

/// How one End intent is delivered. `Legacy` is the existing `/end` (failure reports and every
/// pre-3.60.2 path); `Protected` is the guarded `/end-before-stream`; `Active` is `/end` with the
/// frozen `active_end_confirmed` marker; `WaitingRelease` is a recovered waiting seat's confirmed
/// End hold on `/end` with `hold: true` (never `/end-before-stream` and never `active_end_confirmed`).
/// Persisted with the intent so a replay cannot change it.
enum class EndDelivery { Legacy, Protected, Active, WaitingRelease };

/// The outcome of one control-plane call. `ok` is authoritative and is derived from the
/// response *body*, never from the HTTP status alone (Pitfall 4).
struct ControlPlaneResult
{
    bool ok = false;
    /// The HTTP status, or 0 when the transport never produced one.
    int statusCode = 0;
    /// E-02/CR-02: the route this answer came from, set by the sender. The one state-aware End
    /// classifier is route-aware; a default (Legacy) is the documented `/end`.
    EndDelivery delivery = EndDelivery::Legacy;
    /// `Error.error` - customer-facing text from the control plane - or a SeatHub sentence
    /// composed locally when there was no usable response.
    QString error;
    /// `Error.reference`, when the control plane named one. Empty for a local failure.
    QString reference;
    /// `AllocationRefused.failure`, e.g. `NO_HOST_AVAILABLE`. Empty when absent.
    QString failure;
    /// `Error.kind`, when the control plane named one - e.g. the `session.pairing_limit` refusal a
    /// reconnect episode's fourth PIN request gets (V10). Empty when absent.
    QString kind;
    /// `Error.refusal_reason` of a 412 `session.no_verified_path` (M002 T011/T012): one of
    /// `no_external_path`, `no_lease`, `host_unknown`, `port_unverified`. Empty when absent.
    QString refusalReason;
    /// 3.60.0/ADR-0203 AD-5/AD-6: on a `PLAY_COOLDOWN` refusal, the whole seconds until Play
    /// reopens. 0 when the answer carried none, which is every other refusal.
    int retryAfterSeconds = 0;
    /// The parsed response object. Empty on failure.
    QJsonObject body;

    /// CR-03 (code review 06.3-REVIEW-fork.md): true when this "result" never touched the wire at
    /// all - `QualityOutbox::drain()`'s caller decided, before or after issuing the real request,
    /// that the account it would have been sent for is no longer the signed-in one. Not a real
    /// transport or server outcome, so it is never mistaken for one: `QualityOutbox::classify()`
    /// checks this field first, ahead of `ok`/`statusCode`.
    bool wasAborted = false;

    /// A result that never reached the network (`wasAborted == true`, everything else at its
    /// default). See the field's own comment.
    static ControlPlaneResult aborted() { ControlPlaneResult r; r.wasAborted = true; return r; }

    SeatHubFailure toFailure() const;
};

/// `SessionEndRequest` (contract 3.5.0, 06.1's ADR, J-22): what a pre-stream failure tells the
/// server about itself, carried on `endSession(sessionId, true, report, callback)`. Every field
/// is optional and independently omitted from the wire body when it is not known - the server
/// parses this leniently and never answers 422 for it (`docs/spec/openapi.yaml`
/// `SessionEndRequest`). `engineError` needs `hasEngineError` because `0` is a real Moonlight
/// code, not "absent" (the same reason `LivenessReport` never used a bare `int`).
struct EndReport
{
    /// `LivenessStage` (e.g. `pairing`, `connecting`). Empty when not known.
    QString stage;
    /// moonlight-common-c's own stage name, free text, no enum (06.1's ADR).
    QString engineStage;
    bool hasEngineError = false;
    int engineError = 0;
    QString failingPorts;
    /// A reference an earlier error surface already gave the client (06.1's ADR, J-22). The
    /// client never mints one; this only carries one it was already given.
    QString errorCode;
    /// ADR-0072 item 1 (plan 09): which attempt step failed - one of the 11 frozen
    /// `attempt_step` tokens (`attempt_vocab.h`), never a class (the class stays in Sentry, D-12).
    /// Empty when unknown, and then the field is absent from the body like every other optional
    /// field here. `POST /api/sessions/{id}/end` carries it for every failed Play (contract 3.8.0).
    QString attemptStep;
    /// ADR-0104 (T062): the `port_test` object (`portTestJson()`) of the stage failure this End
    /// reports, `{"outcome", "failed_mask"?}`. Empty when no port test ran, and then the key is
    /// absent from the body and from the outbox record, like every other optional field here.
    QJsonObject portTest;
    /// UD-04 O01: the end is the customer's own quit (a Cancel, an End session press, or the
    /// in-stream quit shortcut). A deliberate quit is never a reported failure, so a report that
    /// carries this builds no `failed` body whatever else it holds: the server ends the session
    /// `CUSTOMER_ENDED`, with no rig blame. Never sent on the wire itself.
    bool customerQuit = false;
    /// CUST-22 (contract 3.47.3): the answer the end dialog produced, as the one real boolean the
    /// server reads - `true` asks for the paid 5-minute hold, `false` refuses every hold and is
    /// charged nothing. `hasHold` exists for the same reason `hasEngineError` does: `hold = false`
    /// is a real answer, not "absent", and an older pending End must read back as no answer (the
    /// legacy free hold) instead of gaining one. The outbox stores it, and a replay carries it
    /// unchanged; only a deliberate answer ever sets it.
    bool hasHold = false;
    bool hold = false;
    /// ADR-0203 (08-04): the hold length the customer chose in the end dialog - 10, 30 or 60 whole
    /// minutes, or 0 for `no_limit`. -1 means no length was read, and then the body carries only
    /// `hold: true`, which the server answers with its 5-minute charged hold: that is the shape an
    /// older server and an End saved before this field existed keep.
    int holdMinutes = -1;
    /// 08-09 (H11, ADR-0203 AM-3): this Hold answer was given on the question that drew the
    /// active-stream cost line, so the customer was told the stream minimum and the separate
    /// per-minute hold charge before confirming. Additive and optional: false means no disclosure,
    /// which every older Hold, every generic answer and every dismissal keeps. It is a statement
    /// about what was shown, never a price and never permission to overdraw - the server's own floor
    /// and the balance still decide the charge.
    bool holdMinimumDisclosed = false;
    /// Contract 3.65.0 (08-17, B7): this pre-ACTIVE Hold release was confirmed on the boot Cancel
    /// warning shown for this exact boot attempt, so `/end` carries
    /// `boot_cancel_minimum_disclosed: true` beside `hold: true` and the server charges the
    /// disclosed five-minute boot Cancel minimum when the session started on `boot`. Written only
    /// by a matched boot confirmation; a Stop, a queue or failure shape and every older record
    /// leave it false and omit the key.
    bool bootCancelMinimumDisclosed = false;
    /// Contract 3.60.2 (H13/H14): this answer was given while the server's ACTIVE word applied,
    /// so the fresh `/end` carries `active_end_confirmed: true`. It is the immutable delivery mode
    /// of a second answer, persisted with the durable intent and replayed unchanged. It is never
    /// sent on the guarded pre-stream route.
    bool activeTerms = false;
};

/// The one state-aware reading of an End answer (contract 3.60.2). Only `Accepted` retires the
/// intent; `Pending` keeps it and the ending/Play gate.
enum class EndAnswerKind {
    Accepted,
    /// A 2xx whose body is not a matching `200 Session` in ENDING or a terminal state.
    Pending,
    /// A 409 on the guarded route: the session is locked ACTIVE and this intent is refused.
    Conflict,
    /// A canonical `200 Error` (`status:false`) or another answer the server refuses outright.
    Refused,
    /// A 404 that still needs the authenticated session read before the intent can be retired.
    NotFound,
    AuthFailed,
    Retryable,
    Aborted,
};

struct EndAnswer
{
    EndAnswerKind kind = EndAnswerKind::Retryable;
    int statusCode = 0;
    /// The accepted `Session.state` (`ENDING` or terminal), empty otherwise.
    QString state;

    bool accepted() const { return kind == EndAnswerKind::Accepted; }
};

/// `GET /api/sessions/{session_id}/pairing` (`SessionAuthorization`). Short-lived and scoped
/// to one session; never contains Sunshine admin credentials.
struct SessionAuthorization
{
    QString sessionId;
    /// `SessionState` (J-16 / 06.1's ADR item 3): REQUESTED ALLOCATED PREPARING READY when the
    /// server has one to report, empty when absent (an older server, or a schema this field has
    /// not reached). A state in `kWaitingStates` (`pairing_controller.cpp`) means the rig is
    /// still getting ready - a wait, not a failure - even though the HTTP status is 200.
    QString state;
    /// The control-plane-issued pairing PIN (ADR-0034), or empty when the session has not
    /// asked to pair yet. It is handed to the engine's own pairing flow and is never shown
    /// to the customer and never written to disk (STREAM-03, D-30).
    QString pairingPin;
    /// The verified public address to pair against.
    QString hostAddress;
    int httpsPort = 0;
    int controlPort = 0;
    int rtspPort = 0;
    QList<int> tcpPorts;
    QList<int> udpPorts;
    /// `1080p60` | `1080p75` | `1080p120` (ADR-0011, matched by equality), or empty/absent.
    /// Parsed for completeness only - nothing reads this field (A-68, D-06 reversal: the
    /// customer's saved Settings are the only decider of stream quality now).
    QString qualityProfile;
    QString leaseId;
    int leaseSeq = 0;
    /// The CONNECT lease deadline (RFC 3339 UTC). Empty when absent.
    QString connectDeadlineAt;
    /// ADR-0074 W03 (`SessionAuthorization.warm_return`, contract 3.11.0; A-LC, 3.16.0): true for a
    /// NEW session allocated from the caller's own valid free return hold while the rig keeps that
    /// customer's pairing warm, and also for an `ACTIVE` session inside its disconnect grace (a
    /// same-session reconnect). Optional, default false: absent, null, false and every non-boolean
    /// value read as false, so a client that is not told leaves the field out and pairs normally.
    /// Advisory only - the rig's own certificate check is what admits the stream, a PIN is still
    /// issued, and a warm attempt that fails falls back to the PIN handshake (L07).
    bool warmReturn = false;

    bool isReady() const
    {
        return controlPort > 0 && httpsPort > 0 && rtspPort > 0;
    }

    static bool parse(const QJsonObject& body, SessionAuthorization* out);
};

/// `Session` - request, status, liveness and end all return this shape.
struct SessionInfo
{
    QString id;
    /// One of SessionState: REQUESTED ALLOCATED PREPARING READY ACTIVE ENDING COMPLETED
    /// FAILED EXPIRED CANCELLED.
    QString state;
    QString hostId;
    QString qualityProfile;
    int minutesBilled = 0;
    int reconnectCount = 0;
    /// The effective lease horizon (D-33). Advisory for display; the accrued budget binds.
    QString authorizedThrough;
    /// The customer-facing 10-minute connect timeout, computed at READY.
    QString connectDeadlineAt;
    /// One minute before the horizon. Drives the save countdown.
    QString saveDeadlineAt;
    QString billingStartedAt;
    /// CUST-21/T4: `started_at`, stamped when the session is assigned. The single-OS attach keeps
    /// the session PREPARING and sets it (`lifecycle.py:815-829`), so a non-empty value means "has
    /// a rig" - the wait is over even though no `queue_place` arrives. Empty while hostless.
    QString startedAt;
    QString endReason;
    /// The reconnect grace's end while the session is held after a disconnect (06.1's ADR item
    /// 9). Empty when the session is not in its grace.
    QString graceDeadlineAt;
    /// Who a failing ending is attributed to - `rig` | `connection` | `us` (`FailureBlame`,
    /// 06.1's ADR item 4). Empty on a non-failing end, or on an older server that named none.
    QString endBlame;
    /// The SH- reference minted for a blame-carrying ending (ADR-0008). Empty when there is no
    /// blame. The client never generates one of these - it only ever carries what the server sent.
    QString endReference;
    /// CUST-21/ADR-0171: the customer's own one-based place in line while the session is a present
    /// hostless wait (`docs/spec/openapi.yaml`, contract 3.47.4: integer, minimum 1, read-only,
    /// null outside a live wait). 0 means "no place": absent, null, malformed and nonpositive all
    /// read the same way, and 0 is never shown. The server computes it on read; the client never
    /// caches or orders it.
    int queuePlace = 0;
    /// 3.53.0/ADR-0187: the customer hold this session was resumed from, or empty for a Play. A
    /// non-empty value is what makes Connecting offer Keep hold / End hold instead of Cancel.
    QString returnHoldId;
    /// 3.59.0/ADR-0203 AD-8: how this Play reached its PC - `fast` (already on), `boot` (the Play
    /// woke it) or `queue` (in line). Empty on a historical row or a session no Play started, and on
    /// any value the closed `StartPath` enum does not carry. Connecting decides which controls exist
    /// from this alone.
    QString startPath;
    /// 3.68.0/ADR-0212 item 2: the server's own per-Play Cancel-minimum fact. `hasCancelMinimumApplies`
    /// is true only when `cancel_minimum_applies` is a JSON boolean; absent, null and any
    /// non-boolean leave it false so the facade falls back to a `boot` start.
    bool hasCancelMinimumApplies = false;
    bool cancelMinimumApplies = false;
    /// 06-07: a failed return to a kept PC whose time was not given back, because the limit of
    /// returns without proof was reached. Only a JSON `true` counts.
    bool returnOverLimit = false;
    /// The server saw the player's internet use two connections (`two_connections`, optional).
    /// Only a JSON `true` counts.
    bool twoConnections = false;
    /// 3.59.0/ADR-0203 AD-8: the seat this session keeps, when the customer held it. `minutes` is one
    /// of 10/30/60, or 0 under `noLimit`; `billingFrom` is the press for a boot start and empty for a
    /// queue start, which bills from READY. `hasSeatHold` false means no hold (absent, null or a
    /// malformed object).
    bool hasSeatHold = false;
    int seatHoldMinutes = 0;
    bool seatHoldNoLimit = false;
    QString seatHoldBillingFrom;

    /// True for COMPLETED, FAILED, EXPIRED, CANCELLED - the four terminal SessionStates
    /// (`docs/spec/state-machines.md`). Teardown waits for one of these (STREAM-10: the
    /// session is only marked over after the host side has verified removal).
    bool isTerminal() const;

    static bool parse(const QJsonObject& body, SessionInfo* out);
};
// Crosses threads as a signal argument (the pairing poll and the teardown read both run on the
// network thread and hand the session to the facade), so it has to be a registered metatype.
Q_DECLARE_METATYPE(SessionInfo)

/// `TokenPair` - the bearer credential sign-in returns. ADR-0050 made sessions permanent, so the
/// control plane sends one non-expiring `access_token` and nothing else; the refresh and expiry
/// members below stay optional only so a body from an older server still parses.
struct AuthTokenPair
{
    QString accessToken;
    QString refreshToken;
    QString accessExpiresAt;
    QString refreshExpiresAt;

    static bool parse(const QJsonObject& body, AuthTokenPair* out);
};

/// `GET /api/me` (`Account`) - who the stored credential belongs to. Read at launch to confirm
/// the credential is still valid and to fill the signed-in identity. Only `id` is required; every
/// other member is carried when present and empty when not (an account may have no username, no
/// email or no phone).
struct AccountInfo
{
    QString id;
    QString displayName;
    QString username;
    QString email;
    QString phoneE164;
    bool emailVerified = false;
    /// `access_status` (`pending` for a waiting account), empty when the server sent none.
    QString accessStatus;

    static bool parse(const QJsonObject& body, AccountInfo* out);
};

/// `GET /api/wallet` (`Wallet`) - the customer's balance. The number is the server's; the client
/// formats it (`duration_text.h`) and does no arithmetic on it (`docs/spec/client.md` §Wallet
/// authority).
struct WalletInfo
{
    /// Whole minutes, signed: negative after a valid delayed debit exceeded the balance (ADR-0075).
    qint64 balanceMinutes = 0;
    QString updatedAt;

    static bool parse(const QJsonObject& body, WalletInfo* out);
};

// --- the profile's three lists and its usage totals (Phase 5 plan 09, contract 1.8.0) -------------
//
// Each list page is a small array plus the server's own opaque cursor. The cursor is carried
// unchanged and sent back unchanged: the client never builds one, reads one or does arithmetic on one
// (T-05-38). Every parse is tolerant in the way `AccountInfo::parse` is - members the client does not
// draw are ignored - but a row that has no `id`, or a page that has no array at all, is a contract
// violation and fails the whole page, so a row is never silently dropped from a history.
//
// None of these structs has a rig member of any kind. The contract's `CustomerSessionRow` carries
// none (CUST-01), and this client would not read one if it did.

/// One row of `GET /api/sessions` (`CustomerSessionRow`): a finished session as the customer sees it.
struct CustomerSessionRow
{
    QString id;
    QString state;
    /// The server's own billed-minutes count for the session.
    int minutesBilled = 0;
    /// RFC 3339 UTC; the position the list is ordered by.
    QString requestedAt;
    /// `EndReason`, or empty when the server gave none.
    QString endReason;

    static bool parse(const QJsonObject& body, CustomerSessionRow* out);
};

/// `CustomerSessionPage`.
struct CustomerSessionPage
{
    QList<CustomerSessionRow> rows;
    /// Empty on the last page (`next_cursor` is null there).
    QString nextCursor;

    static bool parse(const QJsonObject& body, CustomerSessionPage* out);
};

/// One row of `GET /api/wallet/history` (`LedgerEntry`).
struct LedgerRow
{
    QString id;
    /// `LedgerKind`: topup_credit, first_bonus, session_debit, refund, adjustment, shortfall and,
    /// from contract 3.16.0 (A-LC), held_return (one positive entry per held rental that ended).
    QString kind;
    /// Positive for a credit, negative for a debit; the server's own signed number.
    qint64 amountMinutes = 0;
    QString createdAt;

    static bool parse(const QJsonObject& body, LedgerRow* out);
};

/// `LedgerPage`.
struct LedgerPage
{
    QList<LedgerRow> rows;
    QString nextCursor;

    static bool parse(const QJsonObject& body, LedgerPage* out);
};

/// One row of `GET /api/topup-notices` (`TopupNotice`): a statement that a transfer was sent.
struct TopupNoticeRow
{
    QString id;
    QString sentAt;
    /// Empty while the notice is open (waiting).
    QString creditedAt;
    /// The whole minutes the operator's credit added, or -1 while the notice is open.
    qint64 creditedMinutes = -1;
    /// The stored pack (`standard`, ...), empty when the server names none.
    QString package;

    static bool parse(const QJsonObject& body, TopupNoticeRow* out);
};

/// `TopupNoticePage`.
struct TopupNoticePage
{
    QList<TopupNoticeRow> rows;
    QString nextCursor;

    static bool parse(const QJsonObject& body, TopupNoticePage* out);
};

/// `GET /api/usage` (`Usage`): the two totals the profile shows. Both are the server's numbers; the
/// client formats them and adds nothing to them.
struct UsageInfo
{
    /// The sum of the customer's session-debit ledger minutes (OD-09: a refund is not played).
    qint64 minutesPlayed = 0;
    /// Signed, like `WalletInfo::balanceMinutes` (ADR-0075).
    qint64 balanceMinutes = 0;

    static bool parse(const QJsonObject& body, UsageInfo* out);
};

/// One authored bilingual public string, the content contract's `LocalizedText` (`{en, ar}`,
/// both required). `present` is false only while the slot key is absent, which means nothing is
/// configured - never a cue to invent fallback text. A present pair may hold two empty strings:
/// that is deliberate authored content and is carried exactly as empty.
struct PublicTextPair
{
    bool present = false;
    QString en;
    QString ar;
};

/// `slots["client.support_hours"]` (CONT-02, contract 3.46.0): the server's own availability
/// answer. `nextChangeAt` is the instant exactly as the server sent it, offset included
/// (`2026-11-30T01:00:00+03:00`, Asia/Amman), so the screen shows the supplied local time and
/// never converts it to this PC's clock.
struct PublicSupportHours
{
    bool present = false;
    bool isOpen = false;
    QString nextChangeAt;
    /// Present only while the operator has authored hours copy for this surface.
    PublicTextPair copy;
    /// Present only while a holiday override applies. It is rendered, never interpreted: the
    /// scheduling rule behind it stays server-side.
    PublicTextPair holidayOverride;
};

/// `GET /api/content` (CONT-02, ADR-0160), cut down to the three slots a customer surface reads.
/// `faq`, `site.*` and every other slot stay out of this type on purpose: what is not parsed
/// cannot be drawn as fact.
struct PublicContent
{
    PublicTextPair greeting;          // slots["client.greeting"]
    PublicTextPair notice;            // slots["client.notice"]
    PublicSupportHours supportHours;  // slots["client.support_hours"], always present

    /// False when `slots` or `client.support_hours` is missing or breaks the frozen shape. An
    /// absent greeting or notice is not a failure: it means nothing is configured.
    static bool parse(const QJsonObject& body, PublicContent* out);
};

class ControlPlaneClient : public QObject
{
    Q_OBJECT

public:
    explicit ControlPlaneClient(QObject* parent = nullptr);
    ~ControlPlaneClient() override;

    /// The control plane's public API host: `docs/spec/openapi.yaml` `servers[0].url`,
    /// frozen by ADR-0015 and moved to this host by ADR-0018. Same value the release feed
    /// uses, so there is one place that names the control plane.
    static QString defaultBaseUrl();

    /// `docs/spec/openapi.yaml` `servers[1].url`, for a local control plane.
    static QString localBaseUrl();

    /// The ADR-0008 reference-code shape every control-plane reference must match:
    /// `^SH-[0-9A-HJ-KM-NP-TV-Z]{6}$`.
    static bool isReferenceCode(const QString& reference);

    /// E-01 / Slice 3: the server's canonical `Error` envelope (status:false, matching numeric
    /// status_code, nonempty error, valid reference). The owned-read reconciliation uses it so a
    /// bare/proxy 404 is never proof; reference shape alone is never authority.
    static bool isCanonicalError(const ControlPlaneResult& result);

    /// A fresh `Idempotency-Key`: a uuid without braces. `requestSession()` mints one per call when
    /// the caller names none; the facade mints one per Play press and reuses it for every repeat of
    /// that press (A-LC `PREVIOUS_SESSION_ENDING`, ADR-0062 decision 11).
    static QString newIdempotencyKey();

    /// Percent-encodes one path segment (a session id) so it cannot add structure to the route it
    /// is interpolated into.
    static QString encodedPathSegment(const QString& segment);

    /// `path` with the page size and, when there is one, the server's cursor as its query. The cursor
    /// is opaque: it is percent-encoded so nothing in it can add structure to the query, and is
    /// otherwise passed through exactly as the server gave it.
    static QString listPath(const QString& path, int limit, const QString& cursor);

    // --- response classification (Pitfall 4). Static so the rule is testable without a server.

    /// Classifies one response. THE rule this class exists to hold: an HTTP 200 body whose
    /// `status` field is `false` is a FAILURE, not a success - and, since HR-02, so is any 2xx
    /// that carries no evidence of success (a non-JSON body, or a `status` that is not `true`).
    static ControlPlaneResult classify(int httpStatus, const QByteArray& body);

    // --- request builders. Static for the same reason: the documented payload shape is
    // --- asserted without a socket.

    /// `LoginRequest` (A-ID, contract 3.15.0): `{identifier, password}` plus `region` when one is
    /// named. The identifier is exactly what the customer typed, an email or a phone number in any
    /// of the ways it can be typed; this client never builds E.164 or a doubled dial code. The
    /// control plane decides whether it is phone-shaped and, if so, canonicalises it with
    /// `region` (an ISO 3166-1 alpha-2 code; the server's own default is `JO`). An empty `region`
    /// leaves the field out.
    static QByteArray buildLogin(const QString& identifier, const QString& password,
                                 const QString& region = QString());
    /// `SessionCreateRequest` (contract 3.3.0, ADR-0064/A-68): always `{}` - the request carries
    /// no quality field at all, since the customer's saved Settings are the only decider of
    /// stream quality (D-06 reversal).
    static QByteArray buildSessionCreate();
    /// `SessionCreateRequest` with the optional X02 identity (ADR-0074, contract 3.11.0):
    /// `{"client_cert_sha256": "<64 lowercase hex>"}` when `clientCertSha256` has exactly that
    /// shape, `{}` otherwise - a value that does not match the contract's pattern is never sent
    /// (the server would ignore it anyway). Still no quality field.
    static QByteArray buildSessionCreate(const QString& clientCertSha256);
    /// True when `value` is the 64 lowercase hexadecimal characters X02's pattern requires.
    static bool isClientCertSha256(const QString& value);
    /// `StreamTimeReport` (ADR-0074 W04, contract 3.11.0): `{segment_no, delivered_ms, closed}`.
    /// `deliveredMs` is clamped to `[0, INT32_MAX]` (the contract's `integer`, `minimum: 0`), and
    /// `segmentNo` below 1 is raised to 1 (`minimum: 1`).
    static QByteArray buildStreamTimeReport(int segmentNo, qint64 deliveredMs, bool closed);
    /// `SessionEndRequest` (contract 3.3.0, D-05/D-23): `{"failed": true}` when `failed`, an empty
    /// body otherwise - the same "assert the shape without a socket" rule as the builders above.
    /// Kept for the callers this exact shape still has (tests exercising the builder directly);
    /// forwards an empty `EndReport` to the overload below.
    static QByteArray buildEndRequest(bool failed);
    /// Contract 3.5.0 (06.1's ADR, J-22): the full end body - `failed` plus whichever of
    /// `report`'s fields are set, under the contract's snake_case keys. `false` still posts no
    /// body at all, regardless of what `report` carries: only a failed end has anything to say
    /// about why.
    static QByteArray buildEndRequest(bool failed, const EndReport& report);
    /// The liveness body is optional and additive (ADR-0041, D-34). An empty `state` and an
    /// empty `error_code` produce the pre-1.6.0 empty body, which is still a valid report.
    static QByteArray buildLiveness(const QString& state, const QString& errorCode);
    static bool isValidLivenessState(const QString& state);
    static bool isValidErrorCode(const QString& errorCode);

    // --- configuration

    void setBaseUrl(const QString& baseUrl);
    QString baseUrl() const { return m_baseUrl; }

    /// The bearer access token. Held here and attached as an `Authorization` header on every
    /// request; it is never handed out (D-35). Guarded by `m_credentialMutex` (WR-01): written
    /// from whichever thread signs in or signs out, read at `send()`'s call time from whichever
    /// thread calls a public method - the same mutex `setTraceId`/`clearTraceId` use.
    void setAccessToken(const QString& token);
    bool hasAccessToken() const;

    /// D-27: the W3C trace id this client stamps as `traceparent` on every request until
    /// `clearTraceId()`. Must be 32 lowercase hex characters and not all zeros (W3C); a malformed
    /// value clears the id instead of being silently ignored (WR-01: an invalid mint must not
    /// leave the previous Play's id in place). Guarded by `m_credentialMutex`, the same as
    /// `setAccessToken` (WR-01: both are written from one thread and read from another with no
    /// synchronisation before this fix - a data race on a non-atomic `QString`, and `clear()`
    /// could free the buffer a concurrent read was using).
    void setTraceId(const QString& traceId);
    /// Stops sending `traceparent`.
    void clearTraceId();
    /// The id currently set, or empty. Read under the same lock, so a caller that wants to clear
    /// it conditionally (`clearTraceIdIfEquals`) can capture "the id I minted for this Play"
    /// without racing a concurrent `setTraceId`.
    QString traceId() const;
    /// WR-01: clears the id only if it still equals `expected` - a no-op for an empty `expected`
    /// (never means "clear whatever is there"). Exists for a caller whose own clear has to be
    /// marshalled onto this object's thread to run after an already-queued send that must still
    /// carry the id (`SeatHubClient::handlePairingFailed()`'s own comment has the whole story): a
    /// PLAIN queued clear, with no comparison, would otherwise wipe a *different*, newer Play's id
    /// if the customer retried before the queued clear ran.
    void clearTraceIdIfEquals(const QString& expected);

    /// Replaces the access manager. Exists so a test can drive every response path without a
    /// server; production never calls it.
    void setNetworkAccessManager(QNetworkAccessManager* manager);

    QNetworkAccessManager* networkAccessManager() const { return m_network; }

    /// Test seam (T089 AC1): how many times a transport failure has dropped the pooled
    /// connections (`clearConnectionCache`, V-REQ). `clearConnectionCache` is a non-virtual slot,
    /// so a fake `QNetworkAccessManager` cannot observe it; this counter is the observable proof
    /// that the pool drop ran. Production never reads it.
    int connectionCacheClears() const { return m_connectionCacheClears.load(); }

    /// Replaces the stream's own access manager (see `m_streamNetwork`'s comment). The same test
    /// seam `setNetworkAccessManager` is for the REST manager; production never calls it.
    void setStreamNetworkAccessManager(QNetworkAccessManager* manager);

    // --- threading (see the header comment)

    /// Moves this object - and therefore its QNetworkAccessManager - onto a thread with its
    /// own running event loop, so requests complete while upstream's SDL loop has suspended
    /// Qt processing (`session.cpp:1965-1966`). Idempotent. The thread is owned and stopped
    /// by this object.
    void moveToOwnThread();
    /// True once `moveToOwnThread()` has run. `false` means requests only complete while the
    /// owning thread's event loop is running - which, during a stream, it is not.
    bool onOwnThread() const { return m_thread != nullptr; }

    /// Stop the thread `moveToOwnThread()` created, join it, and destroy this object **on that
    /// thread**. Callers must therefore check `onOwnThread()` first:
    ///
    ///   * `onOwnThread()` true  -> `stopOwnedThread()` destroys the object; the caller must not
    ///     touch it again, and must not delete it (that would be the double free this method's
    ///     shape exists to prevent).
    ///   * `onOwnThread()` false -> nothing happened and nothing was destroyed; the object still
    ///     lives on the calling thread and the caller still owns it.
    ///
    /// Why it has to be this way: once moved, `this` and its `QNetworkAccessManager` live on the
    /// worker thread, and Qt refuses both a cross-thread `delete` and a cross-thread
    /// `moveToThread()` (each is a warning, not an error - the object is simply left behind).
    /// The one deletion that is both thread-correct and observable is the deferred delete
    /// `moveToOwnThread()` arms on `QThread::finished`: Qt flushes that thread's deferred-delete
    /// queue as the thread unwinds, i.e. *inside* `wait()` below, on the thread that owns the
    /// object. So the join is also the destruction, and no line after it may read `this`.
    ///
    /// Idempotent in the only sense that is meaningful: a second call on a destroyed object is
    /// not a call anyone can make.
    void stopOwnedThread();

    // --- calls. Each reports exactly once, on the caller's thread.
    //
    // A `ControlPlaneResult` is always delivered, including for transport failures, so a
    // caller never has to distinguish "no answer" from "no callback".

    using Callback = std::function<void(const ControlPlaneResult&)>;

    /// `POST /api/auth/login`. Unauthenticated: no credential is attached. Returns `TokenPair`.
    /// The one sign-in call: a phone and an email both come through it (A-ID), and there is no
    /// code step. `region` is the picked country's ISO code (empty: not sent).
    void login(const QString& identifier, const QString& password, Callback callback);
    void login(const QString& identifier, const QString& password, const QString& region,
               Callback callback);

    /// `POST /api/auth/logout`. Authenticated, empty body; the server revokes the presented
    /// credential and answers 204, which is success (it has no body to classify).
    void logout(Callback callback);

    /// `GET /api/me`. Authenticated. `Account`.
    void fetchMe(Callback callback);

    /// `GET /api/me/contact`. Authenticated. `whatsapp_url`: where a waiting account reaches
    /// RentaPC.
    void fetchContact(Callback callback);

    /// `GET /api/me/telemetry` (06.3.1 D-01, contract 3.2.0). Authenticated. `TelemetryConfig`:
    /// the Sentry DSN this account's SeatHub should use, or null when telemetry is off. A 401
    /// answers like any other authenticated call - `SeatHubTelemetry::applyHandout` is never
    /// reached, so the caller's cached DSN stays exactly as it was (D-18 SV-C3).
    void fetchTelemetry(Callback callback);

    /// `GET /api/wallet`. Authenticated. `Wallet`.
    void fetchWallet(Callback callback);

    /// The profile's reads (contract 1.8.0, `ADR-0055`). Each is authenticated, takes the page size and
    /// the server's cursor of the page wanted (empty for the first) and answers the page shape named
    /// beside it; `fetchUsage` takes neither.
    ///
    /// `GET /api/sessions` - `CustomerSessionPage`, the customer's own finished sessions.
    void fetchSessionList(const QString& cursor, int limit, Callback callback);
    /// `GET /api/wallet/history` - `LedgerPage`.
    void fetchWalletHistory(const QString& cursor, int limit, Callback callback);
    /// `GET /api/topup-notices` - `TopupNoticePage`.
    void fetchTopupNotices(const QString& cursor, int limit, Callback callback);
    /// `GET /api/usage` - `Usage`.
    void fetchUsage(Callback callback);

    void requestSession(Callback callback);
    /// `POST /api/sessions` carrying the X02 identity (`buildSessionCreate(clientCertSha256)`).
    /// Same fresh `Idempotency-Key` per call as the overload above.
    void requestSession(const QString& clientCertSha256, Callback callback);
    /// `POST /api/sessions` with an `Idempotency-Key` the caller names (A-LC): the repeat of a Play
    /// that answered the retryable `PREVIOUS_SESSION_ENDING` sends the SAME key, so the server
    /// sees one Play however many times it is asked. An empty key mints a fresh one.
    void requestSession(const QString& clientCertSha256, const QString& idempotencyKey,
                        Callback callback);
    void fetchSession(const QString& sessionId, Callback callback);
    using PairingCancellation = std::function<void()>;
    using PairingResolver = std::function<PairingCancellation(
        const QString&, QObject*, std::function<void(const QHostInfo&)>)>;
    /// Test seam for asynchronous DNS only; install before starting requests. Empty restores Qt.
    void setPairingResolver(PairingResolver resolver) { m_pairingResolver = std::move(resolver); }
    /// Cancelling fences DNS before a late send and aborts an in-flight request on its owner.
    PairingCancellation fetchSessionAuthorization(const QString& sessionId, Callback callback);

    /// `GET /api/stream` (3.5.0, ADR-0062/ADR-0067): opens the account's push channel on
    /// `m_streamNetwork`, its own manager (never `m_network`, D-35/T-06.4-45 - a long-lived
    /// stream sharing a connection with ordinary short REST calls would entangle their scheduling
    /// and timeout behaviour, `06.4-RESEARCH-FORK.md` "Alternatives Considered"). The bearer is
    /// attached here, under the same lock every other call reads it under, and never crosses into
    /// the returned reply's caller (`SseClient`) as anything but a `QNetworkReply*`. No
    /// `QNetworkRequest::setTransferTimeout` - that only detects a dead TCP connection (Mode A)
    /// and resets on the server's own `: ping` keep-alive exactly like a live one does; the
    /// dead-stream bound is `SseClient`'s own application-level L3 timer instead. Callers must be
    /// on this object's owning thread - unlike `send()`, this is not marshalled, since
    /// `SseClient` already lives on the same network thread this class does.
    QNetworkReply* openAccountStream();

    /// `GET /api/account-state` (3.6.0, ADR-0067): the same `AccountStateEvent` body
    /// `GET /api/stream`'s `account.state` frame carries, for the fallback read while the live
    /// stream is not live (D-06, `docs/spec/timing.md` L5). `fallback` true sends
    /// `X-Stream-Fallback: seathub`; false sends no marker (an ordinary one-shot read, e.g. at
    /// launch).
    void fetchAccountState(bool fallback, Callback callback);

    /// The 10-second liveness report (D-31) carrying `state` and/or `error_code` (D-34,
    /// ADR-0041). Both are optional; both empty is the pre-1.6.0 deadline extension. Kept for the
    /// callers this exact shape still has (tests exercising the class directly); production
    /// callers use the `QJsonObject` overload below.
    void postLiveness(const QString& sessionId, const QString& state,
                      const QString& errorCode, Callback callback);

    /// Contract 3.1.0 (D-11): the full liveness body, built by the caller (`LivenessTimer::buildPayload`)
    /// and posted verbatim - `stage`, `state`, `error_code`, `engine_stage`, `engine_error`,
    /// `failing_ports`, each present only when the caller set it. An empty object is the same
    /// pre-1.6.0 deadline extension the string overload sends for two empty strings.
    void postLiveness(const QString& sessionId, const QJsonObject& payload, Callback callback);

    /// `POST /api/sessions/{session_id}/end`. Idempotent server-side: ending an
    /// already-ending or terminal session returns it unchanged.
    ///
    /// `failed` is D-05/D-23/contract 3.3.0: `true` posts `{"failed": true}`, which the server
    /// records as `CONNECT_FAILED` on a pre-ACTIVE session (and ignores on an ACTIVE one);
    /// `false` posts no body, the ordinary customer-initiated end. Every caller must say which -
    /// there is no default, so a call site can never silently mean "not a failure" by omission.
    /// Forwards an empty `EndReport` to the overload below.
    void endSession(const QString& sessionId, bool failed, Callback callback);
    /// Contract 3.5.0 (06.1's ADR, J-22): `endSession` with a report of what a pre-stream failure
    /// knows about itself (`report`, ignored when `failed` is `false`). One report per `/end`.
    void endSession(const QString& sessionId, bool failed, const EndReport& report,
                    Callback callback);

    /// Contract 3.60.2: the same End delivered with a frozen mode. `Protected` posts to
    /// `/api/sessions/{id}/end-before-stream` with the same lenient body but never the hold
    /// disclosure bit or the active marker; `Active` posts to `/end` with
    /// `active_end_confirmed: true`; `Legacy` is `endSession`. Callers replay the mode saved with
    /// the intent, never recompute it from local state.
    void endSessionWithDelivery(const QString& sessionId, bool failed, const EndReport& report,
                                EndDelivery delivery, Callback callback);
    /// The guarded route alone (`Protected`). Public for tests; the facade uses the mode overload.
    void endBeforeStream(const QString& sessionId, bool failed, const EndReport& report,
                         Callback callback);
    /// The guarded body: exactly `buildEndRequest`, minus the legacy hold disclosure and boot
    /// Cancel disclosure bits (and the active marker, which that builder never writes).
    static QByteArray buildProtectedEndRequest(bool failed, const EndReport& report);
    /// The `/end` body plus `active_end_confirmed: true` on a fresh active answer.
    static QByteArray buildActiveEndRequest(bool failed, const EndReport& report);
    /// The one state-aware reading of an End reply, judged by the `delivery` the sender stamped on
    /// the result. Matches the Session id, and accepts only the operation's success status (guarded
    /// 200; `/end` 202 plus the recorded deployed 200) in ENDING or a terminal state; a matching
    /// pre-ACTIVE/ACTIVE 200, a wrong id, a malformed body or any other 2xx is `Pending`. Only a
    /// guarded 409 carrying the canonical `Error` envelope is `Conflict`; any other 409 is
    /// `Refused`. 404 is `NotFound` (the caller reconciles with the authenticated read), 401/403 are
    /// `AuthFailed`, transport/other are `Retryable`.
    static EndAnswer classifyEndAnswer(const QString& sessionId,
                                       const ControlPlaneResult& result);

    /// 3.53.0 / ADR-0187 AD-1: the strict pre-stream Cancel. `Confirmed` means the server answered
    /// 2xx, or a 404 was followed by an authoritative read proving the session terminal with
    /// `CUSTOMER_ENDED`; `CancelLostToActive` is a 409 carrying the server's canonical `Error`
    /// (status:false, matching numeric status_code, nonempty error, valid reference) - the session
    /// became ACTIVE first, so only the one End dialog may decide; anything else, including a
    /// bare/malformed 409, is `Unconfirmed` and the strict journal keeps the record. Never `/end`.
    enum class CancelOutcome { Confirmed, Unconfirmed, CancelLostToActive };
    using CancelCallback = std::function<void(CancelOutcome)>;
    /// `POST /api/sessions/{session_id}/cancel`. Contract 3.65.0 (08-17, B7): the body is empty for
    /// every ordinary Cancel; only an explicit `bootCancelMinimumDisclosed` (a strict Cancel
    /// confirmed after the boot Cancel warning was shown for this exact boot attempt) posts
    /// `{"boot_cancel_minimum_disclosed":true}` so the server charges the disclosed five-minute
    /// boot minimum when the request moved a `start_path` boot session.
    void cancelSession(const QString& sessionId, CancelCallback callback,
                       bool bootCancelMinimumDisclosed = false);

    /// 3.53.0 / ADR-0187 AD-2: the customer hold controls. `Ended` is 204; `NotFound` is 404;
    /// `Busy` is any 409 `hold_busy` and carries the server's sentence and reference; anything else
    /// is `Failed` and changes nothing locally.
    enum class EndHoldOutcome { Ended, NotFound, Busy, Failed };
    using EndHoldCallback = std::function<void(EndHoldOutcome, const QString& error,
                                               const QString& reference)>;
    /// `POST /api/holds/{hold_id}/end`, authenticated. Never posts a session `/end`. Contract
    /// 3.67.0: `cancelMinimumDisclosed` true (the customer confirmed the End hold popup carrying
    /// the 5-minute minimum, ADR-0211 item 4b) posts `{"cancel_minimum_disclosed":true}`; false
    /// keeps the ordinary bodyless request.
    void endHold(const QString& holdId, EndHoldCallback callback,
                 bool cancelMinimumDisclosed = false);

    /// 3.59.0 / ADR-0203 AD-8: keep this Play's seat. `POST /api/sessions/{session_id}/seat-hold`
    /// with the closed `SeatHoldRequest`: `{"minutes": 10|30|60}`, or `{"minutes": "no_limit"}`.
    /// The answer is the session read (idempotent - an already-held seat answers unchanged), a 404
    /// for a session that is not this customer's or for a server older than the route, and a 409
    /// `seat_hold_not_offered` for a fast start or a session already past READY. The whole
    /// `ControlPlaneResult` is handed back so the caller renders the server's own sentence and
    /// reference and never composes one of its own.
    using SeatHoldCallback = std::function<void(const ControlPlaneResult&)>;
    void seatHold(const QString& sessionId, int minutes, SeatHoldCallback callback);
    /// The request body only: the one closed field the contract accepts. `minutes` of 0 is
    /// `no_limit`; any other value outside 10/30/60 is not a length the customer can choose and is
    /// sent as-is never - the caller validates first (the popup offers only the four).
    static QByteArray buildSeatHoldRequest(int minutes);

    /// The Resume answer set (ADR-0187 AD-2): 201 starts a session on the held PC; 402 is the
    /// one-minute balance refusal; 404/409 `hold_expired`; 409 `hold_busy`; 409
    /// `user_has_nonterminal_session`/`previous_session_ending` keep the Play meanings; 409
    /// `idempotency_key_conflict` is its own refusal; 422 is a malformed key. A refusal never
    /// falls back to Play or `/end`. `statusCode` is 0 only for a transport failure, which the
    /// caller may retry with the same `Idempotency-Key` because the request may not have arrived.
    enum class ResumeOutcome {
        Resumed,
        RefusedBalance,
        HoldExpired,
        HoldBusy,
        UserHasSession,
        PreviousEnding,
        KeyConflict,
        InvalidKey,
        Failed,
        /// 04-30 T8 (row 6): a 409 whose `failure` is none of the known values, or missing, is a
        /// refusal that shows the server's own sentence - never a wait (see ADR-0187 amendment).
        Refused,
    };
    using ResumeCallback = std::function<void(ResumeOutcome, const QString& sessionId,
                                              const QString& error, const QString& reference,
                                              int statusCode,
                                              const ControlPlaneResult& result)>;
    /// `POST /api/holds/{hold_id}/resume` with `key` as `Idempotency-Key` and the X02 identity in the
    /// body: `buildSessionCreate(clientCertSha256)` names the fingerprint of the client certificate
    /// this app pairs with, the same value Play sends, so the session a Resume starts carries it and
    /// the next hold's ack can name this app the warm renter (ADR-0187 amendment, 04-30). An empty or
    /// malformed value is the pre-3.11.0 `{}`, which a server before 3.57.0 ignores.
    void resumeHold(const QString& holdId, const QString& clientCertSha256, const QString& key,
                    ResumeCallback callback);

    /// `POST /api/sessions/{session_id}/quality` (3.1.0, D-17, Plan 15): the parsed end-of-stream
    /// video-stats block (`stream_stats.h`'s `toQualityReport()`), posted once per session. The
    /// server's own first-report-wins rule (`docs/spec/openapi.yaml`'s `SessionQuality`
    /// description) makes a second POST for the same session harmless, so this client never needs
    /// to suppress a retry itself; a failed POST is logged by the caller and not retried here -
    /// Plan 30 adds the outbox that keeps it.
    void postSessionQuality(const QString& sessionId, const QJsonObject& report, Callback callback);

    /// `POST /api/sessions/{session_id}/evidence` (ADR-0105): one `EvidenceCapsule` per call.
    /// `body` is the compact JSON the evidence journal built (`EvidenceJournal::deliverable`); this
    /// client sends it as given. Authenticated with the customer token. The caller applies the
    /// answer with `EvidenceJournal::applyAnswer`, which owns the keep and drop policy, so nothing
    /// here retries.
    void postEvidence(const QString& sessionId, const QByteArray& body, Callback callback);

    /// SC24 / ADR-0117: ONE unauthenticated `GET /health`, bounded by a 5 s transfer timeout, no
    /// retry. The drop check (`drop_check.h`) is its only caller; `callback` gets the control
    /// plane's answer or a transport failure (statusCode 0), once.
    void checkHealth(Callback callback);

    /// CUST-26 / CONT-02 (contract 3.46.0, ADR-0160): ONE anonymous `GET /api/content`. No
    /// credential is attached and nothing is stored, so every Home entry reads the current
    /// authored text (the route answers `Cache-Control: no-store`). `callback` gets the typed
    /// answer once; a refused or unreachable read is a failure the caller may show quietly,
    /// never a reason to block Play.
    void fetchPublicContent(Callback callback);

    /// `POST /api/sessions/{session_id}/stream-time` (ADR-0074 W04, contract 3.11.0): one stream
    /// segment of the caller's own session per call, authenticated with the customer token and
    /// bound to `sessionId` by the server's ownership check (another customer's session answers
    /// 404). The key is the session and `segmentNo`; the server stores the larger of the stored
    /// and the reported `deliveredMs` and never adds, so a resend or a replay after a restart adds
    /// nothing. `closed` is false for a checkpoint of an open segment.
    void postStreamTime(const QString& sessionId, int segmentNo, qint64 deliveredMs, bool closed,
                        Callback callback);

    /// The one observer of the existing 10-second liveness beat (ADR-0074 HI06). Called, on the
    /// thread that issues the liveness report - `LivenessTimer`'s own, the network thread, during a
    /// stream - immediately before each `postLiveness(sessionId, payload, callback)` leaves, so the
    /// beat the client already keeps is the checkpoint cadence and no timer of its own exists. The
    /// observer must be cheap and must not block. An empty function removes it.
    void setLivenessBeatObserver(std::function<void()> observer);

signals:
    /// The transport failed before any response existed. Distinct from a control-plane
    /// refusal so the UI can tell "we could not ask" from "the answer was no".
    void transportFailed(const QString& message);

private:
    /// `extraHeaders` rides alongside the standard `Authorization`/`traceparent` headers - today
    /// only `requestSession()`'s `Idempotency-Key` (ADR-0062 decision 11) uses it. Defaulted so
    /// every other call site is unaffected.
    PairingCancellation send(const QString& method, const QString& path, const QByteArray& body,
              bool authenticated, Callback callback,
              const QHash<QByteArray, QByteArray>& extraHeaders = {});
    /// The rest of what `send()` used to do after its thread marshal, now taking the access token
    /// and trace id as parameters captured at `send()`'s own call time (WR-01) instead of reading
    /// `m_accessToken`/`m_traceId` again here, on whichever thread this runs on.
    void sendOnOwningThread(const QString& method, const QString& path, const QByteArray& body,
                            bool authenticated, const QString& accessToken, const QString& traceId,
                            Callback callback,
                            const QHash<QByteArray, QByteArray>& extraHeaders = {},
                            std::shared_ptr<PairingRequestState> pairing = {});
    void sendPairing(QNetworkRequest request, Callback callback,
                     std::shared_ptr<PairingRequestState> state);
    void finishReply(QNetworkReply* reply, Callback callback, const QString& routeClass,
                     qint64 elapsedMs);

    QNetworkAccessManager* m_network = nullptr;
    bool m_ownsNetwork = false;
    PairingResolver m_pairingResolver;
    /// `openAccountStream()`'s own manager, separate from `m_network` (see that method's own
    /// comment). Parented to `this` like `m_network`, so `moveToOwnThread()` carries both to the
    /// network thread together and `stopOwnedThread()`'s join destroys both.
    QNetworkAccessManager* m_streamNetwork = nullptr;
    bool m_ownsStreamNetwork = false;
    QThread* m_thread = nullptr;
    QString m_baseUrl;

    /// WR-01: guards `m_accessToken` and `m_traceId`, the two fields a setter writes from one
    /// thread while `send()` reads from another. `mutable` so `hasAccessToken() const` can lock
    /// it too.
    mutable QMutex m_credentialMutex;
    QString m_accessToken;
    QString m_traceId;

    /// `setLivenessBeatObserver()`'s function, under its own lock: set from the facade's thread,
    /// read where the liveness report is issued.
    QMutex m_beatObserverMutex;
    std::function<void()> m_beatObserver;

    /// V-REQ (ADR-0083 decision 11): one transport-failure log line per outage episode - set when
    /// the first failure of an episode is logged, cleared by the next reply that got a status.
    bool m_transportFailureLoggedThisEpisode = false;
    /// V-REQ (AC1 test seam): how many times a transport failure dropped the pooled connections.
    std::atomic<int> m_connectionCacheClears{0};
};
