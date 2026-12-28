// The sign-in at Twitch, the list of followed live channels and the search (src/twitch, src/player/Account.cpp) against a stand-in. No internet.
#include "check.h"
#include "player/Account.h"
#include "player/Sources.h"

#include <windows.h>

#include <algorithm>
#include <fstream>
#include <functional>
#include <mutex>

using namespace twitch;
namespace fs = std::filesystem;

namespace
{
const std::atomic<bool> go { false };
std::mutex m;
std::vector<Request> asked;
std::string replies[8]; // as Names: "<status> <body>", "" = no connection
const char* const Names[] = { "/oauth2/device", "/oauth2/token", "/oauth2/validate", "/helix/streams/followed", "/oauth2/revoke", "/helix/search/categories", "/helix/search/channels", "/helix/videos" };
std::function<void(const Request&)> onAsk, onAskFree; // under the lock, and before it: may block
enum { Device, Token, Validate, Streams, Gone, Games, Channels, Past };

const std::string Good[] = {
    R"(200 {"device_code":"devSECRET","expires_in":1800,"interval":5,"user_code":"ABCDEFGH","verification_uri":"https://www.twitch.tv/activate?public=true&device-code=ABCDEFGH"})",
    R"(200 {"access_token":"acc1","expires_in":14400,"refresh_token":"ref1","scope":["user:read:follows"],"token_type":"bearer"})",
    R"(200 {"client_id":"us","login":"some_one","scopes":["user:read:follows"],"user_id":"12345","expires_in":14000})",
    R"(200 {"data":[{"user_login":"a_b","user_name":"A B","title":"playing\nchess","type":"live","thumbnail_url":"https://static-cdn.jtvnw.net/previews-ttv/live_user_a_b-{width}x{height}.jpg"},{"user_login":"x/../y","user_name":"evil","title":""},{"user_login":"cc","user_name":"","title":""},7]})",
    "200 ",
    R"(200 {"data":[{"id":"29595","name":"Dota 2"},{"id":"1","name":"Not DOTA"},{"id":"2x","name":"Dota evil"},{"id":"3","name":""},5]})",
    R"(200 {"data":[{"id":"11","broadcaster_login":"dota_a","display_name":"Dota\nA","is_live":true,"title":"final <b>","thumbnail_url":"https://evil.example/"},
        {"id":"12","broadcaster_login":"dotab","display_name":"","is_live":false,"title":"old"},{"id":"13","broadcaster_login":"x/../y","display_name":"evil","is_live":true},
        {"id":"1&x","broadcaster_login":"dotac","is_live":true},{"id":"14","broadcaster_login":"dotad","display_name":"D","is_live":"true"},null]})",
    R"(200 {"data":[{"id":"123","title":"one","user_name":"A","created_at":"2026-12-24T10:00:00Z","duration":"3h8m33s","url":"https://evil.example/","thumbnail_url":"https://static-cdn.jtvnw.net/cf_vods/x/thumb0-%{width}x%{height}.jpg"},
        {"id":"124","title":"","user_name":"A","created_at":"<b>12-24T10","duration":"5x","thumbnail_url":"https://evil.example/%{width}x%{height}.jpg"},{"id":"../../x","title":"evil"},{"title":"none"}]})" };

Answer Fake(const Request& r, const char* clientId, const std::atomic<bool>& cancel)
{
    if (cancel)
        throw youtube::Cancelled();
    if (onAskFree)
        onAskFree(r);
    std::lock_guard lock(m);
    asked.push_back(r);
    CHECK(std::string(clientId) == "us");
    for (int k = 0; k < 8; ++k)
        if (r.url.find(Names[k]) != std::string::npos)
        {
            if (replies[k].empty())
                throw std::runtime_error("Twitch did not answer. Check the internet connection.");
            const Answer a { std::stoi(replies[k]), replies[k].substr(4) };
            if (onAsk) // what it says next time
                onAsk(r);
            return a;
        }
    CHECK(!"an address nobody expects");
    return {};
}
const Service service { Fake, "us" };
const player::Source source = player::TwitchSource({}, service);
using player::Delete, player::Load;
void Save(const fs::path& file, const Key& key) { player::Save(file, key, "Twitch"); }

void Reset()
{
    std::lock_guard lock(m);
    asked.clear();
    onAsk = nullptr;
    for (int k = 0; k < 8; ++k)
        replies[k] = Good[k];
}
void Say(int which, const std::string& reply)
{
    std::lock_guard lock(m);
    replies[which] = reply;
}
int Count(const char* part)
{
    std::lock_guard lock(m);
    return static_cast<int>(std::count_if(asked.begin(), asked.end(), [&](const Request& r) { return r.url.find(part) != std::string::npos; }));
}

template <typename Work> std::string Why(Work work)
{
    try
    {
        work();
    }
    catch (const std::exception& e)
    {
        return e.what();
    }
    return {};
}

void Begin()
{
    Reset();
    const Code c = service.Begin(go);
    CHECK(c.user == "ABCDEFGH" && c.device == "devSECRET" && c.seconds == 1800 && c.interval == 5);
    CHECK(asked[0].form == "client_id=us&scopes=user%3Aread%3Afollows" && asked[0].key.empty());
    // the browser is sent to no other page
    for (const char* page : { "https://www.twitch.tv.evil.example/activate", "http://www.twitch.tv/activate", "https://www.twitch.tv/activatex", "https://evil@www.twitch.tv/activate",
                              "https://www.twitch.tv/activate?a=\\\"b", "file:///c:/x", "" })
    {
        Say(Device, std::string(R"(200 {"device_code":"d","expires_in":1800,"user_code":"AB","verification_uri":")") + page + "\"}");
        CHECK(!Why([] { service.Begin(go); }).empty());
    }
    for (const char* bad : { "200 ", "200 []", "200 {}", "400 {\"message\":\"no\"}", "503 x", R"(200 {"device_code":"d","expires_in":1800,"user_code":"<b>","verification_uri":"https://www.twitch.tv/activate"})" })
    {
        Say(Device, bad);
        const std::string why = Why([] { service.Begin(go); });
        CHECK(why.starts_with("Twitch "));
    }
}

void Asking()
{
    Reset();
    const Code c = service.Begin(go);
    Key key;
    Say(Token, R"(400 {"status":400,"message":"authorization_pending"})");
    CHECK(service.Ask(c, key, go) == Said::Waiting && key.access.empty());
    Say(Token, R"(400 {"message":"slow_down"})");
    CHECK(service.Ask(c, key, go) == Said::Slower);
    Say(Token, "500 oops");
    CHECK(service.Ask(c, key, go) == Said::Waiting);
    Say(Token, R"(400 {"status":400,"message":"invalid device code"})");
    CHECK(service.Ask(c, key, go) == Said::No);
    Say(Token, R"(200 {"access_token":"a\u0000b","refresh_token":"r"})");
    CHECK(!Why([&] { service.Ask(c, key, go); }).empty() && key.access.empty());
    Say(Token, Good[Token]);
    CHECK(service.Ask(c, key, go) == Said::Yes);
    CHECK(asked.back().form == "client_id=us&scopes=user%3Aread%3Afollows&device_code=devSECRET&grant_type=urn%3Aietf%3Aparams%3Aoauth%3Agrant%2Dtype%3Adevice%5Fcode");
    CHECK(key.access == "acc1" && key.refresh == "ref1");
}

void Checking()
{
    Reset();
    Key key { "acc0", "ref/0+", "", "" };
    CHECK(service.Validate(key, go) && key.access == "acc0" && key.login == "some_one" && key.id == "12345");
    CHECK(asked.back().key == "acc0" && asked.back().form.empty());
    // a key that can do more than the card says, or was made for another program, is refused
    for (const char* bad : { R"(200 {"client_id":"us","login":"a","scopes":["user:read:follows","chat:edit"],"user_id":"1"})", R"(200 {"client_id":"us","login":"a","scopes":["chat:edit"],"user_id":"1"})",
                             R"(200 {"client_id":"other","login":"a","scopes":["user:read:follows"],"user_id":"1"})", R"(200 {"client_id":"us","login":"a b","scopes":["user:read:follows"],"user_id":"1"})",
                             R"(200 {"client_id":"us","login":"a","scopes":["user:read:follows"],"user_id":"1&x"})", R"(200 {"client_id":"us","login":"a","user_id":"1"})", "503 x", "" })
    {
        Say(Validate, bad);
        Key k = key;
        CHECK(!Why([&] { service.Validate(k, go); }).empty());
    }
    Say(Validate, "401 {}");
    CHECK(!service.Validate(key, go));
    key.login = "some_one", key.id = "12345";
    CHECK(service.Renew(key, go) && key.access == "acc1" && key.refresh == "ref1" && key.id == "12345");
    CHECK(asked.back().form == "client_id=us&grant_type=refresh_token&refresh_token=ref%2F0%2B" && asked.back().key.empty());
    Say(Token, R"(400 {"message":"Invalid refresh token"})");
    CHECK(!service.Renew(key, go));
    Say(Token, ""); // no connection is not a no
    CHECK(!Why([&] { service.Renew(key, go); }).empty() && key.refresh == "ref1");

    std::vector<Entry> live;
    CHECK(service.Live(key, live, go) && asked.back().key == "acc1" && asked.back().url.ends_with("user_id=12345"));
    CHECK(live.size() == 2 && live[0].link == "https://www.twitch.tv/a_b" && live[0].name == "A B" && live[0].kind == Entry::Live && live[1].name == "cc");
    CHECK(live[0].detail == "playingchess" || live[0].detail == "playing chess");
    CHECK(live[0].picture == "https://static-cdn.jtvnw.net/previews-ttv/live_user_a_b-320x180.jpg" && live[1].picture.empty());
    Say(Streams, "401 {}");
    CHECK(!service.Live(key, live, go));
    for (const char* bad : { "200 {}", "200 x", "500 {}", "" })
    {
        Say(Streams, bad);
        CHECK(!Why([&] { service.Live(key, live, go); }).empty());
    }
}

void Searching()
{
    Reset();
    const Key key { "acc1", "ref1", "some_one", "12345" };
    std::vector<Entry> found;
    CHECK(service.Search(key, "dOTa", found, go) && asked.size() == 2);
    for (const Request& r : asked)
        CHECK(r.key == "acc1" && r.form.empty() && r.url.starts_with("https://api.twitch.tv/helix/search/") && r.url.ends_with("&query=dOTa"));
    CHECK(found.size() == 5);
    CHECK(found[0].kind == Entry::Game && found[0].id == "29595" && found[0].name == "Dota 2" && found[0].link.empty()); // the one that begins with the words
    CHECK(found[1].kind == Entry::Live && found[1].link == "https://www.twitch.tv/dota_a" && found[1].detail == "final <b>" && found[1].name.find('\n') == std::string::npos);
    CHECK(found[2].kind == Entry::Channel && found[2].id == "11" && found[3].kind == Entry::Channel && found[3].name == "dotab" && found[4].id == "14");
    CHECK(service.Search(key, "a&user_id=1 \xC3\xA9", found, go) && asked.back().url.ends_with("&query=a%26user%5Fid%3D1%20%C3%A9"));
    std::string many = "200 {\"data\":[";
    for (int k = 0; k < 40; ++k)
        many += (k ? "," : "") + std::string("{\"id\":\"") + std::to_string(k) + "\",\"broadcaster_login\":\"c" + std::to_string(k) + "\",\"is_live\":true}";
    Say(Channels, many + "]}");
    CHECK(service.Search(key, "dota", found, go) && found.size() <= youtube::kListed && found.back().kind == Entry::Channel);
    for (const int which : { Games, Channels })
    {
        Reset();
        Say(which, "401 {}");
        CHECK(!service.Search(key, "dota", found, go));
        Say(which, "429 {}");
        CHECK(Why([&] { service.Search(key, "dota", found, go); }) == "Twitch asks the player to wait. Try again in a minute.");
        for (const char* bad : { "200 {}", "200 x", "400 {}", "503 {}", "" })
        {
            Say(which, bad);
            CHECK(!Why([&] { service.Search(key, "dota", found, go); }).empty());
        }
    }

    Reset();
    CHECK(service.Videos(key, false, "11", found, go) && asked.back().url == "https://api.twitch.tv/helix/videos?first=20&sort=time&type=all&user_id=11");
    CHECK(found.size() == 2 && found[0].link == "https://www.twitch.tv/videos/123" && found[0].duration == 3 * 3600 + 8 * 60 + 33 && found[0].date == "2026-12-24" && found[0].detail == "A");
    CHECK(found[0].picture == "https://static-cdn.jtvnw.net/cf_vods/x/thumb0-320x180.jpg");
    CHECK(found[1].duration == 0 && found[1].date.empty() && !found[1].name.empty());
    for (const auto& [text, seconds] : { std::pair("21s", 21.0), { "1h0m5s", 3605.0 }, { "2m", 120.0 }, { "5m2h", 0.0 }, { "12", 0.0 }, { "h", 0.0 }, { "99999h", 0.0 }, { "-1s", 0.0 }, { "", 0.0 } })
    {
        Say(Past, std::string(R"(200 {"data":[{"id":"1","title":"t","duration":")") + text + "\"}]}");
        CHECK(service.Videos(key, false, "11", found, go) && found.size() == 1 && found[0].duration == seconds);
    }
    CHECK(service.Videos(key, true, "29595", found, go) && asked.back().url == "https://api.twitch.tv/helix/videos?first=20&sort=views&period=week&game_id=29595");
    Say(Past, "404 {}");
    CHECK(service.Videos(key, true, "29595", found, go) && found.empty());
    Say(Past, "401 {}");
    CHECK(!service.Videos(key, true, "29595", found, go));
    const size_t before = asked.size();
    CHECK(!Why([&] { service.Videos(key, true, "1&user_id=2", found, go); }).empty() && asked.size() == before);
}

// What the player gets of it: pages, with pictures from Twitch's own server only
void Pages()
{
    Reset();
    const Key key { "acc1", "ref1", "some_one", "12345" };
    const auto open = [&](const char* id) { return player::Checked(source, source.open({}, id, key, go)); };
    const player::Page live = open(""), found = open("sdota"), channel = open("11"), game = open("g29595");
    CHECK(live.sections.size() == 1 && live.sections[0].as == player::AsPosters && !live.sections[0].head.empty() && live.sections[0].hint.find("20") != std::string::npos && !live.sections[0].none.empty());
    CHECK(live.Rows().size() == 2 && live.Rows()[0].live && live.Rows()[0].picture.ends_with("live_user_a_b-320x180.jpg"));
    CHECK(found.sections.size() == 1 && found.sections[0].as == player::AsList && found.Rows().size() == 5 && found.Rows()[1].live && !found.Rows()[1].opens && found.Rows()[0].opens && found.Rows()[2].opens);
    CHECK(channel.sections[0].as == player::AsGrid && channel.Rows()[0].detail == "2026-12-24" && channel.Rows()[0].duration > 3 * 3600 && channel.Rows()[0].picture.ends_with("thumb0-320x180.jpg"));
    CHECK(channel.Rows()[1].picture.empty()); // from elsewhere
    CHECK(game.Rows()[0].detail == "A" && game.sections[0].none != channel.sections[0].none);
}

void Files(const fs::path& file)
{
    const Key key { "accSECRET", "refSECRET", "some_one", "1" };
    Save(file, key);
    std::ifstream f(file, std::ios::binary);
    const std::string data(std::istreambuf_iterator<char>(f), {});
    f.close();
    CHECK(!data.empty() && data.find("SECRET") == std::string::npos && data.find("some_one") == std::string::npos);
    const Key back = Load(file);
    CHECK(back.access == key.access && back.refresh == key.refresh && back.login == key.login && back.id == key.id);
    std::ofstream(file, std::ios::binary) << data.substr(0, data.size() / 2);
    CHECK(Load(file).access.empty());
    std::ofstream(file, std::ios::binary) << "acc\nref\nme\n1";
    CHECK(Load(file).access.empty());
    fs::remove(file);
    CHECK(Load(file).access.empty());
    std::ofstream(file.wstring() + L".new") << "left by a crash";
    Save(file, key);
    std::ofstream(file.wstring() + L".new") << "left by a crash";
    CHECK(Delete(file) && !fs::exists(file) && !fs::exists(file.wstring() + L".new") && Delete(file));
    CHECK(!Why([&] { Save(file.parent_path() / L"no such folder" / L"x", key); }).empty());
}

template <typename Test> bool Until(player::Account& a, Test test)
{
    for (int k = 0; k < 1500; ++k, Sleep(10))
        if (test(a.Now()))
            return true;
    return false;
}
using View = player::Account::View;
bool Listed(const View& v) { return v.listed && !v.loading; }
const char* const Renewed = R"(200 {"access_token":"acc2","refresh_token":"ref2"})";
const Key Kept { "acc3", "ref3", "some_one", "1" };

std::string Revoked() // the keys told to Twitch
{
    std::lock_guard lock(m);
    std::string all;
    for (const Request& r : asked)
        if (r.url.ends_with("/revoke"))
            all += r.form.substr(r.form.rfind('=') + 1) + " ";
    return all;
}

void SignIn(const fs::path& file)
{
    Reset();
    {
        player::Account none(player::TwitchSource({}, { Fake, "" }), file);
        CHECK(!none.Now().offered);
        none.Connect();
        CHECK(!none.Now().signing && Count("") == 0);
    }
    {
        player::Account a(source, file);
        Sleep(50);
        CHECK(a.Now().offered && a.Now().name.empty() && Count("") == 0); // nobody is asked before the user connects
        a.Look();
        CHECK(!a.Now().loading);

        a.Connect(); // Twitch would say yes at the first question
        CHECK(Until(a, [](const View& v) { return v.code == "ABCDEFGH" && v.signing; }) && a.News());
        a.Cancel();
        CHECK(!a.Now().signing && a.Now().code.empty());
        Sleep(5500);
        CHECK(a.Now().name.empty() && !fs::exists(file) && Count("/token") == 0);

        Say(Device, "");
        a.Connect();
        CHECK(Until(a, [](const View& v) { return v.ended && v.problem.starts_with("Twitch did not answer") && v.code.empty() && v.signing; }));

        Say(Device, Good[Device]);
        Say(Token, R"(400 {"message":"access_denied"})");
        a.Connect(); // a new code
        CHECK(Until(a, [](const View& v) { return v.ended && v.problem.starts_with("Twitch says no"); }));
        CHECK(!fs::exists(file));

        // Twitch gives out a key, but is gone before it says whose: tried again with the same key
        Say(Token, Good[Token]);
        Say(Validate, "");
        a.Connect();
        CHECK(Until(a, [](const View&) { return Count("/validate") == 1; }));
        Say(Validate, Good[Validate]);
        CHECK(Until(a, [](const View& v) { return v.name == "some_one" && !v.signing && Listed(v); }));
        CHECK(a.Now().live.Rows().size() == 2 && fs::exists(file) && a.Now().code.empty() && Count("/token") == 2 && Revoked().empty());
        const int before = Count("");
        a.Look(); // within the minute: no new request
        Sleep(50);
        CHECK(Count("") == before);
    }
    {
        // the next run: connected at once, asked only when the search opens; the key is renewed and kept
        player::Account a(source, file);
        const int before = Count("");
        Sleep(50);
        CHECK(a.Now().name == "some_one" && Count("") == before);
        Say(Validate, "401 {}");
        Say(Token, Renewed);
        onAsk = [](const Request& r) { if (r.url.ends_with("/token")) replies[Validate] = Good[Validate]; };
        a.Look();
        CHECK(Until(a, Listed));
        CHECK(Load(file).refresh == "ref2");
        a.SignOut();
        CHECK(a.Now().name.empty() && a.Now().live.Rows().empty() && !fs::exists(file)); // at once
        CHECK(Until(a, [&](const View&) { return Revoked() == "acc2 "; }));
    }
    CHECK(!fs::exists(file));
}

// A key with more rights than asked for is not kept, and given back
void TooMuch(const fs::path& file)
{
    Reset();
    CHECK(Delete(file));
    Say(Validate, R"(200 {"client_id":"us","login":"a","scopes":["user:read:follows","chat:edit"],"user_id":"1"})");
    player::Account a(source, file);
    a.Connect();
    CHECK(Until(a, [](const View& v) { return v.ended; }) && Until(a, [](const View&) { return Revoked() == "acc1 "; }));
    CHECK(a.Now().name.empty() && !fs::exists(file));
}

void Later(const fs::path& file)
{
    Reset();
    Save(file, Kept);
    {
        // it ran out since it was looked at: the list is asked for again with a new one
        player::Account a(source, file);
        Say(Streams, "401 {}");
        Say(Validate, "401 {}");
        Say(Token, Renewed);
        int looked = 0;
        Say(Validate, Good[Validate]);
        onAsk = [&](const Request& r) {
            if (r.url.find("/followed") != std::string::npos)
                replies[Validate] = ++looked == 1 ? "401 {}" : Good[Validate];
            if (r.url.ends_with("/token"))
                replies[Validate] = Good[Validate], replies[Streams] = Good[Streams];
        };
        a.Look();
        CHECK(Until(a, Listed) && looked == 2 && Load(file).access == "acc2");
        std::lock_guard lock(m);
        CHECK(asked.back().key == "acc2");
    }
    Reset();
    Save(file, Kept);
    {
        // Twitch takes the key no more: said so, and deleted
        player::Account a(source, file);
        Say(Validate, "401 {}");
        Say(Token, R"(400 {"message":"Invalid refresh token"})");
        a.Look();
        CHECK(Until(a, [](const View& v) { return v.name.empty() && v.problem.starts_with("Twitch ended"); }));
        CHECK(!fs::exists(file));
    }
    Save(file, Kept);
    {
        player::Account a(source, file);
        Say(Validate, ""); // without a connection it is kept
        a.Look();
        CHECK(Until(a, [](const View& v) { return !v.loading && v.problem.starts_with("Twitch did not answer"); }));
        CHECK(a.Now().name == "some_one" && fs::exists(file));
    }
}

// The search beside the followed channels, one worker for both
void Finding(const fs::path& file)
{
    Reset();
    CHECK(Delete(file));
    {
        player::Account a(source, file);
        a.Find("dota"), a.Open({ .id = "11", .title = "x", .opens = true });
        Sleep(50);
        CHECK(Count("") == 0 && !a.Now().found.loading && !a.Now().opened); // not connected: nobody is asked
    }
    Save(file, Kept);
    const auto Found = [](const View& v) { return v.found.done && !v.found.loading; };
    const auto Inside = [](const View& v) { return v.videos.done && !v.videos.loading; };
    {
        player::Account a(source, file);
        a.Look(), a.Find("dota"); // the search first, then the list that waited
        CHECK(Until(a, Found) && a.Now().found.page.Rows().size() == 5 && a.Now().found.problem.empty());
        CHECK(Until(a, Listed) && a.Now().live.Rows().size() == 2 && a.Now().found.page.Rows().size() == 5);
        a.Open(a.Now().found.page.Rows()[1]); // a live one has no list
        CHECK(!a.Now().opened);
        a.Open(a.Now().found.page.Rows()[2]);
        CHECK(a.Now().opened && a.Now().of.id == "11" && a.Now().videos.loading);
        CHECK(Until(a, Inside) && a.Now().videos.page.Rows().size() == 2);
        const int before = Count("");
        a.Back();
        CHECK(!a.Now().opened && a.Now().videos.page.Rows().empty() && a.Now().found.page.Rows().size() == 5);
        Sleep(50);
        CHECK(Count("") == before);

        Say(Past, "503 {}"); // said where it happened, and the rest stays
        a.Open(a.Now().found.page.Rows()[0]);
        CHECK(Until(a, Inside) && a.Now().videos.problem.starts_with("Twitch is busy") && a.Now().problem.empty() && a.Now().found.page.Rows().size() == 5);
        Say(Past, Good[Past]);
        a.Open(a.Now().of);
        CHECK(Until(a, Inside) && a.Now().videos.problem.empty() && a.Now().videos.page.Rows().size() == 2);

        Say(Channels, R"(200 {"data":[]})"), Say(Games, R"(200 {"data":[]})");
        a.Find("nobody");
        CHECK(!a.Now().opened && a.Now().found.page.Rows().empty());
        CHECK(Until(a, Found) && a.Now().found.page.Rows().empty() && a.Now().found.problem.empty());
    }
    // the newest search wins; Stop and Back end what runs; the followed channels come after all of it
    Reset();
    std::atomic<bool> hold { true };
    std::atomic<int> held { 0 };
    onAskFree = [&](const Request& r) {
        if (r.url.find("query=slow") != std::string::npos || r.url.find("user_id=11") != std::string::npos)
            for (++held; hold;)
                Sleep(1);
    };
    {
        player::Account a(source, file);
        a.Find("slow");
        while (!held)
            Sleep(1);
        a.Look();
        CHECK(a.Now().loading);
        a.Find("dota");
        hold = false;
        CHECK(Until(a, Found) && a.Now().found.page.Rows().size() == 5 && Until(a, Listed));
        hold = true, held = 0;
        a.Find("slow");
        while (!held)
            Sleep(1);
        a.Stop();
        CHECK(!a.Now().found.loading && !a.Now().found.done);
        hold = false;
        a.Find("dota");
        CHECK(Until(a, Found));
        hold = true, held = 0;
        a.Open(a.Now().found.page.Rows()[2]);
        while (!held)
            Sleep(1);
        a.Back();
        hold = false;
        Sleep(100);
        CHECK(!a.Now().opened && !a.Now().videos.done && a.Now().found.page.Rows().size() == 5);

        // signed out meanwhile: nothing of it comes back
        hold = true, held = 0;
        a.Open(a.Now().found.page.Rows()[2]);
        while (!held)
            Sleep(1);
        a.SignOut();
        const View v = a.Now();
        CHECK(v.name.empty() && !v.opened && v.found.page.Rows().empty() && !v.videos.loading);
        hold = false;
        CHECK(Until(a, [](const View&) { return Revoked() == "acc3 "; }));
        CHECK(a.Now().videos.page.Rows().empty() && !a.Now().videos.done && !a.Now().found.done && !fs::exists(file));
    }
    onAskFree = nullptr;
    // it ran out meanwhile: renewed once; refused: not connected, and why
    Reset();
    Save(file, Kept);
    {
        player::Account a(source, file);
        a.Look();
        CHECK(Until(a, Listed));
        Say(Channels, "401 {}"), Say(Validate, "401 {}"), Say(Token, Renewed);
        onAsk = [](const Request& r) { if (r.url.ends_with("/token")) replies[Validate] = Good[Validate], replies[Channels] = Good[Channels]; };
        a.Find("dota");
        CHECK(Until(a, Found) && a.Now().found.page.Rows().size() == 5 && Load(file).access == "acc2" && Count("/token") == 1);
        onAsk = nullptr;
        Say(Past, "401 {}"), Say(Validate, "401 {}"), Say(Token, R"(400 {"message":"Invalid refresh token"})");
        a.Open(a.Now().found.page.Rows()[2]);
        CHECK(Until(a, [](const View& v) { return v.name.empty() && v.problem.starts_with("Twitch ended"); }));
        CHECK(!a.Now().opened && a.Now().found.page.Rows().empty() && !fs::exists(file));
    }
}

// Sign out while the key is being renewed: neither the old nor the new one stays, whatever comes next
void Races(const fs::path& file)
{
    for (const int next : { 0, 1, 2 }) // nothing, connect and cancel, close the player
    {
        Reset();
        Save(file, Kept);
        Say(Validate, "401 {}");
        Say(Token, Renewed);
        std::atomic<bool> asking { false }, answer { false };
        onAskFree = [&](const Request& r) {
            if (r.url.ends_with("/token") && r.form.find("refresh_token=ref3") != std::string::npos)
                for (asking = true; !answer;)
                    Sleep(1);
        };
        {
            player::Account a(source, file);
            a.Look();
            while (!asking)
                Sleep(1);
            a.SignOut();
            CHECK(!fs::exists(file) && a.Now().name.empty());
            if (next == 1)
                a.Connect(), a.Cancel();
            std::thread later([&] { Sleep(100), answer = true; });
            if (next != 2)
                CHECK(Until(a, [](const View&) { const std::string r = Revoked(); return r.find("acc2") != std::string::npos && r.find("acc3") != std::string::npos; }));
            if (next == 2)
            {
                later.detach();
            }
            else
                later.join();
        }
        CHECK(!fs::exists(file));
    }
    onAskFree = nullptr;

    // closed while it is renewed: the new key is in the file
    Reset();
    Save(file, Kept);
    Say(Validate, "401 {}");
    Say(Token, Renewed);
    std::atomic<bool> asking { false };
    onAskFree = [&](const Request& r) { if (r.url.ends_with("/token")) asking = true, Sleep(1500); };
    {
        player::Account a(source, file);
        a.Look();
        while (!asking)
            Sleep(1);
    }
    onAskFree = nullptr;
    CHECK(Load(file).refresh == "ref2");

    // two players: one renews, the other takes the new key from the file; one signs out, the other does not bring it back
    Reset();
    Save(file, Kept);
    {
        player::Account a(source, file), b(source, file);
        Say(Validate, "401 {}");
        Say(Token, Renewed);
        onAsk = [](const Request& r) { if (r.url.ends_with("/token")) replies[Validate] = Good[Validate], replies[Token] = R"(400 {"message":"Invalid refresh token"})"; };
        a.Look();
        CHECK(Until(a, Listed));
        b.Look();
        CHECK(Until(b, Listed) && b.Now().name == "some_one" && Load(file).access == "acc2" && Count("/token") == 1);
    }
    {
        player::Account a(source, file), b(source, file);
        a.SignOut();
        b.Look();
        CHECK(Until(b, [](const View& v) { return v.name.empty(); }) && !fs::exists(file));
    }
    // one renews but cannot save, the other signs out: closing the first does not bring the key back
    Reset();
    Save(file, Kept);
    {
        player::Account a(source, file), b(source, file);
        Say(Validate, "401 {}");
        Say(Token, Renewed);
        onAsk = [](const Request& r) { if (r.url.ends_with("/token")) replies[Validate] = Good[Validate]; };
        SetFileAttributesW(file.c_str(), FILE_ATTRIBUTE_READONLY);
        b.Look();
        CHECK(Until(b, [](const View& v) { return !v.loading; }) && Load(file).access == "acc3");
        SetFileAttributesW(file.c_str(), FILE_ATTRIBUTE_NORMAL);
        a.SignOut();
        CHECK(!fs::exists(file));
    }
    CHECK(!fs::exists(file));
}

// A key goes to its own servers only. nobody.invalid: a name no server ever has, so nothing gets a request even without the check
void OwnHost()
{
    CHECK(GetsKey("https://id.twitch.tv/oauth2/token") && GetsKey("https://api.twitch.tv/helix/videos?id=1") && GetsKey("https://API.twitch.tv:443/x"));
    for (const char* url : { "http://api.twitch.tv/x", "https://api.twitch.tv", "https://api.twitch.tv.example.org/x", "https://example.org/api.twitch.tv/", "https://api.twitch.tv@example.org/x", "https://example.org\\@api.twitch.tv/x", "https://notapi.twitch.tv/x", "https://www.twitch.tv/x", "https://nobody.invalid/", "" })
        CHECK(!GetsKey(url));
    bool refused = false;
    try
    {
        Http({ "https://nobody.invalid/", "notakey", "" }, "x", go);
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

// twitch_test net: that the requests reach Twitch and its answers come back, with a registration that does not exist
int Net()
{
    const Service real { Http, "f5lowplayertestnotaclient" };
    const Answer code = Http({ "https://id.twitch.tv/oauth2/device", "", "client_id=f5lowplayertestnotaclient&scopes=user%3Aread%3Afollows" }, real.clientId, go);
    printf("device: %d %s\n", code.status, code.body.c_str());
    const Answer valid = Http({ "https://id.twitch.tv/oauth2/validate", "notakey", "" }, real.clientId, go);
    printf("validate: %d %s\n", valid.status, valid.body.c_str());
    const Answer live = Http({ "https://api.twitch.tv/helix/streams/followed?user_id=1", "notakey", "" }, real.clientId, go);
    printf("followed: %d %s\n", live.status, live.body.c_str());
    CHECK(code.status == 400 && valid.status == 401 && live.status == 401);
    printf("Begin: %s\n", Why([&] { real.Begin(go); }).c_str());
    return Report("twitch_test net");
}

int main(int argc, char** argv)
{
    if (argc > 1 && std::string(argv[1]) == "net")
        return Net();
    const fs::path folder = fs::temp_directory_path() / (L"f5low_twitch_test_" + std::to_wstring(GetCurrentProcessId()));
    fs::create_directories(folder);
    OwnHost();
    Begin();
    Asking();
    Checking();
    Searching();
    Pages();
    Files(folder / L"key");
    SignIn(folder / L"twitch.key");
    Later(folder / L"twitch.key");
    TooMuch(folder / L"twitch.key");
    Finding(folder / L"twitch.key");
    Races(folder / L"twitch.key");
    std::error_code none;
    fs::remove(folder / L"twitch.key", none);
    fs::remove(folder, none); // empty now
    return Report("twitch_test");
}
