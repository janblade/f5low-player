#pragma once
// The sources the player comes with, each a player::Source around the code that does its work.
#include "Source.h"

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

Source YouTubeSource(const AddOnCalls& addOn); // its pages: AddOnCalls::list's keys
} // namespace player
