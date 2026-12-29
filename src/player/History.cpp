#include "History.h"

#include <algorithm>

namespace player
{
namespace
{
constexpr const char* HistoryHead = "F5Low history 1";
constexpr size_t MostLines = 1000; // looked at

bool Local(const std::vector<Source>& sources, const Recent& r) { return ClaimedBy(sources, r.path)->id == SourceLocal; }

std::vector<Recent> Those(const std::vector<Source>& sources, const std::vector<Recent>& recent, bool local)
{
    std::vector<Recent> out;
    std::copy_if(recent.begin(), recent.end(), std::back_inserter(out), [&](const Recent& r) { return Local(sources, r) == local; });
    return out;
}

// False: not a link of a source's
bool Fit(const std::vector<Source>& sources, Recent& r)
{
    if (r.path.size() > 2000 || Local(sources, r) || youtube::PageLink(r.path) != r.path || youtube::Secret(r.path))
        return false;
    r.title = CleanTitle(r.title);
    r.detail = CleanTitle(r.detail);
    r.channel = CleanTitle(r.channel);
    if (!youtube::ChannelId(r.channelId))
        r.channelId.clear();
    if (const size_t dot = r.thumbnail.find('.'); r.thumbnail.find_first_not_of("0123456789") != dot || dot == 0 || r.thumbnail.substr((std::min)(dot, r.thumbnail.size())) != ".thumb")
        r.thumbnail.clear();
    r.position = (std::min)(r.position, r.duration);
    return true;
}

void Add(const std::vector<Source>& sources, std::vector<Recent>& to, std::vector<Recent> from)
{
    for (Recent& r : from)
    {
        if (!Fit(sources, r) || std::any_of(to.begin(), to.end(), [&](const Recent& o) { return o.path == r.path; }))
            continue;
        const int source = ClaimedBy(sources, r.path)->id;
        if (std::count_if(to.begin(), to.end(), [&](const Recent& o) { return ClaimedBy(sources, o.path)->id == source; }) < static_cast<ptrdiff_t>(MaxRecent))
            to.push_back(std::move(r));
    }
}
} // namespace

std::string WriteLocal(const std::vector<Source>& sources, const std::vector<Recent>& recent) { return WriteRecent(Those(sources, recent, true)); }

std::string WriteHistory(const std::vector<Source>& sources, const std::vector<Recent>& recent) { return WriteRecent(Those(sources, recent, false), HistoryHead); }

std::vector<Recent> ReadHistory(const std::vector<Source>& sources, std::string_view text)
{
    std::vector<Recent> out;
    Add(sources, out, ReadRecent(text, MostLines, HistoryHead));
    return out;
}

std::vector<Recent> ReadRemembered(const std::vector<Source>& sources, std::string_view recentText, std::string_view historyText)
{
    std::vector<Recent> old = ReadRecent(recentText), out = Those(sources, old, true);
    Add(sources, out, ReadRecent(historyText, MostLines, HistoryHead));
    Add(sources, out, Those(sources, old, false));
    return out;
}
} // namespace player
