#include "control_plane_client.h"
#include "reporting_consent.h"
#include "seathub_version.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QLoggingCategory>
#include <QMutexLocker>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QNetworkProxy>
#include <QPointer>
#include <QTimer>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QThread>
#include <QUrl>
#include <QUuid>

Q_LOGGING_CATEGORY(seathubControlPlane, "seathub.control_plane")

struct PairingRequestState {
    std::atomic_bool cancelled{false};
    QElapsedTimer elapsed;
    QPointer<QObject> context;
    QPointer<QNetworkReply> reply;
    QNetworkAccessManager* network = nullptr;
    ControlPlaneClient::Callback callback;
    ControlPlaneClient::PairingCancellation cancelLookup;
    std::function<void()> nextCandidate;
    QList<QHostAddress> candidates;
    bool done = false;
    bool resolved = false;
};

namespace {

// The total clock starts at the public call, before dispatch and DNS. Leave scheduling
// headroom under the two-second unusable-path bound, not an inactivity-only timeout.
const int kPairingBudgetMs = 1800;

ControlPlaneResult pairingTransportFailure()
{
    // FIX-01: a pairing poll that never reached the control plane is a lost poll, not a refusal.
    // It carries no sentence and no failure class of its own: the pairing controller treats it as
    // transient and asks again on the normal interval, and a wait that never recovers is ended by
    // its running 30 s clock as an unreachable deadline. `toFailure()` still maps a status-0 result
    // to the deck's own offline sentence for every other caller.
    return ControlPlaneResult();
}

void completePairing(const std::shared_ptr<PairingRequestState>& state, ControlPlaneResult result)
{
    if (state->done) return;
    state->done = true;
    if (state->cancelLookup) {
        auto cancel = std::move(state->cancelLookup);
        cancel();
    }
    state->nextCandidate = {};
    if (state->reply) {
        QObject::disconnect(state->reply, nullptr, state->context, nullptr);
        if (!state->reply->isFinished()) state->reply->abort();
        state->reply->deleteLater();
    }
    if (state->context) state->context->deleteLater();
    auto callback = std::move(state->callback);
    if (state->cancelled.load()) result = ControlPlaneResult::aborted();
    if (callback) callback(result);
}

// V-REQ (ADR-0083 decision 1): the inactivity limit for every short control-plane request.
// `openAccountStream()` deliberately does not set it (its own comment explains why).
const int kShortRequestTimeoutMs = 8000;
// SC24: the drop check's one health request gives up after 5 s (docs/spec/client.md, Stream record).
const int kHealthRequestTimeoutMs = 5000;

// A short, stable class name for a route, for the transport-failure log: never the URL, the
// session id, an address or a token (V-REQ, ADR-0083 decision 11).
QString routeClassForPath(const QString& path)
{
    if (path.startsWith(QLatin1String("/api/auth/"))) {
        return QStringLiteral("auth");
    }
    if (path == QLatin1String("/api/me")) {
        return QStringLiteral("me");
    }
    if (path == QLatin1String("/api/me/telemetry")) {
        return QStringLiteral("telemetry");
    }
    if (path == QLatin1String("/api/wallet")) {
        return QStringLiteral("wallet");
    }
    if (path == QLatin1String("/api/wallet/history")) {
        return QStringLiteral("wallet-history");
    }
    if (path == QLatin1String("/api/topup-notices")) {
        return QStringLiteral("topup-notices");
    }
    if (path == QLatin1String("/api/usage")) {
        return QStringLiteral("usage");
    }
    if (path == QLatin1String("/api/account-state")) {
        return QStringLiteral("account-state");
    }
    if (path == QLatin1String("/api/sessions")) {
        return QStringLiteral("sessions");
    }
    if (path.startsWith(QLatin1String("/api/sessions/"))) {
        if (path.endsWith(QLatin1String("/pairing"))) {
            return QStringLiteral("session-pairing");
        }
        if (path.endsWith(QLatin1String("/liveness"))) {
            return QStringLiteral("session-liveness");
        }
        if (path.endsWith(QLatin1String("/end"))) {
            return QStringLiteral("session-end");
        }
        if (path.endsWith(QLatin1String("/quality"))) {
            return QStringLiteral("session-quality");
        }
        if (path.endsWith(QLatin1String("/stream-time"))) {
            return QStringLiteral("session-stream-time");
        }
        return QStringLiteral("session-read");
    }
    return QStringLiteral("other");
}

// Where a call lands when nothing else is known. One place names the control plane.
const char* kProductionBaseUrl = "https://api.rentapc.online";

// `docs/spec/openapi.yaml` `SessionState`. The four terminal states are what teardown waits
// for; the other six are in flight.
const char* const kTerminalStates[] = { "COMPLETED", "FAILED", "EXPIRED", "CANCELLED" };

// `docs/spec/openapi.yaml` `liveness.requestBody.state` - closed enum, 1.6.0.
const char* const kLivenessStates[] = { "streaming", "ending" };

// ADR-0008 / `Error.reference`, `ReferenceCode`, `liveness.error_code`. The alphabet
// excludes I, L and O so a reference read off a screen is unambiguous.
const char* kReferencePattern = "^SH-[0-9A-HJ-KM-NP-TV-Z]{6}$";

QString seatHubUserAgent()
{
    return QStringLiteral("SeatHub/") + QString::fromLatin1(SEATHUB_VERSION);
}

// D-27: a W3C trace id - 32 lowercase hex characters, not all zeros
// (https://www.w3.org/TR/trace-context/#trace-id).
bool isValidTraceId(const QString& traceId)
{
    if (traceId.size() != 32) {
        return false;
    }
    bool allZero = true;
    for (const QChar ch : traceId) {
        const ushort u = ch.unicode();
        const bool isLowerHex = (u >= u'0' && u <= u'9') || (u >= u'a' && u <= u'f');
        if (!isLowerHex) {
            return false;
        }
        if (u != u'0') {
            allZero = false;
        }
    }
    return !allZero;
}

// IN-03 (code review 06.3-REVIEW-fork.md): a 16-hex-character value from `QRandomGenerator::
// system()`, zero-padded - used for the `traceparent` span id (`ControlPlaneClient::send`, one
// per request). `SeatHubClient::beginPlayRequest()`'s own `randomTraceId()`
// (`seathub_client.cpp`) mints the trace id itself with its own, separate pair of
// `QRandomGenerator::system()->generate64()` calls - it does not call this function, despite an
// earlier version of this comment saying otherwise.
QString randomHex16()
{
    return QString::number(QRandomGenerator::system()->generate64(), 16)
        .rightJustified(16, QLatin1Char('0'));
}

} // namespace

// ---------------------------------------------------------------- payload parsing

bool SessionAuthorization::parse(const QJsonObject& body, SessionAuthorization* out)
{
    if (!out) {
        return false;
    }

    // `session_id` is the only required field a client cannot proceed without; the ports
    // object is required by the schema and is read defensively because a refusal is a
    // better outcome than an out-of-bounds port.
    if (!body.contains(QStringLiteral("session_id"))) {
        return false;
    }

    SessionAuthorization auth;
    auth.sessionId = body.value(QStringLiteral("session_id")).toString();
    // J-16 / 06.1's ADR item 3: optional, absent on an older server. `toString()` already
    // answers empty for both absent and any non-string value, which is exactly "not a waiting
    // state" - the same reading `qualityProfile` below already relies on.
    auth.state = body.value(QStringLiteral("state")).toString();
    // `pairing_pin` is `type: [string, "null"]` - explicitly nullable, and null means this
    // session has not asked to pair yet. Absent and null are the same thing here.
    auth.pairingPin = body.value(QStringLiteral("pairing_pin")).toString();
    auth.hostAddress = body.value(QStringLiteral("host_address")).toString();

    const QJsonObject ports = body.value(QStringLiteral("ports")).toObject();
    auth.httpsPort = ports.value(QStringLiteral("https")).toInt();
    auth.controlPort = ports.value(QStringLiteral("control")).toInt();
    auth.rtspPort = ports.value(QStringLiteral("rtsp")).toInt();
    const QJsonArray tcp = ports.value(QStringLiteral("tcp")).toArray();
    for (const QJsonValue& v : tcp) {
        auth.tcpPorts.append(v.toInt());
    }
    const QJsonArray udp = ports.value(QStringLiteral("udp")).toArray();
    for (const QJsonValue& v : udp) {
        auth.udpPorts.append(v.toInt());
    }

    // `quality_profile` is `type: [string, "null"]` and optional (contract 3.3.0, ADR-0064).
    // `toString()` already answers empty for both null and absent - parsed for completeness only,
    // nothing reads this field (A-68, D-06 reversal).
    auth.qualityProfile = body.value(QStringLiteral("quality_profile")).toString();

    const QJsonObject lease = body.value(QStringLiteral("lease")).toObject();
    auth.leaseId = lease.value(QStringLiteral("lease_id")).toString();
    auth.leaseSeq = lease.value(QStringLiteral("lease_seq")).toInt();
    auth.connectDeadlineAt = lease.value(QStringLiteral("connect_deadline_at")).toString();

    // ADR-0074 W03: `warm_return` is an optional boolean, default false. Only the JSON literal
    // `true` turns it on - a string, a number, null or an absent key leave it false, so a server
    // that does not know the field, or sends something else, never makes this client skip a PIN.
    const QJsonValue warmReturn = body.value(QStringLiteral("warm_return"));
    auth.warmReturn = warmReturn.isBool() && warmReturn.toBool();

    *out = auth;
    return true;
}

bool SessionInfo::isTerminal() const
{
    for (const char* state : kTerminalStates) {
        if (this->state == QLatin1String(state)) {
            return true;
        }
    }
    return false;
}

bool SessionInfo::parse(const QJsonObject& body, SessionInfo* out)
{
    if (!out || !body.contains(QStringLiteral("id"))) {
        return false;
    }

    SessionInfo info;
    info.id = body.value(QStringLiteral("id")).toString();
    info.state = body.value(QStringLiteral("state")).toString();
    info.hostId = body.value(QStringLiteral("host_id")).toString();
    info.qualityProfile = body.value(QStringLiteral("quality_profile")).toString();
    info.minutesBilled = body.value(QStringLiteral("minutes_billed")).toInt();
    info.reconnectCount = body.value(QStringLiteral("reconnect_count")).toInt();
    info.authorizedThrough = body.value(QStringLiteral("authorized_through")).toString();
    info.connectDeadlineAt = body.value(QStringLiteral("connect_deadline_at")).toString();
    info.saveDeadlineAt = body.value(QStringLiteral("save_deadline_at")).toString();
    info.billingStartedAt = body.value(QStringLiteral("billing_started_at")).toString();
    // CUST-21/T4: the assignment fact - stamped when a rig is attached, null while hostless.
    info.startedAt = body.value(QStringLiteral("started_at")).toString();
    info.endReason = body.value(QStringLiteral("end_reason")).toString();
    // 06.1's ADR item 9/4: absent, present-and-null and present-and-empty all read the same
    // "not set" way `toString()` already gives every optional field on this struct.
    info.graceDeadlineAt = body.value(QStringLiteral("grace_deadline_at")).toString();
    info.endBlame = body.value(QStringLiteral("end_blame")).toString();
    info.endReference = body.value(QStringLiteral("end_reference")).toString();
    // CUST-21/ADR-0171: `queue_place` is optional and null outside a live hostless wait. Only a
    // JSON number of at least 1 is a place; an absent key, null, a string or 0/negative all leave
    // `queuePlace` at 0, which the view never draws.
    const QJsonValue queuePlace = body.value(QStringLiteral("queue_place"));
    info.queuePlace = queuePlace.isDouble() && queuePlace.toInt() > 0 ? queuePlace.toInt() : 0;
    // ADR-0187: absent, null and empty all mean "this session was not resumed from a hold".
    info.returnHoldId = body.value(QStringLiteral("return_hold_id")).toString();
    // ADR-0203 AD-8: `start_path` is the closed enum fast|boot|queue, null on a historical row. A
    // value outside it reads empty, so the screen never offers a control on a guess.
    const QString startPath = body.value(QStringLiteral("start_path")).toString();
    info.startPath = startPath == QLatin1String("fast") || startPath == QLatin1String("boot")
                             || startPath == QLatin1String("queue")
                         ? startPath
                         : QString();
    // 3.68.0/ADR-0212 item 2: `cancel_minimum_applies` is an optional nullable boolean and the
    // server's own per-Play fact. Only a JSON boolean is a known value; absent, null or any
    // non-boolean leaves it unknown so the facade falls back to a `boot` start.
    const QJsonValue cancelMinimum = body.value(QStringLiteral("cancel_minimum_applies"));
    if (cancelMinimum.isBool()) {
        info.hasCancelMinimumApplies = true;
        info.cancelMinimumApplies = cancelMinimum.toBool();
    }
    // 06-07: `toBool` reads a string or a number as false, so only a JSON `true` sets it.
    info.returnOverLimit = body.value(QStringLiteral("return_over_limit")).toBool(false);
    info.twoConnections = body.value(QStringLiteral("two_connections")).toBool(false);
    // ADR-0203 AD-8: `seat_hold` is the seat this session keeps - an object with `minutes` (one of
    // 10/30/60, or null under `no_limit`) and `billing_from` (the press, or null for a queue start
    // that bills from READY). Absent, null or a non-object means no hold.
    const QJsonObject seatHold = body.value(QStringLiteral("seat_hold")).toObject();
    info.hasSeatHold = !seatHold.isEmpty();
    if (info.hasSeatHold) {
        info.seatHoldMinutes = seatHold.value(QStringLiteral("minutes")).toInt();
        info.seatHoldNoLimit = seatHold.value(QStringLiteral("no_limit")).toBool();
        info.seatHoldBillingFrom = seatHold.value(QStringLiteral("billing_from")).toString();
    }

    *out = info;
    return true;
}

bool AuthTokenPair::parse(const QJsonObject& body, AuthTokenPair* out)
{
    // ADR-0050 D-10: sessions are permanent. The control plane returns a single, non-expiring
    // access_token and NO refresh_token (and no expiry fields). Require only access_token; the
    // refresh/expiry fields are optional and absent under the permanent-token model. Requiring
    // refresh_token here is what silently rejected every valid sign-in after Phase 4.
    if (!out || !body.contains(QStringLiteral("access_token"))) {
        return false;
    }

    AuthTokenPair pair;
    pair.accessToken = body.value(QStringLiteral("access_token")).toString();
    pair.refreshToken = body.value(QStringLiteral("refresh_token")).toString();
    pair.accessExpiresAt = body.value(QStringLiteral("access_expires_at")).toString();
    pair.refreshExpiresAt = body.value(QStringLiteral("refresh_expires_at")).toString();

    if (pair.accessToken.isEmpty()) {
        return false;
    }

    *out = pair;
    return true;
}

bool AccountInfo::parse(const QJsonObject& body, AccountInfo* out)
{
    // Tolerant on purpose: `id` is the only member a signed-in client cannot do without, and the
    // account schema grows new members over time. A missing username, email or phone is a normal
    // account (phone-only sign-up has no email), not a malformed body.
    if (!out || body.value(QStringLiteral("id")).toString().isEmpty()) {
        return false;
    }

    AccountInfo account;
    account.id = body.value(QStringLiteral("id")).toString();
    account.displayName = body.value(QStringLiteral("display_name")).toString();
    account.username = body.value(QStringLiteral("username")).toString();
    account.email = body.value(QStringLiteral("email")).toString();
    account.phoneE164 = body.value(QStringLiteral("phone_e164")).toString();
    account.emailVerified = body.value(QStringLiteral("email_verified")).toBool(false);
    account.accessStatus = body.value(QStringLiteral("access_status")).toString();

    *out = account;
    return true;
}

bool WalletInfo::parse(const QJsonObject& body, WalletInfo* out)
{
    // `balance_minutes` is required by the `Wallet` schema and is an integer. A body without one is
    // not a balance of zero: reporting zero for "we could not read it" would tell a customer with
    // credit that they have none.
    const QJsonValue balance = body.value(QStringLiteral("balance_minutes"));
    if (!out || !balance.isDouble()) {
        return false;
    }

    WalletInfo wallet;
    // A negative value is a real balance, not a broken body: a valid delayed debit larger than the
    // remaining credit leaves a signed balance (ADR-0075), and it is shown as it is.
    wallet.balanceMinutes = static_cast<qint64>(balance.toDouble());
    wallet.updatedAt = body.value(QStringLiteral("updated_at")).toString();

    *out = wallet;
    return true;
}

// ---- the profile's lists and totals (Phase 5 plan 09). None of these reads a rig member: the
// ---- contract's session row has none, and a row here is only ever what the customer is shown.

namespace {

// `next_cursor` is a string, or null on the last page. Whatever it is, it is carried as the server
// wrote it; a null is the empty string.
QString nextCursorOf(const QJsonObject& body)
{
    return body.value(QStringLiteral("next_cursor")).toString();
}

// A page's array member. A body that has no array there is not a page, and is not an empty one.
bool arrayOf(const QJsonObject& body, const char* member, QJsonArray* out)
{
    const QJsonValue value = body.value(QLatin1String(member));
    if (!value.isArray()) {
        return false;
    }
    *out = value.toArray();
    return true;
}

// A whole-minute member the schema requires: present and a number. Anything else is a body that
// cannot be trusted with a customer's minutes, so it is not read as zero.
bool minutesOf(const QJsonObject& body, const char* member, qint64* out)
{
    const QJsonValue value = body.value(QLatin1String(member));
    if (!value.isDouble()) {
        return false;
    }
    *out = static_cast<qint64>(value.toDouble());
    return true;
}

} // namespace

bool CustomerSessionRow::parse(const QJsonObject& body, CustomerSessionRow* out)
{
    const QString id = body.value(QStringLiteral("id")).toString();
    if (!out || id.isEmpty()) {
        return false;
    }

    CustomerSessionRow row;
    row.id = id;
    row.state = body.value(QStringLiteral("state")).toString();
    row.minutesBilled = body.value(QStringLiteral("minutes_billed")).toInt();
    row.requestedAt = body.value(QStringLiteral("requested_at")).toString();
    row.endReason = body.value(QStringLiteral("end_reason")).toString();

    *out = row;
    return true;
}

bool CustomerSessionPage::parse(const QJsonObject& body, CustomerSessionPage* out)
{
    QJsonArray array;
    if (!out || !arrayOf(body, "sessions", &array)) {
        return false;
    }

    CustomerSessionPage page;
    for (const QJsonValue& value : array) {
        CustomerSessionRow row;
        if (!CustomerSessionRow::parse(value.toObject(), &row)) {
            return false;
        }
        page.rows.append(row);
    }
    page.nextCursor = nextCursorOf(body);

    *out = page;
    return true;
}

bool LedgerRow::parse(const QJsonObject& body, LedgerRow* out)
{
    const QString id = body.value(QStringLiteral("id")).toString();
    qint64 amount = 0;
    if (!out || id.isEmpty() || !minutesOf(body, "amount_minutes", &amount)) {
        return false;
    }

    LedgerRow row;
    row.id = id;
    row.kind = body.value(QStringLiteral("kind")).toString();
    row.amountMinutes = amount;
    row.createdAt = body.value(QStringLiteral("created_at")).toString();

    *out = row;
    return true;
}

bool LedgerPage::parse(const QJsonObject& body, LedgerPage* out)
{
    QJsonArray array;
    if (!out || !arrayOf(body, "entries", &array)) {
        return false;
    }

    LedgerPage page;
    for (const QJsonValue& value : array) {
        LedgerRow row;
        if (!LedgerRow::parse(value.toObject(), &row)) {
            return false;
        }
        page.rows.append(row);
    }
    page.nextCursor = nextCursorOf(body);

    *out = page;
    return true;
}

bool TopupNoticeRow::parse(const QJsonObject& body, TopupNoticeRow* out)
{
    const QString id = body.value(QStringLiteral("id")).toString();
    if (!out || id.isEmpty()) {
        return false;
    }

    TopupNoticeRow row;
    row.id = id;
    row.sentAt = body.value(QStringLiteral("sent_at")).toString();
    row.creditedAt = body.value(QStringLiteral("credited_at")).toString();
    // `credited_minutes` is null while the notice is open; only a number is a count.
    const QJsonValue minutes = body.value(QStringLiteral("credited_minutes"));
    row.creditedMinutes = minutes.isDouble() ? static_cast<qint64>(minutes.toDouble()) : -1;
    row.package = body.value(QStringLiteral("package")).toString();

    *out = row;
    return true;
}

bool TopupNoticePage::parse(const QJsonObject& body, TopupNoticePage* out)
{
    QJsonArray array;
    if (!out || !arrayOf(body, "notices", &array)) {
        return false;
    }

    TopupNoticePage page;
    for (const QJsonValue& value : array) {
        TopupNoticeRow row;
        if (!TopupNoticeRow::parse(value.toObject(), &row)) {
            return false;
        }
        page.rows.append(row);
    }
    page.nextCursor = nextCursorOf(body);

    *out = page;
    return true;
}

bool UsageInfo::parse(const QJsonObject& body, UsageInfo* out)
{
    // `minutes_played` is a count and stays non-negative; `balance_minutes` is signed (ADR-0075).
    qint64 played = 0;
    qint64 balance = 0;
    if (!out || !minutesOf(body, "minutes_played", &played)
            || !minutesOf(body, "balance_minutes", &balance) || played < 0) {
        return false;
    }

    UsageInfo usage;
    usage.minutesPlayed = played;
    usage.balanceMinutes = balance;

    *out = usage;
    return true;
}

namespace {

// A `LocalizedText`: both strings required when the key is present, and empty strings allowed -
// authored-empty is content, not absence. Anything else (a lone field, a wrong type, null) is a
// broken frozen shape, never something to draw.
bool parsePublicTextPair(const QJsonValue& value, PublicTextPair* out)
{
    if (!value.isObject()) {
        return false;
    }
    const QJsonObject object = value.toObject();
    const QJsonValue en = object.value(QStringLiteral("en"));
    const QJsonValue ar = object.value(QStringLiteral("ar"));
    if (!en.isString() || !ar.isString()) {
        return false;
    }
    out->present = true;
    out->en = en.toString();
    out->ar = ar.toString();
    return true;
}

// `client.support_hours.next_change_at` is an RFC 3339 date-time with an explicit offset: the
// server's Asia/Amman wall clock, supplied never converted (ADR-0087). The shape check keeps the
// timezone explicit and bounds the hour to 00-23; the calendar check (QDateTime) rejects impossible
// dates and clock times outside that range, so an unreadable instant fails the read rather than
// being drawn as fact. QDateTime alone rolls 24:00 to next-day midnight (ISO 8601 permits it), which
// is why the hour bound lives in the shape.
bool isOffsetBearingRfc3339(const QString& instant)
{
    static const QRegularExpression shape(QStringLiteral(
        "\\A\\d{4}-\\d{2}-\\d{2}T(?:[01]\\d|2[0-3]):\\d{2}:\\d{2}(?:\\.\\d+)?(?:Z|[+-]\\d{2}:\\d{2})\\z"));
    if (!shape.match(instant).hasMatch()) {
        return false;
    }
    return QDateTime::fromString(instant, Qt::ISODate).isValid();
}

}  // namespace

bool PublicContent::parse(const QJsonObject& body, PublicContent* out)
{
    const QJsonValue slotsValue = body.value(QStringLiteral("slots"));
    if (!out || !slotsValue.isObject()) {
        return false;
    }
    const QJsonObject slotValues = slotsValue.toObject();

    PublicContent parsed;

    // An absent key is "nothing configured". A present key that breaks the shape fails the
    // whole read rather than being skipped, so a bad greeting never sits beside a good notice.
    const QJsonValue greeting = slotValues.value(QStringLiteral("client.greeting"));
    if (!greeting.isUndefined() && !parsePublicTextPair(greeting, &parsed.greeting)) {
        return false;
    }
    const QJsonValue notice = slotValues.value(QStringLiteral("client.notice"));
    if (!notice.isUndefined() && !parsePublicTextPair(notice, &parsed.notice)) {
        return false;
    }

    // `client.support_hours` is always present on the contract: without it there is no honest
    // availability answer to show, so the read fails and the screen stays quiet.
    const QJsonValue hoursValue = slotValues.value(QStringLiteral("client.support_hours"));
    if (!hoursValue.isObject()) {
        return false;
    }
    const QJsonObject hours = hoursValue.toObject();
    const QJsonValue isOpen = hours.value(QStringLiteral("is_open"));
    const QJsonValue nextChangeAt = hours.value(QStringLiteral("next_change_at"));
    if (!isOpen.isBool() || !nextChangeAt.isString()
        || !isOffsetBearingRfc3339(nextChangeAt.toString())) {
        return false;
    }
    parsed.supportHours.present = true;
    parsed.supportHours.isOpen = isOpen.toBool();
    // Verbatim, offset and all: the server's Asia/Amman instant is the supplied local time.
    parsed.supportHours.nextChangeAt = nextChangeAt.toString();

    const QJsonValue copy = hours.value(QStringLiteral("copy"));
    if (!copy.isUndefined() && !parsePublicTextPair(copy, &parsed.supportHours.copy)) {
        return false;
    }
    const QJsonValue holiday = hours.value(QStringLiteral("holiday_override"));
    if (!holiday.isUndefined()
        && !parsePublicTextPair(holiday, &parsed.supportHours.holidayOverride)) {
        return false;
    }

    *out = parsed;
    return true;
}

SeatHubFailure ControlPlaneResult::toFailure() const
{
    if (statusCode == 0) {
        // We never reached the control plane, so there is no control-plane sentence and no
        // control-plane reference. The reason is the deck's own offline sentence, in full
        // (copy.md §Support & errors); `kind` carries the layer, which is what the UI picks its
        // copy from.
        SeatHubFailure f = SeatHubFailure::network(SeatHubFailure::offlineSentence());
        f.diagnostic = error;
        return f;
    }

    if (statusCode == 401 || statusCode == 403) {
        SeatHubFailure f = SeatHubFailure::auth(error);
        f.statusCode = statusCode;
        f.reference = reference;
        return f;
    }

    return SeatHubFailure::api(statusCode, error, reference, failure);
}

// ---------------------------------------------------------------- construction

ControlPlaneClient::ControlPlaneClient(QObject* parent)
    : QObject(parent),
      m_baseUrl(QString::fromLatin1(kProductionBaseUrl))
{
    m_network = new QNetworkAccessManager(this);
    m_ownsNetwork = true;
    // Parented the same way as `m_network`, so `moveToOwnThread()` moves both together (Qt moves
    // a QObject's children with it) and there is exactly one place either is constructed.
    m_streamNetwork = new QNetworkAccessManager(this);
    m_ownsStreamNetwork = true;
}

ControlPlaneClient::~ControlPlaneClient()
{
    // Safety net only: the documented route is `stopOwnedThread()`, which has already joined the
    // thread and cleared `m_thread` by the time this runs. A direct `delete` of an object that
    // still owns its thread would otherwise leave the thread running with a destroyed owner.
    if (m_thread) {
        QThread* thread = m_thread;
        m_thread = nullptr;
        // `finished -> deleteLater` would otherwise re-enter this destructor when the join below
        // flushes the worker's deferred-delete queue.
        disconnect(thread, nullptr, this, nullptr);
        thread->quit();
        thread->wait();
        delete thread;
    }
}

QString ControlPlaneClient::defaultBaseUrl()
{
    return QString::fromLatin1(kProductionBaseUrl);
}

QString ControlPlaneClient::localBaseUrl()
{
    return QStringLiteral("http://127.0.0.1:8000");
}

bool ControlPlaneClient::isReferenceCode(const QString& reference)
{
    static const QRegularExpression re(QString::fromLatin1(kReferencePattern));
    return re.match(reference).hasMatch();
}

QString ControlPlaneClient::newIdempotencyKey()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

QString ControlPlaneClient::encodedPathSegment(const QString& segment)
{
    // ME-04: session ids are interpolated into request paths, and `/`, `?`, `#` and `%` are
    // *structure* inside a URL path - a corrupt or hostile id could retarget or truncate the route
    // it was pasted into. `toPercentEncoding` escapes exactly those (and everything else outside
    // the unreserved set) while leaving the contract's UUIDs, and the `-_.~` set, untouched.
    return QString::fromLatin1(QUrl::toPercentEncoding(segment));
}

QString ControlPlaneClient::listPath(const QString& path, int limit, const QString& cursor)
{
    // The cursor is the server's, opaque to this client and sent back exactly as it came (T-05-38).
    // It is percent-encoded so a cursor can never add structure to the query; that is the only thing
    // done to it. The server scopes every list to the credential, so a cursor reaches nothing that
    // is not the caller's own.
    QString result = path + QStringLiteral("?limit=") + QString::number(limit);
    if (!cursor.isEmpty()) {
        result += QStringLiteral("&cursor=") + QString::fromLatin1(QUrl::toPercentEncoding(cursor));
    }
    return result;
}

// ---------------------------------------------------------------- response classification

ControlPlaneResult ControlPlaneClient::classify(int httpStatus, const QByteArray& body)
{
    ControlPlaneResult result;
    result.statusCode = httpStatus;

    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(body, &parseError);
    const QJsonObject object = doc.isObject() ? doc.object() : QJsonObject();

    // 204 No Content is the one 2xx that legitimately has no body (`POST /api/auth/logout`).
    // Absence of a body is the documented success there, so it is not held to the "evidence of
    // success" rule below - which is about a 200 that should have carried a JSON object.
    if (httpStatus == 204) {
        result.ok = true;
        return result;
    }

    if (httpStatus >= 200 && httpStatus < 300) {
        // Pitfall 4, and the single most important rule in this file. The control plane's
        // `Error` and `AllocationRefused` schemas both ship `status: false` underneath an
        // HTTP 200. A success schema (`Session`, `TokenPair`, `SessionAuthorization`) has no
        // `status` field at all, so absence is success and an explicit false is failure.
        //
        // HR-02: absence is the *only* shape that means success. A 2xx whose body is not a JSON
        // object carries no evidence of success at all - a captive portal or a proxy interstitial
        // answering 200 with a sign-in page is exactly that, and reporting "code sent" for it is a
        // lie. A `status` that is present but is not the boolean `true` (`"false"`, `0`, `null`)
        // is not a success either; `toBool(true)` used to read every one of those as true.
        if (!doc.isObject()) {
            result.ok = false;
            result.error = SeatHubFailure::generic().error;
            return result;
        }

        const QJsonValue status = object.value(QStringLiteral("status"));
        if (!status.isUndefined() && (!status.isBool() || !status.toBool())) {
            result.ok = false;
            // Kept so an End answer can tell a canonical `200 Error` from a malformed body
            // without treating every 2xx as acceptance (contract 3.60.2).
            result.body = object;
            result.error = object.value(QStringLiteral("error")).toString();
            result.reference = object.value(QStringLiteral("reference")).toString();
            result.failure = object.value(QStringLiteral("failure")).toString();
            result.kind = object.value(QStringLiteral("kind")).toString();
            // 3.60.0/ADR-0203 AD-5/AD-6: same field on the same envelope, whichever shape carries
            // it. `toInt()` on an absent key is 0, which reads "no length given".
            result.retryAfterSeconds = object.value(QStringLiteral("retry_after_seconds")).toInt();
            if (result.error.isEmpty()) {
                result.error = SeatHubFailure::generic().error;
            }
            return result;
        }

        result.ok = true;
        result.body = object;
        return result;
    }

    // Non-2xx: the `Error` schema is the documented shape for every one of these, including
    // 402 (balance under the floor), 409 (no host / already a live session) and 429.
    result.ok = false;
    // E-02/CR-02: keep the raw envelope so a 409 is judged canonical, never by status alone.
    result.body = object;
    result.error = object.value(QStringLiteral("error")).toString();
    result.reference = object.value(QStringLiteral("reference")).toString();
    result.failure = object.value(QStringLiteral("failure")).toString();
    result.kind = object.value(QStringLiteral("kind")).toString();
    result.refusalReason = object.value(QStringLiteral("refusal_reason")).toString();
    result.retryAfterSeconds = object.value(QStringLiteral("retry_after_seconds")).toInt();
    if (result.error.isEmpty()) {
        result.error = SeatHubFailure::generic().error;
    }
    return result;
}

// ---------------------------------------------------------------- request builders

QByteArray ControlPlaneClient::buildLogin(const QString& identifier, const QString& password,
                                          const QString& region)
{
    QJsonObject object;
    object.insert(QStringLiteral("identifier"), identifier);
    object.insert(QStringLiteral("password"), password);
    if (!region.isEmpty()) {
        object.insert(QStringLiteral("region"), region);
    }
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QByteArray ControlPlaneClient::buildSessionCreate()
{
    // Contract 3.3.0 (ADR-0064, A-68/D-06 reversal): the request carries no quality field at
    // all - the customer's saved Settings are the only decider of stream quality.
    return QByteArrayLiteral("{}");
}

bool ControlPlaneClient::isClientCertSha256(const QString& value)
{
    // ADR-0074 X02: `^[0-9a-f]{64}$` - lowercase only. `QRegularExpression`'s `$` also matches
    // before a final newline, so the length is checked first and the match is anchored whole.
    static const QRegularExpression pattern(QStringLiteral("\\A[0-9a-f]{64}\\z"));
    return value.size() == 64 && pattern.match(value).hasMatch();
}

QByteArray ControlPlaneClient::buildSessionCreate(const QString& clientCertSha256)
{
    if (!isClientCertSha256(clientCertSha256)) {
        return buildSessionCreate();
    }
    QJsonObject object;
    object.insert(QStringLiteral("client_cert_sha256"), clientCertSha256);
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QByteArray ControlPlaneClient::buildStreamTimeReport(int segmentNo, qint64 deliveredMs, bool closed)
{
    // `StreamTimeReport` (openapi.yaml, ADR-0074 W04): segment_no >= 1, delivered_ms >= 0, and the
    // schema's `integer` is the column's 32-bit one, so a larger value is held at the largest the
    // server can store rather than sent as a 422.
    constexpr qint64 kMaxDeliveredMs = 2147483647;
    QJsonObject object;
    object.insert(QStringLiteral("segment_no"), qMax(1, segmentNo));
    object.insert(QStringLiteral("delivered_ms"),
                  QJsonValue(qBound<qint64>(0, deliveredMs, kMaxDeliveredMs)));
    object.insert(QStringLiteral("closed"), closed);
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QByteArray ControlPlaneClient::buildEndRequest(bool failed)
{
    return buildEndRequest(failed, EndReport());
}

QByteArray ControlPlaneClient::buildEndRequest(bool failed, const EndReport& report)
{
    // Contract 3.3.0 (D-05/D-23): `{"failed": true}` records `CONNECT_FAILED` on a pre-ACTIVE
    // session. A deliberate end (`customerQuit`) or a non-failing end is never `failed`, whatever
    // the caller passed: CUST-22 (contract 3.47.3) carries the dialog's one answer alone as
    // `{"hold": ...}` when it exists, and without one the body is empty (the ordinary
    // `CUSTOMER_ENDED`). O01: a deliberate quit is not a failure - a Cancel before the stream or
    // the in-stream quit shortcut ends `CUSTOMER_ENDED` at no charge, never `CONNECT_FAILED` with
    // a rig blamed.
    if (!failed || report.customerQuit) {
        if (!report.hasHold) {
            return QByteArray();
        }
        // CUST-22 (contract 3.47.3): the customer's own answer is not a failure, so it goes alone -
        // a deliberate end that also recorded a failure step still reports no `failed`.
        QJsonObject object { { QStringLiteral("hold"), report.hold } };
        // ADR-0203 (contract 3.59.0): the length the customer chose rides beside `hold` as one of
        // the whole numbers 10/30/60 or the string `no_limit`. The key is absent when no length was
        // read, so the server keeps its 5-minute charged hold and an older server is unaffected.
        if (report.hasHold && report.hold && report.holdMinutes >= 0) {
            object.insert(QStringLiteral("hold_minutes"),
                          report.holdMinutes > 0 ? QJsonValue(report.holdMinutes)
                                                 : QJsonValue(QStringLiteral("no_limit")));
        }
        // 08-09 (H11, ADR-0203 AM-3): `hold_minimum_disclosed: true` is the one thing that makes this
        // Hold pay the stream's five-minute minimum, and it says only that the dialog drew the
        // active-stream cost line before the answer. Written only on a true Hold: a Stop, a generic
        // answer, a legacy record and a pre-stream answer omit it, so old intents can never become
        // chargeable. An older server ignores the unknown member.
        if (report.hold && report.holdMinimumDisclosed) {
            object.insert(QStringLiteral("hold_minimum_disclosed"), true);
        }
        // 08-17 (contract 3.65.0, B7): the boot Cancel disclosure rides only a true Hold whose
        // release was confirmed against the boot warning shown for this attempt. A Stop, a queue
        // release, a generic Hold and an older record omit it.
        if (report.hold && report.bootCancelMinimumDisclosed) {
            object.insert(QStringLiteral("boot_cancel_minimum_disclosed"), true);
        }
        return QJsonDocument(object).toJson(QJsonDocument::Compact);
    }
    QJsonObject object;
    object.insert(QStringLiteral("failed"), true);
    // Contract 3.5.0 (06.1's ADR, J-22): each of the report's fields rides beside `failed` only
    // when it is known - an absent field is not the same as an empty or zero one on this leniently
    // -parsed body (`docs/spec/openapi.yaml` `SessionEndRequest`).
    if (!report.stage.isEmpty()) {
        object.insert(QStringLiteral("stage"), report.stage);
    }
    if (!report.engineStage.isEmpty()) {
        object.insert(QStringLiteral("engine_stage"), report.engineStage);
    }
    if (report.hasEngineError) {
        object.insert(QStringLiteral("engine_error"), report.engineError);
    }
    if (!report.failingPorts.isEmpty()) {
        object.insert(QStringLiteral("failing_ports"), report.failingPorts);
    }
    if (!report.errorCode.isEmpty()) {
        object.insert(QStringLiteral("error_code"), report.errorCode);
    }
    // ADR-0072 item 1 / plan 09 (contract 3.8.0): the failing step, present only when the client
    // classified one - the same optional-field rule as everything above, and the ONLY new field
    // this plan adds. The failure class never travels: it stays in Sentry (D-12).
    if (!report.attemptStep.isEmpty()) {
        object.insert(QStringLiteral("attempt_step"), report.attemptStep);
    }
    // ADR-0104: the real port-test result of the failed stage, beside the unchanged `failing_ports`.
    if (!report.portTest.isEmpty()) {
        object.insert(QStringLiteral("port_test"), report.portTest);
    }
    // CUST-22: the dialog's answer rides beside `failed` when the customer answered, and is absent
    // when they did not (the legacy free hold).
    if (report.hasHold) {
        object.insert(QStringLiteral("hold"), report.hold);
    }
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QByteArray ControlPlaneClient::buildProtectedEndRequest(bool failed, const EndReport& report)
{
    // Contract 3.60.2: the guarded route parses the same lenient SessionEndRequest, but a legacy
    // disclosure bit can never authorize a priced answer - it predates the protection against a
    // stale press. The active marker is likewise never sent here: only a fresh answer on `/end`
    // carries it. An empty body (a free Stop) stays empty.
    EndReport protectedReport = report;
    protectedReport.holdMinimumDisclosed = false;
    protectedReport.bootCancelMinimumDisclosed = false;
    protectedReport.activeTerms = false;
    return buildEndRequest(failed, protectedReport);
}

QByteArray ControlPlaneClient::buildActiveEndRequest(bool failed, const EndReport& report)
{
    // A fresh second answer, already given while the server's ACTIVE word applied, is the one
    // request allowed to carry `active_end_confirmed`. A failure report is not consent, so it is
    // never upgraded here.
    if (failed && !report.customerQuit) {
        return buildEndRequest(failed, report);
    }
    // Contract 3.65.0: the boot Cancel marker belongs to the pre-ACTIVE strict routes only, so an
    // Active answer never carries it either.
    EndReport freshReport = report;
    freshReport.bootCancelMinimumDisclosed = false;
    const QByteArray base = buildEndRequest(failed, freshReport);
    QJsonObject object = base.isEmpty() ? QJsonObject() : QJsonDocument::fromJson(base).object();
    object.insert(QStringLiteral("active_end_confirmed"), true);
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

namespace {

// E-02/CR-02: the server's `Error` is `{status:false, status_code:<http>, error, reference}`. A
// bare/HTML/proxy 409, one with a non-boolean or true status, a wrong/missing numeric status_code,
// an empty error, or a reference that fails the frozen shape is not proof of the server's refusal.
bool isCanonicalErrorEnvelope(const ControlPlaneResult& result)
{
    if (result.body.isEmpty()) {
        return false;
    }
    const QJsonValue status = result.body.value(QStringLiteral("status"));
    if (!status.isBool() || status.toBool()) {
        return false;
    }
    const QJsonValue statusCode = result.body.value(QStringLiteral("status_code"));
    if (!statusCode.isDouble() || statusCode.toInt(-1) != result.statusCode) {
        return false;
    }
    if (result.body.value(QStringLiteral("error")).toString().isEmpty()) {
        return false;
    }
    const QString reference = result.body.value(QStringLiteral("reference")).toString();
    return ControlPlaneClient::isReferenceCode(reference);
}

} // namespace

bool ControlPlaneClient::isCanonicalError(const ControlPlaneResult& result)
{
    return isCanonicalErrorEnvelope(result);
}

EndAnswer ControlPlaneClient::classifyEndAnswer(const QString& sessionId,
                                                const ControlPlaneResult& result)
{
    EndAnswer answer;
    answer.statusCode = result.statusCode;
    if (result.wasAborted) {
        answer.kind = EndAnswerKind::Aborted;
        return answer;
    }
    if (result.statusCode == 0) {
        answer.kind = EndAnswerKind::Retryable;
        return answer;
    }
    if (result.statusCode == 409) {
        // E-02/CR-02: only the guarded route or a recovered waiting seat's confirmed release
        // (`WaitingRelease`) AND the server's canonical `Error` body is the locked-ACTIVE conflict.
        // A bare/intermediary 409, a malformed/mismatched envelope, or any ordinary `/end`
        // (`Legacy`/`Active`) 409 is the refusal surface - it never latches active terms or retires
        // an End.
        answer.kind = ((result.delivery == EndDelivery::Protected
                        || result.delivery == EndDelivery::WaitingRelease)
                       && isCanonicalErrorEnvelope(result))
                          ? EndAnswerKind::Conflict
                          : EndAnswerKind::Refused;
        return answer;
    }
    if (result.statusCode == 404) {
        // Only the authenticated owned-session read may turn this into a retirement; a bare or
        // malformed 404 is not proof (contract 3.60.2).
        answer.kind = EndAnswerKind::NotFound;
        return answer;
    }
    if (result.statusCode == 401 || result.statusCode == 403) {
        answer.kind = EndAnswerKind::AuthFailed;
        return answer;
    }
    if (result.statusCode >= 200 && result.statusCode < 300) {
        // Pitfall 4: a canonical `200 Error` (`status:false`) is a refusal, not a pending answer.
        // A 2xx that is not a JSON object is malformed and stays pending (contract 3.60.2).
        const QJsonValue status = result.body.value(QStringLiteral("status"));
        if (status.isBool() && !status.toBool()) {
            answer.kind = EndAnswerKind::Refused;
            return answer;
        }
        // E-02: acceptance requires the operation's own success status. The guarded route accepts
        // exactly 200; `/end` (Legacy, Active and WaitingRelease) accepts the contract's 202 and the
        // recorded deployed 200 drift. Any other 2xx (201, a stray 202 on the guarded route) is not
        // acceptance and stays pending.
        const bool successStatus =
            result.delivery == EndDelivery::Protected
                ? result.statusCode == 200
                : (result.statusCode == 202 || result.statusCode == 200);
        if (!successStatus) {
            answer.kind = EndAnswerKind::Pending;
            return answer;
        }
        SessionInfo session;
        if (!SessionInfo::parse(result.body, &session) || session.id != sessionId) {
            answer.kind = EndAnswerKind::Pending;
            return answer;
        }
        if (session.state == QLatin1String("ENDING") || session.isTerminal()) {
            answer.kind = EndAnswerKind::Accepted;
            answer.state = session.state;
            return answer;
        }
        // A matching pre-ACTIVE or ACTIVE 200 is the server's unchanged session, not acceptance.
        answer.kind = EndAnswerKind::Pending;
        answer.state = session.state;
        return answer;
    }
    answer.kind = EndAnswerKind::Retryable;
    return answer;
}

bool ControlPlaneClient::isValidLivenessState(const QString& state)
{
    for (const char* candidate : kLivenessStates) {
        if (state == QLatin1String(candidate)) {
            return true;
        }
    }
    return false;
}

bool ControlPlaneClient::isValidErrorCode(const QString& errorCode)
{
    // `liveness.error_code` is the same ADR-0008 shape as every other reference. The client
    // never mints one; it only carries one it was already given (self-checked here so a
    // malformed code is dropped rather than sent).
    return isReferenceCode(errorCode);
}

QByteArray ControlPlaneClient::buildLiveness(const QString& state, const QString& errorCode)
{
    QJsonObject object;

    // ADR-0041 (1.6.0, D-34): the report carries `state` and `error_code` when each is valid,
    // so the control plane can tell "still streaming" from "reconnecting" and can record what
    // the client just failed with. Each is independently optional.
    if (!state.isEmpty() && isValidLivenessState(state)) {
        object.insert(QStringLiteral("state"), state);
    }
    if (!errorCode.isEmpty() && isValidErrorCode(errorCode)) {
        object.insert(QStringLiteral("error_code"), errorCode);
    }

    // Both fields are optional and additive (ADR-0041). Neither present is the pre-1.6.0
    // report: a caller that only wants to extend the deadline sends no body at all.
    if (object.isEmpty()) {
        return QByteArray();
    }
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

// ---------------------------------------------------------------- configuration

void ControlPlaneClient::setBaseUrl(const QString& baseUrl)
{
    m_baseUrl = baseUrl;
}

void ControlPlaneClient::setAccessToken(const QString& token)
{
    QMutexLocker locker(&m_credentialMutex);
    m_accessToken = token;
}

bool ControlPlaneClient::hasAccessToken() const
{
    QMutexLocker locker(&m_credentialMutex);
    return !m_accessToken.isEmpty();
}

void ControlPlaneClient::setTraceId(const QString& traceId)
{
    QMutexLocker locker(&m_credentialMutex);
    if (!isValidTraceId(traceId)) {
        // WR-01: a malformed value clears the id rather than leaving the previous Play's id in
        // place - `setTraceId()` used to ignore it silently here, so an invalid mint kept
        // whatever the last Play had set.
        m_traceId.clear();
        return;
    }
    m_traceId = traceId;
}

void ControlPlaneClient::clearTraceId()
{
    QMutexLocker locker(&m_credentialMutex);
    m_traceId.clear();
}

QString ControlPlaneClient::traceId() const
{
    QMutexLocker locker(&m_credentialMutex);
    return m_traceId;
}

void ControlPlaneClient::clearTraceIdIfEquals(const QString& expected)
{
    if (expected.isEmpty()) {
        return;
    }
    QMutexLocker locker(&m_credentialMutex);
    if (m_traceId == expected) {
        m_traceId.clear();
    }
}

void ControlPlaneClient::setNetworkAccessManager(QNetworkAccessManager* manager)
{
    if (!manager || manager == m_network) {
        return;
    }
    m_network = manager;
    m_ownsNetwork = false;
}

void ControlPlaneClient::setStreamNetworkAccessManager(QNetworkAccessManager* manager)
{
    if (!manager || manager == m_streamNetwork) {
        return;
    }
    m_streamNetwork = manager;
    m_ownsStreamNetwork = false;
}

void ControlPlaneClient::moveToOwnThread()
{
    if (m_thread) {
        return;
    }

    // Upstream `Session::exec()` hijacks the calling thread to be the SDL main thread and
    // suspends all Qt processing until the stream is over (`session.cpp:1965-1966`). A
    // QNetworkAccessManager on the Qt main thread completes nothing for the whole session,
    // so it is given a thread with its own running event loop for the duration of the
    // stream. `this` moves with it, so its access manager and every QTimer its orchestrators
    // own live on the same thread and can fire.
    //
    // Deliberately *not* parented to `this`: `this` is destroyed during `stopOwnedThread()`'s
    // join, and a parented thread would be destroyed by that deletion and then deleted again by
    // the join. The thread is deleted by `stopOwnedThread()`, or by the destructor when nothing
    // called it.
    m_thread = new QThread;
    m_thread->setObjectName(QStringLiteral("seathub-control-plane"));
    moveToThread(m_thread);
    connect(m_thread, &QThread::finished, this, &QObject::deleteLater);
    m_thread->start();
}

void ControlPlaneClient::stopOwnedThread()
{
    // Callers check `onOwnThread()` first: false means this object was never moved and still
    // belongs to the calling thread, which is then the thread that has to delete it.
    QThread* thread = m_thread;
    if (thread == nullptr) {
        return;
    }

    // Cleared *before* the thread is stopped: `this` is destroyed during `wait()` below (see the
    // header), so no member may be read or written after the join, and the destructor must not
    // try to join a thread it no longer owns.
    m_thread = nullptr;

    // `moveToOwnThread()` installed `finished -> deleteLater`. `this` lives on that thread, so the
    // connection is direct and the deferred delete is posted to the worker's own queue; Qt then
    // flushes that queue as the thread unwinds (`QThreadPrivate::finish()`), on the worker thread
    // and inside the call below. That is the one and only destruction of this object, and it is
    // what makes lines that used to follow this join (a `moveToThread()`, a `delete`) illegal:
    // after `wait()` returns, `this` is gone. Nothing below touches it.
    thread->quit();
    thread->wait();
    delete thread;
}

// ---------------------------------------------------------------- transport

ControlPlaneClient::PairingCancellation ControlPlaneClient::send(
                             const QString& method, const QString& path, const QByteArray& body,
                             bool authenticated, Callback callback,
                             const QHash<QByteArray, QByteArray>& extraHeaders)
{
    // WR-01: the access token and the trace id are captured here, at call time, under the same
    // lock `setAccessToken`/`setTraceId`/`clearTraceId` take - not read from the member again once
    // this call is queued onto the owning thread. Before this fix both were read from the member
    // inside the queued lambda below, which for the trace id was a deliberate design (a
    // `setTraceId` racing the marshal was meant to still be picked up) but broke in exactly the
    // case that design didn't anticipate: `handleTeardownCompleted()` queues a
    // `postSessionQuality()` call and then calls `clearTraceId()` synchronously, on the facade
    // thread, a few lines later - the clear almost always wins the race against the still-queued
    // send, so the Play's own `/quality` POST went out with no `traceparent` at all. Capturing at
    // call time removes the race for both fields, and also removes a genuine data race:
    // `m_accessToken`/`m_traceId` were written from one thread (sign-in, sign-out, a fresh
    // `traceId`) while `send()` read them from another (the network thread) with no
    // synchronisation - a plain `QString` is not safe for that, and `clear()` could free the
    // buffer a concurrent `toUtf8()` was reading.
    QString accessToken;
    QString traceId;
    {
        QMutexLocker locker(&m_credentialMutex);
        accessToken = m_accessToken;
        traceId = m_traceId;
    }

    std::shared_ptr<PairingRequestState> pairing;
    PairingCancellation cancel;
    if (routeClassForPath(path) == QLatin1String("session-pairing")) {
        pairing = std::make_shared<PairingRequestState>();
        pairing->elapsed.start();
        const QPointer<ControlPlaneClient> guard(this);
        cancel = [guard, pairing]() {
            pairing->cancelled.store(true);
            if (guard) {
                QMetaObject::invokeMethod(guard, [pairing]() {
                    if (pairing->context) completePairing(pairing, ControlPlaneResult::aborted());
                }, Qt::QueuedConnection);
            }
        };
    }

    // Every public call funnels through here, and here is the one place that knows the
    // caller may be on a different thread than this object. A queued invocation makes the
    // access to `m_network` happen on the owning thread, which is what
    // QNetworkAccessManager requires.
    if (QThread::currentThread() != thread()) {
        QMetaObject::invokeMethod(
            this,
            [this, method, path, body, authenticated, accessToken, traceId, callback,
             extraHeaders, pairing]() {
                sendOnOwningThread(method, path, body, authenticated, accessToken, traceId,
                                   callback, extraHeaders, pairing);
            },
            Qt::QueuedConnection);
        return cancel;
    }

    sendOnOwningThread(method, path, body, authenticated, accessToken, traceId, callback,
                       extraHeaders, pairing);
    return cancel;
}

void ControlPlaneClient::sendOnOwningThread(const QString& method, const QString& path,
                                            const QByteArray& body, bool authenticated,
                                            const QString& accessToken, const QString& traceId,
                                            Callback callback,
                                            const QHash<QByteArray, QByteArray>& extraHeaders,
                                            std::shared_ptr<PairingRequestState> pairing)
{
    QUrl url(m_baseUrl + path);
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, seatHubUserAgent());

    if (!authenticated) {
        // The anonymous public-content read carries no identity. The two cookie controls govern
        // loading and saving cookies, so Qt's shared network access manager neither sends a stored
        // cookie nor stores one from this reply. Qt documents `AuthenticationReuseAttribute` as
        // suppressing cached Basic/Digest origin credentials; `Manual` turns all three off for this
        // one request, and the bearer below stays exactly as it was for authenticated calls.
        request.setAttribute(QNetworkRequest::CookieLoadControlAttribute,
                             QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::CookieSaveControlAttribute,
                             QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute,
                             QNetworkRequest::Manual);
    }

    if (authenticated && !accessToken.isEmpty()) {
        request.setRawHeader("Authorization", QByteArrayLiteral("Bearer ") + accessToken.toUtf8());
    }

    // D-27: one trace id per Play, on every request of it - the value captured at `send()`'s own
    // call time (WR-01), above. The span id is fresh per request (`00-<trace>-<span>-01`, W3C's
    // own form); the trace id is not.
    if (!traceId.isEmpty()) {
        request.setRawHeader("traceparent",
                             QByteArrayLiteral("00-") + traceId.toUtf8()
                                 + QByteArrayLiteral("-") + randomHex16().toUtf8()
                                 + QByteArrayLiteral("-01"));
    }

    for (auto it = extraHeaders.constBegin(); it != extraHeaders.constEnd(); ++it) {
        request.setRawHeader(it.key(), it.value());
    }

    if (pairing) {
        sendPairing(request, std::move(callback), std::move(pairing));
        return;
    }

    // V-REQ (ADR-0083 decision 1): every short REST call is bounded by an 8 s inactivity limit,
    // so a request on a connection that stopped answering fails instead of hanging. This is the
    // one place every short call funnels through; `openAccountStream()` builds its own request on
    // `m_streamNetwork` and deliberately leaves this unset.
    request.setTransferTimeout(path == QLatin1String("/health") ? kHealthRequestTimeoutMs
                                                                 : kShortRequestTimeoutMs);

    QNetworkReply* reply = nullptr;
    if (method == QLatin1String("GET")) {
        reply = m_network->get(request);
    }
    else {
        if (body.isEmpty()) {
            request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
            reply = m_network->post(request, QByteArrayLiteral("{}"));
        }
        else {
            request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
            reply = m_network->post(request, body);
        }
    }

    const QString routeClass = routeClassForPath(path);
    QElapsedTimer elapsed;
    elapsed.start();
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, callback, routeClass, elapsed]() {
                finishReply(reply, callback, routeClass, elapsed.elapsed());
            });
}

void ControlPlaneClient::sendPairing(QNetworkRequest request, Callback callback,
                                    std::shared_ptr<PairingRequestState> state)
{
    state->callback = std::move(callback);
    state->context = new QObject(this);
    const int remaining = kPairingBudgetMs - int(state->elapsed.elapsed());
    if (state->cancelled.load() || remaining <= 0) {
        completePairing(state, pairingTransportFailure());
        return;
    }
    auto* timer = new QTimer(state->context);
    timer->setTimerType(Qt::PreciseTimer);
    timer->setSingleShot(true);
    connect(timer, &QTimer::timeout, state->context, [state]() {
        completePairing(state, pairingTransportFailure());
    });
    timer->start(remaining);
    connect(state->context, &QObject::destroyed, [state]() {
        state->done = true;
        state->callback = {};
        state->nextCandidate = {};
        if (state->cancelLookup) {
            auto cancel = std::move(state->cancelLookup);
            cancel();
        }
    });

    const QUrl original = request.url();
    request.setPeerVerifyName(original.host());
    request.setRawHeader("Host", original.authority(QUrl::FullyEncoded | QUrl::RemoveUserInfo).toUtf8());
    // HTTP/2 discards Host and builds :authority from the numeric URL. HTTP/1 preserves Host.
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    request.setAttribute(QNetworkRequest::Http2DirectAttribute, false);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    request.setTransferTimeout(remaining);

    // Injected managers remain hermetic. An explicit DNS seam enables numeric routing in
    // deterministic fake tests, without unexpectedly resolving production names on the internet.
    const bool hermetic = !m_ownsNetwork && !m_pairingResolver;
    if (m_ownsNetwork) {
        state->network = new QNetworkAccessManager(state->context);
        state->network->setProxy(QNetworkProxy::NoProxy);
    }
    else state->network = m_network;

    const std::weak_ptr<PairingRequestState> weak = state;
    state->nextCandidate = [weak, request, hermetic]() mutable {
        auto current = weak.lock();
        if (!current || current->done || !current->context) return;
        if (current->cancelled.load() || current->elapsed.elapsed() >= kPairingBudgetMs
            || (!hermetic && current->candidates.isEmpty())) {
            completePairing(current, pairingTransportFailure());
            return;
        }
        QNetworkRequest candidate(request);
        if (!hermetic) {
            QUrl url = candidate.url();
            url.setHost(current->candidates.takeFirst().toString());
            candidate.setUrl(url);
        }
        auto* reply = current->network->get(candidate);
        current->reply = reply;
        if (!hermetic && !current->candidates.isEmpty()) {
            // Give another resolved IPv4 a fair share if this edge stalls, still within the
            // one outer DNS/connect/TLS/read budget. No IPv6 or fresh dual-stack retry.
            auto* candidateTimer = new QTimer(reply);
            candidateTimer->setSingleShot(true);
            candidateTimer->setTimerType(Qt::PreciseTimer);
            QObject::connect(candidateTimer, &QTimer::timeout, reply, &QNetworkReply::abort);
            candidateTimer->start(qMax(1, int(kPairingBudgetMs - current->elapsed.elapsed())
                                            / int(current->candidates.size() + 1)));
        }
        QObject::connect(reply, &QNetworkReply::finished, current->context,
                         [current, reply, hermetic]() {
            if (current->done || !current->context) return;
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const int error = int(reply->error());
            const bool failed = error != int(QNetworkReply::NoError)
                && (status == 0 || (error >= 1 && error <= 99));
            if (status >= 300 && status < 400) {
                completePairing(current, pairingTransportFailure());
            }
            else if (failed || status == 0) {
                current->reply.clear();
                reply->deleteLater();
                if (!hermetic && !current->candidates.isEmpty()) {
                    current->network->clearConnectionCache();
                    current->nextCandidate();
                }
                else completePairing(current, pairingTransportFailure());
            }
            else {
                completePairing(current, ControlPlaneClient::classify(status, reply->readAll()));
            }
        });
    };
    if (hermetic) {
        state->nextCandidate();
        return;
    }
    auto resolved = [state](const QHostInfo& info) {
        if (state->done || state->resolved || !state->context) return;
        state->resolved = true;
        if (state->cancelled.load() || info.error() != QHostInfo::NoError) {
            completePairing(state, pairingTransportFailure());
            return;
        }
        for (const auto& address : info.addresses()) {
            // Conversion alone would also accept mapped IPv6, which is not an IPv4 socket.
            if (address.protocol() == QAbstractSocket::IPv4Protocol
                && (address.toIPv4Address() & 0xf0000000U) != 0xf0000000U
                && !state->candidates.contains(address)) state->candidates.append(address);
        }
        state->nextCandidate();
    };
    PairingCancellation cancelLookup;
    if (m_pairingResolver) {
        cancelLookup = m_pairingResolver(original.host(), state->context, std::move(resolved));
    }
    else {
        const int id = QHostInfo::lookupHost(original.host(), state->context, std::move(resolved));
        cancelLookup = [id]() { QHostInfo::abortHostLookup(id); };
    }
    if (state->done) {
        if (cancelLookup) cancelLookup();
    }
    else state->cancelLookup = std::move(cancelLookup);
}

void ControlPlaneClient::finishReply(QNetworkReply* reply, Callback callback,
                                     const QString& routeClass, qint64 elapsedMs)
{
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray body = reply->readAll();
    const QNetworkReply::NetworkError networkError = reply->error();
    const QString networkErrorText = reply->errorString();
    const bool http2Used = reply->attribute(QNetworkRequest::Http2WasUsedAttribute).toBool();

    reply->deleteLater();

    ControlPlaneResult result = classify(status, body);

    // The transport never completed. That is statusCode 0 (an unreachable control plane, a DNS
    // failure, an inactivity timeout before any bytes), or a network-layer error (the 1-99 range)
    // on a transfer whose headers were already parsed. Qt retains the HTTP status once the headers
    // arrived, so a retained status says nothing about the body being complete: an inactivity
    // timeout while the body stalls, or a premature close, must still be reported here. Content
    // (201-299), protocol (301-399) and server (401-499) errors are the control plane's own
    // answers and stay ordinary HTTP failures. This is the D-33 case: a failure the caller can
    // choose to treat as non-fatal - not an exception and not a silent no-op.
    const int networkErrorCode = int(networkError);
    const bool transportFailure = networkError != QNetworkReply::NoError
        && (status == 0
            || (networkErrorCode >= int(QNetworkReply::ConnectionRefusedError)
                && networkErrorCode <= int(QNetworkReply::UnknownNetworkError)));
    if (transportFailure) {
        result.ok = false;
        result.statusCode = 0;
        result.error = networkErrorText;
        result.reference.clear();
        result.failure.clear();

        // V-REQ: the connection that stopped answering may still sit in the pool; drop it so the
        // next request opens a fresh connection instead of reusing the dead one.
        if (m_network) {
            m_network->clearConnectionCache();
        }
        m_connectionCacheClears.fetch_add(1);

        // ADR-0083 decision 11: one line per outage episode - the NetworkError value, the route
        // class (never a URL, an address, a session id or a token), the elapsed ms and whether
        // HTTP/2 was used. Cleared by the next reply that got a status.
        if (!m_transportFailureLoggedThisEpisode) {
            m_transportFailureLoggedThisEpisode = true;
            qCWarning(seathubControlPlane,
                      "control-plane transport failure: error=%d route=%s elapsedMs=%lld http2=%s",
                      int(networkError), qUtf8Printable(routeClass),
                      static_cast<long long>(elapsedMs), http2Used ? "yes" : "no");
        }

        emit transportFailed(networkErrorText);
    }
    else {
        // A reply that produced a status means the transport worked: the outage episode is over.
        m_transportFailureLoggedThisEpisode = false;
    }

    if (callback) {
        callback(result);
    }
}

// ---------------------------------------------------------------- calls

void ControlPlaneClient::login(const QString& identifier, const QString& password,
                               Callback callback)
{
    login(identifier, password, QString(), callback);
}

void ControlPlaneClient::login(const QString& identifier, const QString& password,
                               const QString& region, Callback callback)
{
    send(QStringLiteral("POST"), QStringLiteral("/api/auth/login"),
         buildLogin(identifier, password, region), false, callback);
}

void ControlPlaneClient::logout(Callback callback)
{
    send(QStringLiteral("POST"), QStringLiteral("/api/auth/logout"), QByteArray(), true, callback);
}

void ControlPlaneClient::fetchMe(Callback callback)
{
    send(QStringLiteral("GET"), QStringLiteral("/api/me"), QByteArray(), true, callback);
}

void ControlPlaneClient::fetchContact(Callback callback)
{
    send(QStringLiteral("GET"), QStringLiteral("/api/me/contact"), QByteArray(), true, callback);
}

void ControlPlaneClient::fetchTelemetry(Callback callback)
{
    send(QStringLiteral("GET"), QStringLiteral("/api/me/telemetry"), QByteArray(), true, callback);
}

void ControlPlaneClient::fetchWallet(Callback callback)
{
    send(QStringLiteral("GET"), QStringLiteral("/api/wallet"), QByteArray(), true, callback);
}

void ControlPlaneClient::fetchSessionList(const QString& cursor, int limit, Callback callback)
{
    send(QStringLiteral("GET"), listPath(QStringLiteral("/api/sessions"), limit, cursor),
         QByteArray(), true, callback);
}

void ControlPlaneClient::fetchWalletHistory(const QString& cursor, int limit, Callback callback)
{
    send(QStringLiteral("GET"), listPath(QStringLiteral("/api/wallet/history"), limit, cursor),
         QByteArray(), true, callback);
}

void ControlPlaneClient::fetchTopupNotices(const QString& cursor, int limit, Callback callback)
{
    send(QStringLiteral("GET"), listPath(QStringLiteral("/api/topup-notices"), limit, cursor),
         QByteArray(), true, callback);
}

void ControlPlaneClient::fetchUsage(Callback callback)
{
    send(QStringLiteral("GET"), QStringLiteral("/api/usage"), QByteArray(), true, callback);
}

void ControlPlaneClient::requestSession(Callback callback)
{
    requestSession(QString(), callback);
}

void ControlPlaneClient::requestSession(const QString& clientCertSha256, Callback callback)
{
    requestSession(clientCertSha256, QString(), callback);
}

void ControlPlaneClient::requestSession(const QString& clientCertSha256,
                                        const QString& idempotencyKey, Callback callback)
{
    // ADR-0062 decision 11: every Play press posts its own Idempotency-Key - a new uuid per press,
    // never shared between two presses. A repeat of the same press (A-LC: the Play that answered
    // the retryable `PREVIOUS_SESSION_ENDING`) is the caller's to make, with the SAME key it
    // named here; this client repeats nothing of its own. With no key named, one is minted.
    //
    // ADR-0074 X02: the body names the fingerprint of the client certificate this app pairs with
    // (empty -> `{}`, the pre-3.11.0 body), which is how the rig finds this customer's pairing.
    const QString key = idempotencyKey.isEmpty() ? newIdempotencyKey() : idempotencyKey;
    send(QStringLiteral("POST"), QStringLiteral("/api/sessions"),
         buildSessionCreate(clientCertSha256), true, callback,
         { { "Idempotency-Key", key.toUtf8() } });
}

void ControlPlaneClient::fetchSession(const QString& sessionId, Callback callback)
{
    send(QStringLiteral("GET"), QStringLiteral("/api/sessions/") + encodedPathSegment(sessionId),
         QByteArray(), true, callback);
}

ControlPlaneClient::PairingCancellation ControlPlaneClient::fetchSessionAuthorization(
    const QString& sessionId, Callback callback)
{
    // The session authorization: where to connect, what the CONNECT lease permits, and the
    // control-plane-issued pairing PIN (ADR-0034). Short-lived and scoped to this one
    // session; it never carries a Sunshine admin credential.
    return send(QStringLiteral("GET"), QStringLiteral("/api/sessions/") + encodedPathSegment(sessionId)
             + QStringLiteral("/pairing"),
         QByteArray(), true, callback);
}

QNetworkReply* ControlPlaneClient::openAccountStream()
{
    // D-35/T-06.4-45: captured under the same lock every other call reads the bearer under, and
    // handed to the caller only inside the request header - never as a value this method returns
    // or that crosses into `SseClient` any other way.
    QString accessToken;
    {
        QMutexLocker locker(&m_credentialMutex);
        accessToken = m_accessToken;
    }

    QUrl url(m_baseUrl + QStringLiteral("/api/stream"));
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, seatHubUserAgent());
    request.setRawHeader("Accept", "text/event-stream");
    if (!accessToken.isEmpty()) {
        request.setRawHeader("Authorization", QByteArrayLiteral("Bearer ") + accessToken.toUtf8());
    }
    // Deliberately no `setTransferTimeout()` - see this method's header comment: it would reset
    // on the server's own `: ping` keep-alive exactly like a genuinely live connection does, so
    // it detects only a dead TCP connection, never a hub whose dispatcher died. `SseClient` owns
    // the application-level L3 timer that actually covers that gap.
    // V39 (docs/spec/timing.md:201) applied to the push stream: never retrieve a pooled
    // connection. A connection opened while the API was restarting can deliver the response
    // headers and then hold the body past the V-L4 deadline (DEP-08 2026-11-29: 15.189 s,
    // http_status=200, helloed=false). -1 = neither retrieved from nor stored in the cache,
    // and closed when the request completes (Qt 6.3+, QNetworkRequest::
    // ConnectionCacheExpiryTimeoutSecondsAttribute).
    request.setAttribute(QNetworkRequest::ConnectionCacheExpiryTimeoutSecondsAttribute, -1);
    return m_streamNetwork->get(request);
}

void ControlPlaneClient::fetchAccountState(bool fallback, Callback callback)
{
    QHash<QByteArray, QByteArray> extraHeaders;
    if (fallback) {
        extraHeaders.insert("X-Stream-Fallback", "seathub");
    }
    send(QStringLiteral("GET"), QStringLiteral("/api/account-state"), QByteArray(), true, callback,
         extraHeaders);
}

void ControlPlaneClient::postLiveness(const QString& sessionId, const QString& state,
                                     const QString& errorCode, Callback callback)
{
    send(QStringLiteral("POST"), QStringLiteral("/api/sessions/") + encodedPathSegment(sessionId)
             + QStringLiteral("/liveness"),
         buildLiveness(state, errorCode), true, callback);
}

void ControlPlaneClient::setLivenessBeatObserver(std::function<void()> observer)
{
    QMutexLocker locker(&m_beatObserverMutex);
    m_beatObserver = std::move(observer);
}

void ControlPlaneClient::postLiveness(const QString& sessionId, const QJsonObject& payload,
                                     Callback callback)
{
    // ADR-0074 HI06: the existing beat is the stream-time checkpoint cadence. The function is
    // copied out and called with the lock released, so an observer that itself posts (the
    // checkpoint does) cannot deadlock against `setLivenessBeatObserver()`.
    std::function<void()> observer;
    {
        QMutexLocker locker(&m_beatObserverMutex);
        observer = m_beatObserver;
    }
    if (observer) {
        observer();
    }

    const QByteArray body =
        payload.isEmpty() ? QByteArray() : QJsonDocument(payload).toJson(QJsonDocument::Compact);
    send(QStringLiteral("POST"), QStringLiteral("/api/sessions/") + encodedPathSegment(sessionId)
             + QStringLiteral("/liveness"),
         body, true, callback);
}

void ControlPlaneClient::endSession(const QString& sessionId, bool failed, Callback callback)
{
    endSession(sessionId, failed, EndReport(), callback);
}

void ControlPlaneClient::endSession(const QString& sessionId, bool failed, const EndReport& report,
                                    Callback callback)
{
    send(QStringLiteral("POST"), QStringLiteral("/api/sessions/") + encodedPathSegment(sessionId)
             + QStringLiteral("/end"),
         buildEndRequest(failed, report), true, callback);
}

void ControlPlaneClient::endBeforeStream(const QString& sessionId, bool failed,
                                         const EndReport& report, Callback callback)
{
    send(QStringLiteral("POST"), QStringLiteral("/api/sessions/") + encodedPathSegment(sessionId)
             + QStringLiteral("/end-before-stream"),
         buildProtectedEndRequest(failed, report), true,
         [callback](const ControlPlaneResult& result) {
             if (!callback) {
                 return;
             }
             // E-02/CR-02: stamp the route the answer came from; the classifier is route-aware.
             ControlPlaneResult stamped = result;
             stamped.delivery = EndDelivery::Protected;
             callback(stamped);
         });
}

void ControlPlaneClient::endSessionWithDelivery(const QString& sessionId, bool failed,
                                                const EndReport& report, EndDelivery delivery,
                                                Callback callback)
{
    switch (delivery) {
    case EndDelivery::Protected:
        endBeforeStream(sessionId, failed, report, callback);
        return;
    case EndDelivery::Active:
        send(QStringLiteral("POST"), QStringLiteral("/api/sessions/") + encodedPathSegment(sessionId)
                 + QStringLiteral("/end"),
             buildActiveEndRequest(failed, report), true,
             [callback](const ControlPlaneResult& result) {
                 if (!callback) {
                     return;
                 }
                 ControlPlaneResult stamped = result;
                 stamped.delivery = EndDelivery::Active;
                 callback(stamped);
             });
        return;
    case EndDelivery::Legacy:
        break;
    case EndDelivery::WaitingRelease:
        // 08-27 T1 (WR-02): a recovered waiting seat's confirmed End hold posts `buildEndRequest`
        // to `/end` (never `/end-before-stream`, never `active_end_confirmed`) and stamps the route.
        send(QStringLiteral("POST"), QStringLiteral("/api/sessions/") + encodedPathSegment(sessionId)
                 + QStringLiteral("/end"),
             buildEndRequest(failed, report), true,
             [callback](const ControlPlaneResult& result) {
                 if (!callback) {
                     return;
                 }
                 ControlPlaneResult stamped = result;
                 stamped.delivery = EndDelivery::WaitingRelease;
                 callback(stamped);
             });
        return;
    }
    endSession(sessionId, failed, report, callback);
}

void ControlPlaneClient::cancelSession(const QString& sessionId, CancelCallback callback,
                                       bool bootCancelMinimumDisclosed)
{
    // ADR-0187 AD-1: a 404 here is not proof the session is over - the old server may not know the
    // route at all - so only the authoritative read may confirm it, and it must show a terminal
    // CANCELLED, or a COMPLETED the customer ended. Anything else keeps the strict record.
    const QString path = QStringLiteral("/api/sessions/") + encodedPathSegment(sessionId)
                         + QStringLiteral("/cancel");
    // Contract 3.65.0 (08-17, B7): every ordinary Cancel posts the same empty body as before; only
    // an explicitly recorded boot disclosure posts the one-marker object.
    QByteArray body;
    if (bootCancelMinimumDisclosed) {
        QJsonObject marker;
        marker.insert(QStringLiteral("boot_cancel_minimum_disclosed"), true);
        body = QJsonDocument(marker).toJson(QJsonDocument::Compact);
    }
    send(QStringLiteral("POST"), path, body, true,
         [this, sessionId, callback](const ControlPlaneResult& result) {
             if (!callback) {
                 return;
             }
             if (result.wasAborted || result.statusCode == 0) {
                 callback(CancelOutcome::Unconfirmed);
                 return;
             }
             if (result.statusCode == 409) {
                 // ADR-0187 AD-1 / E-02: only the server's canonical Error proves the session
                 // became ACTIVE first. A bare/intermediary or malformed 409 keeps the strict
                 // record unconfirmed; it never opens the End question on a guess.
                 callback(isCanonicalErrorEnvelope(result)
                              ? CancelOutcome::CancelLostToActive
                              : CancelOutcome::Unconfirmed);
                 return;
             }
             if (result.statusCode >= 200 && result.statusCode < 300) {
                 callback(CancelOutcome::Confirmed);
                 return;
             }
             if (result.statusCode != 404) {
                 callback(CancelOutcome::Unconfirmed);
                 return;
             }
             fetchSession(sessionId, [callback](const ControlPlaneResult& read) {
                 const QString state = read.body.value(QStringLiteral("state")).toString();
                 const QString endReason =
                     read.body.value(QStringLiteral("end_reason")).toString();
                 const bool terminal =
                     read.statusCode == 200
                     && (state == QLatin1String("CANCELLED")
                         || (state == QLatin1String("COMPLETED")
                             && endReason == QLatin1String("CUSTOMER_ENDED")));
                 callback(terminal ? CancelOutcome::Confirmed : CancelOutcome::Unconfirmed);
             });
         });
}

void ControlPlaneClient::endHold(const QString& holdId, EndHoldCallback callback,
                                 bool cancelMinimumDisclosed)
{
    // ADR-0187 AD-2: only the hold route. Ending the hold never ends a session and never releases
    // anything but the hold itself. Contract 3.67.0 (ADR-0211 item 4b): the disclosed consent body
    // is the one optional marker; the ordinary End hold stays bodyless.
    const QString path = QStringLiteral("/api/holds/") + encodedPathSegment(holdId)
                         + QStringLiteral("/end");
    QByteArray body;
    if (cancelMinimumDisclosed) {
        QJsonObject marker;
        marker.insert(QStringLiteral("cancel_minimum_disclosed"), true);
        body = QJsonDocument(marker).toJson(QJsonDocument::Compact);
    }
    send(QStringLiteral("POST"), path, body, true,
         [callback](const ControlPlaneResult& result) {
             if (!callback) {
                 return;
             }
             const QString error = result.error;
             const QString reference = result.reference;
             if (result.wasAborted || result.statusCode == 0) {
                 callback(EndHoldOutcome::Failed, error, reference);
             }
             else if (result.statusCode == 204 || (result.statusCode >= 200 && result.statusCode < 300)) {
                 callback(EndHoldOutcome::Ended, error, reference);
             }
             else if (result.statusCode == 404) {
                 callback(EndHoldOutcome::NotFound, error, reference);
             }
             else if (result.statusCode == 409) {
                 callback(EndHoldOutcome::Busy, error, reference);
             }
             else {
                 callback(EndHoldOutcome::Failed, error, reference);
             }
         });
}

void ControlPlaneClient::seatHold(const QString& sessionId, int minutes, SeatHoldCallback callback)
{
    // 3.59.0/ADR-0203 AD-8: the seat-hold route takes the customer's own length in the closed
    // `SeatHoldRequest` and answers with the session read. The callback reads the body itself, so the
    // facade can apply the seat the server kept rather than the one it asked for.
    const QString path = QStringLiteral("/api/sessions/") + encodedPathSegment(sessionId)
                         + QStringLiteral("/seat-hold");
    send(QStringLiteral("POST"), path, buildSeatHoldRequest(minutes), true,
         [callback](const ControlPlaneResult& result) {
             if (!callback) {
                 return;
             }
             callback(result);
         });
}

QByteArray ControlPlaneClient::buildSeatHoldRequest(int minutes)
{
    // Only the four lengths the contract names: 10, 30 and 60 the numbers, everything else the
    // string `no_limit` (which is the only other closed member).
    QJsonObject body;
    if (minutes == 10 || minutes == 30 || minutes == 60) {
        body.insert(QStringLiteral("minutes"), minutes);
    }
    else {
        body.insert(QStringLiteral("minutes"), QStringLiteral("no_limit"));
    }
    return QJsonDocument(body).toJson(QJsonDocument::Compact);
}

void ControlPlaneClient::resumeHold(const QString& holdId, const QString& clientCertSha256,
                                    const QString& key, ResumeCallback callback)
{
    // ADR-0187 amendment (04-30) / ADR-0074 X02: Resume creates a session, so it names the same
    // client-certificate fingerprint Play names. Without it `sessions.client_cert_sha256` stayed
    // NULL, the hold that followed had no warm renter, and the rig refused the next Resume's PIN
    // with `no_fingerprint`. Empty or malformed sends `{}`, as Play does, never a 422.
    const QString path = QStringLiteral("/api/holds/") + encodedPathSegment(holdId)
                         + QStringLiteral("/resume");
    QHash<QByteArray, QByteArray> headers;
    headers.insert(QByteArrayLiteral("Idempotency-Key"), key.toUtf8());
    send(QStringLiteral("POST"), path, buildSessionCreate(clientCertSha256), true,
         [callback](const ControlPlaneResult& result) {
             if (!callback) {
                 return;
             }
             const QString error = result.error;
             const QString reference = result.reference;
             const int status = result.statusCode;
             if (result.wasAborted || result.statusCode == 0) {
                 callback(ResumeOutcome::Failed, QString(), error, reference, status, result);
                 return;
             }
             if (result.statusCode == 201) {
                 SessionInfo session;
                 SessionInfo::parse(result.body, &session);
                 callback(ResumeOutcome::Resumed, session.id, error, reference, status, result);
                 return;
             }
             if (result.statusCode == 402) {
                 callback(ResumeOutcome::RefusedBalance, QString(), error, reference, status, result);
                 return;
             }
             if (result.statusCode == 422) {
                 callback(ResumeOutcome::InvalidKey, QString(), error, reference, status, result);
                 return;
             }
             if (result.statusCode == 404) {
                 callback(ResumeOutcome::HoldExpired, QString(), error, reference, status, result);
                 return;
             }
             if (result.statusCode == 409) {
                 const QString failure = result.failure;
                 if (failure == QLatin1String("hold_expired")) {
                     callback(ResumeOutcome::HoldExpired, QString(), error, reference, status, result);
                 }
                 else if (failure == QLatin1String("user_has_nonterminal_session")) {
                     callback(ResumeOutcome::UserHasSession, QString(), error, reference, status, result);
                 }
                 else if (failure == QLatin1String("previous_session_ending")) {
                     callback(ResumeOutcome::PreviousEnding, QString(), error, reference, status, result);
                 }
                 else if (failure == QLatin1String("idempotency_key_conflict")) {
                     callback(ResumeOutcome::KeyConflict, QString(), error, reference, status, result);
                 }
                 else if (failure == QLatin1String("hold_busy")) {
                     callback(ResumeOutcome::HoldBusy, QString(), error, reference, status, result);
                 }
                 else {
                     // An unknown (or missing) `failure` is a refusal showing the server's own
                     // sentence: only `hold_busy` may wait, or a new server word would strand Home
                     // in an endless repeat (04-30 T8, review CR-01).
                     callback(ResumeOutcome::Refused, QString(), error, reference, status, result);
                 }
                 return;
             }
             callback(ResumeOutcome::Failed, QString(), error, reference, status, result);
         }, headers);
}

void ControlPlaneClient::postSessionQuality(const QString& sessionId, const QJsonObject& report,
                                            Callback callback)
{
    // ADR-0107: a quality report is a covered upload, asked at the moment of sending. Off or no
    // choice recorded reports "never reached the network" so the caller keeps the report.
    if (!ReportingConsent::coveredUploadsAllowed()) {
        if (callback) {
            callback(ControlPlaneResult::aborted());
        }
        return;
    }
    const QByteArray body = QJsonDocument(report).toJson(QJsonDocument::Compact);
    send(QStringLiteral("POST"), QStringLiteral("/api/sessions/") + encodedPathSegment(sessionId)
             + QStringLiteral("/quality"),
         body, true, callback);
}

void ControlPlaneClient::postEvidence(const QString& sessionId, const QByteArray& body,
                                      Callback callback)
{
    send(QStringLiteral("POST"), QStringLiteral("/api/sessions/") + encodedPathSegment(sessionId)
             + QStringLiteral("/evidence"),
         body, true, callback);
}

void ControlPlaneClient::checkHealth(Callback callback)
{
    send(QStringLiteral("GET"), QStringLiteral("/health"), QByteArray(), false, callback);
}

void ControlPlaneClient::fetchPublicContent(Callback callback)
{
    // Anonymous on purpose: the public content route carries no credential, so a signed-out
    // surface and a signed-in Home read the same answer and no token can ride over it. Nothing
    // is stored: the route answers `no-store`, and every call is a fresh read.
    send(QStringLiteral("GET"), QStringLiteral("/api/content"), QByteArray(), false, callback);
}

void ControlPlaneClient::postStreamTime(const QString& sessionId, int segmentNo, qint64 deliveredMs,
                                        bool closed, Callback callback)
{
    // Always authenticated: the customer token is what binds the report to its own session (the
    // server answers 404 for another customer's), and `encodedPathSegment()` keeps the id one
    // path segment, so it cannot retarget the route.
    send(QStringLiteral("POST"), QStringLiteral("/api/sessions/") + encodedPathSegment(sessionId)
             + QStringLiteral("/stream-time"),
         buildStreamTimeReport(segmentNo, deliveredMs, closed), true, callback);
}
