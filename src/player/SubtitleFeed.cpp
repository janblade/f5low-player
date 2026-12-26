#include "SubtitleFeed.h"

#include "Presenter.h"
#include "media/Demuxer.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <mutex>

extern "C"
{
#include <libavcodec/avcodec.h>
}

namespace fs = std::filesystem;

namespace
{
constexpr double kReadAhead = 15; // seconds of the file beyond the time shown
constexpr double kLead = 0.1;     // seconds pictures are drawn before their time
constexpr size_t kQueue = 8;
constexpr int kKeep = -2; // no selection asked

struct Frame
{
    double start = 0;
    SubtitlePicture picture; // pixels: into the vector
    std::vector<uint8_t> pixels;
};
using FramePtr = std::unique_ptr<Frame>;

bool Same(const SubtitleFeed::View& a, const SubtitleFeed::View& b)
{
    return a.width == b.width && a.height == b.height && a.video.x == b.video.x && a.video.y == b.video.y &&
           a.video.width == b.video.width && a.video.height == b.video.height && a.videoWidth == b.videoWidth &&
           a.videoHeight == b.videoHeight;
}
} // namespace

struct SubtitleFeed::Shared
{
    std::mutex m;
    std::condition_variable cv;
    std::atomic<bool> stop { false }; // also the demuxer's cancel flag
    bool done = false;

    // from the presenter
    bool known = false, paused = false;
    double media = 0, at = 0, rate = 1, hz = 60;
    View view;
    uint64_t serial = 1; // another one: what is queued is dropped, and the next picture is given even if unchanged
    uint64_t jumps = 0;  // another one: the file is read again from the new place
    int wanted = kKeep;

    // to it
    std::deque<FramePtr> queue;
    std::vector<FramePtr> spare;
    FramePtr shown; // the presenter's alone
    std::vector<std::string> names;
    int selected = -1;
    uint64_t listed = 0, seen = 0;
    std::string problem;

    // Under m.
    void Recycle(FramePtr& f)
    {
        if (f)
            spare.push_back(std::move(f));
    }
    void DropQueue()
    {
        for (FramePtr& f : queue)
            Recycle(f);
        queue.clear();
    }
};

// The thread's own.
struct SubtitleFeed::Worker
{
    Shared& s;
    std::unique_ptr<Demuxer> demux;
    std::unique_ptr<SubtitleRenderer> renderer;
    std::unique_ptr<SubtitleDecoder> decoder;
    std::vector<int> embedded;   // FFmpeg's stream indexes
    std::vector<fs::path> files; // beside the video
    bool isEmbedded = false, seek = false, end = false;
    double readTo = 0;
    PacketPtr packet = MakePacket();

    void Problem(const std::string& why)
    {
        std::lock_guard lock(s.m);
        if (!s.stop)
            s.problem = why;
    }

    void Open(const std::string& file)
    {
        const fs::path path(Wide(file));
        std::error_code ec;
        if (file.find("://") != std::string::npos || !fs::is_regular_file(path, ec))
            return;
        renderer = std::make_unique<SubtitleRenderer>();
        std::vector<std::string> names;
        int chosen = -1;
        bool isDefault = false;
        try
        {
            demux = std::make_unique<Demuxer>(file, &s.stop);
            // the video stays selected: its packets say how far the file is read, and Seek goes by it
            demux->Select(Kind::Audio, -1);
            const int own = demux->Selected(Kind::Subtitle);
            demux->Select(Kind::Subtitle, -1);
            for (const Track& t : demux->Tracks())
            {
                if (t.kind == Kind::Subtitle)
                {
                    if (t.index == own)
                        chosen = static_cast<int>(embedded.size()), isDefault = t.isDefault;
                    embedded.push_back(t.index);
                    names.push_back(TrackName(t));
                }
                else if (t.kind == Kind::Attachment && (t.codec == "ttf" || t.codec == "otf"))
                {
                    const AVCodecParameters* p = demux->Params(t.index);
                    renderer->AddFont(t.title, p->extradata, static_cast<size_t>(p->extradata_size));
                }
            }
        }
        catch (const std::exception& e) // the files beside it still work
        {
            Problem(e.what());
            demux.reset();
            embedded.clear();
            names.clear();
            chosen = -1;
        }
        files = SubtitleDecoder::FindBeside(path);
        std::vector<std::wstring> stems;
        for (const fs::path& f : files)
        {
            names.push_back(Utf8(f.filename().native()));
            stems.push_back(f.stem().native());
        }
        chosen = player::DefaultSubtitle(chosen, isDefault, static_cast<int>(embedded.size()), stems, path.stem().native());
        std::lock_guard lock(s.m);
        s.names = std::move(names);
        ++s.listed;
        if (s.wanted == kKeep && chosen >= 0)
            s.wanted = s.selected = chosen;
    }

    void Choose(int k)
    {
        decoder.reset();
        isEmbedded = false;
        try
        {
            if (k >= 0 && k < static_cast<int>(embedded.size()))
            {
                demux->Select(Kind::Subtitle, embedded[k]);
                decoder = std::make_unique<SubtitleDecoder>(*renderer, demux->Params(embedded[k]), demux->TimeBase(embedded[k]));
                isEmbedded = seek = true;
            }
            else if (k >= 0 && k - embedded.size() < files.size())
                // times in the file count from the video's start, as the Demuxer's do
                decoder = SubtitleDecoder::Open(*renderer, files[k - embedded.size()]);
        }
        catch (const std::exception& e)
        {
            Problem(e.what());
            std::lock_guard lock(s.m);
            s.selected = -1;
            ++s.listed;
        }
    }

    bool Behind(double media) const { return isEmbedded && !end && (seek || readTo < media + kReadAhead); }

    // Some packets, then back to drawing.
    void Read(double media)
    {
        try
        {
            if (seek)
            {
                seek = false;
                end = false;
                decoder->Reset();
                readTo = media - SubtitleDecoder::kSeekPreroll;
                demux->Seek(readTo);
            }
            const double until = Clock::Qpc() + 0.004;
            const int video = demux->Selected(Kind::Video);
            while (Behind(media) && !s.stop && Clock::Qpc() < until)
            {
                if (!demux->Read(packet.get()))
                {
                    end = true;
                    break;
                }
                if (packet->stream_index == demux->Selected(Kind::Subtitle))
                    decoder->Decode(packet.get());
                if (video < 0 || packet->stream_index == video)
                {
                    const int64_t stamp = packet->dts != AV_NOPTS_VALUE ? packet->dts : packet->pts;
                    if (stamp != AV_NOPTS_VALUE)
                        readTo = (std::max)(readTo, stamp * av_q2d(packet->time_base));
                }
            }
        }
        catch (const std::exception& e) // what was read stays
        {
            Problem(e.what());
            end = true;
        }
    }

    void Run(const std::string& file)
    {
        Open(file);
        uint64_t serial = 0, jumps = 0;
        double next = 0;
        bool force = false;
        std::unique_lock lock(s.m);
        while (!s.stop)
        {
            if (s.wanted != kKeep)
            {
                const int k = s.wanted;
                s.wanted = kKeep;
                lock.unlock();
                Choose(k);
                lock.lock();
                serial = 0; // as after a jump
                continue;
            }
            if (!decoder || !s.known)
            {
                s.cv.wait_for(lock, std::chrono::milliseconds(50));
                continue;
            }
            const bool paused = s.paused;
            const double media = s.media + (paused ? 0 : (std::min)(Clock::Qpc() - s.at, 0.05) * s.rate);
            if (serial != s.serial)
            {
                serial = s.serial;
                next = media;
                force = true;
            }
            if (jumps != s.jumps)
            {
                jumps = s.jumps;
                seek |= isEmbedded;
            }
            const SubtitleFeed::View view = s.view;
            const double step = s.rate / (std::max)(s.hz, 1.0), lead = kLead * (std::max)(s.rate, 1.0);
            next = paused ? media : (std::max)(next, media);
            bool drew = false;
            while (!s.stop && serial == s.serial && (paused ? !drew : s.queue.size() < kQueue && next <= media + lead))
            {
                lock.unlock();
                renderer->SetVideoSize(view.videoWidth, view.videoHeight);
                const SubtitlePicture& p = renderer->Render(decoder.get(), next, view.width, view.height,
                                                            { view.video.x, view.video.y, view.video.width, view.video.height });
                FramePtr frame;
                lock.lock();
                if (serial == s.serial && (p.changed || force))
                {
                    if (!s.spare.empty())
                        frame = std::move(s.spare.back()), s.spare.pop_back();
                    lock.unlock();
                    if (!frame)
                        frame = std::make_unique<Frame>();
                    frame->start = next;
                    frame->picture = p;
                    frame->pixels.assign(p.pixels, p.pixels + static_cast<size_t>(p.place.width) * p.place.height * 4);
                    frame->picture.pixels = frame->pixels.data();
                    lock.lock();
                    if (serial == s.serial)
                    {
                        if (paused) // only the newest counts, also after a step back
                            s.DropQueue();
                        s.queue.push_back(std::move(frame));
                        force = false;
                    }
                    s.Recycle(frame);
                }
                drew = true;
                next += paused ? 0 : step;
            }
            if (Behind(media))
            {
                lock.unlock();
                Read(media);
                lock.lock();
                continue;
            }
            s.cv.wait_for(lock, std::chrono::milliseconds(paused ? 30 : 5));
        }
    }
};

SubtitleFeed::SubtitleFeed(const std::string& file) : _s(std::make_shared<Shared>())
{
    _thread = std::thread([s = _s, file] {
        SetThreadDescription(GetCurrentThread(), L"subtitles");
        try
        {
            Worker { *s }.Run(file);
        }
        catch (const std::exception& e) // the video goes on without them
        {
            std::lock_guard lock(s->m);
            s->problem = e.what();
            s->selected = -1;
            ++s->listed;
        }
        std::lock_guard lock(s->m);
        s->done = true;
        s->cv.notify_all();
    });
}

SubtitleFeed::~SubtitleFeed()
{
    bool done = false;
    {
        std::unique_lock lock(_s->m);
        _s->stop = true;
        _s->cv.notify_all();
        done = _s->cv.wait_for(lock, std::chrono::seconds(2), [this] { return _s->done; });
    }
    if (done)
        _thread.join();
    else
        _thread.detach(); // a read from a stalled share: it keeps what it holds
}

bool SubtitleFeed::Update(double media, double rate, bool paused, double screenHz, const View& view)
{
    Shared& s = *_s;
    std::lock_guard lock(s.m);
    bool news = s.seen != s.listed;
    s.seen = s.listed;
    // back: more than a pause takes off the time a picture was drawn for (two screen pictures at 4x)
    if (s.known && (media < s.media - 0.25 || media > s.media + 1))
    {
        ++s.jumps;
        ++s.serial;
        s.DropQueue();
        news |= s.shown != nullptr;
        s.Recycle(s.shown);
    }
    else if (!Same(view, s.view) || paused != s.paused)
    {
        ++s.serial;
        s.DropQueue();
    }
    s.known = true;
    s.media = media;
    s.at = Clock::Qpc();
    s.rate = rate;
    s.hz = screenHz;
    s.paused = paused;
    s.view = view;
    if (s.selected < 0 && s.shown) // the thread gave up
    {
        s.DropQueue();
        s.Recycle(s.shown);
        news = true;
    }
    const double slack = paused ? 0.001 : 0.5 * rate / (std::max)(screenHz, 1.0);
    while (s.selected >= 0 && !s.queue.empty() && s.queue.front()->start <= media + slack)
    {
        s.Recycle(s.shown);
        s.shown = std::move(s.queue.front());
        s.queue.pop_front();
        news = true;
    }
    s.cv.notify_all();
    return news;
}

const SubtitlePicture* SubtitleFeed::Picture() const
{
    return _s->shown && _s->shown->picture.place.width > 0 ? &_s->shown->picture : nullptr;
}

std::vector<std::string> SubtitleFeed::Names() const
{
    std::lock_guard lock(_s->m);
    return _s->names;
}

int SubtitleFeed::Selected() const
{
    std::lock_guard lock(_s->m);
    return _s->selected;
}

void SubtitleFeed::Select(int k)
{
    Shared& s = *_s;
    std::lock_guard lock(s.m);
    k = k >= 0 && k < static_cast<int>(s.names.size()) ? k : -1;
    if (k == s.selected)
        return;
    s.wanted = s.selected = k;
    ++s.serial;
    ++s.listed;
    s.DropQueue();
    s.Recycle(s.shown);
    s.cv.notify_all();
}

std::string SubtitleFeed::TakeProblem()
{
    std::lock_guard lock(_s->m);
    return std::exchange(_s->problem, {});
}
