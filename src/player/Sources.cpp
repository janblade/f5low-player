#include "Sources.h"
#include "Folders.h"
#include "ui/Text.h"

#include <winrt/base.h>

namespace player
{
namespace
{
// Pictures of streams and videos come from this one (Get Followed Streams, Get Videos)
std::vector<std::string> TwitchPictures() { return { "static-cdn.jtvnw.net" }; }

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

std::string FetchPicture(const std::string& picture, const std::atomic<bool>& cancel)
{
    return youtube::VideoId(picture) ? youtube::FetchPicture(picture, cancel) : youtube::FetchPictureAt(picture, TwitchPictures(), cancel);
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
    s.pictureHosts = TwitchPictures();
    s.signIn = { [service](const auto& cancel) { return service.Begin(cancel); },
                 [service](const Code& code, Key& key, const auto& cancel) { return service.Ask(code, key, cancel); },
                 [service](Key& key, const auto& cancel) { return service.Validate(key, cancel); },
                 [service](Key& key, const auto& cancel) { return service.Renew(key, cancel); },
                 [service](const Key& key, const auto& cancel) { service.Revoke(key, cancel); } };
    return s;
}
} // namespace player
