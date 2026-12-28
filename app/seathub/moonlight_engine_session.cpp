#include "moonlight_engine_session.h"

#include <QLoggingCategory>
#include <QSslCertificate>

#include <SDL.h>

#include "backend/nvapp.h"
#include "backend/nvcomputer.h"
#include "backend/nvhttp.h"
#include "backend/nvpairingmanager.h"
// `streaming/session.h` must precede `quit_key_hook.h`: the hook calls `Session::get()` inline and
// deliberately includes no engine header (the fork's closed include list, AGENTS.md). This is the
// adapter's own translation unit, one of the few allowed to include the engine.
#include "streaming/session.h"
#include "end_choice_dialog.h"
#include "end_choice_trigger.h"
#include "quit_key_hook.h"
#include "stream_window_name.h"

Q_LOGGING_CATEGORY(seathubEngine, "seathub.engine")

namespace {

/// ADR-0169: the one consumer of the engine's quit-key hook. The engine calls this from the thread
/// that owns the stream window; the question is opened through a queued call (`end_choice_trigger.h`),
/// because by the time the engine is running that thread is inside `Session::exec()` and Qt only
/// processes events at its own `processEvents` points. No target means the engine's own quit runs
/// unchanged.
MoonlightEngineSession* g_quitKeyTarget = nullptr;

bool handleQuitKey()
{
    if (g_quitKeyTarget == nullptr) {
        return false;
    }
    seathub::queueEndChoice(g_quitKeyTarget);
    return true;
}

namespace {
constexpr int kPictureReturnEventCode = 0x53485231;
int SDLCALL pictureReturnWatch(void* userdata, SDL_Event* event)
{
    if (event->type == SDL_USEREVENT && event->user.code == kPictureReturnEventCode) {
        if (auto* self = static_cast<MoonlightEngineSession*>(userdata)) {
            // Watchers run on the thread that pushes or pumps; only the engine loop's own thread
            // may deliver the facade work (the pushing decoder thread must not queue it).
            if (QThread::currentThread() == self->thread()) {
                emit self->pictureReturned();
            }
        }
    }
    return 0;
}
} // namespace

MoonlightPairedHost::MoonlightPairedHost(NvHTTP& http, const QString& serverInfo)
    : m_computer(new NvComputer(http, serverInfo))
{
    // The engine titles its stream window with this record's name, and the record was just built from
    // what the rig says about itself. A customer must never read a rig's name, and the window title
    // shows in the taskbar and the alt-tab switcher, so the name is replaced here - in this file, not
    // in the engine's - before the engine can see it (CUST-01, OD-13; `stream_window_name.h`).
    SeatHubStreamWindow::applyNeutralName(m_computer);
}

MoonlightPairedHost::~MoonlightPairedHost()
{
    delete m_computer;
}

void MoonlightPairedHost::pinCertificate(const QByteArray& pem)
{
    m_computer->serverCert = QSslCertificate(pem);
    m_paired = true;
}

void MoonlightPairedHost::fetchAppList()
{
    m_appListUnreachable = false;
    try {
        NvHTTP http(m_computer);
        QVector<NvApp> apps = http.getAppList();
        m_appListRead = true;
        if (apps.isEmpty()) {
            return;
        }

        // Upstream keeps the list on the computer record the same way
        // (`ComputerManager::updateComputer`), so the record this client hands the engine has the
        // shape the engine expects when it resolves `currentGameId` itself. The list is kept in the
        // host's own order: upstream's `sortAppList()` is private to `NvComputer`, and nothing here
        // depends on the order - `launchApp()` matches on `currentGameId` or counts, either way.
        m_computer->appList = apps;
    }
    catch (const QtNetworkReplyException& e) {
        m_appListUnreachable = true;
        qCWarning(seathubEngine) << "error reading the host's application list:" << e.what();
    }
    catch (const GfeHttpResponseException& e) {
        qCWarning(seathubEngine) << "the host refused the application list request;"
                                 << "status = " << e.getStatusCode();
    }
    catch (const std::exception& e) {
        qCWarning(seathubEngine) << "error reading the host's application list:" << e.what();
    }
}

EngineLaunchReason MoonlightPairedHost::launchApp(NvApp* out) const
{
    if (out == nullptr) {
        return EngineLaunchReason::CreateFailed;
    }
    if (!m_paired) {
        return EngineLaunchReason::CreateFailed;
    }
    if (!m_appListRead) {
        return EngineLaunchReason::AppListFailed;
    }

    // The host says it is already running something. That is the application to attach to, and
    // the only case where the host names one itself (`NvComputer::currentGameId`, parsed from
    // `serverinfo`). Upstream has the same path - it is what "resume" means.
    if (m_computer->currentGameId != 0) {
        for (const NvApp& app : m_computer->appList) {
            if (app.id == m_computer->currentGameId) {
                *out = app;
                return EngineLaunchReason::Started;
            }
        }
    }

    QVector<NvApp> candidates;
    // By value: `NvApp::isInitialized()` is not a const member upstream, so a const reference
    // cannot be asked.
    for (NvApp app : m_computer->appList) {
        // `hidden` and `isInitialized()` are upstream's own filters (`AppModel` shows exactly the
        // applications that pass them), so "how many applications does this rig serve" is counted
        // the way a customer would count them.
        if (app.isInitialized() && !app.hidden) {
            candidates.append(app);
        }
    }

    if (candidates.isEmpty()) {
        qCWarning(seathubEngine) << "the rig's application list names no launchable application";
        return EngineLaunchReason::NoApp;
    }
    if (candidates.size() > 1) {
        qCWarning(seathubEngine) << "the rig's application list names" << candidates.size()
                                 << "applications to launch; the contract names none";
        return EngineLaunchReason::AppCount;
    }

    *out = candidates.first();
    return EngineLaunchReason::Started;
}

MoonlightEngineSession* MoonlightEngineSession::create(const PairedHostPtr& host, QObject* parent,
                                                        EngineLaunchReason* reason)
{
    if (reason != nullptr) {
        *reason = EngineLaunchReason::CreateFailed;
    }
    auto* paired = dynamic_cast<MoonlightPairedHost*>(host.get());
    if (paired == nullptr || !paired->isPaired()) {
        qCWarning(seathubEngine) << "no paired host to stream from";
        return nullptr;
    }

    NvApp app;
    const EngineLaunchReason launchReason = paired->launchApp(&app);
    if (reason != nullptr) {
        *reason = launchReason;
    }
    if (launchReason != EngineLaunchReason::Started) {
        return nullptr;
    }

    // The computer's name is the neutral word by now, so it says nothing worth logging; the
    // application is what the rig served.
    qCInfo(seathubEngine) << "engine session for application" << app.name;
    return new MoonlightEngineSession(host, app, parent);
}

MoonlightEngineSession::MoonlightEngineSession(PairedHostPtr host, const NvApp& app, QObject* parent)
    : EngineSession(parent),
      m_host(std::move(host))
{
    // Upstream's own construction and wiring order, from `StreamSegue.qml`: the `Session` exists
    // and is connected before any window is handed to it, and `exec()` is what starts the stream.
    // `Session` takes the application by reference and keeps its own copy.
    NvApp launchApp = app;
    m_engine = new Session(static_cast<MoonlightPairedHost*>(m_host.get())->computer(), launchApp);

    // The seven upstream lifecycle signals, plus the launch warning. Forwarded rather than
    // re-interpreted: `SessionLifecycle` is the one place SeatHub maps them onto its own view
    // state, and `SessionSegue.qml` the one place the visibility sequence is applied.
    connect(m_engine, &Session::stageStarting, this, &EngineSession::stageStarting);
    connect(m_engine, &Session::stageFailed, this, &EngineSession::stageFailed);
    connect(m_engine, &Session::connectionStarted, this, &EngineSession::connectionStarted);
    // 08-09 (H11, ADR-0203 AM-5): the run's own confirmed-stream fact, from the engine's real
    // signal. `m_streaming` is already true while the engine is still connecting, so it cannot say
    // whether a charge is real; this can. Reset at the start of every run below.
    connect(m_engine, &Session::connectionStarted, this, [this]() {
        m_runStreamStarted = true;
        // CR-02: a question opened while connecting is already on screen with the free deck; the
        // confirmed start upgrades it in place, without opening, closing or answering anything.
        seathub::EndChoiceDialog::noteStreamConfirmed();
    });
    connect(m_engine, &Session::displayLaunchError, this, &EngineSession::displayLaunchError);
    connect(m_engine, &Session::displayLaunchWarning, this, &EngineSession::displayLaunchWarning);
    connect(m_engine, &Session::quitStarting, this, &EngineSession::quitStarting);
    connect(m_engine, &Session::sessionFinished, this, &EngineSession::sessionFinished);
    connect(m_engine, &Session::readyForDeletion, this, &EngineSession::readyForDeletion);
}

MoonlightEngineSession::~MoonlightEngineSession()
{
    // The engine's `Session` lives exactly as long as this object. Upstream releases it the same
    // way (`StreamSegue.qml` sets `session = null` and lets the QML engine collect it); here the
    // lifecycle detaches before the facade destroys this, so nothing holds a dangling pointer.
    delete m_engine;
}

void MoonlightEngineSession::run(QWindow* window)
{
    // Blocks for the whole stream and pumps the Qt event loop itself - upstream's own contract,
    // and the reason the control-plane objects own a thread (see `SeatHubClient`'s header).
    //
    // CUST-22 / ADR-0169 / ADR-0176: this is the one engine run, and the end question is bound to
    // it. The hook is installed before the engine starts (the engine checks it on `KeyComboQuit`),
    // the answer sink is bound once so the Q, the stream's X and the Qt-path callers all reach the
    // same recipient, and the shown-window watch is registered before `exec()` because the stream
    // window's SHOWN event fires as the engine creates it.
    g_quitKeyTarget = this;
    seathub::QuitKeyHook::install(&handleQuitKey);
    // 08-09 (H11): a new run starts with no confirmed stream, whatever the previous run saw.
    m_runStreamStarted = false;
    seathub::EndChoiceDialog::beginRun([this](const EndChoiceAnswer& answer) {
        // The immutable answer the End will carry (H13). The facade records it, claims the attempt,
        // saves the End and starts its first POST before it asks the adapter to stop (ADR-0176
        // dispatch order), so this sink never stops the stream itself.
        emit endChoiceAnswered(answer);
    }, [this]() {
        // CR-01: the native X reads this run's real fact, never a default (H11, 08-09 repair).
        return m_runStreamStarted;
    });
    SDL_AddEventWatch(&seathub::EndChoiceDialog::watchEvent, nullptr);
    SDL_AddEventWatch(&pictureReturnWatch, this);

    // ADR-0190: a customer command may push a synthetic combo; an event pushed with no loop to read
    // it would otherwise be consumed by the next stream.
    m_streaming = true;
    m_engine->exec(window);
    m_streaming = false;

    SDL_DelEventWatch(&pictureReturnWatch, this);
    SDL_DelEventWatch(&seathub::EndChoiceDialog::watchEvent, nullptr);
    m_questionOpenAtRunEnd = seathub::endChoiceOpen();
    seathub::EndChoiceDialog::endRun();
    seathub::QuitKeyHook::uninstall(&handleQuitKey);
    g_quitKeyTarget = nullptr;
}

bool MoonlightEngineSession::requestEndChoice(QWindow* owner)
{
    return requestEndChoiceWithContext(owner, m_runStreamStarted);
}

bool MoonlightEngineSession::requestEndChoiceConfirmedActive(QWindow* owner)
{
    return requestEndChoiceWithContext(owner, true);
}

bool MoonlightEngineSession::requestEndChoiceWithContext(QWindow* owner, bool activeStream)
{
    // CUST-22 / ADR-0176: one route for every deliberate exit. When the stream window exists the
    // question is over it, on the thread that owns it (this call is already marshalled there by the
    // engine's own delivery or by the facade on the Qt thread). Before it exists the question is
    // owned by the visible Qt window, exactly as the connecting phase needs.
    //
    // CR-02b (08-09 r3 repair): an already-open question goes through the same seam, never through a
    // private already-open shortcut. The seam applies a newly confirmed context to the deck on
    // screen (monotone), so the server's ACTIVE word reaches the question even when this client's own
    // stream fact is still false. Short-cutting here would answer "open" while leaving the free deck
    // up.
    if (seathub::EndChoiceDialog::requestOverStream(activeStream) == seathub::EndRequest::Opened) {
        return true;
    }
    if (owner == nullptr) {
        return false;
    }
    return seathub::showEndChoiceOnQtOwner(
        owner, activeStream, [this](const EndChoiceAnswer& answer) { emit endChoiceAnswered(answer); });
}

void MoonlightEngineSession::openEndChoiceOverStream()
{
    const seathub::EndRequest request = seathub::EndChoiceDialog::requestOverStream(m_runStreamStarted);
    if (request == seathub::EndRequest::NoStream) {
        // No stream window yet (the engine has not created it): there is nothing to ask over, and
        // refusing to let the customer leave would be worse. `interrupt()` is the pre-stream cancel
        // path, which never charges a hold.
        interrupt();
    } else if (request == seathub::EndRequest::Failed) {
        // A live stream whose question could not be created must not be turned into a consent-free
        // quit: the customer is left playing and can ask again.
        qCWarning(seathubEngine) << "end question could not be created; stream left running";
    }
}

void MoonlightEngineSession::stopAfterEndDispatched()
{
    // The End is already persisted and its first POST issued (the facade's handoff). A refused SDL
    // push is retried by the dialog's event watch on every subsequent event.
    seathub::EndChoiceDialog::requestStop([this]() { return pushQuit(); });
}

bool MoonlightEngineSession::pushQuit()
{
    SDL_Event quit;
    SDL_zero(quit);
    quit.type = SDL_QUIT;
    if (SDL_PushEvent(&quit) == 1) {
        return true;
    }
    qCWarning(seathubEngine) << "SDL_PushEvent() for SDL_QUIT was refused; will retry:"
                             << SDL_GetError();
    return false;
}

void MoonlightEngineSession::notifyPictureReturned()
{
    if (!m_streaming.load(std::memory_order_acquire)) {
        return;
    }
    SDL_Event event;
    SDL_zero(event);
    event.type = SDL_USEREVENT;
    event.user.code = kPictureReturnEventCode;
    // Thread-safe in SDL; the watch runs on the engine loop's GUI thread and emits
    // `pictureReturned` there, so the facade moves to `streaming` without needing a Qt pump.
    SDL_PushEvent(&event);
}

void MoonlightEngineSession::interrupt()
{
    // CUST-22 / ADR-0176 (R4 F13): an involuntary end never leaves the question behind. The site is
    // here because `SessionLifecycle::interrupt()` no-ops when no engine is active, so every forced
    // teardown that reaches the adapter closes the question at the same moment it pushes the quit.
    seathub::dismissEndChoice();

    // ADR-0169 item 5: the slot is cleared before anything is synthesised. `interrupt()` runs
    // during the engine run, and the hook would otherwise swallow the quit this method asks for.
    seathub::QuitKeyHook::uninstall(&handleQuitKey);
    g_quitKeyTarget = nullptr;

    // D-02: v6.1.0 has no `Session::interrupt()`, so the engine is handed its own quit event, which
    // its loop handles as an ordinary session end. Pushed explicitly rather than synthesising the
    // quit keystroke: the keystroke would re-enter the hook this method just cleared, and the
    // engine's `SDL_QUIT` path is the same one the hook's default combo produces.
    SDL_Event quit;
    SDL_zero(quit);
    quit.type = SDL_QUIT;

    if (SDL_PushEvent(&quit) != 1) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "SeatHub: SDL_PushEvent() for SDL_QUIT failed: %s", SDL_GetError());
    }
}

namespace seathub {

#ifdef _WIN32
bool showEndChoiceOnQtOwner(QWindow* owner, bool activeStream,
                            const std::function<void(const EndChoiceAnswer&)>& answered)
{
    if (owner == nullptr) {
        return false;
    }
    const HWND hwnd = reinterpret_cast<HWND>(owner->winId());
    return EndChoiceDialog::show(hwnd, nullptr, EndChoiceLabels::approved(activeStream),
                                 [answered](EndChoice choice) {
                                     if (choice != EndChoice::None && answered) {
                                         // H13: build the immutable answer here, in the same
                                         // callback that ends the question, from what it drew.
                                         EndChoiceAnswer answer;
                                         answer.hold = choice == EndChoice::Hold;
                                         answer.holdMinutes =
                                             answer.hold ? EndChoiceDialog::chosenHoldMinutes() : -1;
                                         answer.activeTerms = EndChoiceDialog::chosenAnswerActiveStream();
                                         answered(answer);
                                     }
                                 });
}
#else
// ADR-0176 decision 7: the question is Windows-only; elsewhere there is nothing to open.
bool showEndChoiceOnQtOwner(QWindow*, bool, const std::function<void(const EndChoiceAnswer&)>&)
{
    return false;
}
#endif

void dismissEndChoice()
{
#ifdef _WIN32
    EndChoiceDialog::dismissWithoutAnswer();
#endif
}

bool endChoiceOpen()
{
#ifdef _WIN32
    // CR-06: the stream window owns the popup and Windows destroys it with the owner before
    // `run()` returns. The latch records that unanswered destruction; explicit dismissal does not.
    return EndChoiceDialog::isOpen() || EndChoiceDialog::questionWasTornDownOpen();
#else
    return false;
#endif
}

} // namespace seathub

void MoonlightEngineSession::setDebugLineFilter(const QStringList& enabledLabels)
{
    // See this method's own header comment: a thin forward to the engine's own compositor. Reached
    // through this session object rather than the engine's `Session::get()` global, for the same
    // reason `publishOverlaySurface()` is.
    m_engine->getOverlayManager().setDebugLineFilter(enabledLabels);
}

void MoonlightEngineSession::setTextRasterizer(Overlay::OverlayManager::TextRasterizer rasterizer,
                                               void* context)
{
    // See this method's own header comment: a thin forward to the engine's own compositor, the
    // same idiom as `setDebugLineFilter()` above.
    m_engine->getOverlayManager().setTextRasterizer(rasterizer, context);
}

bool MoonlightEngineSession::publishOverlaySurface(SDL_Surface* surface)
{
    // The overlay manager ADR-0045 added a bitmap input to. Reached through this session object
    // rather than through the engine's `Session::get()` global, so the publisher's "is there a
    // stream to composite into" question is answered by whether a session is attached at all.
    Overlay::OverlayManager& manager = m_engine->getOverlayManager();

    if (surface == nullptr) {
        // The HUD published nothing this frame - the slot's SeatHub content is genuinely gone,
        // not merely toggled off by the engine (Task 05-10-2, ADR-0045). Told apart here rather
        // than in the compositor, which cannot otherwise distinguish this from Moonlight's own
        // `session.cpp` disabling the same overlay while a low-balance warning should stay put.
        manager.clearSeatHubSurface(Overlay::OverlayStatusUpdate);
        manager.setOverlayState(Overlay::OverlayStatusUpdate, false);
        return true;
    }

    // Enable before publishing. The manager only notifies on a state change, so this is
    // idempotent, and it means a HUD published before the renderer has registered is still picked
    // up on the first frame after it does - the HUD's first publish happens on
    // `connectionStarted`, which is before the engine creates its stream window (D-01).
    manager.setOverlayState(Overlay::OverlayStatusUpdate, true);
    return manager.updateOverlaySurface(Overlay::OverlayStatusUpdate, surface);
}

void MoonlightEngineSession::sendSpecialCombo(char letter)
{
    // ADR-0190 AD-1: the same key combination the customer could press, pushed onto SDL's queue.
    // The engine's own matcher (`app/streaming/input/keyboard.cpp`) tests `keysym.sym` and then
    // `keysym.scancode`, and only acts on a non-repeat PRESS carrying all three modifiers, so the
    // event is built to match exactly what a real Ctrl+Alt+Shift+letter press produces. The letter
    // table's syms are lower case (`SDLK_d`), and the scancode is derived from the sym.
    if (!m_streaming) {
        qCWarning(seathubEngine) << "special combo" << letter
                                 << "ignored: no engine event loop is reading events";
        return;
    }

    const char lower = (letter >= 'A' && letter <= 'Z') ? char(letter - 'A' + 'a') : letter;
    SDL_Event event;
    SDL_zero(event);
    event.type = SDL_KEYDOWN;
    event.key.timestamp = 0;
    event.key.windowID = 0;
    event.key.state = SDL_PRESSED;
    event.key.repeat = 0;
    event.key.keysym.sym = static_cast<SDL_Keycode>(lower);
    event.key.keysym.scancode = SDL_GetScancodeFromKey(event.key.keysym.sym);
    event.key.keysym.mod = KMOD_CTRL | KMOD_ALT | KMOD_SHIFT;

    if (SDL_PushEvent(&event) < 0) {
        qCWarning(seathubEngine) << "special combo" << letter
                                 << "was refused by SDL:" << SDL_GetError();
    }
}
