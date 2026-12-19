// tst_end_choice — the owner's 2026-11-28 condition, as executable proof (CUST-22, ADR-0176):
// "make sure when we are making this overlay that it's clicable and stuff ... keep that somethign
// to test real good".
//
// This suite links no engine, no facade and no network. It creates a real SDL window the way the
// client does in each of its three display modes, attaches the one end dialog to it exactly as the
// SHOWN watch does in production, and then drives the *real* Win32 window: `SendInput` clicks whose
// target is decided by `WindowFromPoint`, the dialog's own Tab/Shift+Tab/Enter/Escape contract, the
// click-and-confirm model (Enter on an option never confirms), `WM_CLOSE` consumed instead of
// becoming `SDL_QUIT`, shutdown messages passing through, per-monitor DPI, both approved scripts,
// a retried `SDL_QUIT`, all-or-nothing setup rollback, and the capture state - relative mouse mode,
// mouse rectangle, keyboard grab, cursor - before the question, while it is open, and after every
// way it closes, including production teardown.
//
// A screenshot or a visible window would prove none of that: a dialog can be on screen and still be
// unclickable because relative mode hides the cursor or SDL's low-level hook swallows Escape.

#include <QtTest>

// SDL.h renames `main` to `SDL_main` unless this is set; the test owns its own `main` (QTEST_MAIN
// below) and links no SDL2main wrapper, exactly like the client's own entry point.
#define SDL_MAIN_HANDLED
#include <SDL.h>

#include <windows.h>

#define SEATHUB_DIALOG_TEST_ACCESS
#include "seathub/end_choice_dialog.h"
#include "seathub/end_choice_trigger.h"

namespace detail = seathub::end_choice_detail;
using seathub::EndChoice;
using seathub::EndChoiceDialog;
using seathub::EndChoiceLabels;
using seathub::EndRequest;

namespace {

struct Mode
{
    QString name;
    Uint32 flags;
};

/// The three modes `settings_bridge.cpp:67` exposes, mapped the way `session.cpp:852-875` maps them:
/// `Fullscreen` is real SDL fullscreen (a `WS_POPUP` on a mode-set display, never DXGI exclusive -
/// `d3d11va.cpp:443-444`), `Borderless windowed` is `SDL_WINDOW_FULLSCREEN_DESKTOP`, `Windowed` is an
/// ordinary window. Fullscreen is entered at the desktop's own mode so the test never changes the
/// owner's display resolution.
Uint32 modeFlags(const QString& mode)
{
    if (mode == QLatin1String("Fullscreen")) {
        return SDL_WINDOW_SHOWN | SDL_WINDOW_FULLSCREEN;
    }
    if (mode == QLatin1String("Borderless windowed")) {
        return SDL_WINDOW_SHOWN | SDL_WINDOW_FULLSCREEN_DESKTOP;
    }
    return SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE;
}

/// Dispatch the Win32 messages this thread has. SDL events are pumped (which is what delivers the
/// SHOWN watch and SDL's own window notifications) but never drained, so a test can still prove a
/// quit event was or was not produced.
void pump(int milliseconds)
{
    const Uint32 deadline = SDL_GetTicks() + static_cast<Uint32>(milliseconds);
    do {
        SDL_PumpEvents();
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        SDL_Delay(5);
    } while (SDL_GetTicks() < deadline);
}

bool hasQuitEvent()
{
    SDL_PumpEvents();
    SDL_Event events[64];
    return SDL_PeepEvents(events, 64, SDL_PEEKEVENT, SDL_QUIT, SDL_QUIT) > 0;
}

void dropQuitEvents()
{
    SDL_PumpEvents();
    SDL_Event events[64];
    SDL_PeepEvents(events, 64, SDL_GETEVENT, SDL_QUIT, SDL_QUIT);
}

void realClick(HWND control)
{
    RECT rect = {};
    GetClientRect(control, &rect);
    POINT point = { (rect.right - rect.left) / 2, (rect.bottom - rect.top) / 2 };
    ClientToScreen(control, &point);
    // A synthetic click is only a click if the question is active and no other window covers the
    // control at that instant. bringToFront() is what the customer's own click on a visible dialog
    // does; the hit test that precedes every click still proves ownership, not topmost. Retry
    // because Windows can refuse SetForegroundWindow while another process holds the foreground
    // lock, and a busy desktop can put another window over the point between test steps.
    for (int attempt = 0; attempt < 8; ++attempt) {
        if (detail::g_state) {
            EndChoiceDialog::bringToFront();
        }
        pump(20);
        if (!detail::g_state
            || (::GetForegroundWindow() == detail::g_state->hwnd
                && ::WindowFromPoint(point) == control)) {
            break;
        }
        QTest::qWait(50);
    }
    // One atomic batch: move to the normalised virtual-desktop coordinate, then a real left
    // down/up through SendInput. A separate SetCursorPos can lose the position to another process
    // between the two calls (and has, on this desktop), which produced clicks that landed nowhere.
    const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int vw = qMax(1, GetSystemMetrics(SM_CXVIRTUALSCREEN) - 1);
    const int vh = qMax(1, GetSystemMetrics(SM_CYVIRTUALSCREEN) - 1);
    INPUT inputs[3] = {};
    inputs[0].type = INPUT_MOUSE;
    inputs[0].mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    inputs[0].mi.dx = static_cast<LONG>(qint64(point.x - vx) * 65535 / vw);
    inputs[0].mi.dy = static_cast<LONG>(qint64(point.y - vy) * 65535 / vh);
    inputs[1].type = INPUT_MOUSE;
    inputs[1].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    inputs[2].type = INPUT_MOUSE;
    inputs[2].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    SendInput(3, inputs, sizeof(INPUT));
}

void pressKey(WORD key, bool shift = false)
{
    INPUT inputs[4] = {};
    int count = 0;
    if (shift) {
        inputs[count].type = INPUT_KEYBOARD;
        inputs[count].ki.wVk = VK_SHIFT;
        ++count;
    }
    inputs[count].type = INPUT_KEYBOARD;
    inputs[count].ki.wVk = key;
    ++count;
    inputs[count].type = INPUT_KEYBOARD;
    inputs[count].ki.wVk = key;
    inputs[count].ki.dwFlags = KEYEVENTF_KEYUP;
    ++count;
    if (shift) {
        inputs[count].type = INPUT_KEYBOARD;
        inputs[count].ki.wVk = VK_SHIFT;
        inputs[count].ki.dwFlags = KEYEVENTF_KEYUP;
        ++count;
    }
    SendInput(count, inputs, sizeof(INPUT));
}

QString windowText(HWND window)
{
    const int length = GetWindowTextLengthW(window);
    std::wstring text(static_cast<size_t>(length) + 1, L'\0');
    GetWindowTextW(window, text.data(), length + 1);
    return QString::fromWCharArray(text.c_str());
}

/// The height the control's own text needs at its own font and current width, measured exactly as
/// the dialog lays it out (`DT_CALCRECT | DT_WORDBREAK`). Used to prove no approved string is
/// clipped by a fixed rectangle (R4 F5).
int measuredTextHeight(HWND control)
{
    RECT client = {};
    GetClientRect(control, &client);
    const int width = client.right - client.left;
    const int length = GetWindowTextLengthW(control);
    std::wstring text(static_cast<size_t>(length) + 1, L'\0');
    GetWindowTextW(control, text.data(), length + 1);
    HFONT font = reinterpret_cast<HFONT>(SendMessageW(control, WM_GETFONT, 0, 0));
    HDC dc = GetDC(control);
    HFONT previous = font ? reinterpret_cast<HFONT>(SelectObject(dc, font)) : nullptr;
    RECT measured = { 0, 0, width, 0 };
    DrawTextW(dc, text.c_str(), -1, &measured, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    if (previous) {
        SelectObject(dc, previous);
    }
    ReleaseDC(control, dc);
    return measured.bottom - measured.top;
}

/// A stand-in for the engine adapter's slot: `seathub::queueEndChoice()` must reach exactly this.
class TriggerTarget : public QObject
{
    Q_OBJECT

public:
    int calls = 0;

public slots:
    void openEndChoiceOverStream() { ++calls; }
};

} // namespace

class TestEndChoice : public QObject
{
    Q_OBJECT

private slots:
    void cleanup()
    {
        // A failed assertion aborts its test before its own teardown; every question and SDL window
        // is closed here so one RED cannot cascade into the next test.
        EndChoiceDialog::endRun();
        if (EndChoiceDialog::isOpen()) {
            qWarning() << "cleanup left a question: state" << detail::g_state << "closed"
                       << (detail::g_state ? detail::g_state->closed : -1) << "hwnd"
                       << (detail::g_state ? detail::g_state->hwnd : nullptr) << "valid"
                       << (detail::g_state ? IsWindow(detail::g_state->hwnd) : 0);
        }
        // SDL capture state is process-global: a failed row must not leak relative mode or a keyboard
        // grab into the next row, where it would make the handoff look already-snapshotted.
        SDL_SetRelativeMouseMode(SDL_FALSE);
        if (SDL_GetRelativeMouseMode() != SDL_FALSE) {
            qWarning() << "cleanup could not clear relative mode";
        }
        SDL_ShowCursor(SDL_ENABLE);
        if (m_window) {
            SDL_SetWindowKeyboardGrab(m_window, SDL_FALSE);
            SDL_SetWindowMouseRect(m_window, nullptr);
            SDL_DestroyWindow(m_window);
            m_window = nullptr;
        }
        m_streamHwnd = nullptr;
        dropQuitEvents();
    }

private:
    SDL_Window* m_window = nullptr;
    HWND m_streamHwnd = nullptr;
    QVector<bool> m_answers;

    HWND streamHandleFromSdl()
    {
        SDL_SysWMinfo info;
        SDL_VERSION(&info.version);
        if (!m_window || !SDL_GetWindowWMInfo(m_window, &info)
            || info.subsystem != SDL_SYSWM_WINDOWS) {
            return nullptr;
        }
        return info.info.win.window;
    }

    void createStreamWindow(const QString& mode)
    {
        // One engine run per stream window, exactly as `MoonlightEngineSession::run()` opens it: the
        // run binds the one answer recipient and clears the previous state, then registers the watch
        // - and the watch must already be up, because SHOWN is emitted as the window is created.
        m_answers.clear();
        // CR-01: this suite drives the explicit fact through `requestOverStream(bool)`. The native X
        // path (the run's own provider) is covered by `tst_stream_close`, which is hidden-safe.
        EndChoiceDialog::beginRun([this](const EndChoiceAnswer& a) { m_answers.append(a.hold); },
                                  [] { return false; });
        SDL_AddEventWatch(&EndChoiceDialog::watchEvent, nullptr);
        if (mode == QLatin1String("Fullscreen")) {
            SDL_DisplayMode desktop = {};
            SDL_GetDesktopDisplayMode(0, &desktop);
            m_window = SDL_CreateWindow("tst_end_choice", SDL_WINDOWPOS_CENTERED,
                                        SDL_WINDOWPOS_CENTERED, desktop.w, desktop.h,
                                        modeFlags(mode));
        } else {
            m_window = SDL_CreateWindow("tst_end_choice", SDL_WINDOWPOS_CENTERED,
                                        SDL_WINDOWPOS_CENTERED, 960, 540, modeFlags(mode));
        }
        QVERIFY(m_window);
        SDL_ShowWindow(m_window);
        SDL_RaiseWindow(m_window);

        // The SHOWN watch remembers the real stream window (never a hidden probe window) and
        // installs the WM_CLOSE subclass. Pin the exact handle this test created: the watch is
        // process-global, so any queued SHOWN from another SDL window must not be mistaken for ours.
        const HWND expected = streamHandleFromSdl();
        QVERIFY(expected);
        for (int i = 0; i < 200 && detail::g_streamHwnd != expected; ++i) {
            pump(10);
        }
        QCOMPARE(detail::g_streamHwnd, expected);
        m_streamHwnd = expected;
        QVERIFY2(m_streamHwnd, "the SHOWN watch must remember the stream window");
        SDL_DelEventWatch(&EndChoiceDialog::watchEvent, nullptr);
    }

    void destroyStreamWindow()
    {
        EndChoiceDialog::endRun();
        if (m_window) {
            SDL_DestroyWindow(m_window);
            m_window = nullptr;
            m_streamHwnd = nullptr;
        }
        pump(20);
        dropQuitEvents();
    }

    void captureOn()
    {
        const SDL_Rect rect = { 10, 10, 100, 100 };
        // The stream window has the focus before capture is requested - SDL installs its low-level
        // keyboard hook for the focused window, exactly as a live session does.
        SDL_RaiseWindow(m_window);
        pump(60);
        // F9: SDL only installs the keyboard grab for a focused window. When Windows denies this
        // process the foreground (another app is active), the grab cannot be established; report
        // that row as unproven instead of failing a real behaviour.
        const DWORD streamThread = GetWindowThreadProcessId(m_streamHwnd, nullptr);
        GUITHREADINFO threadInfo = {};
        threadInfo.cbSize = sizeof(threadInfo);
        if (!GetGUIThreadInfo(streamThread, &threadInfo)
            || ::GetForegroundWindow() != m_streamHwnd) {
            QSKIP("Windows denied foreground to the stream window; the capture row is unproven");
        }
        SDL_SetRelativeMouseMode(SDL_TRUE);
        SDL_SetWindowMouseRect(m_window, &rect);
        SDL_SetWindowKeyboardGrab(m_window, SDL_TRUE);
        SDL_ShowCursor(SDL_DISABLE);
        QVERIFY2(SDL_GetWindowKeyboardGrab(m_window) == SDL_TRUE,
                 "the test's own capture must be active before the question opens");
    }

    void verifyCaptureReleased(const char* where)
    {
        QVERIFY2(SDL_GetRelativeMouseMode() == SDL_FALSE, where);
        QVERIFY2(SDL_GetWindowKeyboardGrab(m_window) == SDL_FALSE, where);
        QVERIFY2(SDL_GetWindowMouseRect(m_window) == nullptr, where);
        QCOMPARE(SDL_ShowCursor(SDL_QUERY), SDL_ENABLE);
    }

    void verifyCaptureRestored(const char* where)
    {
        // The stream window takes the focus back the way it does for a customer returning to the
        // game; SDL applies a keyboard grab on the focused window, so a grab requested while the
        // question still held focus is deferred until this point.
        SDL_RaiseWindow(m_window);
        pump(80);
        QVERIFY2(SDL_GetRelativeMouseMode() == SDL_TRUE, where);
        QVERIFY2(SDL_GetWindowKeyboardGrab(m_window) == SDL_TRUE, where);
        QVERIFY2(SDL_GetWindowMouseRect(m_window) != nullptr, where);
        QCOMPARE(SDL_ShowCursor(SDL_QUERY), SDL_DISABLE);
    }

    // 08-09 (H11, ADR-0203 AM-5): `activeStream` is the confirmed-stream context the caller knows,
    // exactly as the adapter passes it; it selects only the two cost lines.
    bool openQuestion(bool activeStream = false)
    {
        if (EndChoiceDialog::isOpen()) {
            EndChoiceDialog::dismissWithoutAnswer();
            pump(10);
        }
        if (EndChoiceDialog::requestOverStream(activeStream) != EndRequest::Opened) {
            return false;
        }
        pump(30);
        return EndChoiceDialog::isOpen();
    }

    static int focusedId()
    {
        HWND focused = GetFocus();
        return focused ? GetDlgCtrlID(focused) : -1;
    }

private slots:
    void initTestCase()
    {
        QVERIFY2(SDL_Init(SDL_INIT_VIDEO) == 0, SDL_GetError());
        // Match production (`app/main.cpp:584`): the stream must not minimize when the question
        // takes the foreground. The harness never runs main(), so it sets the same hint here.
        SDL_SetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, "0");
    }

    void cleanupTestCase()
    {
        SDL_Quit();
    }

    // 1. Visible, owned by the stream window in all three modes - ownership, not topmost, is what
    // keeps it above the stream (O4). The owner is disabled while it is open, so no click can reach
    // the video. Focus starts on the ticked option, not on a confirmation button.
    void theQuestionIsARealOwnedWindowWithTheTickedOptionFocused_data()
    {
        QTest::addColumn<QString>("mode");
        QTest::newRow("Fullscreen") << QStringLiteral("Fullscreen");
        QTest::newRow("Borderless windowed") << QStringLiteral("Borderless windowed");
        QTest::newRow("Windowed") << QStringLiteral("Windowed");
    }

    void theQuestionIsARealOwnedWindowWithTheTickedOptionFocused()
    {
        QFETCH(QString, mode);
        createStreamWindow(mode);
        QVERIFY(openQuestion());
        const HWND dialog = detail::g_state->hwnd;
        const auto handles = EndChoiceDialog::testHandles();

        QVERIFY(::IsWindowVisible(dialog));
        QCOMPARE(::GetWindow(dialog, GW_OWNER), detail::g_streamHwnd);
        // O4 (owner decision): ownership alone keeps the question above the stream in all three
        // modes. `aFullscreenStreamNeverCoversTheQuestion` is the real-click proof of that row.
        const bool topmost =
            (::GetWindowLongPtrW(dialog, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
        QVERIFY2(!topmost, "ownership alone must keep the question above the stream in every mode");
        QVERIFY2(!::IsWindowEnabled(detail::g_streamHwnd),
                 "the owner is disabled while the question is open");
        QCOMPARE(focusedId(), detail::kIdHold);
        QCOMPARE(::SendMessageW(handles.hold, BM_GETCHECK, 0, 0), BST_CHECKED);
        QCOMPARE(::SendMessageW(handles.stop, BM_GETCHECK, 0, 0), BST_UNCHECKED);

        EndChoiceDialog::dismissWithoutAnswer();
        pump(20);
        QVERIFY(::IsWindowEnabled(detail::g_streamHwnd));
        destroyStreamWindow();
    }

    // O4 (owner decision): a fullscreen stream must never cover the question. The row opens the
    // question over each display mode, proves the point at the End action's centre resolves to the
    // End action itself, and confirms with one real click. Topmost is not part of the rule: an owned
    // popup is above its owner in every mode on this desktop (recorded per row in ADR-0176).
    void aFullscreenStreamNeverCoversTheQuestion_data()
    {
        QTest::addColumn<QString>("mode");
        QTest::newRow("Fullscreen") << QStringLiteral("Fullscreen");
        QTest::newRow("Borderless windowed") << QStringLiteral("Borderless windowed");
        QTest::newRow("Windowed") << QStringLiteral("Windowed");
    }

    void aFullscreenStreamNeverCoversTheQuestion()
    {
        QFETCH(QString, mode);
        createStreamWindow(mode);
        QVERIFY(openQuestion());
        const HWND dialog = detail::g_state->hwnd;
        QVERIFY(::IsWindowVisible(dialog));
        QCOMPARE(::GetWindow(dialog, GW_OWNER), detail::g_streamHwnd);

        RECT endRect = {};
        GetWindowRect(detail::g_state->end, &endRect);
        const POINT endCentre = { (endRect.left + endRect.right) / 2,
                                  (endRect.top + endRect.bottom) / 2 };
        const HWND hit = ::WindowFromPoint(endCentre);
        qInfo() << "O4 row:" << mode << "hit:" << hit << "end:" << detail::g_state->end;
        QCOMPARE(hit, detail::g_state->end);

        realClick(detail::g_state->end);
        pump(60);
        QVERIFY(!EndChoiceDialog::isOpen());
        QCOMPARE(m_answers.size(), 1);
        QCOMPARE(m_answers.first(), true);
        qInfo() << "O4 row:" << mode << "answered:" << m_answers.first();

        destroyStreamWindow();
    }

    // 2. Real clicks, hit-tested. `WindowFromPoint` must resolve to the control and never to the
    // stream window. Clicking an option only selects it; the separate End action commits. A real
    // click on the video while the question is open sends nothing at all.
    void aRealClickSelectsThenConfirmsExactlyOnce_data()
    {
        QTest::addColumn<QString>("mode");
        QTest::newRow("Fullscreen") << QStringLiteral("Fullscreen");
        QTest::newRow("Borderless windowed") << QStringLiteral("Borderless windowed");
        QTest::newRow("Windowed") << QStringLiteral("Windowed");
    }

    void aRealClickSelectsThenConfirmsExactlyOnce()
    {
        QFETCH(QString, mode);
        createStreamWindow(mode);
        QVERIFY(openQuestion());
        const HWND dialog = detail::g_state->hwnd;

        RECT stopRect = {};
        GetClientRect(detail::g_state->stop, &stopRect);
        POINT stopCentre = { (stopRect.right - stopRect.left) / 2,
                             (stopRect.bottom - stopRect.top) / 2 };
        ClientToScreen(detail::g_state->stop, &stopCentre);
        QCOMPARE(::WindowFromPoint(stopCentre), detail::g_state->stop);
        realClick(detail::g_state->stop);
        pump(60);
        QVERIFY2(EndChoiceDialog::isOpen(), "clicking an option only selects it");
        QCOMPARE(::SendMessageW(detail::g_state->stop, BM_GETCHECK, 0, 0), BST_CHECKED);
        QCOMPARE(::SendMessageW(detail::g_state->hold, BM_GETCHECK, 0, 0), BST_UNCHECKED);
        QVERIFY(m_answers.isEmpty());

        // A real click outside the dialog, on the stream: the disabled owner means it reaches
        // neither SDL nor the question.
        POINT outside = { 20, 20 };
        ClientToScreen(detail::g_streamHwnd, &outside);
        const HWND outsideHit = ::WindowFromPoint(outside);
        QCOMPARE(outsideHit, detail::g_streamHwnd);
        SetCursorPos(outside.x, outside.y);
        INPUT click[2] = {};
        click[0].type = INPUT_MOUSE;
        click[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
        click[1].type = INPUT_MOUSE;
        click[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
        SendInput(2, click, sizeof(INPUT));
        pump(40);
        QVERIFY2(EndChoiceDialog::isOpen(), "a click on the video must not close the question");
        QVERIFY(m_answers.isEmpty());
        QCOMPARE(SDL_ShowCursor(SDL_QUERY), SDL_ENABLE);
        // A click on the video must not close the question (asserted above). If the environment's
        // console happened to come forward over the fullscreen stream, put the question back in
        // front before confirming, exactly as a customer's next click on it would.
        EndChoiceDialog::bringToFront();

        RECT endRect = {};
        GetClientRect(detail::g_state->end, &endRect);
        POINT endCentre = { (endRect.right - endRect.left) / 2,
                            (endRect.bottom - endRect.top) / 2 };
        ClientToScreen(detail::g_state->end, &endCentre);
        const HWND endHit = ::WindowFromPoint(endCentre);
        qInfo() << "aRealClick end hit:" << endHit << "end:" << detail::g_state->end
                << "stream:" << detail::g_streamHwnd << "dialog:" << detail::g_state->hwnd;
        QCOMPARE(endHit, detail::g_state->end);
        realClick(detail::g_state->end);
        pump(60);
        QVERIFY(!EndChoiceDialog::isOpen());
        QCOMPARE(m_answers.size(), 1);
        QCOMPARE(m_answers.first(), false);

        // And the default Hold takes a real confirmation too, not only Enter.
        QVERIFY(openQuestion());
        realClick(detail::g_state->end);
        pump(60);
        QCOMPARE(m_answers.size(), 2);
        QVERIFY2(m_answers.last(), "the default option is Hold");

        // `Keep playing` is a real click as well and records no answer.
        QVERIFY(openQuestion());
        realClick(detail::g_state->keep);
        pump(60);
        QVERIFY(!EndChoiceDialog::isOpen());
        QCOMPARE(m_answers.size(), 2);

        destroyStreamWindow();
    }

    // 3. The keyboard contract, because SDL's pump never calls IsDialogMessage: focus starts on the
    // ticked Hold, Tab visits all eight controls in their laid-out order - the ticked `Hold my seat`,
    // its four lengths (`10 minutes`, `30 minutes`, `1 hour`, `No limit`), `Cancel my session`,
    // `End session` and `Keep playing` - Enter on an option only selects, Enter on `End session`
    // confirms, Escape dismisses once with no answer.
    void tabAndEnterReachTheFocusedControlAndEscapeDismisses()
    {
        createStreamWindow(QStringLiteral("Windowed"));
        QVERIFY(openQuestion());
        QCOMPARE(focusedId(), detail::kIdHold);

        // Five Tabs from the ticked Hold: the four lengths in their drawn order, then the cancel.
        pressKey(VK_TAB);
        pump(40);
        QCOMPARE(focusedId(), detail::kIdLength10);
        pressKey(VK_TAB);
        pump(40);
        QCOMPARE(focusedId(), detail::kIdLength30);
        pressKey(VK_TAB);
        pump(40);
        QCOMPARE(focusedId(), detail::kIdLength60);
        pressKey(VK_TAB);
        pump(40);
        QCOMPARE(focusedId(), detail::kIdLengthNoLimit);
        pressKey(VK_TAB);
        pump(40);
        QCOMPARE(focusedId(), detail::kIdStop);

        pressKey(VK_RETURN); // selects Stop; it must not confirm
        pump(40);
        QVERIFY2(EndChoiceDialog::isOpen(), "Enter on an option never confirms the choice");
        QVERIFY(m_answers.isEmpty());
        QCOMPARE(::SendMessageW(detail::g_state->stop, BM_GETCHECK, 0, 0), BST_CHECKED);

        pressKey(VK_TAB);
        pump(40);
        QCOMPARE(focusedId(), detail::kIdEnd);
        pressKey(VK_RETURN);
        pump(60);
        QVERIFY(!EndChoiceDialog::isOpen());
        QCOMPARE(m_answers.size(), 1);
        QCOMPARE(m_answers.first(), false);
        m_answers.clear(); // the next phase asserts from zero; the answer above is counted already

        // Enter on the focused Hold option selects only; the tick was already there.
        QVERIFY(openQuestion());
        pressKey(VK_RETURN);
        pump(40);
        QVERIFY(EndChoiceDialog::isOpen());
        QVERIFY(m_answers.isEmpty());

        // Tab reaches Keep: seven Tabs from the ticked Hold (four lengths, stop, end, keep); Enter
        // there dismisses without an answer.
        pressKey(VK_TAB); // 10 minutes
        pressKey(VK_TAB); // 30 minutes
        pressKey(VK_TAB); // 1 hour
        pressKey(VK_TAB); // No limit
        pressKey(VK_TAB); // Cancel my session
        pressKey(VK_TAB); // End session
        pressKey(VK_TAB); // Keep playing
        pump(40);
        QCOMPARE(focusedId(), detail::kIdKeep);
        pressKey(VK_RETURN);
        pump(60);
        QVERIFY(!EndChoiceDialog::isOpen());
        QVERIFY(m_answers.isEmpty());

        // Shift+Tab from the first control wraps to the last.
        QVERIFY(openQuestion());
        QCOMPARE(focusedId(), detail::kIdHold);
        pressKey(VK_TAB, true);
        pump(40);
        QCOMPARE(focusedId(), detail::kIdKeep);

        pressKey(VK_ESCAPE);
        pump(60);
        QVERIFY(!EndChoiceDialog::isOpen());
        QVERIFY2(m_answers.isEmpty(), "a dismissal is never an answer - D-04 writes nothing");

        destroyStreamWindow();
    }

    // CUST-22 / ADR-0176 handoff, in the production order (R6 F1, R4 F5): the question opens over
    // the Qt window as the run starts, the Qt window is hidden, and only then does the engine create
    // its SDL window and turn its capture on after the decoder. The handoff must keep the question
    // open, re-own it to the stream, and release the capture the engine takes *later* (R5 F1).
    void theHandoffReleasesTheCaptureTheEngineTakesLater_data()
    {
        QTest::addColumn<QString>("mode");
        QTest::addColumn<QString>("answer");
        QTest::newRow("Fullscreen End") << QStringLiteral("Fullscreen") << QStringLiteral("End");
        QTest::newRow("Fullscreen Keep") << QStringLiteral("Fullscreen") << QStringLiteral("Keep");
        QTest::newRow("Borderless End") << QStringLiteral("Borderless windowed") << QStringLiteral("End");
        QTest::newRow("Borderless Keep") << QStringLiteral("Borderless windowed") << QStringLiteral("Keep");
        QTest::newRow("Windowed End") << QStringLiteral("Windowed") << QStringLiteral("End");
        QTest::newRow("Windowed Keep") << QStringLiteral("Windowed") << QStringLiteral("Keep");
    }

    void theHandoffReleasesTheCaptureTheEngineTakesLater()
    {
        QFETCH(QString, mode);
        QFETCH(QString, answer);
        HWND standIn = CreateWindowExW(0, L"STATIC", L"RentaPC", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                       60, 60, 420, 320, nullptr, nullptr,
                                       GetModuleHandleW(nullptr), nullptr);
        QVERIFY(standIn);
        QVERIFY(IsWindowVisible(standIn));
        QVERIFY(IsWindowEnabled(standIn));

        m_answers.clear();
        // The question below opens over the Qt window before any engine stream exists; the run's own
        // fact is therefore unstarted (CR-01 binds it, the handoff row does not need it).
        EndChoiceDialog::beginRun([this](const EndChoiceAnswer& a) { m_answers.append(a.hold); },
                                  [] { return false; });
        QVERIFY2(EndChoiceDialog::show(standIn, nullptr, EndChoiceLabels::approved(false),
                                       [this](EndChoice choice) {
                                           if (choice != EndChoice::None) {
                                               m_answers.append(choice == EndChoice::Hold);
                                           }
                                       }),
                 "the connecting-phase question must open over the Qt window");
        QVERIFY(!IsWindowEnabled(standIn));

        // Production order (`SessionSegue.qml:77-82`): the Qt window is hidden first, while the
        // question is already open, and the question must stay open across that moment.
        SDL_AddEventWatch(&EndChoiceDialog::watchEvent, nullptr);
        ShowWindow(standIn, SW_HIDE);
        pump(20);
        QVERIFY2(EndChoiceDialog::isOpen(), "hiding the Qt owner must not dismiss the question");

        // Then the engine creates and shows its own window (`session.cpp:1825`); SHOWN reaches the
        // shared watch and the question re-owns to it.
        const Uint32 flags = (modeFlags(mode) | SDL_WINDOW_HIDDEN) & ~SDL_WINDOW_SHOWN;
        m_window = SDL_CreateWindow("tst_end_choice", SDL_WINDOWPOS_CENTERED,
                                    SDL_WINDOWPOS_CENTERED, 960, 540, flags);
        QVERIFY(m_window);
        SDL_ShowWindow(m_window);
        const HWND expected = streamHandleFromSdl();
        QVERIFY(expected);
        for (int i = 0; i < 200 && detail::g_streamHwnd != expected; ++i) {
            pump(10);
        }
        QCOMPARE(detail::g_streamHwnd, expected);
        m_streamHwnd = expected;
        pump(30);

        // The post-decoder step (`session.cpp:2230-2232`, `input.cpp:311-333`): relative mode
        // always, the keyboard grab in the two fullscreen modes only.
        const bool grabsKeyboard = mode != QLatin1String("Windowed");
        SDL_SetRelativeMouseMode(SDL_TRUE);
        if (grabsKeyboard) {
            SDL_SetWindowKeyboardGrab(m_window, SDL_TRUE);
        }
        SDL_ShowCursor(SDL_DISABLE);
        SDL_Event wake;
        SDL_zero(wake);
        wake.type = SDL_USEREVENT;
        SDL_PushEvent(&wake);
        pump(40);

        const EndChoiceDialog::TestHandles handles = EndChoiceDialog::testHandles();
        QVERIFY(handles.dialog);
        QCOMPARE(GetWindow(handles.dialog, GW_OWNER), m_streamHwnd);
        QVERIFY(IsWindowVisible(handles.dialog));
        QVERIFY2(!IsWindowEnabled(m_streamHwnd),
                 "the stream owner must not receive the click that was meant for the question");
        QVERIFY2(IsWindowEnabled(standIn), "the Qt owner must get its input back after the handoff");
        if (SDL_GetRelativeMouseMode() != SDL_FALSE) {
            qWarning() << "capture handoff: retries" << detail::g_captureRetryCalls << "snapOk"
                       << detail::g_captureSnapshotOk << "pending"
                       << (detail::g_state ? detail::g_state->capturePending : -1) << "released"
                       << (detail::g_state ? detail::g_state->captureReleased : -1) << "rel"
                       << int(SDL_GetRelativeMouseMode());
        }
        QCOMPARE(SDL_GetRelativeMouseMode(), SDL_FALSE);
        QCOMPARE(SDL_ShowCursor(SDL_QUERY), SDL_ENABLE);
        QVERIFY2((SDL_GetWindowFlags(m_window) & SDL_WINDOW_KEYBOARD_GRABBED) == 0,
                 "the handoff must release the grab the engine took after it");

        const HWND control = answer == QLatin1String("End") ? handles.end : handles.keep;
        QVERIFY(control);
        RECT controlRect = {};
        GetWindowRect(control, &controlRect);
        const POINT controlCentre = { (controlRect.left + controlRect.right) / 2,
                                      (controlRect.top + controlRect.bottom) / 2 };
        QCOMPARE(::WindowFromPoint(controlCentre), control);
        realClick(control);
        pump(60);
        QVERIFY(!EndChoiceDialog::isOpen());
        if (answer == QLatin1String("End")) {
            QCOMPARE(m_answers.size(), 1);
            QCOMPARE(m_answers.first(), true);
        } else {
            // "Keep playing" is a dismissal: the question closes and no End is dispatched.
            QVERIFY2(m_answers.isEmpty(), "Keep playing must not produce an End answer");
        }
        QVERIFY2(IsWindowEnabled(m_streamHwnd), "closing must restore the stream owner's input");
        QCOMPARE(SDL_GetRelativeMouseMode(), SDL_TRUE);
        QCOMPARE(SDL_ShowCursor(SDL_QUERY), SDL_DISABLE);
        const bool grabbed = (SDL_GetWindowFlags(m_window) & SDL_WINDOW_KEYBOARD_GRABBED) != 0;
        QCOMPARE(grabbed, grabsKeyboard);

        SDL_DelEventWatch(&EndChoiceDialog::watchEvent, nullptr);
        EndChoiceDialog::endRun();
        SDL_DestroyWindow(m_window);
        m_window = nullptr;
        m_streamHwnd = nullptr;
        DestroyWindow(standIn);
        dropQuitEvents();
    }

    // 3b. A question asked while connecting (R4 F1): `beginRun` must not close a question that a
    // Qt owner opened before the stream window existed. It stays open, follows the stream and stays
    // clickable in all three display modes.
    void aQuestionAskedDuringPairingSurvivesTheStreamStart_data()
    {
        QTest::addColumn<QString>("mode");
        QTest::newRow("Fullscreen") << QStringLiteral("Fullscreen");
        QTest::newRow("Borderless windowed") << QStringLiteral("Borderless windowed");
        QTest::newRow("Windowed") << QStringLiteral("Windowed");
    }

    void aQuestionAskedDuringPairingSurvivesTheStreamStart()
    {
        QFETCH(QString, mode);
        HWND standIn = CreateWindowExW(0, L"STATIC", L"RentaPC", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                       80, 80, 420, 320, nullptr, nullptr,
                                       GetModuleHandleW(nullptr), nullptr);
        QVERIFY(standIn);
        m_answers.clear();
        qWarning() << "pairing start: state" << detail::g_state << "relative"
                   << int(SDL_GetRelativeMouseMode()) << "standInEnabled" << IsWindowEnabled(standIn);
        QVERIFY(EndChoiceDialog::show(standIn, nullptr, EndChoiceLabels::approved(false),
                                      [this](EndChoice choice) {
                                          if (choice != EndChoice::None) {
                                              m_answers.append(choice == EndChoice::Hold);
                                          }
                                      }));
        QVERIFY(EndChoiceDialog::isOpen());
        QVERIFY(!IsWindowEnabled(standIn));

        // The engine run starts while pairing has not completed: `beginRun` must not dismiss a
        // question that has no stream window of its own yet.
        createStreamWindow(mode);
        QVERIFY2(EndChoiceDialog::isOpen(),
                 "a pairing-time question must survive the stream start");
        const HWND dialog = detail::g_state->hwnd;
        QCOMPARE(GetWindow(dialog, GW_OWNER), m_streamHwnd);
        QVERIFY(IsWindowVisible(dialog));

        m_answers.clear();
        RECT endRect = {};
        GetWindowRect(detail::g_state->end, &endRect);
        const POINT endCentre = { (endRect.left + endRect.right) / 2,
                                  (endRect.top + endRect.bottom) / 2 };
        QCOMPARE(::WindowFromPoint(endCentre), detail::g_state->end);
        realClick(detail::g_state->end);
        pump(60);
        QVERIFY(!EndChoiceDialog::isOpen());
        QCOMPARE(m_answers.size(), 1);
        QCOMPARE(m_answers.first(), true);

        destroyStreamWindow();
        DestroyWindow(standIn);
    }

    // 4. The windowed X and the in-stream Q share this one path: WM_CLOSE is consumed by the
    // subclass, so SDL never turns it into SDL_QUIT, and a second X brings the same window forward
    // instead of opening a second one.
    void closingTheStreamWindowOpensTheSameQuestion()
    {
        createStreamWindow(QStringLiteral("Windowed"));
        QVERIFY(openQuestion());
        EndChoiceDialog::dismissWithoutAnswer();
        pump(20);

        dropQuitEvents();
        SendMessageW(m_streamHwnd, WM_CLOSE, 0, 0);
        pump(30);
        if (!EndChoiceDialog::isOpen()) {
            qWarning() << "WM_CLOSE outcome" << int(detail::g_lastRequest) << "stream"
                       << detail::g_streamHwnd << m_streamHwnd << "sdl"
                       << detail::g_streamWindow << "thread" << detail::g_streamThread
                       << GetCurrentThreadId() << "state" << detail::g_state << "ownerRej"
                       << detail::g_showOwnerRejected << "classRej"
                       << detail::g_showClassRejected << "createRej"
                       << detail::g_showCreateRejected << "err" << detail::g_showLastError
                       << "attaches" << detail::g_attachCalls << "lastAttach"
                       << Qt::hex << detail::g_attachLastHwnd;
        }
        QVERIFY(EndChoiceDialog::isOpen());
        const HWND first = detail::g_state->hwnd;
        QVERIFY2(!hasQuitEvent(), "WM_CLOSE must never become SDL_QUIT while it asks");

        SendMessageW(m_streamHwnd, WM_CLOSE, 0, 0);
        pump(30);
        QVERIFY(EndChoiceDialog::isOpen());
        QCOMPARE(detail::g_state->hwnd, first);
        QVERIFY(!hasQuitEvent());

        EndChoiceDialog::dismissWithoutAnswer();
        pump(20);
        destroyStreamWindow();
    }

    // 5. Capture: released before the window is shown, restored exactly after every close path -
    // answered, dismissed, independent end, and production teardown (SDL_DestroyWindow with the
    // question still up). This is the half of "clickable" a screenshot cannot show.
    void everyClosePathReleasesThenRestoresTheCapture_data()
    {
        QTest::addColumn<QString>("mode");
        QTest::addColumn<QString>("closing");
        QTest::newRow("answered Fullscreen") << QStringLiteral("Fullscreen") << QStringLiteral("answered");
        QTest::newRow("answered Borderless") << QStringLiteral("Borderless windowed") << QStringLiteral("answered");
        QTest::newRow("answered Windowed") << QStringLiteral("Windowed") << QStringLiteral("answered");
        QTest::newRow("dismissed Fullscreen") << QStringLiteral("Fullscreen") << QStringLiteral("dismissed");
        QTest::newRow("dismissed Windowed") << QStringLiteral("Windowed") << QStringLiteral("dismissed");
        QTest::newRow("independent Fullscreen") << QStringLiteral("Fullscreen") << QStringLiteral("independent");
        QTest::newRow("independent Windowed") << QStringLiteral("Windowed") << QStringLiteral("independent");
        QTest::newRow("teardown Windowed") << QStringLiteral("Windowed") << QStringLiteral("teardown");
    }

    void everyClosePathReleasesThenRestoresTheCapture()
    {
        QFETCH(QString, mode);
        QFETCH(QString, closing);
        createStreamWindow(mode);
        captureOn();
        QVERIFY(SDL_GetRelativeMouseMode() == SDL_TRUE);

        QVERIFY(openQuestion());
        verifyCaptureReleased("capture must be released before the question is usable");

        if (closing == QLatin1String("answered")) {
            realClick(detail::g_state->end);
            pump(60);
            QCOMPARE(m_answers.size(), 1);
            QCOMPARE(m_answers.first(), true);
        } else if (closing == QLatin1String("dismissed")) {
            pressKey(VK_ESCAPE);
            pump(60);
            QVERIFY(m_answers.isEmpty());
        } else if (closing == QLatin1String("independent")) {
            // The engine/network ended the stream on its own: endRun closes the question with no
            // answer, and the adapter must not treat that as consent.
            EndChoiceDialog::endRun();
            pump(20);
            QVERIFY(!EndChoiceDialog::isOpen());
            QVERIFY2(m_answers.isEmpty(), "an independent end is not consent");
        } else {
            // Production order: SDL_DestroyWindow starts by hiding the window while the question is
            // still open. It must stay open until its owner goes, and the restore must be skipped
            // on the dying window - SDL is never called on it, and the cursor is not re-hidden.
            SDL_HideWindow(m_window);
            pump(20);
            QVERIFY2(EndChoiceDialog::isOpen(),
                     "hiding the stream must not dismiss the question before teardown");
            SDL_DestroyWindow(m_window);
            m_window = nullptr;
            m_streamHwnd = nullptr;
            pump(40);
            QVERIFY(!EndChoiceDialog::isOpen());
            QVERIFY(m_answers.isEmpty());
            QCOMPARE(SDL_ShowCursor(SDL_QUERY), SDL_ENABLE);
            SDL_ShowCursor(SDL_ENABLE);
            dropQuitEvents();
            return;
        }

        verifyCaptureRestored("every close path restores the exact saved capture");
        destroyStreamWindow();
    }

    // 6. Shutdown passes straight through the subclass: a question must never block a log-off.
    void shutdownMessagesPassThroughAndNeverOpenTheQuestion()
    {
        createStreamWindow(QStringLiteral("Windowed"));
        QCOMPARE(SendMessageW(m_streamHwnd, WM_QUERYENDSESSION, 0, 0), TRUE);
        QCOMPARE(SendMessageW(m_streamHwnd, WM_ENDSESSION, TRUE, 0), 0);
        pump(20);
        QVERIFY(!EndChoiceDialog::isOpen());
        destroyStreamWindow();
    }

    // 7. One answer per run; a dismissal records none; a second request reuses the open window.
    void oneAnswerPerRunAndNoAnswerOnDismissal()
    {
        createStreamWindow(QStringLiteral("Windowed"));
        QVERIFY(openQuestion());
        // Six Tabs from the ticked Hold land on `End session`: the four lengths, then `Cancel my
        // session`; Enter there is the one confirmation.
        for (int tab = 0; tab < 6; ++tab) {
            pressKey(VK_TAB);
        }
        pressKey(VK_RETURN);
        pump(60);
        QCOMPARE(m_answers.size(), 1);

        QVERIFY(openQuestion());
        EndChoiceDialog::dismissWithoutAnswer();
        pump(20);
        QCOMPARE(m_answers.size(), 1);

        destroyStreamWindow();
    }

    // 8. A refused stop is retried on every subsequent SDL event and never stranded. The SDL event
    // filter rejects the first push exactly as a full queue/driver refusal would.
    void aRefusedStopIsRetriedUntilItLands()
    {
        createStreamWindow(QStringLiteral("Windowed"));
        QVERIFY(openQuestion());
        EndChoiceDialog::dismissWithoutAnswer();
        pump(20);
        dropQuitEvents();

        int attempts = 0;
        bool rejectFirst = true;
        std::pair<int*, bool*> filterState(&attempts, &rejectFirst);
        SDL_SetEventFilter(
            [](void* userdata, SDL_Event* event) -> int {
                auto* state = static_cast<std::pair<int*, bool*>*>(userdata);
                if (event->type == SDL_QUIT && *state->second) {
                    *state->second = false;
                    return 0;
                }
                return 1;
            },
            &filterState);

        SDL_AddEventWatch(&EndChoiceDialog::watchEvent, nullptr);
        EndChoiceDialog::requestStop([&attempts]() {
            ++attempts;
            SDL_Event quit = {};
            quit.type = SDL_QUIT;
            return SDL_PushEvent(&quit) == 1;
        });
        QCOMPARE(attempts, 1);
        QVERIFY2(!hasQuitEvent(), "the rejected push must not appear in the queue");

        SDL_Event wake = {};
        wake.type = SDL_USEREVENT;
        SDL_PushEvent(&wake);
        pump(20);
        QVERIFY2(attempts >= 2, "the stop is retried on the next SDL event");
        QVERIFY2(hasQuitEvent(), "the retried stop finally lands");

        SDL_SetEventFilter(nullptr, nullptr);
        SDL_DelEventWatch(&EndChoiceDialog::watchEvent, nullptr);
        dropQuitEvents();
        destroyStreamWindow();
    }

    // 9. Per-monitor DPI: one scale function, used by creation, a real WM_DPICHANGED, and all child
    // geometry. The 13 logical-pixel floor holds at every scale.
    void dpiScalesTheWholeQuestion()
    {
        QCOMPARE(detail::scaleForDpi(96), 96);
        QCOMPARE(detail::scaleForDpi(120), 120);
        QCOMPARE(detail::scaleForDpi(144), 144);
        QCOMPARE(detail::scaleForDpi(192), 192);
        QCOMPARE(detail::scaleForDpi(0), 96);

        createStreamWindow(QStringLiteral("Windowed"));
        QVERIFY(openQuestion());
        const auto handles = EndChoiceDialog::testHandles();

        RECT before = {};
        GetWindowRect(handles.hold, &before);
        POINT beforeInDialog = { before.left, before.top };
        MapWindowPoints(HWND_DESKTOP, handles.dialog, &beforeInDialog, 1);
        const UINT initialDpi = GetDpiForWindow(handles.dialog);
        QCOMPARE(beforeInDialog.x, MulDiv(24, detail::scaleForDpi(initialDpi), 96));

        RECT dialogBefore = {};
        GetWindowRect(handles.dialog, &dialogBefore);
        RECT suggested = { 100, 100, 100 + (dialogBefore.right - dialogBefore.left),
                           100 + (dialogBefore.bottom - dialogBefore.top) };
        SendMessageW(handles.dialog, WM_DPICHANGED, MAKEWPARAM(144, 144),
                     reinterpret_cast<LPARAM>(&suggested));
        pump(20);

        RECT after = {};
        GetWindowRect(handles.hold, &after);
        POINT afterInDialog = { after.left, after.top };
        MapWindowPoints(HWND_DESKTOP, handles.dialog, &afterInDialog, 1);
        QCOMPARE(afterInDialog.x, MulDiv(24, 144, 96));
        HFONT font = reinterpret_cast<HFONT>(SendMessageW(handles.hold, WM_GETFONT, 0, 0));
        QVERIFY(font);
        LOGFONTW log = {};
        GetObjectW(font, sizeof(log), &log);
        QCOMPARE(log.lfHeight, -MulDiv(13, 144, 96));

        EndChoiceDialog::dismissWithoutAnswer();
        pump(20);
        destroyStreamWindow();
    }

    // 10. Both approved scripts in one LTR control, never chosen by OS language, and the 13 px
    // floor for body text and controls.
    void bothScriptsAreDrawnAndBodyTextMeetsTheFloor()
    {
        createStreamWindow(QStringLiteral("Windowed"));
        QVERIFY(openQuestion());
        const auto handles = EndChoiceDialog::testHandles();
        QVERIFY(handles.hold && handles.stop && handles.end && handles.keep);

        QVERIFY2(windowText(handles.hold).contains(QStringLiteral("Hold my seat")),
                 qPrintable(windowText(handles.hold)));
        QVERIFY2(windowText(handles.holdAr).contains(QString::fromUtf8("احتفظ")),
                 qPrintable(windowText(handles.holdAr)));
        QVERIFY2(windowText(handles.stop).contains(QStringLiteral("Cancel my session")),
                 qPrintable(windowText(handles.stop)));
        QVERIFY2(windowText(handles.stopAr).contains(QString::fromUtf8("إلغاء")),
                 qPrintable(windowText(handles.stopAr)));
        QVERIFY(handles.length10 && handles.length30 && handles.length60 && handles.lengthNoLimit);
        QVERIFY2(windowText(handles.length10).contains(QStringLiteral("10 minutes")),
                 qPrintable(windowText(handles.length10)));
        QVERIFY2(windowText(handles.length30).contains(QStringLiteral("30 minutes")),
                 qPrintable(windowText(handles.length30)));
        QVERIFY2(windowText(handles.length60).contains(QStringLiteral("1 hour")),
                 qPrintable(windowText(handles.length60)));
        QVERIFY2(windowText(handles.lengthNoLimit).contains(QStringLiteral("No limit")),
                 qPrintable(windowText(handles.lengthNoLimit)));
        QVERIFY2(windowText(handles.end).contains(QStringLiteral("End session")),
                 qPrintable(windowText(handles.end)));
        QVERIFY2(windowText(handles.end).contains(QString::fromUtf8("إنهاء")),
                 qPrintable(windowText(handles.end)));
        QVERIFY2(windowText(handles.keep).contains(QStringLiteral("Keep playing")),
                 qPrintable(windowText(handles.keep)));
        QVERIFY2(windowText(handles.keep).contains(QString::fromUtf8("متابعة")),
                 qPrintable(windowText(handles.keep)));

        HFONT font = reinterpret_cast<HFONT>(SendMessageW(handles.keep, WM_GETFONT, 0, 0));
        QVERIFY(font);
        LOGFONTW log = {};
        GetObjectW(font, sizeof(log), &log);
        QVERIFY2(-log.lfHeight >= 13, "body and controls never fall below 13 logical pixels");

        EndChoiceDialog::dismissWithoutAnswer();
        pump(20);
        destroyStreamWindow();
    }

    // 11. All-or-nothing setup: a failed creation restores the capture it released and re-enables
    // the owner. The test drives the real failure branch rather than a simulated one.
    void aFailedShowRollsBackTheCaptureAndTheOwner()
    {
        createStreamWindow(QStringLiteral("Windowed"));
        captureOn();

        detail::g_forceCreateFailure = true;
        QCOMPARE(EndChoiceDialog::requestOverStream(), EndRequest::Failed);
        detail::g_forceCreateFailure = false;
        pump(20);

        QVERIFY(!EndChoiceDialog::isOpen());
        QVERIFY(::IsWindowEnabled(detail::g_streamHwnd));
        verifyCaptureRestored("a failed show restores exactly what it released");

        destroyStreamWindow();
    }

    // 11b. R7 F1 (WR-30): a capture re-taken while the question is open (a queued left-button
    // release after `show()` returned) is released again on the next SDL event.
    void aCaptureRetakenWhileTheQuestionIsOpenIsReleasedAgain()
    {
        createStreamWindow(QStringLiteral("Windowed"));
        captureOn();
        QVERIFY(openQuestion());
        verifyCaptureReleased("the first release must clear the engine's capture");

        const SDL_Rect rect = { 10, 10, 100, 100 };
        SDL_SetRelativeMouseMode(SDL_TRUE);
        SDL_SetWindowMouseRect(m_window, &rect);
        SDL_SetWindowKeyboardGrab(m_window, SDL_TRUE);
        SDL_ShowCursor(SDL_DISABLE);
        QCOMPARE(SDL_GetRelativeMouseMode(), SDL_TRUE);
        QVERIFY2((SDL_GetWindowFlags(m_window) & SDL_WINDOW_KEYBOARD_GRABBED) != 0,
                 "the re-take must install the keyboard grab before the wake");
        QVERIFY(SDL_GetWindowMouseRect(m_window) != nullptr);
        QCOMPARE(SDL_ShowCursor(SDL_QUERY), SDL_DISABLE);

        SDL_Event wake;
        SDL_zero(wake);
        wake.type = SDL_USEREVENT;
        // The fixture removes its SHOWN watch once the handle is pinned; the engine run keeps one
        // for its lifetime, so put one back for this observation and take it down after.
        SDL_AddEventWatch(&EndChoiceDialog::watchEvent, nullptr);
        SDL_PushEvent(&wake);
        pump(30);
        SDL_DelEventWatch(&EndChoiceDialog::watchEvent, nullptr);

        QCOMPARE(SDL_GetRelativeMouseMode(), SDL_FALSE);
        QVERIFY2((SDL_GetWindowFlags(m_window) & SDL_WINDOW_KEYBOARD_GRABBED) == 0,
                 "the re-taken keyboard grab must be released again");
        QVERIFY(SDL_GetWindowMouseRect(m_window) == nullptr);
        QCOMPARE(SDL_ShowCursor(SDL_QUERY), SDL_ENABLE);

        EndChoiceDialog::dismissWithoutAnswer();
        pump(10);
        destroyStreamWindow();
    }

    // 12. The engine's quit-key hook hands off through one queued call; this is the one place the
    // test pumps Qt itself, because the adapter slot is delivered by the meta-object system.
    void theEngineHookHandsOffThroughOneQueuedCall()
    {
        TriggerTarget target;
        seathub::queueEndChoice(&target);
        QCOMPARE(target.calls, 0);
        for (int i = 0; i < 50 && target.calls == 0; ++i) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        }
        QCOMPARE(target.calls, 1);

        seathub::queueEndChoice(nullptr); // no adapter: the engine's default quit is untouched
    }

    // 13. Every approved string is drawn in full, at the approved words and sizes (R4 F5): the
    // caption and both headings, both bodies and both cost lines, and the four hold lengths. Each
    // text control must be at least as tall as its own font needs at its own width, so no approved
    // line is clipped. 08-09 (H11, ADR-0203 AM-2/AM-5): both contexts are real - the active-stream
    // deck is the one the customer sees over a run that really started, the pre-stream deck is the
    // free line - and only the two cost lines differ between them. 08-23 (B7, ADR-0203 AM-14): the
    // active-stream line says only `Cancel my session` carries the five-minute minimum and that
    // `Hold my seat` bills held time only (docs/spec/copy.md:849-874).
    void everyApprovedStringIsShownInFull()
    {
        struct Context
        {
            bool activeStream;
            const char* what;
            QString costEn;
            QString costAr;
        };
        const Context contexts[] = {
            { true,
              "active stream",
              QStringLiteral("Cancel my session costs at least 5 wallet minutes for this rental, "
                             "limited to your available balance; a longer rental costs only what "
                             "you used. Hold my seat costs 1 wallet minute per full minute held, "
                             "with no five-minute minimum, up to your selected time or until your "
                             "balance runs out."),
              QString::fromUtf8(
                  "يُخصم عند اختيار «إلغاء جلستي» 5 دقائق من رصيدك على الأقل عن هذا الإيجار، في حدود رصيدك "
                  "المتاح؛ والإيجار الأطول يُحسب حسب ما استخدمته فقط. ويُخصم عند اختيار «احتفظ بمقعدي» "
                  "دقيقة واحدة من رصيدك مقابل كل دقيقة كاملة تحتفظ فيها بالجهاز، دون حد أدنى من خمس دقائق، "
                  "إلى حد المدة التي تختارها أو حتى ينفد رصيدك.") },
            { false,
              "pre-stream",
              QStringLiteral("Minutes already billed for a hold you asked for stay billed."),
              QString::fromUtf8("الدقائق التي خُصمت بالفعل مقابل حجز طلبته تبقى محسوبة.") },
        };
        for (const Context& context : contexts) {
            createStreamWindow(QStringLiteral("Windowed"));
            QVERIFY(openQuestion(context.activeStream));
            const auto handles = EndChoiceDialog::testHandles();
            QVERIFY2(handles.dialog, context.what);
            QVERIFY(handles.headingEn);
            QVERIFY2(handles.headingAr, "the Arabic heading must be its own control");
            QVERIFY(handles.bodyEn && handles.bodyAr && handles.costEn && handles.costAr);

            QCOMPARE(windowText(handles.dialog), QStringLiteral("End session?"));
            QCOMPARE(windowText(handles.headingEn), QStringLiteral("End session?"));
            QCOMPARE(windowText(handles.headingAr), QString::fromUtf8("إنهاء الجلسة؟"));
            QCOMPARE(windowText(handles.bodyEn),
                     QStringLiteral("Unused minutes stay in your account."));
            QCOMPARE(windowText(handles.bodyAr),
                     QString::fromUtf8("الدقائق غير المستخدمة تبقى في حسابك."));
            // Only the cost line is chosen by context; every other approved string is the same.
            QCOMPARE(windowText(handles.costEn), context.costEn);
            QCOMPARE(windowText(handles.costAr), context.costAr);

            const HWND textControls[] = { handles.headingEn, handles.headingAr, handles.bodyEn,
                                          handles.bodyAr,      handles.costEn,    handles.costAr };
            for (HWND control : textControls) {
                RECT rect = {};
                GetClientRect(control, &rect);
                const int available = rect.bottom - rect.top;
                const int needed = measuredTextHeight(control);
                QVERIFY2(available >= needed,
                         qPrintable(QStringLiteral("%1: control %2 is %3 px tall but its text "
                                                   "needs %4 px")
                                        .arg(QString::fromLatin1(context.what))
                                        .arg(windowText(control))
                                        .arg(available)
                                        .arg(needed)));
            }

            const UINT dpi = GetDpiForWindow(handles.dialog);
            auto logicalFontHeight = [dpi](HWND control) {
                HFONT font = reinterpret_cast<HFONT>(SendMessageW(control, WM_GETFONT, 0, 0));
                LOGFONTW logFont = {};
                GetObjectW(font, sizeof(logFont), &logFont);
                return MulDiv(-logFont.lfHeight, 96, static_cast<int>(dpi));
            };
            QVERIFY2(logicalFontHeight(handles.headingEn) >= 16, "the English heading is 16 px");
            QVERIFY2(logicalFontHeight(handles.headingAr) >= 13, "the Arabic heading is 13 px");
            QVERIFY2(logicalFontHeight(handles.bodyEn) >= 13, "the body is at least 13 px");
            QVERIFY2(logicalFontHeight(handles.costAr) >= 13, "the cost line is at least 13 px");

            EndChoiceDialog::dismissWithoutAnswer();
            pump(20);
            destroyStreamWindow();
        }
    }

    // 14. ADR-0203: the hold length the customer picks travels beside the one boolean answer, so the
    // End body can carry `hold_minutes`. Reviewed statically here - this suite runs visibly only.
    void theChosenHoldLengthTravelsWithTheAnswer()
    {
        struct Case
        {
            HWND EndChoiceDialog::TestHandles::*button;
            int expected;
        };
        const Case cases[] = { { &EndChoiceDialog::TestHandles::length10, 10 },
                               { &EndChoiceDialog::TestHandles::length60, 60 },
                               { &EndChoiceDialog::TestHandles::lengthNoLimit, 0 } };
        // 08-09 (H11): the same answer on both decks. The length travels either way; the disclosed
        // fact is true only on the question that drew the active-stream cost line.
        for (const bool activeStream : { false, true }) {
            for (const Case& one : cases) {
                createStreamWindow(QStringLiteral("Windowed"));
                QVERIFY(openQuestion(activeStream));
                const auto handles = EndChoiceDialog::testHandles();
                QVERIFY(handles.length10 && handles.length30 && handles.length60
                        && handles.lengthNoLimit);
                QVERIFY(handles.end);
                realClick(handles.*(one.button));
                pump(20);
                realClick(handles.end);
                pump(60);
                QCOMPARE(m_answers.size(), 1);
                QCOMPARE(m_answers.first(), true);
                QCOMPARE(EndChoiceDialog::chosenHoldMinutes(), one.expected);
                QCOMPARE(EndChoiceDialog::chosenHoldDisclosed(), activeStream);
                m_answers.clear();
                destroyStreamWindow();
            }
        }

        // `Cancel my session` answers `false`, carries no length and claims no disclosure, on
        // either deck.
        for (const bool activeStream : { false, true }) {
            createStreamWindow(QStringLiteral("Windowed"));
            QVERIFY(openQuestion(activeStream));
            const auto handles = EndChoiceDialog::testHandles();
            realClick(handles.stop);
            pump(20);
            realClick(handles.end);
            pump(60);
            QCOMPARE(m_answers.size(), 1);
            QCOMPARE(m_answers.first(), false);
            QCOMPARE(EndChoiceDialog::chosenHoldMinutes(), -1);
            QCOMPARE(EndChoiceDialog::chosenHoldDisclosed(), false);
            m_answers.clear();
            destroyStreamWindow();
        }

        // A dismissal answers nothing and leaves the previous answer's facts behind; the next
        // attempt resets them, so a generic answer can never inherit a disclosed one.
        createStreamWindow(QStringLiteral("Windowed"));
        QVERIFY(openQuestion(true));
        {
            const auto handles = EndChoiceDialog::testHandles();
            realClick(handles.length30);
            pump(20);
            realClick(handles.end);
            pump(60);
        }
        QCOMPARE(EndChoiceDialog::chosenHoldMinutes(), 30);
        QCOMPARE(EndChoiceDialog::chosenHoldDisclosed(), true);
        EndChoiceDialog::forgetLastAnswer();
        QCOMPARE(EndChoiceDialog::chosenHoldMinutes(), -1);
        QCOMPARE(EndChoiceDialog::chosenHoldDisclosed(), false);
        m_answers.clear();
        destroyStreamWindow();
    }

    // 14. A failed show must not turn the stream's X into a quit (R4 F6): the dialog consumes
    // `WM_CLOSE` while it is rolling a failed show back, exactly as it does while open.
    // Final review Blocker 5(c): a press held when the terms change is discarded with its release.
    // That release must return the button's mouse capture; otherwise the next real click is still
    // routed to the discarded button and never reaches `Keep playing`.
    void aClickAfterADiscardedPressStillReachesKeepPlaying()
    {
        m_answers.clear();
        createStreamWindow(QStringLiteral("Windowed"));
        QVERIFY(openQuestion());

        QVERIFY(detail::g_state && detail::g_state->end);
        ::SendMessageW(detail::g_state->end, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(6, 6));
        pump(30);
        QCOMPARE(::GetCapture(), detail::g_state->end);

        // The stream is confirmed while the press is still held: the terms change under it, so its
        // release is discarded.
        EndChoiceDialog::noteStreamConfirmed();
        pump(30);
        ::SendMessageW(detail::g_state->end, WM_LBUTTONUP, 0, MAKELPARAM(6, 6));
        pump(30);
        QVERIFY2(::GetCapture() != detail::g_state->end,
                 "the discarded press must not keep the mouse capture");
        QVERIFY(EndChoiceDialog::isOpen());
        QVERIFY2(m_answers.isEmpty(), "the discarded press is never an answer");

        // The very next click is an ordinary click on `Keep playing`: it dismisses, no answer.
        realClick(detail::g_state->keep);
        pump(60);
        QVERIFY2(!EndChoiceDialog::isOpen(), "the click must reach Keep playing after the discard");
        QVERIFY2(m_answers.isEmpty(), "Keep playing is a dismissal, never an answer");

        destroyStreamWindow();
    }

    void aFailedShowNeverTurnsTheStreamsXIntoAQuit()
    {
        createStreamWindow(QStringLiteral("Windowed"));
        dropQuitEvents();
        detail::g_forceCreateFailure = true;
        SendMessageW(m_streamHwnd, WM_CLOSE, 0, 0);
        detail::g_forceCreateFailure = false;
        pump(60);
        QVERIFY2(!hasQuitEvent(), "a failed show must never become an SDL quit");
        QVERIFY(::IsWindow(m_streamHwnd));
        QVERIFY(!EndChoiceDialog::isOpen());
        destroyStreamWindow();
    }
};

QTEST_MAIN(TestEndChoice)
#include "tst_end_choice.moc"
