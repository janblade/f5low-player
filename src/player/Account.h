#pragma once
// The connection to Twitch for the window: one worker thread around src/twitch. It contacts nobody before the user
// connects, or opens the search while connected.
#include "twitch/Twitch.h"

#include <memory>
#include <thread>

namespace player
{
class Account
{
  public:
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
    };

    Account(twitch::Service service, std::filesystem::path file);
    ~Account(); // cancels; at most 1 s, or 9 s while a key is renewed; after that the thread is left behind
    Account(const Account&) = delete;
    Account& operator=(const Account&) = delete;

    void Connect(); // also: a new code
    void Cancel();  // the sign-in
    void SignOut(); // the key is deleted here first, then given back to Twitch
    void Look();    // the followed channels that are live, if the last answer is over a minute old
    View Now() const;
    bool News(); // something changed since the last call

  private:
    struct Shared;
    std::shared_ptr<Shared> _s;
    std::thread _thread;
};
} // namespace player
