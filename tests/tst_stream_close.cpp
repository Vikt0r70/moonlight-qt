// tst_stream_close - CR-01 (08-09 repair, 08-H11-H12-CODE-REVIEW.md): the customer's X on the
// stream window must resolve the run's OWN confirmed stream-start fact. The handler used to call
// `requestOverStream()` with no context, so every X during an active stream drew the free pre-stream
// cost line and a Hold answered from it recorded no disclosure (the pre-H11 charged hold).
//
// This suite is hidden-safe on purpose: it never uses SendInput, never asks for the foreground and
// never asserts activation. It creates a real (hidden) SDL window, attaches the production
// `WM_CLOSE` subclass exactly as the SHOWN watch does, sends the real `WM_CLOSE` to that window, and
// drives the real question through button messages. `tst_end_choice` stays the owner-driven,
// foreground suite (AGENTS.md): it proves clicking, capture and display modes, which need a person.
//
// Run: tests\run-all-suites.cmd tst_stream_close (through the hidden desktop runner).

#include <QtTest>

// SDL.h renames `main` to `SDL_main` unless this is set; this suite owns its own `main` (QTEST_MAIN)
// and links no SDL2main wrapper, exactly like tst_end_choice.
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <SDL_syswm.h>

#include <windows.h>

#define SEATHUB_DIALOG_TEST_ACCESS
#include "seathub/end_choice_dialog.h"

using seathub::EndChoiceDialog;
using seathub::EndChoiceLabels;
using seathub::EndRequest;

namespace {

/// The run's stream-start fact, standing in for `MoonlightEngineSession::m_runStreamStarted`: it is
/// what the adapter's `Session::connectionStarted` hook sets for the current run.
bool g_runStreamStarted = false;

QString controlText(HWND control)
{
    wchar_t buffer[1024] = {};
    GetWindowTextW(control, buffer, 1024);
    return QString::fromWCharArray(buffer);
}

/// Dispatch only the Win32 messages already queued (and those posted while pumping). No SDL: this
/// suite's stale-input rows are about message order, not the engine loop.
void pumpWindows(int milliseconds)
{
    const DWORD deadline = GetTickCount() + static_cast<DWORD>(milliseconds);
    do {
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        Sleep(5);
    } while (GetTickCount() < deadline);
}

} // namespace

class TstStreamClose : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QVERIFY2(SDL_Init(SDL_INIT_VIDEO) == 0, SDL_GetError());
    }

    void cleanupTestCase()
    {
        SDL_Quit();
    }

    void init()
    {
        g_runStreamStarted = false;
        m_answers.clear();
        m_window = SDL_CreateWindow("tst_stream_close", SDL_WINDOWPOS_CENTERED,
                                    SDL_WINDOWPOS_CENTERED, 800, 600, SDL_WINDOW_HIDDEN);
        QVERIFY(m_window);
        m_streamHwnd = streamHandle();
        QVERIFY(m_streamHwnd);
    }

    void cleanup()
    {
        EndChoiceDialog::endRun();
        EndChoiceDialog::forgetLastAnswer();
        if (m_window) {
            SDL_DestroyWindow(m_window);
            m_window = nullptr;
        }
        m_streamHwnd = nullptr;
    }

    /// CR-01: with the run's stream already confirmed, the X must draw the active-stream cost line
    /// and a Hold answered from it must record the disclosure that the End body carries.
    void theStreamXUsesTheRunsOwnStreamStart()
    {
        g_runStreamStarted = true;
        EndChoiceDialog::beginRun([this](const EndChoiceAnswer& a) { m_answers.append(a.hold); }, [] { return g_runStreamStarted; });
        attachStream();

        QCOMPARE(SendMessageW(m_streamHwnd, WM_CLOSE, 0, 0), LRESULT(0));
        QVERIFY2(EndChoiceDialog::isOpen(), "the X during a stream must open the question");
        const EndChoiceDialog::TestHandles handles = EndChoiceDialog::testHandles();
        QVERIFY(handles.costEn);
        QCOMPARE(controlText(handles.costEn),
                 QString::fromWCharArray(EndChoiceLabels::approved(true).costEn.c_str()));

        // CR-01 (r3 B1): a customer always sees the cost line drawn before they can press
        // anything. This fixture used to answer before the first paint, which the gate now refuses:
        // pump once so each cost control handles its own `WM_PAINT`, then answer.
        pumpWindows(50);

        // Select `Hold my seat`, then confirm with `End session` (the click-and-confirm contract:
        // a length only selects the hold option, the End button is what answers).
        QVERIFY(handles.hold);
        QVERIFY(handles.end);
        SendMessageW(handles.hold, BM_CLICK, 0, 0);
        SendMessageW(handles.end, BM_CLICK, 0, 0);

        QVERIFY(!EndChoiceDialog::isOpen());
        QCOMPARE(m_answers.size(), 1);
        QCOMPARE(m_answers.first(), true);
        QVERIFY2(EndChoiceDialog::chosenHoldDisclosed(),
                 "a Hold from the active stream's X must record the disclosed minimum");
    }

    /// The free pre-stream line is still the one drawn when the run has not reported a stream, and
    /// a Hold answered there still sends no disclosure.
    void theStreamXStaysFreeBeforeTheRunReportsAStream()
    {
        g_runStreamStarted = false;
        EndChoiceDialog::beginRun([this](const EndChoiceAnswer& a) { m_answers.append(a.hold); }, [] { return g_runStreamStarted; });
        attachStream();

        QCOMPARE(SendMessageW(m_streamHwnd, WM_CLOSE, 0, 0), LRESULT(0));
        QVERIFY(EndChoiceDialog::isOpen());
        const EndChoiceDialog::TestHandles handles = EndChoiceDialog::testHandles();
        QVERIFY(handles.costEn);
        QCOMPARE(controlText(handles.costEn),
                 QString::fromWCharArray(EndChoiceLabels::approved(false).costEn.c_str()));

        SendMessageW(handles.hold, BM_CLICK, 0, 0);
        SendMessageW(handles.end, BM_CLICK, 0, 0);

        QVERIFY(!EndChoiceDialog::isOpen());
        QCOMPARE(m_answers.size(), 1);
        QCOMPARE(m_answers.first(), true);
        QVERIFY2(!EndChoiceDialog::chosenHoldDisclosed(),
                 "the pre-stream question must never claim the stream minimum was disclosed");
    }

    /// Each run answers from its own fact: a stream confirmed in the previous run must not leak into
    /// the next one's question.
    void eachRunResolvesItsOwnStreamStart()
    {
        g_runStreamStarted = true;
        EndChoiceDialog::beginRun([this](const EndChoiceAnswer&) {}, [] { return g_runStreamStarted; });
        attachStream();
        QCOMPARE(SendMessageW(m_streamHwnd, WM_CLOSE, 0, 0), LRESULT(0));
        QVERIFY(EndChoiceDialog::isOpen());
        const EndChoiceDialog::TestHandles first = EndChoiceDialog::testHandles();
        SendMessageW(first.keep, BM_CLICK, 0, 0); // Keep playing: a dismissal, no answer.
        QVERIFY(!EndChoiceDialog::isOpen());
        EndChoiceDialog::endRun();

        g_runStreamStarted = false;
        EndChoiceDialog::beginRun([this](const EndChoiceAnswer&) {}, [] { return g_runStreamStarted; });
        attachStream();
        QCOMPARE(SendMessageW(m_streamHwnd, WM_CLOSE, 0, 0), LRESULT(0));
        QVERIFY(EndChoiceDialog::isOpen());
        const EndChoiceDialog::TestHandles second = EndChoiceDialog::testHandles();
        QCOMPARE(controlText(second.costEn),
                 QString::fromWCharArray(EndChoiceLabels::approved(false).costEn.c_str()));
        SendMessageW(second.keep, BM_CLICK, 0, 0);
        QVERIFY(!EndChoiceDialog::isOpen());
    }

    /// CR-02: a question opened while connecting keeps the free deck until the run really starts
    /// streaming. When it does, that same open question must switch to both active cost lines before
    /// the next press, keep its owner handoff, and record a disclosed Hold.
    void anExistingFreeQuestionIsUpgradedWhenTheRunStartsStreaming()
    {
        HWND qtOwner = CreateWindowExW(0, L"STATIC", L"RentaPC", WS_OVERLAPPEDWINDOW, 40, 40, 420,
                                       320, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        QVERIFY(qtOwner);
        g_runStreamStarted = false;
        EndChoiceDialog::beginRun([this](const EndChoiceAnswer& a) { m_answers.append(a.hold); },
                                  [] { return g_runStreamStarted; });
        QVERIFY(EndChoiceDialog::show(qtOwner, nullptr, EndChoiceLabels::approved(false),
                                      [this](seathub::EndChoice choice) {
                                          if (choice != seathub::EndChoice::None) {
                                              m_answers.append(choice == seathub::EndChoice::Hold);
                                          }
                                      }));
        const EndChoiceDialog::TestHandles handles = EndChoiceDialog::testHandles();
        QVERIFY(handles.dialog && handles.costEn && handles.costAr && handles.end);
        QCOMPARE(controlText(handles.costEn),
                 QString::fromWCharArray(EndChoiceLabels::approved(false).costEn.c_str()));

        // The run's own confirmed start, delivered the way `Session::connectionStarted` is.
        g_runStreamStarted = true;
        EndChoiceDialog::noteStreamConfirmed();
        QCOMPARE(controlText(handles.costEn),
                 QString::fromWCharArray(EndChoiceLabels::approved(true).costEn.c_str()));
        QCOMPARE(controlText(handles.costAr),
                 QString::fromWCharArray(EndChoiceLabels::approved(true).costAr.c_str()));
        // The longer active sentence must be laid out again, not drawn into the old frame.
        RECT dialogRect = {};
        RECT endRect = {};
        GetClientRect(handles.dialog, &dialogRect);
        GetWindowRect(handles.end, &endRect);
        MapWindowPoints(HWND_DESKTOP, handles.dialog, reinterpret_cast<POINT*>(&endRect), 2);
        QVERIFY2(endRect.bottom <= dialogRect.bottom,
                 "the confirm button must stay inside the frame after the active line is drawn");

        attachStream();
        QVERIFY(EndChoiceDialog::isOpen());
        QCOMPARE(GetWindow(handles.dialog, GW_OWNER), m_streamHwnd);

        SendMessageW(handles.hold, BM_CLICK, 0, 0);
        // H13: deliver the confirmation through the queue like real input, one tick after the switch,
        // so the parent checks a genuinely post-switch message time.
        pumpWindows(50);
        PostMessageW(handles.end, BM_CLICK, 0, 0);
        pumpWindows(120);
        QCOMPARE(m_answers.size(), 1);
        QCOMPARE(m_answers.first(), true);
        QVERIFY2(EndChoiceDialog::chosenHoldDisclosed(),
                 "a Hold answered after the run started streaming must record the disclosed minimum");
        DestroyWindow(qtOwner);
    }

    /// 06-07: the second time the customer is asked, the question starts with their first answer.
    void theQuestionOpensWithTheGivenAnswer()
    {
        HWND qtOwner = CreateWindowExW(0, L"STATIC", L"RentaPC", WS_OVERLAPPEDWINDOW, 40, 40, 420,
                                       320, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        QVERIFY(qtOwner);
        QCOMPARE(EndChoiceDialog::openQuestionNumber(), 0);
        const auto ticked = [](HWND button) {
            return SendMessageW(button, BM_GETCHECK, 0, 0) == BST_CHECKED;
        };
        const auto result = [](seathub::EndChoice) {};

        QVERIFY(EndChoiceDialog::show(qtOwner, nullptr, EndChoiceLabels::approved(true), result,
                                      EndChoiceAnswer{false, -1, false}));
        EndChoiceDialog::TestHandles handles = EndChoiceDialog::testHandles();
        QVERIFY(handles.hold && handles.stop);
        QVERIFY(ticked(handles.stop));
        QVERIFY(!ticked(handles.hold));
        const int firstNumber = EndChoiceDialog::openQuestionNumber();
        QVERIFY(firstNumber > 0);
        EndChoiceDialog::dismissWithoutAnswer();
        QCOMPARE(EndChoiceDialog::openQuestionNumber(), 0);

        QVERIFY(EndChoiceDialog::show(qtOwner, nullptr, EndChoiceLabels::approved(true), result,
                                      EndChoiceAnswer{true, 30, false}));
        handles = EndChoiceDialog::testHandles();
        QVERIFY(ticked(handles.hold));
        QVERIFY(!ticked(handles.stop));
        QVERIFY(ticked(handles.length30));
        QVERIFY(!ticked(handles.length10));
        const int secondNumber = EndChoiceDialog::openQuestionNumber();
        QVERIFY(secondNumber > firstNumber);
        EndChoiceDialog::dismissWithoutAnswer();

        QVERIFY(EndChoiceDialog::show(qtOwner, nullptr, EndChoiceLabels::approved(true), result));
        handles = EndChoiceDialog::testHandles();
        QVERIFY(ticked(handles.hold));
        QVERIFY(ticked(handles.length10));
        QVERIFY(EndChoiceDialog::openQuestionNumber() > secondNumber);
        EndChoiceDialog::dismissWithoutAnswer();
        DestroyWindow(qtOwner);
    }

    /// The upgrade is monotone: a question already drawn as active - the server confirmed ACTIVE
    /// before this client saw a stream - is never rewritten to the free deck.
    void anActiveQuestionIsNeverDowngraded()
    {
        HWND qtOwner = CreateWindowExW(0, L"STATIC", L"RentaPC", WS_OVERLAPPEDWINDOW, 40, 40, 420,
                                       320, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        QVERIFY(qtOwner);
        g_runStreamStarted = false;
        EndChoiceDialog::beginRun([this](const EndChoiceAnswer&) {}, [] { return g_runStreamStarted; });
        QVERIFY(EndChoiceDialog::show(qtOwner, nullptr, EndChoiceLabels::approved(true),
                                      [](seathub::EndChoice) {}));

        EndChoiceDialog::noteStreamConfirmed();
        QCOMPARE(controlText(EndChoiceDialog::testHandles().costEn),
                 QString::fromWCharArray(EndChoiceLabels::approved(true).costEn.c_str()));

        EndChoiceDialog::dismissWithoutAnswer();
        DestroyWindow(qtOwner);
    }

    /// CR-02b: the seam the adapter now delegates to upgrades an already-open question for a caller
    /// that already holds the confirmed-ACTIVE fact (the server's own ACTIVE word on the lost
    /// Cancel, which can arrive before this client's engine reports its stream).
    void aConfirmedActiveRequestUpgradesAnAlreadyOpenFreeQuestion()
    {
        HWND qtOwner = CreateWindowExW(0, L"STATIC", L"RentaPC", WS_OVERLAPPEDWINDOW, 40, 40, 420,
                                       320, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        QVERIFY(qtOwner);
        g_runStreamStarted = false;
        EndChoiceDialog::beginRun([this](const EndChoiceAnswer&) {}, [] { return g_runStreamStarted; });
        QVERIFY(EndChoiceDialog::show(qtOwner, nullptr, EndChoiceLabels::approved(false),
                                      [](seathub::EndChoice) {}));
        const EndChoiceDialog::TestHandles handles = EndChoiceDialog::testHandles();
        QVERIFY(handles.dialog && handles.costEn && handles.costAr && handles.end);

        QCOMPARE(EndChoiceDialog::requestOverStream(true), EndRequest::Opened);
        QCOMPARE(controlText(handles.costEn),
                 QString::fromWCharArray(EndChoiceLabels::approved(true).costEn.c_str()));
        QCOMPARE(controlText(handles.costAr),
                 QString::fromWCharArray(EndChoiceLabels::approved(true).costAr.c_str()));

        // The longer active line was laid out again: the confirm button stays inside the frame.
        RECT dialogRect = {};
        RECT endRect = {};
        GetClientRect(handles.dialog, &dialogRect);
        GetWindowRect(handles.end, &endRect);
        MapWindowPoints(HWND_DESKTOP, handles.dialog, reinterpret_cast<POINT*>(&endRect), 2);
        QVERIFY2(endRect.bottom <= dialogRect.bottom,
                 "the confirm button must stay inside the frame after the active line is drawn");

        EndChoiceDialog::dismissWithoutAnswer();
        DestroyWindow(qtOwner);
    }

    /// H13 (Slice 2): a key pressed under the free terms must not answer after the question changes.
    void aStaleEnterIsNotAnAnswerAfterTheTermsChange()
    {
        g_runStreamStarted = false;
        EndChoiceDialog::beginRun([this](const EndChoiceAnswer& a) { m_answers.append(a.hold); },
                                  [] { return g_runStreamStarted; });
        attachStream();
        QCOMPARE(EndChoiceDialog::requestOverStream(false), EndRequest::Opened);
        const EndChoiceDialog::TestHandles handles = EndChoiceDialog::testHandles();
        QVERIFY(handles.end);

        // Enter is already queued against the End control, under the free deck.
        SetFocus(handles.end);
        PostMessageW(handles.end, WM_KEYDOWN, VK_RETURN, 0);
        EndChoiceDialog::noteStreamConfirmed(); // the terms change before that key is dispatched
        pumpWindows(80);

        QVERIFY2(EndChoiceDialog::isOpen(), "the stale Enter must not answer");
        QVERIFY2(m_answers.isEmpty(),
                 "a press made under the free terms must never answer the active question");
        QCOMPARE(controlText(handles.costEn),
                 QString::fromWCharArray(EndChoiceLabels::approved(true).costEn.c_str()));

        // A fresh Enter, after the active lines are on screen, answers once.
        SetFocus(handles.end);
        PostMessageW(handles.end, WM_KEYDOWN, VK_RETURN, 0);
        pumpWindows(120);
        QCOMPARE(m_answers.size(), 1);
        QVERIFY(!EndChoiceDialog::isOpen());
    }

    /// A mouse press that began under the free terms is discarded together with its release.
    void aMousePressFromBeforeTheTermsChangeIsDiscarded()
    {
        g_runStreamStarted = false;
        EndChoiceDialog::beginRun([this](const EndChoiceAnswer& a) { m_answers.append(a.hold); },
                                  [] { return g_runStreamStarted; });
        attachStream();
        QCOMPARE(EndChoiceDialog::requestOverStream(false), EndRequest::Opened);
        const EndChoiceDialog::TestHandles handles = EndChoiceDialog::testHandles();
        QVERIFY(handles.end);

        PostMessageW(handles.end, WM_LBUTTONDOWN, MK_LBUTTON, 0);
        EndChoiceDialog::noteStreamConfirmed();
        PostMessageW(handles.end, WM_LBUTTONUP, 0, 0);
        pumpWindows(80);

        QVERIFY2(EndChoiceDialog::isOpen(), "a press that began under the free terms must not answer");
        QVERIFY(m_answers.isEmpty());

        // A complete fresh click, after the switch, answers once.
        PostMessageW(handles.end, WM_LBUTTONDOWN, MK_LBUTTON, 0);
        PostMessageW(handles.end, WM_LBUTTONUP, 0, 0);
        pumpWindows(120);
        QCOMPARE(m_answers.size(), 1);
        QVERIFY(!EndChoiceDialog::isOpen());
    }

    /// H13/CR-01 (Slice 1): an Enter that is still held when the terms change auto-repeats with the
    /// previous-key-down bit set; the repeat is not a fresh press and must not answer. Releasing and
    /// pressing again answers once on the active terms.
    void aRepeatEnterAfterTheTermsChangeIsNotAnAnswer()
    {
        g_runStreamStarted = false;
        EndChoiceDialog::beginRun([this](const EndChoiceAnswer& a) { m_answers.append(a.hold); },
                                  [] { return g_runStreamStarted; });
        attachStream();
        QCOMPARE(EndChoiceDialog::requestOverStream(false), EndRequest::Opened);
        const EndChoiceDialog::TestHandles handles = EndChoiceDialog::testHandles();
        QVERIFY(handles.end);

        EndChoiceDialog::noteStreamConfirmed();
        SetFocus(handles.end);
        PostMessageW(handles.end, WM_KEYDOWN, VK_RETURN, 1u << 30);
        pumpWindows(80);
        QVERIFY2(EndChoiceDialog::isOpen(), "a held Enter repeat must not answer the active question");
        QVERIFY(m_answers.isEmpty());
        QCOMPARE(controlText(handles.costEn),
                 QString::fromWCharArray(EndChoiceLabels::approved(true).costEn.c_str()));

        PostMessageW(handles.end, WM_KEYUP, VK_RETURN, 0);
        PostMessageW(handles.end, WM_KEYDOWN, VK_RETURN, 0);
        pumpWindows(120);
        QCOMPARE(m_answers.size(), 1);
        QCOMPARE(m_answers.first(), true);
        QVERIFY(!EndChoiceDialog::isOpen());
        QVERIFY2(EndChoiceDialog::chosenHoldDisclosed(),
                 "the fresh press must answer on the active terms");
    }

    /// H13/CR-01 (Slice 1): a BN_CLICKED already queued to the parent under the free terms must not
    /// reach finish after the upgrade. A fresh click after the switch answers once.
    void aQueuedParentEndClickFromBeforeTheTermsChangeIsNotAnAnswer()
    {
        g_runStreamStarted = false;
        EndChoiceDialog::beginRun([this](const EndChoiceAnswer& a) { m_answers.append(a.hold); },
                                  [] { return g_runStreamStarted; });
        attachStream();
        QCOMPARE(EndChoiceDialog::requestOverStream(false), EndRequest::Opened);
        const EndChoiceDialog::TestHandles handles = EndChoiceDialog::testHandles();
        QVERIFY(handles.dialog && handles.end);

        PostMessageW(handles.dialog, WM_COMMAND,
                     MAKEWPARAM(seathub::end_choice_detail::kIdEnd, BN_CLICKED),
                     reinterpret_cast<LPARAM>(handles.end));
        EndChoiceDialog::noteStreamConfirmed();
        pumpWindows(80);
        QVERIFY2(EndChoiceDialog::isOpen(), "a queued pre-switch End click must not answer");
        QVERIFY(m_answers.isEmpty());

        PostMessageW(handles.end, BM_CLICK, 0, 0);
        pumpWindows(120);
        QCOMPARE(m_answers.size(), 1);
        QVERIFY(!EndChoiceDialog::isOpen());
        QVERIFY(EndChoiceDialog::chosenHoldDisclosed());
    }

    /// H13/CR-01 (Slice 1): a BM_CLICK already queued to the End control under the free terms must
    /// not answer after the upgrade. A fresh BM_CLICK after the switch answers once.
    void aQueuedButtonClickFromBeforeTheTermsChangeIsNotAnAnswer()
    {
        g_runStreamStarted = false;
        EndChoiceDialog::beginRun([this](const EndChoiceAnswer& a) { m_answers.append(a.hold); },
                                  [] { return g_runStreamStarted; });
        attachStream();
        QCOMPARE(EndChoiceDialog::requestOverStream(false), EndRequest::Opened);
        const EndChoiceDialog::TestHandles handles = EndChoiceDialog::testHandles();
        QVERIFY(handles.end);

        PostMessageW(handles.end, BM_CLICK, 0, 0);
        EndChoiceDialog::noteStreamConfirmed();
        pumpWindows(80);
        QVERIFY2(EndChoiceDialog::isOpen(), "a queued pre-switch BM_CLICK must not answer");
        QVERIFY(m_answers.isEmpty());

        PostMessageW(handles.end, BM_CLICK, 0, 0);
        pumpWindows(120);
        QCOMPARE(m_answers.size(), 1);
        QVERIFY(!EndChoiceDialog::isOpen());
        QVERIFY(EndChoiceDialog::chosenHoldDisclosed());
    }

    void aSpaceHeldAcrossTheTermsChangeIsNotAnAnswer()
    {
        openFreeQuestion();
        const auto handles = EndChoiceDialog::testHandles();
        QVERIFY(handles.end);
        SetFocus(handles.end);
        QVERIFY(PostMessageW(handles.end, WM_KEYDOWN, VK_SPACE, 0));
        pumpWindows(50);
        QVERIFY(m_answers.isEmpty());

        EndChoiceDialog::noteStreamConfirmed();
        pumpWindows(50);
        QVERIFY(PostMessageW(handles.end, WM_KEYUP, VK_SPACE, 0xC0000001));
        pumpWindows(80);
        QVERIFY(m_answers.isEmpty());
        QVERIFY(EndChoiceDialog::isOpen());

        QVERIFY(PostMessageW(handles.end, WM_KEYDOWN, VK_SPACE, 0));
        QVERIFY(PostMessageW(handles.end, WM_KEYUP, VK_SPACE, 0xC0000001));
        pumpWindows(80);
        QCOMPARE(m_answers.size(), 1);
        QVERIFY(EndChoiceDialog::chosenHoldDisclosed());
    }

    void aSpaceAutoRepeatAfterTheTermsChangeIsNotAnAnswer()
    {
        openFreeQuestion();
        const auto handles = EndChoiceDialog::testHandles();
        QVERIFY(handles.end);
        EndChoiceDialog::noteStreamConfirmed();
        pumpWindows(50);
        SetFocus(handles.end);
        QVERIFY(PostMessageW(handles.end, WM_KEYDOWN, VK_SPACE, 1u << 30));
        QVERIFY(PostMessageW(handles.end, WM_KEYUP, VK_SPACE, 0xC0000001));
        pumpWindows(80);
        QVERIFY(m_answers.isEmpty());
        QVERIFY(EndChoiceDialog::isOpen());
    }

    void aFreshPressBeforeTheNewCostLinesAreDrawnIsNotAnAnswer()
    {
        openFreeQuestion();
        const auto handles = EndChoiceDialog::testHandles();
        QVERIFY(handles.end);
        SetFocus(handles.end);
        EndChoiceDialog::noteStreamConfirmed();
        Sleep(32);
        QVERIFY(PostMessageW(handles.end, WM_KEYDOWN, VK_RETURN, 0));
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE | PM_QS_POSTMESSAGE)) {
            DispatchMessageW(&message);
        }
        QVERIFY(m_answers.isEmpty());
        QVERIFY(EndChoiceDialog::isOpen());
    }

    void aFreshPressAfterTheNewCostLinesAreDrawnIsAnActiveAnswer()
    {
        openFreeQuestion();
        const auto handles = EndChoiceDialog::testHandles();
        QVERIFY(handles.end);
        SetFocus(handles.end);
        EndChoiceDialog::noteStreamConfirmed();
        pumpWindows(50);
        QVERIFY(PostMessageW(handles.end, WM_KEYDOWN, VK_RETURN, 0));
        pumpWindows(80);
        QCOMPARE(m_answers.size(), 1);
        QVERIFY(EndChoiceDialog::chosenHoldDisclosed());
        QVERIFY(!EndChoiceDialog::isOpen());
    }

    /// CR-06: Windows destroys the owned popup with the stream window before the adapter reads
    /// `endChoiceOpen()` after `exec()`. That unanswered destruction must latch, and `endRun()`
    /// clears it for the next run.
    void theOwnerWindowDyingWithTheQuestionOpenLatchesTornDown()
    {
        openFreeQuestion();
        QVERIFY(EndChoiceDialog::isOpen());
        QVERIFY(!EndChoiceDialog::questionWasTornDownOpen());
        SDL_DestroyWindow(m_window);
        m_window = nullptr;
        m_streamHwnd = nullptr;
        pumpWindows(80);
        QVERIFY(m_answers.isEmpty());
        QVERIFY(!EndChoiceDialog::isOpen());
        QVERIFY(EndChoiceDialog::questionWasTornDownOpen());
        EndChoiceDialog::endRun();
        QVERIFY(!EndChoiceDialog::questionWasTornDownOpen());
    }

private:
    void openFreeQuestion()
    {
        EndChoiceDialog::beginRun([this](const EndChoiceAnswer& a) { m_answers.append(a.hold); },
                                  [] { return g_runStreamStarted; });
        attachStream();
        QCOMPARE(EndChoiceDialog::requestOverStream(false), EndRequest::Opened);
        pumpWindows(50);
    }

    /// The SHOWN watch's own call (`windowWatch`), in production order: `beginRun` brackets the run
    /// and detaches the previous run's window, then the engine shows its window and the watch
    /// attaches this one. Passing the window keeps `requestOverStream`'s production path
    /// (`g_streamWindow` must be set) rather than a test-only stand-in.
    void attachStream()
    {
        EndChoiceDialog::attachStreamWindow(m_streamHwnd, m_window, GetCurrentThreadId());
    }

    HWND streamHandle() const
    {
        SDL_SysWMinfo info;
        SDL_VERSION(&info.version);
        if (!SDL_GetWindowWMInfo(m_window, &info) || info.subsystem != SDL_SYSWM_WINDOWS) {
            return nullptr;
        }
        return info.info.win.window;
    }

    SDL_Window* m_window = nullptr;
    HWND m_streamHwnd = nullptr;
    QList<bool> m_answers;
};

QTEST_MAIN(TstStreamClose)
#include "tst_stream_close.moc"
