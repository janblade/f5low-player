#pragma once
// Links to YouTube, Twitch and other sites, as an add-on the user installs: yt-dlp finds the streams, Deno runs YouTube's JavaScript for it. Nothing
// here contacts anybody until Install or Resolve is called. No GPU, no window; the calls that work block and are meant for
// a worker thread. cancel: setting it from any thread makes them throw Cancelled soon (at most 1 s).
#include "media/Source.h"

#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace youtube
{
struct Cancelled : std::runtime_error
{
    Cancelled() : std::runtime_error("cancelled") {}
};

struct NeedsAddOn : std::runtime_error // Resolve: this link cannot be played without it
{
    NeedsAddOn() : std::runtime_error("The link add-on is not installed.") {}
};

// The 11-character id in a pasted youtube.com / youtu.be link; nothing: not a link to one video.
std::optional<std::string> VideoId(const std::string& text);
bool ChannelId(const std::string& id);
std::string WatchLink(const std::string& id); // https://www.youtube.com/watch?v=<id>
// The page a pasted link leads to, as the player keeps and shows it: made anew from the checked name or number in it, never
// the pasted text. A YouTube video, a playlist or a channel's live stream (.../@name/live); a Twitch channel, recording or clip.
// Of any other site the whole address, as https, if its server has a public name.
std::optional<std::string> PageLink(const std::string& text);
// The list in a link to a YouTube playlist, or to a video in one; "" also for the endless ones YouTube mixes for a video.
std::string PlaylistId(const std::string& text);
enum class Site { YouTube, Twitch, Other };
Site SiteOf(const std::string& pageLink);
std::string Service(const std::string& pageLink); // "YouTube", "Twitch", "example.com"; for the window and the log
bool DirectFile(const std::string& pageLink);     // by its name a video file of another site: may need no add-on
bool Secret(const std::string& pageLink);         // a file or stream whose address has a query, often a key: not to be kept

struct AddOn
{
    bool installed = false;
    std::string ytdlp, deno; // versions
    uint64_t downloadBytes = 0; // about how much Install fetches, for the question before it
};
AddOn State(const std::filesystem::path& folder); // fast, no network, runs nothing

// Fetches what is missing or, for yt-dlp, older than the newest release; every file is checked before it gets its name.
// Throws a sentence for the user. A failed or cancelled one leaves what was installed before.
void Install(const std::filesystem::path& folder, const std::function<void(const char* what, double share)>& progress,
             const std::atomic<bool>& cancel);
void Remove(const std::filesystem::path& folder); // only the add-on's own files

struct Quality
{
    int width = 0, height = 0; // of other sites 0: not known
    double fps = 0;
    std::string codec; // "AV1", "VP9", "H.264"; of other sites also "HEVC" or "": another
    MediaSource source;
};

struct Found // one line of a list
{
    std::string link, title, channel; // link: a WatchLink; channel: empty in a list of one channel
    double duration = 0;              // seconds; 0: unknown
    bool live = false;
};

struct Video
{
    std::string link, title;        // title: UTF-8, no control characters, at most 200 characters
    double duration = 0;            // seconds; 0: unknown, or live
    bool live = false;
    std::string channelId, channel; // of a YouTube video, its name as `title`; empty: not known
    std::vector<Found> list;        // of a link to a playlist: what is in it, and `link` is its first video's
    std::vector<Quality> qualities; // one per height, highest first; SDR only; the codec the GPU decodes, else the cheapest
};

struct Decodes // what the graphics card decodes
{
    bool av1 = false, vp9 = false;
};

// Some seconds. Throws NeedsAddOn, or a sentence for the user: private, live, removed, no connection, the add-on is out of date...
Video Resolve(const std::filesystem::path& folder, const std::string& pageLink, const Decodes& gpu, const std::atomic<bool>& cancel);

std::string SearchWords(const std::string& typed); // no control characters, at most 100 bytes
constexpr int kListed = 20;    // at most
constexpr int kPlaylist = 200; // of a playlist
// A channel's newest videos (its id), or with an empty one what YouTube finds for the words. About 4 s. Throws as Resolve does.
std::vector<Found> List(const std::filesystem::path& folder, const std::string& channel, const std::string& words, const std::atomic<bool>& cancel);
std::vector<Found> Playlist(const std::filesystem::path& folder, const std::string& id, const std::atomic<bool>& cancel);
std::string FetchPicture(const std::string& link, const std::atomic<bool>& cancel); // a video's small preview, a JPEG not yet looked at
bool PictureAddress(const std::string& address, const std::vector<std::string>& hosts); // https, and on exactly one of these servers
std::string FetchPictureAt(const std::string& address, const std::vector<std::string>& hosts, const std::atomic<bool>& cancel); // as above; "" from elsewhere

// The one to start with: the highest that is not above the screen; if none reaches it, the highest there is. More than 60
// pictures a second never. -1: the list is empty.
int Choose(const std::vector<Quality>& qualities, int screenHeight);
} // namespace youtube
