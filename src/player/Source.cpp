#include "Source.h"
#include "youtube/Json.h"

#include <algorithm>
#include <cmath>

namespace player
{
const Source* ById(const std::vector<Source>& sources, int id)
{
    const auto at = std::find_if(sources.begin(), sources.end(), [&](const Source& s) { return s.id == id; });
    return at == sources.end() ? nullptr : &*at;
}

const Source* ClaimedBy(const std::vector<Source>& sources, const std::string& link)
{
    const auto at = std::find_if(sources.rbegin(), sources.rend(), [&](const Source& s) { return s.claims(link); });
    return at == sources.rend() ? nullptr : &*at;
}

std::string CleanTitle(const std::string& text, int most)
{
    // a character has at most four bytes, and the rest is not looked at
    return youtube::Title(std::wstring(winrt::to_hstring(std::string_view(text).substr(0, 16 * static_cast<size_t>(most)))), most);
}

std::string WithoutAddress(const std::string& sentence)
{
    for (const char* secret : { "://", "googlevideo", "ttvnw", "twitchcdn", "cloudfront" })
        if (sentence.find(secret) != std::string::npos)
            return "the connection to the video service failed";
    return sentence;
}

std::string CleanSentence(const std::string& sentence) { return WithoutAddress(CleanTitle(sentence, 400)); }

std::string LengthText(double seconds)
{
    const long long t = std::llround(seconds);
    char length[32] = "";
    if (t >= 3600)
        snprintf(length, sizeof(length), "%lld:%02lld:%02lld", t / 3600, t / 60 % 60, t % 60);
    else if (t > 0)
        snprintf(length, sizeof(length), "%lld:%02lld", t / 60, t % 60);
    return length;
}

std::vector<Row> Page::Rows() const
{
    std::vector<Row> all;
    for (const Section& s : sections)
        all.insert(all.end(), s.rows.begin(), s.rows.end());
    return all;
}

std::vector<std::string> PicturesAt(const std::vector<Row>& rows, int first, int end)
{
    const int count = static_cast<int>(rows.size());
    first = std::clamp(first, 0, count), end = std::clamp(end, first, count);
    if (first == end)
        return {};
    const int near = (std::max)(end - first, 8);
    std::vector<std::string> out;
    const auto add = [&](int k) {
        if (!rows[k].picture.empty() && std::find(out.begin(), out.end(), rows[k].picture) == out.end())
            out.push_back(rows[k].picture);
    };
    for (int k = first; k < (std::min)(end + near, count); ++k)
        add(k);
    for (int k = first - 1; k >= (std::max)(first - near, 0); --k)
        add(k);
    return out;
}

namespace
{
// YouTube's address is made of the video's checked id; any other has to be on a server the source names
bool PictureOf(const Source& source, const std::string& picture)
{
    return (youtube::VideoId(picture) && source.claims(picture)) || youtube::PictureAddress(picture, source.pictureHosts);
}

// Words for the window; none if an address is in them
std::string Words(const std::string& said, int most = 300)
{
    const std::string clean = CleanTitle(said, most);
    return WithoutAddress(clean) == clean ? clean : std::string();
}
} // namespace

std::vector<Row> Checked(const Source& source, std::vector<Row> rows)
{
    std::erase_if(rows, [&](const Row& r) {
        if (r.opens)
            return r.id.empty() || r.id.size() > 200 || !std::all_of(r.id.begin(), r.id.end(), [](unsigned char c) { return c > 32 && c < 127; });
        return youtube::PageLink(r.id) != r.id || !source.claims(r.id);
    });
    if (rows.size() > youtube::kPlaylist)
        rows.resize(youtube::kPlaylist);
    for (Row& r : rows)
    {
        r.title = CleanTitle(r.title);
        for (std::string* text : { &r.detail, &r.head })
            *text = CleanTitle(*text, 300);
        r.text = Words(r.text);
        if (!PictureOf(source, r.picture))
            r.picture.clear();
        if (!(r.duration > 0 && r.duration < 1e7))
            r.duration = 0;
        r.watched = r.watched >= 0 ? (std::min)(r.watched, 1.0) : -1;
    }
    return rows;
}

Page Checked(const Source& source, Page page)
{
    page.head = Words(page.head);
    page.line = Words(page.line);
    page.text = Words(page.text, 600);
    if (!PictureOf(source, page.picture))
        page.picture.clear();
    if (page.sections.size() > MostSections)
        page.sections.resize(MostSections);
    size_t room = MostRows;
    for (Section& s : page.sections)
    {
        if (s.as < AsList || s.as > AsFeature)
            s.as = AsList;
        for (std::string* text : { &s.head, &s.hint, &s.none })
            *text = Words(*text);
        s.rows = Checked(source, std::move(s.rows));
        if (s.rows.size() > room)
            s.rows.resize(room);
        room -= s.rows.size();
    }
    return page;
}

Resolved Checked(const Source& source, const std::string& link, Resolved r)
{
    if (!r.refused.empty())
        return { {}, {}, CleanSentence(r.refused) };
    r.video.title = CleanTitle(r.video.title);
    r.video.channel = CleanTitle(r.video.channel);
    const bool listed = !r.list.empty();
    r.list = Checked(source, std::move(r.list));
    bool odd = listed && (r.list.empty() || r.video.link != r.list.front().id);
    if (link.find("://") != std::string::npos)
        for (const youtube::Quality& q : r.video.qualities)
            odd = odd || !q.source.network || !q.source.video.starts_with("https://") || !(q.source.sound.empty() || q.source.sound.starts_with("https://"));
    if (odd)
        throw std::runtime_error(source.name + " sent an answer the player does not understand. Try again later.");
    return r;
}
} // namespace player
