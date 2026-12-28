#pragma once
// Twitch's sign-in by device code, and the followed channels that are live. The user signs in on Twitch's own page in the
// computer's browser; no password comes near the player. What it holds is a key that can read the list of followed
// channels and nothing else (scope user:read:follows), kept encrypted by Windows for this user (DPAPI).
#include "youtube/YouTube.h"

namespace twitch
{
// The player's own registration at dev.twitch.tv: not a secret. Empty: the sign-in is not offered.
inline constexpr const char* ClientId = "";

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
Answer Http(const Request& request, const char* clientId, const std::atomic<bool>& cancel);

struct Code
{
    std::string device; // a secret of this sign-in
    std::string user;   // to type on the page
    std::string page;   // https://www.twitch.tv/activate...
    double seconds = 0; // how long it is good for
    double interval = 5;
};
struct Key
{
    std::string access, refresh, login, id;
};
enum class Said { Waiting, Yes, No };

// All throw a sentence for the user, or youtube::Cancelled. Nothing in it is a key.
struct Service
{
    Call call;
    const char* clientId;

    Code Begin(const std::atomic<bool>& cancel) const;
    Said Ask(const Code& code, Key& key, const std::atomic<bool>& cancel) const; // Yes: key is whole
    // Twitch wants the key looked at before its first use and every hour. False: Twitch no longer takes it.
    // changed: a key can be renewed once only, so the new one must be kept at once
    bool Check(Key& key, bool& changed, const std::atomic<bool>& cancel) const;
    std::vector<youtube::Found> Live(const Key& key, const std::atomic<bool>& cancel) const;
    void Revoke(const Key& key, const std::atomic<bool>& cancel) const;
};

void Save(const std::filesystem::path& file, const Key& key); // throws a sentence
Key Load(const std::filesystem::path& file);                  // empty: none, or not this user's
} // namespace twitch
