#pragma once

// The engine seam: the exact surface `SessionLifecycle` needs from the streaming engine, with
// nothing from `app/streaming/` in this header.
//
// Why it exists. Before Plan 03-06's gap closure nothing ever called `attachSession()`, so
// `m_session` was always null and `start()` always ran the Plan 03-02 tracer: the client signed
// in and paired for real and then streamed nothing. The seam is what makes the real path
// *assertable*: a test injects a fake `EngineSession`, watches the lifecycle drive it, and proves
// the seven engine signals are connected to SeatHub's handlers rather than to a stub - none of
// which is possible if the only implementation is upstream's `Session`.
//
// The signal set is upstream's own, with upstream's names and argument shapes
// (`app/streaming/session.h`). `SessionLifecycle` re-emits them under its own name, so
// `SessionSegue.qml` has one wiring and the engine's file is never edited to achieve any of this
// beyond ADR-0046's window-title literal.
//
// Two implementations exist:
//
//   production  `moonlight_engine_session.cpp`  upstream's `Session`, constructed from the host
//                                               the pairing handshake resolved
//   fake        `stub_engine_session.cpp`       the Plan 03-02 tracer, now reachable only when
//                                               something constructs it explicitly. It is the
//                                               only D-01/D-03 window-sequence proof that needs
//                                               no Sunshine host, and it is never a default.

#include <QObject>
#include <QString>

#include <functional>
#include <memory>

class QWindow;

struct SDL_Surface;

/// A host a pairing handshake resolved, in the only form the engine side needs: upstream's
/// `NvComputer`, carrying the certificate the handshake pinned.
///
/// Opaque here on purpose. This header is on the pairing seam's contract, which compiles into
/// `tst_pairing` - a binary with no engine in it - so the concrete record (and its
/// `app/backend/` include) lives in `moonlight_engine_session.h` instead.
class PairedHost
{
public:
    virtual ~PairedHost() = default;
};

using PairedHostPtr = std::shared_ptr<PairedHost>;

/// H13 / Slice 2: the customer's answer, captured immutably at the moment the question produced it.
/// A later label change can never rewrite what the customer saw or chose, and the facade no longer
/// has to read mutable dialog state at answer time.
struct EndChoiceAnswer
{
    bool hold = false;
    int holdMinutes = -1;      // 10/30/60, 0 = no limit, -1 = no length read
    bool activeTerms = false;  // the active cost line was on screen for this answer
};

/// One streaming session, as `SessionLifecycle` drives it.
class EngineSession : public QObject
{
    Q_OBJECT

public:
    explicit EngineSession(QObject* parent = nullptr);
    ~EngineSession() override;

    /// Drives the session to completion.
    ///
    /// The production implementation blocks its caller for the whole stream and hijacks the
    /// calling thread as SDL's main thread - upstream's `Session::exec(QWindow*)` semantics, and
    /// the reason every control-plane object in this client owns a thread of its own. A fake may
    /// return immediately; callers must not assume either shape.
    virtual void run(QWindow* window) = 0;

    /// D-02: end the active stream now.
    ///
    /// The production implementation synthesises the engine's own quit keystroke (v6.1.0 has no
    /// `Session::interrupt()`), which the engine's event loop then handles as an ordinary session
    /// end. A fake ends its own sequence.
    virtual void interrupt() = 0;

    /// CUST-22 / ADR-0176: open the one end question. `owner` is the Qt window to own it when no
    /// stream window exists yet (the connecting phase); the adapter asks its own Qt thread only.
    /// Returns true when a question was opened or is already open; false when this adapter cannot
    /// ask (no owner and no stream window), so the caller can try its own route instead.
    virtual bool requestEndChoice(QWindow* owner = nullptr)
    {
        Q_UNUSED(owner);
        return false;
    }

    /// 08-09 (H11, ADR-0203 AM-5): the same one question when the server has already confirmed this
    /// session ACTIVE while the client is still connecting (`CancelLostToActive`). The question then
    /// draws the active-stream cost line, because the charge is real even though no frame has
    /// arrived locally. The default keeps every fake and every other adapter on the plain route.
    virtual bool requestEndChoiceConfirmedActive(QWindow* owner = nullptr)
    {
        return requestEndChoice(owner);
    }

    /// The same question asked a second time, after the server refused the customer's first End.
    /// `first` is that first answer, and a newly opened question starts with it ticked; a question
    /// already open keeps its own ticks. The server has said the session is ACTIVE by then, so the
    /// default takes the confirmed-active route and fakes keep their counts.
    virtual bool requestEndChoiceAgain(QWindow* owner, const EndChoiceAnswer& first)
    {
        Q_UNUSED(first);
        return requestEndChoiceConfirmedActive(owner);
    }

    /// CUST-22 / ADR-0176: stop the local stream once its End has been persisted and the first
    /// POST dispatched. The adapter retries a refused quit event on its own next SDL event.
    virtual void stopAfterEndDispatched() {}

    /// Whether the End question was on screen when the last `run()` finished. A question still
    /// open then means the customer was ending the session, so no reconnect may follow.
    virtual bool endQuestionOpenAtRunEnd() const { return false; }

    /// ADR-0190 AD-1/AD-2 (HUB-03/HUB-04): act as one of the fork's own shortcut combos.
    ///
    /// `letter` is the capital letter the engine's combo table names (`input.cpp:68-112`):
    /// `'S'` Connection stats, `'X'` Fullscreen / windowed, `'D'` Minimize, `'Z'` Release mouse and
    /// keyboard. The production adapter pushes the same synthetic Ctrl+Alt+Shift+<key> key a
    /// person's hands would, so nothing in `app/streaming/` changes (ADR-0044); the Wave 0 spike for
    /// plan 07-06 proved the engine's own matcher accepts it end to end. End is not a combo here -
    /// `end_question` opens the existing question through the adapter's own slot instead.
    ///
    /// A default no-op keeps the engine-free test fakes (which link this header) compiling without
    /// touching suites outside this plan's file set; both real implementations override it.
    virtual void sendSpecialCombo(char letter)
    {
        Q_UNUSED(letter);
    }

    /// ADR-0045: composite the HUD bitmap into the running stream's own swapchain.
    ///
    /// A null surface hides the overlay. A non-null surface is `SDL_PIXELFORMAT_ARGB8888`, owns
    /// its pixels, and transfers ownership in every case - true means the engine accepted it,
    /// false means it refused it and the caller must not use it again.
    ///
    /// This is reached through the session object rather than through the engine's
    /// `Session::get()` global, which is what lets the publisher be written (and the publish path
    /// be tested) with no engine in the binary at all.
    virtual bool publishOverlaySurface(SDL_Surface* surface) = 0;

    /// CR-01: picture evidence can arrive on the engine's render thread while the GUI thread is
    /// inside the engine's SDL loop and pumps no Qt events. The adapter wakes its own loop with an
    /// SDL event so the facade can return to `streaming` on the GUI thread without a Qt pump.

signals:
    void stageStarting(QString stage);
    void stageFailed(QString stage, int errorCode, QString failingPorts);
    void connectionStarted();
    void displayLaunchError(QString text);
    /// The engine's other public reporting seam: a setting it could not honour as saved
    /// (`Session::emitLaunchWarning`). The text is engine wording and never reaches a screen.
    void displayLaunchWarning(QString text);
    void quitStarting();
    void sessionFinished(int portTestResult);
    void readyForDeletion();

    /// CUST-22 / ADR-0176: the customer answered the one end question. The answer carries its own
    /// immutable choice, length and drawn terms (H13); it is emitted once per answer and never for a
    /// dismissal. Emitted on the Qt thread.
    void endChoiceAnswered(const EndChoiceAnswer& answer);
};

Q_DECLARE_METATYPE(PairedHostPtr)

namespace seathub {

/// ADR-0190 AD-2 (HUB-03/HUB-04): the shortcut letter a `session.command` kind names, or 0 when
/// the kind is not one of the four combos (`end_question` and anything this build does not know).
///
/// Pure, so the frozen five-kind table is asserted without an engine, a facade or a network - the
/// same reason `error_map` and `duration_text` live apart from their callers. The letters are the
/// fork's own combo keys (`input.cpp:68-112`): S stats, X fullscreen, D minimize, Z release input.
inline char specialComboLetterForCommand(const QString& kind)
{
    if (kind == QStringLiteral("toggle_stats")) {
        return 'S';
    }
    if (kind == QStringLiteral("toggle_fullscreen")) {
        return 'X';
    }
    if (kind == QStringLiteral("minimize")) {
        return 'D';
    }
    if (kind == QStringLiteral("release_input")) {
        return 'Z';
    }
    // `end_question` opens the existing question through the adapter's own slot and sends no key;
    // an unknown kind is ignored, never guessed at (ADR-0190 AD-2 fixes five kinds).
    return '\0';
}

/// CUST-22 / ADR-0176: the adapter-side presentation of the one end question when no stream window
/// exists yet. Declared here (the seam the facade may call) and defined in
/// `moonlight_engine_session.cpp`, so the dialog's Windows code stays inside the adapter and the
/// facade never includes it. Returns true when the question is open; `answered` runs once, on the
/// Qt thread, only for a real answer (never a dismissal). 08-09 (H11): `activeStream` is the
/// caller's confirmed-stream context, and it selects the cost line the question draws. The answer
/// carries that context back immutably (H13). `first` is what a newly opened question starts with
/// ticked: `Hold my seat, 10 minutes`, unless the customer is asked the same thing a second time.
bool showEndChoiceOnQtOwner(QWindow* owner, bool activeStream,
                            const std::function<void(const EndChoiceAnswer&)>& answered,
                            const EndChoiceAnswer& first = EndChoiceAnswer{true, 10, false});

/// The number of the End question on screen, counted from 1, one per question, so a caller can tell
/// whether the question it opened is still the one showing. 0 when none is open and on non-Windows
/// builds.
int endChoiceNumber();

/// Close any open question without an answer (CUST-22 / ADR-0176, R4 F13). Inert when none is open
/// and on non-Windows builds. Called when an attempt ends or a new one starts, so a stale question
/// can never outlive its stream.
void dismissEndChoice();

/// Whether an End question is on screen right now, in either form. False on non-Windows builds.
bool endChoiceOpen();

} // namespace seathub
