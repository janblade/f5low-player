// The sign-in at Crunchyroll and what is browsed there (src/crunchyroll, src/player/Sources.cpp, src/player/Account.cpp) against a stand-in.
// No internet. The registration is made up, and so is everything that looks like a key.
#include "check.h"
#include "player/Account.h"
#include "player/Sources.h"

#include <windows.h>

#include <algorithm>
#include <fstream>
#include <functional>
#include <mutex>

using namespace crunchyroll;
namespace fs = std::filesystem;

namespace
{
const std::atomic<bool> go { false };
std::mutex m;
std::vector<Request> asked;
enum { Device, First, Later, Me, Profile, Past, List, Front, Found, Series, Season, Seasons, All, Fresh, Kinds, Objects, Calls };
const char* const Names[] = { "/device/code", "/device/token", "/v1/token", "/me", "/me/profile", "/history", "/watchlist", "/home_feed", "/search?", "/series/", "/seasons/", "/seasons", "/browse", "/browse", "/categories", "/objects/" };
std::string replies[Calls]; // "<status> <body>", "" = no connection
std::function<void(const Request&)> onAsk, onAskFree; // under the lock, and before it: may block

// An episode as the history, the watchlist and the search have it
std::string Panel(const std::string& id, const std::string& show, const std::string& season, const std::string& title, int number)
{
    return R"({"id":")" + id + R"(","type":"episode","title":")" + title + R"(","images":{"thumbnail":[[{"width":320,"height":180,"source":"https://static.crunchyroll.com/)" + id +
           R"(-320.jpg"},{"width":1920,"height":1080,"source":"https://static.crunchyroll.com/)" + id + R"(-1920.jpg"}]]},"episode_metadata":{"series_id":")" + show +
           R"(","season_id":")" + season + R"(","series_title":"Lantern Courier","season_title":"Season one","episode_number":)" + std::to_string(number) + R"(,"season_number":1,"duration_ms":1440000}})";
}

// A show as the front page and the list of all shows have it, with a picture as the service's servers name them
std::string Presents(const std::string& id, const std::string& title)
{
    const auto picture = [&](const char* size, const char* kind) { return "https://www.crunchyroll.com/imgsrv/display/thumbnail/" + std::string(size) + "/catalog/crunchyroll/" + id + kind + ".png"; };
    return R"({"id":")" + id + R"(","type":"series","title":")" + title + R"(","description":"One line.\nAnd another.","images":{"poster_tall":[[{"width":240,"height":360,"source":")" + picture("240x360", "tall") +
           R"("}]],"poster_wide":[[{"width":320,"height":180,"source":")" + picture("320x180", "wide") +
           R"("}]]},"series_metadata":{"maturity_ratings":["TV-14"],"is_subbed":true,"is_dubbed":true,"tenant_categories":["Action","Drama","Fantasy","Shonen"]}})";
}
std::string Jpeg(const std::string& name, const char* size) { return "https://imgsrv.crunchyroll.com/cdn-cgi/image/format=jpeg,fit=cover,quality=80," + std::string(size) + "/catalog/crunchyroll/" + name + ".png"; }

const std::string Good[Calls] = {
    R"(200 {"device_code":"devSECRET.1-2","user_code":"ABCD12","expires_in":300,"interval":500,"verification_uri":"https://evil.example/activate"})",
    R"(200 {"access_token":"acc1.SECRET-x_y","refresh_token":"ref1.SECRET","expires_in":300,"token_type":"Bearer","account_id":"acct-1"})",
    R"(200 {"access_token":"acc2.SECRET","refresh_token":"ref2.SECRET","expires_in":300})",
    R"(200 {"account_id":"acct-1","external_id":"x-9","email":"hidden@example.org","phone":"123","email_verified":true})",
    R"(200 {"profile_name":"Some One","email":"hidden@example.org","username":"hidden"})",
    "200 {\"data\":[{\"playhead\":900,\"fully_watched\":false,\"panel\":" + Panel("GEP4", "GSHOW", "GSEASON", "The clock tower route", 4) + "},{\"playhead\":1440,\"fully_watched\":true,\"panel\":" +
        Panel("GEP3", "GSHOW", "GSEASON", "x", 3) + "}],\"meta\":{},\"total\":2}",
    "200 {\"data\":[{\"panel\":" + Panel("GEP9", "GOTHER", "GSEASON2", "nine", 9) + "}],\"total\":1}",
    // As the service's own front page: most of its shelves only say where their content is
    R"(200 {"data":[{"title":"[internal] LiSA","resource_type":"hero_carousel","items":[{"title":"x","link":"https://www.crunchyroll.com/series/GCAROUSEL"}]},
        {"id":"GHERO","resource_type":"panel","display_type":"hero","panel":)" + Presents("GHERO", "Iron Orchard") + R"(},
        {"title":"Continue Watching","resource_type":"dynamic_collection","response_type":"history","link":"/content/v2/discover/acct-1/history?locale=en-US&n=20"},
        {"id":"GLONE","resource_type":"panel","display_type":"shelf","panel":)" + Presents("GLONE", "Low Tide") + R"(},
        {"title":"Your Watchlist","resource_type":"dynamic_collection","response_type":"watchlist","link":"/content/v2/discover/acct-1/watchlist?locale=en-US&n=20"},
        {"title":"New Episodes","resource_type":"dynamic_collection","response_type":"recent_episodes","link":"/content/v2/discover/browse?locale=en-US&n=100&sort_by=newly_added&type=episode"},
        {"title":"News","resource_type":"dynamic_collection","response_type":"news_feed","link":"/content/v2/discover/news_feed?locale=en-US"},
        {"title":"Most Popular","resource_type":"dynamic_collection","response_type":"browse","link":"/content/v2/discover/browse?locale=en-US&n=20&sort_by=popularity"},
        {"resource_type":"game","display_type":"shelf","game":{"title":"x"}},
        {"title":"Elsewhere","resource_type":"dynamic_collection","response_type":"browse","link":"https://evil.example/content/v2/x"},
        {"title":"Up","resource_type":"dynamic_collection","response_type":"browse","link":"/content/v2/../../auth/v1/token"},
        {"title":"Up in other letters","resource_type":"dynamic_collection","response_type":"browse","link":"/content/v2/%2e%2e/%2E%2E/auth/v1/me?n=1"},
        {"title":"Other","resource_type":"dynamic_collection","response_type":"browse","link":"/content/v2/x\r\nHost: evil"},
        {"id":"picks","title":"Picks","items":[{"id":9,"title":"An artist","images":{},"link":"https://www.crunchyroll.com/artist/MA899F289/mwm"},
        {"id":8,"title":"A video","images":{},"link":"https://www.crunchyroll.com/watch/musicvideo/MV58C48356/yes?utm_medium=x"},{"id":3,"title":"x","link":"https://evil.example/watch/GEVIL"}]},
        {"title":"The bottom","resource_type":"curated_collection","response_type":"series","ids":["GOTHER","../x","GSHOW",7]},
        {"id":"nameless","title":"","items":[{"id":7,"title":"x","images":{},"link":"https://www.crunchyroll.com/artist/MA58CBDFEB/arf"}]}],"meta":{},"total":16})",
    "200 {\"data\":[{\"type\":\"series\",\"items\":[{\"id\":\"GSHOW\",\"type\":\"series\",\"title\":\"Lantern Courier\"}]},{\"type\":\"episode\",\"items\":[" + Panel("GEP4", "GSHOW", "GSEASON", "x", 4) + "," +
        Panel("GEP9", "GOTHER", "GSEASON2", "nine", 9) + "]}],\"total\":3}",
    R"(200 {"data":[{"id":"GSHOW","title":"Lantern Courier","description":"A courier.\nAnd a lantern.","images":{"poster_tall":[[{"width":60,"height":90,"source":"https://static.crunchyroll.com/s.jpg"},{"width":240,"height":360,"source":"https://static.crunchyroll.com/m.jpg"},{"width":480,"height":720,"source":"https://static.crunchyroll.com/l.jpg"}]]}}],"total":1})",
    "200 {\"data\":[" + Panel("GEP1", "GSHOW", "GSEASON", "One", 1) + "," + Panel("GEP2", "GSHOW", "GSEASON", "Two", 2) + "],\"total\":2}",
    // The show's seasons, out of order on purpose: the player sorts them by their number
    R"(200 {"data":[{"id":"GSEASON2","title":"Season two","series_id":"GSHOW","season_number":2,"season_sequence_number":2,"is_complete":false},
        {"id":"GSEASON","title":"Season one","series_id":"GSHOW","season_number":1,"season_sequence_number":1,"is_complete":false}],"total":2})",
    "200 {\"total\":250,\"data\":[" + Presents("GFEED", "A show") + "," + Presents("GSHOW", "Lantern Courier") + "]}",
    "200 {\"total\":2,\"data\":[" + Panel("GEP12", "GSHOW", "GSEASON", "twelve", 12) + "," + Panel("GEP11", "GSHOW", "GSEASON", "eleven", 11) + "," + Panel("GEP9", "GOTHER", "GSEASON2", "nine", 9) + "]}",
    R"(200 {"data":[{"id":"action","localization":{"title":"Action"}},{"id":"slice of life","localization":{"title":"Slice of life"}},{"id":"a&b","localization":{"title":"Odd"}},{"id":"nameless"}]})",
    "200 {\"data\":[" + Presents("GOTHER", "Tidewater Kitchen") + "," + Presents("GSHOW", "Lantern Courier") + "]}"
};

int Which(const std::string& url)
{
    const std::string path = url.substr(0, url.find("?")) + (url.find("/search?") != std::string::npos ? "?" : "");
    for (const int k : { Device, First, Later, Profile, Me, Past, List, Front, Found })
        if (path.ends_with(Names[k]))
            return k;
    if (path.find("/cms/series/") != std::string::npos)
        return path.ends_with("/seasons") ? Seasons : Series;
    if (path.ends_with("/discover/browse"))
        return url.find("type=episode") != std::string::npos ? Fresh : All;
    if (path.ends_with("/discover/categories"))
        return Kinds;
    if (path.find("/cms/objects/") != std::string::npos)
        return Objects;
    return path.find("/cms/seasons/") != std::string::npos ? Season : -1;
}

Answer Fake(const Request& r, const Registration& registration, const std::atomic<bool>& cancel)
{
    if (cancel)
        throw youtube::Cancelled();
    if (onAskFree)
        onAskFree(r);
    std::lock_guard lock(m);
    asked.push_back(r);
    CHECK(registration.id == "made-up-id" && registration.secret == "made-up-secret" && r.url.starts_with("https://beta-api.crunchyroll.com/"));
    const int k = Which(r.url);
    CHECK(k >= 0);
    if (k < 0 || replies[k].empty())
        throw std::runtime_error("Crunchyroll did not answer. Check the internet connection.");
    const Answer a { std::stoi(replies[k]), replies[k].substr(4) };
    if (onAsk) // what it says next time
        onAsk(r);
    return a;
}
const Service service { Fake, { "made-up-id", "made-up-secret" } };
fs::path folder;
const Key Kept { "acc3", "ref3", "Some One", "acct-1", "pc-1" };

void Reset()
{
    std::lock_guard lock(m);
    asked.clear();
    onAsk = nullptr;
    for (int k = 0; k < Calls; ++k)
        replies[k] = Good[k];
}
void Say(int which, const std::string& reply)
{
    std::lock_guard lock(m);
    replies[which] = reply;
}
int Count(int which = -1)
{
    std::lock_guard lock(m);
    return static_cast<int>(std::count_if(asked.begin(), asked.end(), [&](const Request& r) { return which < 0 || Which(r.url) == which; }));
}

template <typename Work> std::string Why(Work work)
{
    try
    {
        work();
    }
    catch (const std::exception& e)
    {
        return *e.what() ? e.what() : "?";
    }
    return {};
}
std::string Raw(const fs::path& file)
{
    std::ifstream f(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}
void Put(const fs::path& file, const std::string& data) { std::ofstream(file, std::ios::binary) << data; }

void Registering()
{
    const fs::path file = folder / L"registration";
    CHECK(!ReadRegistration(file).Known());
    for (const char* good : { "made-up-id\nmade-up-secret", "made-up-id\r\nmade-up-secret\r\n", "\xEF\xBB\xBFmade-up-id\nmade-up-secret\n\n" })
    {
        Put(file, good);
        const Registration r = ReadRegistration(file);
        CHECK(r.Known() && r.id == "made-up-id" && r.secret == "made-up-secret");
    }
    for (const std::string& bad : { std::string(), std::string("made-up-id"), std::string("made-up-id\n"), std::string("\nmade-up-secret"), std::string("made up\nx"), std::string("a\nb\nc"),
                                    std::string("a\nb\r\nHost: x"), std::string("a\0b\nc", 5), std::string("a:b\nc"), std::string(300, 'a') + "\nb", "a\n" + std::string(2000, 'b') })
    {
        Put(file, bad);
        CHECK(!ReadRegistration(file).Known());
    }
    fs::remove(file);
}

void Begin()
{
    Reset();
    const Code c = service.Begin(go), other = service.Begin(go);
    CHECK(c.user == "ABCD12" && c.device == "devSECRET.1-2" && c.seconds == 300 && c.interval == 5);
    CHECK(c.page == "https://www.crunchyroll.com/activate?code=ABCD12"); // whatever the answer names
    CHECK(c.pc.size() == 36 && c.pc != other.pc);
    CHECK(asked[0].json && asked[0].key.empty() && asked[0].body.find(c.pc) != std::string::npos && asked[0].body.find("made-up-secret") == std::string::npos);
    for (const char* bad : { "200 ", "200 []", "200 {}", "400 {}", "401 {}", "403 {}", "503 x", "429 x", R"(200 {"device_code":"d","expires_in":300,"user_code":"<b>"})", R"(200 {"device_code":"d","expires_in":300,"user_code":"A&x=1"})",
                             R"(200 {"device_code":"d","expires_in":300,"user_code":"A\"B"})", R"(200 {"device_code":"a b","expires_in":300,"user_code":"AB"})", R"(200 {"device_code":"d","expires_in":3,"user_code":"AB"})" })
    {
        Say(Device, bad);
        CHECK(Why([] { service.Begin(go); }).starts_with("Crunchyroll "));
    }
}

void Asking()
{
    Reset();
    const Code c = service.Begin(go);
    Key key;
    for (const char* waits : { R"(400 {"error":"authorization_pending"})", R"(400 {"code":"accounts.device_auth.authorization_pending"})", R"(401 {"code":"authorization_pending","error":"x"})", "500 oops", "429 x" })
    {
        Say(First, waits);
        CHECK(service.Ask(c, key, go) == Said::Waiting && key.access.empty());
    }
    Say(First, R"(400 {"error":"slow_down"})");
    CHECK(service.Ask(c, key, go) == Said::Slower);
    for (const char* no : { R"(400 {"error":"expired_token"})", R"(400 {"code":"x.access_denied"})", R"(400 {"error":"not_authorization_pending"})" })
    {
        Say(First, no);
        CHECK(service.Ask(c, key, go) == Said::No);
    }
    for (const char* odd : { R"(200 {"access_token":"a\r\nHost: x","refresh_token":"r"})", R"(200 {"access_token":"a"})", "200 x", "400 x" })
    {
        Say(First, odd);
        CHECK(!Why([&] { service.Ask(c, key, go); }).empty() && key.access.empty());
    }
    Say(First, R"(200 {"access_token":")" + std::string(5000, 'a') + R"(","refresh_token":"r"})");
    CHECK(!Why([&] { service.Ask(c, key, go); }).empty() && key.access.empty());
    Say(First, Good[First]);
    CHECK(service.Ask(c, key, go) == Said::Yes && key.access == "acc1.SECRET-x_y" && key.refresh == "ref1.SECRET" && key.pc == c.pc);
}

void Checking()
{
    Reset();
    Key key { "acc1", "ref+1", "", "", "pc-1" };
    CHECK(service.Validate(key, go) && key.login == "Some One" && key.id == "acct-1" && asked.size() == 2 && asked[0].key == "acc1" && asked[0].body.empty());
    CHECK(service.Validate(key, go) && asked.size() == 3); // the name is asked for once
    for (const char* profile : { "", "404 {}", "200 x", "200 {}", R"(200 {"profile_name":"hidden@example.org"})", R"(200 {"username":"hidden"})" })
    {
        Say(Profile, profile);
        Key k { "acc1", "ref1", "", "", "pc-1" };
        CHECK(service.Validate(k, go) && k.login.empty() && k.id == "acct-1");
    }
    for (const char* bad : { "200 {}", R"(200 {"account_id":"../x"})", "200 x", "403 {}", "503 x", "" })
    {
        Say(Me, bad);
        Key k = key;
        CHECK(!Why([&] { service.Validate(k, go); }).empty());
    }
    Say(Me, "401 {}");
    CHECK(!service.Validate(key, go));

    CHECK(service.Renew(key, go) && key.access == "acc2.SECRET" && key.refresh == "ref2.SECRET" && key.id == "acct-1" && key.pc == "pc-1");
    const std::string& body = asked.back().body;
    CHECK(!asked.back().json && body.find("refresh_token=ref%2B1&") != std::string::npos && body.find("grant_type=refresh_token") != std::string::npos && body.find("device_id=pc%2D1") != std::string::npos);
    for (const char* no : { R"(400 {"code":"auth.obtain_access_token.invalid_grant"})", "401 {}" })
    {
        Say(Later, no);
        CHECK(!service.Renew(key, go));
    }
    for (const char* unsure : { "", "503 x", "200 {}", "403 {}" }) // is not a no
    {
        Say(Later, unsure);
        CHECK(!Why([&] { service.Renew(key, go); }).empty() && key.refresh == "ref2.SECRET");
    }
}

// What the player gets of it
void Pages()
{
    Reset();
    const player::Source source = player::CrunchyrollSource(folder, Fake);
    const auto open = [&](const std::string& id) { return player::Checked(source, source.open({}, id, Kept, go)); };

    const player::Page past = open(source.recents);
    CHECK(asked.back().url == "https://beta-api.crunchyroll.com/content/v2/discover/acct-1/history?n=100" && asked.back().key == "acc3");
    const std::vector<player::Row> seen = past.Rows();
    CHECK(past.sections[0].as == player::AsGrid && seen.size() == 2);
    if (seen.size() == 2)
    {
        CHECK(seen[0].id == "https://www.crunchyroll.com/watch/GEP4?series=GSHOW&season=GSEASON" && !seen[0].opens && seen[0].title == "Lantern Courier");
        CHECK(seen[0].detail == "S1 E4 \xC2\xB7 9 min left" && seen[0].watched == 0.625 && seen[0].picture == "https://static.crunchyroll.com/GEP4-320.jpg");
        CHECK(seen[1].detail == "S1 E3 \xC2\xB7 Watched" && seen[1].watched == 1);
    }

    const player::Page front = open("");
    CHECK(front.sections.size() == 9);
    if (front.sections.size() == 9)
    {
        const std::vector<player::Section>& on = front.sections;
        const std::pair<int, std::string> looks[] = { { player::AsChips, "" }, { player::AsHero, "" }, { player::AsPosters, "Continue Watching" }, { player::AsFeature, "" }, { player::AsTall, "Your Watchlist" },
                                                      { player::AsPosters, "New Episodes" }, { player::AsTall, "Most Popular" }, { player::AsTall, "Picks" }, { player::AsTall, "The bottom" } };
        for (int k = 0; k < 9; ++k)
            CHECK(on[k].as == looks[k].first && on[k].head == looks[k].second && !on[k].rows.empty());
        CHECK(on[0].rows.size() == 2 && on[0].rows[0].id == "w" && on[0].rows[1].id == "bp.0." && on[0].rows[1].opens);
        const player::Row &hero = on[1].rows[0], &single = on[3].rows[0];
        CHECK(hero.id == "vGHERO." && hero.opens && hero.title == "Iron Orchard" && hero.detail == "TV-14 \xC2\xB7 Sub | Dub \xC2\xB7 Action, Drama, Fantasy" && hero.text == "One line. And another.");
        CHECK(hero.picture == Jpeg("GHEROwide", "width=1280,height=720") && single.picture == Jpeg("GLONEwide", "width=480,height=270"));
        CHECK(on[2].rows.size() == 1 && on[2].rows[0].id == "https://www.crunchyroll.com/watch/GEP4?series=GSHOW&season=GSEASON" && on[2].rows[0].watched == 0.625); // the other one is of the same show
        CHECK(on[4].rows[0].id == "vGOTHER.GSEASON2" && on[4].rows[0].picture == Jpeg("GOTHERtall", "width=240,height=360")); // the show's: an episode has no upright one
        CHECK(on[5].rows.size() == 2 && on[5].rows[0].id == "vGSHOW.GSEASON" && on[5].rows[0].detail == "S1 E12 \xC2\xB7 24 min" && on[5].rows[0].picture == "https://static.crunchyroll.com/GEP12-320.jpg"); // each show once
        CHECK(on[6].rows.size() == 2 && on[6].rows[0].id == "vGFEED." && on[6].rows[0].picture == Jpeg("GFEEDtall", "width=240,height=360"));
        CHECK(on[7].rows.size() == 2 && on[7].rows[0].id == "https://www.crunchyroll.com/artist/MA899F289/mwm" && !on[7].rows[0].opens && on[7].rows[1].id == "https://www.crunchyroll.com/watch/musicvideo/MV58C48356/yes");
        CHECK(on[8].rows.size() == 2 && on[8].rows[0].id == "vGOTHER.");
    }
    for (const Request& r : asked) // the key went to the lists of this server and nowhere else
        CHECK(r.url.starts_with("https://beta-api.crunchyroll.com/content/v2/") && r.url.find("..") == std::string::npos && r.url.find("%2") == std::string::npos && r.url.find("news_feed") == std::string::npos);
    CHECK(std::any_of(asked.begin(), asked.end(), [](const Request& r) { return r.url.ends_with("/browse?n=20&locale=en-US&sort_by=popularity"); }) &&
          std::any_of(asked.begin(), asked.end(), [](const Request& r) { return r.url.ends_with("/objects/GOTHER,GSHOW"); }));
    Say(List, "503 x"); // the other rows are there all the same
    CHECK(open("").sections.size() == 8 && open("").sections[4].head == "New Episodes");
    Say(List, "401 {}"); // that one's own matter: the others were answered
    CHECK(open("").sections.size() == 8);
    for (const int each : { Past, List, All, Fresh, Objects })
        Say(each, "401 {}"); // a key that ran out between two questions
    CHECK(!Why([&] { open(""); }).empty());
    for (const int each : { Past, List, All, Fresh, Objects })
        Say(each, Good[each]);
    Say(List, R"(200 {"data":[]})");
    CHECK(open("").sections.size() == 8 && open("w").sections[0].none == "Your watchlist is empty.");
    Say(List, Good[List]), Say(Objects, "503 x"); // the episode's own picture then
    CHECK(open("w").Rows().size() == 1 && open("w").Rows()[0].picture == "https://static.crunchyroll.com/GEP9-320.jpg");
    Say(Objects, Good[Objects]);
    const player::Page whole = open("w");
    CHECK(whole.head == "Watchlist" && whole.sections[0].as == player::AsTallGrid && whole.Rows().size() == 1 && whole.Rows()[0].picture == Jpeg("GOTHERtall", "width=240,height=360"));

    // All shows: the orders and the categories to pick from, the shows, and the way on
    const player::Page all = open("bn.100.slice_of_life");
    CHECK(std::any_of(asked.begin(), asked.end(), [](const Request& r) { return r.url.ends_with("/browse?type=series&sort_by=newly_added&n=100&start=100&categories=slice%20of%20life"); }));
    CHECK(all.sections.size() == 4 && all.sections[0].rows.size() == 3 && all.sections[1].rows.size() == 3 && all.sections[2].as == player::AsTallGrid && all.sections[2].rows.size() == 2 && all.sections[3].rows.size() == 2);
    if (all.sections.size() == 4 && all.sections[0].rows.size() == 3 && all.sections[1].rows.size() == 3 && all.sections[3].rows.size() == 2)
    {
        CHECK(all.sections[0].rows[1].here && !all.sections[0].rows[0].here && all.sections[0].rows[2].id == "ba.0.slice_of_life" && all.sections[0].rows[2].instead);
        CHECK(all.sections[1].rows[0].id == "bn.0." && all.sections[1].rows[1].id == "bn.0.action" && all.sections[1].rows[2].here);
        CHECK(all.sections[3].rows[0].id == "bn.0.slice_of_life" && all.sections[3].rows[1].id == "bn.200.slice_of_life" && open("bp.200.").sections[3].rows.size() == 1);
    }
    Say(Kinds, "503 x");
    CHECK(open("bp.0.").sections.size() == 3 && open("bp.0.").sections[1].as == player::AsTallGrid);
    Say(Kinds, Good[Kinds]);
    const int before = Count();
    for (const char* odd : { "b", "bp", "bp.", "bp.0", "bx.0.", "bp.-1.", "bp.1x.", "bp.99999999999.", "bp.0.a&b", "bp.0.a/b" })
        CHECK(!Why([&] { open(odd); }).empty());
    CHECK(Count() == before);

    const player::Page found = open("slantern & c");
    CHECK(asked.back().url.find("search?q=lantern%20%26%20c&n=20") != std::string::npos);
    CHECK(found.sections[0].as == player::AsTallGrid && found.Rows().size() == 2 && found.Rows()[0].id == "vGSHOW." && found.Rows()[1].id == "vGOTHER.GSEASON2"); // each show once
    Say(Found, R"(200 {"data":[]})");
    CHECK(open("sx").Rows().empty() && !open("sx").sections[0].none.empty());

    const player::Page show = open("vGSHOW.GSEASON");
    CHECK(show.head == "Lantern Courier" && show.line == "Season one, 2 episodes" && show.text == "A courier. And a lantern." && show.picture == "https://static.crunchyroll.com/m.jpg" && show.About());
    CHECK(show.sections.size() == 2 && show.sections[0].head == "Seasons" && show.sections[0].as == player::AsList && show.sections[0].rows.size() == 2);
    CHECK(show.sections[0].rows[0].id == "vGSHOW.GSEASON" && show.sections[0].rows[0].title == "Season one" && show.sections[0].rows[0].detail == "The season you are looking at" && show.sections[0].rows[0].opens);
    CHECK(show.sections[0].rows[1].id == "vGSHOW.GSEASON2" && show.sections[0].rows[1].title == "Season two" && show.sections[0].rows[1].detail.empty() && show.sections[0].rows[1].head == "Lantern Courier");
    CHECK(show.sections[1].as == player::AsPictureList && show.sections[1].rows.size() == 2 && show.sections[1].rows[1].title == "2. Two" && show.sections[1].rows[1].detail == "24 min" && show.sections[1].rows[1].id.find("/watch/GEP2?") != std::string::npos);
    // Without a season in the address the first season is shown, and the seasons stand above its episodes
    const player::Page unknown = open("vGSHOW.");
    CHECK(unknown.sections[0].rows[0].here && !unknown.sections[0].rows[1].here); // and it is said which one that is
    CHECK(unknown.sections.size() == 2 && unknown.sections[0].rows[0].id == "vGSHOW.GSEASON" && unknown.sections[1].rows.size() == 2 && unknown.sections[1].rows[0].id.find("/watch/GEP1?") != std::string::npos);
    // A show Crunchyroll says nothing of its seasons: the page says so and lists none
    Say(Seasons, R"(200 {"data":[]})");
    const player::Page bare = open("vGSHOW.");
    CHECK(bare.sections.size() == 1 && bare.Rows().empty() && bare.sections[0].none.find("which seasons") != std::string::npos);
    Say(Seasons, Good[Seasons]);
    Say(Season, R"(200 {"data":[]})");
    CHECK(open("vGSHOW.GSEASON").Rows().size() == 2 && open("vGSHOW.GSEASON").sections[1].none.find("no episodes") != std::string::npos); // the seasons stand, none under them
    Say(Season, Good[Season]);
    // How far the account is into them shows beside the episodes
    Say(Past, "200 {\"data\":[{\"playhead\":600,\"fully_watched\":false,\"panel\":" + Panel("GEP1", "GSHOW", "GSEASON", "One", 1) + "},{\"playhead\":1440,\"fully_watched\":true,\"panel\":" +
                  Panel("GEP2", "GSHOW", "GSEASON", "Two", 2) + "}],\"meta\":{},\"total\":2}");
    const player::Page marked = open("vGSHOW.GSEASON");
    CHECK(marked.sections[1].rows[0].watched > 0.4 && marked.sections[1].rows[0].watched < 0.45 && marked.sections[1].rows[0].detail == "24 min \xC2\xB7 14 min left");
    CHECK(marked.sections[1].rows[1].watched == 1 && marked.sections[1].rows[1].detail == "24 min \xC2\xB7 Watched");
    Say(Past, Good[Past]);
    const int asks = Count();
    for (const char* odd : { "v", "v.", "vGSHOW", "v../../x.GSEASON", "vGSHOW.a/b", "vGSHOW.GSEASON.x" })
        CHECK(!Why([&] { open(odd); }).empty());
    CHECK(Count() == asks);

    for (const int which : { Past, Front, Found, Series, All })
    {
        const std::string id = which == Past ? source.recents : which == All ? "bp.0." : which == Front ? "" : which == Found ? "sx" : "vGSHOW.GSEASON";
        for (const char* bad : { "", "200 x", "200 {}", "404 {}", "429 x", "503 x" })
        {
            Say(which, bad);
            CHECK(Why([&] { open(id); }).starts_with("Crunchyroll "));
        }
        Say(which, "401 {}");
        bool wants = false;
        try
        {
            open(id);
        }
        catch (const player::NeedsSignIn&)
        {
            wants = true;
        }
        CHECK(wants);
        Say(which, Good[which]);
    }
}

void Hostile()
{
    Reset();
    const player::Source source = player::CrunchyrollSource(folder, Fake);
    const auto open = [&](const std::string& id) { return player::Checked(source, source.open({}, id, Kept, go)); };
    const std::string title = "<button data-cmd=\\\"close\\\">" + std::string(50000, 'x');
    Say(Past, "200 {\"data\":[7,null,[],{},{\"panel\":7},{\"panel\":{\"id\":[]}},{\"panel\":" + Panel("../../x", "G", "G", "x", 1) + "},{\"panel\":" + Panel("GOK", "<b>", "a/b", title, -5) +
                  "},{\"playhead\":1e300,\"panel\":{\"id\":\"GBIG\",\"title\":\"t\",\"season_id\":\"G\",\"duration_ms\":-1e300,\"images\":{\"thumbnail\":[[{\"width\":320,\"source\":\"https://evil.example/a.jpg\"}]]}}}]}");
    const std::vector<player::Row> rows = open(source.recents).Rows();
    CHECK(rows.size() == 2);
    if (rows.size() == 2)
        CHECK(rows[0].id == "https://www.crunchyroll.com/watch/GOK" && rows[0].title.size() <= 200 && rows[1].picture.empty() && rows[1].watched == -1 && rows[1].duration == 0);
    std::string many = "{\"data\":[";
    for (int k = 0; k < 10000; ++k)
        many += (k ? "," : "") + std::string("{\"id\":\"G") + std::to_string(k) + "\",\"type\":\"series\",\"title\":\"x\"}";
    Say(List, "200 " + many + "]}");
    std::string shelves = "200 {\"data\":[";
    for (int k = 0; k < 300; ++k)
        shelves += std::string(k ? "," : "") + R"({"title":"r","items":[{"title":"x","link":"https://www.crunchyroll.com/series/GA"}]})";
    Say(Front, shelves + "]}");
    const player::Page front = open("");
    CHECK(front.sections.size() == youtube::kListed + 1 && open("w").Rows().size() == 100);
    std::string deep = "200 ";
    for (int k = 0; k < 5000; ++k)
        deep += "[";
    Say(Past, deep);
    CHECK(!Why([&] { open(source.recents); }).empty());
}

// Nothing plays: a link that is Crunchyroll's gets one sentence, and nobody is asked for anything
void Selecting()
{
    Reset();
    using player::Readiness;
    const player::Source source = player::CrunchyrollSource(folder, Fake);
    const std::string link = "https://www.crunchyroll.com/watch/GEP4?series=GSHOW&season=GSEASON";
    CHECK(source.claims(link) && source.claims("https://www.crunchyroll.com/series/G") && !source.claims("https://www.crunchyroll.com.evil.example/watch/G") && !source.claims("http://www.crunchyroll.com/watch/G"));
    CHECK(source.ready({}, link).state == Readiness::Ready && source.ready({}, "").state == Readiness::NeedsSignIn);
    const player::Resolved r = player::Checked(source, link, source.resolve({}, link, {}, go));
    CHECK(r.refused == "Playing Crunchyroll episodes is not set up yet." && r.video.qualities.empty() && Count() == 0);

    const fs::path empty = folder / L"empty";
    fs::create_directories(empty);
    const Readiness build = player::CrunchyrollSource(empty, Fake).ready({}, ""), none = player::CrunchyrollSource({}, Fake).ready({}, ""), beside = player::CrunchyrollSource(L"here", Fake).ready({}, "");
    CHECK(build.state == Readiness::CannotWork && build.why.find("not registered") != std::string::npos);
    CHECK(none.state == Readiness::CannotWork && none.why.find("folder") != std::string::npos && beside.why == none.why);
    CHECK(player::CrunchyrollSource(empty, Fake).ready({}, link).state == Readiness::Ready);
    {
        player::Account a(player::CrunchyrollSource(empty, Fake), empty / L"key");
        CHECK(!a.Now().offered && a.Now().why == build.why);
        a.Connect(), a.Look();
        Sleep(50);
        CHECK(!a.Now().signing && Count() == 0);
    }
    fs::remove(empty);
}

template <typename Test> bool Until(player::Account& a, Test test)
{
    for (int k = 0; k < 1500; ++k, Sleep(10))
        if (test(a.Now()))
            return true;
    return false;
}
using View = player::Account::View;
bool Both(const View& v) { return v.listed && !v.loading && v.recents.done && !v.recents.loading; }

void Files(const fs::path& file)
{
    const Key key { std::string(4096, 'a'), std::string(4096, 'b') + "", "", "acct-1", "pc-1" }; // the longest that is taken
    player::Save(file, key, "Crunchyroll");
    const Key back = player::Load(file);
    CHECK(back.access == key.access && back.refresh == key.refresh && back.login.empty() && back.id == key.id && back.pc == key.pc);
    CHECK(Raw(file).find("acct-1") == std::string::npos && fs::file_size(file) <= 16384);
    Put(file, std::string(20000, 'x'));
    CHECK(player::Load(file).access.empty());
    CHECK(player::Delete(file));
}

void SignIn(const fs::path& file)
{
    Reset();
    const player::Source source = player::CrunchyrollSource(folder, Fake);
    {
        player::Account a(source, file);
        Sleep(50);
        CHECK(a.Now().offered && !a.Now().connected && Count() == 0); // nobody is asked before the user signs in
        a.Look();
        CHECK(!a.Now().loading);
        Say(First, R"(400 {"code":"authorization_pending"})");
        onAsk = [](const Request& r) { if (Which(r.url) == First) replies[First] = Good[First]; };
        a.Connect();
        CHECK(Until(a, [](const View& v) { return v.code == "ABCD12" && v.page == "https://www.crunchyroll.com/activate?code=ABCD12"; }));
        CHECK(Until(a, [](const View& v) { return v.connected && !v.signing && Both(v); }) && Count(First) == 2);
        const View v = a.Now();
        CHECK(v.name == "Some One" && v.code.empty() && v.live.sections.size() == 9 && v.recents.page.Rows().size() == 2 && v.recents.problem.empty() && fs::exists(file));
        const Key key = player::Load(file);
        for (const std::string& kept : { key.access, key.refresh, key.login, key.id, key.pc, v.name, v.page, v.problem, Raw(file) })
            CHECK(kept.find("hidden") == std::string::npos);
        CHECK(key.pc.size() == 36 && key.access == "acc1.SECRET-x_y");
        Sleep(50);
        const int before = Count();
        a.Look(); // within the minute: no new request
        Sleep(50);
        CHECK(Count() == before);

        a.Find("lantern");
        CHECK(Until(a, [](const View& f) { return f.found.done; }) && a.Now().found.page.Rows().size() == 2);
        const std::vector<player::Row> live = a.Now().live.Rows(); 
        size_t at = 0;
        while (at < live.size() && live[at].id != "vGFEED.")
            ++at;
        CHECK(at < live.size());
        if (at < live.size())
            a.Open(live[at]);
        CHECK(Until(a, [](const View& f) { return f.videos.done; }) && a.Now().of.id == "vGFEED." && a.Now().videos.page.About());
        a.Back();
        CHECK(!a.Now().opened);
        // from page to page and back: each is as it was left, and one that takes another's place is no step
        const auto to = [&](const player::Row& row) { a.Open(row); return Until(a, [&](const View& f) { return f.videos.done && f.of.id == row.id; }); };
        CHECK(to(live[1]) && !a.Now().deeper); // all shows
        const std::vector<player::Row> all = a.Now().videos.page.Rows();
        CHECK(all.size() == 9 && to(all[1]) && a.Now().of.id == "bn.0." && !a.Now().deeper);
        CHECK(to(a.Now().videos.page.Rows()[7]) && a.Now().of.id == "vGSHOW." && a.Now().deeper);
        const int asks = Count();
        a.Back();
        CHECK(a.Now().opened && a.Now().of.id == "bn.0." && a.Now().videos.done && a.Now().videos.page.Rows().size() == 9 && !a.Now().deeper && Count() == asks);
        a.Back();
        CHECK(!a.Now().opened);
    }
    {
        // the next run. It ran out: renewed once, and the new key is in the file before it is used
        player::Account a(source, file);
        CHECK(a.Now().connected && a.Now().name == "Some One");
        Say(Me, "401 {}");
        onAsk = [](const Request& r) { if (Which(r.url) == Later) replies[Me] = Good[Me]; };
        std::atomic<bool> kept { true };
        onAskFree = [&](const Request& r) {
            if (r.key == "acc2.SECRET" && player::Load(file).refresh != "ref2.SECRET")
                kept = false;
        };
        a.Look();
        CHECK(Until(a, Both) && Count(Later) == 1 && kept && player::Load(file).refresh == "ref2.SECRET" && player::Load(file).pc.size() == 36);
        onAskFree = nullptr;
        // it ran out between two questions
        Say(Found, "401 {}"), Say(Me, "401 {}");
        onAsk = [](const Request& r) { if (Which(r.url) == Later) replies[Me] = Good[Me], replies[Found] = Good[Found]; };
        a.Find("lantern");
        CHECK(Until(a, [](const View& v) { return v.found.done; }) && a.Now().found.problem.empty() && a.Now().found.page.Rows().size() == 2);
        const int before = Count();
        a.SignOut(); // there is no call to give a key back
        CHECK(!a.Now().connected && a.Now().recents.page.Rows().empty() && a.Now().live.Rows().empty() && !fs::exists(file));
        Sleep(100);
        CHECK(Count() == before);
    }
    // the profile has no name, or cannot be read: connected all the same
    Reset();
    Say(Profile, "");
    {
        player::Account a(source, file);
        a.Connect();
        CHECK(Until(a, [](const View& v) { return v.connected && Both(v); }) && a.Now().name.empty());
    }
    {
        player::Account a(source, file);
        CHECK(a.Now().connected && a.Now().name.empty());
        Say(Past, "503 x"); // one part fails, the other is there
        a.Look();
        CHECK(Until(a, Both) && a.Now().recents.problem.starts_with("Crunchyroll is busy") && a.Now().problem.empty() && a.Now().live.sections.size() == 8);
    }
    Say(Past, Good[Past]);
    {
        player::Account a(source, file);
        Say(Me, "401 {}");
        Say(Later, R"(400 {"error":"invalid_grant"})");
        a.Look();
        CHECK(Until(a, [](const View& v) { return !v.connected; }) && a.Now().problem == "Crunchyroll ended the connection. Sign in again." && !fs::exists(file));
        CHECK(!a.Now().recents.done && !a.Now().loading);
    }
}

void Two(const fs::path& file)
{
    Reset();
    const player::Source source = player::CrunchyrollSource(folder, Fake);
    player::Save(file, Kept, "Crunchyroll");
    {
        player::Account a(source, file), b(source, file);
        Say(Me, "401 {}");
        onAsk = [](const Request& r) { if (Which(r.url) == Later) replies[Me] = Good[Me], replies[Later] = R"(400 {"error":"invalid_grant"})"; };
        a.Look();
        CHECK(Until(a, Both));
        b.Look();
        CHECK(Until(b, Both) && b.Now().connected && player::Load(file).access == "acc2.SECRET" && Count(Later) == 1);
        a.SignOut();
    }
    CHECK(!fs::exists(file));
    // signed out while the key is renewed: neither key stays
    Reset();
    player::Save(file, Kept, "Crunchyroll");
    Say(Me, "401 {}");
    std::atomic<bool> asking { false }, answer { false };
    onAskFree = [&](const Request& r) {
        if (Which(r.url) == Later)
            for (asking = true; !answer;)
                Sleep(1);
    };
    {
        player::Account a(source, file);
        a.Look();
        while (!asking)
            Sleep(1);
        a.SignOut();
        CHECK(!a.Now().connected && !fs::exists(file));
        answer = true;
        Sleep(200);
        CHECK(!a.Now().connected && !fs::exists(file));
    }
    onAskFree = nullptr;
    CHECK(!fs::exists(file));
}

// A key goes to its own servers only. nobody.invalid: a name no server ever has, so nothing gets a request even without the check
void OwnHost()
{
    CHECK(GetsKey("https://beta-api.crunchyroll.com/auth/v1/token") && GetsKey("https://BETA-API.crunchyroll.com:443/x"));
    for (const char* url : { "http://beta-api.crunchyroll.com/x", "https://beta-api.crunchyroll.com", "https://beta-api.crunchyroll.com.example.org/x", "https://example.org/beta-api.crunchyroll.com/", "https://beta-api.crunchyroll.com@example.org/x", "https://example.org\\@beta-api.crunchyroll.com/x", "https://notbeta-api.crunchyroll.com/x", "https://www.crunchyroll.com/x", "https://nobody.invalid/", "" })
        CHECK(!GetsKey(url));
    bool refused = false;
    try
    {
        Http({ "https://nobody.invalid/", "notakey" }, { "made-up-id", "made-up-secret" }, go);
    }
    catch (const std::invalid_argument&)
    {
        refused = true;
    }
    catch (const std::exception&) // it was asked
    {
    }
    CHECK(refused);
}
} // namespace

int main()
{
    folder = fs::temp_directory_path() / (L"f5low_crunchyroll_test_" + std::to_wstring(GetCurrentProcessId()));
    fs::create_directories(folder);
    Put(folder / L"crunchyroll.client", "made-up-id\nmade-up-secret\n");
    Registering();
    Begin();
    Asking();
    Checking();
    Pages();
    Hostile();
    Selecting();
    Files(folder / L"key");
    SignIn(folder / L"crunchyroll.key");
    Two(folder / L"crunchyroll.key");
    OwnHost();
    std::error_code none;
    fs::remove(folder / L"crunchyroll.client", none);
    fs::remove(folder / L"crunchyroll.key", none);
    fs::remove(folder, none); // empty now
    return Report("crunchyroll_test");
}
