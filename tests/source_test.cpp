// What the player asks a source of videos, and what it lets through of the answers (src/player/Source.h): a made-up one that
// means no good, on the player's own worker threads. No internet.
#include "check.h"
#include "made_up_source.h"
#include "player/Account.h"
#include "player/Links.h"

namespace
{
using player::Links;
const std::string Site = made_up::Site;
const std::string Shown = "<button data-cmd=\"close\">{{x}}</button> &"; // of made_up::Hostile

player::Source Everything() // as Local: what no other claims
{
    player::Source s;
    s.name = "Local";
    s.claims = [](const std::string&) { return true; };
    return s;
}

std::optional<Links::News> Wait(Links& links)
{
    for (int k = 0; k < 3000; ++k, Sleep(1))
        if (auto news = links.Take(); news && news->done)
            return news;
    return {};
}

void Claims()
{
    const std::vector<player::Source> sources { Everything(), made_up::Source() };
    CHECK(player::ClaimedBy(sources, Site + "film")->id == made_up::Id && player::ClaimedBy(sources, "D:\\made-up.example\\film.mkv")->id == player::SourceLocal);
    CHECK(player::ClaimedBy(sources, "https://made-up.example.evil.org/x")->id == player::SourceLocal);
    CHECK(player::ById(sources, made_up::Id)->name == "Made-up" && !player::ById(sources, player::SourceCrunchyroll));
}

void Texts()
{
    CHECK(player::CleanTitle(made_up::Hostile) == Shown && player::CleanTitle(Shown) == Shown);
    CHECK(player::CleanTitle(std::string(100000, 'x')).size() == 200 && player::CleanTitle("\xC3").size() < 4);
}

void Pages()
{
    player::LinkBackend backend {};
    backend.sources = { Everything(), made_up::Source() };
    Links links(backend, L"x");
    const auto open = [&](const std::string& id) {
        links.Start(Links::Job::List, id, {}, made_up::Id);
        const auto news = Wait(links);
        CHECK(news.has_value());
        return news.value_or(Links::News {});
    };
    const Links::News first = open("");
    CHECK(first.error.empty() && first.rows.size() == 2); // the odd ones are left out
    if (first.rows.size() == 2)
    {
        CHECK(first.rows[0].id == Site + "film" && first.rows[0].title.starts_with(Shown) && first.rows[0].title.size() <= 200 && first.rows[0].detail == Shown && first.rows[0].duration == 0);
        CHECK(first.rows[1].opens && first.rows[1].id == "shelf" && first.rows[1].head == Shown && first.rows[1].none == "Nothinghere" && first.rows[1].duration == 0);
    }
    CHECK(open("many").rows.size() == youtube::kPlaylist);
    CHECK(open("shelf").rows.empty() && open("shelf").error.empty());
    CHECK(!open("key").error.empty());
    const std::string broken = open("broken").error;
    CHECK(!broken.empty() && broken.find("SECRET") == std::string::npos);

    links.Start(Links::Job::List, "never", {}, made_up::Id);
    Sleep(50);
    CHECK(!links.Take());
    CHECK(open("").rows.size() == 2); // the next one ends it
    links.Start(Links::Job::List, "", {}, player::SourceCrunchyroll); // there is none
    const auto none = Wait(links);
    CHECK(none && !none->error.empty() && none->rows.empty());
}

void Playing()
{
    player::LinkBackend backend {};
    backend.sources = { Everything(), made_up::Source() };
    {
        Links links(backend, L"x");
        const auto resolve = [&](const char* what) {
            links.Start(Links::Job::Resolve, Site + what);
            const auto news = Wait(links);
            CHECK(news.has_value());
            return news.value_or(Links::News {});
        };
        const Links::News film = resolve("film");
        CHECK(film.error.empty() && film.refused.empty() && film.video.title == Shown && film.video.qualities.size() == 1);
        const Links::News refused = resolve("refused");
        CHECK(refused.error.empty() && refused.refused == "Playing this is not set up yet." && refused.video.qualities.empty());
        for (const char* odd : { "file", "odd", "broken" }) // a file of this computer, a list of another site's
        {
            const Links::News news = resolve(odd);
            CHECK(!news.error.empty() && news.error.find("SECRET") == std::string::npos && news.video.qualities.empty());
        }
        links.Start(Links::Job::Resolve, Site + "never");
        Sleep(50);
        links.Cancel();
        Sleep(50);
        CHECK(!links.Take());
        CHECK(resolve("film").video.title == Shown); // the worker is free again
        links.Start(Links::Job::Resolve, Site + "never");
        Sleep(50);
    }
    // closed while it runs: gone at once
    const ULONGLONG from = GetTickCount64();
    {
        Links links(backend, L"x");
        links.Start(Links::Job::Resolve, Site + "never");
        Sleep(50);
    }
    CHECK(GetTickCount64() - from < 500);
}

template <typename Test> bool Until(player::Account& a, Test test)
{
    for (int k = 0; k < 800; ++k, Sleep(10))
        if (test(a.Now()))
            return true;
    return false;
}

void Signing()
{
    namespace fs = std::filesystem;
    using made_up::Way;
    using View = player::Account::View;
    const fs::path file = fs::temp_directory_path() / (L"f5low_source_test_" + std::to_wstring(GetCurrentProcessId()) + L".key");
    {
        player::Account a(made_up::Source(), file);
        CHECK(a.Now().offered && a.Now().name.empty());
        for (const Way way : { Way::Broken, Way::OddPage, Way::OddCode, Way::No, Way::NoName })
        {
            made_up::way = way;
            a.Connect();
            CHECK(Until(a, [](const View& v) { return v.ended; }));
            const View v = a.Now();
            CHECK(v.name.empty() && v.code.empty() && !v.problem.empty() && v.problem.find("SECRET") == std::string::npos && !fs::exists(file));
            CHECK(v.page.find("file:") == std::string::npos); // the browser is never sent there
        }
        a.Cancel();
        made_up::way = Way::Works;
        a.Connect();
        CHECK(Until(a, [](const View& v) { return v.listed && !v.loading; }));
        CHECK(a.Now().name == Shown && a.Now().live.size() == 2 && fs::exists(file));
        a.Find("never");
        Sleep(50);
        CHECK(a.Now().found.loading);
        a.Stop();
        CHECK(!a.Now().found.loading && !a.Now().found.done);
        a.Open(a.Now().live.back());
        CHECK(a.Now().opened && Until(a, [](const View& v) { return v.videos.done; }) && a.Now().videos.rows.empty() && a.Now().videos.problem.empty());
        a.Find("never");
    } // closed while it searches
    CHECK(player::Load(file).login == Shown);
    CHECK(player::Delete(file) && !fs::exists(file));
}
} // namespace

int main()
{
    Claims();
    Texts();
    Pages();
    Playing();
    Signing();
    return Report("source_test");
}
