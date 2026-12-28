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

constexpr const char* kLocked = "This video is copy-protected, so the player cannot play it.";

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

std::string Header(const JsonObject& format, const wchar_t* name, size_t most)
{
    const IJsonValue headers = Get(format, L"http_headers", JsonValueType::Object);
    const std::string value = headers ? Ascii(Text(headers.GetObject(), name)) : "";
    return value.size() > most ? "" : value;
}

// yt-dlp's one line, "a=1; Domain=.x.org; Path=/; Secure; b=2; ...", as one line a cookie: what FFmpeg takes
std::string Cookies(const std::string& all)
{
    std::string out;
    if (all.size() > 16384)
        return out;
    for (size_t at = 0; at < all.size();)
    {
        const size_t end = std::min(all.find("; ", at), all.size());
        const std::string part = all.substr(at, end - at);
        std::string key = part.substr(0, part.find('='));
        for (char& c : key)
            c = (char) tolower((unsigned char) c);
        if (key == "domain" || key == "path" || key == "secure")
            out += out.empty() ? "" : "; " + part;
        else if (key != "expires" && key != "version" && key != "httponly" && key != "samesite" && part.find('=') != std::string::npos)
            out += (out.empty() ? "" : "\n") + part;
        at = end + 2;
    }
    return out;
}

// Any other site. How complete an answer is differs: a file may come without its size or its codecs. yt-dlp lists the
// better ones later, so of two alike the later one is taken.
Video ReadOther(const JsonObject& top, const std::string& link, const Decodes& gpu, double& availableAt)
{
    JsonObject root = top;
    if (const IJsonValue entries = Get(top, L"entries", JsonValueType::Array)) // a page with several: the first
        for (const IJsonValue& entry : entries.GetArray())
            if (entry.ValueType() == JsonValueType::Object && Get(entry.GetObject(), L"formats", JsonValueType::Array))
            {
                root = entry.GetObject();
                break;
            }
    const std::wstring state = Text(root, L"live_status");
    if (state == L"is_upcoming")
        throw std::runtime_error("This video has not started yet.");
    const IJsonValue isLive = Get(root, L"is_live", JsonValueType::Boolean);
    Video video;
    video.link = link;
    video.live = state == L"is_live" || (isLive && isLive.GetBoolean());
    video.title = Title(Text(root, L"title"));
    if (const size_t n = video.title.size(); video.live && n > 17 && video.title[n - 17] == ' ' && video.title[n - 3] == ':' && video.title[n - 6] == ' ')
        video.title.resize(n - 17); // the time of asking, as in Read
    video.duration = video.live ? 0 : Number(root, L"duration");
    if (video.duration < 0 || video.duration > 1e7)
        video.duration = 0;

    struct Sound
    {
        std::string url;
        double language = -1e9;
        int kind = -1;
        std::string cookies;
    } sounds[2]; // for files and for playlists: the two are not mixed
    struct Picture
    {
        Quality q;
        bool silent = false;
    };
    std::vector<Picture> pictures;
    bool locked = false;
    const IJsonValue list = Get(root, L"formats", JsonValueType::Array);
    for (const IJsonValue& entry : list ? list.GetArray() : JsonArray())
    {
        if (entry.ValueType() != JsonValueType::Object)
            continue;
        const JsonObject f = entry.GetObject();
        const std::string url = Ascii(Text(f, L"url"));
        const std::wstring protocol = Text(f, L"protocol"), vcodec = Text(f, L"vcodec"), acodec = Text(f, L"acodec"), range = Text(f, L"dynamic_range");
        const bool playlist = protocol == L"m3u8_native" || protocol == L"m3u8";
        if (const IJsonValue drm = Get(f, L"has_drm", JsonValueType::Boolean); drm && drm.GetBoolean())
        {
            locked = true;
            continue;
        }
        if (!(playlist || (protocol == L"https" && !video.live)) || !StreamUrl(url, Site::Other))
            continue;
        const std::wstring ext = Text(f, L"ext"); // the kinds of file Demuxer takes from a link
        if (!playlist && !ext.empty() && ext != L"mp4" && ext != L"m4v" && ext != L"m4a" && ext != L"mov" && ext != L"mkv" && ext != L"webm" && ext != L"mp3" && ext != L"aac")
            continue;
        availableAt = std::max(availableAt, Number(f, L"available_at"));
        if (vcodec == L"none")
        {
            const double language = Number(f, L"language_preference", -1);
            const int kind = acodec == L"opus" ? 2 : acodec.starts_with(L"mp4a") ? 1 : 0;
            if (Sound& s = sounds[playlist]; acodec != L"none" && (language > s.language || (language == s.language && kind >= s.kind)))
                s = { url, language, kind, Cookies(Ascii(Text(f, L"cookies"))) };
            continue;
        }
        const auto is = [&](std::initializer_list<const wchar_t*> names)
        { return std::any_of(names.begin(), names.end(), [&](const wchar_t* n) { return vcodec.starts_with(n); }); };
        const double width = Number(f, L"width"), height = Number(f, L"height"), fps = Number(f, L"fps");
        if (is({ L"bytevc2", L"bvc2", L"vvc", L"h266", L"dvh" }) || !(range.empty() || range == L"SDR") || width < 0 || width > 16384 ||
            height < 0 || height > 16384 || fps < 0 || fps > 60.5)
            continue;
        Picture p;
        p.silent = acodec == L"none";
        p.q.codec = is({ L"av01" }) ? "AV1" : is({ L"vp9", L"vp09" }) ? "VP9" : is({ L"avc", L"h264" }) ? "H.264" : is({ L"hev", L"hvc", L"h265", L"bytevc1" }) ? "HEVC" : "";
        p.q.width = (int) width;
        p.q.height = (int) height;
        p.q.fps = fps;
        MediaSource& s = p.q.source;
        s.video = url;
        s.userAgent = Header(f, L"User-Agent", 300);
        s.referer = Header(f, L"Referer", 2000);
        s.cookies = Cookies(Ascii(Text(f, L"cookies")));
        s.network = s.anySite = true;
        s.playlist = playlist;
        s.live = video.live;
        s.fps = video.live ? fps : 0;
        s.duration = video.duration;
        pictures.push_back(std::move(p));
    }

    // a picture without its sound is no choice where there are others; two live playlists would not start at the same moment
    for (Picture& p : pictures)
        if (p.silent && !video.live && !sounds[p.q.source.playlist].url.empty())
        {
            const Sound& s = sounds[p.q.source.playlist];
            p.q.source.sound = s.url;
            if (s.cookies != p.q.source.cookies) // each says which servers it is for
                p.q.source.cookies += (p.q.source.cookies.empty() || s.cookies.empty() ? "" : "\n") + s.cookies;
            p.silent = false;
        }
    if (video.live && !pictures.empty() && std::all_of(pictures.begin(), pictures.end(), [](const Picture& p) { return p.silent; }) && !sounds[1].url.empty())
        throw std::runtime_error("This live stream sends its sound apart from its picture, which the player cannot play yet.");
    const auto any = [&](auto&& what) { return std::any_of(pictures.begin(), pictures.end(), what); };
    if (any([](const Picture& p) { return !p.silent; }))
        std::erase_if(pictures, [](const Picture& p) { return p.silent; });
    if (any([](const Picture& p) { return p.q.height > 0; }))
        std::erase_if(pictures, [](const Picture& p) { return p.q.height == 0; });
    if (pictures.empty())
        throw std::runtime_error(locked ? kLocked : "This video has no streams the player can play.");

    std::map<int, Quality> heights;
    for (Picture& p : pictures)
    {
        const auto [at, added] = heights.try_emplace(p.q.height, p.q);
        Quality& had = at->second;
        const int rank = CodecRank(p.q.codec, gpu), hadRank = CodecRank(had.codec, gpu);
        const long faster = std::lround(p.q.fps) - std::lround(had.fps);
        if (added || (p.q.fps > 0 && had.fps > 0 && faster ? faster > 0 : rank != hadRank ? rank < hadRank : p.q.source.playlist <= had.source.playlist))
            had = std::move(p.q);
    }
    for (auto it = heights.rbegin(); it != heights.rend(); ++it)
        video.qualities.push_back(std::move(it->second));
    return video;
}

Video Read(const JsonObject& root, const std::string& link, const Decodes& gpu, double& availableAt)
{
    if (SiteOf(link) == Site::Other)
        return ReadOther(root, link, gpu, availableAt);
    const bool twitch = SiteOf(link) == Site::Twitch;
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
        throw std::runtime_error(Service(link) + (" sent no streams for this video."));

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
        if (!(playlist ? whole : protocol == L"https" && !video.live) || !StreamUrl(url, SiteOf(link)) || (drm && drm.GetBoolean()))
            continue;
        availableAt = std::max(availableAt, Number(f, L"available_at"));
        const std::string agent = Header(f, L"User-Agent", 300);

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
    const std::string bad = Service(pageLink) + ("'s answer could not be read. The add-on may be out of date: install it again to update it.");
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

std::string ErrorSentence(const std::string& stderrText, const std::string& service)
{
    const bool other = service != "YouTube" && service != "Twitch";
    // Only the ERROR lines: a warning about something else must not choose the sentence
    std::string e;
    for (size_t at = 0; at < stderrText.size();)
    {
        const size_t end = std::min(stderrText.find('\n', at), stderrText.size());
        if (stderrText.compare(at, 6, "ERROR:") == 0)
            e.append(stderrText, at, end - at + 1);
        at = end + 1;
    }
    // nor may the link's own words, in it or as "[site] name-of-the-page: "
    for (size_t at; (at = e.find("://")) != std::string::npos;)
    {
        const size_t from = e.find_last_of(" \n'\"(", at), to = std::min(e.find_first_of(" \n'\")", at), e.size());
        e.erase(from + 1, to - from - 1);
    }
    for (size_t at = 0; (at = e.find("ERROR: [", at)) != std::string::npos; ++at)
        if (const size_t name = e.find("] ", at); name != std::string::npos)
            if (const size_t end = e.find_first_of(" \n", name + 2); end != std::string::npos && e[end - 1] == ':')
                e.erase(name + 2, end - name - 2);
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
    if (other)
    {
        if (Has(e, { "drm" }))
            return kLocked;
        if (Has(e, { "logged-in", "logged in", "log in", "login", "sign in", "authentication", "use --cookies" }))
            return service + " shows this video only after signing in, and the player does not sign in.";
        if (Has(e, { "unsupported url", "no video", "there is no video" }))
            return "The player found no video at this link.";
        if (Has(e, { "http error 404", "http error 410" }))
            return "This page is not there any more.";
        if (Has(e, { "http error 403", "http error 429", "blocked", "cloudflare", "impersonat" }))
            return service + " turned the player away. Not every site lets players other than its own in.";
    }
    if (Has(e, { "video unavailable", "video is unavailable", "has been removed", "does not exist", "is not available", "no longer available",
                 "account associated with this video has been terminated", "incomplete youtube id" }) &&
        !Has(e, { "requested format" }))
        return "This video is not available. It may have been removed.";
    return service + " did not hand out this video. The add-on may be out of date: install it again to update it.";
}

bool VideoFile(const std::string& start)
{
    if (start.starts_with("\x1a\x45\xdf\xa3")) // Matroska, WebM
        return true;
    const std::string box = start.size() >= 8 ? start.substr(4, 4) : ""; // MP4, QuickTime
    return box == "ftyp" || box == "moov" || box == "mdat" || box == "wide" || box == "free" || box == "skip";
}

// Is there really a video file behind the link, or a page about one? From the first bytes of the answer.
bool IsFile(std::string url, const std::atomic<bool>& cancel)
{
    struct Seen
    {
        bool file;
    };
    try
    {
        for (int hops = 0; hops < 6 && StreamUrl(url, Site::Other); ++hops)
            url = HttpHop(url, [](const char* data, size_t size)
                          {
                              throw Seen { VideoFile(std::string(data, std::min<size_t>(size, 12))) };
                          }, cancel);
    }
    catch (const Seen& seen)
    {
        return seen.file;
    }
    return false;
}

// "https://a.org/x/My%20film.mp4?k=1": My film.mp4
std::string FileTitle(std::string link)
{
    link.resize(std::min(link.find('?'), link.size()));
    link.erase(0, link.rfind('/') + 1);
    std::string name;
    for (size_t i = 0; i < link.size(); ++i)
        if (link[i] == '%' && i + 2 < link.size() && isxdigit((unsigned char) link[i + 1]) && isxdigit((unsigned char) link[i + 2]))
            name += (char) std::stoi(link.substr(i + 1, 2), nullptr, 16), i += 2;
        else
            name += link[i];
    std::wstring wide(name.size(), 0);
    wide.resize(MultiByteToWideChar(CP_UTF8, 0, name.data(), (int) name.size(), wide.data(), (int) wide.size()));
    return Title(wide);
}

Video Resolve(const std::filesystem::path& folder, const std::string& pageLink, const Decodes& gpu, const std::atomic<bool>& cancel)
{
    if (PageLink(pageLink) != pageLink)
        throw std::runtime_error("That is not a link to a video.");
    bool file = false;
    try
    {
        file = DirectFile(pageLink) && IsFile(pageLink, cancel);
    }
    catch (const Cancelled&)
    {
        throw;
    }
    catch (const std::exception&) // yt-dlp may get further, or can say why not; without it there is no reason to offer it
    {
        if (!State(folder).installed)
            throw std::runtime_error(Service(pageLink) + " did not hand out this file. Check the link and the internet connection.");
    }
    if (file)
    {
        Video video;
        video.link = pageLink;
        video.title = FileTitle(pageLink);
        Quality q;
        q.source.video = pageLink;
        q.source.userAgent = "F5LowPlayer";
        q.source.network = q.source.anySite = true;
        video.qualities.push_back(std::move(q));
        return video;
    }
    if (!State(folder).installed)
        throw NeedsAddOn();
    try
    {
        const std::filesystem::path home = std::filesystem::absolute(folder);
        const TempDir temp(home);
        // Nothing of the user's: no config, no plugins, no code fetched at run time, no cache, one runtime by full path
        std::vector<std::wstring> args { L"--ignore-config", L"--no-plugin-dirs", L"--no-js-runtimes", L"--js-runtimes",
                                               L"deno:" + (home / L"deno.exe").wstring(), L"--no-remote-components",
                                               L"--no-cache-dir", L"--no-playlist", L"--color", L"never", L"--socket-timeout",
                                               L"15", L"-J" };
        if (SiteOf(pageLink) == Site::Other) // of a page with many videos the first
            args.insert(args.end(), { L"--playlist-items", L"1" });
        args.insert(args.end(), { L"--", std::filesystem::path(pageLink).wstring() });
        const RunResult r = Run(home / L"yt-dlp.exe", args, home, temp.path, 45000, 8u << 20, cancel);
        if (r.code != 0)
            throw std::runtime_error(ErrorSentence(r.err, Service(pageLink)));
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
