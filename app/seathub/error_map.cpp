#include "error_map.h"

#include <QJsonDocument>
#include <QRegularExpression>

namespace {

// ADR-0008 item 3: `SH-` and six characters of the alphabet without I, L, O and U. The same pattern
// `ControlPlaneClient::isReferenceCode` checks before a liveness report carries a code.
const char* kReferencePattern = "^SH-[0-9A-HJ-KM-NP-TV-Z]{6}$";

// Customer-facing strings come from `docs/spec/copy.md`.
//   §Support & errors  - "Generic error: `Something went wrong on our side. Reference SH-9K2XQ1.`"
// The code in that line is that section's *sample*, not a code this client may print, and
// ADR-0008 mints references per response on the control plane, never on the client: "a reference
// the system cannot resolve is worse than none". So `error` carries the deck's sentence and
// `reference` stays empty unless the control plane supplied one - `ErrorScreen.qml` renders the
// reference row only when there is something to render (audit F9; the three client-invented codes
// this file used to carry were removed rather than re-shaped).
const char* kGenericSentence = "Something went wrong on our side.";
// copy.md §Support & errors, "Offline", in full. Home shows the same sentence; the two must not drift.
const char* kOfflineSentence = "Can't reach RentaPC right now. Showing the last known balance.";

// copy.md §Session end reasons, the `CONNECT_FAILED` row (06.1's ADR item 4, J-22) - the three
// blame-carrying sentences, and the row's own "no blame (an older server)" fallback. None of the
// three carries a minute count, so unlike `kEndConnectFailed`'s sibling sentences in
// `seathub_client.cpp` these are never run through the mono-minutes formatter.
const char* kBlameRig =
    "The rig had a problem, so the stream didn't start. You were not charged.";
const char* kBlameConnection =
    "Your connection couldn't reach the rig, so the stream didn't start. You were not charged.";
const char* kBlameUs =
    "Something went wrong on our side, so the stream didn't start. You were not charged.";
// The row's "no blame" fallback - identical wording to `seathub_client.cpp`'s own
// `kEndConnectFailed`, kept as a second literal here rather than a cross-file reference because
// this file has no dependency on that one.
const char* kBlameNone = "The stream didn't start. You were not charged.";

} // namespace

SeatHubFailure SeatHubFailure::network(const QString& message)
{
    SeatHubFailure f;
    f.kind = FailureKind::Network;
    f.error = message;
    // No reference, deliberately: the request never reached the control plane, so no reference
    // exists for it, and ADR-0008 §3 forbids the client minting one.
    return f;
}

SeatHubFailure SeatHubFailure::auth(const QString& message)
{
    SeatHubFailure f;
    f.kind = FailureKind::Auth;
    f.error = message;
    return f;
}

SeatHubFailure SeatHubFailure::local(const QString& message)
{
    SeatHubFailure f;
    f.kind = FailureKind::Local;
    f.error = message;
    return f;
}

QString SeatHubFailure::searchableReference(const QString& raw)
{
    static const QRegularExpression pattern(QString::fromLatin1(kReferencePattern));
    const QString canonical = raw.trimmed().toUpper();
    return pattern.match(canonical).hasMatch() ? canonical : QString();
}

SeatHubFailure SeatHubFailure::engine(const QString& message, const QString& reference)
{
    SeatHubFailure f;
    f.kind = FailureKind::Engine;
    f.error = message;
    f.reference = searchableReference(reference);
    return f;
}

SeatHubFailure SeatHubFailure::api(int statusCode, const QString& error, const QString& reference,
                                   const QString& failure)
{
    SeatHubFailure f;
    f.kind = FailureKind::Api;
    f.error = error;
    // What the control plane sent, in the form the console search resolves - including nothing, if
    // the response was malformed or carried something that is not a reference: an invented
    // fallback would be a code support cannot resolve, which ADR-0008 calls out as worse than
    // showing none.
    f.reference = searchableReference(reference);
    f.statusCode = statusCode;
    f.failure = failure;
    return f;
}

SeatHubFailure SeatHubFailure::generic()
{
    SeatHubFailure f;
    f.kind = FailureKind::Engine;
    // copy.md §Support & errors: the sentence alone. Its "SH-9K2XQ1" is the deck's sample code,
    // not this incident's, and no locally generated failure has a resolvable code (ADR-0008).
    f.error = QString::fromLatin1(kGenericSentence);
    return f;
}

QString SeatHubFailure::offlineSentence()
{
    return QString::fromLatin1(kOfflineSentence);
}

QVariantMap SeatHubFailure::toVariantMap() const
{
    QVariantMap map;
    switch (kind) {
    case FailureKind::Api:     map.insert(QStringLiteral("kind"), QStringLiteral("api")); break;
    case FailureKind::Network: map.insert(QStringLiteral("kind"), QStringLiteral("network")); break;
    case FailureKind::Auth:    map.insert(QStringLiteral("kind"), QStringLiteral("auth")); break;
    case FailureKind::Local:   map.insert(QStringLiteral("kind"), QStringLiteral("local")); break;
    case FailureKind::Engine:  map.insert(QStringLiteral("kind"), QStringLiteral("engine")); break;
    }
    map.insert(QStringLiteral("error"), error);
    map.insert(QStringLiteral("reference"), reference);
    map.insert(QStringLiteral("statusCode"), statusCode);
    map.insert(QStringLiteral("failure"), failure);
    return map;
}

// ---------------------------------------------------------------------------
// The D-51 mapping, minus the copy this file used to invent.
//
// `Session::stageFailed(stage, errorCode, failingPorts)` carries the stage the engine was in when
// the connection failed. The stage string is moonlight-common-c's own human-readable name
// (`QString::fromLocal8Bit(LiGetStageName(stage))` in `session.cpp`), which is internal
// vocabulary: `STAGE_AUDIO_STREAM_INIT`, `STAGE_RTSP_HANDSHAKE`, and so on. A customer must never
// see any of it.
//
// The table that used to live here chose between two client-written sentences ("Can't reach the
// rig right now.", "This rig can't decode the stream. Try a different quality setting.") and
// three client-minted reference codes. Neither sentence is in `docs/spec/copy.md` and the spec
// forbids editing it to make a build pass, so every mapped failure now takes the deck's own
// generic sentence and the stage detail survives only in `diagnostic` - which is logged and never
// rendered (D-51, Pitfall 7). ADR-0091 supersedes that for a failure before the stream starts: the
// facade shows Moonlight's own text there (`engineTextFailure()`); these two mappers now serve only
// a failure after the stream started.
// ---------------------------------------------------------------------------

SeatHubFailure mapStageFailure(const QString& stage, int errorCode, const QString& failingPorts)
{
    // copy.md §Play flow has no sentence for a stream that never started - "Failure, mode boot"
    // and "Expired before streaming" are both about a session that ended, not about a connection
    // that failed - so the §Support & errors sentence is the only deck-sanctioned one here.
    // A per-stage sentence needs a copy.md entry first; recorded as a spec gap.
    SeatHubFailure f = SeatHubFailure::generic();
    f.diagnostic = QStringLiteral("stage=%1 errorCode=%2 failingPorts=%3")
                       .arg(stage)
                       .arg(errorCode)
                       .arg(failingPorts);
    return f;
}

SeatHubFailure mapLaunchError(const QString& text)
{
    // A failure after the stream started: the engine's own text is not rendered here (it is held
    // by the facade as the end message instead, ADR-0091). It is kept in `diagnostic` only, so
    // the streaming diagnostic survives for support (Pitfall 7).
    SeatHubFailure f = SeatHubFailure::generic();
    f.diagnostic = text;
    return f;
}

QString engineStageMessage(const QString& stage, int errorCode, const QString& failingPorts,
                           const PortTestResult& portTest)
{
    // Upstream `app/gui/StreamSegue.qml` `stageFailed()`, word for word, except that the firewall
    // sentence waits for a conclusive port-test failure (ADR-0104).
    QString text = QStringLiteral("Starting %1 failed: Error %2").arg(stage).arg(errorCode);
    if (!failingPorts.isEmpty() && showFirewallSentence(portTest)) {
        text += QStringLiteral("\n\nCheck your firewall and port forwarding rules for port(s): %1")
                    .arg(failingPorts);
    }
    return text;
}

SeatHubFailure engineTextFailure(const QString& text)
{
    if (text.isEmpty()) {
        return SeatHubFailure::generic();
    }
    SeatHubFailure f;
    f.kind = FailureKind::Engine;
    f.error = text;
    f.verbatim = true;
    return f;
}

SeatHubFailure mapPortTestFailure(int portTestResult)
{
    // The int is `Session::sessionFinished`'s `m_PortTestResults`, which only exists because a test
    // ran, so it classifies with any non-zero request. The customer sentence stays the generic one;
    // the classified result is kept in `diagnostic` (never rendered) for the log and support.
    const PortTestResult classified = classifyPortTest(
        1u, static_cast<unsigned int>(portTestResult), 0xFFFFFFFFu);
    SeatHubFailure f = SeatHubFailure::generic();
    f.diagnostic = QString::fromUtf8(QJsonDocument(portTestJson(classified)).toJson(QJsonDocument::Compact));
    return f;
}

// ---------------------------------------------------------------------------
// 06.1's ADR item 4 / J-22: the blame the server attributed to a failed start, and the reference
// that proves it. `kind` is `Api` - the sentence and the reference both come from the control
// plane's own terminal session read, the same source `SeatHubFailure::api()` reads from for every
// other server-attributed failure.
// ---------------------------------------------------------------------------

SeatHubFailure mapEndBlame(const QString& blame, const QString& reference)
{
    SeatHubFailure f;
    f.kind = FailureKind::Api;

    if (blame == QLatin1String("rig")) {
        f.error = QString::fromLatin1(kBlameRig);
        f.reference = SeatHubFailure::searchableReference(reference);
    }
    else if (blame == QLatin1String("connection")) {
        f.error = QString::fromLatin1(kBlameConnection);
        f.reference = SeatHubFailure::searchableReference(reference);
    }
    else if (blame == QLatin1String("us")) {
        f.error = QString::fromLatin1(kBlameUs);
        f.reference = SeatHubFailure::searchableReference(reference);
    }
    else {
        // No blame: an older server that never named one, or a non-failing end. copy.md's plain
        // CONNECT_FAILED sentence, and no reference - there is nothing here for one to have named,
        // and ADR-0008 forbids inventing one.
        f.error = QString::fromLatin1(kBlameNone);
    }

    return f;
}

QString overLimitWording(const QString& text)
{
    QString cut = text;
    // With the space before it, or the one after it when it opens the text.
    cut.remove(QStringLiteral(" You were not charged."));
    cut.remove(QStringLiteral("You were not charged. "));
    cut.remove(QStringLiteral("You were not charged."));
    return cut;
}

QString chargedHoldWording(const QString& text, bool chargedHold)
{
    if (!chargedHold) {
        return text;
    }
    QString swapped = text;
    swapped.replace(QStringLiteral("You were not charged."),
                    QStringLiteral("Holding this PC uses your minutes."));
    return swapped;
}

// ---------------------------------------------------------------------------
// ADR-0096: the derived end presentation. The codes are moonlight-common-c's: -1, which has no
// name there, is the control connection closing or timing out, and `ML_ERROR_NO_VIDEO_TRAFFIC`
// (-100) and `ML_ERROR_NO_VIDEO_FRAME` (-101) are video that stopped arriving. The engine also
// reports -1 for some failed starts; `streamStarted` excludes those.
// `ML_ERROR_UNEXPECTED_EARLY_TERMINATION` (-102) is deliberately not in the set: ADR-0096 and the
// control plane's timeline.py limit native loss to {-1, -100, -101}, so -102 alone stays `unknown`
// here exactly as it does on the server. Graceful (0), protected content (-103), frame conversion
// (-104) and any other code name a host or local cause, not a lost connection, so they stay
// `unknown`.
// ---------------------------------------------------------------------------

QString deriveEndPresentation(const EndEvidence& evidence)
{
    const int code = evidence.nativeFaultCode;
    if (evidence.streamStarted && evidence.nativeFault
        && (code == -1 || code == -100 || code == -101)) {
        return QStringLiteral("connection_lost");
    }
    if (!evidence.streamStarted && !evidence.engineFailed) {
        return QStringLiteral("cancelled");
    }
    return QStringLiteral("unknown");
}

// ---------------------------------------------------------------------------
// Plan 10-05: the words of `10-UI-SPEC.md` section 3 (the error card) and S6 (Home's last-session
// box).
// ---------------------------------------------------------------------------

namespace {

const char* kNotCharged = "You were not charged.";
const char* kHoldingUses = "Holding this PC uses your minutes.";

// A card's fixed words. A null `secondary` is the usual second button: `home`, or `sign_in` while
// signed out. `money` says that the card has a money line.
struct CardWords
{
    const char* title = "";
    const char* action = "";
    const char* primary = "retry";
    bool money = false;
    const char* secondary = nullptr;
};

// E2, which is also the card of an end reason that has no row of its own.
CardWords serverWords(bool hasReference)
{
    return { "That didn't work",
             hasReference ? "Something went wrong on our side. Try again, and send support this "
                            "reference if it keeps happening."
                          : "Something went wrong on our side. Try again, and contact support if it "
                            "keeps happening." };
}

// The E9 row of the ending; false when it has none.
bool endedWords(const ErrorCardContext& context, CardWords* words)
{
    struct Row
    {
        const char* endReason;
        const char* title;
        const char* action;
        const char* primary;
    };
    static const Row rows[] = {
        { "CUSTOMER_ENDED", "The connection to your PC was lost.",
          "Check your internet, then try again.", "retry" },
        { "CONNECT_TIMEOUT", "You didn't start streaming in time, so the session was released.",
          "Try again.", "retry" },
        { "HOST_LOST", "We lost contact with the PC.", "Try again to get another one.", "retry" },
        { "CLIENT_SILENT", "We lost contact with your app, so the session ended.",
          "Check your internet, then try again.", "retry" },
        { "CLIENT_ABSENT", "We lost contact with your app before the stream started.",
          "Check your internet, then try again.", "retry" },
        { "READINESS_TIMEOUT", "This PC didn't come back in time.", "Try again.", "retry" },
        { "MODE_BOOT_TIMEOUT", "This PC didn't come back in time.", "Try again.", "retry" },
        { "GRACE_EXPIRED", "The connection didn't come back, so the session ended.",
          "Check your internet, then try again.", "retry" },
        { "RECONNECT_LIMIT", "The connection didn't come back, so the session ended.",
          "Check your internet, then try again.", "retry" },
        { "OWNER_RESERVATION", "The PC's owner needed it back.", "Try again to get another one.",
          "retry" },
        { "TEARDOWN_TIMEOUT", "Your session didn't close cleanly, but it has ended.",
          "Try again when you're ready.", "retry" },
        { "RIG_RESET_FAILED", "Your PC had a problem, and no other free PC is available.",
          "Contact support.", "support" },
        { "STARTUP_UNAVAILABLE", "We can't start a PC right now.", "Try again later.", "retry" },
    };

    // The customer's own end is a fault only when the connection was lost.
    if (context.endReason == QLatin1String("CUSTOMER_ENDED") && !context.connectionLost) {
        return false;
    }
    for (const Row& row : rows) {
        if (context.endReason == QLatin1String(row.endReason)) {
            *words = { row.title, row.action, row.primary, true };
            return true;
        }
    }
    return false;
}

QString chargedSentence(const QString& chargedText)
{
    return QStringLiteral("You were charged for %1.").arg(chargedText);
}

// The sentence of 0.1.63 for a return whose time was not given back.
QString overLimitSentence(const QString& reference)
{
    const QString kept = QStringLiteral(
        "Your time on this PC kept running during this try, and we did not give it back "
        "automatically. If the fault was ours, we will give back the time or minutes it cost you. ");
    return reference.isEmpty()
        ? kept + QStringLiteral("Contact support.")
        : kept + QStringLiteral("Contact support and send us the reference %1.").arg(reference);
}

} // namespace

QVariantMap errorCard(ErrorCardKind kind, const SeatHubFailure& failure,
                      const ErrorCardContext& context)
{
    const QString reference = SeatHubFailure::searchableReference(failure.reference);

    CardWords words;
    bool endRow = false;
    switch (kind) {
    case ErrorCardKind::Unreachable:
        words = { "We couldn't reach RentaPC.", "Check your internet, then try again." };
        break;
    case ErrorCardKind::Server:
        words = serverWords(!reference.isEmpty());
        break;
    case ErrorCardKind::Account:
        words = { "That didn't work",
                  "Something went wrong on our side while reaching your account." };
        break;
    case ErrorCardKind::SaveSignIn:
        words = { "Your computer wouldn't save your sign-in.",
                  "Restart your computer, then sign in again.", "retry", false, "sign_in" };
        break;
    case ErrorCardKind::SignInUnfinished:
        words = { "Sign-in didn't finish.", "Try signing in again.", "sign_in", false, "" };
        break;
    case ErrorCardKind::StageFailed:
        words = { "The stream didn't start.", "Try again.", "retry", true };
        break;
    case ErrorCardKind::EngineText:
        words = { "The stream didn't start.",
                  "Check that your firewall lets RentaPC through, then try again.", "retry", true };
        break;
    case ErrorCardKind::StartRig:
        words = { "The PC had a problem, so the stream didn't start.", "Try again.", "retry", true };
        break;
    case ErrorCardKind::StartConnection:
        words = { "Your connection couldn't reach the PC.",
                  "Check your internet, then try again.", "retry", true };
        break;
    case ErrorCardKind::StartTwoConnections:
        words = { "Your internet is using two connections, so the stream couldn't start.",
                  "Turn off any VPN or use only one network, then try again.", "retry", true };
        break;
    case ErrorCardKind::Refused:
        words = { "We didn't start your session.",
                  failure.failure == QLatin1String("session_refused.no_external_path")
                      ? "Check your internet, then try again."
                      : "Try again.",
                  "retry", true };
        break;
    case ErrorCardKind::HoldOver:
        words = { context.endedByFault
                      ? "We had to end your hold because of a fault on our side."
                      : "This hold has ended.",
                  "Press Play to start again.", "home", false, "" };
        break;
    case ErrorCardKind::ResumeBalance:
        words = { "You don't have enough minutes to resume.", "Top up, then resume.", "top_up" };
        break;
    case ErrorCardKind::ResumeFailed:
        words = { "We couldn't resume this PC.", "Try again in a moment." };
        break;
    case ErrorCardKind::SignUpUnfinished:
        words = { "Your sign-up isn't finished.",
                  "Finish signing up on rentapc.online to open your account.", "website", false,
                  "sign_out" };
        break;
    case ErrorCardKind::SessionEnded:
        endRow = endedWords(context, &words);
        if (!endRow) {
            words = serverWords(!reference.isEmpty());
        }
        break;
    }

    QString action = QString::fromLatin1(words.action);
    QString primary = QString::fromLatin1(words.primary);
    QString secondary = words.secondary != nullptr ? QString::fromLatin1(words.secondary)
        : context.signedIn                         ? QStringLiteral("home")
                                                   : QStringLiteral("sign_in");

    // "Not charged" is written only when nothing was billed, whatever the row says.
    QString money;
    if (words.money && context.chargeKnown) {
        if (context.minutesCharged <= 0) {
            money = chargedHoldWording(QString::fromLatin1(kNotCharged), context.chargedHold);
        }
        else if (endRow && context.endReason == QLatin1String("TEARDOWN_TIMEOUT")) {
            money = QStringLiteral("You were charged for the minutes you used.");
        }
        else {
            money = chargedSentence(context.chargedText);
        }
    }
    if (kind == ErrorCardKind::HoldOver && context.endedByFault && context.endedByFaultPaid) {
        money = QStringLiteral("You were not charged after the fault showed.");
    }

    // A session that ended with the PC still held: Resume is the way on.
    QString hold;
    if (endRow && context.heldPc) {
        hold = QStringLiteral("Your PC is on hold.");
        if (context.heldPaid && money != QLatin1String(kHoldingUses)) {
            hold += QLatin1Char(' ') + QString::fromLatin1(kHoldingUses);
        }
        action.clear();
        primary = QStringLiteral("resume");
        secondary = QStringLiteral("home");
    }

    if (context.overLimit) {
        money = overLimitWording(money);
        action = overLimitSentence(reference);
        primary = QStringLiteral("support");
        secondary = QStringLiteral("home");
    }

    QVariantMap card;
    card.insert(QStringLiteral("title"), QString::fromLatin1(words.title));
    card.insert(QStringLiteral("stage"),
                context.stage.isEmpty() ? QString()
                                        : QStringLiteral("Stopped at: %1").arg(context.stage));
    card.insert(QStringLiteral("money"), money);
    card.insert(QStringLiteral("hold"), hold);
    card.insert(QStringLiteral("action"), action);
    card.insert(QStringLiteral("engineText"), failure.verbatim ? failure.error : QString());
    card.insert(QStringLiteral("reference"), reference);
    // The time stands in for a reference, so that an operator can still find the session.
    card.insert(QStringLiteral("time"), reference.isEmpty() ? context.timeText : QString());
    card.insert(QStringLiteral("primary"), primary);
    card.insert(QStringLiteral("secondary"), secondary);
    return card;
}

EndingPlace endingPlace(const QString& endReason, bool connectionLost)
{
    if (endReason == QLatin1String("CUSTOMER_ENDED")) {
        return connectionLost ? EndingPlace::Card : EndingPlace::Line;
    }
    if (endReason == QLatin1String("BALANCE_EXHAUSTED")
        || endReason == QLatin1String("WALLET_EMPTY")
        || endReason == QLatin1String("OPERATOR_FORCED")
        || endReason == QLatin1String("REPLACED_BY_PLAY")
        || endReason == QLatin1String("OPERATOR_REMOVED_WAIT")) {
        return EndingPlace::Line;
    }
    if (endReason == QLatin1String("SEAT_HELD") || endReason == QLatin1String("SESSION_LOST")
        || endReason == QLatin1String("LEASE_GUARD_LOST")) {
        return EndingPlace::Nothing;
    }
    return EndingPlace::Card;
}

QString lastSessionText(const QString& endReason, int minutes, const QString& chargedText,
                        bool cancelled, bool costShown, bool chargedHold)
{
    const QString charge =
        minutes > 0 ? chargedSentence(chargedText) : QString::fromLatin1(kNotCharged);

    QString text;
    if (endReason == QLatin1String("CUSTOMER_ENDED")) {
        if (!cancelled) {
            text = QStringLiteral("The session ended. Your unused minutes are still yours.");
        }
        else if (minutes > 0 || costShown) {
            // The server may waive a cost that was shown, so no amount is claimed.
            text = QStringLiteral("Cancelled. Any charge is in your credit history.");
        }
        else {
            text = QStringLiteral("Cancelled. ") + charge;
        }
    }
    else if (endReason == QLatin1String("BALANCE_EXHAUSTED")
             || endReason == QLatin1String("WALLET_EMPTY")) {
        text = QStringLiteral("Your balance ran out, so top up to play again.");
    }
    else if (endReason == QLatin1String("OPERATOR_FORCED")) {
        text = QStringLiteral("Support ended this session. ") + charge;
    }
    else if (endReason == QLatin1String("REPLACED_BY_PLAY")) {
        if (minutes > 0) {
            text = QStringLiteral("Your new Play ended this session. ") + charge;
        }
    }
    else if (endReason == QLatin1String("OPERATOR_REMOVED_WAIT")) {
        text = QStringLiteral("Our team cancelled your request for a PC. ") + charge;
    }
    return chargedHoldWording(text, chargedHold);
}
