#pragma once
// The window's decisions, free of Windows and the GPU (tests/player_test.cpp).
#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace player
{
struct Rect
{
    int x = 0, y = 0, width = 0, height = 0;
};
// Where the video goes in a window of this size: the largest rectangle of its shown shape, in the middle.
Rect VideoRect(uint32_t width, uint32_t height, double pixelAspect, int rotation, int windowWidth, int windowHeight);

struct Choice
{
    std::string name;
    bool usable = false, crashed = false; // crashed: the player ended while starting it, some time before
};
// The generator to use: the picked one if it is usable, else the first usable one. One that crashed is used
// again only when the user picks it (Trouble::Forgive). -1: none.
int ChooseGenerator(const std::vector<Choice>& choices, const std::string& picked);

// Which starts took the whole player down, kept in a small file: a name is written before its first start and taken out
// once it works or the player closes as it should.
class Trouble
{
  public:
    static constexpr const char* Neural = "neural";
    static constexpr const char* Ai = "ai";
    std::function<void(const std::string&)> save; // called with what Write returns, when that changes
    std::vector<std::string> Read(const std::string& data); // returns what ended the player last time
    std::string Write() const;
    // What is on now; empty: none. ai: it comes before the others, so they are not blamed until it works
    void Trying(const std::string& generator, bool neural, bool ai = false);
    void Works(const std::string& name);
    void Hangs(const std::string& name);   // it never answered: not used at the next start
    void Forgive(const std::string& name); // the user picked it again
    bool Failed(const std::string& name) const { return _failed.count(name) != 0; }

  private:
    void Changed();
    std::set<std::string> _failed, _trying, _works;
    std::string _written;
};

// picked: the user's multiplier, 0: the highest that stays at or below the screen's rate (half a percent of slack: 24 fps
// times 6 on a 143.86 Hz screen is meant to be 6). fps: source pictures a second at the playback speed.
uint32_t ChooseMultiplier(double fps, double refreshHz, uint32_t maxCount, uint32_t picked);

// Which subtitles show when a file is opened, by their place in the menu (the file's own tracks, then the files beside
// it); -1: off. own: the file's own choice (its default track, else a forced one), -1 none; isDefault: it is the former.
// files, video: names without extension. A default track of the file, else the one file of the video's own name, else own.
int DefaultSubtitle(int own, bool isDefault, int ownCount, const std::vector<std::wstring>& files, const std::wstring& video);

// Where to take a file up again: not in the first 30 s nor in the last 5 %.
double ResumeAt(double position, double duration);

// When the picture being drawn will be on the screen. Fed with the swap chain's frame statistics: which vblank each
// present reached, and when one vblank happened (QPC seconds).
class VblankTimer
{
  public:
    struct Target
    {
        uint64_t vblank; // 0: unknown yet
        double time;     // QPC seconds
    };
    struct Result
    {
        uint64_t shown;
        double time;
        int late; // vblanks after the intended one
    };

    void SetRefresh(double hz); // the monitor's rate; the measured one refines it
    double Period() const { return _period; }
    int Latency() const { return _latency; } // vblanks from a present to the screen
    Target Predict(double now) const;
    void Submitted(uint32_t id, double now, const Target& target);
    // True, with result filled, if `id` is a present of ours not seen before.
    bool Statistics(uint32_t id, uint64_t shown, uint64_t sync, double syncTime, Result& result);

  private:
    uint64_t Current(double now) const;

    struct Sent
    {
        uint32_t id = 0;
        uint64_t at = 0, target = 0;
    };
    Sent _sent[64];
    double _nominal = 1.0 / 60, _period = 1.0 / 60;
    double _syncTime = 0, _baseTime = 0;
    uint64_t _sync = 0, _base = 0, _lastTarget = 0;
    int _latency = 2;
};

// How a video smaller than the screen is enlarged
enum Upscaling
{
    UpscalePlain,
    UpscaleAi,
};

// OptiSharpen: which pictures it works on
enum Sharpening
{
    SharpenOff,
    SharpenEnlarged,
    SharpenAlways, // also a video at its own size or shown smaller
};

// How large a video is shown, against its own size.
enum class Shown
{
    Smaller,
    Full,
    Enlarged,
};
Shown ShownSize(int width, int height, int outWidth, int outHeight);
// hdr10: only when enlarged, as the passes would cost its fine steps
bool Sharpens(int which, float strength, Shown size, bool hdr10);

// Home: four sources, each with the same two tabs
enum SourceId
{
    SourceLocal,
    SourceYouTube,
    SourceTwitch,
    SourceCrunchyroll,
    Sources,
};
enum Tab
{
    TabRecents,
    TabBrowse,
};
// The tab a source shows when it is picked, or at the start: its last one, but never an empty Recents.
constexpr int OpensOn(int last, bool recentsEmpty) { return recentsEmpty ? TabBrowse : last; }

// How the rows of a page's section are shown (Source.h: Section)
enum RowsAs
{
    AsList,        // one line each
    AsGrid,        // pictures, four in a row
    AsPosters,     // one row of pictures that scrolls sideways
    AsPictureList, // one line each, with a small picture
    AsChips,       // names only
    AsTall,        // one row of upright pictures that scrolls sideways
    AsTallGrid,    // upright pictures, as many in a row as there is room for
    AsHero,        // one, over the whole width, with its words beside a large picture
    AsFeature,     // the same, half as high
};

// What a key does on Home. The bar and the tabs are one stop each; View is what the tab shows.
enum class HomePlace
{
    None,
    Bar,
    Tabs,
    View,
};
struct HomeAt // where the focus is
{
    HomePlace place = HomePlace::None;
    bool field = false;  // typing in a text field
    bool top = false;    // nothing in the view is above it
    bool hasTabs = true; // not: a source that cannot work here
    bool opened = false; // the view shows a folder, or a channel's or playlist's list
};
enum class HomeKey
{
    Up,
    Down,
    Escape,
    Backspace,
};
enum class HomeGo
{
    Stay,
    Bar,
    Tabs,
    View, // its first control
    Move, // to the nearest control that way
    Back, // out of the opened folder or list
};
constexpr HomeGo HomeStep(const HomeAt& at, HomeKey key)
{
    const HomeGo above = at.hasTabs ? HomeGo::Tabs : HomeGo::Bar;
    switch (key)
    {
    case HomeKey::Escape:
        return at.field ? above : at.opened ? HomeGo::Back : HomeGo::Stay;
    case HomeKey::Backspace:
        return !at.field && at.opened ? HomeGo::Back : HomeGo::Stay;
    case HomeKey::Down:
        return at.place == HomePlace::Bar && at.hasTabs ? HomeGo::Tabs : at.place == HomePlace::View ? HomeGo::Move : HomeGo::View;
    default:
        return at.place == HomePlace::View ? at.top ? above : HomeGo::Move : at.place == HomePlace::Bar ? HomeGo::Stay : HomeGo::Bar;
    }
}

struct Settings
{
    float volume = 0.7f;
    bool muted = false;
    std::string generator; // by name; empty: the first that can run
    int multiplier = 0;    // 0: chosen for the screen
    bool neural = false;
    float neuralStrength = 1;
    int upscale = UpscalePlain;
    int sharpen = SharpenEnlarged;
    float sharpenStrength = 0.4f; // OptiScaler's default
    bool placed = false; // x, y, width, height hold the window's place
    int x = 0, y = 0, width = 0, height = 0;
    bool maximised = false;
    int source = SourceLocal, tabs[Sources] {}; // Home's, and the last tab of each
};

struct Recent
{
    std::string path, detail, thumbnail; // thumbnail: a file name in the data folder
    double position = 0, duration = 0;
    std::string title {}; // of a link, whose path says nothing; empty for a file
    std::string channel {}, channelId {}; // of a YouTube video, where known
};
constexpr size_t MaxRecent = 12; // of each source

// Text files that a user or a crash can break: what cannot be read is left at its default.
std::string WriteSettings(const Settings& settings);
Settings ReadSettings(std::string_view text);
// The list of what was opened; head: the file's first line. Two files hold one each (History.h).
constexpr const char* RecentHead = "F5Low recent 1";
std::string WriteRecent(const std::vector<Recent>& recent, const char* head = RecentHead);
std::vector<Recent> ReadRecent(std::string_view text, size_t most = MaxRecent, const char* head = RecentHead);
// To the front; the oldest beyond MaxRecent are dropped and returned. counts: which are of its kind; empty: all.
std::vector<Recent> Remember(std::vector<Recent>& recent, Recent entry, const std::function<bool(const Recent&)>& counts = {});
// Takes those out for which `which` is true, and returns them.
std::vector<Recent> Forget(std::vector<Recent>& recent, const std::function<bool(const Recent&)>& which);

// The folders videos were opened from, newest first, in a text file as above.
constexpr size_t MaxFolders = 8;
void RememberFolder(std::vector<std::string>& folders, const std::string& folder);
std::string WriteFolders(const std::vector<std::string>& folders);
std::vector<std::string> ReadFolders(std::string_view text);
} // namespace player
