// f5bench media / seek / stop: the demuxer and decoder without a player.
#include "media/YuvToRgb.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <thread>

#pragma warning(push, 0)
extern "C"
{
#include <libavcodec/packet.h>
}
#pragma warning(pop)

namespace
{
struct Flags
{
    bool cpu = false, debug = false;
    int count = 100;
    Flags(int argc, char** argv)
    {
        for (int i = 3; i < argc; ++i)
        {
            const std::string a = argv[i];
            if (a == "cpu") cpu = true;
            else if (a == "debug") debug = true;
            else count = std::max(1, atoi(argv[i]));
        }
    }
};

const char* KindName(Kind k)
{
    return k == Kind::Video ? "video" : k == Kind::Audio ? "audio" : k == Kind::Subtitle ? "subtitle" : "attachment";
}

void Print(const Picture& p, const char* when)
{
    const ColorInfo& c = p.color;
    printf("%s: %ux%u %d bits, %s range, kr %.4f kb %.4f, primaries %d transfer %d%s%s, chroma %.1f %.1f, pixel %.4f, rotation %d\n", when, p.width, p.height,
           c.bits, c.fullRange ? "full" : "limited", c.kr, c.kb, c.primaries, c.transfer, c.pq ? " PQ" : "", c.hlg ? " HLG" : "", c.chromaX, c.chromaY,
           p.pixelAspect, p.rotation);
}
} // namespace

int RunMedia(int argc, char** argv)
{
    const Flags o(argc, argv);
    Gpu gpu(o.debug);
    VideoReader reader(gpu, argv[2], !o.cpu);
    Demuxer all(argv[2]);
    printf("duration %.3f s, %.3f fps\n", all.Duration(), all.FrameRate());
    for (const Track& t : all.Tracks())
        printf("track %d: %s %s, language '%s', title '%s'%s%s%s\n", t.index, KindName(t.kind), t.codec.c_str(), t.language.c_str(), t.title.c_str(),
               t.isDefault ? ", default" : "", t.forced ? ", forced" : "", all.Selected(t.kind == Kind::Attachment ? Kind::Video : t.kind) == t.index ? ", chosen" : "");
    for (const Chapter& c : all.Chapters())
        printf("chapter %.3f - %.3f '%s'\n", c.start, c.end, c.title.c_str());
    // Each sound and subtitle track in turn, from the start: its packets must come.
    const PacketPtr packet = MakePacket();
    for (const Track& t : all.Tracks())
    {
        if (t.kind != Kind::Audio && t.kind != Kind::Subtitle)
            continue;
        all.Select(t.kind, t.index);
        all.Seek(0);
        bool found = false;
        while (!found && all.Read(packet.get()))
            found = packet->stream_index == t.index;
        printf("track %d chosen: %s\n", t.index, found ? "packets come" : "NO PACKETS");
        all.Select(t.kind, -1);
    }

    Picture p;
    int n = 0, backwards = 0, noDuration = 0;
    double first = 0, last = 0;
    while (reader.Next(p))
    {
        if (n == 0)
            Print(p, "first picture"), first = p.seconds;
        else
            backwards += p.seconds <= last;
        if (p.changed)
            printf("picture %d at %.3f changed\n", n, p.seconds), Print(p, "now");
        noDuration += p.duration <= 0;
        last = p.seconds;
        ++n;
    }
    const uint64_t errors = gpu.DebugErrors();
    printf("%s on the %s, %d pictures, %.3f to %.3f s, %d not later than the one before, %d without duration, %llu damaged, debug errors %llu\n",
           reader.Codec(), reader.OnGpu() ? "GPU" : "CPU", n, first, last, backwards, noDuration, static_cast<unsigned long long>(reader.video.Damaged()),
           static_cast<unsigned long long>(errors));
    return n > 0 && errors == 0 ? 0 : 1;
}

int RunSeek(int argc, char** argv)
{
    const Flags o(argc, argv);
    Gpu gpu(o.debug);
    VideoReader reader(gpu, argv[2], !o.cpu);
    YuvToRgb convert(gpu);
    ComPtr<ID3D12Resource> rgb;
    Picture p;
    const auto look = [&] { // the picture's pixels, as one number
        if (!rgb)
            rgb = gpu.Texture(p.width, p.height, p.color.bits > 8 ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        convert.Record(gpu.Begin(), p, rgb.Get());
        gpu.Run();
        uint64_t hash = 1469598103934665603ull;
        for (const uint8_t v : gpu.Read(rgb.Get()).pixels)
            hash = (hash ^ v) * 1099511628211ull;
        return hash;
    };
    struct Known
    {
        double seconds, duration;
        uint64_t hash;
    };
    std::vector<Known> all;
    while (reader.Next(p))
        all.push_back({ p.seconds, p.duration, look() });
    if (all.empty())
        throw std::runtime_error("no picture");
    const double frame = reader.FrameRate() > 0 ? 1 / reader.FrameRate() : all[0].duration;
    int wrongTime = 0, wrongPicture = 0;
    double worst = 0;
    const auto ask = [&](double t) {
        size_t want = 0;
        while (want + 1 < all.size() && all[want].seconds + all[want].duration <= t + std::min(all[want].duration, frame) / 2)
            ++want;
        if (!reader.Seek(t, p))
        {
            ++wrongTime;
            printf("seek %.3f: no picture\n", t);
            return;
        }
        if (t >= all[0].seconds && t <= all.back().seconds)
            worst = std::max(worst, std::fabs(p.seconds - t) / frame);
        const bool time = std::fabs(p.seconds - all[want].seconds) < 0.002, picture = look() == all[want].hash;
        if (!time || !picture)
            if (wrongTime + wrongPicture < 8)
                printf("seek %.3f: got %.3f%s, expected %.3f\n", t, p.seconds, picture ? "" : " (other pixels)", all[want].seconds);
        wrongTime += !time;
        wrongPicture += time && !picture;
    };
    ask(0); // back to the start after reading to the end
    ask(all.back().seconds);
    ask(all.back().seconds + 10); // past the end: the last picture
    std::mt19937 random(5);
    std::uniform_real_distribution<double> when(0, all.back().seconds + all.back().duration);
    for (int i = 0; i < o.count; ++i)
        ask(when(random));
    // and playing on from there
    size_t at = 0;
    ask(all[all.size() / 2].seconds);
    at = all.size() / 2;
    while (reader.Next(p))
        wrongTime += ++at >= all.size() || std::fabs(p.seconds - all[at].seconds) >= 0.002;
    wrongTime += at + 1 != all.size();
    const uint64_t errors = gpu.DebugErrors();
    const bool good = !wrongTime && !wrongPicture && worst <= 0.51 && !errors;
    printf("%s: %zu pictures, %d seeks, %d wrong times, %d wrong pictures, furthest from the asked time %.3f frames, %s, debug errors %llu\n",
           good ? "ok" : "FAIL", all.size(), o.count + 4, wrongTime, wrongPicture, worst, reader.OnGpu() ? "GPU" : "CPU", static_cast<unsigned long long>(errors));
    return good ? 0 : 1;
}

// The url must stop sending in the middle: the read that then waits has to end when asked to.
int RunStop(int argc, char** argv)
{
    (void)argc;
    std::atomic<bool> stop = false;
    std::chrono::steady_clock::time_point asked;
    std::thread stopper([&] {
        std::this_thread::sleep_for(std::chrono::seconds(3));
        asked = std::chrono::steady_clock::now();
        stop = true;
    });
    int packets = 0;
    std::string why = "read to the end";
    bool opened = false;
    try
    {
        Demuxer source(argv[2], &stop);
        opened = true;
        const PacketPtr packet = MakePacket();
        while (source.Read(packet.get()))
            ++packets;
    }
    catch (const std::exception& e)
    {
        why = e.what();
    }
    const auto ended = std::chrono::steady_clock::now();
    const bool stopped = stop;
    stopper.join();
    const double ms = std::chrono::duration<double, std::milli>(ended - asked).count();
    const bool good = stopped && why == "reading was stopped" && ms < 500;
    printf("%s: %s after %d packets, %s, %.0f ms after being asked to stop\n", good ? "ok" : "FAIL", opened ? "opened, ended" : "ended while opening", packets,
           why.c_str(), stopped ? ms : -1.0);
    return good ? 0 : 1;
}
