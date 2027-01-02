#pragma once

// quit_key_hook (ADR-0169): the one engine input handoff.
//
// The engine's own keyboard handler recognizes Ctrl+Alt+Shift+Q as `KeyComboQuit`
// (`app/streaming/input/keyboard.cpp:16-28`), and upstream ends the stream there. When a SeatHub
// engine run is active, that case asks this hook first: a handler installed for the run may take
// the combo as a request to open the end dialog over the running stream (D-03), and the engine then
// omits `SDL_QUIT`. With no handler, or no active session, the hook answers false and upstream's
// log line and quit event run unchanged.
//
// This header deliberately includes no engine header: the fork's AGENTS.md keeps the list of
// `app/seathub` files allowed to include one closed. It is included by
// `app/streaming/input/keyboard.cpp` and by the RentaPC engine adapter that installs the handler
// (04-12, `moonlight_engine_session.cpp`). Any including translation unit must already include
// `streaming/session.h`, the prerequisite for `Session::get()` below; both current includers do.
// The ADR-0169 CI gate and `tests/tst_d28_boundary.cpp` pin keyboard.cpp's include placement so
// that dependency cannot move silently.
//
// The handler is installed by the SeatHub engine adapter before one blocking engine run
// (`MoonlightEngineSession::run`). "Uninstall after the run" alone is not enough: the adapter calls
// `MoonlightEngineSession::interrupt()` during the run, while the session is still active, and that
// is where the slot must be cleared before any quit key is synthesized — with the engine's explicit
// `SDL_QUIT` pushed instead of the keystroke — so a programmatic interrupt never opens the dialog
// (04-12-T2's contract; ADR-0169 item 5).

#include <atomic>

namespace seathub {

class QuitKeyHook
{
public:
    /// True means SeatHub consumed the combo and the engine must not post `SDL_QUIT`.
    using Handler = bool (*)();

    /// Publishes the handler for the current engine run. The adapter calls it on the engine thread
    /// before the blocking run starts.
    static void install(Handler handler)
    {
        slot().store(handler, std::memory_order_release);
    }

    /// Clears the handler if it is still the installed one, so a later run's install cannot be
    /// removed by an earlier run's uninstall.
    static void uninstall(Handler handler)
    {
        Handler expected = handler;
        slot().compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
    }

    /// No-argument by design: `SdlInputHandler::performSpecialKeyCombo(KeyCombo)` has no window to
    /// pass (ADR-0169), so this is not a window handoff and the engine adds no window lookup. The
    /// active session is read through `Session::get()`, the public accessor of the private
    /// `Session::s_ActiveSession` the neighboring `KeyComboToggleFullScreen` case reads at
    /// `keyboard.cpp:45`; a missing or ended session fails closed.
    static bool handle()
    {
        const Handler handler = slot().load(std::memory_order_acquire);
        return handler != nullptr && Session::get() != nullptr && handler();
    }

private:
    static std::atomic<Handler>& slot()
    {
        static std::atomic<Handler> installed { nullptr };
        return installed;
    }
};

} // namespace seathub
