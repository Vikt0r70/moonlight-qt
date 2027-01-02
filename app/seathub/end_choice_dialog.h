#pragma once

// The one customer End question (CUST-22, D-03, ADR-0170, ADR-0176). Owner ruling 2026-11-28,
// verbatim: "make sure when we are making this overlay that it's clicable and stuff with how ti
// works keep that somethign to test real good and reserch pretty good becuse before we made it in
// badway". The two things that made an earlier attempt unusable were not z-order but input capture
// and the wrong window: a QML popup lives in the Qt window, which `SessionSegue.qml` hides at
// `connectionStarted`, and Moonlight's relative mouse mode plus its low-level keyboard grab would
// leave the cursor hidden and swallow Tab/Escape even over a visible dialog.
//
// Therefore this is a real Win32 modeless window, created on the thread that owns the stream
// window and owned by it:
//   - ownership keeps it above the stream in Fullscreen (SDL fullscreen, a `WS_POPUP`, never DXGI
//     exclusive - `d3d11va.cpp:443-444`), Borderless windowed and Windowed. `WS_EX_TOPMOST` is not
//     used unless the O4 probe in `tst_end_choice` proves a mode where ownership alone fails;
//   - real child `BUTTON`s -> the click is hit-tested to the button and never enters the SDL event
//     queue, so it cannot reach the rig (the ADR-0045 objection to a button drawn inside the OSD);
//   - the owner is disabled while the question is open, so a click on the video cannot re-capture
//     the mouse (`mouse.cpp:15-24`) or reach the rig;
//   - capture released BEFORE the dialog window is created -> the cursor is visible and
//     Tab/Escape/Enter reach the dialog, then the exact saved state is restored after it closes,
//     by whatever path, unless the stream window is already hidden/destroyed;
//   - two exclusive options (`Hold my seat`, ticked, with the four lengths `10 minutes`,
//     `30 minutes`, `1 hour` and `No limit`; or `Cancel my session`) and two separate actions
//     (`End session`, the default action, and `Keep playing`). Enter on a focused option only
//     selects it; confirming is its own press, so Enter never commits a paid hold by surprise.
//
// SDL's Windows pump never calls `IsDialogMessage` (`SDL_windowsevents.c:1911-1945`), so the small
// keyboard contract lives here: focus starts on the ticked option, Tab/Shift+Tab move between every
// control, Enter activates the focused control, Escape dismisses. Space is native on a
// `BUTTON`. There is deliberately no nested modal loop: the stream keeps pumping frames and
// liveness while the question is open (D-04: no timeout).
//
// Both approved scripts are drawn in the same non-mirrored LTR window (ADR-0043 retires RTL and
// mirrored layouts): English above Arabic in each logical control, never an OS-locale switch.
//
// Everything is static and single-instance because there is exactly one customer and one stream.
// The answer sink is bound once per engine run (`beginRun`), so the Qt path, the stream path and the
// stream window's X all deliver to the same recipient; there is no second store to fall out of sync.

#include <algorithm>
#include <functional>
#include <string>
#include <utility>

// H13: `EndChoiceAnswer` is the dialog's own answer contract; the declaration lives with the engine
// seam it feeds, and this header carries no dependency in the other direction.
#include "engine_session.h"

#include <SDL.h>

#ifdef _WIN32

#include <windows.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <SDL_syswm.h>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "dwmapi.lib")

namespace seathub {

enum class EndChoice { None, Hold, Stop };

/// What a stream request found. `NoStream` is the pre-stream case the adapter may cancel; `Failed`
/// means a stream exists but its question could not be created, which must never be turned into a
/// consent-free quit.
enum class EndRequest { NoStream, Opened, Failed };

/// The approved copy (`docs/spec/copy.md` § In session, landed by 04-03, amended by 04-12 O1 and
/// relabelled by 08-04). Both scripts travel together; nothing is chosen from the machine's UI
/// language.
struct EndChoiceLabels
{
    std::wstring caption;   // "End session?"
    std::wstring headingEn; // "End session?", 16 px
    std::wstring headingAr; // "إنهاء الجلسة؟", 13 px
    std::wstring bodyEn;    // "Unused minutes stay in your account."
    std::wstring bodyAr;
    std::wstring costEn;    // seat-hold and cancel cost, 08-04
    std::wstring costAr;    // flagged for owner review
    std::wstring holdEn;    // "Hold my seat"
    std::wstring holdAr;
    std::wstring stopEn;    // "Cancel my session"
    std::wstring stopAr;
    std::wstring length10En; // "10 minutes" over its Arabic, one button per length (ADR-0203)
    std::wstring length10Ar;
    std::wstring length30En;
    std::wstring length30Ar;
    std::wstring length60En;
    std::wstring length60Ar;
    std::wstring lengthNoLimitEn;
    std::wstring lengthNoLimitAr;
    std::wstring endEn;     // "End session" - the confirmation action, both scripts
    std::wstring keepEn;    // "Keep playing", both scripts

    /// 08-09 (H11, ADR-0203 AM-5): which cost line these labels carry. True means the question is
    /// asked over a run that has really started streaming, so `costEn`/`costAr` are the frozen
    /// active-stream line; false means the pre-stream free line. The flag travels beside the two
    /// scripts it was chosen with, so the dialog records the deck it drew instead of matching text.
    bool activeStream = false;

    /// The one label set. `activeStream` selects only the two cost lines; every other approved
    /// string is the same in both contexts.
    static EndChoiceLabels approved(bool activeStream);
};

class EndChoiceDialog
{
public:
    using Result = std::function<void(EndChoice)>;
    using AnswerSink = std::function<void(const EndChoiceAnswer& answer)>;
    using StopFn = std::function<bool()>;
    /// Read at request time, never copied: the adapter's own "this run's stream started" member.
    using StreamConfirmedFn = std::function<bool()>;

    /// The length the customer chose for a Hold answer, read after the sink ran: 10, 30 or 60 whole
    /// minutes, 0 for `No limit`, and -1 when the answer was not a hold or no length was read. The
    /// sink keeps its one-boolean shape, so every existing recipient keeps working unchanged; the
    /// facade reads this beside the boolean and puts it in the End body as `hold_minutes`.
    static int chosenHoldMinutes();

    /// 08-09 (H11): true only when the answer that just arrived was a Hold given on the question
    /// that drew the active-stream cost line. Read beside `chosenHoldMinutes()`, inside the same
    /// result callback: a generic answer, a dismissal or an involuntary end can never claim the
    /// customer was given the active-stream terms. 08-23 (B7, AM-14): this no longer becomes a
    /// `hold_minimum_disclosed` wire marker for a fresh answer; a fresh active Hold confirms with
    /// `active_end_confirmed` alone.
    static bool chosenHoldDisclosed();

    /// H13: the deck the last answer was taken on, for any answer (Hold or Stop). Used only to build
    /// the immutable `EndChoiceAnswer` in the adapter's direct Qt-owner path.
    static bool chosenAnswerActiveStream();

    /// 08-09: forget the previous answer's length and context, so the next attempt cannot inherit
    /// them. Called when a new attempt begins; a generic answer that never came from this dialog
    /// then reads -1/false instead of the last dialog's values.
    static void forgetLastAnswer();

    /// Show the one question. `owner` is the Qt window before a stream, or the SDL stream window
    /// during one; `sdlWindow` is null on the Qt path (no stream capture exists yet). Returns false
    /// when nothing could be created; an already-open question is brought to the front and reported
    /// true. `result` runs once, on this window's thread, in `WM_DESTROY`. `first` is what a newly
    /// opened question starts with ticked; an already-open question keeps its own ticks.
    static bool show(HWND owner, SDL_Window* sdlWindow, const EndChoiceLabels& labels, Result result,
                     const EndChoiceAnswer& first = EndChoiceAnswer{true, 10, false});

    static bool isOpen();
    /// The number of the question on screen: 1 for the first, then one higher for each new
    /// question. 0 when none is open.
    static int openQuestionNumber();
    /// True if the last run's owner window was destroyed while an unanswered question was still
    /// open on it (CR-06). Reset at `beginRun` and `endRun`.
    static bool questionWasTornDownOpen();
    static void bringToFront();

    /// The stream ended on its own (network, engine, forced teardown): close the question with no
    /// answer, so an independent end can never look like consent. Safe when nothing is open.
    static void dismissWithoutAnswer();

    /// Remember the stream window the question belongs over. Called on the SDL thread from the
    /// `SDL_WINDOWEVENT_SHOWN` watch, which also installs the `WM_CLOSE` subclass. The thread id is
    /// recorded so a request that arrives on any other thread is refused rather than creating a
    /// window on the wrong thread.
    static void attachStreamWindow(HWND hwnd, SDL_Window* sdlWindow, DWORD ownerThreadId);

    /// Drop the remembered window and the `WM_CLOSE` subclass, without touching an open question.
    static void detachStreamWindow();

    /// Ask over the running stream, on the stream's own thread - the in-stream Q (D-03) and the
    /// stream window's X both land here. `Opened` tells the window procedure the X was consumed;
    /// `NoStream` and `Failed` fall through to SDL's own handling. Never opens a second question.
    ///
    /// CR-01 (08-09 repair): the no-argument form is the native entry and resolves the CURRENT run's
    /// confirmed stream-start fact through the provider `beginRun` was given, so the X can never draw
    /// the free pre-stream line during an active stream. The context is not defaulted: a caller that
    /// holds the fact itself states it with the `bool` overload.
    static EndRequest requestOverStream();
    static EndRequest requestOverStream(bool activeStream,
                                        const EndChoiceAnswer& first = EndChoiceAnswer{true, 10, false});

    /// One engine run: binds the answer recipient the whole run shares, binds the fact that says
    /// whether this run's stream has started (`Session::connectionStarted`), and clears the previous
    /// run's state. Both are required: a missing provider would silently be read as "no stream".
    /// `endRun` closes a question the stream outlived without an answer, then detaches.
    static void beginRun(AnswerSink sink, StreamConfirmedFn streamConfirmed);
    static void endRun();

    /// CR-02 (08-09 repair): this run's stream is now confirmed. If the one question is open and
    /// still draws the free pre-stream deck, upgrade it in place to the active-stream deck and
    /// re-lay-out the frame. Monotone: it never writes the free deck, never opens, dismisses or
    /// answers anything, and never downgrades a question the server already had drawn as active.
    static void noteStreamConfirmed();

    /// Ask the engine adapter to stop the stream after the choice has been saved and dispatched.
    /// The dialog never pushes `SDL_QUIT` itself. A refused push is retried on every subsequent SDL
    /// event until it succeeds (D-04 sets no deadline); the first failure is logged once.
    static void requestStop(StopFn stop);

    /// The `SDL_WINDOWEVENT_SHOWN` watch. The hidden capability-probe windows (`session.cpp:624-632`)
    /// are created with `SDL_WINDOW_HIDDEN` and never emit SHOWN, so only the real stream window is
    /// ever remembered. Runs on the thread that created that window, which is what `SetWindowSubclass`
    /// requires. Register with `SDL_AddEventWatch(&EndChoiceDialog::watchEvent, nullptr)` before the
    /// blocking engine run and remove it after. Also drives the bounded `requestStop` retry.
    static int SDLCALL watchEvent(void* userdata, SDL_Event* event);

#ifdef SEATHUB_DIALOG_TEST_ACCESS
    /// Tests may read the real control handles instead of private globals; defined only when the
    /// suite's own .pro asks for it.
    struct TestHandles
    {
        HWND dialog = nullptr;
        HWND headingEn = nullptr;
        HWND headingAr = nullptr;
        HWND bodyEn = nullptr;
        HWND bodyAr = nullptr;
        HWND costEn = nullptr;
        HWND costAr = nullptr;
        HWND hold = nullptr;
        HWND holdAr = nullptr;
        HWND length10 = nullptr;
        HWND length30 = nullptr;
        HWND length60 = nullptr;
        HWND lengthNoLimit = nullptr;
        HWND stop = nullptr;
        HWND stopAr = nullptr;
        HWND end = nullptr;
        HWND keep = nullptr;
    };
    static TestHandles testHandles();
#endif

private:
    EndChoiceDialog() = delete;
};

} // namespace seathub

// ---------------------------------------------------------------------------------------------
// Implementation
// ---------------------------------------------------------------------------------------------

namespace seathub {
namespace end_choice_detail {

constexpr int kIdHold = 101;
constexpr int kIdStop = 102;
constexpr int kIdEnd = 103;
constexpr int kIdKeep = 104;
constexpr int kIdLength10 = 105;
constexpr int kIdLength30 = 106;
constexpr int kIdLength60 = 107;
constexpr int kIdLengthNoLimit = 108;
constexpr wchar_t kClassName[] = L"RentaPCEndChoice";

/// The one scale function: 96 dpi is the unit, any real DPI scales every logical pixel through
/// `MulDiv`. Zero (an unknown monitor) is treated as 96 rather than collapsing the layout.
inline int scaleForDpi(UINT dpi)
{
    return dpi == 0 ? 96 : static_cast<int>(dpi);
}

struct State
{
    HWND hwnd = nullptr;
    HWND owner = nullptr;
    HWND headingEn = nullptr;
    HWND headingAr = nullptr;
    HWND bodyEn = nullptr;
    HWND bodyAr = nullptr;
    HWND costEn = nullptr;
    HWND costAr = nullptr;
    HWND hold = nullptr;
    HWND holdAr = nullptr;
    HWND length10 = nullptr;
    HWND length30 = nullptr;
    HWND length60 = nullptr;
    HWND lengthNoLimit = nullptr;
    HWND stop = nullptr;
    HWND stopAr = nullptr;
    HWND end = nullptr;
    HWND keep = nullptr;
    HFONT headingFont = nullptr;
    HFONT bodyFont = nullptr;
    HBRUSH background = nullptr;
    LOGFONTW baseFont = {};
    UINT dpi = 96;
    int contentHeight = 0;
    /// H13 (Slice 2, "reject stale activation when the question changes"). A key posted before the
    /// terms changed is refused; a mouse press already held is discarded with its release. Nothing
    /// here is a clock protocol: `termsChangedAt` only compares against the posted message's own time.
    DWORD termsChangedAt = 0;
    bool enterArmed = true;
    /// CR-01 (r3 B1): each cost control's own first paint after the active deck was applied. AM-7
    /// requires the cost lines to be drawn before any gesture is accepted; a relabelled control has
    /// not drawn until it handles its own `WM_PAINT`.
    bool costEnDrawn = false;
    bool costArDrawn = false;
    /// CR-01 (H13): the Space keydown this question saw. A keyup only answers when its own keydown
    /// armed it; the switch clears it so a key held across the change answers nothing.
    bool spaceDownArmed = false;
    HWND pressWindow = nullptr;
    bool discardPress = false;
    EndChoiceLabels labels;
    EndChoiceDialog::Result result;
    /// What the question starts with ticked: the customer's first answer on a second asking.
    EndChoiceAnswer first{true, 10, false};
    /// Which question this is, counted from 1.
    int number = 0;
    EndChoice answered = EndChoice::None;
    bool closed = false;
    bool captureReleased = false;
    /// A handoff found no capture to release yet; the shared SDL watch retries on every event until
    /// the engine's post-decoder capture step is observed (R5 F1, R6 F1).
    bool capturePending = false;
    bool ownerWasEnabled = true;
    SDL_Window* sdlWindow = nullptr;
    Uint32 sdlWindowId = 0;
    bool savedRelative = false;
    bool savedKeyboardGrab = false;
    bool savedHasRect = false;
    SDL_Rect savedRect = {};
    int savedCursor = SDL_ENABLE;
};

inline State* g_state = nullptr;
inline int g_questionCount = 0;
// CR-06: the owner window (the stream) died while this question was still unanswered and open,
// so Windows destroyed the popup with it before anyone read `isOpen()`. Explicit dismissals set
// `State::closed` first and never set this.
inline bool g_ownerDestroyedOpen = false;
inline HWND g_streamHwnd = nullptr;
inline SDL_Window* g_streamWindow = nullptr;
inline DWORD g_streamThread = 0;
inline bool g_streamSubclassed = false;
inline EndChoiceDialog::AnswerSink g_runAnswer;
/// CR-01 (08-09 repair): the current run's confirmed stream-start fact, as `beginRun` was handed it.
/// Empty when no run is bound; `requestOverStream()` then treats the question as pre-stream.
inline EndChoiceDialog::StreamConfirmedFn g_runStreamConfirmed;
/// The length of the last answered question (10/30/60, 0 = no limit, -1 = no hold length read).
inline int g_lastHoldMinutes = -1;
/// 08-09 (H11): the last answer was a Hold given on the question that drew the active-stream cost
/// line. -1/false is every other answer: a Stop, a dismissal, a generic engine answer.
inline bool g_lastHoldDisclosed = false;
/// H13: the deck the last answer was taken on, for every answer (a Stop too), so the immutable
/// `EndChoiceAnswer` can carry the drawn terms rather than re-reading the labels later.
inline bool g_lastAnswerActive = false;
inline EndChoiceDialog::StopFn g_stop;
inline bool g_stopPending = false;
inline bool g_stopLogged = false;
#ifdef SEATHUB_DIALOG_TEST_ACCESS
// Test-only: drives the real all-or-nothing failure branch without an OS fault injection.
inline bool g_forceCreateFailure = false;
// Test-only: attach history, to prove which HWND the SHOWN watch remembered and whether it changed.
inline int g_attachCalls = 0;
inline unsigned long long g_attachLastHwnd = 0;
inline int g_attachChanges = 0;
// Test-only: the last `requestOverStream()` outcome, so a suite can report why an X fell through.
inline EndRequest g_lastRequest = EndRequest::NoStream;
// Test-only: counters that explain a stuck retry or a refused show without stderr plumbing.
inline int g_captureRetryCalls = 0;
inline int g_captureSnapshotOk = 0;
inline int g_showOwnerRejected = 0;
inline int g_showClassRejected = 0;
inline int g_showCreateRejected = 0;
inline unsigned long g_showLastError = 0;
#endif

inline LRESULT CALLBACK buttonProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam,
                                   UINT_PTR, DWORD_PTR);
inline LRESULT CALLBACK dialogProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
inline LRESULT CALLBACK streamWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
                                         UINT_PTR, DWORD_PTR);

/// True when the engine's capture is observably on. The keyboard grab is read from the window flag,
/// never `SDL_GetWindowKeyboardGrab`: SDL reports the latter false the moment the stream window loses
/// focus (which happens as the question is created), while `SDL_WINDOW_KEYBOARD_GRABBED` keeps the
/// installed fact (R5 F1).
inline bool captureObservedOn(const State* st)
{
    if (!st->sdlWindow) {
        return false;
    }
    if (SDL_GetRelativeMouseMode() == SDL_TRUE) {
        return true;
    }
    if ((SDL_GetWindowFlags(st->sdlWindow) & SDL_WINDOW_KEYBOARD_GRABBED) != 0) {
        return true;
    }
    return SDL_GetWindowMouseRect(st->sdlWindow) != nullptr;
}

/// Save exactly what is on, without changing it. False means there was nothing to save (no stream
/// window yet, or capture not on yet), so the caller must retry later rather than record an empty
/// snapshot it would restore over the engine's capture.
inline bool snapshotCapture(State* st)
{
    if (!st->sdlWindow || st->captureReleased) {
        return false;
    }
    if (!captureObservedOn(st)) {
        return false;
    }
    st->sdlWindowId = SDL_GetWindowID(st->sdlWindow);
    st->savedRelative = SDL_GetRelativeMouseMode() == SDL_TRUE;
    st->savedKeyboardGrab =
        (SDL_GetWindowFlags(st->sdlWindow) & SDL_WINDOW_KEYBOARD_GRABBED) != 0;
    const SDL_Rect* rect = SDL_GetWindowMouseRect(st->sdlWindow);
    st->savedHasRect = rect != nullptr;
    if (rect) {
        st->savedRect = *rect;
    }
    st->savedCursor = SDL_ShowCursor(SDL_QUERY);
    st->captureReleased = true;
    return true;
}

/// Defined below; `applyRelease` hands activation back to an open question after it takes the
/// engine's capture away (the engine holds the foreground while it sets capture post-decoder).
inline void activateWindow(HWND hwnd, HWND focusTarget);

/// The ticked one of `Hold my seat` and `Cancel my session`. Keyboard focus starts there, so it
/// never starts on the option that is not ticked.
inline HWND selectedOption(const State* st)
{
    return IsDlgButtonChecked(st->hwnd, kIdStop) == BST_CHECKED ? st->stop : st->hold;
}

/// Release what `snapshotCapture` found. Idempotent: only a recorded snapshot is applied, and it may
/// run again when the stream is observed re-taking capture while the question is open (R7 F1); the
/// first snapshot is never overwritten (mouse first, then keyboard - the order `setCaptureActive()`
/// uses, `input.cpp:365-416`).
inline void applyRelease(State* st)
{
    if (!st->captureReleased || !st->sdlWindow) {
        return;
    }
    SDL_SetRelativeMouseMode(SDL_FALSE);
    SDL_SetWindowMouseRect(st->sdlWindow, nullptr);
    SDL_SetWindowKeyboardGrab(st->sdlWindow, SDL_FALSE);
    SDL_ShowCursor(SDL_ENABLE);
    if (st->hwnd && IsWindow(st->hwnd) && IsWindowVisible(st->hwnd)) {
        activateWindow(st->hwnd, selectedOption(st));
    }
}

/// True while the owner can still receive input. The SDL window reports hidden as soon as
/// `SDL_DestroyWindow` starts, while `IsWindow(owner)` and `SDL_GetWindowFromID` can both still
/// resolve; that flag is the reliable "dying" signal (a teardown must not re-enable it or call SDL
/// restore on it).
inline bool ownerUsable(const State* st)
{
    if (!st->owner || !IsWindow(st->owner)) {
        return false;
    }
    if (st->sdlWindow && (SDL_GetWindowFlags(st->sdlWindow) & SDL_WINDOW_HIDDEN)) {
        return false;
    }
    return true;
}

/// Restore the saved values, in the mirror order. Skipped cleanly when the stream window is already
/// gone or hidden: SDL is never called on a dying window.
inline void restoreCapture(State* st)
{
    if (!st->captureReleased) {
        return;
    }
    st->captureReleased = false;
    if (!st->sdlWindow || !st->sdlWindowId || !ownerUsable(st)) {
        return;
    }
    if (SDL_GetWindowFromID(st->sdlWindowId) != st->sdlWindow) {
        return;
    }
    // The saved grab is a window *flag* in SDL: setting it here is enough, and SDL installs its
    // low-level hook as soon as the stream window has the keyboard focus again. Reading the state
    // later (after the question had focus) would have read false, which is why `show()` snapshots
    // before it creates this window.
    SetForegroundWindow(st->owner);
    SDL_SetWindowKeyboardGrab(st->sdlWindow, st->savedKeyboardGrab ? SDL_TRUE : SDL_FALSE);
    if (st->savedHasRect) {
        SDL_SetWindowMouseRect(st->sdlWindow, &st->savedRect);
    } else {
        SDL_SetWindowMouseRect(st->sdlWindow, nullptr);
    }
    SDL_SetRelativeMouseMode(st->savedRelative ? SDL_TRUE : SDL_FALSE);
    SDL_ShowCursor(st->savedCursor);
}

inline void reEnableOwner(State* st)
{
    if (st->ownerWasEnabled && ownerUsable(st) && !IsWindowEnabled(st->owner)) {
        EnableWindow(st->owner, TRUE);
    }
}

inline int readHoldMinutes(HWND hwnd)
{
    if (!hwnd) {
        return -1;
    }
    if (IsDlgButtonChecked(hwnd, kIdLengthNoLimit) == BST_CHECKED) {
        return 0;
    }
    if (IsDlgButtonChecked(hwnd, kIdLength60) == BST_CHECKED) {
        return 60;
    }
    if (IsDlgButtonChecked(hwnd, kIdLength30) == BST_CHECKED) {
        return 30;
    }
    if (IsDlgButtonChecked(hwnd, kIdLength10) == BST_CHECKED) {
        return 10;
    }
    return -1;
}

inline void finish(EndChoice choice)
{
    State* st = g_state;
    if (!st || st->closed) {
        return;
    }
    st->closed = true;
    st->answered = choice;
    // Read the length here, on the answer, so the sink that runs from `WM_DESTROY` and the facade
    // behind it see the choice the customer actually made.
    g_lastHoldMinutes = choice == EndChoice::Hold ? readHoldMinutes(st->hwnd) : -1;
    // 08-09 (H11): the same read carries which cost line this question drew, so only a Hold given
    // on the disclosed deck is recorded as disclosed. Nothing is stored beyond this answer.
    g_lastHoldDisclosed = choice == EndChoice::Hold && st->labels.activeStream;
    g_lastAnswerActive = st->labels.activeStream;
    reEnableOwner(st);
    DestroyWindow(st->hwnd);
}
/// Make the question the active foreground window, so the very first real click lands on a control
/// instead of only activating the window (the "needs two clicks, so it feels dead" failure). Windows
/// grants `SetForegroundWindow` to the process that owns the foreground; the stream window does at the
/// moment the customer presses Q or the X, and the attached input queue covers the rest - including a
/// test runner whose own console still holds the foreground.
inline void activateWindow(HWND hwnd, HWND focusTarget)
{
    const HWND foreground = GetForegroundWindow();
    const DWORD foregroundThread =
        foreground ? GetWindowThreadProcessId(foreground, nullptr) : 0;
    const DWORD currentThread = GetCurrentThreadId();
    const bool attached = foregroundThread && foregroundThread != currentThread
                          && AttachThreadInput(currentThread, foregroundThread, TRUE);
    BringWindowToTop(hwnd);
    SetForegroundWindow(hwnd);
    SetActiveWindow(hwnd);
    SetFocus(focusTarget ? focusTarget : hwnd);
    if (attached) {
        AttachThreadInput(currentThread, foregroundThread, FALSE);
    }
}

inline void cycleFocus(HWND from, bool backward)
{
    State* st = g_state;
    if (!st) {
        return;
    }
    HWND order[] = { st->hold, st->length10, st->length30, st->length60, st->lengthNoLimit,
                     st->stop, st->end, st->keep };
    constexpr int orderCount = 8;
    int index = -1;
    for (int i = 0; i < orderCount; ++i) {
        if (order[i] == from) {
            index = i;
        }
    }
    if (index < 0) {
        // A click on the dialog background leaves the dialog itself focused; the next Tab starts at
        // the first control rather than jumping into the middle of the order.
        SetFocus(backward ? order[orderCount - 1] : order[0]);
        return;
    }
    const int next = backward ? (index + orderCount - 1) % orderCount : (index + 1) % orderCount;
    SetFocus(order[next]);
}

/// CR-01 (r3 B1): the active deck's cost lines are drawn only when each cost control handles its
/// own first `WM_PAINT` after the labels changed (`upgradeOpenQuestionToActiveStream`), or, for a
/// question opened on the active deck, its first paint after creation. AM-7: no gesture is accepted
/// before that. The free deck has nothing to wait for.
inline bool costLinesDrawn(const State* st)
{
    return st && (!st->labels.activeStream || (st->costEnDrawn && st->costArDrawn));
}

inline LRESULT CALLBACK costProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam,
                                 UINT_PTR, DWORD_PTR)
{
    if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(window, costProc, 1);
        return DefSubclassProc(window, message, wParam, lParam);
    }
    const LRESULT result = DefSubclassProc(window, message, wParam, lParam);
    if (message == WM_PAINT && g_state && g_state->labels.activeStream) {
        if (window == g_state->costEn) {
            g_state->costEnDrawn = true;
        } else if (window == g_state->costAr) {
            g_state->costArDrawn = true;
        }
    }
    return result;
}

inline LRESULT CALLBACK buttonProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam,
                                   UINT_PTR, DWORD_PTR)
{
    switch (message) {
    case WM_KEYDOWN:
        if (wParam == VK_TAB) {
            cycleFocus(window, (GetKeyState(VK_SHIFT) & 0x8000) != 0);
            return 0;
        }
        if (wParam == VK_SPACE) {
            // CR-01 (H13): Space is the button's own activation key, so it gets the same fence as
            // Enter. A repeat or a key queued before the switch is refused; only a fresh keydown
            // after it arms the release. The paint gate holds the arm until the active cost lines
            // are drawn. The free deck is never gated.
            if (g_state && !g_state->enterArmed) {
                if (!costLinesDrawn(g_state)) {
                    return 0;
                }
                const bool autoRepeat = (lParam & (1u << 30)) != 0;
                if (autoRepeat || GetMessageTime() <= g_state->termsChangedAt) {
                    return 0;
                }
                g_state->enterArmed = true;
            }
            if (g_state) {
                g_state->spaceDownArmed = true;
            }
            break;
        }
        if (wParam == VK_RETURN) {
            // On a radio this selects only; on an action button it commits/dismisses. This is why
            // focus starts on the ticked option and confirmation is a separate press.
            //
            // H13 / Slice 2: a key that was posted before the terms changed must not answer. The
            // posted message carries the time it was queued; anything older than the switch is
            // refused, and only a later press arms the button again.
            if (g_state && !g_state->enterArmed) {
                // A key physically held when the terms changed keeps producing auto-repeats whose
                // previous-key-down bit (bit 30) is set. Such a repeat has a new queue time but is
                // not a fresh press: refuse it. Only a genuine release-then-press (bit 30 clear),
                // delivered after the switch, arms confirmation. AM-7 also holds it until the
                // active cost lines have drawn.
                if (!costLinesDrawn(g_state)) {
                    return 0;
                }
                const bool autoRepeat = (lParam & (1u << 30)) != 0;
                if (autoRepeat || GetMessageTime() <= g_state->termsChangedAt) {
                    return 0;
                }
                g_state->enterArmed = true;
            }
            SendMessageW(window, BM_CLICK, 0, 0);
            return 0;
        }
        if (wParam == VK_ESCAPE) {
            if (g_state) {
                PostMessageW(g_state->hwnd, WM_CLOSE, 0, 0);
            }
            return 0;
        }
        break;
    case WM_KEYUP:
        if (wParam == VK_SPACE && g_state) {
            // CR-01 (H13): a Space keyup answers only the keydown this question armed after the
            // terms changed. A key held across the switch (or a repeat refused on keydown) releases
            // into nothing.
            const bool armed = g_state->enterArmed && g_state->spaceDownArmed;
            g_state->spaceDownArmed = false;
            if (!armed) {
                return 0;
            }
        }
        break;
    case WM_LBUTTONDOWN:
        if (g_state) {
            if (g_state->discardPress) {
                // The terms changed while this press was already held: swallow it and its release.
                return 0;
            }
            g_state->pressWindow = window;
            g_state->enterArmed = true; // a real press after the switch re-arms confirmation
        }
        break;
    case WM_LBUTTONUP:
        if (g_state) {
            if (g_state->discardPress) {
                g_state->discardPress = false;
                g_state->pressWindow = nullptr;
                // The button took the capture on the discarded press. Its release never reaches the
                // button's own proc, so release the capture here; otherwise the next real click is
                // still routed to this window and can never reach the control the customer aims at.
                if (::GetCapture() == window) {
                    ::ReleaseCapture();
                }
                return 0;
            }
            g_state->pressWindow = nullptr;
        }
        break;
    case BM_CLICK:
        // H13/CR-01 (Slice 1): a BM_CLICK queued under the free terms is delivered after the switch
        // with its original queue time. Swallow it so it cannot synthesize a BN_CLICKED the parent
        // would trust. A genuine press is either synchronous within this switch (carrying the current
        // message's time) or queued after the switch.
        if (g_state && GetMessageTime() <= g_state->termsChangedAt) {
            return 0;
        }
        break;
    case WM_NCDESTROY:
        RemoveWindowSubclass(window, buttonProc, 1);
        break;
    default:
        break;
    }
    return DefSubclassProc(window, message, wParam, lParam);
}

inline HBRUSH dialogBrush()
{
    static HBRUSH brush = CreateSolidBrush(RGB(0x14, 0x14, 0x14));
    return brush;
}

/// Register with the real window procedure. All-or-nothing: a failed registration is reported, never
/// silently treated as success (a second class of the same name is the only acceptable "failure").
inline bool registerClass()
{
    static bool registered = false;
    if (registered) {
        return true;
    }
    WNDCLASSEXW windowClass = {};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = dialogProc;
    windowClass.hInstance = GetModuleHandleW(nullptr);
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = dialogBrush();
    windowClass.lpszClassName = kClassName;
    if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }
    registered = true;
    return true;
}

inline void applyFonts(State* st)
{
    const int scale = scaleForDpi(st->dpi);
    if (st->headingFont) {
        DeleteObject(st->headingFont);
        st->headingFont = nullptr;
    }
    if (st->bodyFont) {
        DeleteObject(st->bodyFont);
        st->bodyFont = nullptr;
    }
    NONCLIENTMETRICSW metrics = {};
    metrics.cbSize = sizeof(metrics);
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0);
    // Native-dialog exception (`04-12-OVERLAY-RESEARCH.md` open question 2): GDI cannot read the
    // Qt resource font, so the system face is used here and only here.
    lstrcpynW(metrics.lfMessageFont.lfFaceName, L"Segoe UI", LF_FACESIZE);
    st->baseFont = metrics.lfMessageFont;

    LOGFONTW headingLog = metrics.lfMessageFont;
    headingLog.lfHeight = -MulDiv(16, scale, 96);
    headingLog.lfWeight = FW_SEMIBOLD;
    st->headingFont = CreateFontIndirectW(&headingLog);

    LOGFONTW bodyLog = metrics.lfMessageFont;
    // 13 logical pixels is the floor for body text and controls (V13); never the old 10 px.
    bodyLog.lfHeight = -MulDiv(13, scale, 96);
    st->bodyFont = CreateFontIndirectW(&bodyLog);
}

inline HWND makeChild(HWND parent, const wchar_t* cls, const std::wstring& text, DWORD style,
                      int id, HFONT font)
{
    HWND control = CreateWindowExW(
        0, cls, text.c_str(), WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, parent,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    if (control) {
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    }
    return control;
}

/// The height `text` needs in `font` at `width` pixels, measured exactly as the control will draw it
/// (`DT_CALCRECT | DT_WORDBREAK`). Every text control is laid out from this, never from a fixed
/// rectangle: an approved sentence that is one line longer on a real font must grow the dialog, not
/// be clipped (R4 F5).
inline int textHeight(HFONT font, const std::wstring& text, int width)
{
    HDC dc = GetDC(nullptr);
    HGDIOBJ previous = SelectObject(dc, font);
    RECT measured = { 0, 0, width, 0 };
    DrawTextW(dc, text.c_str(), -1, &measured, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, previous);
    ReleaseDC(nullptr, dc);
    return measured.bottom - measured.top;
}

inline void placePixels(HWND control, int x, int y, int width, int height)
{
    if (control) {
        SetWindowPos(control, nullptr, x, y, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

/// Lays every control out from its own measured text height and returns the client height the whole
/// layout needs. `show()` and `WM_DPICHANGED` size the frame from that same number, so the measured
/// height is the one actually used (R4 F5).
inline int layoutChildren(State* st)
{
    const int scale = scaleForDpi(st->dpi);
    const int margin = MulDiv(24, scale, 96);
    const int width = MulDiv(412, scale, 96);
    const int arrowIndent = MulDiv(48, scale, 96);
    const int arrowWidth = MulDiv(388, scale, 96);
    const int buttonWidth = MulDiv(200, scale, 96);
    const int buttonGap = MulDiv(12, scale, 96);

    int y = MulDiv(16, scale, 96);

    const int headingEnHeight = textHeight(st->headingFont, st->labels.headingEn, width);
    placePixels(st->headingEn, margin, y, width, headingEnHeight);
    y += headingEnHeight + MulDiv(4, scale, 96);

    const int headingArHeight = textHeight(st->bodyFont, st->labels.headingAr, width);
    placePixels(st->headingAr, margin, y, width, headingArHeight);
    y += headingArHeight + MulDiv(12, scale, 96);

    const int bodyEnHeight = textHeight(st->bodyFont, st->labels.bodyEn, width);
    placePixels(st->bodyEn, margin, y, width, bodyEnHeight);
    y += bodyEnHeight + MulDiv(4, scale, 96);

    const int bodyArHeight = textHeight(st->bodyFont, st->labels.bodyAr, width);
    placePixels(st->bodyAr, margin, y, width, bodyArHeight);
    y += bodyArHeight + MulDiv(8, scale, 96);

    const int costEnHeight = textHeight(st->bodyFont, st->labels.costEn, width);
    placePixels(st->costEn, margin, y, width, costEnHeight);
    y += costEnHeight + MulDiv(4, scale, 96);

    const int costArHeight = textHeight(st->bodyFont, st->labels.costAr, width);
    placePixels(st->costAr, margin, y, width, costArHeight);
    y += costArHeight + MulDiv(16, scale, 96);

    const int radioHeight = (std::max)(MulDiv(22, scale, 96),
                                       textHeight(st->bodyFont, st->labels.holdEn,
                                                  width - MulDiv(24, scale, 96))
                                           + MulDiv(4, scale, 96));
    placePixels(st->hold, margin, y, width, radioHeight);
    y += radioHeight + MulDiv(4, scale, 96);

    const int holdArHeight = textHeight(st->bodyFont, st->labels.holdAr, arrowWidth);
    placePixels(st->holdAr, arrowIndent, y, arrowWidth, holdArHeight);
    y += holdArHeight + MulDiv(6, scale, 96);

    // The four hold lengths, one row under the Hold option (ADR-0203). Each button draws its English
    // label over its Arabic, the same way the actions do, because a row of four separate Arabic
    // statics would not fit one non-mirrored LTR line.
    const int lengthGap = MulDiv(8, scale, 96);
    const int lengthWidth = (arrowWidth - 3 * lengthGap) / 4;
    const int lengthTextWidth = lengthWidth - MulDiv(8, scale, 96);
    const int lengthHeight =
        (std::max)(MulDiv(40, scale, 96),
                   textHeight(st->bodyFont, st->labels.length10En, lengthTextWidth)
                       + textHeight(st->bodyFont, st->labels.length10Ar, lengthTextWidth)
                       + MulDiv(8, scale, 96));
    int lengthX = arrowIndent;
    for (HWND button : { st->length10, st->length30, st->length60, st->lengthNoLimit }) {
        placePixels(button, lengthX, y, lengthWidth, lengthHeight);
        lengthX += lengthWidth + lengthGap;
    }
    y += lengthHeight + MulDiv(8, scale, 96);

    const int stopHeight = (std::max)(MulDiv(22, scale, 96),
                                      textHeight(st->bodyFont, st->labels.stopEn,
                                                 width - MulDiv(24, scale, 96))
                                          + MulDiv(4, scale, 96));
    placePixels(st->stop, margin, y, width, stopHeight);
    y += stopHeight + MulDiv(4, scale, 96);

    const int stopArHeight = textHeight(st->bodyFont, st->labels.stopAr, arrowWidth);
    placePixels(st->stopAr, arrowIndent, y, arrowWidth, stopArHeight);
    y += stopArHeight + MulDiv(16, scale, 96);

    const int buttonHeight = (std::max)(MulDiv(44, scale, 96),
                                        textHeight(st->bodyFont, st->labels.endEn,
                                                   buttonWidth - MulDiv(16, scale, 96))
                                            + MulDiv(16, scale, 96));
    placePixels(st->end, margin, y, buttonWidth, buttonHeight);
    placePixels(st->keep, margin + buttonWidth + buttonGap, y, buttonWidth, buttonHeight);
    y += buttonHeight + MulDiv(24, scale, 96);
    return y;
}

/// CR-02 (08-09 repair): an open question that still draws the free pre-stream deck switches to the
/// active-stream deck once the run's stream is confirmed. The active sentence is longer, so the two
/// cost controls are re-labelled AND the layout is measured again and the frame resized to it -
/// otherwise the new line is clipped by a frame sized from the old one. Monotone by construction: it
/// returns immediately when the question already shows the active deck, so a server-confirmed ACTIVE
/// question can never be rewritten to the free one. It never opens, dismisses or answers anything.
inline void upgradeOpenQuestionToActiveStream()
{
    State* st = g_state;
    if (!st || st->closed || !st->hwnd || !IsWindow(st->hwnd) || st->labels.activeStream) {
        return;
    }
    st->labels = EndChoiceLabels::approved(true);
    // CR-01 (r3 B1): the relabelled controls have not drawn the active cost lines yet. Clear the
    // acknowledgement before the text changes; each control sets its own flag in its `WM_PAINT`.
    st->costEnDrawn = false;
    st->costArDrawn = false;
    if (st->costEn) {
        SetWindowTextW(st->costEn, st->labels.costEn.c_str());
    }
    if (st->costAr) {
        SetWindowTextW(st->costAr, st->labels.costAr.c_str());
    }
    st->contentHeight = layoutChildren(st);
    // H13 / Slice 2: the terms just changed under any input already in flight. A key queued before
    // now is refused by its own message time; a press already held is discarded with its release.
    st->termsChangedAt = GetTickCount();
    st->enterArmed = false;
    st->spaceDownArmed = false;
    if (st->end) {
        // A button keyed down before the switch keeps its native pressed highlight until its keyup.
        // The keyup is swallowed, so clear the highlight with the switch.
        SendMessageW(st->end, BM_SETSTATE, FALSE, 0);
    }
    if (st->pressWindow) {
        st->discardPress = true;
    }
    else {
        // A press that is queued but not yet delivered is just as stale. Look for one without
        // removing it: the message is still handled, and the button swallows it there.
        MSG pending = {};
        if (PeekMessageW(&pending, nullptr, WM_LBUTTONDOWN, WM_LBUTTONDOWN, PM_NOREMOVE) &&
            pending.hwnd && IsChild(st->hwnd, pending.hwnd)) {
            st->discardPress = true;
        }
    }
    RECT frame = { 0, 0, MulDiv(460, scaleForDpi(st->dpi), 96),
                   st->contentHeight > 0 ? st->contentHeight
                                         : MulDiv(332, scaleForDpi(st->dpi), 96) };
    AdjustWindowRectExForDpi(&frame, WS_CAPTION | WS_SYSMENU | WS_POPUP, FALSE, 0, st->dpi);
    SetWindowPos(st->hwnd, nullptr, 0, 0, frame.right - frame.left, frame.bottom - frame.top,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

inline void setControlFont(State* st, HWND control, HFONT font)
{
    if (control) {
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    }
}

inline bool createChildren(State* st)
{
    st->headingEn = makeChild(st->hwnd, L"STATIC", st->labels.headingEn, SS_LEFT | SS_NOPREFIX, -1,
                              st->headingFont);
    st->headingAr = makeChild(st->hwnd, L"STATIC", st->labels.headingAr, SS_LEFT | SS_NOPREFIX, -1,
                              st->bodyFont);
    st->bodyEn = makeChild(st->hwnd, L"STATIC", st->labels.bodyEn, SS_LEFT | SS_NOPREFIX, -1,
                           st->bodyFont);
    st->bodyAr = makeChild(st->hwnd, L"STATIC", st->labels.bodyAr, SS_LEFT | SS_NOPREFIX, -1,
                           st->bodyFont);
    st->costEn = makeChild(st->hwnd, L"STATIC", st->labels.costEn, SS_LEFT | SS_NOPREFIX, -1,
                           st->bodyFont);
    st->costAr = makeChild(st->hwnd, L"STATIC", st->labels.costAr, SS_LEFT | SS_NOPREFIX, -1,
                           st->bodyFont);
    st->hold = makeChild(st->hwnd, L"BUTTON", st->labels.holdEn,
                         BS_AUTORADIOBUTTON | WS_GROUP | WS_TABSTOP, kIdHold, st->bodyFont);
    st->holdAr = makeChild(st->hwnd, L"STATIC", st->labels.holdAr, SS_LEFT | SS_NOPREFIX, -1,
                           st->bodyFont);
    st->stop = makeChild(st->hwnd, L"BUTTON", st->labels.stopEn,
                         BS_AUTORADIOBUTTON | WS_TABSTOP, kIdStop, st->bodyFont);
    // The four lengths are their own radio group, created after the hold/stop pair so a click on one
    // never unchecks `Hold my seat`; layout puts them directly under the Hold option.
    st->length10 = makeChild(st->hwnd, L"BUTTON",
                            st->labels.length10En + L"\r\n" + st->labels.length10Ar,
                            BS_AUTORADIOBUTTON | BS_MULTILINE | WS_GROUP | WS_TABSTOP, kIdLength10,
                            st->bodyFont);
    st->length30 = makeChild(st->hwnd, L"BUTTON",
                            st->labels.length30En + L"\r\n" + st->labels.length30Ar,
                            BS_AUTORADIOBUTTON | BS_MULTILINE | WS_TABSTOP, kIdLength30,
                            st->bodyFont);
    st->length60 = makeChild(st->hwnd, L"BUTTON",
                            st->labels.length60En + L"\r\n" + st->labels.length60Ar,
                            BS_AUTORADIOBUTTON | BS_MULTILINE | WS_TABSTOP, kIdLength60,
                            st->bodyFont);
    st->lengthNoLimit = makeChild(st->hwnd, L"BUTTON",
                                 st->labels.lengthNoLimitEn + L"\r\n"
                                     + st->labels.lengthNoLimitAr,
                                 BS_AUTORADIOBUTTON | BS_MULTILINE | WS_TABSTOP,
                                 kIdLengthNoLimit, st->bodyFont);
    st->stopAr = makeChild(st->hwnd, L"STATIC", st->labels.stopAr, SS_LEFT | SS_NOPREFIX, -1,
                           st->bodyFont);
    st->end = makeChild(st->hwnd, L"BUTTON", st->labels.endEn,
                        BS_DEFPUSHBUTTON | BS_MULTILINE | WS_TABSTOP, kIdEnd, st->bodyFont);
    st->keep = makeChild(st->hwnd, L"BUTTON", st->labels.keepEn,
                         BS_PUSHBUTTON | BS_MULTILINE | WS_TABSTOP, kIdKeep, st->bodyFont);
    if (!st->headingEn || !st->headingAr || !st->bodyEn || !st->bodyAr || !st->costEn
        || !st->costAr || !st->hold
        || !st->holdAr || !st->stop || !st->stopAr || !st->length10 || !st->length30
        || !st->length60 || !st->lengthNoLimit || !st->end || !st->keep) {
        return false;
    }
    // CR-01 (r3 B1): the two cost controls acknowledge their own first paint of the active deck.
    if (!SetWindowSubclass(st->costEn, costProc, 1, 0)
        || !SetWindowSubclass(st->costAr, costProc, 1, 0)) {
        return false;
    }
    for (HWND button : { st->hold, st->stop, st->length10, st->length30, st->length60,
                         st->lengthNoLimit, st->end, st->keep }) {
        if (!SetWindowSubclass(button, buttonProc, 1, 0)) {
            return false;
        }
    }
    CheckRadioButton(st->hwnd, kIdHold, kIdStop, st->first.hold ? kIdHold : kIdStop);
    // A length is always ticked, so the End body always carries one (`docs/spec/copy.md`
    // § In session): the first answer's, and `10 minutes` when it named none.
    const int length = st->first.holdMinutes == 30  ? kIdLength30
                       : st->first.holdMinutes == 60 ? kIdLength60
                       : st->first.holdMinutes == 0  ? kIdLengthNoLimit
                                                     : kIdLength10;
    CheckRadioButton(st->hwnd, kIdLength10, kIdLengthNoLimit, length);
    st->contentHeight = layoutChildren(st);
    return true;
}

/// The dialog's own procedure. Escapes and Tabs are handled here as well as on the buttons, because
/// focus can sit on the dialog itself after a click on its background.
inline LRESULT CALLBACK dialogProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    State* st = reinterpret_cast<State*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (message) {
    case WM_NCCREATE: {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        return TRUE;
    }
    case WM_CREATE: {
        State* state = g_state;
        if (!state) {
            return -1;
        }
        state->hwnd = hwnd;
        state->dpi = GetDpiForWindow(hwnd);
        if (state->dpi == 0) {
            state->dpi = 96;
        }
        applyFonts(state);
        if (!state->headingFont || !state->bodyFont) {
            return -1;
        }
        if (!createChildren(state)) {
            return -1;
        }
        state->background = dialogBrush();
        SetFocus(selectedOption(state));
        return 0;
    }
    case WM_DPICHANGED: {
        if (!st) {
            break;
        }
        st->dpi = HIWORD(wParam) ? HIWORD(wParam) : 96;
        applyFonts(st);
        setControlFont(st, st->headingEn, st->headingFont);
        setControlFont(st, st->headingAr, st->bodyFont);
        for (HWND control : { st->bodyEn, st->bodyAr, st->costEn, st->costAr, st->hold, st->holdAr,
                              st->stop, st->stopAr, st->length10, st->length30, st->length60,
                              st->lengthNoLimit, st->end, st->keep }) {
            setControlFont(st, control, st->bodyFont);
        }
        st->contentHeight = layoutChildren(st);
        const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
        if (suggested) {
            const UINT dpi = st->dpi;
            RECT frame = { 0, 0, MulDiv(460, scaleForDpi(dpi), 96),
                           st->contentHeight > 0 ? st->contentHeight
                                                 : MulDiv(332, scaleForDpi(dpi), 96) };
            AdjustWindowRectExForDpi(&frame, WS_CAPTION | WS_SYSMENU | WS_POPUP, FALSE, 0, dpi);
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                         frame.right - frame.left, frame.bottom - frame.top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return 0;
    }
    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        HWND control = reinterpret_cast<HWND>(lParam);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, control == st->headingEn ? RGB(0xFA, 0xFA, 0xFA) : RGB(0xA3, 0xA3, 0xA3));
        return reinterpret_cast<LRESULT>(st->background);
    }
    case WM_COMMAND: {
        if (HIWORD(wParam) != BN_CLICKED) {
            break;
        }
        switch (LOWORD(wParam)) {
        case kIdHold:
        case kIdStop:
            // The radio selects itself; Enter over an option must never confirm the choice.
            return 0;
        case kIdLength10:
        case kIdLength30:
        case kIdLength60:
        case kIdLengthNoLimit:
            // A length only means anything with the hold option, so choosing one selects it. The
            // length group is independent, so `Hold my seat` is ticked explicitly.
            CheckRadioButton(st ? st->hwnd : hwnd, kIdHold, kIdStop, kIdHold);
            return 0;
        case kIdEnd: {
            // H13/CR-01 (Slice 1): reject a stale activation at the parent too. A queued BN_CLICKED
            // carries its pre-switch queue time, and only the current End control may answer this
            // question; anything else is not this question's confirmation.
            if (!st || reinterpret_cast<HWND>(lParam) != st->end
                || GetMessageTime() <= st->termsChangedAt || !costLinesDrawn(st)) {
                return 0;
            }
            const bool hold = IsDlgButtonChecked(st->hwnd, kIdHold) == BST_CHECKED;
            finish(hold ? EndChoice::Hold : EndChoice::Stop);
            return 0;
        }
        case kIdKeep:
            finish(EndChoice::None);
            return 0;
        default:
            break;
        }
        break;
    }
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
            return 0;
        }
        if (wParam == VK_TAB) {
            cycleFocus(GetFocus(), (GetKeyState(VK_SHIFT) & 0x8000) != 0);
            return 0;
        }
        break;
    case WM_CLOSE:
        // Never `DefWindowProc` for this window: closing it is a dismissal, not an answer.
        finish(EndChoice::None);
        return 0;
    case WM_DESTROY: {
        if (st) {
            reEnableOwner(st);
            restoreCapture(st);
            EndChoiceDialog::Result result = st->result;
            st->result = nullptr;
            if (result) {
                result(st->answered);
            }
        }
        return 0;
    }
    case WM_NCDESTROY: {
        if (st) {
            if (!st->closed) {
                g_ownerDestroyedOpen = true;
            }
            if (st->headingFont) {
                DeleteObject(st->headingFont);
            }
            if (st->bodyFont) {
                DeleteObject(st->bodyFont);
            }
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        }
        g_state = nullptr;
        delete st;
        return 0;
    }
    default:
        break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

/// Consumes `WM_CLOSE` (the customer's X) only when the question is actually open, so a failed show
/// still lets SDL turn the X into its ordinary quit. `WM_QUERYENDSESSION` and `WM_ENDSESSION` pass
/// straight through, so the question can never block a session end or a log-off.
inline LRESULT CALLBACK streamWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
                                         UINT_PTR, DWORD_PTR)
{
    switch (message) {
    case WM_CLOSE: {
        // Consumed by the dialog (a dismissal, never an SDL quit) whenever the question is open OR a
        // failed show is still being rolled back. It reaches the stream only when there is no
        // question at all (`NoStream`), which is the ordinary "no attempt" case (R4 F6).
        //
        // CR-01 (08-09 repair): no context is passed here on purpose. The no-argument request reads
        // the current run's own confirmed stream-start fact (bound by `beginRun`), so an X during a
        // stream draws both costs and records the disclosed Hold. A literal default here is how the
        // free pre-stream line used to be drawn over a paid stream.
        const EndRequest request = EndChoiceDialog::requestOverStream();
        if (request == EndRequest::Opened || request == EndRequest::Failed) {
            return 0;
        }
        break;
    }
    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, streamWindowProc, 1);
        g_streamSubclassed = false;
        g_streamHwnd = nullptr;
        g_streamWindow = nullptr;
        g_streamThread = 0;
        break;
    default:
        break;
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

/// The `SDL_WINDOWEVENT_SHOWN` watch. The hidden capability-probe windows (`session.cpp:624-632`)
/// are created with `SDL_WINDOW_HIDDEN` and never emit SHOWN, so only the real stream window is
/// ever remembered. Runs on the thread that created that window, which is what `SetWindowSubclass`
/// requires. It also retries a refused stop on every subsequent SDL event, so a refused push is
/// never stranded while the stream keeps pumping.
inline int SDLCALL windowWatch(void*, SDL_Event* event)
{
    // R5 F1/R6 F1: the engine's capture is turned on after the decoder, after the window was shown
    // and after the handoff may have found nothing to release. Every SDL event is a chance to observe
    // it; the release happens the first time it is seen, and only then is the retry retired.
    if (State* st = g_state; st && !st->closed && st->capturePending && !st->captureReleased) {
#ifdef SEATHUB_DIALOG_TEST_ACCESS
        ++g_captureRetryCalls;
#endif
        if (snapshotCapture(st)) {
            applyRelease(st);
            st->capturePending = false;
#ifdef SEATHUB_DIALOG_TEST_ACCESS
            ++g_captureSnapshotOk;
#endif
        }
    }
    // R7 F1 (WR-30): after the first release, a queued click can reach SDL's capture code and
    // re-take relative mode, the mouse rect, the grab or the cursor while the question is open.
    // Release any capture observed again without overwriting the first snapshot, so a dismissal
    // still restores the state the dialog found. No second snapshot and no counter: the flag-based
    // `captureObservedOn` check is the observable the RED asserts.
    if (State* st = g_state; st && !st->closed && st->captureReleased
                             && captureObservedOn(st)) {
        applyRelease(st);
    }
    if (g_stopPending && g_stop) {
        // Same re-entrancy rule as `requestStop`: a successful push runs this watch again, so the
        // flag is cleared first and only restored when the push is refused.
        g_stopPending = false;
        if (!g_stop()) {
            g_stopPending = true;
        }
    }
    if (event->type != SDL_WINDOWEVENT || event->window.event != SDL_WINDOWEVENT_SHOWN) {
        return 0;
    }
    SDL_Window* window = SDL_GetWindowFromID(event->window.windowID);
    if (!window) {
        return 0;
    }
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(window, &info) || info.subsystem != SDL_SYSWM_WINDOWS) {
        return 0;
    }
    EndChoiceDialog::attachStreamWindow(info.info.win.window, window, GetCurrentThreadId());
    return 0;
}

} // namespace end_choice_detail

inline int SDLCALL EndChoiceDialog::watchEvent(void*, SDL_Event* event)
{
    return end_choice_detail::windowWatch(nullptr, event);
}

inline EndChoiceLabels EndChoiceLabels::approved(bool activeStream)
{
    // Both approved scripts, always together. Arabic is drawn under its English line inside the same
    // control; there is no language switch and no mirrored layout (ADR-0043).
    EndChoiceLabels labels;
    labels.activeStream = activeStream;
    labels.caption = L"End session?";
    labels.headingEn = L"End session?";
    labels.headingAr = L"إنهاء الجلسة؟";
    labels.bodyEn = L"Unused minutes stay in your account.";
    labels.bodyAr = L"الدقائق غير المستخدمة تبقى في حسابك.";
    // 08-09 (H11, ADR-0203 AM-2/AM-5, `docs/spec/copy.md`; 08-23 B7, AM-14): exactly one of the two
    // frozen cost lines. A run that is really streaming is told that only "Cancel my session" carries
    // the five-minute minimum and that "Hold my seat" bills held time only; a question asked before
    // the stream starts says the ending is free and that only a hold already asked for stays billed.
    if (activeStream) {
        labels.costEn = L"Cancel my session costs at least 5 wallet minutes for this rental, "
                        L"limited to your available balance; a longer rental costs only what you "
                        L"used. Hold my seat costs 1 wallet minute per full minute held, with no "
                        L"five-minute minimum, up to your selected time or until your balance runs "
                        L"out.";
        labels.costAr = L"يُخصم عند اختيار «إلغاء جلستي» 5 دقائق من رصيدك على الأقل عن هذا الإيجار، "
                        L"في حدود رصيدك المتاح؛ والإيجار الأطول يُحسب حسب ما استخدمته فقط. ويُخصم عند "
                        L"اختيار «احتفظ بمقعدي» دقيقة واحدة من رصيدك مقابل كل دقيقة كاملة تحتفظ فيها "
                        L"بالجهاز، دون حد أدنى من خمس دقائق، إلى حد المدة التي تختارها أو حتى ينفد "
                        L"رصيدك.";
    } else {
        labels.costEn = L"Minutes already billed for a hold you asked for stay billed.";
        labels.costAr = L"الدقائق التي خُصمت بالفعل مقابل حجز طلبته تبقى محسوبة.";
    }
    labels.holdEn = L"Hold my seat";
    labels.holdAr = L"احتفظ بمقعدي";
    labels.stopEn = L"Cancel my session";
    labels.stopAr = L"إلغاء جلستي";
    labels.length10En = L"10 minutes";
    labels.length10Ar = L"10 دقائق";
    labels.length30En = L"30 minutes";
    labels.length30Ar = L"30 دقيقة";
    labels.length60En = L"1 hour";
    labels.length60Ar = L"ساعة واحدة";
    labels.lengthNoLimitEn = L"No limit";
    labels.lengthNoLimitAr = L"بلا حد";
    labels.endEn = L"End session\r\nإنهاء الجلسة";
    labels.keepEn = L"Keep playing\r\nمتابعة اللعب";
    return labels;
}

inline int EndChoiceDialog::chosenHoldMinutes()
{
    return end_choice_detail::g_lastHoldMinutes;
}

inline bool EndChoiceDialog::chosenHoldDisclosed()
{
    return end_choice_detail::g_lastHoldDisclosed;
}

inline bool EndChoiceDialog::chosenAnswerActiveStream()
{
    return end_choice_detail::g_lastAnswerActive;
}

inline void EndChoiceDialog::forgetLastAnswer()
{
    end_choice_detail::g_lastHoldMinutes = -1;
    end_choice_detail::g_lastHoldDisclosed = false;
    end_choice_detail::g_lastAnswerActive = false;
}

inline bool EndChoiceDialog::isOpen()
{
    return end_choice_detail::g_state != nullptr;
}

inline bool EndChoiceDialog::questionWasTornDownOpen()
{
    return end_choice_detail::g_ownerDestroyedOpen;
}

inline void EndChoiceDialog::bringToFront()
{
    end_choice_detail::State* st = end_choice_detail::g_state;
    if (!st) {
        return;
    }
    SetWindowPos(st->hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    end_choice_detail::activateWindow(st->hwnd, selectedOption(st));
}

inline int EndChoiceDialog::openQuestionNumber()
{
    return end_choice_detail::g_state ? end_choice_detail::g_state->number : 0;
}

inline bool EndChoiceDialog::show(HWND owner, SDL_Window* sdlWindow, const EndChoiceLabels& labels,
                                  Result result, const EndChoiceAnswer& first)
{
    using namespace end_choice_detail;
    if (g_state) {
        // H13: `WM_DESTROY` runs the answer sink before `WM_NCDESTROY` clears `g_state`. A State
        // already marked closed is not a usable question: report failure so the caller can defer
        // its one re-ask to the next event loop turn instead of claiming the closed one opened.
        if (g_state->closed) {
            return false;
        }
        bringToFront();
        return true;
    }
    if (!owner || !IsWindow(owner)) {
#ifdef SEATHUB_DIALOG_TEST_ACCESS
        ++g_showOwnerRejected;
#endif
        return false;
    }
    if (!registerClass()) {
#ifdef SEATHUB_DIALOG_TEST_ACCESS
        ++g_showClassRejected;
#endif
        return false;
    }

    auto* st = new State;
    st->owner = owner;
    st->sdlWindow = sdlWindow;
    st->labels = labels;
    st->result = std::move(result);
    st->first = first;
    st->number = ++g_questionCount;
    g_state = st;
    // R7 F1 (WR-30): disable the owner BEFORE the capture is released. Once a captured stream's
    // relative mode is off, Windows frees the cursor to move over the stream; if the owner were
    // still enabled at that instant, a click could reach SDL's capture code and re-take the capture
    // the dialog just released. The prior state is restored on every close and failure path.
    st->ownerWasEnabled = IsWindowEnabled(owner) != FALSE;
    if (st->ownerWasEnabled) {
        EnableWindow(owner, FALSE);
    }

    const HMONITOR monitor = MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST);
    MONITORINFO monitorInfo = {};
    monitorInfo.cbSize = sizeof(monitorInfo);
    GetMonitorInfoW(monitor, &monitorInfo);

    // Per-monitor DPI: the owner's monitor, not the system DPI (WR-03).
    UINT dpi = GetDpiForWindow(owner);
    if (dpi == 0) {
        dpi = 96;
    }
    const int scale = scaleForDpi(dpi);
    RECT desired = { 0, 0, MulDiv(460, scale, 96), MulDiv(332, scale, 96) };
    AdjustWindowRectExForDpi(&desired, WS_CAPTION | WS_SYSMENU | WS_POPUP, FALSE, 0, dpi);
    const int width = desired.right - desired.left;
    const int height = desired.bottom - desired.top;
    const int x =
        monitorInfo.rcWork.left + ((monitorInfo.rcWork.right - monitorInfo.rcWork.left) - width) / 2;
    const int y =
        monitorInfo.rcWork.top + ((monitorInfo.rcWork.bottom - monitorInfo.rcWork.top) - height) / 2;

    // O4 (owner decision): ownership alone keeps the question above the stream in every display
    // mode. `WS_EX_TOPMOST` is not used: the three-mode real-click row
    // (`aFullscreenStreamNeverCoversTheQuestion`) is the proof, and a mode may add an exception only
    // if its own row fails. There is none on this desktop.
    // Release the customer's capture BEFORE the question exists. Reading the saved values after
    // `CreateWindowExW` would read the *already deactivated* stream (R5 F1: the keyboard grab is a
    // window flag, snapshotted here). A question opened before the engine's post-decoder capture step
    // has nothing to release yet: the shared SDL watch retries until it observes the capture.
    if (snapshotCapture(st)) {
        applyRelease(st);
    } else {
        st->capturePending = st->sdlWindow != nullptr;
    }

#ifdef SEATHUB_DIALOG_TEST_ACCESS
    if (g_forceCreateFailure) {
        // The real rollback path, reached without an OS fault: everything released above is put
        // back and nothing is left half-initialised. The owner is re-enabled first because it was
        // disabled before the release (R7 F1).
        reEnableOwner(st);
        restoreCapture(st);
        g_state = nullptr;
        delete st;
        return false;
    }
#endif

    HWND hwnd = CreateWindowExW(0, kClassName, st->labels.caption.c_str(),
                                WS_CAPTION | WS_SYSMENU | WS_POPUP, x, y, width, height, owner,
                                nullptr, GetModuleHandleW(nullptr), st);
    if (!hwnd) {
#ifdef SEATHUB_DIALOG_TEST_ACCESS
        ++g_showCreateRejected;
        g_showLastError = GetLastError();
#endif
        // All-or-nothing: a half-created question leaves the capture released unless it is restored
        // here, and `WM_DESTROY` will never run. If `WM_CREATE` already failed, the window was
        // destroyed and `st` freed by `WM_NCDESTROY`; only touch it when it is still ours.
        if (g_state == st) {
            reEnableOwner(st);
            restoreCapture(st);
            g_state = nullptr;
            delete st;
        }
        return false;
    }
    st->hwnd = hwnd;
    // `CreateWindowExW` delivers the caption as `WM_SETTEXT` while `WM_CREATE` is still running on
    // this owned popup; set it once more now that the window and its state are complete, so the
    // approved caption is present even if the creation-time text was dropped.
    SetWindowTextW(hwnd, st->labels.caption.c_str());

    // Dark title bar, matching the app (the same attribute the engine's own SDL window sets).
    const BOOL dark = TRUE;
    if (FAILED(DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark)))) {
        DwmSetWindowAttribute(hwnd, 19, &dark, sizeof(dark));
    }

    ShowWindow(hwnd, SW_SHOW);

    // Size the frame from the layout's own measured client height (R4 F5): the same number the text
    // controls were laid out with, so nothing the dialog shows is clipped.
    {
        const int clientHeight = st->contentHeight > 0 ? st->contentHeight : MulDiv(332, scale, 96);
        RECT frame = { 0, 0, MulDiv(460, scale, 96), clientHeight };
        AdjustWindowRectExForDpi(&frame, WS_CAPTION | WS_SYSMENU | WS_POPUP, FALSE, 0, dpi);
        const int framedWidth = frame.right - frame.left;
        const int framedHeight = frame.bottom - frame.top;
        const int framedX = monitorInfo.rcWork.left
                            + ((monitorInfo.rcWork.right - monitorInfo.rcWork.left) - framedWidth) / 2;
        const int framedY = monitorInfo.rcWork.top
                            + ((monitorInfo.rcWork.bottom - monitorInfo.rcWork.top) - framedHeight) / 2;
        SetWindowPos(hwnd, nullptr, framedX, framedY, framedWidth, framedHeight,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
    // The owner was disabled before the first capture release (R7 F1) and is re-enabled by
    // `finish()` or the two failure blocks above.
    activateWindow(hwnd, selectedOption(st));
    return true;
}

inline void EndChoiceDialog::dismissWithoutAnswer()
{
    using namespace end_choice_detail;
    if (!g_state) {
        return;
    }
    finish(EndChoice::None);
}

inline void EndChoiceDialog::attachStreamWindow(HWND hwnd, SDL_Window* sdlWindow, DWORD ownerThreadId)
{
    using namespace end_choice_detail;
    if (!hwnd || !IsWindow(hwnd)) {
        return;
    }
    if (g_streamSubclassed && g_streamHwnd == hwnd) {
        g_streamWindow = sdlWindow;
        g_streamThread = ownerThreadId;
        return;
    }
    detachStreamWindow();
#ifdef SEATHUB_DIALOG_TEST_ACCESS
    ++g_attachCalls;
    g_attachLastHwnd = reinterpret_cast<unsigned long long>(hwnd);
#endif
    g_streamHwnd = hwnd;
    g_streamWindow = sdlWindow;
    g_streamThread = ownerThreadId;
    g_streamSubclassed = SetWindowSubclass(hwnd, streamWindowProc, 1, 0) != FALSE;

    // CUST-22 / ADR-0176 (T3 handoff): a question opened over the Qt window while connecting
    // follows the stream window the moment the engine shows it. The old owner is handed its input
    // back, the new owner's own enabled state is snapshotted and disabled, and the engine's capture
    // is released exactly as it is for a question opened over the stream directly.
    State* st = g_state;
    if (!st || st->closed || !IsWindow(st->hwnd)) {
        return;
    }
    // CR-02 floor: the handoff is the moment a connecting question becomes the stream's question. If
    // the run already confirmed its stream, the free deck must not survive the move; the upgrade is
    // monotone, so a question the server had drawn as active is untouched.
    if (g_runStreamConfirmed && g_runStreamConfirmed()) {
        upgradeOpenQuestionToActiveStream();
    }
    reEnableOwner(st);
    if (st->sdlWindow && st->sdlWindow != sdlWindow) {
        restoreCapture(st);
    }
    st->owner = hwnd;
    st->sdlWindow = sdlWindow;
    st->sdlWindowId = sdlWindow ? SDL_GetWindowID(sdlWindow) : 0;
    st->ownerWasEnabled = IsWindowEnabled(hwnd) != FALSE;
    if (st->ownerWasEnabled) {
        EnableWindow(hwnd, FALSE);
    }
    SetWindowLongPtrW(st->hwnd, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(hwnd));
    // The engine shows its SDL window before it turns capture on (post-decoder), so this handoff may
    // find nothing to release. Arm the retry the shared watch runs on every SDL event; when capture
    // is already on (a re-own), release it immediately.
    st->capturePending = true;
    if (snapshotCapture(st)) {
        applyRelease(st);
        st->capturePending = false;
    }
    RECT ownerRect = {};
    GetWindowRect(hwnd, &ownerRect);
    RECT dialogRect = {};
    GetWindowRect(st->hwnd, &dialogRect);
    const int width = dialogRect.right - dialogRect.left;
    const int height = dialogRect.bottom - dialogRect.top;
    SetWindowPos(st->hwnd, HWND_TOP, ownerRect.left + (ownerRect.right - ownerRect.left - width) / 2,
                 ownerRect.top + (ownerRect.bottom - ownerRect.top - height) / 2, 0, 0,
                 SWP_NOSIZE | SWP_NOACTIVATE);
    activateWindow(st->hwnd, selectedOption(st));
}

inline void EndChoiceDialog::detachStreamWindow()
{
    using namespace end_choice_detail;
    if (g_streamSubclassed && g_streamHwnd && IsWindow(g_streamHwnd)) {
        RemoveWindowSubclass(g_streamHwnd, streamWindowProc, 1);
    }
    g_streamSubclassed = false;
    g_streamHwnd = nullptr;
    g_streamWindow = nullptr;
    g_streamThread = 0;
}

inline EndRequest EndChoiceDialog::requestOverStream()
{
    using namespace end_choice_detail;
    // Read now, not at bind time: `connectionStarted` may arrive after `beginRun` (it always does).
    const bool activeStream = g_runStreamConfirmed ? g_runStreamConfirmed() : false;
    return requestOverStream(activeStream);
}

inline EndRequest EndChoiceDialog::requestOverStream(bool activeStream, const EndChoiceAnswer& first)
{
    using namespace end_choice_detail;
#ifdef SEATHUB_DIALOG_TEST_ACCESS
    g_lastRequest = EndRequest::Failed;
#endif
    if (g_state) {
        // H13: a closed State must never return `Opened`; the facade re-asks after
        // `WM_NCDESTROY` has cleared it.
        if (g_state->closed) {
            return EndRequest::Failed;
        }
        // CR-02: a caller that states the stream is live (the server's own ACTIVE word on the lost
        // Cancel) must not be answered with a free deck that was opened before it. Monotone, so the
        // reverse never happens.
        if (activeStream) {
            upgradeOpenQuestionToActiveStream();
        }
        bringToFront();
#ifdef SEATHUB_DIALOG_TEST_ACCESS
        g_lastRequest = EndRequest::Opened;
#endif
        return EndRequest::Opened;
    }
    if (!g_streamHwnd || !IsWindow(g_streamHwnd) || !g_streamWindow) {
        return EndRequest::NoStream;
    }
    // Only ever created on the stream window's own thread: a request from anywhere else is refused
    // rather than crossing a thread boundary with a window handle.
    if (GetCurrentThreadId() != g_streamThread) {
        return EndRequest::Failed;
    }
    const AnswerSink sink = g_runAnswer;
    const bool opened = show(g_streamHwnd, g_streamWindow, EndChoiceLabels::approved(activeStream),
                             [sink](EndChoice choice) {
                                 if (choice == EndChoice::None || !sink) {
                                     return;
                                 }
                                 // H13: hand the answer over exactly as it was drawn and chosen,
                                 // captured now, so no later relabel can rewrite it.
                                 EndChoiceAnswer answer;
                                 answer.hold = choice == EndChoice::Hold;
                                 answer.holdMinutes =
                                     answer.hold ? g_lastHoldMinutes : -1;
                                 answer.activeTerms = g_lastAnswerActive;
                                 sink(answer);
                             },
                             first);
    return opened ? EndRequest::Opened : EndRequest::Failed;
}

inline void EndChoiceDialog::beginRun(AnswerSink sink, StreamConfirmedFn streamConfirmed)
{
    using namespace end_choice_detail;
    // R4 F1: the run brackets the stream, not a question that has no stream window of its own yet.
    // A question opened over the Qt window while connecting belongs to this attempt and survives
    // `beginRun`; only one already owned by a (previous) SDL window is dismissed here.
    if (g_state && g_state->sdlWindow) {
        finish(EndChoice::None);
    }
    detachStreamWindow();
    g_ownerDestroyedOpen = false;
    g_runAnswer = std::move(sink);
    g_runStreamConfirmed = std::move(streamConfirmed);
    g_stop = nullptr;
    g_stopPending = false;
    g_stopLogged = false;
}

inline void EndChoiceDialog::endRun()
{
    using namespace end_choice_detail;
    if (g_state) {
        finish(EndChoice::None);
    }
    detachStreamWindow();
    g_ownerDestroyedOpen = false;
    g_runAnswer = nullptr;
    g_runStreamConfirmed = nullptr;
    g_stop = nullptr;
    g_stopPending = false;
    g_stopLogged = false;
}

inline void EndChoiceDialog::noteStreamConfirmed()
{
    // CR-02: the run's stream is confirmed. Upgrade an open free question in place; anything else
    // (no question, a question already active) is a no-op.
    end_choice_detail::upgradeOpenQuestionToActiveStream();
}

inline void EndChoiceDialog::requestStop(StopFn stop)
{
    using namespace end_choice_detail;
    g_stop = std::move(stop);
    g_stopPending = false;
    g_stopLogged = false;
    if (!g_stop) {
        return;
    }
    // `g_stop` pushes an SDL_QUIT, and SDL runs the installed event watches from inside
    // `SDL_PushEvent`. The pending flag is therefore cleared BEFORE the call: otherwise a push that
    // succeeds re-enters `windowWatch` with the flag still set and recurses without bound.
    const bool landed = g_stop();
    if (!landed) {
        g_stopPending = true;
        if (!g_stopLogged) {
            // The first refusal is logged once; the push is retried on every subsequent SDL event
            // until it succeeds (D-04: no deadline, so no attempt cap).
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "SeatHub: SDL_PushEvent() for SDL_QUIT failed, will retry: %s",
                        SDL_GetError());
            g_stopLogged = true;
        }
    }
}

#ifdef SEATHUB_DIALOG_TEST_ACCESS
inline EndChoiceDialog::TestHandles EndChoiceDialog::testHandles()
{
    TestHandles handles;
    if (end_choice_detail::g_state) {
        handles.dialog = end_choice_detail::g_state->hwnd;
        handles.headingEn = end_choice_detail::g_state->headingEn;
        handles.headingAr = end_choice_detail::g_state->headingAr;
        handles.bodyEn = end_choice_detail::g_state->bodyEn;
        handles.bodyAr = end_choice_detail::g_state->bodyAr;
        handles.costEn = end_choice_detail::g_state->costEn;
        handles.costAr = end_choice_detail::g_state->costAr;
        handles.hold = end_choice_detail::g_state->hold;
        handles.holdAr = end_choice_detail::g_state->holdAr;
        handles.length10 = end_choice_detail::g_state->length10;
        handles.length30 = end_choice_detail::g_state->length30;
        handles.length60 = end_choice_detail::g_state->length60;
        handles.lengthNoLimit = end_choice_detail::g_state->lengthNoLimit;
        handles.stop = end_choice_detail::g_state->stop;
        handles.stopAr = end_choice_detail::g_state->stopAr;
        handles.end = end_choice_detail::g_state->end;
        handles.keep = end_choice_detail::g_state->keep;
    }
    return handles;
}
#endif

} // namespace seathub

#else // !_WIN32

namespace seathub {

enum class EndChoice { None, Hold, Stop };
enum class EndRequest { NoStream, Opened, Failed };

struct EndChoiceLabels
{
    bool activeStream = false;
    static EndChoiceLabels approved(bool activeStream)
    {
        EndChoiceLabels labels;
        labels.activeStream = activeStream;
        return labels;
    }
};

class EndChoiceDialog
{
public:
    using Result = std::function<void(EndChoice)>;
    using AnswerSink = std::function<void(const EndChoiceAnswer& answer)>;
    using StopFn = std::function<bool()>;
    static int chosenHoldMinutes() { return -1; }
    static bool chosenHoldDisclosed() { return false; }
    static bool chosenAnswerActiveStream() { return false; }
    static void forgetLastAnswer() {}
    static bool show(void*, void*, const EndChoiceLabels&, Result,
                     const EndChoiceAnswer& = EndChoiceAnswer{true, 10, false})
    {
        return false;
    }
    static bool isOpen() { return false; }
    static int openQuestionNumber() { return 0; }
    static bool questionWasTornDownOpen() { return false; }
    static void bringToFront() {}
    static void dismissWithoutAnswer() {}
    static void attachStreamWindow(void*, void*, unsigned long) {}
    static void detachStreamWindow() {}
    static EndRequest requestOverStream() { return EndRequest::NoStream; }
    static EndRequest requestOverStream(bool,
                                        const EndChoiceAnswer& = EndChoiceAnswer{true, 10, false})
    {
        return EndRequest::NoStream;
    }
    static void beginRun(AnswerSink, StreamConfirmedFn) {}
    static void noteStreamConfirmed() {}
    static void endRun() {}
    static void requestStop(StopFn) {}
    static int SDLCALL watchEvent(void*, SDL_Event*) { return 0; }
};

} // namespace seathub

#endif // _WIN32
