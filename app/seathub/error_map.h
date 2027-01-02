#pragma once

// SeatHub failure model + engine-signal -> support-reference-code mapping (D-51).
//
// Ported from the retired Tauri client's `src-tauri/src/error.rs`
// (`FailureKind` / `Failure`). The one shape every failure carries, whether it came
// from the control plane or from the streaming engine:
//
//   kind        which layer failed - the UI picks its copy from this
//   error       customer-facing text. NEVER raw upstream/engine text.
//   reference   `SH-XXXXXX` (ADR-0008). Present only when the control plane supplied
//               one: the client may never generate a code, because a reference the
//               server never saw resolves to nothing (ADR-0008's rejected
//               alternatives). Empty means "no code to show", never "invent one".
//   statusCode  the control plane's HTTP status, or 0 when the failure was local
//   failure     `AllocationRefused.failure`, e.g. NO_HOST_AVAILABLE
//   diagnostic  diagnostics-only detail (raw engine text, or the engine's stage /
//               error code / failing ports). Never rendered.
//
// A stage failure the deck has no sentence for gets the generic fallback rather than a
// per-stage string written in C++ (audit F9): `docs/spec/copy.md` is the only source of
// customer-facing copy, and a missing sentence is a spec gap, not a licence to invent one.

#include <QMetaType>
#include <QString>
#include <QVariantMap>

#include "port_test_result.h"

enum class FailureKind
{
    /// The control plane answered with `{status_code, status:false, error, reference}`.
    Api,
    /// We never reached the control plane. There is no control-plane reference.
    Network,
    /// No usable credentials. The UI must return to sign-in.
    Auth,
    /// Something on this machine: decoder refused, credential store refused.
    Local,
    /// The streaming engine failed a stage (D-51 - new, not in the Rust original).
    Engine,
};

struct SeatHubFailure
{
    FailureKind kind = FailureKind::Engine;
    /// Customer-facing. Sourced from `docs/spec/copy.md`, except when `verbatim` is set (ADR-0091).
    QString error;
    /// `SH-XXXXXX` (ADR-0008) when the control plane supplied one; empty when it did not.
    /// The client never generates one.
    QString reference;
    /// Control-plane HTTP status, or 0 when the failure was local to the client.
    int statusCode = 0;
    /// `AllocationRefused.failure`, when the control plane named one.
    QString failure;
    /// Diagnostics only - raw engine text kept for the log/support, never shown.
    QString diagnostic;
    /// ADR-0091: `error` is Moonlight's own text for a failure before the stream started, shown
    /// exactly as the engine wrote it and drawn as plain text. Set only by `engineTextFailure()`.
    bool verbatim = false;

    static SeatHubFailure network(const QString& message);
    static SeatHubFailure auth(const QString& message);
    static SeatHubFailure local(const QString& message);
    static SeatHubFailure engine(const QString& message, const QString& reference);

    /// The control plane answered and refused: an HTTP 200 carrying `status:false`, or any
    /// non-2xx `Error` / `AllocationRefused` response. Carries the control plane's own
    /// ADR-0008 reference when it named one, and its `failure` code when it named one.
    /// `error` is the control plane's customer-facing sentence, never engine text.
    static SeatHubFailure api(int statusCode, const QString& error, const QString& reference,
                              const QString& failure = QString());

    /// The D-51 fallback: the `docs/spec/copy.md` §Support & errors sentence on its own.
    /// No reference - the deck's `SH-9K2XQ1` is an illustration and printing it would hand
    /// the customer a code support cannot resolve.
    static SeatHubFailure generic();

    /// The deck's offline sentence (`docs/spec/copy.md` §Support & errors, in full): what a request
    /// that never reached the control plane says. No reference exists for it and none is made up.
    static QString offlineSentence();

    /// Keys the customer-facing fields for QML. The `diagnostic` field is deliberately
    /// omitted - it must never cross into the view layer (D-51).
    QVariantMap toVariantMap() const;

    /// A support reference in the one form the console search resolves (ADR-0008 item 3):
    /// `SH-` and six characters of `0-9 A-Z` without `I`, `L`, `O` and `U`, upper-case, with no
    /// whitespace around it. `raw` is whatever a response carried: surrounding whitespace and
    /// lower-case letters are corrected, so the code a customer reads out is the code the operator
    /// searches for. Anything that is still not a reference after that (an enum such as
    /// `NO_HOST_AVAILABLE`, a sentence, a truncated code) returns empty: ADR-0008 holds that a code
    /// the system cannot resolve is worse than none, and CUST-10 forbids a bare code on screen.
    /// The client never builds a reference; this only cleans up one it was given.
    static QString searchableReference(const QString& raw);
};

// Declared so a failure can cross a thread boundary. The control-plane callbacks run on the
// network thread `ControlPlaneClient` owns, so `pairingFailed` and `teardownFailed` are delivered
// to the facade as queued connections - which needs a registered metatype, not just a copyable
// struct.
Q_DECLARE_METATYPE(SeatHubFailure)

/// Maps `Session::stageFailed(stage, errorCode, failingPorts)` to a SeatHub failure.
SeatHubFailure mapStageFailure(const QString& stage, int errorCode, const QString& failingPorts);

/// Maps a session's terminal `end_blame`/`end_reference` (06.1's ADR item 4, J-22,
/// `docs/spec/copy.md` §Session end reasons' `CONNECT_FAILED` row) to the sentence and reference
/// the customer reads. `blame` is `rig` | `connection` | `us` | empty (`FailureBlame`, or absent
/// on an older server / a non-failing end). `reference` - the server's own `end_reference` - is
/// carried through (in its `searchableReference` form) and only when `blame` names one; this
/// function never invents a code
/// (ADR-0008). An empty `blame` returns today's plain `CONNECT_FAILED` sentence with no reference.
SeatHubFailure mapEndBlame(const QString& blame, const QString& reference);

/// ADR-0223: a return to a hold whose kind was `charged` when Resume was pressed is not free. For
/// such an attempt, `chargedHold` is true and this replaces the exact sentence `You were not
/// charged.` with `Holding this PC uses your minutes.` (`docs/spec/copy.md` § Session end
/// reasons). Any other text, or a false `chargedHold`, is returned unchanged. No version check and
/// no refund promise.
QString chargedHoldWording(const QString& text, bool chargedHold);

/// 06-07: for a return that got no time back, `You were not charged.` would be untrue; this takes
/// that sentence out. Any other text is returned unchanged.
QString overLimitWording(const QString& text);

/// Maps `Session::displayLaunchError(text)` to a SeatHub failure for a failure after the stream
/// started. The raw `text` is retained in `diagnostic` only (T-03-05). Before the stream starts
/// the engine's text is shown instead, through `engineTextFailure()` (ADR-0091).
SeatHubFailure mapLaunchError(const QString& text);

/// ADR-0091: the text upstream `StreamSegue.qml` shows for `stageFailed(stage, errorCode, ports)`,
/// composed the same way: "Starting {stage} failed: Error {code}" and, when ports are named, a
/// blank line and "Check your firewall and port forwarding rules for port(s): {ports}".
/// ADR-0104: the firewall sentence is appended only when the port test the engine ran for this
/// failure came back conclusive (`showFirewallSentence`); a clean, inconclusive or not-run test
/// leaves the bare stage text, since the ports are then not shown to be blocked.
QString engineStageMessage(const QString& stage, int errorCode, const QString& failingPorts,
                           const PortTestResult& portTest);

/// ADR-0091: a failure before the stream started whose sentence is Moonlight's own `text`, verbatim.
/// An empty `text` yields the generic sentence, since there is nothing of Moonlight's to show.
SeatHubFailure engineTextFailure(const QString& text);

/// Maps a `Session::sessionFinished(portTestResult)` non-zero port-test result.
SeatHubFailure mapPortTestFailure(int portTestResult);

/// What this client itself observed about how a Play ended (ADR-0096). Every field is a fact a
/// handler saw, never an inference: a generic engine Quit, a `CUSTOMER_ENDED` reason and a cleanup
/// that answered HTTP 200 are not evidence of who ended the stream, so none of them is a field.
struct EndEvidence
{
    /// The engine reported its connection started.
    bool streamStarted = false;
    /// The engine named a failure for this attempt (a stage failure or a launch error).
    bool engineFailed = false;
    /// A structured native termination code was logged before any manual End was observed.
    bool nativeFault = false;
    /// That first code (`kNoTerminationCode` excluded); meaningful only when `nativeFault` is set.
    int nativeFaultCode = 0;
};

/// The derived presentation key for a `CUSTOMER_ENDED` ending (never a persisted EndReason, never
/// sent to the control plane): `connection_lost` when a started stream's earliest evidence is a
/// native broken-control-connection (-1), no-traffic (-100) or no-frame (-101) code (later manual
/// or cleanup evidence cannot replace it); `cancelled` when no stream started and nothing failed;
/// otherwise `unknown`.
QString deriveEndPresentation(const EndEvidence& evidence);

// ---------------------------------------------------------------------------
// The one table of error cards: plan 10-05, `10-UI-SPEC.md` section 3 and S6's last-session box.
// Every word of a card and of a last-session line is written in `error_map.cpp` and nowhere else.
// ---------------------------------------------------------------------------

/// The rows of the first table of section 3, E1 to E9, in its order.
enum class ErrorCardKind
{
    Unreachable,          ///< E1
    Server,               ///< E2
    Account,              ///< E3
    SaveSignIn,           ///< E4
    SignInUnfinished,     ///< E4b
    StageFailed,          ///< E5a
    EngineText,           ///< E5b
    StartRig,             ///< E5c
    StartConnection,      ///< E5d
    StartTwoConnections,  ///< E5f
    Refused,              ///< E6
    HoldOver,             ///< E7a
    ResumeBalance,        ///< E7b
    ResumeFailed,         ///< E7c
    SignUpUnfinished,     ///< E8
    SessionEnded,         ///< E9, one card per end reason
};

/// What the client knows when it builds a card. `chargedText` and `timeText` are ready texts.
struct ErrorCardContext
{
    bool signedIn = false;
    /// The attempt went back to a paid hold.
    bool chargedHold = false;
    /// A return whose time was not given back, past the limit of returns without proof.
    bool overLimit = false;
    bool heldPc = false;
    bool heldPaid = false;
    bool endedByFault = false;
    bool endedByFaultPaid = false;
    /// The server has said what the session cost. Without it a card has no money line.
    bool chargeKnown = false;
    int minutesCharged = 0;
    QString chargedText;
    QString timeText;
    /// The name of the step a start stopped at; empty when no start failed.
    QString stage;
    QString endReason;
    bool connectionLost = false;
};

/// The card for `kind`. Keys, each always present and empty when that part is not drawn: `title`,
/// `stage`, `money`, `hold`, `action`, `engineText`, `reference`, `time`, `primary`, `secondary`.
/// `primary` and `secondary` name a button: `retry`, `home`, `sign_in`, `sign_out`, `support`,
/// `resume`, `top_up`, `website`. All texts are plain text.
QVariantMap errorCard(ErrorCardKind kind, const SeatHubFailure& failure,
                      const ErrorCardContext& context);

/// Where an ended session is told: on a card, in Home's last-session line, or nowhere.
enum class EndingPlace
{
    Card,
    Line,
    Nothing,
};

EndingPlace endingPlace(const QString& endReason, bool connectionLost);

/// S6's last-session sentence for an ending whose place is `Line`; empty when there is none.
/// `cancelled` is `deriveEndPresentation` giving `cancelled`; `costShown`, that a window showed the
/// customer what the cancel costs.
QString lastSessionText(const QString& endReason, int minutes, const QString& chargedText,
                        bool cancelled, bool costShown, bool chargedHold);
