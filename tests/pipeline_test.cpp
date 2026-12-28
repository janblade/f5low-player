// Plays through Player::Pick with a simulated screen: no window, no focus, sound muted, the D3D12 debug layer on.
//   pipeline_test <mode> <player folder> <clip or clip folder> [options]     (tests/pipeline_test.py runs them all)
// Clips made by the script carry their picture number as 16 black / white blocks along the top, so that what is shown
// can be told from the texture itself.
#include "check.h"
#include "media/Demuxer.h"
#include "pipeline/Player.h"
#include "pipeline/TestSeam.h"
#include "youtube/YouTube.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>
#include <thread>

extern "C"
{
#include <libavcodec/packet.h>
}

#include <psapi.h>
#include <timeapi.h>
#include <tlhelp32.h>

namespace
{
double Now() { return Clock::Qpc(); }
void Sleep_(double seconds) { std::this_thread::sleep_for(std::chrono::duration<double>(seconds)); }

struct Rig
{
    Gpu gpu;
    std::unique_ptr<Player> player;
    PlayerSettings settings;
    ShownPicturePtr shown;
    double screen = 1.0 / 144, next = 0;
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);

    Rig(const std::wstring& folder, bool debug, int generator = 0, uint32_t multiplier = 6) : gpu(debug)
    {
        player = std::make_unique<Player>(gpu, folder);
        player->SetMuted(true);
        settings.generator = generator;
        settings.multiplier = multiplier;
        player->Apply(settings);
    }
    void Apply() { player->Apply(settings); }
    PlayerStatus Status() { return player->Status(); }

    // One refresh of the screen. True: another picture than at the one before.
    double phase = 0, asked = 0; // s: added to the time a picture is picked for; that time
    bool Tick()
    {
        const double now = Now();
        next = std::max(next + screen, now - screen);
        if (next > now) // an ordinary sleep can be 16 ms late in a process without a window
        {
            LARGE_INTEGER due;
            due.QuadPart = -static_cast<LONGLONG>((next - now) * 1e7);
            SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
            WaitForSingleObject(timer, 100);
        }
        Clock& clock = player->MediaClock();
        ShownPicturePtr p = player->Pick(asked = clock.Now() + phase + (clock.Paused() ? 0 : (next + screen - Now()) * clock.Rate())); // for the refresh, as the window does,
        // however late the timer woke this up
        if (!p || p == shown)
            return false;
        shown = std::move(p);
        return true;
    }
    void Run(double seconds)
    {
        for (const double end = Now() + seconds; Now() < end;)
            Tick();
    }
    bool Until(const std::function<bool()>& done, double seconds = 15)
    {
        for (const double end = Now() + seconds; Now() < end; Tick())
            if (done())
                return true;
        return false;
    }
    bool State(PlayerStatus::State state, double seconds = 15)
    {
        return Until([&] { return Status().state == state; }, seconds);
    }
    bool Open(const std::string& file, double at = 0)
    {
        shown.reset();
        player->Open(file, at);
        return Until([&] { return shown != nullptr; });
    }
    bool Open(const MediaSource& source, double at = 0)
    {
        shown.reset();
        player->Open(source, at);
        return Until([&] { return shown != nullptr; });
    }
    // The picture number written into the shown picture.
    int Number()
    {
        if (!shown)
            return -1;
        const Image image = gpu.Read(shown->texture.Get());
        int n = 0;
        for (int bit = 0; bit < 16; ++bit)
        {
            const size_t x = (bit * 40 + 20) * image.width / 640, y = 20 * image.height / 360;
            const uint8_t* p = &image.pixels[(y * image.width + x) * 4];
            n |= (p[1] > 127) << bit;
        }
        return n;
    }
};

void Debug(Rig& rig)
{
    const uint64_t errors = rig.gpu.DebugErrors();
    printf("debug layer errors: %llu\n", static_cast<unsigned long long>(errors));
    CHECK(errors == 0);
}

// A stand-in generator: copies the picture into the targets, after misbehaving as asked.
struct FakeMaker : FrameMaker
{
    Gpu& gpu;
    std::string how;
    FakeMaker(Gpu& g, std::string h) : gpu(g), how(std::move(h)) {}
    const char* Name() const override { return "fake"; }
    uint32_t Make(const SourceFrame& frame, const std::vector<ID3D12Resource*>& targets) override
    {
        if (how == "throw")
            throw std::runtime_error("the fake generator broke");
        if (how == "zero")
            return 0;
        if (how == "slow") // 40 ms at 6x, 32 at 5x, 24 at 4x: too slow for 30 fps pictures above 4x
            Sleep(static_cast<DWORD>(8 * targets.size()));
        if (how == "crawl")
            Sleep(90);
        if (how == "hang")
            Sleep(600000);
        ID3D12GraphicsCommandList* list = gpu.Begin();
        for (ID3D12Resource* t : targets)
        {
            list->CopyResource(t, frame.color);
            Gpu::Barrier(list, t, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
        }
        gpu.Run();
        return frame.reset ? 0 : static_cast<uint32_t>(targets.size());
    }
};
void Fake(const std::string& how)
{
    SetTestMaker([how](const std::string&, Gpu& gpu, const MakerSetup&) -> std::unique_ptr<FrameMaker>
                 { return std::make_unique<FakeMaker>(gpu, how); });
}

// Plays a numbered clip and holds what each refresh shows against the grid of source and made times.
void Play(const std::wstring& folder, const std::string& clip, double fps, uint32_t multiplier, double seconds, int generator, bool debug, bool expectMade)
{
    Rig rig(folder, debug, generator, multiplier);
    CHECK(rig.Open(clip));
    const double step = 1 / (fps * std::max<uint32_t>(multiplier, 1));
    // the generator's start-up (a second or two) is not what is measured
    CHECK(rig.Until([&] { return !expectMade || rig.Status().made > fps; }, 40));
    int slots = 0, wrong = 0, backwards = 0, numberWrong = 0, checked = 0;
    double farthest = 0, last = -1;
    std::set<long long> seen;
    int made = 0, sources = 0;
    std::vector<double> distances;
    const double from = rig.player->MediaClock().Now();
    const uint64_t lateBefore = rig.Status().late, underrunsBefore = rig.Status().underruns;
    for (const double end = Now() + seconds; Now() < end;)
    {
        const bool changed = rig.Tick();
        const double t = rig.player->MediaClock().Now();
        ++slots;
        const double distance = rig.shown->seconds - t;
        distances.push_back(distance);
        farthest = std::max(farthest, std::fabs(distance));
        // nearest of the grid: within half a step, and a screen refresh for when the clock was read
        wrong += std::fabs(distance) > step / 2 + rig.screen + 0.003;
        if (!changed)
            continue;
        backwards += rig.shown->seconds < last;
        last = rig.shown->seconds;
        seen.insert(std::llround(rig.shown->seconds / step));
        made += !rig.shown->isSource;
        sources += rig.shown->isSource;
        if (rig.shown->isSource && checked < 40 && sources % 3 == 0)
        {
            ++checked;
            numberWrong += rig.Number() != static_cast<int>(std::llround(rig.shown->seconds * fps));
        }
    }
    if (expectMade && std::fabs(step - rig.screen) < 1e-6) // a picture for every refresh, the refreshes half way between them
    {
        rig.phase = rig.shown->seconds - rig.asked + step / 2;
        rig.Run(0.05);
        int uneven = 0;
        for (int i = 0; i < 300; ++i)
        {
            const double before = rig.shown->seconds;
            uneven += !rig.Tick() || rig.shown->seconds - before > step * 1.5;
        }
        rig.phase = 0;
        printf("  refreshes half way between two pictures: %d of 300 repeated or skipped one\n", uneven);
        CHECK(uneven <= 6);
    }
    const PlayerStatus s = rig.Status();
    const long long expected = seen.empty() ? 0 : *seen.rbegin() - *seen.begin() + 1;
    std::sort(distances.begin(), distances.end());
    printf("%.0f fps x%u: %d slots, %zu pictures of %lld on the grid, %d made (%.0f %%), %d slots off, %d backwards, %d of %d numbers wrong\n", fps,
           multiplier, slots, seen.size(), expected, made, 100.0 * made / std::max(1, made + sources), wrong, backwards, numberWrong, checked);
    printf("  picture - clock: median %+.1f ms, worst %.1f ms; late %llu, underruns %llu, prepare %.2f ms, generate %.2f ms; %s\n",
           distances[distances.size() / 2] * 1000, farthest * 1000, static_cast<unsigned long long>(s.late - lateBefore),
           static_cast<unsigned long long>(s.underruns - underrunsBefore), s.prepareMs, s.generateMs, s.generationProblem.c_str());
    printf("  underruns before the measured part: %llu\n", static_cast<unsigned long long>(underrunsBefore));
    CHECK(s.underruns == underrunsBefore);
    CHECK(backwards == 0);
    CHECK(numberWrong == 0 && checked > 5);
    CHECK(wrong <= slots / 100);
    CHECK(s.state == PlayerStatus::Playing);
    CHECK(rig.player->MediaClock().Now() - from > seconds * 0.95);
    if (expectMade)
    {
        // a screen slower than the pictures shows one per refresh
        CHECK(static_cast<long long>(seen.size()) >= std::min<long long>(expected, std::llround(seconds / rig.screen)) * 95 / 100);
        CHECK(made > std::min(sources * static_cast<int>(multiplier - 1), slots - sources) * 9 / 10);
    }
    Debug(rig);
}

void Seeks(const std::wstring& folder, const std::string& clip, double fps, bool debug)
{
    Rig rig(folder, debug);
    CHECK(rig.Open(clip));
    CHECK(rig.State(PlayerStatus::Playing));
    const double duration = rig.Status().duration;
    srand(5);
    const auto at = [&] { return (rand() % 10000) / 10000.0 * (duration - 0.2); };
    int wrong = 0, lost = 0;
    double worst = 0, total = 0;
    rig.player->Pause();
    for (int i = 0; i < 100; ++i)
    {
        const double t = at();
        const uint64_t epoch = rig.shown->epoch;
        const double start = Now();
        rig.player->Seek(t);
        if (!rig.Until([&] { return rig.shown->epoch != epoch; }, 5))
        {
            ++lost;
            continue;
        }
        const double took = Now() - start;
        worst = std::max(worst, took);
        total += took;
        // the source picture showing at t, and it is the first one of the new epoch that is shown
        const int want = static_cast<int>(std::floor(t * fps + 0.5 * 0.999)), got = rig.Number();
        if (got != want && got != static_cast<int>(std::floor(t * fps)))
        {
            ++wrong;
            printf("  seek %.3f: picture %d, expected %d\n", t, got, static_cast<int>(t * fps));
        }
    }
    printf("100 seeks while paused: %d wrong, %d without a picture, mean %.0f ms, worst %.0f ms\n", wrong, lost, total * 10, worst * 1000);
    CHECK(wrong == 0 && lost == 0);

    rig.player->Play();
    std::set<uint64_t> epochs;
    double target = 0;
    const double start = Now();
    for (int i = 0; i < 200; ++i) // a drag: 30 a second
    {
        target = i < 100 ? duration * 0.8 * i / 100 : at();
        rig.player->Seek(target);
        for (const double end = start + (i + 1) / 30.0; Now() < end;)
            if (rig.Tick())
                epochs.insert(rig.shown->epoch);
    }
    printf("200 seeks in %.1f s: pictures from %zu of them\n", Now() - start, epochs.size());
    CHECK(epochs.size() > 30);
    rig.player->Pause();
    rig.player->Seek(3.0);
    CHECK(rig.Until([&] { return std::fabs(rig.shown->seconds - 3.0) < 0.5 / fps; }, 5));
    rig.Run(0.5);
    CHECK(rig.Number() == static_cast<int>(3 * fps));
    rig.player->Play();
    rig.Run(1.5);
    CHECK(rig.Status().state == PlayerStatus::Playing);
    CHECK(std::fabs(rig.shown->seconds - rig.player->MediaClock().Now()) < 0.05);
    // a file opened in the middle
    CHECK(rig.Open(clip, 7.0));
    CHECK(rig.Number() == static_cast<int>(7 * fps));
    Debug(rig);
}

double CpuSeconds()
{
    FILETIME c, e, k, u;
    GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
    const auto value = [](FILETIME f) { return ((static_cast<uint64_t>(f.dwHighDateTime) << 32) | f.dwLowDateTime) * 1e-7; };
    return value(k) + value(u);
}

// Pause, step, the end, replay; settings changed in motion. clip: numbered, 6 s, 30 fps.
void Control(const std::wstring& folder, const std::string& clip, const std::string& longClip, bool debug)
{
    Rig rig(folder, debug);
    CHECK(rig.Open(clip));
    CHECK(rig.Until([&] { return rig.Status().made > 30; }, 40));
    rig.player->Pause();
    rig.Run(0.5);
    const int paused = rig.Number();
    const double position = rig.Status().position;
    const double cpu = CpuSeconds();
    Sleep_(2);
    printf("paused: CPU %.1f %% of one core\n", (CpuSeconds() - cpu) * 50);
    rig.Run(0.3);
    CHECK(rig.Status().state == PlayerStatus::Paused);
    CHECK(rig.Status().position == position);
    CHECK(rig.Number() == paused);
    rig.player->Step(1); // to a source picture, whose number can be read
    CHECK(rig.Until([&] { return rig.shown->isSource; }, 3));
    rig.Run(0.2);

    const auto step = [&](int n)
    {
        const int before = rig.Number();
        rig.player->Step(n);
        rig.Until([&] { return rig.shown->isSource && rig.Number() == before + n; }, 3);
        rig.Run(0.15);
        const int got = rig.Number();
        if (got != before + n)
            printf("  step %+d from %d shows %d\n", n, before, got);
        CHECK(got == before + n);
    };
    step(1);
    step(1);
    step(1);
    step(1);
    step(1);
    step(-1);
    step(-1);
    step(5);
    step(-10);
    step(1);
    const int here = rig.Number();
    rig.player->Play();
    rig.Run(0.5);
    CHECK(rig.Status().state == PlayerStatus::Playing);
    CHECK(rig.Number() >= here + 10 && rig.Number() <= here + 18);

    rig.player->Seek(rig.Status().duration - 0.5);
    CHECK(rig.State(PlayerStatus::Ended, 8));
    rig.Run(0.5);
    printf("ended at %.3f of %.3f, picture %d\n", rig.Status().position, rig.Status().duration, rig.Number());
    CHECK(rig.Number() == 179);
    rig.player->Play();
    CHECK(rig.Until([&] { return rig.Status().state == PlayerStatus::Playing && rig.Number() < 30; }, 5));

    // settings in motion: the sound goes on, the pictures go on
    CHECK(rig.Open(longClip));
    rig.Run(2);
    const uint64_t underruns = rig.Status().underruns;
    int frozen = 0;
    const auto run = [&](const char* what, double seconds)
    {
        rig.Apply();
        const double from = rig.player->MediaClock().Now();
        int pictures = 0;
        double last = -1, longest = 0, since = Now();
        for (const double end = Now() + seconds; Now() < end;)
            if (rig.Tick())
            {
                ++pictures;
                longest = std::max(longest, Now() - since);
                since = Now();
                CHECK(rig.shown->seconds >= last);
                last = rig.shown->seconds;
            }
        longest = std::max(longest, Now() - since);
        const PlayerStatus s = rig.Status();
        const double moved = rig.player->MediaClock().Now() - from;
        printf("  %-16s %3d pictures, longest wait %4.0f ms, clock +%.2f s, %ux%u; %s%s\n", what, pictures, longest * 1000, moved,
               rig.shown->width, rig.shown->height, s.generationProblem.c_str(), s.neuralProblem.c_str());
        frozen += pictures < 3;
        return pictures;
    };
    rig.settings.multiplier = 1;
    run("off", 0.7);
    const uint64_t offMade = rig.Status().made;
    CHECK(run("off, later", 0.7) < 30);
    CHECK(rig.Status().made == offMade && !rig.Status().generating);
    rig.settings.multiplier = 3;
    CHECK(run("3x", 0.8) > 50);
    rig.settings.generator = 2;
    rig.settings.multiplier = 2;
    run("fsr", 1.0);
    if (rig.player->Generators()[1].unavailable.empty())
        for (const uint32_t multiplier : { 6u, 3u })
            for (const int generator : { 1, 0, 1 })
            {
                rig.settings.generator = generator;
                rig.settings.multiplier = multiplier;
                const uint64_t before = rig.Status().made;
                run(generator ? "intel" : "tensor", 1.5);
                CHECK(rig.Status().made > before + 30 && rig.Status().generationProblem.empty());
            }
    rig.settings.generator = 0;
    rig.settings.multiplier = 6;
    run("tensor 6x", 0.8);
    rig.settings.neural = true;
    run("neural on", 1.5);
    rig.settings.neuralStrength = 0.4f;
    run("strength 0.4", 0.6);
    rig.settings.maxWidth = 320;
    rig.settings.maxHeight = 180;
    run("limit 320x180", 1.0);
    CHECK(rig.shown->width == 320 && rig.shown->height == 180);
    CHECK(rig.Status().neuralProblem.empty());
    rig.settings.neural = false;
    rig.settings.maxWidth = rig.settings.maxHeight = 0;
    run("back", 0.8);
    rig.player->SetSpeed(2);
    const double from = rig.player->MediaClock().Now();
    const uint64_t made = rig.Status().made;
    run("speed 2x", 1.0);
    CHECK(std::fabs(rig.player->MediaClock().Now() - from - 2) < 0.25);
    printf("  made at 2x speed: %llu (source 60 a second, 6x asked: 2 per source picture)\n",
           static_cast<unsigned long long>(rig.Status().made - made));
    CHECK(rig.Status().made - made > 60 && rig.Status().made - made < 160);
    rig.player->SetSpeed(1);
    rig.player->SelectAudio(-1);
    run("sound off", 0.5);
    CHECK(rig.Status().audioTrack == -1);
    rig.player->SelectAudio(1);
    run("sound on", 0.5);
    CHECK(rig.Status().audioTrack == 1);
    CHECK(rig.Status().state == PlayerStatus::Playing);
    CHECK(frozen == 0);
    printf("underruns over the changes: %llu\n", static_cast<unsigned long long>(rig.Status().underruns - underruns));
    Debug(rig);
}

// Odd and broken files, clips of the script's folder.
void Files(const std::wstring& folder, const std::string& clips, bool debug)
{
    Rig rig(folder, debug);
    const auto path = [&](const char* name) { return clips + "/" + name; };
    for (const char* bad : { "nothing.mkv", "text.mkv", "empty.mkv" })
    {
        rig.player->Open(path(bad));
        CHECK(rig.State(PlayerStatus::Failed, 5));
        printf("%-12s %s\n", bad, rig.Status().error.c_str());
        CHECK(!rig.Status().error.empty() && !rig.Tick());
    }
    // plays to its end
    const auto through = [&](const char* name, double limit)
    {
        rig.shown.reset();
        rig.player->Open(path(name));
        int pictures = 0, backwards = 0;
        double first = -1, last = -1, gapMade = 0;
        const double start = Now();
        while (Now() - start < limit && rig.Status().state != PlayerStatus::Ended && rig.Status().state != PlayerStatus::Failed)
            if (rig.Tick())
            {
                ++pictures;
                backwards += rig.shown->seconds < last;
                first = first < 0 ? rig.shown->seconds : first;
                last = rig.shown->seconds;
                if (!rig.shown->isSource)
                    gapMade = std::max(gapMade, rig.shown->duration);
            }
        const PlayerStatus s = rig.Status();
        printf("%-14s %s after %.1f s: %d pictures, times %.2f to %.2f, position %.2f of %.2f, made %llu, cuts %llu, damaged %llu %s %s\n", name,
               s.state == PlayerStatus::Ended ? "ended" : "NOT ENDED", Now() - start, pictures, first, last, s.position, s.duration,
               static_cast<unsigned long long>(s.made), static_cast<unsigned long long>(s.cuts), static_cast<unsigned long long>(s.damaged),
               s.error.c_str(), s.generationProblem.c_str());
        CHECK(s.state == PlayerStatus::Ended);
        CHECK(backwards == 0);
        CHECK(gapMade < 0.2);
        return std::pair { pictures, last };
    };
    CHECK(through("truncated.mkv", 12).first > 20);
    CHECK(through("silent.mkv", 8).second > 1.9);
    through("one.mkv", 5);
    CHECK(rig.shown && rig.shown->isSource);
    CHECK(through("sound.m4a", 8).first == 0);
    CHECK(rig.Status().position > 1.9);
    CHECK(through("vfr.mkv", 10).first > 30);
    CHECK(through("offset.ts", 8).second < 3);
    CHECK(through("backwards.ts", 12).second > 3.5);
    for (const char* name : { "spike.ts", "forward.ts" })
    {
        const double last = through(name, 12).second;
        CHECK(last > 3.8 && last < 4.5);
    }
    const double holeStart = Now();
    CHECK(through("hole.mkv", 24).second > 17.8);
    CHECK(Now() - holeStart > 17.5 && rig.Status().position > 17.8); // nothing of the hole was skipped
    through("sizes.ts", 10);
    CHECK(rig.shown && rig.shown->width == 480);
    through("odd.mkv", 8);
    through("wide.mkv", 8); // a pixel aspect of 100 in the header is ignored
    CHECK(rig.shown && rig.shown->pixelAspect == 1);
    for (const char* name : { "tenbit.mkv", "pq.mkv" })
    {
        through(name, 8);
        CHECK(rig.Status().made > 100 && rig.Status().generationProblem.empty());
    }

    // a cut: nothing is made across it
    for (const char* name : { "cut.mkv", "alike.mkv", "flash.mkv" })
    {
        rig.shown.reset();
        rig.player->Open(path(name));
        int across = 0, made = 0;
        while (rig.Status().state != PlayerStatus::Ended && rig.Status().state != PlayerStatus::Failed)
            if (rig.Tick() && !rig.shown->isSource)
            {
                ++made;
                across += rig.shown->seconds > 2.0 - 1.0 / 30 + 0.001 && rig.shown->seconds < 2.0 - 0.001;
            }
        const uint64_t cuts = rig.Status().cuts;
        printf("%s: cuts %llu, %d made pictures shown, %d from 1.97 to 2.00\n", name, static_cast<unsigned long long>(cuts), made, across);
        if (strcmp(name, "flash.mkv") == 0)
            CHECK(cuts == 0 && across > 0 && made > 100);
        else
            CHECK(cuts == 1 && across == 0 && made > 100);
    }
    Debug(rig);
}

struct Held_
{
    DWORD handles;
    double megabytes;
};
Held_ Holding()
{
    Held_ h {};
    GetProcessHandleCount(GetCurrentProcess(), &h.handles);
    PROCESS_MEMORY_COUNTERS_EX m {};
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof(m));
    h.megabytes = m.PrivateUsage / 1048576.0;
    return h;
}

// f5low's unlock off: Intel XeFG makes fewer than asked for, and the player goes on with those. clip: 24 fps
void Few(const std::wstring& folder, const std::string& clip, bool debug)
{
    SetEnvironmentVariableA("F5LOW_INTEL_UNLOCK", "0");
    Rig rig(folder, debug, 1, 6);
    CHECK(rig.Open(clip));
    rig.Run(3);
    const PlayerStatus status = rig.Status();
    printf("  asked for 6x: at most %ux here, %llu made; %s\n", rig.player->Generators()[1].maxCount,
           static_cast<unsigned long long>(status.made), status.generationProblem.c_str());
    CHECK(rig.player->Generators()[1].maxCount < 6 && rig.player->Generators()[1].unavailable.empty());
    CHECK(status.made > 40 && status.generationProblem.empty());
    Debug(rig);
}

// AI upscale. clip: numbered, 30 fps, smaller than the screen given here; pq: the same in HDR
void Larger(const std::wstring& folder, const std::string& clip, const std::string& pq, bool debug)
{
    Rig rig(folder, debug, 0, 3);
    rig.settings.maxWidth = 2560;
    rig.settings.maxHeight = 1440;
    rig.Apply();
    CHECK(rig.Open(clip));
    if (!rig.shown)
        return;
    const uint32_t w = rig.shown->sourceWidth, h = rig.shown->sourceHeight;
    CHECK(rig.shown->width == w && rig.shown->height == h && !rig.shown->ai);
    const uint32_t outW = std::min(2 * w, 2560u), outH = std::min(2 * h, 1440u);
    const auto large = [&] { return rig.shown->ai && rig.shown->width == outW && rig.shown->height == outH && rig.shown->sourceWidth == w; };
    const auto plain = [&] { return !rig.shown->ai && rig.shown->width == w; };
    const auto right = [&] { return !rig.shown->isSource || rig.Number() == std::lround(rig.shown->seconds * 30); };

    rig.settings.ai = true;
    double from = Now();
    rig.Apply();
    CHECK(rig.Until(large));
    printf("  %ux%u to %ux%u: on after %.0f ms, ", w, h, outW, outH, (Now() - from) * 1000);
    CHECK(rig.Until([&] { return !rig.shown->isSource; })); // the generator starts anew at that size
    printf("with pictures made in between after %.0f ms; ", (Now() - from) * 1000);
    int made = 0, sources = 0, wrong = 0;
    for (const double end = Now() + 4; Now() < end;)
        if (rig.Tick())
        {
            CHECK(large());
            (rig.shown->isSource ? sources : made) += 1;
        }
    for (int k = 0; k < 10; ++k)
        if (rig.Until([&] { return rig.shown->isSource; }))
            wrong += !right(), rig.Tick();
    const PlayerStatus s = rig.Status();
    printf("%d shown, %d of them made, %d numbers wrong, prepare %.2f ms, generate %.2f ms; %s\n", made + sources, made, wrong, s.prepareMs, s.generateMs,
           s.aiProblem.c_str());
    CHECK(sources > 110 && made > 228 && wrong == 0 && s.aiProblem.empty());
    // paused, the picture changes too
    rig.player->Pause();
    CHECK(rig.State(PlayerStatus::Paused));
    for (const bool on : { false, true })
    {
        rig.settings.ai = on;
        rig.Apply();
        CHECK(on ? rig.Until(large) : rig.Until(plain));
        CHECK(right());
    }
    rig.player->Play();
    // not where nothing is enlarged, and not with HDR, which says so
    rig.settings.maxWidth = w;
    rig.settings.maxHeight = h;
    rig.Apply();
    CHECK(rig.Until(plain) && rig.Status().aiProblem.empty() && rig.Status().aiIdle);
    rig.settings.maxWidth = 2560;
    rig.settings.maxHeight = 1440;
    rig.Apply();
    CHECK(rig.Until(large));
    CHECK(rig.Open(pq));
    rig.Run(1);
    CHECK(!rig.shown->ai && !rig.Status().aiProblem.empty());
    CHECK(rig.Open(clip) && rig.Until(large) && rig.Status().aiProblem.empty());
    // turned from one to the other over and over
    for (int k = 0; k < 12; ++k)
    {
        rig.settings.ai = !rig.settings.ai;
        rig.Apply();
        rig.Run(0.15);
    }
    const bool back = rig.Until(large);
    const PlayerStatus end = rig.Status();
    printf("  after switching it over and over: %s, state %d at %.1f s, %ux%u, prepare %.1f ms; %s %s %s\n", back ? "on" : "NOT ON", end.state, end.position,
           rig.shown->width, rig.shown->height, end.prepareMs, end.aiProblem.c_str(), end.error.c_str(), end.detail.c_str());
    CHECK(back && end.state == PlayerStatus::Playing);
    // too slow it gives up by itself, soon when it is far too slow; at a lower speed and asked for anew it is tried again
    for (const uint32_t ms : { 22u, 200u })
    {
        rig.settings.slowAi = ms;
        rig.settings.ai = false;
        rig.Apply();
        CHECK(rig.Until(plain));
        rig.settings.ai = true;
        rig.Apply();
        CHECK(rig.Until(large));
        from = Now();
        CHECK(rig.Until([&] { return !rig.Status().aiProblem.empty(); }) && rig.Until(plain));
        const double took = Now() - from;
        CHECK(ms < 100 || (took < 4 && rig.Status().detail.find("dropped") != std::string::npos));
        printf("  %u ms more per picture: off after %.1f s, %s\n", ms, took, rig.Status().detail.c_str());
        rig.Run(1);
        CHECK(plain() && rig.Status().generating && rig.player->Generators()[0].unavailable.empty());
    }
    rig.settings.slowAi = 0;
    rig.Apply();
    rig.Run(0.5);
    CHECK(plain() && !rig.Status().aiProblem.empty());
    rig.player->SetSpeed(0.5);
    CHECK(rig.Until(large) && rig.Status().aiProblem.empty());
    rig.player->SetSpeed(1);
    rig.Run(1);
    CHECK(large());
    // a screen that is not twice as large
    rig.settings.maxWidth = 960;
    rig.settings.maxHeight = 540;
    rig.Apply();
    CHECK(rig.Until([&] { return rig.shown->ai && rig.shown->width == 960 && rig.shown->height == 540; }));
    rig.Run(1);
    CHECK(rig.shown->ai && rig.Status().generating && rig.Status().aiProblem.empty());
    // it cannot start: the video goes on without it
    rig.settings.ai = false;
    rig.Apply();
    CHECK(rig.Until(plain));
    rig.settings.slowAi = UINT32_MAX;
    rig.settings.ai = true;
    rig.Apply();
    CHECK(rig.Until([&] { return !rig.Status().aiProblem.empty(); }));
    rig.Run(1);
    CHECK(plain() && rig.Status().state == PlayerStatus::Playing && rig.Status().generating);
    printf("  cannot start: %s (%s)\n", rig.Status().aiProblem.c_str(), rig.Status().detail.c_str());
    Debug(rig);
}

// 30 files opened and closed; players closed in every state.
void Churn(const std::wstring& folder, const std::string& clip, bool debug, int generator, uint32_t multiplier)
{
    Rig rig(folder, debug, generator, multiplier);
    Held_ early {};
    for (int i = 0; i < 30; ++i)
    {
        CHECK(rig.Open(clip));
        rig.Run(0.4);
        rig.player->Close();
        rig.Run(0.1);
        CHECK(rig.Status().state == PlayerStatus::Closed);
        rig.shown.reset();
        if (i == 9)
            early = Holding();
    }
    const Held_ late = Holding();
    printf("30 open / close: handles %lu -> %lu, private memory %.0f -> %.0f MB (after the 10th and the 30th)\n", early.handles, late.handles,
           early.megabytes, late.megabytes);
    // XeFG Tensor leaves 2 handles per generator built, Intel XeFG 0.5 to 2.2 and 4 MB (with FSR or without a generator the
    // count stands still)
    CHECK(late.handles <= early.handles + (multiplier < 2 ? 8u : generator == 0 ? 44u : generator == 1 ? 48u : 8u));
    // Intel's part keeps some memory for each start: these 20 read +43 to +165 MB from run to run, and 150 of them in a row
    // level off (1118 -> 1223 MB), so it does not grow without end
    CHECK(late.megabytes < early.megabytes + (generator == 1 ? 250 : 150));
    Debug(rig);
    rig.shown.reset();
    rig.player.reset();

    double worst = 0;
    const char* names[] = { "nothing open", "just opened", "opening", "playing", "paused", "ended", "seeking", "failed", "neural starting" };
    for (int state = 0; state < 9; ++state)
    {
        auto player = std::make_unique<Player>(rig.gpu, folder);
        player->SetMuted(true);
        PlayerSettings settings;
        settings.neural = state == 8;
        player->Apply(settings);
        if (state == 7)
            player->Open("Z:/no/such/file.mkv");
        else if (state > 0)
            player->Open(clip, state == 5 ? 100 : 0);
        ShownPicturePtr kept; // outlives the player
        if (state >= 2)
            Sleep_(state == 2 || state == 8 ? 0.03 : 1.5);
        if (state == 4)
            player->Pause();
        if (state == 6)
            player->Seek(2);
        kept = player->Pick(player->MediaClock().Now());
        const double start = Now();
        if (state % 2)
            player->Close();
        player.reset();
        const double took = Now() - start;
        worst = std::max(worst, took);
        printf("  destroyed while %-16s %4.0f ms\n", names[state], took * 1000);
    }
    CHECK(worst < 2.2);
    printf("debug layer errors: %llu\n", static_cast<unsigned long long>(rig.gpu.DebugErrors()));
    CHECK(rig.gpu.DebugErrors() == 0);
}

// Generators that misbehave, and a folder with nothing in it. clip: numbered, 6 s, 30 fps.
void Bad(const std::wstring& folder, const std::string& clip, const std::wstring& emptyFolder, bool debug)
{
    {
        Rig rig(emptyFolder, debug);
        for (const GeneratorInfo& g : rig.player->Generators())
            printf("  without files: %-6s %s\n", g.name.c_str(), g.unavailable.c_str());
        printf("  without files: Neural Rendering: %s\n", rig.player->NeuralUnavailable().c_str());
        CHECK(rig.player->Generators().size() == 3 && !rig.player->Generators()[0].unavailable.empty());
        CHECK(!rig.player->NeuralUnavailable().empty());
        rig.settings.neural = true;
        rig.Apply();
        CHECK(rig.Open(clip));
        rig.Run(1.5);
        CHECK(rig.Status().state == PlayerStatus::Playing && rig.Status().made == 0 && rig.Number() > 30);
        CHECK(!rig.Status().neuralProblem.empty());
        Debug(rig);
    }
    const auto play = [&](const char* how, double seconds)
    {
        Fake(how);
        auto rig = std::make_unique<Rig>(folder, debug);
        CHECK(rig->Open(clip));
        int sources = 0, made = 0, numberLast = -1;
        double longest = 0, since = Now(), last = -1;
        for (const double end = Now() + seconds; Now() < end;)
            if (rig->Tick())
            {
                longest = std::max(longest, Now() - since);
                since = Now();
                (rig->shown->isSource ? sources : made)++;
                CHECK(rig->shown->seconds >= last);
                last = rig->shown->seconds;
            }
        numberLast = rig->Number();
        const PlayerStatus s = rig->Status();
        printf("  maker %-5s %d source and %d made shown in %.0f s, longest wait %.0f ms, at picture %d; %s\n", how, sources, made, seconds,
               longest * 1000, numberLast, s.generationProblem.c_str());
        CHECK(s.state == PlayerStatus::Playing);
        CHECK(numberLast > seconds * 30 - 20);
        CHECK(longest < 0.25);
        return std::pair { std::move(rig), made };
    };
    {
        auto [rig, made] = play("throw", 3);
        CHECK(made == 0 && rig->Status().detail == "the fake generator broke" && !rig->Status().generationProblem.empty());
        CHECK(!rig->player->Generators()[0].unavailable.empty() && rig->player->Generators()[1].unavailable.empty());
        // tried again after a change of settings
        Fake("good");
        rig->settings.multiplier = 4;
        rig->Apply();
        rig->Run(1);
        CHECK(rig->Status().made > 20 && rig->Status().generationProblem.empty() && rig->player->Generators()[0].unavailable.empty());
        Debug(*rig);
    }
    {
        // breaks once: started again by itself
        int left = 1;
        SetTestMaker([&](const std::string&, Gpu& gpu, const MakerSetup&) -> std::unique_ptr<FrameMaker>
                     { return std::make_unique<FakeMaker>(gpu, left-- > 0 ? "throw" : "good"); });
        Rig rig(folder, debug);
        CHECK(rig.Open(clip));
        rig.Run(2);
        printf("  breaks once: %llu made\n", static_cast<unsigned long long>(rig.Status().made));
        CHECK(rig.Status().made > 100 && rig.player->Generators()[0].unavailable.empty());
        Debug(rig);
    }
    {
        // not even 2x: given up while there is another one, then kept and tried now and then
        SetTestMaker([](const std::string&, Gpu& gpu, const MakerSetup&) -> std::unique_ptr<FrameMaker>
                     { return std::make_unique<FakeMaker>(gpu, "crawl"); });
        Rig rig(folder, debug);
        CHECK(rig.Open(clip));
        CHECK(rig.Until([&] { return !rig.player->Generators()[0].unavailable.empty(); }, 5));
        printf("  too slow: \"%s\"", rig.player->Generators()[0].unavailable.c_str());
        for (int next : { 1, 2 })
        {
            rig.settings.generator = next;
            rig.settings.multiplier = 2;
            rig.Apply();
            rig.Run(2);
        }
        printf(", the last one: slowed to %u, \"%s\"\n", rig.Status().slowedTo, rig.player->Generators()[2].unavailable.c_str());
        CHECK(!rig.player->Generators()[1].unavailable.empty() && rig.player->Generators()[2].unavailable.empty() && rig.Status().slowedTo == 1);
        CHECK(rig.Status().state != PlayerStatus::Failed);
        Debug(rig);
    }
    {
        auto [rig, made] = play("zero", 3);
        CHECK(made == 0 && !rig->Status().generationProblem.empty());
        Debug(*rig);
    }
    {
        auto [rig, made] = play("slow", 5.8);
        CHECK(rig->Status().slowedTo > 1 && rig->Status().slowedTo < 6);
        CHECK(made > 100 && rig->Status().generating); // lowered, not given up
        Debug(*rig);
    }
    {
        auto [rig, made] = play("hang", 4);
        CHECK(made == 0 && rig->Status().generationProblem.find("stopped answering") != std::string::npos);
        rig->player->Seek(1);
        rig->Run(0.5);
        CHECK(rig->Number() > 30 && rig->Number() < 50);
        const uint64_t errors = rig->gpu.DebugErrors();
        const double start = Now();
        rig->shown.reset();
        rig->player.reset();
        printf("  destroyed with a hung maker in %.0f ms\n", (Now() - start) * 1000);
        CHECK(Now() - start < 2.3 && errors == 0);
        rig.release(); // its thread still holds the device
    }
}

// A stand-in that owns a window of the generator's thread, as Intel's and DLSS-G's makers do. Hidden.
struct WindowMaker : FakeMaker
{
    HWND window;
    WindowMaker(Gpu& g, std::atomic<HWND>& out) : FakeMaker(g, "good")
    {
        window = CreateWindowW(L"STATIC", L"", WS_OVERLAPPED, 0, 0, 8, 8, nullptr, nullptr, nullptr, nullptr);
        out = window;
    }
    ~WindowMaker() override { DestroyWindow(window); }
};

// What happens between states and between files. clips: the script's folder.
void Edge(const std::wstring& folder, const std::string& clips, bool debug)
{
    const auto path = [&](const char* name) { return clips + "/" + name; };
    {
        Rig rig(folder, debug);
        rig.settings.multiplier = 1;
        rig.Apply();
        CHECK(rig.Open(path("six.mkv")));

        // Neural Rendering switched off while it starts, then paused: nothing to show again
        printf("  Neural Rendering: %s\n", rig.player->NeuralUnavailable().empty() ? "can start" : "not here, the next check says little");
        rig.settings.neural = true;
        rig.Apply();
        rig.Run(0.1);
        rig.settings.neural = false;
        rig.Apply();
        rig.player->Pause();
        rig.Run(0.5);
        const uint64_t epoch = rig.shown->epoch;
        rig.Run(8);
        printf("  paused after on / off: %llu new epochs\n", static_cast<unsigned long long>(rig.shown->epoch - epoch));
        CHECK(rig.shown->epoch == epoch);

        // a file that fails just as the next is asked for
        int failed = 0;
        for (const int ms : { 0, 2, 5, 10, 20, 40, 80 })
            for (const char* bad : { "nocodec.mkv", "text.mkv" })
            {
                rig.player->Open(path(bad));
                Sleep_(ms / 1000.0);
                const bool opened = rig.Open(path("six.mkv"));
                rig.Run(0.3);
                failed += !opened || rig.Status().state != PlayerStatus::Playing || rig.shown->seconds > 1;
            }
        rig.player->Open(path("nocodec.mkv"));
        CHECK(rig.State(PlayerStatus::Failed, 5));
        printf("  an undecodable file (%s), a good one right after: %d of 14 went wrong\n", rig.Status().error.c_str(), failed);
        CHECK(failed == 0);

        // a tiny picture hung the graphics driver with Neural Rendering: it is only shown
        rig.settings.neural = true;
        rig.settings.multiplier = 6;
        rig.Apply();
        CHECK(rig.Open(path("tiny.mkv")));
        rig.Run(3);
        printf("  48x48: %llu made, \"%s\"\n", static_cast<unsigned long long>(rig.Status().made), rig.Status().neuralProblem.c_str());
        CHECK(rig.Status().state == PlayerStatus::Playing && rig.Status().made == 0 && !rig.Status().neuralProblem.empty());
        rig.settings.neural = false;
        rig.settings.multiplier = 1;
        rig.Apply();

        // what one file could not have does not count for the next
        rig.settings.neural = true;
        rig.Apply();
        const bool broad = rig.Open(path("broad2.mkv"));
        printf("  8200x256: state %d, error \"%s\", generation \"%s\", neural \"%s\"\n", static_cast<int>(rig.Status().state), rig.Status().error.c_str(),
               rig.Status().generationProblem.c_str(), rig.Status().neuralProblem.c_str());
        fflush(stdout);
        CHECK(broad);
        rig.Until([&] { return !rig.Status().neuralProblem.empty(); }, 20);
        const std::string reason = rig.player->NeuralUnavailable();
        rig.settings.neural = false;
        rig.Apply();
        CHECK(rig.Open(path("six.mkv")));
        printf("  Neural Rendering on 8200x256: \"%s\"; at the next file: \"%s\"\n", reason.c_str(), rig.player->NeuralUnavailable().c_str());
        CHECK(!reason.empty() && rig.player->NeuralUnavailable().empty());

        SetTestMaker([](const std::string&, Gpu&, const MakerSetup&) -> std::unique_ptr<FrameMaker>
                     { throw std::runtime_error("not with this picture"); });
        rig.settings.multiplier = 6;
        rig.Apply();
        CHECK(rig.Open(path("six.mkv")));
        CHECK(rig.Until([&] { return !rig.player->Generators()[0].unavailable.empty(); }, 5));
        rig.player->Close();
        CHECK(rig.player->Generators()[0].unavailable.empty());

        // a start that takes seconds is not "not answering"
        SetTestMaker(
            [](const std::string&, Gpu& gpu, const MakerSetup&) -> std::unique_ptr<FrameMaker>
            {
                Sleep(4000);
                return std::make_unique<FakeMaker>(gpu, "good");
            });
        CHECK(rig.Open(path("six.mkv")));
        rig.Run(3);
        printf("  3 s into a start: \"%s\"\n", rig.Status().generationProblem.c_str());
        CHECK(rig.Status().generationProblem.empty());
        CHECK(rig.Until([&] { return rig.Status().made > 20; }, 5));

        // a window of the generator's thread answers while nothing is made
        std::atomic<HWND> window = nullptr;
        SetTestMaker([&](const std::string&, Gpu& gpu, const MakerSetup&) -> std::unique_ptr<FrameMaker>
                     { return std::make_unique<WindowMaker>(gpu, window); });
        CHECK(rig.Open(path("six.mkv")));
        CHECK(rig.Until([&] { return window.load() != nullptr && rig.Status().made > 10; }, 5));
        rig.player->Pause();
        rig.Run(0.5);
        DWORD_PTR answer = 0;
        const bool answered = SendMessageTimeoutW(window, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 1000, &answer) != 0;
        printf("  the generator thread's window while paused: %s\n", answered ? "answers" : "DOES NOT ANSWER");
        CHECK(answered);
        SetTestMaker({});

        // sound that cannot be decoded; a sound-only file whose track is switched off
        CHECK(rig.Open(path("nosound.mkv")));
        CHECK(rig.State(PlayerStatus::Ended, 10));
        printf("  undecodable sound: \"%s\"\n", rig.Status().soundProblem.c_str());
        CHECK(!rig.Status().soundProblem.empty());
        rig.player->Open(path("sound.m4a"));
        CHECK(rig.State(PlayerStatus::Playing, 5));
        CHECK(rig.Status().soundProblem.empty());
        rig.player->SelectAudio(-1);
        CHECK(rig.State(PlayerStatus::Ended, 6));
        printf("  sound only, switched off: ended at %.2f of %.2f\n", rig.Status().position, rig.Status().duration);
        Debug(rig);
    }
    // Intel's generator is built for its number of pictures: a lowered one stays
    std::vector<uint32_t> built;
    SetTestMaker(
        [&](const std::string&, Gpu& gpu, const MakerSetup& setup) -> std::unique_ptr<FrameMaker>
        {
            built.push_back(setup.count);
            return std::make_unique<FakeMaker>(gpu, "slow");
        });
    Rig rig(folder, debug, 1);
    CHECK(rig.player->Generators()[1].unavailable.empty());
    CHECK(rig.Open(path("n30.mkv")));
    rig.Run(8);
    printf("  slow generator 1: built for");
    for (const uint32_t count : built)
        printf(" %u", count);
    printf("; %llu made; %s\n", static_cast<unsigned long long>(rig.Status().made), rig.Status().generationProblem.c_str());
    CHECK(built.size() >= 2 && built.size() <= 4 && built.back() < 5);
    CHECK(rig.Status().slowedTo > 1 && rig.Status().slowedTo < 6);
    Debug(rig);
}

// ---- links: two streams from a server on this computer (tests/stream_server.py), and two local files ----

// tag: what has happened "once" at the server is kept by the whole address
MediaSource Link(const std::string& server, const std::string& video, const std::string& sound, const std::string& videoHow = "",
                 const std::string& soundHow = "")
{
    static int tag = 0;
    const std::string at = server + "/" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(++tag) + "/";
    MediaSource s;
    s.video = at + video + "?" + videoHow;
    s.sound = at + sound + "?" + soundHow;
    s.userAgent = "f5test/1.0";
    s.network = true;
    return s;
}

int SoundTrack(const PlayerStatus& s)
{
    for (const Track& t : s.tracks)
        if (t.kind == Kind::Audio)
            return t.index;
    return -1;
}

// What a stretch of playing showed. The clock is where the sound is: a picture near it is in step with the sound, and no
// underrun means no sound was left out.
struct Watch
{
    int pictures = 0, backwards = 0, skipped = 0, waits = 0;
    double farthest = 0; // picture - clock while playing
    double held = 0;     // s in Buffering
    double moved = 0;    // by the clock while Buffering
    double at = 0;       // media time at the first Buffering
    uint64_t underruns = 0;
};

Watch Follow(Rig& rig, double seconds, const std::function<bool()>& done = [] { return false; })
{
    Watch w;
    Clock& clock = rig.player->MediaClock();
    const uint64_t underruns = rig.Status().underruns;
    double last = rig.shown ? rig.shown->seconds : -1, since = Now(), before = clock.Now();
    bool waiting = false;
    for (const double end = Now() + seconds; Now() < end && !done();)
    {
        const bool changed = rig.Tick();
        const PlayerStatus s = rig.Status();
        const double now = clock.Now(), wall = Now();
        if (s.state == PlayerStatus::Buffering)
        {
            if (!waiting)
            {
                ++w.waits;
                if (w.waits == 1)
                    w.at = now;
            }
            else
            {
                w.held += wall - since;
                w.moved += now - before;
            }
        }
        waiting = s.state == PlayerStatus::Buffering;
        since = wall;
        before = now;
        if (changed)
        {
            ++w.pictures;
            w.backwards += rig.shown->seconds < last - 1e-6;
            w.skipped += rig.shown->isSource && last >= 0 && rig.shown->seconds - last > 1.5 / 30;
            last = rig.shown->seconds;
        }
        if (s.state == PlayerStatus::Playing && now > 0.3 && !(s.duration > 0 && now > s.duration - 0.1))
            w.farthest = std::max(w.farthest, std::fabs(rig.shown->seconds - now));
    }
    w.underruns = rig.Status().underruns - underruns;
    return w;
}

void Print(const char* what, const Watch& w)
{
    printf("  %-28s %4d pictures, %d skipped, %d back; picture - clock at most %.0f ms; %llu underruns; buffering %d times, %.1f s, clock +%.0f ms\n",
           what, w.pictures, w.skipped, w.backwards, w.farthest * 1000, static_cast<unsigned long long>(w.underruns), w.waits, w.held,
           w.moved * 1000);
}

void InStep(const Watch& w)
{
    CHECK(w.pictures > 0 && w.backwards == 0 && w.skipped == 0);
    CHECK(w.farthest < 0.05);
    CHECK(w.underruns == 0);
    CHECK(w.moved < 0.05);
}

// Plays to the end; the status at the end.
PlayerStatus ToEnd(Rig& rig, const char* what, double limit, Watch* out = nullptr)
{
    const Watch w = Follow(rig, limit, [&] { const auto s = rig.Status().state; return s == PlayerStatus::Ended || s == PlayerStatus::Failed; });
    const PlayerStatus s = rig.Status();
    Print(what, w);
    printf("    %s at %.2f of %.2f, picture at %.2f %s\n", s.state == PlayerStatus::Ended ? "ended" : s.state == PlayerStatus::Failed ? "failed" : "NOT OVER",
           s.position, s.duration, rig.shown ? rig.shown->seconds : -1, s.error.c_str());
    if (out)
        *out = w;
    return s;
}

// The demuxer alone against the server: what FFmpeg does with a link's trouble, without the GPU.
void Demux(const std::string& server, const std::string& secure)
{
    struct Result
    {
        int packets = 0;
        bool ended = false, refused = false;
        std::string error;
        double took = 0;
    };
    const MediaSource agent = Link("", "", "");
    const auto url = [&](const char* file, const std::string& how, const std::string& base) { return Link(base, file, file, how).video; };
    const auto read = [&](const std::string& address, const std::function<void(Demuxer&, Result&)>& also = {})
    {
        Result r;
        const double start = Now();
        try
        {
            Demuxer demux(address, nullptr, &agent);
            PacketPtr packet = MakePacket();
            while (demux.Read(packet.get()))
                ++r.packets;
            r.ended = true;
            if (also)
                also(demux, r);
        }
        catch (const SourceRefused& e)
        {
            r.refused = true;
            r.error = e.what();
        }
        catch (const std::exception& e)
        {
            r.error = e.what();
        }
        r.took = Now() - start;
        CHECK(r.error.find("://") == std::string::npos && r.error.find("127.0.0.1") == std::string::npos);
        return r;
    };
    const auto say = [](const char* what, const Result& r)
    { printf("  %-34s %4d packets, %s, %.1f s %s\n", what, r.packets, r.ended ? "ended" : r.refused ? "refused" : "failed", r.took, r.error.c_str()); };
    // seeks over the whole file: the first packet after each is the key frame before the place
    const auto seeks = [](Demuxer& demux, Result& r)
    {
        PacketPtr packet = MakePacket();
        for (const double to : { 50.0, 5.0, 31.0, 0.0, 58.0 })
        {
            demux.Seek(to);
            const bool got = demux.Read(packet.get());
            const double at = got ? packet->pts * av_q2d(packet->time_base) : -1;
            if (!got || at > to + 0.01 || at < to - 2.1)
            {
                r.ended = false;
                r.error = "seek " + std::to_string(to) + " gave " + std::to_string(at);
                return;
            }
        }
    };
    const std::string moved = server.substr(0, 7) + "localhost" + server.substr(server.rfind(':'));
    for (const auto& [what, how] : { std::pair<const char*, const char*> { "as it is", "" },
                                     { "sent on at the open", "move=0" },
                                     { "sent on from half way", "move=0.5" },
                                     { "sent on, then cut off", "move=0.3&cut=0.7" },
                                     { "cut off", "cut=0.5" },
                                     { "stalled 12 s", "stall=0.5:12" } })
    {
        const Result r = read(url("link_v60.mp4", how, server), seeks);
        say(what, r);
        CHECK(r.ended && r.packets == 1800);
    }
    for (const char* how : { "move=0", "move=0.5" })
    {
        const Result r = read(url("link_v60.mp4", std::string(how) + "&to=" + moved, server));
        say("sent on to another host", r);
        CHECK(!r.ended && r.packets < 1400 && r.error.find("not the video service") != std::string::npos);
    }
    // a link to another site: where its server sends it, but only to a public https server; 127.0.0.1 is let through for tests
    {
        MediaSource any = agent;
        any.anySite = true;
        any.referer = "https://video.example.org/";
        any.cookies = "a=1; Domain=127.0.0.1; Path=/\nb=2; Domain=example.org; Path=/";
        const auto open = [&](const std::string& address, bool playlist)
        {
            Result out;
            any.playlist = playlist;
            try
            {
                Demuxer demux(address, nullptr, &any);
                PacketPtr packet = MakePacket();
                while (demux.Read(packet.get()))
                    ++out.packets;
                out.ended = true;
            }
            catch (const std::exception& e)
            {
                out.error = e.what();
            }
            CHECK(out.error.find("://") == std::string::npos);
            return out;
        };
        Result a = open(url("link_v60.mp4", "move=0.5&needs=1", server), false); // "needs": 403 without the referer and the right cookie
        say("another site, its headers", a);
        CHECK(a.ended && a.packets == 1800);
        a = open(url("link_v60.mp4", "move=0&to=" + moved, server), false);
        say("another site, sent home", a);
        CHECK(!a.ended && a.packets == 0 && a.error.find("sent on") != std::string::npos);
        a = open(url("odd.m3u8", "aes=1", server), true);
        say("another site, encrypted, cookie", a);
        CHECK(a.ended && a.packets > 500);
        for (const char* how : { "away=1", "key=1" })
        {
            a = open(url("a0-a1-a2.m3u8", how, server), true);
            say(how, a);
            CHECK(!a.ended && a.packets < 200);
        }
        for (const char* bad : { "https://localhost/a.mp4", "https://192.168.1.1/a.mp4", "https://router.lan/a.mp4", "https://u:p@example.com/a.mp4", "http://example.com/a.mp4", "file:///C:/Windows/win.ini" })
        {
            const double start = Now();
            CHECK(!open(bad, false).ended && !open(bad, true).ended && Now() - start < 0.5); // refused before anything is sent
        }
        any.referer = "x\r\nHost: y";
        CHECK(open(url("link_v20.mp4", "", server), false).error.find("damaged") != std::string::npos);
    }
    for (const char* file : { "link_v60.mp4", "link_v20.webm" })
    {
        Result r = read(url(file, "forbid=0.5", server));
        say("403 from half way", r);
        CHECK(!r.ended && r.packets > 200);
        r = read(url(file, "forbid=0", server));
        say("403 at the open", r);
        CHECK(r.refused);
    }
    Result r = read(url("link_v60.mp4", "status=410", server));
    say("410", r);
    CHECK(r.refused);
    r = read(url("link_v60.mp4", "dead=0.2", server));
    say("nothing more from a fifth on", r);
    CHECK(!r.ended && !r.refused && r.packets > 200 && r.took < 35);
    // a cancel gets out of a wait for the server at once
    for (const char* how : { "dead=0", "dead=0.2" })
    {
        std::atomic<bool> cancel = false;
        std::thread later([&] { Sleep_(1); cancel = true; });
        const double start = Now();
        try
        {
            Demuxer demux(url("link_v60.mp4", how, server), &cancel, &agent);
            PacketPtr packet = MakePacket();
            while (demux.Read(packet.get()))
            {
            }
            CHECK(false);
        }
        catch (const std::exception&)
        {
        }
        later.join();
        printf("  cancelled after 1 s (%s): out after %.2f s\n", how, Now() - start);
        CHECK(Now() - start < 1.5);
    }
    // past a stream's end, as where one of a link's two is the shorter one: the end, not a failure
    for (const char* file : { "link_v20.mp4", "link_v20.webm", "link_s12.m4a", "link_s20.webm" })
    {
        r = read(url(file, "", server), [](Demuxer& demux, Result& out)
                 {
                     PacketPtr packet = MakePacket();
                     demux.Seek(30);
                     int n = 0;
                     while (demux.Read(packet.get()) && ++n < 2000)
                     {
                     }
                     out.packets = n;
                 });
        say((std::string("past the end of ") + file).c_str(), r);
        CHECK(r.ended && r.error.empty() && r.packets < 200);
    }
    if (secure != "-")
    {
        r = read(url("link_v20.mp4", "", secure));
        say("a certificate of its own", r);
        CHECK(!r.ended && r.packets == 0);
    }
    else
        printf("  no openssl: the certificate check was not tried\n");
    SetTestHttp(false);
    r = read(url("link_v20.mp4", "", server));
    say("http", r);
    CHECK(!r.ended && r.packets == 0);
    r = read("file:///C:/Windows/win.ini");
    CHECK(!r.ended && r.packets == 0);
    SetTestHttp(true);
    try
    {
        Demuxer demux(url("link_v20.mp4", "", server)); // an address where a file is expected
        CHECK(false);
    }
    catch (const std::exception& e)
    {
        printf("  an address as a file: %s\n", e.what());
    }
}

// Two local files: the plumbing without a server.
void Split(const std::wstring& folder, const std::string& clips, bool debug)
{
    Rig rig(folder, debug, 0, 1);
    MediaSource files { clips + "/link_v20.mp4", clips + "/link_s26.m4a" };
    CHECK(rig.Open(files));
    CHECK(rig.State(PlayerStatus::Playing));
    CHECK(SoundTrack(rig.Status()) > 1000 && rig.Status().audioTrack == SoundTrack(rig.Status()));
    CHECK(std::fabs(rig.Status().duration - 26) < 0.3);
    InStep(Follow(rig, 2));
    rig.player->Seek(18);
    CHECK(rig.Until([&] { return std::fabs(rig.shown->seconds - 18) < 0.2; }, 5));
    CHECK(rig.Number() == static_cast<int>(std::llround(rig.shown->seconds * 30)));
    PlayerStatus s = ToEnd(rig, "sound longer", 12);
    CHECK(s.state == PlayerStatus::Ended && std::fabs(s.position - 26) < 0.3 && std::fabs(rig.shown->seconds - 19.97) < 0.05);
    files.sound = clips + "/link_s12.m4a";
    CHECK(rig.Open(files, 10));
    CHECK(std::fabs(rig.Status().duration - 20) < 0.3);
    s = ToEnd(rig, "sound shorter", 15);
    CHECK(s.state == PlayerStatus::Ended && std::fabs(s.position - 20) < 0.3 && std::fabs(rig.shown->seconds - 19.97) < 0.05);
    files.sound = clips + "/nothing.m4a";
    rig.player->Open(files);
    CHECK(rig.State(PlayerStatus::Failed, 5) && !rig.Status().sourceLost);
    files.sound = clips + "/link_v20.mp4"; // no sound in it
    rig.player->Open(files);
    CHECK(rig.State(PlayerStatus::Failed, 5));
    printf("  %s\n", rig.Status().error.c_str());
    Debug(rig);
}

void LinkPlay(const std::wstring& folder, const std::string& server, bool debug)
{
    Rig rig(folder, debug);
    CHECK(rig.Open(Link(server, "link_v20.webm", "link_s20.webm")));
    CHECK(rig.State(PlayerStatus::Playing));
    CHECK(rig.Until([&] { return rig.Status().made > 60; }, 40));
    Watch w = Follow(rig, 3);
    Print("webm / opus, 6x", w);
    CHECK(w.backwards == 0 && w.farthest < 0.05 && w.underruns == 0);
    rig.player->Seek(17);
    CHECK(rig.State(PlayerStatus::Ended, 8));

    rig.settings.multiplier = 1;
    rig.Apply();
    CHECK(rig.Open(Link(server, "link_v20.mp4", "link_s20.m4a")));
    rig.Run(1.5);
    printf("  fast server: read to %.1f s at %.1f s\n", rig.Status().bufferedTo, rig.Status().position);
    CHECK(rig.Status().bufferedTo - rig.Status().position > 4 && rig.Status().bufferedTo < 12); // about kReadAhead

    // the video barely faster than it plays, the sound all there at once: the sound's reader is far ahead
    CHECK(rig.Open(Link(server, "link_v40.mp4", "link_s40.m4a", "rate=650000")));
    CHECK(rig.State(PlayerStatus::Playing));
    CHECK(std::fabs(rig.Status().duration - 40) < 0.3);
    const double start = Now(), from = rig.player->MediaClock().Now();
    const PlayerStatus s = ToEnd(rig, "sound far ahead", 50, &w);
    printf("    %.1f s for %.1f s of media\n", Now() - start, s.position - from);
    InStep(w);
    CHECK(w.waits == 0 && std::fabs(Now() - start - (40 - from)) < 1);
    CHECK(s.state == PlayerStatus::Ended && std::fabs(s.position - 40) < 0.3);
    CHECK(rig.Number() == 1199);
    Debug(rig);
}

// Its number by its time: the file starts with the sound, some 20 ms before the first picture
int Picture(Rig& rig) { return static_cast<int>(std::floor(rig.shown->seconds * 30 + 0.1)); }

MediaSource Playlist(const std::string& server, const std::string& pieces, const std::string& how, bool live)
{
    MediaSource s = Link(server, pieces + ".m3u8", "", how);
    s.sound.clear();
    s.playlist = true;
    s.live = live;
    s.fps = live ? 30 : 0;
    s.duration = live ? 0 : 20;
    return s;
}

// By hand: recorded pieces of a real stream, what is shown second by second
void Pieces(const std::wstring& folder, const std::string& server, const std::string& pieces, const std::string& how, double seconds)
{
    Rig rig(folder, false, 0, 1);
    CHECK(rig.Open(Playlist(server, pieces, how, true)));
    for (int k = 0; k < seconds; ++k)
    {
        const Watch w = Follow(rig, 1);
        const PlayerStatus s = rig.Status();
        printf("%2d: state %d clock %.2f picture %.3f of %ux%u, read to %.2f, %d pictures, %d underruns %s\n", k, static_cast<int>(s.state), s.position,
               rig.shown ? rig.shown->seconds : -1, rig.shown ? rig.shown->width : 0, rig.shown ? rig.shown->height : 0, s.bufferedTo, w.pictures,
               static_cast<int>(w.underruns), s.error.c_str());
        fflush(stdout);
    }
}

void LinkLive(const std::wstring& folder, const std::string& server, bool debug)
{
    Rig rig(folder, debug, 0, 1);
    // joined three pieces before the newest: those of the programme, an advertisement of another size with its own clock, and the programme again
    CHECK(rig.Open(Playlist(server, "a0-a1-a2-a3-a4-b0-b1-b2-a5-a6-a7", "live=5", true)));
    CHECK(rig.State(PlayerStatus::Playing));
    CHECK(rig.Status().duration == 0);
    rig.player->Seek(3);
    rig.player->SetSpeed(2);
    int wrong = 0;
    const auto watch = [&]
    {
        if (rig.shown)
        {
            const int k = Picture(rig);
            const int want = k < 180 ? k + 120 : k < 360 ? k - 180 : k - 60;
            const int got = rig.Number();
            wrong += got != want;
            if (got != want && wrong < 5)
                printf("  picture %d, not %d, at %.3f\n", got, want, rig.shown->seconds);
        }
        return rig.Status().state == PlayerStatus::Ended || rig.Status().state == PlayerStatus::Failed;
    };
    const Watch w = Follow(rig, 30, watch);
    Print("live, a break and back", w);
    PlayerStatus s = rig.Status();
    printf("    state %d at %.2f, picture at %.2f, %d wrong pictures %s\n", static_cast<int>(s.state), s.position, rig.shown->seconds, wrong, s.error.c_str());
    InStep(w);
    CHECK(wrong <= 4 && s.state == PlayerStatus::Ended && std::fabs(s.position - 18) < 0.3);
    CHECK(std::fabs(rig.player->MediaClock().Rate() - 1) < 1e-9);

    // the stream stops without an end mark: a lost source, for the window to look the channel up again
    CHECK(rig.Open(Playlist(server, "a0-a1-a2-a3-a4-a5-a6-a7", "live=3&gone=4", true)));
    s = ToEnd(rig, "live, gone", 40);
    CHECK(s.state == PlayerStatus::Failed && s.sourceLost && s.position > 6 && s.error.find("://") == std::string::npos);

    // a recording: length, seeking
    CHECK(rig.Open(Playlist(server, "a0-a1-a2-a3-a4-a5-a6-a7-a8-a9", "", false)));
    CHECK(std::fabs(rig.Status().duration - 20) < 0.3);
    rig.player->Pause();
    for (const double to : { 13.2, 4.7, 9.99, 0.0, 17.5 })
    {
        rig.player->Seek(to);
        const bool there = rig.Until([&] { return std::fabs(rig.shown->seconds - to) < 0.05; }, 6);
        if (!there)
            printf("  seek %.2f: %.3f\n", to, rig.shown->seconds);
        CHECK(there && rig.Number() == Picture(rig));
    }
    rig.player->Play();
    s = ToEnd(rig, "recording", 8);
    CHECK(s.state == PlayerStatus::Ended && std::fabs(s.position - 20) < 0.3);

    // what a playlist may not lead to
    for (const char* how : { "away=1", "key=1" })
    {
        rig.player->Open(Playlist(server, "a0-a1-a2", how, false));
        const bool ended = rig.Until([&] { const auto st = rig.Status().state; return st == PlayerStatus::Failed || st == PlayerStatus::Ended; }, 12);
        printf("  %s: state %d %s\n", how, static_cast<int>(rig.Status().state), rig.Status().error.c_str());
        CHECK(ended && rig.Status().state == PlayerStatus::Failed && rig.Status().position < 3 && rig.Status().error.find("://") == std::string::npos);
    }
    Debug(rig);
}

void LinkStall(const std::wstring& folder, const std::string& server, bool debug)
{
    Rig rig(folder, debug, 0, 1);
    // followed for as long as the stall matters, then jumped to the end
    const auto stalls = [&](const char* what, const std::string& videoHow, const std::string& soundHow, double seconds, double least, double most)
    {
        CHECK(rig.Open(Link(server, "link_v20.mp4", "link_s20.m4a", videoHow, soundHow)));
        CHECK(rig.State(PlayerStatus::Playing));
        const Watch w = Follow(rig, seconds);
        Print(what, w);
        InStep(w);
        CHECK(w.waits == 1 && w.held > least && w.held < most);
        rig.player->Seek(18.5);
        CHECK(rig.State(PlayerStatus::Ended, 10) && rig.Number() == 599);
    };
    stalls("video stalls 6 s at 3 s", "stall=0.15:6", "", 9, 2, 5);
    stalls("sound stalls 7 s at 4 s", "", "stall=0.2:7", 10, 2, 5);
    stalls("video stalls 12 s: again", "stall=0.15:12", "", 14, 4, 11);

    // a seek while it holds: on from the new place
    CHECK(rig.Open(Link(server, "link_v20.mp4", "link_s20.m4a", "stall=0.15:6")));
    CHECK(rig.State(PlayerStatus::Playing) && rig.State(PlayerStatus::Buffering, 8));
    rig.player->Seek(12);
    CHECK(rig.Until([&] { return std::fabs(rig.shown->seconds - 12) < 0.2 && rig.Status().state == PlayerStatus::Playing; }, 20));
    const Watch after = Follow(rig, 2);
    Print("seek while holding", after);
    InStep(after);

    // nothing more ever: the time limit ends it
    CHECK(rig.Open(Link(server, "link_v20.mp4", "link_s20.m4a", "dead=0.15")));
    const double start = Now();
    const PlayerStatus s = ToEnd(rig, "video dead at 3 s", 45);
    printf("    given up after %.0f s\n", Now() - start);
    CHECK(s.state == PlayerStatus::Failed && s.sourceLost && s.position > 2 && s.position < 3.2 && Now() - start < 40);
    Debug(rig);
}

void LinkLost(const std::wstring& folder, const std::string& server, const std::string& secure, bool debug)
{
    Rig rig(folder, debug, 0, 1);
    const auto broke = [&](const char* what, const std::string& videoHow, const std::string& soundHow)
    {
        CHECK(rig.Open(Link(server, "link_v20.mp4", "link_s20.m4a", videoHow, soundHow)));
        bool ended = false;
        Follow(rig, 20, [&] { ended |= rig.Status().state == PlayerStatus::Ended; return rig.Status().state == PlayerStatus::Failed; });
        const PlayerStatus s = rig.Status();
        printf("  %-20s state %d, sourceLost %d, position %.2f (8 s is where it was refused): %s\n", what, static_cast<int>(s.state), s.sourceLost,
               s.position, s.error.c_str());
        CHECK(!ended && s.state == PlayerStatus::Failed && s.sourceLost);
        CHECK(s.position > 7 && s.position < 8.3);
        CHECK(s.error.find("://") == std::string::npos && s.error.find("127.0.0.1") == std::string::npos);
    };
    broke("403 for the video", "forbid=0.4", "");
    broke("403 for the sound", "", "forbid=0.4");
    // the video is all read long before the sound breaks off, and the other way round
    broke("both refused", "forbid=0.4", "forbid=0.4");
    for (const auto& [videoHow, soundHow] : { std::pair<const char*, const char*> { "forbid=0", "" }, { "", "forbid=0" }, { "status=410", "" },
                                              { "", "status=404" }, { "status=401", "" } })
    {
        rig.player->Open(Link(server, "link_v20.mp4", "link_s20.m4a", videoHow, soundHow), 5);
        CHECK(rig.State(PlayerStatus::Failed, 8));
        const PlayerStatus s = rig.Status();
        printf("  refused at open %-12s sourceLost %d, position %.2f: %s\n", *videoHow ? videoHow : soundHow, s.sourceLost, s.position, s.error.c_str());
        CHECK(s.sourceLost && s.position == 5);
        CHECK(s.error.find("://") == std::string::npos);
    }

    // what is not a link the player looked up is refused, and nothing is sent
    const auto refused = [&](const char* what, const MediaSource& source)
    {
        rig.player->Open(source);
        CHECK(rig.State(PlayerStatus::Failed, 10));
        printf("  %-22s %s\n", what, rig.Status().error.c_str());
        CHECK(rig.Status().error.find("://") == std::string::npos);
    };
    const MediaSource good = Link(server, "link_v20.mp4", "link_s20.m4a");
    MediaSource bad = good;
    bad.network = false;
    refused("an address as a file", bad);
    bad.sound.clear();
    refused("a typed address", bad);
    bad = good;
    bad.userAgent = "f5test/1.0\r\nCookie: x";
    refused("headers in the agent", bad);
    SetTestHttp(false);
    refused("http", good);
    if (secure != "-")
        refused("a certificate of its own", Link(secure, "link_v20.mp4", "link_s20.m4a"));
    else
        printf("  no openssl: the certificate check was not tried\n");
    SetTestHttp(true);
    CHECK(rig.Open(good));
    Debug(rig);
}

void LinkSeek(const std::wstring& folder, const std::string& server, bool debug)
{
    Rig rig(folder, debug);
    CHECK(rig.Open(Link(server, "link_v60.mp4", "link_s60.m4a")));
    CHECK(rig.State(PlayerStatus::Playing));
    srand(7);
    int wrong = 0, lost = 0;
    double worst = 0, apart = 0;
    uint64_t underruns = 0;
    for (int i = 0; i < 200; ++i)
    {
        const double t = (rand() % 10000) / 10000.0 * 58;
        const bool paused = i % 2 != 0;
        paused ? rig.player->Pause() : rig.player->Play();
        const uint64_t epoch = rig.shown->epoch;
        const double start = Now();
        rig.player->Seek(t);
        if (!rig.Until([&] { return rig.shown->epoch != epoch && (paused || rig.Status().state == PlayerStatus::Playing); }, 8))
        {
            ++lost;
            continue;
        }
        worst = std::max(worst, Now() - start);
        if (paused)
            wrong += std::fabs(rig.shown->seconds - t) > 1.0 / 30 + 0.001;
        else if (i % 4 == 0) // and playing on a moment
        {
            const Watch w = Follow(rig, 0.25);
            apart = std::max(apart, w.farthest);
            underruns += w.underruns;
            wrong += w.farthest >= 0.05;
        }
    }
    printf("200 seeks, playing and paused: %d wrong, %d without a picture, worst %.0f ms; picture - clock at most %.0f ms, %llu underruns\n", wrong,
           lost, worst * 1000, apart * 1000, static_cast<unsigned long long>(underruns));
    CHECK(wrong == 0 && lost == 0 && underruns == 0);
    rig.player->Play();
    for (int i = 0; i < 100; ++i) // a drag: every one overtakes the one before
    {
        rig.player->Seek((rand() % 10000) / 10000.0 * 50);
        rig.Run(0.01);
    }
    rig.player->Seek(20);
    CHECK(rig.Until([&] { return std::fabs(rig.shown->seconds - 20) < 0.2; }, 8));
    CHECK(rig.State(PlayerStatus::Playing, 8));
    const Watch w = Follow(rig, 2);
    Print("after a drag", w);
    InStep(w);
    Debug(rig);
}

void LinkSound(const std::wstring& folder, const std::string& server, bool debug)
{
    Rig rig(folder, debug, 0, 1);
    CHECK(rig.Open(Link(server, "link_v60.mp4", "link_s60.m4a")));
    CHECK(rig.State(PlayerStatus::Playing));
    const int track = SoundTrack(rig.Status());
    rig.Run(1);
    rig.player->SelectAudio(1); // a stream number of the video's file: nothing
    rig.Run(0.3);
    CHECK(rig.Status().audioTrack == track);
    rig.player->SelectAudio(-1);
    const double from = rig.player->MediaClock().Now();
    Watch w = Follow(rig, 2);
    Print("sound off", w);
    CHECK(rig.Status().audioTrack == -1 && w.farthest < 0.05 && w.skipped == 0);
    CHECK(rig.player->MediaClock().Now() - from > 1.8);
    rig.player->SelectAudio(track);
    CHECK(rig.State(PlayerStatus::Playing, 5) && rig.Until([&] { return rig.Status().audioTrack == track; }, 2));
    rig.Run(0.5);
    w = Follow(rig, 3);
    Print("sound on again", w);
    InStep(w);
    for (int i = 0; i < 30; ++i)
    {
        rig.player->SelectAudio(i % 2 ? track : -1);
        rig.Run(0.01 * (i % 7));
    }
    rig.player->SelectAudio(track);
    rig.Run(1);
    w = Follow(rig, 2);
    Print("after 30 switches", w);
    InStep(w);
    rig.player->Pause();
    rig.player->SelectAudio(-1);
    rig.Run(0.3);
    rig.player->SelectAudio(track);
    rig.Run(0.3);
    CHECK(rig.Status().state == PlayerStatus::Paused);
    rig.player->Play();
    CHECK(rig.State(PlayerStatus::Playing, 5));
    rig.Run(0.5);
    w = Follow(rig, 2);
    Print("off and on while paused", w);
    InStep(w);

    // a seek into a hole in the sound: the clock must not wait for room that only a running clock makes
    CHECK(rig.Open(Link(server, "link_v20.mp4", "link_hole.m4a"), 3));
    CHECK(rig.State(PlayerStatus::Playing, 8));
    w = Follow(rig, 7);
    Print("a hole in the sound", w);
    InStep(w);

    for (const auto& [sound, end] : { std::pair<const char*, double> { "link_s26.m4a", 26 }, { "link_s12.m4a", 20 } })
    {
        CHECK(rig.Open(Link(server, "link_v20.mp4", sound), 10));
        CHECK(rig.State(PlayerStatus::Playing));
        const PlayerStatus s = ToEnd(rig, sound, 25, &w);
        CHECK(s.state == PlayerStatus::Ended && std::fabs(s.position - end) < 0.3 && std::fabs(rig.shown->seconds - 19.97) < 0.05);
        CHECK(w.farthest < 0.05 || end > 20); // past the picture's end it stays
        CHECK(w.underruns == 0);
    }
    Debug(rig);
}

int Threads()
{
    const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 t { sizeof(t) };
    int n = 0;
    for (BOOL more = Thread32First(all, &t); more; more = Thread32Next(all, &t))
        n += t.th32OwnerProcessID == GetCurrentProcessId();
    CloseHandle(all);
    return n;
}

void LinkOpen(const std::wstring& folder, const std::string& server, bool debug)
{
    Rig rig(folder, debug, 0, 1);
    const auto good = [&] { return Link(server, "link_v20.mp4", "link_s20.m4a"); };
    const auto stuck = [&](int i)
    { return Link(server, "link_v20.mp4", "link_s20.m4a", i % 3 != 1 ? "dead=0" : "", i % 3 != 0 ? "dead=0" : ""); };
    Held_ early {};
    int threads = 0;
    double call = 0, playing = 0;
    const auto timed = [&](const std::function<void()>& what)
    {
        const double start = Now();
        what();
        call = std::max(call, Now() - start);
    };
    for (int i = 0; i < 30; ++i)
    {
        timed([&] { rig.player->Open(stuck(i)); });
        rig.Run(0.05 + 0.01 * (i % 5));
        CHECK(rig.Status().state == PlayerStatus::Opening);
        if (i % 2)
        {
            timed([&] { rig.player->Close(); });
            CHECK(rig.Status().state == PlayerStatus::Closed);
            rig.Run(0.05);
        }
        else
            timed([&] { rig.player->Open(stuck(i + 1)); }); // open during open
        const double start = Now();
        CHECK(rig.Open(good()) && rig.State(PlayerStatus::Playing, 8));
        playing = std::max(playing, Now() - start);
        rig.player->Close();
        rig.Run(0.1);
        rig.shown.reset();
        if (i == 9)
            early = Holding(), threads = Threads();
    }
    const Held_ late = Holding();
    printf("30 opens of a dead link: calls at most %.0f ms, the next link plays after at most %.0f ms; handles %lu -> %lu, threads %d -> %d,"
           " %.0f -> %.0f MB\n",
           call * 1000, playing * 1000, early.handles, late.handles, threads, Threads(), early.megabytes, late.megabytes);
    CHECK(call < 0.1 && playing < 3);
    CHECK(late.handles <= early.handles + 40 && Threads() <= threads + 4 && late.megabytes < early.megabytes + 150);
    Debug(rig);
    rig.shown.reset();
    rig.player.reset();

    double worst = 0;
    for (int i = 0; i < 6; ++i)
    {
        auto player = std::make_unique<Player>(rig.gpu, folder);
        player->SetMuted(true);
        player->Open(i < 3 ? stuck(i) : Link(server, "link_v20.mp4", "link_s20.m4a", i == 3 ? "dead=0.15" : "stall=0.15:30",
                                              i == 5 ? "dead=0.15" : ""));
        Sleep_(i < 3 ? 0.3 : 2);
        const double start = Now();
        player.reset();
        worst = std::max(worst, Now() - start);
    }
    printf("destroyed while opening or stalled: at most %.0f ms\n", worst * 1000);
    CHECK(worst < 1.5);
    CHECK(rig.gpu.DebugErrors() == 0);
}

// A pause longer than the server keeps a connection that nobody reads from.
void LinkIdle(const std::wstring& folder, const std::string& server, bool debug)
{
    Rig rig(folder, debug, 0, 1);
    CHECK(rig.Open(Link(server, "link_v60.mp4", "link_s60.m4a", "idle=2", "idle=2")));
    CHECK(rig.State(PlayerStatus::Playing));
    rig.Run(1);
    rig.player->Pause();
    rig.Run(8);
    rig.player->Play();
    CHECK(rig.State(PlayerStatus::Playing, 5));
    const Watch first = Follow(rig, 3);
    Print("after the pause", first);
    InStep(first);
    rig.player->SetSpeed(4); // beyond what was read before the pause
    const double start = Now();
    CHECK(rig.Until([&] { const auto s = rig.Status().state; return s == PlayerStatus::Ended || s == PlayerStatus::Failed; }, 40));
    const PlayerStatus s = rig.Status();
    printf("  to the end at 4x in %.0f s: state %d, position %.2f, picture %d %s\n", Now() - start, static_cast<int>(s.state), s.position,
           rig.Number(), s.error.c_str());
    CHECK(s.state == PlayerStatus::Ended && rig.Number() == 1799);
    Debug(rig);
}

// Times of the steps, without the debug layer.
void Timing(const std::wstring& folder, const std::string& clip, bool neural, double warm)
{
    Rig rig(folder, false);
    rig.settings.neural = neural;
    rig.Apply();
    CHECK(rig.Open(clip));
    rig.Until([&] { return rig.Status().made > 100; }, 40);
    if (neural) // its start takes seconds, and the pictures go on without it meanwhile
        rig.Until([&] { return rig.Status().prepareMs > warm || !rig.Status().neuralProblem.empty(); }, 40);
    rig.Run(neural ? 3 : 0);
    const double cpu = CpuSeconds(), start = Now();
    const uint64_t late = rig.Status().late, made = rig.Status().made;
    rig.Run(5);
    const PlayerStatus s = rig.Status();
    printf("%ux%u %.0f fps, tensor 6x%s: prepare %.2f ms, generate %.2f ms per source picture; %.0f made a second, late %llu, CPU %.0f %% of one core; %s%s\n",
           rig.shown->width, rig.shown->height, s.sourceFps, neural ? " + Neural Rendering" : "", s.prepareMs, s.generateMs,
           (s.made - made) / (Now() - start), static_cast<unsigned long long>(s.late - late), (CpuSeconds() - cpu) / (Now() - start) * 100,
           s.generationProblem.c_str(), s.neuralProblem.c_str());
}
} // namespace

// By hand, with the internet: a real video from its link. Nothing of its addresses is printed.
//   pipeline_test youtube <player folder> <add-on folder> <id> [height] [seconds]
void RealLink(const std::wstring& folder, const std::filesystem::path& addOn, const std::string& id, int height, double seconds)
{
    const std::atomic<bool> cancel = false;
    double from = Now();
    const youtube::Video video = youtube::Resolve(addOn, youtube::PageLink(id).value_or(id), { true, true }, cancel);
    const int n = youtube::Choose(video.qualities, height);
    CHECK(n >= 0);
    if (n < 0)
        return;
    const youtube::Quality& q = video.qualities[n];
    printf("%s\n%dx%d %.0f %s, resolved in %.1f s\n", video.title.c_str(), q.width, q.height, q.fps, q.codec.c_str(), Now() - from);
    Rig rig(folder, false);
    const auto say = [&](const char* what)
    {
        const PlayerStatus s = rig.Status();
        PROCESS_MEMORY_COUNTERS_EX memory { sizeof(memory) };
        GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory));
        printf("%-22s %5.1f s  state %d  at %.1f of %.1f  read to %.1f  late %llu  underruns %llu  %.0f MB  %s\n", what, Now() - from,
               s.state, s.position, s.duration, s.bufferedTo, static_cast<unsigned long long>(s.late),
               static_cast<unsigned long long>(s.underruns), memory.PrivateUsage / 1048576.0, s.error.c_str());
        return s;
    };
    // Plays on for that long; how much of it was spent waiting for data, and the farthest a picture was from its time
    const auto play = [&](const char* what, double length)
    {
        from = Now();
        double held = 0, worst = 0, last = Now();
        for (const double end = Now() + length; Now() < end;)
        {
            rig.Tick();
            const double now = Now();
            if (rig.Status().state == PlayerStatus::Buffering)
                held += now - last;
            else if (rig.shown && now - from > 1)
                worst = std::max(worst, std::abs(rig.shown->seconds - rig.asked));
            last = now;
        }
        say(what);
        printf("%-22s waited %.2f s, a picture at most %.0f ms from its time\n", "", held, worst * 1000);
        return held;
    };
    const auto start = [&](const char* what)
    {
        CHECK(rig.State(PlayerStatus::Playing, 20));
        say(what);
    };
    from = Now();
    CHECK(rig.Open(q.source));
    start("opened");
    CHECK(play("played", seconds) < 0.5);
    const double length = rig.Status().duration;
    for (const double share : { 0.8, 0.3, 0.5 })
    {
        from = Now();
        rig.player->Seek(length * share);
        rig.shown.reset();
        CHECK(rig.Until([&] { return rig.shown != nullptr; }, 20));
        start("sought");
        CHECK(play("played", 5) < 0.5);
    }
    // the same place in another quality, as the menu does
    if (video.qualities.size() > 1)
    {
        const double at = rig.Status().position;
        from = Now();
        CHECK(rig.Open(video.qualities[n + 1 < static_cast<int>(video.qualities.size()) ? n + 1 : n - 1].source, at));
        start("another quality");
        CHECK(std::abs(rig.Status().position - at) < 1);
        CHECK(play("played", 5) < 0.5);
    }
    from = Now();
    rig.player->Seek(length - 4);
    CHECK(rig.State(PlayerStatus::Ended, 25));
    say("to the end");
    // opened where the picture is over and the sound may not be
    from = Now();
    rig.player->Open(q.source, length - 0.02);
    CHECK(rig.State(PlayerStatus::Ended, 25));
    say("opened at the end");
    // a stream that is not the video service's
    MediaSource wrong = q.source;
    wrong.video = "https://github.com/yt-dlp/yt-dlp/releases/latest/download/SHA2-256SUMS";
    from = Now();
    rig.player->Open(wrong);
    CHECK(rig.State(PlayerStatus::Failed, 25));
    CHECK(say("redirected elsewhere").error.find("://") == std::string::npos);
    printf("%s\n", failures ? "youtube: FAILED" : "youtube: ok");
}

int wmain(int argc, wchar_t** argv)
{
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (argc < 4)
    {
        printf("pipeline_test play|seek|control|files|churn|few|bad|edge|timing|split <player folder> <clip or clip folder> [options]\n"
               "pipeline_test demux|linkplay|linkstall|linklost|linkseek|linksound|linkopen|linkidle|linklive <player folder> <http server> [https server]\n");
        return 2;
    }
    setvbuf(stdout, nullptr, _IONBF, 0);
    timeBeginPeriod(1);
    const std::wstring mode = argv[1], folder = argv[2];
    const std::string clip = std::filesystem::path(argv[3]).string();
    const auto number = [&](int i, double d) { return i < argc ? _wtof(argv[i]) : d; };
    try
    {
        if (mode == L"play") // fps multiplier seconds generator
            Play(folder, clip, number(4, 30), static_cast<uint32_t>(number(5, 6)), number(6, 6), static_cast<int>(number(7, 0)), true, number(5, 6) > 1);
        else if (mode == L"seek")
            Seeks(folder, clip, number(4, 30), true);
        else if (mode == L"control")
            Control(folder, clip, argc > 4 ? std::filesystem::path(argv[4]).string() : clip, true);
        else if (mode == L"files")
            Files(folder, clip, true);
        else if (mode == L"churn")
            Churn(folder, clip, true, static_cast<int>(number(5, 0)), static_cast<uint32_t>(number(4, 6)));
        else if (mode == L"few") // clip
            Few(folder, clip, true);
        else if (mode == L"larger") // clip hdrClip
            Larger(folder, clip, argc > 4 ? std::filesystem::path(argv[4]).string() : clip, true);
        else if (mode == L"bad") // clip emptyFolder
            Bad(folder, clip, argc > 4 ? argv[4] : L".", true);
        else if (mode == L"edge") // the clip folder
            Edge(folder, clip, true);
        else if (mode == L"youtube") // addOnFolder id height seconds
            RealLink(folder, argv[3], argc > 4 ? std::filesystem::path(argv[4]).string() : "", static_cast<int>(number(5, 1440)), number(6, 25));
        else if (mode == L"split") // the clip folder
            Split(folder, clip, true);
        else if (mode == L"demux" || mode.starts_with(L"link"))
        {
            SetTestHttp(true);
            const std::string secure = argc > 4 ? std::filesystem::path(argv[4]).string() : "-";
            const std::string& server = clip;
            if (mode == L"demux")
                Demux(server, secure);
            else if (mode == L"linkplay")
                LinkPlay(folder, server, true);
            else if (mode == L"linkstall")
                LinkStall(folder, server, true);
            else if (mode == L"linklost")
                LinkLost(folder, server, secure, true);
            else if (mode == L"linkseek")
                LinkSeek(folder, server, true);
            else if (mode == L"linksound")
                LinkSound(folder, server, true);
            else if (mode == L"linkopen")
                LinkOpen(folder, server, true);
            else if (mode == L"linkpieces")
                Pieces(folder, server, secure, std::filesystem::path(argv[5]).string(), number(6, 30));
            else if (mode == L"linklive")
                LinkLive(folder, server, true);
            else if (mode == L"linkidle")
                LinkIdle(folder, server, true);
        }
        else if (mode == L"timing")
            Timing(folder, clip, number(4, 0) != 0, number(5, 0));
    }
    catch (const std::exception& e)
    {
        printf("error: %s\n", e.what());
        ++failures;
    }
    const int result = Report("pipeline");
    fflush(stdout);
    ExitProcess(result); // a hung maker's thread must not hold up the end
}
