#include "Presenter.h"
#include "ui/Text.h"

#include <d3d12video.h>
#include <shellapi.h>
#include <windowsx.h>
#include <share.h>

#include <algorithm>
#include <cmath>
#include <filesystem>

namespace fs = std::filesystem;

std::wstring Wide(const std::string& s)
{
    std::wstring out(MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0), 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), static_cast<int>(out.size()));
    return out;
}

std::string Utf8(const std::wstring& s)
{
    std::string out(WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr), 0);
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), static_cast<int>(out.size()), nullptr, nullptr);
    return out;
}

std::string TrackName(const Track& t)
{
    if (!t.title.empty() && !t.language.empty())
        return t.title + " (" + t.language + ")";
    return !t.title.empty() ? t.title : !t.language.empty() ? t.language : t.codec;
}

namespace
{
constexpr auto kPresent = D3D12_RESOURCE_STATE_PRESENT;
constexpr auto kTarget = D3D12_RESOURCE_STATE_RENDER_TARGET;
constexpr uint32_t ThumbWidth = 320, ThumbHeight = 180;

std::string ReadFile(const fs::path& path, size_t limit = 1 << 20)
{
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") || !f)
        return {};
    std::string out(limit, 0);
    out.resize(fread(out.data(), 1, limit, f));
    fclose(f);
    return out;
}

// whole or not at all: a crash in the middle leaves the old file
void WriteFile(const fs::path& path, const std::string& data)
{
    const fs::path temp = path.native() + L".new";
    FILE* f = nullptr;
    if (_wfopen_s(&f, temp.c_str(), L"wb") || !f)
        return;
    const bool whole = fwrite(data.data(), 1, data.size(), f) == data.size();
    if (fclose(f) == 0 && whole)
        MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

std::shared_ptr<const Image> LoadThumbnail(const fs::path& path)
{
    const std::string data = ReadFile(path);
    if (data.size() != size_t(ThumbWidth) * ThumbHeight * 4)
        return nullptr;
    return std::make_shared<Image>(Image { { data.begin(), data.end() }, ThumbWidth, ThumbHeight, DXGI_FORMAT_R8G8B8A8_UNORM });
}

std::string Replace(std::string s, const char* mark, const std::string& value)
{
    if (const size_t at = s.find(mark); at != std::string::npos)
        s.replace(at, strlen(mark), value);
    return s;
}

std::string Replace(std::string s, const char* mark, long long value)
{
    const size_t at = s.find(mark);
    if (at != std::string::npos)
        s.replace(at, strlen(mark), std::to_string(value));
    return s;
}

// What YouTube would otherwise send in a codec the card cannot take. Asked as Decoder does, for a 4K picture.
youtube::Decodes CardDecodes(ID3D12Device* device)
{
    youtube::Decodes out;
    ComPtr<ID3D12VideoDevice> video;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&video))))
        return out;
    const auto can = [&](const GUID& profile) {
        D3D12_FEATURE_DATA_VIDEO_DECODE_SUPPORT ask {};
        ask.Configuration.DecodeProfile = profile;
        ask.Width = 3840, ask.Height = 2160;
        ask.DecodeFormat = DXGI_FORMAT_NV12;
        ask.FrameRate = { 30, 1 };
        return SUCCEEDED(video->CheckFeatureSupport(D3D12_FEATURE_VIDEO_DECODE_SUPPORT, &ask, sizeof(ask))) &&
               (ask.SupportFlags & D3D12_VIDEO_DECODE_SUPPORT_FLAG_SUPPORTED) != 0;
    };
    out.av1 = can(D3D12_VIDEO_DECODE_PROFILE_AV1_PROFILE0);
    out.vp9 = can(D3D12_VIDEO_DECODE_PROFILE_VP9);
    return out;
}

std::string FileName(const std::string& file)
{
    const size_t cut = file.find_last_of("\\/");
    std::string name = cut == std::string::npos ? file : file.substr(cut + 1);
    if (const size_t dot = name.find_last_of('.'); dot != std::string::npos && dot > 0 && file.find("://") == std::string::npos)
        name.resize(dot);
    return name.empty() ? file : name;
}
} // namespace

Presenter::Presenter(HWND window, const Options& options, const player::Settings& settings)
    : _window(window), _options(options), _settings(settings), _wake(CreateEventW(nullptr, FALSE, FALSE, nullptr)),
      _backend(player::Backend(options.data)), _look(*player::ById(_backend.sources, player::SourceLocal))
{
    _thread = std::thread([this] { Run(); });
}

Presenter::~Presenter()
{
    _thread.join();
    CloseHandle(_wake);
}

void Presenter::Post(std::function<void(Presenter&)> work)
{
    {
        std::lock_guard lock(_postMutex);
        _posted.push_back(std::move(work));
    }
    SetEvent(_wake);
}

void Presenter::Stop()
{
    _stop = true;
    SetEvent(_wake);
}

void Presenter::RunPosted()
{
    std::deque<std::function<void(Presenter&)>> work;
    {
        std::lock_guard lock(_postMutex);
        work.swap(_posted);
    }
    for (auto& w : work)
        w(*this);
}

LRESULT Presenter::HitTest(int x, int y)
{
    std::lock_guard lock(_uiMutex);
    const int px = int(x / _scale), py = int(y / _scale); // the pointer speaks in window pixels, the Ui in its own
    if (!_ui)
        return py < 48 ? HTCAPTION : HTCLIENT; // still a window that can be moved
    int bx = 0, by = 0;
    const int half = 24;
    if (_ui->Find("maxbtn", bx, by) && std::abs(px - bx) <= half && std::abs(py - by) <= half)
        return HTMAXBUTTON;
    return _ui->DragArea(px, py) ? HTCAPTION : HTCLIENT;
}

void Presenter::MouseAt(int x, int y)
{
    std::lock_guard lock(_uiMutex);
    if (_ui)
        _ui->MouseMove(int(x / _scale), int(y / _scale));
}

void Presenter::Event(const std::string& text, bool often)
{
    if (_log)
        fprintf(_log, "E\t%.4f\t%s\n", Clock::Qpc() - _started, text.c_str()), fflush(_log);
    if (!_history || often || ++_historyLines > 20000) // a run of weeks does not fill the disk
        return;
    fprintf(_history, "%10.2f  %s\n", Clock::Qpc() - _started, _historyLines == 20000 ? "the log is full" : text.c_str());
    fflush(_history);
}

void Presenter::Input(const std::function<void(Ui&)>& input)
{
    _activeUntil = Clock::Qpc() + 4.5; // past the Ui's own timers (tip 0.5 s, hiding 3 s)
    {
        std::lock_guard lock(_uiMutex);
        if (!_ui)
            return;
        input(*_ui);
    }
    Commands();
}

void Presenter::Resize(int width, int height)
{
    if (_options.renderWidth)
        width = _options.renderWidth, height = _options.renderHeight;
    _wantWidth = (std::max)(width, 1);
    _wantHeight = (std::max)(height, 1);
    _dirty = true;
}

void Presenter::SetScale(float scale)
{
    _scale = scale;
    _dirty = true;
    std::lock_guard lock(_uiMutex);
    if (_ui)
        _ui->Resize(_width, _height, _scale);
    Event("scale " + std::to_string(scale));
}

void Presenter::SetScreen(double hz, uint32_t width, uint32_t height)
{
    _screenHz = hz;
    _screenWidth = width;
    _screenHeight = height;
    _timer.SetRefresh(hz);
    Event("screen " + std::to_string(hz) + " Hz " + std::to_string(width) + "x" + std::to_string(height));
}

void Presenter::SetWindowState(bool visible, bool maximised, bool fullscreen)
{
    if (visible != _visible)
        Event(visible ? "visible" : "hidden");
    _visible = visible;
    _maximised = maximised;
    _fullscreen = fullscreen;
    _dirty = true;
}

void Presenter::SetForeground(bool foreground)
{
    if (_player)
        _player->SetForeground(foreground);
    if (foreground)
        OfferCopied();
}

void Presenter::Placement(int x, int y, int width, int height, bool maximised)
{
    _settings.x = x, _settings.y = y, _settings.width = width, _settings.height = height;
    _settings.maximised = maximised;
    _settings.placed = true;
}

void Presenter::ShowNotice(const std::string& text)
{
    _notice = text;
    _noticeUntil = Clock::Qpc() + 4;
    _activeUntil = _noticeUntil + 0.5;
    Event("notice " + text);
}

void Presenter::Open(const std::string& text)
{
    const player::Given given = player::Classify(text);
    if (given.kind == player::Given::Link)
        OpenLink(given.link, given.list);
    else if (given.kind == player::Given::Refused) // not into the log: it may be somebody's secret address
        Problem(text::NotALink);
    else
        OpenFile(text);
}

void Presenter::Problem(const std::string& why)
{
    if (_file.empty())
        _linkProblem = why, _dirty = true, Event("refused " + why);
    else
        ShowNotice(why);
}

void Presenter::Start(const MediaSource& source, double at)
{
    _player->Open(source, at);
    _player->SetVolume(_settings.volume);
    _player->SetMuted(_settings.muted);
    _status = {};
    _status.state = PlayerStatus::Opening;
    if (!_crashNotice.empty())
        ShowNotice(std::exchange(_crashNotice, ""));
    _openedAt = at;
    _shown = false;
    _appliedOnce = false;
    _dirty = true;
}

void Presenter::OpenFile(const std::string& file)
{
    CloseFile();
    DropLink();
    LeaveSite();
    Look(_playlist, {});
    _file = file;
    ++_videos;
    double at = 0;
    for (const player::Recent& r : _recent)
        if (r.path == file)
            at = player::ResumeAt(r.position, r.duration);
    Event("open at " + std::to_string(at) + " " + FileName(file)); // no folders: the log may be shown to others
    _subs = std::make_unique<SubtitleFeed>(file);
    const std::atomic<bool> never { false };
    Start(player::ById(_backend.sources, player::SourceLocal)->resolve({}, file, _decodes, never).video.qualities.front().source, at);
    PostMessageW(_window, WM_PLAYER_TITLE, 0, reinterpret_cast<LPARAM>(new std::wstring(Wide(FileName(file)))));
}

void Presenter::KeepFolder()
{
    const size_t cut = _file.find_last_of('\\');
    if (!_linkTitle.empty() || cut == std::string::npos)
        return;
    const std::vector<std::string> before = _folders;
    player::RememberFolder(_folders, _file.substr(0, cut == 2 ? 3 : cut)); // a drive keeps its last one
    if (_folders != before)
        WriteFile(fs::path(_options.data) / L"folders.txt", player::WriteFolders(_folders));
}

void Presenter::DropLink()
{
    _links->Cancel();
    _step = LinkStep::None;
    _link.clear();
    _next.clear();
    _forSearch = false;
    _linkProblem.clear();
    _dirty = true;
}

void Presenter::ReadAddOn()
{
    const youtube::AddOn a = _addOnFolder.empty() ? youtube::AddOn {} : _backend.state(_addOnFolder);
    _addOn.clear();
    _addOnWhy = a.installed || _addOnFolder.empty() ? std::string() : Replace(text::AskText, "{n}", std::llround(static_cast<double>(a.downloadBytes) / 1e6));
    if (a.ytdlp.empty() && a.deno.empty())
        return;
    _addOn = text::AddOnLine;
    _addOn.replace(_addOn.find("{y}"), 3, a.ytdlp.empty() ? "-" : a.ytdlp);
    _addOn.replace(_addOn.find("{d}"), 3, a.deno.empty() ? "-" : a.deno);
}

void Presenter::OpenLink(const std::string& pageLink, const std::string& list)
{
    CloseFile();
    DropLink();
    LeaveSite();
    _askedList = list;
    if (_addOnFolder.empty())
        return Problem(text::NoFolder);
    _link = pageLink;
    Event("link " + LinkName());
    Begin();
}

void Presenter::Follow(const std::string& pageLink, const std::string& list)
{
    if (_file.empty() || _addOnFolder.empty())
        return OpenLink(pageLink, list);
    _links->Cancel();
    _askedList = list;
    _next = pageLink;
    _installFailed = _forSearch = false;
    Event("next " + LinkName());
    Begin();
}

void Presenter::Begin()
{
    const player::Readiness ready = player::ClaimedBy(_backend.sources, Asked())->ready(_addOnFolder, Asked());
    if (ready.state == player::Readiness::CannotWork)
        return Cannot(player::CleanSentence(ready.why));
    if (ready.state != player::Readiness::NeedsAddOn)
        return Resolve();
    _addOnBytes = static_cast<double>(_backend.state(_addOnFolder).downloadBytes);
    _step = LinkStep::Ask;
    _dirty = true;
}

void Presenter::Cannot(const std::string& why, bool notYet)
{
    _step = LinkStep::Cannot;
    _notYet = notYet;
    _linkError = why;
    _dirty = true;
    Event((notYet ? "cannot play yet: " : "cannot play: ") + why);
}

// Asks once for a key; what came in the last 15 minutes is shown again without asking. Neither the key nor what comes is logged.
void Presenter::Look(Lookup& l, const std::string& key)
{
    if (l.key == key)
        return;
    l.links->Cancel();
    l.key = key;
    l.loading = false;
    l.error.clear();
    l.page = {};
    _dirty = true;
    if (key.empty())
        return;
    std::erase_if(_listed, [now = Clock::Qpc()](const auto& old) { return now - old.second.first > 15 * 60; });
    if (const auto at = _listed.find({ l.source, key }); at != _listed.end())
        return TakePage(l, at->second.second);
    l.loading = true;
    Event(key[0] == 'c' ? "list channel" : key[0] == 'p' ? "list playlist" : "list search");
    l.links->Start(player::Links::Job::List, key, {}, l.source);
}

void Presenter::TakePage(Lookup& l, player::Page page)
{
    l.page = std::move(page);
    if (l.key[0] == 'c') // not what is open
        for (player::Section& s : l.page.sections)
            std::erase_if(s.rows, [this](const player::Row& f) { return f.id == _file; });
}

const std::vector<player::Row>& Presenter::Playlist() const
{
    static const std::vector<player::Row> none;
    return _playlist.page.sections.empty() ? none : _playlist.page.sections.front().rows;
}

bool Presenter::LookupNews(Lookup& l)
{
    auto news = l.links->Take();
    if (!news || !news->done || !l.loading)
        return false;
    l.loading = false;
    l.error = news->needsAddOn ? std::string(text::ListNeedsAddOn) : news->error;
    if (l.error.empty())
        _listed[{ l.source, l.key }] = { Clock::Qpc(), news->page };
    TakePage(l, std::move(news->page));
    Event("listed " + std::to_string(l.page.Rows().size()) + (l.error.empty() ? "" : ": " + l.error));
    return true;
}

Presenter::Connection* Presenter::Signing()
{
    for (auto& [source, c] : _accounts)
        if (c.now.signing)
            return &c;
    return nullptr;
}

void Presenter::AccountNews()
{
    for (auto& [source, c] : _accounts)
    {
        if (!c.account->News())
            continue;
        player::Account::View now = c.account->Now();
        const std::string who = source == player::SourceTwitch ? "twitch: " : "crunchyroll: ";
        if (now.connected != c.now.connected)
            Event(who + (now.connected ? "connected" : "not connected")); // not as whom
        if (!now.problem.empty() && now.problem != c.now.problem)
            Event(who + now.problem);
        if (now.listed && !now.loading && c.now.loading)
            Event(who + std::to_string(now.live.Rows().size()) + (source == player::SourceTwitch ? " live" : " listed"));
        for (const auto& [is, was] : { std::pair(&now.found, &c.now.found), std::pair(&now.videos, &c.now.videos), std::pair(&now.recents, &c.now.recents) })
            if (is->done && !is->loading && was->loading)
                Event(who + (is->problem.empty() ? std::to_string(is->page.Rows().size()) + " found" : is->problem)); // not what
        c.now = std::move(now);
        _dirty = true;
    }
    const Connection* signing = Signing();
    const int minutes = !signing || signing->now.code.empty() ? 0 : (std::max)(1, static_cast<int>(std::ceil((signing->now.until - Clock::Qpc()) / 60)));
    if (std::exchange(_codeMinutes, minutes) != minutes)
        _dirty = true;
}

int Presenter::InList() const
{
    for (size_t k = 0; k < Playlist().size(); ++k)
        if (Playlist()[k].id == _file)
            return static_cast<int>(k);
    return -1;
}

void Presenter::PlayInList(int at)
{
    if (at >= 0 && at < static_cast<int>(Playlist().size()) && _step == LinkStep::None)
        Follow(std::string(Playlist()[at].id), _playlist.key.substr(1));
}

// At the end of a playlist's video the next one starts after 5 s, unless the user says no. If it does not start, it is not tried again.
void Presenter::UpNext()
{
    if (!AtEnd())
        _nextOff = false;
    if (_nextAt > 0 && Signing()) // its card is what the user looks at
        _nextOff = true;
    if (!AtEnd() || _nextOff || Signing() || _step != LinkStep::None || !Neighbour(1))
    {
        _nextAt = 0;
        return;
    }
    const double now = Clock::Qpc();
    if (_nextAt == 0)
        _nextAt = now + 5, Event("up next");
    _activeUntil = now + 0.5; // the bar moves
    _dirty = true;
    if (now < _nextAt)
        return;
    _nextOff = true;
    PlayInList(InList() + 1);
}

void Presenter::Lists()
{
    AccountNews();
    LookIntoFolders();
    if (_file.empty() && _step == LinkStep::None)
        Look(_playlist, {});
    UpNext();
    // the channel's list only when the end card shows it; a failed one is asked for again at the next end, not by itself
    // half a second: dragging the timeline to its end and back is not the end
    const double now = Clock::Qpc();
    _endedAt = !AtEnd() ? 0 : _endedAt > 0 ? _endedAt : now;
    Look(_channel, AtEnd() && now - _endedAt > 0.5 && !_resolved.channelId.empty() && !Neighbour(1) && !_playlist.loading ? "c" + _resolved.channelId : std::string());
    const bool changed = LookupNews(_channel) | LookupNews(_search) | LookupNews(_playlist) | LookupNews(_inside);
    if (changed || _pictures->News())
        _dirty = true;
    _pictures->Want(WantedPictures());
}

// Of the rows on screen and near them, as the Ui says
std::vector<std::string> Presenter::WantedPictures()
{
    const player::Account::View& of = Shown().now;
    const player::Page& inside = OnYouTube() ? _inside.page : of.videos.page;
    std::vector<player::Row> rows;
    std::string about; // the one picture beside them
    switch (_inView.list)
    {
    case UiInView::None: break;
    case UiInView::Found: rows = _search.page.Rows(); break;
    case UiInView::Account: rows = of.found.page.Rows(); break;
    case UiInView::Inside: rows = inside.Rows(); break;
    case UiInView::OnAir: rows = OnCrunchyroll() && _tab == player::TabWatchlist ? of.watchlist.page.Rows() : of.live.Rows(); break;
    case UiInView::Recent: rows = OnCrunchyroll() ? of.recents.page.Rows() : std::vector<player::Row>(); break; // the others' are thumbnails
    case UiInView::More: rows = !AtEnd() ? std::vector<player::Row>() : Neighbour(1) ? Following() : _channel.page.Rows(); break;
    }
    std::vector<std::string> links = player::PicturesAt(rows, _inView.first, _inView.end);
    if (OnYouTube() ? !_inside.key.empty() : of.opened)
        about = !inside.picture.empty() ? inside.picture : inside.About() ? of.of.picture : "";
    if (!about.empty())
        links.insert(links.begin(), about);
    return links;
}

void Presenter::Search(const std::string& typed)
{
    if (_file.empty()) // YouTube's field on Home takes links too
    {
        const player::Given given = player::Classify(typed);
        if (given.kind == player::Given::Link)
            return OpenLink(given.link, given.list);
        if (given.kind == player::Given::Refused)
            return Problem(text::NotALink);
        _linkProblem.clear();
    }
    const std::string words = youtube::SearchWords(typed);
    if (words.empty() || _addOnFolder.empty())
        return;
    if (!_search.error.empty()) // Enter again is the user's own second try
        _search.key.clear();
    if (player::ById(_backend.sources, player::SourceYouTube)->ready(_addOnFolder, "s" + words).state == player::Readiness::NeedsAddOn)
    {
        _links->Cancel();
        _addOnBytes = static_cast<double>(_backend.state(_addOnFolder).downloadBytes);
        _wantedWords = words;
        _forSearch = true;
        _step = LinkStep::Ask;
        _dirty = true;
        return;
    }
    Look(_search, "s" + words);
}

void Presenter::LeaveSite() // the clipboard is not looked at any more
{
    _site = -1;
    _siteNote.clear();
    _dirty = true;
}

void Presenter::OpenSite(int site)
{
    _site = site;
    _siteAt = Clock::Qpc();
    _copies = _backend.copies();
    _siteNote = Replace(text::SiteOpened, "{address}", std::string(text::Sites[site].shown));
    _dirty = true;
    Event(std::string("site ") + text::Sites[site].name);
    PostMessageW(_window, WM_PLAYER_BROWSER, 0, reinterpret_cast<LPARAM>(new std::string(text::Sites[site].address)));
}

// The clipboard is read once after a site was opened from here, and only if something was copied since
void Presenter::OfferCopied()
{
    if (_site >= 0 && Clock::Qpc() - _siteAt > 30 * 60)
        LeaveSite();
    if (_site < 0 || !_file.empty() || _step != LinkStep::None || Signing() || _backend.copies() == _copies)
        return;
    const std::string copied = player::CleanText(_backend.clipboard());
    if (!_ownCopy.empty() && copied == _ownCopy) // the sign-in's code
    {
        _copies = _backend.copies();
        return;
    }
    const player::Given given = player::Classify(copied);
    if (given.kind == player::Given::Link)
    {
        _offered = given.link;
        _offeredList = given.list;
        _step = LinkStep::Offer;
        Event("offer");
    }
    else
        _site = -1;
    _siteNote.clear();
    _dirty = true;
}

// The end card's rows: what comes next in the playlist
std::vector<player::Row> Presenter::Following() const
{
    const auto from = Playlist().begin() + InList() + 1;
    return { from, from + (std::min<ptrdiff_t>)(Playlist().end() - from, youtube::kListed) };
}

UiList Presenter::Show(const player::Page& page, bool loading, bool done, const std::string& error) const
{
    UiList out { Rows(page.Rows()), loading, done, error };
    for (const player::Section& s : page.sections)
        out.sections.push_back({ s.as, s.head, s.hint, s.none, s.rows.size() });
    out.about = page.About();
    out.line = page.line, out.text = page.text;
    out.picture = _pictures->Get(page.picture);
    return out;
}

std::vector<player::Row> Presenter::Channels() const
{
    std::vector<player::Row> out;
    for (const player::Recent& r : _recent)
        if (!r.channelId.empty() && !r.channel.empty() && out.size() < 8 && SourceOf(r.path) == player::SourceYouTube &&
            std::none_of(out.begin(), out.end(), [&](const player::Row& o) { return o.id == "c" + r.channelId; }))
            out.push_back({ .id = "c" + r.channelId, .title = r.channel, .opens = true, .head = r.channel });
    return out;
}

std::vector<UiRow> Presenter::Rows(const std::vector<player::Row>& rows) const
{
    std::vector<UiRow> out;
    for (const player::Row& r : rows)
        out.push_back({ r.title, r.detail, r.live ? text::Live : player::LengthText(r.duration), _pictures->Get(r.picture), r.id, r.opens, r.live });
    return out;
}

// For the log, which may be shown to others: of other sites the name only, an address there may hold somebody's key
std::string Presenter::LinkName() const { return youtube::SiteOf(Asked()) == youtube::Site::Other ? youtube::Service(Asked()) : Asked(); }

void Presenter::Install()
{
    _step = LinkStep::Install;
    _what.clear();
    _share = 0;
    _dirty = true;
    Event("add-on install");
    _links->Start(player::Links::Job::Install);
}

void Presenter::Resolve()
{
    _step = LinkStep::Resolve;
    _dirty = true;
    Event("resolve " + LinkName());
    _links->Start(player::Links::Job::Resolve, Asked(), _decodes);
}

void Presenter::LinkFailed(const std::string& why)
{
    _step = LinkStep::Failed;
    _over = false;
    _linkError = why;
    _dirty = true;
    Event("link failed: " + why);
}

void Presenter::LiveOver()
{
    _installFailed = false;
    _step = LinkStep::Failed;
    _over = true;
    _linkError = _linkTitle;
    _dirty = true;
    Event("live over");
}

// After more than a short pause a live stream goes on where it is now, not where it was left.
void Presenter::Play()
{
    if (_status.state == PlayerStatus::Ended)
        _player->Seek(0);
    if (Live() && _pausedAt > 0 && Clock::Qpc() - _pausedAt > 10 && _step == LinkStep::None)
        PlayQuality(_quality, 0, false);
    else
        _player->Play();
}

void Presenter::LinkNews()
{
    const auto news = _links->Take();
    if (!news)
        return;
    _dirty = true;
    if (!news->done)
    {
        _what = news->what, _share = news->share;
        return;
    }
    if (news->job == player::Links::Job::Remove)
    {
        ReadAddOn();
        if (!news->error.empty())
            Problem(news->error);
        return;
    }
    if (news->job == player::Links::Job::Install)
    {
        ReadAddOn();
        _installFailed = !news->error.empty();
        if (_installFailed)
            return LinkFailed(news->error);
        Event("add-on installed");
        if (_forSearch)
        {
            _step = LinkStep::None;
            _forSearch = false;
            Look(_search, "s" + _wantedWords);
        }
        else if (Asked().empty() || (_next.empty() && !_file.empty())) // an update
            _step = LinkStep::None;
        else
            Resolve();
        return;
    }
    _installFailed = false;
    if (news->needsAddOn)
    {
        _step = LinkStep::Ask;
        return;
    }
    if (!news->refused.empty())
        return Cannot(news->refused, true);
    if (!_next.empty())
    {
        if (!news->error.empty())
            return LinkFailed(news->error);
        const std::string link = _next;
        CloseFile();
        _link = link;
    }
    if (_file.empty() && news->error.empty() && !news->rows.empty()) // the link was the playlist's
    {
        _listed[{ _playlist.source, "p" + _askedList }] = { Clock::Qpc(), player::Page { .sections = { { .rows = news->rows } } } };
        _link = news->video.link;
    }
    if (Live() && (player::StreamOver(news->error) || (news->error.empty() && !news->video.live && !_over)))
        return LiveOver();
    if (!news->error.empty())
        return LinkFailed(news->error);
    // the same height as before if this is the open video again
    const bool again = !_file.empty();
    const int height = again && _quality >= 0 ? _resolved.qualities[_quality].height : _pickedHeight;
    const int quality = player::PickQuality(
        // above 1080p YouTube has only VP9 and AV1: not chosen by itself where the processor would have to decode them
        news->video.qualities, _decodes.av1 || _decodes.vp9 ? static_cast<int>(_screenHeight) : (std::min)(static_cast<int>(_screenHeight), 1080), height);
    if (quality < 0)
        return LinkFailed(text::NoStreams);
    const bool rejoin = again && !(Live() && !news->video.live); // not the recording of what was live: from its beginning
    _over = false;
    _resolved = news->video;
    _lost.Reopened(Clock::Qpc());
    PlayQuality(quality, rejoin ? _reopenAt : -1, rejoin && _reopenPaused);
}

// at below 0: where the recent list says
void Presenter::PlayQuality(int quality, double at, bool paused)
{
    const youtube::Quality& q = _resolved.qualities[quality];
    const std::string link = _link;
    const double rate = _resolved.live ? 1 : _player->MediaClock().Rate();
    if (_resolved.live)
        at = 0;
    _pausedAt = 0;
    _quality = quality;
    _step = LinkStep::None;
    if (_file.empty())
    {
        _file = link;
        ++_videos;
        Look(_playlist, _askedList.empty() ? std::string() : "p" + _askedList);
        _linkTitle = _resolved.title.empty() ? LinkName() : _resolved.title;
        _subs = std::make_unique<SubtitleFeed>(link); // a link has none beside it
        PostMessageW(_window, WM_PLAYER_TITLE, 0, reinterpret_cast<LPARAM>(new std::wstring(Wide(_linkTitle))));
    }
    if (at < 0)
    {
        at = 0;
        for (const player::Recent& r : _recent)
            if (r.path == link)
                at = player::ResumeAt(r.position, r.duration);
    }
    Event("open at " + std::to_string(at) + " " + LinkName() + " " + player::QualityName(q) + (paused ? " paused" : ""));
    MediaSource source = q.source;
    source.duration = _resolved.duration;
    Start(source, at);
    _player->SetSpeed(rate);
    if (paused)
        _player->Pause();
    _paused = paused;
}

double Presenter::Position() const { return _shown ? _status.position : _openedAt; }

void Presenter::CardAnswer(bool yes)
{
    if (_step == LinkStep::None)
    {
        if (Connection* c = Signing())
            yes ? c->account->Connect() : c->account->Cancel();
        return;
    }
    if (_step == LinkStep::Clear)
    {
        _step = LinkStep::None;
        _dirty = true;
        if (yes)
            Forget([this](const player::Recent& r) { return SourceOf(r.path) == _clearing; });
        return;
    }
    if (!yes)
    {
        Event("card no");
        _site = -1;
        if (_forSearch || !_next.empty()) // what was there before stays
        {
            _links->Cancel();
            _next.clear();
            _forSearch = _installFailed = false;
            _step = LinkStep::None;
            _dirty = true;
        }
        else if (_file.empty())
            DropLink();
        else
            CloseFile();
        return;
    }
    Event("card yes");
    if (_step == LinkStep::Offer)
    {
        _site = -1;
        return OpenLink(std::exchange(_offered, {}), std::exchange(_offeredList, {}));
    }
    if (_step == LinkStep::Ask || (_step == LinkStep::Failed && _installFailed))
        Install();
    else if (_step == LinkStep::Failed)
    {
        _lost = {};
        Resolve();
    }
}

// What the player says, with a link's addresses taken out of its sentences.
PlayerStatus Presenter::PlayerNow() const
{
    PlayerStatus s = _player->Status();
    if (!_linkTitle.empty())
        for (std::string* words : { &s.error, &s.soundProblem, &s.detail })
            *words = player::WithoutAddress(*words);
    return s;
}

bool Presenter::Take(double media)
{
    ShownPicturePtr picked = _player->Pick(media);
    if (!picked || picked == _current)
        return false;
    _current = std::move(picked);
    if (!std::exchange(_shown, true))
        KeepFolder(); // not before: a name that was typed or dropped may lead anywhere
    return true;
}

// Where the open file was left, for the Home screen and for next time.
void Presenter::Remember(bool withThumbnail)
{
    // Status may still describe the file before: trusted once a picture of this one was shown
    if (_file.empty() || !_current || !_shown || (_status.state == PlayerStatus::Failed && !_status.sourceLost) || (_status.duration <= 0 && !Live()) ||
        _file.find_first_of("\t\r\n") != std::string::npos || (!_linkTitle.empty() && youtube::Secret(_file)))
        return;
    player::Recent entry;
    entry.path = _file;
    entry.position = Live() ? 0 : _status.position;
    entry.duration = _status.duration;
    entry.detail = std::to_string(_status.height) + "p, " + std::to_string(std::lround(_status.sourceFps)) + " fps";
    entry.thumbnail = std::to_string(std::hash<std::string> {}(_file)) + ".thumb";
    entry.title = _linkTitle;
    entry.channel = _resolved.channel;
    entry.channelId = _resolved.channelId;
    const int source = SourceOf(_file);
    if (withThumbnail)
    {
        const Image image = _video->Thumbnail(*_current, ThumbWidth, ThumbHeight);
        WriteFile(fs::path(_options.data) / entry.thumbnail, std::string(image.pixels.begin(), image.pixels.end()));
        _thumbnails.erase(entry.thumbnail);
    }
    for (const player::Recent& old : player::Remember(_recent, std::move(entry), [this, source](const player::Recent& r) { return SourceOf(r.path) == source; }))
        if (!old.thumbnail.empty())
            DeleteFileW((fs::path(_options.data) / old.thumbnail).c_str());
    SaveRecent(source == player::SourceLocal, source != player::SourceLocal);
}

void Presenter::SaveRecent(bool local, bool others)
{
    if (local)
        WriteFile(fs::path(_options.data) / L"recent.txt", player::WriteLocal(_backend.sources, _recent));
    if (others)
        WriteFile(fs::path(_options.data) / L"history.txt", player::WriteHistory(_backend.sources, _recent));
}

void Presenter::Forget(const std::function<bool(const player::Recent&)>& which)
{
    bool local = false, others = false; // the file of the other sources may hold more by now: a second player's
    for (const player::Recent& old : player::Forget(_recent, which))
    {
        (SourceOf(old.path) == player::SourceLocal ? local : others) = true;
        if (!old.thumbnail.empty())
        {
            _thumbnails.erase(old.thumbnail);
            DeleteFileW((fs::path(_options.data) / old.thumbnail).c_str());
        }
    }
    SaveRecent(local, others);
    _dirty = true;
}

bool Presenter::HasRecent(int source)
{
    if (source == player::SourceCrunchyroll)
    {
        const player::Account::View& of = _accounts[source].now;
        return of.connected && !(of.recents.done && of.recents.problem.empty() && of.recents.page.Rows().empty());
    }
    return std::any_of(_recent.begin(), _recent.end(), [&](const player::Recent& r) { return SourceOf(r.path) == source; });
}

std::string Presenter::InFolder(const std::string& name) const { return _folder + (_folder.ends_with('\\') ? "" : "\\") + name; }

void Presenter::PickSource(int source)
{
    _settings.source = std::clamp(source, 0, player::Sources - 1);
    _tab = player::OpensOn(_settings.tabs[_settings.source], !HasRecent(_settings.source));
    if (_tab == player::TabWatchlist && _settings.source != player::SourceCrunchyroll)
        _tab = player::TabBrowse; // the Watchlist tab is Crunchyroll's only
    _linkProblem.clear(); // it stands under the field it was typed in
    SaveSettings();
    _dirty = true;
}

void Presenter::PickTab(int tab)
{
    const bool watch = _settings.source == player::SourceCrunchyroll && tab == player::TabWatchlist;
    _settings.tabs[_settings.source] = _tab = watch ? player::TabWatchlist : tab == player::TabBrowse ? player::TabBrowse : player::TabRecents;
    _linkProblem.clear();
    SaveSettings();
    _dirty = true;
}

void Presenter::OpenFolder(const std::string& folder)
{
    _folder = std::find(_folders.begin(), _folders.end(), folder) != _folders.end() ? folder : std::string();
    if (!_folder.empty())
        Event("folder read"), _look.Look(Wide(_folder));
    _dirty = true;
}

// The folders are read each time their list comes up, away from this thread. One that is not on this PC only when the user opens it:
// to look at it is to sign in to whatever computer has that name
void Presenter::LookIntoFolders()
{
    if (const bool show = OnFolders(); !std::exchange(_foldersShow, show) && show && !_folders.empty())
    {
        int read = 0;
        for (const std::string& f : _folders)
            if (player::OnThisPc(Wide(f)))
                ++read, _look.Look(Wide(f));
        Event("folders read by themselves: " + std::to_string(read) + " of " + std::to_string(_folders.size()));
    }
    if (_look.Take())
        _dirty = true;
}

void Presenter::CloseFile()
{
    if (_file.empty())
        return;
    Remember(true);
    _subs.reset();
    _current.reset();
    _player->Close();
    _file.clear();
    _linkTitle.clear();
    _resolved = {};
    _quality = -1;
    _lost = {};
    _paused = false;
    DropLink();
    _status = {};
    _dirty = true;
    PostMessageW(_window, WM_PLAYER_TITLE, 0, reinterpret_cast<LPARAM>(new std::wstring(Wide(text::AppName))));
}

void Presenter::SaveSettings() { WriteFile(fs::path(_options.data) / L"settings.txt", player::WriteSettings(_settings)); }

// What the Player is told: the user's choices, fitted to this file and this screen.
void Presenter::Apply(const PlayerStatus& status)
{
    const std::vector<GeneratorInfo>& generators = _player->Generators();
    std::vector<player::Choice> choices;
    for (const GeneratorInfo& g : generators)
        choices.push_back({ g.name, g.unavailable.empty(), _trouble.Failed(g.name) });
    const int chosen = player::ChooseGenerator(choices, _settings.generator);
    // the one in use gave up during this file
    if (_appliedOnce && _applied.multiplier > 1 && _applied.generator < static_cast<int>(generators.size()) && _applied.generator != chosen)
        if (const GeneratorInfo& old = generators[_applied.generator]; !old.unavailable.empty())
            ShowNotice(std::string(text::Generator(old.name)) + ": " + old.unavailable + ". " +
                       (chosen < 0 ? std::string(text::NoneLeft) : Replace(text::NowUsing, "{name}", std::string(text::Generator(generators[chosen].name)))));
    PlayerSettings s;
    for (size_t k = 0; k < choices.size(); ++k)
        s.avoided |= choices[k].crashed ? 1u << k : 0;
    s.generator = (std::max)(chosen, 0);
    s.multiplier = chosen < 0 ? 1
                              : player::ChooseMultiplier(status.sourceFps * _player->MediaClock().Rate(), _screenHz,
                                                         generators[chosen].maxCount, _settings.multiplier);
    if (!_visible) // nothing is seen: no pictures made in between
        s.multiplier = 1;
    s.neural = _settings.neural && _player->NeuralUnavailable().empty();
    s.neuralStrength = _settings.neuralStrength;
    s.ai = _settings.upscale == player::UpscaleAi;
    s.maxWidth = _screenWidth;
    s.maxHeight = _screenHeight;
    // What starts now for the first time may take the whole player down on a card nobody has tried: noted on the disk
    // before, taken back once it works
    const std::string starting = s.multiplier > 1 ? generators[chosen].name : "";
    const bool open = status.state == PlayerStatus::Playing || status.state == PlayerStatus::Opening || status.state == PlayerStatus::Buffering ||
                      status.state == PlayerStatus::Paused;
    if (status.stuck >= 0)
        _trouble.Hangs(generators[status.stuck].name);
    if (status.madeBy >= 0)
        _trouble.Works(generators[status.madeBy].name);
    if (status.neuralWorking)
        _trouble.Works(player::Trouble::Neural);
    if (_current && _current->ai)
        _trouble.Works(player::Trouble::Ai);
    // neither starts with a tiny picture, nor Neural Rendering with HDR
    const bool tiny = status.width && (std::min)(status.width, status.height) < 128;
    _trouble.Trying(open && !tiny ? starting : "", open && !tiny && s.neural && status.neuralProblem.empty(),
                    open && !tiny && s.ai && status.aiProblem.empty() && !status.aiIdle && status.width && status.width < _screenWidth && status.height < _screenHeight);
    if (_appliedOnce && s.generator == _applied.generator && s.multiplier == _applied.multiplier && s.neural == _applied.neural &&
        s.neuralStrength == _applied.neuralStrength && s.ai == _applied.ai && s.avoided == _applied.avoided && s.maxWidth == _applied.maxWidth && s.maxHeight == _applied.maxHeight)
        return;
    _applied = s;
    _appliedOnce = true;
    Event("apply generator " + std::to_string(s.generator) + " x" + std::to_string(s.multiplier) + " neural " + std::to_string(s.neural) + " ai " + std::to_string(s.ai));
    _player->Apply(s);
}

void Presenter::Control(const PlayerStatus& status)
{
    if (status.state != _lastPlayState)
    {
        static const char* const names[] = { "closed", "opening", "playing", "paused", "waiting for data", "ended", "failed" };
        _lastPlayState = status.state;
        Event(std::string("state ") + names[status.state] + (status.error.empty() ? "" : ": " + status.error));
    }
    const double now = Clock::Qpc();
    if (status.state == PlayerStatus::Playing || status.state == PlayerStatus::Buffering)
        _paused = false;
    else if (status.state == PlayerStatus::Paused || status.state == PlayerStatus::Ended)
        _paused = true;
    if (Live())
    {
        if (status.state != PlayerStatus::Paused)
            _pausedAt = 0;
        else if (_pausedAt == 0)
            _pausedAt = now;
        if (status.state == PlayerStatus::Ended && _step == LinkStep::None)
            LiveOver();
    }
    // a link's streams ran out (they live some hours, on this connection): resolve again and go on
    if (!_linkTitle.empty() && _step == LinkStep::None && status.state == PlayerStatus::Failed && status.sourceLost)
    {
        Event("source lost at " + std::to_string(Position()));
        Remember(false);
        _reopenAt = Position();
        _reopenPaused = _paused;
        if (_lost.Retry(now))
            Resolve();
        else
        {
            _installFailed = false;
            LinkFailed(Replace(text::LinkLost, "{service}", youtube::Service(_link)));
        }
    }
    Apply(status);
    if (status.state == PlayerStatus::Playing && now - _savedAt > 10)
    {
        _savedAt = now;
        Remember(false);
        SaveSettings();
    }
    const bool awake = status.state == PlayerStatus::Playing || status.state == PlayerStatus::Buffering;
    if (awake != _awake)
        PostMessageW(_window, WM_PLAYER_KEEP_AWAKE, _awake = awake, 0);
    if (_noticeUntil && now > _noticeUntil)
        _notice.clear(), _noticeUntil = 0, _dirty = true;
}

void Presenter::FolderState(UiState& s) const
{
    constexpr size_t kRows = 500;
    for (const std::string& f : _folders)
    {
        const player::FolderVideos* found = _look.Found(Wide(f));
        s.folders.push_back({ player::PlainName(f), found && found->read ? Replace(text::FindCount, "{n}", static_cast<long long>(found->names.size())) : "", "", nullptr, f, true });
    }
    if (_folder.empty())
        return;
    s.folder = player::PlainName(_folder);
    const player::FolderVideos* found = _look.Found(Wide(_folder));
    s.files.loading = !found;
    s.files.done = found != nullptr;
    if (!found)
        return;
    if (!found->read)
        s.files.error = text::FolderGone;
    s.filesMore = static_cast<int>(found->names.size());
    for (size_t k = 0; k < (std::min)(found->names.size(), kRows); ++k)
    {
        const std::string name = Utf8(found->names[k]), path = InFolder(name);
        double length = 0; // known of those that were played
        for (const player::Recent& r : _recent)
            if (r.path == path)
                length = r.duration;
        s.files.rows.push_back({ player::PlainName(name), "", player::LengthText(length), nullptr, path });
    }
}

void Presenter::AccountState(UiState& s)
{
    const player::Account::View& of = Shown().now;
    s.accountOffered = of.offered;
    s.blocked = of.why;
    s.connected = of.connected;
    s.accountName = of.name;
    s.onAir = Show(of.live, of.loading, of.listed, of.signing ? std::string() : of.problem);
    s.watch = Show(of.watchlist.page, of.watchlist.loading, of.watchlist.done, of.watchlist.problem);
    s.twitch = Show(of.found);
    s.opened = of.opened;
    s.inside = Show(of.videos);
    s.insideHead = of.videos.page.head.empty() ? of.of.head : of.videos.page.head;
    if (s.inside.about && of.videos.page.picture.empty()) // the one it was picked by
        s.inside.picture = _pictures->Get(of.of.picture);
    if (!OnCrunchyroll())
        return;
    s.recentFixed = true; // the account's list: nothing of it is kept here, and nothing can be taken out of it
    if (!of.connected)
        return;
    const player::Account::Results& r = of.recents;
    for (const player::Row& row : r.page.Rows())
        s.recent.push_back({ row.id, row.title, row.detail, static_cast<float>(row.watched), _pictures->Get(row.picture), row.live });
    s.recentFailed = !r.problem.empty() && !r.loading;
    s.recentKnown = r.done || r.loading;
    s.recentNote = s.recentFailed ? std::string(text::ListFailed) + " " + r.problem : r.loading && s.recent.empty() ? text::CrunchyWords.wait : s.recent.empty() ? "" : text::CrunchyRecentNote;
}

UiState Presenter::State(const PlayerStatus& status)
{
    UiState s;
    s.open = !_file.empty();
    s.paused = status.state == PlayerStatus::Paused || status.state == PlayerStatus::Ended || status.state == PlayerStatus::Failed;
    s.buffering = status.state == PlayerStatus::Opening || status.state == PlayerStatus::Buffering;
    s.fullscreen = _fullscreen;
    s.maximised = _maximised;
    if (status.state == PlayerStatus::Failed && !status.sourceLost)
        s.error = status.error;
    if (s.open)
        s.title = _linkTitle.empty() ? FileName(_file) : _linkTitle;
    s.linkProblem = _linkProblem;
    s.addOn = _addOn;
    s.quality = _quality;
    for (const youtube::Quality& q : _resolved.qualities)
        s.qualities.push_back(player::QualityName(q));
    switch (_step)
    {
    case LinkStep::None:
        if (const Connection* c = Signing())
        {
            s.signsTo = c == &_accounts[player::SourceCrunchyroll] ? player::SourceCrunchyroll : player::SourceTwitch;
            const text::Service& words = text::WordsOf(s.signsTo);
            s.signing = true;
            s.signCode = c->now.code;
            s.signMinutes = _codeMinutes;
            s.cardHead = words.head;
            s.cardText = c->now.ended ? c->now.problem : c->now.code.empty() ? words.codeWait : words.what;
            s.cardYes = c->now.ended ? text::SignNewCode : "";
            s.cardNo = text::Cancel;
        }
        break;
    case LinkStep::Ask:
        s.cardHead = text::AskHead;
        s.cardText = Replace(text::AskText, "{n}", std::llround(_addOnBytes / 1e6));
        s.cardYes = Asked().empty() && !_forSearch ? text::AddOnGet : text::DownloadAndPlay;
        s.cardNo = text::NotNow;
        break;
    case LinkStep::Install:
        s.cardHead = Asked().empty() && !_forSearch && !_addOn.empty() ? text::UpdateHead : text::InstallHead;
        s.cardText = text::Looking;
        s.cardShare = static_cast<float>(_share);
        if (!_what.empty())
        {
            s.cardText = Replace(text::Downloading, "{n}", std::llround(_share * 100));
            s.cardText.replace(s.cardText.find("{what}"), 6, _what);
        }
        s.cardNo = text::Cancel;
        break;
    case LinkStep::Resolve:
        s.cardHead = youtube::Service(Asked());
        s.cardText = Replace(text::Resolving, "{service}", youtube::Service(Asked()));
        s.cardNo = text::Cancel;
        break;
    case LinkStep::Offer:
        s.cardHead = text::OfferHead;
        s.cardLink = youtube::Secret(_offered) ? youtube::Service(_offered) : _offered.substr(_offered.find("://") + 3);
        s.cardText = Replace(text::OfferWhy, "{site}", std::string(text::Sites[(std::max)(_site, 0)].name));
        s.cardYes = text::PlayLink;
        s.cardNo = text::NotNow;
        break;
    case LinkStep::Clear:
        s.cardHead = Replace(text::ClearHead, "{source}", std::string(text::SourceNames[_clearing]));
        s.cardText = text::ClearText;
        s.cardYes = text::Clear;
        s.cardNo = text::Cancel;
        break;
    case LinkStep::Cannot:
        s.cardHead = _notYet ? text::NotYetHead : text::ErrorHead;
        s.cardText = _linkError;
        s.cardNo = text::Close;
        break;
    case LinkStep::Failed:
        s.cardHead = _over ? text::LiveOver : text::LinkFailed;
        if (Refused())
        {
            s.cardHead = Replace(text::RefusedHead, "{service}", youtube::Service(Asked()));
            s.cardMore = text::OpenInBrowser;
        }
        s.cardText = _linkError;
        s.cardYes = text::TryAgain;
        s.cardNo = text::Close;
        break;
    }
    if (status.height)
        s.detail = std::to_string(status.height) + "p, " + std::to_string(std::lround(status.sourceFps)) + " fps";
    s.position = status.position;
    s.duration = status.duration;
    s.live = Live();
    s.animate = _figureMoves;
    s.still = _figureStill;
    s.source = _settings.source;
    s.tab = _tab;
    s.fill = _fill, s.fills = _fills;
    s.buffered = status.bufferedTo;
    s.volume = _settings.volume;
    s.muted = _settings.muted;
    s.speed = _player->MediaClock().Rate();
    s.audioTrack = -1;
    for (const Track& t : status.tracks)
    {
        if (t.kind != Kind::Audio)
            continue;
        if (t.index == status.audioTrack)
            s.audioTrack = static_cast<int>(s.audioTracks.size());
        s.audioTracks.push_back(TrackName(t));
    }
    if (_subs)
    {
        s.subtitleTracks = _subs->Names();
        s.subtitleTrack = _subs->Selected();
    }
    for (const GeneratorInfo& g : _player->Generators())
        s.generators.push_back({ text::Generator(g.name), static_cast<int>(g.maxCount), g.never ? g.unavailable : "",
                                 g.never ? "" : !g.unavailable.empty() ? g.unavailable + text::ClickAgain : _trouble.Failed(g.name) ? text::CrashedBefore : "" });
    s.noGenerator = std::none_of(s.generators.begin(), s.generators.end(), [](const UiGenerator& g) { return g.unavailable.empty() && g.note.empty(); });
    s.generator = _applied.generator;
    s.multiplier = static_cast<int>(_applied.multiplier);
    s.sourceFps = status.sourceFps;
    s.screenHz = _screenHz;
    s.generationProblem = status.generationProblem;
    s.slowedTo = static_cast<int>(status.slowedTo);
    s.neural = _settings.neural;
    s.neuralStrength = _settings.neuralStrength;
    s.neuralUnavailable = _player->NeuralUnavailable();
    if (s.neuralUnavailable.empty())
        s.neuralUnavailable = status.neuralProblem;
    s.upscale = _settings.upscale;
    s.aiProblem = status.aiProblem;
    s.sharpen = _settings.sharpen;
    s.sharpenStrength = _settings.sharpenStrength;
    s.sharpenFailed = _video->Failed();
    if (_current)
    {
        const player::Rect r = player::VideoRect(_current->width, _current->height, _current->pixelAspect, _current->rotation, _width, _height);
        const player::Shown size = player::ShownSize(_current->sourceWidth, _current->sourceHeight, r.width, r.height);
        s.videoHeight = _current->rotation % 180 ? _current->sourceWidth : _current->sourceHeight;
        s.shownHeight = r.height;
        s.aiWorking = _current->ai;
        s.sharpened = !s.sharpenFailed && player::Sharpens(_settings.sharpen, _settings.sharpenStrength, size, _current->color.pq);
        s.shownSize = size == player::Shown::Enlarged ? 1 : size == player::Shown::Full ? 0 : -1;
    }
    s.notice = _notice;
    s.ended = AtEnd() && status.error.empty();
    s.started = _videos;
    s.siteNote = _siteNote;
    s.found = Show(_search);
    AccountState(s);
    if (OnYouTube())
    {
        s.channels = Rows(Channels());
        s.addOnWhy = _addOnWhy;
        s.opened = !_inside.key.empty();
        s.inside = Show(_inside);
        s.insideHead = _insideHead;
    }
    s.previous = Neighbour(-1), s.next = Neighbour(1);
    s.inList = s.previous || s.next;
    if (_nextAt > 0 && s.next)
        s.upNext = static_cast<float>((std::max)(_nextAt - Clock::Qpc(), 0.01)), s.upTitle = Playlist()[InList() + 1].title;
    if (s.ended && s.next)
    {
        s.channel = _resolved.channel.empty() ? text::ThisChannel : _resolved.channel;
        s.more.done = true;
        s.more.rows = Rows(Following());
    }
    else if (s.ended && !_channel.key.empty())
    {
        s.channel = _resolved.channel.empty() ? text::ThisChannel : _resolved.channel;
        s.more = Show(_channel);
    }
    s.endSource = SourceOf(_file);
    if (OnFolders())
        FolderState(s);
    if (!s.open || s.ended)
        for (const player::Recent& r : _recent)
        {
            if (r.path == _file || SourceOf(r.path) != (s.open ? s.endSource : s.source))
                continue;
            auto [at, added] = _thumbnails.try_emplace(r.thumbnail);
            if (added && !r.thumbnail.empty())
                at->second = LoadThumbnail(fs::path(_options.data) / r.thumbnail);
            const long long left = std::llround((std::max)(r.duration - r.position, 0.0) / 60);
            const std::vector<player::Row> onAir = r.duration <= 0 ? _accounts[player::SourceTwitch].now.live.Rows() : std::vector<player::Row> {};
            const bool live = std::any_of(onAir.begin(), onAir.end(), [&](const player::Row& l) { return l.id == r.path; });
            s.recent.push_back({ r.path, r.title.empty() ? player::PlainName(FileName(r.path)) : r.title,
                                 // nobody is asked for this: a channel may be live without the player knowing
                                 r.duration <= 0                ? std::string(live || SourceOf(r.path) != player::SourceTwitch ? text::LiveRecent : text::ChannelWord)
                                 : r.position > 0.95 * r.duration ? std::string(text::Watched)
                                 : left < 60                    ? Replace(text::MinutesLeft, "{n}", (std::max)(left, 1LL))
                                                                : Replace(Replace(text::HoursLeft, "{h}", left / 60), "{m}", left % 60),
                                 r.duration > 0 ? float(r.position / r.duration) : -1.0f, at->second, live });
        }
    return s;
}

void Presenter::Commands()
{
    std::vector<UiCommand> commands;
    {
        std::lock_guard lock(_uiMutex);
        commands = _ui->TakeCommands();
    }
    bool generatorChanged = false;
    for (const UiCommand& c : commands)
    {
        const int k = static_cast<int>(c.number);
        Event("command " + std::to_string(c.type) + " " + std::to_string(c.number),
              c.type == UiCommand::Seek || c.type == UiCommand::SetVolume || c.type == UiCommand::SetNeuralStrength || c.type == UiCommand::SetSharpenStrength || c.type == UiCommand::InView);
        _dirty = true;
        // by the UI's place in its list to FFmpeg's stream index
        const auto stream = [&](Kind kind) {
            int at = 0;
            for (const Track& t : _status.tracks)
                if (t.kind == kind && at++ == k)
                    return t.index;
            return -1;
        };
        switch (c.type)
        {
        case UiCommand::OpenLink:
        case UiCommand::PasteLink:
        {
            if (c.type == UiCommand::PasteLink && (_step != LinkStep::None || Signing())) // a message is to be answered first
                break;
            const player::Given given = player::Classify(c.text);
            if (c.type == UiCommand::PasteLink && _file.empty()) // into the box, to be looked at before it plays
            {
                if (given.kind != player::Given::Link && given.kind != player::Given::Refused)
                    break;
                PickSource(player::SourceLocal);
                _tab = player::TabBrowse; // not the user's pick: not remembered
                OpenFolder({});
                _linkProblem.clear();
                _fill = c.text.substr(0, 20000), ++_fills;
                if (given.kind == player::Given::Refused)
                    Problem(text::NotALink);
                break;
            }
            if (given.kind == player::Given::Link)
                OpenLink(given.link, given.list);
            // pasted outside the box: plain words are not ours to answer
            else if (given.kind == player::Given::Refused || (c.type == UiCommand::OpenLink && !c.text.empty()))
                Problem(text::NotALink);
            break;
        }
        case UiCommand::LinkEdited: _linkProblem.clear(), _dirty = true; break;
        case UiCommand::CardYes: CardAnswer(true); break;
        case UiCommand::CardNo: CardAnswer(false); break;
        case UiCommand::CardMore:
            if (Refused())
            {
                Event("browser " + LinkName());
                PostMessageW(_window, WM_PLAYER_BROWSER, 0, reinterpret_cast<LPARAM>(new std::string(Asked())));
                CardAnswer(false);
            }
            break;
        case UiCommand::Search: Search(c.text); break;
        case UiCommand::CancelSearch: Look(_search, {}); break;
        case UiCommand::ListAgain: _channel.key.clear(); break;
        case UiCommand::ConnectAccount: Shown().account->Connect(); break;
        case UiCommand::SignOut: Shown().account->SignOut(); break;
        case UiCommand::LookLive: Shown().account->Look(k == 1); break;
        case UiCommand::SearchTwitch: Shown().account->Find(youtube::SearchWords(c.text)); break; // the words are not logged
        case UiCommand::StopTwitch: Shown().account->Stop(); break;
        case UiCommand::LeaveInside: OnYouTube() ? Look(_inside, {}) : Shown().account->Back(); break;
        case UiCommand::OpenInside:
            if (OnYouTube())
            {
                const std::string page = c.text.empty() ? std::exchange(_inside.key, {}) : c.text;
                for (const player::Row& r : Channels())
                    if (r.id == page)
                        _insideHead = r.head, Look(_inside, page);
                break;
            }
        {
            Connection& a = Shown();
            if (c.text.empty())
                a.account->Open(a.now.of);
            std::vector<player::Row> rows = a.now.found.page.Rows(), more = a.now.live.Rows();
            rows.insert(rows.end(), more.begin(), more.end());
            if (const auto e = std::find_if(rows.begin(), rows.end(), [&](const player::Row& r) { return r.opens && r.id == c.text; }); e != rows.end())
                a.account->Open(*e);
            break;
        }
        case UiCommand::OpenSignIn:
            if (const Connection* a = Signing(); a && !a->now.page.empty())
                PostMessageW(_window, WM_PLAYER_BROWSER, 0, reinterpret_cast<LPARAM>(new std::string(a->now.page)));
            break;
        case UiCommand::CopyCode:
            if (const Connection* a = Signing(); a && !a->now.code.empty())
                _ownCopy = a->now.code, PostMessageW(_window, WM_PLAYER_COPY, 0, reinterpret_cast<LPARAM>(new std::string(_ownCopy)));
            break;
        case UiCommand::NextVideo:
            if (Neighbour(1))
                PlayInList(InList() + 1);
            break;
        case UiCommand::PreviousVideo:
            if (Neighbour(-1))
                PlayInList(InList() - 1);
            break;
        case UiCommand::CancelNext: _nextOff = true, _nextAt = 0; break;
        case UiCommand::PlayListed:
        case UiCommand::PlayFound:
        case UiCommand::PlayLive:
            if (_step == LinkStep::None && !c.text.empty())
                Follow(c.text, c.type == UiCommand::PlayListed && Neighbour(1) ? _playlist.key.substr(1) : std::string());
            break;
        case UiCommand::OpenSite:
            if (k >= 0 && k < static_cast<int>(std::size(text::Sites)))
                OpenSite(k);
            break;
        case UiCommand::SetQuality:
            if (k >= 0 && k < static_cast<int>(_resolved.qualities.size()) && k != _quality && _step == LinkStep::None)
            {
                _pickedHeight = _resolved.qualities[k].height;
                PlayQuality(k, Position(), _paused);
            }
            break;
        case UiCommand::UpdateAddOn:
        case UiCommand::RemoveAddOn:
            if (!_file.empty() || _addOnFolder.empty())
                break;
            DropLink();
            for (Lookup* l : { &_search, &_channel, &_playlist, &_inside }) // what still runs yt-dlp
                Look(*l, {});
            if (_addOn.empty() && c.type == UiCommand::UpdateAddOn) // none yet: what it is, and how large
            {
                _addOnBytes = static_cast<double>(_backend.state(_addOnFolder).downloadBytes);
                _step = LinkStep::Ask;
                break;
            }
            if (c.type == UiCommand::UpdateAddOn)
                Install();
            else
            {
                Event("add-on remove");
                _links->Start(player::Links::Job::Remove);
            }
            break;
        case UiCommand::GetAddOn:
            if (OnYouTube() && _step == LinkStep::None && !_addOnWhy.empty())
            {
                DropLink();
                Install();
            }
            break;
        case UiCommand::Play:
            Play();
            break;
        case UiCommand::Pause: _player->Pause(); break;
        case UiCommand::Seek: _player->Seek(c.number); break;
        case UiCommand::SetVolume: _player->SetVolume(_settings.volume = float(c.number)); break;
        case UiCommand::SetMuted: _player->SetMuted(_settings.muted = c.number != 0); break;
        case UiCommand::SetSpeed: _player->SetSpeed(c.number); break;
        case UiCommand::SetAudioTrack: _player->SelectAudio(stream(Kind::Audio)); break;
        case UiCommand::SetSubtitleTrack:
            if (_subs)
                _subs->Select(k);
            break;
        case UiCommand::SetGenerator:
            if (k >= 0 && k < static_cast<int>(_player->Generators().size()))
                _settings.generator = _player->Generators()[k].name, _trouble.Forgive(_settings.generator), _player->TryAgain(k);
            _settings.multiplier = 0;
            generatorChanged = true;
            break;
        case UiCommand::SetMultiplier:
        {
            if (generatorChanged) // the Ui lowering it to the new generator's limit, not the user's choice
                break;
            const auto& generators = _player->Generators();
            const uint32_t automatic = _applied.generator < static_cast<int>(generators.size())
                                           ? player::ChooseMultiplier(_status.sourceFps * _player->MediaClock().Rate(), _screenHz,
                                                                      generators[_applied.generator].maxCount, 0)
                                           : 1;
            _settings.multiplier = k == static_cast<int>(automatic) ? 0 : k; // choosing the screen's own is "automatic" again
            break;
        }
        case UiCommand::SetNeural: _settings.neural = c.number != 0; break;
        case UiCommand::SetNeuralStrength: _settings.neuralStrength = float(c.number); break;
        case UiCommand::SetUpscale: _settings.upscale = k == 1 ? player::UpscaleAi : player::UpscalePlain; break;
        case UiCommand::SetSharpen: _settings.sharpen = k; break;
        case UiCommand::SetSharpenStrength: _settings.sharpenStrength = float(c.number); break;
        case UiCommand::SetFullscreen: PostMessageW(_window, WM_PLAYER_FULLSCREEN, c.number != 0, 0); break;
        case UiCommand::OpenFileDialog: _nextOff = true, PostMessageW(_window, WM_PLAYER_OPEN_DIALOG, 0, 0); break;
        case UiCommand::OpenRecent:
        {
            const std::string file = c.text;
            if (const player::Given given = player::Classify(file); given.kind == player::Given::Link && !_file.empty())
                Follow(given.link);
            else
                Open(file);
            break;
        }
        case UiCommand::PickSource: PickSource(k); break;
        case UiCommand::PickTab: PickTab(k); break;
        case UiCommand::RemoveRecent: Forget([&](const player::Recent& r) { return r.path == c.text; }); break;
        case UiCommand::ClearRecent:
            if (_file.empty() && _step == LinkStep::None && !Signing() && !OnCrunchyroll())
                _step = LinkStep::Clear, _clearing = _settings.source;
            break;
        case UiCommand::InView: _inView = UiInView::Of(c.number); break;
        case UiCommand::OpenFolder: OpenFolder(c.text); break;
        case UiCommand::LeaveFolder: OpenFolder({}); break;
        case UiCommand::PlayFile:
            if (const player::FolderVideos* found = _folder.empty() ? nullptr : _look.Found(Wide(_folder)))
                if (std::any_of(found->names.begin(), found->names.end(), [&](const std::wstring& name) { return InFolder(Utf8(name)) == c.text; }))
                    OpenFile(c.text);
            break;
        case UiCommand::GoHome: CloseFile(); break;
        case UiCommand::Minimise: PostMessageW(_window, WM_PLAYER_MINIMISE, 0, 0); break;
        case UiCommand::ToggleMaximise: PostMessageW(_window, WM_PLAYER_MAXIMISE, 0, 0); break;
        case UiCommand::Close: PostMessageW(_window, WM_PLAYER_CLOSE, 0, 0); break;
        }
    }
}

void Presenter::Media(int command)
{
    switch (command)
    {
    case APPCOMMAND_MEDIA_PLAY_PAUSE:
    case APPCOMMAND_MEDIA_PLAY:
    case APPCOMMAND_MEDIA_PAUSE:
        if (_file.empty())
            return;
        if (command == APPCOMMAND_MEDIA_PAUSE || (command == APPCOMMAND_MEDIA_PLAY_PAUSE && _status.state != PlayerStatus::Paused &&
                                                  _status.state != PlayerStatus::Ended))
            _player->Pause();
        else
            Play();
        break;
    case APPCOMMAND_MEDIA_STOP: CloseFile(); break;
    case APPCOMMAND_MEDIA_NEXTTRACK:
        if (Neighbour(1))
            PlayInList(InList() + 1);
        else
            _player->Seek(_status.position + 30);
        break;
    case APPCOMMAND_MEDIA_PREVIOUSTRACK:
        if (Neighbour(-1))
            PlayInList(InList() - 1);
        else
            _player->Seek((std::max)(_status.position - 10, 0.0));
        break;
    }
    _activeUntil = Clock::Qpc() + 4.5;
}

void Presenter::CreateSwapChain()
{
    ComPtr<IDXGIFactory4> factory;
    Check(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "CreateDXGIFactory2");
    DXGI_SWAP_CHAIN_DESC1 desc {};
    desc.Width = _width = _wantWidth;
    desc.Height = _height = _wantHeight;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 3;
    desc.Scaling = _options.renderWidth ? DXGI_SCALING_STRETCH : DXGI_SCALING_NONE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    ComPtr<IDXGISwapChain1> swap;
    Check(factory->CreateSwapChainForHwnd(_gpu->Queue(), _window, &desc, nullptr, nullptr, &swap), "creating the swap chain");
    Check(factory->MakeWindowAssociation(_window, DXGI_MWA_NO_WINDOW_CHANGES | DXGI_MWA_NO_ALT_ENTER), "MakeWindowAssociation");
    Check(swap.As(&_swap), "swap chain");
    Check(_swap->SetMaximumFrameLatency(1), "SetMaximumFrameLatency");
    _waitable = _swap->GetFrameLatencyWaitableObject();
    D3D12_DESCRIPTOR_HEAP_DESC heap { D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 3 };
    Check(_gpu->Device()->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&_rtv)), "RTV heap");
    Check(_gpu->Device()->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&_fence)), "CreateFence");
    D3D12_QUERY_HEAP_DESC queries { D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 32 };
    Check(_gpu->Device()->CreateQueryHeap(&queries, IID_PPV_ARGS(&_queries)), "queries");
    _stamps = _gpu->Buffer(32 * 8, D3D12_HEAP_TYPE_READBACK);
    SizeBuffers();
}

void Presenter::SizeBuffers()
{
    if (_buffers[0])
    {
        _gpu->WaitIdle();
        for (auto& b : _buffers)
            b.Reset();
        Check(_swap->ResizeBuffers(3, _width = _wantWidth, _height = _wantHeight, DXGI_FORMAT_UNKNOWN,
                                   DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT),
              "ResizeBuffers");
        Event("buffers " + std::to_string(_width) + "x" + std::to_string(_height), true);
    }
    D3D12_CPU_DESCRIPTOR_HANDLE view = _rtv->GetCPUDescriptorHandleForHeapStart();
    for (UINT i = 0; i < 3; ++i)
    {
        Check(_swap->GetBuffer(i, IID_PPV_ARGS(&_buffers[i])), "GetBuffer");
        _gpu->Device()->CreateRenderTargetView(_buffers[i].Get(), nullptr, view);
        view.ptr += _gpu->Device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    }
    std::lock_guard lock(_uiMutex);
    _ui->Resize(_width, _height, _scale);
}

bool Presenter::UpdateSubtitles(double media)
{
    if (!_subs)
        return false;
    if (const std::string problem = _subs->TakeProblem(); !problem.empty())
    {
        Event("subtitles: " + problem);
        ShowNotice(text::SubtitleProblem);
    }
    if (!_current)
        return false;
    SubtitleFeed::View view;
    view.width = _width, view.height = _height;
    view.video = player::VideoRect(_current->width, _current->height, _current->pixelAspect, _current->rotation, _width, _height);
    view.videoWidth = static_cast<int>(_status.width), view.videoHeight = static_cast<int>(_status.height);
    if (_current->rotation % 180 != 0)
        std::swap(view.videoWidth, view.videoHeight);
    Clock& clock = _player->MediaClock();
    return _subs->Update(media, clock.Rate(), clock.Paused(), _screenHz, view);
}

void Presenter::Present()
{
    if (_width != _wantWidth || _height != _wantHeight)
        SizeBuffers();
    WaitForSingleObject(_waitable, 100);
    RunPosted(); // the newest input
    if (_width != _wantWidth || _height != _wantHeight)
        SizeBuffers();

    const double now = Clock::Qpc();
    const player::VblankTimer::Target target = _timer.Predict(now);
    Clock& clock = _player->MediaClock();
    double media = clock.Now();
    if (!clock.Paused())
        media += (target.time - clock.Time()) * clock.Rate(); // the media time when this picture is on the screen
    if (!_file.empty())
        Take(media);
    _status = PlayerNow();
    UpdateSubtitles(media);
    {
        const UiState state = State(_status);
        std::lock_guard lock(_uiMutex);
        _ui->Update(state, now);
    }
    Commands();

    const UINT index = _swap->GetCurrentBackBufferIndex();
    ID3D12Resource* buffer = _buffers[index].Get();
    D3D12_CPU_DESCRIPTOR_HANDLE view = _rtv->GetCPUDescriptorHandleForHeapStart();
    view.ptr += SIZE_T { index } * _gpu->Device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    ID3D12GraphicsCommandList* list = _gpu->Begin();
    const UINT slot = static_cast<UINT>(_frame % 16) * 2;
    const uint64_t value = ++_frame;
    list->EndQuery(_queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, slot);
    Gpu::Barrier(list, buffer, kPresent, kTarget);
    const float black[4] = { 0, 0, 0, 1 };
    list->ClearRenderTargetView(view, black, 0, nullptr);
    if (!_file.empty() && _current)
    {
        _video->SetSharpen(_settings.sharpen, _settings.sharpenStrength);
        _video->Draw(list, view, *_current, _width, _height, _fence.Get(), value, now);
        // over the video, under the controls
        if (const SubtitlePicture* picture = _subs ? _subs->Picture() : nullptr)
        {
            try
            {
                _overlay->Record(list, buffer, *picture);
            }
            catch (const std::exception& e) // the video goes on without them
            {
                Event(std::string("subtitles: ") + e.what());
                ShowNotice(text::SubtitleProblem);
                _subs->Select(-1);
            }
        }
    }
    {
        std::lock_guard lock(_uiMutex);
        _ui->Render(list, view, value, _fence->GetCompletedValue());
    }
    Gpu::Barrier(list, buffer, kTarget, kPresent);
    list->EndQuery(_queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, slot + 1);
    list->ResolveQueryData(_queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, slot, 2, _stamps.Get(), slot * 8);
    _gpu->Submit();
    Check(_gpu->Queue()->Signal(_fence.Get(), value), "Signal");
    _overlay->Submitted(_fence.Get(), value);
    if (_current)
        _current->UsedUntil(_fence.Get(), value);
    const double cpu = (Clock::Qpc() - now) * 1000;

    if (_shot)
    {
        _shot = false;
        const Image image = _gpu->Read(buffer, kPresent); // our own back buffer, not the desktop
        const std::string head = std::to_string(image.width) + " " + std::to_string(image.height) + "\n";
        WriteFile(fs::path(_options.shots) / (L"shot" + std::to_wstring(_shots++) + L".rgba"),
                  head + std::string(image.pixels.begin(), image.pixels.end()));
        Event("shot");
    }

    const HRESULT hr = _swap->Present(1, 0);
    Check(hr, "Present");
    UINT id = 0;
    Check(_swap->GetLastPresentCount(&id), "GetLastPresentCount");
    _timer.Submitted(id, now, target);
    Record& r = _records[id % std::size(_records)];
    if (r.id > _written)
    {
        WriteRecord(r, nullptr); // the statistics never got that far
        _written = r.id;
    }
    r = { id, now, target.time, media, cpu, _current ? _current->number : 0, _current && _current->isSource,
          _status.state == PlayerStatus::Playing };
    _lastId = id;
    Statistics();
}

void Presenter::Statistics()
{
    DXGI_FRAME_STATISTICS s {};
    if (FAILED(_swap->GetFrameStatistics(&s))) // also "disjoint" at the start and after mode changes
        return;
    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    player::VblankTimer::Result shown;
    const bool found = _timer.Statistics(s.PresentCount, s.PresentRefreshCount, s.SyncRefreshCount,
                                         double(s.SyncQPCTime.QuadPart) / double(frequency.QuadPart), shown);
    if (!found)
        return;
    // presents older than this one were replaced or never reported
    for (uint32_t id = (std::max)(_written + 1, s.PresentCount > 15 ? s.PresentCount - 15 : 1u); id <= s.PresentCount; ++id)
        if (_records[id % std::size(_records)].id == id)
            WriteRecord(_records[id % std::size(_records)], id == s.PresentCount ? &shown : nullptr);
    _written = s.PresentCount;
}

void Presenter::WriteRecord(const Record& r, const player::VblankTimer::Result* shown)
{
    ++_sum.presents;
    if (r.playing && _sum.lastNumber && r.number)
        _sum.repeats += r.number == _sum.lastNumber; // no count of skips: numbers are in the order made, not shown
    _sum.lastNumber = r.playing ? r.number : 0;
    if (r.playing && _sum.lastAt)
        _sum.slow += static_cast<uint64_t>((std::max)(std::llround((r.at - _sum.lastAt) / _timer.Period()) - 1, 0LL));
    _sum.lastAt = r.playing ? r.at : 0;
    int gap = 0;
    double error = 0, sync = 0;
    if (shown)
    {
        // vblanks between two presents in a row that got no picture of their own
        if (r.playing && _sum.lastShown && r.id > _sum.lastShownId)
            gap = static_cast<int>(int64_t(shown->shown - _sum.lastShown) - int64_t(r.id - _sum.lastShownId));
        _sum.lastShown = r.playing ? shown->shown : 0;
        _sum.lastShownId = r.id;
        _sum.missed += (std::max)(gap, 0);
        _sum.late += shown->late > 0;
        error = (shown->time - r.intended) * 1000;
        ++_sum.seen;
        _sum.errorSum += std::abs(error);
        _sum.errorMax = (std::max)(_sum.errorMax, std::abs(error));
        // the media clock at the moment the picture really was on the screen, against the time the picture was picked for
        Clock& clock = _player->MediaClock();
        if (!clock.Paused())
            sync = (r.media - (clock.Now() - (clock.Time() - shown->time) * clock.Rate())) * 1000;
    }
    if (!_log)
        return;
    double gpu = 0;
    uint64_t* t = nullptr;
    uint64_t frequency = 0;
    const UINT slot = static_cast<UINT>((_frame - 1 - (_lastId - r.id)) % 16) * 2;
    const D3D12_RANGE range { slot * 8, slot * 8 + 16 };
    if (SUCCEEDED(_stamps->Map(0, &range, reinterpret_cast<void**>(&t))))
    {
        _gpu->Queue()->GetTimestampFrequency(&frequency);
        if (frequency && t[slot + 1] >= t[slot])
            gpu = double(t[slot + 1] - t[slot]) * 1000 / double(frequency);
        const D3D12_RANGE none {};
        _stamps->Unmap(0, &none);
    }
    fprintf(_log, "P\t%u\t%.4f\t%llu\t%d\t%d\t%.4f\t%.4f\t", r.id, r.at - _started, static_cast<unsigned long long>(r.number), r.source,
            r.playing, r.media, r.intended - _started);
    if (shown)
        fprintf(_log, "%llu\t%.3f\t%d\t%d\t%.3f", static_cast<unsigned long long>(shown->shown), error, shown->late, gap, sync);
    else
        fprintf(_log, "-\t-\t-\t-\t-");
    fprintf(_log, "\t%.3f\t%.3f\n", r.cpu, gpu);
}

void Presenter::Summary()
{
    if (!_log)
        return;
    fprintf(_log,
            "S\tpresents %llu (%llu with screen times), repeated %llu, missed vblanks %llu (by present times %llu), late %llu, "
            "intended-to-real mean %.3f ms max %.3f ms, refresh %.3f Hz, latency %d, debug errors %llu\n",
            (unsigned long long) _sum.presents, (unsigned long long) _sum.seen, (unsigned long long) _sum.repeats,
            (unsigned long long) _sum.missed, (unsigned long long) _sum.slow,
            (unsigned long long) _sum.late,
            _sum.seen ? _sum.errorSum / _sum.seen : 0.0, _sum.errorMax, 1 / _timer.Period(), _timer.Latency(),
            (unsigned long long) (_gpu ? _gpu->DebugErrors() : 0));
}

void Presenter::Loop()
{
    _gpu = std::make_unique<Gpu>(_options.debugLayer, _options.adapter);
    Event("adapter " + Utf8(_gpu->Name()));
    _player = std::make_unique<Player>(*_gpu, _options.folder);
    {
        auto ui = std::make_unique<Ui>(_gpu->Device(), DXGI_FORMAT_R8G8B8A8_UNORM, fs::path(_options.folder) / L"ui",
                                       [this](const std::string& m) { Event(m); },
                                       [clipboard = _backend.clipboard] { return player::CleanText(clipboard()); });
        std::lock_guard lock(_uiMutex);
        _ui = std::move(ui);
    }
    _video = std::make_unique<Video>(*_gpu, _options.folder + L"\\sharpen", [this](const std::string& m) { Event(m); });
    _overlay = std::make_unique<SubtitleOverlay>(*_gpu, DXGI_FORMAT_R8G8B8A8_UNORM);
    _decodes = CardDecodes(_gpu->Device());
    Event(std::string("decodes av1 ") + (_decodes.av1 ? "1" : "0") + " vp9 " + (_decodes.vp9 ? "1" : "0"));
    // only a full path: a yt-dlp.exe is never taken from the current directory
    const fs::path data(_options.data);
    _addOnFolder = data.is_absolute() ? data / L"youtube" : fs::path();
    _links = std::make_unique<player::Links>(_backend, _addOnFolder);
    for (Lookup* l : { &_channel, &_search, &_playlist, &_inside })
        l->links = std::make_unique<player::Links>(_backend, _addOnFolder);
    _pictures = std::make_unique<player::Pictures>(_backend);
    for (const auto& [source, file] : { std::pair(player::SourceTwitch, L"twitch.key"), std::pair(player::SourceCrunchyroll, L"crunchyroll.key") })
    {
        Connection& c = _accounts[source];
        c.account = std::make_unique<player::Account>(*player::ById(_backend.sources, source), data.is_absolute() ? data / file : fs::path());
        c.now = c.account->Now();
    }
    if (_settings.source == player::SourceCrunchyroll) // it was not known whether it is connected
        _tab = player::OpensOn(_settings.tabs[_settings.source], !HasRecent(_settings.source));
    ReadAddOn();
    RunPosted(); // the window's size, scale and screen
    CreateSwapChain();
    if (!_options.file.empty())
        Open(_options.file);

    const HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    const auto sleep = [&](double seconds) {
        LARGE_INTEGER due;
        due.QuadPart = -static_cast<LONGLONG>(seconds * 1e7);
        SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
        const HANDLE handles[] = { _wake, timer };
        WaitForMultipleObjects(2, handles, FALSE, 1000);
    };
    bool removed = false;
    while (!_stop)
    {
        RunPosted();
        const double now = Clock::Qpc();
        if (_options.removeDeviceAfter > 0 && !removed && now - _started > _options.removeDeviceAfter)
        {
            removed = true;
            ComPtr<ID3D12Device5> device;
            Check(_gpu->Device()->QueryInterface(IID_PPV_ARGS(&device)), "ID3D12Device5");
            device->RemoveDevice();
        }
        Check(_gpu->Device()->GetDeviceRemovedReason(), "the graphics device");
        LinkNews();
        _status = _file.empty() ? PlayerStatus {} : PlayerNow();
        if (_status.soundProblem != _soundProblem)
        {
            _soundProblem = _status.soundProblem;
            if (std::string shown = _soundProblem; !shown.empty())
            {
                shown[0] = static_cast<char>(toupper(static_cast<unsigned char>(shown[0])));
                ShowNotice(shown);
            }
        }
        Control(_status);
        Lists();

        if (!_visible)
        {
            // no drawing; pictures are still taken so that the pipeline and the sound go on
            if (!_file.empty())
                Take(_player->MediaClock().Now());
            sleep(0.01);
            continue;
        }
        const bool moving = !_file.empty() && (_status.state == PlayerStatus::Playing || _status.state == PlayerStatus::Buffering ||
                                               _status.state == PlayerStatus::Opening);
        // anything that changes without input: a seek's picture, status texts, the recent list
        if (_status.detail != _detail)
            Event("problem " + (_detail = _status.detail));
        const std::string state = std::to_string(_status.state) + _status.error + _status.generationProblem + _status.neuralProblem + _status.aiProblem + std::to_string(_status.slowedTo) +
                                  std::to_string(_status.position) + std::to_string(_status.tracks.size()) + _notice + _file;
        if (!moving && !_file.empty() && Take(_player->MediaClock().Now()))
            _dirty = true;
        if (!moving && !_file.empty() && UpdateSubtitles(_player->MediaClock().Now()))
            _dirty = true;
        if (state != _lastState)
            _lastState = state, _dirty = true;
        const bool caret = [&] {
            std::lock_guard lock(_uiMutex);
            return _ui->Typing() && now - _drawnAt > 0.25; // it blinks
        }();
        BOOL wanted = TRUE; // Windows' own setting: "Animation effects"
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &wanted, 0);
        if (_figureStill != !wanted)
            _figureStill = !wanted, _dirty = true;
        const bool front = wanted && _file.empty() && GetForegroundWindow() == _window; // not beside a game
        if (front != _figureMoves)
            _figureMoves = front, _dirty = true;
        const bool animating = [&] {
            std::lock_guard lock(_uiMutex);
            return front && _ui->Animating();
        }();
        if (!moving && !_dirty && !caret && now >= _activeUntil && !_video->Pending() && !(animating && now - _drawnAt > 1.0 / 65))
        {
            sleep(animating ? 0.002 : 0.03); // the screen keeps the picture; nothing to draw
            continue;
        }
        _dirty = false;
        _drawnAt = now;
        Present();
        const bool hidden = [&] {
            std::lock_guard lock(_uiMutex);
            return _ui->CursorHidden();
        }();
        if (hidden != _cursorHidden)
            PostMessageW(_window, WM_PLAYER_CURSOR, _cursorHidden = hidden, 0);
    }
    CloseHandle(timer);
    for (auto& [source, c] : _accounts)
        c.account->Leave(); // all of them at once: their ends are waited for one after the other
    _links.reset(); // cancels what runs
    for (Lookup* l : { &_channel, &_search, &_playlist, &_inside })
        l->links.reset();
    _pictures.reset();
    _trouble.Trying("", false); // closed by the user
    RunPosted(); // the window's place
    Remember(true);
    SaveSettings();
}

void Presenter::Run()
{
    SetThreadDescription(GetCurrentThread(), L"presenter");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    _started = Clock::Qpc();
    // shared for reading: the log can be followed while the player runs
    if (!_options.log.empty() && (_log = _wfsopen(_options.log.c_str(), L"wb", _SH_DENYWR)))
        fprintf(_log, "# P id t number source playing media intended shown_vblank error_ms late gap sync_ms cpu_ms gpu_ms\n");
    std::error_code ignored;
    fs::create_directories(_options.data, ignored);
    if (_options.clearRecent) // the logs name videos too
    {
        DeleteFileW((fs::path(_options.data) / L"log.txt").c_str());
        DeleteFileW((fs::path(_options.data) / L"log-before.txt").c_str());
    }
    {
        // the run before is kept: after a problem people start the player again first
        const std::wstring path = (fs::path(_options.data) / L"log.txt").wstring();
        MoveFileExW(path.c_str(), (fs::path(_options.data) / L"log-before.txt").c_str(), MOVEFILE_REPLACE_EXISTING);
        if ((_history = _wfsopen(path.c_str(), L"wb", _SH_DENYWR)))
            fprintf(_history, "F5Low Player, what it did (seconds since its start). It stays on this computer.\n");
    }
    const auto remembered = [&] {
        return player::ReadRemembered(_backend.sources, ReadFile(fs::path(_options.data) / L"recent.txt"), ReadFile(fs::path(_options.data) / L"history.txt"));
    };
    if (_options.clearRecent)
    {
        for (const player::Recent& r : remembered())
            if (!r.thumbnail.empty())
                DeleteFileW((fs::path(_options.data) / r.thumbnail).c_str());
        DeleteFileW((fs::path(_options.data) / L"recent.txt").c_str());
        DeleteFileW((fs::path(_options.data) / L"history.txt").c_str());
        DeleteFileW((fs::path(_options.data) / L"folders.txt").c_str());
    }
    _recent = remembered();
    for (const player::Recent& r : player::ReadRecent(ReadFile(fs::path(_options.data) / L"recent.txt")))
        if (SourceOf(r.path) != player::SourceLocal) // written before there was a history.txt
        {
            SaveRecent(true, true);
            break;
        }
    _folders = player::ReadFolders(ReadFile(fs::path(_options.data) / L"folders.txt"));
    _tab = player::OpensOn(_settings.tabs[_settings.source], !HasRecent(_settings.source));
    const fs::path trouble = fs::path(_options.data) / L"trouble.txt";
    // a second player beside this one: the first may be in the middle of a start
    const std::string mutex = "F5LowPlayer." + std::to_string(std::hash<std::wstring> {}(_options.data));
    const HANDLE one = CreateMutexA(nullptr, FALSE, mutex.c_str());
    const bool alone = GetLastError() != ERROR_ALREADY_EXISTS;
    std::string names;
    for (const std::string& name : alone ? _trouble.Read(ReadFile(trouble)) : std::vector<std::string> {})
    {
        const bool neural = name == player::Trouble::Neural;
        if (neural)
            _settings.neural = false;
        const bool ai = name == player::Trouble::Ai;
        if (ai)
            _settings.upscale = player::UpscalePlain;
        Event("ended while starting " + name);
        names += (names.empty() ? "" : text::OrWord) + std::string(neural ? text::Neural : ai ? text::AiUpscale : text::Generator(name));
    }
    if (!names.empty())
        _crashNotice = Replace(text::CrashNotice, "{name}", names);
    if (alone)
        _trouble.save = [trouble](const std::string& data) {
        if (data.empty())
            DeleteFileW(trouble.c_str());
        else
            WriteFile(trouble, data);
    };
    if (alone)
        _trouble.save(_trouble.Write());

    try
    {
        Loop();
    }
    catch (const std::exception& e)
    {
        const bool lost = _gpu && FAILED(_gpu->Device()->GetDeviceRemovedReason());
        const std::string what = player::WithoutAddress(e.what());
        const std::string why = !_gpu ? std::string(text::NoGpu) : lost ? std::string(text::GpuLost) : std::string(text::Failed) + what;
        Event("fatal: " + what);
        PostMessageW(_window, WM_PLAYER_FATAL, 0, reinterpret_cast<LPARAM>(new std::wstring(Wide(why))));
        SaveSettings();
    }
    for (uint32_t id = _written + 1; id <= _lastId; ++id)
        if (_records[id % std::size(_records)].id == id && _fence)
            WriteRecord(_records[id % std::size(_records)], nullptr);
    Summary();

    // the pictures before the Player, the Player before its device
    if (_gpu)
    {
        try
        {
            _gpu->WaitIdle();
        }
        catch (const std::exception&)
        {
        }
    }
    _current.reset();
    {
        std::lock_guard lock(_uiMutex);
        _ui.reset();
    }
    _video.reset();
    _subs.reset();
    _overlay.reset();
    for (auto& b : _buffers)
        b.Reset();
    if (_waitable)
        CloseHandle(_waitable);
    _swap.Reset();
    _player.reset();
    _gpu.reset();
    if (one)
        CloseHandle(one);
    if (_log)
        fclose(_log);
    _log = nullptr;
    if (_history)
        fclose(_history);
    _history = nullptr;
    if (SUCCEEDED(com))
        CoUninitialize();
}
