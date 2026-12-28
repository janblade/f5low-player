// Links: what the user pasted, what yt-dlp gave back, and which quality to start with. No I/O.
#include "Internal.h"

#include <algorithm>

namespace youtube
{
namespace
{
std::string Lower(std::string s)
{
    for (char& c : s)
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
    return s;
}

bool Printable(const std::string& s) // ASCII without spaces, quotes or what a shell or markup would read
{
    return std::all_of(s.begin(), s.end(), [](char c) { return c > ' ' && c < 127 && !strchr("\"'<>\\`", c); });
}

bool IsId(const std::string& s)
{
    return s.size() == 11 && std::all_of(s.begin(), s.end(), [](char c) { return isalnum((unsigned char) c) || c == '_' || c == '-'; }) &&
           s != "videoseries"; // /embed/videoseries?list=... is a playlist, and is 11 long
}

struct Address
{
    std::string host, path, query; // host in lower case; no fragment
    std::string rest;              // path and query as they were
    bool scheme = false;           // it began with http:// or https://
};

std::optional<Address> Split(const std::string& text)
{
    const size_t from = text.find_first_not_of(" \t\r\n");
    if (from == std::string::npos || text.size() > 16384)
        return {};
    std::string link = text.substr(from, text.find_last_not_of(" \t\r\n") - from + 1);
    if (!Printable(link))
        return {};
    bool typed = false;
    for (const char* scheme : { "https://", "http://" })
        if (Lower(link.substr(0, strlen(scheme))) == scheme)
        {
            typed = true;
            link.erase(0, strlen(scheme));
            break;
        }

    // host [/path] [?query] [#fragment]. A user or a port makes the host unknown.
    const size_t slash = std::min(link.find_first_of("/?#"), link.size());
    Address a { Lower(link.substr(0, slash)), link.substr(slash, link.find('#', slash) - slash), {} };
    a.rest = a.path;
    a.scheme = typed;
    if (const size_t q = a.path.find('?'); q != std::string::npos)
    {
        a.query = a.path.substr(q + 1);
        a.path.resize(q);
    }
    if (a.path.size() > 1 && a.path.back() == '/')
        a.path.pop_back();
    return a;
}

bool Name(const std::string& s, size_t least, size_t most, const char* also = "")
{
    return s.size() >= least && s.size() <= most &&
           std::all_of(s.begin(), s.end(), [&](char c) { return isalnum((unsigned char) c) || c == '_' || strchr(also, c); });
}

bool YouTubeHost(const std::string& host)
{
    return host == "youtube.com" || host == "www.youtube.com" || host == "m.youtube.com" || host == "music.youtube.com" ||
           host == "www.youtube-nocookie.com";
}

std::vector<std::string> Parts(const std::string& path) // "/a/b": a, b
{
    std::vector<std::string> parts;
    for (size_t at = 0; at < path.size();)
    {
        const size_t end = std::min(path.find('/', at + 1), path.size());
        parts.push_back(path.substr(at + 1, end - at - 1));
        at = end;
    }
    return parts;
}

std::string TwitchLink(const Address& a)
{
    const std::vector<std::string> p = Parts(a.path);
    const auto clip = [](const std::string& s) { return Name(s, 4, 120, "-") ? "https://clips.twitch.tv/" + s : ""; };
    const auto recording = [](const std::string& s)
    { return Name(s, 1, 15) && s.find_first_not_of("0123456789") == std::string::npos ? "https://www.twitch.tv/videos/" + s : ""; };
    if (a.host == "clips.twitch.tv")
        return p.size() == 1 ? clip(p[0]) : "";
    if (p.size() == 2 && p[0] == "videos")
        return recording(p[1]);
    if (p.empty() || !Name(p[0], 2, 25))
        return "";
    if (p.size() == 3 && p[1] == "clip")
        return clip(p[2]);
    if (p.size() == 3 && (p[1] == "video" || p[1] == "v"))
        return recording(p[2]);
    const std::string channel = Lower(p[0]);
    for (const char* page : { "directory", "videos", "settings", "downloads", "jobs", "search", "login", "signup", "subscriptions",
                              "inventory", "wallet", "drops", "store", "turbo", "team", "popout", "moderator", "embed", "about" })
        if (channel == page)
            return "";
    return p.size() == 1 ? "https://www.twitch.tv/" + channel : "";
}

std::string PublicName(std::string host) // without its port; "": not a server on the internet
{
    if (const size_t colon = host.find(':'); colon != std::string::npos)
    {
        const std::string port = host.substr(colon + 1);
        host.resize(colon);
        if (port.empty() || port.size() > 5 || port.find_first_not_of("0123456789") != std::string::npos || port[0] == '0' || std::stoi(port) > 65535)
            return "";
    }
    return PublicHost(host) ? host : "";
}

// Any other site's page or file. What YouTube and Twitch have that is no video, and their servers' own addresses, are
// not taken for one.
std::string OtherLink(const Address& a)
{
    const std::string name = PublicName(a.host);
    if (!a.scheme || name.empty())
        return "";
    for (const char* known : { ".youtube.com", ".youtu.be", ".youtube-nocookie.com", ".googlevideo.com", ".twitch.tv", ".ttvnw.net", ".twitchcdn.net" })
        if (("." + name).ends_with(known))
            return "";
    return "https://" + (a.host.ends_with(":443") ? name : a.host) + (a.rest.starts_with("/") ? "" : "/") + a.rest;
}

bool Ends(const std::string& path, std::initializer_list<const char*> with)
{
    return std::any_of(with.begin(), with.end(), [&](const char* s) { return Lower(path).ends_with(s); });
}
} // namespace

std::optional<std::string> VideoId(const std::string& text)
{
    const std::optional<Address> address = Split(text);
    if (!address || text.size() > 2000)
        return {};
    const std::string &host = address->host, &path = address->path, &query = address->query;
    std::string id;
    if (host == "youtu.be")
        id = path.empty() ? "" : path.substr(1);
    else if (YouTubeHost(host))
    {
        if (path == "/watch")
        {
            for (size_t at = 0; at < query.size();)
            {
                const size_t end = std::min(query.find('&', at), query.size());
                if (query.compare(at, 2, "v=") == 0)
                {
                    id = query.substr(at + 2, end - at - 2);
                    break;
                }
                at = end + 1;
            }
        }
        else
            for (const char* form : { "/shorts/", "/embed/", "/live/" })
                if (path.rfind(form, 0) == 0)
                    id = path.substr(strlen(form));
    }
    if (!IsId(id))
        return {};
    return id;
}

std::string WatchLink(const std::string& id) { return "https://www.youtube.com/watch?v=" + id; }

std::string PlaylistId(const std::string& text)
{
    const std::optional<Address> a = Split(text);
    if (!a || text.size() > 2000 || !(a->host == "youtu.be" || (YouTubeHost(a->host) && (a->path == "/watch" || a->path == "/playlist"))))
        return "";
    const std::string query = "&" + a->query;
    const size_t at = query.find("&list=");
    if (at == std::string::npos)
        return "";
    const std::string id = query.substr(at + 6, query.find('&', at + 6) - at - 6);
    // somebody's list, an album, a channel's uploads
    return Name(id, 13, 64, "-") && (id.starts_with("PL") || id.starts_with("OLAK5uy_") || id.starts_with("UU")) ? id : "";
}

std::optional<std::string> PageLink(const std::string& text)
{
    if (const auto id = VideoId(text))
        return WatchLink(*id);
    if (const std::string list = PlaylistId(text); !list.empty() && text.find("/playlist?") != std::string::npos)
        return "https://www.youtube.com/playlist?list=" + list;
    const std::optional<Address> a = Split(text);
    if (!a)
        return {};
    std::string link;
    if (a->host == "twitch.tv" || a->host == "www.twitch.tv" || a->host == "m.twitch.tv" || a->host == "clips.twitch.tv")
        link = TwitchLink(*a);
    else if (YouTubeHost(a->host)) // whatever the channel sends at the time
    {
        const std::vector<std::string> p = Parts(a->path);
        if (p.size() == 2 && p[1] == "live" && p[0].starts_with("@") && Name(p[0].substr(1), 3, 30, ".-"))
            link = "https://www.youtube.com/" + p[0] + "/live";
        else if (p.size() == 3 && p[2] == "live" && p[0] == "channel" && p[1].starts_with("UC") && Name(p[1], 24, 24, "-"))
            link = "https://www.youtube.com/channel/" + p[1] + "/live";
    }
    else
        link = OtherLink(*a);
    if (link.empty())
        return {};
    return link;
}

Site SiteOf(const std::string& pageLink)
{
    for (const char* twitch : { "https://www.twitch.tv/", "https://clips.twitch.tv/" })
        if (pageLink.starts_with(twitch))
            return Site::Twitch;
    return pageLink.starts_with("https://www.youtube.com/") ? Site::YouTube : Site::Other;
}

std::string Service(const std::string& pageLink)
{
    const Site site = SiteOf(pageLink);
    if (site != Site::Other)
        return site == Site::Twitch ? "Twitch" : "YouTube";
    const std::optional<Address> a = Split(pageLink);
    if (!a)
        return "the site";
    const std::string name = a->host.substr(0, a->host.find(':'));
    return name.starts_with("www.") ? name.substr(4) : name;
}

bool DirectFile(const std::string& pageLink)
{
    const std::optional<Address> a = Split(pageLink);
    if (!a || SiteOf(pageLink) != Site::Other)
        return false;
    // "/wiki/File:Film.webm" is a page about one
    return Ends(a->path, { ".mp4", ".m4v", ".mov", ".mkv", ".webm" }) && a->path.find(':', a->path.rfind('/')) == std::string::npos;
}

bool Secret(const std::string& pageLink)
{
    static constexpr const char* kKeys[] = { "sign", "sig=", "token", "expires", "auth", "secret", "key=" };
    const std::optional<Address> a = Split(pageLink);
    if (!a || SiteOf(pageLink) != Site::Other || a->query.empty())
        return false;
    const std::string query = Lower(a->query);
    return DirectFile(pageLink) || Ends(a->path, { ".m3u8" }) ||
           std::any_of(std::begin(kKeys), std::end(kKeys), [&](const char* k) { return query.find(k) != std::string::npos; });
}

bool SplitHttps(const std::string& url, std::string& host, std::string& rest)
{
    // no spaces, controls, quotes or backslashes anywhere: the address goes on into HTTP request lines
    if (url.size() > 16384 || url.rfind("https://", 0) != 0 || !Printable(url))
        return false;
    const size_t slash = url.find('/', 8);
    if (slash == std::string::npos)
        return false;
    host = Lower(url.substr(8, slash - 8));
    rest = url.substr(slash);
    if (host.size() > 4 && host.compare(host.size() - 4, 4, ":443") == 0)
        host.resize(host.size() - 4);
    // '@', ':', '?', '#' and the like are all refused here
    return !host.empty() && host.front() != '.' && host.find("..") == std::string::npos &&
           std::all_of(host.begin(), host.end(), [](char c) { return isalnum((unsigned char) c) || c == '.' || c == '-' || c == '_'; });
}

bool StreamUrl(const std::string& url, Site site)
{
    if (site == Site::Other)
    {
        const std::optional<Address> a = Split(url);
        return url.starts_with("https://") && url.size() <= 16384 && a && !PublicName(a->host).empty();
    }
    std::string host, rest;
    if (!SplitHttps(url, host, rest))
        return false;
    const auto of = [&](const std::string& domain) { return host.size() > domain.size() && host.ends_with(domain); };
    return site == Site::Twitch ? of(".ttvnw.net") || of(".twitchcdn.net") || of(".twitch.tv") || of(".cloudfront.net") : of(".googlevideo.com");
}

int Choose(const std::vector<Quality>& qualities, int screenHeight)
{
    int fits = -1, any = -1;
    for (int i = 0; i < (int) qualities.size(); ++i)
    {
        const Quality& q = qualities[i];
        if (q.fps > 60.5)
            continue;
        if (any < 0 || q.height > qualities[any].height)
            any = i;
        if (q.height <= screenHeight && (fits < 0 || q.height > qualities[fits].height))
            fits = i;
    }
    return fits >= 0 ? fits : any;
}
} // namespace youtube
