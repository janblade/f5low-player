#pragma once
// Twitch's sign-in by device code, the followed channels that are live, and the search for channels, games and their videos. The user signs in on Twitch's own page in the
// computer's browser; no password comes near the player. What it holds is a key that can read the list of followed
// channels and what everybody can see on Twitch, nothing else (scope user:read:follows). Where it is kept: src/player/Account.h.
#include "player/Source.h"

namespace twitch
{
// The player's own registration at dev.twitch.tv: not a secret. Empty: the sign-in is not offered.
inline constexpr const char* ClientId = "vkk8ha73heum703lsvfappx03qzy6f";

struct Request
{
    std::string url;
    std::string key;  // sent as Authorization; empty: none
    std::string form; // of a POST; empty: a GET
};
struct Answer
{
    int status = 0;
    std::string body; // at most 1 MB
};
// Throws a sentence without a connection. No redirect is followed.
using Call = Answer (*)(const Request& request, const char* clientId, const std::atomic<bool>& cancel);
bool GetsKey(const std::string& url); // the key goes to Twitch's two servers and nowhere else: Http throws std::invalid_argument for any other
Answer Http(const Request& request, const char* clientId, const std::atomic<bool>& cancel);

using player::Code; // its page: https://www.twitch.tv/activate...
using player::Key;
using player::Said;

struct Entry // of a search, or of a list opened from one
{
    enum Kind { Live, Channel, Game, Video } kind = Video; // Channel and Game have a list of videos: Service::Videos
    std::string id;    // Channel, Game: digits
    std::string name;
    std::string detail; // Live: the stream's title. Video: whose, and
    std::string date;   // of which day, 2026-12-28; or empty
    double duration = 0;
    std::string link;    // Live, Video
    std::string picture; // Live (of the followed channels), Video: as Twitch says it, for 320x180. Not checked here
};

// All throw a sentence for the user, or youtube::Cancelled. Nothing in it is a key.
struct Service
{
    Call call;
    const char* clientId;

    Code Begin(const std::atomic<bool>& cancel) const;
    Said Ask(const Code& code, Key& key, const std::atomic<bool>& cancel) const; // Yes: Twitch gave out a key, once; Validate it
    // Twitch wants the key looked at before its first use and every hour; whose it is goes into it. False: Twitch does not
    // take it. Throws too if it can do more than read the followed channels.
    bool Validate(Key& key, const std::atomic<bool>& cancel) const;
    bool Renew(Key& key, const std::atomic<bool>& cancel) const; // works once for a key: keep the new one at once. False: refused
    bool Live(const Key& key, std::vector<Entry>& live, const std::atomic<bool>& cancel) const; // the first 20. False: as Validate
    // Games whose name begins with the words, then the channels Twitch finds by their name; one that is live comes twice, Live
    // first. Twitch has no search in the titles of videos. At most kListed. False: as Validate
    bool Search(const Key& key, const std::string& words, std::vector<Entry>& found, const std::atomic<bool>& cancel) const;
    // A channel's newest videos, or a game's most watched ones of this week. At most kListed. False: as Validate
    bool Videos(const Key& key, bool ofGame, const std::string& id, std::vector<Entry>& found, const std::atomic<bool>& cancel) const;
    void Revoke(const Key& key, const std::atomic<bool>& cancel) const;
};
} // namespace twitch
