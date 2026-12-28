#include "Pictures.h"
#include "media/Jpeg.h"

#include <algorithm>

namespace player
{
struct Pictures::Shared
{
    LinkBackend backend {};
    mutable std::mutex m;
    std::condition_variable cv;
    std::vector<std::string> wanted;
    struct Kept
    {
        std::shared_ptr<const Image> image; // empty: asked for in vain
        uint64_t wanted = 0;                // the last turn it was
        size_t Bytes() const { return (std::max<size_t>)(image ? image->pixels.size() : 0, 4096); } // so that the empty ones are not without end either
    };
    std::map<std::string, Kept> have;
    size_t bytes = 0;
    uint64_t turn = 1;
    std::string fetching;
    std::shared_ptr<std::atomic<bool>> cancel = std::make_shared<std::atomic<bool>>(false);
    bool news = false, stop = false, done = false;

    void Run()
    {
        std::unique_lock lock(m);
        while (!stop)
        {
            constexpr size_t Largest = size_t(MostWidth) * MostHeight * 4;
            size_t room = Budget;
            auto next = wanted.begin();
            for (; next != wanted.end() && room >= Largest; ++next)
            {
                const auto at = have.find(*next);
                if (at == have.end())
                    break;
                room -= (std::min)(room, at->second.Bytes());
            }
            if (next == wanted.end() || room < Largest)
            {
                cv.wait(lock);
                continue;
            }
            const std::string link = fetching = *next;
            const auto stopped = cancel;
            lock.unlock();
            std::shared_ptr<const Image> image;
            try
            {
                if (Image decoded = DecodeJpeg(backend.picture(backend.sources, link, *stopped), 640, 360, MostWidth, MostHeight); decoded.width)
                    image = std::make_shared<Image>(std::move(decoded));
            }
            catch (const std::exception&) // a row without a picture is no trouble
            {
            }
            lock.lock();
            fetching.clear();
            if (*stopped)
                continue;
            Kept kept { std::move(image), turn };
            while (!have.empty() && bytes + kept.Bytes() > Budget) // those that were wanted longest ago go; of the wanted ones the least wanted
            {
                auto least = have.begin();
                for (auto h = have.begin(); h != have.end(); ++h)
                    if (h->second.wanted < least->second.wanted)
                        least = h;
                if (least->second.wanted == turn)
                    for (auto w = wanted.rbegin(); w != wanted.rend(); ++w)
                        if (const auto h = have.find(*w); h != have.end())
                        {
                            least = h;
                            break;
                        }
                bytes -= least->second.Bytes();
                have.erase(least);
            }
            bytes += kept.Bytes();
            have[link] = std::move(kept);
            news = true;
        }
        done = true;
        cv.notify_all();
    }
};

Pictures::Pictures(const LinkBackend& backend) : _s(std::make_shared<Shared>())
{
    _s->backend = backend;
    _thread = std::thread([s = _s] {
        SetThreadDescription(GetCurrentThread(), L"pictures");
        s->Run();
    });
}

Pictures::~Pictures()
{
    bool done = false;
    {
        std::unique_lock lock(_s->m);
        _s->stop = true;
        *_s->cancel = true;
        _s->cv.notify_all();
        done = _s->cv.wait_for(lock, std::chrono::seconds(1), [this] { return _s->done; });
    }
    if (done)
        _thread.join();
    else
        _thread.detach(); // as in ~Links
}

void Pictures::Want(const std::vector<std::string>& pageLinks)
{
    std::lock_guard lock(_s->m);
    if (pageLinks == _s->wanted)
        return;
    _s->wanted = pageLinks;
    ++_s->turn;
    for (const std::string& link : pageLinks)
        if (const auto at = _s->have.find(link); at != _s->have.end())
            at->second.wanted = _s->turn;
    if (!_s->fetching.empty() && std::find(pageLinks.begin(), pageLinks.end(), _s->fetching) == pageLinks.end())
    {
        *_s->cancel = true;
        _s->cancel = std::make_shared<std::atomic<bool>>(false);
    }
    _s->cv.notify_all();
}

std::shared_ptr<const Image> Pictures::Get(const std::string& pageLink) const
{
    std::lock_guard lock(_s->m);
    const auto at = _s->have.find(pageLink);
    return at == _s->have.end() ? nullptr : at->second.image;
}

bool Pictures::News()
{
    std::lock_guard lock(_s->m);
    return std::exchange(_s->news, false);
}
} // namespace player
