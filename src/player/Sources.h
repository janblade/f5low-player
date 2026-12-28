#pragma once
// The sources the player comes with, each a player::Source around the code that does its work.
#include "Source.h"
#include "twitch/Twitch.h"

namespace player
{
// What the link add-on does for them (src/youtube): it finds the streams of YouTube, Twitch and other sites.
struct AddOnCalls
{
    youtube::AddOn (*state)(const std::filesystem::path& folder);
    youtube::Video (*resolve)(const std::filesystem::path& folder, const std::string& pageLink, const youtube::Decodes& gpu,
                              const std::atomic<bool>& cancel);
    // key: 'c' and a channel's id, 'p' and a playlist's, or 's' and words to search for
    std::vector<youtube::Found> (*list)(const std::filesystem::path& folder, const std::string& key, const std::atomic<bool>& cancel);
};

// The picture of a row (LinkBackend::picture): YouTube's by the video's id, Twitch's from its picture server, nothing else
std::string FetchPicture(const std::string& picture, const std::atomic<bool>& cancel);

// What no other claims: files, and links to other sites. Its pages: a folder's path, the videos in it
Source LocalSource(const AddOnCalls& addOn);
Source YouTubeSource(const AddOnCalls& addOn); // its pages: AddOnCalls::list's keys
// Its pages: "" the followed channels that are live, 's' and words, a channel's number, 'g' and a game's: their videos
Source TwitchSource(const AddOnCalls& addOn, const twitch::Service& service);
} // namespace player
