#pragma once
// The presenter's thread: the swap chain, one picture per vblank, and everything that must not be shared between
// threads (the Player, the Ui). The window thread talks to it through Post.
#include "Account.h"
#include "Folders.h"
#include "History.h"
#include "Links.h"
#include "Pictures.h"
#include "Logic.h"
#include "SubtitleFeed.h"
#include "Video.h"
#include "subs/SubtitleOverlay.h"
#include "ui/Ui.h"

#include <atomic>
#include <deque>
#include <map>
#include <thread>

// Messages the presenter posts to the window, which alone touches window functions.
enum : UINT
{
    WM_PLAYER_FULLSCREEN = WM_APP + 1, // wParam: on
    WM_PLAYER_MINIMISE,
    WM_PLAYER_MAXIMISE, // toggle
    WM_PLAYER_CLOSE,
    WM_PLAYER_OPEN_DIALOG,
    WM_PLAYER_CURSOR,     // wParam: hidden
    WM_PLAYER_KEEP_AWAKE, // wParam: on
    WM_PLAYER_TITLE,      // lParam: new std::wstring
    WM_PLAYER_BROWSER,    // lParam: new std::string, an https address
    WM_PLAYER_COPY,       // lParam: new std::string
    WM_PLAYER_FATAL,      // lParam: new std::wstring
    // test switch only (--test-window): posted by the test script
    WM_TEST_DPI = WM_APP + 100, // wParam: DPI
    WM_TEST_SHOT,
    WM_TEST_KEY, // wParam: virtual key; lParam: 1 Ctrl, 2 Shift (posted messages cannot set the keys' state)
};

std::wstring Wide(const std::string& utf8);
std::string Utf8(const std::wstring& wide);
std::string TrackName(const Track& track); // for the menu

struct Options
{
    std::wstring folder; // the program's: ui\, sharpen\, f5low\, nr\ .
    std::wstring data;   // settings, recent files
    std::wstring log, shots;
    std::string file;
    bool test = false, debugLayer = false, coverCheck = true, clearRecent = false;
    int renderWidth = 0, renderHeight = 0; // test: swap chain of this size, stretched into the window
    double removeDeviceAfter = 0;          // test
    unsigned adapter = 0;                  // test: the first of the computer's cards to try
};

class Presenter
{
  public:
    Presenter(HWND window, const Options& options, const player::Settings& settings);
    ~Presenter(); // the thread must have ended (Stop, then wait for Thread)

    void Post(std::function<void(Presenter&)> work);
    void Stop(); // asks the thread to save and end
    HANDLE Thread() { return _thread.native_handle(); }
    // For the window's hit test: HTMAXBUTTON, HTCAPTION or HTCLIENT.
    LRESULT HitTest(int x, int y);

    // All below: on the presenter's thread, through Post.
    // A file, or a link to a video on the internet; any other "://" text is refused.
    void Open(const std::string& text);
    void Input(const std::function<void(Ui&)>& input);
    void MouseAt(int x, int y); // the pointer in window pixels; the Ui thinks in its own density-independent ones
    void Resize(int width, int height);
    void SetScale(float scale);
    void SetScreen(double hz, uint32_t width, uint32_t height);
    void SetWindowState(bool visible, bool maximised, bool fullscreen);
    void SetForeground(bool foreground);
    void Placement(int x, int y, int width, int height, bool maximised);
    void Media(int appCommand);
    void ShowNotice(const std::string& text);
    void Shot() { _shot = _dirty = true; }
    // into the logs. often: things that come by the hundred while the mouse moves, not for the kept one
    void Event(const std::string& text, bool often = false);

  private:
    struct Record // one Present, until the statistics say when it was on the screen
    {
        uint32_t id = 0;
        double at = 0, intended = 0, media = 0, cpu = 0;
        uint64_t number = 0;
        bool source = false, playing = false;
    };

    void Run();
    void Loop();
    void RunPosted();
    void Present();
    // True: something new to draw.
    bool UpdateSubtitles(double media);
    void CreateSwapChain();
    void SizeBuffers();
    void Control(const PlayerStatus& status);
    void Commands();
    UiState State(const PlayerStatus& status);
    void Apply(const PlayerStatus& status);
    void OpenFile(const std::string& file);
    void Start(const MediaSource& source, double at);
    void CloseFile();
    // Links (Links.h): the message over the window, its steps, the video that was resolved
    enum class LinkStep
    {
        None,
        Ask,     // may the add-on be downloaded?
        Install, // for the link _link, or an update if that is empty
        Resolve,
        Failed,
        Cannot,  // its source says it cannot be played here
        Offer, // the link copied in the browser
        Clear  // may _clearing's recent list be cleared?
    };
    // list: the playlist it is in
    void OpenLink(const std::string& pageLink, const std::string& list = {});
    void Follow(const std::string& pageLink, const std::string& list = {}); // the open video stays until this one can start
    const std::string& Asked() const { return _next.empty() ? _link : _next; } // the link the message is about
    void Begin();                          // with the link asked for: resolve it, or say what is missing
    void Cannot(const std::string& why, bool notYet = false); // notYet: the player has no way to play it, nothing went wrong
    // Lists of videos, all YouTube's: the ended video's channel, a playlist, and a search
    struct Lookup
    {
        std::unique_ptr<player::Links> links;
        std::string key; // the page (Source::open); empty: nothing asked
        bool loading = false;
        std::string error;
        player::Page page;
        int source = player::SourceYouTube; // whose page it is
    };
    bool Refused() const { return _step == LinkStep::Failed && !_over && (!_next.empty() || _file.empty()) && !_installFailed && !Asked().empty() && !youtube::DirectFile(Asked()); }
    void Look(Lookup& lookup, const std::string& key);
    bool LookupNews(Lookup& lookup);
    void Lists();
    void AccountNews();
    std::vector<std::string> WantedPictures();
    // The connections to the sources that have a sign-in. On Home the one of the source that shows, else Twitch's
    struct Connection
    {
        std::unique_ptr<player::Account> account;
        player::Account::View now; // its last news
    };
    bool OnCrunchyroll() const { return _file.empty() && _settings.source == player::SourceCrunchyroll; }
    int AccountSource() const { return OnCrunchyroll() ? player::SourceCrunchyroll : player::SourceTwitch; }
    Connection& Shown() { return _accounts[AccountSource()]; }
    Connection* Signing(); // whose sign-in is on screen, or null
    void AccountState(UiState& s);
    void UpNext();
    int InList() const; // the open video's place in the playlist; -1: in none
    bool Neighbour(int by) const { const int at = InList(); return at >= 0 && at + by >= 0 && at + by < static_cast<int>(Playlist().size()); }
    void PlayInList(int at);
    const std::vector<player::Row>& Playlist() const; // its videos; empty: none
    void TakePage(Lookup& lookup, player::Page page);
    std::vector<player::Row> Following() const;
    void Search(const std::string& typed);
    void OpenSite(int site);
    void LeaveSite();
    void OfferCopied();
    UiList Show(const player::Page& page, bool loading, bool done, const std::string& error) const;
    UiList Show(const Lookup& l) const { return Show(l.page, l.loading, !l.key.empty() && !l.loading, l.error); }
    UiList Show(const player::Account::Results& r) const { return Show(r.page, r.loading, r.done, r.problem); }
    bool OnYouTube() const { return _file.empty() && _settings.source == player::SourceYouTube; } // Home's
    std::vector<player::Row> Channels() const; // of the YouTube videos played here, the newest first
    std::vector<UiRow> Rows(const std::vector<player::Row>& rows) const;
    bool AtEnd() const { return !_file.empty() && !Live() && _status.state == PlayerStatus::Ended; }
    std::string LinkName() const;
    void Install();
    void Resolve();
    void DropLink();
    void Play();
    void LiveOver();
    bool Live() const { return !_file.empty() && _resolved.live; }
    void LinkNews();
    void LinkFailed(const std::string& why);
    void PlayQuality(int quality, double at, bool paused);
    void CardAnswer(bool yes);
    void Problem(const std::string& why);
    void ReadAddOn();
    double Position() const;
    PlayerStatus PlayerNow() const;
    bool Take(double media);
    void Remember(bool withThumbnail);
    void SaveRecent(bool local, bool others);
    void Forget(const std::function<bool(const player::Recent&)>& which); // on the disk too, with their pictures
    void PickSource(int source); // Home's, with the tab it opens on
    void PickTab(int tab);
    void OpenFolder(const std::string& folder); // of the list; empty: back to the list
    bool OnFolders() const { return _file.empty() && _settings.source == player::SourceLocal && _tab == player::TabBrowse; }
    void LookIntoFolders();
    void KeepFolder(); // the open file's: it is one videos play from
    std::string InFolder(const std::string& name) const; // a file's path in the open one
    int SourceOf(const std::string& fileOrLink) const { return player::ClaimedBy(_backend.sources, fileOrLink)->id; } // where a recent one belongs
    bool HasRecent(int source); // Crunchyroll's are the account's: not known until they were asked for
    void FolderState(UiState& s) const;
    void SaveSettings();
    void Statistics();
    void WriteRecord(const Record& r, const player::VblankTimer::Result* shown);
    void Summary();

    HWND _window;
    Options _options;
    player::Settings _settings;
    std::vector<player::Recent> _recent;
    int _tab = player::TabRecents;     // Home's; the settings hold what the user picked last
    std::vector<std::string> _folders; // videos were opened from
    std::string _folder;               // the open one
    player::LinkBackend _backend;
    player::Folders _look;
    bool _foldersShow = false; // they did the last time: what is in them is read when they come up
    std::string _fill;                 // for the link box
    int _fills = 0;
    std::map<std::string, std::shared_ptr<const Image>> _thumbnails;

    std::mutex _postMutex;
    std::deque<std::function<void(Presenter&)>> _posted;
    HANDLE _wake;
    std::atomic<bool> _stop { false };

    std::unique_ptr<Gpu> _gpu;
    std::unique_ptr<Player> _player;
    std::mutex _uiMutex; // the Ui: this thread, and the window thread's hit test
    std::unique_ptr<Ui> _ui;
    float _scale = 1;
    std::unique_ptr<Video> _video;
    std::unique_ptr<SubtitleOverlay> _overlay;
    std::unique_ptr<SubtitleFeed> _subs; // of the open file

    ComPtr<IDXGISwapChain3> _swap;
    ComPtr<ID3D12Resource> _buffers[3];
    ComPtr<ID3D12DescriptorHeap> _rtv;
    ComPtr<ID3D12Fence> _fence; // one value per frame drawn
    uint64_t _frame = 0;
    HANDLE _waitable = nullptr;
    int _width = 1, _height = 1, _wantWidth = 1, _wantHeight = 1;
    ComPtr<ID3D12QueryHeap> _queries;
    ComPtr<ID3D12Resource> _stamps;

    player::VblankTimer _timer;
    double _screenHz = 60;
    uint32_t _screenWidth = 0, _screenHeight = 0;

    std::filesystem::path _addOnFolder;
    std::unique_ptr<player::Links> _links;
    youtube::Decodes _decodes;
    LinkStep _step = LinkStep::None;
    bool _installFailed = false; // what "Try again" does
    int _clearing = 0;           // the source the question is about
    double _siteAt = 0, _endedAt = 0;
    std::string _ownCopy;        // what the player itself put into the clipboard
    int _site = -1;              // opened in the browser; until the window comes back to the front
    unsigned _copies = 0;        // LinkBackend::copies then
    std::string _offered, _offeredList, _siteNote;
    int _videos = 0;             // opened in this run
    std::string _wantedWords; // of a search that waits for the add-on
    std::string _next; // Follow's link until it plays; empty: none
    bool _forSearch = false; // the add-on is wanted for a search
    Lookup _channel, _search, _playlist;
    Lookup _inside; // a channel opened under YouTube on Home
    std::string _insideHead;
    std::string _askedList;    // the playlist of the link being opened; it counts once that plays
    double _nextAt = 0;        // when the next one of the playlist starts; 0: it does not
    bool _nextOff = false;     // the user does not want it, or it was tried
    std::map<std::pair<int, std::string>, std::pair<double, player::Page>> _listed; // by source and page: when, and what came
    std::unique_ptr<player::Pictures> _pictures;
    UiInView _inView;
    std::map<int, Connection> _accounts; // by source, one for each with a sign-in
    int _codeMinutes = 0;
    bool _notYet = false; // the message is about that
    std::string _link, _linkError, _linkProblem, _addOn, _addOnWhy, _what;
    bool _over = false; // Failed: a live stream has ended
    double _pausedAt = 0; // a live stream; 0: not paused
    double _share = 0, _addOnBytes = 0;
    youtube::Video _resolved;    // of the open link
    int _quality = -1, _pickedHeight = 0; // the latter: the user's choice, for this run
    double _reopenAt = 0;        // where a resolve after a lost stream goes on
    bool _reopenPaused = false, _paused = false;
    player::LostSource _lost;
    std::string _linkTitle;      // of the open link; empty: a file
    double _openedAt = 0;        // where the last Open began
    bool _shown = false;         // a picture since the last Open

    ShownPicturePtr _current;
    PlayerStatus _status;
    PlayerSettings _applied;
    bool _appliedOnce = false;
    player::Trouble _trouble;
    std::string _crashNotice, _detail;
    std::string _file, _notice, _soundProblem;
    double _noticeUntil = 0, _activeUntil = 0, _savedAt = 0, _started = 0, _drawnAt = 0;
    std::string _lastState;
    bool _visible = true, _maximised = false, _fullscreen = false, _dirty = true, _shot = false;
    bool _figureMoves = false, _figureStill = false; // Home's: it runs while the window is in front, unless Windows' effects are off
    bool _cursorHidden = false, _awake = false;
    int _shots = 0;

    FILE* _log = nullptr;
    FILE* _history = nullptr; // log.txt in the data folder: this run's events, for "it did not work"
    int _historyLines = 0, _lastPlayState = -1;
    Record _records[16];
    uint32_t _written = 0, _lastId = 0;
    struct
    {
        uint64_t presents = 0, seen = 0, repeats = 0, missed = 0, late = 0, lastNumber = 0, lastShown = 0;
        uint32_t lastShownId = 0;
        double errorSum = 0, errorMax = 0, lastAt = 0;
        uint64_t slow = 0; // vblanks passed without a present, by the CPU's clock (covered windows have no screen times)
    } _sum;

    std::thread _thread;
};
