// Lists of YouTube videos: a channel's newest, or what a search finds. The page is asked for once, nothing is kept.
#include "Internal.h"
#include "Json.h"

#include <algorithm>

namespace youtube
{
using namespace winrt::Windows::Data::Json;

bool ChannelId(const std::string& id)
{
    return id.size() == 24 && id.starts_with("UC") &&
           std::all_of(id.begin(), id.end(), [](unsigned char c) { return isalnum(c) || c == '-' || c == '_'; });
}

std::string SearchWords(const std::string& typed)
{
    std::string out;
    for (const char c : typed)
        if (static_cast<unsigned char>(c) >= 32 && c != 127)
            out += c;
    out.erase(0, (std::min)(out.find_first_not_of(' '), out.size()));
    if (out.size() > 100)
    {
        size_t end = 100;
        while (end > 0 && (static_cast<unsigned char>(out[end]) & 0xC0) == 0x80) // not in the middle of a character
            --end;
        out.resize(end);
    }
    while (!out.empty() && out.back() == ' ')
        out.pop_back();
    return out;
}

std::vector<Found> ParseList(const std::string& json, size_t most)
{
    const char* const bad = "YouTube's answer could not be read. The add-on may be out of date: install it again to update it.";
    if (json.empty() || json.size() > 4u << 20 || !Shallow(json))
        throw std::runtime_error(bad);
    std::vector<Found> found;
    try
    {
        JsonObject root { nullptr };
        if (!JsonObject::TryParse(winrt::to_hstring(json), root))
            throw std::runtime_error(bad);
        const IJsonValue entries = Get(root, L"entries", JsonValueType::Array);
        if (!entries)
            throw std::runtime_error(bad);
        for (const IJsonValue& entry : entries.GetArray())
        {
            if (found.size() == most)
                break;
            if (entry.ValueType() != JsonValueType::Object)
                continue;
            const JsonObject e = entry.GetObject();
            const std::string link = "https://www.youtube.com/watch?v=" + winrt::to_string(Text(e, L"id"));
            const std::wstring live = Text(e, L"live_status");
            if (PageLink(link) != link || live == L"is_upcoming") // the id is made of an id's letters, and nothing but one
                continue;
            Found f;
            f.link = link;
            f.title = Title(Text(e, L"title"));
            f.channel = Title(Text(e, L"channel"));
            f.live = live == L"is_live";
            f.duration = f.live ? 0 : Number(e, L"duration");
            if (!(f.duration > 0 && f.duration < 1e7))
                f.duration = 0;
            // yt-dlp's own words for what cannot be played; and each video once: its link is its place in a playlist
            const bool gone = f.title.empty() || f.title == "[Private video]" || f.title == "[Deleted video]";
            if (!gone && std::none_of(found.begin(), found.end(), [&](const Found& other) { return other.link == f.link; }))
                found.push_back(std::move(f));
        }
    }
    catch (const winrt::hresult_error&)
    {
        throw std::runtime_error(bad);
    }
    return found;
}

std::vector<Found> List(const std::filesystem::path& folder, const std::string& channel, const std::string& words, const std::atomic<bool>& cancel)
{
    std::string what;
    if (ChannelId(channel))
        what = "https://www.youtube.com/channel/" + channel + "/videos";
    else if (const std::string clean = SearchWords(words); channel.empty() && !clean.empty())
        what = "ytsearch" + std::to_string(kListed) + ":" + clean;
    else
        throw std::runtime_error("There is nothing to look for.");
    if (!State(folder).installed)
        throw NeedsAddOn();
    const RunResult r = Ask(folder, { L"--flat-playlist", L"--playlist-items", L"1:" + std::to_wstring(kListed) }, what, cancel);
    if (r.code != 0)
        throw std::runtime_error(ErrorSentence(r.err));
    return ParseList(r.out);
}

std::vector<Found> Playlist(const std::filesystem::path& folder, const std::string& id, const std::atomic<bool>& cancel)
{
    const std::string link = "https://www.youtube.com/playlist?list=" + id;
    if (PlaylistId(link) != id || id.empty())
        throw std::runtime_error("That is not a link to a playlist.");
    if (!State(folder).installed)
        throw NeedsAddOn();
    const RunResult r = Ask(folder, { L"--flat-playlist", L"--playlist-items", L"1:" + std::to_wstring(kPlaylist) }, link, cancel);
    if (r.code != 0)
        throw std::runtime_error(ErrorSentence(r.err));
    return ParseList(r.out, kPlaylist);
}

namespace
{
std::string Picture(const std::string& address, const std::atomic<bool>& cancel)
{
    std::string data;
    const std::string sentOn = HttpHop(address, [&](const char* bytes, size_t size)
                                       {
                                           if (data.size() + size > 512u << 10)
                                               throw std::runtime_error("That is no preview picture.");
                                           data.append(bytes, size);
                                       }, cancel);
    return sentOn.empty() ? data : "";
}
} // namespace

// The address is made here, of the checked id: none that an answer names is asked for.
std::string FetchPicture(const std::string& link, const std::atomic<bool>& cancel)
{
    const std::optional<std::string> id = VideoId(link);
    return id ? Picture("https://i.ytimg.com/vi/" + *id + "/mqdefault.jpg", cancel) : std::string();
}

bool PictureAddress(const std::string& address, const std::vector<std::string>& hosts)
{
    std::string host, rest;
    return address.size() <= 2000 && SplitHttps(address, host, rest) && std::find(hosts.begin(), hosts.end(), host) != hosts.end();
}

std::string FetchPictureAt(const std::string& address, const std::vector<std::string>& hosts, const std::atomic<bool>& cancel)
{
    return PictureAddress(address, hosts) ? Picture(address, cancel) : std::string();
}
} // namespace youtube
