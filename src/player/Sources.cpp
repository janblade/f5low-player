#include "Sources.h"
#include "Folders.h"
#include "ui/Text.h"

#include <winrt/base.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>

namespace player
{
namespace
{
std::vector<Row> Rows(const std::vector<youtube::Found>& found) // of YouTube videos
{
    std::vector<Row> rows;
    for (const youtube::Found& f : found)
        rows.push_back({ .id = f.link, .title = f.title, .detail = f.channel, .duration = f.duration, .live = f.live, .picture = f.link }); // its address is made of the link's checked id
    return rows;
}

// What the add-on gives every link to: another site's video file may need no add-on
void ByAddOn(Source& s, const AddOnCalls& addOn)
{
    s.ready = [addOn](const std::filesystem::path& folder, const std::string& id) -> Readiness {
        return { addOn.state(folder).installed || youtube::DirectFile(id) ? Readiness::Ready : Readiness::NeedsAddOn, {} };
    };
    s.resolve = [addOn](const std::filesystem::path& folder, const std::string& link, const youtube::Decodes& gpu, const std::atomic<bool>& cancel) {
        Resolved r { addOn.resolve(folder, link, gpu, cancel), {}, {} };
        r.list = Rows(r.video.list);
        return r;
    };
}

std::string With(std::string text, const std::string& name, const std::string& mark = "{name}")
{
    const size_t at = text.find(mark);
    return at == std::string::npos ? text : text.replace(at, mark.size(), name);
}

Row Of(const twitch::Entry& e, bool ofChannel) // ofChannel: from the list of one channel's videos
{
    using twitch::Entry;
    if (e.kind == Entry::Game)
        return { .id = "g" + e.id, .title = e.name, .detail = text::TwitchGame, .opens = true, .head = With(text::GameTop, e.name) };
    if (e.kind == Entry::Channel)
        return { .id = e.id, .title = e.name, .detail = text::TwitchPast, .opens = true, .head = With(text::PastOf, e.name) };
    return { .id = e.link, .title = e.name, .detail = ofChannel && !e.date.empty() ? e.date : e.detail, .duration = e.duration, .live = e.kind == Entry::Live, .picture = e.picture };
}
} // namespace

std::string FetchPicture(const std::vector<Source>& sources, const std::string& picture, const std::atomic<bool>& cancel)
{
    if (youtube::VideoId(picture))
        return youtube::FetchPicture(picture, cancel);
    std::vector<std::string> hosts;
    for (const Source& s : sources)
        hosts.insert(hosts.end(), s.pictureHosts.begin(), s.pictureHosts.end());
    return youtube::FetchPictureAt(picture, hosts, cancel);
}

Source LocalSource(const AddOnCalls& addOn)
{
    Source s;
    s.id = SourceLocal;
    s.name = text::SourceNames[s.id];
    s.claims = [](const std::string&) { return true; };
    ByAddOn(s, addOn);
    const auto isLink = [](const std::string& id) { return id.find("://") != std::string::npos; };
    s.ready = [isLink, link = s.ready](const std::filesystem::path& folder, const std::string& id) { return isLink(id) ? link(folder, id) : Readiness {}; };
    s.resolve = [isLink, link = s.resolve](const std::filesystem::path& folder, const std::string& id, const youtube::Decodes& gpu, const std::atomic<bool>& cancel) {
        if (isLink(id))
            return link(folder, id, gpu, cancel);
        Resolved file;
        file.video.link = id;
        file.video.qualities.push_back({ .source = { id } });
        return file;
    };
    s.open = [](const std::filesystem::path&, const std::string& id, const Key&, const std::atomic<bool>&) {
        const FolderVideos found = VideosIn(std::wstring(winrt::to_hstring(id)));
        if (!found.read)
            throw std::runtime_error(text::FolderGone);
        Section videos { .none = text::FolderEmpty };
        for (const std::wstring& name : found.names)
            videos.rows.push_back({ .id = id + (id.ends_with('\\') ? "" : "\\") + winrt::to_string(name), .title = winrt::to_string(name) });
        return Page { .sections = { std::move(videos) } };
    };
    return s;
}

Source YouTubeSource(const AddOnCalls& addOn)
{
    Source s;
    s.id = SourceYouTube;
    s.name = text::SourceNames[s.id];
    s.claims = [](const std::string& link) { return youtube::SiteOf(link) == youtube::Site::YouTube; };
    ByAddOn(s, addOn);
    s.open = [addOn](const std::filesystem::path& folder, const std::string& id, const Key&, const std::atomic<bool>& cancel) {
        return Page { .sections = { { .as = AsGrid, .none = id.starts_with('s') ? text::FindNone : text::ChannelNone, .rows = Rows(addOn.list(folder, id, cancel)) } } };
    };
    return s;
}

Source TwitchSource(const AddOnCalls& addOn, const twitch::Service& service)
{
    Source s;
    s.id = SourceTwitch;
    s.name = text::SourceNames[s.id];
    s.claims = [](const std::string& link) { return youtube::SiteOf(link) == youtube::Site::Twitch; };
    ByAddOn(s, addOn);
    s.ready = [service, link = s.ready](const std::filesystem::path& folder, const std::string& id) -> Readiness {
        if (id.starts_with("https://"))
            return link(folder, id);
        if (!service.clientId || !*service.clientId)
            return { Readiness::CannotWork, text::TwitchBlocked };
        return { Readiness::NeedsSignIn, {} };
    };
    s.open = [service](const std::filesystem::path&, const std::string& id, const Key& key, const std::atomic<bool>& cancel) {
        std::vector<twitch::Entry> found;
        const bool game = id.starts_with('g'), search = id.starts_with('s');
        if (key.access.empty() || !(id.empty() ? service.Live(key, found, cancel)
                                    : search   ? service.Search(key, id.substr(1), found, cancel)
                                               : service.Videos(key, game, id.substr(game), found, cancel)))
            throw NeedsSignIn();
        Section all = id.empty() ? Section { .as = AsPosters, .head = text::LiveHead, .hint = With(text::LiveHint, std::to_string(youtube::kListed), "{n}"), .none = text::LiveNone }
                      : search   ? Section { .none = text::TwitchNone }
                                 : Section { .as = AsGrid, .none = game ? text::GameNone : text::PastNone };
        for (const twitch::Entry& e : found)
            all.rows.push_back(Of(e, !id.empty() && !search && !game));
        return Page { .sections = { std::move(all) } };
    };
    s.pictureHosts = { "static-cdn.jtvnw.net" }; // of streams and videos (Get Followed Streams, Get Videos)
    s.signIn = { [service](const auto& cancel) { return service.Begin(cancel); },
                 [service](const Code& code, Key& key, const auto& cancel) { return service.Ask(code, key, cancel); },
                 [service](Key& key, const auto& cancel) { return service.Validate(key, cancel); },
                 [service](Key& key, const auto& cancel) { return service.Renew(key, cancel); },
                 [service](const Key& key, const auto& cancel) { service.Revoke(key, cancel); } };
    return s;
}

namespace
{
constexpr const char* CrunchySite = "https://www.crunchyroll.com/";

// The one address of an episode here. Its show and season come along, for the day that playing it needs them
std::string EpisodeLink(const crunchyroll::Entry& e)
{
    std::string link = CrunchySite + std::string("watch/") + e.id;
    if (!e.series.empty() && !e.season.empty())
        link += "?series=" + e.series + "&season=" + e.season;
    return link;
}

std::string Minutes(double seconds) { return std::to_string((std::max)(1LL, std::llround(seconds / 60))); }

// How far into it the account is, or that it is watched; `withLength`: its whole length where no position is known
std::string EpisodeHow(const crunchyroll::Entry& e, bool withLength)
{
    const double left = e.duration - e.position;
    return e.watched
               ? text::Watched
               : e.duration > 0 && e.position > 0 ? With(text::MinutesLeft, Minutes(left), "{n}")
               : withLength && e.duration > 0     ? With(text::MinutesLong, Minutes(e.duration), "{n}")
                                                  : std::string();
}

// "S1 E4", then how much of it is left
std::string EpisodeLine(const crunchyroll::Entry& e)
{
    std::string line = e.seasonNumber && e.number ? "S" + std::to_string(e.seasonNumber) + " E" + std::to_string(e.number) : e.number ? "E" + std::to_string(e.number) : e.title;
    const std::string how = EpisodeHow(e, true);
    return line.empty() || how.empty() ? line + how : line + " \xC2\xB7 " + how;
}

Row Card(const crunchyroll::Entry& e) // of a show in a row of upright pictures; an episode there stands for its show
{
    const std::string name = e.show.empty() ? e.title : e.show, picture = e.tall.empty() ? e.wide : e.tall;
    if (e.series.empty()) // not known which show it is of: its own address, if it has one
        return { .id = e.link.empty() ? EpisodeLink(e) : e.link, .title = name, .picture = picture };
    return { .id = "v" + e.series + "." + e.season, .title = name, .picture = picture, .opens = true, .head = name };
}
Section Cards(int as, const std::vector<crunchyroll::Entry>& found, const std::string& head, const char* none)
{
    Section s { .as = as, .head = head, .none = none };
    for (const crunchyroll::Entry& e : found)
        s.rows.push_back(Card(e));
    return s;
}

// The first words of a text, for a place with room for about `most` letters
std::string Start(const std::string& words, size_t most)
{
    if (words.size() <= most)
        return words;
    const size_t end = words.rfind(' ', most);
    return end == std::string::npos || end == 0 ? std::string() : words.substr(0, end) + "...";
}

Row Presented(const crunchyroll::Entry& e, bool first) // a show the front page presents by itself
{
    Row row = Card(e);
    row.detail = e.facts, row.text = Start(e.text, first ? 260 : 170), row.picture = first ? e.large : e.wide;
    return row;
}
Row Seen(const crunchyroll::Entry& e) // of the history: the episode itself
{
    return { .id = EpisodeLink(e), .title = e.show.empty() ? e.title : e.show, .detail = EpisodeLine(e), .duration = e.duration,
             .watched = e.watched ? 1 : e.duration > 0 ? e.position / e.duration : -1, .picture = e.wide };
}

constexpr const char* AllShows = "bp.0."; // 'b', the order's letter, a dot, where it begins, a dot, a category's id with _ for a space
constexpr const char Orders[] = { 'p', 'n', 'a' }; // by crunchyroll::Sort

// The front page, laid out as the service's app for TVs has it: one show large, then the service's own rows in its own order,
// single shows between them. What that app has in its menu at the side are the buttons over it
Page FrontPage(const crunchyroll::Service& service, const Key& key, const std::atomic<bool>& cancel)
{
    std::vector<crunchyroll::Shelf> shelves;
    if (!service.Feed(key, shelves, cancel))
        throw NeedsSignIn();
    using crunchyroll::Shelf;
    Page page;
    page.sections.push_back({ .as = AsChips, .rows = { { .id = "w", .title = text::CrunchyWatchlist, .opens = true, .head = text::CrunchyWatchlist },
                                                       { .id = AllShows, .title = text::CrunchyAll, .opens = true, .head = text::CrunchyAll } } });
    const auto first = std::find_if(shelves.begin(), shelves.end(), [](const Shelf& s) { return s.kind == Shelf::Alone; });
    if (first != shelves.end())
    {
        page.sections.push_back({ .as = AsHero, .rows = { Presented(first->entries[0], true) } });
        shelves.erase(first);
    }
    for (const Shelf& s : shelves)
    {
        if (s.kind == Shelf::Shows)
        {
            page.sections.push_back(Cards(AsTall, s.entries, s.name, ""));
            continue;
        }
        Section part { .as = s.kind == Shelf::Alone ? AsFeature : AsPosters, .head = s.name };
        for (const crunchyroll::Entry& e : s.entries)
            if (s.kind == Shelf::Alone)
                part.rows.push_back(Presented(e, false));
            else if (s.kind == Shelf::Past)
                part.rows.push_back(Seen(e)), part.rows.back().duration = 0; // the detail says how much is left
            else
            {
                Row row = Card(e);
                row.picture = e.wide, row.detail = EpisodeLine(e);
                part.rows.push_back(std::move(row));
            }
        page.sections.push_back(std::move(part));
    }
    return page;
}

// All shows there are, in one of three orders, of one category or of all, crunchyroll::kWhole at a time
Page BrowsePage(const crunchyroll::Service& service, const std::string& id, const Key& key, const std::atomic<bool>& cancel)
{
    const char* const order = id.size() > 3 && id[2] == '.' ? std::find(std::begin(Orders), std::end(Orders), id[1]) : std::end(Orders);
    const size_t dot = id.find('.', 3);
    int start = 0;
    if (order == std::end(Orders) || dot == std::string::npos || std::from_chars(id.data() + 3, id.data() + dot, start) != std::from_chars_result { id.data() + dot, std::errc {} } || start < 0)
        throw std::runtime_error(text::CrunchyNoShow);
    std::string category = id.substr(dot + 1);
    std::replace(category.begin(), category.end(), '_', ' ');
    const auto link = [](char by, int from, std::string of) {
        std::replace(of.begin(), of.end(), ' ', '_');
        return std::string("b") + by + "." + std::to_string(from) + "." + of;
    };
    std::vector<crunchyroll::Entry> shows;
    std::vector<crunchyroll::Category> categories;
    int total = 0;
    if (!service.Browse(key, static_cast<crunchyroll::Sort>(order - Orders), category, start, shows, total, cancel))
        throw NeedsSignIn();
    try
    {
        if (!service.Categories(key, categories, cancel))
            throw NeedsSignIn();
    }
    catch (const youtube::Cancelled&)
    {
        throw;
    }
    catch (const NeedsSignIn&)
    {
        throw;
    }
    catch (const std::exception&) // the shows are there all the same
    {
    }
    const auto chip = [&](const std::string& to, const std::string& title, bool here) { return Row { .id = to, .title = title, .opens = true, .head = text::CrunchyAll, .instead = true, .here = here }; };
    Page page { .head = text::CrunchyAll };
    Section orders { .as = AsChips };
    for (size_t k = 0; k < std::size(Orders); ++k)
        orders.rows.push_back(chip(link(Orders[k], 0, category), text::CrunchyOrders[k], &Orders[k] == order));
    page.sections.push_back(std::move(orders));
    if (!categories.empty())
    {
        Section kinds { .as = AsChips, .rows = { chip(link(*order, 0, ""), text::CrunchyEvery, category.empty()) } };
        for (const crunchyroll::Category& c : categories)
            kinds.rows.push_back(chip(link(*order, 0, c.id), c.name, c.id == category));
        page.sections.push_back(std::move(kinds));
    }
    page.sections.push_back(Cards(AsTallGrid, shows, "", text::CrunchyNoShows));
    const int step = static_cast<int>(crunchyroll::kWhole);
    Section on { .as = AsChips };
    if (start > 0)
        on.rows.push_back(chip(link(*order, (std::max)(start - step, 0), category), text::CrunchyBefore, false));
    if (start + step < total)
        on.rows.push_back(chip(link(*order, start + step, category), text::CrunchyMore, false));
    if (!on.rows.empty())
        page.sections.push_back(std::move(on));
    return page;
}

Page ShowPage(const crunchyroll::Service& service, const std::string& id, const Key& key, const std::atomic<bool>& cancel)
{
    const size_t dot = id.find('.');
    crunchyroll::Show show;
    if (dot == std::string::npos)
        throw std::runtime_error(text::CrunchyNoShow);
    const std::string series = id.substr(1, dot - 1);
    if (!service.About(key, series, id.substr(dot + 1), show, cancel))
        throw NeedsSignIn();
    Page page { .head = show.title, .line = show.seasonName, .text = show.text, .picture = show.tall };
    if (!show.episodes.empty())
        page.line += (page.line.empty() ? "" : ", ") + (show.episodes.size() == 1 ? std::string(text::OneEpisode) : With(text::Episodes, std::to_string(show.episodes.size()), "{n}"));
    if (show.seasons.size() > 1) // a show of one season needs no row to say so; the page's own line does
    {
        Section seasons { .as = AsList, .head = text::Seasons };
        const std::string& now = show.seasonId; // the one asked for, or the one Crunchyroll starts with
        for (const crunchyroll::Season& s : show.seasons)
            seasons.rows.push_back({ .id = "v" + series + "." + s.id,
                                     .title = s.name.empty() ? std::string("Season") + (s.number > 0 ? " " + std::to_string(s.number) : "") : s.name,
                                     .detail = s.id == now ? text::SeasonCurrent : std::string(), .opens = true, .head = show.title, .instead = true, .here = s.id == now });
        page.sections.push_back(std::move(seasons));
    }
    // How far the account is into each of them comes from its history; a history that fails leaves the episodes unmarked
    std::vector<crunchyroll::Entry> past;
    std::map<std::string, const crunchyroll::Entry*> marks;
    try
    {
        if (service.History(key, past, cancel))
            for (const crunchyroll::Entry& e : past)
                if (!e.id.empty())
                    marks.emplace(e.id, &e);
    }
    catch (const youtube::Cancelled&)
    {
        throw;
    }
    catch (const std::exception&)
    {
    }
    Section episodes { .as = AsPictureList, .none = show.season ? text::CrunchyNoEpisodes : text::CrunchyNoSeason };
    for (const crunchyroll::Entry& e : show.episodes)
    {
        Row row { .id = EpisodeLink(e), .title = (e.number ? std::to_string(e.number) + ". " : "") + e.title,
                  .detail = e.duration > 0 ? With(text::MinutesLong, Minutes(e.duration), "{n}") : std::string(), .picture = e.wide };
        const auto seen = marks.find(e.id);
        if (seen != marks.end())
        {
            const crunchyroll::Entry& was = *seen->second;
            row.watched = was.watched ? 1 : was.duration > 0 ? was.position / was.duration : -1;
            const std::string how = EpisodeHow(was, false);
            if (!how.empty())
                row.detail = row.detail.empty() ? how : row.detail + " \xC2\xB7 " + how;
        }
        episodes.rows.push_back(std::move(row));
    }
    page.sections.push_back(std::move(episodes));
    return page;
}
} // namespace

Source CrunchyrollSource(const std::filesystem::path& data, crunchyroll::Call call)
{
    const crunchyroll::Service service { call, data.is_absolute() ? crunchyroll::ReadRegistration(data / L"crunchyroll.client") : crunchyroll::Registration {} };
    Source s;
    s.id = SourceCrunchyroll;
    s.name = text::SourceNames[s.id];
    s.claims = [](const std::string& link) { return link.starts_with(CrunchySite) || link.starts_with("https://crunchyroll.com/"); };
    s.ready = [folder = data.is_absolute(), known = service.registration.Known()](const std::filesystem::path&, const std::string& id) -> Readiness {
        if (id.starts_with("https://"))
            return {};
        if (!folder || !known)
            return { Readiness::CannotWork, folder ? text::CrunchyBlockedBuild : text::CrunchyBlockedFolder };
        return { Readiness::NeedsSignIn, {} };
    };
    s.recents = "history";
    s.open = [service](const std::filesystem::path&, const std::string& id, const Key& key, const std::atomic<bool>& cancel) {
        if (key.access.empty())
            throw NeedsSignIn();
        if (id.empty())
            return FrontPage(service, key, cancel);
        if (id.starts_with('v'))
            return ShowPage(service, id, key, cancel);
        if (id.starts_with('b'))
            return BrowsePage(service, id, key, cancel);
        std::vector<crunchyroll::Entry> found;
        if (id == "w")
        {
            if (!service.Watchlist(key, found, cancel))
                throw NeedsSignIn();
            return Page { .head = text::CrunchyWatchlist, .sections = { Cards(AsTallGrid, found, "", text::CrunchyWatchlistNone) } };
        }
        if (id.starts_with('s'))
        {
            if (!service.Search(key, id.substr(1), found, cancel))
                throw NeedsSignIn();
            return Page { .sections = { Cards(AsTallGrid, found, "", text::CrunchyNone) } };
        }
        if (!service.History(key, found, cancel))
            throw NeedsSignIn();
        Section watched { .as = AsGrid, .none = text::NoRecentOf[SourceCrunchyroll] };
        for (const crunchyroll::Entry& e : found)
            watched.rows.push_back(Seen(e));
        return Page { .sections = { std::move(watched) } };
    };
    // What selecting an episode does is decided here and nowhere else: nobody is asked for anything, nothing is written
    s.resolve = [](const std::filesystem::path&, const std::string&, const youtube::Decodes&, const std::atomic<bool>&) { return Resolved { .refused = text::CrunchyNoPlay }; };
    // Those named in the answers, and the one that makes a JPEG of them (Crunchyroll.cpp, AsJpeg). A picture from elsewhere is left out
    s.pictureHosts = { "imgsrv.crunchyroll.com", "www.crunchyroll.com", "static.crunchyroll.com" };
    s.signIn = { .begin = [service](const auto& cancel) { return service.Begin(cancel); },
                 .ask = [service](const Code& code, Key& key, const auto& cancel) { return service.Ask(code, key, cancel); },
                 .validate = [service](Key& key, const auto& cancel) { return service.Validate(key, cancel); },
                 .renew = [service](Key& key, const auto& cancel) { return service.Renew(key, cancel); },
                 .revoke = {},
                 .nameless = true,
                 .again = "Sign in again." };
    return s;
}
} // namespace player
