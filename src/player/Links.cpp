#include "Links.h"
#include "ui/Text.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <mutex>

namespace player
{
std::string CleanText(const std::string& text)
{
    constexpr size_t kMost = 20000; // above what a link may have: one too long is refused, not cut
    std::string out;
    for (size_t k = 0; k < text.size() && out.size() < kMost; ++k)
    {
        const unsigned char c = text[k];
        if (c == 0xC2 && k + 1 < text.size() && static_cast<unsigned char>(text[k + 1]) < 0xA0) // U+0080..U+009F
            ++k;
        else if (c >= 32 && c != 127)
            out += text[k];
    }
    // the cap does not leave half a character behind
    size_t last = out.size();
    while (last > 0 && (static_cast<unsigned char>(out[last - 1]) & 0xC0) == 0x80)
        --last;
    if (last > 0)
    {
        const unsigned char lead = out[last - 1];
        const size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
        if (need > out.size() - last + 1)
            out.resize(last - 1);
    }
    return out;
}

Given Classify(const std::string& text)
{
    if (const auto link = youtube::PageLink(text))
        return { Given::Link, *link, youtube::PlaylistId(text) };
    return { text.find("://") != std::string::npos ? Given::Refused : Given::Other, {}, {} };
}

bool StreamOver(const std::string& sentence)
{
    for (const char* over : { "not live right now", "only just ended", "not started yet", "not available. It may" })
        if (sentence.find(over) != std::string::npos)
            return true;
    return false;
}

std::string QualityName(const youtube::Quality& q)
{
    if (q.height == 0)
        return text::OnlyQuality;
    return std::to_string(q.height) + "p" + (q.fps > 30.5 ? std::to_string(std::lround(q.fps)) : "");
}

int PickQuality(const std::vector<youtube::Quality>& qualities, int screenHeight, int picked)
{
    for (int k = 0; picked && k < static_cast<int>(qualities.size()); ++k)
        if (qualities[k].height == picked)
            return k;
    return youtube::Choose(qualities, picked ? picked : screenHeight);
}

struct Links::Shared
{
    struct Request
    {
        uint64_t number;
        Job job;
        std::string id;
        youtube::Decodes gpu;
        int source;
        std::shared_ptr<std::atomic<bool>> cancel;
    };

    LinkBackend backend;
    std::filesystem::path folder;
    std::mutex m;
    std::condition_variable cv;
    std::optional<Request> pending;
    std::shared_ptr<std::atomic<bool>> cancel; // of the newest request
    uint64_t newest = 0;
    News news;
    bool fresh = false, stop = false, done = false;

    void Run()
    {
        std::unique_lock lock(m);
        while (true)
        {
            cv.wait(lock, [this] { return stop || pending; });
            if (stop)
                break;
            const Request r = std::move(*pending);
            pending.reset();
            lock.unlock();
            News end { r.job, true };
            try
            {
                const Source* const source = r.job == Job::Resolve ? ClaimedBy(backend.sources, r.id) : r.job == Job::List ? ById(backend.sources, r.source) : nullptr;
                if (source && r.job == Job::Resolve)
                {
                    Resolved got = Checked(*source, r.id, source->resolve(folder, r.id, r.gpu, *r.cancel));
                    end.video = std::move(got.video), end.rows = std::move(got.list), end.refused = std::move(got.refused);
                }
                else if (source)
                    end.rows = Checked(*source, source->open(folder, r.id, {}, *r.cancel));
                else if (r.job == Job::Resolve)
                    end.video = backend.resolve(folder, r.id, r.gpu, *r.cancel);
                else if (r.job == Job::List && r.source != SourceLocal)
                    throw std::runtime_error("There is no such source of videos.");
                else if (r.job == Job::List)
                    end.found = backend.list(folder, r.id, *r.cancel);
                else if (r.job == Job::Remove)
                    backend.remove(folder);
                else
                    backend.install(
                        folder,
                        [&](const char* what, double share) {
                            std::lock_guard progress(m);
                            if (r.number == newest)
                                news.what = what, news.share = share, fresh = true;
                        },
                        *r.cancel);
            }
            catch (const youtube::NeedsAddOn&)
            {
                end.needsAddOn = true;
            }
            catch (const std::exception& e) // a cancelled one too: its number is old by then
            {
                end.error = WithoutAddress(CleanTitle(e.what(), 400));
            }
            lock.lock();
            if (r.number == newest)
                news = std::move(end), fresh = true;
        }
        done = true;
        cv.notify_all();
    }

    void Drop() // under the lock
    {
        if (cancel)
            *cancel = true;
        ++newest;
        pending.reset();
        fresh = false;
    }
};

Links::Links(const LinkBackend& backend, std::filesystem::path folder) : _s(std::make_shared<Shared>())
{
    _s->backend = backend;
    _s->folder = std::move(folder);
    _thread = std::thread([s = _s] {
        SetThreadDescription(GetCurrentThread(), L"links");
        s->Run();
    });
}

Links::~Links()
{
    bool done = false;
    {
        std::unique_lock lock(_s->m);
        _s->Drop();
        _s->stop = true;
        _s->cv.notify_all();
        done = _s->cv.wait_for(lock, std::chrono::seconds(1), [this] { return _s->done; });
    }
    if (done)
        _thread.join();
    else
        _thread.detach(); // stuck in a system call: the process ends, and its job takes the child programs with it
}

void Links::Start(Job job, const std::string& id, youtube::Decodes gpu, int source)
{
    std::lock_guard lock(_s->m);
    _s->Drop();
    _s->cancel = std::make_shared<std::atomic<bool>>(false);
    _s->news = { job };
    _s->pending = Shared::Request { _s->newest, job, id, gpu, source, _s->cancel };
    _s->cv.notify_all();
}

void Links::Cancel()
{
    std::lock_guard lock(_s->m);
    _s->Drop();
}

std::optional<Links::News> Links::Take()
{
    std::lock_guard lock(_s->m);
    if (!_s->fresh)
        return {};
    _s->fresh = false;
    return _s->news;
}
} // namespace player
