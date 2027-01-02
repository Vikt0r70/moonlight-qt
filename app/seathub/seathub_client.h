#pragma once

// The single object QML talks to (D-35).
//
// Ported from the retired Tauri client's `src-tauri/src/commands.rs` (the `#[tauri::command]`
// facade) and `state.rs`. The rules that carried over verbatim:
//
//   * One facade owns every layer below it; QML never reaches past it.
//   * States are typed properties, not JSON. QML never parses a payload (D-35).
//   * No credential ever crosses into the view layer - not a token, not a header.
//
// Plan 03-02 shipped this against a stubbed control plane and a tracer in place of a stream.
// Both are gone: sign-in runs the real `ControlPlaneClient`, and the stream is a
// real engine session the pairing handshake's resolved host is attached to. The tracer survives as
// an explicitly injected fake (`stub_engine_session.h`), never as a fallback.

#include <QJsonObject>
#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QRectF>
#include <QString>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>
#include <QWindow>

#include <atomic>
#include <QDateTime>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>

#include "authorized_through_timer.h"
#include "control_plane_client.h"
#include "customer_lists.h"
#include "engine_session.h"
#include "error_map.h"
#include "hud_overlay.h"
#include "liveness_timer.h"
#include "engine_status.h"
#include "end_outbox.h"
#include "drop_check.h"
#include "evidence_journal.h"
#include "stream_quality_sampler.h"
#include "stream_reconnect.h"
#include "stream_record.h"
#include "log_tee.h"
#include "moonlight_engine_session.h"
#include "pairing_controller.h"
#include "pairing_seam.h"
#include "quality_outbox.h"
#include "session_lifecycle.h"
#include "session_websocket.h"
#include "sse_client.h"
#include "stream_stats.h"
// Included rather than forward-declared: moc needs complete types for the `SettingsBridge*` and
// `UpdateFeedClient*` properties below (a bare forward declaration fails the pointer-metatype
// static_assert in Qt's meta-object code).
#include "settings_bridge.h"
#include "teardown_controller.h"
#include "teardown_guard.h"
#include "token_store.h"
#include "update_feed_client.h"

class StartupInputFilter;

class SeatHubClient : public QObject
{
    Q_OBJECT
    friend class StartupInputFilter;

    /// One of: "restoring" | "signed_out" | "home" | "connecting" | "streaming" | "error" (D-35).
    /// "restoring" is the state the client is constructed in: the stored credential is being read
    /// and confirmed (`restoreSession()`), and the view shows the restore splash - never the
    /// sign-in form - until that resolves to "home" or "signed_out".
    Q_PROPERTY(QString appState READ appState NOTIFY appStateChanged)

    /// The Stop trying control's rectangle, in window coordinates, published by
    /// ReconnectingScreen. During the blocking Windows stream start Qt's wait loop excludes user
    /// input; the native message filter compares real mouse clicks with this rectangle.
    Q_PROPERTY(QRectF reconnectStopRect READ reconnectStopRect WRITE setReconnectStopRect NOTIFY reconnectStopRectChanged)
    /// True only while Stop trying has keyboard focus on the Reconnecting screen; native Return or
    /// Space during the blocking startup is accepted only then.
    Q_PROPERTY(bool reconnectStopFocused READ reconnectStopFocused WRITE setReconnectStopFocused NOTIFY reconnectStopFocusedChanged)
    /// Test seam for display scaling (0 uses the window's own devicePixelRatio).
    Q_PROPERTY(qreal reconnectStopScaleOverride READ reconnectStopScaleOverride WRITE setReconnectStopScaleOverride NOTIFY reconnectStopScaleOverrideChanged)

    /// The engine lifecycle this client drives.
    Q_PROPERTY(SessionLifecycle* session READ session CONSTANT)

    /// The write-through settings bridge. The Settings page reads and writes through this and
    /// nothing else (STREAM-02, D-11, D-13).
    Q_PROPERTY(SettingsBridge* settings READ settings CONSTANT)

    /// The release-feed client behind the forced-update modal (D-38, D-41).
    Q_PROPERTY(UpdateFeedClient* updates READ updates CONSTANT)

    /// The control-plane bridge (D-29). Holds the session's opaque access token; the token is
    /// never a property and never crosses into a view (D-35).
    Q_PROPERTY(ControlPlaneClient* controlPlane READ controlPlane CONSTANT)

    /// The control plane's live session channel, `/ws/session/{session_id}` (D-29). The server
    /// serves no such route, so this client no longer opens it (`ADR-0055`): the class stays
    /// declared, and the handlers below still accept what it would deliver, but the session is read
    /// on the pairing poll instead (`handleSessionState`).
    Q_PROPERTY(SessionWebSocket* sessionChannel READ sessionChannel CONSTANT)

    /// Silent pairing (D-21, D-22, STREAM-03). Exposed so the connecting view can report
    /// progress; it carries no PIN and no token.
    Q_PROPERTY(PairingController* pairing READ pairing CONSTANT)

    /// Disable -> remove -> verify, then leave nothing behind (D-10, STREAM-10).
    Q_PROPERTY(TeardownController* teardown READ teardown CONSTANT)

    /// The most recent `session.billing` frame: `minutes_billed`, `balance_minutes`,
    /// `minute_index`. Server-provided facts the client displays; it never computes, adjusts or
    /// anticipates them (`docs/spec/client.md` §Wallet authority).
    Q_PROPERTY(QVariantMap billing READ billing NOTIFY billingChanged)

    /// The most recent `session.warning` enum value (`LOW_BALANCE | SAVE_NOW | DISCONNECTED |
    /// RECONNECT_LIMIT_NEAR | OWNER_RESERVATION_NEAR`), or empty. The sentence the customer
    /// reads for it comes from `docs/spec/copy.md` and is chosen in QML.
    Q_PROPERTY(QString sessionWarning READ sessionWarning NOTIFY sessionWarningChanged)

    /// True while the Settings page is showing. Settings are a view inside the home state, not
    /// an appState of their own: a session can end while the page is open and the page must
    /// still be the right view when it does.
    Q_PROPERTY(bool inSettings READ inSettings NOTIFY inSettingsChanged)

    /// Customer-facing connecting line from `docs/spec/copy.md` §Play flow: the line of the highest
    /// stage reached, or empty before anything has been read. Never the engine's own stage name.
    Q_PROPERTY(QString stageText READ stageText NOTIFY stageTextChanged)

    /// The highest connecting stage reached, 0 to 3 (`screens.md` §24): 1 `Preparing the rig`, 2
    /// `Preparing the stream`, 3 `Streaming`. 0 until the first answer about the session has come
    /// back, and then no stage is done (the first is simply where a session that exists begins).
    /// Every step is a real transition: the session's own state as the control plane reports it, the
    /// engine's own stages (inside stage 2) and the stream starting. It only ever moves forward; no
    /// timer moves it.
    Q_PROPERTY(int connectStage READ connectStage NOTIFY connectStageChanged)

    /// CUST-21/ADR-0171: the customer's own place while the active session is a present hostless
    /// wait - `copy.md`'s `You are number {n} in line.` for the newest `Session.queue_place`, or
    /// empty when there is no place. It is separate from `stageText()`: the stage names progress,
    /// never a number. Cleared with every answer that carries no place and when the wait ends
    /// (assigned, cancelled, failed, or a new attempt), so no number outlives its wait. Never an
    /// ETA, the queue's length or another customer's place.
    Q_PROPERTY(QString queuePlaceText READ queuePlaceText NOTIFY queuePlaceTextChanged)

    /// The Arabic line of the same place (ADR-0043: one non-mirrored layout carries both). Empty
    /// exactly when `queuePlaceText` is.
    Q_PROPERTY(QString queuePlaceTextArabic READ queuePlaceTextArabic NOTIFY queuePlaceTextChanged)

    /// True when connecting stopped and the view is showing where. The stage that was active stays
    /// the highest one reached (it is what the view marks failed); `failure` and `reference` hold
    /// what the server or the client said, and `stalledStepText` and `stalledReasonText` are what
    /// the view prints (CUST-13). The app state stays "connecting" throughout: `Try again` (`retry()`)
    /// and `Back to home` (`dismissError()`) are the two ways out, and neither offers another rig.
    Q_PROPERTY(bool connectFailed READ connectFailed NOTIFY connectFailedChanged)

    /// `Stopped at: {stage}` (`copy.md` §Play flow, C5), naming the stage that was active. Empty
    /// unless `connectFailed`.
    Q_PROPERTY(QString stalledStepText READ stalledStepText NOTIFY connectFailedChanged)

    /// The sentence that goes with it, as styled text: the copy deck's end-reason sentence for what the
    /// server decided (its minute count in the mono family), or - when the server gave no reason - the
    /// failure's own sentence, escaped. Empty unless `connectFailed`.
    Q_PROPERTY(QString stalledReasonText READ stalledReasonText NOTIFY connectFailedChanged)

    /// True when `stalledReasonText` is Moonlight's own pre-stream text (ADR-0091): raw, to be drawn
    /// as plain text. False when it is styled text (the deck's sentence, or an escaped one).
    Q_PROPERTY(bool stalledReasonPlain READ stalledReasonPlain NOTIFY connectFailedChanged)

    /// ADR-0091: Moonlight's own message for a started stream it ended, exactly as the engine gave
    /// it. Home shows it above the end-reason line. Empty until such an end; cleared when the next
    /// session starts and at sign-out.
    Q_PROPERTY(QString engineEndMessage READ engineEndMessage NOTIFY engineEndMessageChanged)

    /// The mapped failure, or an empty map. `diagnostic` is never present here (D-51).
    Q_PROPERTY(QVariantMap failure READ failure NOTIFY failureChanged)

    /// `SH-XXXXXX` for the current failure, or empty (ADR-0008).
    Q_PROPERTY(QString reference READ reference NOTIFY failureChanged)

    /// The home screen's own state: "ready" | "checking" | "busy" | "offline" | "refused"
    /// (audit F1, `screens.md` §23). Separate from `appState` because all five are the home view:
    /// "checking" while Play's allocation request is in flight, "busy" when the control plane refused
    /// it with `NO_HOST_AVAILABLE` (`copy.md` §Play flow, "No rig"), "offline" when the control plane
    /// could not be reached at all (`copy.md` §Support & errors, "Offline"), "refused" when the
    /// control plane answered and said no in its own words (the balance floor, or a session this
    /// customer already has) - `failure` and `reference` then hold that sentence and its code, shown
    /// as they are - "previous_ending" while a Play that answered the retryable
    /// `PREVIOUS_SESSION_ENDING` is being repeated (C-SAMEPLAY: the busy Play with `Ending your
    /// previous session…`) - and "ready" for the populated state `screens.md` §23 draws. QML turns
    /// each into a sentence; none of them is a failure, so none of them raises the error screen.
    Q_PROPERTY(QString homeStatus READ homeStatus NOTIFY homeStatusChanged)
    /// ADR-0187 AD-1: the strict Cancel could not be confirmed; Connecting shows the copy.md line.
    Q_PROPERTY(bool cancelUnconfirmed READ cancelUnconfirmed NOTIFY cancelUnconfirmedChanged)

    /// D-05/C4: true while `retry()`'s own end-then-fresh-Play sequence is running - the session
    /// attached here never streamed, so it is being ended first and this is waiting for that
    /// teardown to reach a terminal state before asking for a new one. False the rest of the
    /// time, including for a Play from Home with nothing attached. The view shows its busy state
    /// (as `Play` already does) while this holds.
    ///
    /// There is no customer Resume of an ordinary ended session (UD-04 R14, RS01): Play always
    /// starts a NEW session. ADR-0187's Resume is different - it takes back the one held PC whose
    /// id the server put in `return_hold`, and it never allocates another rig.
    Q_PROPERTY(bool retryBusy READ retryBusy NOTIFY retryBusyChanged)

    /// ADR-0187 AD-2/AD-3: the customer's held PC as the last account frame carried it. Empty means
    /// no hold, so Home draws no hold line and no Resume/End hold. `returnHoldKind` is the server's
    /// `free`/`charged`; `returnHoldPaid` is true only for a charged hold (its paid-minutes line is
    /// drawn then). There is no countdown and no client clock: a stale hold is cleared by the next
    /// account frame or the first `hold_expired` answer, never by a timer here.
    Q_PROPERTY(bool hasReturnHold READ hasReturnHold NOTIFY returnHoldChanged)
    Q_PROPERTY(bool connectingFromHold READ connectingFromHold NOTIFY connectingFromHoldChanged)
    Q_PROPERTY(QString returnHoldKind READ returnHoldKind NOTIFY returnHoldChanged)
    Q_PROPERTY(bool returnHoldPaid READ returnHoldPaid NOTIFY returnHoldChanged)
    // ADR-0211 item 4b (contract 3.67.0): the hold id the End hold popup snapshots, and whether
    // that hold qualifies for the 5-minute minimum.
    Q_PROPERTY(QString returnHoldId READ returnHoldId NOTIFY returnHoldChanged)
    Q_PROPERTY(bool returnHoldCancelMinimum READ returnHoldCancelMinimum NOTIFY returnHoldChanged)

    Q_PROPERTY(int liveRetrySeconds READ liveRetrySeconds NOTIFY liveRetrySecondsChanged)

    /// 3.59.0/ADR-0203 AD-8: which controls the connecting screen may offer. `startPath` is the
    /// session's own route - `fast` (no control), `boot` (`Cancel` and `Hold my seat`), `queue` (the
    /// place line and the same two) - and empty until the session read lands. `seatHold` is the seat
    /// this Play keeps, always all keys so a binding never sees undefined: `held` (bool), `busy`,
    /// `minutes` (0 under `noLimit`), `noLimit`, `text` and `textArabic` (the chosen length in the
    /// copy deck's words), `error`, `errorArabic` and `reference` (a refusal, shown on this screen).
    Q_PROPERTY(QString startPath READ startPath NOTIFY startPathChanged)
    /// ADR-0211 item 4a + ADR-0212 item 1: true once RentaPC's own pairing completed for the live
    /// attempt; Cancel is hidden from then on and no strict Cancel may be sent. Cleared on a read
    /// before READY (the READY-timeout retry), on resetConnecting and on a new beginSession.
    Q_PROPERTY(bool renterPaired READ renterPaired NOTIFY renterPairedChanged)
    /// 3.68.0/ADR-0212 item 2: the server's own per-Play Cancel-minimum fact
    /// (`Session.cancel_minimum_applies`). When the server sent a boolean that is the value; while
    /// it is unknown it falls back to the earlier rule (a `boot` start). Read on every session read
    /// and reset with the attempt.
    Q_PROPERTY(bool cancelMinimumApplies READ cancelMinimumApplies NOTIFY cancelMinimumAppliesChanged)
    Q_PROPERTY(QVariantMap seatHold READ seatHold NOTIFY seatHoldChanged)

    /// H12 / ADR-0203 AM-4: the waiting seat the server still keeps for this account - a seat hold
    /// chosen while the PC was booting or while the customer was in line, read from
    /// `account.live_session_id` and that session's own `seat_hold` on sign-in or on any account
    /// frame. It is the passive view a reopened RentaPC shows instead of starting anything, and it
    /// is never this app's own attempt: `sessionId` names the server's session, and the map carries
    /// `active`, `sessionId`, `minutes`, `noLimit`, `billingFrom`, `startPath`, `text`,
    /// `textArabic` (the chosen length in the deck's words), `heldText`, `heldTextArabic`, `busy`,
    /// `error` and `reference`. Empty (`active` false) means no waiting seat is shown.
    Q_PROPERTY(QVariantMap heldWait READ heldWait NOTIFY heldWaitChanged)

    /// 08-17 / B7: the attempt the screen is attached to now, so a boot Cancel warning can snapshot
    /// the attempt it was opened for. Read-only and empty while no attempt is attached.
    Q_PROPERTY(QString sessionId READ attachedSessionId NOTIFY sessionIdChanged)

    /// The last session's end reason as the sentence `docs/spec/copy.md` §Session end reasons
    /// gives it, or empty. Styled text: the minute count in it is wrapped in the mono family,
    /// because every number with a unit is mono (copy.md §5). The bare enum never reaches QML.
    Q_PROPERTY(QString endReasonText READ endReasonText NOTIFY endReasonTextChanged)
    // v2.0 03-06 (REQ-CUST01, ADR-0147): the Arabic line of the same end reason (the screens show it
    // under the English one, non-mirrored, ADR-0043) and whether `Contact support` is offered.
    Q_PROPERTY(QString endReasonTextArabic READ endReasonTextArabic NOTIFY outcomeExtrasChanged)
    Q_PROPERTY(bool contactSupportVisible READ contactSupportVisible NOTIFY outcomeExtrasChanged)
    /// 06-07: what the failed screen says when this return gave no time back (`return_over_limit`).
    /// Empty unless the server said so and connecting has stopped.
    Q_PROPERTY(QString returnOverLimitText READ returnOverLimitText NOTIFY returnOverLimitChanged)
    // The account's number is saved and no operator has activated it yet (`access_status`
    // `pending`, or a Play refused with `account_waiting`). Never judged by `signup_stage`.
    Q_PROPERTY(bool accountWaiting READ accountWaiting NOTIFY accountWaitingChanged)
    /// `SEATHUB_VERSION`.
    Q_PROPERTY(QString appVersion READ appVersion CONSTANT)
    /// Sign-up never finished: `access_status` `pending` and no saved number.
    Q_PROPERTY(bool accountUnfinished READ accountUnfinished NOTIFY accountUnfinishedChanged)
    /// `GET /api/me/contact`: `status` `idle` | `loading` | `ready` | `error`, then `discord_url`
    /// and `call_number` as sent.
    Q_PROPERTY(QVariantMap contact READ contact NOTIFY contactChanged)
    /// The server's `blocked_reason` and reference while the state is `blocked`.
    Q_PROPERTY(QString blockedReason READ blockedReason NOTIFY blockedChanged)
    Q_PROPERTY(QString blockedReference READ blockedReference NOTIFY blockedChanged)
    /// The `code` of the last refused sign-in, set before `passwordSignInRejected`.
    Q_PROPERTY(QString signInRefusalCode READ signInRefusalCode NOTIFY signInRefusalCodeChanged)

    // CUST-26 / CONT-02 (OpenAPI 3.46.0, ADR-0160): the live public content the website's operator
    // edits, read anonymously from `GET /api/content`. Each text pair is shown only while the server
    // carries that slot (`*Visible` for the two authored slots, a non-empty pair for the support
    // extras); a present pair with empty strings is authored content and stays empty - no client
    // wording is ever substituted. FAQ, metadata and every other slot are not exposed here at all.
    Q_PROPERTY(QString publicGreetingText READ publicGreetingText NOTIFY publicContentChanged)
    Q_PROPERTY(QString publicGreetingTextArabic READ publicGreetingTextArabic NOTIFY publicContentChanged)
    Q_PROPERTY(bool publicGreetingVisible READ publicGreetingVisible NOTIFY publicContentChanged)
    Q_PROPERTY(QString publicNoticeText READ publicNoticeText NOTIFY publicContentChanged)
    Q_PROPERTY(QString publicNoticeTextArabic READ publicNoticeTextArabic NOTIFY publicContentChanged)
    Q_PROPERTY(bool publicNoticeVisible READ publicNoticeVisible NOTIFY publicContentChanged)
    /// "idle" | "loading" | "ready" | "error": the read's own state, kept apart from `homeStatus` so
    /// content that cannot be read never blocks Play or paints an error over the home view.
    Q_PROPERTY(QString publicContentStatus READ publicContentStatus NOTIFY publicContentStatusChanged)
    Q_PROPERTY(bool supportOpen READ supportOpen NOTIFY publicContentChanged)
    /// The support availability sentence (`docs/spec/copy.md:980`), from `is_open` and the supplied
    /// `next_change_at` HH:mm. The scheduling rule behind the window stays on the server, and the
    /// time is shown as supplied, never converted to this PC's clock or zone.
    Q_PROPERTY(QString supportAvailabilityText READ supportAvailabilityText NOTIFY publicContentChanged)
    Q_PROPERTY(QString supportCopyText READ supportCopyText NOTIFY publicContentChanged)
    Q_PROPERTY(QString supportCopyTextArabic READ supportCopyTextArabic NOTIFY publicContentChanged)
    Q_PROPERTY(QString supportHolidayText READ supportHolidayText NOTIFY publicContentChanged)
    Q_PROPERTY(QString supportHolidayTextArabic READ supportHolidayTextArabic NOTIFY publicContentChanged)

    /// The signed-in identity: the first of phone, email, username and display name the account
    /// has. Never a credential.
    Q_PROPERTY(QString identity READ identity NOTIFY identityChanged)

    /// What `GET /api/me` said about the signed-in account, as a map of `display_name`,
    /// `username`, `email`, `phone` and `email_verified`. Empty until a restore or a sign-in has
    /// read it. Never a credential.
    Q_PROPERTY(QVariantMap account READ account NOTIFY identityChanged)

    /// The customer's balance in whole minutes as `GET /api/wallet` last reported it, signed (a
    /// valid delayed debit can leave it negative, ADR-0075), or 0 when no read has ever succeeded.
    /// A real number is told from "unknown" only by `balanceText`, which is empty while unknown;
    /// read this only while that is non-empty. The client does no arithmetic on it (CUST-06,
    /// `docs/spec/client.md` §Wallet authority); the view compares it to the warning thresholds
    /// and nothing else.
    Q_PROPERTY(qint64 balanceMinutes READ balanceMinutes NOTIFY balanceChanged)

    /// `balanceMinutes` in the hours-and-minutes format (`duration_text.h`), or empty when no read
    /// has ever succeeded.
    Q_PROPERTY(QString balanceText READ balanceText NOTIFY balanceChanged)

    /// True when the most recent wallet read failed. The value then on screen is the last known
    /// one, and the view says so; a failed read never blanks it and never signs anybody out.
    Q_PROPERTY(bool balanceStale READ balanceStale NOTIFY balanceChanged)

    /// The bundled country list the sign-in field's tag and picker read: `{iso, name, dial}` rows,
    /// name-sorted, read from the binary (`countries.h`). Nothing is fetched.
    Q_PROPERTY(QVariantList countries READ countries CONSTANT)

    /// The ISO code the country tag starts on: the machine's own region, then the locale's
    /// territory, then Jordan (`region.h`). Always a row in `countries`.
    Q_PROPERTY(QString defaultCountryCode READ defaultCountryCode CONSTANT)

    /// False when Windows' "Animation effects" setting is off, so the country tag appears and hides
    /// without its transition (`screens.md` §22). True everywhere else.
    Q_PROPERTY(bool animationEffects READ animationEffects CONSTANT)

    /// True from a confirmed sign-in (or an offline restore, where the stored credential is kept and
    /// trusted) until sign-out. The shell puts the header, and the balance in it, on a view only
    /// while this holds: there is no balance before sign-in (CUST-06, `screens.md` Common shell).
    Q_PROPERTY(bool signedIn READ signedIn NOTIFY signedInChanged)

    /// True only while live updates are actually lost (R7, ADR-0067 amendment 2026-10-06, `timing.md`
    /// L5): no stream connection has received `stream.hello` for 10 s, counted from the close of the
    /// last connection that had one, or from start-up. The indicator (`ui.md` §7) shows while this
    /// holds, and a hello hides it at once. It is not the fallback read's state: SeatHub reads
    /// `GET /api/account-state` every `kAccountFallbackMs` with `X-Stream-Fallback: seathub` while the
    /// channel has not been live for L5 (D-04, D-06), whether or not this is true.
    Q_PROPERTY(bool liveUpdatesPaused READ liveUpdatesPaused NOTIFY liveUpdatesPausedChanged)

    /// True after a revoked stream or the fallback read's own 401 (D-07) until the customer
    /// answers the notice, which signs out. Deferred, notice included, until a running stream
    /// ends (Phase 3 D-33): a control-plane channel never ends a paid stream.
    Q_PROPERTY(bool signedOutNotice READ signedOutNotice NOTIFY signedOutNoticeChanged)
    /// ADR-0070 item 9: local acknowledgement only; never an upload gate.
    Q_PROPERTY(bool diagnosticsNoticePending READ diagnosticsNoticePending NOTIFY diagnosticsNoticePendingChanged)

    /// True while the profile is showing. Like Settings it is a view inside the home state, not an
    /// appState of its own, so it keeps the signed-in header and a session that ends while it is open
    /// still lands on the right view (`screens.md` §27).
    Q_PROPERTY(bool inProfile READ inProfile NOTIFY inProfileChanged)

    /// The profile's three lists (CUST-14, D-14). Constant objects the view binds to; each is
    /// independent of the others and of the totals and the identity rows. QML never sees raw data:
    /// every row is already the text the screen draws.
    Q_PROPERTY(SessionListModel* sessionHistory READ sessionHistory CONSTANT)
    Q_PROPERTY(CreditHistoryModel* creditHistory READ creditHistory CONSTANT)
    Q_PROPERTY(TopupListModel* topupHistory READ topupHistory CONSTANT)

    /// The profile's two totals, both the server's own numbers (`GET /api/usage`) in the hours-and-
    /// minutes format (`duration_text.h`): `Hours played` (the sum of session-debit minutes, OD-09)
    /// and `Credit left`. Empty until the read has succeeded. `totalsStatus` is "idle" | "loading" |
    /// "ready" | "error"; on "error" `totalsError` is the server's sentence (or the deck's offline or
    /// generic one) and `totalsErrorReference` its ADR-0008 code, when it gave one.
    Q_PROPERTY(QString hoursPlayedText READ hoursPlayedText NOTIFY totalsChanged)
    Q_PROPERTY(QString creditLeftText READ creditLeftText NOTIFY totalsChanged)
    Q_PROPERTY(QString totalsStatus READ totalsStatus NOTIFY totalsChanged)
    Q_PROPERTY(QString totalsError READ totalsError NOTIFY totalsChanged)
    Q_PROPERTY(QString totalsErrorReference READ totalsErrorReference NOTIFY totalsChanged)

    /// Whether the identity rows (`account`) can be drawn: "ready" once `GET /api/me` has said who
    /// the customer is, "loading" while it has not (and no failure is recorded), "error" when the
    /// read failed and there is nothing to show. `accountError` and `accountErrorReference` are the
    /// sentence and code for that failure.
    Q_PROPERTY(QString accountStatus READ accountStatus NOTIFY accountStatusChanged)
    Q_PROPERTY(QString accountError READ accountError NOTIFY accountStatusChanged)
    Q_PROPERTY(QString accountErrorReference READ accountErrorReference NOTIFY accountStatusChanged)

public:
    explicit SeatHubClient(QObject* parent = nullptr);
    /// Stops the control-plane thread and joins it before anything that could still be running
    /// on it is destroyed. A reply in flight during shutdown would otherwise call back into a
    /// half-destroyed facade.
    ~SeatHubClient() override;

    QString appState() const { return m_appState; }
    QRectF reconnectStopRect() const { return m_reconnectStopRect; }
    void setReconnectStopRect(const QRectF& rect)
    {
        if (m_reconnectStopRect == rect) {
            return;
        }
        m_reconnectStopRect = rect;
        emit reconnectStopRectChanged();
    }
    bool reconnectStopFocused() const { return m_reconnectStopFocused; }
    void setReconnectStopFocused(bool focused)
    {
        if (m_reconnectStopFocused == focused) {
            return;
        }
        m_reconnectStopFocused = focused;
        emit reconnectStopFocusedChanged();
    }
    qreal reconnectStopScaleOverride() const { return m_reconnectStopScaleOverride; }
    void setReconnectStopScaleOverride(qreal scale)
    {
        if (qFuzzyCompare(m_reconnectStopScaleOverride, scale)) {
            return;
        }
        m_reconnectStopScaleOverride = scale;
        emit reconnectStopScaleOverrideChanged();
    }
    SessionLifecycle* session() const { return m_session; }
    SettingsBridge* settings() const { return m_settings; }
    UpdateFeedClient* updates() const { return m_updates; }
    ControlPlaneClient* controlPlane() const { return m_controlPlane; }
    SessionWebSocket* sessionChannel() const { return m_sessionChannel; }
    /// The account push channel (06.4, ADR-0067). Exposed the way `pairing()`/`teardown()`/
    /// `liveness()` already are: so a test can drive the real object through the real facade.
    SseClient* sse() const { return m_sse; }
    PairingController* pairing() const { return m_pairing; }
    /// The classification of the pairing result the seam last reported (ADR-0072, Plan 09):
    /// `attemptStep`, `stepClass` and `attempts` as separate members of one
    /// `PairingHandshakeResult` - never `engineError`, which stays a local diagnostic. Copied
    /// from `ProductionPairingSeam::handshakeClassified`, which always leaves the seam ahead of
    /// the `pairingFailed` / `pairingCompleted` it belongs to; each handler consumes it once.
    const PairingHandshakeResult& pairingClassification() const { return m_pairingClassification; }
    TeardownController* teardown() const { return m_teardown; }
    /// The in-stream HUD and the liveness reporter that feeds it a balance. Exposed the way
    /// `session()` and `teardown()` are: so a test can drive the real objects through the real
    /// facade. Nothing in the app reads them through here.
    HudOverlay* hud() { return &m_hud; }
    LivenessTimer* liveness() const { return m_liveness; }
    /// The delivered-stream-time clock (ADR-0074 HI02), exposed the same way so a test can read the
    /// real object the facade binds and closes. Nothing in the app reads it through here.
    DeliveredStreamTime* streamTime() const { return m_streamTime.get(); }
    /// The control-plane session this facade is attached to now, or empty. Exposed the same way, so
    /// a test can say that a restart or a sign-in reattaches nothing and that a finished teardown
    /// detaches. Nothing in the app reads it through here, and nothing offers to resume it.
    QString attachedSessionId() const { return m_sessionId; }
    /// The exact client UUID the last completed pairing reported, for the teardown that follows.
    /// Exposed like `attachedSessionId()` so a test can prove a refused pairing keeps the UUID its
    /// Sunshine entry was created with. Nothing in the app reads it through here.
    QString attachedClientUuid() const { return m_clientUuid; }
    /// ADR-0190 AD-3 (T-07-18, finding 4): how long one acted command id is remembered - the
    /// command's own 10 s life plus one second of margin, so a wake re-delivering a still-live row
    /// is ignored without a count cap that a busy rental can reach.
    static constexpr qint64 COMMAND_ID_TTL_MS = 11'000;
    /// Drops every acted id older than `COMMAND_ID_TTL_MS` from the act-once set. Public only so a
    /// test can pass a synthetic clock instead of sleeping 11 s; `handleSseSessionCommand()` calls it
    /// with the steady clock before every lookup.
    void pruneActedIds(qint64 nowMs);
    /// The production pairing seam, exposed the way `pairing()`/`teardown()` are, so a test can
    /// hand the facade a classification through the real signal without a network handshake.
    ProductionPairingSeam* pairingSeam() const { return m_pairingSeam; }
    QVariantMap billing() const { return m_billing; }
    QString sessionWarning() const { return m_sessionWarning; }
    bool inSettings() const { return m_inSettings; }
    QString stageText() const { return m_stageText; }
    QString queuePlaceText() const { return m_queuePlaceText; }
    QString queuePlaceTextArabic() const { return m_queuePlaceTextArabic; }
    int connectStage() const { return m_connectStage; }
    bool connectFailed() const { return m_connectFailed; }
    QString stalledStepText() const { return m_stalledStepText; }
    QString stalledReasonText() const { return m_stalledReasonText; }
    bool stalledReasonPlain() const { return m_stalledReasonPlain; }
    QString engineEndMessage() const { return m_engineEndMessage; }
    QVariantMap failure() const { return m_failure; }
    QString reference() const;
    QString identity() const { return m_identity; }
    QVariantMap account() const { return m_account; }
    qint64 balanceMinutes() const { return m_balanceMinutes; }
    QString balanceText() const { return m_balanceText; }
    bool balanceStale() const { return m_balanceStale; }
    QString homeStatus() const { return m_homeStatus; }
    QString endReasonText() const { return m_endReasonText; }
    QString endReasonTextArabic() const { return m_endReasonTextArabic; }
    bool contactSupportVisible() const { return m_contactSupportVisible; }
    QString returnOverLimitText() const;
    /// `Contact support` opens the support chat through the same opener as every other link.
    Q_INVOKABLE void openSupport();
    bool accountWaiting() const { return m_accountWaiting; }
    QString appVersion() const;
    bool accountUnfinished() const { return m_accountUnfinished; }
    QVariantMap contact() const { return m_contact; }
    QString blockedReason() const { return m_blockedReason; }
    QString blockedReference() const { return m_blockedReference; }
    QString signInRefusalCode() const { return m_signInRefusalCode; }
    /// Reads the contact details into `contact`; a second call while one is open sends nothing.
    Q_INVOKABLE void loadContact();
    /// Opens `contact.discord_url`, only an `https` address of `discord.gg` or `discord.com`.
    Q_INVOKABLE void openDiscord();
    Q_INVOKABLE void copyText(const QString& text);
    /// The signed-out notice's button: signs out.
    Q_INVOKABLE void acknowledgeSignedOutNotice();
    /// From the blocked screen back to sign-in.
    Q_INVOKABLE void useAnotherAccount();
    /// The waiting account's `Contact support`: reads `GET /api/me/contact` and opens its
    /// `whatsapp_url` unchanged when it is an `https://wa.me` address, else the plain chat.
    Q_INVOKABLE void openActivationContact();
    QString publicGreetingText() const { return m_publicContent.greeting.en; }
    QString publicGreetingTextArabic() const { return m_publicContent.greeting.ar; }
    bool publicGreetingVisible() const { return m_publicContent.greeting.present; }
    QString publicNoticeText() const { return m_publicContent.notice.en; }
    QString publicNoticeTextArabic() const { return m_publicContent.notice.ar; }
    bool publicNoticeVisible() const { return m_publicContent.notice.present; }
    QString publicContentStatus() const { return m_publicContentStatus; }
    bool supportOpen() const { return m_publicContent.supportHours.isOpen; }
    QString supportAvailabilityText() const;
    QString supportCopyText() const { return m_publicContent.supportHours.copy.en; }
    QString supportCopyTextArabic() const { return m_publicContent.supportHours.copy.ar; }
    QString supportHolidayText() const { return m_publicContent.supportHours.holidayOverride.en; }
    QString supportHolidayTextArabic() const { return m_publicContent.supportHours.holidayOverride.ar; }
    QVariantList countries() const { return m_countries; }
    QString defaultCountryCode() const { return m_defaultCountryCode; }
    bool animationEffects() const { return m_animationEffects; }
    bool signedIn() const { return m_signedIn; }
    bool liveUpdatesPaused() const { return m_liveUpdatesPaused; }
    bool signedOutNotice() const { return m_signedOutNotice; }
    bool diagnosticsNoticePending() const { return m_diagnosticsNoticePending; }
    Q_INVOKABLE void acknowledgeDiagnosticsNotice();
    bool retryBusy() const { return m_retryBusy; }
    /// V-COUNTDOWN: whole seconds to the sooner of the next live-updates retry and the next 10 s
    /// fallback read (the Home-offline and balance-pill countdown), or -1 when neither is pending.
    /// Published (NOTIFY) from the network thread's own schedule - never read across threads.
    int liveRetrySeconds() const { return m_liveRetrySeconds; }
    bool inProfile() const { return m_inProfile; }
    SessionListModel* sessionHistory() const { return m_sessionHistory; }
    CreditHistoryModel* creditHistory() const { return m_creditHistory; }
    TopupListModel* topupHistory() const { return m_topupHistory; }
    QString hoursPlayedText() const { return m_hoursPlayedText; }
    QString creditLeftText() const { return m_creditLeftText; }
    QString totalsStatus() const { return m_totalsStatus; }
    QString totalsError() const { return m_totalsError; }
    QString totalsErrorReference() const { return m_totalsErrorReference; }
    QString accountStatus() const;
    QString accountError() const { return m_accountError; }
    QString accountErrorReference() const { return m_accountErrorReference; }

    /// The Qt window the visibility sequence hides and restores. Called once by main.qml.
    Q_INVOKABLE void setHostWindow(QWindow* window);

    /// Play (D-35). Asks the control plane for a session (`POST /api/sessions`) when there is an
    /// access token to ask with, then drives the engine lifecycle from the allocation. It always
    /// asks for a NEW session (UD-04 R14): a session still held by the server is refused with the
    /// server's own sentence (`USER_HAS_NONTERMINAL_SESSION`, LK01), never picked up again.
    /// Without a token - the documented Plan 03-02 tracer path - it drives the engine lifecycle
    /// directly.
    Q_INVOKABLE void start();

    /// D-02: end the active stream immediately.
    Q_INVOKABLE void interrupt();

    /// `Stop trying` on the Reconnecting screen: give the lost stream up and end the session.
    Q_INVOKABLE void stopReconnect();

    /// Test seam: how long one reconnect try runs (`STREAM_RECONNECT_WINDOW_SECONDS` by default).
    void setReconnectWindowMs(int milliseconds) { m_reconnectWindowMs = milliseconds; }
    void setReconnectStartupBoundMs(int milliseconds) { m_startupBoundMs = milliseconds; }
    void setStartupHookInstallFailsForTest(bool fails) { m_startupHookInstallFailsForTest = fails; }
    void setReconnectPictureCommitHookForTest(std::function<void()> hook)
    {
        m_reconnectPictureCommitHookForTest = std::move(hook);
    }

    /// CUST-22 / ADR-0176: every deliberate exit asks one question first. The in-stream Q key, the
    /// End action and closing the RentaPC window route here; the answer is saved with the End and
    /// the first POST starts before the stream is stopped. Connecting's pre-stream Cancel does not
    /// (ADR-0187 AD-1, `cancelConnecting()` below).
    Q_INVOKABLE bool requestEndChoice(QWindow* owner = nullptr);

    /// H12 / ADR-0203 AM-4: what closing the RentaPC window does. A seat the customer already held
    /// while waiting is a settled choice, so the close is accepted with nothing asked, nothing sent
    /// and nothing journalled; every other case is `requestEndChoice()` unchanged. Returns true only
    /// when the one question opened (the close is then refused until it is answered or dismissed).
    Q_INVOKABLE bool requestShellClose(QWindow* owner = nullptr);

    /// 3.53.0 / ADR-0187 AD-1: Connecting's Cancel. Before the engine exists it is a strict cancel:
    /// journal the record, `POST /api/sessions/{id}/cancel` once, and return Home without asking the
    /// Hold/Stop question, never posting `/end`, never creating or releasing a hold and never
    /// charging. A 409 means the session became ACTIVE first, so the strict record is dropped and
    /// the one End dialog is opened instead. A 404 is confirmed only by an authoritative read.
    /// After the engine handoff the route is unchanged: this is the ordinary End question.
    Q_INVOKABLE void cancelConnecting(QWindow* owner = nullptr);

    /// 08-17 / B7 + 3.68.0/ADR-0212 items 1 and 2: the Cancel confirmation's own confirmation.
    /// Sends the same strict `/cancel` as `cancelConnecting()` with `boot_cancel_minimum_disclosed`
    /// set only when the warning showed the fee (`shownFeeApplies`) and the effective fact still
    /// applies; a fee that turned false since the warning was shown sends one unmarked Cancel
    /// (08-62, W-1). Only a warning that showed no fee while the effective fact now applies sends
    /// nothing. Once this attempt is paired it sends nothing (the End question still opens when
    /// the stream or the server's ACTIVE word is live). A stale confirmation returns with no state
    /// change, no journal record and no request.
    Q_INVOKABLE void confirmBootCancel(QWindow* owner, const QString& shownSessionId,
                                       bool shownFeeApplies);

    /// True when the last strict Cancel could not be confirmed; the server may still own the
    /// session, so the strict record stays for the next launch. Cleared by the next confirmed
    /// attempt or a new Play.
    bool cancelUnconfirmed() const { return m_cancelUnconfirmed; }

    bool hasReturnHold() const { return !m_returnHoldId.isEmpty(); }
    /// True only while the attempt on Connecting began as a Resume (ADR-0189 AD-3).
    bool connectingFromHold() const { return m_connectingFromHold; }
    QString returnHoldKind() const { return m_returnHoldKind; }
    bool returnHoldPaid() const { return m_returnHoldKind == QLatin1String("charged"); }
    QString returnHoldId() const { return m_returnHoldId; }
    bool returnHoldCancelMinimum() const { return m_returnHoldCancelMinimum; }

    QString startPath() const { return m_startPath; }
    bool renterPaired() const { return m_renterPaired; }
    bool cancelMinimumApplies() const
    {
        return m_hasCancelMinimumApplies ? m_cancelMinimumApplies
                                         : m_startPath == QLatin1String("boot");
    }
    QVariantMap seatHold() const { return m_seatHold; }
    QVariantMap heldWait() const { return m_heldWait; }

    /// 3.59.0/ADR-0203 AD-8: keep this Play's seat for the chosen length. `minutes` is one of 10,
    /// 30 or 60; `requestSeatHoldNoLimit` is the deck's `No limit`. The whole answer is the server's
    /// own: a 200 turns the screen into the held state, and a refusal shows its sentence and
    /// reference on this screen without ending the session or changing anything else (D-22: a 404
    /// from a server older than the route is the existing generic sentence).
    Q_INVOKABLE void requestSeatHold(int minutes);
    Q_INVOKABLE void requestSeatHoldNoLimit();

    /// ADR-0187 AD-2: Resume the held PC. Starts the normal Connecting flow only when the server
    /// answers 201; a refusal shows its own sentence and never calls Play or End. Every press sends
    /// a new `hold-resume:{hold}:{client-uuid}` key; only a transport retry of that same press
    /// reuses it (CR-01).
    Q_INVOKABLE void resumeHold();
    /// End the held PC from Home. Only `POST /api/holds/{id}/end`; never a session `/end`.
    Q_INVOKABLE void endHold();
    /// ADR-0211 item 4b: End the held PC from the End hold popup that disclosed the 5-minute
    /// minimum. Sent only while signed in, for the exact hold id the popup opened with and while
    /// that hold still carries `cancel_minimum_applies`; posts the same hold route with
    /// `{"cancel_minimum_disclosed": true}`.
    Q_INVOKABLE void endHoldDisclosed(const QString& shownHoldId);

    /// H12 / ADR-0203 AM-4 / B3: release a waiting seat this device only recovered - the customer's
    /// own explicit `End hold` before READY. One owned-session End carrying `hold: true` for the
    /// exact recovered session, never a strict Cancel, never a duration and never the H11
    /// disclosure (this ending is the release of a held seat, not a stream's Hold answer). One
    /// request at a time; an unconfirmed answer never looks successful. 08-17 / B7: the confirmation
    /// hands back the snapshot the popup showed (`shownSessionId`, `shownStartPath`, `shownMinutes`,
    /// `shownNoLimit`, `shownBillingFrom`, `shownFeeApplies`); a snapshot that no longer matches the
    /// waiting seat sends nothing. 08-62 (W-1): a fee that turned false since the popup opened
    /// sends the release unmarked; a popup that showed no fee while the fee now applies sends
    /// nothing and emits `heldWaitFeeAppeared()` so the view reopens with the fee. 3.68.0/ADR-0212
    /// item 2: an accepted confirmation carries `boot_cancel_minimum_disclosed` only when the shown
    /// fee still applies, whatever the path.
    /// 08-27 (WR-02): the exact intent is journalled to the durable End outbox
    /// (`EndDelivery::WaitingRelease`, `<session>.waiting-release`) before the first POST and
    /// replayed by the account-fenced drain across an app restart until the server confirms it.
    Q_INVOKABLE void releaseHeldWait(const QString& shownSessionId, const QString& shownStartPath,
                                     int shownMinutes, bool shownNoLimit,
                                     const QString& shownBillingFrom, bool shownFeeApplies);

    /// V-WAKE (ADR-0083 decision 3): the platform network came back. A wake-up hint only - never a
    /// connectivity gate. Public so a test can drive it without a platform backend.
    Q_INVOKABLE void onNetworkBack();

    /// `Try now` on Home/offline: wake the live-updates stream, read the wallet, retry the fallback
    /// read and any unconfirmed End. Since 04-30 T7 the wallet read is what ends the offline notice
    /// when the stream is already up, so it does not need an answer from elsewhere.
    Q_INVOKABLE void retryNow();

    /// Test seam: the jitter source for the reconnect/outbox backoff (defaults to 0-20% random).
    void setReconnectJitterProvider(std::function<double()> provider);

    /// Test seam: point the durable End outbox at a temporary directory.
    void setEndOutboxDirectory(const QString& directory);
    /// Test hook: put the held PC on Home exactly as an account frame would (ADR-0187 AD-3).
    void setReturnHoldForTests(const ReturnHoldInfo& hold) { applyReturnHold(hold); }

    /// Test seam: point the per-Play evidence journal (ADR-0105) at a temporary directory.
    void setEvidenceJournalDirectory(const QString& directory);

    /// Test seam: the length of one quality-sampler window, so a test sees full empty windows in
    /// milliseconds instead of minutes. Set before the stream starts.
    void setSamplerWindowMsForTests(int windowMs);

    /// Test seams for the stream record (T054): the length of one `stream_minute` window, and the
    /// rig endpoint the drop check dials (production reads it from the pairing controller).
    void setStreamRecordMinuteMsForTests(qint64 minuteMs);
    void setRigEndpointForTests(const QString& host, int port);

    /// C-ENDING: is an End saved on disk for the signed-in account?
    bool hasSavedEnd() const;
    /// 08-62 (I6-1): is a strict-Cancel record saved on disk for the signed-in account whose
    /// session is not the attached one? The attached session's own Cancel never holds Play: its
    /// End settles that session first. Play waits for another session's saved Cancel as it waits
    /// for a saved End.
    bool hasSavedCancelOtherThanAttached() const;
    /// The in-memory (undurable) End intent for the signed-in account, if any (test seam).
    bool hasUnconfirmedEndForAccount() const;

    /// The one sign-in (`POST /api/auth/login`, A-ID, `screens.md` §22): the field's raw text and the
    /// password, for a phone and an email alike. The identifier is sent as typed (only surrounding
    /// space is dropped), together with `region`, the ISO code of the country picked in the field;
    /// this client never builds E.164 or a doubled dial code - the server canonicalises a
    /// phone-shaped identifier with that region and treats anything else as an email. SeatHub never
    /// creates an account, and there is no code step. On success the credential is stored and the
    /// client lands on Home; on refusal the server's own sentence and reference come back through
    /// `passwordSignInRejected`, flagged when the refusal is `NO_ACCOUNT`. The password lives for the
    /// length of the request: it is not stored, not kept by this object and not logged.
    Q_INVOKABLE void signInWithPassword(const QString& identifier, const QString& password,
                                        const QString& region = QString());

    /// The website address for `target` (`signup`, `reset`, `topup` or `home`, the origin itself that
    /// the profile's `Open the website` link opens), or an empty string for anything else. QML never builds an address itself; these come from `web_origin.h`, carry no
    /// parameters and so can never carry a credential.
    Q_INVOKABLE QString websiteUrl(const QString& target) const;

    /// Opens `websiteUrl(target)` in the customer's browser. False (and nothing opened) for an
    /// unknown target.
    Q_INVOKABLE bool openWebsite(const QString& target);

    /// Opens the website's top-up page (`/topup`) in the customer's browser: the menu's `Top up` and
    /// Home's quiet top-up control (CUST-07). A named call so no view has to spell a target, and no
    /// view ever holds an address; the page carries nothing about the customer (D-07, D-08).
    Q_INVOKABLE bool openTopUp();

    /// Replaces what opens an address (the default is the desktop's browser). A test uses this so
    /// it can see what would have been opened without launching one.
    void setUrlOpener(std::function<bool(const QUrl&)> opener) { m_urlOpener = std::move(opener); }

    /// Test seam: overrides `kAccountFallbackMs` (10 s, L5, `timing.md`) for the paused-fallback
    /// read's own repeating interval.
    void setAccountFallbackMs(int milliseconds);
    /// Test seam: the wait after the first engine's control-stage failure and the bound on the
    /// second start's search, in milliseconds.
    void setSecondStartWaitsMs(int waitMs, int boundMs);
    /// Test seam: how long an End question the app opened or kept waits for an answer.
    void setEndQuestionAnswerMs(int milliseconds);

    /// Test seam: how long the kept PC is looked for and given back after an unanswered question.
    void setWalkAwayWindowMs(int milliseconds);

    /// Launch (CUST-08, D-06): reads the stored credential, confirms it with `GET /api/me`, and
    /// opens on Home. Called once by main.qml; further calls are ignored.
    ///
    ///   * no credential on disk               -> signed_out
    ///   * the control plane says 401          -> the store is cleared, signed_out
    ///   * the control plane cannot be reached -> the customer stays signed in: Home, in its
    ///                                            offline state. A lost network never signs anyone
    ///                                            out.
    ///   * confirmed                           -> the identity is filled from the account, Home,
    ///                                            and the balance is read.
    ///
    /// Before it reads anything it runs `TokenStore::recoverAtStartup()`, so a credential written by
    /// 0.1.4 or parked by an update is in the access slot by then (WINDOWS #22). The log records
    /// that a credential was found, never its bytes.
    Q_INVOKABLE void restoreSession();

    /// Reads `GET /api/wallet` and updates `balanceMinutes` / `balanceText` / `balanceStale`. Runs
    /// itself on every return to Home; exposed so a view can refresh it too.
    Q_INVOKABLE void refreshBalance();

    /// Reads `GET /api/content` once and updates the public content above. Home calls it on entry and
    /// when it regains focus; there is no timer and no poll. A failed read clears every shown value
    /// (nothing stale is left looking current) and changes nothing else: Play stays as it was.
    Q_INVOKABLE void refreshPublicContent();

    /// Revokes the credential on the server (`POST /api/auth/logout`), deletes it locally
    /// whatever that reply is, and returns to the signed-out view. The local deletion never waits
    /// on the server: an offline sign-out still leaves nothing on this machine. Only the customer's
    /// own press (`byCustomer`) says `Signed out`.
    Q_INVOKABLE void signOut(bool byCustomer = true);

    /// Leaves the error state for the home view.
    Q_INVOKABLE void dismissError();

    /// ErrorScreen's retry (audit F21). Clears the failure and re-runs the step that failed:
    /// Play when there is an identity to play with, the sign-in screen when there is not.
    Q_INVOKABLE void retry();

    /// Shows the Settings page (a view inside the home state).
    Q_INVOKABLE void openSettings();

    /// Returns to the home view.
    Q_INVOKABLE void closeSettings();

    /// Shows the profile (a view inside the home state, like Settings). Reads the identity and the two
    /// totals afresh and forgets whatever the three lists held, so each opens on its first page and
    /// nothing from an earlier visit is shown as current. The lists themselves are not asked for here:
    /// the view asks for the one it shows and the others wait until their tab is opened.
    Q_INVOKABLE void openProfile();

    /// Returns to the home view, and forgets the lists (they are the customer's own history and are
    /// not kept while nobody is looking at it).
    Q_INVOKABLE void closeProfile();

    /// `list` is "sessions", "credit" or "topups". Each of the four calls below is a no-op for any
    /// other name.
    ///
    /// Asks for the list's first page, once: a list already asked for, loading, loaded or failed is
    /// left as it is (`reloadList` is how a failed one starts again).
    Q_INVOKABLE void loadFirstPage(const QString& list);

    /// Asks for the list's next page when the server said there is one and no request is in flight;
    /// otherwise does nothing (the view calls this every time it reaches the end of the list).
    Q_INVOKABLE void loadNextPage(const QString& list);

    /// Forgets the list and asks for its first page again: the list's `Try again`.
    Q_INVOKABLE void reloadList(const QString& list);

    /// `Try again` on the totals and on the identity rows: each is read again on its own.
    Q_INVOKABLE void reloadTotals();
    Q_INVOKABLE void reloadAccount();

    /// Attach a control-plane session to this client: the real path, as opposed to the tracer's
    /// stubbed stage sequence. Attaches the session id, starts liveness (D-11) and runs silent
    /// pairing; the session's own channel is NOT opened here (the control plane serves no such
    /// route - ADR-0055). Applies no quality override (A-68/D-06 reversal, 06.6-19) - the
    /// customer's saved Settings are the only decider of stream quality.
    ///
    /// The access token must already have been set on the control-plane client by a successful
    /// sign-in. Nothing here reads it, returns it, or logs it.
    Q_INVOKABLE void beginSession(const QString& sessionId);

    /// True once `beginSession()` has attached a real control-plane session. Public because
    /// `main.qml`'s close guard calls it (CUST-22 / ADR-0176 R4 F2): QML cannot call a private
    /// invokable, and `QMetaObject::invokeMethod` in C++ tests cannot catch that.
    Q_INVOKABLE bool inControlPlaneSession() const;

    /// Reads the host agent's config file the customer picked (the file the Node Agent writes,
    /// `%ProgramData%\SeatHub\node-agent.json`) and reports what may be shown: the file's absolute
    /// path and the agent token in masked form.
    ///
    /// The token itself never crosses this boundary - see `agent_config.h`. A file that is missing,
    /// unreadable or carries no token is reported as an ordinary value (`ok: false`) and logged for
    /// support; it is never raised as a session failure, because the customer chose the file and
    /// nothing about the session depends on it.
    Q_INVOKABLE QVariantMap readAgentConfigFile(const QUrl& fileUrl);

    /// The DPAPI-backed credential store. Exposed for teardown's benefit and for `signOut()`;
    /// its contents are never a property.
    TokenStore* credentialStore() const { return m_tokenStore; }

signals:
    void appStateChanged();
    void reconnectStopRectChanged();
    void reconnectStopFocusedChanged();
    void reconnectStopScaleOverrideChanged();
    void stageTextChanged();
    void queuePlaceTextChanged();
    void connectStageChanged();
    void connectFailedChanged();
    void failureChanged();
    void identityChanged();
    void inSettingsChanged();
    void billingChanged();
    void sessionWarningChanged();
    void homeStatusChanged();
    void cancelUnconfirmedChanged();
    void returnHoldChanged();
    void connectingFromHoldChanged();
    void endReasonTextChanged();
    void outcomeExtrasChanged();
    void returnOverLimitChanged();
    void accountWaitingChanged();
    void accountUnfinishedChanged();
    void contactChanged();
    void blockedChanged();
    void signInRefusalCodeChanged();
    /// A short line the window shows for a moment.
    void toastRequested(const QString& text);
    void publicContentChanged();
    void publicContentStatusChanged();
    void engineEndMessageChanged();
    void balanceChanged();
    void signedInChanged();
    void liveUpdatesPausedChanged();
    void signedOutNoticeChanged();
    void diagnosticsNoticePendingChanged();
    void retryBusyChanged();
    void liveRetrySecondsChanged();
    // 3.59.0/ADR-0203 AD-8: the route the Play took and the seat the customer kept.
    void startPathChanged();
    // ADR-0211 item 4a: RentaPC's own pairing completed for the attached attempt.
    void renterPairedChanged();
    // 3.68.0/ADR-0212 item 2: the effective per-Play Cancel-minimum fact changed.
    void cancelMinimumAppliesChanged();
    // 08-17 / B7: the attached attempt changed.
    void sessionIdChanged();
    void seatHoldChanged();
    void heldWaitChanged();
    // 08-62 (W-1): the held-seat release was refused because the fee now applies though the
    // popup showed none; the view reopens its End hold popup with the current seat.
    void heldWaitFeeAppeared();
    void inProfileChanged();
    void totalsChanged();
    void accountStatusChanged();

    /// The sign-in was refused, locally or by the server. `message` is the sentence to show (the
    /// server's own, verbatim, or the offline or field-level one from the copy deck); `reference`
    /// is the ADR-0008 code when the server gave one. `noAccount` is true when the server answered
    /// that no account uses that email or phone (`NO_ACCOUNT`, C-SIGNIN): the screen then also
    /// offers `Create an account on the website`.
    void passwordSignInRejected(const QString& message, const QString& reference,
                                bool noAccount = false);

    /// The sign-in succeeded; the credential is stored and Home is next.
    void passwordSignInAccepted();

private slots:
    void handleStageStarting(const QString& stage);
    void handleStageFailed(const QString& stage, int errorCode, const QString& failingPorts);
    void handleConnectionStarted();
    void handleDisplayLaunchError(const QString& text);
    void handleDisplayLaunchWarning(const QString& text);
    void handleQuitStarting();
    void handleSessionFinished(int portTestResult);
    void handleReadyForDeletion();

    // The control plane's session channel (`/ws/session/{session_id}`).
    void handleSessionState(const SessionInfo& session);

    /// The account push channel's own `account.state` frame (06.4, ADR-0067, D-01): sets the
    /// balance exactly as a successful `refreshBalance()` answer does, and - when the profile is
    /// open and the open top-up notice changed - reloads the Top-ups list and the totals.
    void handleAccountState(const AccountStateInfo& account);

    /// The account push channel's own `session.state` frame (06.4, ADR-0067): wakes the pairing
    /// poll for the session currently being connected (`PairingController::pollNow`), so it does
    /// not wait out its own interval. The poll stays running as the fallback and the source of
    /// truth; this frame is never applied to any other state - `handleSessionState()` is.
    void handleSseSessionState(const SessionInfo& session);
    /// ADR-0190 AD-2/AD-3 (HUB-03/HUB-04): one customer control RentaHub sent, re-emitted on this
    /// customer's own live session topic. Acted on only when the frame's `session_id` is the attempt
    /// currently attached, and only once per command id (11 s); `end_question` opens the existing end
    /// question and sends no key, the other four push the engine's own shortcut combo.
    void handleSseSessionCommand(const SessionCommandInfo& command);
    /// `SseClient::pausedChanged` (D-04, D-06, L5): starts or stops the 10 s fallback read.
    void handleSsePaused(bool paused);
    /// `SseClient::liveUpdatesLostChanged` (R7): shows or hides the live-updates indicator.
    void handleSseLiveUpdatesLost(bool lost);
    /// V-COUNTDOWN: the SSE client's own reconnect schedule changed (published on the network
    /// thread, delivered queued) - cache it and republish the surfaces' countdowns.
    void handleSseRetrySeconds(int seconds);
    /// `SseClient::revoked` (`stream.closing {reason: "revoked"}`, or a 401/403 on the stream
    /// request itself): the D-07 signed-out sequence, deferred while the stream is running.
    void handleSseRevoked();

    void handleSessionBilling(const QString& sessionId, int minutesBilled, int balanceMinutes,
                              int minuteIndex);
    void handleSessionWarning(const QString& sessionId, const QString& warning,
                              const QString& deadlineAt);

    /// D-17/Plan 15: the tee's `StatsWatcher` parsed the end-of-stream "Global video stats"
    /// block. Held here with the session it belongs to (`m_sessionId`, still the ending
    /// session's at this point - Pitfall 7) until `handleTeardownCompleted()` posts it once.
    void handleVideoStatsParsed(VideoStats stats);

    /// T073: the engine printed its "Video stream is" or "Video bitrate" line for the attached Play.
    void handleStreamStartObserved(StreamStartContext observed);

    /// T073: the account the pending quality report is bound to. Returns false when the report was
    /// composed before sign-in finished and the auth epoch has since moved on, in which case there
    /// is no account to tag it with.
    bool resolvePendingQualityAccount(QString* accountId) const;

    // D-33: the only locally enforced end. Liveness failure is not one (see `onLivenessWarning`).
    void handleHorizonReached();
    void onLivenessWarning();
    /// The session a liveness report was answered with, while a picture is up or being reconnected.
    void handleLivenessAnswer(const SessionInfo& session);
    /// `finalSession` is the terminal read teardown ended on: the source of the end reason Home shows.
    /// `sessionId` is the session the teardown ran for. One that is no longer the attached session
    /// is a late step of an ended session and acts on nothing (UD-04 R06). `token` is the End intent
    /// the controller observed; only a live token retires that intent's record here.
    void handleTeardownCompleted(const SessionInfo& finalSession, const QString& sessionId,
                                 quint64 token = 0);
    void handleTeardownFailed(const SeatHubFailure& failure, const QString& sessionId,
                              quint64 token = 0);
    /// CR-06/B3: every terminal effect of an attached End once teardown proved the session over -
    /// detach, quality, end text, telemetry, and Home/Play follow-up. A record still owed keeps
    /// Home ending and Try again waiting; the drain continues it when the last one resolves.
    void finishAttachedEnd(const SessionInfo& finalSession, const QString& sessionId,
                           quint64 token);
    /// B3: flips Home ready when nothing is owed and continues a waiting Try again exactly once.
    void continueEndOutboxFollowUp(const QString& accountId, quint64 epoch);
    void handlePairingCompleted(const QString& clientUuid);
    void handlePairingFailed(const SeatHubFailure& failure);

    /// The control plane authorized the session. No quality profile is applied (A-68, D-06
    /// reversal: the customer's saved Settings are the only decider of stream quality) - this
    /// slot only advances the liveness stage to "pairing" (D-11). The signal itself carries no
    /// argument once nothing reads one (`PairingController::authorizationGranted()`).
    void handleAuthorizationGranted();

    /// The host the handshake paired with, emitted by `ProductionPairingSeam` on its success path
    /// only, tagged with the session id it paired for (06.6-18/T-06.6-52). A `sessionId` that no
    /// longer matches the attached session - superseded by a fresh Play or Try again while this
    /// handshake was still in flight - or that matches but whose session has already ended -
    /// Cancel before the engine attaches one, which never changes `m_sessionId` - is dropped before
    /// anything else runs: no engine is built and no stream starts for the wrong or cancelled
    /// session. Otherwise builds the engine session from the host and attaches it, so that by the
    /// time `handlePairingCompleted` runs there is something for `start()` to drive.
    ///
    /// Queued, not direct: the seam lives on the network thread and this slot builds a Qt object
    /// tree that belongs to the facade's thread.
    void handleHostResolved(const QString& sessionId, const PairedHostPtr& host);

    /// One of the profile's reads was answered 401: the credential is no longer valid. Cleared, and
    /// the customer lands on sign-in (`screens.md` §27), exactly as a sign-out that could not reach
    /// the server does.
    void handleCredentialRefused();

    void handleTeardownEndAnswered(const QString& sessionId, quint64 token, int statusCode,
                                   int kind, const QString& state);
    /// Schedule exactly one same-attempt re-ask after the native dialog's `WM_NCDESTROY` has
    /// cleared its state. A closed question never returns `Opened`; a fresh answer on `/end`
    /// carries the active confirmation.
    void scheduleEndReask();
    void requestDeferredEndReask();

private:
    void setAppState(const QString& state);
    void setStageText(const QString& text);
    /// CUST-21/ADR-0171: the place from the latest answer, both languages at once; 0 clears both.
    /// Only a place of at least 1 is ever formatted, so "0" is never a line.
    void setQueuePlace(int place);
    /// Moves the highest connecting stage forward to `stage` (1 to 3). A stage at or below the one
    /// already reached, or any move once connecting has stopped, changes nothing and says nothing:
    /// a late reply carrying an earlier state must not move the stepper back, and two states seen in
    /// one tick land on the later stage without the earlier one being shown twice.
    void advanceConnectStage(int stage);
    /// Forgets the stages: a session is starting.
    void resetConnecting();
    /// Forgets a stall (the customer left the stalled view, or a session is starting). Says so only
    /// when there was one.
    void clearStall();
    /// Connecting stopped. Keeps the app state, keeps the stage that was active as the one to mark
    /// failed, and fills the two texts the view prints. `endReason` is the server's, when it gave one;
    /// `minutesBilled` is the server's own count for it. A failure the server gave no reason for
    /// falls back to `failure`'s own sentence, and to the generic one when that is empty too.
    void raiseConnectFailure(const SeatHubFailure& failure, const QString& endReason = QString(),
                             int minutesBilled = 0);
    /// True while the customer is looking at the connecting view for a control-plane session: the
    /// only time a failure becomes a stall rather than the error view.
    bool connectingSession() const;
    void setHomeStatus(const QString& status);
    /// 04-30 T7 (Finding 1): the first successful control-plane answer after a loss ends the
    /// offline notice. Only `kHomeOffline` is replaced, so a reachable answer never overwrites
    /// `ending`, `previous_ending`, `checking`, `refused` or `busy`.
    void clearOfflineHomeStatus();
    void setPublicContentStatus(const QString& status);
    void applyPublicContentResult(quint64 read, quint64 epoch, const ControlPlaneResult& result);
    /// V-OUTBOX (L06): show Home's ending state while an End is saved but unconfirmed.
    void recomputeRetrySeconds();
    void updateHomeStatusForEndOutbox();
    /// V-OUTBOX: the End intent kept in memory when the disk record could not be written. It is not
    /// crash-durable and is never presented as such; it only stops Play from allocating while the
    /// server may still hold the session, and it is dropped by the same 2xx/404 answer that drops a
    /// durable record (or by the session's own terminal teardown result).
    void rememberUnconfirmedEnd(const QString& sessionId, bool failed, const EndReport& report,
                                EndDelivery delivery = EndDelivery::Legacy);
    /// Remember the exact intent the teardown is about to send: the `Entry` returned by the write
    /// (or the exact entry selected for replay), its account and auth epoch. A delayed answer
    /// retires only this intent. Passing no entry records the volatile intent only (failed save).
    void captureSentEndIntent(const QString& sessionId, EndDelivery delivery,
                              const EndOutbox::Entry* exact = nullptr);
    /// Tries to make the in-memory intent durable again (a repaired directory or a network return).
    /// Returns true once a record exists on disk.
    bool persistUnconfirmedEnd();
    void clearUnconfirmedEnd(const QString& sessionId);
    /// Reply-driven clear: only the volatile intent with this same route, account and auth generation
    /// may be released, so a newer unsaved answer survives. Terminal cleanup keeps the session-only
    /// form.
    void clearUnconfirmedEndForIntent(const QString& sessionId, EndDelivery delivery,
                                      const QString& accountId, quint64 authEpoch);
    /// Which consumer produced an End answer: the teardown controller's own POST (`Controller`,
    /// which verifies on Accepted) or the outbox drain / owned read (`Drain`, which must start the
    /// observation itself). One handler owns every terminal effect of one intent.
    enum class EndAnswerOrigin { Controller, Drain, OwnedRead };
    /// Resolve exactly one End intent (`token`) with `kind`. Accepted retires the sent bytes, clears
    /// the matching volatile intent and, for an attached guarded End, stops once and - when the
    /// drain owns the answer - starts the controller's observation. Conflict retires, releases the
    /// claim and busy wait, and schedules exactly one same-attempt re-ask. NotFound keeps the record.
    /// `finalSession` is the owned read's own body when it proved the session terminal (or ENDING);
    /// a null body with Accepted is the canonical missing answer. `accountCurrent` is false when
    /// the drain's captured account/epoch no longer matches the signed-in one: the bytes may still
    /// retire, but no view or account read follows.
    void resolveEndAnswer(EndAnswerOrigin origin, quint64 token, const QString& sessionId,
                          EndDelivery delivery, EndAnswerKind kind, const QString& state,
                          const EndOutbox::Entry* sentEntry,
                          const SessionInfo* finalSession = nullptr,
                          const QHash<QString, quint64>* siblingOwners = nullptr,
                          bool accountCurrent = true);
    /// 08-27 T2 (WR-02): a recovered waiting seat's release answer that is not acceptance keeps
    /// the `.waiting-release` record queued for retry and shows the seat with its error sentence and
    /// reference (busy cleared) while it still names `sessionId`.
    void showWaitingReleaseUnconfirmed(const QString& sessionId, const QString& error,
                                       const QString& reference, bool accountCurrent);
    /// The process-local owner of one drain entry at the moment it is sent: the intent token that
    /// last wrote or claimed this exact disk path, the live token for a volatile (unsaved) intent,
    /// or 0 for a record this process does not own (a restart replay).
    quint64 endOutboxSendToken(const EndOutbox::Entry& entry) const;
    /// True when the reply that carried `sendToken` may still retire these bytes. A newer intent
    /// that rewrote the same path - even with identical bytes - makes it false; a detached record
    /// (no live owner) keeps byte-matched retirement, which is all a recovered record has.
    bool endOutboxReplyOwnsEntry(const EndOutbox::Entry& entry, quint64 sendToken) const;
    /// Retire exactly the bytes this reply answered. A failed disk removal (a held sibling, a
    /// locked file) is remembered for cleanup on the existing pace, never re-sent. When
    /// `siblingOwners` is given, a superseded sibling is removed only while its path still maps to
    /// the owner snapshotted when the intent was sent; a sibling rewritten under a newer intent is
    /// left to that intent.
    bool retireOwnedEndEntry(const EndOutbox::Entry& entry, quint64 sendToken,
                             const QHash<QString, quint64>* siblingOwners = nullptr);
    /// CR-07: the same entry with any superseded sibling dropped whose path owner no longer
    /// matches the snapshot taken when the intent was sent. A null snapshot changes nothing.
    EndOutbox::Entry endEntryWithOwnedSiblings(
        const EndOutbox::Entry& entry,
        const QHash<QString, quint64>* siblingOwners) const;
    /// CR-05: the captured predecessor is still the exact file this process may retire - same
    /// account, same path, same bytes and same path owner as the capture.
    bool capturedEndPredecessorMatchesDisk(const QString& accountId);
    /// Retry the removals that failed after their reply already resolved the intent. Returns true
    /// when at least one record was removed by this call.
    bool retryPendingEndCleanup();
    bool hasUnconfirmedEnd(const QString& sessionId) const;
    /// V-OUTBOX (V42): re-send every saved End for the signed-in account; drop on 2xx/404.
    void drainEndOutbox();
    /// ADR-0187 AD-1: replay the strict-Cancel journal. Called from the same places as the End
    /// drain; only a confirmation or a 409 removes the record, never a hold release and never `/end`.
    void drainCancelOutbox();
    /// 08-17 / B7: the one strict-Cancel journal-and-send path shared by `cancelConnecting()` and
    /// `confirmBootCancel()`; only the validated boot confirmation passes the marker as true.
    void sendStrictCancel(QWindow* owner, const QString& sessionId, bool bootCancelMinimumDisclosed);
    /// What the attached attempt does with a `Confirmed` or `CancelLostToActive` answer, whether it
    /// answered the button's own Cancel or the outbox's repeat of it. It acts once: after a
    /// confirmation every later answer for the same attempt changes nothing.
    void applyStrictCancelAnswer(QWindow* owner, const QString& sessionId,
                                 ControlPlaneClient::CancelOutcome outcome);
    /// ADR-0187: apply one account frame's hold (from SSE or the fallback GET) and emit only on a
    /// change. Empty `holdId` clears the hold, which is how an ended or expired hold leaves Home.
    void applyReturnHold(const ReturnHoldInfo& hold);
    /// `hold-resume:{hold}:{client}` for one Resume press. In memory only (CR-01).
    QString resumeIdempotencyKey(const QString& holdId);
    /// The Resume refusal sentence and state. Never touches the Play path.
    void resumeRefused(const QString& sentence);
    /// V-OUTBOX (V42): 1 s doubling with jitter to a 10 s cap.
    void scheduleEndOutboxRetry();

    /// ADR-0105: open the Play's evidence capsule (also records the clock-skew bucket), close it
    /// at the Play's end, record one closed entry, and send what is waiting. None of them blocks
    /// Play, a stream or teardown, and none shows anything to the customer.
    void openEvidenceJournal(const QString& sessionId);
    void closeEvidenceJournal();
    void recordEvidence(const QJsonObject& entry);
    /// M002 T012: stamp the server clock on a dialled attempt, write its `attempt_record` line and
    /// record its `attempt` entry. A refused attempt arrives already stamped and logged.
    void noteAttemptRecord(AttemptRecord record);
    /// Callable from the main thread or the network thread. At most one send per capsule at a time.
    void deliverEvidence();
    /// Network thread: a full 60 s window ended with no samples and no drops.
    void noteEmptyWindow(qint64 windowMs);
    /// Network thread: a non-empty roll-up follows; the pending stall (if any) is recorded now.
    /// Returns true when an entry was recorded.
    bool flushPendingStall();
    /// Record the network timeline entry for the current QNetworkInformation state.
    void noteNetworkChange();
    /// ADR-0066 decision 9 / V42: the jittered delay for `baseMs` (up to 20%).
    int jitteredReconnectDelay(int baseMs) const;
    double reconnectJitter() const;
    void setEndReasonText(const QString& text, const QString& endReason = QString());
    /// 06-07: the server said this return got no time back. Rewrites a failure already shown.
    void noteReturnOverLimit(const QString& endReference);
    void clearReturnOverLimit();
    /// The reference the over-limit sentence and its chat message carry, or empty.
    QString returnOverLimitReference() const;
    /// The Arabic line and the support control for `endReason`. `arabicOverride`, when given, is
    /// used instead of the table lookup - the `PLAY_COOLDOWN` sentence needs the server's own
    /// English and how long, which that reason does not know on its own.
    void setOutcomeExtras(const QString& endReason,
                          const QString& arabicOverride = QString());
    void setEngineEndMessage(const QString& text);
    void raiseFailure(const SeatHubFailure& failure);
    void clearFailure();
    void setInSettings(bool inSettings);
    void setInProfile(bool inProfile);
    /// The list named `list` ("sessions", "credit", "topups"), or null for any other name.
    CustomerListModel* listNamed(const QString& list) const;
    /// Forgets the three lists and the totals. The account itself stays: it is the signed-in
    /// customer's identity, and only sign-out clears it.
    void resetProfileData();
    void readTotals();
    void readAccount();
    /// True when Play or Resume must wait: the account is not known yet and a saved End or Cancel
    /// may belong to it. Reads the account and shows Home's ending state until that read answers.
    bool waitForAccountBeforeStart();
    /// The account read `waitForAccountBeforeStart()` was waiting for has answered: Home is ready
    /// again, or stays ending while this account still has something unanswered.
    void settleAccountWait();
    /// An End given before the account was known takes the account of the same sign-in.
    void adoptUnownedEnd();
    /// L5, D-06: the 10 s fallback `GET /api/account-state` read while the account push channel
    /// is paused. Its own 401 starts the D-07 signed-out sequence (`timing.md` L9), never an
    /// immediate sign-out.
    void fetchAccountStateFallback();
    void noteStepOutcome(const QString& step, const QString& outcome,
                         const QString& failureClass, qint64 elapsedMs, int attempt = 0,
                         const QString& endReason = {});
    void finishPlay(const QString& exitPath, const QString& outcome,
                    const QString& lastStep = {}, const QString& failureClass = {});
    /// The D-07 signed-out sequence, started by `handleSseRevoked()`, the fallback read's own
    /// 401, or a running stream's end applying a deferred one (`m_pendingSignedOutNotice`, Phase 3
    /// D-33). It asks `GET /api/me` once why: a blocked account gets its own screen, every other
    /// answer the notice, which stays until its button is pressed.
    void startSignedOutSequence();
    /// True when a stream, a reconnect or a second start is running: the sign-out is remembered
    /// (`m_pendingSignedOutNotice`) and the sequence runs again at its end.
    bool deferSignOutToThePicturesEnd();
    /// True for a 403 `account_blocked` answer, which it takes over: sign out and show the
    /// `blocked` state, or, while a picture runs, after it.
    bool handleBlockedAccount(const ControlPlaneResult& result);
    void updateAccountUnfinished();
    void setSignInRefusalCode(const QString& code);
    void clearBlocked();
    /// `signOut()` and a successful sign-in (`adoptSignIn()`): clears
    /// `signedOutNotice`/`m_pendingSignedOutNotice`, so a manual sign-out or a fresh sign-in during
    /// the wait never lets a second sign-out follow.
    void clearSignedOutNotice();
    /// The one writer of `m_signedIn`, so `signedInChanged()` can never be missed.
    void setSignedIn(bool signedIn);
    void updateDiagnosticsNotice();
    /// The one writer of `m_sessionId`, and of whether that session has ended.
    void setAttachedSession(const QString& sessionId);
    void setAttachedSessionEnded(bool ended);
    /// ADR-0211 item 4a: the one writer of `m_renterPaired`, so `renterPairedChanged()` can never
    /// be missed.
    void setRenterPaired(bool paired);
    /// 3.68.0/ADR-0212 item 2: the one writer of `m_startPath`, also emitting
    /// `cancelMinimumAppliesChanged()` when the unknown fallback follows the path.
    void setStartPath(const QString& path);
    /// 3.68.0/ADR-0212 item 2: the one writer of `m_hasCancelMinimumApplies` and
    /// `m_cancelMinimumApplies`; `hasValue` false returns the fact to the `boot` fallback.
    void setCancelMinimumAppliesState(bool hasValue, bool applies);
    /// CR-01/WR-01: stop the cancelled attempt's engine at most once, whether the stop is reached
    /// from a stream start or from the `/cancel` answer. No-op when no engine is active.
    void interruptCancelledEngine();
    /// An `EndReport` for the attempt now running. It carries `customerQuit` when the customer
    /// deliberately quit this attempt, so no path that fills in a failure can report that quit as
    /// one (UD-04 O01).
    EndReport newEndReport() const;
    /// CUST-22 / ADR-0176: the customer's one answer for this attempt's End - `hold: true` (Hold for
    /// 5 minutes) or `hold: false` (Stop now). Reachable only from this object's own slots; the
    /// engine adapter's `endChoiceAnswered` reaches `handleEndChoiceAnswered()` below.
    void adoptEndChoice(const EndChoiceAnswer& answer);
    /// The one answer handler: records the answer, claims the attempt, writes the End to the outbox
    /// and starts its first POST before the local stream is stopped.
    void handleEndChoiceAnswered(const EndChoiceAnswer& answer);
    /// TeardownController's post-dispatch handoff: the End POST has been issued on the network
    /// thread, so the local stream may stop now.
    void handleEndDispatched(const QString& sessionId, quint64 token);
    /// The claim/save/dispatch half of `handleEndChoiceAnswered()`, idempotent per attempt.
    void dispatchCustomerEnd();
    /// 08-09 (H11): the one body of `requestEndChoice()`. `serverConfirmedActive` is the server's own
    /// word that this session is ACTIVE - what `CancelLostToActive` means - so the question draws the
    /// active-stream cost line even while this client is still connecting. False uses the local
    /// stream-start fact (`m_streamStarted`) alone.
    /// `first` is set only on a second asking (`askEndAgain()`): the newly opened question starts
    /// with it ticked.
    bool askEndChoice(QWindow* owner, bool serverConfirmedActive,
                      const EndChoiceAnswer* first = nullptr);
    /// Asks the question a second time, starting with the customer's first answer `first`.
    void askEndAgain(QWindow* owner, const EndChoiceAnswer& first);
    /// Marks this attempt as the customer's own quit before any report is built (ADR-0170: a
    /// deliberate End is never a failed one). Shared by `interrupt()` and the dialog answer.
    void markCustomerDeliberateEnd();
    /// Reconnects the answer signal whenever the lifecycle attaches an engine (production and
    /// tests both attach through `SessionLifecycle`).
    void onUpstreamSessionChanged();
    /// True when the end now being reported is the customer's own quit: a Cancel or End session
    /// press, or the in-stream quit shortcut. The shortcut is the engine ending the stream
    /// gracefully on its own: the stream had started, the engine named no failure for this
    /// attempt, and the connection was not terminated from the other side (no termination code).
    bool endIsCustomerQuit() const;
    /// ADR-0096: what this attempt observed about how it ended, as `deriveEndPresentation()` takes
    /// it. Read-only and passive: it feeds the neutral `CUSTOMER_ENDED` sentence and the
    /// `play.summary` diagnostics, never the End request.
    EndEvidence currentEndEvidence() const;
    /// The sentence for an end reason; a `CUSTOMER_ENDED` one is keyed by `currentEndEvidence()`.
    QString endSentence(const QString& endReason, int minutesBilled, bool styled = true) const;
    /// R06: true for a step that belongs to a session other than the one attached now: both are
    /// known and they differ. A step with no session id, or arriving with none attached, is not
    /// late. The caller drops it.
    bool isLateStepOfEndedSession(const QString& sessionId) const;
    /// The one writer of `m_retryBusy`.
    void setRetryBusy(bool busy);
    /// D-05/C2: the one pre-stream end path. Marks the attached session ended and, if this
    /// session's teardown has not already been claimed (the guard is per-session and shared with
    /// `handleReadyForDeletion()`), runs it with `failed` forwarded to `endSession()`. A no-op
    /// with no control-plane session attached (`inControlPlaneSession()` false) - there is
    /// nothing to end. Called by `handlePairingFailed()` and the no-engine branch of
    /// `handlePairingCompleted()`, both with `failed = true`, after their existing failure report
    /// and liveness stop and before the trace id is cleared - the failure report and the `/end`
    /// this queues are both marshalled onto the network thread in that order, so the server
    /// records the stage before the cancel (RESEARCH-FORK C2).
    void endAttachedSessionBeforeStream(bool failed);
    /// The pre-stream End that carries a report (`failed: true`): outbox write, ending state, then
    /// teardown - the in-stream End's own sequence, so a network blip is retried, not lost (E20).
    void endPreStreamSessionWithReport(const EndReport& report);

    /// The one claim of this session's End (`m_teardownGuard`). A successful claim also drops the
    /// reconnect's held-back mark and cancels a running try, before any outbox write or read.
    bool claimEnd();
    /// A started stream's engine has finished: if the connection was lost and nothing has ended
    /// the rental, save the End, show Reconnecting and look for the PC. False leaves the ordinary
    /// end to run.
    bool startReconnectIfLost();
    /// One atomic decision per reconnect run shared by picture, Stop, failure, expiry and End.
    bool abandonReconnectOutcome();
    bool commitReconnectPicture();
    bool reconnectReturnCommitted() const;
    static qint64 steadyNowMs();
    /// Arms the local stop at the control plane's `authorized_through`. That instant is on the
    /// server's clock, so what is left of it is measured there and then armed on this PC's clock,
    /// which may be wrong. A value that cannot be read leaves the stop as it was (D-33).
    void armHorizon(const QString& authorizedThrough);
    void noteServerGrace(const QDateTime& grace);
    qint64 remainingReconnectGraceMs() const;
    /// Stops the try (window timer, pairing reads, a built engine that never started).
    void cancelReconnect();
    /// The try is over without the stream: close the End question and finish the ended stream,
    /// sending the saved End unless one is already claimed.
    void finishLostStream();
    /// What follows a finished stream: leave the stream screens and send the one End.
    void finishEndedStream(bool engineEndedForThisAttempt);
    /// The replacement run supplied picture evidence: finish the return once, on the facade thread.
    void applyPictureReturn();
    /// The first positive picture sample of the replacement run, safe on the render thread.
    void noteReturnPictureOnAnyThread();
    /// Abandons a try that is inside the blocking engine start: records the stop, rejects any late
    /// success, interrupts the engine, and keeps the rental blocked until `readyForDeletion`.
    void abandonReconnectStartup();
    /// Called by the native input filter while the replacement start blocks the facade thread.
    void requestStopDuringStartup();
    bool startupStopArmed() const;
    bool startupInputBelongsToHostWindow(quintptr nativeHwnd) const;
    /// Clears a pending fresh session read before starting; false while the read is still out.
    bool reconnectReadAllowsStart();
    void vetoReconnectForServerState(bool terminalServerEnded, bool localExpired);
    bool reconnectExpired() const;
    /// Starts the try's pairing reads, if `id` is still the waiting try.
    void askForLostPc(quint64 id);
    /// The PC answered and proved itself: start the try's one new stream.
    void startFoundStream();
    /// How soon the PC is asked again when it answered under an open End question.
    static constexpr int kReconnectQuestionRecheckMs = 1000;
    /// Last-resort cap on one replacement engine start (plan's 30 s startup allowance).
    static constexpr int kReconnectStartupBoundMs = 30000;
    /// The wait after the first engine's control-stage failure and the bound on the second
    /// start's search (`timing.md`: the existing 30 s pairing clock).
    static constexpr int kSecondStartWaitMs = 3000;
    static constexpr int kSecondStartBoundMs = 30000;
    /// 06-07: an End question nobody answers ends the rental after this time.
    static constexpr int kEndQuestionAnswerMs = 60000;
    /// 06-07: the kept PC of an unanswered question is looked for and given back within this time.
    static constexpr int kWalkAwayWindowMs = 60000;
    /// An End without an answer keeps a PC this long at most (`holds.HOLD_CHARGE_CAP`).
    static constexpr int kKeptPcLongestSeconds = 300;
    void handleReconnectPairingCompleted(quint64 tag, const QString& clientUuid);
    void handleReconnectPairingFailed(quint64 tag, const SeatHubFailure& failure);


    /// D-05/C4/C7: shared by `retry()` and `start()` - a session still attached here that never
    /// streamed is ended first (idempotent if C2 already started it), with `retryBusy` held until
    /// the wait resolves, before a fresh Play goes out. Returns false (and starts nothing) with no
    /// session attached, or one that already streamed - the ordinary Play branch then asks for a
    /// new session and the server answers for one it still holds. Covers both Try again (a session that failed before streaming) and Play from Home
    /// (C7: the same session's earlier `/end` that could not reach the server offline) with the
    /// one sequence, so neither path can race the "one nonterminal session per customer" rule
    /// (409 `USER_HAS_NONTERMINAL_SESSION`, `openapi.yaml`).
    bool endAttachedSessionBeforePlay();
    /// Applies the answer to the launch-time `GET /api/me` (see `restoreSession()`).
    void applyRestoreResult(const ControlPlaneResult& result);
    /// Applies an answer to `GET /api/wallet`. `epoch` is the credential generation the read was
    /// issued under; an answer that arrives after a sign-out (or a different sign-in) is dropped.
    void applyWalletResult(quint64 epoch, const ControlPlaneResult& result);
    /// Takes a balance the liveness report's own wallet read produced during a stream (CUST-15).
    /// Delivered queued to this thread, so it lands whenever the stream is over; the HUD does not
    /// wait for it (`LivenessTimer::walletRead` reaches the HUD directly, on the network thread).
    void applyLiveBalance(qint64 minutes);
    /// Sets the three balance properties from a server balance and says so.
    void setBalance(qint64 minutes);
    /// Forgets the balance. Called at sign-out so the next customer never sees this one's.
    void resetBalance();
    /// Fills `m_identity` and `m_account` from a confirmed account. Also fills `m_accountId`
    /// (D-17, Plan 30), flushes any `m_untaggedQualityReports` entry still waiting on it (WR-06),
    /// and, once a token is present, drains the quality outbox. Called by `applyRestoreResult()`,
    /// by the profile's own reads, and by `adoptSignIn()`'s own `fetchMe` callback (04-30 T6), so
    /// an interactive sign-in settles `accountStatus()` at "ready" the same way a launch restore
    /// does instead of leaving it "loading" until a restart.
    void setAccount(const AccountInfo& account);
    /// Every account answer's `access_status` (empty = none sent) and the one writer of the flag.
    void applyAccessStatus(const QString& accessStatus);
    void setAccountWaiting(bool waiting);
    void adoptJournal();
    bool m_journalAdopted = false;
    /// D-17/Plan 30: resends every quality report this outbox is holding for `m_accountId`, once
    /// both it and an access token are known. A no-op otherwise (see `QualityOutbox::drain()`'s
    /// own no-op conditions, including one already in flight and a token generation an earlier
    /// call already saw refused with 401/403). CR-03: the account is captured at the moment this
    /// call starts and checked again before every send and every reply, so a sign-out (or a
    /// sign-in as someone else) mid-drain stops the loop rather than sending the rest of one
    /// account's reports under another's token.
    void drainQualityOutbox();
    /// CR-02: the report `handleVideoStatsParsed()` bound to `m_pendingQualitySessionId`, posted
    /// once and cleared - used by `handleTeardownCompleted()`, where a fresh attempt is worth
    /// making because teardown itself just succeeded. Falls back to the outbox exactly the way
    /// the original single-attempt path did: a `Retryable`/`AuthFailed` outcome is stored, and a
    /// `Refused` one is dropped with a WARN line. WR-06: one with no signed-in account to tag it
    /// with yet is held in `m_untaggedQualityReports` rather than dropped - see that member's own
    /// comment. A no-op when nothing is pending.
    ///
    /// R06 fence: a non-empty `onlyForSession` (the late-teardown paths pass the id of the teardown
    /// that finished) restricts this to the report bound to THAT session - a pending report that
    /// belongs to a newer attempt stays held for its own teardown and is neither posted nor stored
    /// by an older one's late step.
    void postOrStoreQualityReport(const QString& onlyForSession = QString());
    /// CR-02: the report `handleVideoStatsParsed()` bound to `m_pendingQualitySessionId`, written
    /// straight to the outbox with no further POST attempt - used by `handleTeardownFailed()`
    /// (the teardown POST itself already failed to reach the control plane, so attempting another
    /// one immediately is not worth it) and by `signOut()` (nothing is worth trying once the
    /// customer has already asked to leave). WR-06: with no account id yet, held the same way
    /// `postOrStoreQualityReport()` does. A no-op when nothing is pending. `onlyForSession` is the
    /// same R06 fence as above.
    void storeQualityReportToOutbox(const QString& onlyForSession = QString());
    /// ADR-0074 HI06: one checkpoint of the delivered stream time (`checkpointStreamTime()`), sent
    /// through the customer token to the app's own current session. Callable from any thread; the
    /// beat, the segment-closed hook and teardown all end here.
    void flushStreamTime();
    /// ADR-0074 HI06: resends the stream-time records a killed or offline run left, to the same
    /// session ids and the same account only, once both an account and a token are known. Same
    /// epoch discipline as `drainQualityOutbox()`: the account is captured when the call starts and
    /// checked again before every send and every reply.
    void drainStreamTimeOutbox();
    /// The folder the stream-time records live in: a subfolder of wherever `TokenStore` currently
    /// is, re-derived on every call like `qualityOutboxDirectory()`.
    QString streamTimeOutboxDirectory() const;
    /// WR-06: tags and stores every `m_untaggedQualityReports` entry whose epoch is still
    /// `m_authEpoch` - a report parsed before this sign-in's account id was known, now that it is.
    /// Called from `setAccount()`, which `adoptSignIn()`'s own `fetchMe` callback now goes
    /// through (04-30 T6), right after `m_accountId` is filled. A no-op with no account id or
    /// nothing held.
    void flushUntaggedQualityReports();
    /// WR-01: clears this Play's trace id, but only after any liveness report `reportFailure()`/
    /// `stop()` just queued onto `m_liveness`'s own (network) thread has actually run there -
    /// called from `handlePairingFailed()` and the start-refusal branch of
    /// `handlePairingCompleted()`, both of which call `reportFailure()`/`stop()` immediately
    /// before this. Those two re-invoke themselves onto the network thread because this handler
    /// runs on the facade thread (`LivenessTimer`'s own class comment); a plain, synchronous
    /// `ControlPlaneClient::clearTraceId()` right after them would very likely run BEFORE that
    /// queued failure report ever reaches `send()`, so the report - the one line that is supposed
    /// to say "SeatHub failed at pairing" (D-11) - would go out with no `traceparent` at all
    /// (the same "queue, then clear" race CR-02's own fix closed for the quality POST, on a
    /// different call site). The id is captured here, on the facade thread, and the clear itself
    /// is marshalled onto the control-plane's thread - which places it, in posting order, after
    /// the already-queued report/stop calls on that same thread's event queue - and only takes
    /// effect if the id is still the one captured here (`ControlPlaneClient::clearTraceIdIfEquals`):
    /// a plain queued clear with no comparison would otherwise wipe a DIFFERENT, newer Play's id
    /// if the customer hit "Try again" before this queued clear ran.
    void clearThisPlaysTraceIdAfterAnyQueuedLivenessReport();
    /// The subfolder of wherever `TokenStore` currently is that the quality outbox reads and
    /// writes - re-derived on every call rather than cached, so a test's `isolateStore()` (which
    /// runs after construction) still isolates this outbox with no test file of its own changed.
    QString qualityOutboxDirectory() const;
    /// The success tail both sign-in routes share: the credential goes to the access slot as a DPAPI
    /// blob, whatever 0.1.x left in its own slot is dropped, the control-plane client takes it, and
    /// the facade becomes signed in as `identity`. False (with `failureText` set) when this PC would
    /// not save the credential; nothing is then signed in.
    bool adoptSignIn(const AuthTokenPair& pair, const QString& identity, QString* failureText);
    /// The sentence a failed sign-in call shows: the copy deck's offline sentence when the request
    /// never reached the control plane, otherwise the server's own words, verbatim.
    static QString signInFailureText(const ControlPlaneResult& result, QString* reference);
    /// ADR-0223: the step the failure on screen belongs to. `Try again` repeats this step - a
    /// Play, the Resume for a captured hold, or the End hold with the consent the customer agreed
    /// to - never always a fresh Play. Play is the default (no hold, nothing to repeat).
    enum class RetryStepKind { Play, Resume, EndHold };
    struct RetryStep {
        RetryStepKind kind = RetryStepKind::Play;
        QString holdId;
        bool chargedHold = false;
        bool consentDisclosed = false;
    };
    /// Public `start()` resets the step to Play and calls this; `retry()` copies the step before
    /// leaving the error screen and calls this without resetting it (ADR-0223).
    void startStep();
    /// The one Resume send: bumps the token, resets the repeat backoff, shows checking and posts
    /// with the press's Idempotency-Key. Shared by `resumeHold()` and a Resume retry.
    void beginResumeRequest(const QString& holdId, bool chargedHold);
    /// A promised start after a teardown while `m_retryBusy`: repeats the step `retry()` captured.
    void dispatchRetryStepAfterEnd();
    void resetRetryStep() { m_retryStep = RetryStep(); }
    /// The Resume step to send now: the remembered hold, or the hold the account lists now with its
    /// own kind when the account has moved on from it. An account without a hold changes nothing -
    /// the server decides (`hold_expired` is a refusal, never a Play).
    RetryStep resumeStepToSend(const RetryStep& step) const
    {
        if (step.kind != RetryStepKind::Resume || m_returnHoldId.isEmpty()
                || m_returnHoldId == step.holdId) {
            return step;
        }
        RetryStep chosen = step;
        chosen.holdId = m_returnHoldId;
        chosen.chargedHold = returnHoldPaid();
        return chosen;
    }
    /// A failed start stays on screen when its engine closes or its End cannot be sent: only a
    /// player's own End of this attempt still goes Home.
    bool keepsShownStartFailure() const { return m_connectFailed && !m_endDispatchedForAttempt; }
    /// Plan 270101-udp: the one second start after a control-stream stage failure before any
    /// picture. The phase runs None -> Releasing -> Waiting -> Searching -> Spent.
    enum class SecondStartPhase { None, Releasing, Waiting, Searching, Spent };
    enum class SecondStartVerdict { Stop, Hold, Go };
    struct SecondStartFacts
    {
        QString stage;
        int errorCode = -1;
        QString failingPorts;
        PortTestResult portTest;
    };
    bool inSecondStartGap() const;
    bool inSecondStartSearch() const;
    SecondStartVerdict secondStartVerdict() const;
    void onSecondStartTimer();
    void startSecondStartTimer(int milliseconds);
    void stopSecondStartTimer();
    void resetSecondStart();
    /// What happens to a PC the server keeps after an End nobody answered for.
    enum class KeptPcAfterEnd { Leave, EndIfPaid, End };
    /// Ends the rental because nobody answered the End question.
    void endWithoutAnswer(KeptPcAfterEnd keptPc);
    /// Stops giving the kept PC back: the customer pressed something.
    void stopWalkAway();
    void findHoldOfWalkAway();
    void endHoldOfWalkAway(const QString& holdId);
    void afterWalkAwayPause(std::function<void()> next);
    void showPreStreamStageFailure(const QString& stage, int errorCode, const QString& failingPorts,
                                   const PortTestResult& portTest, int attempt);
    void showSecondStartFailure(bool cancelSearch = true);
    /// Play with no access token: there is nothing to allocate a session with, so the engine
    /// lifecycle is asked to run and - with no host attached to stream from - fails closed.
    void beginLocalAttempt();
    /// Drop the engine session the previous launch attached, if any. Called at the end of a
    /// session (`handleReadyForDeletion()`) and at the start of the next one
    /// (`handleHostResolved()`). Refuses while a session is running: `run()` hijacks the calling
    /// thread for the whole stream, and the object cannot be destroyed under it. The end-of-session
    /// call site depends on the lifecycle clearing its own state *above* the emission that reaches
    /// it - see the ordering comment in `session_lifecycle.cpp`.
    void releaseEngineSession();
    /// Play against the control plane: `POST /api/sessions`, then `beginSession()`.
    void beginPlayRequest();
    /// One `POST /api/sessions` of the Play now in progress, with that Play's own `Idempotency-Key`.
    /// `beginPlayRequest()` sends the first; `repeatPlayRequest()` sends each repeat with the SAME key.
    void postPlayRequest();
    /// A-LC / C-SAMEPLAY: the Play answered the retryable `PREVIOUS_SESSION_ENDING` - the server has
    /// just ended this account's own held session and the rig is still closing it. Keeps the busy
    /// Play (`homeStatus` "previous_ending") and arms the next repeat on the existing reconnect pace
    /// (V9: 1 s growing x1.6 with up to 20% jitter to a 5 s cap - no pace of its own).
    void schedulePlayRepeat();
    /// Sends the repeat `schedulePlayRepeat()` armed, unless the Play it belongs to is over.
    void repeatPlayRequest(quint64 playToken, quint64 authEpoch);
    /// The Play in progress is over (a session, another answer, a sign-out): no repeat is pending.
    void endPlayRepeat();
    /// One `POST /api/holds/{id}/resume` of the Resume press in progress, with that press's own
    /// `Idempotency-Key`. `resumeHold()` sends the first; `repeatResumeRequest()` sends each repeat
    /// with the SAME key.
    void postResumeRequest(const QString& holdId, const QString& key, bool chargedHold);
    /// C-SAMEPLAY for Resume (`screens.md` §24): the Resume answered the retryable `hold_busy` - the
    /// server rolled back and stored nothing. Keeps the busy Resume (`homeStatus` "previous_ending")
    /// and arms the next repeat on the existing reconnect pace (V9: 1 s growing x1.6 with up to 20%
    /// jitter to a 5 s cap - the Play wait's own pace, adding no value).
    void scheduleResumeRepeat();
    /// Sends the repeat `scheduleResumeRepeat()` armed, unless the press it belongs to is over.
    void repeatResumeRequest(quint64 resumeToken, quint64 authEpoch);
    /// The Resume press in progress is over (accepted, another answer, End hold, a sign-out): no
    /// repeat is pending, and the next press is a new request.
    void endResumeRepeat();
    /// ADR-0211 item 4b: the shared End hold send for `endHold()` (unmarked) and
    /// `endHoldDisclosed()` (the disclosed consent marker).
    void postEndHold(const QString& holdId, bool cancelMinimumDisclosed);
    /// Turns an allocation result into a home state: a refusal is the empty state, an
    /// unreachable control plane is the offline state, and anything else is a real failure.
    void applyPlayFailure(const ControlPlaneResult& result);
    /// 3.59.0/ADR-0203 AD-8: post the seat hold (`minutes` 0 = `no_limit`) and fold the answer back
    /// into `m_seatHold`. One request at a time; a second press while one is out is ignored.
    void postSeatHold(int minutes);
    /// Writes the whole `seatHold` map (all keys every time) and emits `seatHoldChanged()`.
    void setSeatHoldState(bool held, bool busy, int minutes, bool noLimit, const QString& error,
                          const QString& errorArabic, const QString& reference,
                          const QString& billingFrom = QString());
    /// H12 / ADR-0203 AM-4: true only when this client holds a seat it must not ask about again - a
    /// confirmed seat hold on the attached pre-stream attempt, or a recovered waiting seat. A
    /// running stream is never one, so its one End question is untouched.
    bool hasConfirmedWaitingHold() const;
    /// H12: a live session id arrived from an account frame (push or fallback read). With no
    /// attached attempt it is the server's own record of a seat this customer still keeps, so it is
    /// read once and shown passively. A different or empty id clears the view; a read that a newer
    /// frame has overtaken is dropped rather than restoring an old seat.
    void noteLiveSession(const QString& liveSessionId);
    /// H12: one owned Session read answers the passive view. Only a non-terminal session that still
    /// carries `seat_hold` becomes one; everything else clears it.
    void applyHeldWaitRead(const QString& liveSessionId, const ControlPlaneResult& result);
    /// H12: writes the whole `heldWait` map (all keys every time) and emits `heldWaitChanged()`.
    void setHeldWait(bool active, const QString& sessionId, int minutes, bool noLimit,
                     const QString& billingFrom, const QString& startPath, bool cancelFeeApplies,
                     const QString& error, const QString& reference, bool busy = false);
    void clearHeldWait();
    /// Move the network objects onto a thread with a running event loop. Upstream suspends Qt
    /// processing for the whole stream (`session.cpp:1965-1966`), so a timer or socket left on
    /// the main thread would be silent for exactly the interval it exists to cover.
    void startNetworkThreads();

    QString m_appState;
    QString m_stageText;
    QString m_queuePlaceText;
    QString m_queuePlaceTextArabic;
    /// 3.59.0/ADR-0203 AD-8: the session's own start path and the seat it keeps.
    QString m_startPath;
    /// 3.68.0/ADR-0212 item 2: the server's `Session.cancel_minimum_applies` and whether it was
    /// known; while unknown `cancelMinimumApplies()` falls back to a `boot` start.
    bool m_hasCancelMinimumApplies = false;
    bool m_cancelMinimumApplies = false;
    /// ADR-0211 item 4a: RentaPC's own pairing completed for the live attempt; cleared on a read
    /// before READY, on resetConnecting and on a new beginSession.
    bool m_renterPaired = false;
    QVariantMap m_seatHold;
    /// The session `m_seatHold.held` was confirmed for, so a seat left over from another attempt is
    /// never read as this one's (H12/T-08-22).
    QString m_seatHoldSessionId;
    /// H12: the waiting seat this device recovered from the server (never this app's own attempt).
    QVariantMap m_heldWait;
    QString m_heldWaitSessionId;
    /// The newest live-session id the account last named, and a counter that marks each passive
    /// read so an older answer cannot put a seat back after the account moved on.
    QString m_liveSessionSeen;
    quint64 m_heldWaitRead = 0;
    int m_connectStage = 0;
    bool m_connectFailed = false;
    /// M002 T012: the pairing failure on screen is a refused start (HTTP 412
    /// `session.no_verified_path`). The server will attribute its end to us and its late
    /// `end_blame` would otherwise overwrite the refusal sentence with the rig's, so the terminal
    /// session read leaves the text alone while this is set. Cleared with the stall (`clearStall()`).
    bool m_sessionRefused = false;
    QString m_stalledStepText;
    QString m_stalledReasonText;
    bool m_stalledReasonPlain = false;
    QString m_homeStatus;
    QString m_endReasonText;
    QString m_endReasonTextArabic;
    bool m_contactSupportVisible = false;
    // 06-07: this failed return got no time back, and the session's own reference for it.
    bool m_returnOverLimit = false;
    QString m_returnOverLimitReference;
    bool m_accountWaiting = false;
    QString m_accessStatus;
    bool m_accountUnfinished = false;
    QVariantMap m_contact{ { QStringLiteral("status"), QStringLiteral("idle") } };
    quint64 m_contactLoadEpoch = 0;
    QString m_blockedReason;
    QString m_blockedReference;
    QString m_signInRefusalCode;
    /// The read of why the sign-in was revoked is open, for the sign-in it was asked for.
    bool m_reasonReadOpen = false;
    quint64 m_reasonReadEpoch = 0;
    /// A contact read is open for the sign-in it was pressed in; a sign-out moves the epoch on.
    bool m_contactReadOpen = false;
    quint64 m_contactReadEpoch = 0;
    /// 04-06/CUST-26: the last successful public content read, and the state of the latest one.
    PublicContent m_publicContent;
    QString m_publicContentStatus = QStringLiteral("idle");
    quint64 m_publicContentRead = 0;
    QString m_engineEndMessage;
    QVariantMap m_failure;
    QString m_identity;
    QVariantMap m_account;
    /// `AccountInfo::id`, D-17/Plan 30: the tag every stored quality report is written and
    /// checked against. Empty until `setAccount()` has run at least once this process (a
    /// restore, or the profile) - never derived from `m_identity`, which is the typed
    /// phone/email/username at sign-in and can differ across sign-ins of the same account.
    /// Cleared at sign-out and at a refused restore, alongside every other per-account field.
    QString m_accountId;
    /// D-17/Plan 30: the one on-disk outbox for a quality report that failed to send. Its
    /// directory is re-derived from `m_tokenStore` before every use (`qualityOutboxDirectory()`),
    /// not cached, so it always follows wherever the token store is currently pointed.
    QualityOutbox m_qualityOutbox;

    // The profile (Phase 5 plan 09). The three lists and the totals are each independent: one failing
    // never blanks another, and none is computed here - every number is the server's own answer.
    bool m_inProfile = false;
    SessionListModel* m_sessionHistory = nullptr;
    CreditHistoryModel* m_creditHistory = nullptr;
    TopupListModel* m_topupHistory = nullptr;
    QString m_totalsStatus = QStringLiteral("idle");
    QString m_hoursPlayedText;
    QString m_creditLeftText;
    QString m_totalsError;
    QString m_totalsErrorReference;
    /// 06.4/ADR-0067, D-01: the last `open_topup_notice` id an `account.state` push named (empty
    /// when none is open), so `handleAccountState()` reloads the Top-ups list and the totals only
    /// on a genuine change - not on every push that leaves it the same.
    QString m_lastOpenTopupNoticeId;
    bool m_accountFailed = false;
    QString m_accountError;
    QString m_accountErrorReference;
    /// Bumped by every totals or identity read, and by every reset, so a reply that was asked for
    /// before the profile was left, reloaded or signed out of is dropped.
    quint64 m_totalsRead = 0;
    quint64 m_accountRead = 0;

    QVariantList m_countries;
    QString m_defaultCountryCode;
    bool m_animationEffects = true;
    std::function<bool(const QUrl&)> m_urlOpener;

    /// True from a confirmed sign-in (or a restore that could not reach the control plane, where
    /// the credential is kept and trusted) until sign-out. This - not `m_identity`, which an
    /// offline restore cannot fill - is what "signed in" means: the screens a session ends on
    /// (Home or sign-in) follow it.
    bool m_signedIn = false;
    bool m_diagnosticsNoticePending = false;
    bool m_diagnosticsNoticeAcknowledged = false;
    bool m_restoreStarted = false;
    /// Bumped by every sign-in, restore result and sign-out. A reply issued under an older value
    /// (a wallet read, a sign-out's own revoke) must not touch what a newer one set up.
    quint64 m_authEpoch = 0;

    /// Signed; meaningful only while `m_balanceKnown`. No numeric value stands for "unknown".
    qint64 m_balanceMinutes = 0;
    bool m_balanceKnown = false;
    QString m_balanceText;
    bool m_balanceStale = false;

    // --- 06.4/ADR-0067: the D-04/D-06 fallback read and the D-07 signed-out notice ---------------

    /// L5, `timing.md`: 10 s. The paused-fallback read's own repeating interval, overridable for a
    /// test (`setAccountFallbackMs()`).
    static const int kAccountFallbackMs = 10000;
    bool m_liveUpdatesPaused = false;
    bool m_signedOutNotice = false;
    /// D-07/D-33: a revoked stream (or the fallback read's own 401) that arrived while the
    /// engine's stream was running - the notice and the sign-out both wait for the stream's end
    /// (`handleReadyForDeletion()`), which starts the same sequence once, wherever it lands.
    bool m_pendingSignedOutNotice = false;
    int m_accountFallbackMs = kAccountFallbackMs;
    /// Facade-thread timers, like `m_endOutboxTimer`: neither needs to run while an engine stream
    /// suspends this thread's event loop (D-33 - the balance element is not even shown then), and
    /// keeping them here means starting/stopping them needs no `onClientThread()` marshal.
    QTimer* m_accountFallbackTimer = nullptr;

    QWindow* m_hostWindow = nullptr;
    SessionLifecycle* m_session = nullptr;
    SettingsBridge* m_settings = nullptr;
    UpdateFeedClient* m_updates = nullptr;

    // The control-plane bridge (Plan 03-03). `m_tokenStore` is the DPAPI store and the only
    // place a credential is ever at rest (D-30); `m_sessionChannel` is the control plane's
    // `/ws/session/{id}`; `m_pairing` and `m_teardown` are the two safety-critical sequences.
    ControlPlaneClient* m_controlPlane = nullptr;
    TokenStore* m_tokenStore = nullptr;
    SessionWebSocket* m_sessionChannel = nullptr;
    /// The account push channel (06.4, ADR-0067): opened after a confirmed sign-in or restore,
    /// stopped in `signOut()`. Lives on the control-plane's network thread, like `m_liveness`/
    /// `m_pairing` - never parented, for the same `moveToThread()` reason as those two.
    SseClient* m_sse = nullptr;
    PairingController* m_pairing = nullptr;
    /// The production pairing seam (the gap 03-03 left open). Owned here, moved to the network
    /// thread with the controller it serves, and never exposed: it is the only object in the
    /// process that ever holds the PIN, and it holds it only for the length of one handshake.
    ProductionPairingSeam* m_pairingSeam = nullptr;
    /// What that seam's last reported result carried (ADR-0072, Plan 09): the step and the class
    /// `handlePairingFailed()` needs, and the frozen recovered record `handlePairingCompleted()`
    /// turns into its ONE INFO `play.step`, copied from `handshakeClassified` on whichever thread
    /// the seam reports from. Consumed - not merely read - by whichever handler runs next, so no
    /// later failure can inherit it. Empty until a result arrives.
    PairingHandshakeResult m_pairingClassification;
    /// 08-62 (W-3): a pairing result (host, completion or failure) that arrived for the attached
    /// attempt while its strict Cancel was still unanswered. Kept here instead of dropped; the
    /// 409 that loses the Cancel to an active session applies it after opening the End question,
    /// and every other outcome of the Cancel, a new Play or sign-out clears it. `sessionId` is the
    /// attempt it belongs to, so a result for another attempt is still dropped.
    struct KeptPairing {
        bool has = false;
        QString sessionId;
        bool hasHost = false;
        PairedHostPtr host;
        bool hasCompletion = false;
        QString clientUuid;
        bool failed = false;
        SeatHubFailure failure;
        PairingHandshakeResult classification;
    };
    KeptPairing m_keptPairing;
    void clearKeptPairing() { m_keptPairing = KeptPairing(); }
    EngineLaunchReason m_engineLaunchReason = EngineLaunchReason::Started;
    QString m_lastFailedStep;
    QElapsedTimer m_playElapsed;
    QString m_samplerPlayId;
    QHash<QString, QVariantMap> m_stepTimings;
    QString m_lastFailureClass;
    bool m_playSummaryPending = false;
    QJsonObject m_playConfiguration;
    qint64 m_streamStartMs = -1;
    std::atomic<qint64> m_firstFrameMs{-1};
    std::atomic<quint64> m_playGeneration{0};
    TeardownController* m_teardown = nullptr;

    // D-31/D-34 and D-33. Both must outlive the stream and neither is a Q_PROPERTY: the UI has
    // no business starting or stopping either one.
    LivenessTimer* m_liveness = nullptr;
    AuthorizedThroughTimer* m_horizon = nullptr;

    // D-17/A-51, Plan 15: SeatHub's one log tee and its two sinks (`log_tee.h`'s own header
    // comment on why there is exactly one installation point). Both handles are unregistered at
    // the top of `~SeatHubClient()`, before anything the two sink lambdas capture - `this` and
    // `m_liveness` - is destroyed: `LogTee`'s sink list is process-global and outlives any one
    // `SeatHubClient`, which is exactly what a test that constructs and destroys many of them
    // (`tst_facade_wiring.cpp`) would otherwise turn into a dangling-lambda call on every later
    // log line.
    StatsWatcher* m_statsWatcher = nullptr;
    LogTee::SinkHandle m_statsSinkHandle = 0;
    LogTee::SinkHandle m_terminationSinkHandle = 0;
    LogTee::SinkHandle m_statusSinkHandle = 0;
    /// D-11, Plan 13 Task 1: the 60-second roll-up sampler. Lives on the control-plane's
    /// network thread (moved alongside `m_liveness` in `startNetworkThreads()`). The compositor
    /// taps each parsed stats block into it via a function-pointer installed by the facade.
    StreamQualitySampler* m_sampler = nullptr;
    /// WR-04: combines every decoder segment's own block (a fullscreen toggle, a display
    /// move/resize, or a renderer reset each recreate the decoder mid-stream) into one report for
    /// the whole session. Started at `handleConnectionStarted()`, fed by every
    /// `handleVideoStatsParsed()`, read by `postOrStoreQualityReport()`.
    VideoStatsAggregator m_statsAggregator;
    /// ADR-0074 HI02/HI06: the clock that measures the stream time this app delivered, and the
    /// on-disk record it is checkpointed into. Shared pointers because the beat observer and the
    /// segment-closed hook run on the network thread and capture them by value, so neither depends
    /// on this object's lifetime. The clock reads the engine's log lines through its own `LogTee`
    /// sink and nothing from the stats overlay.
    std::shared_ptr<DeliveredStreamTime> m_streamTime;
    std::shared_ptr<StreamTimeOutbox> m_streamTimeOutbox;
    LogTee::SinkHandle m_streamTimeSinkHandle = 0;
    /// The stats block(s) parsed before this session's teardown began (Pitfall 7), held until
    /// `handleTeardownCompleted()`/`handleTeardownFailed()`/`signOut()` disposes of it once
    /// (CR-02). Bound to the session it was parsed for (`m_pendingQualitySessionId`) rather than
    /// read from `m_sessionId` again later, because a later handler may run after `m_sessionId`
    /// has already moved on to "no session" or a new one.
    QJsonObject m_pendingQualityReport;
    QString m_pendingQualitySessionId;
    bool m_hasPendingQualityReport = false;
    /// The account and auth epoch the pending report was composed under (T073). Disposal reads
    /// these, not the live `m_accountId`/`m_authEpoch`, so a report is never re-tagged under an
    /// account that signed in after the Play it belongs to.
    QString m_pendingQualityAccountId;
    quint64 m_pendingQualityEpoch = 0;
    /// The stream-start facts the engine printed for the attached Play (T073). Reset whenever the
    /// attached session id changes (`setAttachedSession()`), so a replacement Play never inherits
    /// them; applied to the aggregate when a stats block is parsed.
    StreamStartContext m_streamStart;

    /// WR-06 (code review 06.3-REVIEW-fork.md): a report that could not be tagged because
    /// `m_accountId` was still empty when `postOrStoreQualityReport()`/`storeQualityReportToOutbox()`
    /// needed it - a customer's first session, signed in fresh and played straight away, before
    /// `adoptSignIn()`'s own `fetchMe()` has answered. Held here, by `m_authEpoch`, rather than
    /// dropped outright: `flushUntaggedQualityReports()` tags and stores every entry whose epoch is
    /// still current the moment `m_accountId` is next filled (`setAccount()`, or `adoptSignIn()`'s
    /// `fetchMe` callback). An entry whose epoch is no longer current (a sign-out moved past it)
    /// is the one drop this outbox still has - `signOut()`'s own comment names it.
    struct PendingUntaggedQualityReport
    {
        QString sessionId;
        QJsonObject report;
        quint64 epoch = 0;
    };
    QVector<PendingUntaggedQualityReport> m_untaggedQualityReports;

    /// The engine session this launch attached, or null. Owned here: the lifecycle drives it and
    /// deliberately does not destroy it (it cannot know whether the attacher has other uses for
    /// it). Released in `handleReadyForDeletion()`.
    MoonlightEngineSession* m_engineSession = nullptr;
    /// Per-session teardown claim. Reset by `beginSession()` and released once a teardown has run
    /// for that session, so the second and every later session tears down exactly like the first
    /// (defect F-9; `teardown_guard.h` has the whole story).
    SessionTeardownGuard m_teardownGuard;

    /// The session the real control-plane path is running, or empty when no session is attached.
    QString m_sessionId;
    /// True once the control plane has reported `m_sessionId` terminal, or this client has started
    /// ending it. A late step for a session that is over (a handshake result, say) is dropped.
    bool m_sessionEnded = false;
    /// Only the server's own word sets this; m_sessionEnded is also set by local start failures.
    bool m_rentalOverByServer = false;
    /// 04-29 T2 (D1, T-04-84): this attempt ended because the customer's own Cancel was confirmed
    /// (the `/cancel` answer, or a terminal frame that arrived while that Cancel was in flight). Set
    /// by exactly those two setters and cleared by `beginSession()`, or when the attached session is
    /// cleared. Play's pre-Play End step skips an attempt carrying it: ending a session the server
    /// already confirmed over would post a stray `/end` (guard: `endAttachedSessionBeforePlay`).
    bool m_attemptEndedByCancel = false;
    /// CR-01 (04-28-FIX): set at the tap, before the cancel is posted; `beginSession()` clears it. A
    /// host answer, pairing completion or stream start that arrives between the tap and the
    /// `/cancel` answer must not begin anything; paths that fail, post an End or run teardown must
    /// keep running for an attempt that has merely ended.
    bool m_cancelRequested = false;
    /// CR-01/WR-01: the cancelled attempt's engine has been interrupted once. A stream start after
    /// the tap and the `/cancel` confirmation both reach for the same engine; this keeps the stop
    /// at one interrupt for the attempt. Reset by `beginSession()`.
    bool m_cancelStopRequested = false;
    /// What the engine reports now belongs to an attempt the customer cancelled. Still true after
    /// a repeated Cancel met a live session: this app stopped that engine, so its late answers are
    /// neither a stream, a failure nor the answer to the End question that is open.
    bool engineOfCancelledAttempt() const { return m_cancelRequested || m_cancelStopRequested; }
    /// The server confirmed this attempt's Cancel and it was acted on. The button's request and the
    /// outbox's repeat can both be answered; the later answer must not touch the screen again.
    /// Reset by `beginSession()`.
    bool m_cancelConfirmed = false;
    /// The session whose engine this client started, recorded immediately before
    /// `m_session->start` and cleared when the start is refused (DEF-02). An engine end is
    /// attributed to an attempt only while this still equals `m_sessionId`; a newer attempt
    /// connecting is never pulled off its screen by an older one.
    QString m_engineSessionId;
    bool m_connectingFromHold = false;
    /// CUST-21/CR-01: true once authorization has confirmed `m_sessionId` has a pairing target, a
    /// non-empty `started_at` shows the server assigned a PC (the single-OS attach stamps it while
    /// still PREPARING), or connecting has ended. A positive `queue_place` arriving after that is
    /// stale - the wait is over - so `setQueuePlace()` ignores it and only a clear gets through.
    /// Reset by `resetConnecting()`: a new attempt starts a new wait.
    bool m_waitEnded = false;
    /// C1 (D-05): true once `handleConnectionStarted()` has run for `m_sessionId` - the session
    /// reached ACTIVE on this client's side. Cleared in `setAttachedSession()` whenever a
    /// genuinely new session id is attached. Gates `retry()`/`start()` (C4: a session that did not
    /// stream is ended before a fresh Play; one that did is left to the server's own ending).
    bool m_streamStarted = false;
    /// UD-04 O01: the customer pressed Cancel or End session for the attempt now running. Cleared
    /// by `beginSession()`, so it belongs to one attempt and never reaches the next.
    bool m_customerQuit = false;
    /// CUST-22 / ADR-0176: whether the one end question was answered for the attempt now running,
    /// and with what (`hold`). Cleared by `beginSession()`, like `m_customerQuit`: an answer belongs
    /// to exactly one stream, so a dismissal or a later stream can never reuse it.
    bool m_endChoiceHas = false;
    bool m_endChoiceHold = false;
    /// ADR-0203: the hold length the answer carried (10/30/60, 0 = no limit, -1 = none read).
    int m_endChoiceHoldMinutes = -1;
    /// 08-09 (H11, ADR-0203 AM-3): that answer was a Hold given on the question that drew the
    /// active-stream cost line. Captured beside the length, in the same synchronous answer, so it
    /// can never be derived later from a stray boolean or a leftover length. Cleared by
    /// `beginSession()`: it belongs to the one attempt whose dialog disclosed the charge.
    bool m_endChoiceHoldDisclosed = false;
    /// 08-09 (H13, contract 3.60.2): the answer was given under the server's own ACTIVE word.
    /// Captured with the answer, so the fresh second answer can carry `active_end_confirmed`.
    /// Cleared by `beginSession()`.
    bool m_endChoiceActiveTerms = false;
    /// H13: the server refused a guarded End because this attached attempt is locked ACTIVE.
    /// Every open for the rest of the attempt draws active terms. Cleared by reset, terminal,
    /// detach or auth change.
    bool m_activeTermsLatched = false;
    /// H13: the immutable route saved with this attempt's End intent.
    EndDelivery m_endDelivery = EndDelivery::Legacy;
    bool m_endReaskScheduled = false;
    /// What the second question starts with ticked, and the number of the question it opened (0 for
    /// none).
    EndChoiceAnswer m_endReaskFirst{true, 10, false};
    int m_endReaskNumber = 0;
    int m_endQuestionAnswerMs = kEndQuestionAnswerMs;
    int m_walkAwayWindowMs = kWalkAwayWindowMs;
    /// Every step of a walk-away carries the token it started with; a press raises it.
    quint64 m_walkAwayToken = 0;
    /// The rental whose accepted End starts the walk-away; empty when none is waiting for one.
    QString m_walkAwaySessionId;
    /// The hold listed before that End: it is never this walk-away's to end.
    QString m_walkAwayOldHoldId;
    KeptPcAfterEnd m_walkAwayKeptPc = KeptPcAfterEnd::Leave;
    QElapsedTimer m_walkAwayClock;
    int m_walkAwayPauseMs = 0;
    /// Only the newest question's time may end the rental.
    quint64 m_endReaskToken = 0;
    /// The first question between two starts, and how long it has been open there.
    int m_gapQuestionNumber = 0;
    QElapsedTimer m_gapQuestionClock;
    /// The exact intent handed to the current teardown, read back from disk after its durable
    /// write. A delayed answer retires only these bytes, so a newer confirmed record survives.
    EndOutbox::Entry m_sentEndEntry;
    bool m_hasSentEndEntry = false;
    QString m_sentEndSessionId;
    QString m_sentEndAccountId;
    quint64 m_sentEndAuthEpoch = 0;
    /// Process-local identity for the End intent currently on the wire. Allocated once when an
    /// intent is created, preserved across a retry or a memory-to-disk promotion, and echoed by the
    /// teardown controller so a reply resolves the exact intent that sent it, never the current one.
    /// Distinct from the on-disk bytes, which cannot tell two identical in-process intents apart.
    quint64 m_sentEndToken = 0;
    /// The delivery captured with that intent. The clear sites compare the confirmed intent against
    /// this, never against `m_endDelivery`: a pre-Play End captures Protected without touching
    /// `m_endDelivery`, and a later dispatch may overwrite the member before the answer arrives.
    EndDelivery m_sentEndDelivery = EndDelivery::Legacy;
    /// Monotonic source for `m_sentEndToken`. Never written to the wire or to disk.
    quint64 m_intentTokenSeq = 0;
    /// Outbox path -> the intent token that last wrote or claimed it in this process. A drain reply
    /// may retire a record only while its path still maps to the token captured when it was sent,
    /// so a byte-identical replacement written by a newer intent is never deleted by an older
    /// reply. Cleared by a new `beginSession()`, whose generation owns no earlier intent.
    QHash<QString, quint64> m_endRecordOwners;
    /// The intent's sibling ownership snapshot, taken when it is created (controller sends). A
    /// reply may retire a superseded sibling only while the path still maps to this token.
    QHash<QString, quint64> m_sentEndSiblingOwners;
    /// CR-05: the durable record a live volatile intent shadowed. It is never a POST candidate
    /// while captured; only an authenticated owned read may retire it, and only while its path
    /// owner and bytes still match this snapshot.
    struct CapturedEndPredecessor
    {
        bool valid = false;
        EndOutbox::Entry entry;
        quint64 owner = 0;
        QString accountId;
        quint64 authEpoch = 0;
        QHash<QString, quint64> siblingOwners;
    };
    CapturedEndPredecessor m_capturedEndPredecessor;
    /// Resolved intents whose disk removal failed (a held sibling, a locked file). Cleanup retries on
    /// the existing drain pace; the record is never POSTed again while it waits here.
    struct PendingEndCleanup
    {
        EndOutbox::Entry entry;
        quint64 token = 0;
        QHash<QString, quint64> siblingOwners;
    };
    QList<PendingEndCleanup> m_endCleanupPending;
    /// CUST-22 / ADR-0176: one claim and one local stop per answered attempt.
    bool m_endDispatchedForAttempt = false;
    /// ADR-0190 AD-3: the command ids already acted on for the attempt now running, each mapped to
    /// the local monotonic millisecond it was acted on, so a repeat delivery within the command's
    /// 10 s life is not re-acted. Bounded by time (`COMMAND_ID_TTL_MS`), never by a count: a wake
    /// re-emits every live row, and a count cap would forget an id still inside its life. A fresh
    /// attempt starts a fresh set (`beginSession()`).
    QHash<QString, qint64> m_sessionCommandIds;
    /// CUST-22 / ADR-0176: one local stop per answered attempt, requested only after the End POST
    /// has been dispatched by `TeardownController` on its network thread.
    bool m_endStopRequested = false;
    QMetaObject::Connection m_engineAnswerConnection;
    /// True once the engine named a failure for the attempt now running (a stage failure, or a
    /// launch error). Cleared by `beginSession()`. Tells the in-stream quit shortcut, which ends
    /// the engine without naming anything, from a stream that really failed.
    bool m_engineFailed = false;
    /// D-05/C4: see the `retryBusy` Q_PROPERTY.
    bool m_retryBusy = false;
    /// ADR-0223: the step the failure on screen belongs to. Reset to Play by `start()`, a started
    /// stream, `dismissError()`, `signOut()`, an answered End hold, and a fallback to Home.
    RetryStep m_retryStep;
    /// ADR-0223: the attached session is a return to a hold whose kind was `charged` when Resume
    /// was requested. Set before `beginSession()` on a Resume 201, false for a Play and once a
    /// stream starts. Drives `chargedHoldWording()` on pre-stream failure and end-reason lines.
    bool m_attemptFromChargedHold = false;
    /// The charged flag for the Resume repeat in progress (same hold, same press).
    bool m_resumeAttemptCharged = false;
    /// The Play press now in progress, for the repeat of `PREVIOUS_SESSION_ENDING`: its
    /// `Idempotency-Key` (one per press, reused for every repeat), a token that names the press so
    /// an armed repeat of an earlier press cannot act on a later one, and the next repeat's
    /// delay. Empty / zero when no Play is waiting on its previous session.
    QString m_playIdempotencyKey;
    quint64 m_playToken = 0;
    int m_playRepeatBackoffMs = 0;

    // --- 06.1-19/J-07: the engine's termination code and the End outbox's backoff ------------------

    /// A sentinel outside the engine's own range (`Limelight.h`'s `ML_ERROR_*` are `0` or negative,
    /// per `engine_termination.h`'s own parser comment) - "no termination code has been seen yet
    /// for the currently attached session", never mistaken for a real one.
    // Parenthesised to defeat the <windows.h> `min` macro some Qt/SDL header pulls in transitively
    // on this build (MSVC error C2589 without it): `(...)` around the member access stops the
    // preprocessor from matching `min` as a call-like macro invocation.
    static constexpr int kNoTerminationCode = (std::numeric_limits<int>::min)();
    /// A-51/FORK 1.2: the engine's own termination code, written from the log-tee sink lambda that
    /// already calls `noteTermination()` (relaxed store, no new thread crossing) and read (relaxed
    /// load) from `handleDisplayLaunchError()` on the facade thread - the exact cross-thread read
    /// T-06.1-56 asks for an atomic rather than a plain getter. Reset in `beginSession()`.
    std::atomic<int> m_lastTerminationCode{kNoTerminationCode};
    /// ADR-0096: the customer's own Cancel or End press was observed for this attempt (set only by
    /// `interrupt()`; atomic because the termination sink reads it from the engine's thread).
    std::atomic<bool> m_manualEndObserved{false};
    /// ADR-0096: the FIRST termination code logged before any manual End was observed. Later
    /// codes, a manual End and the cleanup cannot replace it. Reset in `beginSession()`.
    std::atomic<int> m_firstNativeFaultCode{kNoTerminationCode};
    /// ADR-0066 decision 9: the jitter source for the reconnect/outbox backoff. Empty uses 0-20%
    /// random; tests set it for deterministic delays.
    std::function<double()> m_reconnectJitterProvider;
    /// The one reconnect try after a lost connection, its window, and the facts of the engine run
    /// in front of it (cleared before each new start).
    seathub::StreamReconnect m_reconnect;
    QTimer* m_reconnectWindow = nullptr;
    int m_reconnectWindowMs = seathub::STREAM_RECONNECT_WINDOW_SECONDS * 1000;
    int m_startupBoundMs = kReconnectStartupBoundMs;
    bool m_hostDeferredForQuestion = false;
    SecondStartPhase m_secondStartPhase = SecondStartPhase::None;
    SecondStartFacts m_secondStartFacts;
    QString m_secondStartSessionId;
    int m_secondStartWaitMs = kSecondStartWaitMs;
    int m_secondStartBoundMs = kSecondStartBoundMs;
    QTimer* m_secondStartTimer = nullptr;
    std::atomic<bool> m_runPictureShown{false};
    std::atomic<bool> m_quitBeforeCode{false};
    bool m_endQuestionOpenAtRunEnd = false;
    /// What `m_lastFailedStep` said before the drop, restored when the stream comes back.
    QString m_stepBeforeDrop;
    /// The End saved when the connection was lost, held back from the resend while the try runs.
    struct LostStreamEnd
    {
        bool saved = false;       ///< built for the current try and not yet spent
        bool durable = false;     ///< the outbox write succeeded
        int code = 0;             ///< the engine's code for the drop
        EndOutbox::Entry entry;
        bool failed = false;
        EndReport report;
    };
    LostStreamEnd m_lostEnd;
    /// The End record a picture return must retire, shared with the render thread that sees the
    /// first real picture while the facade thread is blocked in the engine loop.
    struct ReturnEndCleanup
    {
        bool durable = false;
        EndOutbox::Entry entry;
    };
    std::mutex m_returnEndMutex;
    std::shared_ptr<ReturnEndCleanup> m_returnEnd;
    std::atomic<bool> m_returnEndRemoved{false};
    /// BL-02: teardown completion/failure that arrived while a replacement engine was still inside
    /// its blocking start; replayed once when `readyForDeletion()` releases that engine.
    struct DeferredAttachedEnd
    {
        bool set = false;
        SessionInfo finalSession;
        QString sessionId;
        quint64 token = 0;
    };
    DeferredAttachedEnd m_deferredAttachedEnd;
    struct DeferredTeardownFailure
    {
        bool set = false;
        SeatHubFailure failure;
        QString sessionId;
        quint64 token = 0;
    };
    DeferredTeardownFailure m_deferredTeardownFailure;
    bool m_deferredTeardownGuardReset = false;
    // 0=None, 1=Searching, 2=Awaiting picture, 3=Committed return, 4=Abandoned.
    std::atomic<int> m_reconnectOutcome{0};
    std::atomic<bool> m_tryAbandoned{false};
    std::atomic<bool> m_reconnectAbandoned{false};
    std::atomic<bool> m_startupStopRequested{false};
    QTimer* m_startupBoundTimer = nullptr;
    bool m_horizonExpired = false;
    QDateTime m_serverGraceDeadline;
    QDateTime m_reconnectDeadlineLocal;
    std::atomic<qint64> m_reconnectDeadlineMonoMs{0};
    std::atomic<qint64> m_graceDeadlineMonoMs{0};
    bool m_startupHookInstallFailsForTest = false;
    std::function<void()> m_reconnectPictureCommitHookForTest;
    bool m_reconnectReadPending = false;
    bool m_reconnectPcFound = false;
    bool m_pairingOutcomeFromReconnect = false;
    // WR-02: true from the moment a lost stream starts looking for its PC until the next Play
    // begins. A reconnect outcome queued on the old signals after Stop must not fall through into
    // first-play failure routing.
    bool m_reconnectSession = false;
    QTimer* m_reconnectReadRetry = nullptr;
    StartupInputFilter* m_startupInputFilter = nullptr;
    QRectF m_reconnectStopRect;
    bool m_reconnectStopFocused = false;
    qreal m_reconnectStopScaleOverride = 0.0;
    /// V-OUTBOX (L06): the durable End outbox, and its own re-send pace (V42).
    EndOutbox m_endOutbox;
    /// ADR-0105: the per-Play evidence capsule (mutex-guarded; written from the main thread and
    /// the network thread). `m_journalGeneration` counts opens and `m_journalOpen` says whether one
    /// is open now, so the network thread can tell a stall that belongs to another Play.
    /// T070 / A6: one Play's capsule writer. The journal keeps a single open run, so a capsule can
    /// only be finished by the instance that opened it; each Play therefore gets its own set. The
    /// recorder writes into the journal beside it (declared first) and is mutex-guarded: the render
    /// thread feeds samples, the network thread advances minutes and warnings, the main thread ends it.
    struct EvidenceSet {
        EvidenceJournal journal;
        StreamRecorder recorder{&journal};
    };
    /// The set of the Play in progress (or the last one, once closed). Read with
    /// `std::atomic_load()` through `evidence()`, replaced only by `startDropCheck()` and the
    /// constructor. A bad-ended Play's set moves to its own drop-check completion and stays alive
    /// until that completion has written and closed it.
    std::shared_ptr<EvidenceSet> m_evidence;
    std::shared_ptr<EvidenceSet> evidence() const { return std::atomic_load(&m_evidence); }
    std::shared_ptr<EvidenceSet> makeEvidenceSet() const;
    /// The active set while its bad-ended Play's check is still out (main thread only); compared by
    /// address, never dereferenced.
    EvidenceSet* m_pendingCheckSet = nullptr;
    void retireEndedEvidenceSet();
    QString m_evidenceDirectory;
    qint64 m_streamMinuteMsForTests = 0;
    /// Serialises the journal calls that read or rewrite capsules across sets (hand-out, answer, the
    /// closing check's write): two sets share one folder, and each only locks itself.
    std::mutex m_evidenceIoMutex;
    std::atomic<quint64> m_journalGeneration{0};
    std::atomic<bool> m_journalOpen{false};
    /// T054 / ADR-0117: the one drop check after a bad end. Each ended Play owns its own, parented to
    /// the client, and nothing cancels or replaces it: a later Play, or a second bad end, never
    /// touches an earlier Play's completion.
    void startDropCheck();
    QList<DropCheck*> m_dropChecks;
    LogTee::SinkHandle m_streamWarningSinkHandle = 0;
    QString m_rigHostForTests;
    int m_rigPortForTests = 0;
    bool m_rigForcedForTests = false;
    /// Network-thread-readable copy of the signed-in account, guarded by `m_evidenceMutex`, along
    /// with how many sends are outstanding. No new batch is taken while any is in flight, because
    /// `EvidenceJournal::deliverable()` marks what it hands out and an answer removes up to that mark.
    std::mutex m_evidenceMutex;
    QString m_evidenceAccountId;
    int m_evidencePending = 0;
    bool m_evidenceProgress = false;
    /// Pending stall: consecutive empty windows of one Play coalesce here. Owned by the network
    /// thread only (the sampler's context), including `flushPendingStall()` from `finishPlay`.
    int m_stallWindows = 0;
    qint64 m_stallDurationMs = 0;
    quint64 m_stallGeneration = 0;
    /// The last `stream.hello` server time and when it arrived, by this PC's clock and by the steady
    /// clock, which a later correction of the PC's clock does not move (main thread).
    QDateTime m_helloServerUtc;
    QDateTime m_helloLocalUtc;
    qint64 m_helloSteadyMs = 0;
    /// Network timeline (main thread): coalesced change count and the last reported state.
    int m_networkTransitions = 0;
    QTimer* m_endOutboxTimer = nullptr;
    int m_endOutboxBackoffMs = 1000;
    /// V-COUNTDOWN: the published live countdown and its source. `m_liveSseRetrySeconds` is the value
    /// the SSE client publishes from the network thread, combined with the fallback timer into
    /// `m_liveRetrySeconds`.
    int m_liveRetrySeconds = -1;
    int m_liveSseRetrySeconds = -1;
    /// Repeating 1 s tick that keeps both countdowns moving; runs only while one is pending.
    QTimer* m_retryTickTimer = nullptr;
    /// V-OUTBOX: one drain at a time, and how many of its answers are still outstanding, so an
    /// overlap of launch/sign-in/network/wake/before-Play cannot post the same record twice.
    bool m_endOutboxInFlight = false;
    int m_endOutboxPending = 0;
    /// ADR-0187 AD-1: one strict-Cancel drain at a time, and whether the last one could not be
    /// confirmed (the record stays on disk; Connecting shows the `copy.md` line).
    bool m_cancelOutboxInFlight = false;
    bool m_cancelUnconfirmed = false;
    QString m_returnHoldId;
    QString m_returnHoldKind;
    QString m_returnHoldExpiresAt;
    bool m_returnHoldPaused = false;
    /// ADR-0211 item 4b: the account frame's `return_hold.cancel_minimum_applies`.
    bool m_returnHoldCancelMinimum = false;
    /// The key for the one in-flight Resume press, kept for a transport retry or a `hold_busy`
    /// repeat (CR-01; 04-30 T8).
    QString m_resumeAttemptKey;
    /// The hold `m_resumeAttemptKey` belongs to; a different hold always starts a new key.
    QString m_resumeAttemptHoldId;
    /// C-SAMEPLAY for Resume: names the press `m_resumeAttemptKey` belongs to, so a repeat armed
    /// for an earlier press can never act on this one, and the V9 backoff its repeats grow on.
    quint64 m_resumeToken = 0;
    int m_resumeRepeatBackoffMs = 0;
    /// ADR-0223: names the End hold request whose failure may open ErrorScreen with an End hold
    /// retry step. Bumped by each `postEndHold`, a new Play or Resume press, and sign-out, so a
    /// stale or interleaved End hold answer cannot overwrite a newer step or open ErrorScreen.
    quint64 m_endHoldToken = 0;
    /// V-OUTBOX: an End whose disk record could not be written. The account tag scopes it exactly
    /// like the on-disk record, so a replaced sign-in never blocks - or is blocked by - it, and it
    /// is cleared by this End's own 2xx/404 answer or the session's terminal teardown result.
    QString m_unconfirmedEndSessionId;
    QString m_unconfirmedEndAccountId;
    /// The sign-in this End was given under, so an End without an account is never given to another.
    quint64 m_unconfirmedEndAuthEpoch = 0;
    /// A Play or Resume press is waiting for the account read (`waitForAccountBeforeStart()`).
    bool m_waitingForAccount = false;
    bool m_unconfirmedEndFailed = false;
    EndReport m_unconfirmedEndReport;
    EndDelivery m_unconfirmedEndDelivery = EndDelivery::Legacy;
    /// What pairing returned about this client: the SHA-256 fingerprint of its own certificate,
    /// which is the identity a host-side reader of Sunshine's client list can match to this
    /// client's record. It is the only thing that identifies this client - never the rig's name,
    /// address or index (Pitfall 3, D-07). The Sunshine-assigned UUID is a different value and
    /// this process cannot read it (see `pairing_seam.h`).
    QString m_clientUuid;
    QVariantMap m_billing;
    QString m_sessionWarning;

    // The D-56 in-session HUD: a duration timer and the End session affordance, composited into
    // the stream's own swapchain (ADR-0045). It is deliberately not a Q_PROPERTY - no QML view
    // reads it, because the HUD is not QML on this tier; the lifecycle drives it and the
    // publisher composites it.
    HudOverlay m_hud;
    bool m_inSettings = false;
};
