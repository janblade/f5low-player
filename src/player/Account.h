#pragma once
// The connection to a source with a sign-in (Twitch, Crunchyroll), for the window: one worker thread around the source, and the file that
// holds the key. It contacts nobody before the user connects, or looks at the source's pages while connected.
#include "Source.h"

#include <memory>
#include <thread>

namespace player
{
// The key's file, encrypted by Windows for this user (DPAPI). service: its name, for the sentences
void Save(const std::filesystem::path& file, const Key& key, const std::string& service); // throws a sentence
bool Delete(const std::filesystem::path& file); // false: Windows does not let it
Key Load(const std::filesystem::path& file);    // empty: none, or not this user's

class Account
{
  public:
    struct Results
    {
        bool loading = false, done = false; // done: with rows, none, or a problem
        std::string problem;
        Page page;
    };
    struct View
    {
        bool offered = false;   // the source can work here
        std::string why;        // else: why not
        bool connected = false;
        std::string name;       // connected as; may be empty where SignIn::nameless
        bool signing = false;   // the sign-in goes on, or ended with `problem`
        std::string code, page; // while signing: to type, and where. Not for the log
        double until = 0;       // Clock::Qpc
        std::string problem;    // of the sign-in, or of the list
        bool ended = false;     // signing: this code is over, a new one can be asked for
        bool loading = false, listed = false;
        Page live;            // what it shows by itself: the followed channels, the front page
        Results recents;      // of Source::recents
        Results found;         // of the search
        bool opened = false;   // one of its rows
        bool deeper = false;   // it was opened from another such page: Back leads there
        Row of;                // that row
        Results videos;        // its list
    };

    Account(Source source, std::filesystem::path file); // file: the key's
    void Leave(); // ends its work without waiting for it. For several at once: each first, or their destructors wait one after the other
    ~Account();   // the same, and waits: at most 1 s, and up to 8 s from Leave while a key is renewed; after that the thread is left behind
    Account(const Account&) = delete;
    Account& operator=(const Account&) = delete;

    void Connect(); // also: a new code
    void Cancel();  // the sign-in
    void SignOut(); // the key is deleted here first, then given back to the service if that has a call for it (SignIn::revoke)
    // What the source shows by itself, and what the account watched, if the last answer is over a minute old. again: in any case
    void Look(bool again = false);
    // These do nothing without a connection. A new one of them ends the one that runs; what Look asked for then comes after it
    void Find(const std::string& words);
    void Stop();                       // the search; what was found is dropped
    void Open(const Row& of);          // the page a row opens; also: once more
    void Back();                       // to where that row is, which may be another opened page: it is still there
    View Now() const;
    bool News(); // something changed since the last call

  private:
    struct Shared;
    std::shared_ptr<Shared> _s;
    std::thread _thread;
};
} // namespace player
