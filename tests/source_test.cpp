// What the player asks a source of videos, and what it lets through of the answers (src/player/Source.h): a made-up one that
// means no good, on the player's own worker threads. No internet.
#include "check.h"
#include "made_up_source.h"
#include "player/Account.h"
#include "player/Links.h"
#include "player/Sources.h"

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

// The four the player comes with: what is whose, and what each needs before it is asked
void Shipped()
{
    using player::Readiness;
    static bool installed;
    installed = false;
    const player::AddOnCalls addOn { [](const std::filesystem::path&) { return youtube::AddOn { .installed = installed }; },
                                     [](const std::filesystem::path&, const std::string& link, const youtube::Decodes&, const std::atomic<bool>&) {
                                         youtube::Video v;
                                         v.link = link;
                                         return v;
                                     },
                                     [](const std::filesystem::path&, const std::string& key, const std::atomic<bool>&) {
                                         return std::vector<youtube::Found> { { youtube::WatchLink("abcdefghij1"), key, "c", 5, false } };
                                     } };
    const std::vector<player::Source> sources { player::LocalSource(addOn), player::YouTubeSource(addOn), player::TwitchSource(addOn, { nullptr, "us" }), player::CrunchyrollSource({}, nullptr) };
    const player::Source &local = sources[0], &you = sources[1], &twitch = sources[2];
    const std::string file = "D:\\Videos\\youtube.com.mkv", other = "https://example.org/v/1", direct = "https://example.org/v.mp4";
    const std::string video = "https://www.youtube.com/watch?v=abcdefghij1", channel = "https://www.twitch.tv/some_name";
    for (const auto& [link, id] : { std::pair(file, player::SourceLocal), { other, player::SourceLocal }, { video, player::SourceYouTube }, { channel, player::SourceTwitch }, { "https://clips.twitch.tv/abcd", player::SourceTwitch }, { "https://www.crunchyroll.com/watch/GEP1", player::SourceCrunchyroll }, { "https://www.crunchyroll.com.evil.org/watch/GEP1", player::SourceLocal } })
        CHECK(player::ClaimedBy(sources, link)->id == id);
    CHECK(local.ready("x", file).state == Readiness::Ready && local.ready("x", direct).state == Readiness::Ready && local.ready("x", other).state == Readiness::NeedsAddOn);
    CHECK(you.ready("x", video).state == Readiness::NeedsAddOn && you.ready("x", "scats").state == Readiness::NeedsAddOn);
    CHECK(twitch.ready("x", channel).state == Readiness::NeedsAddOn && twitch.ready("x", "").state == Readiness::NeedsSignIn);
    installed = true;
    CHECK(local.ready("x", other).state == Readiness::Ready && you.ready("x", video).state == Readiness::Ready && twitch.ready("x", channel).state == Readiness::Ready);
    const Readiness none = player::TwitchSource(addOn, { nullptr, "" }).ready("x", "");
    CHECK(none.state == Readiness::CannotWork && !none.why.empty());
    // what the window says then: Twitch links still play. As any link, with nobody signed in
    CHECK(player::TwitchSource(addOn, { nullptr, "" }).ready("x", channel).state == Readiness::Ready);
    const Readiness file4 = sources[3].ready("x", ""); // no registration in no folder
    CHECK(file4.state == Readiness::CannotWork && !file4.why.empty());
    CHECK(!local.signIn.begin && !you.signIn.begin && twitch.signIn.begin);

    const std::atomic<bool> go { false };
    const player::Resolved played = local.resolve("x", file, {}, go);
    CHECK(played.video.qualities.size() == 1 && played.video.qualities[0].source.video == file && !played.video.qualities[0].source.network);
    CHECK(local.resolve("x", other, {}, go).video.link == other);
    const player::Page results = you.open("x", "scats", {}, go);
    const std::vector<player::Row> found = results.Rows();
    CHECK(results.sections.size() == 1 && results.sections[0].as == player::AsGrid && !results.sections[0].none.empty() && you.open("x", "cx", {}, go).sections[0].none != results.sections[0].none);
    CHECK(player::Checked(you, results).Rows()[0].picture == video); // a video's own, and only YouTube's
    CHECK(player::Checked(twitch, std::vector<player::Row> { { .id = channel, .picture = video } })[0].picture.empty());
    CHECK(found.size() == 1 && found[0].id == video && found[0].picture == video && found[0].title == "scats" && found[0].detail == "c" && !found[0].opens);
    bool wants = false;
    try
    {
        twitch.open("x", "", {}, go);
    }
    catch (const player::NeedsSignIn&)
    {
        wants = true;
    }
    CHECK(wants);
}

void Texts()
{
    CHECK(player::CleanTitle(made_up::Hostile) == Shown && player::CleanTitle(Shown) == Shown);
    CHECK(player::CleanTitle(std::string(100000, 'x')).size() == 200 && player::CleanTitle("\xC3").size() < 4);
}

// What only a page about one show has, and how far a video was watched
void About()
{
    const player::Source source = made_up::Source();
    const auto page = [&](const std::string& picture) {
        return player::Checked(source, player::Page { .line = made_up::Hostile + std::string(100000, 'x'), .text = made_up::Hostile + std::string(100000, 'x'), .picture = picture,
                                                      .sections = { { .as = player::AsTallGrid }, { .as = player::AsTallGrid + 1 } } });
    };
    const player::Page good = page("https://pictures.made-up.example/a.jpg");
    CHECK(good.About() && good.line.starts_with(Shown) && good.line.size() <= 300 && good.text.starts_with(Shown) && good.text.size() > 300 && good.text.size() <= 600);
    CHECK(good.picture == "https://pictures.made-up.example/a.jpg" && page("https://evil.example/a.jpg").picture.empty() && page("file:///C:/a.jpg").picture.empty());
    CHECK(good.sections[0].as == player::AsTallGrid && good.sections[1].as == player::AsList);
    CHECK(!player::Page {}.About());
    const std::string told = "Look at https://evil.example/a?key=SECRET now"; // an address is in none of the words around the rows
    const player::Page told_ = player::Checked(source, player::Page { .head = told, .line = told, .text = told, .sections = { { .head = told, .hint = told, .none = told } } });
    for (const std::string& words : { told_.head, told_.line, told_.text, told_.sections[0].head, told_.sections[0].hint, told_.sections[0].none })
        CHECK(words.find("evil") == std::string::npos && words.find("SECRET") == std::string::npos);
    const double inf = std::numeric_limits<double>::infinity(), nan = std::numeric_limits<double>::quiet_NaN();
    for (const auto& [said, kept] : { std::pair(0.25, 0.25), { 0.0, 0.0 }, { 7.0, 1.0 }, { inf, 1.0 }, { -3.0, -1.0 }, { -inf, -1.0 }, { nan, -1.0 } })
        CHECK(player::Checked(source, std::vector<player::Row> { { .id = Site + "film", .watched = said } })[0].watched == kept);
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
    const std::vector<player::Row> rows = first.page.Rows();
    CHECK(first.error.empty() && rows.size() == 2 && first.page.sections[0].none == "Nothinghere"); // the odd ones are left out
    if (rows.size() == 2)
    {
        CHECK(rows[0].id == Site + "film" && rows[0].title.starts_with(Shown) && rows[0].title.size() <= 200 && rows[0].detail == Shown && rows[0].duration == 0);
        CHECK(rows[1].opens && rows[1].id == "shelf" && rows[1].head == Shown && rows[1].duration == 0);
    }
    CHECK(open("many").page.Rows().size() == youtube::kPlaylist);
    CHECK(open("shelf").page.Rows().empty() && open("shelf").error.empty());
    const player::Page many = open("sections").page;
    CHECK(many.sections.size() == player::MostSections && many.Rows().size() == player::MostRows && many.head == Shown);
    if (many.sections.size() > 1)
    {
        const player::Section &worst = many.sections[0], &next = many.sections[1];
        CHECK(worst.as == player::AsList && worst.head.starts_with(Shown) && worst.head.size() <= 300 && worst.hint == Shown && worst.none == Shown);
        CHECK(next.as == player::AsList && next.head == "<h2 id=\"evil\">" && next.rows.size() == 100); // text: the window shows it as such
    }
    const player::Page feed = open("feed").page;
    CHECK(feed.sections.size() == 3 && feed.sections[0].as == player::AsPosters && feed.sections[1].rows.empty() && feed.sections[1].none == "Nothing old." && feed.sections[2].as == player::AsPictureList);
    const std::vector<player::Row> seen = open("pictures").page.Rows();
    CHECK(seen.size() == 11 && seen[0].picture == "https://pictures.made-up.example/a.jpg");
    for (size_t k = 1; k < seen.size(); ++k)
        CHECK(seen[k].picture.empty()); // from elsewhere: the row stays, without it
    CHECK(!open("key").error.empty());
    const std::string broken = open("broken").error;
    CHECK(!broken.empty() && broken.find("SECRET") == std::string::npos);

    links.Start(Links::Job::List, "never", {}, made_up::Id);
    Sleep(50);
    CHECK(!links.Take());
    CHECK(open("").page.Rows().size() == 2); // the next one ends it
    links.Start(Links::Job::List, "", {}, player::SourceCrunchyroll); // there is none
    const auto none = Wait(links);
    CHECK(none && !none->error.empty() && none->page.Rows().empty());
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
        CHECK(a.Now().name == Shown && a.Now().live.Rows().size() == 2 && fs::exists(file));
        a.Find("never");
        Sleep(50);
        CHECK(a.Now().found.loading);
        a.Stop();
        CHECK(!a.Now().found.loading && !a.Now().found.done);
        a.Open(a.Now().live.Rows().back());
        CHECK(a.Now().opened && Until(a, [](const View& v) { return v.videos.done; }) && a.Now().videos.page.Rows().empty() && a.Now().videos.problem.empty());
        a.Find("never");
    } // closed while it searches
    CHECK(player::Load(file).login == Shown);
    CHECK(player::Delete(file) && !fs::exists(file));
}
// The end with two connections: none begins to renew its key because the other one is waited for
void Leaving()
{
    namespace fs = std::filesystem;
    wchar_t temp[MAX_PATH] {};
    GetTempPathW(MAX_PATH, temp);
    static std::atomic<int> renewals;
    static std::atomic<bool> renewing;
    renewals = 0, renewing = false;
    const auto connection = [&](const char* name, DWORD looks) {
        player::Source s = made_up::Source();
        s.name = name;
        s.signIn.validate = [looks](player::Key&, const std::atomic<bool>&) { return Sleep(looks), false; };
        s.signIn.renew = [](player::Key&, const std::atomic<bool>&) { return ++renewals, renewing = true, Sleep(1000), false; };
        const fs::path file = fs::path(temp) / (L"f5p_leave_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(looks));
        player::Save(file, { "accSECRET", "refSECRET", "somebody", "1" }, name);
        return std::pair { std::make_unique<player::Account>(s, file), file };
    };
    auto [first, one] = connection("First", 1);
    auto [second, other] = connection("Second", 600);
    first->Look();
    for (int k = 0; k < 200 && !renewing; ++k)
        Sleep(5);
    second->Look();
    Sleep(50);
    first->Leave(), second->Leave();
    first.reset(), second.reset();
    CHECK(renewals == 1);
    std::error_code ignored;
    fs::remove(one, ignored), fs::remove(other, ignored);
}

// A list that failed is asked for again at once if the user wants it, and else not
void Again()
{
    namespace fs = std::filesystem;
    static std::atomic<int> asked;
    asked = 0;
    wchar_t temp[MAX_PATH] {};
    GetTempPathW(MAX_PATH, temp);
    const fs::path file = fs::path(temp) / (L"f5p_again_" + std::to_wstring(GetCurrentProcessId()));
    player::Save(file, { "accSECRET", "refSECRET", "somebody", "1" }, "Made-up");
    player::Source s = made_up::Source();
    s.recents = "watched";
    s.open = [](const fs::path&, const std::string& id, const player::Key&, const std::atomic<bool>&) -> player::Page {
        if (++asked <= 2)
            throw std::runtime_error("It did not answer.");
        return { .sections = { { .rows = { { .id = "shelf", .title = id, .opens = true } } } } };
    };
    {
        player::Account a(s, file);
        a.Look();
        CHECK(a.Now().loading && a.Now().recents.loading);
        CHECK(Until(a, [](const player::Account::View& v) { return !v.loading; }) && asked == 2 && a.Now().problem == "It did not answer." && a.Now().recents.problem == "It did not answer.");
        CHECK(!a.Now().recents.loading);
        a.Look();
        CHECK(!a.Now().loading);
        a.Look(true);
        CHECK(a.Now().loading && a.Now().recents.loading);
        CHECK(Until(a, [](const player::Account::View& v) { return !v.loading; }) && asked == 4 && a.Now().problem.empty() && a.Now().recents.problem.empty() && a.Now().live.Rows().size() == 1);
        a.Look();
        CHECK(!a.Now().loading);
    }
    player::Delete(file);
}

// Pictures are asked for near what is on screen only: those that show first
void NearPictures()
{
    std::vector<player::Row> rows(1000);
    for (size_t k = 0; k < rows.size(); ++k)
        rows[k].picture = std::to_string(k);
    const std::vector<std::string> at = player::PicturesAt(rows, 100, 120);
    CHECK(at.size() == 60 && at[0] == "100" && at[19] == "119" && at[20] == "120" && at[39] == "139" && at[40] == "99" && at.back() == "80");
    CHECK(player::PicturesAt(rows, 0, 0).empty() && player::PicturesAt({}, 0, 20).empty());
    CHECK(player::PicturesAt(rows, 998, 5000).front() == "998" && player::PicturesAt(rows, 5000, 6000).empty() && player::PicturesAt(rows, -5, 2).front() == "0");
    for (player::Row& r : rows)
        r.picture = "one";
    rows[3].picture.clear();
    CHECK(player::PicturesAt(rows, 0, 20) == std::vector<std::string> { "one" });
}
} // namespace

int main()
{
    Claims();
    Shipped();
    Texts();
    About();
    Pages();
    Playing();
    Signing();
    Leaving();
    Again();
    NearPictures();
    return Report("source_test");
}
