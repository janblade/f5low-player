// The window's decisions without a window: src/player/Logic.
#include "check.h"
#include "made_up_source.h"
#include "player/Drop.h"
#include "player/Folders.h"
#include "player/History.h"
#include "player/Links.h"
#include "player/Sources.h"
#include "player/Logic.h"

#include <shlobj.h>

#include <cmath>
#include <filesystem>
#include <fstream>

using namespace player;

static int SourceOf(const std::string& fileOrLink)
{
    static const std::vector<Source> all { LocalSource({}), YouTubeSource({}), TwitchSource({}, {}) };
    return ClaimedBy(all, fileOrLink)->id;
}

namespace
{
bool Near(double a, double b, double within = 1e-6) { return std::abs(a - b) <= within; }

bool Is(const Rect& r, int x, int y, int w, int h) { return r.x == x && r.y == y && r.width == w && r.height == h; }

void Rects()
{
    CHECK(Is(VideoRect(1920, 1080, 1, 0, 1280, 720), 0, 0, 1280, 720));
    CHECK(Is(VideoRect(1920, 800, 1, 0, 1920, 1080), 0, 140, 1920, 800));
    CHECK(Is(VideoRect(640, 480, 1, 0, 1920, 1080), 240, 0, 1440, 1080));
    // turned a quarter: the sides change places
    CHECK(Is(VideoRect(1920, 1080, 1, 90, 1920, 1080), 656, 0, 608, 1080));
    CHECK(Is(VideoRect(1920, 1080, 1, 270, 1080, 1920), 0, 0, 1080, 1920));
    CHECK(Is(VideoRect(1920, 1080, 1, 180, 1920, 1080), 0, 0, 1920, 1080));
    // DVD: 720x576 with pixels 64/45 wide is 16:9
    CHECK(Is(VideoRect(720, 576, 64.0 / 45, 0, 1920, 1080), 0, 0, 1920, 1080));
    CHECK(Is(VideoRect(1920, 1080, 0, 0, 1920, 1080), 0, 0, 1920, 1080)); // no aspect given
    CHECK(Is(VideoRect(0, 0, 1, 0, 1920, 1080), 0, 0, 0, 0));
    CHECK(Is(VideoRect(1920, 1080, 1, 0, 0, 0), 0, 0, 0, 0));
}

void Multipliers()
{
    {
        using V = std::vector<Choice>;
        CHECK(ChooseGenerator(V { { "tensor", true }, { "intel", true }, { "fsr", false } }, "") == 0);
        CHECK(ChooseGenerator(V { { "tensor", true }, { "intel", true }, { "fsr", false } }, "intel") == 1);
        CHECK(ChooseGenerator(V { { "tensor", false }, { "intel", true }, { "fsr", true } }, "tensor") == 1);
        CHECK(ChooseGenerator(V { { "tensor", true }, { "intel", false }, { "fsr", true } }, "intel") == 0);
        CHECK(ChooseGenerator(V { { "tensor", true, true }, { "intel", true }, { "fsr", true } }, "tensor") == 1);
        CHECK(ChooseGenerator(V { { "tensor", false }, { "intel", true, true }, { "fsr", false } }, "intel") == -1);
        CHECK(ChooseGenerator(V { { "tensor", false }, { "intel", false } }, "intel") == -1);
        CHECK(ChooseGenerator({}, "x") == -1);

        std::string file;
        const auto start = [&](Trouble& t) {
            const std::vector<std::string> ended = t.Read(file);
            t.save = [&](const std::string& data) { file = data; };
            file = t.Write();
            return ended;
        };
        {
            Trouble t; // starts, works, closes
            CHECK(start(t).empty());
            t.Trying("tensor", true);
            CHECK(file == "trying neural\ntrying tensor\n");
            t.Works("tensor");
            t.Trying("tensor", true);
            CHECK(file == "trying neural\n");
            t.Trying("", false);
            CHECK(file.empty());
        }
        {
            Trouble t; // the player ends while it starts
            start(t);
            t.Trying("tensor", false);
        }
        {
            Trouble t;
            CHECK(start(t) == std::vector<std::string> { "tensor" } && t.Failed("tensor"));
            t.Trying("intel", false);
            t.Works("intel");
            t.Trying("", false);
            CHECK(file == "failed tensor\n");
        }
        {
            Trouble t; // remembered, not told again; picked by the user it gets another chance
            CHECK(start(t).empty() && t.Failed("tensor"));
            t.Forgive("tensor");
            CHECK(!t.Failed("tensor") && file.empty());
        }
        {
            Trouble t; // hangs, and is closed as it should
            start(t);
            t.Trying("intel", false);
            t.Hangs("intel");
            t.Trying("intel", false);
            t.Trying("", false);
            CHECK(file == "failed intel\n");
            file.clear();
        }
        {
            Trouble t; // AI upscale comes first and alone; it is only told
            start(t);
            t.Trying("tensor", true, true);
            CHECK(file == "trying ai\n");
            Trouble next;
            CHECK(start(next) == std::vector<std::string> { "ai" } && !next.Failed("ai") && file.empty());
            next.Trying("tensor", false, true);
            next.Works("ai");
            next.Trying("tensor", false, true);
            CHECK(file == "trying tensor\n");
            next.Trying("", false);
            CHECK(file.empty());
        }
        {
            Trouble t; // Neural Rendering is only told; rubbish is skipped
            file = "trying neural\ntrying ../x\n\nfailed\ntrying \nfailed fsr\r\n";
            CHECK(start(t) == std::vector<std::string> { "neural" } && !t.Failed("neural") && !t.Failed("fsr"));
        }
    }
    CHECK(ChooseMultiplier(24, 144, 6, 0) == 6);
    CHECK(ChooseMultiplier(24, 143.86, 6, 0) == 6);
    CHECK(ChooseMultiplier(25, 144, 6, 0) == 5);
    CHECK(ChooseMultiplier(30, 144, 6, 0) == 4);
    CHECK(ChooseMultiplier(24000.0 / 1001, 59.94, 6, 0) == 2);
    CHECK(ChooseMultiplier(30, 59.94, 6, 0) == 2);
    CHECK(ChooseMultiplier(24, 60, 6, 0) == 2);
    CHECK(ChooseMultiplier(60, 60, 6, 0) == 1);
    CHECK(ChooseMultiplier(120, 60, 6, 0) == 1);
    CHECK(ChooseMultiplier(24, 144, 2, 0) == 2);
    CHECK(ChooseMultiplier(24, 144, 6, 3) == 3);
    CHECK(ChooseMultiplier(24, 144, 2, 4) == 2);
    CHECK(ChooseMultiplier(0, 144, 6, 0) == 1);
    CHECK(ChooseMultiplier(24, 0, 6, 0) == 1);
}

void Subtitles()
{
    const std::vector<std::wstring> none, one { L"film" }, other { L"film.en" }, three { L"film.de", L"film", L"film.en" };
    CHECK(DefaultSubtitle(-1, false, 0, none, L"film") == -1);
    CHECK(DefaultSubtitle(-1, false, 2, none, L"film") == -1);
    CHECK(DefaultSubtitle(1, true, 2, one, L"film") == 1);    // the file's default wins
    CHECK(DefaultSubtitle(1, false, 2, one, L"film") == 2);   // a forced one does not
    CHECK(DefaultSubtitle(1, false, 2, other, L"film") == 1); // it stays without a file of the same name
    CHECK(DefaultSubtitle(-1, false, 0, one, L"film") == 0);
    CHECK(DefaultSubtitle(-1, false, 2, other, L"film") == -1);
    CHECK(DefaultSubtitle(-1, false, 2, three, L"film") == 3);
    CHECK(DefaultSubtitle(-1, false, 0, { L"film", L"film" }, L"film") == -1); // .srt and .ass: no one of them
}

void Resume()
{
    CHECK(ResumeAt(29, 3600) == 0);
    CHECK(ResumeAt(30, 3600) == 30);
    CHECK(ResumeAt(3420, 3600) == 3420);
    CHECK(ResumeAt(3421, 3600) == 0);
    CHECK(ResumeAt(100, 0) == 0);
}

// A screen that shows each present `delay` vblanks after the one it was made in.
void Vblanks()
{
    const double period = 1 / 144.0, start = 100;
    VblankTimer t;
    t.SetRefresh(144);
    CHECK(Near(t.Predict(start).time, start + 2 * period)); // nothing known yet
    uint32_t id = 0;
    VblankTimer::Result shown {};
    int wrong = 0, seen = 0;
    for (int v = 0; v < 600; ++v)
    {
        const double now = start + v * period + 0.0004;
        const VblankTimer::Target target = t.Predict(now);
        t.Submitted(++id, now, target);
        const bool known = t.Statistics(id > 2 ? id - 2 : 0, 1000 + v, 1000 + v, start + v * period, shown);
        seen += known;
        if (v > 10)
        {
            wrong += !known || shown.late != 0;
            wrong += target.vblank != 1000 + static_cast<uint64_t>(v) + 2 || !Near(target.time, start + (v + 2) * period, 1e-4);
        }
    }
    CHECK(seen > 590);
    CHECK(wrong == 0);
    CHECK(t.Latency() == 2);
    CHECK(Near(t.Period(), period, 1e-9));
    // twice in one vblank: the second one comes a vblank later
    const double now = start + 600 * period;
    const VblankTimer::Target a = t.Predict(now);
    t.Submitted(++id, now, a);
    CHECK(t.Predict(now).vblank == a.vblank + 1);
    // the wait that ends a little early belongs to the vblank it waits for
    CHECK(t.Predict(start + 610 * period - 0.0002).vblank == t.Predict(start + 610 * period + 0.0002).vblank);
    // statistics that stopped long ago are not believed
    VblankTimer stale;
    stale.SetRefresh(60);
    stale.Statistics(0, 0, 500, 10, shown);
    CHECK(stale.Predict(9).vblank == 0);
    CHECK(Near(stale.Predict(9).time, 9 + 2 / 60.0));
    // the measured rate replaces the nominal one, a wild one does not
    VblankTimer rate;
    rate.SetRefresh(60);
    rate.Statistics(0, 0, 1, 1, shown);
    rate.Statistics(0, 0, 601, 1 + 600 / 59.94, shown);
    CHECK(Near(rate.Period(), 1 / 59.94, 1e-7));
    rate.Statistics(0, 0, 1201, 100, shown);
    CHECK(Near(rate.Period(), 1 / 59.94, 1e-7));
}

void Files()
{
    Settings s;
    s.volume = 0.25f, s.muted = true, s.generator = "FSR", s.multiplier = 2, s.neural = true, s.neuralStrength = 0.5f, s.upscale = UpscaleAi, s.sharpen = SharpenAlways, s.sharpenStrength = 0.75f;
    s.placed = true, s.x = -1900, s.y = 30, s.width = 800, s.height = 600, s.maximised = true;
    const Settings r = ReadSettings(WriteSettings(s));
    CHECK(r.volume == 0.25f && r.muted && r.generator == "FSR" && r.multiplier == 2 && r.neural && r.neuralStrength == 0.5f);
    CHECK(r.upscale == UpscaleAi);
    CHECK(r.sharpen == SharpenAlways && r.sharpenStrength == 0.75f);
    CHECK(r.placed && r.x == -1900 && r.y == 30 && r.width == 800 && r.height == 600 && r.maximised);

    CHECK(ShownSize(1920, 1080, 2560, 1440) == Shown::Enlarged && ShownSize(2560, 1440, 1920, 1080) == Shown::Smaller);
    CHECK(ShownSize(1920, 1080, 1920, 1080) == Shown::Full && ShownSize(1920, 1080, 1919, 1080) == Shown::Full);

    CHECK(Sharpens(SharpenEnlarged, 0.4f, Shown::Enlarged, true) && !Sharpens(SharpenEnlarged, 0.4f, Shown::Full, false));
    CHECK(Sharpens(SharpenAlways, 0.4f, Shown::Smaller, false) && !Sharpens(SharpenAlways, 0.4f, Shown::Full, true));
    CHECK(!Sharpens(SharpenOff, 1, Shown::Enlarged, false) && !Sharpens(SharpenAlways, 0, Shown::Enlarged, false));

    const Settings d;
    for (const char* bad : { "", "\0\1\2", "nonsense\nvolume=0.1\n",
                             "F5Low settings 1\nvolume=7\nmultiplier=99\nstrength=nan\nupscale=2\nsharpen=3\nsharpness=2\nwindow=1 2 3\ngenerator\n=\n" })
    {
        const Settings g = ReadSettings(bad);
        CHECK(g.volume == d.volume && g.multiplier == 0 && g.neuralStrength == 1 && g.upscale == UpscalePlain && g.sharpen == SharpenEnlarged && g.sharpenStrength == 0.4f && !g.placed && g.generator.empty());
    }
    CHECK(ReadSettings("F5Low settings 1\r\nvolume=0.5\r\n").volume == 0.5f);

    // where Home was: the source, and each source's own tab
    Settings h;
    CHECK(h.source == SourceLocal && h.tabs[SourceLocal] == TabRecents && h.tabs[SourceTwitch] == TabRecents);
    h.source = SourceTwitch, h.tabs[SourceLocal] = TabBrowse, h.tabs[SourceTwitch] = TabBrowse;
    const Settings home = ReadSettings(WriteSettings(h));
    CHECK(home.source == SourceTwitch && home.tabs[0] == TabBrowse && home.tabs[1] == TabRecents && home.tabs[2] == TabBrowse && home.tabs[3] == TabRecents);
    for (const char* bad : { "source=4\ntabs=3 0 0 0\n", "source=-1\ntabs=1 1 1\n", "source=1x\ntabs=1 1 1 1 1\n", "source=\ntabs=\n", "source=99999999999\ntabs=1 1 1 9999999999999\n" })
    {
        const Settings g = ReadSettings(std::string("F5Low settings 1\n") + bad);
        CHECK(g.source == SourceLocal && g.tabs[0] == TabRecents && g.tabs[1] == TabRecents && g.tabs[2] == TabRecents && g.tabs[3] == TabRecents);
    }
    const Settings third = ReadSettings("F5Low settings 1\nsource=3\ntabs=0 1 0 2\n"); // of the build that had a Watchlist tab
    CHECK(third.source == SourceCrunchyroll && third.tabs[1] == TabBrowse && third.tabs[3] == TabBrowse);
    CHECK(!ReadSettings("F5Low settings 1\nwindow=0 0 10 10\n").placed);
    CHECK(!ReadSettings("F5Low settings 1\nwindow=0 0 800 600 7\n").placed);

    std::vector<Recent> list;
    for (int k = 0; k < 20; ++k)
        Remember(list, { "C:\\v\\" + std::to_string(k) + ".mkv", "1080p, 24 fps", std::to_string(k) + ".thumb", 40.0 + k, 100 });
    CHECK(list.size() == MaxRecent && list.front().position == 59);
    CHECK(Remember(list, { "C:\\v\\15.mkv", "", "", 1, 100 }).empty()); // moved to the front, nothing dropped
    CHECK(list.size() == MaxRecent && list.front().position == 1);
    CHECK(Remember(list, { "new", "", "", 0, 0 }).size() == 1);
    const std::vector<Recent> back = ReadRecent(WriteRecent(list));
    CHECK(back.size() == list.size() && back[2].path == list[2].path && back[2].position == list[2].position &&
          back[2].thumbnail == list[2].thumbnail);
    CHECK(ReadRecent("junk").empty());
    const auto mixed = ReadRecent("F5Low recent 1\nbroken\nD:\\a.mp4\tx\t1\t\t\nD:\\b.mp4\t-5\t1\t\t\n"
                                  "D:\\c.mp4\t40\t100\td\t..\\..\\x\nD:\\\xc4\x85.mp4\t40\t100\td\t1.thumb\n");
    CHECK(mixed.size() == 2 && mixed[0].thumbnail.empty() && mixed[1].path == "D:\\\xc4\x85.mp4" && mixed[1].thumbnail == "1.thumb");
    const auto odd = ReadRecent("F5Low recent 1\nD:\\a.mp4\tinf\t100\t\t\nD:\\b.mp4\t1\tnan\t\t\nD:\\c.mp4\t1\t2\t\tsettings.txt\n");
    CHECK(odd.size() == 1 && odd[0].thumbnail.empty());
}
// Which tab a source opens on, and what the keys do between its bar, its tabs and what is under them
void HomePlaces()
{
    CHECK(OpensOn(TabRecents, false) == TabRecents && OpensOn(TabBrowse, false) == TabBrowse);
    CHECK(OpensOn(TabRecents, true) == TabBrowse && OpensOn(TabBrowse, true) == TabBrowse); // nothing to go on with

    HomeAt bar { .place = HomePlace::Bar }, tabs { .place = HomePlace::Tabs }, top { .place = HomePlace::View, .top = true }, low { .place = HomePlace::View };
    CHECK(HomeStep(bar, HomeKey::Down) == HomeGo::Tabs && HomeStep(bar, HomeKey::Up) == HomeGo::Stay);
    CHECK(HomeStep(tabs, HomeKey::Down) == HomeGo::View && HomeStep(tabs, HomeKey::Up) == HomeGo::Bar);
    CHECK(HomeStep(top, HomeKey::Up) == HomeGo::Tabs && HomeStep(top, HomeKey::Down) == HomeGo::Move);
    CHECK(HomeStep(low, HomeKey::Up) == HomeGo::Move && HomeStep(low, HomeKey::Down) == HomeGo::Move);
    CHECK(HomeStep({ .place = HomePlace::None }, HomeKey::Down) == HomeGo::View && HomeStep({ .place = HomePlace::None }, HomeKey::Up) == HomeGo::Bar);
    bar.hasTabs = top.hasTabs = false; // a source that cannot work here has none
    CHECK(HomeStep(bar, HomeKey::Down) == HomeGo::View && HomeStep(top, HomeKey::Up) == HomeGo::Bar);

    CHECK(HomeStep(low, HomeKey::Escape) == HomeGo::Stay && HomeStep(tabs, HomeKey::Escape) == HomeGo::Stay && HomeStep(low, HomeKey::Backspace) == HomeGo::Stay);
    HomeAt field { .place = HomePlace::View, .field = true, .top = true };
    CHECK(HomeStep(field, HomeKey::Escape) == HomeGo::Tabs && HomeStep(field, HomeKey::Up) == HomeGo::Tabs && HomeStep(field, HomeKey::Down) == HomeGo::Move);
    low.opened = tabs.opened = field.opened = true; // a folder, or a channel's list
    CHECK(HomeStep(low, HomeKey::Escape) == HomeGo::Back && HomeStep(low, HomeKey::Backspace) == HomeGo::Back && HomeStep(tabs, HomeKey::Escape) == HomeGo::Back);
    CHECK(HomeStep(field, HomeKey::Escape) == HomeGo::Tabs && HomeStep(field, HomeKey::Backspace) == HomeGo::Stay); // it deletes a letter there

    CHECK(SourceOf("D:\\Videos\\youtube.com.mkv") == SourceLocal && SourceOf("https://www.youtube.com/watch?v=abcdefghij1") == SourceYouTube);
    CHECK(SourceOf("https://www.twitch.tv/some_name") == SourceTwitch && SourceOf("https://example.com/v/1") == SourceLocal);
}

void Forgetting()
{
    std::vector<Recent> list { { "D:\\a.mkv", "", "1.thumb", 40, 100 }, { "https://www.youtube.com/watch?v=abcdefghij1", "", "2.thumb", 40, 100 }, { "D:\\b.mkv", "", "3.thumb", 40, 100 } };
    CHECK(Forget(list, [](const Recent& r) { return r.path == "D:\\nothing"; }).empty() && list.size() == 3);
    const auto one = Forget(list, [](const Recent& r) { return r.path == "D:\\a.mkv"; });
    CHECK(one.size() == 1 && one[0].thumbnail == "1.thumb" && list.size() == 2 && ReadRecent(WriteRecent(list)).size() == 2);
    const auto all = Forget(list, [](const Recent& r) { return SourceOf(r.path) == SourceLocal; });
    CHECK(all.size() == 1 && all[0].thumbnail == "3.thumb" && list.size() == 1 && SourceOf(list[0].path) == SourceYouTube); // the others keep theirs
}

void FolderNames()
{
    std::vector<std::string> list;
    for (int k = 0; k < 12; ++k)
        RememberFolder(list, "D:\\v" + std::to_string(k));
    CHECK(list.size() == MaxFolders && list.front() == "D:\\v11");
    RememberFolder(list, "D:\\v9");
    CHECK(list.size() == MaxFolders && list.front() == "D:\\v9" && list[1] == "D:\\v11");
    CHECK(ReadFolders(WriteFolders(list)) == list);
    CHECK(ReadFolders("").empty() && ReadFolders("junk\nD:\\a\n").empty());
    // only a folder's own full name: nothing relative, no device, no link, nothing with a control character
    const auto odd = ReadFolders("F5Low folders 1\n..\\x\nD:\n\\\\?\\C:\\x\n\\\\.\\pipe\\x\nhttps://example.com/\nD:\\a\tb\nD:\\good\r\n\\\\nas\\films\nD:\\good\nD:\\../x\n\n");
    CHECK(odd.size() == 2 && odd[0] == "D:\\good" && odd[1] == "\\\\nas\\films");
    CHECK(ReadFolders("F5Low folders 1\nD:\\" + std::string(40000, 'a') + "\n").empty());
}

// Which folders are looked into by themselves: those on this computer's own drives
void FolderPlaces()
{
    const auto as = [](unsigned type) { return [type](const wchar_t* root) { return std::wstring(root) == L"D:\\" ? type : 0u; }; };
    CHECK(OnThisPc(L"D:\\films", as(DRIVE_FIXED)) && OnThisPc(L"D:\\", as(DRIVE_REMOVABLE)));
    CHECK(!OnThisPc(L"D:\\films", as(DRIVE_REMOTE)) && !OnThisPc(L"D:\\films", as(DRIVE_NO_ROOT_DIR)) && !OnThisPc(L"D:\\films", as(DRIVE_UNKNOWN)));
    const auto never = [](const wchar_t*) -> unsigned { CHECK(false); return DRIVE_FIXED; };
    CHECK(!OnThisPc(L"\\\\server\\films", never) && !OnThisPc(L"\\\\?\\UNC\\server\\films", never) && !OnThisPc(L"\\", never) && !OnThisPc(L"", never));
}

// A made-up folder: only plain video files count, a name is whatever the disk holds, and a link is not followed
void FolderFiles()
{
    namespace fs = std::filesystem;
    wchar_t temp[MAX_PATH] {};
    GetTempPathW(MAX_PATH, temp);
    const fs::path folder = fs::path(temp) / (L"f5p_folder_" + std::to_wstring(GetCurrentProcessId()));
    fs::create_directories(folder / L"inner.mkv"); // a folder with a video's name
    const auto put = [&](const wchar_t* name) { std::ofstream(folder / name) << "x"; };
    for (const wchar_t* name : { L"Part 10.mkv", L"part 2.MP4", L"&lt;b&gt; {{x}} 'q' %s.webm", L"\u202Egnp.mov", L"notes.txt", L"mkv", L"x.mkv.exe", L"clip.ts", L".mkv" })
        put(name);
    std::ofstream(folder.parent_path() / L"f5p_outside.mkv") << "x";
    const bool linked = CreateSymbolicLinkW((folder / L"link.mkv").c_str(), (folder.parent_path() / L"f5p_outside.mkv").c_str(), SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE);
    printf("  a link among the files: %s\n", linked ? "made" : "not allowed on this PC");

    const FolderVideos seen = VideosIn(folder.wstring());
    CHECK(seen.read && seen.names.size() == 5);
    CHECK(seen.names.size() == 5 && std::find(seen.names.begin(), seen.names.end(), L"&lt;b&gt; {{x}} 'q' %s.webm") != seen.names.end()); // the name as it is
    const auto at = [&](const wchar_t* name) { return std::find(seen.names.begin(), seen.names.end(), name) - seen.names.begin(); };
    CHECK(at(L"part 2.MP4") < at(L"Part 10.mkv")); // as Explorer sorts them
    CHECK(VideosIn(folder.wstring(), 3).names.size() <= 3);
    CHECK(!VideosIn((folder / L"gone").wstring()).read && !VideosIn((folder / L"clip.ts").wstring()).read && !VideosIn(L"").read);
    for (const wchar_t* name : { L"a.mkv", L"a.M2TS", L"a b.c.webm" })
        CHECK(IsVideo(name));
    for (const wchar_t* name : { L"a.mkv ", L"a.mkv:stream", L"a.exe", L"mkv", L"" })
        CHECK(!IsVideo(name));

    CHECK(PlainName("a \xE2\x80\xAEgnp.mov") == "a gnp.mov" && PlainName("a\tb\n\x7F\xC2\x85.mkv") == "ab.mkv" && PlainName("\xEF\xBB\xBFx\xE2\x81\xA6y") == "xy");
    CHECK(PlainName("\xC4\x85 \xE2\x80\x93 <b>.mkv") == "\xC4\x85 \xE2\x80\x93 <b>.mkv" && PlainName("\xE2").size() == 1);

    // the worker gives the same answer
    Folders worker(LocalSource({}));
    const std::wstring path = folder.wstring();
    worker.Look(path);
    bool news = false;
    for (int k = 0; k < 400 && !(news = worker.Take()); ++k)
        Sleep(50);
    const FolderVideos* found = worker.Found(path);
    CHECK(news && found && found->read && found->names == seen.names && !worker.Found(L"D:\\not asked for") && !worker.Take());
    std::error_code ignored;
    fs::remove_all(folder, ignored);
    fs::remove(folder.parent_path() / L"f5p_outside.mkv", ignored);
}

void LinkTexts()
{
    for (const char* good : { "https://www.youtube.com/watch?v=abcdefghij1", "youtu.be/abcdefghij1", " https://m.youtube.com/watch?t=4&v=abcdefghij1\r\n" })
        CHECK(Classify(good).kind == Given::Link && Classify(good).link == "https://www.youtube.com/watch?v=abcdefghij1");
    for (const char* bad : { "https://192.168.1.1/a.mp4", "file://C:/a.mp4", "rtsp://host/x", "https://user@example.com/a",
                             "https://rr1.googlevideo.com/videoplayback?sig=1", "https://www.youtube.com/playlist?list=x" })
        CHECK(Classify(bad).kind == Given::Refused);
    for (const char* other : { "C:\\v\\film.mkv", "\\\\server\\share\\a.mp4", "some words", "", "fake:fps=24" })
        CHECK(Classify(other).kind == Given::Other);
    CHECK(Classify("http://example.com/watch?v=1").kind == Given::Link && Classify("http://example.com/watch?v=1").link == "https://example.com/watch?v=1");
    CHECK(Classify("https://youtube.com.evil.org/watch?v=abcdefghij1").link == "https://youtube.com.evil.org/watch?v=abcdefghij1"); // another site, by its own name
    const std::string signed_ = "https://example.org/a?v=" + std::string(9000, 'x'), endless = "https://example.org/a?v=" + std::string(60000, 'x');
    CHECK(Classify(CleanText(signed_)).link == signed_ && Classify(CleanText(endless)).link.empty()); // whole or not at all
    CHECK(CleanText("a\r\nb\tc\x01\x7f\xc2\x85" "d\xc4\x85") == "abcd\xc4\x85");
    CHECK(CleanText(std::string(50000, 'x')).size() == 20000);
    CHECK(CleanText(std::string(19999, 'x') + "\xc4\x85") == std::string(19999, 'x')); // no half character
    CHECK(WithoutAddress("This video is private.") == "This video is private.");
    CHECK(StreamOver("This channel is not live right now.") && StreamOver("This video has not started yet.") && !StreamOver("No connection to Twitch. Check the internet connection and try again."));
    CHECK(WithoutAddress("Failed to open x.hls.ttvnw.net").find("ttvnw") == std::string::npos);
    CHECK(WithoutAddress("open https://rr1.googlevideo.com/v?sig=1 failed").find("googlevideo") == std::string::npos);
}

youtube::Quality Of(int height, double fps)
{
    youtube::Quality q;
    q.height = height, q.fps = fps;
    return q;
}

void Qualities()
{
    const std::vector<youtube::Quality> q { Of(2160, 30), Of(1440, 60), Of(1080, 30), Of(720, 30) };
    CHECK(PickQuality(q, 1440, 0) == 1);    // by the screen
    CHECK(PickQuality(q, 1440, 720) == 3);  // the user's choice
    CHECK(PickQuality(q, 1440, 2160) == 0); // also above the screen
    CHECK(PickQuality(q, 2160, 1200) == 2); // not in this video: the best below the choice, not below the screen
    CHECK(PickQuality({}, 1440, 1080) == -1);
    CHECK(QualityName(q[1]) == "1440p60" && QualityName(q[0]) == "2160p" && QualityName(Of(1080, 29.97)) == "1080p" &&
          QualityName(Of(720, 59.94)) == "720p60");
}

void Lost()
{
    LostSource lost;
    CHECK(lost.Retry(100));
    lost.Reopened(110);     // the resolve took 10 s
    CHECK(!lost.Retry(139)); // 29 s of playing: stop
    CHECK(lost.Retry(140));  // half a minute: once more
    LostSource fresh;
    fresh.Reopened(5); // an ordinary open is not a retry
    CHECK(fresh.Retry(6));
}

void LinkRecent()
{
    const std::string link = youtube::WatchLink("abcdefghij1");
    std::vector<Recent> list;
    Remember(list, { link, "1080p, 30 fps", "1.thumb", 90, 600, "A \"title\"\twith\ntabs <b>&{{x}}" });
    Remember(list, { "C:\\a.mp4", "d", "2.thumb", 40, 100 });
    const std::vector<Recent> back = ReadRecent(WriteRecent(list));
    CHECK(back.size() == 2 && back[0].title.empty() && back[0].thumbnail == "2.thumb");
    CHECK(back.size() == 2 && back[1].path == link && back[1].position == 90 && back[1].thumbnail == "1.thumb" &&
          back[1].title == "A \"title\" with tabs <b>&{{x}}");
    CHECK(Classify(back[1].path).kind == Given::Link);
}

// What was played of YouTube, Twitch and the others is kept beside the recent files (src/player/History.h)
void OtherHistory()
{
    const std::vector<Source> sources { LocalSource({}), YouTubeSource({}), TwitchSource({}, {}), made_up::Source() };
    const std::string film = std::string(made_up::Site) + "film", first = youtube::WatchLink("abcdefghij1"), channel = "UCabcdefghijklmnopqrstuv";
    std::vector<Recent> list;
    const auto play = [&](Recent r) { return Remember(list, r, [&, id = ClaimedBy(sources, r.path)->id](const Recent& o) { return ClaimedBy(sources, o.path)->id == id; }); };
    play({ "C:\\a.mp4", "d", "1.thumb", 40, 100 });
    play({ "https://example.com/v/1", "", "", 50, 100, "Elsewhere" });
    play({ film, "", "2.thumb", 0, 60, "A film" });
    play({ "https://www.twitch.tv/some_name", "", "3.thumb", 0, 0, "some_name" });
    play({ first, "1080p, 30 fps", "4.thumb", 90, 600, "A \"title\"\twith\ntabs <b>&{{x}}", "A channel\twith tabs", channel });
    CHECK(ReadRecent(WriteLocal(sources, list)).size() == 2 && WriteLocal(sources, list).find("youtube") == std::string::npos);
    const std::string kept = WriteHistory(sources, list);
    CHECK(kept.find("a.mp4") == std::string::npos && kept.find("example.com") == std::string::npos);
    const std::vector<Recent> back = ReadHistory(sources, kept);
    CHECK(back.size() == 3 && back[0].path == first && back[0].position == 90 && back[0].duration == 600 && back[0].title == "A \"title\" with tabs <b>&{{x}}" &&
          back[0].channel == "A channel with tabs" && back[0].channelId == channel && back[0].thumbnail == "4.thumb");
    CHECK(back.size() == 3 && back[1].path == "https://www.twitch.tv/some_name" && back[1].duration == 0 && back[2].path == film);
    CHECK(ReadRemembered(sources, WriteLocal(sources, list), kept).size() == 5);

    // as many of each: one source's do not push out another's
    for (int k = 0; k < 30; ++k)
        play({ film + std::to_string(k), "", std::to_string(k) + ".thumb", 1, 60, "x" });
    CHECK(list.size() == 4 + MaxRecent && ReadHistory(sources, WriteHistory(sources, list)).size() == 2 + MaxRecent);
    CHECK(play({ film + "x", "", "", 1, 60, "x" }).size() == 1);

    // before there was this file all were in the recent list
    const std::string old = WriteRecent({ { "C:\\a.mp4", "d", "1.thumb", 40, 100 }, { first, "", "4.thumb", 90, 600, "T" }, { "https://www.twitch.tv/some_name", "", "", 0, 0, "N" } });
    CHECK(ReadRemembered(sources, old, "").size() == 3);
    const auto both = ReadRemembered(sources, old, kept);
    CHECK(both.size() == 4 && std::count_if(both.begin(), both.end(), [&](const Recent& r) { return r.path == first; }) == 1);

    // a broken or hostile one: what is not a source's own link in its one form is left out, and nothing of it is raw
    const std::string head = "F5Low history 1\n", tail = "\t5\t100\td\t1.thumb\tT\n";
    for (const std::string& odd : { std::string(), std::string("junk"), std::string("F5Low history 2\n") + first + tail, head, head + "\t\t\t\t\t\t\t\t\t\n", head + std::string("\0\0\0", 3), head + first,
                                    head + first + "\tinf\t1\t\t\n", head + first + "\t1\t-1\t\t\n", head + "C:\\Windows\\win.ini" + tail, head + "\\\\server\\x.mp4" + tail, head + "file:///C:/x.mp4" + tail,
                                    head + "https://example.com/v/1" + tail, head + "http://www.youtube.com/watch?v=abcdefghij1" + tail, head + "https://youtu.be/abcdefghij1" + tail,
                                    head + first + "&list=PLx" + tail, head + first + "x" + tail, head + "https://www.youtube.com@evil.example/watch?v=abcdefghij1" + tail, head + "javascript:x" + tail,
                                    head + film + "?token=abcdefghijklmnopqrstuvwxyz0123456789" + tail })
        CHECK(ReadHistory(sources, odd).empty());
    const auto texts = ReadHistory(sources, head + first + "\t99999\t100\t" + made_up::Hostile + "\n" + // cut in the middle by its own line break
                                                first + "\t5\t100\t<b>\t..\\..\\x.thumb\t<b>\x01\xE2\x80\xAE" + std::string(100000, 'x') + "\tC\x02\t../../evil\n" + first + tail);
    CHECK(texts.size() == 1 && texts[0].thumbnail.empty() && texts[0].title.starts_with("<b>x") && texts[0].title.size() <= 210 && texts[0].channel == "C" && texts[0].channelId.empty());
    CHECK(ReadHistory(sources, head + first + "\t5\t100\t\tsettings.thumb\tT\n").front().thumbnail.empty()); // not a name the player makes
    CHECK(ReadHistory(sources, head + first + "\t500\t100\t\t\tT\n").front().position == 100);
    std::string many = head;
    for (int k = 0; k < 100000; ++k)
        many += film + std::to_string(k) + tail;
    CHECK(ReadHistory(sources, many).size() == MaxRecent);
}

// A worker whose calls the test lets go one at a time.
std::atomic<int> started { 0 }, finish { 0 };
Resolved SlowResolve(const std::filesystem::path&, const std::string& id, const youtube::Decodes&, const std::atomic<bool>& cancel)
{
    ++started;
    while (finish == 0 && !cancel)
        Sleep(1);
    if (id == "throws")
        throw std::runtime_error("no https://rr1.googlevideo.com/x");
    Resolved r;
    r.video.link = id; // also when cancelled: a late result
    return r;
}
void Deaf(const std::filesystem::path&) // does not look at any cancel
{
    ++started;
    Sleep(4000);
}

std::optional<Links::News> Wait(Links& links)
{
    for (int k = 0; k < 2000; ++k, Sleep(1))
        if (auto news = links.Take(); news && news->done)
            return news;
    return {};
}

void Worker()
{
    LinkBackend backend {};
    backend.remove = Deaf;
    backend.sources.emplace_back();
    backend.sources[0].claims = [](const std::string&) { return true; };
    backend.sources[0].resolve = SlowResolve;
    {
        Links links(backend, L"x");
        links.Start(Links::Job::Resolve, "first");
        while (started < 1)
            Sleep(1);
        links.Start(Links::Job::Resolve, "second"); // cancels the first, whose result still comes back from it
        while (started < 2)
            Sleep(1);
        Sleep(20);
        CHECK(!links.Take()); // the first one's is dropped
        finish = 1;
        const auto news = Wait(links);
        CHECK(news && news->video.link == "second" && news->error.empty());
        CHECK(!links.Take()); // told once
        links.Start(Links::Job::Resolve, "throws");
        const auto failed = Wait(links);
        CHECK(failed && !failed->error.empty() && failed->error.find("googlevideo") == std::string::npos);
        finish = 0;
        links.Start(Links::Job::Resolve, "third");
        links.Cancel();
        Sleep(50);
        CHECK(!links.Take());
    }
    // a call that does not come back holds the program up for a second, no longer
    started = 0;
    const ULONGLONG from = GetTickCount64();
    {
        Links links(backend, L"x");
        links.Start(Links::Job::Remove);
        while (started < 1)
            Sleep(1);
    }
    CHECK(GetTickCount64() - from < 1800);
}

void Drops()
{
    CHECK(SUCCEEDED(OleInitialize(nullptr)));
    std::wstring file, words;
    const auto target = MakeDropTarget([&](const std::wstring& f) { file = f; }, [&](const std::wstring& t) { words = t; });
    const auto drop = [&](CLIPFORMAT format, const void* bytes, size_t size) {
        Microsoft::WRL::ComPtr<IDataObject> data;
        CHECK(SUCCEEDED(SHCreateDataObject(nullptr, 0, nullptr, nullptr, IID_PPV_ARGS(&data))));
        STGMEDIUM held { TYMED_HGLOBAL };
        held.hGlobal = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, size);
        memcpy(GlobalLock(held.hGlobal), bytes, size);
        GlobalUnlock(held.hGlobal);
        FORMATETC what { format, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
        CHECK(SUCCEEDED(data->SetData(&what, &held, TRUE)));
        DWORD effect = DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK;
        target->DragEnter(data.Get(), 0, {}, &effect);
        effect = DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK;
        target->Drop(data.Get(), 0, {}, &effect);
        CHECK(effect == DROPEFFECT_COPY); // never a move
    };
    const wchar_t link[] = L"https://youtu.be/abcdefghij1";
    drop(CF_UNICODETEXT, link, sizeof(link));
    CHECK(words == link && file.empty());
    struct
    {
        DROPFILES head { sizeof(DROPFILES), {}, FALSE, TRUE };
        wchar_t names[16] = L"C:\\v\\a.mp4";
    } files;
    words.clear();
    drop(CF_HDROP, &files, sizeof(files));
    CHECK(file == L"C:\\v\\a.mp4" && words.empty());
    OleUninitialize();
}
} // namespace

int main()
{
    Rects();
    Multipliers();
    Resume();
    Subtitles();
    Vblanks();
    Files();
    HomePlaces();
    Forgetting();
    FolderNames();
    FolderPlaces();
    FolderFiles();
    LinkTexts();
    Qualities();
    Lost();
    LinkRecent();
    OtherHistory();
    Worker();
    Drops();
    return Report("player_test");
}
