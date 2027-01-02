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
