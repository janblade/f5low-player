#pragma once
// A source that does not exist and means no good, for the tests of what the player lets through (tests/source_test.cpp, and
// f5player_fake: tests/player_links.py source). Its links: https://made-up.example/ and never, refused, nowhere, file, odd, film
#include "player/Source.h"

#include <windows.h>

namespace made_up
{
inline constexpr const char* Site = "https://made-up.example/";
inline constexpr const char* Hostile = "<button data-cmd=\"close\">{{x}}</button>\n\t\x01\xE2\x80\xAE &";
inline constexpr int Id = player::Sources; // a fifth one

inline void Never(const std::atomic<bool>& cancel)
{
    while (!cancel)
        Sleep(10);
    throw youtube::Cancelled();
}

inline player::Page Open(const std::filesystem::path&, const std::string& id, const player::Key& key, const std::atomic<bool>& cancel)
{
    using player::Page, player::Row, player::Section;
    if (id == "never" || id == "snever")
        Never(cancel);
    if (id == "key" && key.access.empty())
        throw player::NeedsSignIn();
    if (id == "broken")
        throw std::runtime_error("no https://made-up.example/?key=SECRET");
    std::vector<Row> rows;
    if (id == "many")
        for (int k = 0; k < 10000; ++k)
            rows.push_back({ .id = Site + std::to_string(k), .title = "x" });
    if (id == "sections") // ten thousand of them, with more rows than anybody needs
    {
        Page page { .head = Hostile, .sections = std::vector<Section>(10000, Section { .rows = std::vector<Row>(100, Row { .id = std::string(Site) + "film", .title = "x" }) }) };
        page.sections[0] = { .as = 77, .head = Hostile + std::string(100000, 'x'), .hint = Hostile, .none = Hostile };
        page.sections[1].as = -1, page.sections[1].head = "<h2 id=\"evil\">";
        return page;
    }
    if (id == "feed") // several named rows, as a service's front page has them
        return { .sections = { { .as = player::AsPosters, .head = "New", .rows = { { .id = "shelf", .title = "A", .opens = true } } },
                               { .as = player::AsPosters, .head = "Old", .none = "Nothing old." },
                               { .as = player::AsPictureList, .head = "Parts", .rows = { { .id = std::string(Site) + "film", .title = "B" } } } } };
    if (id == "pictures")
    {
        for (const char* picture : { "https://pictures.made-up.example/a.jpg", "https://evil.example/a.jpg", "http://pictures.made-up.example/a.jpg", "https://pictures.made-up.example.evil.org/a.jpg",
                                     "https://pictures.made-up.example@evil.example/a.jpg", "https://pictures.made-up.example:8080/a.jpg", "https://x.pictures.made-up.example/a.jpg", "file:///C:/a.jpg",
                                     "C:\\a.jpg", "https://www.youtube.com/watch?v=abcdefghij1", "https://pictures.made-up.example/a b" })
            rows.push_back({ .id = std::string(Site) + "film", .title = "x", .picture = picture });
        return { .sections = { { .rows = rows } } };
    }
    if (!id.empty())
        return { .sections = { { .rows = rows } } };
    const std::string site = Site;
    rows.push_back({ .id = site + "film", .title = Hostile + std::string(100000, 'x'), .detail = Hostile, .duration = -1 });
    rows.push_back({ .id = "shelf", .title = "A shelf", .duration = 1e300, .opens = true, .head = Hostile });
    for (const char* odd : { "", "C:\\Windows\\win.ini", "file:///C:/x.mp4", "https://example.org/x", "http://made-up.example/film", "https://192.168.1.1/x", "https://made-up.example/a b", "javascript:x" })
        rows.push_back({ .id = odd, .title = "not its own to play" });
    for (const std::string& odd : { std::string(), std::string("a\nb"), std::string(5000, 'x') })
        rows.push_back({ .id = odd, .title = "no page", .opens = true });
    return { .sections = { { .none = "Nothing\nhere", .rows = rows } } };
}

inline player::Resolved Resolve(const std::filesystem::path&, const std::string& link, const youtube::Decodes&, const std::atomic<bool>& cancel)
{
    const std::string what = link.substr(link.rfind('/') + 1);
    if (what == "never")
        Never(cancel);
    if (what == "broken")
        throw std::runtime_error("no https://made-up.example/?key=SECRET");
    player::Resolved r;
    if (what == "refused")
    {
        r.refused = "Playing this is not set up yet.\n\x02";
        return r;
    }
    r.video.link = link;
    r.video.title = Hostile;
    r.video.duration = 60;
    youtube::Quality q;
    q.width = 1280, q.height = 720, q.fps = 30, q.codec = "AV1";
    q.source = { "https://made-up.example/stream?sig=SECRET&fake:fps=30,size=1280x720,dur=60", "", "fake agent", true, 60 };
    if (what == "file") // of this computer
        q.source = { "C:\\Windows\\win.ini" };
    if (what == "odd")
        r.list = { { .id = "https://example.org/x", .title = "x" } };
    r.video.qualities.push_back(q);
    return r;
}

// How its sign-in goes: what the test sets before it connects
enum class Way { Broken, OddPage, OddCode, No, NoName, Works };
inline std::atomic<Way> way { Way::Works };

inline player::SignIn SignIn()
{
    using player::Code, player::Key, player::Said;
    player::SignIn s;
    s.begin = [](const std::atomic<bool>&) -> Code {
        if (way == Way::Broken)
            throw std::runtime_error("no https://made-up.example/?key=SECRET");
        return { "devSECRET", way == Way::OddCode ? Hostile : "ABCD", way == Way::OddPage ? "file:///C:/Windows/System32/calc.exe" : "https://made-up.example/activate", 60, 0 };
    };
    s.ask = [](const Code&, Key& key, const std::atomic<bool>&) {
        if (way == Way::No)
            return Said::No;
        key.access = "accSECRET", key.refresh = "refSECRET";
        return Said::Yes;
    };
    s.validate = [](Key& key, const std::atomic<bool>&) {
        key.login = way == Way::NoName ? "\n\x01" : Hostile, key.id = "1";
        return true;
    };
    s.renew = [](Key&, const std::atomic<bool>&) { return false; };
    s.revoke = [](const Key&, const std::atomic<bool>&) {};
    return s;
}

inline player::Source Source()
{
    player::Source s;
    s.id = Id;
    s.name = "Made-up";
    s.claims = [](const std::string& link) { return link.starts_with(Site); };
    s.ready = [](const std::filesystem::path&, const std::string& id) -> player::Readiness {
        if (id.ends_with("/nowhere"))
            return { player::Readiness::CannotWork, "This cannot work on this PC.\n" };
        return {};
    };
    s.open = Open;
    s.resolve = Resolve;
    s.signIn = SignIn();
    s.pictureHosts = { "pictures.made-up.example" };
    return s;
}
} // namespace made_up
