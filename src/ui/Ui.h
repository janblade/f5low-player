#pragma once
// The player's controls. State goes in, commands come out; no player logic here (docs/UI.md).
#include "media/Gpu.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct UiRecent
{
    std::string path, title, detail;
    float progress = 0;                     // watched part, 0..1; below 0: it has none
    std::shared_ptr<const Image> thumbnail; // R8G8B8A8, or none
    bool live = false;                      // a channel known to be live now
};

struct UiRow // a video in a list
{
    std::string title, detail, length;
    std::shared_ptr<const Image> picture; // R8G8B8A8, or none (yet)
    std::string link;                     // comes back with the command: the list may be another one by then
    bool opens = false;                   // a list, instead of playing
    bool live = false;                    // length says so
    std::string text;                     // player::AsHero and AsFeature: some words
    float progress = -1;                  // of it watched, 0..1; below 0: unknown
    bool here = false;                    // what the page shows: one of several to pick from
};

struct UiSection // of a list, drawn on Home from top to bottom; elsewhere only the rows show
{
    int as = 0; // player::RowsAs
    std::string head, hint, none; // none: what it says without rows
    size_t rows = 0;              // how many of the list's, after those of the sections before
};

struct UiList
{
    std::vector<UiRow> rows;
    bool loading = false, done = false; // done: it was asked for, rows or none
    std::string error;
    std::vector<UiSection> sections; // none: one list
    bool about = false;              // it is one show's: beside the rows stand its picture, a line and some words
    std::string line, text;
    std::shared_ptr<const Image> picture;
};

struct UiGenerator
{
    std::string name;
    int maxCount = 6;        // highest multiplier
    std::string unavailable; // why it cannot run here; empty = usable
    std::string note;        // shown instead of its highest multiplier
};

struct UiState // all texts UTF-8
{
    bool open = false; // a video is open (else Home)
    int source = 0, tab = 0; // Home: which of player::SourceId and player::Tab shows
    bool animate = false; // the title bar's cheetah runs
    bool still = false;   // it is a still picture: Windows' animation effects are off
    bool paused = false, buffering = false, fullscreen = false, maximised = false;
    std::string error; // the open video cannot be played, and why
    std::string title, detail;
    bool live = false; // no length, no seeking, no speed
    double position = 0, duration = 0, buffered = 0; // seconds
    float volume = 0.7f;
    bool muted = false;
    double speed = 1;
    std::vector<std::string> audioTracks, subtitleTracks;
    int audioTrack = 0, subtitleTrack = -1; // -1: off
    std::vector<UiGenerator> generators;
    int generator = 0, multiplier = 1; // multiplier 1: generation off
    double sourceFps = 0, screenHz = 0;
    std::string generationProblem; // why no frames are made right now
    bool noGenerator = false; // none is usable without the user picking one
    int slowedTo = 0; // the multiplier in use because the chosen one is too much; 0: the chosen one
    bool neural = false;
    float neuralStrength = 1;
    std::string neuralUnavailable;
    int upscale = 0;        // 0 plain, 1 by AI
    std::string aiProblem;  // why it is not used although chosen
    bool aiWorking = false; // the picture shown went through it
    int sharpen = 1; // 0 off, 1 enlarged videos, 2 all
    float sharpenStrength = 0.4f;
    bool sharpenFailed = false;
    bool sharpened = false; // the picture shown is
    int videoHeight = 0, shownHeight = 0; // pixels; 0: no picture yet
    int shownSize = 0;                    // against the video's own: -1 smaller, 0 the same, 1 enlarged
    std::string notice; // one short message
    std::vector<UiRecent> recent; // on Home: the source's; on the end card: those of the source below
    bool recentFixed = false;     // Home's is the account's own list: nothing can be removed
    std::string recentNote;       // and what stands under it, or instead of it
    bool recentKnown = true;      // false: not asked for yet
    bool recentFailed = false;    // the note says why it did not come
    int endSource = 0;
    std::vector<UiRow> folders; // videos were opened from: title, how many are in it, its path as the link
    std::string folder;         // one of them is open: its path; empty: none
    UiList files;               // the videos in it
    int filesMore = 0;          // how many are in it; more than the rows if it is long
    std::string fill;           // a pasted link for the link box,
    int fills = 0;              // each time this counts on
    bool ended = false;     // the open video is at its end: the end card shows
    std::string channel;    // whose videos `more` has; empty: no such list
    bool inList = false, previous = false, next = false; // the open video is in a playlist, and what it has beside it
    float upNext = 0;       // seconds until the next one starts by itself; 0: it does not
    std::string upTitle;
    UiList more, found;     // the end card's, and the search's
    int started = 0;        // counts the videos opened: the search closes when one starts
    // The connection to Twitch, on the search's Twitch side; while Home shows Crunchyroll: that one's
    bool accountOffered = false;
    std::string blocked;      // else: why it cannot be used here
    bool connected = false;   // also without a name
    std::string accountName;  // connected as
    UiList onAir;             // what it shows by itself: followed channels that are live, the front page. Its error shows without a connection too
    UiList twitch;            // what its search found
    bool opened = false;      // one of these rows (on Home, under YouTube: one of `channels`), and
    UiList inside;            // the videos in it
    std::string insideHead;   // what they are
    bool deeper = false;      // it was opened from another such page
    std::string insidePage;   // which one it is
    std::vector<UiRow> channels; // YouTube's that were watched here, as buttons before a search
    std::string addOnWhy;     // YouTube needs the link add-on first: what that is. Empty: it is here
    bool signing = false;    // the message is the sign-in's
    int signsTo = 2;         // of this source
    std::string signCode;    // empty: not here yet, or over
    int signMinutes = 0;     // it is good for
    std::string siteNote;   // instead of the line beside the sites' heading
    std::string linkProblem; // under the link box
    std::string addOn;       // the installed link add-on's versions; empty: none
    // a message with buttons over everything; none while cardHead is empty. An empty label: no such button
    std::string cardHead, cardText, cardYes, cardNo, cardMore;
    std::string cardLink; // shown in a box over cardText
    float cardShare = -1; // done of a download, 0..1; below 0: no bar
    std::vector<std::string> qualities; // of a link; empty for a file
    int quality = -1;
};

struct UiInView // which rows of a list are on screen, as the number of a command
{
    enum List
    {
        None,
        Found,   // UiState::found
        Account, // UiState::twitch
        Inside,
        OnAir,
        Recent,
        More
    } list = None;
    int first = 0, end = 0; // counted through its sections; end: the one after the last
    double Number() const { return static_cast<int>(list) * 1e8 + first * 1e4 + end; }
    static UiInView Of(double number)
    {
        const long long n = static_cast<long long>(number);
        return { static_cast<List>(n / 100000000), static_cast<int>(n / 10000 % 10000), static_cast<int>(n % 10000) };
    }
    bool operator==(const UiInView&) const = default;
};

struct UiCommand
{
    enum Type
    {
        Play,
        Pause,
        Seek,      // number: seconds
        SetVolume, // number: 0..1
        SetMuted,  // number: 0 / 1
        SetSpeed,  // number
        SetAudioTrack,     // number: index
        SetSubtitleTrack,  // number: index, -1 off
        SetGenerator,      // number: index
        SetMultiplier,     // number: 1..6
        SetNeural,         // number: 0 / 1
        SetNeuralStrength, // number: 0..1
        SetUpscale,         // number: 0 / 1
        SetSharpen,         // number: 0 / 1 / 2
        SetSharpenStrength, // number: 0..1
        SetFullscreen,     // number: 0 / 1
        OpenFileDialog,
        OpenRecent, // text: path
        GoHome,
        Minimise,
        ToggleMaximise,
        Close,
        OpenLink,  // text: what is in the link box
        PasteLink, // text: the clipboard, pasted outside the box
        CardYes,
        CardNo,
        SetQuality, // number: index
        UpdateAddOn,
        RemoveAddOn,
        CardMore,     // the third button: open in the browser
        Search,       // text: the words
        CancelSearch,
        ListAgain,    // the end card's list failed: once more
        PlayListed,   // text: the row's link
        PlayFound,    // text: the row's link
        OpenSite,     // number: text::Sites
        LinkEdited, // the link box changed while a sentence about it shows
        ConnectAccount,
        SignOut,
        OpenSignIn, // the service's page, in the browser
        CopyCode,
        LookLive,  // what the connected source has to show is on screen. number: 1: it failed, and the user wants it once more
        SearchTwitch, // Twitch's or Crunchyroll's, whichever shows. text: the words
        StopTwitch,   // that search
        OpenInside,   // text: the row's link, of `twitch`, `onAir` or `channels`; empty: the list failed, once more
        LeaveInside,
        PlayLive,  // text: the row's link
        NextVideo,
        PreviousVideo,
        CancelNext, // the next one does not start by itself
        PickSource, // number: player::SourceId
        PickTab,    // number: player::Tab, of the source that shows
        RemoveRecent, // text: path
        ClearRecent,  // the source's; asks first
        OpenFolder,   // text: the row's link
        LeaveFolder,
        PlayFile, // text: the row's link
        GetAddOn, // it is not here yet, and what it is was shown
        InView    // number: UiInView, whenever it is another one: only rows near those need a picture
    };
    Type type;
    double number = 0;
    std::string text;
};

class Ui
{
  public:
    // targetFormat: of the render targets given to Render. dir: the "ui" folder (player.rml, fonts). One Ui at a time.
    // paste: what Ctrl+V puts in (the clipboard's text, cleaned); none: nothing
    Ui(ID3D12Device* device, DXGI_FORMAT targetFormat, const std::filesystem::path& dir, std::function<void(const std::string&)> log,
       std::function<std::string()> paste = {});
    ~Ui();
    Ui(const Ui&) = delete;
    Ui& operator=(const Ui&) = delete;

    void Resize(int width, int height, float scale); // pixels, DPI / 96
    void Update(const UiState& state, double seconds); // once per presented picture, before Render
    // Records into list; target must be in RENDER_TARGET state and of the Resize size. Changes the list's root
    // signature, pipeline, descriptor heap, viewport and scissor. submit: the fence value the caller signals after this
    // list; completed: the fence's value now.
    void Render(ID3D12GraphicsCommandList* list, D3D12_CPU_DESCRIPTOR_HANDLE target, uint64_t submit, uint64_t completed);

    // For the window procedure. Coordinates in client pixels; key is a Windows virtual key.
    void MouseMove(int x, int y);
    void MouseDown(int button); // 0 left, 1 right
    void MouseUp(int button);
    void MouseWheel(float notches); // positive: away from the user
    void MouseLeave();
    void Key(int key, bool ctrl, bool shift);
    void Text(uint32_t codepoint);
    bool Typing() const; // a text box has the focus (its caret blinks)

    std::vector<UiCommand> TakeCommands();
    bool CursorHidden() const;
    bool Animating() const; // the title bar's cheetah shows and runs: wants a new picture without input
    bool DragArea(int x, int y) const; // the title bar outside its buttons (HTCAPTION)

    // For tests: where the element of this name is shown (its middle, client pixels), and the name of the one in focus.
    bool Find(const std::string& id, int& x, int& y) const;
    std::string Focused() const;
    std::string Shown(const std::string& id) const; // the words in it, for the tests

  private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};
