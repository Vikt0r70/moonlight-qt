#pragma once

// The queued hop the engine's quit-key hook uses to reach the SeatHub adapter (ADR-0169, ADR-0176).
//
// `QuitKeyHook::handle()` runs on the thread that owns the stream window, inside the engine's
// keyboard handler. The adapter's slot opens the question, which must happen on that same thread but
// must not run inside the hook: invoking it through the meta-object system lets Qt deliver it at the
// engine's own `processEvents` points and keeps the hook a two-line engine change. Header-only so
// the adapter can be its only caller without introducing another translation unit.

#include <QMetaObject>
#include <QObject>

namespace seathub {

/// Ask `target` to open the end question over the running stream, on its own thread, without
/// blocking the caller. A null target (no adapter for this run) is a no-op, which is what makes the
/// engine's default quit path survive a run with no consumer.
inline void queueEndChoice(QObject* target)
{
    if (!target) {
        return;
    }
    QMetaObject::invokeMethod(target, "openEndChoiceOverStream", Qt::QueuedConnection);
}

} // namespace seathub
