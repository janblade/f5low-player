// f5bench upscale <clip> <out.rgba|-> <plain|baba|opti|ai|rtx|dlss> <outWidth> <outHeight> [start=0] [frames=all]
//                 [warm=16] [strength=0.4] [crisp] [dlss=<folder>] [mvscale=1] [model=<.onnx>] [debug]
// Enlarges a clip's pictures and writes them raw (RGBA, 8 bit). warm: pictures before start that are processed but
// not written, so that DLSS has a history there. Times are medians of D3D12 timestamps unless said otherwise.
#include "bench.h"
#include "fg/Motion.h"
#include "media/YuvToRgb.h"
#include "upscale/AiUpscale.h"
#include "upscale/Dlss.h"
#include "upscale/Resample.h"
#include "upscale/RtxVideo.h"
#include "upscale/Sharpen.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>

#include <psapi.h>

namespace
{
// GPU time of what is recorded between Begin and End on one command list.
struct Stamps
{
    ComPtr<ID3D12QueryHeap> queries;
    ComPtr<ID3D12Resource> times;
    UINT64 frequency = 0;

    explicit Stamps(Gpu& gpu)
    {
        const D3D12_QUERY_HEAP_DESC desc { D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 2, 0 };
        Check(gpu.Device()->CreateQueryHeap(&desc, IID_PPV_ARGS(&queries)), "CreateQueryHeap");
        times = gpu.Buffer(16, D3D12_HEAP_TYPE_READBACK);
        Check(gpu.Queue()->GetTimestampFrequency(&frequency), "GetTimestampFrequency");
    }
    void Begin(ID3D12GraphicsCommandList* list) { list->EndQuery(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0); }
    void End(ID3D12GraphicsCommandList* list)
    {
        list->EndQuery(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 1);
        list->ResolveQueryData(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, 2, times.Get(), 0);
    }
    double Ms() // after the list ran
    {
        UINT64* stamps = nullptr;
        Check(times->Map(0, nullptr, reinterpret_cast<void**>(&stamps)), "Map");
        const double ms = static_cast<double>(stamps[1] - stamps[0]) * 1000.0 / static_cast<double>(frequency);
        times->Unmap(0, nullptr);
        return ms;
    }
};

// Which DLSS DLL the driver took: the one given, or one of its own.
std::string LoadedDlss()
{
    HMODULE modules[1024];
    DWORD bytes = 0;
    if (!EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &bytes))
        return "?";
    for (DWORD i = 0; i < bytes / sizeof(HMODULE) && i < 1024; ++i)
    {
        char path[MAX_PATH] {};
        GetModuleFileNameA(modules[i], path, MAX_PATH);
        std::string low = path;
        std::transform(low.begin(), low.end(), low.begin(), [](char c) { return static_cast<char>(tolower(static_cast<unsigned char>(c))); });
        if (low.find("nvngx_dlss.") != std::string::npos || (low.find("\\nvidia\\ngx\\") != std::string::npos && low.find("dlss") != std::string::npos))
            return path;
    }
    return "not found among the modules";
}
} // namespace

int RunUpscale(int argc, char** argv)
{
    const std::string method = argv[4];
    const uint32_t outWidth = static_cast<uint32_t>(atoi(argv[5])), outHeight = static_cast<uint32_t>(atoi(argv[6]));
    int start = 0, frames = 1 << 30, warm = 16;
    float strength = 0.4f, mvScale = 1.0f; // 0.4: OptiScaler's default Sharpness
    bool crisp = false, debug = false;
    const std::wstring folder = ExeFolder();
    std::wstring dlssFolder = folder + L"\\dlss", model = folder + L"\\ai\\ArtCNN_C4F16_DN.onnx";
    for (int i = 7; i < argc; ++i)
    {
        const std::string a = argv[i];
        const auto value = [&](const char* key) { return a.rfind(key, 0) == 0 ? a.c_str() + strlen(key) : nullptr; };
        if (a == "debug") debug = true;
        else if (a == "crisp") crisp = true;
        else if (const char* v = value("start=")) start = std::max(0, atoi(v));
        else if (const char* w = value("frames=")) frames = std::max(1, atoi(w));
        else if (const char* x = value("warm=")) warm = std::max(0, atoi(x));
        else if (const char* y = value("strength=")) strength = static_cast<float>(atof(y));
        else if (const char* z = value("mvscale=")) mvScale = static_cast<float>(atof(z));
        else if (const char* d = value("dlss=")) dlssFolder.assign(d, d + strlen(d));
        else if (const char* m = value("model=")) model.assign(m, m + strlen(m));
        else throw std::runtime_error("unknown option " + a);
    }
    if (method != "plain" && method != "baba" && method != "opti" && method != "ai" && method != "rtx" && method != "dlss")
        throw std::runtime_error("the method is plain, baba, opti, ai, rtx or dlss");
    if (outWidth == 0 || outHeight == 0 || outWidth > 8192 || outHeight > 8192)
        throw std::runtime_error("unsupported output size");

    Gpu gpu(debug);
    VideoReader decoder(gpu, argv[2]);
    YuvToRgb convert(gpu);
    Stamps stamps(gpu);
    const bool keep = strcmp(argv[3], "-") != 0;
    std::ofstream file;
    if (keep)
        file.open(argv[3], std::ios::binary);
    if (!file)
        throw std::runtime_error("cannot write the output file");

    std::unique_ptr<Resample> resample;
    std::unique_ptr<Sharpen> sharpen;
    std::unique_ptr<AiUpscale> ai;
    std::unique_ptr<RtxVideo> rtx;
    std::unique_ptr<Motion> motion;
    std::unique_ptr<Dlss> dlss;
    ComPtr<ID3D12Resource> rgb;
    Picture p;
    std::vector<double> gpuMs, motionMs, rtxWallMs;
    double extensionSum = 0;
    int extensionMax = 0, done = 0, cuts = 0;
    uint32_t width = 0, height = 0;
    for (int n = 0; done < frames && decoder.Next(p); ++n)
    {
        if (n < start - warm)
            continue;
        if (width == 0)
        {
            width = p.width;
            height = p.height;
            if (outWidth < width || outHeight < height)
                throw std::runtime_error("the output is smaller than the clip: this only enlarges");
            rgb = gpu.Texture(width, height, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            if (method == "rtx")
                rtx = std::make_unique<RtxVideo>(gpu, width, height, outWidth, outHeight, debug);
            else if (method == "dlss")
            {
                motion = std::make_unique<Motion>(gpu, width, height, DXGI_FORMAT_R8G8B8A8_UNORM, false);
                dlss = std::make_unique<Dlss>(gpu, dlssFolder, width, height, outWidth, outHeight, mvScale);
            }
            else if (method == "ai")
            {
                const double a = Now();
                ai = std::make_unique<AiUpscale>(gpu, model, width, height, outWidth, outHeight);
                printf("AI upscale made in %.0f ms\n", Now() - a);
            }
            else
            {
                resample = std::make_unique<Resample>(gpu, width, height, outWidth, outHeight);
                if (method != "plain")
                    sharpen = std::make_unique<Sharpen>(gpu, folder + L"\\sharpen",
                                                        method == "baba" ? Sharpen::Kind::Baba
                                                        : crisp          ? Sharpen::Kind::OptiCrisp
                                                                         : Sharpen::Kind::OptiNatural,
                                                        outWidth, outHeight, strength);
            }
        }
        if (p.width != width || p.height != height)
            throw std::runtime_error("the picture's size changed");
        if (p.color.pq || p.color.bits > 8)
            throw std::runtime_error("only 8-bit SDR video here");
        const bool write = n >= start;
        Image image;
        if (rtx)
        {
            RtxVideo::Result r = rtx->Next(p);
            gpuMs.push_back(r.gpuMs);
            rtxWallMs.push_back(r.wallMs);
            if (write)
            {
                double sum = 0;
                for (size_t i = 0; i < r.enhanced.pixels.size(); ++i)
                {
                    const int d = std::abs(int(r.enhanced.pixels[i]) - int(r.plain.pixels[i]));
                    sum += d;
                    extensionMax = std::max(extensionMax, d);
                }
                extensionSum += sum / (static_cast<double>(r.enhanced.pixels.size()) * 0.75); // alpha is the same
                image = std::move(r.enhanced);
            }
        }
        else
        {
            convert.Record(gpu.Begin(), p, rgb.Get());
            gpu.Run();
            ID3D12Resource* out = nullptr;
            Motion::Result m {};
            if (dlss)
            {
                const double a = Now();
                m = motion->Next(rgb.Get());
                motionMs.push_back(Now() - a);
                cuts += m.cut;
            }
            ID3D12GraphicsCommandList* list = gpu.Begin();
            stamps.Begin(list);
            if (dlss)
                out = dlss->Record(list, rgb.Get(), m.motion, m.cut);
            else if (ai)
                out = ai->Record(list, rgb.Get());
            else
            {
                out = resample->Record(list, rgb.Get());
                if (sharpen)
                    out = sharpen->Record(list, out);
            }
            stamps.End(list);
            gpu.Run();
            gpuMs.push_back(stamps.Ms());
            if (write && keep)
                image = gpu.Read(out);
        }
        if (!write)
            continue;
        if (keep)
            file.write(reinterpret_cast<const char*>(image.pixels.data()), static_cast<std::streamsize>(image.pixels.size()));
        ++done;
    }
    if (done == 0)
        throw std::runtime_error("no picture to work on");
    const uint64_t errors = gpu.DebugErrors() + (rtx ? rtx->DebugErrors() : 0);
    printf("%s%s: %ux%u -> %ux%u, %d pictures written, debug errors %llu\n", method.c_str(), crisp ? " crisp" : "", width, height, outWidth,
           outHeight, done, static_cast<unsigned long long>(errors));
    if (rtx)
    {
        printf("wall %.2f ms from submit to done (median per picture); D3D11 timestamps %.3f ms (0 = the blit is not on their engine)\n",
               Median(rtxWallMs, 2), Median(gpuMs, 2));
        printf("switching the extension on returned %s\nagainst the same blit without it: mean difference %.3f, largest %d (of 255): %s\n",
               Hex(static_cast<int>(rtx->ExtensionResult())).c_str(), extensionSum / done, extensionMax,
               extensionMax > 0 ? "the extension changes the picture" : "NO DIFFERENCE, the driver ignored it");
    }
    else if (dlss)
    {
        printf("DLSS GPU %.2f ms (D3D12 timestamps), Optical F5Low %.2f ms wall (median per picture), %d resets\n", Median(gpuMs, 2),
               Median(motionMs, 2), cuts);
        printf("DLSS module: %s\n", LoadedDlss().c_str());
    }
    else
        printf("GPU %.2f ms (D3D12 timestamps, median per picture)\n", Median(gpuMs, 2));
    return errors == 0 && file ? 0 : 1;
}
