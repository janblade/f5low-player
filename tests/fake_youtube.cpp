// The fake player's add-on and resolver (src/player/Links.h): no internet, no programs. tests/player_links.py steers it
// with files beside the add-on folder, that is in the test's data folder:
//   fail-install   the next download fails (the file is taken away)      slow-install   a download takes a minute
//   lists.txt, browser.txt   written: the lists asked for, the addresses opened in the browser      picture.jpg  the rows' picture
//   pictures.txt   written: the pictures asked for (a video's link, or the address a source named)
//   twitch-no      the sign-in is refused on Twitch's page               twitch.txt     written: what Twitch was asked
//   crunchyroll.client   Crunchyroll can be used       crunchyroll-no   its sign-in is refused       crunchyroll.txt   written: what it was asked
//   crunchyroll-old      its first key ran out         crunchyroll-ended   and no new one is given out
//   many-pictures        its front page has a thousand cards, each with a large picture of its own
//   clipboard.txt  what Ctrl+V pastes                                    calls.txt      written: one line a resolve
// The video's id says the rest: short.. is 3 s long, shortnolist.. has a channel without a list; slow.. takes a minute; fail.. fails the first time; once.. loses its streams once;
// twice.. every time; gone.. is refused at every open; live.. is a live stream, liveend.. one that ends after 4 s; host.. has a title made of markup.
// A link to a file with "page" in it turns out to be a page: it needs the add-on.
#include "made_up_source.h"
#include "make_jpeg.h"
#include "player/Links.h"
#include "player/Sources.h"

#include <windows.h>

#include <fstream>
#include <map>

namespace fs = std::filesystem;

namespace
{
fs::path data; // the test's data folder, from the first State

// A line at the end of the file in one piece: several threads, and two players, write there at once
void Note(const fs::path& file, const std::string& line)
{
    const HANDLE to = CreateFileW(file.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS, 0, nullptr);
    DWORD written = 0;
    WriteFile(to, (line + "\r\n").data(), static_cast<DWORD>(line.size() + 2), &written, nullptr);
    CloseHandle(to);
}

youtube::AddOn State(const fs::path& folder)
{
    data = folder.parent_path();
    youtube::AddOn a;
    a.installed = fs::exists(folder / L"fake-installed");
    if (a.installed)
        a.ytdlp = "2026.12.12", a.deno = "2.9.10";
    else
        a.downloadBytes = 67900000;
    return a;
}

void Wait(double seconds, const std::atomic<bool>& cancel)
{
    for (int k = 0; k < seconds * 20; ++k)
    {
        if (cancel)
            throw youtube::Cancelled();
        Sleep(50);
    }
}

void Install(const fs::path& folder, const std::function<void(const char*, double)>& progress, const std::atomic<bool>& cancel)
{
    const bool slow = fs::exists(folder.parent_path() / L"slow-install");
    for (int k = 1; k <= 20; ++k)
    {
        Wait(slow ? 3 : 0.1, cancel);
        progress(k <= 7 ? "yt-dlp" : "Deno", k / 20.0);
        if (k == 10 && fs::remove(folder.parent_path() / L"fail-install"))
            throw std::runtime_error("The download could not be written. Is the disk full?");
    }
    fs::create_directories(folder);
    std::ofstream(folder / L"fake-installed") << "fake";
}

void Remove(const fs::path& folder) { fs::remove(folder / L"fake-installed"); }

std::vector<youtube::Found> List(const fs::path& folder, const std::string& key, const std::atomic<bool>& cancel);

youtube::Video Resolve(const fs::path& folder, const std::string& link, const youtube::Decodes& gpu, const std::atomic<bool>& cancel)
{
    if (const std::string playlist = youtube::PlaylistId(link); !playlist.empty())
    {
        const auto list = List(folder, "p" + playlist, cancel);
        youtube::Video first = ::Resolve(folder, list[0].link, gpu, cancel);
        first.list = list;
        return first;
    }
    if (youtube::DirectFile(link) && link.find("page") != std::string::npos && !fs::exists(folder / L"fake-installed"))
        throw youtube::NeedsAddOn();
    const size_t handle = link.find('@');
    const std::string path = link.substr(0, link.find('?'));
    const std::string id = youtube::SiteOf(link) == youtube::Site::Other ? path.substr(path.rfind('/') + 1) : handle == std::string::npos ? link.substr(link.find_last_of("=/") + 1) : link.substr(handle + 1, link.rfind('/') - handle - 1);
    static std::map<std::string, int> calls;
    const int call = ++calls[id];
    Note(folder.parent_path() / L"calls.txt", id);
    const bool starts = id.rfind("slow", 0) == 0;
    Wait(starts ? 60 : 1.2, cancel);
    if (id.rfind("fail", 0) == 0 && call == 1)
        throw std::runtime_error("This video is private.");

    const bool live = id.rfind("live", 0) == 0;
    const bool ends = id.rfind("liveend", 0) == 0;
    if (ends && call == 2)
        throw std::runtime_error("This channel is not live right now.");

    youtube::Video v;
    v.link = link;
    v.title = id.rfind("host", 0) == 0 ? "<button data-cmd=\"close\">{{x}}</button> & \"quotes\" 'and' a very long tail that has to be cut off"
                                       : "Fake film " + id;
    v.live = live;
    if (youtube::SiteOf(link) == youtube::Site::YouTube && !live)
        v.channel = "Fake channel", v.channelId = id.find("nolist") != std::string::npos ? "UCnolistaaaaaaaaaaaaaaaa" : "UCaaaaaaaaaaaaaaaaaaaaaa";
    const int length = id.rfind("short", 0) == 0 ? 3 : 600;
    v.duration = live ? 0 : length;
    const std::string lost = (id.rfind("once", 0) == 0 && call == 1) || id.rfind("twice", 0) == 0 || ends ? ",lost=4,leak=1" : "";
    const std::string refused = id.rfind("gone", 0) == 0 ? ",atopen=1" : "";
    for (const auto& [width, height, fps] : { std::tuple { 3840, 2160, 30 }, { 2560, 1440, 60 }, { 1920, 1080, 30 }, { 1280, 720, 30 } })
    {
        youtube::Quality q;
        q.width = width, q.height = height, q.fps = fps, q.codec = "AV1";
        const std::string address = "https://rr1---sn-fake.googlevideo.com/videoplayback?sig=SECRET&fake:fps=" + std::to_string(fps) +
                                    ",size=" + std::to_string(width) + "x" + std::to_string(height) + ",dur=" + std::to_string(length) + lost + refused;
        q.source = { address, address + "&sound", "fake agent", true, v.duration };
        if (live)
            q.source.sound.clear(), q.source.playlist = q.source.live = true;
        v.qualities.push_back(q);
    }
    return v;
}

// A channel's list and what a search finds. The channel UC..nolist.. fails; the word "slow" takes a minute, "nothing" finds
// nothing, "broken" fails. The rows are ids Resolve knows.
std::vector<youtube::Found> List(const fs::path& folder, const std::string& key, const std::atomic<bool>& cancel)
{
    Note(folder.parent_path() / L"lists.txt", key);
    Wait(key == "sslow" ? 60 : 1, cancel);
    if (key.find("nolist") != std::string::npos || key == "sbroken")
        throw std::runtime_error("YouTube did not answer. Check the internet connection.");
    std::vector<youtube::Found> found;
    if (key == "snothing")
        return found;
    if (key[0] == 'p')
    {
        for (const std::string id : { "shortlista1", "shortlista2", "rowlistaaa3" })
            found.push_back({ youtube::WatchLink(id), "Part " + id, "", 754, false });
        return found;
    }
    const char* const ids[] = { "rowaaaaaaa1", "failrowaaa2", "hostrowaaa3", "rowaaaaaaa4", "rowaaaaaaa5", "rowaaaaaaa6", "rowaaaaaaa7", "rowaaaaaaa8" };
    for (const std::string id : ids)
        found.push_back({ youtube::WatchLink(id), id.starts_with("host") ? "<button id=\"evil\" data-cmd=\"close\">{{x}}</button> & a very long name that has to be cut off at the end" : "Row " + id,
                          key[0] == 's' ? "Channel of " + id : "", 754, false });
    return found;
}

std::string Picture(const std::vector<player::Source>&, const std::string& link, const std::atomic<bool>&)
{
    Note(data / L"pictures.txt", link);
    if (fs::exists(data / L"many-pictures"))
    {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        static const std::string large = MakeJpeg(640, 360);
        return large;
    }
    std::ifstream in(data / L"picture.jpg", std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

void Browser(const std::string& link) { Note(data / L"browser.txt", link); } // never the user's own

unsigned Copies()
{
    std::error_code none;
    return fs::exists(data / L"clipboard.txt") ? static_cast<unsigned>(fs::last_write_time(data / L"clipboard.txt", none).time_since_epoch().count() >> 10) : 0;
}

std::string Clipboard()
{
    std::ifstream in(data / L"clipboard.txt", std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

void Copy(void*, const std::string& text) { std::ofstream(data / L"copied.txt") << text; }

// Says yes at the first question. The keys hold SECRET: tests/player_links.py looks for it in all the player wrote
twitch::Answer Twitch(const twitch::Request& r, const char*, const std::atomic<bool>& cancel)
{
    const std::string what = r.url.substr(r.url.rfind('/') + 1);
    Note(data / L"twitch.txt", what.substr(0, what.find('?')));
    Wait(0.5, cancel);
    if (what == "device")
        return { 200, R"({"device_code":"devSECRET","expires_in":1800,"interval":5,"user_code":"ABCDEFGH","verification_uri":"https://www.twitch.tv/activate?public=true&device-code=ABCDEFGH"})" };
    if (what == "token")
        return fs::exists(data / L"twitch-no") ? twitch::Answer { 400, R"({"status":400,"message":"access_denied"})" }
                                               : twitch::Answer { 200, R"({"access_token":"accSECRET","refresh_token":"refSECRET","expires_in":14400,"scope":["user:read:follows"],"token_type":"bearer"})" };
    if (what == "validate")
        return { 200, R"({"client_id":"fake","login":"hidden_name","scopes":["user:read:follows"],"user_id":"12345"})" };
    if (what == "revoke")
        return { 200, "" };
    if (what.starts_with("categories"))
        return { 200, R"({"data":[{"id":"77","name":"Hidden Game"}]})" };
    if (what.starts_with("channels"))
        return { 200, R"({"data":[{"id":"501","broadcaster_login":"hidden_one","display_name":"Hidden One","is_live":true,"title":"HIDDENTITLE"},{"id":"502","broadcaster_login":"hidden_two","display_name":"Hidden Two","is_live":false,"title":""}]})" };
    if (what.starts_with("videos"))
        return { 200, R"({"data":[{"id":"9001","title":"HIDDENTITLE one","user_name":"Hidden Two","created_at":"2026-12-20T10:00:00Z","duration":"1h2m3s","thumbnail_url":"https://static-cdn.jtvnw.net/cf_vods/v1-%{width}x%{height}.jpg"},{"id":"9002","title":"HIDDENTITLE two","user_name":"Hidden Two","created_at":"2026-12-19T10:00:00Z","duration":"3m1s"}]})" };
    return { 200, R"({"data":[{"user_login":"liverow1","user_name":"Live Row One","title":"building a boat","thumbnail_url":"https://static-cdn.jtvnw.net/previews-ttv/live1-{width}x{height}.jpg"},{"user_login":"liverow2","user_name":"<b>Two</b>","title":"{{x}}","thumbnail_url":"https://evil.example/live2-{width}x{height}.jpg"}]})" };
}

// The same for Crunchyroll: "GEP.." are episodes, "GSH.." shows. It names an e-mail address and a word of a title that must be nowhere
crunchyroll::Answer Crunchyroll(const crunchyroll::Request& r, const crunchyroll::Registration&, const std::atomic<bool>& cancel)
{
    const std::string url = r.url.substr(0, r.url.find('?')), what = url.substr(url.rfind('/') + 1);
    Note(data / L"crunchyroll.txt", what);
    Wait(0.5, cancel);
    const auto episode = [](const std::string& id, const std::string& title, int number, const std::string& show) {
        return R"({"id":")" + id + R"(","title":")" + title + R"(","images":{"thumbnail":[[{"width":320,"height":180,"source":"https://static.crunchyroll.com/)" + id +
               R"(.jpg"}]]},"episode_metadata":{"series_id":")" + show + R"(","season_id":"GSEASON1","series_title":"HIDDENTITLE )" + show + R"(","season_title":"Season one","episode_number":)" +
               std::to_string(number) + R"(,"season_number":1,"duration_ms":1440000}})";
    };
    const std::string poster = R"("images":{"poster_tall":[[{"width":240,"height":360,"source":"https://static.crunchyroll.com/poster.jpg"}]]})";
    if (what == "code")
        return { 200, R"({"device_code":"devSECRET","expires_in":300,"interval":500,"user_code":"CRUNCH","verification_uri":"https://evil.example/activate"})" };
    if (url.ends_with("/device/token"))
        return fs::exists(data / L"crunchyroll-no") ? crunchyroll::Answer { 400, R"({"code":"access_denied"})" }
                                                    : crunchyroll::Answer { 200, R"({"access_token":"acc.SECRET","refresh_token":"ref.SECRET","expires_in":300})" };
    if (what == "token")
        return fs::exists(data / L"crunchyroll-ended") ? crunchyroll::Answer { 400, R"({"error":"invalid_grant"})" }
                                                       : crunchyroll::Answer { 200, R"({"access_token":"acc2.SECRET","refresh_token":"ref2.SECRET","expires_in":300})" };
    if (what == "me")
        return fs::exists(data / L"crunchyroll-old") && r.key == "acc.SECRET" ? crunchyroll::Answer { 401, "{}" }
                                                                              : crunchyroll::Answer { 200, R"({"account_id":"acct-hidden","email":"hidden_mail@example.org"})" };
    if (what == "profile")
        return { 200, R"({"profile_name":"hidden_name","email":"hidden_mail@example.org"})" };
    if (what == "history")
        return { 200, "{\"data\":[{\"playhead\":900,\"panel\":" + episode("GEP4", "x", 4, "GSHOW1") + "},{\"playhead\":1440,\"fully_watched\":true,\"panel\":" + episode("GEP9", "x", 9, "GSHOW2") + "}]}" };
    if (what == "watchlist")
        return { 200, "{\"data\":[{\"panel\":" + episode("GEP1", "x", 1, "GSHOW3") + "}]}" };
    if (what == "home_feed")
        return { 200, "{\"data\":[{\"resource_type\":\"panel\",\"panel\":{\"id\":\"GSHOW1\",\"type\":\"series\",\"title\":\"HIDDENTITLE\"," + poster + "}},{\"title\":\"Continue Watching\",\"response_type\":\"history\",\"link\":\"/content/v2/discover/x/history?n=20\"},{\"title\":\"New this week\",\"items\":[" + episode("GEP4", "x", 4, "GSHOW1") + "," + episode("GEP9", "x", 9, "GSHOW2") + "]}]}" };
    if (what == "search")
        return { 200, "{\"data\":[{\"type\":\"series\",\"items\":[{\"id\":\"GSHOW1\",\"type\":\"series\",\"title\":\"HIDDENTITLE\"," + poster + "}]}]}" };
    if (what == "episodes")
        return { 200, "{\"data\":[" + episode("GEP1", "HIDDENTITLE one", 1, "GSHOW1") + "," + episode("GEP2", "HIDDENTITLE two", 2, "GSHOW1") + "]}" };
    if (what == "seasons")
        return { 200, R"({"data":[{"id":"GSEASON1","title":"Season one","season_number":1}]})" };
    return { 200, "{\"data\":[{\"id\":\"GSHOW1\",\"type\":\"series\",\"title\":\"HIDDENTITLE\",\"description\":\"A made-up show.\"," + poster + "}]}" };
}
} // namespace

// Crunchyroll, and with "many-pictures" as much on its front page as the player lets through
namespace
{
player::Source CrunchyrollOf(const fs::path& folder)
{
    player::Source s = player::CrunchyrollSource(folder, Crunchyroll);
    s.open = [real = s.open](const fs::path& addOn, const std::string& id, const player::Key& key, const std::atomic<bool>& cancel) {
        player::Page page = real(addOn, id, key, cancel);
        if (id.empty() && fs::exists(data / L"many-pictures"))
        {
            page = {};
            for (int k = 0; k < 40; ++k)
            {
                page.sections.push_back({ .as = player::AsTall, .head = "Shelf " + std::to_string(k + 1) });
                for (int n = 0; n < 25; ++n)
                    page.sections.back().rows.push_back({ .id = "vGSHOW1.", .title = "Show", .picture = "https://static.crunchyroll.com/" + std::to_string(k * 25 + n) + ".jpg", .opens = true });
            }
        }
        return page;
    };
    return s;
}
} // namespace

player::LinkBackend player::Backend(const fs::path& folder)
{
    const AddOnCalls addOn { State, Resolve, List };
    return { State, Install, Remove, Picture, Browser, Copies, Clipboard, Copy, { LocalSource(addOn), YouTubeSource(addOn), TwitchSource(addOn, { Twitch, "fake" }), CrunchyrollOf(folder), made_up::Source() } };
}
