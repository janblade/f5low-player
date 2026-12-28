// The sign-in at Twitch and the list of followed live channels (src/twitch, src/player/Account.cpp) against a stand-in. No internet.
#include "check.h"
#include "player/Account.h"

#include <windows.h>

#include <algorithm>
#include <fstream>
#include <mutex>

using namespace twitch;
namespace fs = std::filesystem;

namespace
{
const std::atomic<bool> go { false };
std::mutex m;
std::vector<Request> asked;
std::string replies[5]; // device, token, validate, streams, revoke: "<status> <body>", "" = no connection
const char* const Names[] = { "/oauth2/device", "/oauth2/token", "/oauth2/validate", "/helix/streams/followed", "/oauth2/revoke" };
enum { Device, Token, Validate, Streams, Gone };

const std::string Good[] = {
    R"(200 {"device_code":"devSECRET","expires_in":1800,"interval":5,"user_code":"ABCDEFGH","verification_uri":"https://www.twitch.tv/activate?public=true&device-code=ABCDEFGH"})",
    R"(200 {"access_token":"acc1","expires_in":14400,"refresh_token":"ref1","scope":["user:read:follows"],"token_type":"bearer"})",
    R"(200 {"client_id":"us","login":"some_one","scopes":["user:read:follows"],"user_id":"12345","expires_in":14000})",
    R"(200 {"data":[{"user_login":"a_b","user_name":"A B","title":"playing\nchess","type":"live"},{"user_login":"x/../y","user_name":"evil","title":""},{"user_login":"cc","user_name":"","title":""},7]})",
    "200 " };

Answer Fake(const Request& r, const char* clientId, const std::atomic<bool>& cancel)
{
    if (cancel)
        throw youtube::Cancelled();
    std::lock_guard lock(m);
    asked.push_back(r);
    CHECK(std::string(clientId) == "us");
    for (int k = 0; k < 5; ++k)
        if (r.url.find(Names[k]) != std::string::npos)
        {
            if (replies[k].empty())
                throw std::runtime_error("Twitch did not answer. Check the internet connection.");
            return { std::stoi(replies[k]), replies[k].substr(4) };
        }
    CHECK(!"an address nobody expects");
    return {};
}
const Service service { Fake, "us" };

void Reset()
{
    std::lock_guard lock(m);
    asked.clear();
    for (int k = 0; k < 5; ++k)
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
    Say(Token, "500 oops");
    CHECK(service.Ask(c, key, go) == Said::Waiting);
    Say(Token, R"(400 {"status":400,"message":"invalid device code"})");
    CHECK(service.Ask(c, key, go) == Said::No);
    Say(Token, Good[Token]);
    CHECK(service.Ask(c, key, go) == Said::Yes);
    CHECK(key.access == "acc1" && key.refresh == "ref1" && key.login == "some_one" && key.id == "12345");
    // a key that can do more than the card says, or was made for another program, is refused
    for (const char* bad : { R"(200 {"client_id":"us","login":"a","scopes":["user:read:follows","chat:edit"],"user_id":"1"})", R"(200 {"client_id":"us","login":"a","scopes":["chat:edit"],"user_id":"1"})",
                             R"(200 {"client_id":"other","login":"a","scopes":["user:read:follows"],"user_id":"1"})", R"(200 {"client_id":"us","login":"a b","scopes":["user:read:follows"],"user_id":"1"})",
                             R"(200 {"client_id":"us","login":"a","scopes":["user:read:follows"],"user_id":"1&x"})", R"(200 {"client_id":"us","login":"a","user_id":"1"})" })
    {
        Say(Validate, bad);
        CHECK(!Why([&] { service.Ask(c, key, go); }).empty());
    }
}

void Checking()
{
    Reset();
    Key key { "acc0", "ref/0+", "", "" };
    bool changed = true;
    CHECK(service.Check(key, changed, go) && !changed && key.access == "acc0" && key.login == "some_one");
    Say(Validate, "401 {}");
    CHECK(service.Check(key, changed, go) && changed && key.access == "acc1" && key.refresh == "ref1");
    CHECK(asked.back().form == "client_id=us&grant_type=refresh_token&refresh_token=ref%2F0%2B");
    Say(Token, R"(400 {"message":"Invalid refresh token"})");
    CHECK(!service.Check(key, changed, go) && !changed);
    Say(Token, ""); // no connection is not a no
    CHECK(!Why([&] { service.Check(key, changed, go); }).empty());

    const auto live = service.Live(key, go);
    CHECK(live.size() == 2 && live[0].link == "https://www.twitch.tv/a_b" && live[0].title == "A B" && live[0].live && live[1].title == "cc");
    CHECK(live[0].channel.find('\n') == std::string::npos);
    for (const char* bad : { "200 {}", "200 x", "401 {}", "" })
    {
        Say(Streams, bad);
        CHECK(!Why([&] { service.Live(key, go); }).empty());
    }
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
    CHECK(!Why([&] { Save(file.parent_path() / L"no such folder" / L"x", key); }).empty());
}

template <typename Test> bool Until(player::Account& a, Test test)
{
    for (int k = 0; k < 900; ++k, Sleep(10))
        if (test(a.Now()))
            return true;
    return false;
}

void SignIn(const fs::path& file)
{
    using View = player::Account::View;
    Reset();
    {
        player::Account none({ Fake, "" }, file);
        CHECK(!none.Now().offered);
        none.Connect();
        CHECK(!none.Now().signing && Count("") == 0);
    }
    {
        player::Account a(service, file);
        Sleep(50);
        CHECK(a.Now().offered && a.Now().name.empty() && Count("") == 0); // nobody is asked before the user connects
        a.Look();
        CHECK(!a.Now().loading);

        Say(Token, R"(400 {"message":"authorization_pending"})");
        a.Connect();
        CHECK(Until(a, [](const View& v) { return v.code == "ABCDEFGH" && v.signing; }) && a.News());
        a.Cancel();
        CHECK(!a.Now().signing && a.Now().code.empty() && !fs::exists(file));

        Say(Device, "");
        a.Connect();
        CHECK(Until(a, [](const View& v) { return v.ended && v.problem.starts_with("Twitch did not answer") && v.code.empty() && v.signing; }));

        Say(Device, Good[Device]);
        Say(Token, R"(400 {"message":"access_denied"})");
        a.Connect(); // a new code
        CHECK(Until(a, [](const View& v) { return v.ended && v.problem.starts_with("Twitch says no"); }));
        CHECK(!fs::exists(file));

        Say(Token, Good[Token]);
        a.Connect();
        CHECK(Until(a, [](const View& v) { return v.name == "some_one" && !v.signing && v.listed && !v.loading; }));
        CHECK(a.Now().live.size() == 2 && fs::exists(file) && a.Now().code.empty());
        const int before = Count("");
        a.Look(); // within the minute: no new request
        Sleep(50);
        CHECK(Count("") == before);
    }
    {
        // the next run: connected at once, asked only when the search opens; the key is renewed and kept
        player::Account a(service, file);
        const int before = Count("");
        Sleep(50);
        CHECK(a.Now().name == "some_one" && Count("") == before);
        Say(Validate, "401 {}");
        Say(Token, R"(200 {"access_token":"acc2","refresh_token":"ref2"})");
        a.Look();
        CHECK(Until(a, [](const View& v) { return v.listed && !v.loading; }));
        CHECK(Load(file).refresh == "ref2");
        a.SignOut();
        CHECK(a.Now().name.empty() && a.Now().live.empty());
        CHECK(Until(a, [&](const View&) { return Count("/oauth2/revoke") == 1; }));
        CHECK(!fs::exists(file));
        std::lock_guard lock(m);
        CHECK(asked.back().form == "client_id=us&token=acc2");
    }
    {
        // Twitch takes the key no more: said so, and deleted
        Save(file, { "acc3", "ref3", "some_one", "1" });
        player::Account a(service, file);
        Say(Token, R"(400 {"message":"Invalid refresh token"})");
        a.Look();
        CHECK(Until(a, [](const View& v) { return v.name.empty() && v.problem.starts_with("Twitch ended"); }));
        CHECK(!fs::exists(file));
        // without a connection it is kept
        Save(file, { "acc3", "ref3", "some_one", "1" });
    }
    {
        player::Account a(service, file);
        Say(Validate, "");
        a.Look();
        CHECK(Until(a, [](const View& v) { return !v.loading && v.problem.starts_with("Twitch did not answer"); }));
        CHECK(a.Now().name == "some_one" && fs::exists(file));
    }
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
    CHECK(!Why([] { Http({ "https://example.org/", "notakey", "" }, "x", go); }).empty()); // a key goes to Twitch only
    return Report("twitch_test net");
}

int main(int argc, char** argv)
{
    if (argc > 1 && std::string(argv[1]) == "net")
        return Net();
    const fs::path folder = fs::temp_directory_path() / (L"f5low_twitch_test_" + std::to_wstring(GetCurrentProcessId()));
    fs::create_directories(folder);
    Begin();
    Asking();
    Checking();
    Files(folder / L"key");
    SignIn(folder / L"twitch.key");
    std::error_code none;
    fs::remove(folder / L"twitch.key", none);
    fs::remove(folder, none); // empty now
    return Report("twitch_test");
}
