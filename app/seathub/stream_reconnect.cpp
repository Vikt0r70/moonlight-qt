#include "stream_reconnect.h"

namespace seathub {

bool isLostConnectionCode(int code)
{
    // The engine's generic failure, and the Windows socket errors it passes through.
    return code == -1 || (code >= 10000 && code <= 11999);
}

bool shouldReconnect(const LostStreamFacts& facts)
{
    return facts.pictureShown && isLostConnectionCode(facts.terminationCode)
        && !facts.quitBeforeCode && !facts.endMarked && !facts.endClaimed && !facts.questionOpen
        && !facts.sessionOver;
}

bool StreamReconnect::current(quint64 id) const
{
    return m_state != State::Idle && id == m_id;
}

quint64 StreamReconnect::begin()
{
    m_state = State::Waiting;
    return ++m_id;
}

bool StreamReconnect::claimStart(quint64 id)
{
    if (m_state != State::Waiting || id != m_id) {
        return false;
    }
    m_state = State::Starting;
    return true;
}

void StreamReconnect::finish()
{
    m_state = State::Idle;
}

} // namespace seathub
