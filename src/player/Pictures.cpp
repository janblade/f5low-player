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
    std::map<std::string, std::shared_ptr<const Image>> have; // empty: asked for in vain
    std::shared_ptr<std::atomic<bool>> cancel = std::make_shared<std::atomic<bool>>(false);
    bool news = false, stop = false, done = false;

    void Run()
    {
        std::unique_lock lock(m);
        while (!stop)
        {
            const auto next = std::find_if(wanted.begin(), wanted.end(), [this](const std::string& link) { return !have.contains(link); });
            if (next == wanted.end())
            {
                cv.wait(lock);
                continue;
            }
            const std::string link = *next;
            const auto stopped = cancel;
            lock.unlock();
            std::shared_ptr<const Image> image;
            try
            {
                if (Image decoded = DecodeJpeg(backend.picture(backend.sources, link, *stopped), 640, 360); decoded.width)
                    image = std::make_shared<Image>(std::move(decoded));
            }
            catch (const std::exception&) // a row without a picture is no trouble
            {
            }
            lock.lock();
            if (*stopped)
                continue;
            if (have.size() >= 200) // some 40 MB, YouTube's are 320x180
                std::erase_if(have, [this](const auto& h) { return std::find(wanted.begin(), wanted.end(), h.first) == wanted.end(); });
            have[link] = std::move(image);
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
    *_s->cancel = true;
    _s->cancel = std::make_shared<std::atomic<bool>>(false);
    _s->cv.notify_all();
}

std::shared_ptr<const Image> Pictures::Get(const std::string& pageLink) const
{
    std::lock_guard lock(_s->m);
    const auto at = _s->have.find(pageLink);
    return at == _s->have.end() ? nullptr : at->second;
}

bool Pictures::News()
{
    std::lock_guard lock(_s->m);
    return std::exchange(_s->news, false);
}
} // namespace player
