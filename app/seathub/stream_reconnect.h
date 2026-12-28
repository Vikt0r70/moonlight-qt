#pragma once

#include <QtGlobal>

#include <limits>

namespace seathub {

/// How long RentaPC tries to get a customer back after the connection to the PC drops, counted
/// from the engine's end. Not the 30 s pairing limit: a short outage must fit inside it.
constexpr int STREAM_RECONNECT_WINDOW_SECONDS = 120;

/// "The engine logged no `Connection terminated` line."
constexpr int kNoEngineTerminationCode = (std::numeric_limits<int>::min)();

/// The facts of one finished engine run, as the reconnect decision reads them. Everything here is
/// either about that run or says that something has already ended this rental.
struct LostStreamFacts
{
    bool pictureShown = false;      ///< this run drew a picture
    int terminationCode = kNoEngineTerminationCode;
    bool quitBeforeCode = false;    ///< a quit was logged first, so a person or Windows ended it
    bool endMarked = false;         ///< Cancel, End, a chosen ending or a stop request
    bool endClaimed = false;        ///< the one End of this session is already taken
    bool questionOpen = false;      ///< the End question was on screen when the run finished
    bool sessionOver = false;       ///< the server ended it, or the account is signing out
};

/// The engine's codes for "the connection was lost": `-1` and the Windows socket errors.
bool isLostConnectionCode(int code);

/// Whether RentaPC may try to get the customer back instead of ending the session.
bool shouldReconnect(const LostStreamFacts& facts);

/// The one reconnect try and its state. Facade thread only, so it takes no lock.
class StreamReconnect
{
public:
    enum class State {
        Idle,       ///< no try
        Waiting,    ///< looking for the PC; the only state an engine may be started from
        Starting    ///< the one new stream has been asked for
    };

    State state() const { return m_state; }

    /// The running try's id, so an answer that arrives late can be told apart.
    quint64 id() const { return m_id; }

    bool current(quint64 id) const;

    /// Opens a try and returns its id.
    quint64 begin();

    /// `Waiting` to `Starting`, once per try. False for a stale id or a second ask.
    bool claimStart(quint64 id);

    /// Ends the try, however it went. Every id handed out before is stale afterwards.
    void finish();

private:
    State m_state = State::Idle;
    quint64 m_id = 0;
};

} // namespace seathub
