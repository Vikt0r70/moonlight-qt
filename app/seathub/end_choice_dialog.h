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

    static EndChoiceLabels approved();
};

class EndChoiceDialog
{
public:
    using Result = std::function<void(EndChoice)>;
    using AnswerSink = std::function<void(bool hold)>;
    using StopFn = std::function<bool()>;

    /// The length the customer chose for a Hold answer, read after the sink ran: 10, 30 or 60 whole
    /// minutes, 0 for `No limit`, and -1 when the answer was not a hold or no length was read. The
    /// sink keeps its one-boolean shape, so every existing recipient keeps working unchanged; the
    /// facade reads this beside the boolean and puts it in the End body as `hold_minutes`.
    static int chosenHoldMinutes();

    /// Show the one question. `owner` is the Qt window before a stream, or the SDL stream window
    /// during one; `sdlWindow` is null on the Qt path (no stream capture exists yet). Returns false
    /// when nothing could be created; an already-open question is brought to the front and reported
    /// true. `result` runs once, on this window's thread, in `WM_DESTROY`.
    static bool show(HWND owner, SDL_Window* sdlWindow, const EndChoiceLabels& labels, Result result);

    static bool isOpen();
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
    static EndRequest requestOverStream();

    /// One engine run: binds the answer recipient the whole run shares and clears the previous
    /// run's state. `endRun` closes a question the stream outlived without an answer, then detaches.
    static void beginRun(AnswerSink sink);
    static void endRun();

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
    EndChoiceLabels labels;
    EndChoiceDialog::Result result;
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
inline HWND g_streamHwnd = nullptr;
inline SDL_Window* g_streamWindow = nullptr;
inline DWORD g_streamThread = 0;
inline bool g_streamSubclassed = false;
inline EndChoiceDialog::AnswerSink g_runAnswer;
/// The length of the last answered question (10/30/60, 0 = no limit, -1 = no hold length read).
inline int g_lastHoldMinutes = -1;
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
        activateWindow(st->hwnd, st->hold);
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

inline LRESULT CALLBACK buttonProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam,
                                   UINT_PTR, DWORD_PTR)
{
    switch (message) {
    case WM_KEYDOWN:
        if (wParam == VK_TAB) {
            cycleFocus(window, (GetKeyState(VK_SHIFT) & 0x8000) != 0);
            return 0;
        }
        if (wParam == VK_RETURN) {
            // On a radio this selects only; on an action button it commits/dismisses. This is why
            // focus starts on the ticked option and confirmation is a separate press.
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
    for (HWND button : { st->hold, st->stop, st->length10, st->length30, st->length60,
                         st->lengthNoLimit, st->end, st->keep }) {
        if (!SetWindowSubclass(button, buttonProc, 1, 0)) {
            return false;
        }
    }
    CheckRadioButton(st->hwnd, kIdHold, kIdStop, kIdHold);
    // `10 minutes` is ticked with `Hold my seat`, so the End body always carries a length
    // (`docs/spec/copy.md` § In session).
    CheckRadioButton(st->hwnd, kIdLength10, kIdLengthNoLimit, kIdLength10);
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
        SetFocus(state->hold);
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
            const bool hold = IsDlgButtonChecked(st ? st->hwnd : hwnd, kIdHold) == BST_CHECKED;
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

inline EndChoiceLabels EndChoiceLabels::approved()
{
    // Both approved scripts, always together. Arabic is drawn under its English line inside the same
    // control; there is no language switch and no mirrored layout (ADR-0043).
    EndChoiceLabels labels;
    labels.caption = L"End session?";
    labels.headingEn = L"End session?";
    labels.headingAr = L"إنهاء الجلسة؟";
    labels.bodyEn = L"Unused minutes stay in your account.";
    labels.bodyAr = L"الدقائق غير المستخدمة تبقى في حسابك.";
    labels.costEn = L"Hold my seat uses 1 wallet minute for each full minute you hold the PC, up to "
                    L"the length you choose. Cancel my session costs at least 5 minutes, and a longer "
                    L"session pays only what it used.";
    labels.costAr = L"يُخصم من رصيدك دقيقة واحدة مقابل كل دقيقة كاملة تحتفظ فيها بالجهاز، بحسب المدة "
                     L"التي تختارها. الإلغاء يكلفك 5 دقائق على الأقل، والجلسة الأطول تُحسب حسب "
                     L"استخدامها.";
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

inline bool EndChoiceDialog::isOpen()
{
    return end_choice_detail::g_state != nullptr;
}

inline void EndChoiceDialog::bringToFront()
{
    end_choice_detail::State* st = end_choice_detail::g_state;
    if (!st) {
        return;
    }
    SetWindowPos(st->hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    end_choice_detail::activateWindow(st->hwnd, st->hold);
}

inline bool EndChoiceDialog::show(HWND owner, SDL_Window* sdlWindow, const EndChoiceLabels& labels,
                                  Result result)
{
    using namespace end_choice_detail;
    if (g_state) {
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
    activateWindow(hwnd, st->hold);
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
    activateWindow(st->hwnd, st->hold);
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
#ifdef SEATHUB_DIALOG_TEST_ACCESS
    g_lastRequest = EndRequest::Failed;
#endif
    if (g_state) {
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
    const bool opened = show(g_streamHwnd, g_streamWindow, EndChoiceLabels::approved(),
                             [sink](EndChoice choice) {
                                 if (choice == EndChoice::None || !sink) {
                                     return;
                                 }
                                 // The adapter records the one boolean and then decides when to
                                 // stop the stream (after the End has been saved and dispatched).
                                 sink(choice == EndChoice::Hold);
                             });
    return opened ? EndRequest::Opened : EndRequest::Failed;
}

inline void EndChoiceDialog::beginRun(AnswerSink sink)
{
    using namespace end_choice_detail;
    // R4 F1: the run brackets the stream, not a question that has no stream window of its own yet.
    // A question opened over the Qt window while connecting belongs to this attempt and survives
    // `beginRun`; only one already owned by a (previous) SDL window is dismissed here.
    if (g_state && g_state->sdlWindow) {
        finish(EndChoice::None);
    }
    detachStreamWindow();
    g_runAnswer = std::move(sink);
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
    g_runAnswer = nullptr;
    g_stop = nullptr;
    g_stopPending = false;
    g_stopLogged = false;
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
    static EndChoiceLabels approved() { return EndChoiceLabels(); }
};

class EndChoiceDialog
{
public:
    using Result = std::function<void(EndChoice)>;
    using AnswerSink = std::function<void(bool hold)>;
    using StopFn = std::function<bool()>;
    static int chosenHoldMinutes() { return -1; }
    static bool show(void*, void*, const EndChoiceLabels&, Result) { return false; }
    static bool isOpen() { return false; }
    static void bringToFront() {}
    static void dismissWithoutAnswer() {}
    static void attachStreamWindow(void*, void*, unsigned long) {}
    static void detachStreamWindow() {}
    static EndRequest requestOverStream() { return EndRequest::NoStream; }
    static void beginRun(AnswerSink) {}
    static void endRun() {}
    static void requestStop(StopFn) {}
    static int SDLCALL watchEvent(void*, SDL_Event*) { return 0; }
};

} // namespace seathub

#endif // _WIN32
