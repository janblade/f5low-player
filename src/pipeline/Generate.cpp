// The generator thread: takes the prepared pictures in order, makes the ones between and puts them in their places.
// It lowers the multiplier when it cannot keep up and tries higher again later.
#include "State.h"
#include "TestSeam.h"

#include <cstdio>

namespace
{
MakerFactory g_testMaker;

struct Generate
{
    State& s;
    uint64_t& file; // the one being worked on
    std::unique_ptr<Gpu> gpu;
    std::unique_ptr<FrameMaker> maker;
    std::shared_ptr<Pool> pool; // of the maker's pictures: its targets live as long as it
    // What the maker was made for, or what failed
    struct Key
    {
        uint64_t file = 0, settings = 0;
        int generator = -1;
        uint32_t width = 0, height = 0, count = 0;
        DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
        bool hdr10 = false;
        bool SameButCount(const Key& k) const
        {
            return file == k.file && generator == k.generator && width == k.width && height == k.height && format == k.format &&
                   hdr10 == k.hdr10;
        }
        bool SameMaker(const Key& k) const { return SameButCount(k) && count == k.count; }
    } made, failed;
    std::vector<std::shared_ptr<void>> parked; // targets of a maker that threw: the GPU may still write them

    // the picture given to the maker before
    uint64_t lastEpoch = 0, lastIndex = 0;
    double lastSeconds = 0;
    uint32_t zeros = 0; // non-reset frames in a row with nothing made
    uint32_t breaks = 0; // times this generator broke with this file and size

    // Keeping up
    static constexpr uint32_t kNoLimit = 100;
    uint32_t limit = kNoLimit;
    double badSince = 0, badLast = 0, changedAt = 0, raisedAt = -1e9, raiseAfter = 10;
    uint32_t goodRun = 0;

    void Drop()
    {
        maker.reset();
        pool.reset();
        lastIndex = 0;
    }

    // slowedTo: the multiplier in use because the one asked for is too much
    void Problem(const std::string& why, uint32_t slowedTo = 0)
    {
        std::lock_guard lock(s.m);
        s.status.generationProblem = why;
        s.status.slowedTo = slowedTo;
    }

    // Under s.m. Not used again with this file (the window then takes the next generator), or after a change of settings.
    void GiveUp(const Key& key, const char* why, const std::string& detail)
    {
        failed = key;
        if (key.file != s.file || key.width != s.workWidth || key.height != s.workHeight)
            return;
        s.status.generationProblem = why;
        s.status.slowedTo = 0;
        s.status.detail = detail;
        s.generatorFound[static_cast<size_t>(key.generator)] = why;
    }

    void Forget()
    {
        limit = kNoLimit;
        badSince = 0;
        raiseAfter = 10;
        raisedAt = -1e9;
        zeros = 0;
        breaks = 0;
    }

    bool Start(const Key& key, const std::string& name)
    {
        const MakerSetup setup { key.width, key.height, key.format, key.hdr10, key.count };
        {
            std::lock_guard lock(s.m);
            s.makeSince = State::Now();
            s.starting = true;
            s.making = key.generator;
        }
        std::string why;
        uint32_t most = 0;
        try
        {
            if (!gpu)
                gpu = s.root->NewContext();
            const std::wstring f5low = s.folder + L"\\f5low\\f5low.dll";
            if (g_testMaker)
                maker = g_testMaker(name, *gpu, setup);
            else if (name == "tensor")
                maker = MakeTensorMaker(*gpu, setup, f5low);
            else if (name == "fsr")
                maker = MakeFsrMaker(*gpu, setup, s.folder + L"\\amd_fidelityfx_loader_dx12.dll");
            else
                maker = MakeSinkMaker(*gpu, setup, name, f5low);
            pool = std::make_shared<Pool>(*s.root, key.width, key.height, key.format, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            made = key;
            lastIndex = 0;
        }
        catch (const TooMany& e)
        {
            why = e.what();
            most = e.most;
            Drop();
        }
        catch (const std::exception& e)
        {
            why = e.what();
            Drop();
        }
        std::lock_guard lock(s.m);
        s.makeSince = 0;
        s.starting = false;
        const size_t g = static_cast<size_t>(key.generator);
        if (why.empty())
        {
            s.generatorFound[g].clear();
            s.status.generationProblem.clear();
            return true;
        }
        if (most > 0 && most < key.count) // it can do fewer: the next picture starts it again with those
        {
            s.generators[g].maxCount = most + 1;
            return false;
        }
        GiveUp(key, "Does not work here with this video", why);
        return false;
    }

    // A second of falling behind lowers the multiplier by one; a long time with room to spare raises it again, ever more
    // rarely if that did not last.
    void Adapt(uint32_t count, uint32_t wanted, double ms, double interval, bool late)
    {
        const double now = State::Now();
        double median;
        {
            std::lock_guard lock(s.m); // a new file empties it
            median = s.generate.Median();
        }
        const bool bad = count > 0 && (ms > 0.9 * interval || (late && ms > 0.5 * interval));
        if (bad)
        {
            goodRun = 0;
            if (badSince == 0 || now - badLast > 1) // two hitches far apart are no second of falling behind
                badSince = now;
            else if (now - badSince >= 1.0)
            {
                limit = count - 1;
                if (median > 1.8 * interval) // far too slow: not down one by one
                    limit = std::min(limit, static_cast<uint32_t>(count * interval / median));
                raiseAfter = now - raisedAt < 5 ? std::min(raiseAfter * 2, 160.0) : 10;
                changedAt = now;
                badSince = 0;
            }
            badLast = now;
        }
        else if (++goodRun >= 3)
            badSince = 0;
        if (limit < wanted && badSince == 0 && now - changedAt >= raiseAfter &&
            (count == 0 || median * (count + 2) / (count + 1) < 0.75 * interval))
        {
            limit = count + 1;
            changedAt = raisedAt = now;
        }
        if (limit >= wanted)
            return;
        if (limit == 0)
        {
            // not even 2x: another generator may be faster. Without one it is tried again now and then
            std::unique_lock lock(s.m);
            if (s.AnotherGenerator(made.generator))
            {
                GiveUp(made, "Too slow on this computer for this video", std::to_string(median) + " ms per picture at " + std::to_string(count + 1) + "x");
                if (made.file == s.file)
                    s.generatorSlow[static_cast<size_t>(made.generator)] = true;
                lock.unlock();
                Drop();
                return;
            }
        }
        Problem("", limit + 1);
    }

    void Take(std::unique_ptr<Prepared>& next, std::unique_lock<std::mutex>& lock)
    {
        Prepared& f = *next;
        const PlayerSettings settings = s.settings;
        const uint64_t serial = s.settingsSerial;
        uint32_t wanted = s.Wanted();
        const double rate = s.clock.Rate();
        const bool paused = s.clock.Paused();
        const bool stale = !paused && f.seconds < s.clock.Now() - 0.05 && !(lastIndex == 0);
        const std::string name = wanted ? s.generators[static_cast<size_t>(settings.generator)].name : "";
        const uint32_t most = wanted ? s.generators[static_cast<size_t>(settings.generator)].maxCount - 1 : 0;
        lock.unlock();
        if (wanted == 0)
        {
            lastIndex = 0;
            Problem("");
            return;
        }
        // XeFG Tensor makes fewer than it was built for without a rebuild; the others are built for their number
        const uint32_t count = std::min(wanted, limit);
        Key key { f.file, serial, settings.generator, f.colors->width, f.colors->height, name == "tensor" ? most : std::max(count, 1u),
                  f.colors->format, f.color.pq };
        // What was learnt about keeping up holds for another multiplier, not for another generator or picture
        if (!made.SameButCount(key))
            Forget();
        if (maker && !made.SameMaker(key))
            Drop();
        if (!maker)
        {
            if (failed.SameButCount(key) && failed.settings == serial)
                return;
            if (Start(key, name)) // this picture is the new maker's first
                Make(next, std::max(count, 1u), wanted, false, f.duration / rate * 1000, true);
            return;
        }
        const double interval = std::max((f.seconds - lastSeconds) / rate, 0.001) * 1000;
        if (paused || lastEpoch != f.epoch)
            badSince = 0;
        const bool follows = lastIndex != 0 && f.index == lastIndex + 1 && f.epoch == lastEpoch;
        if (count == 0 || stale) // nothing to make (yet): the next one starts afresh
        {
            lastIndex = 0;
            if (paused) // a stale one is a sign of being too slow itself
                badSince = 0;
            if (!paused && count == 0)
                Adapt(0, wanted, 0, f.duration / rate * 1000, false);
            return;
        }
        Make(next, count, wanted, follows && !f.reset, follows ? interval : f.duration / rate * 1000, paused);
    }

    void Make(std::unique_ptr<Prepared>& next, uint32_t count, uint32_t wanted, bool follows, double interval, bool paused)
    {
        Prepared& f = *next;
        std::vector<std::shared_ptr<Held>> pictures;
        std::vector<ID3D12Resource*> targets;
        uint32_t got = 0;
        std::string why;
        const double start = State::Now();
        {
            std::lock_guard lock(s.m);
            s.makeSince = start;
            s.making = made.generator;
        }
        try
        {
            for (uint32_t k = 0; k < count; ++k)
            {
                pictures.push_back(std::make_shared<Held>(pool));
                targets.push_back(pictures.back()->texture.Get());
            }
            const double milliseconds = follows ? (f.seconds - lastSeconds) * 1000 : f.duration * 1000;
            got = maker->Make({ f.picture.Get(), f.motion.Get(), !follows, static_cast<float>(milliseconds) }, targets);
        }
        catch (const std::exception& e)
        {
            why = e.what();
        }
        const double ms = (State::Now() - start) * 1000;
        const double before = lastSeconds;
        lastSeconds = f.seconds;
        lastIndex = f.index;
        lastEpoch = f.epoch;
        if (!why.empty())
        {
            // the GPU may still read the source and write the targets
            for (auto& p : pictures)
                parked.push_back(std::move(p));
            const uint64_t of = f.file;
            parked.push_back(std::shared_ptr<Prepared>(std::move(next)));
            const Key broke = made;
            Drop();
            {
                std::lock_guard lock(s.m);
                s.makeSince = 0;
                s.status.detail = why;
                if (++breaks > 1) // once may be chance: the next picture starts it again
                    GiveUp(broke, "Stopped working with this video", why);
            }
            if (FAILED(s.root->Device()->GetDeviceRemovedReason()))
                s.Fail(of, why);
            return;
        }
        bool late = false;
        {
            std::lock_guard lock(s.m);
            s.makeSince = 0;
            if (f.epoch != s.epoch)
                return;
            s.generate.Add(ms);
            if (follows && got > 0)
            {
                got = std::min(got, count);
                s.lastMade = State::Now();
                s.status.madeBy = made.generator;
                const double shown = s.store.empty() || !s.picked ? -1e30 : s.store.front()->seconds;
                const double now = s.clock.Paused() ? -1e30 : s.clock.Now();
                for (uint32_t k = 0; k < got; ++k)
                {
                    std::shared_ptr<Held>& p = pictures[k];
                    p->seconds = before + (f.seconds - before) * (k + 1.0) / (got + 1.0);
                    p->duration = (f.seconds - before) / (got + 1.0);
                    p->isSource = false;
                    p->sourceWidth = f.sourceWidth;
                    p->sourceHeight = f.sourceHeight;
                    p->ai = f.ai;
                    p->pixelAspect = f.pixelAspect;
                    p->rotation = f.rotation;
                    p->color = f.color;
                    ++s.status.made;
                    if (p->seconds < now || p->seconds <= shown)
                    {
                        ++s.status.late;
                        late = true;
                    }
                    if (p->seconds > shown)
                        s.Insert(std::move(p));
                }
            }
        }
        if (follows)
            zeros = got ? 0 : zeros + 1;
        if (zeros == 5)
            Problem("it is not making pictures");
        else if (zeros == 30)
        {
            {
                std::lock_guard lock(s.m);
                GiveUp(made, "Makes no pictures with this video", "nothing made 30 times in a row");
            }
            Drop();
            return;
        }
        else if (got > 0)
            Problem("");
        if (!paused)
            Adapt(count, wanted, ms, interval, late);
    }

    void Run()
    {
        std::unique_lock lock(s.m);
        while (!s.stop)
        {
            if (file != s.file)
            {
                file = s.file;
                lock.unlock();
                Drop();
                Forget();
                lock.lock();
                continue;
            }
            if (s.gen.empty())
            {
                s.Wait(lock, 200);
                // A maker may own a window of this thread: whoever sends it a message waits for this
                lock.unlock();
                for (MSG message; PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE);)
                    DispatchMessageW(&message);
                lock.lock();
                continue;
            }
            std::unique_ptr<Prepared> next = std::move(s.gen.front());
            s.gen.pop_front();
            s.cv.notify_all();
            if (next->epoch != s.epoch || next->file != s.file)
            {
                lock.unlock();
                next.reset();
                lock.lock();
                continue;
            }
            Take(next, lock); // returns unlocked
            next.reset();
            lock.lock();
        }
        lock.unlock();
        Drop();
    }
};
} // namespace

void SetTestMaker(MakerFactory factory) { g_testMaker = std::move(factory); }
bool HasTestMaker() { return static_cast<bool>(g_testMaker); }

void GenerateThread(State& s, uint64_t& file)
{
    Generate { s, file }.Run();
}
