#pragma once
// The connection to Twitch for the window: one worker thread around src/twitch. It contacts nobody before the user
// connects, or uses the search's Twitch side while connected.
#include "twitch/Twitch.h"

#include <memory>
#include <thread>

namespace player
{
class Account
{
  public:
    struct Results
    {
        bool loading = false, done = false; // done: with rows, none, or a problem
        std::string problem;
        std::vector<twitch::Entry> rows;
    };
    struct View
    {
        bool offered = false;   // the player has a registration at Twitch
        std::string name;       // connected as; empty: not
        bool signing = false;   // the sign-in goes on, or ended with `problem`
        std::string code, page; // while signing: to type, and where. Not for the log
        double until = 0;       // Clock::Qpc
        std::string problem;    // of the sign-in, or of the list
        bool ended = false;     // signing: this code is over, a new one can be asked for
        bool loading = false, listed = false;
        std::vector<youtube::Found> live;
        Results found;         // of the search
        bool opened = false;   // one of its rows
        twitch::Entry of;      // that row
        Results videos;        // its list
    };

    Account(twitch::Service service, std::filesystem::path file);
    ~Account(); // cancels; at most 1 s, or 9 s while a key is renewed; after that the thread is left behind
    Account(const Account&) = delete;
    Account& operator=(const Account&) = delete;

    void Connect(); // also: a new code
    void Cancel();  // the sign-in
    void SignOut(); // the key is deleted here first, then given back to Twitch
    void Look();    // the followed channels that are live, if the last answer is over a minute old
    // These do nothing without a connection. A new one of them ends the one that runs; the followed channels then come after it
    void Find(const std::string& words);
    void Stop();                       // the search; what was found is dropped
    void Open(const twitch::Entry& of); // the videos of a channel or a game; also: once more
    void Back();                       // to what was found
    View Now() const;
    bool News(); // something changed since the last call

  private:
    struct Shared;
    std::shared_ptr<Shared> _s;
    std::thread _thread;
};
} // namespace player
