#pragma once
// Twitch's sign-in by device code, and the followed channels that are live. The user signs in on Twitch's own page in the
// computer's browser; no password comes near the player. What it holds is a key that can read the list of followed
// channels and nothing else (scope user:read:follows), kept encrypted by Windows for this user (DPAPI).
#include "youtube/YouTube.h"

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
enum class Said { Waiting, Slower, Yes, No };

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
    bool Live(const Key& key, std::vector<youtube::Found>& live, const std::atomic<bool>& cancel) const; // the first 20. False: as Validate
    void Revoke(const Key& key, const std::atomic<bool>& cancel) const;
};

void Save(const std::filesystem::path& file, const Key& key); // throws a sentence
bool Delete(const std::filesystem::path& file); // false: Windows does not let it
Key Load(const std::filesystem::path& file);                  // empty: none, or not this user's
} // namespace twitch
