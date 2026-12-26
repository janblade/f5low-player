// f5bench - runs the player's parts on a clip without a player (Story 1 of the plan).
//   f5bench decode <clip> <out.rgba> [frames] [cpu] [debug]     decode + colour conversion, frames written raw, 4 bytes per pixel
//   f5bench square <maker> <count> [debug] [depth=0.5] [truth]  a textured square moving over noise: where do the made
//                                                               frames show it? truth: with its real motion, not Optical F5Low's
//   f5bench gen <clip> <out.rgba> <maker> <count> [every=2] [start=0] [pairs=12] [debug] [depth=0.5]
//             [nr=nvidia|port] [model=100] [source=<file>] [fps=0]
//                                                               feeds every N-th picture, writes the made ones; nr: with Neural
//                                                               Rendering before the maker; source: also writes the pictures fed;
//                                                               fps: feeds on a steady clock as a player does, 0 = at once;
//                                                               <out.rgba> -: nothing is read back or written, for times
//   f5bench nr <clip> <out.rgba> <engine> [options]            Neural Rendering on the source pictures (nr.cpp)
//   f5bench upscale <clip> <out.rgba> <method> <w> <h> [options]  enlarges the pictures (upscale.cpp)
//   f5bench media <file> [cpu] [debug]                          tracks, chapters, what each picture is, track changes
//   f5bench seek <clip> [count=100] [cpu] [debug]               seeks to random times against one reading from the start
//   f5bench stop <url>                                          stops a read that waits on the network (media.cpp)
//   f5bench gpu [seconds=20]                                    contexts and the texture pool under the debug layer
//                                                               (gpu.cpp)
//   f5bench speed <maker> <count> <width> <height> [fps=25] [seconds=4]
//                                                               made-up moving pictures on a steady clock: times, no files
//   f5bench info                                                the graphics card, its driver, what it decodes (info.cpp)
// makers: tensor, fsr, intel, dlssg (the last takes the focus). intel and dlssg need an f5low.dll with capture mode:
// F5LOW_CAPTURE_DLL, else f5low\f5low.dll
#include "bench.h"
#include "fg/FrameMaker.h"
#include "fg/Motion.h"
#include "media/YuvToRgb.h"
#include "nr/NeuralRendering.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <random>
#include <thread>

int RunMedia(int argc, char** argv);   // media.cpp
int RunSeek(int argc, char** argv);
int RunStop(int argc, char** argv);
int RunInfo(); // info.cpp

static int Decode(int argc, char** argv)
{
    int frames = 1 << 30;
    bool cpu = false, debug = false;
    for (int i = 4; i < argc; ++i)
    {
        const std::string a = argv[i];
        if (a == "cpu") cpu = true;
        else if (a == "debug") debug = true;
        else frames = atoi(argv[i]);
    }
    Gpu gpu(debug);
    VideoReader decoder(gpu, argv[2], !cpu);
    YuvToRgb convert(gpu);
    std::ofstream file(argv[3], std::ios::binary);
    if (!file)
        throw std::runtime_error("cannot write the output file");
    ComPtr<ID3D12Resource> rgb;
    Picture p;
    int n = 0;
    while (n < frames && decoder.Next(p))
    {
        if (!rgb || rgb->GetDesc().Width != p.width || rgb->GetDesc().Height != p.height)
            rgb = gpu.Texture(p.width, p.height, p.color.bits > 8 ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        convert.Record(gpu.Begin(), p, rgb.Get());
        gpu.Run();
        const Image image = gpu.Read(rgb.Get());
        file.write(reinterpret_cast<const char*>(image.pixels.data()), static_cast<std::streamsize>(image.pixels.size()));
        ++n;
    }
    const uint64_t errors = gpu.DebugErrors();
    printf("%s on the %s, %d frames, %ux%u, %d bits, %.3f fps, debug errors %llu\n", decoder.Codec(), decoder.OnGpu() ? "GPU" : "CPU", n,
           p.width, p.height, p.color.bits, decoder.FrameRate(), static_cast<unsigned long long>(errors));
    return n > 0 && errors == 0 && file ? 0 : 1;
}

struct Options
{
    bool debug = false, truth = false;
    float depth = 0.5f;
    int every = 2, start = 0, pairs = 12;
    std::string nr, source;
    float model = 1.0f;
    double fps = 0;

    Options(int argc, char** argv, int first)
    {
        for (int i = first; i < argc; ++i)
        {
            const std::string a = argv[i];
            const auto value = [&](const char* key) { return a.rfind(key, 0) == 0 ? a.c_str() + strlen(key) : nullptr; };
            if (a == "debug") debug = true;
            else if (a == "truth") truth = true;
            else if (const char* v = value("depth=")) depth = static_cast<float>(atof(v));
            else if (const char* w = value("every=")) every = std::max(1, atoi(w));
            else if (const char* x = value("start=")) start = std::max(0, atoi(x));
            else if (const char* y = value("pairs=")) pairs = std::max(1, atoi(y));
            else if (const char* z = value("nr=")) nr = z;
            else if (const char* m = value("model=")) model = static_cast<float>(atof(m) / 100);
            else if (const char* f = value("source=")) source = f;
            else if (const char* q = value("fps=")) fps = std::max(0.0, atof(q));
            else throw std::runtime_error("unknown option " + a);
        }
        if (!nr.empty() && nr != "nvidia" && nr != "port")
            throw std::runtime_error("nr= takes nvidia or port");
    }
};

static std::unique_ptr<FrameMaker> MakeMaker(Gpu& gpu, const std::string& name, const MakerSetup& setup)
{
    const std::wstring folder = ExeFolder();
    if (name == "tensor")
        return MakeTensorMaker(gpu, setup, folder + L"\\f5low\\f5low.dll");
    if (name == "fsr")
        return MakeFsrMaker(gpu, setup, folder + L"\\amd_fidelityfx_loader_dx12.dll");
    if (name == "intel" || name == "dlssg")
    {
        wchar_t capture[MAX_PATH] {};
        const DWORD n = GetEnvironmentVariableW(L"F5LOW_CAPTURE_DLL", capture, MAX_PATH);
        if (n >= MAX_PATH)
            throw std::runtime_error("F5LOW_CAPTURE_DLL is too long");
        return MakeSinkMaker(gpu, setup, name, n > 0 ? capture : folder + L"\\f5low\\f5low.dll");
    }
    throw std::runtime_error("unknown maker " + name);
}

// The parts between a source picture and the made ones, with their wall-clock times (the GPU does nothing else of ours).
struct Chain
{
    Gpu& gpu;
    Motion motion;
    std::vector<ComPtr<ID3D12Resource>> targets; // before the maker: they outlive it
    std::unique_ptr<FrameMaker> maker;
    std::vector<ID3D12Resource*> raw;
    std::unique_ptr<NeuralRendering> nr; // optional, on the source picture before the maker
    ID3D12Resource* shown = nullptr;     // the picture the maker got
    std::vector<double> motionMs, nrMs, makeMs;
    int cuts = 0;
    float milliseconds = 1000.0f / 30; // between the pictures fed

    Chain(Gpu& g, const std::string& name, const MakerSetup& s) : gpu(g), motion(g, s.width, s.height, s.format, s.hdr10), maker(MakeMaker(g, name, s))
    {
        for (uint32_t k = 0; k < s.count; ++k)
        {
            targets.push_back(g.Texture(s.width, s.height, s.format, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS));
            raw.push_back(targets.back().Get());
        }
    }
    uint32_t Next(ID3D12Resource* color, ID3D12Resource* realMotion = nullptr)
    {
        const double a = Now();
        const Motion::Result m = motion.Next(color);
        const double a2 = Now();
        if (nr) // motion comes from the untouched picture
        {
            color = nr->Record(gpu.Begin(), color, m.motion, m.cut);
            gpu.Run();
        }
        shown = color;
        const double b = Now();
        const uint32_t made = maker->Make({ color, realMotion ? realMotion : m.motion, m.cut, milliseconds }, raw);
        const double c = Now();
        cuts += m.cut;
        if (made > 0)
        {
            motionMs.push_back(a2 - a);
            nrMs.push_back(b - a2);
            makeMs.push_back(c - b);
        }
        return made;
    }
    void Report() const
    {
        if (nr)
            printf("Neural Rendering: %.2f ms, model %ux%u\n", Median(nrMs), nr->ModelWidth(), nr->ModelHeight());
        printf("%s: motion %.2f ms, generation %.2f ms for %zu frames (median wall time per source frame), %d resets\n", maker->Name(), Median(motionMs),
               Median(makeMs), raw.size(), cuts);
        if (!makeMs.empty())
            printf("longest generation %.2f ms\n", *std::max_element(makeMs.begin(), makeMs.end()));
    }
};

static int Square(int argc, char** argv)
{
    const Options o(argc, argv, 4);
    constexpr uint32_t W = 1280, H = 720, S = 160;
    constexpr int kStep = 24, kFrames = 14, kLeft = 300, kTop = 280;
    MakerSetup setup;
    setup.width = W;
    setup.height = H;
    setup.count = static_cast<uint32_t>(std::max(1, atoi(argv[3])));
    setup.flatDepth = o.depth;
    Gpu gpu(o.debug);
    Chain chain(gpu, argv[2], setup);
    std::mt19937 random(7);
    std::vector<uint8_t> ground(W / 8 * (H / 8)), face(S / 8 * (S / 8)); // 8 px blocks
    for (uint8_t& v : ground) v = static_cast<uint8_t>(random() % 80);
    for (uint8_t& v : face) v = static_cast<uint8_t>(random() % 120 + 60);
    ComPtr<ID3D12Resource> color = gpu.Texture(W, H, setup.format, D3D12_RESOURCE_FLAG_NONE);
    Image image { std::vector<uint8_t>(size_t { 4 } * W * H, 255), W, H, setup.format };
    ComPtr<ID3D12Resource> motion = gpu.Texture(W, H, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D12_RESOURCE_FLAG_NONE);
    Image real { std::vector<uint8_t>(size_t { 8 } * W * H), W, H, DXGI_FORMAT_R16G16B16A16_FLOAT };
    double worst = 0;
    int measured = 0, broken = 0;
    for (int f = 0; f < kFrames; ++f)
    {
        const int left = kLeft + kStep * f;
        for (int y = 0; y < static_cast<int>(H); ++y)
            for (int x = 0; x < static_cast<int>(W); ++x)
            {
                uint8_t* p = &image.pixels[(size_t { W } * y + x) * 4];
                const bool in = x >= left && x < left + static_cast<int>(S) && y >= kTop && y < kTop + static_cast<int>(S);
                const uint16_t back = in ? 0xCE00 : 0; // half floats: -24 (kStep) and 0
                memcpy(&real.pixels[(size_t { W } * y + x) * 8], &back, 2);
                p[0] = in ? 230 : ground[W / 8 * (y / 8) + x / 8]; // red finds the square, green carries its texture
                p[1] = p[2] = in ? face[S / 8 * ((y - kTop) / 8) + (x - left) / 8] : ground[W / 8 * (y / 8) + x / 8];
            }
        gpu.Write(color.Get(), image);
        if (o.truth)
            gpu.Write(motion.Get(), real);
        const uint32_t made = chain.Next(color.Get(), o.truth ? motion.Get() : nullptr);
        if (f == 0 || made == 0)
        {
            broken += f != 0;
            continue;
        }
        for (uint32_t k = 0; k < made; ++k)
        {
            const Image got = gpu.Read(chain.raw[k]);
            double sum = 0, weight = 0;
            for (uint32_t y = kTop + 16; y < kTop + S - 16; ++y)
                for (uint32_t x = 0; x < W; ++x)
                    if (const int r = got.pixels[(size_t { W } * y + x) * 4]; r > 155)
                        sum += x + 0.5, weight += 1;
            const double want = left - kStep + kStep * (k + 1.0) / (made + 1.0) + S / 2.0;
            const double at = weight > 0 ? sum / weight : -1;
            const double width = weight / (S - 32);
            const bool ok = std::fabs(at - want) <= 1 && std::fabs(width - S) <= 4;
            if (f > 1) // the first pair has no motion history yet
            {
                worst = std::max(worst, std::fabs(at - want));
                broken += !ok;
                ++measured;
            }
            if (!ok)
                printf("frame %d, made %u: square at %.2f (expected %.2f), %.1f px wide (expected %u)\n", f, k, at, want, width, S);
        }
    }
    chain.Report();
    const uint64_t errors = gpu.DebugErrors();
    printf("%s: %d made frames measured, worst position error %.2f px, %d bad, debug errors %llu\n", broken || !measured || errors ? "FAIL" : "ok", measured, worst,
           broken, static_cast<unsigned long long>(errors));
    return broken || !measured || errors ? 1 : 0;
}

// Pictures made up here and fed at a video's pace: the graphics card clocks down between them as it does in the player.
static int Speed(int argc, char** argv)
{
    MakerSetup setup;
    setup.count = static_cast<uint32_t>(std::clamp(atoi(argv[3]), 1, 5));
    setup.width = static_cast<uint32_t>(std::clamp(atoi(argv[4]), 256, 7680)) & ~1u;
    setup.height = static_cast<uint32_t>(std::clamp(atoi(argv[5]), 256, 4320)) & ~1u;
    const double fps = argc > 6 ? std::clamp(atof(argv[6]), 1.0, 240.0) : 25;
    const double seconds = argc > 7 ? std::clamp(atof(argv[7]), 1.0, 60.0) : 4;
    Gpu gpu(false);
    Chain chain(gpu, argv[2], setup);
    chain.milliseconds = static_cast<float>(1000 / fps);
    // blocks of 16 pixels that move 8 pixels a picture, there and back
    constexpr int kPictures = 8, kStep = 8;
    std::mt19937 random(7);
    std::vector<uint8_t> blocks((setup.width / 16 + 8) * (setup.height / 16 + 1));
    for (uint8_t& v : blocks)
        v = static_cast<uint8_t>(random() % 200 + 20);
    std::vector<ComPtr<ID3D12Resource>> pictures;
    Image image { std::vector<uint8_t>(size_t { 4 } * setup.width * setup.height, 255), setup.width, setup.height, setup.format };
    for (int n = 0; n < kPictures; ++n)
    {
        for (uint32_t y = 0; y < setup.height; ++y)
            for (uint32_t x = 0; x < setup.width; ++x)
                memset(&image.pixels[(size_t { setup.width } * y + x) * 4], blocks[(setup.width / 16 + 8) * (y / 16) + (x + n * kStep) / 16], 3);
        pictures.push_back(gpu.Texture(setup.width, setup.height, setup.format, D3D12_RESOURCE_FLAG_NONE));
        gpu.Write(pictures.back().Get(), image);
    }
    int missing = 0, late = 0;
    const int total = static_cast<int>(fps * seconds);
    double due = Now();
    for (int n = 0; n < total; ++n)
    {
        const int at = n % (2 * kPictures - 2);
        const int cuts = chain.cuts;
        const uint32_t made = chain.Next(pictures[at < kPictures ? at : 2 * kPictures - 2 - at].Get());
        missing += n > 0 && made == 0 && chain.cuts == cuts;
        due += 1000 / fps;
        const double now = Now();
        if (now > due)
            ++late, due = now;
        else
            std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(due - now));
    }
    if (chain.makeMs.empty())
        throw std::runtime_error("no pictures were made");
    printf("speed %s %ux %ux%u: motion %.2f ms, generation %.2f ms, longest %.2f, of %.1f ms; %d of %d late, %d without made ones, %d taken as cuts\n",
           argv[2], setup.count + 1, setup.width, setup.height, Median(chain.motionMs), Median(chain.makeMs),
           *std::max_element(chain.makeMs.begin(), chain.makeMs.end()), 1000 / fps, late, total, missing, chain.cuts);
    return 0;
}

// One line per picture: seconds, Optical F5Low's own cut flag, the share of the picture not found in the one before.
static int Cuts(int argc, char** argv)
{
    const int every = argc > 3 ? (std::max)(atoi(argv[3]), 1) : 1; // only each n-th picture
    Gpu gpu(false);
    VideoReader decoder(gpu, argv[2]);
    YuvToRgb convert(gpu);
    std::unique_ptr<Motion> motion;
    ComPtr<ID3D12Resource> rgb;
    Picture p;
    for (int n = 0; decoder.Next(p); ++n)
    {
        if (n % every)
            continue;
        const DXGI_FORMAT format = p.color.pq ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
        if (!motion)
        {
            motion = std::make_unique<Motion>(gpu, p.width, p.height, format, p.color.pq);
            rgb = gpu.Texture(p.width, p.height, format, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        }
        convert.Record(gpu.Begin(), p, rgb.Get());
        gpu.Run();
        const Motion::Result m = motion->Next(rgb.Get());
        printf("%.3f %d %.3f\n", p.seconds, m.histogramCut, m.unlike);
    }
    return 0;
}

static int Gen(int argc, char** argv)
{
    const Options o(argc, argv, 6);
    Gpu gpu(o.debug);
    VideoReader decoder(gpu, argv[2]);
    YuvToRgb convert(gpu);
    const bool keep = strcmp(argv[3], "-") != 0;
    std::ofstream file;
    if (keep)
        file.open(argv[3], std::ios::binary);
    if (!file)
        throw std::runtime_error("cannot write the output file");
    std::ofstream source;
    if (!o.source.empty())
        source.open(o.source, std::ios::binary);
    std::unique_ptr<Chain> chain;
    ComPtr<ID3D12Resource> rgb;
    Picture p;
    int pairs = 0, late = 0, missing = 0, blank = 0;
    double due = 0;
    for (int n = 0; pairs < o.pairs && decoder.Next(p); ++n)
    {
        if (n < o.start || (n - o.start) % o.every != 0)
            continue;
        if (!chain)
        {
            MakerSetup setup;
            setup.width = p.width;
            setup.height = p.height;
            setup.format = p.color.bits > 8 ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
            setup.hdr10 = p.color.pq;
            setup.count = static_cast<uint32_t>(std::max(1, atoi(argv[5])));
            setup.flatDepth = o.depth;
            chain = std::make_unique<Chain>(gpu, argv[4], setup);
            if (!o.nr.empty())
            {
                const std::wstring folder = ExeFolder() + L"\\nr\\";
                NrSettings nr;
                nr.width = p.width;
                nr.height = p.height;
                nr.model = o.model;
                chain->nr = std::make_unique<NeuralRendering>(gpu, folder + (o.nr == "port" ? L"port" : L"forwarder") + L"\\nvngx.dll_dlssnr.dll",
                                                              folder + L"model\\nvngx_dlssnr.dll", nr);
            }
            rgb = gpu.Texture(p.width, p.height, setup.format, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            const double rate = o.fps > 0 ? o.fps : decoder.FrameRate() / o.every;
            if (rate > 0)
                chain->milliseconds = static_cast<float>(1000 / rate);
        }
        convert.Record(gpu.Begin(), p, rgb.Get());
        gpu.Run();
        if (o.fps > 0)
        {
            const double now = Now();
            late += due > 0 && now > due + 1;
            if (now < due)
                std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(due - now));
            due = std::max(now, due) + 1000 / o.fps;
        }
        const int cuts = chain->cuts;
        const uint32_t made = chain->Next(rgb.Get());
        missing += pairs > 0 && made == 0 && chain->cuts == cuts;
        const bool cut = chain->cuts != cuts;
        if (source.is_open())
        {
            const Image image = gpu.Read(chain->shown);
            source.write(reinterpret_cast<const char*>(image.pixels.data()), static_cast<std::streamsize>(image.pixels.size()));
        }
        if (n == o.start)
            continue;
        ++pairs;
        blank += cut ? static_cast<int>(chain->raw.size() - made) : 0;
        for (uint32_t k = 0; keep && k < chain->raw.size(); ++k) // a cut makes none: the picture before the cut stays, here a black one marks it
        {
            Image image = made > k ? gpu.Read(chain->raw[k]) : Image { std::vector<uint8_t>(size_t { 4 } * p.width * p.height), p.width, p.height };
            file.write(reinterpret_cast<const char*>(image.pixels.data()), static_cast<std::streamsize>(image.pixels.size()));
        }
    }
    if (!chain)
        throw std::runtime_error("no picture to work on");
    chain->Report();
    const uint64_t errors = gpu.DebugErrors();
    printf("%d pairs, %ux%u, %d later ones without made frames, %d pictures black at cuts, %d pictures late, debug errors %llu\n", pairs, p.width,
           p.height, missing, blank, late, static_cast<unsigned long long>(errors));
    return pairs > 0 && missing == 0 && errors == 0 && file && (o.source.empty() || source) ? 0 : 1;
}

int main(int argc, char** argv)
{
    // Before anything loads: no PATH, current folder and the like. Our own loads give full paths.
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    try
    {
        if (argc >= 2 && std::string(argv[1]) == "gpu")
            return RunGpu(argc, argv);
        if (argc >= 4 && std::string(argv[1]) == "decode")
            return Decode(argc, argv);
        if (argc >= 2 && std::string(argv[1]) == "info")
            return RunInfo();
        if (argc >= 6 && std::string(argv[1]) == "speed")
            return Speed(argc, argv);
        if (argc >= 4 && std::string(argv[1]) == "square")
            return Square(argc, argv);
        if (argc >= 3 && std::string(argv[1]) == "cuts")
            return Cuts(argc, argv);
        if (argc >= 6 && std::string(argv[1]) == "gen")
            return Gen(argc, argv);
        if (argc >= 5 && std::string(argv[1]) == "nr")
            return RunNr(argc, argv);
        if (argc >= 7 && std::string(argv[1]) == "upscale")
            return RunUpscale(argc, argv);
        if (argc >= 3 && std::string(argv[1]) == "media")
            return RunMedia(argc, argv);
        if (argc >= 3 && std::string(argv[1]) == "seek")
            return RunSeek(argc, argv);
        if (argc >= 3 && std::string(argv[1]) == "stop")
            return RunStop(argc, argv);
        fprintf(stderr, "f5bench decode <clip> <out.rgba> [frames] [cpu] [debug]\nf5bench square <maker> <count> [options]\nf5bench cuts <clip> [every=1]\nf5bench gen <clip> <out.rgba> <maker> <count> [options]\nf5bench nr <clip> <out.rgba> <nvidia|port> [model=100] [intensity=1] [start=] [frames=] [debug]\nf5bench upscale <clip> <out.rgba> <plain|baba|opti|rtx|dlss> <outWidth> <outHeight> [options]\nf5bench gpu [seconds]\nf5bench speed <maker> <count> <width> <height> [fps] [seconds]\nf5bench info\nf5bench media <file> [cpu] [debug]\nf5bench seek <clip> [count=100] [cpu] [debug]\nf5bench stop <url>\n");
        return 2;
    }
    catch (const std::exception& e)
    {
        fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
