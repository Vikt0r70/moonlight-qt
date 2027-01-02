#include "seathub_client.h"

#include "port_test_relay.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QDateTime>
#include <QCoreApplication>
#include <QAbstractNativeEventFilter>
#include <QDesktopServices>
#include <QDir>
#include <QLoggingCategory>
#include <QNetworkInformation>
#include <QRandomGenerator>
#include <QSettings>
#include <QUuid>
#include <QStringList>
#include <QThread>
#include <QWindow>

#include <chrono>

#include <SDL.h>

#include "agent_config.h"
#include "countries.h"
#include "duration_text.h"
#include "engine_termination.h"
#include "log_shipper.h"
#include "log_tee.h"
#include "osd_compositor.h"
#include "quality_outbox.h"
#include "region.h"
#include "reporting_consent.h"
#include "session_lifecycle.h"
#include "engine_session.h"
#include "end_choice_dialog.h"
#include "end_choice_trigger.h"
#include "settings_bridge.h"
#include "stream_record.h"
#include "stream_stats.h"
#include "telemetry.h"
#include "update_retry_state.h"
#include "update_feed_client.h"
#include "seathub_version.h"
#include "web_origin.h"

// The production pairing handshake and the host record it resolves. Included here and nowhere
// else: these are the translation units that reach into `app/backend/`, which is how the rest of
// `app/seathub/` stays free of upstream includes (and how the seam stays testable with no engine
// in the test binary).
#include "pairing_handshake.h"

#ifdef Q_OS_WIN
#include <windows.h>
#include <windowsx.h>
#pragma comment(lib, "user32.lib")
#endif

// CR-07: the engine's Windows connection wait pumps Qt events with ExcludeUserInputEvents, so Qt
// sets a real Stop click/key aside before any Qt native event filter sees it. A thread-local
// WH_GETMESSAGE hook (installed on the GUI thread only for the blocking start) sees the message
// while PeekMessage retrieves it and swallows it. Mouse coordinates in the MSG are physical
// pixels; the QML rectangle is logical, so compare after applying the window's devicePixelRatio.
#ifdef Q_OS_WIN
static thread_local class StartupInputFilter* g_activeStartupInputFilter = nullptr;
#endif

class StartupInputFilter : public QObject
{
public:
    explicit StartupInputFilter(SeatHubClient* client, QObject* parent = nullptr)
        : QObject(parent), m_client(client)
    {
    }

    ~StartupInputFilter() override
    {
        uninstall();
    }

    bool install()
    {
#ifdef Q_OS_WIN
        if (m_hook) {
            return true;
        }
        if (!m_client) {
            return false;
        }
        resetConsumedPresses();
        g_activeStartupInputFilter = this;
        m_hook = SetWindowsHookExW(WH_GETMESSAGE, &StartupInputFilter::getMessageProc, nullptr,
                                   GetCurrentThreadId());
        if (!m_hook) {
            g_activeStartupInputFilter = nullptr;
            return false;
        }
        return true;
#else
        return false;
#endif
    }

    void uninstall()
    {
#ifdef Q_OS_WIN
        resetConsumedPresses();
        if (m_hook) {
            UnhookWindowsHookEx(m_hook);
            m_hook = nullptr;
        }
        if (g_activeStartupInputFilter == this) {
            g_activeStartupInputFilter = nullptr;
        }
#endif
    }

private:
#ifdef Q_OS_WIN
    void resetConsumedPresses()
    {
        m_mouseDownConsumed = false;
        m_returnDownConsumed = false;
        m_spaceDownConsumed = false;
    }

    static LRESULT CALLBACK getMessageProc(int code, WPARAM wParam, LPARAM lParam)
    {
        StartupInputFilter* filter = g_activeStartupInputFilter;
        if (code == HC_ACTION && filter) {
            MSG* msg = reinterpret_cast<MSG*>(lParam);
            if (msg && filter->handleMessage(msg)) {
                // WH_GETMESSAGE cannot remove a message by returning non-zero: PeekMessage still
                // returns it. Replace it with WM_NULL so Qt never sees or queues the Stop input.
                msg->message = WM_NULL;
            }
        }
        return CallNextHookEx(nullptr, code, wParam, lParam);
    }

    bool handleMessage(MSG* msg)
    {
        if (!m_client || !msg
            || !m_client->startupInputBelongsToHostWindow(
                reinterpret_cast<quintptr>(msg->hwnd))) {
            return false;
        }
        // Consume only the release matching a press this hook swallowed. A release whose press
        // reached Qt must pass through, and a swallowed press must not leave an orphan release.
        if (msg->message == WM_LBUTTONUP) {
            if (m_mouseDownConsumed) {
                m_mouseDownConsumed = false;
                return true;
            }
            return false;
        }
        if (msg->message == WM_KEYUP) {
            if (msg->wParam == VK_RETURN && m_returnDownConsumed) {
                m_returnDownConsumed = false;
                return true;
            }
            if (msg->wParam == VK_SPACE && m_spaceDownConsumed) {
                m_spaceDownConsumed = false;
                return true;
            }
            return false;
        }
        if (msg->message == WM_KEYDOWN) {
            if (msg->wParam == VK_RETURN && m_returnDownConsumed) {
                return true;
            }
            if (msg->wParam == VK_SPACE && m_spaceDownConsumed) {
                return true;
            }
        }
        if (!m_client->startupStopArmed()) {
            return false;
        }
        if (msg->message == WM_LBUTTONDOWN) {
            qreal dpr = m_client->m_reconnectStopScaleOverride;
            if (dpr <= 0.0 && m_client->m_hostWindow) {
                dpr = m_client->m_hostWindow->devicePixelRatio();
            }
            if (dpr <= 0.0) {
                dpr = 1.0;
            }
            const QRectF logical = m_client->m_reconnectStopRect;
            const QRectF physical(logical.x() * dpr, logical.y() * dpr,
                                  logical.width() * dpr, logical.height() * dpr);
            const QPointF point(GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam));
            if (physical.contains(point)) {
                m_mouseDownConsumed = true;
                m_client->requestStopDuringStartup();
                return true;
            }
            m_mouseDownConsumed = false;
            return false;
        }
        if (msg->message == WM_KEYDOWN
            && (msg->wParam == VK_RETURN || msg->wParam == VK_SPACE)) {
            if (m_client->reconnectStopFocused()) {
                if (msg->wParam == VK_RETURN) {
                    m_returnDownConsumed = true;
                } else {
                    m_spaceDownConsumed = true;
                }
                m_client->requestStopDuringStartup();
                return true;
            }
        }
        return false;
    }

    HHOOK m_hook = nullptr;
    bool m_mouseDownConsumed = false;
    bool m_returnDownConsumed = false;
    bool m_spaceDownConsumed = false;
#endif
    QPointer<SeatHubClient> m_client;
};

// `<SDL.h>` above is here for `SDL_Surface` and `SDL_FreeSurface` alone. The engine type itself is
// no longer named in this file: the HUD's publisher reaches the engine through the session object
// the lifecycle is driving, so `Session` appears exactly once in the fork - in
// `moonlight_engine_session.cpp` - and the publish path is assertable with a fake in its place.

Q_LOGGING_CATEGORY(seathubClient, "seathub.client")

namespace {

// appState values (D-35). QML switches views on these; they are part of the facade's
// contract, not an implementation detail.
const char* kStateRestoring = "restoring";
const char* kStateSignedOut = "signed_out";
const char* kStateBlocked = "blocked";
const char* kStateHome = "home";
const char* kStateConnecting = "connecting";
const char* kStateStreaming = "streaming";
/// The stream was lost and RentaPC is looking for the PC again. It counts as streaming for
/// everything that must not happen during a stream (settings writes, the updater).
const char* kStateReconnecting = "reconnecting";
const char* kStateError = "error";
// Widening the frozen wording requires an ADR-0070 amendment and a version bump.
constexpr int kDiagnosticsNoticeVersion = 1;

// Play-repeat pace (the same 1 s growing x1.6 with up to 20% jitter to a 5 s cap the retired
// reconnect loop used; ADR-0090 withdrew only the reconnect loop).
const int kPlayRepeatInitialBackoffMs = 1000;
const int kPlayRepeatMaxBackoffMs = 5000;

// V-OUTBOX (`timing.md` V42): the saved End is re-sent at once, then 1 s doubling with up to 20%
// jitter to a 10 s cap.
const int kEndOutboxInitialBackoffMs = 1000;
const int kEndOutboxMaxBackoffMs = 10000;

// A-ID: the server answers a login that matches nobody with this sentence (`NO_ACCOUNT`,
// `docs/spec/copy.md` § Sign in), as `kind` `account.login.no_account`. The screen offers `Create
// an account on the website` for it (C-SIGNIN).
const char* kNoAccountSentence = "No account uses that email or phone.";
const char* kNoAccountKind = "account.login.no_account";
// `docs/spec/copy.md` § Sign in: said before anything is sent. The screen checks both first; the
// facade repeats them so no caller can spend a round trip on an empty field.
const char* kIdentifierMissing = "Enter your email or phone number.";
const char* kPasswordMissing = "Enter your password.";
// `docs/spec/copy.md` § Signup code errors: "When the server cannot be reached at all". Shown by
// every sign-in step when the request never reached the control plane.
const char* kOfflineSentence = "We couldn't reach RentaPC. Try again in a moment.";

// homeStatus values (audit F1). Five states of the one home view, from `screens.md` §23 and the
// copy deck: the populated state, the named loading state, the "no rig" empty state, the offline
// state and the server's own refusal, shown in its own words.
const char* kHomeReady = "ready";
const char* kHomeChecking = "checking";
const char* kHomeBusy = "busy";
const char* kHomeOffline = "offline";
const char* kHomeEnding = "ending";
// C-SAMEPLAY: a Play that answered `PREVIOUS_SESSION_ENDING` is being repeated.
const char* kHomePreviousEnding = "previous_ending";
const char* kHomeRefused = "refused";

// `docs/spec/copy.md` §Play flow: the three customer-visible stage lines (`screens.md` §24). The
// engine's own stage names (`LiGetStageName()`, e.g. "RTSP handshake") are internal and are never
// shown: the engine reaching any of its stages only says that the second stage is under way.
const char* kStagePreparingRig = "Preparing the rig";
const char* kStagePreparingStream = "Preparing the stream";
const char* kStageStreaming = "Streaming";

const int kStageRig = 1;
const int kStageStream = 2;
const int kStageStreamingNow = 3;

// The line of connecting stage `stage` (1 to 3), or empty for anything else.
QString stageLine(int stage)
{
    switch (stage) {
    case kStageRig:
        return QString::fromLatin1(kStagePreparingRig);
    case kStageStream:
        return QString::fromLatin1(kStagePreparingStream);
    case kStageStreamingNow:
        return QString::fromLatin1(kStageStreaming);
    default:
        return QString();
    }
}

// `docs/spec/copy.md:666-669` (CUST-21, ADR-0171), verbatim: the live queue place in both approved
// scripts. `%1` is the server's own one-based `Session.queue_place`; the client never computes,
// caches or orders it, and never names the queue's length or another customer's place.
const char* kQueuePlaceLine = "You are number %1 in line.";
const char* kQueuePlaceLineArabic = "أنت رقم %1 في قائمة الانتظار.";

// The connecting stage a session state belongs to, from the states `docs/spec/state-machines.md`
// lists: the rig is being found and prepared (stage 1), the rig is ready and this client pairs and
// starts the engine (stage 2), or the stream is running (stage 3). Every other state - a session that
// is ending or over, or a value this client does not know - belongs to no stage, so it moves nothing:
// what the customer reads is never a guess.
int connectStageForState(const QString& state)
{
    if (state == QLatin1String("REQUESTED") || state == QLatin1String("ALLOCATED")
            || state == QLatin1String("PREPARING")) {
        return kStageRig;
    }
    if (state == QLatin1String("READY")) {
        return kStageStream;
    }
    if (state == QLatin1String("ACTIVE")) {
        return kStageStreamingNow;
    }
    return 0;
}

// `docs/spec/copy.md` §Session end reasons, verbatim. The left column of the table is the
// internal key and never reaches a customer; these are the right column, which is what the home
// screen renders after a session ends (audit E10). `%1` is the session's real `minutes_billed` -
// copy.md: "the client substitutes the session's real `minutes_billed`".
// `CUSTOMER_ENDED` is keyed by the end presentation (ADR-0096), never an unconditional claim of who
// ended the session: copy.md's `unknown` line is the default, `connection_lost` and `cancelled` are
// derived from what this client observed.
const char* kEndCustomerEnded = "The session ended. Unused minutes stay in your account.";
const char* kEndCustomerEndedConnectionLost =
    "The connection to the rig was lost, so the session ended. You were charged for %1.";
const char* kEndCustomerEndedCancelled = "Cancelled. You were not charged.";
const char* kEndConnectFailed = "The stream didn't start. You were not charged.";
const char* kEndHostLost =
    "We lost contact with this rig, so the session ended. You were charged for %1.";
const char* kEndClientSilent =
    "We lost contact with your device, so the session ended. You were charged for %1.";
const char* kEndConnectTimeout =
    "You didn't start streaming in time, so the session was released. You were not charged.";
const char* kEndReadinessTimeout = "This rig didn't come back in time. You were not charged.";
const char* kEndGraceExpired =
    "We couldn't reconnect, so the session ended. You were charged for %1.";
// 06.1's ADR (D-03/copy.md §Reconnect and §Session end reasons): the sixth disconnect after five
// successful reconnects, and a client the server never heard from before the stream started.
const char* kEndReconnectLimit =
    "Your connection dropped too many times, so the session ended. You were charged for %1.";
const char* kEndClientAbsent =
    "We lost contact with your device before the stream started. You were not charged.";
const char* kEndOwnerReservation =
    "The rig's owner reserved it, so the session ended. You were charged for %1.";
const char* kEndBalanceExhausted = "Your balance ran out, so the session ended.";
const char* kEndTeardownTimeout =
    "Something went wrong ending this session, so we closed it. You were charged for the minutes "
    "you used.";
const char* kEndOperatorForced = "Support ended this session. You were charged for %1.";
// C-SAMEPLAY (`copy.md` §Session end reasons): the customer's own Play ended the held session.
const char* kEndReplacedByPlay = "Ended by your new Play. You were charged for %1.";
// v2.0 03-06 (REQ-CUST01, ADR-0147; copy.md rows 651-656): the wait outcomes. The sentences are
// proven byte-equal to docs/spec/fixtures/outcomes/startup-outcomes.json by tst_facade_wiring.
const char* kEndRigResetFailed =
    "Your PC had a problem, and no other free PC is available right now. You were not charged. "
    "Contact support.";
const char* kEndStartupUnavailable =
    "We can't start a PC right now. Please try again later. You were not charged.";
const char* kEndOperatorRemovedWait = "Our team cancelled your request for a PC. You were not charged.";

// The Arabic line of the same rows, shown under the English one on the same screen (ADR-0043:
// one non-mirrored layout carries both). Each sentence is split across source lines for width
// only; the literal text is copy.md's cell exactly, and the test compares the two byte-for-byte.
QString arabicEndReasonSentence(const QString& endReason)
{
    if (endReason == QLatin1String("RIG_RESET_FAILED")) {
        return QStringLiteral(
            "حدثت مشكلة في جهاز "
            "الكمبيوتر، ولا يوجد "
            "جهاز آخر متاح حاليًا. "
            "لم يتم خصم أي مبلغ منك. "
            "يرجى التواصل مع الدعم.");
    }
    if (endReason == QLatin1String("STARTUP_UNAVAILABLE")) {
        return QStringLiteral(
            "لا يمكننا تشغيل جهاز "
            "كمبيوتر حاليًا. "
            "يرجى المحاولة لاحقًا. "
            "لم يتم خصم أي مبلغ منك.");
    }
    if (endReason == QLatin1String("OPERATOR_REMOVED_WAIT")) {
        return QStringLiteral(
            "ألغى فريقنا طلبك "
            "للحصول على جهاز. "
            "لم يتم خصم أي مبلغ منك.");
    }
    return QString();
}

// 3.60.0/ADR-0203 AD-5/AD-6: the Arabic line of a `PLAY_COOLDOWN` refusal. The body carries one
// English sentence, the how-long, and no cause key, so the cause is read from that sentence - the
// queue block is the only row that starts `Too many stops` (`copy.md` § Play flow, the three
// `PLAY_COOLDOWN` rows) - and `{n}` from `retry_after_seconds`, in the same unit the server's own
// sentence used. This fills the deck's sentence and nothing else: no countdown, no rate, no cap
// computed here (T-08-14).
QString arabicPlayCooldownSentence(const QString& english, int retryAfterSeconds)
{
    const bool queueBlock = english.startsWith(QLatin1String("Too many stops"));
    const bool inMinutes = retryAfterSeconds >= 60;
    const int count = inMinutes ? (retryAfterSeconds + 59) / 60 : retryAfterSeconds;
    const QString unit = inMinutes ? QStringLiteral("دقيقة") : QStringLiteral("ثانية");
    if (queueBlock) {
        return QStringLiteral("أوقفت الطلب مرات كثيرة متتالية. يمكنك البدء مرة أخرى خلال %1 %2.")
            .arg(count)
            .arg(unit);
    }
    return QStringLiteral("يمكنك البدء مرة أخرى خلال %1 %2.")
        .arg(count)
        .arg(unit);
}

// The four lengths the seat-hold popup offers, in the copy deck's own words (`copy.md` § Play
// flow). `minutes` 0 is the deck's `No limit`. Arabic plural: 3-10 takes the plural, 11 and above
// the singular, so 10 reads «دقائق» and 30 «دقيقة»; an hour is its own word.
QString seatHoldLengthText(int minutes, bool noLimit, bool arabic)
{
    if (noLimit) {
        return arabic ? QStringLiteral("بلا حد") : QStringLiteral("No limit");
    }
    if (minutes == 60) {
        return arabic ? QStringLiteral("ساعة واحدة") : QStringLiteral("1 hour");
    }
    if (arabic) {
        return minutes == 10 ? QStringLiteral("10 دقائق")
                             : QStringLiteral("%1 دقيقة").arg(minutes);
    }
    return QStringLiteral("%1 minutes").arg(minutes);
}

// Every number with a unit is mono (copy.md §5), and the end-reason sentences are rendered as
// `Text.StyledText`, so the minute count is wrapped in the mono family. The family name is the
// `fontMonoDefault` token; C++ cannot read `Tokens.qml`, and `hud_overlay.cpp` requests the same
// family by name for the same reason.
//
// The phrase is the whole `{minutes}` of `copy.md`: the count and its unit, `1 minute` in the
// singular and `N minutes` otherwise (every `You were charged for {minutes}.` sentence).
QString minutesPhrase(int minutesBilled, bool styled)
{
    const QString unit = minutesBilled == 1 ? QStringLiteral("minute") : QStringLiteral("minutes");
    const QString count = styled
        ? QStringLiteral("<font face=\"Geist Mono\">%1</font>").arg(minutesBilled)
        : QString::number(minutesBilled);
    return count + QLatin1Char(' ') + unit;
}

// `docs/spec/copy.md` §Session end reasons -> the sentence the customer reads. Returns an empty
// string for a reason the deck has no line for: `SESSION_LOST`, `LEASE_GUARD_LOST` and
// `RECONNECT_LIMIT` are documented to "fall back to the client's generic ended-session string",
// which copy.md never spells out - showing nothing is honest, inventing the sentence is not.
QString endReasonSentence(const QString& endReason, int minutesBilled, bool styled = true,
                          const QString& presentation = QString())
{
    struct ReasonLine {
        const char* reason;
        const char* sentence;
    };
    static const ReasonLine kLines[] = {
        { "CUSTOMER_ENDED", kEndCustomerEnded },
        { "CONNECT_FAILED", kEndConnectFailed },
        { "HOST_LOST", kEndHostLost },
        { "CLIENT_SILENT", kEndClientSilent },
        { "CONNECT_TIMEOUT", kEndConnectTimeout },
        { "READINESS_TIMEOUT", kEndReadinessTimeout },
        // copy.md: MODE_BOOT_TIMEOUT is "the same line as READINESS_TIMEOUT above".
        { "MODE_BOOT_TIMEOUT", kEndReadinessTimeout },
        { "GRACE_EXPIRED", kEndGraceExpired },
        { "RECONNECT_LIMIT", kEndReconnectLimit },
        { "CLIENT_ABSENT", kEndClientAbsent },
        { "OWNER_RESERVATION", kEndOwnerReservation },
        { "BALANCE_EXHAUSTED", kEndBalanceExhausted },
        { "TEARDOWN_TIMEOUT", kEndTeardownTimeout },
        { "OPERATOR_FORCED", kEndOperatorForced },
        { "REPLACED_BY_PLAY", kEndReplacedByPlay },
        { "RIG_RESET_FAILED", kEndRigResetFailed },
        { "STARTUP_UNAVAILABLE", kEndStartupUnavailable },
        { "OPERATOR_REMOVED_WAIT", kEndOperatorRemovedWait },
    };

    for (const ReasonLine& line : kLines) {
        if (endReason == QLatin1String(line.reason)) {
            const char* text = line.sentence;
            if (endReason == QLatin1String("CUSTOMER_ENDED")) {
                if (presentation == QLatin1String("connection_lost")) {
                    text = kEndCustomerEndedConnectionLost;
                }
                else if (presentation == QLatin1String("cancelled")) {
                    text = kEndCustomerEndedCancelled;
                }
            }
            QString sentence = QString::fromUtf8(text);
            if (sentence.contains(QLatin1String("%1"))) {
                sentence = sentence.arg(minutesPhrase(minutesBilled, styled));
            }
            return sentence;
        }
    }

    if (!endReason.isEmpty()) {
        qCWarning(seathubClient) << "no copy.md sentence for end reason" << endReason;
    }
    return QString();
}

// The HUD's publisher: the one place the SeatHub HUD reaches the engine's video output (ADR-0045).
//
// It composites through the overlay path the engine already has - `D3D11VARenderer::renderFrame()`
// draws the overlays into the stream's own swapchain immediately before `Present()` - so the HUD
// costs no second window and no second swapchain, and STREAM-01 holds by construction.
//
// It reaches the engine through the session object the lifecycle is driving, not through the
// engine's `Session::get()` global. That global is null on every path that is not a running engine
// session, so a publisher built on it silently did nothing whenever the session was a fake or had
// already been torn down - which, before the Plan 03-06 fix, was always, because no engine session
// was ever attached.
//
// Ownership (ADR-0045): a non-null surface is never the caller's afterwards. With a session
// attached the engine takes it in every case - it keeps an accepted one and frees a refused one -
// so nothing here releases anything. With no session there is no swapchain to composite into and no
// engine to take it, so it is released here and the HUD is told the publish did not land. That
// second branch is why this asks whether a session is attached at all rather than relying on the
// lifecycle's `false`: the two answers differ in what happens to the surface.
bool publishHudSurface(SessionLifecycle* lifecycle, SDL_Surface* surface)
{
    if (lifecycle == nullptr || lifecycle->upstreamSession() == nullptr) {
        // No active session to composite into: nothing is streaming, or the session already tore
        // down.
        if (surface != nullptr) {
            SDL_FreeSurface(surface);
        }
        return false;
    }

    return lifecycle->publishOverlaySurface(surface);
}

// D-27: 16 bytes of `QRandomGenerator::system()`, hex-encoded - a fresh W3C trace id, 32
// lowercase hex characters, minted once per Play (`beginPlayRequest`).
QString randomTraceId()
{
    auto* generator = QRandomGenerator::system();
    const QString high = QString::number(generator->generate64(), 16).rightJustified(16, QLatin1Char('0'));
    const QString low = QString::number(generator->generate64(), 16).rightJustified(16, QLatin1Char('0'));
    return high + low;
}

/// Applies a `GET /api/me/telemetry` answer (D-01, D-18 SV-C3): a successful body is parsed and
/// handed to `SeatHubTelemetry::applyHandout()`; a 401, a transport failure, or a malformed body
/// changes nothing - telemetry is best-effort and never a reason to disrupt anything else. Called
/// (Plan 15) after the interactive sign-in's `fetchMe`, after restore's `fetchMe`, and at
/// `beginPlayRequest()`. A free function, not a member: `seathub_client.h` is not one of this
/// plan's files, and this needs no class state.
void applyTelemetryResult(const ControlPlaneResult& result)
{
    if (!result.ok) {
        return;
    }
    if (const std::optional<SeatHubTelemetry::Handout> handout =
            SeatHubTelemetry::parseHandout(result.body)) {
        SeatHubTelemetry::applyHandout(*handout);
    }
}

bool isClosedEndReason(const QString& endReason)
{
    static const QStringList closedEndReasons{
        QStringLiteral("RECONNECT_LIMIT"), QStringLiteral("HOST_LOST"),
        QStringLiteral("SESSION_LOST"), QStringLiteral("LEASE_GUARD_LOST"),
        QStringLiteral("OWNER_RESERVATION"), QStringLiteral("MODE_BOOT_TIMEOUT"),
        QStringLiteral("READINESS_TIMEOUT"), QStringLiteral("CONNECT_TIMEOUT"),
        QStringLiteral("GRACE_EXPIRED"), QStringLiteral("CUSTOMER_ENDED"),
        QStringLiteral("WALLET_EMPTY"), QStringLiteral("OPERATOR_FORCED"),
        QStringLiteral("CLIENT_SILENT"), QStringLiteral("BALANCE_EXHAUSTED"),
        QStringLiteral("TEARDOWN_TIMEOUT"), QStringLiteral("CONNECT_FAILED"),
        QStringLiteral("CLIENT_ABSENT")};
    return closedEndReasons.contains(endReason);
}

// ADR-0074 HI06: the one stream-time checkpoint, as a function that depends on nothing but the
// pieces it captures by value - the clock, its record and the control-plane client, which owns the
// beat observer that calls it and so outlives every call. The liveness beat (on the network thread),
// the segment-closed hook (queued onto that thread) and `flushStreamTime()` (teardown, on the
// facade's) all run this same function, so a checkpoint never reads the facade and never needs it
// alive.
std::function<void()> makeStreamTimeCheckpoint(const std::shared_ptr<DeliveredStreamTime>& clock,
                                               const std::shared_ptr<StreamTimeOutbox>& outbox,
                                               ControlPlaneClient* controlPlane)
{
    return [clock, outbox, controlPlane]() {
        checkpointStreamTime(
            clock, outbox,
            [controlPlane](const QString& sessionId, const StreamSegmentReport& segment,
                           ControlPlaneClient::Callback callback) {
                controlPlane->postStreamTime(sessionId, segment.segmentNo, segment.deliveredMs,
                                             segment.closed, std::move(callback));
            });
    };
}

// The stream record's clock: monotonic and thread-safe, because the render thread, the network
// thread and the main thread all stamp samples and warnings against it (T054).
qint64 streamRecordNowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

// The time on the server's clock: what the last `stream.hello` said, moved on by the steady time
// since it arrived, so this PC's clock plays no part; no new clock exchange. Without a hello it is
// this PC's own time.
QDateTime serverNowFrom(const QDateTime& helloServerUtc, qint64 sinceHelloMs)
{
    if (!helloServerUtc.isValid()) {
        return QDateTime::currentDateTimeUtc();
    }
    return helloServerUtc.addMSecs(sinceHelloMs);
}

} // namespace

// Control-plane callbacks arrive on the network thread once `startNetworkThreads()` has moved the
// client off the Qt main thread. Everything they touch - `appState`, `failure`, the settings
// bridge, the token store - belongs to the facade's own thread, so it is marshalled back before
// it is applied. Without this a stream's liveness callback would mutate QML-facing state from
// another thread.
template <typename Fn>
void onClientThread(QObject* owner, Fn fn)
{
    if (QThread::currentThread() == owner->thread()) {
        fn();
        return;
    }
    QMetaObject::invokeMethod(owner, std::move(fn), Qt::QueuedConnection);
}

// Cancels pairing and returns only once it has. `finishPlay()` closes the evidence journal, and a
// first pairing failure whose retry was still blocked is recorded by `PairingController::cancel()`
// (SC18/SC13), so the cancel has to land before the journal does. A queued cancel could not
// promise that; this blocks on the pairing thread the same way `finishPlay()` does for its sampler
// (SYNTHESIS, "SC18/SC13 cancel record ordering in the customer-app facade").
static void cancelPairingBeforeJournalClose(PairingController* pairing)
{
    if (QThread::currentThread() == pairing->thread()) {
        pairing->cancel();
        return;
    }
    QMetaObject::invokeMethod(pairing, [pairing]() { pairing->cancel(); },
                              Qt::BlockingQueuedConnection);
}

void SeatHubClient::adoptJournal()
{
    const auto cached = SeatHubTelemetry::readCache();
    if (!SeatHubTelemetry::started() || !cached || cached->dsn.isEmpty()
        || !SeatHubTelemetry::acceptDsn(cached->dsn)) return;
    m_updates->reportPendingInstallerEvents();
    if (m_journalAdopted) return;
    m_journalAdopted = true;
    SeatHubTelemetry::adoptInstallerJournal(SeatHubTelemetry::installerJournalDirectory(),
        UpdateRetryState::defaultPath(), QDateTime::currentDateTimeUtc());
}

SeatHubClient::SeatHubClient(QObject* parent)
    : QObject(parent),
      // Entered before anything else is shown: the sign-in form must never flash while the stored
      // credential is being checked (`restoreSession()` resolves this to home or signed_out).
      m_appState(QString::fromLatin1(kStateRestoring)),
      m_homeStatus(QString::fromLatin1(kHomeReady)),
      m_session(new SessionLifecycle(this)),
      m_settings(new SettingsBridge(this)),
      m_updates(new UpdateFeedClient(this)),
      // No parent on these seven: `moveToThread()` refuses an object that has one, and they have
      // to leave the Qt main thread before a stream starts (see `startNetworkThreads`). The
      // destructor owns them instead. `m_teardown` is the one HR-01 added to this group - it was
      // parented to `this` and therefore never moved, so its verify timer was a main-thread child
      // while every control-plane callback arrives on the network thread.
      m_controlPlane(new ControlPlaneClient(nullptr)),
      m_tokenStore(new TokenStore(this)),
      m_sessionChannel(new SessionWebSocket(nullptr)),
      // 06.4/ADR-0067: the account push channel, moved with the others in `startNetworkThreads()`.
      m_sse(new SseClient(nullptr)),
      // `m_pairing` has to travel with the seam and its poll timer: a `QTimer` fires only on the
      // thread its object lives on, and the main thread is suspended for the whole stream.
      m_pairing(new PairingController(nullptr)),
      m_pairingSeam(new ProductionPairingSeam(nullptr)),
      m_teardown(new TeardownController(nullptr)),
      m_liveness(new LivenessTimer(nullptr)),
      m_horizon(new AuthorizedThroughTimer(nullptr))
{
    // D-17/A-51, Plan 15: the one log tee for this process, installed before anything else in
    // this constructor could log. A second call from a later `SeatHubClient` constructed in the
    // same process (as `tst_facade_wiring.cpp` does, once per test) is a no-op
    // (`LogTee::install()`'s own header comment).
    LogTee::install();
    m_updates->setInstallerReporter(&SeatHubTelemetry::emitInstallerEvent);
    adoptJournal();
    m_diagnosticsNoticeAcknowledged = QSettings().value(
        QStringLiteral("diagnosticsNoticeVersion"), 0).toInt() >= kDiagnosticsNoticeVersion;
    connect(m_updates, &UpdateFeedClient::availableUpdateChanged,
            this, &SeatHubClient::updateDiagnosticsNotice);

    // D-09/D-15 (Plan 14): the bundled Open Sans SemiBold, registered once here - never from
    // `app/main.cpp`, which 06.3.1 edits (RESEARCH-FORK.md §3, Pitfall 12) - so every path that
    // constructs a facade (production, and `tst_facade_wiring.cpp`, once per test) has the font
    // registered before `handleHostResolved()` ever sets the compositor as the engine's
    // rasteriser. Idempotent (`registerOsdFonts()`'s own header comment); a failure only degrades
    // to Qt's own fallback face, logged there, not fatal here.
    registerOsdFonts();

    // 3.59.0/ADR-0203 AD-8: the seat-hold map carries every key from the first read, so a QML
    // binding never sees `undefined` for a surface the screen asks about before any press.
    setSeatHoldState(false, false, 0, false, QString(), QString(), QString());

    // A-51: the engine's own termination code, read from `Session::clConnectionTerminated`'s log
    // line (`engine_termination.h`'s own header comment says why this is the one route to it)
    // and handed to the liveness timer. Runs on whichever thread logged the line -
    // moonlight-common-c's own connection thread in production - and only parses and hands off:
    // `LivenessTimer::noteTermination()` marshals itself onto its own thread, the same way
    // `stop()` already does, so this lambda never touches timer state directly.
    m_terminationSinkHandle = LogTee::addSink(
        [this](LogLevel level, int category, int priority, const QString& text) {
            Q_UNUSED(level);
            int code = 0;
            const QByteArray utf8 = text.toUtf8();
            if (parseConnectionTerminated(category, priority, utf8.constData(), &code)) {
                // ADR-0104: the port test `clConnectionTerminated` ran just before this line was
                // logged. Queued ahead of `noteTermination`, so the report it posts carries it.
                m_liveness->setPortTest(portTestJson(seathub::PortTestRelay::peek()));
                m_liveness->noteTermination(code);
                // 06.1-19/J-07/T-06.1-56: the same line, the same call - no new thread crossing.
                // `handleDisplayLaunchError()` reads this (relaxed load) on the facade thread to
                // decide whether this termination is a reconnect-eligible one; a plain getter on
                // `m_liveness` from a different thread than the one that owns it is exactly the
                // unsynchronised cross-thread read WR-01 already fixed once elsewhere.
                m_lastTerminationCode.store(code, std::memory_order_relaxed);
                // ADR-0096: the earliest native evidence wins, and only while no manual End has
                // been observed - a code the customer's own quit provoked is not a lost connection.
                if (!m_manualEndObserved.load(std::memory_order_relaxed)) {
                    int none = kNoTerminationCode;
                    m_firstNativeFaultCode.compare_exchange_strong(none, code,
                                                                   std::memory_order_relaxed);
                }
            }
            // The engine logs its termination code before it asks its own loop to quit, so a quit
            // event with no code yet is the player or Windows closing the stream: never a drop.
            else if (DeliveredStreamTime::classifyEngineLine(category, priority, text, &code)
                         == DeliveredStreamTime::EngineLine::QuitEvent
                     && m_lastTerminationCode.load(std::memory_order_relaxed)
                            == kNoTerminationCode) {
                m_quitBeforeCode.store(true, std::memory_order_relaxed);
            }
        });

    m_reconnectWindow = new QTimer(this);
    m_reconnectWindow->setSingleShot(true);
    connect(m_reconnectWindow, &QTimer::timeout, this, &SeatHubClient::finishLostStream);

    // Plan 270101-udp: the wait after the first engine's control-stage failure and the second
    // start's own search, one single-shot timer for both phases.
    m_secondStartTimer = new QTimer(this);
    m_secondStartTimer->setSingleShot(true);
    connect(m_secondStartTimer, &QTimer::timeout, this, &SeatHubClient::onSecondStartTimer);

    m_startupBoundTimer = new QTimer(this);
    m_startupBoundTimer->setSingleShot(true);
    connect(m_startupBoundTimer, &QTimer::timeout, this, &SeatHubClient::abandonReconnectStartup);

    m_startupInputFilter = new StartupInputFilter(this, this);
    m_reconnectReadRetry = new QTimer(this);
    m_reconnectReadRetry->setSingleShot(false);
    connect(m_reconnectReadRetry, &QTimer::timeout, this, [this]() {
        if (m_appState == QLatin1String(kStateReconnecting)
            && m_reconnect.state() == seathub::StreamReconnect::State::Waiting
            && m_reconnectPcFound && m_reconnectReadPending) {
            onClientThread(m_pairing, [this]() { m_pairing->pollNow(); });
        } else {
            m_reconnectReadRetry->stop();
        }
    });

    // V-COUNTDOWN: one tick per second keeps the held-retry and live-retry countdowns moving while
    // either is pending; it is stopped the moment neither is.
    m_retryTickTimer = new QTimer(this);
    connect(m_retryTickTimer, &QTimer::timeout, this, &SeatHubClient::recomputeRetrySeconds);

    // V-OUTBOX (V42): the saved-End re-send pace - 1 s doubling with jitter to a 10 s cap, on the
    // facade thread (no engine runs while an unconfirmed End waits).
    m_endOutboxTimer = new QTimer(this);
    m_endOutboxTimer->setSingleShot(true);
    connect(m_endOutboxTimer, &QTimer::timeout, this, &SeatHubClient::drainEndOutbox);

    // V-WAKE (ADR-0083 decision 3): a wake-up hint only - never a connectivity gate, never shown as
    // "you are offline". `loadDefaultBackend()` returning false (no platform backend) is not an
    // error: the ordinary retry schedule still runs.
    if (QNetworkInformation::loadDefaultBackend()) {
        if (QNetworkInformation* info = QNetworkInformation::instance()) {
            connect(info, &QNetworkInformation::reachabilityChanged, this,
                    [this](QNetworkInformation::Reachability reachability) {
                        ++m_networkTransitions;
                        noteNetworkChange();
                        if (reachability == QNetworkInformation::Reachability::Online
                                || reachability == QNetworkInformation::Reachability::Site) {
                            onNetworkBack();
                        }
                    });
            // ADR-0105: the rest of the timeline - medium, captive portal, metered. Each is a
            // change record only; none gates anything. A feature the backend does not support
            // reads as `unknown` / false.
            connect(info, &QNetworkInformation::transportMediumChanged, this,
                    [this](QNetworkInformation::TransportMedium) {
                        ++m_networkTransitions;
                        noteNetworkChange();
                    });
            connect(info, &QNetworkInformation::isBehindCaptivePortalChanged, this, [this](bool) {
                ++m_networkTransitions;
                noteNetworkChange();
            });
            connect(info, &QNetworkInformation::isMeteredChanged, this, [this](bool) {
                ++m_networkTransitions;
                noteNetworkChange();
            });
        }
    }

    // ADR-0105: the per-Play evidence capsule and the outbox events it records. The observers
    // record only closed event/answer tokens; a capsule is open only while a Play runs.
    m_evidenceDirectory = EvidenceJournal::defaultDirectory();
    std::atomic_store(&m_evidence, makeEvidenceSet());
    m_endOutbox.setObserver([this](const QString& event, const QString& answer, int count) {
        recordEvidence(EvidenceJournal::outbox(QStringLiteral("end_outbox"), event, answer, count));
    });
    m_qualityOutbox.setObserver([this](const QString& event, const QString& answer, int count) {
        recordEvidence(
            EvidenceJournal::outbox(QStringLiteral("quality_outbox"), event, answer, count));
    });

    // 06.4/ADR-0067, D-04/D-06: the paused-fallback read (L5). Repeating, parented to `this` for
    // the same reason `m_retryTickTimer` is.
    m_accountFallbackTimer = new QTimer(this);
    connect(m_accountFallbackTimer, &QTimer::timeout, this,
            &SeatHubClient::fetchAccountStateFallback);

    // D-17: the end-of-stream video-stats block, read the same way and held until
    // `handleTeardownCompleted()` posts it (`handleVideoStatsParsed()`).
    m_statsWatcher = new StatsWatcher(this);
    m_statsSinkHandle = LogTee::addSink(m_statsWatcher->sink());
    connect(m_statsWatcher, &StatsWatcher::videoStatsParsed,
            this, &SeatHubClient::handleVideoStatsParsed);
    connect(m_statsWatcher, &StatsWatcher::streamStartObserved,
            this, &SeatHubClient::handleStreamStartObserved);

    // D-11, Plan 13 Task 1 + Task 2: the 60s roll-up sampler and the connection-status sink.
    // The sampler lives on the network thread (moved in `startNetworkThreads()`). The status
    // sink only parses and marshals onto that thread via queued invoke — it never touches
    // timer state directly (same discipline as the termination sink above).
    m_sampler = new StreamQualitySampler(nullptr);
    m_statusSinkHandle = LogTee::addSink([sampler = m_sampler](LogLevel, int category, int priority,
                                                            const QString& message) {
        int status;
        const QByteArray text = message.toUtf8();
        if (parseConnectionStatusUpdate(category, priority, text.constData(), &status)) {
            QMetaObject::invokeMethod(sampler, [sampler, status]() {
                sampler->noteConnectionStatus(status);
            }, Qt::QueuedConnection);
        }
    });
    // ADR-0105: a stall is a run of full 60 s windows with no samples and no drops. The sampler is
    // the CONTEXT object, so both slots run on the network thread it is moved to - the main
    // thread is inside the SDL loop during a stream and would not run them until the stream ended.
    // Consecutive empty windows coalesce into one pending stall that the first non-empty roll-up
    // (or the Play's end, in `finishPlay()`) records.
    // T054: the same two beats also close the stream record's elapsed minutes, so a minute with no
    // samples is still written (E37).
    connect(m_sampler, &StreamQualitySampler::emptyWindowEmitted, m_sampler,
            [this](qint64 windowMs) {
                evidence()->recorder.advance(streamRecordNowMs());
                noteEmptyWindow(windowMs);
            });
    connect(m_sampler, &StreamQualitySampler::rollupEmitted, m_sampler, [this]() {
        evidence()->recorder.advance(streamRecordNowMs());
        if (flushPendingStall()) {
            deliverEvidence();
        }
    });
    // T054: engine warnings become closed warning codes for the minute row. The sink only maps and
    // marshals (it never blocks or logs); the line text is matched and dropped here, never stored.
    m_streamWarningSinkHandle = LogTee::addSink(
        [sampler = m_sampler, this](LogLevel level, int, int, const QString& message) {
            const StreamRecord::WarningCode code = StreamRecord::warningCodeForLine(message);
            if (code == StreamRecord::WarningCode::Other && level < LogLevel::Warning) {
                return;
            }
            const qint64 now = streamRecordNowMs();
            QMetaObject::invokeMethod(sampler, [this, now, code]() {
                evidence()->recorder.addWarning(now, code);
            }, Qt::QueuedConnection);
        });

    // ADR-0074 HI02/HI06: the delivered-stream-time clock and its record. The clock reads the
    // engine's three segment-ending log lines through its own sink on the one `LogTee` (the stats
    // overlay is never read, so the stats hotkey cannot change it). It is sent at the existing
    // 10-second liveness beat - observed from `ControlPlaneClient`, no timer of its own - and the
    // moment a segment closes.
    m_streamTime = std::make_shared<DeliveredStreamTime>();
    m_streamTimeOutbox = std::make_shared<StreamTimeOutbox>();
    m_streamTimeSinkHandle = LogTee::addSink(m_streamTime->sink());
    {
        const std::function<void()> checkpoint =
            makeStreamTimeCheckpoint(m_streamTime, m_streamTimeOutbox, m_controlPlane);
        ControlPlaneClient* const controlPlane = m_controlPlane;
        m_controlPlane->setLivenessBeatObserver(checkpoint);
        // The hook runs on whichever thread logged the segment's last line; a sink never blocks,
        // so the checkpoint itself is queued onto the control plane's own thread.
        m_streamTime->setSegmentClosedHook([controlPlane, checkpoint]() {
            QMetaObject::invokeMethod(controlPlane, checkpoint, Qt::QueuedConnection);
        });
    }

    // The sign-in field's data: read from the binary, never fetched (Phase 5 D-02).
    qRegisterMetaType<SessionInfo>("SessionInfo");
    qRegisterMetaType<AccountStateInfo>("AccountStateInfo");
    m_countries = SeatHubCountries::all();
    m_defaultCountryCode = SeatHubRegion::initialCountryCode();
    m_animationEffects = SeatHubSystem::animationEffectsEnabled();
    m_urlOpener = [](const QUrl& url) { return QDesktopServices::openUrl(url); };

    // The profile's three histories. They live on this thread and ask the control-plane client for
    // their pages; that client marshals onto its own thread once a stream has begun, and each model
    // marshals the reply back. A 401 on any of them is a rejected credential (`screens.md` §27).
    m_sessionHistory = new SessionListModel(m_controlPlane, this);
    m_creditHistory = new CreditHistoryModel(m_controlPlane, this);
    m_topupHistory = new TopupListModel(m_controlPlane, this);
    for (CustomerListModel* list : { static_cast<CustomerListModel*>(m_sessionHistory),
                                     static_cast<CustomerListModel*>(m_creditHistory),
                                     static_cast<CustomerListModel*>(m_topupHistory) }) {
        connect(list, &CustomerListModel::credentialRefused,
                this, &SeatHubClient::handleCredentialRefused);
    }

    connect(m_session, &SessionLifecycle::stageStarting, this, &SeatHubClient::handleStageStarting);
    connect(m_session, &SessionLifecycle::stageFailed, this, &SeatHubClient::handleStageFailed);
    connect(m_session, &SessionLifecycle::connectionStarted, this, &SeatHubClient::handleConnectionStarted);
    // CR-01: the adapter's SDL event watch delivers picture evidence on the GUI thread while the
    // engine loop runs, so the facade leaves `reconnecting` without waiting for a Qt pump.
    connect(m_session, &SessionLifecycle::displayLaunchError, this, &SeatHubClient::handleDisplayLaunchError);
    connect(m_session, &SessionLifecycle::displayLaunchWarning, this, &SeatHubClient::handleDisplayLaunchWarning);
    connect(m_session, &SessionLifecycle::quitStarting, this, &SeatHubClient::handleQuitStarting);
    connect(m_session, &SessionLifecycle::sessionFinished, this, &SeatHubClient::handleSessionFinished);
    connect(m_session, &SessionLifecycle::readyForDeletion, this, &SeatHubClient::handleReadyForDeletion);


    // ---------------------------------------------------------------- the control-plane bridge
    //
    // One object owns each safety-critical sequence, and the facade owns the objects. The
    // connection topology is deliberately a fan-in to the facade: QML sees typed state
    // (`appState`, `stageText`, `failure`) and never a frame, a header or a token (D-35).
    // The seam gets upstream's real handshake; without it `PairingController` fails closed, which
    // is the state 03-03 shipped and the gap this wiring closes.
    m_pairingSeam->setHandshake(&runUpstreamPairingHandshake);
    // ADR-0074 W03: the warm return. Tried only for a NEW session whose authorization says
    // `warm_return`, and only with the host certificate this run itself pinned.
    m_pairingSeam->setWarmReturnCheck(&runUpstreamWarmReturnCheck);
    m_pairing->setSeam(m_pairingSeam);
    m_pairing->setControlPlane(m_controlPlane);
    m_pairing->setRetryJitter([this](int baseMs) { return jitteredReconnectDelay(baseMs); });
    m_teardown->setControlPlane(m_controlPlane);
    m_liveness->setControlPlane(m_controlPlane);
    m_sse->setControlPlane(m_controlPlane);

    connect(m_sessionChannel, &SessionWebSocket::sessionStateReceived,
            this, &SeatHubClient::handleSessionState);
    connect(m_sessionChannel, &SessionWebSocket::sessionBillingReceived,
            this, &SeatHubClient::handleSessionBilling);
    connect(m_sessionChannel, &SessionWebSocket::sessionWarningReceived,
            this, &SeatHubClient::handleSessionWarning);

    // Audit F12: the connection-state stage. The control plane's `DISCONNECTED` warning is one
    // trigger (see `handleSessionWarning`); the channel dropping is the other, and it is the one
    // that fires when the customer's own connection goes away and no frame can arrive at all. The
    // HUD's own "Connection lost. Reconnecting..." line is dead code Plan 22 removes (D-12; the
    // reconnect message moves to SeatHub's own window in 06.1, #21) - only the liveness stage
    // moves here now.
    connect(m_sessionChannel, &SessionWebSocket::opened, this, [this]() {
        m_liveness->setStage(QStringLiteral("streaming"));
    });

    // The session as the control plane reports it, read on the pairing poll's own tick (ADR-0055):
    // the connecting stages come from here. The session channel above is never opened, so this is the
    // only thing that feeds `handleSessionState` while a session is connecting.
    connect(m_pairing, &PairingController::sessionRead,
            this, &SeatHubClient::handleSessionState);

    // 06.4/ADR-0067, D-01: Home and Profile had no live update of their own before this
    // (RESEARCH-FORK.md) - a pushed `account.state` now updates the balance the same way a
    // successful `refreshBalance()` answer does, and reloads the Top-ups list and the totals when
    // the open top-up notice changed while the profile is open.
    connect(m_sse, &SseClient::accountState, this, &SeatHubClient::handleAccountState);

    // 06.4/ADR-0067: a `session.state` for the session being connected wakes the pairing poll at
    // once, so connecting speeds up on push; the poll keeps running as the fallback and the
    // source of truth (Task 2).
    connect(m_sse, &SseClient::sessionState, this, &SeatHubClient::handleSseSessionState);
    connect(m_sse, &SseClient::sessionCommand, this, &SeatHubClient::handleSseSessionCommand);

    // 06.4/ADR-0067, D-04/D-06 (L5): the fallback read starts and stops with the channel's own
    // paused state. The indicator is separate (R7): it follows a missing `stream.hello`, not this.
    connect(m_sse, &SseClient::pausedChanged, this, &SeatHubClient::handleSsePaused);
    connect(m_sse, &SseClient::liveUpdatesLostChanged, this, &SeatHubClient::handleSseLiveUpdatesLost);

    // 06.4/ADR-0067, D-07 (the owner's design A-87): a revoked stream starts the signed-out
    // sequence, deferred while the engine's stream is running (Phase 3 D-33).
    connect(m_sse, &SseClient::revoked, this, &SeatHubClient::handleSseRevoked);
    connect(m_sse, &SseClient::liveUpdatesBack, this, [this]() {
        if (m_signedIn && !m_signedOutNotice) {
            emit toastRequested(QStringLiteral("Reconnected to RentaPC"));
        }
    });
    // V-COUNTDOWN: the SSE client publishes its own reconnect wait on the network thread; here it
    // is cached, never read across threads.
    connect(m_sse, &SseClient::retrySecondsChanged, this, &SeatHubClient::handleSseRetrySeconds);

    connect(m_pairing, &PairingController::pairingCompleted,
            this, &SeatHubClient::handlePairingCompleted);
    connect(m_pairing, &PairingController::pairingFailed,
            this, &SeatHubClient::handlePairingFailed);
    connect(m_pairing, &PairingController::reconnectCompleted,
            this, &SeatHubClient::handleReconnectPairingCompleted);
    connect(m_pairing, &PairingController::reconnectFailed,
            this, &SeatHubClient::handleReconnectPairingFailed);
    connect(m_pairing, &PairingController::stepFailed, this,
            [this](const QString& step, const QString& failureClass, qint64 elapsedMs) {
                m_lastFailedStep = step;
                noteStepOutcome(step, QStringLiteral("failed"), failureClass, elapsedMs, 1);
            });

    // A-68 / D-06 reversal: carries no quality profile any more (nothing applies one). Kept as
    // the D-11 signal that a real authorization arrived, ahead of pairing.
    connect(m_pairing, &PairingController::authorizationGranted,
            this, &SeatHubClient::handleAuthorizationGranted);

    // The host the handshake resolved, in the same emission as the completion above and always
    // ahead of it (see `ProductionPairingSeam::finish()`), so `handlePairingCompleted()` finds an
    // engine session already attached. Queued: the seam lives on the network thread.
    connect(m_pairingSeam, &ProductionPairingSeam::hostResolved,
            this, &SeatHubClient::handleHostResolved);

    // The classification for the result the seam is about to report (ADR-0072, Plan 09), emitted
    // by the seam immediately before it reports that result - hence always ahead of the
    // controller's `pairingFailed` / `pairingCompleted` for the same run, on either connection
    // type. Both handlers consume it: `handlePairingFailed()` reads the step and the class for a
    // failure, `handlePairingCompleted()` for the frozen record of a pairing that recovered
    // through the clear-and-retry. The seam's own `engineError` is deliberately not part of it.
    connect(m_pairingSeam, &ProductionPairingSeam::handshakeClassified, this,
            [this](const PairingHandshakeResult& result) {
                m_pairingClassification = result;
            });

    // ADR-0105: the same result, as a closed-value evidence entry. It is called once per reported
    // result on the seam's thread, read-only: retry, guards and callbacks are untouched. A retried
    // attempt that recovered is a success, whose class is empty (the first failure's class is in
    // `firstStepClass`, recorded as its own entry).
    m_pairingSeam->setAttemptSink([this](const PairingHandshakeResult& result) {
        const bool success = result.ok && !result.clientIdentity.isEmpty();
        if (result.retried && !result.firstStepClass.isEmpty() && !result.firstAttemptStep.isEmpty()) {
            const QJsonObject first = EvidenceJournal::pairingAttempt(
                1, false, result.firstAttemptStep, result.firstStepClass, true, result.retryReason,
                result.pinShapeOk, 0);
            if (!first.isEmpty()) {
                recordEvidence(first);
            }
        }
        recordEvidence(EvidenceJournal::pairingAttempt(
            result.attempts, success, result.attemptStep, success ? QString() : result.stepClass,
            result.retried, result.retryReason, result.pinShapeOk, result.handshakeMs));

        // M002 T012: the same result as the contract's `attempt_record` line and `attempt` entry,
        // one per attempt, with the ports the server handed and the port actually dialled. A
        // retried run that recovered writes its first (failed) attempt too.
        const PairingTarget target = m_pairing->lastTarget();
        if (result.retried && !result.firstStepClass.isEmpty() && !result.firstAttemptStep.isEmpty()) {
            noteAttemptRecord(dialedAttemptRecord(target, 1, false, result.firstAttemptStep,
                                                  result.firstStepClass, 0));
        }
        noteAttemptRecord(dialedAttemptRecord(target, result.attempts, success, result.attemptStep,
                                              success ? QString() : result.stepClass,
                                              result.handshakeMs));
        if (!success) {
            deliverEvidence();
        }
    });
    // M002 T012: a refused start never reaches the seam, so the controller hands over its record.
    connect(m_pairing, &PairingController::attemptRecorded, this,
            [this](const AttemptRecord& record) {
                recordEvidence(EvidenceJournal::attempt(record));
                deliverEvidence();
            });

    // ADR-0105: the server's clock at `stream.hello`, kept with the local time it arrived at; the
    // skew bucket is recorded once per Play at `openEvidenceJournal()`. Evidence only.
    connect(m_sse, &SseClient::serverTime, this, [this](const QDateTime& serverUtc) {
        m_helloServerUtc = serverUtc;
        m_helloLocalUtc = QDateTime::currentDateTimeUtc();
        m_helloSteadyMs = steadyNowMs();
        m_pairing->setHelloClock(m_helloServerUtc, m_helloLocalUtc);
    });

    connect(m_teardown, &TeardownController::teardownCompleted,
            this, &SeatHubClient::handleTeardownCompleted);
    connect(m_teardown, &TeardownController::teardownFailed,
            this, &SeatHubClient::handleTeardownFailed);
    connect(m_teardown, &TeardownController::endAnswered,
            this, &SeatHubClient::handleTeardownEndAnswered);
    connect(m_teardown, &TeardownController::endDispatched,
            this, &SeatHubClient::handleEndDispatched);

    // CUST-22 / ADR-0176: the answer signal belongs to whichever engine the lifecycle attaches -
    // production attaches one after pairing, tests attach fakes directly - so the connection is
    // remade on every attach instead of only at the production attach site.
    connect(m_session, &SessionLifecycle::upstreamSessionChanged,
            this, &SeatHubClient::onUpstreamSessionChanged);

    // D-33: the horizon is the only locally enforced end.
    connect(m_horizon, &AuthorizedThroughTimer::horizonReached,
            this, &SeatHubClient::handleHorizonReached);
    // D-33: a liveness failure after the grace window is a warning. It is wired to a warning
    // handler and not to `raiseFailure`, because ending a working stream over an undelivered
    // heartbeat is the failure mode this connection exists to prevent.
    connect(m_liveness, &LivenessTimer::livenessWarning, this, &SeatHubClient::onLivenessWarning);
    // The pairing poll has stopped once the picture is up, so the answer to the liveness report is
    // what tells this client that the server ended the rental or extended its time.
    connect(m_liveness, &LivenessTimer::sessionAnswered, this, &SeatHubClient::handleLivenessAnswer);

    // CUST-15: the balance the liveness report's own wallet read produced. To the HUD it goes
    // straight from the network thread - a queued hop to this thread would wait out the whole
    // stream, because this thread is suspended for it (`session.cpp:1965-1966`), and the credit
    // would never move and no warning would ever fire. `HudOverlay::noteCreditMinutes` is built
    // for that call (a mutex-guarded state, a publisher safe from any thread). The facade's own
    // properties, which only the hidden Qt window reads, follow when this thread runs again.
    connect(m_liveness, &LivenessTimer::walletRead, this,
            [this](qint64 minutes) { m_hud.noteCreditMinutes(minutes); }, Qt::DirectConnection);
    connect(m_liveness, &LivenessTimer::walletRead, this,
            [this](qint64 minutes) { applyLiveBalance(minutes); }, Qt::QueuedConnection);

    // The HUD composites through the engine's own overlay path; wiring it here rather than in
    // the HUD keeps the engine reference in one place (and the HUD free of `Session`). The session
    // is read per call rather than captured: which engine session is attached changes per launch.
    m_hud.setPublisher([this](SDL_Surface* surface) {
        return publishHudSurface(m_session, surface);
    });
}

SeatHubClient::~SeatHubClient()
{
    if (m_startupInputFilter) {
        m_startupInputFilter->uninstall();
        delete m_startupInputFilter;
        m_startupInputFilter = nullptr;
    }
    if (m_startupBoundTimer) {
        m_startupBoundTimer->stop();
    }
    const bool summarisedAtQuit = m_playSummaryPending;
    finishPlay(QStringLiteral("app_quit"), QStringLiteral("cancelled"));
    m_hud.compositor().setStatsTap(nullptr);
    if (m_statusSinkHandle != 0) LogTee::removeSink(m_statusSinkHandle);
    m_statusSinkHandle = 0;
    if (m_streamWarningSinkHandle != 0) LogTee::removeSink(m_streamWarningSinkHandle);
    m_streamWarningSinkHandle = 0;
    // D-17/A-51: unregister both `LogTee` sinks FIRST, before anything either lambda captures -
    // `this` (the termination sink calls `m_liveness->noteTermination()`) and `m_statsWatcher`
    // (owned by the stats sink) - is destroyed. `LogTee`'s sink list is process-global and
    // outlives any one `SeatHubClient`; skipping this would leave a dangling-lambda call
    // registered for the rest of the process every time a `SeatHubClient` is destroyed, which
    // `tst_facade_wiring.cpp` does once per test (`log_tee.h`'s own `addSink()` header comment).
    LogTee::removeSink(m_terminationSinkHandle);
    LogTee::removeSink(m_statsSinkHandle);
    m_terminationSinkHandle = 0;
    m_statsSinkHandle = 0;
    // ADR-0074 HI02: the stream-time clock's sink goes the same way, and its closed hook with it.
    LogTee::removeSink(m_streamTimeSinkHandle);
    m_streamTimeSinkHandle = 0;
    m_streamTime->setSegmentClosedHook({});

    // Plan 21 (D-14, SEATHUB § E.3 step 6): "at quit" for this fork is this destructor - one
    // `SeatHubClient` for the life of the production app. Queues whatever is still in memory
    // straight to the spool (never attempting a hand-off this late) and joins the worker thread -
    // required before process exit: a joinable `std::thread` still attached to the `LogShipper`
    // singleton at its own static destruction would call `std::terminate()`. A no-op, cheaply,
    // when `LogShipper` was never started (`tst_facade_wiring.cpp` constructs and destroys a
    // `SeatHubClient` once per test and never calls `SeatHubTelemetry::start()`).
    // Plan 09 (ADR-0072 item 9, V31) inserts the quit-time flush between a drain and that stop:
    // `drainBeforeSignOut()` first, so every line this run captured has reached the SDK or the
    // spool, then `flush(2000)` - `sentry_flush()` only, never `sentry_close()` (SPIKE T11: a
    // crash after close is captured without its fatal event, hooks or marker) - then the stop
    // takes the hand-off path away. Both the drain and the flush are cheap no-ops in a process
    // that never started telemetry: `drainBeforeSignOut()` returns when no worker was ever
    // started, and `sentry_flush()` finds no options and returns at once (`tst_facade_wiring`
    // constructs and destroys a `SeatHubClient` per test without ever starting telemetry).
    LogShipper::instance().drainBeforeSignOut();
    if (!summarisedAtQuit) SeatHubTelemetry::flush(2000);
    LogShipper::instance().stop();

    // Plan 09 (ADR-0072 item 5): the last act of a CLEAN quit - this destructor is the only thing
    // that ever reaches it. The next launch reads `clean` because this line ran, `crash` or
    // `unknown` because it never did (a crash, a kill and a power loss all leave the marker).
    SeatHubTelemetry::markCleanExit();

    // Order matters. Everything that was moved to the control-plane thread is brought home *from
    // inside that thread* first, the thread is then stopped and joined, and only then is anything
    // destroyed here. Qt refuses both a cross-thread destruction and a cross-thread
    // `moveToThread()` - each is a warning, not an error - so the previous version of this
    // destructor silently left five objects belonging to a thread that had already stopped, one of
    // them owning a live `QWebSocket` and a running reconnect timer, and then deleted the control
    // plane a second time (CR-01: it now destroys itself on its own thread, inside
    // `stopOwnedThread()`).
    ControlPlaneClient* controlPlane = m_controlPlane;
    m_controlPlane = nullptr;
    if (controlPlane != nullptr) {
        const bool joinable = controlPlane->onOwnThread()
                              && QThread::currentThread() != controlPlane->thread();
        if (!joinable) {
            // Either it was never moved - this thread owns it and deletes it here - or, in the
            // degenerate case, this destructor is running on the network thread itself, where
            // joining would deadlock. Deleting it from its own thread is still thread-correct.
            delete controlPlane;
        }
        else {
            const QList<QObject*> workers = { m_pairingSeam, m_pairing, m_liveness, m_sampler,
                                              m_horizon, m_sessionChannel, m_teardown, m_sse };
            const QThread* home = QThread::currentThread();
            // Blocking, and issued through an object that lives on the worker thread: a move is
            // only accepted when it comes from the object's own thread, and this is the last point
            // in the lifetime where that thread still runs.
            QMetaObject::invokeMethod(controlPlane, [workers, home]() {
                QThread* owner = QThread::currentThread();
                for (QObject* worker : workers) {
                    if (worker != nullptr && worker->thread() == owner) {
                        worker->moveToThread(const_cast<QThread*>(home));
                    }
                }
            }, Qt::BlockingQueuedConnection);

            // Stops the thread and destroys `controlPlane` on it, exactly once. No
            // `ControlPlaneClient*` may be touched after this line.
            controlPlane->stopOwnedThread();
        }
    }

    // The seam first: it holds the completion callback into the controller, so destroying it
    // first means no handshake result can be delivered to a half-destroyed controller.
    delete m_pairingSeam;
    delete m_pairing;
    delete m_liveness;
    delete m_sampler;  // D-11, Plan 13 Task 1
    delete m_horizon;
    delete m_sessionChannel;
    delete m_teardown;
    delete m_sse;

    // Last, and only when no stream is running. `run()` blocks inside this thread's event loop, so
    // a live session means this destructor is running *underneath* the engine's own frames - the
    // object cannot be destroyed there. An engine still streaming at shutdown is released by the
    // process, which is the only correct answer available at that point.
    if (m_engineSession != nullptr && !m_session->active()) {
        delete m_engineSession;
        m_engineSession = nullptr;
    }
}

bool SeatHubClient::inControlPlaneSession() const
{
    return !m_sessionId.isEmpty();
}

void SeatHubClient::startNetworkThreads()
{
    // Upstream hijacks the Qt main thread for the whole stream and suspends Qt processing
    // (`app/streaming/session.cpp:1965-1966`). Anything that must keep running while the
    // customer is streaming - the liveness timer, the horizon timer, the session channel -
    // therefore needs a thread with its own event loop, or it is silent for exactly the
    // interval it exists to cover.
    //
    // `moveToOwnThread()` is idempotent, so calling it per session is safe.
    m_controlPlane->moveToOwnThread();

    QThread* networkThread = m_controlPlane->thread();
    if (networkThread == nullptr || networkThread == QThread::currentThread()) {
        return;
    }

    m_liveness->moveToThread(networkThread);
    m_sampler->moveToThread(networkThread);  // D-11, Plan 13: sampler lives on the network thread alongside liveness
    m_horizon->moveToThread(networkThread);
    m_sessionChannel->moveToThread(networkThread);
    // 06.4/ADR-0067: `SseClient::start()`'s own `openAccountStream()` call requires being on this
    // thread (its header comment).
    m_sse->moveToThread(networkThread);

    // The seam's handshake blocks - upstream's first pairing request is issued with no client-side
    // timeout at all - so it runs on a pool thread and only its deadline timer lives here.
    m_pairingSeam->moveToThread(networkThread);
    m_pairing->moveToThread(networkThread);

    // HR-01: teardown's verify timer is the reason this object has to live here, and the reason it
    // is constructed without a parent (`moveToThread()` refuses a parented object). Every
    // control-plane callback - `endSession`, `fetchSession` - arrives on this thread, so a
    // main-thread `m_verifyTimer` would be refused its start and leave teardown stuck before
    // `Clear`, with the DPAPI blobs still on disk and `teardownCompleted()` never emitted.
    m_teardown->moveToThread(networkThread);
}

void SeatHubClient::beginSession(const QString& sessionId)
{
    stopWalkAway(); // 06-07: a press keeps whatever PC the server holds.
    if (sessionId.isEmpty()) {
        // No session to report against - `m_liveness` has no session attached yet either
        // (`reportFailure` no-ops with no session, the same guard `tick()` uses), so this call is
        // for completeness with the other pre-engine failure paths (RESEARCH Q1) rather than
        // because it posts anything here.
        m_liveness->reportFailure(QStringLiteral("preparing_rig"));
        raiseFailure(SeatHubFailure::local(QStringLiteral("We couldn't start this session.")));
        return;
    }

    if (m_cancelUnconfirmed) {
        m_cancelUnconfirmed = false;
        emit cancelUnconfirmedChanged();
    }
    setAttachedSession(sessionId);
    clearReturnOverLimit(); // 06-07: the sentence belongs to the attempt before this one.
    // H12 / ADR-0203 AM-4: this attempt owns the screen, so a waiting seat recovered for another
    // device's wait is no longer shown, and nothing of it may be reused for this Play.
    m_seatHoldSessionId.clear();
    clearHeldWait();
    // CUST-22 / ADR-0176 (R4 F13, R6 F2): a question left open by the attempt before this one is
    // dismissed before any per-attempt flag is cleared. Nothing from it may bleed into this Play.
    seathub::dismissEndChoice();
    setAttachedSessionEnded(false);
    m_rentalOverByServer = false;
    setRenterPaired(false);
    // 3.68.0/ADR-0212 item 2: a new attempt starts with no server Cancel-minimum fact.
    setCancelMinimumAppliesState(false, false);
    m_attemptEndedByCancel = false; // 04-29 (D1): a new attempt was not ended by a Cancel.
    m_cancelRequested = false; // CR-01: a new attempt starts un-cancelled.
    m_cancelStopRequested = false; // CR-01/WR-01: and its engine has not been stopped yet.
    m_cancelConfirmed = false;
    // ADR-0074 HI02/HI06: the delivered-time clock is bound to this app's own new session and the
    // signed-in account (still empty on a customer's very first Play until `GET /api/me` answers;
    // `setAccountId()` fills it then). Every report from here on goes to this session id only. The
    // same session again (a reconnect never reaches here) would change nothing.
    m_streamTimeOutbox->setDirectory(streamTimeOutboxDirectory());
    m_streamTime->beginSession(sessionId, m_accountId);
    m_lastFailedStep.clear();
    // O01: whether the customer quit, and whether the engine named a failure, are facts about one
    // attempt. A quit or a failure of the attempt before this one never colours this one's end.
    m_customerQuit = false;
    // H13: the server's ACTIVE conflict, the saved route and any re-ask belong to this attempt.
    m_activeTermsLatched = false;
    m_endDelivery = EndDelivery::Legacy;
    m_endReaskScheduled = false;
    ++m_endReaskToken;
    m_hasSentEndEntry = false;
    m_sentEndSessionId.clear();
    m_sentEndAccountId.clear();
    m_sentEndAuthEpoch = 0;
    // A reply to the previous attempt's End must not resolve against this one. Its send-time token
    // no longer matches any live intent, so it is dropped.
    m_sentEndToken = 0;
    // This attachment generation owns no earlier End record: a drain already in flight can no
    // longer retire its path, even when the new attempt writes the same account, route and bytes.
    m_endRecordOwners.clear();
    // ADR-0176: an answer belongs to exactly one stream, like the quit above. A dismissal writes
    // nothing, so an unanswered attempt ends up with no `hold` on the wire.
    m_endChoiceHas = false;
    m_endChoiceHold = false;
    m_endChoiceHoldMinutes = -1;
    m_endChoiceHoldDisclosed = false;
    m_endChoiceActiveTerms = false;
    // 08-09 (H11): the dialog's own record of its last answer (length and drawn cost line) belongs to
    // the attempt that answered it. Cleared here so an answer with no dialog behind it - a later
    // attempt's engine signal, a test double - can never read the previous attempt's disclosure.
    seathub::EndChoiceDialog::forgetLastAnswer();
    m_endDispatchedForAttempt = false;
    m_endStopRequested = false;
    m_engineFailed = false;
    // ADR-0190 AD-3: a command id belongs to one attempt, so a repeated id from a previous rental
    // can never suppress this one's command.
    m_sessionCommandIds.clear();
    m_engineLaunchReason = EngineLaunchReason::Started;
    if (!m_playSummaryPending) {
        m_stepTimings.clear();
        m_playElapsed.start();
        m_samplerPlayId = randomTraceId();
        m_playSummaryPending = true;
        m_firstFrameMs.store(-1);
        m_playGeneration.fetch_add(1);
        m_streamStartMs = -1;
        m_lastFailureClass.clear();
        m_controlPlane->setTraceId(m_samplerPlayId);
        SeatHubTelemetry::setTrace(m_samplerPlayId);
    }
    // ADR-0105: the Play's evidence capsule opens now that the session id exists; it closes in
    // `finishPlay()`. When the account is not yet known the open is retried from `setAccountId()`.
    openEvidenceJournal(sessionId);
    m_playConfiguration = {
        {"cfg_res", QStringLiteral("%1x%2").arg(m_settings->getValue(QStringLiteral("width")).toInt())
                                            .arg(m_settings->getValue(QStringLiteral("height")).toInt())},
        {"cfg_fps", m_settings->getValue(QStringLiteral("fps")).toInt()},
        {"cfg_bitrate_kbps", m_settings->getValue(QStringLiteral("bitrate")).toInt()}
    };
    m_clientUuid.clear();
    // A new session's teardown has not been asked for yet. Without this the second and later
    // sessions in one run never tear down (defect F-9; `teardown_guard.h`).
    m_teardownGuard.reset();

    // Nor does a reconnect of the previous one, or the facts of its last engine run.
    cancelReconnect();
    m_lostEnd = LostStreamEnd();
    m_hostDeferredForQuestion = false;
    resetSecondStart();
    m_horizonExpired = false;
    m_serverGraceDeadline = QDateTime();
    m_reconnectDeadlineLocal = QDateTime();
    m_reconnectDeadlineMonoMs.store(0, std::memory_order_relaxed);
    m_graceDeadlineMonoMs.store(0, std::memory_order_relaxed);
    m_reconnectOutcome.store(0, std::memory_order_release);
    m_reconnectReadPending = false;
    if (m_reconnectReadRetry) {
        m_reconnectReadRetry->stop();
    }
    if (m_startupInputFilter) {
        m_startupInputFilter->uninstall();
    }
    m_reconnectPcFound = false;
    m_reconnectSession = false;
    m_tryAbandoned.store(false, std::memory_order_relaxed);
    m_reconnectAbandoned.store(false, std::memory_order_relaxed);
    m_startupStopRequested.store(false, std::memory_order_relaxed);
    m_startupBoundTimer->stop();
    m_reconnectOutcome.store(0, std::memory_order_release);
    m_returnEndRemoved.store(false, std::memory_order_release);
    m_deferredAttachedEnd = DeferredAttachedEnd();
    m_deferredTeardownFailure = DeferredTeardownFailure();
    m_deferredTeardownGuardReset = false;
    {
        std::lock_guard<std::mutex> lock(m_returnEndMutex);
        m_returnEnd.reset();
    }
    m_endOutbox.holdBack(QString());
    m_runPictureShown.store(false, std::memory_order_relaxed);
    m_quitBeforeCode.store(false, std::memory_order_relaxed);
    m_endQuestionOpenAtRunEnd = false;

    // 06.1-19/J-07: a fresh Play starts with no termination code known yet for the
    // session it is about to attach, and no reconnect episode of its own - a code (or an ended
    // reconnect) left over from whatever this client streamed before must never leak into this
    // one's own first `handleDisplayLaunchError()`.
    m_lastTerminationCode.store(kNoTerminationCode, std::memory_order_relaxed);
    m_firstNativeFaultCode.store(kNoTerminationCode, std::memory_order_relaxed);
    m_manualEndObserved.store(false, std::memory_order_relaxed);
    // ADR-0104: nor does a port-test result an earlier Play published and never used.
    seathub::PortTestRelay::reset();

    // D-09/D-13: `hostId` is not known yet at this call - only `handleSessionState()`'s own
    // `SessionInfo` names it, once the server answers - so this starts the tag/attribute with an
    // empty host, which `handleSessionState()` fills in as soon as the session names one.
    SeatHubTelemetry::setSession(sessionId, QString());

    // D-04, D-10: the owner's live test switch. Read once per process (Task 3); every session
    // this process ever begins after the first checks nothing further.
    SeatHubTelemetry::maybeTestCrash();

    // A new session clears the previous one's end reason: the home screen shows the outcome of
    // the session that just ended, never a stale one (audit E10). Moonlight's own end message
    // follows the same rule (ADR-0091).
    setEndReasonText(QString());
    setEngineEndMessage(QString());
    setHomeStatus(QString::fromLatin1(kHomeReady));

    clearFailure();
    resetConnecting();
    // D-25/T-05-45: correct any forced setting back to its fixed value before the engine reads
    // preferences for this connection (`settings_bridge.h`, RESEARCH Q4).
    m_settings->prepareForSession();
    setAppState(QString::fromLatin1(kStateConnecting));

    startNetworkThreads();

    // D-11: liveness starts here, at session begin, not at the stream's first frame - a
    // pre-engine failure is invisible to the server otherwise (`questions.md` #2). The first tick
    // reports stage `preparing_rig`. `start()` re-invokes itself on its own thread when called
    // from another one (the same pattern `stop()` and every other entry point use), so this is
    // called directly rather than marshalled through `onClientThread()`.
    m_liveness->start(sessionId);

    // Pairing starts with the session and runs while the customer watches the connecting view; it
    // never asks them for anything (STREAM-03). The engine is started from `handlePairingCompleted()`
    // - pairing first, stream second, which is the order the protocol requires. The session's own
    // channel is NOT opened: the control plane serves no such route, so the client reads the session
    // on this same poll instead (ADR-0055).
    // Marshalled, not called: the controller and its poll timer now live on the network thread,
    // and its authorization callbacks come back there too.
    onClientThread(m_pairing, [this, sessionId]() { m_pairing->start(sessionId); });
}

QString SeatHubClient::reference() const
{
    return m_failure.value(QStringLiteral("reference")).toString();
}

void SeatHubClient::setHostWindow(QWindow* window)
{
    m_hostWindow = window;
}

void SeatHubClient::setAppState(const QString& state)
{
    if (m_appState == state) {
        return;
    }
    // Leaving Connecting by any path (Home, sign-out, error) settles the second start's gap.
    if (m_secondStartPhase != SecondStartPhase::None
        && m_appState == QLatin1String(kStateConnecting)
        && state != QLatin1String(kStateConnecting)) {
        stopSecondStartTimer();
        m_secondStartPhase = SecondStartPhase::Spent;
    }
    // 06-07: Home has a `Contact support` too, which must not open the chat of a return.
    if (m_appState == QLatin1String(kStateConnecting)
        && state != QLatin1String(kStateConnecting)) {
        clearReturnOverLimit();
    }
    // Logged so a run's own log records the whole UI lifecycle. Without this the only way to
    // tell how far the tracer reached is a screenshot, and "did the window hide before the
    // stream window existed" (D-01) is not something a screenshot can answer.
    qCInfo(seathubClient) << "app state" << m_appState << "->" << state;
    const auto inStream = [](const QString& s) {
        return s == QLatin1String(kStateStreaming) || s == QLatin1String(kStateReconnecting);
    };
    const auto blocksUpdate = [](const QString& s) {
        return s == QLatin1String(kStateConnecting) || s == QLatin1String(kStateStreaming)
            || s == QLatin1String(kStateReconnecting);
    };
    const bool wasStreaming = inStream(m_appState);
    const bool wasUpdateBlocked = blocksUpdate(m_appState);
    m_appState = state;
    // ADR-0189 AD-3: the Resume origin belongs to the attempt on Connecting only. Any other
    // state ends it, so a later attempt can never inherit it.
    if (state != QLatin1String(kStateConnecting) && m_connectingFromHold) {
        m_connectingFromHold = false;
        emit connectingFromHoldChanged();
    }
    const bool isStreaming = inStream(m_appState);
    const bool isUpdateBlocked = blocksUpdate(m_appState);

    if (wasStreaming != isStreaming) {
        // Pitfall 6 / T-03-15: the settings page stops accepting writes for the duration.
        m_settings->setStreamingActive(isStreaming);
    }
    if (wasUpdateBlocked != isUpdateBlocked) {
        // Pitfall 8 / T-03-17 / D-41: so does the updater - replacing the binary a live session is
        // running from is not something this client does, and the window also waits out a start
        // and any failure shown in its place.
        m_updates->setStreamingActive(isUpdateBlocked);
    }

    // R6A: Profile and Settings open over Home, Connecting and Error. They are not views of the
    // states below, so one left open does not survive into them: a stream hides this window, and a
    // sign-in view or the restore splash has no menu to return from.
    if (state == QLatin1String(kStateStreaming) || state == QLatin1String(kStateSignedOut)
            || state == QLatin1String(kStateRestoring) || state == QLatin1String(kStateBlocked)) {
        if (m_inProfile) {
            setInProfile(false);
            resetProfileData();
        }
        setInSettings(false);
    }

    emit appStateChanged();
    updateDiagnosticsNotice();

    // The balance is read on every arrival at Home: after a restore, after a sign-in, and when a
    // session or a failure hands the customer back (CUST-06). A no-op unless signed in.
    if (state == QLatin1String(kStateHome)) {
        refreshBalance();
    }
}

void SeatHubClient::setSignedIn(bool signedIn)
{
    stopWalkAway(); // 06-07: a press keeps whatever PC the server holds.
    if (m_signedIn == signedIn) {
        return;
    }
    m_signedIn = signedIn;
    if (!signedIn) {
        // H13: an ACTIVE latch belongs to the account and attempt whose server word set it.
        m_activeTermsLatched = false;
        m_endReaskScheduled = false;
        ++m_endReaskToken;
        clearReturnOverLimit(); // 06-07: it was this account's return.
    }
    emit signedInChanged();
    updateDiagnosticsNotice();
}

void SeatHubClient::updateDiagnosticsNotice()
{
    const bool pending = !m_diagnosticsNoticeAcknowledged && m_signedIn
        && m_appState == QLatin1String(kStateHome) && !m_inSettings
        && m_updates->availableUpdate().isEmpty();
    if (m_diagnosticsNoticePending == pending) return;
    m_diagnosticsNoticePending = pending;
    emit diagnosticsNoticePendingChanged();
}

void SeatHubClient::acknowledgeDiagnosticsNotice()
{
    QSettings settings;
    settings.setValue(QStringLiteral("diagnosticsNoticeVersion"), kDiagnosticsNoticeVersion);
    settings.sync();
    // A failed local write is retried next launch, never surfaced as an upload/Play failure.
    m_diagnosticsNoticeAcknowledged = true;
    updateDiagnosticsNotice();
}

void SeatHubClient::setAttachedSession(const QString& sessionId)
{
    // C1: a genuinely new session id starts with no stream yet.
    const bool sessionChanged = sessionId != m_sessionId;
    if (sessionChanged) {
        m_streamStarted = false;
        // T073: the stream-start facts belong to one Play; a replacement starts with none.
        m_streamStart = StreamStartContext();
    }
    m_sessionId = sessionId;
    if (sessionChanged) {
        // 08-17 / B7: the screen snapshots the attempt it was opened for from this property.
        emit sessionIdChanged();
    }
    if (sessionId.isEmpty()) {
        m_sessionEnded = false;
        m_rentalOverByServer = false;
        // 04-29 (D1): with no session attached there is no cancelled attempt for Play to skip.
        m_attemptEndedByCancel = false;
        // H13: the ACTIVE terms belonged to that attached attempt.
        m_activeTermsLatched = false;
        m_endReaskScheduled = false;
        ++m_endReaskToken;
    }
}

void SeatHubClient::setAttachedSessionEnded(bool ended)
{
    m_sessionEnded = ended;
}

void SeatHubClient::setRenterPaired(bool paired)
{
    if (m_renterPaired == paired) {
        return;
    }
    m_renterPaired = paired;
    emit renterPairedChanged();
}

void SeatHubClient::setStartPath(const QString& path)
{
    const bool before = cancelMinimumApplies();
    if (m_startPath == path) {
        return;
    }
    m_startPath = path;
    emit startPathChanged();
    // With no server value the fallback (a `boot` start) follows the path, so its effective value
    // may have changed too.
    if (before != cancelMinimumApplies()) {
        emit cancelMinimumAppliesChanged();
    }
}

void SeatHubClient::setCancelMinimumAppliesState(bool hasValue, bool applies)
{
    const bool before = cancelMinimumApplies();
    m_hasCancelMinimumApplies = hasValue;
    m_cancelMinimumApplies = hasValue && applies;
    if (before != cancelMinimumApplies()) {
        emit cancelMinimumAppliesChanged();
    }
}

void SeatHubClient::interruptCancelledEngine()
{
    if (m_cancelStopRequested || !m_session || !m_session->active()) {
        return;
    }
    m_cancelStopRequested = true;
    m_session->interrupt();
}

EndReport SeatHubClient::newEndReport() const
{
    EndReport report;
    report.customerQuit = endIsCustomerQuit();
    // CUST-22 / ADR-0176: the customer's answer to the one end question, when this attempt has one.
    // Unanswered attempts (engine failure, network end, teardown) carry no `hold` at all, which is
    // what keeps the server's legacy behaviour for them (the field is optional on the wire).
    if (m_endChoiceHas) {
        report.hasHold = true;
        report.hold = m_endChoiceHold;
        // ADR-0203: the length the customer chose, from the dialog that answered. -1 when the answer
        // did not come from the real dialog (a test double, an engine answer with no length), and
        // then the body carries only `hold`.
        report.holdMinutes = m_endChoiceHold ? m_endChoiceHoldMinutes : -1;
        // 08-23 (B7, ADR-0203 AM-14): a fresh answer never mints the retired
        // `hold_minimum_disclosed` marker. A fresh active Hold describes and confirms its terms
        // with `active_end_confirmed` alone; an older saved record that carries the marker replays
        // it from the outbox, never from here, so `report.holdMinimumDisclosed` stays false.
        report.activeTerms = m_endChoiceActiveTerms;
    }
    return report;
}

void SeatHubClient::adoptEndChoice(const EndChoiceAnswer& answer)
{
    // One answer per attempt: a second signal from the same stream cannot overwrite the first, and
    // `beginSession()` clears both fields for the next stream.
    if (m_endChoiceHas) {
        return;
    }
    m_endChoiceHas = true;
    m_endChoiceHold = answer.hold;
    // H13: the answer arrives with its own length and drawn terms, captured where the question was
    // answered. Nothing here re-reads mutable dialog state, so a later relabel cannot rewrite it.
    m_endChoiceHoldMinutes = answer.hold ? answer.holdMinutes : -1;
    // 08-23 (B7, ADR-0203 AM-14): a fresh answer no longer claims the retired
    // `hold_minimum_disclosed` marker; only the persisted delivery mode (`active_end_confirmed`)
    // is kept for the active route.
    m_endChoiceActiveTerms = answer.activeTerms;
}

void SeatHubClient::onUpstreamSessionChanged()
{
    // The first engine is kept while an End question is open on it; its answer must still arrive.
    if (!m_session->upstreamSession() && inSecondStartGap() && seathub::endChoiceOpen()) {
        return;
    }
    if (m_engineAnswerConnection) {
        disconnect(m_engineAnswerConnection);
        m_engineAnswerConnection = QMetaObject::Connection();
    }
    EngineSession* engine = qobject_cast<EngineSession*>(m_session->upstreamSession());
    if (engine) {
        m_engineAnswerConnection = connect(engine, &EngineSession::endChoiceAnswered, this,
                                           &SeatHubClient::handleEndChoiceAnswered);
    }
}

void SeatHubClient::markCustomerDeliberateEnd()
{
    // ADR-0170 decision 3: a deliberate End is the customer's own quit, never a failed attempt. Set
    // before any report is built - `newEndReport()` reads it and adds `customerQuit`.
    m_customerQuit = true;
    m_manualEndObserved.store(true);
}

void SeatHubClient::handleEndChoiceAnswered(const EndChoiceAnswer& answer)
{
    // CUST-22 / ADR-0176 (R4 F12, R6): drop a late answer before adopting it. Either this attempt's
    // End is already on the wire (an independent end, a retry, a stop), or the session guard was
    // claimed while this answer was in flight; adopting then would send a second End and spend a
    // retry claim that belongs to the end already dispatched.
    // An answer given while the PC is being looked for: claiming it cancels that try.
    const bool streamLost = m_appState == QLatin1String(kStateReconnecting);
    const bool replacementActive = streamLost
        && m_reconnect.state() == seathub::StreamReconnect::State::Starting
        && m_session && m_session->active();
    const LostStreamEnd heldBack = m_lostEnd;
    if (m_endDispatchedForAttempt || (inControlPlaneSession() && !claimEnd())) {
        qCInfo(seathubClient) << "end answer dropped: this attempt's End is already on the wire";
        return;
    }
    adoptEndChoice(answer);
    ++m_endReaskToken; // 06-07: answered, so no running time may end the rental.
    // 06-07: a question asked again while a stopped engine closes can still be answered, and what
    // the customer then keeps is theirs.
    stopWalkAway();
    dispatchCustomerEnd();
    if (streamLost) {
        // The chosen End replaces the one saved when the connection dropped.
        if (heldBack.saved && heldBack.durable && m_hasSentEndEntry) {
            m_endOutbox.removeIfMatches(heldBack.entry);
        }
        m_lostEnd = LostStreamEnd();
        abandonReconnectOutcome();
        {
            std::lock_guard<std::mutex> lock(m_returnEndMutex);
            m_returnEnd.reset();
        }
        if (replacementActive) {
            // CR-03: the chosen End is saved and dispatched first. Keep the rental blocked until
            // the starting engine actually releases; do not finish Home/liveness/updater early.
            m_tryAbandoned.store(true, std::memory_order_relaxed);
            m_reconnectAbandoned.store(true, std::memory_order_relaxed);
            m_startupStopRequested.store(true, std::memory_order_relaxed);
            m_session->interrupt();
            return;
        }
        finishLostStream();
        return;
    }
    if (m_endStopRequested) {
        return;
    }
    if (!inControlPlaneSession()) {
        // No server End to dispatch; the local session still stops once.
        m_endStopRequested = true;
        interrupt();
        return;
    }
    // Both phases wait for `endDispatched()`: connecting has no stream to stop but still cancels
    // only after the End POST is on the wire; streaming stops the adapter then. This keeps the
    // ordering guarantee identical in both phases.
}

void SeatHubClient::dispatchCustomerEnd()
{
    if (m_endDispatchedForAttempt) {
        return;
    }
    m_endDispatchedForAttempt = true;
    m_endDelivery = m_endChoiceActiveTerms ? EndDelivery::Active : EndDelivery::Protected;
    if (m_endDelivery != EndDelivery::Protected) {
        // Only a fresh active answer (or the legacy in-stream path) is a deliberate quit at
        // dispatch. A guarded connecting End is classified as a quit only once the server accepts
        // it (contract 3.60.2).
        markCustomerDeliberateEnd();
    }
    if (!inControlPlaneSession()) {
        // The tracer and other token-less paths have no server End to carry the choice; the local
        // stream still ends once.
        m_endStopRequested = false;
        return;
    }
    // R4 F12: the duplicate End claim was made by `handleEndChoiceAnswered()` before this call, in
    // the same order as every other End. The outbox writes the answer with that one claim.
    EndReport report = newEndReport();
    EndOutbox::Entry written;
    const bool durable = m_endOutbox.put(m_sessionId, m_accountId, false, report, m_endDelivery,
                                         &written);
    captureSentEndIntent(m_sessionId, m_endDelivery, durable ? &written : nullptr);
    if (!durable) {
        qCWarning(seathubClient)
            << "end outbox write failed - this End has no durable record:" << m_sessionId;
        // CR-04: a failed save binds the reply to the volatile intent only; never to an older
        // same-mode file the rescan happened to find.
        m_hasSentEndEntry = false;
        rememberUnconfirmedEnd(m_sessionId, false, report, m_endDelivery);
    }
    setHomeStatus(QString::fromLatin1(kHomeEnding));
    m_teardown->teardown(m_sessionId, m_clientUuid, false, report, m_endDelivery,
                         m_sentEndToken);
}

void SeatHubClient::handleEndDispatched(const QString& sessionId, quint64 token)
{
    // Only the customer's answered question stops anything. Every other teardown (a pairing
    // failure, a pre-stream End, cleanup) owns its own state transition; this signal is the
    // dialog's post-dispatch handoff and nothing else.
    if (!m_endChoiceHas || sessionId != m_sessionId || m_endStopRequested) {
        return;
    }
    // The notice carries the identity of the send that produced it. A notice with no token, or
    // from a send this facade has already left behind, is not this attempt's answer and must not
    // stop the live engine.
    if (token == 0 || token != m_sentEndToken || sessionId != m_sentEndSessionId
        || m_accountId != m_sentEndAccountId || m_authEpoch != m_sentEndAuthEpoch) {
        return;
    }
    if (m_endDelivery == EndDelivery::Protected) {
        // H13: the guarded End is on the wire, but nothing irreversible happens until the server
        // accepts it. The engine may already have started; the acceptance handler stops it.
        return;
    }
    m_endStopRequested = true;
    EngineSession* engine = qobject_cast<EngineSession*>(m_session->upstreamSession());
    if (m_streamStarted && engine) {
        // The End (with the answer) is on the wire; now the local stream may stop. A 500 answer
        // later leaves the customer at Home and the outbox replays this exact body.
        engine->stopAfterEndDispatched();
    } else if (!m_streamStarted) {
        interrupt();
        // R7 F2 (WR-32): the pre-engine interrupt can leave Home "ready" (its teardown path resets
        // the status) while this End is still on the wire. The answered End owns Home until the
        // server answers, so put the outbox's "ending" label back after the interrupt.
        updateHomeStatusForEndOutbox();
    }
}

bool SeatHubClient::isLateStepOfEndedSession(const QString& sessionId) const
{
    return !sessionId.isEmpty() && !m_sessionId.isEmpty() && sessionId != m_sessionId;
}

bool SeatHubClient::endIsCustomerQuit() const
{
    if (m_customerQuit) {
        return true;
    }
    // The in-stream quit shortcut ends the engine without a word: the stream had started, the
    // engine named no failure for this attempt, and no termination line was logged, which only a
    // connection ended from the other side produces. A stream that really failed has one of the
    // three, so it is still reported as a failure.
    return m_streamStarted && !m_engineFailed
        && m_lastTerminationCode.load(std::memory_order_relaxed) == kNoTerminationCode;
}

EndEvidence SeatHubClient::currentEndEvidence() const
{
    EndEvidence evidence;
    evidence.streamStarted = m_streamStarted;
    evidence.engineFailed = m_engineFailed;
    const int first = m_firstNativeFaultCode.load(std::memory_order_relaxed);
    evidence.nativeFault = first != kNoTerminationCode;
    evidence.nativeFaultCode = evidence.nativeFault ? first : 0;
    return evidence;
}

QString SeatHubClient::endSentence(const QString& endReason, int minutesBilled, bool styled) const
{
    // Only a `CUSTOMER_ENDED` line depends on how this client saw the end; every other reason keeps
    // the sentence copy.md gives it.
    const QString presentation = endReason == QLatin1String("CUSTOMER_ENDED")
        ? deriveEndPresentation(currentEndEvidence()) : QString();
    return chargedHoldWording(
        endReasonSentence(endReason, minutesBilled, styled, presentation),
        m_attemptFromChargedHold);
}

void SeatHubClient::setRetryBusy(bool busy)
{
    if (m_retryBusy == busy) {
        return;
    }
    m_retryBusy = busy;
    emit retryBusyChanged();
}

void SeatHubClient::endAttachedSessionBeforeStream(bool failed)
{
    // A local (no access token) attempt has no control-plane session to end.
    if (!inControlPlaneSession()) {
        return;
    }
    setAttachedSessionEnded(true);
    // CR-04 / B3: one End intent owns this session's end. `interrupt()` also runs after an
    // accepted End to finish the attempt locally; by then this attempt's End is already on the
    // wire or resolved, and minting a second one would leave a fresh unconfirmed Legacy record
    // whose route never starts the controller's observation. A waiting Try again would then never
    // be released: the second acceptance clears the volatile, but the teardown completion already
    // saw an End owed and left Home "ending" with Play still busy. `m_endStopRequested` is this
    // attempt's "End dispatched or accepted" marker; `beginSession()` and the Conflict re-ask
    // reset it.
    if (m_endStopRequested) {
        return;
    }
    if (claimEnd()) {
        // V-OUTBOX (L06): the End is written to disk before the first POST, tagged to the account
        // that pressed it, so a crash or restart mid-teardown still re-sends it until the server
        // confirms. `put` never carries a credential - only the account id.
        EndOutbox::Entry written;
        const bool durable = m_endOutbox.put(m_sessionId, m_accountId, failed, newEndReport(),
                                             EndDelivery::Legacy, &written);
        captureSentEndIntent(m_sessionId, EndDelivery::Legacy, durable ? &written : nullptr);
        if (!durable) {
            // The record could not be written. The End is still attempted, but nothing durable
            // backs it: a restart cannot re-send it and Home must not claim it was saved.
            qCWarning(seathubClient)
                << "end outbox write failed - this End has no durable record:" << m_sessionId;
            // CR-04: bind the reply to the volatile intent only, never to an older same-mode file.
            m_hasSentEndEntry = false;
            // E-01: the End is still remembered for this run, so the paced drain retries it exactly
            // as it retries a saved record. The report is the one this POST carries, so the retry's
            // bytes are identical to the first send.
            // E-01: the End is still remembered for this run, so the paced drain retries it exactly
            // as it retries a saved record. The report is the one this POST carries, so the retry's
            // bytes are identical to the first send.
            rememberUnconfirmedEnd(m_sessionId, failed, EndReport());
        }
        // C-ENDING (screens.md §23): the End is unconfirmed either way, so Home shows the ending
        // state and Play stays disabled until the server confirms it - never ready before then.
        setHomeStatus(QString::fromLatin1(kHomeEnding));
        m_teardown->teardown(m_sessionId, m_clientUuid, failed, EndReport(), EndDelivery::Legacy,
                             m_sentEndToken);
    }
    // else: this session's teardown was already claimed - by `handleReadyForDeletion()` or by an
    // earlier call here for the same session - and is already running. A second failure while it
    // is in flight must not start a second one (T-06.6-50).
}

// 06.1's ADR item 4 / J-22: the same guard-claim-and-teardown sequence as
// `endAttachedSessionBeforeStream()`, carrying the report the engine or the server just produced,
// shared by `handlePairingFailed()`, the no-engine branch of `handlePairingCompleted()`,
// `handleStageFailed()`'s and `handleDisplayLaunchError()`'s pre-stream branches and the server-ended
// connecting branch of `handleSessionState()`.
//
// T026 / E20: it writes the End to the outbox first, exactly as the in-stream `handleReadyForDeletion()`
// does. Before this, a pre-stream End that met a network blip was posted once and lost: nothing durable
// backed it, so the server kept the session until its own timeout. Now the same `drainEndOutbox()` retry,
// the same restart re-send and the same "ending" Home state apply until the server confirms; the payload
// (`failed: true` plus this report) and the idempotent End endpoint are unchanged.
void SeatHubClient::endPreStreamSessionWithReport(const EndReport& report)
{
    // CUST-22 / ADR-0176 (R4 F13, R6 F2): this attempt ends here. Close the question before the
    // guard is claimed, so a refused or already-claimed End never leaves a live question.
    seathub::dismissEndChoice();
    if (!claimEnd()) {
        // This session's teardown was already claimed - by `handleReadyForDeletion()` or by an
        // earlier call here for the same session - and is already running (T-06.6-50).
        return;
    }
    EndOutbox::Entry written;
    const bool durable = m_endOutbox.put(m_sessionId, m_accountId, true, report,
                                         EndDelivery::Legacy, &written);
    captureSentEndIntent(m_sessionId, EndDelivery::Legacy, durable ? &written : nullptr);
    if (!durable) {
        qCWarning(seathubClient)
            << "end outbox write failed - this End has no durable record:" << m_sessionId;
        rememberUnconfirmedEnd(m_sessionId, true, report);
    }
    setHomeStatus(QString::fromLatin1(kHomeEnding));
    m_teardown->teardown(m_sessionId, m_clientUuid, true, report, EndDelivery::Legacy,
                         m_sentEndToken);
}

// ---------------------------------------------------------------------------
// T089 V-OUTBOX / V-WAKE / V-COUNTDOWN helpers
// ---------------------------------------------------------------------------

void SeatHubClient::setReconnectJitterProvider(std::function<double()> provider)
{
    m_reconnectJitterProvider = std::move(provider);
}

double SeatHubClient::reconnectJitter() const
{
    if (m_reconnectJitterProvider) {
        return m_reconnectJitterProvider();
    }
    return QRandomGenerator::global()->generateDouble() * 0.2;
}

int SeatHubClient::jitteredReconnectDelay(int baseMs) const
{
    // ADR-0066 decision 9 / V42: up to 20% jitter, never negative.
    const double jitter = qBound(0.0, reconnectJitter(), 0.2);
    return baseMs + int(baseMs * jitter);
}

void SeatHubClient::onNetworkBack()
{
    // V-WAKE (ADR-0083 decision 3): the network came back. This is a wake-up hint, never a
    // connectivity gate and never shown as "you are offline" - if it never fires the ordinary
    // retry schedule still runs. It starts the next attempt at once and resets the backoff.
    if (m_sse) {
        onClientThread(m_sse, [this]() { m_sse->wakeNow(); });
    }
    // V-OUTBOX (V42): a network return also re-sends an unconfirmed End at once and resets its pace.
    if (!m_accountId.isEmpty()
        && (m_endOutbox.hasQueuedForAccount(m_accountId) || hasUnconfirmedEndForAccount()
            || hasSavedCancelOtherThanAttached())) {
        m_endOutboxTimer->stop();
        m_endOutboxBackoffMs = kEndOutboxInitialBackoffMs;
        drainEndOutbox();
    }
    // ADR-0105: a returned network also sends any waiting evidence capsule and quality report.
    deliverEvidence();
    drainQualityOutbox();
}

void SeatHubClient::retryNow()
{
    // Home/offline `Try now` wakes the live-updates stream, the fallback read and any unconfirmed
    // End, which are what those surfaces are counting down. 04-30 T7 (Finding 1): it also reads
    // the wallet, so it can end the offline notice even when the stream is already up (or paused
    // with no fallback timer running) and no other answer will arrive.
    if (m_sse) {
        onClientThread(m_sse, [this]() { m_sse->wakeNow(); });
    }
    if (m_accountFallbackTimer->isActive()) {
        m_accountFallbackTimer->stop();
        fetchAccountStateFallback();
    }
    if (!m_accountId.isEmpty()
        && (m_endOutbox.hasQueuedForAccount(m_accountId) || hasUnconfirmedEndForAccount()
            || hasSavedCancelOtherThanAttached())) {
        m_endOutboxTimer->stop();
        m_endOutboxBackoffMs = kEndOutboxInitialBackoffMs;
        drainEndOutbox();
    }
    deliverEvidence();
    refreshBalance();
    // 04-30 T8 (review WR-03 = CR-03): when the start's own account read failed, this recovery is
    // the customer's first successful answer - re-read the account so Play stops showing the error.
    // `readAccount()` clears `m_accountFailed` before posting, so a second Try now starts no second
    // read.
    if (m_account.isEmpty() && m_accountFailed) {
        readAccount();
    }
}

void SeatHubClient::resolveEndAnswer(EndAnswerOrigin origin, quint64 token,
                                     const QString& sessionId, EndDelivery delivery,
                                     EndAnswerKind kind, const QString& state,
                                     const EndOutbox::Entry* sentEntry,
                                     const SessionInfo* finalSession,
                                     const QHash<QString, quint64>* siblingOwners,
                                     bool accountCurrent)
{
    Q_UNUSED(state)
    if (sessionId.isEmpty()) {
        return;
    }
    // The delayed answer belongs to the exact intent/account/attempt that sent it. The send-time
    // token is allocated once per intent; a reply that does not match it is from an older send (or
    // no send of ours) and must not touch the disk or re-ask. Token 0 is a record this process does
    // not own (a restart replay): its bytes may be retired, but it never drives attached effects.
    // 08-27 T2 (WR-02): a WaitingRelease record is a recovered waiting seat, not an attached
    // attempt, so its liveness does not require the session to be the attached one.
    const bool waitingRelease = delivery == EndDelivery::WaitingRelease;
    const bool live = token != 0 && token == m_sentEndToken
        && sessionId == m_sentEndSessionId && (waitingRelease || sessionId == m_sessionId)
        && m_accountId == m_sentEndAccountId && m_authEpoch == m_sentEndAuthEpoch;
    if (token != 0 && !live) {
        return;
    }
    const EndOutbox::Entry* owned = sentEntry;
    EndOutbox::Entry fallback;
    if (!owned && m_hasSentEndEntry) {
        fallback = m_sentEndEntry;
        owned = &fallback;
    }
    const auto retire = [&]() {
        if (owned && !owned->path.isEmpty()) {
            const QHash<QString, quint64>* owners = siblingOwners;
            if (!owners && live) {
                owners = &m_sentEndSiblingOwners;
            }
            retireOwnedEndEntry(*owned, token, owners);
        }
        if (live) {
            m_hasSentEndEntry = false;
        }
    };

    if (kind == EndAnswerKind::Accepted) {
        // Contract 3.60.2: a matching 200 Session ENDING or terminal accepts this intent. Retire
        // only the bytes this intent read; the teardown controller observes the rest. A removal
        // that the disk refuses is retried on the drain pace, never re-sent.
        retire();
        if (live) {
            clearUnconfirmedEndForIntent(sessionId, delivery, m_sentEndAccountId,
                                         m_sentEndAuthEpoch);
        }
        // 06-07: the server keeps the PC in the step that accepts the End. This branch can run twice
        // for one End, so the cleared id makes it one start.
        if (live && sessionId == m_walkAwaySessionId) {
            m_walkAwaySessionId.clear();
            m_walkAwayPauseMs = 1000;
            m_walkAwayClock.start();
            findHoldOfWalkAway();
        }
        if (waitingRelease) {
            // 08-27 T2 (WR-02): a recovered waiting seat's confirmed End hold. There is no
            // attached attempt to stop or observe: clear the recovered seat only while it still
            // names this exact session, and refresh account state so a READY conversion that won
            // first stays visible on Home. A restart replay (token 0) does the same for the
            // account signed in now, never for a switched account.
            if (accountCurrent) {
                if (!m_heldWaitSessionId.isEmpty() && m_heldWaitSessionId == sessionId) {
                    clearHeldWait();
                }
                readAccount();
            }
            return;
        }
        if (live && delivery == EndDelivery::Protected && !m_endStopRequested) {
            // The irreversible stop and the deliberate-quit classification were held back until
            // the server accepted the guarded terms.
            markCustomerDeliberateEnd();
            m_endStopRequested = true;
            EngineSession* engine = m_session ? qobject_cast<EngineSession*>(m_session->upstreamSession())
                                              : nullptr;
            if (m_streamStarted && engine) {
                engine->stopAfterEndDispatched();
            } else if (!m_streamStarted) {
                interrupt();
                updateHomeStatusForEndOutbox();
            }
        }
        // B1: the drain answers with no controller observing. On an accepted attached End the
        // controller starts the same verify the controller's own POST would have. Blocker 3: this
        // is not limited to the guarded route - a free accepted End leaves the same session to be
        // confirmed, and a waiting Try again must not turn into a Play before that proof arrives.
        // A failed start's End is a free one: with a Try again waiting on it the same proof is
        // needed, or nothing would ever release that press.
        if (origin == EndAnswerOrigin::Drain && live && m_teardown
            && (delivery == EndDelivery::Protected || m_retryBusy)) {
            m_teardown->observe(sessionId, token);
        }
        // B2: the drain's owned read is the proof for an intent this facade still owns. An ENDING
        // body continues in the controller's verify; a terminal body - or the canonical missing
        // answer, which passes no session - ends the attached attempt exactly as the controller's
        // own accepted completion does.
        if (origin == EndAnswerOrigin::OwnedRead && live && m_teardown) {
            if (finalSession != nullptr && !finalSession->isTerminal()) {
                m_teardown->observe(sessionId, token);
            } else {
                handleTeardownCompleted(finalSession ? *finalSession : SessionInfo(),
                                        sessionId);
            }
        }
        return;
    }
    if (kind == EndAnswerKind::Conflict) {
        // The guarded route (or a waiting seat's release) refused because the session is locked
        // ACTIVE. Resolve only the sent intent while its bytes still match on disk; a newer active
        // record stays.
        retire();
        if (waitingRelease) {
            if (live) {
                clearUnconfirmedEndForIntent(sessionId, delivery, m_sentEndAccountId,
                                             m_sentEndAuthEpoch);
            }
            if (!accountCurrent) {
                return;
            }
            // 08-27 T2 (WR-02): the pre-stream waiting-release record is spent (retired above),
            // never turned into ACTIVE consent. Refresh account state, clear the recovered seat
            // while it still names this session, and open the active End question only when this
            // exact session is the currently attached attempt; otherwise no dialog opens.
            if (!m_heldWaitSessionId.isEmpty() && m_heldWaitSessionId == sessionId) {
                clearHeldWait();
            }
            readAccount();
            if (m_sessionId.isEmpty() || m_sessionId != sessionId) {
                return;
            }
            // Same attached attempt: fall through to the conflict effects below.
        } else if (!live) {
            return;
        }
        clearUnconfirmedEndForIntent(sessionId, delivery, m_sentEndAccountId, m_sentEndAuthEpoch);
        // Blocker 1: the refused End is gone, so the durable predecessor it shadowed is no longer
        // suppressed by it. With the capture dropped, the next drain may send it as an ordinary
        // candidate instead of letting it rot behind an intent that no longer exists.
        if (m_capturedEndPredecessor.valid
            && m_capturedEndPredecessor.entry.sessionId == sessionId) {
            m_capturedEndPredecessor = CapturedEndPredecessor();
        }

        bool newerActive = false;
        for (const EndOutbox::Entry& entry : m_endOutbox.entriesForAccount(m_accountId)) {
            if (entry.sessionId == sessionId && entry.delivery == EndDelivery::Active) {
                newerActive = true;
                break;
            }
        }
        m_activeTermsLatched = true;
        // The second question starts with the first answer, read before it is dropped below. A kept
        // record sent from the waiting release has no answer here and meant `Cancel my session`.
        if (m_endChoiceHas) {
            m_endReaskFirst = EndChoiceAnswer{m_endChoiceHold, m_endChoiceHoldMinutes, false};
        } else if (delivery == EndDelivery::WaitingRelease) {
            m_endReaskFirst = EndChoiceAnswer{false, -1, false};
        } else {
            m_endReaskFirst = EndChoiceAnswer{true, 10, false};
        }
        // The refused intent is not this attempt's answer: a fresh second answer is.
        m_endChoiceHas = false;
        m_endChoiceHold = false;
        m_endChoiceHoldMinutes = -1;
        m_endChoiceHoldDisclosed = false;
        m_endChoiceActiveTerms = false;
        // A refused guarded End is not the attempt's end: Try again's wait ends here, and a fresh
        // answer may claim the same attempt again.
        m_teardownGuard.reset();
        m_endDispatchedForAttempt = false;
        setRetryBusy(false);
        // A rental that ended before this refusal arrived has nothing left to ask about.
        if (!newerActive && !m_rentalOverByServer) {
            scheduleEndReask();
        }
        return;
    }
    if (kind == EndAnswerKind::NotFound) {
        // A bare 404 is not proof. Keep the record; the drain reconciles it through the
        // authenticated owned-session read.
        scheduleEndOutboxRetry();
        return;
    }
    // Pending (matching pre-ACTIVE/ACTIVE 200, wrong id, malformed), auth, retryable or refused:
    // the exact request is kept and retried at the existing pace. Home stays ending. A failed
    // report after the engine already failed never restarts it or manufactures a stop.
    scheduleEndOutboxRetry();
}

void SeatHubClient::showWaitingReleaseUnconfirmed(const QString& sessionId, const QString& error,
                                                  const QString& reference, bool accountCurrent)
{
    if (!accountCurrent || m_heldWaitSessionId != sessionId) {
        return;
    }
    if (!m_heldWait.value(QStringLiteral("active")).toBool()) {
        return;
    }
    // Unconfirmed or refused: the seat stays shown with the server's own sentence and reference;
    // when the answer carried none, the same local retry sentence this screen already uses. Busy
    // clears so the customer may press End hold again; the record stays queued for the next retry.
    const QString sentence =
        !error.isEmpty()
            ? error
            : SeatHubFailure::local(
                  QStringLiteral("We couldn't end this hold. Try again in a moment.")).error;
    setHeldWait(true, sessionId, m_heldWait.value(QStringLiteral("minutes")).toInt(),
                m_heldWait.value(QStringLiteral("noLimit")).toBool(),
                m_heldWait.value(QStringLiteral("billingFrom")).toString(),
                m_heldWait.value(QStringLiteral("startPath")).toString(),
                m_heldWait.value(QStringLiteral("cancelMinimumApplies")).toBool(), sentence,
                reference, false);
}

void SeatHubClient::handleTeardownEndAnswered(const QString& sessionId, quint64 token,
                                              int statusCode, int kind, const QString& state)
{
    Q_UNUSED(statusCode)
    resolveEndAnswer(EndAnswerOrigin::Controller, token, sessionId, m_sentEndDelivery,
                     static_cast<EndAnswerKind>(kind), state, nullptr);
}

void SeatHubClient::rememberUnconfirmedEnd(const QString& sessionId, bool failed,
                                           const EndReport& report, EndDelivery delivery)
{
    // V-OUTBOX: the disk record could not be written. The End still has to hold Play back for this
    // run - the server still holds the session - but it is not crash-durable, and nothing may tell
    // the customer otherwise. The tag is this account, so a replaced sign-in cannot clear it.
    m_unconfirmedEndSessionId = sessionId;
    m_unconfirmedEndAccountId = m_accountId;
    m_unconfirmedEndAuthEpoch = m_authEpoch;
    m_unconfirmedEndFailed = failed;
    m_unconfirmedEndReport = report;
    m_unconfirmedEndDelivery = delivery;
}

void SeatHubClient::captureSentEndIntent(const QString& sessionId, EndDelivery delivery,
                                         const EndOutbox::Entry* exact)
{
    // Blocker 4: the intent's own delivery travels with it. The clear sites must not read
    // `m_endDelivery`, which the attempt's `beginSession()` resets to Legacy and a later dispatch
    // overwrites.
    m_sentEndDelivery = delivery;
    m_sentEndSessionId = sessionId;
    m_sentEndAccountId = m_accountId;
    m_sentEndAuthEpoch = m_authEpoch;
    // A new intent gets a new identity. It is preserved across a retry or a memory-to-disk
    // promotion, and it is never written to the wire or to disk.
    m_sentEndToken = ++m_intentTokenSeq;
    m_hasSentEndEntry = false;
    m_sentEndSiblingOwners.clear();
    if (sessionId.isEmpty() || m_accountId.isEmpty() || exact == nullptr
        || exact->path.isEmpty()) {
        // A failed save (or a caller with no durable record) binds only the volatile intent.
        return;
    }
    // The exact record just written or selected for replay; never a rescan by mode.
    m_sentEndEntry = *exact;
    m_hasSentEndEntry = true;
    // This intent now owns that exact path. A drain reply sent for an earlier intent at the same
    // path - even one whose bytes are identical - may not retire it.
    m_endRecordOwners.insert(exact->path, m_sentEndToken);
    // CR-07: a sibling's bytes alone cannot tell two in-process intents apart. Snapshot each
    // sibling's owning token now, so a reply for this intent may retire a sibling only while it
    // still belongs to the same owner.
    for (const QString& sibling : exact->supersededPaths) {
        m_sentEndSiblingOwners.insert(sibling, m_endRecordOwners.value(sibling, 0));
    }
}

bool SeatHubClient::persistUnconfirmedEnd()
{
    if (m_unconfirmedEndSessionId.isEmpty() || m_unconfirmedEndAccountId != m_accountId) {
        return false;
    }
    // A repaired directory (the customer freed space, a policy allowed the write) or a later launch
    // can still make this End durable. Only then does it stop being an in-memory intent.
    EndOutbox::Entry written;
    if (m_endOutbox.put(m_unconfirmedEndSessionId, m_unconfirmedEndAccountId,
                        m_unconfirmedEndFailed, m_unconfirmedEndReport,
                        m_unconfirmedEndDelivery, &written)) {
        // Promotion keeps the intent's identity: the token that has been retrying the in-memory
        // intent now owns the bytes it was promoted to, so its own reply retires them.
        if (m_sentEndToken != 0 && m_unconfirmedEndSessionId == m_sentEndSessionId
            && !written.path.isEmpty()) {
            m_sentEndEntry = written;
            m_hasSentEndEntry = true;
            m_endRecordOwners.insert(written.path, m_sentEndToken);
        }
        m_unconfirmedEndSessionId.clear();
        m_unconfirmedEndAccountId.clear();
        return true;
    }
    return false;
}

void SeatHubClient::clearUnconfirmedEnd(const QString& sessionId)
{
    if (!sessionId.isEmpty() && m_unconfirmedEndSessionId == sessionId) {
        m_unconfirmedEndSessionId.clear();
        m_unconfirmedEndAccountId.clear();
    }
}

void SeatHubClient::clearUnconfirmedEndForIntent(const QString& sessionId, EndDelivery delivery,
                                                 const QString& accountId, quint64 authEpoch)
{
    // Reply-driven clear: only the exact volatile intent this answer resolves may be released, so
    // a newer unsaved answer on a different route, account or auth generation survives.
    if (!sessionId.isEmpty() && m_unconfirmedEndSessionId == sessionId
        && m_unconfirmedEndDelivery == delivery
        && (accountId.isEmpty() || m_unconfirmedEndAccountId == accountId)
        && (authEpoch == 0 || m_authEpoch == authEpoch)) {
        m_unconfirmedEndSessionId.clear();
        m_unconfirmedEndAccountId.clear();
    }
}

quint64 SeatHubClient::endOutboxSendToken(const EndOutbox::Entry& entry) const
{
    if (!entry.path.isEmpty()) {
        return m_endRecordOwners.value(entry.path, 0);
    }
    // A volatile (unsaved) intent has no path: the live token is its only identity.
    if (!entry.sessionId.isEmpty() && entry.sessionId == m_sentEndSessionId) {
        return m_sentEndToken;
    }
    return 0;
}

bool SeatHubClient::endOutboxReplyOwnsEntry(const EndOutbox::Entry& entry,
                                            quint64 sendToken) const
{
    if (sendToken == 0) {
        // Detached: this process holds no live owner for the path, so its exact bytes may be
        // retired - byte identity is all a recovered record has. A live owner (a newer intent that
        // has not been answered yet) keeps the bytes; `removeIfMatches` still refuses a replacement.
        if (!entry.path.isEmpty() && m_endRecordOwners.value(entry.path, 0) != 0) {
            return false;
        }
        return true;
    }
    if (!entry.path.isEmpty()) {
        return m_endRecordOwners.value(entry.path, 0) == sendToken;
    }
    return sendToken != 0 && sendToken == m_sentEndToken
        && entry.sessionId == m_sentEndSessionId;
}

EndOutbox::Entry SeatHubClient::endEntryWithOwnedSiblings(
    const EndOutbox::Entry& entry, const QHash<QString, quint64>* siblingOwners) const
{
    if (!siblingOwners
        || (entry.supersededPaths.isEmpty() && entry.supersededFingerprints.isEmpty())) {
        return entry;
    }
    // CR-07: match a sibling by its bytes only while its path still belongs to the owner it had
    // when this intent was sent. A root rewritten by a newer intent - even byte-identically - is
    // that intent's to retire, never this reply's.
    EndOutbox::Entry filtered = entry;
    filtered.supersededPaths.clear();
    filtered.supersededFingerprints.clear();
    for (int i = 0; i < entry.supersededPaths.size(); ++i) {
        const QString& path = entry.supersededPaths.at(i);
        const quint64 expected = siblingOwners->value(path, 0);
        if (m_endRecordOwners.value(path, 0) != expected) {
            continue;
        }
        filtered.supersededPaths.append(path);
        filtered.supersededFingerprints.append(entry.supersededFingerprints.value(i));
    }
    return filtered;
}

bool SeatHubClient::capturedEndPredecessorMatchesDisk(const QString& accountId)
{
    if (!m_capturedEndPredecessor.valid) {
        return false;
    }
    for (const EndOutbox::Entry& entry : m_endOutbox.entriesForAccount(accountId)) {
        if (entry.path == m_capturedEndPredecessor.entry.path
            && entry.fingerprint == m_capturedEndPredecessor.entry.fingerprint) {
            return m_endRecordOwners.value(entry.path, 0)
                == m_capturedEndPredecessor.owner;
        }
    }
    return false;
}

bool SeatHubClient::retireOwnedEndEntry(const EndOutbox::Entry& entry, quint64 sendToken,
                                        const QHash<QString, quint64>* siblingOwners)
{
    const EndOutbox::Entry target = endEntryWithOwnedSiblings(entry, siblingOwners);
    const bool removed = m_endOutbox.removeIfMatches(target);
    if (!removed) {
        // A failure is only a cleanup problem when the exact bytes this reply answered are still on
        // disk (a held or locked file). A different record at the same path is a newer intent's:
        // this reply must not park it as pending cleanup, which would keep it out of selection.
        bool replaced = false;
        if (!target.path.isEmpty()) {
            QFile current(target.path);
            if (current.open(QIODevice::ReadOnly)) {
                replaced = current.readAll() != target.fingerprint;
            }
        }
        if (replaced) {
            // A newer record at this path is still queued and eligible; the paced drain sends it
            // under its own intent.
            scheduleEndOutboxRetry();
            return false;
        }
        // The answer resolved the intent but the disk still holds it (a held sibling, a locked
        // file). Remember it for cleanup only; it is never sent again.
        bool known = false;
        for (const PendingEndCleanup& pending : m_endCleanupPending) {
            if (pending.entry.path == entry.path
                && pending.entry.fingerprint == entry.fingerprint
                && pending.token == sendToken) {
                known = true;
                break;
            }
        }
        if (!known) {
            PendingEndCleanup pending;
            pending.entry = target;
            pending.token = sendToken;
            if (siblingOwners) {
                pending.siblingOwners = *siblingOwners;
            }
            m_endCleanupPending.append(pending);
            // CR-07/W1: a cleanup that could not finish now is retried on the paced drain, so the
            // resolved record does not wait for an unrelated wake to disappear.
            scheduleEndOutboxRetry();
        }
        return false;
    }
    if (!entry.path.isEmpty() && m_endRecordOwners.value(entry.path, 0) == sendToken) {
        m_endRecordOwners.remove(entry.path);
    }
    return true;
}

bool SeatHubClient::retryPendingEndCleanup()
{
    bool removedAny = false;
    for (int i = m_endCleanupPending.size() - 1; i >= 0; --i) {
        const PendingEndCleanup pending = m_endCleanupPending.at(i);
        if (!endOutboxReplyOwnsEntry(pending.entry, pending.token)) {
            // A newer intent replaced this path: the bytes are not ours to remove.
            m_endCleanupPending.removeAt(i);
            continue;
        }
        const EndOutbox::Entry target =
            endEntryWithOwnedSiblings(pending.entry,
                                      pending.siblingOwners.isEmpty() ? nullptr
                                                                      : &pending.siblingOwners);
        if (m_endOutbox.removeIfMatches(target)) {
            m_endCleanupPending.removeAt(i);
            if (!pending.entry.path.isEmpty()
                && m_endRecordOwners.value(pending.entry.path, 0) == pending.token) {
                m_endRecordOwners.remove(pending.entry.path);
            }
            removedAny = true;
        }
    }
    if (!m_endCleanupPending.isEmpty()) {
        // CR-07: still pending after this pass - keep the paced retry armed until it clears.
        scheduleEndOutboxRetry();
    }
    return removedAny;
}

bool SeatHubClient::hasUnconfirmedEndForAccount() const
{
    return !m_unconfirmedEndSessionId.isEmpty() && !m_accountId.isEmpty()
        && m_unconfirmedEndAccountId == m_accountId;
}

bool SeatHubClient::hasUnconfirmedEnd(const QString& sessionId) const
{
    return !sessionId.isEmpty() && m_unconfirmedEndSessionId == sessionId;
}

void SeatHubClient::updateHomeStatusForEndOutbox()
{
    if (!m_accountId.isEmpty()
        && (m_endOutbox.hasQueuedForAccount(m_accountId) || hasUnconfirmedEndForAccount()
            || hasSavedCancelOtherThanAttached())) {
        // C-ENDING (screens.md §23): Home shows the ending state, never ready, while an End is
        // saved - or, when the write failed, still remembered for this run - but not confirmed,
        // or while a strict Cancel saved for another session still waits for its answer (08-62).
        setHomeStatus(QString::fromLatin1(kHomeEnding));
    }
}

void SeatHubClient::scheduleEndOutboxRetry()
{
    // V-OUTBOX (V42): 1 s doubling with up to 20% jitter to a 10 s cap.
    m_endOutboxTimer->start(jitteredReconnectDelay(m_endOutboxBackoffMs));
    m_endOutboxBackoffMs = qMin(m_endOutboxBackoffMs * 2, kEndOutboxMaxBackoffMs);
}

void SeatHubClient::drainCancelOutbox()
{
    // ADR-0187 AD-1: strict-cancel records are replayed on the same triggers as End records but
    // have their own one-at-a-time guard and counters - an End in flight must not stop a cancel,
    // and a cancel answer must never clear the End outbox's state.
    if (m_cancelOutboxInFlight || m_accountId.isEmpty()) {
        return;
    }
    const QString accountId = m_accountId;
    const quint64 epoch = m_authEpoch;
    const QList<EndOutbox::CancelEntry> entries = m_endOutbox.cancelEntriesForAccount(accountId);
    if (entries.isEmpty()) {
        return;
    }
    m_cancelOutboxInFlight = true;
    auto remaining = std::make_shared<int>(entries.size());
    for (const EndOutbox::CancelEntry& entry : entries) {
        m_controlPlane->cancelSession(
            entry.sessionId,
            [this, accountId, epoch, sessionId = entry.sessionId, remaining](
                ControlPlaneClient::CancelOutcome outcome) {
                onClientThread(this, [this, accountId, epoch, sessionId, outcome, remaining]() {
                    if (m_accountId == accountId && m_authEpoch == epoch) {
                        if (outcome == ControlPlaneClient::CancelOutcome::Unconfirmed) {
                            // The server may still own it: keep the record and try again later
                            // through the same paced retry the End outbox uses.
                            scheduleEndOutboxRetry();
                        } else {
                            // Confirmed a cancel, or the session is ACTIVE and the ordinary End
                            // question owns it: either way the strict record is spent and no
                            // `/end` is ever sent from here. The attached attempt acts on the
                            // answer below.
                            m_endOutbox.removeCancel(sessionId, accountId);
                        }
                    }
                    if (--(*remaining) <= 0) {
                        m_cancelOutboxInFlight = false;
                        if (m_accountId != accountId || m_authEpoch != epoch) {
                            // 08-62: the signed-in account changed while the cancel was unanswered;
                            // drain the current account's records under its own token. An empty
                            // account (signed out) returns at the top; another account's records
                            // are never included in this drain.
                            drainCancelOutbox();
                            return;
                        }
                        // 08-62 (I6-1): the last saved Cancel got its answer; Home leaves the
                        // ending state and a held Play continues when nothing else is owed.
                        continueEndOutboxFollowUp(accountId, epoch);
                    }
                    // The repeat answered the Cancel the screen is still waiting on. An attempt that
                    // is already over, or whose End the customer has answered, is left alone. Last,
                    // because this may open the End question or start a kept engine.
                    if (outcome != ControlPlaneClient::CancelOutcome::Unconfirmed
                        && m_accountId == accountId && m_authEpoch == epoch
                        && m_sessionId == sessionId && m_cancelRequested && !m_sessionEnded
                        && !m_endDispatchedForAttempt) {
                        applyStrictCancelAnswer(nullptr, sessionId, outcome);
                    }
                });
            },
            entry.bootCancelMinimumDisclosed);
    }
}

void SeatHubClient::drainEndOutbox()
{
    // ADR-0105: every End-outbox trigger (launch, sign-in, before the next Play, the paced retry
    // timer) also sends waiting evidence capsules; it has its own one-at-a-time guard and never
    // waits on the End drain below. The quality outbox rides the same triggers (network return,
    // retry timer, before the next Play); its own guards keep a second drain from doubling a send.
    deliverEvidence();
    drainQualityOutbox();
    drainCancelOutbox();
    // One drain at a time: launch, sign-in, network-back, before-Play and the retry timer can all
    // ask at once, and a second concurrent drain would post every record twice.
    if (m_endOutboxInFlight) {
        return;
    }
    if (m_accountId.isEmpty()) {
        return;
    }
    // Scoped to the account that started this drain: a late answer for a superseded sign-in must
    // not clear - or set - the current account's Home state, and must not touch another account's
    // record (that record is never this drain's to send or remove).
    const QString accountId = m_accountId;
    const quint64 epoch = m_authEpoch;
    // V-OUTBOX: an intent whose write once failed gets another chance to become durable on every
    // drain trigger, so a repaired destination is picked up without any new machinery.
    persistUnconfirmedEnd();
    // A reply already resolved an intent whose disk removal failed. Retry only the removal, on this
    // same pace: the bytes are confirmed and must never be POSTed a second time.
    const bool cleanedUp = retryPendingEndCleanup();
    QList<EndOutbox::Entry> queued = m_endOutbox.entriesForAccount(accountId);
    // CR-05: a captured predecessor is never a POST candidate. Validate its snapshot against the
    // disk and this account: any newer owner or different bytes drops the capture and returns the
    // record to ordinary selection. While it stands, the next drain is a cleanup-only owned read.
    if (m_capturedEndPredecessor.valid) {
        bool stillCaptured = m_capturedEndPredecessor.accountId == accountId
            && m_capturedEndPredecessor.authEpoch == epoch;
        if (stillCaptured) {
            stillCaptured = false;
            for (const EndOutbox::Entry& candidate : queued) {
                if (candidate.path == m_capturedEndPredecessor.entry.path
                    && candidate.fingerprint == m_capturedEndPredecessor.entry.fingerprint) {
                    stillCaptured = true;
                    break;
                }
            }
            stillCaptured = stillCaptured
                && m_endRecordOwners.value(m_capturedEndPredecessor.entry.path, 0)
                    == m_capturedEndPredecessor.owner;
        }
        if (!stillCaptured) {
            m_capturedEndPredecessor = CapturedEndPredecessor();
        } else if (!m_endOutboxInFlight && !hasUnconfirmedEndForAccount()) {
            // Blocker 1: a captured predecessor is only ever shadowed by a volatile End that is
            // still unsent or in flight. Reading it now would retire a record the very POST about
            // to be retried still needs, and it would hide the volatile's own retry behind a
            // cleanup read. The capture waits until the volatile is confirmed or gone.
            const CapturedEndPredecessor captured = m_capturedEndPredecessor;
            const QString sessionId = captured.entry.sessionId;
            ++m_endOutboxPending;
            m_endOutboxInFlight = true;
            m_endOutbox.noteEvent(QStringLiteral("drain"), QString(), QStringLiteral("none"), 1);
            m_controlPlane->fetchSession(
                sessionId, [this, sessionId, accountId, epoch, captured](
                               const ControlPlaneResult& read) {
                    onClientThread(this, [this, sessionId, accountId, epoch, captured, read]() {
                        if (m_endOutboxPending > 0 && --m_endOutboxPending == 0) {
                            m_endOutboxInFlight = false;
                        }
                        if (accountId != m_accountId || epoch != m_authEpoch) {
                            return;
                        }
                        SessionInfo info;
                        const bool canonicalMissing = read.statusCode == 404
                            && ControlPlaneClient::isCanonicalError(read);
                        const bool terminal =
                            read.ok && read.statusCode == 200 && SessionInfo::parse(read.body, &info)
                            && info.id == sessionId
                            && (info.state == QLatin1String("ENDING") || info.isTerminal());
                        if (canonicalMissing || terminal) {
                            // Retire exactly the captured bytes, and only while the disk and the
                            // path owner still match the capture.
                            if (m_capturedEndPredecessor.valid
                                && m_capturedEndPredecessor.entry.path == captured.entry.path
                                && m_capturedEndPredecessor.entry.fingerprint
                                    == captured.entry.fingerprint) {
                                if (capturedEndPredecessorMatchesDisk(accountId)) {
                                    retireOwnedEndEntry(captured.entry, captured.owner,
                                                        &captured.siblingOwners);
                                }
                                // Proof for the captured bytes (or a replacement that changed
                                // them) ends the capture; a changed disk is left to ordinary
                                // selection.
                                m_capturedEndPredecessor = CapturedEndPredecessor();
                            }
                        } else {
                            // Inconclusive: the capture stays the subject of the next read.
                            scheduleEndOutboxRetry();
                        }
                        continueEndOutboxFollowUp(accountId, epoch);
                    });
                });
            return;
        }
    }
    // A record still waiting for its own cleanup is not a new intent: it is neither sent again nor
    // allowed to become a second POST.
    QList<EndOutbox::Entry> entries;
    for (const EndOutbox::Entry& candidate : queued) {
        if (m_capturedEndPredecessor.valid
            && !candidate.path.isEmpty()
            && candidate.path == m_capturedEndPredecessor.entry.path
            && candidate.fingerprint == m_capturedEndPredecessor.entry.fingerprint) {
            continue;
        }
        bool resolved = false;
        for (const PendingEndCleanup& pending : m_endCleanupPending) {
            // Only the exact resolved intent is excluded. A newer record at the same path with
            // different bytes (a replacement written while the old reply was in flight) is its own
            // eligible intent and must never be suppressed by the older cleanup.
            if (!pending.entry.path.isEmpty() && pending.entry.path == candidate.path
                && pending.entry.fingerprint == candidate.fingerprint) {
                resolved = true;
                break;
            }
        }
        if (!resolved) {
            entries.append(candidate);
        }
    }
    if (hasUnconfirmedEndForAccount() && !m_unconfirmedEndSessionId.isEmpty()) {
        // E-01 / Task 2: a newer volatile intent takes precedence over an older durable candidate
        // for the same session. The older bytes stay on disk (they are not this run's End) but are
        // never the record this run POSTs, and it is sent even though a file exists.
        for (int i = entries.size() - 1; i >= 0; --i) {
            if (entries.at(i).sessionId == m_unconfirmedEndSessionId) {
                // CR-05: the durable record this volatile intent shadows is captured once. It is
                // never the POST this run sends; only the authenticated owned read below retires
                // it, and only while its bytes and path owner still match this snapshot.
                if (!m_capturedEndPredecessor.valid && !entries.at(i).path.isEmpty()) {
                    m_capturedEndPredecessor.valid = true;
                    m_capturedEndPredecessor.entry = entries.at(i);
                    m_capturedEndPredecessor.owner =
                        m_endRecordOwners.value(entries.at(i).path, 0);
                    m_capturedEndPredecessor.accountId = accountId;
                    m_capturedEndPredecessor.authEpoch = epoch;
                    for (const QString& sibling : entries.at(i).supersededPaths) {
                        m_capturedEndPredecessor.siblingOwners.insert(
                            sibling, m_endRecordOwners.value(sibling, 0));
                    }
                }
                entries.removeAt(i);
            }
        }
        EndOutbox::Entry entry;
        entry.sessionId = m_unconfirmedEndSessionId;
        entry.failed = m_unconfirmedEndFailed;
        entry.report = m_unconfirmedEndReport;
        entry.delivery = m_unconfirmedEndDelivery;
        entries.append(entry);
    }
    if (entries.isEmpty()) {
        // A cleanup that just succeeded is the only thing that may reveal Home here; otherwise the
        // ending state has another reason to stand. B3: a waiting Try again continues once.
        if (cleanedUp) {
            continueEndOutboxFollowUp(accountId, epoch);
        }
        return;
    }
    // C-ENDING (screens.md §23): a record this drain is about to send is an End saved but not yet
    // confirmed, so Home shows the ending state until an answer confirms it - including straight
    // after a restart, when the record was written by an earlier run.
    updateHomeStatusForEndOutbox();
    m_endOutboxInFlight = true;
    m_endOutboxPending = entries.size();
    m_endOutbox.noteEvent(QStringLiteral("drain"), QString(), QStringLiteral("none"),
                          int(entries.size()));
    for (const EndOutbox::Entry& entry : entries) {
        const QString sessionId = entry.sessionId;
        const EndDelivery delivery = entry.delivery;
        // Who owned this record when the POST left. A reply may retire the bytes only while the
        // same intent still owns them; a newer intent that rewrote the path - even identical
        // bytes - outranks it.
        const quint64 sendToken = endOutboxSendToken(entry);
        // CR-07: each superseded sibling's owner at this send. The reply may retire a sibling only
        // while the path still maps to this snapshot; a newer intent - even byte-identical - owns
        // it after that.
        QHash<QString, quint64> siblingOwners;
        for (const QString& sibling : entry.supersededPaths) {
            siblingOwners.insert(sibling, m_endRecordOwners.value(sibling, 0));
        }
        m_controlPlane->endSessionWithDelivery(
            sessionId, entry.failed, entry.report, delivery,
            [this, entry, accountId, epoch, sendToken, siblingOwners](const ControlPlaneResult& result) {
            onClientThread(this, [this, entry, accountId, epoch, sendToken, siblingOwners, result]() {
                const QString sessionId = entry.sessionId;
                if (m_endOutboxPending > 0 && --m_endOutboxPending == 0) {
                    m_endOutboxInFlight = false;
                }
                const bool accountCurrent = accountId == m_accountId && epoch == m_authEpoch;
                const QString answer = EndOutbox::answerToken(result);
                const EndAnswer judged =
                    ControlPlaneClient::classifyEndAnswer(sessionId, result);
                switch (judged.kind) {
                case EndAnswerKind::Accepted:
                    m_endOutbox.noteEvent(QStringLiteral("delivered"), sessionId, answer, 1);
                    // Only a matching valid 200 Session already ENDING or terminal retires the
                    // intent. A second End is never sent; teardown/verify observes the rest.
                    if (!endOutboxReplyOwnsEntry(entry, sendToken)) {
                        // A newer same-path intent owns these bytes now. This answer is stale: it
                        // may not retire them, reveal Home or clear the newer volatile intent.
                        break;
                    }
                    // One handler owns the effects: retire, clear the exact volatile intent, and
                    // for an attached guarded End stop once and start the controller's observation.
                    resolveEndAnswer(EndAnswerOrigin::Drain, sendToken, sessionId, entry.delivery,
                                     EndAnswerKind::Accepted, judged.state, &entry, nullptr,
                                     &siblingOwners, accountCurrent);
                    if (entry.path.isEmpty()) {
                        // A volatile intent accepted. Any older durable record for the same session
                        // it shadowed is proved only by the authenticated owned read, never by this
                        // POST's acknowledgement. CR-05: keep the in-flight reservation through
                        // that read, and retire only the captured predecessor while its bytes and
                        // path owner still match.
                        ++m_endOutboxPending;
                        m_endOutboxInFlight = true;
                        m_controlPlane->fetchSession(
                            sessionId, [this, sessionId, accountId, epoch](
                                           const ControlPlaneResult& read) {
                                onClientThread(this, [this, sessionId, accountId, epoch, read]() {
                                    if (m_endOutboxPending > 0 && --m_endOutboxPending == 0) {
                                        m_endOutboxInFlight = false;
                                    }
                                    if (accountId != m_accountId || epoch != m_authEpoch) {
                                        return;
                                    }
                                    SessionInfo info;
                                    const bool canonicalMissing =
                                        read.statusCode == 404
                                        && ControlPlaneClient::isCanonicalError(read);
                                    const bool terminal =
                                        read.ok && read.statusCode == 200
                                        && SessionInfo::parse(read.body, &info)
                                        && info.id == sessionId
                                        && (info.state == QLatin1String("ENDING")
                                            || info.isTerminal());
                                    if (canonicalMissing || terminal) {
                                        if (m_capturedEndPredecessor.valid
                                            && m_capturedEndPredecessor.accountId == accountId
                                            && m_capturedEndPredecessor.authEpoch == epoch
                                            && m_capturedEndPredecessor.entry.sessionId == sessionId) {
                                            if (capturedEndPredecessorMatchesDisk(accountId)) {
                                                retireOwnedEndEntry(
                                                    m_capturedEndPredecessor.entry,
                                                    m_capturedEndPredecessor.owner,
                                                    &m_capturedEndPredecessor.siblingOwners);
                                            }
                                            m_capturedEndPredecessor =
                                                CapturedEndPredecessor();
                                        }
                                    } else {
                                        // Inconclusive: keep the capture and let the paced timer
                                        // send its cleanup-only read on the next pass.
                                        scheduleEndOutboxRetry();
                                    }
                                    continueEndOutboxFollowUp(accountId, epoch);
                                });
                            });
                        // One follow-up owns this exit: the read above, once its proof lands. The
                        // tail must not run a second, pre-proof follow-up for this acceptance.
                        return;
                    }
                    break;
                case EndAnswerKind::Conflict:
                    // The guarded route refused these terms because the session is ACTIVE. Only
                    // this intent is resolved; the session did not end.
                    m_endOutbox.noteEvent(QStringLiteral("dropped"), sessionId, answer, 1);
                    if (!endOutboxReplyOwnsEntry(entry, sendToken)) {
                        break;
                    }
                    // Same handler as the controller's own answer: retire this intent only, keep a
                    // newer Active, release the claim and busy wait, and re-ask exactly once.
                    resolveEndAnswer(EndAnswerOrigin::Drain, sendToken, sessionId, entry.delivery,
                                     EndAnswerKind::Conflict, judged.state, &entry, nullptr,
                                     &siblingOwners, accountCurrent);
                    break;
                case EndAnswerKind::NotFound:
                    // A bare 404 is not proof. Retire only when the authenticated owned-session
                    // read says terminal or missing; otherwise keep the exact request.
                    m_endOutbox.noteEvent(QStringLiteral("kept"), sessionId, answer, 1);
                    // CR-03: the read would go out under whatever credential is current when it
                    // starts. A sign-out/sign-in since this record was sent must leave it on disk
                    // for its own account, never reconcile it under another account's token.
                    if (accountId != m_accountId || epoch != m_authEpoch) {
                        return;
                    }
                    // The reconcile read is part of this intent's in-flight lifetime: a wake while
                    // it is held open must not post the same record a second time. The read's own
                    // callback releases the extra count on every exit, so a stale read cannot
                    // wedge the drain.
                    ++m_endOutboxPending;
                    m_endOutboxInFlight = true;
                    m_controlPlane->fetchSession(
                        sessionId, [this, entry, accountId, epoch, sendToken, siblingOwners](
                                       const ControlPlaneResult& read) {
                            onClientThread(this, [this, entry, accountId, epoch, sendToken,
                                                  siblingOwners, read]() {
                                if (m_endOutboxPending > 0 && --m_endOutboxPending == 0) {
                                    m_endOutboxInFlight = false;
                                }
                                const QString sessionId = entry.sessionId;
                                // CR-03: the answer is only about the account whose token sent
                                // the record. Anything else keeps the file untouched.
                                if (accountId != m_accountId || epoch != m_authEpoch) {
                                    return;
                                }
                                if (!endOutboxReplyOwnsEntry(entry, sendToken)) {
                                    // A newer intent owns the record; this read changes nothing.
                                    return;
                                }
                                SessionInfo info;
                                // E-01 / Slice 3: a bare 404 is not proof. Only the authenticated
                                // GET's canonical Error, or a valid 200 for this exact session in
                                // ENDING/terminal, retires the intent.
                                const bool canonicalMissing =
                                    read.statusCode == 404
                                    && ControlPlaneClient::isCanonicalError(read);
                                const bool terminal =
                                    read.ok && read.statusCode == 200
                                    && SessionInfo::parse(read.body, &info)
                                    && info.id == sessionId
                                    && (info.state == QLatin1String("ENDING")
                                        || info.isTerminal());
                                if (canonicalMissing || terminal) {
                                    // B2: one handler owns the effects. The proof retires the
                                    // exact bytes and, on an attached intent, ends the attempt
                                    // (terminal / canonical missing) or starts the controller's
                                    // observation (ENDING).
                                    resolveEndAnswer(EndAnswerOrigin::OwnedRead, sendToken,
                                                     sessionId, entry.delivery,
                                                     EndAnswerKind::Accepted,
                                                     terminal ? info.state : QString(), &entry,
                                                     terminal ? &info : nullptr, &siblingOwners);
                                } else {
                                    if (entry.delivery == EndDelivery::WaitingRelease) {
                                        // 08-27 T2 (WR-02): the read was inconclusive, not proof:
                                        // the record stays queued and the seat shows the read's own
                                        // sentence/reference with busy cleared.
                                        showWaitingReleaseUnconfirmed(sessionId, read.error,
                                                                      read.reference, true);
                                    }
                                    scheduleEndOutboxRetry();
                                }
                                continueEndOutboxFollowUp(accountId, epoch);
                            });
                        });
                    return;
                case EndAnswerKind::Pending:
                case EndAnswerKind::AuthFailed:
                case EndAnswerKind::Retryable:
                case EndAnswerKind::Aborted:
                case EndAnswerKind::Refused:
                    // Unconfirmed (including a matching pre-ACTIVE/ACTIVE 200): keep the record
                    // and retry at the existing pace. Home stays ending.
                    m_endOutbox.noteEvent(QStringLiteral("kept"), sessionId, answer, 1);
                    if (entry.delivery == EndDelivery::WaitingRelease
                        && endOutboxReplyOwnsEntry(entry, sendToken)) {
                        // 08-27 T2 (WR-02): the recovered seat stays shown with this answer's
                        // sentence and reference (busy cleared); the record stays queued.
                        showWaitingReleaseUnconfirmed(sessionId, result.error, result.reference,
                                                      accountCurrent);
                    }
                    scheduleEndOutboxRetry();
                    break;
                }
                if (epoch == m_authEpoch) {
                    continueEndOutboxFollowUp(accountId, epoch);
                }
            });
        });
    }
}

void SeatHubClient::setEndOutboxDirectory(const QString& directory)
{
    m_endOutbox.setDirectory(directory);
}

void SeatHubClient::setEvidenceJournalDirectory(const QString& directory)
{
    m_evidenceDirectory = directory;
    evidence()->journal.setDirectory(directory);
}

void SeatHubClient::setStreamRecordMinuteMsForTests(qint64 minuteMs)
{
    m_streamMinuteMsForTests = minuteMs;
    evidence()->recorder.setMinuteMsForTests(minuteMs);
}

std::shared_ptr<SeatHubClient::EvidenceSet> SeatHubClient::makeEvidenceSet() const
{
    auto set = std::make_shared<EvidenceSet>();
    set->journal.setDirectory(m_evidenceDirectory);
    if (m_streamMinuteMsForTests > 0) {
        set->recorder.setMinuteMsForTests(m_streamMinuteMsForTests);
    }
    return set;
}

void SeatHubClient::setRigEndpointForTests(const QString& host, int port)
{
    m_rigHostForTests = host;
    m_rigPortForTests = port;
    m_rigForcedForTests = true;
}

void SeatHubClient::setSamplerWindowMsForTests(int windowMs)
{
    if (m_sampler->thread() == QThread::currentThread()) {
        m_sampler->setWindowMs(windowMs);
        return;
    }
    QMetaObject::invokeMethod(m_sampler, [this, windowMs]() { m_sampler->setWindowMs(windowMs); },
                              Qt::BlockingQueuedConnection);
}

void SeatHubClient::retireEndedEvidenceSet()
{
    // The active set belongs to a bad-ended Play whose check is still out: a new Play gets its own.
    if (m_pendingCheckSet != nullptr && evidence().get() == m_pendingCheckSet) {
        std::atomic_store(&m_evidence, makeEvidenceSet());
        m_journalOpen.store(false);
    }
    m_pendingCheckSet = nullptr;
}

void SeatHubClient::openEvidenceJournal(const QString& sessionId)
{
    retireEndedEvidenceSet();
    {
        std::lock_guard<std::mutex> lock(m_evidenceMutex);
        m_evidenceAccountId = m_accountId;
    }
    // A new generation first, so a stall left over from an earlier Play is never matched to this
    // capsule.
    m_journalOpen.store(false);
    m_journalGeneration.fetch_add(1);
    if (!evidence()->journal.open(sessionId, m_accountId)) {
        return;
    }
    m_journalOpen.store(true);
    // One clock-skew bucket per Play, from the last `stream.hello`: evidence only, nothing reads it.
    recordEvidence(EvidenceJournal::clockSkew(m_helloServerUtc, m_helloLocalUtc));
}

void SeatHubClient::startDropCheck()
{
    // T070 / A6: this Play's capsule (account, session, run, recorder, journal) is owned by its own
    // completion from here. It stays the active set, so entries recorded until the next Play opens
    // (outbox events, a late stall) still land in it as before; the next Play replaces the active set
    // (`retireEndedEvidenceSet()`), so nothing it does can reach this capsule, and nothing here
    // cancels an earlier Play's check.
    std::shared_ptr<EvidenceSet> ending = evidence();
    m_pendingCheckSet = ending.get();
    QString host = m_rigHostForTests;
    int port = m_rigPortForTests;
    if (!m_rigForcedForTests && m_pairing != nullptr) {
        // The PIN-free view of the last authorization: the address and port P, nothing else.
        const PairingController::RigEndpoint endpoint = m_pairing->rigEndpoint();
        host = endpoint.host;
        port = endpoint.port;
    }
    DropCheck* check = new DropCheck(m_controlPlane, this);
    m_dropChecks.append(check);
    connect(check, &DropCheck::finished, this, [this, check, ending](const DropCheck::Result& result) {
        // Exactly one check lands in this Play's own capsule, which then closes and goes out.
        {
            std::lock_guard<std::mutex> lock(m_evidenceIoMutex);
            ending->recorder.writeDropCheck(streamRecordNowMs(), result);
            ending->journal.close();
        }
        // Only the active set's open flag is shared; a newer Play already owns it otherwise.
        if (evidence() == ending) {
            m_journalOpen.store(false);
            m_pendingCheckSet = nullptr;
        }
        deliverEvidence();
        m_dropChecks.removeAll(check);
        check->deleteLater();
    });
    check->start(host, port);
}

void SeatHubClient::closeEvidenceJournal()
{
    m_journalOpen.store(false);
    evidence()->journal.close();
}

void SeatHubClient::noteAttemptRecord(AttemptRecord record)
{
    if (m_helloServerUtc.isValid() && m_helloLocalUtc.isValid()) {
        stampAttemptClock(&record, m_helloServerUtc, m_helloLocalUtc);
    }
    logAttemptRecord(record);
    recordEvidence(EvidenceJournal::attempt(record));
}

void SeatHubClient::recordEvidence(const QJsonObject& entry)
{
    // A no-op while no Play is open: nothing is written while the app is idle.
    evidence()->journal.record(entry);
}

void SeatHubClient::deliverEvidence()
{
    QString accountId;
    {
        std::lock_guard<std::mutex> lock(m_evidenceMutex);
        if (QThread::currentThread() == thread() && !m_accountId.isEmpty()) {
            m_evidenceAccountId = m_accountId;
        }
        if (m_evidenceAccountId.isEmpty() || m_evidencePending > 0) {
            return;
        }
        accountId = m_evidenceAccountId;
    }
    // ADR-0107: a covered upload. Checked per send so a switch-off stops it at once; the capsules
    // stay pending in the journal and go out when the customer turns it back on.
    if (!ReportingConsent::coveredUploadsAllowed()) {
        return;
    }
    // The set that hands a capsule out is the one that applies its answer (it keeps the hand-out
    // marks), even if a newer Play has replaced it as the active set meanwhile.
    const std::shared_ptr<EvidenceSet> set = evidence();
    QList<EvidenceJournal::PendingCapsule> capsules;
    {
        std::lock_guard<std::mutex> lock(m_evidenceIoMutex);
        capsules = set->journal.deliverable(accountId);
    }
    if (capsules.isEmpty()) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(m_evidenceMutex);
        m_evidencePending += capsules.size();
        m_evidenceProgress = false;
    }
    for (const EvidenceJournal::PendingCapsule& capsule : capsules) {
        m_controlPlane->postEvidence(capsule.sessionId, capsule.body,
                                     [this, set, sessionId = capsule.sessionId, runId = capsule.runId](
                                         const ControlPlaneResult& result) {
            // The journal is mutex-guarded, so the answer is applied on whichever thread it lands.
            const int status = result.statusCode > 0 ? result.statusCode : -1;
            {
                std::lock_guard<std::mutex> ioLock(m_evidenceIoMutex);
                set->journal.applyAnswer(sessionId, runId, status);
            }
            bool again = false;
            {
                std::lock_guard<std::mutex> lock(m_evidenceMutex);
                if (m_evidencePending > 0) {
                    --m_evidencePending;
                }
                if (status >= 200 && status < 300) {
                    m_evidenceProgress = true;
                }
                again = m_evidencePending == 0 && m_evidenceProgress;
            }
            // 401/403 wait for the next sign-in; a transport or 5xx failure re-sends on the
            // End outbox's own paced timer. That timer lives on the main thread.
            if (status == -1 || status >= 500) {
                QMetaObject::invokeMethod(this, [this]() { scheduleEndOutboxRetry(); },
                                          Qt::QueuedConnection);
            }
            if (again) {
                // Entries recorded while this batch was in flight go out now.
                deliverEvidence();
            }
        });
    }
}

void SeatHubClient::noteEmptyWindow(qint64 windowMs)
{
    if (!m_journalOpen.load()) {
        return;
    }
    const quint64 generation = m_journalGeneration.load();
    if (m_stallWindows > 0 && m_stallGeneration != generation) {
        // Left over from an earlier Play: dropped, never attached to this one.
        m_stallWindows = 0;
        m_stallDurationMs = 0;
    }
    m_stallGeneration = generation;
    ++m_stallWindows;
    m_stallDurationMs += windowMs;
}

bool SeatHubClient::flushPendingStall()
{
    if (m_stallWindows <= 0) {
        return false;
    }
    const int windows = m_stallWindows;
    const qint64 durationMs = m_stallDurationMs;
    const quint64 generation = m_stallGeneration;
    m_stallWindows = 0;
    m_stallDurationMs = 0;
    if (!m_journalOpen.load() || generation != m_journalGeneration.load()) {
        return false;
    }
    evidence()->journal.record(EvidenceJournal::stallWindow(windows, durationMs));
    return true;
}

void SeatHubClient::noteNetworkChange()
{
    QString medium = QStringLiteral("unknown");
    QString reachability = QStringLiteral("unknown");
    bool captivePortal = false;
    bool metered = false;
    if (QNetworkInformation* info = QNetworkInformation::instance()) {
        if (info->supports(QNetworkInformation::Feature::TransportMedium)) {
            switch (info->transportMedium()) {
            case QNetworkInformation::TransportMedium::Ethernet:
                medium = QStringLiteral("ethernet");
                break;
            case QNetworkInformation::TransportMedium::WiFi:
                medium = QStringLiteral("wifi");
                break;
            case QNetworkInformation::TransportMedium::Cellular:
                medium = QStringLiteral("cellular");
                break;
            case QNetworkInformation::TransportMedium::Bluetooth:
                medium = QStringLiteral("bluetooth");
                break;
            case QNetworkInformation::TransportMedium::Unknown:
                break;
            }
        }
        if (info->supports(QNetworkInformation::Feature::Reachability)) {
            switch (info->reachability()) {
            case QNetworkInformation::Reachability::Online:
                reachability = QStringLiteral("online");
                break;
            case QNetworkInformation::Reachability::Site:
                reachability = QStringLiteral("site");
                break;
            case QNetworkInformation::Reachability::Local:
                reachability = QStringLiteral("local");
                break;
            case QNetworkInformation::Reachability::Disconnected:
                reachability = QStringLiteral("disconnected");
                break;
            case QNetworkInformation::Reachability::Unknown:
                break;
            }
        }
        if (info->supports(QNetworkInformation::Feature::CaptivePortal)) {
            captivePortal = info->isBehindCaptivePortal();
        }
        if (info->supports(QNetworkInformation::Feature::Metered)) {
            metered = info->isMetered();
        }
    }
    recordEvidence(EvidenceJournal::networkChange(medium, reachability, captivePortal, metered,
                                                  m_networkTransitions));
}

bool SeatHubClient::hasSavedEnd() const
{
    return !m_accountId.isEmpty() && m_endOutbox.hasQueuedForAccount(m_accountId);
}

bool SeatHubClient::hasSavedCancelOtherThanAttached() const
{
    // 08-62 (I6-1): a strict-Cancel record for another session of this account is still waiting
    // for its answer. The attached session's own Cancel is excluded: its End settles that session
    // before Play (endAttachedSessionBeforePlay).
    if (m_accountId.isEmpty()) {
        return false;
    }
    const QList<EndOutbox::CancelEntry> entries = m_endOutbox.cancelEntriesForAccount(m_accountId);
    for (const EndOutbox::CancelEntry& entry : entries) {
        if (entry.sessionId != m_sessionId) {
            return true;
        }
    }
    return false;
}

void SeatHubClient::recomputeRetrySeconds()
{
    // V-COUNTDOWN (ADR-0083 decision 7): republish the two countdowns each second while one is
    // V-COUNTDOWN (ADR-0083 decision 7): republish the live countdown each second while one is
    // pending: the sooner of the SSE client's published wait and the 10 s fallback read.
    int live = m_liveSseRetrySeconds;
    if (m_accountFallbackTimer->isActive()) {
        const int remaining = m_accountFallbackTimer->remainingTime();
        if (remaining >= 0) {
            const int fallback = (remaining + 999) / 1000;
            live = (live < 0) ? fallback : qMin(live, fallback);
        }
    }
    if (live != m_liveRetrySeconds) {
        m_liveRetrySeconds = live;
        emit liveRetrySecondsChanged();
    }
    // The tick runs only while something is genuinely pending - a new wait after a previous one
    // ended starts it again, so a countdown is never left stale or invisible.
    const bool pending = m_liveRetrySeconds > 0;
    if (pending) {
        if (!m_retryTickTimer->isActive()) {
            m_retryTickTimer->start(1000);
        }
    } else if (m_retryTickTimer->isActive()) {
        m_retryTickTimer->stop();
    }
}

void SeatHubClient::handleSseRetrySeconds(int seconds)
{
    // V-COUNTDOWN: the SSE client published its own schedule from the network thread; cache it and
    // republish the surfaces. This is the queued hand-off - the timer itself is never read here.
    m_liveSseRetrySeconds = seconds;
    recomputeRetrySeconds();
}

void SeatHubClient::setInSettings(bool inSettings)
{
    if (m_inSettings == inSettings) {
        return;
    }
    m_inSettings = inSettings;
    emit inSettingsChanged();
    updateDiagnosticsNotice();
}

void SeatHubClient::setInProfile(bool inProfile)
{
    if (m_inProfile == inProfile) {
        return;
    }
    m_inProfile = inProfile;
    emit inProfileChanged();
}

void SeatHubClient::setStageText(const QString& text)
{
    if (m_stageText == text) {
        return;
    }
    qCInfo(seathubClient) << "stage line ->" << text;
    m_stageText = text;
    emit stageTextChanged();
}

void SeatHubClient::setQueuePlace(int place)
{
    if (place > 0
        && (m_waitEnded || m_connectFailed || m_sessionEnded || m_connectStage >= kStageStream)) {
        // CR-01: the wait is over - authorization confirmed a pairing target, a non-empty
        // `started_at` shows the server assigned a PC, a failure stopped connecting, the session
        // ended, or the stepper reached the stream stage. A read issued before that point can still
        // arrive; it must not put the number back. A clear is always applied, so this guard can
        // never strand the line on screen.
        return;
    }
    // The latest answer's own place, or nothing. `queue_place` is null outside a live wait, and
    // absent, null, malformed and nonpositive all arrive here as 0: never a drawn "0". Both
    // languages move together, so the view can never show one script without the other.
    const QString text = place > 0 ? QString::fromLatin1(kQueuePlaceLine).arg(place) : QString();
    const QString arabic = place > 0 ? QString::fromUtf8(kQueuePlaceLineArabic).arg(place) : QString();
    if (m_queuePlaceText == text && m_queuePlaceTextArabic == arabic) {
        return;
    }
    qCInfo(seathubClient) << "queue place ->" << place;
    m_queuePlaceText = text;
    m_queuePlaceTextArabic = arabic;
    emit queuePlaceTextChanged();
}

void SeatHubClient::advanceConnectStage(int stage)
{
    // Forward only, and silent when nothing changed: a late reply that reports an earlier state, or a
    // tick that reports the same one again, leaves the stepper exactly as it was. Once connecting has
    // stopped the stepper is frozen where it stopped.
    if (m_connectFailed || stage <= m_connectStage || stage > kStageStreamingNow) {
        return;
    }
    qCInfo(seathubClient) << "connecting stage" << m_connectStage << "->" << stage;
    m_connectStage = stage;
    setStageText(stageLine(stage));
    emit connectStageChanged();
}

bool SeatHubClient::connectingSession() const
{
    return m_appState == QLatin1String(kStateConnecting) && inControlPlaneSession();
}

QString SeatHubClient::returnOverLimitReference() const
{
    // The shape check of `searchableReference` is what lets only an `SH-` code into the address.
    const QString shown = SeatHubFailure::searchableReference(
        m_failure.value(QStringLiteral("reference")).toString());
    return shown.isEmpty() ? m_returnOverLimitReference : shown;
}

QString SeatHubClient::returnOverLimitText() const
{
    if (!m_returnOverLimit || !m_connectFailed) {
        return QString();
    }
    const QString text = QStringLiteral(
        "Your time on this PC kept running during this try, and we did not give it back "
        "automatically. If the fault was ours, we will give back the time or minutes it cost you. ");
    const QString reference = returnOverLimitReference();
    return reference.isEmpty()
               ? text + QStringLiteral("Contact support.")
               : text + QStringLiteral("Contact support and send us the reference %1.").arg(reference);
}

void SeatHubClient::noteReturnOverLimit(const QString& endReference)
{
    const QString shownBefore = returnOverLimitText();
    const QString reference = SeatHubFailure::searchableReference(endReference);
    if (!reference.isEmpty()) {
        m_returnOverLimitReference = reference;
    }
    if (m_returnOverLimit) {
        if (returnOverLimitText() != shownBefore) {
            emit returnOverLimitChanged();
        }
        return;
    }
    m_returnOverLimit = true;
    // A failure already on the screen was written before this was known.
    if (m_connectFailed) {
        m_failure.insert(QStringLiteral("error"),
                         overLimitWording(m_failure.value(QStringLiteral("error")).toString()));
        if (!m_stalledReasonPlain) {
            m_stalledReasonText = overLimitWording(m_stalledReasonText);
        }
        if (!m_endReasonTextArabic.isEmpty()) {
            m_endReasonTextArabic.clear();
            emit outcomeExtrasChanged();
        }
        emit failureChanged();
        emit connectFailedChanged();
    }
    emit returnOverLimitChanged();
}

void SeatHubClient::clearReturnOverLimit()
{
    m_returnOverLimitReference.clear();
    if (m_returnOverLimit) {
        m_returnOverLimit = false;
        emit returnOverLimitChanged();
    }
}

void SeatHubClient::clearStall()
{
    m_sessionRefused = false;
    clearReturnOverLimit();
    if (!m_connectFailed && m_stalledStepText.isEmpty() && m_stalledReasonText.isEmpty()) {
        return;
    }
    m_connectFailed = false;
    m_stalledStepText.clear();
    m_stalledReasonText.clear();
    m_stalledReasonPlain = false;
    setOutcomeExtras(QString());
    emit connectFailedChanged();
}

void SeatHubClient::raiseConnectFailure(const SeatHubFailure& failure, const QString& endReason,
                                        int minutesBilled)
{
    // The first thing that stopped connecting is what the customer reads; whatever else fails while
    // it is still showing is logged and not allowed to rewrite it.
    if (m_connectFailed) {
        qCInfo(seathubClient) << "connecting already stopped; not replacing what the customer reads";
        return;
    }

    // A shown failure settles the second start's gap.
    if (m_secondStartPhase != SecondStartPhase::None) {
        stopSecondStartTimer();
        m_secondStartPhase = SecondStartPhase::Spent;
    }

    // CUST-21: a wait-ending error ends the wait; nothing about the place is drawn under a stage
    // that has stopped.
    setQueuePlace(0);

    // Raw diagnostic text stays in the local failure object, never in the shipping tee.
    if (!failure.diagnostic.isEmpty()) {
        qCWarning(seathubClient) << "SeatHub connect failure" << coerceStep(m_lastFailedStep)
            << (isClosedFailureClass(m_lastFailedStep, m_lastFailureClass) ? m_lastFailureClass : QString());
    }

    // What the customer reads under the stage: the deck's sentence for what the server decided when
    // it named a reason the deck has a line for; otherwise the failure's own sentence (the server's,
    // verbatim, or the client's local one); and the generic sentence when there is none at all. The
    // sentence is drawn as styled text (the minute count is mono), so anything else is escaped.
    SeatHubFailure shown = failure;
    QString reasonText;
    const QString deckSentence = endSentence(endReason, minutesBilled, true);
    if (failure.verbatim) {
        // ADR-0091: Moonlight's own text for a failure before the stream started, as given and
        // drawn as plain text; the deck's sentence does not replace it.
        reasonText = shown.error;
    }
    else if (!deckSentence.isEmpty()) {
        shown.error = endSentence(endReason, minutesBilled, false);
        reasonText = deckSentence;
    }
    else {
        if (shown.error.isEmpty()) {
            shown.error = SeatHubFailure::generic().error;
        }
        // ADR-0223: a return to a charged hold is not free; engine text above stays its own.
        shown.error = chargedHoldWording(shown.error, m_attemptFromChargedHold);
        reasonText = shown.error.toHtmlEscaped();
    }

    // 06-07: `You were not charged.` is untrue for a return that got no time back.
    // Nor can a return claim it before the server has said how the rental ended.
    if ((m_returnOverLimit || (m_connectingFromHold && endReason.isEmpty())) && !failure.verbatim) {
        shown.error = overLimitWording(shown.error);
        reasonText = overLimitWording(reasonText);
    }

    m_failure = shown.toVariantMap();
    // Stopped at the stage that was active. Before anything was read that is the first one: it is
    // where a session that exists begins.
    m_stalledStepText = QStringLiteral("Stopped at: %1").arg(stageLine(qMax(m_connectStage, kStageRig)));
    m_stalledReasonText = reasonText;
    m_stalledReasonPlain = failure.verbatim;
    setOutcomeExtras(endReason);
    if (m_returnOverLimit) {
        // The Arabic lines of some endings also say nothing was taken.
        m_endReasonTextArabic.clear();
        emit outcomeExtrasChanged();
    }
    m_connectFailed = true;
    qCInfo(seathubClient) << "connecting stopped at stage" << m_connectStage;

    m_sessionChannel->close();
    emit failureChanged();
    emit connectFailedChanged();
    emit returnOverLimitChanged();
}

void SeatHubClient::resetConnecting()
{
    // 08-62 (W-3): leaving the attempt drops any pairing result kept while its Cancel was
    // unanswered (a new Play, sign-out, a confirmed Cancel or an ended attempt).
    clearKeptPairing();
    // ADR-0211 item 4a: a new attempt has not paired yet.
    setRenterPaired(false);
    // CUST-21: leaving connecting (a Cancel, a new attempt, a retry's own end) takes the place line
    // with it, and a new attempt starts a new wait. Before the guard below, because a place can be
    // showing while no stage is set.
    m_waitEnded = false;
    setQueuePlace(0);
    // 3.59.0/ADR-0203 AD-8 + 3.68.0/ADR-0212 item 2: a new attempt starts with no seat held, no
    // path yet and no server Cancel-minimum fact (the old fallback applies until a read lands).
    setStartPath(QString());
    setCancelMinimumAppliesState(false, false);
    setSeatHoldState(false, false, 0, false, QString(), QString(), QString());
    if (m_connectStage == 0 && m_stageText.isEmpty()) {
        return;
    }
    m_connectStage = 0;
    setStageText(QString());
    emit connectStageChanged();
}

void SeatHubClient::setHomeStatus(const QString& status)
{
    if (m_homeStatus == status) {
        return;
    }
    // Logged for the same reason the stage line is: "was the customer on the empty state or the
    // offline state" is not a question a screenshot of a machine nobody can see can answer.
    qCInfo(seathubClient) << "home status" << m_homeStatus << "->" << status;
    m_homeStatus = status;
    emit homeStatusChanged();
}

void SeatHubClient::clearOfflineHomeStatus()
{
    // 04-30 T7 (Finding 1): only the offline notice is ended here. Keeping the guard means a
    // reachable answer never touches ending, previous_ending, checking, refused or busy.
    if (m_homeStatus == QLatin1String(kHomeOffline)) {
        setHomeStatus(QString::fromLatin1(kHomeReady));
    }
}

void SeatHubClient::setEndReasonText(const QString& text, const QString& endReason)
{
    // The Arabic line and the support button belong to the reason that produced `text`; a clear
    // (no reason) clears them too.
    setOutcomeExtras(text.isEmpty() ? QString() : endReason);
    if (m_endReasonText == text) {
        return;
    }
    m_endReasonText = text;
    emit endReasonTextChanged();
}

void SeatHubClient::setOutcomeExtras(const QString& endReason, const QString& arabicOverride)
{
    const QString arabic =
        arabicOverride.isEmpty() ? arabicEndReasonSentence(endReason) : arabicOverride;
    // Only a PC that failed with no other PC to give is the customer's cue to write to support.
    const bool contact = endReason == QLatin1String("RIG_RESET_FAILED");
    if (m_endReasonTextArabic == arabic && m_contactSupportVisible == contact) {
        return;
    }
    m_endReasonTextArabic = arabic;
    m_contactSupportVisible = contact;
    emit outcomeExtrasChanged();
}

void SeatHubClient::openSupport()
{
    // `Contact support` opens the support chat, and nothing the server sent. 06-07: while the screen says a return got no time back, it opens the
    // support chat instead, and only the shape-checked reference goes into the message.
    if (!m_urlOpener) {
        return;
    }
    if (returnOverLimitText().isEmpty()) {
        m_urlOpener(SeatHubWeb::activationChatUrl());
        return;
    }
    QString message = QStringLiteral("Hi RentaPC, my return to a PC failed.");
    const QString reference = returnOverLimitReference();
    if (!reference.isEmpty()) {
        message += QStringLiteral(" Reference: %1").arg(reference);
    }
    m_urlOpener(SeatHubWeb::supportChatUrl(message));
}

void SeatHubClient::openActivationContact()
{
    // One read per press: a second press while it is still open opens nothing more.
    if (m_contactReadOpen && m_contactReadEpoch == m_authEpoch) {
        return;
    }
    m_contactReadOpen = true;
    m_contactReadEpoch = m_authEpoch;
    startNetworkThreads();

    const quint64 epoch = m_authEpoch;
    m_controlPlane->fetchContact([this, epoch](const ControlPlaneResult& result) {
        onClientThread(this, [this, epoch, result]() {
            // Signed out since the press: nothing is opened for the account that left.
            if (epoch != m_authEpoch) {
                return;
            }
            m_contactReadOpen = false;
            // T-06-06: the server's link is opened only as an `https` address of `wa.me`, unchanged.
            QUrl address(result.ok
                             ? result.body.value(QStringLiteral("whatsapp_url")).toString()
                             : QString());
            if (address.scheme() != QLatin1String("https")
                    || address.host() != QLatin1String("wa.me")) {
                address = SeatHubWeb::activationChatUrl();
            }
            if (m_urlOpener) {
                m_urlOpener(address);
            }
        });
    });
}

void SeatHubClient::applyAccessStatus(const QString& accessStatus)
{
    // An answer that names no status says nothing about it.
    if (accessStatus.isEmpty()) {
        return;
    }
    m_accessStatus = accessStatus;
    if (accessStatus != QLatin1String("pending")) {
        const bool wasWaiting = m_accountWaiting;
        setAccountWaiting(false);
        if (wasWaiting) {
            emit toastRequested(QStringLiteral("Your account is active."));
        }
    }
    // Only an account with a saved number is waiting for an operator. One without is left as it is:
    // the account read held here may be older than the number.
    else if (!m_account.value(QStringLiteral("phone")).toString().isEmpty()) {
        setAccountWaiting(true);
    }
    updateAccountUnfinished();
}

void SeatHubClient::updateAccountUnfinished()
{
    const bool unfinished = m_accessStatus == QLatin1String("pending")
        && m_account.value(QStringLiteral("phone")).toString().isEmpty();
    if (m_accountUnfinished != unfinished) {
        m_accountUnfinished = unfinished;
        emit accountUnfinishedChanged();
    }
}

QString SeatHubClient::appVersion() const
{
    return QString::fromLatin1(SEATHUB_VERSION);
}

void SeatHubClient::loadContact()
{
    const QString status = m_contact.value(QStringLiteral("status")).toString();
    if (status == QLatin1String("loading") && m_contactLoadEpoch == m_authEpoch) {
        return;
    }
    m_contactLoadEpoch = m_authEpoch;
    m_contact = QVariantMap{ { QStringLiteral("status"), QStringLiteral("loading") } };
    emit contactChanged();
    startNetworkThreads();

    const quint64 epoch = m_authEpoch;
    m_controlPlane->fetchContact([this, epoch](const ControlPlaneResult& result) {
        onClientThread(this, [this, epoch, result]() {
            if (epoch != m_authEpoch) {
                return;
            }
            m_contact = QVariantMap{ { QStringLiteral("status"),
                                       result.ok ? QStringLiteral("ready") : QStringLiteral("error") } };
            if (result.ok) {
                m_contact.insert(QStringLiteral("discord_url"),
                                 result.body.value(QStringLiteral("discord_url")).toString());
                m_contact.insert(QStringLiteral("call_number"),
                                 result.body.value(QStringLiteral("call_number")).toString());
            }
            emit contactChanged();
        });
    });
}

void SeatHubClient::openDiscord()
{
    // T-10-02: the server's link is opened only as an `https` address of Discord.
    const QUrl address(m_contact.value(QStringLiteral("discord_url")).toString());
    if (!m_urlOpener || address.scheme() != QLatin1String("https")
            || (address.host() != QLatin1String("discord.gg")
                && address.host() != QLatin1String("discord.com"))) {
        return;
    }
    m_urlOpener(address);
}

void SeatHubClient::copyText(const QString& text)
{
    QGuiApplication::clipboard()->setText(text);
}

bool SeatHubClient::handleBlockedAccount(const ControlPlaneResult& result)
{
    if (result.statusCode != 403
            || result.body.value(QStringLiteral("code")).toString()
                != QLatin1String("account_blocked")) {
        return false;
    }
    // While a picture runs nothing is read yet: the sign-out sequence asks again after it.
    if (deferSignOutToThePicturesEnd()) {
        return true;
    }
    const QString reason = result.body.value(QStringLiteral("blocked_reason")).toString();
    const QString reference = result.body.value(QStringLiteral("reference")).toString();
    signOut(false);
    m_blockedReason = reason;
    m_blockedReference = reference;
    emit blockedChanged();
    setAppState(QString::fromLatin1(kStateBlocked));
    return true;
}

void SeatHubClient::clearBlocked()
{
    if (!m_blockedReason.isEmpty() || !m_blockedReference.isEmpty()) {
        m_blockedReason.clear();
        m_blockedReference.clear();
        emit blockedChanged();
    }
}

void SeatHubClient::useAnotherAccount()
{
    if (m_appState != QLatin1String(kStateBlocked)) {
        return;
    }
    clearBlocked();
    setAppState(QString::fromLatin1(kStateSignedOut));
}

void SeatHubClient::setSignInRefusalCode(const QString& code)
{
    if (m_signInRefusalCode != code) {
        m_signInRefusalCode = code;
        emit signInRefusalCodeChanged();
    }
}

void SeatHubClient::setAccountWaiting(bool waiting)
{
    if (m_accountWaiting == waiting) {
        return;
    }
    m_accountWaiting = waiting;
    emit accountWaitingChanged();
}

void SeatHubClient::setEngineEndMessage(const QString& text)
{
    if (m_engineEndMessage == text) {
        return;
    }
    m_engineEndMessage = text;
    emit engineEndMessageChanged();
}

void SeatHubClient::raiseFailure(const SeatHubFailure& failure)
{
    // The error view replaces whatever connecting was showing, so a stall is over.
    clearStall();
    m_failure = failure.toVariantMap();
    // The raw engine text stays out of the view layer entirely: it is logged here for
    // support and dropped (D-51, T-03-05).
    if (!failure.diagnostic.isEmpty()) {
        qCWarning(seathubClient) << "SeatHub engine failure" << coerceStep(m_lastFailedStep)
            << (isClosedFailureClass(m_lastFailedStep, m_lastFailureClass) ? m_lastFailureClass : QString());
    }
    emit failureChanged();
    setAppState(QString::fromLatin1(kStateError));
}

void SeatHubClient::clearFailure()
{
    clearStall();
    if (m_failure.isEmpty()) {
        return;
    }
    m_failure.clear();
    emit failureChanged();
}

void SeatHubClient::start()
{
    if (m_appState == QLatin1String(kStateConnecting)
            || m_appState == QLatin1String(kStateStreaming)) {
        return;
    }

    // ADR-0189 AD-3 (F2/IN-03): a plain Play always clears a Resume origin. The clear sits below
    // the early return: a refused press while connecting must not turn Keep/End into Cancel.
    if (m_connectingFromHold) {
        m_connectingFromHold = false;
        emit connectingFromHoldChanged();
    }

    // D-05/C4: `retry()`'s own end-then-fresh-Play sequence is in flight (the old session is still
    // being torn down). Home's own view stays "ready" for the wait's duration - it is not
    // "connecting" or "streaming" yet - so without this guard a second Play pressed during the
    // wait would post its own `POST /api/sessions` and `beginSession()` a second session, which
    // the old session's own `handleTeardownCompleted()` (arriving after) would then tear back down
    // as if it were the one that never streamed. `retryBusy` is exactly "a fresh Play is already
    // promised"; a second one here would only race it.
    if (m_retryBusy) {
        return;
    }

    // C-SAMEPLAY: the Play already in progress is repeating (the server is closing this account's
    // previous session); a second press would only mint a second Idempotency-Key for the same Play.
    if (m_homeStatus == QLatin1String(kHomePreviousEnding)) {
        return;
    }

    // ADR-0223: a fresh press on Home is a Play. `retry()` copies the step its failure belonged to
    // and calls `startStep()` directly, so a Resume or End hold retry is not wiped here.
    resetRetryStep();
    m_attemptFromChargedHold = false;
    startStep();
}

void SeatHubClient::startStep()
{
    stopWalkAway(); // 06-07: a press keeps whatever PC the server holds.
    if (m_appState == QLatin1String(kStateConnecting)
            || m_appState == QLatin1String(kStateStreaming)) {
        return;
    }
    if (m_retryBusy) {
        return;
    }
    if (m_homeStatus == QLatin1String(kHomePreviousEnding)) {
        return;
    }

    const RetryStep step = m_retryStep;

    // End hold (ADR-0223): repeat with the same consent only while Home still shows that hold;
    // once it is gone or replaced, go Home - never an End hold for another hold and never a Play.
    if (step.kind == RetryStepKind::EndHold) {
        if (step.holdId.isEmpty() || m_returnHoldId != step.holdId) {
            setHomeStatus(QString::fromLatin1(kHomeReady));
            resetRetryStep();
            return;
        }
        postEndHold(step.holdId, step.consentDisclosed);
        return;
    }

    // Resume (ADR-0223): Try again repeats the Resume for the hold it captured, even if the
    // account no longer lists it - the server decides (`hold_expired` is a refusal, never a
    // Play). The old session's End resolves first, exactly as for a Play.
    if (step.kind == RetryStepKind::Resume) {
        if (step.holdId.isEmpty()) {
            resetRetryStep();
            return;
        }
        if (waitForAccountBeforeStart()) {
            return;
        }
        const bool ownEndSaved = !m_sessionId.isEmpty() && !m_streamStarted
            && (m_endOutbox.hasQueued(m_sessionId) || hasUnconfirmedEnd(m_sessionId));
        if (!ownEndSaved) {
            drainEndOutbox();
        }
        if (!ownEndSaved
            && (hasSavedEnd() || hasUnconfirmedEndForAccount() || hasSavedCancelOtherThanAttached())) {
            updateHomeStatusForEndOutbox();
            return;
        }
        if (endAttachedSessionBeforePlay()) {
            return;
        }
        const RetryStep resumeStep = resumeStepToSend(step);
        beginResumeRequest(resumeStep.holdId, resumeStep.chargedHold);
        return;
    }

    // Play is the control plane's allocation (`POST /api/sessions`, D-35). Without an access
    // token there is nothing to allocate with, so there is nothing to stream: a stream is always
    // the object of an allocated session. This used to run the Plan 03-02 tracer instead, which is
    // how a build with no control plane produced a window and no stream; the lifecycle now refuses
    // to start with no engine session attached and this reports the failure.
    if (!m_controlPlane->hasAccessToken()) {
        beginLocalAttempt();
        return;
    }
    if (waitForAccountBeforeStart()) {
        return;
    }

    // D-05/C4/C7: a session still attached here, that never streamed, is ended first - whether
    // this Play is Try again (a session that failed before it streamed) or a fresh Play from
    // Home itself (C7: the same session's earlier `/end` could not reach the server offline, so
    // the server still considers it live). Idempotent with C2's own end attempt; the wait this
    // starts is what keeps the POST below from meeting the "one nonterminal session per
    // customer" refusal (409 `USER_HAS_NONTERMINAL_SESSION`, `openapi.yaml`).
    // V-OUTBOX (L06): a saved End is re-sent before any Play, so the server sees the end before
    // the new allocation.
    // T026 / E20: the attached never-streamed session's own End is already saved (a pre-stream End
    // keeps its record until the server confirms). That End is the one waited on below, so it is
    // neither drained here (a second post of the same End) nor treated as someone else's pending End.
    const bool ownEndSaved = !m_sessionId.isEmpty() && !m_streamStarted
        && (m_endOutbox.hasQueued(m_sessionId) || hasUnconfirmedEnd(m_sessionId));
    if (!ownEndSaved) {
        drainEndOutbox();
    }
    if (!ownEndSaved
        && (hasSavedEnd() || hasUnconfirmedEndForAccount() || hasSavedCancelOtherThanAttached())) {
        // C-ENDING (screens.md §23): an End for this account is still unconfirmed, or a strict
        // Cancel saved for another session still waits for its answer (08-62, I6-1), so the server
        // may still hold that session. Play must not start a new one until it is answered.
        updateHomeStatusForEndOutbox();
        return;
    }
    if (endAttachedSessionBeforePlay()) {
        return;
    }

    // Play always asks for a NEW session (UD-04 R14, RS01). A session this client already streamed
    // is never picked up again, in this process or after a restart or sign-in: if the server still
    // holds it, the request below is refused and the customer reads the server's own sentence
    // (`USER_HAS_NONTERMINAL_SESSION`, LK01; `applyPlayFailure()`).
    beginPlayRequest();
}

bool SeatHubClient::endAttachedSessionBeforePlay(){
    if (m_sessionId.isEmpty() || m_streamStarted) {
        return false;
    }
    // 04-29 (D1, T-04-84): an attempt the customer's own Cancel already ended has nothing to end
    // here - except when an End for it is still queued or unconfirmed, which the server still needs.
    if (m_attemptEndedByCancel && !m_endOutbox.hasQueued(m_sessionId) && !hasUnconfirmedEnd(m_sessionId)) {
        return false;
    }
    // CR-04: one live End intent owns this session's end. While its drain POST is on the wire, its
    // answer is still being observed, or it has no durable record, Try again sends nothing new and
    // stays busy: `resolveEndAnswer` finishes this intent, and completion starts the Play.
    const bool liveIntent = m_endOutboxInFlight || hasUnconfirmedEnd(m_sessionId);
    if (liveIntent) {
        setRetryBusy(true);
        updateHomeStatusForEndOutbox();
        return true;
    }
    setRetryBusy(true);
    if (claimEnd()) {
        // T026 / E20: a pre-stream End already saved for this session is asked again exactly as it
        // was saved (`failed: true` plus its report); `put()` would overwrite it with this
        // Play's own End and change what the server was told.
        EndOutbox::Entry savedEntry;
        bool haveSaved = false;
        for (const EndOutbox::Entry& entry : m_endOutbox.entriesForAccount(m_accountId)) {
            if (entry.sessionId == m_sessionId) {
                savedEntry = entry;
                haveSaved = true;
                break;
            }
        }
        if (haveSaved) {
            setHomeStatus(QString::fromLatin1(kHomeEnding));
            captureSentEndIntent(m_sessionId, savedEntry.delivery, &savedEntry);
            m_teardown->teardown(m_sessionId, m_clientUuid, savedEntry.failed, savedEntry.report,
                                 savedEntry.delivery, m_sentEndToken);
            return true;
        }
        // V-OUTBOX (L06): every first End is saved before it is sent, this pre-Play one included,
        // so a crash or restart between here and the server's answer still re-sends it. It is a
        // free pre-stream end (this branch never runs once a stream started), so it uses the
        // guarded route rather than the charge-capable one.
        // Freeze one report for both the durable record and the wire body: a replay must send
        // exactly what was saved, never an empty or differently built report.
        const EndReport report = newEndReport();
        EndOutbox::Entry written;
        const bool durable = m_endOutbox.put(m_sessionId, m_accountId, false, report,
                                             EndDelivery::Protected, &written);
        captureSentEndIntent(m_sessionId, EndDelivery::Protected, durable ? &written : nullptr);
        if (!durable) {
            // Nothing durable backs this End. It is still sent, but Home must not claim it was
            // saved, and Play stays blocked: the ending state here, or the failure screen the
            // teardown raises when the send fails, never a ready Home with this session un-ended.
            // CR-04: bind the reply to the volatile intent only, never to an older same-mode file.
            m_hasSentEndEntry = false;
            rememberUnconfirmedEnd(m_sessionId, false, report, EndDelivery::Protected);
            qCWarning(seathubClient)
                << "end outbox write failed - this End has no durable record:" << m_sessionId;
        }
        setHomeStatus(QString::fromLatin1(kHomeEnding));
        m_teardown->teardown(m_sessionId, m_clientUuid, false, report,
                             EndDelivery::Protected, m_sentEndToken);
    }
    // else: this session's end was already claimed - C2's own pre-stream failure path, or an
    // earlier call here for the same session - and is already running; just wait for it.
    // `handleTeardownCompleted()`/`handleTeardownFailed()` notice `m_retryBusy` and continue (or
    // stop) from there.
    return true;
}

void SeatHubClient::beginLocalAttempt()
{
    // ADR-0074 HI02: a local attempt has no control-plane session, so no delivered time is
    // recorded for it - and none is added to a session attached earlier.
    m_streamTime->endSession();
    // ADR-0223: a local attempt is a Play, never a return to a charged hold.
    m_attemptFromChargedHold = false;
    m_samplerPlayId = randomTraceId();
    m_playSummaryPending = true;
    m_stepTimings.clear();
    m_playElapsed.start();
    m_firstFrameMs.store(-1);
    m_playGeneration.fetch_add(1);
    m_streamStartMs = -1;
    m_lastFailureClass.clear();
    m_playConfiguration = {};
    SeatHubTelemetry::setTrace(m_samplerPlayId);
    clearFailure();
    setEndReasonText(QString());
    setEngineEndMessage(QString());
    setHomeStatus(QString::fromLatin1(kHomeReady));
    resetConnecting();
    // D-25/T-05-45: same correction as `beginSession()`, before the local engine starts.
    m_settings->prepareForSession();
    setAppState(QString::fromLatin1(kStateConnecting));

    if (!m_session->start(m_hostWindow)) {
        raiseFailure(SeatHubFailure::generic());
    }
}

void SeatHubClient::beginPlayRequest()
{
    clearFailure();
    // A Play is a new intent: a Resume press still in flight (or waiting) is abandoned here, so
    // its late answer cannot attach over this Play (04-30 T8, review WR-02 = CR-05). An End hold
    // still in flight belongs to the previous step and must not overwrite this Play's step.
    endResumeRepeat();
    ++m_endHoldToken;
    // ADR-0223: the retry step is Play; when the account lists a paid hold now, the server gives
    // this Play the held PC, so the wording counts the attempt as one on a paid hold.
    m_attemptFromChargedHold = returnHoldPaid();
    resetRetryStep();
    setEndReasonText(QString());
    setEngineEndMessage(QString());
    // The loading state belongs to the home view, so appState stays `home` until the control
    // plane answers: the customer sees the named loading line, not a connection screen for a
    // session that may never exist (`screens.md` §23, audit F1).
    setHomeStatus(QString::fromLatin1(kHomeChecking));

    startNetworkThreads();

    // D-27: one trace id per Play, minted here so it covers this very request - the session
    // create - and every later request of the same Play, through to teardown
    // (`handleTeardownCompleted` clears it).
    const QString playTraceId = randomTraceId();
    m_samplerPlayId = playTraceId;
    m_playSummaryPending = true;
    m_stepTimings.clear();
    m_playElapsed.start();
    m_firstFrameMs.store(-1);
    m_playGeneration.fetch_add(1);
    m_streamStartMs = -1;
    m_lastFailureClass.clear();
    m_playConfiguration = {};
    m_controlPlane->setTraceId(playTraceId);
    SeatHubTelemetry::setTrace(playTraceId);

    // A-LC: one Idempotency-Key per press (ADR-0062 decision 11), kept for every repeat of this
    // press that `PREVIOUS_SESSION_ENDING` asks for. The token names the press, so a repeat armed
    // for an earlier press can never act on this one.
    m_playIdempotencyKey = ControlPlaneClient::newIdempotencyKey();
    ++m_playToken;
    m_playRepeatBackoffMs = kPlayRepeatInitialBackoffMs;

    // The session create goes out first - existing trace-id tests index requests relative to this
    // being the first one a Play makes - the telemetry refresh right after it (still unguarded by
    // epoch, like `requestSession()`'s own callback: applying a slightly stale handout after a
    // sign-out is harmless, D-18 F-1).
    postPlayRequest();

    // Plan 15 (D-01, D-18 SV-C3): one of the three moments SeatHub refreshes its DSN handout.
    m_controlPlane->fetchTelemetry([this](const ControlPlaneResult& result) {
        onClientThread(this, [this, result]() { applyTelemetryResult(result); adoptJournal(); });
    });
}

void SeatHubClient::postPlayRequest()
{
    // No quality field is sent (A-68, D-06 reversal): the customer's saved Settings are the only
    // decider of stream quality.
    // ADR-0074 X02: the body names the fingerprint of the client certificate this app pairs with,
    // so the rig can find this customer's pairing and no other.
    const quint64 playToken = m_playToken;
    m_controlPlane->requestSession(ownClientCertificateFingerprint(), m_playIdempotencyKey,
                                   [this, playToken](const ControlPlaneResult& result) {
        onClientThread(this, [this, playToken, result]() {
            // The answer of a press that is no longer the current one (a sign-out, or a newer
            // press) is not this Play's to act on.
            if (playToken != m_playToken) {
                return;
            }
            if (!result.ok) {
                // A-LC / C-SAMEPLAY: the server ended this account's own held session and the rig
                // is still closing it. That is not an end of this Play: the busy Play stays and
                // the same request is repeated with the same Idempotency-Key until a session or
                // another answer arrives.
                if (result.failure == QLatin1String("PREVIOUS_SESSION_ENDING")) {
                    schedulePlayRepeat();
                    return;
                }
                endPlayRepeat();
                applyPlayFailure(result);
                return;
            }

            endPlayRepeat();
            const QString sessionId = result.body.value(QStringLiteral("id")).toString();
            if (sessionId.isEmpty()) {
                noteStepOutcome(QStringLiteral("allocate"), QStringLiteral("failed"),
                                QStringLiteral("bad_response"), m_playElapsed.elapsed());
                finishPlay(QStringLiteral("refused"), QStringLiteral("failed"),
                           QStringLiteral("allocate"), QStringLiteral("bad_response"));
                // A 2xx that carries no session is a contract violation, not a home state.
                setHomeStatus(QString::fromLatin1(kHomeReady));
                raiseFailure(SeatHubFailure::generic());
                return;
            }

            setHomeStatus(QString::fromLatin1(kHomeReady));
            // A Play the server accepted proves the account is activated.
            setAccountWaiting(false);
            beginSession(sessionId);
            noteStepOutcome(QStringLiteral("allocate"), QStringLiteral("ok"), {}, m_playElapsed.elapsed());
        });
    });
}

void SeatHubClient::schedulePlayRepeat()
{
    // C-SAMEPLAY: Home keeps the busy Play and names what is happening.
    setHomeStatus(QString::fromLatin1(kHomePreviousEnding));

    // Spacing: the existing reconnect pace (V9 - 1 s growing x1.6 with up to 20% jitter to a 5 s
    // cap), the one retry schedule the client already owns. `docs/spec` names no pace for this
    // repeat and this adds no value of its own; the repeat ends with the first answer that is not
    // `PREVIOUS_SESSION_ENDING`.
    const int delayMs = jitteredReconnectDelay(m_playRepeatBackoffMs);
    m_playRepeatBackoffMs = qMin(int(m_playRepeatBackoffMs * 1.6), kPlayRepeatMaxBackoffMs);

    const quint64 playToken = m_playToken;
    const quint64 authEpoch = m_authEpoch;
    QTimer::singleShot(delayMs, this, [this, playToken, authEpoch]() {
        repeatPlayRequest(playToken, authEpoch);
    });
}

void SeatHubClient::repeatPlayRequest(quint64 playToken, quint64 authEpoch)
{
    // Only the press that armed this repeat, for the sign-in it was armed under, and only while
    // Home is still showing the wait: a sign-out, a newer press or any other answer ended it.
    if (playToken != m_playToken || authEpoch != m_authEpoch || !m_signedIn
            || m_homeStatus != QLatin1String(kHomePreviousEnding)) {
        return;
    }
    postPlayRequest();
}

void SeatHubClient::endPlayRepeat()
{
    // The press is answered (or abandoned): any repeat still armed finds the token moved on.
    ++m_playToken;
    m_playIdempotencyKey.clear();
    m_playRepeatBackoffMs = 0;
}

void SeatHubClient::applyPlayFailure(const ControlPlaneResult& result)
{
    if (handleBlockedAccount(result)) {
        return;
    }
    // A pending account with a saved number is refused with its own `code`; every other 403 is a
    // real failure.
    const bool waitingForActivation = result.statusCode == 403
        && result.body.value(QStringLiteral("code")).toString() == QLatin1String("account_waiting");
    QString allocationClass;
    if (result.failure == QLatin1String("NO_HOST_AVAILABLE")) {
        allocationClass = QStringLiteral("no_host");
    }
    else if (result.statusCode == 402) {
        allocationClass = QStringLiteral("refused_balance");
    }
    else if (result.statusCode == 409 || waitingForActivation) {
        allocationClass = QStringLiteral("refused_state");
    }
    else if (result.statusCode == 0) {
        allocationClass = QStringLiteral("unreachable");
    }
    else if (result.statusCode >= 500 && result.statusCode <= 599) {
        allocationClass = QStringLiteral("server_error");
    }
    else {
        allocationClass = QStringLiteral("bad_response");
    }
    m_lastFailedStep = QStringLiteral("allocate");
    noteStepOutcome(m_lastFailedStep, QStringLiteral("failed"), allocationClass,
                    m_playElapsed.isValid() ? m_playElapsed.elapsed() : -1, 1);
    finishPlay(QStringLiteral("refused"), QStringLiteral("failed"), m_lastFailedStep, allocationClass);

    // WR-01: a refused Play (a balance floor, a duplicate session, or an unreachable control
    // plane) is a Play end too - the trace id `beginPlayRequest()` minted must not leak onto the
    // customer's next request (another Play, a wallet poll, or another customer's sign-in on a
    // shared PC). Before this fix only `handleTeardownCompleted()` ever cleared it, so every
    // refused Play left its id in place.
    m_controlPlane->clearTraceId();
    SeatHubTelemetry::clearTrace();

    // `NO_HOST_AVAILABLE` is the empty state, not an incident (copy.md §Play flow, "No rig"):
    // the right answer is the sentence and the next thing to do, not the error screen.
    if (result.failure == QLatin1String("NO_HOST_AVAILABLE")) {
        setHomeStatus(QString::fromLatin1(kHomeBusy));
        return;
    }

    // The account waits for activation: Home stays, and says what to do.
    if (waitingForActivation) {
        setAccountWaiting(true);
        setHomeStatus(QString::fromLatin1(kHomeReady));
        return;
    }

    // No HTTP status at all means the request never reached the control plane - `statusCode` is
    // 0 on that path (`ControlPlaneClient`). That is the offline state the copy deck's offline
    // sentence covers, and it keeps the customer on the home view instead of a failure screen
    // for what is very often a dropped Wi-Fi connection.
    if (result.statusCode == 0 && result.reference.isEmpty()) {
        setHomeStatus(QString::fromLatin1(kHomeOffline));
        return;
    }

    // The control plane answered and said no, in its own words: the balance floor (402), or a
    // refusal of the allocation itself that is not "nothing is free" (409, e.g. the customer
    // already has a session). These are the two responses `POST /api/sessions` documents besides
    // the unknown-profile 400. The customer stays on Home and reads that sentence and its reference
    // as the server wrote them, with a quiet way to top up beside it. The client applies no balance
    // rule of its own - it does not know the floor - so it is only ever the server that refuses.
    // Every other answer (400, 401, 5xx, a body that is not a refusal) is a real failure and keeps
    // the error screen.
    if (result.statusCode == 402 || result.statusCode == 409) {
        m_failure = result.toFailure().toVariantMap();
        emit failureChanged();
        setHomeStatus(QString::fromLatin1(kHomeRefused));
        // v2.0 03-06 (REQ-CUST01): the shared outage refusal reads in Arabic too, under the
        // server's own English sentence. Only that failure; every other refusal keeps one line,
        // and a refused Play never offers `Contact support` (no session was created, no rig failed).
        // 3.60.0/ADR-0203 AD-5/AD-6: a cooldown is the same shape - the server's sentence and,
        // under it, the deck's Arabic for that cause with the how-long the server sent.
        if (result.failure == QLatin1String("PLAY_COOLDOWN")) {
            setOutcomeExtras(QString(),
                             arabicPlayCooldownSentence(result.error, result.retryAfterSeconds));
            return;
        }
        setOutcomeExtras(result.failure == QLatin1String("STARTUP_UNAVAILABLE")
                             ? QStringLiteral("STARTUP_UNAVAILABLE")
                             : QString());
        return;
    }

    setHomeStatus(QString::fromLatin1(kHomeReady));
    raiseFailure(result.toFailure());
}

void SeatHubClient::retry()
{
    // ADR-0223: retry repeats the step the failure on screen belonged to - Play, Resume for the
    // captured hold, or End hold with the same consent. The step is copied before `setAppState()`
    // moves off the error screen; without an identity there is nothing to retry but sign-in.
    clearFailure();
    setInSettings(false);
    setInProfile(false);

    if (!m_signedIn) {
        setHomeStatus(QString::fromLatin1(kHomeReady));
        setAppState(QString::fromLatin1(kStateSignedOut));
        resetRetryStep();
        return;
    }

    setAppState(QString::fromLatin1(kStateHome));
    startStep();
}

void SeatHubClient::interrupt()
{
    // D-05/C3: before the engine runs - the rig being prepared, or pairing -
    // `SessionLifecycle::interrupt()` is a no-op: there is no active engine to push the quit key
    // to (`session_lifecycle.cpp:131-140`). Without this branch a Cancel press here did nothing
    // until an engine eventually attached, which is exactly the "stuck behind a dead session"
    // shape T-06.6-49 exists to close. Cancel is not a failure, so this never raises one: it
    // cancels pairing, stops liveness, ends the session through C2's one path with `failed:
    // false` (C6: no charge either way, the server's call to make), and returns Home at once -
    // not once the network answers (`screens.md` §24).
    //
    // With the stream lost there is no engine to stop: interrupting is giving the try up.
    if (m_appState == QLatin1String(kStateReconnecting)) {
        finishLostStream();
        return;
    }

    // O01: whichever branch runs, this is the customer's own quit. It is remembered for the
    // attempt, so the end that follows (the engine's, below) is never reported as a failure.
    markCustomerDeliberateEnd();
    if (!m_session->active()) {
        cancelPairingBeforeJournalClose(m_pairing);
        finishPlay(QStringLiteral("cancelled"), QStringLiteral("cancelled"), m_lastFailedStep);
        m_liveness->stop();
        endAttachedSessionBeforeStream(false);
        // 06-07: an engine kept for a question between two starts must not stay attached.
        releaseEngineSession();
        m_sessionChannel->close();
        resetConnecting();
        setHomeStatus(QString::fromLatin1(kHomeReady));
        setAppState(!m_signedIn ? QString::fromLatin1(kStateSignedOut)
                                : QString::fromLatin1(kStateHome));
        return;
    }

    // D-02: the local stop. The engine's own quit keystroke does the stopping; the control-plane
    // teardown runs from `handleReadyForDeletion()`, because the documented order is
    // stop the stream, destroy the SDL window, and only then close the session server-side.
    m_session->interrupt();
}

bool SeatHubClient::requestEndChoice(QWindow* owner)
{
    return askEndChoice(owner, false);
}

void SeatHubClient::askEndAgain(QWindow* owner, const EndChoiceAnswer& first)
{
    // Raised first, so no earlier time can end what this question stands for.
    const quint64 token = ++m_endReaskToken;
    m_endReaskFirst = first;
    askEndChoice(owner, true, &first);
    // Which question this opened; 0 when none could open.
    m_endReaskNumber = seathub::endChoiceNumber();

    // 06-07: nobody answering ends the rental. This thread's Qt timers may stand still while the
    // picture runs, so the time is counted on the control plane's thread. The pointer is captured
    // by value: the destructor nulls the member (WR-11).
    ControlPlaneClient* controlPlane = m_controlPlane;
    const QString sessionId = m_sessionId;
    const int milliseconds = m_endQuestionAnswerMs;
    QMetaObject::invokeMethod(controlPlane, [this, controlPlane, token, sessionId, milliseconds]() {
        QTimer::singleShot(milliseconds, controlPlane, [this, token, sessionId]() {
            onClientThread(this, [this, token, sessionId]() {
                // The number covers a question that never opened, a closed one and a newer one.
                const int question = seathub::endChoiceNumber();
                if (token != m_endReaskToken || m_sessionId != sessionId || m_rentalOverByServer
                    || m_endChoiceHas || m_endDispatchedForAttempt || m_endStopRequested
                    || question == 0 || question != m_endReaskNumber) {
                    return;
                }
                // The second question: the first answer says whether the customer meant to leave.
                endWithoutAnswer(m_endReaskFirst.hold ? KeptPcAfterEnd::Leave
                                                      : KeptPcAfterEnd::End);
            });
        });
    });
}

void SeatHubClient::endWithoutAnswer(KeptPcAfterEnd keptPc)
{
    qCInfo(seathubClient) << "no answer to the End question, ending the rental:" << m_sessionId;
    stopWalkAway();
    if (keptPc != KeptPcAfterEnd::Leave) {
        m_walkAwaySessionId = m_sessionId;
        m_walkAwayKeptPc = keptPc;
        m_walkAwayOldHoldId = m_returnHoldId;
    }
    seathub::dismissEndChoice();
    // An engine a Cancel had stopped would otherwise be released without an End.
    m_cancelStopRequested = false;
    m_endDelivery = EndDelivery::Legacy;
    interrupt();
    // With no engine that put Home on "ready", though the End is still on its way.
    if (!m_streamStarted) {
        updateHomeStatusForEndOutbox();
    }
}

void SeatHubClient::stopWalkAway()
{
    ++m_walkAwayToken;
    m_walkAwaySessionId.clear();
}

// Not needed once the server gives an End without a choice no paid part (04-01 Task 18).
void SeatHubClient::findHoldOfWalkAway()
{
    if (m_walkAwayClock.elapsed() >= m_walkAwayWindowMs) {
        return;
    }
    const quint64 walkAway = m_walkAwayToken;
    const quint64 epoch = m_authEpoch;
    m_controlPlane->fetchAccountState(false, [this, walkAway, epoch](const ControlPlaneResult& result) {
        onClientThread(this, [this, walkAway, epoch, result]() {
            if (walkAway != m_walkAwayToken || epoch != m_authEpoch) {
                return;
            }
            AccountStateInfo account;
            if (!result.ok
                || !AccountStateInfo::parse(result.body.value(QStringLiteral("account")).toObject(),
                                            &account)) {
                afterWalkAwayPause([this]() { findHoldOfWalkAway(); });
                return;
            }
            // The first read that succeeds decides.
            const ReturnHoldInfo& hold = account.returnHold;
            if (hold.holdId.isEmpty() || hold.holdId == m_walkAwayOldHoldId) {
                return;
            }
            if (m_walkAwayKeptPc == KeptPcAfterEnd::EndIfPaid
                && hold.kind == QLatin1String("free")) {
                return;
            }
            // The server's times, never this PC's clock. A hold that lasts longer than an End
            // without an answer can keep one belongs to another rental.
            const QDateTime readAt = QDateTime::fromString(
                result.body.value(QStringLiteral("at")).toString(), Qt::ISODateWithMs);
            const QDateTime until = QDateTime::fromString(hold.expiresAt, Qt::ISODateWithMs);
            if (!readAt.isValid() || !until.isValid()
                || until > readAt.addSecs(kKeptPcLongestSeconds)) {
                return;
            }
            endHoldOfWalkAway(hold.holdId);
        });
    });
}

void SeatHubClient::endHoldOfWalkAway(const QString& holdId)
{
    if (m_walkAwayClock.elapsed() >= m_walkAwayWindowMs) {
        return;
    }
    const quint64 walkAway = m_walkAwayToken;
    const quint64 epoch = m_authEpoch;
    m_controlPlane->endHold(
        holdId,
        [this, holdId, walkAway, epoch](ControlPlaneClient::EndHoldOutcome outcome, const QString&,
                                        const QString&) {
            onClientThread(this, [this, holdId, walkAway, epoch, outcome]() {
                if (walkAway != m_walkAwayToken || epoch != m_authEpoch) {
                    return;
                }
                if (outcome == ControlPlaneClient::EndHoldOutcome::Ended) {
                    fetchAccountStateFallback(); // Home drops the hold.
                } else if (outcome != ControlPlaneClient::EndHoldOutcome::NotFound) {
                    afterWalkAwayPause([this, holdId]() { endHoldOfWalkAway(holdId); });
                }
            });
        },
        false);
}

void SeatHubClient::afterWalkAwayPause(std::function<void()> next)
{
    const int delayMs = jitteredReconnectDelay(m_walkAwayPauseMs);
    m_walkAwayPauseMs = qMin(m_walkAwayPauseMs * 2, 10000);
    const quint64 walkAway = m_walkAwayToken;
    const quint64 epoch = m_authEpoch;
    QTimer::singleShot(delayMs, this, [this, walkAway, epoch, next]() {
        if (walkAway == m_walkAwayToken && epoch == m_authEpoch) {
            next();
        }
    });
}

bool SeatHubClient::askEndChoice(QWindow* owner, bool serverConfirmedActive,
                                 const EndChoiceAnswer* first)
{
    // CUST-22: the one route for every deliberate exit. Before a control-plane session exists (the
    // local tracer) there is no End to carry a choice, so the plain local end is correct. While
    // connecting or streaming, the question is asked; a failed prompt is not turned into a
    // consent-free quit.
    if (!inControlPlaneSession()) {
        interrupt();
        return false;
    }
    // CR-09: active terms belong to the rental, not to whichever adapter instance is attached.
    // A replacement engine's own run flag starts false; the rental's `m_streamStarted` keeps the
    // deck and the wire marker active before its `connectionStarted` arrives.
    const bool serverActiveTerms = serverConfirmedActive || m_activeTermsLatched;
    // CR-09: active terms belong to the rental, not to whichever adapter instance is attached. A
    // replacement engine's own run flag starts false, so while the reconnect owns the stream the
    // rental's `m_streamStarted` forces the confirmed-active question. On the first stream the
    // adapter's own run fact already carries this and is left to decide.
    const bool activeTerms = serverActiveTerms
                             || (m_streamStarted
                                 && m_reconnect.state() != seathub::StreamReconnect::State::Idle);
    if (m_endChoiceHas) {
        // One attempt, one question: a second Q or X while the answer is being handled must not
        // open a second prompt or send a second End.
        return true;
    }
    EngineSession* engine = m_session ? qobject_cast<EngineSession*>(m_session->upstreamSession())
                                      : nullptr;
    QWindow* window = owner ? owner : m_hostWindow;
    if (engine) {
        // 08-09 (H11): the adapter picks the cost line from its own run-start fact; the server's
        // own ACTIVE word (CancelLostToActive, or a guarded 409 latched for this attempt) overrides
        // it, because then the stream's minimum really does apply even while this client is still
        // connecting.
        // A second asking always follows the server's own ACTIVE word.
        const bool asked = first         ? engine->requestEndChoiceAgain(window, *first)
                           : activeTerms ? engine->requestEndChoiceConfirmedActive(window)
                                         : engine->requestEndChoice(window);
        if (asked) {
            return true;
        }
    }
    // The engine adapter does not exist yet (pairing/prep) or cannot ask: the same dialog, owned by
    // the visible Qt window. Its definition still lives in the adapter.
    return seathub::showEndChoiceOnQtOwner(
        window, m_streamStarted || activeTerms,
        [this](const EndChoiceAnswer& answer) { handleEndChoiceAnswered(answer); },
        first ? *first : EndChoiceAnswer{true, 10, false});
}

void SeatHubClient::scheduleEndReask()
{
    // H13: exactly one re-ask for the attached attempt, after `WM_NCDESTROY` has cleared the
    // native dialog's state. A synchronous re-open from the answer sink would find a closed State
    // and could report `Opened` without a usable question.
    if (m_endReaskScheduled || !m_activeTermsLatched) {
        return;
    }
    m_endReaskScheduled = true;
    QTimer::singleShot(0, this, [this]() {
        m_endReaskScheduled = false;
        requestDeferredEndReask();
    });
}

void SeatHubClient::requestDeferredEndReask()
{
    if (!m_activeTermsLatched || !inControlPlaneSession() || m_sessionId.isEmpty()) {
        return;
    }
    // The conflict resolved the refused intent on the same attached attempt. A fresh answer is a
    // new intent, so it gets a fresh claim; the attempt itself, its session and its owner do not
    // change.
    if (m_endChoiceHas) {
        return;
    }
    m_endDispatchedForAttempt = false;
    m_endStopRequested = false;
    m_endDelivery = EndDelivery::Active;
    m_teardownGuard.reset();
    // A copy: `askEndAgain()` writes the member.
    const EndChoiceAnswer first = m_endReaskFirst;
    askEndAgain(m_hostWindow, first);
}

bool SeatHubClient::requestShellClose(QWindow* owner)
{
    // H12 / ADR-0203 AM-4: the customer already answered this attempt's question when they kept a
    // seat while waiting. Closing is not a second choice: nothing is asked, nothing is sent and
    // nothing is journalled - not even when a conversion lands while this runs. The hold, its
    // length and its billing continue, and the next launch reads it from the server again.
    if (hasConfirmedWaitingHold()) {
        return false;
    }
    // ADR-0211 item 4a/5: an attached attempt that already ended - a server-confirmed strict
    // Cancel or End, a terminal read, or a pre-stream failure - has nothing left to ask about.
    // A live wait or a live stream still asks through the one question below. Keep m_sessionId:
    // a retried End still needs it.
    if (m_sessionEnded && !(m_session && m_session->active())) {
        return false;
    }
    return requestEndChoice(owner);
}

bool SeatHubClient::hasConfirmedWaitingHold() const
{
    // A running stream's close is still the one End question, whatever else is true.
    if (m_session && m_session->active()) {
        return false;
    }
    if (!m_heldWaitSessionId.isEmpty()) {
        // A waiting seat this device recovered is the server's, not this app's attempt.
        return true;
    }
    // Only a hold the server confirmed for this very session counts; a leftover from another
    // attempt (or a `busy` press that never answered) is not a settled choice.
    return !m_sessionId.isEmpty() && m_seatHoldSessionId == m_sessionId
           && m_seatHold.value(QStringLiteral("held")).toBool();
}

void SeatHubClient::setHeldWait(bool active, const QString& sessionId, int minutes, bool noLimit,
                                const QString& billingFrom, const QString& startPath,
                                bool cancelFeeApplies, const QString& error,
                                const QString& reference, bool busy)
{
    QVariantMap next;
    next.insert(QStringLiteral("active"), active);
    next.insert(QStringLiteral("sessionId"), sessionId);
    next.insert(QStringLiteral("minutes"), minutes);
    next.insert(QStringLiteral("noLimit"), noLimit);
    next.insert(QStringLiteral("billingFrom"), billingFrom);
    next.insert(QStringLiteral("startPath"), startPath);
    // 3.68.0/ADR-0212 item 2: the server's per-Play Cancel-minimum fact for this waiting seat.
    next.insert(QStringLiteral("cancelMinimumApplies"), cancelFeeApplies);
    next.insert(QStringLiteral("text"), seatHoldLengthText(minutes, noLimit, false));
    next.insert(QStringLiteral("textArabic"), seatHoldLengthText(minutes, noLimit, true));
    next.insert(QStringLiteral("heldText"),
                active ? QStringLiteral("Your seat is held.") : QString());
    next.insert(QStringLiteral("heldTextArabic"),
                active ? QString::fromUtf8("تم الاحتفاظ بمقعدك.") : QString());
    next.insert(QStringLiteral("busy"), busy);
    next.insert(QStringLiteral("error"), error);
    next.insert(QStringLiteral("reference"), reference);
    m_heldWaitSessionId = active ? sessionId : QString();
    if (m_heldWait == next) {
        return;
    }
    m_heldWait = next;
    emit heldWaitChanged();
}

void SeatHubClient::clearHeldWait()
{
    // An answer already in flight for the seat that just went away is not this view's to restore.
    ++m_heldWaitRead;
    if (m_heldWaitSessionId.isEmpty()
        && !m_heldWait.value(QStringLiteral("active")).toBool()
        && !m_heldWait.value(QStringLiteral("busy")).toBool()) {
        return;
    }
    const bool wasPassiveView = m_appState == QLatin1String(kStateConnecting) && m_sessionId.isEmpty();
    setHeldWait(false, QString(), 0, false, QString(), QString(), false, QString(), QString());
    if (wasPassiveView) {
        setAppState(QString::fromLatin1(kStateHome));
    }
}

void SeatHubClient::noteLiveSession(const QString& liveSessionId)
{
    // H12 / ADR-0203 AM-4: the account frame names the session the server still keeps for this
    // customer. On this device with no attempt of its own, that is the waiting seat a reopened
    // RentaPC shows - and showing it sends nothing: no Play, no pairing, no presence, no Resume.
    if (!m_signedIn) {
        clearHeldWait();
        return;
    }
    if (!m_returnHoldId.isEmpty()) {
        // The wait converted: Home shows it, and the pre-READY view must not shadow it.
        clearHeldWait();
        return;
    }
    m_liveSessionSeen = liveSessionId;
    if (liveSessionId.isEmpty()) {
        // The server keeps nothing for this account any more, or the wait converted (which arrives
        // as `return_hold`): the passive view is over either way.
        clearHeldWait();
        return;
    }
    if (!m_sessionId.isEmpty() || liveSessionId == m_heldWaitSessionId || !m_controlPlane) {
        // This app's own attempt owns its seat; a passive view never shadows it.
        return;
    }
    const quint64 read = ++m_heldWaitRead;
    const quint64 epoch = m_authEpoch;
    m_controlPlane->fetchSession(
        liveSessionId, [this, read, epoch, liveSessionId](const ControlPlaneResult& result) {
            onClientThread(this, [this, read, epoch, liveSessionId, result]() {
                if (read != m_heldWaitRead || epoch != m_authEpoch || !m_signedIn
                    || m_liveSessionSeen != liveSessionId) {
                    // A newer frame or account moved on: this answer is about a seat nobody shows.
                    return;
                }
                applyHeldWaitRead(liveSessionId, result);
            });
        });
}

void SeatHubClient::applyHeldWaitRead(const QString& liveSessionId,
                                      const ControlPlaneResult& result)
{
    if (!result.ok) {
        // 08-62 W-2: one failed read (lost network, 5xx, unreadable answer) is not proof the seat
        // is gone. Only a real 404 says the session no longer exists; anything else keeps the held
        // seat already on screen until a read that answers does.
        if (result.statusCode == 404) {
            clearHeldWait();
        }
        return;
    }
    SessionInfo session;
    if (!SessionInfo::parse(result.body, &session)) {
        // The answer could not be read: leave the seat that is showing as it is.
        return;
    }
    if (session.isTerminal() || !session.hasSeatHold) {
        // Nothing to show: a terminal row, or an attempt that is not a waiting seat.
        clearHeldWait();
        return;
    }
    const QString sessionId = session.id.isEmpty() ? liveSessionId : session.id;
    if (sessionId != liveSessionId) {
        // The answer is about a different session than the one the account named: a stale read, not
        // this customer's waiting seat (T-08-22).
        clearHeldWait();
        return;
    }
    // 3.68.0/ADR-0212 item 2: the server's per-Play fact when known; otherwise the earlier rule
    // (a `boot` start). Carried on the recovered wait so its popup shows the fee it applies.
    const bool cancelFeeApplies = session.hasCancelMinimumApplies
        ? session.cancelMinimumApplies : session.startPath == QLatin1String("boot");
    setHeldWait(true, sessionId, session.seatHoldMinutes,
                session.seatHoldNoLimit, session.seatHoldBillingFrom, session.startPath,
                cancelFeeApplies, QString(), QString());
    // The recovered seat is drawn on Connecting, where the attached attempt's own held state lives.
    // Nothing was posted, paired or resumed to get here.
    if (m_sessionId.isEmpty()
        && (m_appState == QLatin1String(kStateHome) || m_appState.isEmpty())) {
        setAppState(QString::fromLatin1(kStateConnecting));
    }
}

void SeatHubClient::releaseHeldWait(const QString& shownSessionId, const QString& shownStartPath,
                                    int shownMinutes, bool shownNoLimit,
                                    const QString& shownBillingFrom, bool shownFeeApplies)
{
    // H12 / ADR-0203 AM-4 / B3: the one pre-READY release. A boot seat bills from the press and a
    // queue place is free, so leaving a recovered wait with no way to end it would let a boot hold
    // accrue with no customer stop. 08-17 / B7 + 3.68.0/ADR-0212 item 2: the popup hands back the
    // snapshot it showed; a snapshot that no longer names the waiting seat, its path, length,
    // no-limit flag, billing origin or the fee flag it showed changes nothing and sends nothing (a
    // converted wait belongs to Home).
    if (m_heldWaitSessionId.isEmpty() || !m_controlPlane) {
        return;
    }
    if (shownSessionId.isEmpty() || shownSessionId != m_heldWaitSessionId
        || !m_heldWait.value(QStringLiteral("active")).toBool()) {
        return;
    }
    if (m_heldWait.value(QStringLiteral("busy")).toBool()) {
        return;
    }
    if (shownStartPath != m_heldWait.value(QStringLiteral("startPath")).toString()
        || shownMinutes != m_heldWait.value(QStringLiteral("minutes")).toInt()
        || shownNoLimit != m_heldWait.value(QStringLiteral("noLimit")).toBool()
        || shownBillingFrom != m_heldWait.value(QStringLiteral("billingFrom")).toString()) {
        return;
    }
    const QString sessionId = m_heldWaitSessionId;
    const int minutes = m_heldWait.value(QStringLiteral("minutes")).toInt();
    const bool noLimit = m_heldWait.value(QStringLiteral("noLimit")).toBool();
    const QString billingFrom = m_heldWait.value(QStringLiteral("billingFrom")).toString();
    const QString startPath = m_heldWait.value(QStringLiteral("startPath")).toString();
    const bool feeApplies = m_heldWait.value(QStringLiteral("cancelMinimumApplies")).toBool();
    // 08-62 (W-1): a popup that showed no fee while the fee now applies sends nothing and asks the
    // view to reopen its popup with the current seat. A fee that turned false since the popup
    // opened sends the release unmarked: the customer agreed to end the seat either way.
    if (!shownFeeApplies && feeApplies) {
        emit heldWaitFeeAppeared();
        return;
    }
    const bool markedFee = shownFeeApplies && feeApplies;
    setHeldWait(true, sessionId, minutes, noLimit, billingFrom, startPath, feeApplies,
                QString(), QString(), true);
    // The customer's own release of a held seat is `/end` with `hold: true` and no length: the
    // server settles the elapsed whole minutes of a boot hold, or gives up a free queue place, and
    // ends the session in that one transaction (`customer.py:1019-1027`). A strict Cancel would
    // settle nothing, and a length would be the H11 disclosure this ending never carries.
    EndReport report;
    report.customerQuit = true;
    report.hasHold = true;
    report.hold = true;
    report.holdMinutes = -1;
    // 3.68.0/ADR-0212 item 2 / 08-62 (W-1): the marker is set only when the popup showed the fee
    // and the current fact still applies it; a fee that turned false sends unmarked.
    report.bootCancelMinimumDisclosed = markedFee;
    // 08-27 T2 (WR-02): the exact intent is journalled to disk before the first POST, in its own
    // `.waiting-release` sibling, so an app exit before the server confirms cannot lose the
    // customer's confirmed release. The existing serialized, account-fenced drain owns the send
    // and the replay; this process records the path's owner just like any other durable End.
    EndOutbox::Entry written;
    if (!m_endOutbox.put(sessionId, m_accountId, false, report, EndDelivery::WaitingRelease,
                         &written)) {
        // A failed save is never an excuse for an unjournaled chargeable POST: keep the seat shown
        // with the local retry sentence so the customer can press End hold again.
        const SeatHubFailure failure = SeatHubFailure::local(
            QStringLiteral("We couldn't end this hold. Try again in a moment."));
        setHeldWait(true, sessionId, minutes, noLimit, billingFrom, startPath, feeApplies,
                    failure.error, failure.reference, false);
        if (m_accountId.isEmpty()) {
            // Nothing can be saved without the account; read it so the next press works.
            readAccount();
        }
        return;
    }
    captureSentEndIntent(sessionId, EndDelivery::WaitingRelease, &written);
    drainEndOutbox();
}

void SeatHubClient::cancelConnecting(QWindow* owner)
{
    // ADR-0187 AD-1: Connecting's Cancel is not the End question. Before the engine exists it is a
    // strict cancel: journal the record, post `/cancel` once, and return Home with no question.
    // It never posts `/end`, never creates or releases a hold and never charges. After the engine
    // handoff the route is unchanged, so the ordinary End question decides.
    if (!inControlPlaneSession()) {
        interrupt();
        return;
    }
    // ADR-0212 item 1: once RentaPC's own pairing completed (or the engine is active) Cancel is
    // hidden and the press is the ordinary End question, never a strict Cancel.
    if ((m_session && m_session->active()) || m_renterPaired) {
        requestEndChoice(owner);
        return;
    }
    // CR-01: from this tap until the attempt is reset, no host answer, pairing completion or
    // stream start may begin anything. Set after the active-engine branch above: a Cancel that
    // became the End question is not the strict cancel.
    if (!m_cancelRequested) {
        m_cancelRequested = true;
    }
    const QString sessionId = m_sessionId;
    if (sessionId.isEmpty()) {
        interrupt();
        return;
    }
    sendStrictCancel(owner, sessionId, false);
}

void SeatHubClient::confirmBootCancel(QWindow* owner, const QString& shownSessionId,
                                      bool shownFeeApplies)
{
    // 08-17 / B7: the warning's confirmation belongs to the attempt it showed. Anything else
    // returns before changing state, journalling or sending.
    if (shownSessionId.isEmpty() || shownSessionId != m_sessionId) {
        return;
    }
    // 08-35: an attempt that already ended (refused start, confirmed Cancel, failure) takes no late
    // confirmation. Only the ended flag is tested: after an unconfirmed answer the customer may
    // press Cancel again (sendStrictCancel keeps the record), so m_cancelRequested must not block.
    if (m_sessionEnded) {
        return;
    }
    if (!inControlPlaneSession()) {
        interrupt();
        return;
    }
    // 08-35: a paired attempt has a started engine (`active()`) well before its stream, so the
    // engine's state is not the test. Only a live stream, or the server's own ACTIVE word, makes
    // this the End question; before that the confirmation is the strict Cancel.
    if (m_streamStarted || m_activeTermsLatched) {
        requestEndChoice(owner);
        return;
    }
    // ADR-0212 item 1 (ruling 1): no strict Cancel after RentaPC's own pairing completed. Before
    // the stream there is nothing to end, so the late confirmation sends nothing and asks nothing.
    if (m_renterPaired) {
        return;
    }
    // 3.68.0/ADR-0212 item 2 / 08-62 (W-1): the confirmation showed the server's fact and captured
    // it. A fee that turned false since (including a start-path change under the fallback) sends
    // one unmarked Cancel; only a warning that showed no fee while the fee now applies sends
    // nothing.
    const bool feeApplies = cancelMinimumApplies();
    if (!shownFeeApplies && feeApplies) {
        return;
    }
    m_cancelRequested = true;
    const QString sessionId = m_sessionId;
    if (sessionId.isEmpty()) {
        interrupt();
        return;
    }
    sendStrictCancel(owner, sessionId, shownFeeApplies && feeApplies);
}

void SeatHubClient::sendStrictCancel(QWindow* owner, const QString& sessionId,
                                     bool bootCancelMinimumDisclosed)
{
    const QString accountId = m_accountId;
    if (m_cancelUnconfirmed) {
        m_cancelUnconfirmed = false;
        emit cancelUnconfirmedChanged();
    }
    // Written before the POST, like the End record (V-OUTBOX): a crash between the tap and the
    // answer leaves a record the next launch replays through `/cancel`, with the same marker.
    const bool saved = m_endOutbox.putCancel(sessionId, accountId, bootCancelMinimumDisclosed);
    if (!saved && accountId.isEmpty()) {
        // Nothing can be saved without the account; read it so the next press works.
        readAccount();
    }
    if (bootCancelMinimumDisclosed && !saved) {
        // 08-29 (CR-02): a marked Cancel is paid, so it is never sent without the record a relaunch
        // replays. Nothing is posted; the attempt stays on Connecting with the existing unconfirmed
        // line, exactly like an unconfirmed answer, and the customer can press Cancel again.
        m_cancelUnconfirmed = true;
        emit cancelUnconfirmedChanged();
        cancelPairingBeforeJournalClose(m_pairing);
        interruptCancelledEngine();
        return;
    }
    m_controlPlane->cancelSession(
        sessionId, [this, sessionId, owner](ControlPlaneClient::CancelOutcome outcome) {
            onClientThread(this, [this, sessionId, owner, outcome]() {
                if (m_sessionId != sessionId || m_cancelConfirmed) {
                    // A different Play owns the facade now; the journal entry is the next launch's
                    // (or the next drain's) to answer, never this stale callback's. The same for an
                    // attempt whose Cancel the outbox's repeat already had confirmed.
                    return;
                }
                // 08-62: once a 409 has answered a Cancel and cleared m_cancelRequested, a later
                // answer from an earlier press cannot stop the stream it started or reopen the
                // End question. A Confirmed answer still ends the attempt.
                if (!m_cancelRequested
                    && outcome != ControlPlaneClient::CancelOutcome::Confirmed) {
                    return;
                }
                if (outcome == ControlPlaneClient::CancelOutcome::Unconfirmed) {
                    // The server may still own the session: show the copy.md line and keep the
                    // record for the next launch. Nothing is claimed about the hold.
                    m_cancelUnconfirmed = true;
                    emit cancelUnconfirmedChanged();
                    // 08-62 (W-3): an unclear answer drops the kept pairing result; nothing starts.
                    clearKeptPairing();
                    // CR-01: nothing new may start for this attempt, and an engine that already
                    // did stops here. No End is posted: the server's answer is unknown.
                    cancelPairingBeforeJournalClose(m_pairing);
                    interruptCancelledEngine();
                    // The saved record is sent again at the outbox's own pace until the server
                    // answers; the customer does not have to press Cancel a second time.
                    scheduleEndOutboxRetry();
                    return;
                }
                applyStrictCancelAnswer(owner, sessionId, outcome);
            });
        },
        bootCancelMinimumDisclosed);
}

void SeatHubClient::applyStrictCancelAnswer(QWindow* owner, const QString& sessionId,
                                            ControlPlaneClient::CancelOutcome outcome)
{
    if (m_cancelUnconfirmed) {
        m_cancelUnconfirmed = false;
        emit cancelUnconfirmedChanged();
    }
    if (outcome == ControlPlaneClient::CancelOutcome::CancelLostToActive) {
        // The session became ACTIVE first: only the customer's answer on the one End
        // dialog may post `/end`. The strict record is dropped; no hold is touched.
        m_endOutbox.removeCancel(sessionId, m_accountId);
        // CR-01: the server says a session is ACTIVE, so this is no longer a strict
        // cancel; the customer's own answer on the End question takes over.
        m_cancelRequested = false;
        // 08-62: the session already ended before this 409 arrived; a late 409 must
        // not open the End question over Home or apply a kept result.
        if (m_sessionEnded) {
            clearKeptPairing();
            return;
        }
        // H13: the server's ACTIVE word is latched for this attached attempt, so every
        // later manual or native open draws active terms too.
        m_activeTermsLatched = true;
        // 08-62 (W-3): a pairing result that arrived while the Cancel was unanswered was
        // kept for this attempt instead of dropped. Only this attempt's own result is
        // applied, and a 409 on its own never ends the session.
        const KeptPairing kept = m_keptPairing;
        clearKeptPairing();
        const bool keptForThisAttempt = kept.has && kept.sessionId == sessionId
            && !m_sessionEnded;
        if (keptForThisAttempt && !kept.failed
            && (kept.hasHost || kept.hasCompletion)) {
            // 08-09 (H11): the server confirmed an ACTIVE stream, so this dialog must
            // draw the stream's cost line. It opens BEFORE the engine is built and
            // started, because starting the engine blocks this thread. An End question
            // that cannot open does not drop the kept result.
            // The customer had pressed Cancel, so the question starts on `Cancel my session`.
            askEndAgain(owner, EndChoiceAnswer{false, -1, false});
            // Apply the kept result through its own handlers, in the order the seam
            // sends them; each consumes the classification, so it is set again.
            if (kept.hasHost) {
                m_pairingClassification = kept.classification;
                handleHostResolved(kept.sessionId, kept.host);
            }
            if (kept.hasCompletion) {
                m_pairingClassification = kept.classification;
                handlePairingCompleted(kept.clientUuid);
            }
            return;
        }
        if (keptForThisAttempt && kept.failed) {
            // A really-failed pairing shows today's failure and sends today's failed
            // End; no End question.
            m_pairingClassification = kept.classification;
            handlePairingFailed(kept.failure);
            return;
        }
        // 08-09 (H11): the server confirmed an ACTIVE stream, so this dialog must draw the
        // stream's cost line and a Hold answered here is a disclosed Hold. This is the one
        // route that does not wait for its own connectionStarted.
        askEndAgain(owner, EndChoiceAnswer{false, -1, false});
        return;
    }
    m_endOutbox.removeCancel(sessionId, m_accountId);
    // Confirmed: the pending Play is over. This mirrors `interrupt()`'s pre-engine
    // branch exactly, minus the End - a cancel sends nothing more. ADR-0189 AD-4: the
    // attempt is ended, so a late host or pairing answer for it is refused.
    setAttachedSessionEnded(true);
    m_cancelConfirmed = true;
    // 04-29 (D1): the attempt ended by the customer's own confirmed Cancel, so Play's
    // pre-Play End step has nothing to end for it (a stray `/end` otherwise).
    m_attemptEndedByCancel = true;
    cancelPairingBeforeJournalClose(m_pairing);
    finishPlay(QStringLiteral("cancelled"), QStringLiteral("cancelled"),
               m_lastFailedStep);
    m_liveness->stop();
    m_sessionChannel->close();
    // CR-01: an engine that started between the tap and this answer stops with this
    // attempt. The ended guard above makes its own readyForDeletion release only.
    interruptCancelledEngine();
    resetConnecting();
    setHomeStatus(QString::fromLatin1(kHomeReady));
    setAppState(!m_signedIn ? QString::fromLatin1(kStateSignedOut)
                            : QString::fromLatin1(kStateHome));
}

// 3.59.0/ADR-0203 AD-8: `Hold my seat`. The three lengths the contract carries, plus the deck's
// `No limit` (`minutes` 0). Nothing else is a length the customer can press.
void SeatHubClient::requestSeatHold(int minutes)
{
    if (minutes != 10 && minutes != 30 && minutes != 60) {
        return;
    }
    postSeatHold(minutes);
}

void SeatHubClient::requestSeatHoldNoLimit()
{
    postSeatHold(0);
}

void SeatHubClient::postSeatHold(int minutes)
{
    // Keeping a seat needs a session to keep it on, and never runs while another request is out: one
    // press, one `POST`. A server older than the route answers 404, which is shown as the existing
    // generic sentence and changes nothing (D-22).
    if (m_sessionId.isEmpty() || !m_controlPlane) {
        return;
    }
    if (m_seatHold.value(QStringLiteral("busy")).toBool()) {
        return;
    }
    setSeatHoldState(false, true, 0, false,
                     m_seatHold.value(QStringLiteral("error")).toString(),
                     m_seatHold.value(QStringLiteral("errorArabic")).toString(),
                     m_seatHold.value(QStringLiteral("reference")).toString());

    const QString sessionId = m_sessionId;
    m_controlPlane->seatHold(
        sessionId, minutes, [this, sessionId](const ControlPlaneResult& result) {
            // The answer arrives on the network thread; the state it touches (m_startPath,
            // m_seatHold, and their signals) belongs to the facade's own thread, so it is marshalled
            // back before it is applied - the same rule every other control-plane callback follows.
            onClientThread(this, [this, sessionId, result]() {
                // An answer for a session that is no longer the attempt's own says nothing about the
                // screen in front of the customer.
                if (m_sessionId != sessionId) {
                    return;
                }
                if (result.ok) {
                    SessionInfo session;
                    if (SessionInfo::parse(result.body, &session)) {
                        setStartPath(session.startPath);
                        // 3.68.0/ADR-0212 item 2: every session answer updates the fee fact too,
                        // independently of whether the start path changed.
                        setCancelMinimumAppliesState(session.hasCancelMinimumApplies,
                                                     session.cancelMinimumApplies);
                        setSeatHoldState(true, false, session.seatHoldMinutes,
                                         session.seatHoldNoLimit, QString(), QString(), QString(),
                                         session.seatHoldBillingFrom);
                        // The confirmed seat belongs to this attempt, so a passive view recovered
                        // for another device's wait has nothing to add now (H12).
                        m_seatHoldSessionId = session.id.isEmpty() ? m_sessionId : session.id;
                        clearHeldWait();
                        return;
                    }
                }
                // The server's own sentence and reference, verbatim; the Arabic only where the deck has
                // one for that cause (a cooldown does, a seat-hold refusal does not).
                QString arabic;
                if (result.failure == QLatin1String("PLAY_COOLDOWN")) {
                    arabic = arabicPlayCooldownSentence(result.error, result.retryAfterSeconds);
                }
                setSeatHoldState(false, false, 0, false, result.error, arabic, result.reference);
                // No seat was confirmed, so this attempt holds nothing to close quietly on.
                m_seatHoldSessionId.clear();
            });
        });
}

void SeatHubClient::setSeatHoldState(bool held, bool busy, int minutes, bool noLimit,
                                     const QString& error, const QString& errorArabic,
                                     const QString& reference, const QString& billingFrom)
{
    QVariantMap next;
    next.insert(QStringLiteral("held"), held);
    next.insert(QStringLiteral("busy"), busy);
    next.insert(QStringLiteral("minutes"), minutes);
    next.insert(QStringLiteral("noLimit"), noLimit);
    next.insert(QStringLiteral("billingFrom"), billingFrom);
    next.insert(QStringLiteral("text"), seatHoldLengthText(minutes, noLimit, false));
    next.insert(QStringLiteral("textArabic"), seatHoldLengthText(minutes, noLimit, true));
    next.insert(QStringLiteral("error"), error);
    next.insert(QStringLiteral("errorArabic"), errorArabic);
    next.insert(QStringLiteral("reference"), reference);
    // The held sentence itself, in both languages (copy.md § Play flow: `Your seat is held.` /
    // «تم الاحتفاظ بمقعدك.»), so the screen draws no wording of its own.
    next.insert(QStringLiteral("heldText"),
                held ? QStringLiteral("Your seat is held.") : QString());
    next.insert(QStringLiteral("heldTextArabic"),
                held ? QStringLiteral("تم الاحتفاظ بمقعدك.") : QString());
    if (m_seatHold == next) {
        return;
    }
    m_seatHold = next;
    emit seatHoldChanged();
}

void SeatHubClient::applyReturnHold(const ReturnHoldInfo& hold)
{
    const QString id = hold.holdId;
    const bool changed = id != m_returnHoldId || hold.kind != m_returnHoldKind
                         || hold.expiresAt != m_returnHoldExpiresAt
                         || hold.paused != m_returnHoldPaused
                         || hold.cancelMinimumApplies != m_returnHoldCancelMinimum;
    m_returnHoldId = id;
    m_returnHoldKind = hold.kind;
    m_returnHoldExpiresAt = hold.expiresAt;
    m_returnHoldPaused = hold.paused;
    m_returnHoldCancelMinimum = hold.cancelMinimumApplies;
    if (!id.isEmpty()) {
        // The wait has converted: Home's hold card owns it now, with its own Resume and End hold,
        // so the pre-READY waiting view is over and a release there can never touch this hold.
        clearHeldWait();
    }
    if (changed) {
        emit returnHoldChanged();
    }
    // 04-30 T8 (review WR-01 = CR-03): every hold update lands here, so this is also where a
    // Resume's wait ends when the hold it pressed has gone or been replaced by another. A press is
    // in flight or waiting exactly while `m_resumeAttemptHoldId` is non-empty (`endResumeRepeat()`
    // clears it), and moving the token is what makes a late answer not this press's.
    if (!m_resumeAttemptHoldId.isEmpty()
        && (m_homeStatus == QLatin1String(kHomeChecking)
            || m_homeStatus == QLatin1String(kHomePreviousEnding))
        && id != m_resumeAttemptHoldId) {
        endResumeRepeat();
        if (id.isEmpty()) {
            // The hold ended under the wait: the same frozen refusal `hold_expired` shows.
            m_failure = SeatHubFailure::local(
                            QStringLiteral("This hold has ended. No new session was started."))
                            .toVariantMap();
            emit failureChanged();
            setHomeStatus(QString::fromLatin1(kHomeRefused));
        }
        else {
            // Another hold is on Home now (a fresh Play's): no wait, and nothing resumed.
            setHomeStatus(QString::fromLatin1(kHomeReady));
        }
    }
}

QString SeatHubClient::resumeIdempotencyKey(const QString& holdId)
{
    // One key per Resume press, held in memory only (CR-01). A different hold always starts a new
    // key; a completed press clears it in the callback, so only a transport retry reuses it.
    if (m_resumeAttemptHoldId != holdId) {
        m_resumeAttemptHoldId = holdId;
        m_resumeAttemptKey.clear();
    }
    if (m_resumeAttemptKey.isEmpty()) {
        m_resumeAttemptKey = QUuid::createUuid().toString(QUuid::WithoutBraces);
    }
    return QStringLiteral("hold-resume:%1:%2").arg(holdId, m_resumeAttemptKey);
}

void SeatHubClient::resumeHold()
{
    // C-SAMEPLAY for Resume (screens.md §24): while a busy Resume waits, Home's Resume is disabled,
    // and any press that still arrives is this press, not a new one. ADR-0223: a Try again that is
    // still ending the old session (retryBusy) sends nothing more either.
    if (!m_signedIn || m_returnHoldId.isEmpty() || m_retryBusy
            || m_homeStatus == QLatin1String(kHomePreviousEnding)) {
        return;
    }
    // The step Try again takes, so a Resume waits exactly as a Play does: for an account not read
    // yet and for a saved End or Cancel.
    const RetryStep previous = m_retryStep;
    m_retryStep = RetryStep{RetryStepKind::Resume, m_returnHoldId,
                            m_returnHoldKind == QLatin1String("charged"), false};
    startStep();
    // Only a wait for the old session's End goes on by itself and reads the step again. Otherwise
    // put the old one back: a Resume records itself when its answer arrives.
    if (!m_retryBusy) {
        m_retryStep = previous;
    }
}

void SeatHubClient::beginResumeRequest(const QString& holdId, bool chargedHold)
{
    const QString key = resumeIdempotencyKey(holdId);
    // A new press: any repeat still armed for an earlier one finds the token moved on. An End
    // hold still in flight belongs to the previous step and must not overwrite this Resume's step.
    ++m_resumeToken;
    ++m_endHoldToken;
    m_resumeRepeatBackoffMs = kPlayRepeatInitialBackoffMs;
    m_resumeAttemptCharged = chargedHold;
    setHomeStatus(QString::fromLatin1(kHomeChecking));
    postResumeRequest(holdId, key, chargedHold);
}

void SeatHubClient::postResumeRequest(const QString& holdId, const QString& key, bool chargedHold)
{
    const quint64 resumeToken = m_resumeToken;
    m_controlPlane->resumeHold(
        holdId, ownClientCertificateFingerprint(), key,
        [this, holdId, resumeToken, chargedHold](ControlPlaneClient::ResumeOutcome outcome,
                                    const QString& sessionId, const QString& error,
                                    const QString& reference, int statusCode,
                                    const ControlPlaneResult& result) {
            onClientThread(this, [this, holdId, resumeToken, chargedHold, outcome, sessionId,
                                  error, reference, statusCode, result]() {
                // The answer of a press that is no longer the current one (a sign-out, an End hold
                // or a newer press) is not this Resume's to act on.
                if (resumeToken != m_resumeToken) {
                    return;
                }
                if (handleBlockedAccount(result)) {
                    return;
                }
                // ADR-0223: this press is the failed step until another step replaces it - a
                // refusal, a hold_busy repeat failure, or the accepted attempt it attaches.
                m_retryStep = RetryStep{RetryStepKind::Resume, holdId, chargedHold, false};
                // A transport failure or a 5xx does not prove the server missed this press: the
                // Resume may have committed before the answer was lost. Keep this press's key so the
                // retry replays the same request. `hold_busy` is not final either - the server
                // rolled back and stored nothing - so its repeat keeps the key too. Any other HTTP
                // answer is final, so the next tap is a fresh request (CR-01, WR-03).
                const bool finalAnswer =
                    outcome != ControlPlaneClient::ResumeOutcome::HoldBusy
                    && !(outcome == ControlPlaneClient::ResumeOutcome::Failed
                         && (statusCode == 0 || statusCode >= 500));
                if (finalAnswer) {
                    // `endResumeRepeat()` owns both clears; doing them twice here was dead code
                    // (04-30 T8, review IN-02).
                    endResumeRepeat();
                }
                if (outcome == ControlPlaneClient::ResumeOutcome::Resumed && !sessionId.isEmpty()) {
                    // The held PC is ours again: the ordinary Connecting flow, nothing else.
                    // ADR-0189 AD-3: mark the attempt as Resume-origin before the screen can read it.
                    if (!m_connectingFromHold) {
                        m_connectingFromHold = true;
                        emit connectingFromHoldChanged();
                    }
                    // ADR-0223: the attempt is a return to this hold, and is not free when the hold
                    // was charged; recorded before `beginSession()` so any later failure reads it.
                    m_attemptFromChargedHold = chargedHold;
                    setHomeStatus(QString::fromLatin1(kHomeReady));
                    beginSession(sessionId);
                    return;
                }
                if (outcome == ControlPlaneClient::ResumeOutcome::HoldBusy) {
                    // C-SAMEPLAY: the busy Resume stays on Home, no sentence and no refusal, and the
                    // same request is repeated with the same Idempotency-Key until another answer.
                    scheduleResumeRepeat();
                    return;
                }
                if (outcome == ControlPlaneClient::ResumeOutcome::HoldExpired
                    || outcome == ControlPlaneClient::ResumeOutcome::InvalidKey) {
                    // The hold is over (or this key can never work again): drop it locally and
                    // re-read, never fall back to Play and never End the session.
                    applyReturnHold(ReturnHoldInfo());
                    fetchAccountStateFallback();
                }
                if (outcome == ControlPlaneClient::ResumeOutcome::UserHasSession
                    || outcome == ControlPlaneClient::ResumeOutcome::PreviousEnding
                    || outcome == ControlPlaneClient::ResumeOutcome::KeyConflict
                    || outcome == ControlPlaneClient::ResumeOutcome::RefusedBalance
                    || outcome == ControlPlaneClient::ResumeOutcome::Refused
                    || outcome == ControlPlaneClient::ResumeOutcome::HoldExpired
                    || outcome == ControlPlaneClient::ResumeOutcome::InvalidKey) {
                    // The server's own sentence, exactly as `POST /api/sessions` refusals show:
                    // Home, the sentence, the reference, and a way to top up when it is the floor.
                    // A 404's generic text is replaced by the frozen hold-ended line (copy.md).
                    const QString shown = outcome == ControlPlaneClient::ResumeOutcome::HoldExpired
                                              ? QStringLiteral("This hold has ended. No new session "
                                                               "was started.")
                                              : error;
                    SeatHubFailure failure = SeatHubFailure::local(shown);
                    failure.reference = reference;
                    m_failure = failure.toVariantMap();
                    emit failureChanged();
                    setHomeStatus(QString::fromLatin1(kHomeRefused));
                    return;
                }
                // A transport failure or an answer outside the frozen set: the error view, still
                // never a Play and never an End. Home leaves any wait first, or `Try again` would
                // land on a Home that never accepts a Play (04-30 T8, review CR-04).
                // ADR-0223: `Try again` repeats this Resume for the hold it was pressed for.
                setHomeStatus(QString::fromLatin1(kHomeReady));
                m_retryStep = RetryStep{RetryStepKind::Resume, holdId, chargedHold, false};
                raiseFailure(SeatHubFailure::local(
                    QStringLiteral("We couldn't resume this PC. Try again in a moment.")));
            });
        });
}

void SeatHubClient::scheduleResumeRepeat()
{
    // C-SAMEPLAY: Home keeps the busy Resume and names what is happening.
    setHomeStatus(QString::fromLatin1(kHomePreviousEnding));

    // Spacing: the same reconnect pace the Play wait uses (V9 - 1 s growing x1.6 with up to 20%
    // jitter to a 5 s cap). `docs/spec` names no pace for this repeat and this adds no value of its
    // own; the repeat ends with the first answer that is not `hold_busy`.
    const int delayMs = jitteredReconnectDelay(m_resumeRepeatBackoffMs);
    m_resumeRepeatBackoffMs = qMin(int(m_resumeRepeatBackoffMs * 1.6), kPlayRepeatMaxBackoffMs);

    const quint64 resumeToken = m_resumeToken;
    const quint64 authEpoch = m_authEpoch;
    QTimer::singleShot(delayMs, this, [this, resumeToken, authEpoch]() {
        repeatResumeRequest(resumeToken, authEpoch);
    });
}

void SeatHubClient::repeatResumeRequest(quint64 resumeToken, quint64 authEpoch)
{
    // Only the press that armed this repeat, for the sign-in it was armed under, and only while
    // Home is still showing the wait and the hold that press was for is still the attempt's.
    // ADR-0223: the attempt's own hold, not `m_returnHoldId` - a dropped hold must not leave Home
    // stuck in `previous_ending`.
    if (resumeToken != m_resumeToken || authEpoch != m_authEpoch || !m_signedIn
            || m_resumeAttemptHoldId.isEmpty()
            || m_homeStatus != QLatin1String(kHomePreviousEnding)) {
        return;
    }
    postResumeRequest(m_resumeAttemptHoldId, resumeIdempotencyKey(m_resumeAttemptHoldId),
                      m_resumeAttemptCharged);
}

void SeatHubClient::endResumeRepeat()
{
    // The press is answered (or abandoned): any repeat still armed finds the token moved on, and
    // the next press mints a new key.
    ++m_resumeToken;
    m_resumeRepeatBackoffMs = 0;
    m_resumeAttemptKey.clear();
    m_resumeAttemptHoldId.clear();
}

void SeatHubClient::endHold()
{
    if (!m_signedIn || m_returnHoldId.isEmpty()) {
        return;
    }
    postEndHold(m_returnHoldId, false);
}

void SeatHubClient::endHoldDisclosed(const QString& shownHoldId)
{
    // ADR-0211 item 4b: the consent marker belongs to the hold the popup opened with, while that
    // hold still carries the server's cancel_minimum_applies flag and the customer is signed in.
    if (!m_signedIn || shownHoldId.isEmpty() || shownHoldId != m_returnHoldId
        || !m_returnHoldCancelMinimum) {
        return;
    }
    postEndHold(shownHoldId, true);
}

void SeatHubClient::postEndHold(const QString& holdId, bool cancelMinimumDisclosed)
{
    stopWalkAway(); // 06-07: a press keeps whatever PC the server holds.
    // C-SAMEPLAY: End hold is the way out of a busy Resume's wait. The press is abandoned here, and
    // Home leaves the wait even before the server answers - including the first request still in
    // flight, whose answer the token bump then drops (04-30 T8, review BL-01/CR-02).
    const bool hadResumeAttempt = m_homeStatus == QLatin1String(kHomeChecking)
                                  || m_homeStatus == QLatin1String(kHomePreviousEnding);
    endResumeRepeat();
    // Ending the hold also abandons any Play press on the wire or repeating - its late answer
    // must not arm a repeat or attach a session after the customer chose to end the hold.
    endPlayRepeat();
    // Ending the hold abandons any `Try again` wait on a previous Resume or Play: the customer
    // asked to stop paying for the PC, so its finishing teardown must not dispatch that wait.
    setRetryBusy(false);
    if (hadResumeAttempt) {
        setHomeStatus(QString::fromLatin1(kHomeReady));
    }
    // ADR-0223: if this End hold fails, `Try again` repeats it with the same hold and the same
    // consent marker the customer agreed to.
    m_retryStep = RetryStep{RetryStepKind::EndHold, holdId, false, cancelMinimumDisclosed};
    const quint64 epoch = m_authEpoch;
    const quint64 endHoldToken = ++m_endHoldToken;
    m_controlPlane->endHold(
        holdId, [this, holdId, epoch, endHoldToken, cancelMinimumDisclosed](
                    ControlPlaneClient::EndHoldOutcome outcome, const QString& error,
                    const QString& reference) {
            onClientThread(this, [this, holdId, epoch, endHoldToken, outcome, error,
                                  reference, cancelMinimumDisclosed]() {
                // A late answer for a signed-out or replaced sign-in, or a request a newer End
                // hold, Play, Resume or sign-out replaced, does nothing: it must not open the
                // error screen with another step or leave a retry behind.
                if (endHoldToken != m_endHoldToken || epoch != m_authEpoch || !m_signedIn) {
                    return;
                }
                if (outcome == ControlPlaneClient::EndHoldOutcome::Ended
                    || outcome == ControlPlaneClient::EndHoldOutcome::NotFound) {
                    // 204 ends it; 404 means it already is. Either way Home has no hold left, and a
                    // fresh read is the source of truth. ADR-0223: the retry step is Play again.
                    if (m_retryStep.kind == RetryStepKind::EndHold && m_retryStep.holdId == holdId) {
                        resetRetryStep();
                    }
                    if (m_returnHoldId == holdId) {
                        applyReturnHold(ReturnHoldInfo());
                    }
                    fetchAccountStateFallback();
                    return;
                }
                if (outcome == ControlPlaneClient::EndHoldOutcome::Busy) {
                    // The owner is streaming on that PC right now: keep the hold and show the
                    // server's own sentence and reference, never retry into the session End.
                    SeatHubFailure failure = SeatHubFailure::local(error);
                    failure.reference = reference;
                    m_failure = failure.toVariantMap();
                    emit failureChanged();
                    setHomeStatus(QString::fromLatin1(kHomeRefused));
                    return;
                }
                // This failure is the End hold's own, even if ErrorScreen was dismissed while
                // the request was on the wire: Try again repeats the End hold, never a Play.
                m_retryStep = RetryStep{RetryStepKind::EndHold, holdId, false, cancelMinimumDisclosed};
                raiseFailure(SeatHubFailure::local(
                    QStringLiteral("We couldn't end this hold. Try again in a moment.")));
            });
        },
        cancelMinimumDisclosed);
}

void SeatHubClient::dispatchRetryStepAfterEnd()
{
    // ADR-0223: a promised start once the old session has ended repeats the step `retry()` copied:
    // Resume for the captured hold, End hold with the same consent while Home still shows that
    // hold (else Home), or Play only for a Play.
    const RetryStep step = m_retryStep;
    if (step.kind == RetryStepKind::Resume && !step.holdId.isEmpty()) {
        const RetryStep resumeStep = resumeStepToSend(step);
        beginResumeRequest(resumeStep.holdId, resumeStep.chargedHold);
        return;
    }
    if (step.kind == RetryStepKind::EndHold) {
        if (!step.holdId.isEmpty() && m_returnHoldId == step.holdId) {
            postEndHold(step.holdId, step.consentDisclosed);
            return;
        }
        setHomeStatus(QString::fromLatin1(kHomeReady));
        resetRetryStep();
        return;
    }
    beginPlayRequest();
}

QString SeatHubClient::signInFailureText(const ControlPlaneResult& result, QString* reference){
    // No HTTP status at all means the request never reached the control plane (`statusCode` is 0 on
    // that path). The deck has one sentence for that and it is the only one this screen adds.
    if (result.statusCode == 0) {
        if (reference) {
            reference->clear();
        }
        return QString::fromLatin1(kOfflineSentence);
    }
    const SeatHubFailure failure = result.toFailure();
    if (reference) {
        *reference = failure.reference;
    }
    return failure.error;
}

bool SeatHubClient::adoptSignIn(const AuthTokenPair& pair, const QString& identity,
                                QString* failureText)
{
    // D-30 / ADR-0050 D-10: the long-lived credential goes to disk only as a DPAPI blob.
    // Sessions are permanent, so the access token itself is the durable, non-expiring
    // credential and it lives in the access slot - the slot the launch-time restore
    // reads. `storeToken` writes no plaintext, and it is the only write path.
    if (!m_tokenStore->storeToken(TokenStore::accessTokenName(), pair.accessToken)) {
        if (failureText) {
            *failureText = SeatHubFailure::local(
                               QStringLiteral("This PC wouldn't let us save your sign-in.")).error;
        }
        return false;
    }
    // Whatever 0.1.x left in its own slot is now stale; two credentials at rest would let
    // a later launch restore the wrong one.
    m_tokenStore->clearToken(TokenStore::refreshTokenName());

    m_controlPlane->setAccessToken(pair.accessToken);

    ++m_authEpoch;
    setSignedIn(true);
    m_account.clear();
    m_accessStatus.clear();
    updateAccountUnfinished();
    clearBlocked();
    // 04-30 T6 (Finding 2): a sign-in starts a fresh account store, so a failure sentence left by
    // the credential this one replaces must not outlive it - and clearing one is a state Home has
    // to see, or it keeps showing the old sentence.
    if (m_accountFailed || !m_accountError.isEmpty() || !m_accountErrorReference.isEmpty()) {
        m_accountFailed = false;
        m_accountError.clear();
        m_accountErrorReference.clear();
        emit accountStatusChanged();
    }
    m_identity = identity;
    emit identityChanged();

    // 06.4/ADR-0067, D-01: the account push channel opens the moment there is a token to open it
    // with - the same one `applyRestoreResult()` opens for a confirmed restore. Marshalled: this
    // runs on the facade thread, `m_sse` lives on the network thread.
    onClientThread(m_sse, [this]() { m_sse->start(); });

    // 06.4/ADR-0067, D-07: a successful sign-in stops the notice timer and clears any signed-out
    // notice left over from the credential this one replaces.
    clearSignedOutNotice();

    // WR-06 (code review 06.3-REVIEW-fork.md): a fresh sign-in used to read the account's real id
    // only when the outbox already held a file (`hasQueuedReports()`), so a customer who signed in
    // for the first time and played straight away had `m_accountId` still empty at their own
    // teardown - and any `Retryable`/`AuthFailed` outcome for that very first session was then
    // dropped, "has no signed-in account to tag it with", which undid the outbox for exactly the
    // sessions it matters most for (a new customer's first one). `fetchMe` now always runs
    // (guarded by `epoch` the same way it already was), whether or not the outbox has anything
    // queued yet - it also fills `m_accountId` before this session's own teardown can need it, not
    // only before an earlier process's leftover report can be drained. If `fetchMe` itself fails,
    // or simply has not answered yet by the time a report needs a tag, that report is held rather
    // than dropped (`m_untaggedQualityReports`) and is tagged the moment `m_accountId` is next
    // filled, this epoch - by this same callback, or by a later `openProfile()`/restore.
    m_qualityOutbox.setDirectory(qualityOutboxDirectory());
    const quint64 epoch = m_authEpoch;
    m_controlPlane->fetchMe([this, epoch](const ControlPlaneResult& result) {
        onClientThread(this, [this, epoch, result]() {
            // T-04-92: a reply from an earlier sign-in on a shared PC must never fill this one's
            // account, id or outboxes - `m_authEpoch` moves on every sign-in and sign-out.
            if (epoch != m_authEpoch || !m_signedIn) {
                return;
            }
            AccountInfo account;
            if (result.ok && AccountInfo::parse(result.body, &account)) {
                // 04-30 T6 (Finding 2): go through the same write a launch restore uses, so
                // `accountStatus()` settles at "ready" (fields, identity, id, telemetry, the
                // tagged outboxes, the pending evidence journal) instead of staying "loading"
                // until the app is restarted.
                m_accountFailed = false;
                m_accountError.clear();
                m_accountErrorReference.clear();
                setAccount(account);
                emit accountStatusChanged();
                emit toastRequested(QStringLiteral("Signed in as %1")
                                        .arg(account.username.isEmpty() ? m_identity : account.username));
                return;
            }
            if (handleBlockedAccount(result)) {
                return;
            }
            // A failed read must still settle the store, exactly as `readAccount()` does, so Home
            // shows the sentence and unlocks Play as "error". A refused credential is the one
            // exception: it is `handleCredentialRefused()`'s path, never an account error on a
            // signed-in screen (04-30 T8, review IN-02 = IN-01).
            if (!result.ok && result.statusCode == 401) {
                handleCredentialRefused();
                return;
            }
            const SeatHubFailure failure =
                result.ok ? SeatHubFailure::generic() : result.toFailure();
            m_accountFailed = true;
            m_accountError = failure.error;
            m_accountErrorReference = failure.reference;
            settleAccountWait();
            emit accountStatusChanged();
        });
    });

    // Plan 15 (D-01, D-18 SV-C3): one of the three moments SeatHub refreshes its DSN handout -
    // right after the interactive sign-in's own `fetchMe`, epoch-guarded the same way.
    m_controlPlane->fetchTelemetry([this, epoch](const ControlPlaneResult& result) {
        onClientThread(this, [this, epoch, result]() {
            if (epoch != m_authEpoch) {
                return;
            }
            applyTelemetryResult(result);
            adoptJournal();
        });
    });

    return true;
}

void SeatHubClient::signInWithPassword(const QString& identifier, const QString& password,
                                       const QString& region)
{
    // Nothing is normalised (A-ID): the server decides whether this is an email or a phone number,
    // canonicalises a phone-shaped one with `region`, and says which account it names. This client
    // never builds E.164 or a doubled dial code. Surrounding space is not part of an identifier, so
    // it is dropped.
    const QString who = identifier.trimmed();
    setSignInRefusalCode(QString());
    if (who.isEmpty()) {
        emit passwordSignInRejected(QString::fromLatin1(kIdentifierMissing), QString(), false);
        return;
    }
    if (password.isEmpty()) {
        emit passwordSignInRejected(QString::fromLatin1(kPasswordMissing), QString(), false);
        return;
    }

    startNetworkThreads();

    // The callback captures the identifier only. The password is handed to the request and is in no
    // closure, member or log line here (T-05-27).
    m_controlPlane->login(who, password, region.trimmed().toUpper(),
                          [this, who](const ControlPlaneResult& result) {
        onClientThread(this, [this, who, result]() {
            if (!result.ok) {
                if (handleBlockedAccount(result)) {
                    return;
                }
                setSignInRefusalCode(result.body.value(QStringLiteral("code")).toString());
                // The server's own sentence, verbatim: the three refusals (`No account uses that
                // email or phone.`, `That password is wrong.`, `That account is disabled -
                // contact support.`) are distinct on purpose (ADR-0050 accepted-risk register).
                QString reference;
                const QString message = signInFailureText(result, &reference);
                // C-SIGNIN: a login that matches nobody also offers the website's sign-up page.
                const bool noAccount = result.statusCode != 0
                    && (result.kind == QLatin1String(kNoAccountKind)
                        || message == QLatin1String(kNoAccountSentence));
                emit passwordSignInRejected(message, reference, noAccount);
                return;
            }

            AuthTokenPair pair;
            if (!AuthTokenPair::parse(result.body, &pair)) {
                const SeatHubFailure failure = SeatHubFailure::local(
                    QStringLiteral("Sign-in didn't finish. Try again."));
                emit passwordSignInRejected(failure.error, failure.reference, false);
                return;
            }

            QString failureText;
            if (!adoptSignIn(pair, who, &failureText)) {
                emit passwordSignInRejected(failureText, QString(), false);
                return;
            }
            emit passwordSignInAccepted();
            setAppState(QString::fromLatin1(kStateHome));
        });
    });
}

QString SeatHubClient::websiteUrl(const QString& target) const
{
    // The profile's `Open the website` link: the origin itself, not one of the three paths (OD-11).
    if (target == QLatin1String("home")) {
        return SeatHubWeb::homeUrl().toString();
    }

    const char* path = nullptr;
    if (target == QLatin1String("signup")) {
        path = SeatHubWeb::kSignUpPath;
    }
    else if (target == QLatin1String("reset")) {
        path = SeatHubWeb::kResetPasswordPath;
    }
    else if (target == QLatin1String("topup")) {
        path = SeatHubWeb::kTopUpPath;
    }
    else if (target == QLatin1String("terms")) {
        path = SeatHubWeb::kTermsPath;
    }
    else if (target == QLatin1String("privacy")) {
        path = SeatHubWeb::kPrivacyPath;
    }
    return path ? SeatHubWeb::url(path).toString() : QString();
}

bool SeatHubClient::openWebsite(const QString& target)
{
    const QString address = websiteUrl(target);
    if (address.isEmpty()) {
        return false;
    }
    // The address only: the log line names the target, never a credential (there is none in it).
    qCInfo(seathubClient) << "opening the website" << target;
    return m_urlOpener ? m_urlOpener(QUrl(address)) : false;
}

bool SeatHubClient::openTopUp()
{
    return openWebsite(QStringLiteral("topup"));
}

QVariantMap SeatHubClient::readAgentConfigFile(const QUrl& fileUrl)
{
    const QVariantMap described = AgentConfig::describe(fileUrl);

    // The path and whether a token was found are support facts. The token is not - it is not in
    // `described` and it is not logged here either.
    qCInfo(seathubClient) << "agent config file" << described.value(QStringLiteral("path")).toString()
                          << "token found" << described.value(QStringLiteral("ok")).toBool()
                          << described.value(QStringLiteral("error")).toString();

    return described;
}

void SeatHubClient::signOut(bool byCustomer)
{
    // BL-04: revoke picture eligibility and clear the cleanup before reading the saved-End state
    // for the sign-out End. A decoder callback racing the account switch can then either see no
    // cleanup or finish first and leave m_returnEndRemoved true for the fresh write below.
    abandonReconnectOutcome();
    {
        std::lock_guard<std::mutex> lock(m_returnEndMutex);
        m_returnEnd.reset();
    }
    // WR-07: signing out during a reconnect try still makes the normal End attempt while the
    // credential is authenticated. The request is issued before the revoke below; offline it is
    // non-blocking and the durable record stays for the next start of this account.
    const bool secondStartGapEndsOnSignOut = m_secondStartPhase == SecondStartPhase::Releasing
        || m_secondStartPhase == SecondStartPhase::Waiting
        || m_secondStartPhase == SecondStartPhase::Searching;
    const bool reconnectEndsOnSignOut = m_reconnect.state() != seathub::StreamReconnect::State::Idle
        && m_lostEnd.saved;
    if ((reconnectEndsOnSignOut || secondStartGapEndsOnSignOut)
        && m_controlPlane && m_controlPlane->hasAccessToken()) {
        const QString endSessionId = m_sessionId;
        EndReport report;
        bool failed = false;
        EndOutbox::Entry entry;
        bool durable = false;
        if (reconnectEndsOnSignOut) {
            failed = m_lostEnd.failed;
            report = m_lostEnd.report;
            entry = m_lostEnd.entry;
            durable = m_lostEnd.durable && !m_returnEndRemoved.load(std::memory_order_acquire);
        } else {
            // A fresh report for the gap: the first failure's step when the first engine is still
            // closing, none once the Releasing branch cleared it.
            report = newEndReport();
            report.attemptStep = m_lastFailedStep;
            report.portTest = portTestJson(seathub::PortTestRelay::take());
            failed = !report.customerQuit && !report.attemptStep.isEmpty();
        }
        if (!durable) {
            durable = m_endOutbox.put(endSessionId, m_accountId, failed, report,
                                      EndDelivery::Legacy, &entry);
        }
        if (!m_teardownGuard.markStarted()) {
            // nothing to claim
        }
        else {
            startNetworkThreads();
            m_controlPlane->endSessionWithDelivery(
                endSessionId, failed, report, EndDelivery::Legacy,
                [this, durable, entry](const ControlPlaneResult& result) {
                    const bool delivered = result.ok && result.statusCode >= 200
                        && result.statusCode < 300;
                    onClientThread(this, [this, durable, entry, delivered]() {
                        if (delivered && durable) {
                            m_endOutbox.removeIfMatches(entry);
                        }
                    });
                });
        }
    }
    if (secondStartGapEndsOnSignOut) {
        cancelPairingBeforeJournalClose(m_pairing);
        seathub::dismissEndChoice();
        releaseEngineSession();
    }
    m_returnEndRemoved.store(false, std::memory_order_release);
    m_deferredAttachedEnd = DeferredAttachedEnd();
    m_deferredTeardownFailure = DeferredTeardownFailure();
    m_deferredTeardownGuardReset = false;
    cancelPairingBeforeJournalClose(m_pairing);
    // A running try stops with the account. The saved End stays on disk, no longer held back.
    cancelReconnect();
    m_lostEnd = LostStreamEnd();
    m_endOutbox.holdBack(QString());
    finishPlay(QStringLiteral("signed_out"), QStringLiteral("cancelled"));
    // CR-02: a report still pending when the customer signs out (mid-teardown, or between
    // `handleVideoStatsParsed()` and a teardown outcome) is written to the outbox under the
    // account that is about to be cleared below - never dropped just because nobody is waiting
    // for it any more, and never left to be posted after `m_accountId` and the access token are
    // gone.
    storeQualityReportToOutbox();

    // ADR-0074 W03/HI06: nothing of this customer's survives a sign-out in memory either. The host
    // certificate this run pinned is forgotten, so the next Play pairs normally ("a sign-out"
    // runs the normal pairing); a stream-time drain in flight for this account stops, and the clock
    // forgets its session (its unsent time is in the record, tagged with this account).
    HeldRigTrust::clear();
    m_streamTimeOutbox->cancel();
    m_streamTime->endSession();
    // V-OUTBOX: the in-memory End intent belongs to the account that is about to be cleared, so it
    // goes with it (the on-disk record stays tagged and is re-sent if that account signs in again).
    m_unconfirmedEndSessionId.clear();
    m_unconfirmedEndAccountId.clear();
    // Blocker 2 (final review): the intent identity and every record-ownership snapshot belong to
    // the account and epoch that are about to end. Left behind, a stale token made a later
    // sign-in's own saved End look like this process's live intent (an answer could "own" and
    // retire it) and a replayed capture could target the previous customer's records. The durable
    // records stay on disk, tagged; only this process's bookkeeping goes.
    m_hasSentEndEntry = false;
    m_sentEndEntry = EndOutbox::Entry();
    m_sentEndSessionId.clear();
    m_sentEndAccountId.clear();
    m_sentEndAuthEpoch = 0;
    m_sentEndToken = 0;
    m_sentEndDelivery = EndDelivery::Legacy;
    m_sentEndSiblingOwners.clear();
    m_endRecordOwners.clear();
    m_capturedEndPredecessor = CapturedEndPredecessor();
    m_endCleanupPending.clear();

    // WR-06: an untagged report (parsed before `m_accountId` was ever resolved this epoch) can
    // never be tagged now - the epoch it was held for is about to be over, and dropping it here,
    // once, is the one legitimate drop this outbox has left (see `flushUntaggedQualityReports()`'s
    // own header comment).
    m_untaggedQualityReports.clear();

    // CR-03: whatever `drainQualityOutbox()` call is in flight for this account must not still be
    // running by the time a different account signs in - see `QualityOutbox::cancel()`'s own
    // comment for what would otherwise happen to the new account's own drain.
    m_qualityOutbox.cancel();

    // WR-01: whatever Play this covered is over.
    m_controlPlane->clearTraceId();
    SeatHubTelemetry::clearTrace();
    // D-09, D-18 SV-C4: no session or account survives a sign-out into the next crash's tags.
    SeatHubTelemetry::clearSession();
    // Plan 21 (D-14, Pitfall 9): every line captured before this point ships - or lands back in
    // the spool - under THIS account before it is cleared below. Without this, a line from the
    // last instant of this session could still be sitting in the in-memory queue when
    // `clearUser()` runs, and ship moments later carrying no account id (or the next one).
    LogShipper::instance().drainBeforeSignOut();
    SeatHubTelemetry::clearUser();

    // Signing out leaves no stored pairing and no usable credential: not on disk, not in memory
    // here, and not valid on the server (ADR-0050, D-06). The channel and both timers stop before
    // the store is swept.
    m_sessionChannel->close();
    m_liveness->stop();
    m_horizon->disarm();
    // 06.4/ADR-0067: the account push channel closes with everything else, before the credential
    // it was opened with is cleared below.
    onClientThread(m_sse, [this]() { m_sse->stop(); });
    // 06.4/ADR-0067, D-07: a manual sign-out inside the notice's own wait stops the timer and
    // clears it, so no second sign-out follows once it would otherwise have elapsed.
    clearSignedOutNotice();
    m_teardown->cancel();
    // D-05/C4: `TeardownController::cancel()` emits neither `teardownCompleted` nor
    // `teardownFailed`, so a `retry()` wait abandoned by a sign-out would otherwise never clear -
    // leaving the NEXT, unrelated session's ordinary teardown to find the flag still set and fire
    // an unrequested `beginPlayRequest()` for a customer who is no longer signed in.
    setRetryBusy(false);
    // C-SAMEPLAY: a Play or a busy Resume that is waiting on its previous session's ending is
    // abandoned with the sign-in that pressed it, and the next sign-in does not meet its wait on
    // Home.
    endPlayRepeat();
    endResumeRepeat();
    ++m_endHoldToken;
    // ADR-0223: no failed step survives a sign-out.
    resetRetryStep();
    m_attemptFromChargedHold = false;
    settleAccountWait();
    if (m_homeStatus == QLatin1String(kHomePreviousEnding)) {
        setHomeStatus(QString::fromLatin1(kHomeReady));
    }

    // The server's revoke goes out first - it is the only thing that makes "signed out" true for
    // anyone who has copied the credential. The request reads the credential when it runs, which
    // may be on the network thread a moment from now, so the in-memory copy is cleared when the
    // reply arrives (whatever it is) and not before.
    const quint64 epoch = ++m_authEpoch;
    if (m_controlPlane->hasAccessToken()) {
        startNetworkThreads();
        m_controlPlane->logout([this, epoch](const ControlPlaneResult& result) {
            onClientThread(this, [this, epoch, result]() {
                if (!result.ok) {
                    // Logged for support; the customer is already signed out here. An unreachable
                    // control plane leaves the server-side credential valid until the next
                    // reachable revoke - the local sweep below did not wait for it.
                    qCInfo(seathubClient) << "server revoke did not complete; status"
                                          << result.statusCode;
                }
                // A newer sign-in owns the in-memory credential now; leave it alone.
                if (m_authEpoch == epoch) {
                    m_controlPlane->setAccessToken(QString());
                }
            });
        });
    }

    // Unconditional, and never behind the network: an offline sign-out still removes the credential
    // from this machine (T-05-07).
    m_tokenStore->clearAll();

    setAttachedSession(QString());
    m_clientUuid.clear();

    setSignedIn(false);
    m_account.clear();
    setAccountWaiting(false);
    m_accessStatus.clear();
    updateAccountUnfinished();
    if (m_contact.value(QStringLiteral("status")).toString() != QLatin1String("idle")) {
        m_contact = QVariantMap{ { QStringLiteral("status"), QStringLiteral("idle") } };
        emit contactChanged();
    }
    m_identity.clear();
    // D-17/Plan 30: the next sign-in's reports are never tagged with a previous customer's id on
    // a shared PC.
    m_accountId.clear();
    emit identityChanged();
    resetBalance();
    // 06.4/ADR-0067: the next customer's first account.state push must be compared against
    // nothing, never against a previous sign-in's notice.
    m_lastOpenTopupNoticeId.clear();
    clearFailure();
    resetConnecting();
    setInSettings(false);
    // Nothing of this customer's history, totals or identity rows is left for the next one.
    setInProfile(false);
    resetProfileData();
    setHomeStatus(QString::fromLatin1(kHomeReady));
    setEndReasonText(QString());
    setEngineEndMessage(QString());
    setAppState(QString::fromLatin1(kStateSignedOut));
    if (byCustomer) {
        emit toastRequested(QStringLiteral("Signed out"));
    }
}

// ---------------------------------------------------------------------------
// Launch: restore the stored sign-in (CUST-08, D-06)
// ---------------------------------------------------------------------------

void SeatHubClient::restoreSession()
{
    if (m_restoreStarted) {
        return;
    }
    m_restoreStarted = true;

    // A credential written by 0.1.4, or parked by an update, is in the access slot after this
    // (WINDOWS #22). Outcomes are logged by the store; the credential never is.
    m_tokenStore->recoverAtStartup();

    const QString credential = m_tokenStore->retrieveToken(TokenStore::accessTokenName());
    if (credential.isEmpty()) {
        qCInfo(seathubClient) << "no stored credential; showing sign-in";
        setAppState(QString::fromLatin1(kStateSignedOut));
        return;
    }

    // Found - and that is all that is logged about it.
    qCInfo(seathubClient) << "stored credential found; confirming it with the control plane";
    m_controlPlane->setAccessToken(credential);
    startNetworkThreads();

    const quint64 epoch = m_authEpoch;
    m_controlPlane->fetchMe([this, epoch](const ControlPlaneResult& result) {
        onClientThread(this, [this, epoch, result]() {
            if (epoch != m_authEpoch) {
                return;
            }
            applyRestoreResult(result);
        });
    });
}

void SeatHubClient::applyRestoreResult(const ControlPlaneResult& result)
{
    if (result.ok) {
        AccountInfo account;
        if (AccountInfo::parse(result.body, &account)) {
            ++m_authEpoch;
            setSignedIn(true);
            setAccount(account);
            setHomeStatus(QString::fromLatin1(kHomeReady));
            // C-ENDING: a saved End from an earlier run still outranks ready.
            updateHomeStatusForEndOutbox();
            setAppState(QString::fromLatin1(kStateHome));

            // 06.4/ADR-0067, D-01: opened the moment a restore is confirmed - the same channel
            // `adoptSignIn()` opens for an interactive sign-in.
            onClientThread(m_sse, [this]() { m_sse->start(); });

            // Plan 15 (D-01, D-18 SV-C3): one of the three moments SeatHub refreshes its DSN
            // handout - right after restore's own `fetchMe` is confirmed. Guarded against the
            // epoch THIS restore just established above (not the pre-restore value the `fetchMe`
            // call at `restoreSession()` captured) - `applyRestoreResult()` bumps `m_authEpoch`
            // itself on every branch, so guarding against the pre-bump value would race that same
            // bump and drop this read whenever `fetchMe`'s own reply happens to land first.
            const quint64 telemetryEpoch = m_authEpoch;
            m_controlPlane->fetchTelemetry([this, telemetryEpoch](const ControlPlaneResult& telemetryResult) {
                onClientThread(this, [this, telemetryEpoch, telemetryResult]() {
                    if (telemetryEpoch != m_authEpoch) {
                        return;
                    }
                    applyTelemetryResult(telemetryResult);
                    adoptJournal();
                });
            });
            return;
        }
        // A 2xx that is not an account is a contract violation, not evidence the credential is
        // bad. Treated like an unreachable control plane below: keep the customer signed in.
        qCWarning(seathubClient) << "GET /api/me answered without an account";
    }
    else if (handleBlockedAccount(result)) {
        return;
    }
    else if (result.statusCode == 401) {
        // The control plane says the credential is no longer valid (revoked, or the account is
        // gone): the one case where a stored credential is discarded at launch.
        qCInfo(seathubClient) << "the stored credential was refused; clearing it";
        ++m_authEpoch;
        m_tokenStore->clearAll();
        m_controlPlane->setAccessToken(QString());
        // D-17/Plan 30: no account is signed in past this point; a stale id from a process that
        // never signed out cleanly must not tag a later report.
        m_accountId.clear();
        // D-18 SV-C4: a crash after this point carries no account id.
        SeatHubTelemetry::clearUser();
        // WR-06: an untagged report held for this (now-refused) epoch can never be tagged now.
        m_untaggedQualityReports.clear();
        // CR-03: a `drainQualityOutbox()` call this credential started must not still be running
        // once it has been refused - see `QualityOutbox::cancel()`'s own comment.
        m_qualityOutbox.cancel();
        // ADR-0074: the same for the stream-time drain, and no held pairing trust outlives the
        // credential that earned it.
        m_streamTimeOutbox->cancel();
        HeldRigTrust::clear();
        setAppState(QString::fromLatin1(kStateSignedOut));
        return;
    }

    // Could not confirm it: no network, or the control plane had a bad moment. A lost connection
    // must never sign a customer out, so the credential stays and Home opens in its offline state
    // (copy.md, Support and errors). 04-30 T7 (Finding 1): the first successful control-plane
    // answer ends it - the wallet read, a pushed `account.state`, the paused fallback read, or
    // `Try now`'s own wallet read (which no longer waits for one of the others).
    qCInfo(seathubClient) << "could not confirm the stored credential (status" << result.statusCode
                          << "); staying signed in, offline";
    ++m_authEpoch;
    setSignedIn(true);
    setHomeStatus(QString::fromLatin1(kHomeOffline));
    // C-ENDING: a saved End outranks the offline notice.
    updateHomeStatusForEndOutbox();
    setAppState(QString::fromLatin1(kStateHome));
    // 04-29 (D8): the credential is kept, so the identity is still worth reading. The failed
    // restore's own read left `accountStatus` with no identity, and Home would hold Play in its
    // loading state for ever; one retry and the account channel settle it either way - an answer
    // unlocks Play, a second failure shows the error (never `loading`).
    onClientThread(m_sse, [this]() { m_sse->start(); });
    readAccount();
}

void SeatHubClient::setAccount(const AccountInfo& account)
{
    m_account.clear();
    m_account.insert(QStringLiteral("display_name"), account.displayName);
    m_account.insert(QStringLiteral("username"), account.username);
    m_account.insert(QStringLiteral("email"), account.email);
    m_account.insert(QStringLiteral("phone"), account.phoneE164);
    m_account.insert(QStringLiteral("email_verified"), account.emailVerified);
    applyAccessStatus(account.accessStatus);
    updateAccountUnfinished();

    // What the customer is shown as: the first of the four the account has.
    m_identity.clear();
    const QStringList candidates = { account.phoneE164, account.email, account.username,
                                     account.displayName };
    for (const QString& candidate : candidates) {
        if (!candidate.isEmpty()) {
            m_identity = candidate;
            break;
        }
    }
    emit identityChanged();

    // D-17/Plan 30: the real, stable tag a stored quality report is written and checked against -
    // `m_identity` above is the typed phone/email/username and can differ across two sign-ins of
    // the same account, which would tag two reports for one customer as "different accounts".
    m_accountId = account.id;
    SeatHubTelemetry::setUser(account.id);
    // WR-06: any report parsed before this account id was known (this session's own, or an
    // earlier one this process never got a chance to tag) is tagged and stored now.
    flushUntaggedQualityReports();
    drainQualityOutbox();
    // ADR-0074 HI06: as for an interactive sign-in (04-30 T6: `adoptSignIn()` now sets the
    // account through this same method) - records a killed run left are replayed after the
    // relaunch, to the same session and the same account only.
    m_streamTime->setAccountId(m_accountId);
    drainStreamTimeOutbox();
    // ADR-0105: a Play that began before the account was known gets its capsule now.
    if (m_playSummaryPending && !m_journalOpen.load() && !m_sessionId.isEmpty()) {
        openEvidenceJournal(m_sessionId);
    }
    // V-OUTBOX (L06): an End an earlier run could not confirm is re-sent now the account is known.
    adoptUnownedEnd();
    drainEndOutbox();
    settleAccountWait();
}

void SeatHubClient::adoptUnownedEnd()
{
    if (m_unconfirmedEndSessionId.isEmpty() || !m_unconfirmedEndAccountId.isEmpty()
        || m_unconfirmedEndAuthEpoch != m_authEpoch) {
        return;
    }
    m_unconfirmedEndAccountId = m_accountId;
    // The intent already sent for it keeps its identity, so its own late answer still counts.
    if (m_sentEndSessionId == m_unconfirmedEndSessionId && m_sentEndAccountId.isEmpty()
        && m_sentEndAuthEpoch == m_authEpoch) {
        m_sentEndAccountId = m_accountId;
    }
}

bool SeatHubClient::waitForAccountBeforeStart()
{
    if (!m_accountId.isEmpty() || !m_signedIn || !m_controlPlane->hasAccessToken()) {
        return false;
    }
    const bool unownedEnd = !m_unconfirmedEndSessionId.isEmpty()
        && m_unconfirmedEndAuthEpoch == m_authEpoch;
    if (!unownedEnd && !m_endOutbox.hasAnyRecord()) {
        return false;
    }
    m_waitingForAccount = true;
    setHomeStatus(QString::fromLatin1(kHomeEnding));
    readAccount();
    return true;
}

void SeatHubClient::settleAccountWait()
{
    if (!m_waitingForAccount) {
        return;
    }
    m_waitingForAccount = false;
    if (m_homeStatus == QLatin1String(kHomeEnding)) {
        setHomeStatus(QString::fromLatin1(kHomeReady));
        updateHomeStatusForEndOutbox();
    }
}

QString SeatHubClient::qualityOutboxDirectory() const
{
    return QDir(m_tokenStore->directory()).filePath(QStringLiteral("quality-outbox"));
}

QString SeatHubClient::streamTimeOutboxDirectory() const
{
    return QDir(m_tokenStore->directory()).filePath(QStringLiteral("stream-time-outbox"));
}

void SeatHubClient::flushStreamTime()
{
    m_streamTimeOutbox->setDirectory(streamTimeOutboxDirectory());
    makeStreamTimeCheckpoint(m_streamTime, m_streamTimeOutbox, m_controlPlane)();
}

void SeatHubClient::drainStreamTimeOutbox()
{
    if (m_accountId.isEmpty() || !m_controlPlane->hasAccessToken()) {
        return;
    }

    m_streamTimeOutbox->setDirectory(streamTimeOutboxDirectory());

    // The same discipline as `drainQualityOutbox()`: the real bearer token never leaves
    // `ControlPlaneClient`, `m_authEpoch` names which sign-in is current, and the account is
    // captured now and checked again before every send and every reply, so a sign-out (or a
    // sign-in as someone else) mid-drain stops the loop instead of sending one account's records
    // under another's token.
    const QString tokenGeneration = QString::number(m_authEpoch);
    const quint64 epoch = m_authEpoch;

    // The live session's own record belongs to the beat, not to this pass.
    m_streamTimeOutbox->drain(
        tokenGeneration, m_accountId, m_streamTime->sessionId(),
        [this, epoch](const QString& sessionId, const StreamSegmentReport& segment,
                      ControlPlaneClient::Callback callback) {
            if (epoch != m_authEpoch) {
                callback(ControlPlaneResult::aborted());
                return;
            }
            m_controlPlane->postStreamTime(
                sessionId, segment.segmentNo, segment.deliveredMs, segment.closed,
                [this, epoch, callback](const ControlPlaneResult& result) {
                    // The reply lands on the network thread; the outbox's own state is the
                    // facade thread's, so the continuation is marshalled back first.
                    onClientThread(this, [this, epoch, callback, result]() {
                        callback(epoch == m_authEpoch ? result : ControlPlaneResult::aborted());
                    });
                });
        });
}

void SeatHubClient::drainQualityOutbox()
{
    // ADR-0107: stream quality reports are a covered upload; queued files stay on disk while off.
    if (m_accountId.isEmpty() || !m_controlPlane->hasAccessToken()
        || !ReportingConsent::coveredUploadsAllowed()) {
        return;
    }

    m_qualityOutbox.setDirectory(qualityOutboxDirectory());

    // D-35: the real bearer token never leaves `ControlPlaneClient`. `m_authEpoch` already
    // uniquely names "which sign-in/restore is current" (bumped by every sign-in, restore result
    // and sign-out), so its string form is the opaque `tokenGeneration` `QualityOutbox::drain()`
    // needs to tell "the same refused token" from "a new one" - without ever holding the secret
    // itself.
    const QString tokenGeneration = QString::number(m_authEpoch);

    // CR-03: captured once, here, and checked again both before issuing each file's send and
    // again in its reply continuation - `drain()` walks its files as a chain of callbacks that can
    // span several event-loop turns, and a sign-out (or a sign-in as a different account) can land
    // in the middle of that chain. Before this fix the loop kept going under this (now stale)
    // account id and whatever bearer token `ControlPlaneClient` currently held - which, after a
    // different customer signed in, was THEIR token - and a 404 from the server then deleted that
    // file for good (T-06.3-51).
    const quint64 epoch = m_authEpoch;

    m_qualityOutbox.drain(
        tokenGeneration, m_accountId,
        [this, epoch](const QString& sessionId, const QJsonObject& report,
               ControlPlaneClient::Callback callback) {
            if (epoch != m_authEpoch) {
                // Signed out, or signed in as someone else, since this drain started: never issue
                // the send at all under a credential that is no longer this account's.
                callback(ControlPlaneResult::aborted());
                return;
            }
            m_controlPlane->postSessionQuality(
                sessionId, report, [this, epoch, callback](const ControlPlaneResult& result) {
                    // `postSessionQuality`'s callback runs on the control-plane's own (network)
                    // thread; `QualityOutbox`'s own state (`m_draining`,
                    // `m_blockedTokenGeneration`) is only ever touched from this facade's thread
                    // (`drain()` is called from here, on `setAccount()`), so the continuation
                    // `callback` runs is marshalled back before it touches any of it. The epoch is
                    // checked again here too: the account can have changed while this particular
                    // request was in flight.
                    onClientThread(this, [this, epoch, callback, result]() {
                        callback(epoch == m_authEpoch ? result : ControlPlaneResult::aborted());
                    });
                });
        });
}

// ---------------------------------------------------------------------------
// The balance (CUST-06)
// ---------------------------------------------------------------------------

void SeatHubClient::refreshBalance()
{
    if (!m_signedIn || !m_controlPlane->hasAccessToken()) {
        return;
    }

    startNetworkThreads();

    const quint64 epoch = m_authEpoch;
    m_controlPlane->fetchWallet([this, epoch](const ControlPlaneResult& result) {
        onClientThread(this, [this, epoch, result]() { applyWalletResult(epoch, result); });
    });
}

void SeatHubClient::applyWalletResult(quint64 epoch, const ControlPlaneResult& result)
{
    // Signed out, or signed in as someone else, since the read was issued: the answer is not this
    // session's to show.
    if (epoch != m_authEpoch || !m_signedIn) {
        return;
    }

    WalletInfo wallet;
    if (!result.ok || !WalletInfo::parse(result.body, &wallet)) {
        // A failed read changes nothing but the label: the last known value stays on screen, and
        // it never signs anybody out - not even on a 401, which a wallet read has no business
        // deciding (the launch-time restore is where a refused credential is handled).
        if (!m_balanceStale) {
            m_balanceStale = true;
            emit balanceChanged();
        }
        return;
    }

    setBalance(wallet.balanceMinutes);

    // The control plane is reachable, so an offline label from an unconfirmed restore (or a failed
    // Play) no longer describes the world. 04-30 T7 (Finding 1): a pushed `account.state` and the
    // paused-stream fallback read end it the same way.
    clearOfflineHomeStatus();
}

namespace {

// `2026-11-30T01:00:00+03:00` -> `01:00`. Deliberately string surgery, never QDateTime: the instant
// is already Asia/Amman wall time with its offset supplied by the server, and converting it to this
// PC's clock or zone is exactly what the design forbids. The parse step guarantees the shape, so
// only the supplied HH:mm is read here.
QString suppliedClockTime(const QString& instant)
{
    const int separator = instant.indexOf(QLatin1Char('T'));
    if (separator <= 0 || instant.size() < separator + 6) {
        return QString();
    }
    const QString time = instant.mid(separator + 1, 5);
    return time.at(2) == QLatin1Char(':') ? time : QString();
}

}  // namespace

void SeatHubClient::refreshPublicContent()
{
    if (!m_signedIn) {
        return;
    }

    startNetworkThreads();

    // The newest read wins: a slow earlier answer that lands after a later one is dropped, never
    // shown over fresher text.
    const quint64 read = ++m_publicContentRead;
    const quint64 epoch = m_authEpoch;
    setPublicContentStatus(QStringLiteral("loading"));
    m_controlPlane->fetchPublicContent([this, read, epoch](const ControlPlaneResult& result) {
        onClientThread(this, [this, read, epoch, result]() {
            applyPublicContentResult(read, epoch, result);
        });
    });
}

void SeatHubClient::applyPublicContentResult(quint64 read, quint64 epoch,
                                             const ControlPlaneResult& result)
{
    if (read != m_publicContentRead || epoch != m_authEpoch || !m_signedIn) {
        return;
    }

    PublicContent content;
    if (!result.ok || !PublicContent::parse(result.body, &content)) {
        // A failed or malformed read never leaves yesterday's text looking current, and it never
        // blocks Play: only the content surface changes, and only to empty.
        m_publicContent = PublicContent();
        setPublicContentStatus(QStringLiteral("error"));
        emit publicContentChanged();
        return;
    }

    m_publicContent = content;
    setPublicContentStatus(QStringLiteral("ready"));
    emit publicContentChanged();
}

void SeatHubClient::setPublicContentStatus(const QString& status)
{
    if (m_publicContentStatus == status) {
        return;
    }
    m_publicContentStatus = status;
    emit publicContentStatusChanged();
}

QString SeatHubClient::supportAvailabilityText() const
{
    if (m_publicContentStatus != QLatin1String("ready") || !m_publicContent.supportHours.present) {
        return QString();
    }
    const QString clock = suppliedClockTime(m_publicContent.supportHours.nextChangeAt);
    if (clock.isEmpty()) {
        return QString();
    }
    // The approved banner copy (`docs/spec/copy.md:980`): the supplied HH:mm is shown exactly as
    // the server gave it, in Asia/Amman wall time, never converted to this PC's zone.
    return m_publicContent.supportHours.isOpen
               ? QStringLiteral("Support is open until %1.").arg(clock)
               : QStringLiteral("Support is closed until %1 - leave a message.").arg(clock);
}

void SeatHubClient::setBalance(qint64 minutes)
{
    m_balanceMinutes = minutes;
    m_balanceKnown = true;
    m_balanceText = durationText(minutes);
    m_balanceStale = false;
    emit balanceChanged();
}

void SeatHubClient::applyLiveBalance(qint64 minutes)
{
    // Signed out since the read was made (a queued answer can outlive the stream that asked): not
    // this session's to show. And nothing to say when it is what is already held (a real value held,
    // not the unknown state, which reads 0 and must still take a first 0 or -1).
    if (!m_signedIn || (m_balanceKnown && m_balanceMinutes == minutes && !m_balanceStale)) {
        return;
    }
    setBalance(minutes);
}

void SeatHubClient::resetBalance()
{
    if (!m_returnHoldId.isEmpty()) {
        applyReturnHold(ReturnHoldInfo());
    }
    if (!m_balanceKnown && m_balanceText.isEmpty() && !m_balanceStale) {
        return;
    }
    m_balanceMinutes = 0;
    m_balanceKnown = false;
    m_balanceText.clear();
    m_balanceStale = false;
    emit balanceChanged();
}

void SeatHubClient::dismissError()
{
    clearFailure();
    setInSettings(false);
    setInProfile(false);
    // ADR-0223: dismissing the failure leaves no step to repeat; the next Try again is a Play.
    // A `Try again` wait still pending for the failed session is abandoned too, so its finishing
    // teardown does not start that Play unrequested.
    resetRetryStep();
    setRetryBusy(false);
    // C-ENDING: a saved End the server has not confirmed keeps Home in the ending state - dismissing
    // an error must not make Play look ready over an unconfirmed End - and so does a saved Cancel
    // for another session (08-62, I6-1).
    if (hasSavedEnd() || hasUnconfirmedEndForAccount() || hasSavedCancelOtherThanAttached()) {
        updateHomeStatusForEndOutbox();
    } else {
        setHomeStatus(QString::fromLatin1(kHomeReady));
    }
    setAppState(!m_signedIn ? QString::fromLatin1(kStateSignedOut)
                            : QString::fromLatin1(kStateHome));
}

// ---------------------------------------------------------------------------
// Engine lifecycle -> typed view state
// ---------------------------------------------------------------------------

void SeatHubClient::handleStageStarting(const QString& stage)
{
    // The engine only starts its own stages once the rig is ready and paired, so reaching any of them
    // means the second stage is under way. Its own name for the stage is internal and is not shown
    // (D-51), so nothing of it is read beyond the fact that it began - `engine_stage` is diagnostic
    // data for the server (D-11), never rendered here.
    m_liveness->setEngineStage(stage);
    advanceConnectStage(kStageStream);
}

void SeatHubClient::handleStageFailed(const QString& stage, int errorCode, const QString& failingPorts)
{
    if (engineOfCancelledAttempt()) {
        qCInfo(seathubClient) << "ignoring an engine stage failure after the Cancel tap";
        return;
    }

    // O01: the engine named a failure for this attempt, so its end is not a quit.
    m_engineFailed = true;

    // ADR-0104: the port test the engine ran for this failure (published before it emitted
    // `stageFailed`). One result belongs to one failure, so it is taken, not peeked.
    const PortTestResult portTest = seathub::PortTestRelay::take();
    const QJsonObject portTestObject = portTestJson(portTest);

    // ADR-0105: the port-test result and the engine failure, as closed tokens plus the integer
    // code, recorded for this Play and sent at once (a failure-class event).
    const bool midStream = m_appState == QLatin1String(kStateStreaming);
    const QJsonObject portTestEntry = EvidenceJournal::portTest(portTest);
    if (!portTestEntry.isEmpty()) {
        recordEvidence(portTestEntry);
    }
    recordEvidence(EvidenceJournal::engineFailure(
        midStream ? QStringLiteral("stream") : QStringLiteral("engine_connect"),
        midStream ? classForStreamError(errorCode) : classForEngineStageName(stage), errorCode));
    deliverEvidence();

    // Plan 270101-udp: the control stream stage failed before any picture. One second start is
    // allowed, and nothing about this failure (report, error, End) goes out until it is settled.
    if (inControlPlaneSession() && m_secondStartPhase == SecondStartPhase::None
        && secondStartVerdict() != SecondStartVerdict::Stop
        && stage.compare(QLatin1String("Control stream establishment"), Qt::CaseInsensitive) == 0
        && failingPorts.startsWith(QLatin1String("UDP ")) && errorCode != -1) {
        m_lastFailedStep = QStringLiteral("engine_connect");
        noteStepOutcome(m_lastFailedStep, QStringLiteral("failed"), QStringLiteral("control_start"),
                        m_playElapsed.isValid() ? m_playElapsed.elapsed() : -1, 1);
        m_secondStartFacts.stage = stage;
        m_secondStartFacts.errorCode = errorCode;
        m_secondStartFacts.failingPorts = failingPorts;
        m_secondStartFacts.portTest = portTest;
        m_secondStartSessionId = m_sessionId;
        m_secondStartPhase = SecondStartPhase::Releasing;
        return;
    }

    // CR-02: the replacement engine failed while the rental's drop is still pending. Do not route
    // this through the connecting/error screen: the saved End and the pending try belong to the
    // facade's reconnect cleanup, which runs once when this engine is released.
    if (m_reconnect.state() != seathub::StreamReconnect::State::Idle
        || m_appState == QLatin1String(kStateReconnecting)) {
        m_liveness->reportFailure(stage, errorCode, failingPorts, portTestObject);
        m_lastFailedStep = m_streamStarted ? QStringLiteral("stream")
                                           : QStringLiteral("engine_connect");
        noteStepOutcome(m_lastFailedStep, QStringLiteral("failed"), classForEngineStageName(stage),
                        m_playElapsed.isValid() ? m_playElapsed.elapsed() : -1, 1);
        abandonReconnectOutcome();
        m_tryAbandoned.store(true, std::memory_order_relaxed);
        m_reconnectAbandoned.store(true, std::memory_order_relaxed);
        m_startupBoundTimer->stop();
        if (m_session && m_session->active()) {
            m_session->interrupt();
        } else {
            finishLostStream();
        }
        return;
    }

    if (m_appState == QLatin1String(kStateStreaming)) {
        m_liveness->reportFailure(stage, errorCode, failingPorts, portTestObject);
        m_lastFailedStep = QStringLiteral("stream");
        noteStepOutcome(m_lastFailedStep, QStringLiteral("failed"),
                        classForStreamError(errorCode),
                        m_playElapsed.isValid() ? m_playElapsed.elapsed() : -1, 1);
        // Mid-stream failures keep the session's own end-reason copy; the engine's stage
        // failure is diagnostic detail from here on.
        raiseFailure(mapLaunchError(stage));
        return;
    }
    // The second engine's own pre-stream failure: today's path with its own facts and attempt 2.
    showPreStreamStageFailure(stage, errorCode, failingPorts, portTest,
                              m_secondStartPhase == SecondStartPhase::Spent ? 2 : 1);
}

void SeatHubClient::showPreStreamStageFailure(const QString& stage, int errorCode,
                                              const QString& failingPorts,
                                              const PortTestResult& portTest, int attempt)
{
    const QJsonObject portTestObject = portTestJson(portTest);
    // D-11: the server sees exactly what the customer's screen is about to say, before liveness
    // stops - the engine's own stage, its code and the ports it named.
    m_liveness->reportFailure(stage, errorCode, failingPorts, portTestObject);

    const QString stageClass = classForEngineStageName(stage);
    m_lastFailedStep = QStringLiteral("engine_connect");
    noteStepOutcome(m_lastFailedStep, QStringLiteral("failed"), stageClass,
                    m_playElapsed.isValid() ? m_playElapsed.elapsed() : -1, attempt);
    finishPlay(QStringLiteral("stage_failed"), QStringLiteral("failed"), m_lastFailedStep, stageClass);
    // Before the stream started the customer is on the connecting view: it stopped there, at the stage
    // the engine was in, and says so in the deck's words rather than sending them to the error view.
    if (connectingSession()) {
        // ADR-0091: Moonlight's own stage text, composed as upstream StreamSegue.qml composes it.
        raiseConnectFailure(engineTextFailure(engineStageMessage(stage, errorCode, failingPorts, portTest)));
        // 06.1's ADR item 4 / J-22: the server needs what the engine just told us, now - not only
        // at `handleReadyForDeletion()`'s later, report-less teardown - so it can attribute blame.
        // `report.stage` is `connecting` (D-11: this is a stage failure inside stage 2, never
        // `pairing`, which already succeeded for the engine to have started at all); `engineStage`
        // is moonlight-common-c's own stage name, exactly as `m_liveness->reportFailure()` above
        // just reported it - `hasEngineError` is set unconditionally the same way, because this
        // 3-argument overload is only ever called with a real platform code.
        if (inControlPlaneSession()) {
            setAttachedSessionEnded(true);
            EndReport report = newEndReport();
            report.stage = QStringLiteral("connecting");
            report.engineStage = stage;
            report.hasEngineError = true;
            report.engineError = errorCode;
            report.failingPorts = failingPorts;
            report.portTest = portTestObject;
            report.attemptStep = m_lastFailedStep;
            endPreStreamSessionWithReport(report);
        }
        return;
    }
    raiseFailure(mapStageFailure(stage, errorCode, failingPorts));
}

void SeatHubClient::handleConnectionStarted()
{
    // CR-01/WR-01: a stream start that arrives after the Cancel tap belongs to a cancelled attempt.
    // It must not enter streaming, start the clock or paint the HUD - and the engine must be
    // stopped, not left running behind a hidden window.
    if (engineOfCancelledAttempt()) {
        qCInfo(seathubClient) << "stopping a stream start for a cancelled attempt";
        interruptCancelledEngine();
        return;
    }
    // A try that was given up may still connect: stop it rather than return to a stream.
    if (m_streamStarted && m_teardownGuard.started()
        && m_appState != QLatin1String(kStateStreaming)) {
        m_session->interrupt();
        return;
    }
    // CR-03/CR-05/CR-07/CR-08 and second-review CR-02: a stopped, abandoned or server-ended
    // replacement start cannot become a stream, whatever the reconnect state says now (giving up
    // calls m_reconnect.finish(), so the state is already Idle). Reject it before the picture tap
    // or any state change is installed.
    if (m_appState != QLatin1String(kStateStreaming)
        && (m_startupStopRequested.load(std::memory_order_relaxed)
            || m_tryAbandoned.load(std::memory_order_relaxed)
            || m_reconnectAbandoned.load(std::memory_order_relaxed) || m_sessionEnded)) {
        if (m_session) m_session->interrupt();
        return;
    }
    // ADR-0074 HI02: a segment of delivered stream time starts here, the instant the engine says
    // its connection started - before anything else in this handler (the HUD, the stage, the
    // sampler) takes any of the time. Only for the control-plane session the clock is bound to:
    // a local attempt, or a session that is no longer the attached one, records nothing.
    if (inControlPlaneSession() && m_streamTime->sessionId() == m_sessionId) {
        m_streamTime->connectionStarted();
    }

    const bool firstConnection = m_streamStartMs < 0;
    if (firstConnection) {
        m_streamStartMs = m_playElapsed.elapsed();
        // T054: the Play's minute rows start with the stream (the overlay state is not readable
        // here without an engine edit, so `overlay_visible` stays "unknown").
        // A Play whose capsule opens late (account not yet known) must not reset the recorder of a
        // bad-ended Play still waiting for its check.
        retireEndedEvidenceSet();
        evidence()->recorder.begin(streamRecordNowMs(),
                                   serverNowFrom(m_helloServerUtc, steadyNowMs() - m_helloSteadyMs));
    }
    const auto generation = m_playGeneration.load();
    const QElapsedTimer clock = m_playElapsed;
    m_hud.compositor().setStatsTap([this, generation, clock](const VideoStats& stats) {
        if (generation != m_playGeneration.load()) return;
        if (stats.renderedFps.present && stats.renderedFps.value > 0) {
            m_runPictureShown.store(true, std::memory_order_relaxed);
            if (m_reconnectOutcome.load(std::memory_order_acquire) == 2) {
                noteReturnPictureOnAnyThread();
            }
        }
        m_sampler->feed(stats);
        evidence()->recorder.addSample(streamRecordNowMs(), stats);
        qint64 absent = -1;
        if (stats.renderedFps.present && stats.renderedFps.value > 0
            && m_firstFrameMs.compare_exchange_strong(absent, clock.elapsed())) {
            const double elapsed = static_cast<double>(m_firstFrameMs.load());
            QMetaObject::invokeMethod(m_sampler, [elapsed]() {
                SeatHubTelemetry::emitStepMetric(QStringLiteral("first_frame"), QStringLiteral("ok"),
                                                QStringLiteral("ok"), elapsed);
            }, Qt::QueuedConnection);
        }
    });

    // D-14: from here on the settings page can report what the session actually settled on,
    // rather than what was asked for.
    const bool replacementStart =
        m_reconnect.state() == seathub::StreamReconnect::State::Starting;
    m_settings->noteConnectionStarted();
    advanceConnectStage(kStageStreamingNow);
    if (!replacementStart) {
        m_stepBeforeDrop = m_lastFailedStep;
        setAppState(QString::fromLatin1(kStateStreaming));
    }

    // Plan 270101-udp: the second start's own success line (client.md:282-287), first time only -
    // a later reconnect after a drop keeps m_streamStarted true and writes nothing here.
    if (m_secondStartPhase == SecondStartPhase::Spent && !m_streamStarted) {
        noteStepOutcome(QStringLiteral("engine_connect"), QStringLiteral("ok"),
                        QStringLiteral("control_start"),
                        m_playElapsed.isValid() ? m_playElapsed.elapsed() : -1, 2);
    }

    // C1 (D-05): the stream started on this client's side. Try again must never treat this
    // session as one to end and replace (C4). Nothing offers to resume it afterwards: Play always
    // asks for a NEW session (UD-04 R14).
    m_streamStarted = true;
    // ADR-0223: a stream started is no longer a failed step, and a charged-hold return that
    // streamed has used the customer's minutes; a later Play's wording is its own.
    resetRetryStep();
    m_attemptFromChargedHold = false;

    // The HUD's own session begins here, at the stream (`HudOverlay::beginSession()`, not this
    // facade's `SeatHubClient::beginSession()`). It resets Time left's state (D-11), so a wallet
    // read that liveness made earlier in this Play - liveness has run since the facade's
    // `beginSession()` - is not kept by the HUD; the last known balance is seeded again below and
    // the next liveness read is the first that can show Time left. This fires before the engine
    // creates its SDL window (D-01), so the first publish may arrive before the renderer has
    // registered; the 1 Hz heartbeat re-publishes and the stream picks Time left up on its first
    // eligible read.
    m_hud.beginSession();

    // WR-04: the moment the stream truly begins is the right anchor for the first decoder
    // segment's own duration - not the facade's `beginSession()`, which can run well before the
    // first frame while pairing and connecting happen and would otherwise overstate it.
    if (firstConnection) m_statsAggregator.start();

    // The last balance read before the stream (D-16: the seed never shows Time left, however low
    // it is - it can be old, so it arms no reminder; the report below reads the wallet at once and
    // that read is the first thing that can).
    if (m_balanceKnown) {
        m_hud.seedCreditMinutes(m_balanceMinutes);
    }

    // D-11, Plan 13 Task 1: the sampler's 60s roll-up window starts when the stream truly begins
    // (same anchor as `m_statsAggregator.start()` above). The sampler already lives on the
    // network thread; `start()` re-invokes itself queued when called from another thread.
    m_sampler->start(m_samplerPlayId);

    // D-31/D-34/D-11: liveness itself started at the facade's `beginSession()` (session begin, not
    // the stream's first frame - RESEARCH Q1) and has reported since; from here it keeps reporting
    // every 10 s, now with `state` "streaming" (ADR-0041's meaning is unchanged, only the moment
    // `start()` itself runs has moved) and stage `streaming`, and it keeps reading the wallet on
    // the same tick (CUST-15).
    if (inControlPlaneSession() && !replacementStart) {
        m_liveness->setReportedState(QStringLiteral("streaming"));
        m_liveness->setStage(QStringLiteral("streaming"));
    }
}

void SeatHubClient::handleDisplayLaunchError(const QString& text)
{
    if (engineOfCancelledAttempt()) {
        qCInfo(seathubClient) << "ignoring an engine launch error after the Cancel tap";
        return;
    }

    // O01: the engine named a failure for this attempt, so its end is not a quit.
    m_engineFailed = true;

    // Before the stream starts the engine's text is the connect-failure sentence, verbatim (ADR-0091).
    if (connectingSession()) {
        m_lastFailedStep = QStringLiteral("engine_connect");
        noteStepOutcome(m_lastFailedStep, QStringLiteral("failed"),
                        QStringLiteral("launch_error"),
                        m_playElapsed.isValid() ? m_playElapsed.elapsed() : -1, 1);
        finishPlay(QStringLiteral("launch_failed"), QStringLiteral("failed"),
                   m_lastFailedStep, QStringLiteral("launch_error"));
        if (inControlPlaneSession()) {
            EndReport report = newEndReport();
            report.stage = QStringLiteral("connecting");
            report.attemptStep = m_lastFailedStep;
            endPreStreamSessionWithReport(report);
        }
        raiseConnectFailure(engineTextFailure(text));
        return;
    }

    // ADR-0090/ADR-0091: Moonlight ended a started stream on its own termination code. No reconnect
    // and no SeatHub text over Moonlight's message: it is held verbatim for Home, and the ordinary
    // end path (`handleReadyForDeletion()`) queues the one End and returns Home.
    const int terminationCode = m_lastTerminationCode.load(std::memory_order_relaxed);
    if (m_streamStarted) {
        setEngineEndMessage(text);
        m_lastFailedStep = QStringLiteral("stream");
        noteStepOutcome(m_lastFailedStep, QStringLiteral("failed"),
                        classForStreamError(terminationCode),
                        m_playElapsed.isValid() ? m_playElapsed.elapsed() : -1, 1);
        // A stream that showed a picture may yet be recovered, so the Play is closed only when
        // its end is certain (`finishEndedStream()`).
        if (m_runPictureShown.load(std::memory_order_relaxed)
            || m_reconnect.state() != seathub::StreamReconnect::State::Idle) {
            return;
        }
    }
    finishPlay(QStringLiteral("terminated"), QStringLiteral("failed"),
               QStringLiteral("stream"), classForStreamError(terminationCode));
}

void SeatHubClient::handleDisplayLaunchWarning(const QString& text)
{
    // The engine's other public reporting seam: a saved setting it could not honour. The text is
    // engine wording, so it never reaches a screen; the bridge matches it to the setting and
    // produces SeatHub's own sentence, leaving the saved preference untouched (D-14, D-51).
    m_settings->noteLaunchWarning(text);
}

void SeatHubClient::handleQuitStarting()
{
    // ADR-0074 HI02: the engine's quit has begun, so no stream is running. The segment normally
    // ended already, on the engine's own `Quit event received` / `Connection terminated` /
    // unexpected-disconnect line, which this signal follows; this closes one whose line was not
    // seen, unreduced, and does nothing otherwise.
    m_streamTime->closeOpenSegment();

    // Otherwise deliberately inert. `quitStarting` fires before deferred engine cleanup and
    // before SDL destroys its window, so restoring the Qt window here would put two windows on
    // screen at once (Pitfall 1). The restore happens on `readyForDeletion`.
}

void SeatHubClient::handleSessionFinished(int portTestResult)
{
    // ADR-0074 HI02: the other end of the engine's cleanup (`quitStarting` is emitted only when
    // the app is quit after the session) - same fallback, same unreduced close, no-op normally.
    m_streamTime->closeOpenSegment();

    // Read here: the lifecycle still holds its engine now, and no longer at `readyForDeletion`.
    if (EngineSession* engine = qobject_cast<EngineSession*>(m_session->upstreamSession())) {
        m_endQuestionOpenAtRunEnd = engine->endQuestionOpenAtRunEnd();
    }

    m_hud.compositor().setStatsTap(nullptr);
    m_sampler->finish();
    // D-56: the duration timer stops here, which is the interval the plan specifies.
    m_hud.endSession();
    // ADR-0190 AD-3: the attempt is over, so its command ids go with it.
    m_sessionCommandIds.clear();

    // Moonlight's own message for this stream, when held, is the only text (ADR-0091).
    // Plan 270101-udp: the first engine's port-test failure is not raised while it is closing
    // for the second start; the second start's own result decides what is shown.
    if (portTestResult != 0 && portTestResult != -1 && m_failure.isEmpty()
        && m_engineEndMessage.isEmpty()
        && m_secondStartPhase != SecondStartPhase::Releasing) {
        raiseFailure(mapPortTestFailure(portTestResult));
    }
}

void SeatHubClient::handleReadyForDeletion()
{
    // DEF-02: an engine that ended while the attempt was still on Connecting belongs to this
    // attempt only if it is the engine this client started for the attached session. The same
    // check keeps an older engine's end from acting on a newer attempt that is already connecting.
    const bool engineEndedForThisAttempt =
        !m_engineSessionId.isEmpty() && m_engineSessionId == m_sessionId;
    if (m_startupInputFilter) {
        m_startupInputFilter->uninstall();
    }
    if (m_cancelRequested || (m_cancelStopRequested && !m_endDispatchedForAttempt)) {
        // CR-01: the engine of a cancelled attempt is released, but no End, teardown or second
        // return Home may follow the customer's own Cancel. The same when a repeated Cancel met a
        // live session: this app stopped the engine, so its end is not the answer to the End
        // question that is open now.
        qCInfo(seathubClient) << "releasing a cancelled attempt's engine without an End";
        m_liveness->stop();
        m_horizon->disarm();
        m_sessionChannel->close();
        releaseEngineSession();
        if (engineEndedForThisAttempt) {
            m_engineSessionId.clear();
        }
        m_settings->noteSessionFinished();
        m_updates->sessionFinished();
        return;
    }
    const bool reconnectAbandoned =
        m_reconnectAbandoned.exchange(false, std::memory_order_relaxed);
    const bool tryAbandoned = m_tryAbandoned.exchange(false, std::memory_order_relaxed);
    const bool abandoned = reconnectAbandoned || tryAbandoned;
    if (abandoned || m_reconnect.state() != seathub::StreamReconnect::State::Idle) {
        // The try's one new engine finished without ever connecting (or after Stop/refusal/timeout
        // abandoned it). Its release is the single point where the pending drop finishes, even if
        // a late rejected connection changed the visible state away from `reconnecting`.
        if (m_reconnectReadRetry) {
            m_reconnectReadRetry->stop();
        }
        releaseEngineSession();
        if (engineEndedForThisAttempt) {
            m_engineSessionId.clear();
        }
        if (m_appState == QLatin1String(kStateReconnecting)) {
            finishLostStream();
        } else {
            // BL-02: an answered End may have cleared m_lostEnd and dispatched the chosen End
            // while the engine was still releasing. Always run the final cleanup so Home,
            // liveness/horizon and the updater lock are released once.
            seathub::dismissEndChoice();
            finishEndedStream(false);
        }
        return;
    }
    if (m_secondStartPhase == SecondStartPhase::Releasing) {
        if (secondStartVerdict() == SecondStartVerdict::Stop) {
            seathub::dismissEndChoice();
        } else if (m_endQuestionOpenAtRunEnd) {
            // As for a lost stream (ADR-0220): no automatic start over an End question that the
            // run closed unanswered. The first failure shows and the rental ends once.
            showSecondStartFailure();
        } else {
            // Keep an engine that carries an open End question: its answer arrives through that
            // engine (`handleEndChoiceAnswered()`, `endQuestionOpenAtRunEnd()`).
            if (!seathub::endChoiceOpen()) {
                releaseEngineSession();
            }
            m_engineSessionId.clear();
            m_engineFailed = false;
            m_lastFailureClass.clear();
            m_lastFailedStep.clear();
            // The run facts `startFoundStream()` resets for a new run (8430-8436).
            m_lastTerminationCode.store(kNoTerminationCode, std::memory_order_relaxed);
            m_runPictureShown.store(false, std::memory_order_relaxed);
            m_quitBeforeCode.store(false, std::memory_order_relaxed);
            m_endQuestionOpenAtRunEnd = false;
            m_firstNativeFaultCode.store(kNoTerminationCode, std::memory_order_relaxed);
            seathub::PortTestRelay::reset();
            m_secondStartPhase = SecondStartPhase::Waiting;
            startSecondStartTimer(m_secondStartWaitMs);
            return;
        }
    }
    if (engineEndedForThisAttempt && m_streamStarted && startReconnectIfLost()) {
        return;
    }
    finishEndedStream(engineEndedForThisAttempt);
}

bool SeatHubClient::startReconnectIfLost()
{
    if (!inControlPlaneSession() || m_horizonExpired) {
        return false;
    }
    if (m_graceDeadlineMonoMs.load(std::memory_order_acquire) != 0
        && remainingReconnectGraceMs() <= 0) {
        return false;
    }
    const int code = m_lastTerminationCode.load(std::memory_order_relaxed);
    seathub::LostStreamFacts facts;
    facts.pictureShown = m_runPictureShown.load(std::memory_order_relaxed);
    facts.terminationCode = code == kNoTerminationCode ? seathub::kNoEngineTerminationCode : code;
    facts.quitBeforeCode = m_quitBeforeCode.load(std::memory_order_relaxed);
    facts.endMarked = m_customerQuit || m_manualEndObserved.load(std::memory_order_relaxed)
        || m_cancelRequested || m_endChoiceHas || m_endDispatchedForAttempt
        || m_endStopRequested;
    // Any claim of this session's End also marks it ended or dispatched above, or comes from a
    // path that runs before a stream; a second claim below would find the guard taken.
    facts.endClaimed = m_teardownGuard.started();
    facts.questionOpen = m_endQuestionOpenAtRunEnd;
    facts.sessionOver = m_sessionEnded || m_pendingSignedOutNotice || !m_signedIn;
    if (!seathub::shouldReconnect(facts)) {
        return false;
    }

    // Everything below undoes only what this engine run owns. The Play, the liveness reports, the
    // time limit, the session channel and the updater's block all carry on.
    releaseEngineSession();
    m_engineSessionId.clear();

    // The End is saved now and held back: an app that dies during the try sends it on its next
    // start, and nothing sends it while the try runs.
    EndReport report = newEndReport();
    report.attemptStep = m_lastFailedStep;
    report.portTest = portTestJson(seathub::PortTestRelay::take());
    m_lostEnd = LostStreamEnd();
    m_lostEnd.saved = true;
    m_lostEnd.code = code;
    m_lostEnd.failed = !report.customerQuit && !report.attemptStep.isEmpty();
    m_lostEnd.report = report;
    m_lostEnd.durable = m_endOutbox.put(m_sessionId, m_accountId, m_lostEnd.failed, report,
                                        EndDelivery::Legacy, &m_lostEnd.entry);
    if (!m_lostEnd.durable) {
        qCWarning(seathubClient)
            << "end outbox write failed - a lost stream has no durable End:" << m_sessionId;
    }
    m_endOutbox.holdBack(m_sessionId);
    m_reconnectSession = true;
    m_returnEndRemoved.store(false, std::memory_order_release);
    {
        auto cleanup = std::make_shared<ReturnEndCleanup>();
        cleanup->durable = m_lostEnd.durable;
        cleanup->entry = m_lostEnd.entry;
        std::lock_guard<std::mutex> lock(m_returnEndMutex);
        m_returnEnd = cleanup;
    }
    m_reconnectOutcome.store(1, std::memory_order_release);
    m_tryAbandoned.store(false, std::memory_order_relaxed);
    m_reconnectAbandoned.store(false, std::memory_order_relaxed);
    m_startupStopRequested.store(false, std::memory_order_relaxed);
    m_reconnectDeadlineLocal = QDateTime::currentDateTimeUtc().addMSecs(m_reconnectWindowMs);
    m_reconnectDeadlineMonoMs.store(steadyNowMs() + m_reconnectWindowMs,
                                    std::memory_order_release);

    qCInfo(seathubClient) << "connection lost with code" << code << "- looking for the PC again";
    m_hostDeferredForQuestion = false;
    m_reconnectReadPending = false;
    if (m_reconnectReadRetry) {
        m_reconnectReadRetry->stop();
    }
    const quint64 id = m_reconnect.begin();
    qint64 windowMs = m_reconnectWindowMs;
    const qint64 grace = remainingReconnectGraceMs();
    if (grace >= 0 && grace < windowMs) windowMs = grace;
    m_reconnectWindow->start(qMax<int>(1, static_cast<int>(windowMs)));
    setAppState(QString::fromLatin1(kStateReconnecting));
    m_liveness->noteReconnecting();
    // Queued: an End answer, a sign-out or a server answer already waiting is handled first.
    QTimer::singleShot(0, this, [this, id]() { askForLostPc(id); });
    return true;
}

qint64 SeatHubClient::steadyNowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

bool SeatHubClient::abandonReconnectOutcome()
{
    for (;;) {
        int current = m_reconnectOutcome.load(std::memory_order_acquire);
        if (current == 3) return false; // Committed picture return.
        if (current == 4) return true;
        if (m_reconnectOutcome.compare_exchange_weak(current, 4, std::memory_order_acq_rel,
                                                     std::memory_order_acquire)) {
            return true;
        }
    }
}

bool SeatHubClient::commitReconnectPicture()
{
    int expected = 2;
    return m_reconnectOutcome.compare_exchange_strong(expected, 3, std::memory_order_acq_rel,
                                                      std::memory_order_acquire);
}

bool SeatHubClient::reconnectReturnCommitted() const
{
    return m_reconnectOutcome.load(std::memory_order_acquire) == 3;
}

void SeatHubClient::noteServerGrace(const QDateTime& grace)
{
    if (!grace.isValid()) {
        return;
    }
    m_serverGraceDeadline = grace;
    const QDateTime serverNow = serverNowFrom(m_helloServerUtc, steadyNowMs() - m_helloSteadyMs);
    qint64 remaining = serverNow.msecsTo(grace);
    if (remaining < 0) remaining = 0;
    const qint64 candidate = steadyNowMs() + remaining;
    const qint64 existing = m_graceDeadlineMonoMs.load(std::memory_order_relaxed);
    if (existing == 0 || candidate < existing) {
        m_graceDeadlineMonoMs.store(candidate, std::memory_order_release);
    }
}

qint64 SeatHubClient::remainingReconnectGraceMs() const
{
    const qint64 grace = m_graceDeadlineMonoMs.load(std::memory_order_acquire);
    if (grace == 0) return -1;
    return grace - steadyNowMs();
}

bool SeatHubClient::reconnectExpired() const
{
    if (m_horizonExpired) return true;
    const qint64 now = steadyNowMs();
    const qint64 deadline = m_reconnectDeadlineMonoMs.load(std::memory_order_acquire);
    if (deadline != 0 && now >= deadline) return true;
    const qint64 grace = m_graceDeadlineMonoMs.load(std::memory_order_acquire);
    if (grace != 0 && now >= grace) return true;
    return false;
}

void SeatHubClient::askForLostPc(quint64 id)
{
    if (!m_reconnect.current(id)
        || m_reconnect.state() != seathub::StreamReconnect::State::Waiting) {
        return;
    }
    if (reconnectExpired()) {
        finishLostStream();
        return;
    }
    m_reconnectReadPending = false;
    m_reconnectPcFound = false;
    const QString sessionId = m_sessionId;
    onClientThread(m_pairing, [this, sessionId, id]() {
        m_pairing->startReconnect(sessionId, id);
    });
}

bool SeatHubClient::claimEnd()
{
    if (!m_teardownGuard.markStarted()) {
        return false;
    }
    m_endOutbox.holdBack(QString());
    if (m_session && m_session->active()
        && m_reconnect.state() == seathub::StreamReconnect::State::Starting) {
        // CR-03: reserve the End without interrupting the engine; the chosen End is saved and
        // dispatched first, and the engine is stopped through the token-checked dispatch path.
        m_reconnect.finish();
        m_reconnectWindow->stop();
        m_startupBoundTimer->stop();
        if (m_reconnectReadRetry) m_reconnectReadRetry->stop();
        cancelPairingBeforeJournalClose(m_pairing);
        return true;
    }
    cancelReconnect();
    return true;
}

void SeatHubClient::cancelReconnect()
{
    if (m_reconnect.state() == seathub::StreamReconnect::State::Idle) {
        return;
    }
    m_reconnect.finish();
    m_reconnectWindow->stop();
    m_startupBoundTimer->stop();
    if (m_reconnectReadRetry) {
        m_reconnectReadRetry->stop();
    }
    if (m_startupInputFilter && (!m_session || !m_session->active())) {
        m_startupInputFilter->uninstall();
    }
    cancelPairingBeforeJournalClose(m_pairing);
    // Given up while the try's stream is still starting: stop it. Its own end releases it.
    if (m_session->active()) {
        m_session->interrupt();
    } else {
        releaseEngineSession();
    }
}

void SeatHubClient::stopReconnect()
{
    if (m_reconnectAbandoned.load(std::memory_order_relaxed)
        && m_session && m_session->active()) {
        return;
    }
    if (m_appState != QLatin1String(kStateReconnecting)) {
        return;
    }
    if (reconnectReturnCommitted()) {
        // BL-01: the picture return already won this try. Stop trying is not the 5-minute Stop,
        // and the startup timeout must not turn a won return into an active End. The queued GUI
        // handoff will finish the return and give the game back.
        return;
    }
    abandonReconnectOutcome();
    if (m_reconnect.state() == seathub::StreamReconnect::State::Starting
        && m_session && m_session->active()) {
        // CR-08: the replacement engine is still on the stack. Invalidate its success now and keep
        // the rental blocked (Home, updater, liveness) until its `readyForDeletion` releases it.
        // The Stop hook stays installed and armed to swallow any repeat/replayed Stop input until
        // that release, so Qt cannot run Stop a second time.
        m_tryAbandoned.store(true, std::memory_order_relaxed);
        m_reconnectAbandoned.store(true, std::memory_order_relaxed);
        m_startupStopRequested.store(true, std::memory_order_relaxed);
        if (m_reconnectReadRetry) {
            m_reconnectReadRetry->stop();
        }
        m_reconnect.finish();
        m_reconnectWindow->stop();
        m_startupBoundTimer->stop();
        cancelPairingBeforeJournalClose(m_pairing);
        m_session->interrupt();
        return;
    }
    finishLostStream();
}

void SeatHubClient::abandonReconnectStartup()
{
    if (reconnectReturnCommitted()) {
        // WR-01: the picture already won this try; the startup bound expiring in the millisecond
        // before the queued GUI transition must not turn that return into an active Stop.
        return;
    }
    if (m_reconnect.state() != seathub::StreamReconnect::State::Starting) {
        return;
    }
    stopReconnect();
}

void SeatHubClient::requestStopDuringStartup()
{
    if (!startupStopArmed()) {
        return;
    }
    stopReconnect();
}

bool SeatHubClient::startupStopArmed() const
{
    if (m_appState != QLatin1String(kStateReconnecting) || m_inProfile || m_inSettings
        || !m_session || !m_session->active()) {
        return false;
    }
    if (m_reconnect.state() == seathub::StreamReconnect::State::Starting) {
        return true;
    }
    // Keep swallowing Stop input while the abandoned engine is still releasing, so Qt cannot
    // replay a press after start() returns and run Stop a second time before readyForDeletion.
    return m_reconnectAbandoned.load(std::memory_order_relaxed)
        || m_tryAbandoned.load(std::memory_order_relaxed)
        || m_startupStopRequested.load(std::memory_order_relaxed);
}

bool SeatHubClient::startupInputBelongsToHostWindow(quintptr nativeHwnd) const
{
    if (!m_hostWindow || nativeHwnd == 0) {
        return false;
    }
    return static_cast<quintptr>(m_hostWindow->winId()) == nativeHwnd;
}

void SeatHubClient::noteReturnPictureOnAnyThread()
{
    if (reconnectExpired()) {
        abandonReconnectOutcome();
        return;
    }
    if (!commitReconnectPicture()) {
        return;
    }
    if (m_reconnectPictureCommitHookForTest) {
        m_reconnectPictureCommitHookForTest();
    }
    // The winning picture return is the single point that closes grace and retires the drop End.
    // BL-04: sign-out, expiry or a chosen End clears the cleanup under this mutex, so hold it
    // across the consume, clean report and saved-record retirement. Unlock before the queued GUI
    // handoff, which takes it again.
    {
        std::lock_guard<std::mutex> lock(m_returnEndMutex);
        std::shared_ptr<ReturnEndCleanup> cleanup = std::move(m_returnEnd);
        if (!cleanup) {
            return;
        }
        if (m_liveness) {
            m_liveness->noteReconnected();
        }
        if (!cleanup->durable || m_endOutbox.removeIfMatches(cleanup->entry)) {
            if (cleanup->durable) {
                m_returnEndRemoved.store(true, std::memory_order_release);
            }
            m_endOutbox.holdBack(QString());
        }
    }
    if (QThread::currentThread() == thread()) {
        applyPictureReturn();
    } else {
        QMetaObject::invokeMethod(this, &SeatHubClient::applyPictureReturn, Qt::QueuedConnection);
    }
}

void SeatHubClient::applyPictureReturn()
{
    if (!reconnectReturnCommitted()) {
        return;
    }
    if (m_appState != QLatin1String(kStateReconnecting)
        || m_reconnect.state() != seathub::StreamReconnect::State::Starting) {
        return;
    }
    m_reconnect.finish();
    m_reconnectWindow->stop();
    m_startupBoundTimer->stop();
    m_reconnectOutcome.store(0, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(m_returnEndMutex);
        m_returnEnd.reset();
    }
    m_lostEnd = LostStreamEnd();
    m_serverGraceDeadline = QDateTime();
    m_graceDeadlineMonoMs.store(0, std::memory_order_relaxed);
    m_engineFailed = false;
    m_firstNativeFaultCode.store(kNoTerminationCode, std::memory_order_relaxed);
    setEngineEndMessage(QString());
    m_lastFailedStep = m_stepBeforeDrop;
    setAppState(QString::fromLatin1(kStateStreaming));
}

void SeatHubClient::finishLostStream()
{
    if (m_reconnectAbandoned.load(std::memory_order_relaxed)
        && m_session && m_session->active()) {
        return;
    }
    if (m_appState != QLatin1String(kStateReconnecting)) {
        return;
    }
    // CR-01: a committed picture return already won. Only the server ending this rental or its
    // time limit may still close it; a stale reconnect-window timeout or failure must not abandon
    // the winning return before the queued GUI transition runs.
    if (reconnectReturnCommitted() && m_session && m_session->active()
        && !m_sessionEnded && !m_horizonExpired) {
        return;
    }
    abandonReconnectOutcome();
    if (m_reconnect.state() == seathub::StreamReconnect::State::Starting
        && m_session && m_session->active()) {
        // CR-08: the engine is still starting. Invalidate success and let its release finish once.
        // Leave the Stop hook installed so replay cannot reach Qt before that release.
        m_tryAbandoned.store(true, std::memory_order_relaxed);
        m_reconnectAbandoned.store(true, std::memory_order_relaxed);
        m_startupStopRequested.store(true, std::memory_order_relaxed);
        if (m_reconnectReadRetry) {
            m_reconnectReadRetry->stop();
        }
        m_reconnect.finish();
        m_reconnectWindow->stop();
        m_startupBoundTimer->stop();
        cancelPairingBeforeJournalClose(m_pairing);
        m_session->interrupt();
        return;
    }
    cancelReconnect();
    seathub::dismissEndChoice();
    finishEndedStream(false);
}

void SeatHubClient::finishEndedStream(bool engineEndedForThisAttempt)
{
    const bool lost = m_lostEnd.saved;
    const bool reconnecting = m_appState == QLatin1String(kStateReconnecting);
    if (m_streamStarted && (lost || m_engineFailed)) {
        finishPlay(QStringLiteral("terminated"), QStringLiteral("failed"), QStringLiteral("stream"),
                   classForStreamError(lost ? m_lostEnd.code
                                            : m_lastTerminationCode.load(std::memory_order_relaxed)));
    }
    finishPlay(m_streamStarted ? QStringLiteral("ended") : QStringLiteral("cancelled"),
               m_streamStarted ? QStringLiteral("ok") : QStringLiteral("cancelled"),
               m_streamStarted ? QStringLiteral("stream") : m_lastFailedStep,
               m_streamStarted ? QStringLiteral("graceful") : QString());
    // SDL destruction is proven by the time this arrives (D-03), so the Qt window may come
    // back and the appState may leave "streaming". SessionSegue.qml performs the actual
    // `window.visible = true`.
    if (m_appState == QLatin1String(kStateStreaming) || reconnecting
        || (m_appState == QLatin1String(kStateConnecting) && engineEndedForThisAttempt
            && !keepsShownStartFailure())) {
        setAppState(!m_signedIn ? QString::fromLatin1(kStateSignedOut)
                                : QString::fromLatin1(kStateHome));
    }

    // 06.4/ADR-0067, D-07/D-33: a signed-out notice deferred while this stream was running (a
    // revoked stream, or the fallback read's own 401) now shows on whatever screen the stream's
    // end just landed on. `startSignedOutSequence()`'s own running-stream check is false here -
    // the engine has already finished - so this runs the ordinary notice-then-sign-out sequence.
    if (m_pendingSignedOutNotice) {
        m_pendingSignedOutNotice = false;
        startSignedOutSequence();
    }

    // The stream is over, so nothing more is reported to the control plane about it (D-31).
    m_liveness->stop();
    m_horizon->disarm();
    m_sessionChannel->close();

    // D-10/STREAM-10: disable -> remove -> verify, then leave no local state. This is the point
    // in the documented sequence where the server-side teardown runs: the SDL window has been
    // destroyed, so the stream that the rig is about to revoke no longer exists on this PC.
    //
    // The guard is this facade's own per-session flag, reset in `beginSession()`, and not
    // `TeardownController::stage()`. That stage is sticky - it reaches `Done` on the first
    // teardown and is cleared only by `cancel()`, which only `signOut()` calls - so guarding on it
    // ran teardown for the first session and silently skipped every session after it: no
    // `POST /api/sessions/{id}/end`, no rig-side disable or unpair, no local clear, and no
    // `teardownCompleted()`. The flag is also atomic, which removes the unsynchronised
    // cross-thread read the security re-audit flagged on the same line (defect F-9).
    const bool lostEndOnDisk = m_lostEnd.durable
        && !m_returnEndRemoved.load(std::memory_order_acquire);
    if (inControlPlaneSession() && !m_endDispatchedForAttempt && claimEnd()) {
        if (lost && m_sessionEnded) {
            // The server has already ended this rental: delete the record saved at the drop
            // instead of sending an End for a session that is over.
            if (lostEndOnDisk) {
                m_endOutbox.removeIfMatches(m_lostEnd.entry);
            }
            m_hasSentEndEntry = false;
            setHomeStatus(QString::fromLatin1(kHomeReady));
        }
        else {
            // O01: the customer's own quit (Cancel, End session, or the in-stream shortcut) is never
            // a reported failure, whatever step the attempt last recorded - `m_lastFailedStep` also
            // holds progress markers such as `rig_wait`, which say where a session was, not that it
            // failed. A lost stream that was not recovered sends the End saved at the drop, as it
            // was saved.
            EndReport report = lost ? m_lostEnd.report : newEndReport();
            if (!lost) {
                report.attemptStep = m_lastFailedStep;
                // ADR-0104: a termination's port test (a stage failure's was taken in
                // `handleStageFailed`).
                report.portTest = portTestJson(seathub::PortTestRelay::take());
            }
            const bool failed = lost ? m_lostEnd.failed
                                     : !report.customerQuit && !report.attemptStep.isEmpty();
            // V-OUTBOX (L06): every End caller saves the End to disk before the first POST, tagged
            // to the account that pressed it. This is the ordinary in-stream quit path; the
            // pre-engine path (`endAttachedSessionBeforeStream()`) saves the same record.
            EndOutbox::Entry written = m_lostEnd.entry;
            const bool durable = (lost && lostEndOnDisk)
                                      ? true
                                      : m_endOutbox.put(m_sessionId, m_accountId, failed, report,
                                                        EndDelivery::Legacy, &written);
            captureSentEndIntent(m_sessionId, EndDelivery::Legacy, durable ? &written : nullptr);
            if (!durable) {
                // V-OUTBOX: the disk record failed, so this End is remembered for this run instead.
                // Play stays blocked and Home keeps the ending state until an answer confirms it;
                // it is never presented as crash-durable.
                rememberUnconfirmedEnd(m_sessionId, failed, report);
                qCWarning(seathubClient)
                    << "end outbox write failed - this End has no durable record:" << m_sessionId;
            }
            setHomeStatus(QString::fromLatin1(kHomeEnding));
            m_teardown->teardown(m_sessionId, m_clientUuid, failed, report, EndDelivery::Legacy,
                                 m_sentEndToken);
        }
    }

    // The engine session is finished with - the signal that arrived here was its own. Released
    // now rather than after the teardown completes: teardown talks to the control plane and needs
    // nothing from the engine object, and holding it until then would keep an engine `Session`
    // alive across the whole teardown for no reason.
    //
    // This release is permitted because the lifecycle clears its own state *above* the emission
    // that runs this handler: `releaseEngineSession()` refuses while the lifecycle reports itself
    // active, and this is a direct connection. Before that ordering was fixed the refusal was
    // unconditional and the finished engine object survived until the next launch's
    // `handleHostResolved()` (verifier finding W1; `session_lifecycle.cpp` has the whole story).
    releaseEngineSession();
    if (engineEndedForThisAttempt) {
        m_engineSessionId.clear();
    }

    // D-37 / D-14: the launch's negotiated results and its in-memory overrides are over. The
    // saved preferences were never touched, so the settings page goes back to showing them.
    m_settings->noteSessionFinished();

    // D-41: a release that arrived during the session is offered now, not during it.
    m_updates->sessionFinished();
    m_lostEnd = LostStreamEnd();
    m_reconnectOutcome.store(0, std::memory_order_release);
    m_reconnectAbandoned.store(false, std::memory_order_relaxed);
    m_tryAbandoned.store(false, std::memory_order_relaxed);
    m_startupStopRequested.store(false, std::memory_order_relaxed);
    m_serverGraceDeadline = QDateTime();
    m_graceDeadlineMonoMs.store(0, std::memory_order_relaxed);
    m_reconnectDeadlineMonoMs.store(0, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(m_returnEndMutex);
        m_returnEnd.reset();
    }
    m_returnEndRemoved.store(false, std::memory_order_release);

    // BL-02: replay a completion or failure that arrived while the replacement engine was still
    // inside its blocking start. The engine has been released now, so the stored result can take
    // the normal path exactly once.
    if (m_deferredTeardownGuardReset) {
        m_deferredTeardownGuardReset = false;
        m_teardownGuard.reset();
        setRetryBusy(false);
    }
    if (m_deferredAttachedEnd.set) {
        DeferredAttachedEnd deferred = m_deferredAttachedEnd;
        m_deferredAttachedEnd = DeferredAttachedEnd();
        if (deferred.sessionId == m_sessionId && deferred.token != 0
            && deferred.token == m_sentEndToken) {
            finishAttachedEnd(deferred.finalSession, deferred.sessionId, deferred.token);
        }
    }
    if (m_deferredTeardownFailure.set) {
        DeferredTeardownFailure deferred = m_deferredTeardownFailure;
        m_deferredTeardownFailure = DeferredTeardownFailure();
        if (deferred.sessionId == m_sessionId && deferred.token != 0
            && deferred.token == m_sentEndToken) {
            handleTeardownFailed(deferred.failure, deferred.sessionId, deferred.token);
        }
    }
}

void SeatHubClient::openSettings()
{
    // R6: Profile and Settings are views inside Home and only one shows at a time. Choosing Settings
    // replaces an open Profile instead of stacking under it, so Back from Settings returns to Home.
    // Settings is set first so the view switches once, straight to Settings.
    setInSettings(true);
    if (m_inProfile) {
        setInProfile(false);
        resetProfileData();
    }
}

void SeatHubClient::closeSettings()
{
    setInSettings(false);
    if (m_appState == QLatin1String(kStateReconnecting)
        && m_reconnect.state() == seathub::StreamReconnect::State::Waiting
        && m_reconnectPcFound) {
        startFoundStream();
    }
}

// ---------------------------------------------------------------------------
// The profile (CUST-08, CUST-14)
// ---------------------------------------------------------------------------

QString SeatHubClient::accountStatus() const
{
    // Whether there is anything to draw: an account we have read is "ready" whatever a later read
    // does, so a refresh that fails never blanks the customer's own details.
    if (!m_account.isEmpty()) {
        return QStringLiteral("ready");
    }
    return m_accountFailed ? QStringLiteral("error") : QStringLiteral("loading");
}

CustomerListModel* SeatHubClient::listNamed(const QString& list) const
{
    if (list == QLatin1String("sessions")) {
        return m_sessionHistory;
    }
    if (list == QLatin1String("credit")) {
        return m_creditHistory;
    }
    if (list == QLatin1String("topups")) {
        return m_topupHistory;
    }
    return nullptr;
}

void SeatHubClient::openProfile()
{
    // R6A: the menu is on Home, on the connecting view and on the error view, and Profile opens at
    // once over any of them (`main.qml` routes it above the current view; `Back` returns to it).
    // It does not open from the sign-in or restore views, or while a stream runs.
    if (!m_signedIn
            || (m_appState != QLatin1String(kStateHome)
                && m_appState != QLatin1String(kStateConnecting)
                && m_appState != QLatin1String(kStateReconnecting)
                && m_appState != QLatin1String(kStateError))) {
        return;
    }

    // Each visit starts clean: nothing from an earlier one is shown as current, and a reply still on
    // its way from that visit is dropped.
    resetProfileData();
    setInProfile(true);
    // R6: choosing Profile replaces an open Settings (Profile is set first so the view switches once,
    // straight to Profile), so Back from Profile returns to Home.
    setInSettings(false);

    // The balance in the header and the `Credit left` tile are two reads of the same number; asking
    // for the header's again keeps them from disagreeing for the length of a visit.
    refreshBalance();
    readTotals();
    readAccount();
}

void SeatHubClient::closeProfile()
{
    setInProfile(false);
    resetProfileData();
    if (m_appState == QLatin1String(kStateReconnecting)
        && m_reconnect.state() == seathub::StreamReconnect::State::Waiting
        && m_reconnectPcFound) {
        startFoundStream();
    }
}

void SeatHubClient::loadFirstPage(const QString& list)
{
    CustomerListModel* model = listNamed(list);
    if (model == nullptr || !m_signedIn || !m_controlPlane->hasAccessToken()) {
        return;
    }
    startNetworkThreads();
    model->loadFirstPage();
}

void SeatHubClient::loadNextPage(const QString& list)
{
    CustomerListModel* model = listNamed(list);
    if (model == nullptr || !m_signedIn || !m_controlPlane->hasAccessToken()) {
        return;
    }
    startNetworkThreads();
    model->loadNextPage();
}

void SeatHubClient::reloadList(const QString& list)
{
    CustomerListModel* model = listNamed(list);
    if (model == nullptr || !m_signedIn || !m_controlPlane->hasAccessToken()) {
        return;
    }
    startNetworkThreads();
    model->reload();
}

void SeatHubClient::reloadTotals()
{
    readTotals();
}

void SeatHubClient::reloadAccount()
{
    readAccount();
}

void SeatHubClient::resetProfileData()
{
    m_sessionHistory->reset();
    m_creditHistory->reset();
    m_topupHistory->reset();

    // Replies asked for before this point belong to a visit that is over.
    ++m_totalsRead;
    ++m_accountRead;

    m_totalsStatus = QStringLiteral("idle");
    m_hoursPlayedText.clear();
    m_creditLeftText.clear();
    m_totalsError.clear();
    m_totalsErrorReference.clear();
    emit totalsChanged();

    m_accountFailed = false;
    m_accountError.clear();
    m_accountErrorReference.clear();
    emit accountStatusChanged();

    // A Play or Resume waiting for the account lost its read with that visit: ask again, or Home
    // stays busy for good.
    if (m_waitingForAccount) {
        readAccount();
    }
}

void SeatHubClient::readTotals()
{
    if (!m_signedIn || !m_controlPlane->hasAccessToken()) {
        return;
    }
    startNetworkThreads();

    const quint64 epoch = m_authEpoch;
    const quint64 read = ++m_totalsRead;

    m_totalsStatus = QStringLiteral("loading");
    m_totalsError.clear();
    m_totalsErrorReference.clear();
    emit totalsChanged();

    m_controlPlane->fetchUsage([this, epoch, read](const ControlPlaneResult& result) {
        onClientThread(this, [this, epoch, read, result]() {
            // Signed out or in as someone else since, or asked again since: not this read's to show.
            if (epoch != m_authEpoch || read != m_totalsRead || !m_signedIn) {
                return;
            }

            UsageInfo usage;
            if (result.ok && UsageInfo::parse(result.body, &usage)) {
                // Both are the server's numbers, printed as they came.
                m_hoursPlayedText = durationText(usage.minutesPlayed);
                m_creditLeftText = durationText(usage.balanceMinutes);
                m_totalsStatus = QStringLiteral("ready");
                m_totalsError.clear();
                m_totalsErrorReference.clear();
                emit totalsChanged();
                return;
            }

            if (!result.ok && result.statusCode == 401) {
                handleCredentialRefused();
                return;
            }

            // A 2xx that is not the totals is a contract violation: the deck's generic sentence and
            // no reference, never a zero that says "you have played nothing".
            const SeatHubFailure failure = result.ok ? SeatHubFailure::generic() : result.toFailure();
            m_hoursPlayedText.clear();
            m_creditLeftText.clear();
            m_totalsStatus = QStringLiteral("error");
            m_totalsError = failure.error;
            m_totalsErrorReference = failure.reference;
            emit totalsChanged();
        });
    });
}

void SeatHubClient::readAccount()
{
    if (!m_signedIn || !m_controlPlane->hasAccessToken()) {
        return;
    }
    startNetworkThreads();

    const quint64 epoch = m_authEpoch;
    const quint64 read = ++m_accountRead;

    if (m_accountFailed) {
        m_accountFailed = false;
        m_accountError.clear();
        m_accountErrorReference.clear();
        emit accountStatusChanged();
    }

    m_controlPlane->fetchMe([this, epoch, read](const ControlPlaneResult& result) {
        onClientThread(this, [this, epoch, read, result]() {
            if (epoch != m_authEpoch || read != m_accountRead || !m_signedIn) {
                return;
            }

            AccountInfo account;
            if (result.ok && AccountInfo::parse(result.body, &account)) {
                m_accountFailed = false;
                m_accountError.clear();
                m_accountErrorReference.clear();
                setAccount(account);
                // 04-30 T8 (review CR-05 = subq BL-02): a re-read that succeeds is the first
                // successful control-plane answer, so it ends the offline notice exactly as the
                // wallet read and a pushed frame do (screens.md 23).
                clearOfflineHomeStatus();
                emit accountStatusChanged();
                return;
            }

            if (handleBlockedAccount(result)) {
                return;
            }
            if (!result.ok && result.statusCode == 401) {
                handleCredentialRefused();
                return;
            }

            // Whatever was read before stays (the status is derived from it); only an identity that
            // was never read shows the error.
            const SeatHubFailure failure = result.ok ? SeatHubFailure::generic() : result.toFailure();
            m_accountFailed = true;
            m_accountError = failure.error;
            m_accountErrorReference = failure.reference;
            settleAccountWait();
            emit accountStatusChanged();
        });
    });
}

void SeatHubClient::handleCredentialRefused()
{
    // The same end as a sign-out: the local credential is swept whatever the network says, the
    // server-side revoke is asked for (it will simply refuse a credential it already refused), and
    // the customer lands on sign-in.
    // While the notice shows, or its reason is being read, its button signs out.
    if (m_signedOutNotice || (m_reasonReadOpen && m_reasonReadEpoch == m_authEpoch)) {
        return;
    }
    qCInfo(seathubClient) << "a profile read was refused (401); signing out";
    signOut(false);
}

// ---------------------------------------------------------------------------
// The control plane's session channel
// ---------------------------------------------------------------------------

void SeatHubClient::handleSessionState(const SessionInfo& session)
{
    // An answer about another session (one that arrives late, after a new Play) or one that arrives
    // with no session attached is not this session's to speak for.
    if (m_sessionId.isEmpty() || (!session.id.isEmpty() && session.id != m_sessionId)) {
        return;
    }
    m_reconnectReadPending = false;
    if (m_reconnectReadRetry) {
        m_reconnectReadRetry->stop();
    }
    QDateTime sessionGrace = QDateTime::fromString(session.graceDeadlineAt, Qt::ISODateWithMs);
    if (!sessionGrace.isValid()) {
        sessionGrace = QDateTime::fromString(session.graceDeadlineAt, Qt::ISODate);
    }
    if (sessionGrace.isValid() && !session.isTerminal()) {
        noteServerGrace(sessionGrace);
    }
    // CR-04: only shorten the search here. A terminal/ENDING answer below must be handled first so
    // an expired grace on an already-ended rental discards the saved End instead of posting one.

    // D-09/D-13: `beginSession()` does not know the rig yet - this is the first (and only) place a
    // `SessionInfo` names one, so this is where the crash tags/attributes actually gain `host_id`.
    if (!session.hostId.isEmpty()) {
        SeatHubTelemetry::setSession(m_sessionId, session.hostId);
    }

    // CUST-21/ADR-0171: the place is the latest answer's own. The server sends it only while the
    // session is a present hostless wait and nulls it otherwise, so an answer without one clears
    // the line here - the client keeps no copy and no ordering across answers.
    //
    // CUST-21/T4: a non-empty `started_at` is the assignment fact - the single-OS attach keeps the
    // session PREPARING and stamps it (`lifecycle.py:815-829`) - so the wait is over even though
    // this answer still says PREPARING. Latch the bit before the place is applied: this answer's
    // own place is null, and a positive read issued before the attach is refused by
    // `setQueuePlace()`. A missing place alone never latches: a hostless wait keeps no
    // `started_at` while its presence deadline lapses, and its rank may return next refresh.
    if (!session.startedAt.isEmpty()) {
        m_waitEnded = true;
    }
    setQueuePlace(session.queuePlace);

    // 3.59.0/ADR-0203 AD-8: the Play's own route decides which controls Connecting may show, and the
    // seat the server says is kept is what the screen reads as held. Both are the latest answer's
    // own - the client keeps no copy across answers, exactly as the place line above.
    setStartPath(session.startPath);
    // 3.68.0/ADR-0212 item 2 (B2-08): the server's per-Play Cancel-minimum fact is read on EVERY
    // session read, outside the start-path change guard, so an unchanged path still updates it.
    setCancelMinimumAppliesState(session.hasCancelMinimumApplies, session.cancelMinimumApplies);
    // ADR-0211 item 4a: a read that moves the session back before READY (the READY-timeout retry,
    // or the initial allocation) means the attempt has no completed pairing for this assignment.
    if (session.state == QLatin1String("REQUESTED") || session.state == QLatin1String("ALLOCATED")
        || session.state == QLatin1String("PREPARING")) {
        setRenterPaired(false);
    }
    if (session.hasSeatHold) {
        setSeatHoldState(true, false, session.seatHoldMinutes, session.seatHoldNoLimit, QString(),
                         QString(), QString(), session.seatHoldBillingFrom);
    }
    else if (!m_seatHold.value(QStringLiteral("held")).toBool()) {
        setSeatHoldState(false, m_seatHold.value(QStringLiteral("busy")).toBool(), 0, false,
                         m_seatHold.value(QStringLiteral("error")).toString(),
                         m_seatHold.value(QStringLiteral("errorArabic")).toString(),
                         m_seatHold.value(QStringLiteral("reference")).toString());
    }

    // The connecting stages are the session's own state, as the control plane reports it. Not while
    // the second start is in its gap: a poll read there must not move the stage.
    if (m_appState == QLatin1String(kStateConnecting)
        && m_secondStartPhase != SecondStartPhase::Releasing
        && m_secondStartPhase != SecondStartPhase::Waiting
        && m_secondStartPhase != SecondStartPhase::Searching) {
        advanceConnectStage(connectStageForState(session.state));
    }

    // D-33: `authorized_through` is the control plane's horizon, and it moves forward when the
    // lease is renewed. Arming from here is the extension path; nothing in this client invents a
    // deadline of its own.
    armHorizon(session.authorizedThrough);

    if (session.state == QLatin1String("REQUESTED") || session.state == QLatin1String("ALLOCATED")
        || session.state == QLatin1String("PREPARING")) {
        m_lastFailedStep = QStringLiteral("rig_wait");
    }

    // CR-03: an ENDING notification vetoes a reconnect try throughout, including during the
    // replacement engine's start. The rental is already ending on the server; keep none of the
    // saved End and let the engine release finish the one pending drop.
    if (m_appState == QLatin1String(kStateReconnecting)
        && session.state == QLatin1String("ENDING")) {
        setAttachedSessionEnded(true);
        m_rentalOverByServer = true;
        finishPlay(QStringLiteral("server_ended"), QStringLiteral("ok"), QStringLiteral("stream"));
        finishLostStream();
        return;
    }

    // Plan 270101-udp: an ENDING read during the gap shows the first failure and ends once. The
    // terminal branch below stays as it is.
    if (session.state == QLatin1String("ENDING") && inSecondStartGap()) {
        showSecondStartFailure();
        return;
    }

    if (session.isTerminal()) {
        // 08-62 (W-3): a terminal answer ends the attempt; a pairing result kept for it is dropped.
        clearKeptPairing();
        // H13: the ACTIVE latch belongs to a live attempt; a terminal answer clears it.
        m_activeTermsLatched = false;
        m_endReaskScheduled = false;
        ++m_endReaskToken;
        const bool wasAlreadyEnded = m_sessionEnded;
        // D-18 (08-04): a window that was still waiting and is ended by the customer's own newer Play
        // (`REPLACED_BY_PLAY`) or converted into a return hold (`SEAT_HELD`) goes Home quietly - no
        // failure view and no ended-session sentence. The newest window wins; this one just steps
        // aside. Set in the connecting branch below and read once, after it.
        bool quietEnd = false;
        // CR-01: a terminal frame that arrives while the customer's Cancel is in flight is still
        // that cancelled attempt. It may set the ended guard, but it posts no End of its own and
        // never raises a failure over the Cancel the customer just pressed.
        const bool cancelTapped = m_cancelRequested;
        // The server considers this session over - the wallet ran out, the owner's reservation
        // arrived, or an operator ended it. It is marked ended at once, so a late step for it (a
        // handshake result, say) is dropped even while its teardown is still running. Stop
        // locally; teardown follows from `handleReadyForDeletion()`.
        if (session.id.isEmpty() || session.id == m_sessionId) {
            setAttachedSessionEnded(true);
            m_rentalOverByServer = true;
            // 04-29 (D1): this frame ended the attempt while the customer's Cancel was in flight,
            // so it is that cancelled attempt ending. A later Play must not re-end it.
            if (cancelTapped) {
                m_attemptEndedByCancel = true;
            }
        }
        m_liveness->stop();
        if (m_appState == QLatin1String(kStateReconnecting)
            || m_reconnect.state() != seathub::StreamReconnect::State::Idle) {
            // CR-03: a terminal answer wins over the replacement engine's active state too.
            finishPlay(QStringLiteral("server_ended"), QStringLiteral("ok"),
                       QStringLiteral("stream"));
            finishLostStream();
        }
        else if (m_session->active() || m_appState == QLatin1String(kStateStreaming)) {
            if (cancelTapped) {
                // 04-29 (WR-F6-01): the cancelled attempt's own terminal frame, with its engine
                // running. Stop that engine once and take the same neutral Home route as the
                // confirmed Cancel, never the `server_ended` failure over the customer's press.
                interruptCancelledEngine();
                m_sessionChannel->close();
                resetConnecting();
                setAppState(!m_signedIn ? QString::fromLatin1(kStateSignedOut)
                                        : QString::fromLatin1(kStateHome));
            }
            else {
                finishPlay(QStringLiteral("server_ended"), QStringLiteral("ok"),
                           QStringLiteral("stream"));
                // The engine is running: it stops it, and its own end path carries the customer home.
                m_session->interrupt();
            }
        }
        else if (connectingSession()) {
            // No engine has started, so there is nothing to interrupt and the customer would sit on a
            // stepper that looks alive for a session that is over. Connecting stops here, at the stage
            // it had reached, in the server's own words for why.
            cancelPairingBeforeJournalClose(m_pairing);
            // ADR-0096: a `CUSTOMER_ENDED` start that the engine never named a failure for is an
            // outside cancel, a neutral outcome rather than a failed start (E16).
            const bool outsideCancel = session.endReason == QLatin1String("CUSTOMER_ENDED")
                && !m_engineFailed;
            // D-18 / ADR-0203: this window was waiting when the customer's own newer Play replaced
            // its session, or when the seat hold it chose converted the session at READY. Both are
            // the customer's own doing and both end with the account carrying what they now have
            // (the new session, or the return hold), so this window steps aside without a failure.
            quietEnd = session.endReason == QLatin1String("REPLACED_BY_PLAY")
                || session.endReason == QLatin1String("SEAT_HELD");
            if (!wasAlreadyEnded && !cancelTapped && inControlPlaneSession()) {
                m_lastFailedStep = QStringLiteral("rig_wait");
                const QString outcome = (outsideCancel || cancelTapped) ? QStringLiteral("cancelled")
                    : quietEnd                                       ? QStringLiteral("ok")
                                                                     : QStringLiteral("failed");
                const QString failureClass = (outsideCancel || quietEnd) ? QString()
                                                                         : QStringLiteral(
                                                                               "server_ended");
                noteStepOutcome(m_lastFailedStep, outcome, failureClass,
                                m_playElapsed.elapsed(), 0, session.endReason);
                finishPlay(QStringLiteral("server_ended_pre"), outcome,
                           m_lastFailedStep, failureClass);
                // A replaced or seat-held session was ended by the server with its own reason; a
                // `{"failed": true}` End from here would relabel the customer's own action a failed
                // start, so this window posts none (the neutral Cancel path still does).
                if (!quietEnd) {
                    EndReport report;
                    report.stage = QStringLiteral("connecting");
                    report.attemptStep = m_lastFailedStep;
                    endPreStreamSessionWithReport(report);
                }
            }
            if (outsideCancel || cancelTapped || quietEnd) {
                // Neutral, like the customer's own Cancel: no failure view, straight Home. A replaced
                // or seat-held session carries no ended-session line either (copy.md § Session end
                // reasons, `SEAT_HELD`), including one set by an earlier non-terminal frame.
                if (quietEnd) {
                    setEndReasonText(QString(), QString());
                }
                m_sessionChannel->close();
                resetConnecting();
                setAppState(!m_signedIn ? QString::fromLatin1(kStateSignedOut)
                                        : QString::fromLatin1(kStateHome));
            }
            else {
                if (session.returnOverLimit) {
                    noteReturnOverLimit(session.endReference);
                }
                raiseConnectFailure(SeatHubFailure::generic(), session.endReason,
                                    session.minutesBilled);
            }
        }
    }

    if (m_appState == QLatin1String(kStateReconnecting) && reconnectExpired()) {
        finishLostStream();
        return;
    }
    if (m_appState == QLatin1String(kStateReconnecting)
        && m_reconnect.state() == seathub::StreamReconnect::State::Waiting) {
        // Keep the earlier of the search deadline and the server's grace cutoff. A good read
        // must never replace the 120-second search window with the server's longer grace.
        qint64 remaining =
            m_reconnectDeadlineMonoMs.load(std::memory_order_acquire) - steadyNowMs();
        const qint64 grace = remainingReconnectGraceMs();
        if (grace >= 0) {
            remaining = qMin(remaining, grace);
        }
        m_reconnectWindow->start(static_cast<int>(
            qBound<qint64>(qint64(1), remaining, qint64(m_reconnectWindowMs))));
    }
    // A fresh authoritative read blocked startFoundStream while a push was being checked; once
    // it arrives and the rental is still ACTIVE, the start may proceed.
    if (m_appState == QLatin1String(kStateReconnecting)
        && m_reconnect.state() == seathub::StreamReconnect::State::Waiting && m_reconnectPcFound
        && !m_reconnectReadPending && !session.isTerminal()
        && session.state == QLatin1String("ACTIVE")) {
        startFoundStream();
    }

    if (!session.endReason.isEmpty()) {
        // D-18 / copy.md § Session end reasons (08-04): a session the customer's own newer Play
        // replaced, or one a seat hold converted at READY, is CANCELLED with nothing charged, so
        // there is nothing for the long sentence to state; SEAT_HELD has no sentence of its own at
        // all. Decided from the reason and the charge, so every frame in the sequence agrees.
        const bool quietReason =
            (session.endReason == QLatin1String("REPLACED_BY_PLAY")
             || session.endReason == QLatin1String("SEAT_HELD"))
            && session.minutesBilled == 0;
        if (quietReason) {
            setEndReasonText(QString(), QString());
        } else {
            const QString line = endSentence(session.endReason, session.minutesBilled);
            const bool overLimit = session.returnOverLimit || m_returnOverLimit;
            setEndReasonText(overLimit ? overLimitWording(line) : line, session.endReason);
            if (overLimit && !m_endReasonTextArabic.isEmpty()) {
                m_endReasonTextArabic.clear();
                emit outcomeExtrasChanged();
            }
        }
    }
}

void SeatHubClient::noteStepOutcome(const QString& step, const QString& outcome,
                                   const QString& failureClass, qint64 elapsedMs, int attempt,
                                   const QString& endReason)
{
    const QString closedStep = coerceStep(step);
    if (closedStep == QLatin1String("other")
        || (outcome != QLatin1String("ok") && outcome != QLatin1String("failed")
            && outcome != QLatin1String("cancelled"))
        || !isClosedFailureClass(closedStep, failureClass)) {
        return;
    }

    QVariantMap timing;
    timing.insert(QStringLiteral("step"), closedStep);
    const qint64 nowMs = m_playElapsed.isValid() ? m_playElapsed.elapsed() : 0;
    timing.insert(QStringLiteral("start_ms"),
                  elapsedMs >= 0 ? qMax<qint64>(0, nowMs - elapsedMs) : nowMs);
    if (elapsedMs >= 0) {
        timing.insert(QStringLiteral("elapsed_ms"), elapsedMs);
    }
    m_stepTimings.insert(closedStep, timing);
    if (outcome == QLatin1String("failed")) m_lastFailureClass = failureClass;

    const QString closedClass = failureClass;
    SeatHubTelemetry::emitStepMetric(closedStep, outcome, closedClass,
                                     elapsedMs >= 0 ? static_cast<double>(elapsedMs) : 0.0);

    const bool emitLine = outcome == QLatin1String("failed")
        || outcome == QLatin1String("cancelled")
        || (outcome == QLatin1String("ok") && attempt == 2 && !closedClass.isEmpty());
    if (!emitLine) {
        return;
    }

    QJsonObject attributes;
    attributes.insert(QStringLiteral("step"), closedStep);
    attributes.insert(QStringLiteral("outcome"), outcome);
    if (!closedClass.isEmpty()) {
        attributes.insert(QStringLiteral("failure_class"), closedClass);
    }
    if (elapsedMs >= 0) {
        attributes.insert(QStringLiteral("elapsed_ms"), static_cast<double>(elapsedMs));
    }
    if (attempt > 0) {
        attributes.insert(QStringLiteral("attempt"), attempt);
    }
    if (isClosedEndReason(endReason)) {
        attributes.insert(QStringLiteral("end_reason"), endReason);
    }
    SeatHubTelemetry::emitDiagnostic(QStringLiteral("play.step"),
                                     outcome == QLatin1String("failed") ? LogLevel::Warning
                                                                         : LogLevel::Info,
                                     attributes);
}

void SeatHubClient::finishPlay(const QString& exitPath, const QString& outcome,
                              const QString& lastStep, const QString& failureClass)
{
    if (!m_playSummaryPending) return;
    m_playSummaryPending = false;
    // The renderer only feeds/captures the first-frame timestamp. Final aggregation, shipping
    // and the bounded SDK flush never run on that hot thread.
    m_hud.compositor().setStatsTap(nullptr);
    QJsonObject attributes = m_playConfiguration;
    attributes.insert("exit_path", exitPath);
    attributes.insert("outcome", outcome);
    QString reached = lastStep.isEmpty()
        ? (m_lastFailedStep.isEmpty() && m_streamStartMs >= 0 ? QStringLiteral("stream") : m_lastFailedStep)
        : lastStep;
    QString classified = failureClass.isEmpty() ? m_lastFailureClass : failureClass;
    const qint64 firstFrame = m_firstFrameMs.load();
    if (m_streamStartMs >= 0 && firstFrame < 0) {
        reached = QStringLiteral("first_frame");
        classified = QStringLiteral("no_first_frame");
    }
    if (coerceStep(reached) != QLatin1String("other")) attributes.insert("last_step", reached);
    if (!classified.isEmpty() && isClosedFailureClass(reached, classified)) {
        attributes.insert("failure_class", classified);
    }
    for (auto it = m_stepTimings.cbegin(); it != m_stepTimings.cend(); ++it) {
        if (it.value().contains(QStringLiteral("elapsed_ms"))) {
            attributes.insert(QStringLiteral("t_%1_ms").arg(it.key()),
                              QJsonValue::fromVariant(it.value().value(QStringLiteral("elapsed_ms"))));
        }
    }
    if (firstFrame >= 0) attributes.insert("t_first_frame_ms", static_cast<double>(firstFrame));
    auto finishSampler = [this, &attributes]() {
        m_sampler->finish();
        // ADR-0105: a stall still pending (the Play ended after empty windows only) lands in THIS
        // Play's capsule, before it closes below. Runs on the sampler's own thread, where the
        // pending stall lives.
        flushPendingStall();
        if (m_streamStartMs < 0) return;
        attributes.insert("rollups", m_sampler->rollups());
        attributes.insert("bad_episodes", m_sampler->badEpisodes());
        attributes.insert("bad_seconds", m_sampler->badSeconds());
        attributes.insert("sampling_gap_s", m_sampler->samplingGapS());
    };
    if (m_sampler->thread() == QThread::currentThread()) finishSampler();
    else QMetaObject::invokeMethod(m_sampler, finishSampler, Qt::BlockingQueuedConnection);
    // ADR-0105: the Play is over, so its capsule closes (after the sampler's step above, which
    // may add the last stall) and is sent without waiting for anything. A quitting app leaves
    // it on disk for the next launch.
    // T054 / ADR-0117: the last (partial) minute row, then - only on a bad end - the 30-second tail
    // stamped at this first local bad-end signal, and the one drop check. They go into the same
    // capsule, so it stays open until the check answers (at most 5 s); a quitting app closes it now.
    const qint64 endedMono = streamRecordNowMs();
    evidence()->recorder.finish(endedMono);
    const bool badEnd = m_streamStartMs >= 0 && (outcome == QLatin1String("failed") || m_engineFailed);
    bool dropCheckPending = false;
    if (badEnd) {
        const QString endClass = failureClass.isEmpty() ? m_lastFailureClass : failureClass;
        if (evidence()->recorder.writeTail(endedMono, StreamRecord::endReasonForClass(endClass, m_engineFailed))
            && exitPath != QLatin1String("app_quit")) {
            startDropCheck();
            dropCheckPending = true;
        }
    }
    // ADR-0105: the Play is over, so its capsule closes (after the sampler's step above, which
    // may add the last stall) and is sent without waiting for anything. A quitting app leaves
    // it on disk for the next launch.
    if (!dropCheckPending) {
        closeEvidenceJournal();
        if (exitPath != QLatin1String("app_quit")) {
            deliverEvidence();
        }
    }
    if (m_streamStartMs >= 0) {
        attributes.insert("stream_s", (m_playElapsed.elapsed() - m_streamStartMs) / 1000.0);
        if (m_statsAggregator.hasSegments()) {
            const auto quality = m_statsAggregator.aggregate();
            struct Field { const char* name; OptionalMetric VideoStats::* member; };
            const Field fields[] = {
                {"fps_avg", &VideoStats::renderedFps}, {"net_drop_avg", &VideoStats::networkDroppedFramePct},
                {"jitter_drop_avg", &VideoStats::jitterDroppedFramePct}, {"rtt_avg", &VideoStats::rttMs},
                {"decode_avg", &VideoStats::decodeTimeMs}, {"queue_avg", &VideoStats::queueTimeMs},
                {"render_avg", &VideoStats::renderTimeMs}, {"host_avg", &VideoStats::hostProcessingAvgMs}
            };
            for (const auto& field : fields) {
                const auto value = quality.*field.member;
                if (value.present) attributes.insert(QString::fromLatin1(field.name), value.value);
            }
        }
    }
    // ADR-0096: passive evidence for this Play, scalar and read once here. A failed start is not
    // given a presentation; a manual End and a native code are recorded only when observed.
    const EndEvidence evidence = currentEndEvidence();
    if (outcome != QLatin1String("failed") || evidence.streamStarted) {
        attributes.insert("end_presentation", deriveEndPresentation(evidence));
    }
    if (m_manualEndObserved.load(std::memory_order_relaxed)) attributes.insert("manual_end_observed", true);
    if (evidence.nativeFault) attributes.insert("native_fault_code", evidence.nativeFaultCode);
    SeatHubTelemetry::emitDiagnostic(QStringLiteral("play.summary"),
                                     outcome == QLatin1String("failed") ? LogLevel::Warning : LogLevel::Info,
                                     attributes);
    LogShipper::instance().drainBeforeSignOut();
    SeatHubTelemetry::flush(2000);
}

void SeatHubClient::handleAccountState(const AccountStateInfo& account)
{
    // 06.4/ADR-0067, D-01: the same properties, the same signal, a successful refreshBalance()
    // answer sets - Home and Profile, which had no refresh of their own (RESEARCH-FORK.md), go
    // live the moment a push frame carries a new figure. Not this account's push (signed out, or
    // signed in as someone else, since the channel this frame arrived on was opened) is not shown.
    if (m_signedIn) {
        setBalance(account.balanceMinutes);
        applyReturnHold(account.returnHold);
        applyAccessStatus(account.accessStatus);
        // H12 / ADR-0203 AM-4: the account's own live session is how a reopened RentaPC finds a
        // seat the customer already kept while waiting. It is read passively and starts nothing.
        noteLiveSession(account.liveSessionId);
        // 04-30 T7 (Finding 1): a frame on a reconnected channel is a successful answer, so it
        // ends the offline notice instead of leaving Home saying it cannot reach RentaPC.
        clearOfflineHomeStatus();
        // 04-30 T7 (Finding 1b): after a start whose `/api/me` failed, this frame is the first
        // proof the control plane is reachable again, so re-read the account once and let its own
        // result settle `accountStatus` and Home's hold card. `readAccount()` clears
        // `m_accountFailed` before posting, so a second frame during that read starts no second one.
        if (m_account.isEmpty() && m_accountFailed) {
            readAccount();
        }
    }

    // The profile's Top-ups tab and its two totals only reload when the open notice actually
    // changed and the profile is the view showing it - an unrelated account.state push (a balance
    // change with no notice) must not thrash a list nobody asked to reload.
    if (account.openTopupNoticeId != m_lastOpenTopupNoticeId) {
        if (m_inProfile) {
            reloadList(QStringLiteral("topups"));
            reloadTotals();
        }
        m_lastOpenTopupNoticeId = account.openTopupNoticeId;
    }
}

void SeatHubClient::handleSseSessionState(const SessionInfo& session)
{
    // 3.68.0/ADR-0212 item 2 + 08-39 doorbell: a session frame for the recovered waiting seat
    // re-reads that session, so a queue wake accepted while the popup is closed shows the fee next
    // time. A passive view has no pairing poll of its own.
    if (!m_heldWaitSessionId.isEmpty() && m_sessionId.isEmpty() && m_controlPlane && m_signedIn
        && !session.id.isEmpty() && session.id == m_heldWaitSessionId) {
        const QString liveSessionId = m_heldWaitSessionId;
        const quint64 read = ++m_heldWaitRead;
        const quint64 epoch = m_authEpoch;
        m_controlPlane->fetchSession(
            liveSessionId, [this, read, epoch, liveSessionId](const ControlPlaneResult& result) {
                onClientThread(this, [this, read, epoch, liveSessionId, result]() {
                    if (read != m_heldWaitRead || epoch != m_authEpoch || !m_signedIn
                        || m_liveSessionSeen != liveSessionId) {
                        return;
                    }
                    applyHeldWaitRead(liveSessionId, result);
                });
            });
    }
    // Only the session currently being connected: a state for a different (stale, or already
    // superseded by a fresh Play) session must not wake a poll that no longer concerns it. Mirrors
    // `handleSessionState()`'s own guard.
    if (m_sessionId.isEmpty() || (!session.id.isEmpty() && session.id != m_sessionId)) {
        return;
    }
    if (m_appState == QLatin1String(kStateReconnecting)
        || m_reconnect.state() != seathub::StreamReconnect::State::Idle) {
        // CR-03: a pushed terminal/ENDING state is a veto in its own right. Any other push is
        // only a wake: require the fresh authoritative read it triggers before letting the
        // replacement start proceed.
        if (session.isTerminal() || session.state == QLatin1String("ENDING")) {
            m_reconnectReadPending = false;
            handleSessionState(session);
            return;
        }
        m_reconnectReadPending = true;
        if (m_reconnectPcFound) {
            QTimer::singleShot(0, this, [this]() { startFoundStream(); });
            if (m_reconnectReadRetry && m_pairing) {
                m_reconnectReadRetry->start(qMax(1, m_pairing->pollIntervalMs()));
            }
        }
    }
    onClientThread(m_pairing, [this]() { m_pairing->pollNow(); });
}

void SeatHubClient::pruneActedIds(qint64 nowMs)
{
    // ADR-0190 AD-3 (finding 4): an acted id is remembered only for its own command life, so the
    // map is bounded by time. A count cap is wrong: the server re-emits every live row on each
    // wake, so 32 ids can arrive inside one command's life and a clear would forget it.
    for (auto it = m_sessionCommandIds.begin(); it != m_sessionCommandIds.end();) {
        if (nowMs - it.value() > COMMAND_ID_TTL_MS) {
            it = m_sessionCommandIds.erase(it);
        }
        else {
            ++it;
        }
    }
}

void SeatHubClient::handleSseSessionCommand(const SessionCommandInfo& command)
{
    // ADR-0190 AD-2/AD-3: one customer control, arriving on this account's live session topic.
    // Handled on the facade's own thread, where `m_sessionId` and the attached engine live.
    onClientThread(this, [this, command]() {
        // The frame names the session it was issued for, beside `command` (finding 5). A command
        // for another rental must not act on this one even while an attempt is running: the topic
        // is the account's, and a superseded attempt can still be delivering.
        if (m_sessionId.isEmpty() || command.sessionId != m_sessionId) {
            return;
        }
        // ADR-0190 AD-3: acted on once, for as long as the command's own life (11 s). The server
        // may re-send the stored row on every session wake while it has not expired.
        const qint64 nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::steady_clock::now().time_since_epoch()).count();
        pruneActedIds(nowMs);
        if (m_sessionCommandIds.contains(command.id)) {
            return;
        }
        EngineSession* engine = m_session
                ? qobject_cast<EngineSession*>(m_session->upstreamSession())
                : nullptr;
        if (engine == nullptr) {
            return;
        }
        // Recorded only when there is an engine to act through, so a command that arrived before
        // the handoff is not counted as handled if it can still be acted on later.
        m_sessionCommandIds.insert(command.id, nowMs);

        if (command.kind == QStringLiteral("end_question")) {
            // ADR-0190 AD-1: the same question the Q opens, over the running stream. It ends
            // nothing on its own and sends no key; the queued hop is the one the quit-key hook
            // uses (ADR-0169/ADR-0176), so it runs at the engine's own event points.
            seathub::queueEndChoice(engine);
            return;
        }
        const char letter = seathub::specialComboLetterForCommand(command.kind);
        if (letter == '\0') {
            // Not one of the five frozen kinds: ignored, never guessed at (ADR-0190 AD-2).
            return;
        }
        // ADR-0190 AD-1 / ADR-0044: act as the customer's own Ctrl+Alt+Shift+<letter> shortcut. The
        // adapter only pushes the synthetic key, so the engine's own matcher does the acting and
        // `app/streaming/` stays unmodified.
        engine->sendSpecialCombo(letter);
    });
}

void SeatHubClient::handleSsePaused(bool paused)
{
    // The fallback read keeps its own trigger (L5) and runs without showing the indicator (R7).
    if (paused) {
        m_accountFallbackTimer->start(m_accountFallbackMs);
    }
    else {
        m_accountFallbackTimer->stop();
    }
    // V-COUNTDOWN: the fallback read's own countdown just started or stopped.
    recomputeRetrySeconds();
}

void SeatHubClient::handleSseLiveUpdatesLost(bool lost)
{
    if (m_liveUpdatesPaused == lost) {
        return;
    }
    m_liveUpdatesPaused = lost;
    emit liveUpdatesPausedChanged();
}

void SeatHubClient::fetchAccountStateFallback()
{
    if (!m_signedIn || !m_controlPlane->hasAccessToken()) {
        return;
    }

    const quint64 epoch = m_authEpoch;
    const quint64 frameSeq = m_sse ? m_sse->accountFrameSequence() : 0;
    m_controlPlane->fetchAccountState(true, [this, epoch, frameSeq](const ControlPlaneResult& result) {
        onClientThread(this, [this, epoch, frameSeq, result]() {
            // Signed out, or signed in as someone else, since this read was issued: not this
            // read's to show.
            if (epoch != m_authEpoch || !m_signedIn) {
                return;
            }
            // ADR-0187 AD-3/B5: a frame arrived while this read was in flight, so the read is older
            // than what Home already shows. Dropping it is what stops an ended hold coming back.
            if (m_sse && m_sse->accountFrameSequence() != frameSeq) {
                return;
            }

            if (!result.ok && result.statusCode == 401) {
                // L9 (`timing.md`): SeatHub's fallback-read 401 starts the same signed-out
                // sequence a revoked stream does - never an immediate sign-out.
                startSignedOutSequence();
                return;
            }

            // `GET /api/account-state` answers the same `AccountStateEvent` shape the pushed
            // frame's `data` carries (`topic`/`at`/`account`) - the account object itself is
            // nested exactly like `SseClient::dispatchFrame()` reads it, never the response body
            // directly.
            AccountStateInfo account;
            if (result.ok
                && AccountStateInfo::parse(result.body.value(QStringLiteral("account")).toObject(),
                                           &account)) {
                setBalance(account.balanceMinutes);
                applyReturnHold(account.returnHold);
                // While the stream is down this read is how an activation arrives.
                applyAccessStatus(account.accessStatus);
                // H12: the fallback read answers the same account fact the pushed frame carries, so
                // a wait that survives with push down is still found and shown.
                noteLiveSession(account.liveSessionId);
                // 04-30 T7 (Finding 1): a parsed fallback read is a successful answer, so it ends
                // the offline notice as a pushed frame does.
                clearOfflineHomeStatus();
                // 04-30 T8 (review WR-03 = CR-03): and, after a start whose `/api/me` failed, it is
                // also the first proof the control plane is back - re-read the account once
                // (`readAccount()` clears `m_accountFailed` before posting, so later ticks of this
                // fallback start no second read).
                if (m_account.isEmpty() && m_accountFailed) {
                    readAccount();
                }
            }
        });
    });
}

void SeatHubClient::startSignedOutSequence()
{
    if (deferSignOutToThePicturesEnd() || m_signedOutNotice
            || (m_reasonReadOpen && m_reasonReadEpoch == m_authEpoch)) {
        return;
    }
    m_reasonReadOpen = true;
    m_reasonReadEpoch = m_authEpoch;
    startNetworkThreads();

    const quint64 epoch = m_authEpoch;
    m_controlPlane->fetchMe([this, epoch](const ControlPlaneResult& result) {
        onClientThread(this, [this, epoch, result]() {
            // Signed out or in again since it was asked: nothing is left to say.
            if (epoch != m_authEpoch) {
                return;
            }
            m_reasonReadOpen = false;
            if (deferSignOutToThePicturesEnd() || handleBlockedAccount(result)) {
                return;
            }
            m_signedOutNotice = true;
            emit signedOutNoticeChanged();
        });
    });
}

bool SeatHubClient::deferSignOutToThePicturesEnd()
{
    // Phase 3 D-33: a control-plane channel never ends a paid, running stream - the server ends it
    // through the liveness grace. While the engine's stream is running, only remember it; the same
    // sequence runs once where the stream's end is handled (`handleReadyForDeletion()`), so the
    // notice shows on whatever screen the stream's end lands on.
    // CR-05: a pending reconnect (including one whose replacement engine is starting and makes
    // the lifecycle `active()`) takes priority over the established-stream exception. Revocation
    // cancels the try now and the deferred notice runs once the engine is released.
    if (m_appState == QLatin1String(kStateReconnecting) || m_reconnectAbandoned.load()
        || m_reconnect.state() != seathub::StreamReconnect::State::Idle) {
        m_pendingSignedOutNotice = true;
        finishLostStream();
        return true;
    }

    // Plan 270101-udp: the server signed the app out during the second start's gap.
    if (m_secondStartPhase == SecondStartPhase::Waiting
        || m_secondStartPhase == SecondStartPhase::Searching) {
        m_pendingSignedOutNotice = true;
        cancelPairingBeforeJournalClose(m_pairing);
        seathub::dismissEndChoice();
        finishEndedStream(true);
        return true;
    }
    if (m_session->active() || m_appState == QLatin1String(kStateStreaming)) {
        m_pendingSignedOutNotice = true;
        return true;
    }
    return false;
}

void SeatHubClient::acknowledgeSignedOutNotice()
{
    if (m_signedOutNotice) {
        signOut(false);
    }
}

void SeatHubClient::clearSignedOutNotice()
{
    m_reasonReadOpen = false;
    m_pendingSignedOutNotice = false;
    if (m_signedOutNotice) {
        m_signedOutNotice = false;
        emit signedOutNoticeChanged();
    }
}

void SeatHubClient::setAccountFallbackMs(int milliseconds)
{
    m_accountFallbackMs = qMax(1, milliseconds);
}

void SeatHubClient::setEndQuestionAnswerMs(int milliseconds)
{
    m_endQuestionAnswerMs = milliseconds;
}

void SeatHubClient::setWalkAwayWindowMs(int milliseconds)
{
    m_walkAwayWindowMs = milliseconds;
}

void SeatHubClient::setSecondStartWaitsMs(int waitMs, int boundMs)
{
    m_secondStartWaitMs = qMax(1, waitMs);
    m_secondStartBoundMs = qMax(1, boundMs);
}

bool SeatHubClient::inSecondStartGap() const
{
    return m_secondStartPhase == SecondStartPhase::Releasing
        || m_secondStartPhase == SecondStartPhase::Waiting
        || m_secondStartPhase == SecondStartPhase::Searching;
}

bool SeatHubClient::inSecondStartSearch() const
{
    return m_secondStartPhase != SecondStartPhase::None
        && m_reconnect.state() == seathub::StreamReconnect::State::Idle;
}

SeatHubClient::SecondStartVerdict SeatHubClient::secondStartVerdict() const
{
    if (m_appState != QLatin1String(kStateConnecting)) {
        return SecondStartVerdict::Stop;
    }
    if (!m_secondStartSessionId.isEmpty() && m_sessionId != m_secondStartSessionId) {
        return SecondStartVerdict::Stop;
    }
    // `m_customerQuit` without a sent End: the rental is being ended without an answer, so no second
    // start; an answered End keeps its own rule below.
    if (m_connectFailed || m_streamStarted || m_cancelRequested || m_endStopRequested
        || (m_customerQuit && !m_endDispatchedForAttempt)
        || m_sessionEnded || m_horizonExpired || m_pendingSignedOutNotice || m_signedOutNotice) {
        return SecondStartVerdict::Stop;
    }
    if (m_reconnect.state() != seathub::StreamReconnect::State::Idle) {
        return SecondStartVerdict::Stop;
    }
    if (seathub::endChoiceOpen() || m_endReaskScheduled
        || (m_endDispatchedForAttempt && !m_endStopRequested)) {
        return SecondStartVerdict::Hold;
    }
    return SecondStartVerdict::Go;
}

void SeatHubClient::startSecondStartTimer(int milliseconds)
{
    m_secondStartTimer->start(qMax(1, milliseconds));
}

void SeatHubClient::stopSecondStartTimer()
{
    if (m_secondStartTimer) {
        m_secondStartTimer->stop();
    }
}

void SeatHubClient::resetSecondStart()
{
    m_secondStartPhase = SecondStartPhase::None;
    m_secondStartFacts = SecondStartFacts();
    m_secondStartSessionId.clear();
    m_gapQuestionNumber = 0;
    m_gapQuestionClock.invalidate();
    if (m_secondStartTimer) {
        m_secondStartTimer->stop();
    }
}

void SeatHubClient::onSecondStartTimer()
{
    if (m_secondStartPhase != SecondStartPhase::Waiting
        && m_secondStartPhase != SecondStartPhase::Searching) {
        return;
    }
    const SecondStartVerdict verdict = secondStartVerdict();
    if (verdict == SecondStartVerdict::Stop) {
        return;
    }
    if (verdict == SecondStartVerdict::Hold) {
        if (m_secondStartPhase == SecondStartPhase::Searching) {
            cancelPairingBeforeJournalClose(m_pairing);
        }
        m_secondStartPhase = SecondStartPhase::Waiting;
        // 06-07: the first question, open between two starts, has its time counted here: no
        // picture runs. A question asked again is timed by `askEndAgain()`.
        const int question = seathub::endChoiceNumber();
        if (question == 0 || question == m_endReaskNumber || m_endChoiceHas) {
            m_gapQuestionNumber = 0;
            m_gapQuestionClock.invalidate();
        } else if (question != m_gapQuestionNumber) {
            m_gapQuestionNumber = question;
            m_gapQuestionClock.start();
        } else if (m_gapQuestionClock.hasExpired(m_endQuestionAnswerMs)) {
            // Nobody chose anything: only a PC that costs money is given back.
            endWithoutAnswer(KeptPcAfterEnd::EndIfPaid);
            return;
        }
        startSecondStartTimer(kReconnectQuestionRecheckMs);
        return;
    }
    m_gapQuestionNumber = 0;
    m_gapQuestionClock.invalidate();
    if (m_secondStartPhase == SecondStartPhase::Waiting) {
        // The engine kept while the End question was open is no longer needed.
        releaseEngineSession();
        m_secondStartPhase = SecondStartPhase::Searching;
        startSecondStartTimer(m_secondStartBoundMs);
        const QString sessionId = m_secondStartSessionId;
        onClientThread(m_pairing, [this, sessionId]() { m_pairing->startReconnect(sessionId, 0); });
        return;
    }
    // Searching: the bound has passed without an answer.
    showSecondStartFailure();
}

void SeatHubClient::showSecondStartFailure(bool cancelSearch)
{
    const bool firstEngineStillClosing = m_secondStartPhase == SecondStartPhase::Releasing;
    // A running search stops before the failure shows, so nothing keeps asking the PC.
    if (cancelSearch && m_secondStartPhase == SecondStartPhase::Searching) {
        cancelPairingBeforeJournalClose(m_pairing);
    }
    m_secondStartPhase = SecondStartPhase::Spent;
    stopSecondStartTimer();
    // Again, because the Releasing branch cleared it for the new run.
    m_engineFailed = true;
    const SecondStartFacts facts = m_secondStartFacts;
    showPreStreamStageFailure(facts.stage, facts.errorCode, facts.failingPorts, facts.portTest, 1);
    if (!firstEngineStillClosing) {
        // finishEndedStream() releases the engine and clears m_engineSessionId; the shown failure
        // stays on Connecting (part 1's keepsShownStartFailure()) until a press.
        finishEndedStream(true);
    }
}

void SeatHubClient::handleSseRevoked()
{
    startSignedOutSequence();
}

void SeatHubClient::handleSessionBilling(const QString& sessionId, int minutesBilled,
                                         int balanceMinutes, int minuteIndex)
{
    // Wallet facts are the server's (`docs/spec/client.md` §Wallet authority). They are stored
    // for display and nothing else: no local arithmetic, no anticipation of the next charge.
    m_billing.insert(QStringLiteral("session_id"), sessionId);
    m_billing.insert(QStringLiteral("minutes_billed"), minutesBilled);
    m_billing.insert(QStringLiteral("balance_minutes"), balanceMinutes);
    m_billing.insert(QStringLiteral("minute_index"), minuteIndex);
    emit billingChanged();
}

void SeatHubClient::handleSessionWarning(const QString& sessionId, const QString& warning,
                                         const QString& deadlineAt)
{
    Q_UNUSED(sessionId);
    m_sessionWarning = warning;
    m_billing.insert(QStringLiteral("warning_deadline_at"), deadlineAt);
    emit sessionWarningChanged();

    m_liveness->setStage(QStringLiteral("streaming"));
}

// ---------------------------------------------------------------------------
// D-33: the horizon is the only locally enforced end
// ---------------------------------------------------------------------------

void SeatHubClient::handleHorizonReached()
{
    if (!inControlPlaneSession()) {
        return;
    }
    const bool streamLost = m_appState == QLatin1String(kStateReconnecting);
    if (m_appState != QLatin1String(kStateStreaming)
            && m_appState != QLatin1String(kStateConnecting) && !streamLost) {
        return;
    }

    // CR-04: latch the expiry for this rental before interrupting the engine. An engine end that
    // follows in the gap before `readyForDeletion` must not reopen a reconnect search, and a try
    // whose replacement start was in flight is abandoned here rather than becoming play.
    m_horizonExpired = true;
    {
        std::lock_guard<std::mutex> lock(m_returnEndMutex);
        m_returnEnd.reset();
    }
    // The authorization this session was given has run out and the control plane has not
    // extended it. Stop locally rather than keep streaming on credit the server never approved.
    finishPlay(QStringLiteral("horizon"), QStringLiteral("ok"),
               m_streamStarted ? QStringLiteral("stream") : m_lastFailedStep);
    m_liveness->stop();
    m_sessionChannel->close();
    // Plan 270101-udp: the time limit during the gap ends the rental once and goes Home.
    if (m_secondStartPhase == SecondStartPhase::Waiting
        || m_secondStartPhase == SecondStartPhase::Searching) {
        cancelPairingBeforeJournalClose(m_pairing);
        seathub::dismissEndChoice();
        finishEndedStream(true);
        return;
    }
    if (streamLost) {
        finishLostStream();
        return;
    }
    m_session->interrupt();
}

void SeatHubClient::onLivenessWarning()
{
    // D-33, and the reason `LivenessTimer::livenessWarning` is wired here rather than to
    // `raiseFailure()`: the media path does not go through the control plane, so a report that
    // cannot be delivered says nothing about whether the customer's stream is working. The
    // session continues and the timer keeps retrying. Ending it here would turn a control-plane
    // outage into a customer-visible one.
    qCWarning(seathubClient) << "liveness grace window elapsed; session continues (D-33)";
}

void SeatHubClient::handleLivenessAnswer(const SessionInfo& session)
{
    if (session.id.isEmpty() || session.id != m_sessionId) {
        return;
    }
    // A Cancel the server met with a live session can leave this window on Connecting with no engine
    // to report the end, so the end is taken from here too. An unanswered Cancel keeps its own answer.
    const bool endedWhileConnecting = m_appState == QLatin1String(kStateConnecting)
        && m_activeTermsLatched && !m_cancelRequested && session.isTerminal();
    if (m_appState != QLatin1String(kStateStreaming)
        && m_appState != QLatin1String(kStateReconnecting) && !endedWhileConnecting) {
        return;
    }
    // An answer already on its way when the rental ended must not stop the engine a second time.
    if (m_sessionEnded || m_horizonExpired) {
        return;
    }

    if (session.isTerminal()) {
        handleSessionState(session);
        return;
    }
    if (session.state == QLatin1String("ACTIVE")) {
        armHorizon(session.authorizedThrough);
    }
}

void SeatHubClient::armHorizon(const QString& authorizedThrough)
{
    // An unreadable time would disarm the local stop, so only a valid one replaces it (D-33).
    const QDateTime until = QDateTime::fromString(authorizedThrough, Qt::ISODate);
    if (!until.isValid()) {
        return;
    }
    const qint64 leftMs =
        serverNowFrom(m_helloServerUtc, steadyNowMs() - m_helloSteadyMs).msecsTo(until);
    m_horizon->arm(QDateTime::currentDateTimeUtc().addMSecs(leftMs).toString(Qt::ISODateWithMs));
}

// ---------------------------------------------------------------------------
// Pairing and teardown results
// ---------------------------------------------------------------------------

void SeatHubClient::handleReconnectPairingCompleted(quint64 tag, const QString& clientUuid)
{
    if (tag == 0 || !m_reconnect.current(tag)
        || m_reconnect.state() == seathub::StreamReconnect::State::Idle
        || m_reconnectAbandoned.load(std::memory_order_relaxed)
        || m_tryAbandoned.load(std::memory_order_relaxed)) {
        return;
    }
    m_reconnectPcFound = true;
    m_pairingOutcomeFromReconnect = true;
    handlePairingCompleted(clientUuid);
    m_pairingOutcomeFromReconnect = false;
}

void SeatHubClient::handleReconnectPairingFailed(quint64 tag, const SeatHubFailure& failure)
{
    if (tag == 0 || !m_reconnect.current(tag)
        || m_reconnect.state() == seathub::StreamReconnect::State::Idle
        || m_reconnectAbandoned.load(std::memory_order_relaxed)
        || m_tryAbandoned.load(std::memory_order_relaxed)) {
        return;
    }
    m_pairingOutcomeFromReconnect = true;
    handlePairingFailed(failure);
    m_pairingOutcomeFromReconnect = false;
}

void SeatHubClient::handlePairingCompleted(const QString& clientUuid)
{
    if ((m_reconnectSession || m_reconnect.state() != seathub::StreamReconnect::State::Idle)
        && !m_pairingOutcomeFromReconnect) {
        // Reconnect outcomes arrive tagged so a result of a stopped try cannot act here.
        return;
    }
    // F2/IN-02: a pairing result belongs to the attempt that asked for it even when that attempt
    // has since been cancelled. Consume its classification and record the UUID before the guard:
    // the Sunshine entry was already created, teardown needs the id, and the next Play must not
    // inherit this attempt's step. The note and everything that starts a stream stay below it.
    const PairingHandshakeResult classification = m_pairingClassification;
    m_pairingClassification = PairingHandshakeResult();
    m_clientUuid = clientUuid;

    // ADR-0189 AD-4 / DEF-01: a confirmed Cancel has ended this attempt. A pairing answer that
    // arrives afterwards belongs to it: start no engine and raise no failure.
    if (m_sessionEnded) {
        qCInfo(seathubClient) << "ignoring a pairing result for a cancelled or ended attempt";
        return;
    }
    // 08-62 (W-3): while the strict Cancel is unanswered the result is kept for this attempt. The
    // 409 that loses the Cancel applies it after opening the End question; every other outcome
    // drops it. Nothing starts now.
    if (m_cancelRequested) {
        m_keptPairing.has = true;
        m_keptPairing.sessionId = m_sessionId;
        m_keptPairing.hasCompletion = true;
        m_keptPairing.clientUuid = clientUuid;
        m_keptPairing.classification = classification;
        qCInfo(seathubClient) << "keeping a pairing result while the Cancel is unanswered";
        return;
    }

    // ADR-0211 item 4a: RentaPC's own pairing completed for this live attempt, so a fast or queue
    // Cancel now takes the disclosed confirmation (the server may not have seen the event yet).
    setRenterPaired(true);

    // Plan 09 (ADR-0072 item 2): the classification the seam reported for THIS handshake,
    // consumed here - one handshake, one classification, so neither handler can hand the other a
    // stale step. A pairing that succeeded after the rig's 409 was cleared carries the ADR's
    // frozen record and gets its ONE `play.step` here; an ordinary success carries no step and
    // emits nothing. INFO, never WARN: the step SUCCEEDED, after exactly one bounded retry - and
    // this is the only emission the recovery makes (no second line, no WARN, and no `/end`
    // change: "nothing extra is sent to the server on a recovered pairing"). The body is the
    // fixed token and the attributes are allow-listed vocabulary - the 409 sentence, the PIN and
    // the rig address were never part of the classification and never reach this call.
    if (!classification.attemptStep.isEmpty()) {
        noteStepOutcome(classification.attemptStep, QStringLiteral("ok"), classification.stepClass,
                        -1, classification.attempts);
    }

    // The exact Sunshine client UUID. It is the only identifier that ever refers to this client
    // - never the readable label, the address or a list index (Pitfall 3, D-07) - and teardown
    // needs it to verify the removal. Recorded above, before the guard (F2/IN-02).

    // A pairing only completes against a rig the session has made ready, so the second stage is under
    // way whether or not a poll happened to read READY first.
    advanceConnectStage(kStageStream);

    // Plan 270101-udp: the answer to the second start's search counts only while nothing stopped it.
    if (inSecondStartSearch()) {
        const SecondStartVerdict verdict = secondStartVerdict();
        if (verdict == SecondStartVerdict::Stop || m_secondStartPhase != SecondStartPhase::Searching) {
            return;
        }
        if (verdict == SecondStartVerdict::Hold) {
            m_secondStartPhase = SecondStartPhase::Waiting;
            startSecondStartTimer(kReconnectQuestionRecheckMs);
            return;
        }
    }
    // CUST-22 / ADR-0176 (R4 F1): the customer answered the question while connecting, and that
    // attempt's End is already on the wire. Starting the engine now would stream the session the
    // customer just ended.
    if (m_endDispatchedForAttempt) {
        qCInfo(seathubClient)
            << "pairing completed after this attempt's End was dispatched; not starting the stream";
        return;
    }

    if (m_appState == QLatin1String(kStateReconnecting)) {
        m_reconnectPcFound = true;
        if (m_reconnectReadPending && m_reconnectReadRetry && m_pairing) {
            m_reconnectReadRetry->start(qMax(1, m_pairing->pollIntervalMs()));
        }
        startFoundStream();
        return;
    }
    // A result that arrives after this Play's stream has run belongs to a try that was given up.
    if (m_streamStarted) {
        return;
    }

    // Pairing is done, so the stream may start. The engine session was attached by
    // `handleHostResolved()`, which the seam emitted ahead of this; when it could not be built -
    // a host that is not a paired record, or an application list that names no single application
    // to launch - nothing is attached and `start()` fails closed here rather than starting a
    // session against nothing. Before the Plan 03-06 fix this `start()` fell through to the 03-02
    // tracer, which is how the client paired for real and then streamed a fake.
    // WR-01/F2: record this attempt's engine BEFORE the blocking start. The engine can fail its
    // initialization inside `start()` and report readyForDeletion synchronously; that end must be
    // attributed to this attempt and land Home rather than leaving Connecting.
    m_engineSessionId = m_sessionId;
    // The engine session is attached and about to start: connecting is now under way (D-11). Said
    // before the start, which blocks for the whole stream in production.
    m_liveness->setStage(QStringLiteral("connecting"));
    if (m_secondStartPhase == SecondStartPhase::Searching) {
        m_secondStartPhase = SecondStartPhase::Spent;
        stopSecondStartTimer();
    }
    if (!m_session->start(m_hostWindow)) {
        if (m_secondStartPhase == SecondStartPhase::Spent) {
            // The refused second start shows the first failure, not engine_prepare.
            showSecondStartFailure();
            return;
        }
        m_engineSessionId.clear();
        const EngineLaunchReason launchReason = m_engineLaunchReason == EngineLaunchReason::Started
            ? EngineLaunchReason::StartRefused : m_engineLaunchReason;
        m_lastFailedStep = QStringLiteral("engine_prepare");
        noteStepOutcome(m_lastFailedStep, QStringLiteral("failed"),
                        classForLaunchReason(launchReason), m_playElapsed.elapsed(), 1);
        finishPlay(QStringLiteral("start_refused"), QStringLiteral("failed"),
                   m_lastFailedStep, classForLaunchReason(launchReason));
        // Pairing itself succeeded, but nothing was attached to start with - connecting never
        // truly began, so the stage this stopped at is still `pairing` (D-11).
        m_liveness->reportFailure(QStringLiteral("pairing"));
        // WR-02: nothing after this point will ever stop the timer otherwise - `beginSession()`
        // already started it, and this Play never reaches a stream to run `handleReadyForDeletion()`
        // or a teardown. Without this it kept reporting `stage: failed` (and reading the wallet)
        // every 10 s until the next `beginSession()` or sign-out.
        m_liveness->stop();
        // D-05/C2: paired, but nothing could be attached to stream with - end the session now,
        // with `failed: true`, rather than leaving it for Try again to discover. Queued onto the
        // network thread right after the report/stop above (both of which self-marshal there too,
        // being called from this - the facade - thread), so the server records the pairing-stage
        // report before it sees the cancel. 06.1's ADR item 4 / J-22: connecting is what actually
        // failed here (pairing itself succeeded), so the report tells the server that, the same
        // stage `m_liveness->setStage()` would have moved to next.
        if (inControlPlaneSession()) {
            setAttachedSessionEnded(true);
            EndReport report;
            report.stage = QStringLiteral("connecting");
            report.attemptStep = m_lastFailedStep;
            endPreStreamSessionWithReport(report);
        }
        // WR-01: this Play is over here, at the start refusal - the next one mints its own id.
        // `reportFailure()` above re-invoked itself onto `m_liveness`'s own (network) thread,
        // because this handler runs on the facade thread; a plain, synchronous `clearTraceId()`
        // here would therefore very likely run BEFORE that queued failure report ever reaches
        // `send()` on the network thread, emptying the id it is supposed to carry. Clearing here
        // is marshalled the same way, onto the id this Play actually minted, and only takes effect
        // if that is still the current id - see `clearTraceIdIfEquals()`'s own comment for why a
        // plain queued clear (with no comparison) is not enough either.
        clearThisPlaysTraceIdAfterAnyQueuedLivenessReport();
        raiseFailure(SeatHubFailure::generic());
        return;
    }

    // DEF-02/F2: this attempt's engine was recorded before `start()` above, so an end that
    // arrives for an older attempt can never be mistaken for the one currently on Connecting.
}

void SeatHubClient::startFoundStream()
{
    if (m_reconnect.state() != seathub::StreamReconnect::State::Waiting) {
        return;
    }
    if (m_reconnectAbandoned.load(std::memory_order_relaxed)
        || m_tryAbandoned.load(std::memory_order_relaxed)) {
        return;
    }
    // CR-05: never enter the blocking engine start while Profile or Settings covers the screen.
    if (m_inProfile || m_inSettings) {
        return;
    }
    // CR-04: the local window and any earlier server grace cutoff both bound the search, and a
    // start that begins after the cutoff must not happen.
    if (reconnectExpired()) {
        finishLostStream();
        return;
    }
    // CR-03: a push is only a wake; do not start until the authoritative session read it caused
    // has arrived and been judged by handleSessionState.
    if (m_reconnectReadPending) {
        return;
    }
    // No engine starts under an open End question. The host and its engine are already attached
    // for this try; look again shortly, inside the same window, so closing the question without
    // an answer starts the stream without asking the server or building another engine.
    if (seathub::endChoiceOpen()) {
        const quint64 id = m_reconnect.id();
        QTimer::singleShot(kReconnectQuestionRecheckMs, this, [this, id]() {
            if (m_reconnect.current(id)
                && m_reconnect.state() == seathub::StreamReconnect::State::Waiting) {
                startFoundStream();
            }
        });
        return;
    }
    if (m_hostDeferredForQuestion) {
        // No engine was built while the question was open; ask the PC once more inside this window.
        m_hostDeferredForQuestion = false;
        askForLostPc(m_reconnect.id());
        return;
    }
    if (!m_reconnect.claimStart(m_reconnect.id())) {
        return;
    }
    // CR-08: the search window ends when the one start is claimed; the separate startup bound
    // enforces the approved 30 s allowance, never beyond any earlier server grace cutoff (CR-04).
    m_reconnectWindow->stop();
    qint64 startupBound = m_startupBoundMs;
    if (m_graceDeadlineMonoMs.load(std::memory_order_acquire) != 0) {
        const qint64 graceLeft = remainingReconnectGraceMs();
        startupBound = qMin(startupBound, qMax<qint64>(0, graceLeft));
    }
    if (startupBound <= 0) {
        m_reconnectOutcome.store(4, std::memory_order_release);
        finishLostStream();
        return;
    }
    // A start claimed just inside the search window keeps the approved startup allowance, bounded
    // by any earlier server grace cutoff (CR-04).
    m_reconnectDeadlineMonoMs.store(steadyNowMs() + startupBound, std::memory_order_release);
    m_reconnectOutcome.store(2, std::memory_order_release);
    m_tryAbandoned.store(false, std::memory_order_relaxed);
    m_reconnectAbandoned.store(false, std::memory_order_relaxed);
    m_startupStopRequested.store(false, std::memory_order_relaxed);
    m_reconnectReadPending = false;
    // WR-02: run-only evidence belongs to this new run. The original drop stays in m_lostEnd.
    m_lastTerminationCode.store(kNoTerminationCode, std::memory_order_relaxed);
    m_runPictureShown.store(false, std::memory_order_relaxed);
    m_quitBeforeCode.store(false, std::memory_order_relaxed);
    m_endQuestionOpenAtRunEnd = false;
    m_firstNativeFaultCode.store(kNoTerminationCode, std::memory_order_relaxed);
    m_engineFailed = false;
    seathub::PortTestRelay::reset();

    if (m_reconnectReadRetry) {
        m_reconnectReadRetry->stop();
    }
    m_engineSessionId = m_sessionId;
    const bool hookInstalled = m_startupInputFilter
        && !m_startupHookInstallFailsForTest && m_startupInputFilter->install();
#ifdef Q_OS_WIN
    if (!hookInstalled) {
        // CR-05: without the Stop hook the blocking engine wait cannot accept input; abandon
        // safely before entering it. No engine started, so leave the abandonment flags for a
        // later cleanup path unset (BL-05).
        m_reconnectOutcome.store(4, std::memory_order_release);
        m_engineSessionId.clear();
        releaseEngineSession();
        finishLostStream();
        return;
    }
#else
    Q_UNUSED(hookInstalled);
#endif
    m_startupBoundTimer->start(qMax<int>(1, static_cast<int>(startupBound)));
    if (!m_session->start(m_hostWindow)) {
        if (m_startupInputFilter) {
            m_startupInputFilter->uninstall();
        }
        m_engineSessionId.clear();
        m_startupBoundTimer->stop();
        m_reconnectOutcome.store(4, std::memory_order_release);
        finishLostStream();
    }
}

void SeatHubClient::handleHostResolved(const QString& sessionId, const PairedHostPtr& host)
{
    // T-06.6-52: a host that resolved for a session that is no longer attached - cancelled, or
    // superseded by a fresh Play/Try again while this handshake was still running - must never
    // attach an engine (and therefore start a stream) for the wrong session. Checked before
    // anything else here runs, including `releaseEngineSession()`, so a stale result never so much
    // as touches whatever the actually-attached session has going. The id check alone only catches
    // "superseded by a different session id"; `m_sessionEnded` is what catches "cancelled" - Cancel
    // (`interrupt()`'s pre-engine branch, via `endAttachedSessionBeforeStream()`) marks the same
    // session ended without ever clearing `m_sessionId`, so a late handshake for that same id must
    // still be dropped here.
    if (sessionId != m_sessionId || m_sessionEnded) {
        qCInfo(seathubClient) << "dropping a paired host resolved for a session that is no longer "
                                 "attached or has already ended:" << sessionId;
        return;
    }
    if (inSecondStartSearch()) {
        const SecondStartVerdict verdict = secondStartVerdict();
        if (verdict == SecondStartVerdict::Stop || m_secondStartPhase != SecondStartPhase::Searching) {
            return;
        }
        if (verdict == SecondStartVerdict::Hold) {
            // Drop it and keep the attached engine: the open question may belong to it.
            m_secondStartPhase = SecondStartPhase::Waiting;
            startSecondStartTimer(kReconnectQuestionRecheckMs);
            return;
        }
    }
    if (m_streamStarted && m_reconnect.state() != seathub::StreamReconnect::State::Waiting) {
        // A try that was given up: build no engine for it.
        return;
    }
    if (m_reconnect.state() == seathub::StreamReconnect::State::Waiting && seathub::endChoiceOpen()) {
        // While the End question is open no engine is built for the try (plan 261228-gny). The host
        // is asked again when the question closes, inside the same window.
        m_hostDeferredForQuestion = true;
        return;
    }
    // 08-62 (W-3): while the strict Cancel is unanswered the paired host is kept for this
    // attempt; no engine is built until the 409 that loses the Cancel opens the End question.
    if (m_cancelRequested) {
        m_keptPairing.has = true;
        m_keptPairing.sessionId = sessionId;
        m_keptPairing.hasHost = true;
        m_keptPairing.host = host;
        qCInfo(seathubClient) << "keeping a paired host resolved while the Cancel is unanswered";
        return;
    }

    releaseEngineSession();
    if (m_engineSession != nullptr) {
        // A previous launch is still running. One lifecycle drives one session, so a second engine
        // cannot be attached to it; the host is dropped and `handlePairingCompleted()` reports the
        // failure rather than quietly streaming the old session under the new one's billing.
        qCWarning(seathubClient) << "a session is still active; ignoring the paired host";
        return;
    }

    m_engineLaunchReason = EngineLaunchReason::CreateFailed;
    MoonlightEngineSession* engine = MoonlightEngineSession::create(host, nullptr,
                                                                    &m_engineLaunchReason);
    if (engine == nullptr) {
        // Fail closed. `MoonlightEngineSession::create()` logs which of the two reasons it was.
        return;
    }

    // CUST-17/D-23/D-26/OD-04: the compositor's per-line filter is set from the customer's
    // current choice here, at the engine session's one and only construction point - before
    // `run()` (started from `handlePairingCompleted()`) ever lets the engine write a stats line.
    // Moonlight's own stats hotkey (Ctrl+Alt+Shift+S, or the gamepad chord) can still enable the
    // overlay mid-stream on its own; the filter set here is what it draws through either way,
    // because the compositor consults it on every rasterise regardless of what turned the overlay
    // on (`overlaymanager.cpp`'s own comment on `notifyOverlayUpdated()`). There is only this one
    // filtered path - never a second "show everything" one - so with nothing chosen the hotkey
    // draws nothing, which is the owner's OD-04 answer (05-01-SUMMARY) over the alternative.
    engine->setDebugLineFilter(m_settings->enabledStatsLabels());

    // D-09/D-13 (Plan 14): the HUD's own `OsdCompositor` becomes the engine's text rasteriser
    // here, at the same one construction point `setDebugLineFilter()` above just used - before
    // `run()` (started from `handlePairingCompleted()`) ever lets the engine write a status line.
    // `setTextRasterizer()` is a thin forward (`MoonlightEngineSession`'s own header comment); the
    // instance is the same one `HudOverlay::tick()` publishes `composedBottom()` from
    // (`m_hud.compositor()`), so both draw from the one recorded state (`osd_compositor.h`'s own
    // header comment).
    engine->setTextRasterizer(&OsdCompositor::rasterize, &m_hud.compositor());

    // D-11, Plan 13 Task 1: install the sampler tap on the compositor so every successful
    // `parseVideoStatsBlock()` call feeds the 60-second roll-up window, even when no stats
    // rows are visible. The tap is removed at stream end (handleTeardownCompleted clears it
    // by passing nullptr). The compositor holds the function-pointer behind its own mutex.
    m_hud.compositor().setStatsTap([this](const VideoStats& stats) {
        m_sampler->feed(stats);
        evidence()->recorder.addSample(streamRecordNowMs(), stats);
    });

    // D-26 (Plan 14): the compositor's own stats-label choice, set alongside the filter above.
    // Plan 16 is what actually draws the stats block through it. There is only this one call
    // site today - settings are read-only while a stream is active (T-05-52, same reason
    // `setDebugLineFilter()`'s own comment above gives), so nothing refreshes this mid-stream; a
    // future refresh site would set both together, the same as here.
    m_hud.compositor().setEnabledStatsLabels(m_settings->enabledStatsLabels());

    m_engineSession = engine;
    // CUST-22 / ADR-0176: the one answer connection is made in `onUpstreamSessionChanged()`, which
    // also disconnects the previous attempt's before connecting this one (R4 F7). A second direct
    // connection here would adopt the same answer twice.
    m_session->attachSession(engine);
}

void SeatHubClient::releaseEngineSession()
{
    if (m_engineSession == nullptr) {
        return;
    }

    if (m_session->active()) {
        // The engine may be inside `run()` on this thread's event loop: deleting the object under
        // it would leave the next touch a use-after-free. This branch is reached while a session
        // is starting or running (`handleHostResolved()`); at the end of one the lifecycle has
        // already cleared `active` by the time `readyForDeletion` arrives, so
        // `handleReadyForDeletion()` releases the object instead of refusing here (W1).
        qCWarning(seathubClient) << "engine session is still active; not releasing it";
        return;
    }

    // Detach before destroying: the lifecycle must not be holding an object that is going away.
    m_session->attachSession(nullptr);
    m_engineSession->deleteLater();
    m_engineSession = nullptr;
}

void SeatHubClient::clearThisPlaysTraceIdAfterAnyQueuedLivenessReport()
{
    // WR-11 (code review 06.3-REVIEW-fork.md, second review pass): `controlPlane` is read from
    // the member ONCE, here, on the calling thread, and captured by value - never read again as
    // `m_controlPlane` inside the queued lambda below. `~SeatHubClient()` sets `m_controlPlane =
    // nullptr` on the main thread before its own blocking join with the control-plane thread
    // completes (see the destructor's own ordering comment); a lambda that instead read
    // `m_controlPlane` when IT ran, on the control-plane thread, would race that write - and,
    // since the queued call is already ahead of the join in the network thread's own event
    // queue, it can still run after the member has been nulled, dereferencing a null pointer
    // through `this`. Capturing the pointer by value here removes the member read entirely: the
    // lambda never touches `this` at all, only its own captured local, which cannot change
    // after this function returns.
    ControlPlaneClient* controlPlane = m_controlPlane;
    const QString thisPlaysTraceId = controlPlane->traceId();
    // Mirrors clearTraceIdIfEquals()'s own guard, synchronously, on this (client) thread: only
    // clear SeatHub's own trace identity if this Play's id is still the current one - an older
    // Play's late clear must never wipe a newer Play's trace (`setTrace()` in `beginPlayRequest()`
    // already moved on to the newer Play's id by the time this runs, if one has started).
    if (SeatHubTelemetry::currentTraceId() == thisPlaysTraceId) {
        SeatHubTelemetry::clearTrace();
    }
    onClientThread(controlPlane, [controlPlane, thisPlaysTraceId]() {
        controlPlane->clearTraceIdIfEquals(thisPlaysTraceId);
    });
}

void SeatHubClient::handlePairingFailed(const SeatHubFailure& failure)
{
    if ((m_reconnectSession || m_reconnect.state() != seathub::StreamReconnect::State::Idle)
        && !m_pairingOutcomeFromReconnect) {
        // A reconnect failure carries its try tag; a late one cannot fall through into first-play
        // error routing after Stop has returned Home (WR-02).
        return;
    }
    // Plan 09/WR-02: consume the classification for THIS failure before any guard. A failure that
    // arrives after the Cancel tap changes nothing visible, but its step and class must not be
    // read by the next Play's first pairing result.
    const PairingHandshakeResult classification = m_pairingClassification;
    m_pairingClassification = PairingHandshakeResult();

    if (inSecondStartSearch()) {
        const SecondStartVerdict verdict = secondStartVerdict();
        if (verdict == SecondStartVerdict::Stop || m_secondStartPhase != SecondStartPhase::Searching) {
            return;
        }
        if (verdict == SecondStartVerdict::Hold) {
            m_secondStartPhase = SecondStartPhase::Waiting;
            startSecondStartTimer(kReconnectQuestionRecheckMs);
            return;
        }
        // Go: the refused second start shows the first failure, not this one.
        showSecondStartFailure(false);
        return;
    }

    if (m_cancelRequested) {
        // 08-62 (W-3): a failure while the strict Cancel is unanswered is kept for this attempt.
        // The 409 that loses the Cancel applies it through the ordinary handler below (failure
        // shown, failed End sent, no End question); every other outcome drops it.
        if (!m_sessionEnded) {
            m_keptPairing.has = true;
            m_keptPairing.sessionId = m_sessionId;
            m_keptPairing.failed = true;
            m_keptPairing.failure = failure;
            m_keptPairing.classification = classification;
            qCInfo(seathubClient) << "keeping a pairing failure while the Cancel is unanswered";
        }
        else {
            qCInfo(seathubClient) << "ignoring a pairing failure after the Cancel tap";
        }
        return;
    }

    // The PC was not found again: no failure screen, the lost stream simply ends.
    if (m_appState == QLatin1String(kStateReconnecting)) {
        finishLostStream();
        return;
    }

    // Plan 09 (ADR-0072): the classification the seam reported for THIS failure, consumed above -
    // one failure, one classification, so a later failure from a run that never classified itself
    // can never inherit this run's step. Neither `failure.diagnostic` nor the seam's
    // `engineError` is read anywhere below: the class is a vocabulary token or it is nothing
    // (item 2), and the local diagnostic stays on the failure the error screen renders from.
    // Plan 09 (ADR-0072 item 1): one `play.step` per classified pairing failure, WARN because it
    // failed, with only allow-listed attributes. `elapsed_ms` rides "where known" (item 6) - the
    // pairing path does not time its step yet, so it is absent rather than invented. Emitted
    // through the shipper's diagnostic lane, so the three kill switches reach it like every other
    // line, and the body is the fixed token `play.step`, never customer or engine text.
    if (!classification.attemptStep.isEmpty()) {
        m_lastFailedStep = coerceStep(classification.attemptStep);
        noteStepOutcome(m_lastFailedStep, QStringLiteral("failed"), classification.stepClass, -1,
                        classification.attempts);
    }

    finishPlay(QStringLiteral("pair_failed"), QStringLiteral("failed"),
               m_lastFailedStep, m_lastFailureClass);
    // D-11: a pairing timeout or a control-plane refusal of the pairing read, neither with an
    // engine code - reported before liveness stops, so the server sees "SeatHub failed at
    // pairing" rather than a session that simply went quiet.
    // M002 T012: a refused start reports `session_refused`, never `pairing` - the server blames the
    // rig for a pairing failure, and a refusal is ours.
    const QString failureStage = pairingFailureStage(failure);
    m_sessionRefused = isSessionRefusal(failure);
    m_liveness->reportFailure(failureStage);
    // WR-02: stops it, queued after the report above on the same (network) thread, so the failure
    // report still goes out first. Without this the timer kept reporting `stage: failed` (and
    // reading the wallet) every 10 s while the customer read the error screen and after returning
    // Home, until the next `beginSession()` or sign-out.
    m_liveness->stop();
    // D-05/C2: the client's own pairing deadline, or the control plane refusing the pairing read -
    // either way nothing will ever stream on this session, so end it now with `failed: true`
    // rather than leaving a dead session for Try again to discover. Queued onto the network
    // thread right after the report/stop above, so the server records the pairing-stage report
    // before it sees the cancel; this must run before the trace-id clear below, which is
    // marshalled onto the same thread and must not overtake it. 06.1's ADR item 4 / J-22: this is
    // exactly the stage `m_liveness->reportFailure()` above just reported, so the same stage name
    // rides the end body too.
    if (inControlPlaneSession()) {
        setAttachedSessionEnded(true);
        EndReport report;
        report.stage = failureStage;
        // ADR-0072 item 1 / plan 09: the failing step rides `/end` (contract 3.8.0) - and only
        // the step. An unclassified pairing failure (the controller's own deadline, a
        // control-plane refusal) leaves this empty and the field absent from the body, because a
        // step the client never classified is a step it must not invent. A refused start never
        // dialled, so it has no step at all.
        if (!m_sessionRefused) {
            report.attemptStep = m_lastFailedStep;
        }
        endPreStreamSessionWithReport(report);
    }
    // WR-01: this Play is over here, at the pairing failure - the next one mints its own id. See
    // `clearThisPlaysTraceIdAfterAnyQueuedLivenessReport()`'s own comment for why this is not a
    // plain `clearTraceId()` call.
    clearThisPlaysTraceIdAfterAnyQueuedLivenessReport();

    // Fail closed with a SeatHub error the error screen can render - a reason, a retry and an
    // `SH-` reference - never a Moonlight dialog (ADR-0008, D-51, STREAM-03).
    m_sessionChannel->close();
    if (connectingSession()) {
        // The client's own pairing deadline, or the control plane refusing the pairing read: the stage
        // that was active stays on screen, marked failed, with the sentence that came with it.
        raiseConnectFailure(failure);
        return;
    }
    raiseFailure(failure);
}

void SeatHubClient::handleAuthorizationGranted()
{
    // A-68 / D-06 reversal: the control plane's `quality_profile` is no longer applied to
    // anything - the customer's saved Settings are the only decider of stream quality. The
    // session-override mechanism this slot used to call into (`SettingsBridge`) is removed
    // entirely (06.6-19 Task 2).

    // D-11: a real authorization means the rig has a pairing target - the session has moved past
    // the 409 "not ready yet" polls that are `preparing_rig`, whether or not a PIN has arrived yet.
    m_liveness->setStage(QStringLiteral("pairing"));

    // CUST-21/CR-01: the same authorization means the session has left the wait, and pairing stops
    // polling once authorized - no session answer that would clear the line is guaranteed to
    // arrive before the stream starts. The place goes now, and the guard in `setQueuePlace()` keeps
    // a read issued before this point from restoring it.
    m_waitEnded = true;
    setQueuePlace(0);
}

void SeatHubClient::handleVideoStatsParsed(VideoStats stats)
{
    // Pitfall 7: the engine logs this block during its own teardown, strictly before
    // `handleReadyForDeletion()` runs (D-03's own SDL-destruction guarantee) and therefore
    // strictly before `handleTeardownCompleted()`/`handleTeardownFailed()` (CR-02: teardown can
    // fail as well as succeed, and both paths dispose of whatever is pending here exactly once -
    // `postOrStoreQualityReport()`/`storeQualityReportToOutbox()`). `m_sessionId` is still the
    // ending session's here - `setAttachedSession(QString())` only runs inside
    // `handleTeardownCompleted()`, below. With no session attached at all (a local, non-control-
    // plane attempt, or a stats block that arrived with nothing to post it against) there is
    // nothing to hold it for.
    if (m_sessionId.isEmpty()) {
        return;
    }

    // WR-04: a decoder recreation mid-session (a fullscreen toggle, a display move/resize, a
    // renderer reset) logs a second block, and a third, and so on - each one is added here, and
    // the pending report always reflects every segment seen so far, not only the last one.
    m_statsAggregator.addSegment(stats);

    // CR-02: bound to the session it belongs to here, at parse time - not read from `m_sessionId`
    // again in the handler that eventually posts it, which may run after `m_sessionId` has
    // already moved on.
    m_pendingQualitySessionId = m_sessionId;
    // T073: the stream-start facts of this Play ride on the aggregate, which does not carry them
    // itself (an aggregate of several segments is built fresh).
    VideoStats aggregate = m_statsAggregator.aggregate();
    aggregate.start = m_streamStart;
    m_pendingQualityReport = toQualityReport(aggregate);
    m_hasPendingQualityReport = true;
    m_pendingQualityAccountId = m_accountId;
    m_pendingQualityEpoch = m_authEpoch;

    // SC19 / ADR-0101 (T025): write-ahead quality outbox.
    // Store ahead to disk as soon as stats are parsed so that an unexpected process termination
    // or ungraceful exit preserves the parsed quality metrics for recovery and drain.
    m_qualityOutbox.setDirectory(qualityOutboxDirectory());
    m_qualityOutbox.put(m_pendingQualitySessionId, m_pendingQualityAccountId, m_pendingQualityReport);
}

void SeatHubClient::handleStreamStartObserved(StreamStartContext observed)
{
    // Nothing is attached to bind the facts to (a local attempt, or a line that outlived its
    // Play): dropped rather than carried into the next Play.
    if (m_sessionId.isEmpty()) {
        return;
    }
    m_streamStart.merge(observed);
}

bool SeatHubClient::resolvePendingQualityAccount(QString* accountId) const
{
    // A report composed after sign-in finished carries its own account. One composed before
    // `fetchMe` answered is still unowned: it may take the account that sign-in produced, but only
    // within the same auth epoch - a later epoch belongs to someone else.
    if (!m_pendingQualityAccountId.isEmpty()) {
        *accountId = m_pendingQualityAccountId;
        return true;
    }
    if (m_pendingQualityEpoch == m_authEpoch) {
        *accountId = m_accountId;
        return true;
    }
    accountId->clear();
    return false;
}

void SeatHubClient::postOrStoreQualityReport(const QString& onlyForSession)
{
    // D-17/CR-02: post the held stats block once, for the session it was bound to. Cleared
    // immediately after so a second call - a later session's teardown, or one with no stats block
    // at all - never re-sends an earlier session's numbers.
    if (!m_hasPendingQualityReport) {
        return;
    }
    // R06: a late step of an ended session posts that session's own report and nothing else. A
    // report that belongs to the newer attempt stays held for its own teardown.
    if (!onlyForSession.isEmpty() && m_pendingQualitySessionId != onlyForSession) {
        return;
    }
    // ADR-0107 / T073: a quality report is a covered upload, so the decision is taken here, at the
    // moment of sending. Off or no recorded choice keeps the report; so does a report that no
    // longer belongs to the signed-in account (it must not go out under another account's token).
    // The queued outbox drain sends it once the customer allows it. Ending the session is not
    // affected: this only concerns the report.
    QString accountId;
    const bool resolved = resolvePendingQualityAccount(&accountId);
    if (!ReportingConsent::coveredUploadsAllowed() || !resolved || accountId != m_accountId) {
        storeQualityReportToOutbox(onlyForSession);
        return;
    }
    const QString sessionId = m_pendingQualitySessionId;
    const QJsonObject report = m_pendingQualityReport;
    // CR-04 (code review 06.3-REVIEW-fork.md, second review pass): the epoch is the one this
    // report was composed under - not read again from `m_authEpoch` when the asynchronous
    // reply below eventually lands. A sign-out (or a sign-in as someone else) can happen while
    // this POST is still in flight; without this capture the WR-06 hold below stamped a late
    // reply with whatever epoch happened to be current when the reply arrived, so a stalled
    // report of an untagged account A could be re-tagged and sent under a later account B's
    // token once B's own `m_accountId` was filled - the same threat (T-06.3-51) CR-03 already
    // closed for the outbox's own drain, reached here by a different path.
    const quint64 epochAtPost = m_pendingQualityEpoch;
    m_hasPendingQualityReport = false;
    m_pendingQualityReport = QJsonObject();
    m_pendingQualitySessionId.clear();
    m_pendingQualityAccountId.clear();

    m_controlPlane->postSessionQuality(
        sessionId, report,
        [this, sessionId, report, accountId, epochAtPost](const ControlPlaneResult& result) {
            onClientThread(this, [this, sessionId, report, accountId, epochAtPost, result]() {
                switch (QualityOutbox::classify(result)) {
                case QualityOutbox::Outcome::Delivered:
                    m_qualityOutbox.setDirectory(qualityOutboxDirectory());
                    m_qualityOutbox.remove(sessionId);
                    break;
                case QualityOutbox::Outcome::Refused:
                    qCWarning(seathubClient) << "quality report for" << sessionId
                                              << "refused" << result.statusCode;
                    m_qualityOutbox.setDirectory(qualityOutboxDirectory());
                    m_qualityOutbox.remove(sessionId);
                    break;
                case QualityOutbox::Outcome::AuthFailed:
                case QualityOutbox::Outcome::Retryable:
                case QualityOutbox::Outcome::Aborted:
                    // Aborted (T073): the send boundary found reporting off, so nothing reached the
                    // network - kept like any other undelivered report.
                    // Rule 2: kept for a later attempt (the next sign-in or launch), rather
                    // than lost to a dropped connection or a momentarily refused credential -
                    // this plan's own write-trigger line names only the transport/5xx/408/429
                    // set, but a 401/403 that never gets a second chance is exactly the
                    // missing-critical-functionality this outbox exists to close.
                    if (accountId.isEmpty()) {
                        // WR-06: held, not dropped - `flushUntaggedQualityReports()` tags and
                        // stores it once `m_accountId` is next filled for this same epoch.
                        // CR-04: only if the epoch this report was POSTED under is still
                        // current - `signOut()`'s own epoch bump (and every sign-in's) means a
                        // reply landing after either one belongs to an account that has
                        // already signed out; it is dropped here, exactly once, rather than
                        // re-tagged under whichever epoch happens to be current when this late
                        // reply arrives.
                        if (epochAtPost == m_authEpoch) {
                            m_untaggedQualityReports.append(
                                PendingUntaggedQualityReport{ sessionId, report, epochAtPost });
                        }
                        // else: the account that owned it has signed out - drop, never re-tag
                        // under a later sign-in's epoch.
                    }
                    else {
                        m_qualityOutbox.setDirectory(qualityOutboxDirectory());
                        m_qualityOutbox.put(sessionId, accountId, report);
                    }
                    break;
                }
            });
        });
}

void SeatHubClient::storeQualityReportToOutbox(const QString& onlyForSession)
{
    // CR-02: the teardown POST that would have carried this report already failed to reach the
    // control plane, so this stores it straight into the outbox rather than attempting a second
    // network call that is very likely to fail the same way. Cleared either way, so a later
    // session never inherits a stale pending report.
    if (!m_hasPendingQualityReport) {
        return;
    }
    // R06: the same fence as `postOrStoreQualityReport()`.
    if (!onlyForSession.isEmpty() && m_pendingQualitySessionId != onlyForSession) {
        return;
    }
    const QString sessionId = m_pendingQualitySessionId;
    const QJsonObject report = m_pendingQualityReport;
    // T073: the account/epoch the report was composed under, not whoever is signed in now.
    QString accountId;
    resolvePendingQualityAccount(&accountId);
    const quint64 epoch = m_pendingQualityEpoch;
    m_hasPendingQualityReport = false;
    m_pendingQualityReport = QJsonObject();
    m_pendingQualitySessionId.clear();
    m_pendingQualityAccountId.clear();

    if (accountId.isEmpty()) {
        // WR-06: held, not dropped - see `postOrStoreQualityReport()`'s own comment. A hold from
        // an epoch that is no longer current is dropped by `flushUntaggedQualityReports()`.
        m_untaggedQualityReports.append(PendingUntaggedQualityReport{ sessionId, report, epoch });
        return;
    }
    m_qualityOutbox.setDirectory(qualityOutboxDirectory());
    m_qualityOutbox.put(sessionId, accountId, report);
}

void SeatHubClient::flushUntaggedQualityReports()
{
    if (m_accountId.isEmpty() || m_untaggedQualityReports.isEmpty()) {
        return;
    }
    m_qualityOutbox.setDirectory(qualityOutboxDirectory());
    for (int i = 0; i < m_untaggedQualityReports.size(); ++i) {
        const PendingUntaggedQualityReport& pending = m_untaggedQualityReports.at(i);
        if (pending.epoch == m_authEpoch) {
            m_qualityOutbox.put(pending.sessionId, m_accountId, pending.report);
        }
        // else: held for an epoch that is no longer current (a sign-out or another sign-in has
        // already happened) - the account it was held for is no longer the signed-in one, so it
        // is dropped rather than mistagged under this one (`signOut()`'s own comment names this).
    }
    m_untaggedQualityReports.clear();
}

void SeatHubClient::continueEndOutboxFollowUp(const QString& accountId, quint64 epoch)
{
    if (accountId != m_accountId || epoch != m_authEpoch) {
        return;
    }
    if (hasSavedEnd() || hasUnconfirmedEndForAccount() || hasSavedCancelOtherThanAttached()) {
        return;
    }
    if (m_homeStatus == QLatin1String(kHomeEnding)) {
        setHomeStatus(QString::fromLatin1(kHomeReady));
    }
    // B3: a Try again that was held by a newer End continues here once when the last record
    // resolved. An intent that still owns an attached attempt is finished by `finishAttachedEnd()`,
    // which detaches it before starting the Play; releasing it here would post a fresh Play while
    // the old session is still attached (A-03 / final review Blocker 3). The attempt's own
    // controller result is what releases its Play.
    if (m_retryBusy && m_sessionId.isEmpty()) {
        setRetryBusy(false);
        dispatchRetryStepAfterEnd();
    }
}

void SeatHubClient::handleTeardownCompleted(const SessionInfo& finalSession,
                                            const QString& sessionId, quint64 token)
{
    // R06: a teardown that finishes after a newer session was attached is a late step of a session
    // that has ended. It must not stop that session's liveness, detach it, clear its teardown claim
    // or send the customer home. Its quality report is bound to its own session id, so that one
    // piece still goes out.
    if (isLateStepOfEndedSession(sessionId)) {
        qCInfo(seathubClient) << "dropping the teardown result of a session that is no longer attached:"
                              << sessionId;
        // Fenced to the teardown's own session: a report that belongs to the attempt now attached
        // is that attempt's to post, not this late step's.
        postOrStoreQualityReport(sessionId);
        return;
    }
    // CR-06: this terminal result answers the exact intent the controller observed. Only a live
    // token resolves it; token 0 (a direct signal that owns no in-process intent) never retires a
    // live-owned record - the drain's owned read is the only path for those.
    if (token != 0) {
        resolveEndAnswer(EndAnswerOrigin::Controller, token, sessionId, m_sentEndDelivery,
                         EndAnswerKind::Accepted, finalSession.state, nullptr, &finalSession);
    }
    finishAttachedEnd(finalSession, sessionId, token);
}

void SeatHubClient::finishAttachedEnd(const SessionInfo& finalSession, const QString& sessionId,
                                      quint64 token)
{
    noteStepOutcome(QStringLiteral("teardown"), QStringLiteral("ok"), QStringLiteral("ok"),
                    m_playElapsed.isValid() ? m_playElapsed.elapsed() : -1);
    postOrStoreQualityReport();
    // ADR-0074 HI06: the last checkpoint of this session's delivered stream time ("at teardown"),
    // and a retry of any record an earlier run or session could not deliver.
    flushStreamTime();
    drainStreamTimeOutbox();

    // Home says why the session ended, read from the session itself now that teardown has confirmed it
    // is over (CUST-15, D-21). The minute count is the server's own `minutes_billed`. A session the
    // server gave no reason for leaves the line empty: showing nothing is honest, inventing a sentence
    // is not.
    if (!finalSession.endReason.isEmpty()) {
        // D-18 / copy.md § Session end reasons (08-04): a session the customer's own newer Play
        // replaced, or one a seat hold converted at READY, carries no charge, so there is nothing for
        // the long sentence to state - the window steps aside quietly, and `SEAT_HELD` has no
        // sentence of its own at all. A charged replaced session keeps its approved line.
        const bool quietReason =
            (finalSession.endReason == QLatin1String("REPLACED_BY_PLAY")
             || finalSession.endReason == QLatin1String("SEAT_HELD"))
            && finalSession.minutesBilled == 0;
        if (quietReason) {
            setEndReasonText(QString(), QString());
        } else {
            const QString line = endSentence(finalSession.endReason, finalSession.minutesBilled);
            const bool overLimit = finalSession.returnOverLimit || m_returnOverLimit;
            setEndReasonText(overLimit ? overLimitWording(line) : line, finalSession.endReason);
            if (overLimit && !m_endReasonTextArabic.isEmpty()) {
                m_endReasonTextArabic.clear();
                emit outcomeExtrasChanged();
            }
        }
    }

    // 06-07: only this session's own read, and only while its failure is on the screen.
    if (m_connectFailed && finalSession.returnOverLimit && !m_sessionId.isEmpty()
        && sessionId == m_sessionId && m_appState == QLatin1String(kStateConnecting)) {
        noteReturnOverLimit(finalSession.endReference);
    }

    // 06.1's ADR item 4 / J-22: the connecting view already showed the client's own best guess the
    // moment connecting stopped (`raiseConnectFailure()`, at the stage or pairing failure itself) -
    // this terminal read is the server's verdict, arriving after. When it names a blame for this
    // exact CONNECT_FAILED ending, it replaces what the customer reads with copy.md's blame
    // sentence and the server's own SH- reference. `raiseConnectFailure()` itself would no-op here
    // (`m_connectFailed` is already true, and rightly so elsewhere - it is what stops a LATER
    // failure from overwriting the FIRST one the customer read), so this writes `m_failure` and
    // `m_stalledReasonText` directly instead. Any other end reason keeps whatever
    // `raiseConnectFailure()` already showed.
    // M002 T012: a refused start keeps its own sentence. The server ends it as `us` (stage
    // `session_refused`), and the rig sentence `mapEndBlame` would pick for any blame must never
    // replace "we did not start your session".
    if (m_connectFailed && !m_sessionRefused
        && finalSession.endReason == QLatin1String("CONNECT_FAILED")) {
        SeatHubFailure blamed = mapEndBlame(finalSession.endBlame, finalSession.endReference);
        // ADR-0223: a return to a charged hold is not free; the blame sentence says so too.
        blamed.error = chargedHoldWording(blamed.error, m_attemptFromChargedHold);
        if (m_returnOverLimit) {
            blamed.error = overLimitWording(blamed.error);
        }
        if (m_stalledReasonPlain) {
            // ADR-0091: the sentence stays Moonlight's; only the server's reference is taken.
            m_failure.insert(QStringLiteral("reference"), blamed.reference);
        }
        else {
            m_failure = blamed.toVariantMap();
            m_stalledReasonText = blamed.error.toHtmlEscaped();
        }
        emit failureChanged();
        emit connectFailedChanged();
        if (m_returnOverLimit) {
            // The reference in the sentence may just have arrived.
            emit returnOverLimitChanged();
        }
    }

    // BL-02: defer completion only while a replacement engine is still inside its blocking start.
    // The normal in-stream path keeps 0.1.58's immediate cleanup (the engine releases after this).
    const bool replacementStartActive = m_session && m_session->active()
        && (m_reconnect.state() != seathub::StreamReconnect::State::Idle
            || m_reconnectAbandoned.load(std::memory_order_relaxed)
            || m_tryAbandoned.load(std::memory_order_relaxed)
            || m_startupStopRequested.load(std::memory_order_relaxed)
            || m_retryBusy);
    if (replacementStartActive) {
        m_deferredAttachedEnd.set = true;
        m_deferredAttachedEnd.finalSession = finalSession;
        m_deferredAttachedEnd.sessionId = sessionId;
        m_deferredAttachedEnd.token = token;
        return;
    }

    m_liveness->stop();
    // D-11, Plan 13 Task 1: flush any partial roll-up window and stop the sampler. Also clear
    // the compositor's stats tap so the render thread stops feeding into a stopped sampler.
    // `finish()` re-invokes itself queued onto the network thread, consistent with `stop()`.
    m_hud.compositor().setStatsTap(nullptr);
    m_sampler->finish();
    m_horizon->disarm();
    m_sessionChannel->close();
    // D-27: the Play this trace id covered is over; the next one (`beginPlayRequest`) mints its
    // own.
    m_controlPlane->clearTraceId();
    SeatHubTelemetry::clearTrace();
    // D-09: the session (and whatever rig it named) is over - a crash after this point carries
    // neither in its tags.
    SeatHubTelemetry::clearSession();

    setAttachedSession(QString());
    // ADR-0074 HI06: the clock's session goes with the attachment. What it had not yet delivered
    // is in the record (written before each send) and is sent again at the next launch's drain.
    m_streamTime->endSession();
    m_clientUuid.clear();
    // The session's teardown claim goes with its id. The next `beginSession()` resets it anyway;
    // clearing it here keeps "no session" and "no claim" the same state, which is what the guard
    // documents.
    m_teardownGuard.reset();
    // CR-06: only the exact intent this terminal result answers may end its volatile state. The
    // record itself was retired by `resolveEndAnswer`; a saved record that outlives this session is
    // its own intent and must not be deleted by a session-wide sweep.
    if (token != 0 && token == m_sentEndToken) {
        clearUnconfirmedEndForIntent(sessionId, m_sentEndDelivery, m_sentEndAccountId,
                                     m_sentEndAuthEpoch);
    }
    // C-ENDING: teardown completing is the server confirming this session is over. Home is ready
    // only when nothing is still owed; a newer saved or unconfirmed End keeps the ending state and
    // the drain continues it (B3).
    const bool endOwed = hasSavedEnd() || hasUnconfirmedEndForAccount();
    if (endOwed) {
        updateHomeStatusForEndOutbox();
    } else {
        setHomeStatus(QString::fromLatin1(kHomeReady));
    }
    m_billing.clear();
    m_sessionWarning.clear();
    emit billingChanged();
    emit sessionWarningChanged();

    // D-05/C4: `retry()`'s own end-then-fresh-Play sequence was waiting on exactly this teardown -
    // the old session is gone, so the fresh Play goes out now. B3: while an End is still owed, the
    // wait stays and the drain's own resolution continues it exactly once.
    if (m_retryBusy) {
        if (endOwed) {
            scheduleEndOutboxRetry();
            return;
        }
        setRetryBusy(false);
        dispatchRetryStepAfterEnd();
        return;
    }

    // Only leave the view if the customer is not looking at a failure: a teardown that succeeded says
    // nothing about the failure the error screen - or a stalled connecting view - is already showing.
    if (m_appState != QLatin1String(kStateError) && !m_connectFailed) {
        setAppState(!m_signedIn ? QString::fromLatin1(kStateSignedOut)
                                : QString::fromLatin1(kStateHome));
    }
}

void SeatHubClient::handleTeardownFailed(const SeatHubFailure& failure, const QString& sessionId,
                                         quint64 token)
{
    Q_UNUSED(token)
    // R06: see `handleTeardownCompleted()`. A failure to finish an ended session's teardown says
    // nothing about the session now attached, so it neither raises an error over it nor releases
    // its teardown claim.
    if (isLateStepOfEndedSession(sessionId)) {
        qCInfo(seathubClient) << "dropping the teardown failure of a session that is no longer attached:"
                              << sessionId;
        // R06 fence, as in `handleTeardownCompleted()`: only this teardown's own session's report.
        storeQualityReportToOutbox(sessionId);
        return;
    }

    QString teardownClass;
    switch (failure.kind) {
    case FailureKind::Network:
        teardownClass = QStringLiteral("failed_net");
        break;
    case FailureKind::Auth:
        teardownClass = QStringLiteral("failed_auth");
        break;
    case FailureKind::Api:
        teardownClass = failure.statusCode == 401 ? QStringLiteral("failed_auth")
                                                   : QStringLiteral("failed_api");
        break;
    case FailureKind::Local:
    case FailureKind::Engine:
        teardownClass = QStringLiteral("failed_local");
        break;
    }
    m_lastFailedStep = QStringLiteral("teardown");
    noteStepOutcome(m_lastFailedStep, QStringLiteral("failed"), teardownClass,
                    m_playElapsed.isValid() ? m_playElapsed.elapsed() : -1);
    // CR-02: the exact case the outbox header promises to cover - a dropped connection at stream
    // end. `postSessionQuality()`'s own POST is never attempted here (the teardown POST that
    // would have carried it already failed to reach the control plane); the report is written
    // straight to the outbox and picked up at the next sign-in or launch.
    storeQualityReportToOutbox();
    // ADR-0074 HI06: the delivered stream time is checkpointed at this teardown too, whatever its
    // outcome - it is the app's own measure of a stream that happened, and the record keeps what
    // the network does not take.
    flushStreamTime();

    // WR-01: the Play this trace id covered ended here, at a teardown failure - the next one
    // (`beginPlayRequest`) mints its own. Before this fix only `handleTeardownCompleted()` cleared
    // it, so a teardown failure left the id in place for every later request until the next Play,
    // including another customer's sign-in on a shared PC.
    m_controlPlane->clearTraceId();
    SeatHubTelemetry::clearTrace();
    // D-09: the session (and whatever rig it named) is over - a crash after this point carries
    // neither in its tags.
    SeatHubTelemetry::clearSession();

    // C7: no retry loop is added here, but the NEXT Try again (or Play) must still be able to ask
    // for a fresh `/end` rather than finding this session's teardown claim already spent - reset
    // the guard the same way a completed teardown does. `m_sessionId` itself is left attached: the
    // session is still the server's to end, and a customer who tries again gets exactly the "end
    // it, then a fresh Play" sequence C4 already describes.
    const bool engineStillActive = m_session && m_session->active();
    const bool replacementStartActive = engineStillActive
        && (m_reconnect.state() != seathub::StreamReconnect::State::Idle
            || m_reconnectAbandoned.load(std::memory_order_relaxed)
            || m_tryAbandoned.load(std::memory_order_relaxed)
            || m_startupStopRequested.load(std::memory_order_relaxed)
            || m_retryBusy);

    // V-OUTBOX (V42/L06): what the End answered decides whether the record is done. A canonical 404
    // from the teardown POST is not proof the session is gone; only the drain's authenticated owned
    // read retires on 404 (client.md:30). Every failure keeps the record, so Home shows the ending
    // state and the outbox re-sends on its own pace instead of telling the customer the session is
    // over. Anything else with no record is surfaced below.
    const bool hasRecord = !m_accountId.isEmpty()
        && m_endOutbox.hasQueuedForAccount(m_accountId);
    if (replacementStartActive) {
        if (hasRecord) {
            updateHomeStatusForEndOutbox();
            m_deferredTeardownGuardReset = true;
            scheduleEndOutboxRetry();
            return;
        }
        if (hasUnconfirmedEndForAccount()) {
            scheduleEndOutboxRetry();
        }
        m_deferredTeardownFailure.set = true;
        m_deferredTeardownFailure.failure = failure;
        m_deferredTeardownFailure.sessionId = sessionId;
        m_deferredTeardownFailure.token = token;
        return;
    }
    // Normal in-stream path keeps 0.1.58's immediate reset and Home/error outcome.
    m_teardownGuard.reset();
    setRetryBusy(false);
    if (hasRecord) {
        updateHomeStatusForEndOutbox();
        // Not Home during the gap: the rental's End is still unanswered there.
        if (!keepsShownStartFailure() && !inSecondStartGap()) {
            setAppState(!m_signedIn ? QString::fromLatin1(kStateSignedOut)
                                    : QString::fromLatin1(kStateHome));
        }
        scheduleEndOutboxRetry();
        return;
    }

    // STREAM-10: the rig-side disable/remove/verify did not complete, or something was left
    // stored on this PC. Reporting success would tell the customer the opposite of what is true,
    // so it is surfaced with a reason, a retry and a reference.
    raiseFailure(failure);
}
