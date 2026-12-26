// Resolve: yt-dlp run on a link we built ourselves, and its JSON read as what it is, somebody else's text.
#include "Internal.h"

#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>

namespace youtube
{
namespace
{
using namespace winrt::Windows::Data::Json;

// Missing or of another type reads as nothing
IJsonValue Get(const JsonObject& o, const wchar_t* key, JsonValueType type)
{
    if (!o.HasKey(key))
        return nullptr;
    const IJsonValue v = o.Lookup(key);
    return v.ValueType() == type ? v : nullptr;
}
std::wstring Text(const JsonObject& o, const wchar_t* key)
{
    const IJsonValue v = Get(o, key, JsonValueType::String);
    return v ? std::wstring(v.GetString()) : std::wstring();
}
double Number(const JsonObject& o, const wchar_t* key, double otherwise = 0)
{
    const IJsonValue v = Get(o, key, JsonValueType::Number);
    const double n = v ? v.GetNumber() : otherwise;
    return std::isfinite(n) ? n : otherwise;
}

// "" unless every character is printable ASCII: what goes into addresses and request headers
std::string Ascii(const std::wstring& s)
{
    if (!std::all_of(s.begin(), s.end(), [](wchar_t c) { return c >= 32 && c < 127; }))
        return {};
    std::string out;
    for (const wchar_t c : s)
        out += (char) c;
    return out;
}

// UTF-8, without control characters (and the ones that turn text around), at most 200 characters
std::string Title(const std::wstring& s)
{
    std::wstring kept;
    int characters = 0;
    for (const wchar_t c : s)
    {
        if (c < 32 || (c >= 127 && c < 160) || (c >= 0x2028 && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069) || c == 0xfe0f)
            continue; // the last one asks for the emoji style and would draw as a gap
        if ((c < 0xdc00 || c > 0xdfff) && ++characters > 200) // the second half of a pair does not count
            break;
        kept += c;
    }
    const int size = WideCharToMultiByte(CP_UTF8, 0, kept.data(), (int) kept.size(), nullptr, 0, nullptr, nullptr);
    std::string out(size, 0);
    WideCharToMultiByte(CP_UTF8, 0, kept.data(), (int) kept.size(), out.data(), size, nullptr, nullptr);
    return out;
}

// The parser recurses: a deeply nested text would run it out of stack
bool Shallow(const std::string& json)
{
    int depth = 0;
    bool quoted = false;
    for (size_t i = 0; i < json.size(); ++i)
    {
        const char c = json[i];
        if (quoted)
        {
            if (c == '\\')
                ++i;
            else if (c == '"')
                quoted = false;
        }
        else if (c == '"')
            quoted = true;
        else if (c == '{' || c == '[')
        {
            if (++depth > 32)
                return false;
        }
        else if (c == '}' || c == ']')
            --depth;
    }
    return true;
}

struct Stream
{
    Quality q;
    double rate = 0;
};

// Lower is better
int CodecRank(const std::string& codec, const Decodes& gpu)
{
    if (codec == "AV1" && gpu.av1)
        return 0;
    if (codec == "VP9" && gpu.vp9)
        return 1;
    return codec == "H.264" ? 2 : 3; // 3: decoded by the processor, so the least data
}

Video Read(const JsonObject& root, const std::string& link, const Decodes& gpu, double& availableAt)
{
    const bool twitch = !strcmp(Service(link), "Twitch");
    const std::wstring live = Text(root, L"live_status");
    const IJsonValue isLive = Get(root, L"is_live", JsonValueType::Boolean);
    if (live == L"is_upcoming")
        throw std::runtime_error("This video has not started yet.");
    if (live == L"post_live")
        throw std::runtime_error("This stream has only just ended; YouTube is still preparing the video.");

    Video video;
    video.link = link;
    const bool onAir = live == L"is_live" || (isLive && isLive.GetBoolean());
    // yt-dlp calls the recording of a stream that still runs live too: it begins at its beginning
    video.live = onAir && link.find("twitch.tv/videos/") == std::string::npos;
    video.title = Title(Text(root, L"title"));
    video.duration = Number(root, L"duration");
    // yt-dlp puts the time of asking behind a live title, " 2026-12-26 15:00", and " (live)" behind a Twitch channel's name
    if (const size_t n = video.title.size(); onAir && n > 17 && video.title[n - 17] == ' ' && video.title[n - 3] == ':' && video.title[n - 6] == ' ')
        video.title.resize(n - 17);
    if (onAir && twitch && video.title.ends_with(" (live)"))
        video.title.resize(video.title.size() - 7);
    if (video.live || video.duration < 0 || video.duration > 1e7)
        video.duration = 0;

    const IJsonValue list = Get(root, L"formats", JsonValueType::Array);
    if (!list)
        throw std::runtime_error(Service(link) + std::string(" sent no streams for this video."));

    std::map<int, Stream> heights;
    std::string sound, soundAgent;
    double soundLanguage = -1e9, soundRate = 0;
    int soundKind = 0; // 2: opus, 1: AAC
    for (const IJsonValue& entry : list.GetArray())
    {
        if (entry.ValueType() != JsonValueType::Object)
            continue;
        const JsonObject f = entry.GetObject();
        const std::string url = Ascii(Text(f, L"url"));
        const IJsonValue drm = Get(f, L"has_drm", JsonValueType::Boolean);
        // live streams and Twitch's recordings come as playlists with picture and sound in one, Twitch's clips as such files
        const std::wstring protocol = Text(f, L"protocol");
        const bool playlist = protocol == L"m3u8_native" || protocol == L"m3u8";
        const bool whole = video.live || twitch;
        if (!(playlist ? whole : protocol == L"https" && !video.live) || !StreamUrl(url, twitch) || (drm && drm.GetBoolean()))
            continue;
        availableAt = std::max(availableAt, Number(f, L"available_at"));
        std::string agent;
        if (const IJsonValue headers = Get(f, L"http_headers", JsonValueType::Object))
            agent = Ascii(Text(headers.GetObject(), L"User-Agent"));
        if (agent.size() > 300)
            agent.clear();

        std::wstring vcodec = Text(f, L"vcodec"), acodec = Text(f, L"acodec");
        double width = Number(f, L"width");
        const double height = Number(f, L"height");
        if (twitch && !playlist) // a clip: all it says is the height
        {
            if (Text(f, L"format_id").starts_with(L"portrait"))
                continue;
            vcodec = L"avc1";
            acodec = L"mp4a";
            width = std::round(height * 16 / 9);
        }
        const double rate = Number(f, L"tbr");
        if (vcodec == L"none")
        {
            if (whole)
                continue;
            const std::wstring format = Text(f, L"format_id");
            const int kind = acodec == L"opus" ? 2 : acodec.rfind(L"mp4a", 0) == 0 ? 1 : 0;
            if (kind == 0 || format.find(L"-drc") != std::wstring::npos)
                continue;
            // the original language first, then opus, then the bit rate
            const double language = Number(f, L"language_preference", -1);
            const double abr = Number(f, L"abr", rate);
            if (language > soundLanguage || (language == soundLanguage && (kind > soundKind || (kind == soundKind && abr > soundRate))))
            {
                sound = url;
                soundAgent = agent;
                soundLanguage = language;
                soundKind = kind;
                soundRate = abr;
            }
            continue;
        }

        Stream s;
        s.q.codec = vcodec.rfind(L"av01", 0) == 0                                    ? "AV1"
                    : vcodec.rfind(L"vp9", 0) == 0 || vcodec.rfind(L"vp09", 0) == 0 ? "VP9"
                    : vcodec.rfind(L"avc1", 0) == 0                                 ? "H.264"
                                                                                    : "";
        const std::wstring range = Text(f, L"dynamic_range");
        s.q.fps = Number(f, L"fps");
        if (s.q.codec.empty() || (whole ? acodec.empty() || acodec == L"none" : acodec != L"none") || !(range.empty() || range == L"SDR") || width < 1 || width > 16384 ||
            height < 1 || height > 16384 || s.q.fps < 0 || s.q.fps > 60.5)
            continue;
        s.q.width = (int) width;
        s.q.height = (int) height;
        s.q.source.video = url;
        s.q.source.playlist = playlist;
        s.q.source.live = video.live;
        s.q.source.fps = video.live ? s.q.fps : 0;
        s.q.source.userAgent = agent;
        s.rate = rate;

        const auto [at, added] = heights.try_emplace(s.q.height, s);
        if (added)
            continue;
        const Stream& had = at->second;
        const int rank = CodecRank(s.q.codec, gpu), hadRank = CodecRank(had.q.codec, gpu);
        bool better;
        if (std::lround(s.q.fps) != std::lround(had.q.fps))
            better = s.q.fps > had.q.fps; // the smoother one
        else if (rank != hadRank)
            better = rank < hadRank;
        else
            better = rank == 3 ? s.rate < had.rate : s.rate > had.rate;
        if (better)
            at->second = s;
    }
    if (heights.empty() || (sound.empty() && !video.live && !twitch))
        throw std::runtime_error("This video has no streams the player can play.");

    for (auto it = heights.rbegin(); it != heights.rend(); ++it)
    {
        Quality q = it->second.q;
        if (!video.live && !twitch)
            q.source.sound = sound;
        if (q.source.userAgent.empty())
            q.source.userAgent = soundAgent;
        q.source.network = true;
        q.source.duration = video.duration;
        video.qualities.push_back(std::move(q));
    }
    return video;
}

bool Has(const std::string& text, std::initializer_list<const char*> any)
{
    return std::any_of(any.begin(), any.end(), [&](const char* s) { return text.find(s) != std::string::npos; });
}
} // namespace

void WaitUntil(double availableAt, const std::atomic<bool>& cancel)
{
    const auto now = []
    { return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(); };
    // a second on top: the time comes in whole seconds
    for (const double until = std::min(availableAt + 1, now() + 20); availableAt > 0 && now() < until;)
    {
        if (cancel)
            throw Cancelled();
        Sleep(50);
    }
}

Video ParseVideo(const std::string& json, const std::string& pageLink, const Decodes& gpu, double* availableAt)
{
    const std::string bad = Service(pageLink) + std::string("'s answer could not be read. The add-on may be out of date: install it again to update it.");
    if (json.empty() || json.size() > 8u << 20 || !Shallow(json))
        throw std::runtime_error(bad);
    try
    {
        JsonObject root { nullptr };
        if (!JsonObject::TryParse(winrt::to_hstring(json), root))
            throw std::runtime_error(bad);
        double at = 0;
        Video video = Read(root, pageLink, gpu, at);
        if (availableAt)
            *availableAt = at;
        return video;
    }
    catch (const winrt::hresult_error&)
    {
        throw std::runtime_error(bad);
    }
}

std::string ErrorSentence(const std::string& stderrText, bool twitch)
{
    const std::string service = twitch ? "Twitch" : "YouTube";
    // Only the ERROR lines: a warning about something else must not choose the sentence
    std::string e;
    for (size_t at = 0; at < stderrText.size();)
    {
        const size_t end = std::min(stderrText.find('\n', at), stderrText.size());
        if (stderrText.compare(at, 6, "ERROR:") == 0)
            e.append(stderrText, at, end - at + 1);
        at = end + 1;
    }
    for (char& c : e)
        c = (char) tolower((unsigned char) c);

    if (Has(e, { "not currently live", "channel is offline" }))
        return "This channel is not live right now.";
    if (Has(e, { "subscriber", "subscribed" }))
        return "This video is for subscribers of the channel only.";
    if (Has(e, { "private video", "video is private" }))
        return "This video is private.";
    if (Has(e, { "confirm your age", "age-restricted", "inappropriate for some users" }))
        return "This video is age-restricted, and the player does not sign in to " + service + ".";
    if (Has(e, { "not a bot" }))
        return service + " wants a sign-in from this connection right now. Try again later.";
    if (Has(e, { "members-only", "join this channel" }))
        return "This video is for members of the channel only.";
    if (Has(e, { "in your country", "from your location", "geo restrict", "geo-restrict" }))
        return "This video is not available in your country.";
    if (Has(e, { "live event will begin", "premieres in", "premiere will begin" }))
        return "This video has not started yet.";
    if (Has(e, { "getaddrinfo", "failed to resolve", "name resolution", "unable to connect", "failed to establish",
                 "network is unreachable", "timed out", "connection refused", "connection reset", "connection aborted",
                 "certificate_verify_failed" }))
        return "No connection to " + service + ". Check the internet connection and try again.";
    if (Has(e, { "video unavailable", "video is unavailable", "has been removed", "does not exist", "is not available", "no longer available",
                 "account associated with this video has been terminated", "incomplete youtube id" }) &&
        !Has(e, { "requested format" }))
        return "This video is not available. It may have been removed.";
    return service + " did not hand out this video. The add-on may be out of date: install it again to update it.";
}

Video Resolve(const std::filesystem::path& folder, const std::string& pageLink, const Decodes& gpu, const std::atomic<bool>& cancel)
{
    if (PageLink(pageLink) != pageLink)
        throw std::runtime_error("That is not a link to a video.");
    if (!State(folder).installed)
        throw std::runtime_error("The link add-on is not installed.");
    try
    {
        const std::filesystem::path home = std::filesystem::absolute(folder);
        const TempDir temp(home);
        // Nothing of the user's: no config, no plugins, no code fetched at run time, no cache, one runtime by full path
        const std::vector<std::wstring> args { L"--ignore-config", L"--no-plugin-dirs", L"--no-js-runtimes", L"--js-runtimes",
                                               L"deno:" + (home / L"deno.exe").wstring(), L"--no-remote-components",
                                               L"--no-cache-dir", L"--no-playlist", L"--color", L"never", L"--socket-timeout",
                                               L"15", L"-J", L"--", std::filesystem::path(pageLink).wstring() };
        const RunResult r = Run(home / L"yt-dlp.exe", args, home, temp.path, 45000, 8u << 20, cancel);
        if (r.code != 0)
            throw std::runtime_error(ErrorSentence(r.err, !strcmp(Service(pageLink), "Twitch")));
        double availableAt = 0;
        Video video = ParseVideo(r.out, pageLink, gpu, &availableAt);
        WaitUntil(availableAt, cancel); // yt-dlp's own downloader waits the same way
        return video;
    }
    catch (const std::filesystem::filesystem_error&)
    {
        throw std::runtime_error("The link add-on's folder cannot be written to.");
    }
}
} // namespace youtube
