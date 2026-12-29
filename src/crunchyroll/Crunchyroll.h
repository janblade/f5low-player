#pragma once
// Crunchyroll's sign-in by device code, and what the player browses there: the account's history and watchlist, the front page's
// rows, the search, and a show with its seasons and the episodes of one of them. Nothing here plays, fetches or marks an episode.
// The user signs in on Crunchyroll's own page in the computer's browser; no password comes near the player. Where the key is kept: src/player/Account.h.
#include "player/Source.h"

namespace crunchyroll
{
// Who the player is to Crunchyroll: read from a file the user puts into the player's data folder, two lines, its id and its
// secret. Neither is in this repository, in the log or in a message.
struct Registration
{
    std::string id, secret;
    bool Known() const { return !id.empty(); }
};
Registration ReadRegistration(const std::filesystem::path& file); // no such file, or anything odd in it: not known

struct Request
{
    std::string url;
    std::string key;  // sent as Authorization; empty: the registration is
    std::string body; // of a POST; empty: a GET
    bool json = false; // what the body is; else a form
};
struct Answer
{
    int status = 0;
    std::string body; // at most 4 MB
};
// Throws a sentence without a connection. No redirect is followed.
using Call = Answer (*)(const Request& request, const Registration& registration, const std::atomic<bool>& cancel);
bool GetsKey(const std::string& url); // the key and the registration go to Crunchyroll's server and nowhere else: Http throws std::invalid_argument for any other
Answer Http(const Request& request, const Registration& registration, const std::atomic<bool>& cancel);

using player::Code; // its page is made here, whatever Crunchyroll names: https://www.crunchyroll.com/activate?code=...
using player::Key;  // without a name if the account's profile tells none. Its e-mail address is never read
using player::Said;

struct Entry // an episode, a show, or a page of its own; one of `id`, `series` and `link` is there. Ids are letters and digits
{
    std::string id;             // the episode's
    std::string series, season; // may be unknown
    std::string link;           // of a thing that is neither an episode nor a show (an artist page): its address, without the query
    std::string title, show, seasonName;
    int number = 0, seasonNumber = 0; // 0: unknown
    double duration = 0, position = 0; // seconds
    bool watched = false;              // to its end
    std::string wide, tall;            // its pictures, as Crunchyroll says them. Not checked here
};
struct Shelf
{
    std::string name;
    std::vector<Entry> entries;
};
struct Season // of a show, in the order Crunchyroll lists them
{
    std::string id, name; // the name may be empty: the player says "Season" and its number
    int number = 0;       // 0: unknown
};
struct Show
{
    std::string title, text, tall;
    std::string seasonName;
    bool season = false; // it is known, and `episodes` are its
    std::vector<Entry> episodes;
    std::vector<Season> seasons; // what the show has; empty: Crunchyroll said nothing of them
};

// All throw a sentence for the user, or youtube::Cancelled. Nothing in it is a key. False: Crunchyroll does not take the key (any more)
struct Service
{
    Call call;
    Registration registration;

    Code Begin(const std::atomic<bool>& cancel) const;
    Said Ask(const Code& code, Key& key, const std::atomic<bool>& cancel) const; // Yes: a key was given out, once; Validate it
    bool Validate(Key& key, const std::atomic<bool>& cancel) const; // whose it is goes into it
    bool Renew(Key& key, const std::atomic<bool>& cancel) const;    // works once for a key: keep the new one at once
    // At most kListed of everything, but for a season's episodes: kPlaylist
    bool History(const Key& key, std::vector<Entry>& found, const std::atomic<bool>& cancel) const;
    // `most`: how many of them, at most; the default is youtube::kListed, and the tab that shows the whole list asks for more
    bool Watchlist(const Key& key, std::vector<Entry>& found, const std::atomic<bool>& cancel, size_t most = 20) const;
    bool Feed(const Key& key, std::vector<Shelf>& found, const std::atomic<bool>& cancel) const;
    bool Search(const Key& key, const std::string& words, std::vector<Entry>& found, const std::atomic<bool>& cancel) const; // each show once
    bool About(const Key& key, const std::string& series, const std::string& season, Show& found, const std::atomic<bool>& cancel) const;
};

bool Id(const std::string& s);
} // namespace crunchyroll
