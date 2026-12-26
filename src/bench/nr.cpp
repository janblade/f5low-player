// f5bench nr <clip> <out.rgba> <engine> [model=100] [intensity=1] [preset=0] [start=0] [frames=all] [debug]
// Neural Rendering on every source picture, motion from Optical F5Low; writes the results raw (RGBA, 8 bit) and reports
// times, memory and how far they are from the input. engine: nvidia, port, or the path of a nvngx.dll_dlssnr.dll.
#include "bench.h"
#include "fg/Motion.h"
#include "media/YuvToRgb.h"
#include "nr/NeuralRendering.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwctype>
#include <fstream>
#include <sstream>

#include <psapi.h>

namespace
{
// Video memory this process uses on the device's adapter, MB.
double VideoMemory(Gpu& gpu)
{
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter3> adapter;
    Check(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "CreateDXGIFactory2");
    Check(factory->EnumAdapterByLuid(gpu.Device()->GetAdapterLuid(), IID_PPV_ARGS(&adapter)), "finding the GPU");
    DXGI_QUERY_VIDEO_MEMORY_INFO info {};
    Check(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info), "QueryVideoMemoryInfo");
    return static_cast<double>(info.CurrentUsage) / (1024 * 1024);
}

// Loaded modules from NVIDIA: the driver's own D3D files, and anything else that carries the name.
std::string NvidiaModules()
{
    HMODULE modules[1024];
    DWORD bytes = 0;
    if (!EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &bytes))
        return "?";
    std::string list;
    for (DWORD i = 0; i < bytes / sizeof(HMODULE) && i < 1024; ++i)
    {
        wchar_t path[MAX_PATH] {};
        GetModuleFileNameW(modules[i], path, MAX_PATH);
        std::wstring low(path);
        std::transform(low.begin(), low.end(), low.begin(), towlower);
        const std::wstring name = low.substr(low.find_last_of(L'\\') + 1);
        if (name.rfind(L"nv", 0) != 0 && name.rfind(L"_nv", 0) != 0 && low.find(L"\\nv_") == std::wstring::npos)
            continue;
        for (const wchar_t c : name)
            list += static_cast<char>(c);
        list += " ";
    }
    return list;
}

// Those of now that were not in before: what Neural Rendering itself brought in.
std::string Added(const std::string& before, const std::string& now)
{
    std::istringstream words(now);
    std::string added;
    for (std::string word; words >> word;)
        if ((" " + before).find(" " + word + " ") == std::string::npos)
            added += word + " ";
    return added.empty() ? "none" : added;
}
} // namespace

int RunNr(int argc, char** argv)
{
    NrSettings settings;
    int start = 0, frames = 1 << 30;
    bool debug = false;
    for (int i = 5; i < argc; ++i)
    {
        const std::string a = argv[i];
        const auto value = [&](const char* key) { return a.rfind(key, 0) == 0 ? a.c_str() + strlen(key) : nullptr; };
        if (a == "debug") debug = true;
        else if (const char* v = value("model=")) settings.model = static_cast<float>(atof(v) / 100);
        else if (const char* w = value("intensity=")) settings.intensity = static_cast<float>(atof(w));
        else if (const char* x = value("preset=")) settings.preset = atoi(x);
        else if (const char* y = value("start=")) start = std::max(0, atoi(y));
        else if (const char* z = value("frames=")) frames = std::max(1, atoi(z));
        else throw std::runtime_error("unknown option " + a);
    }
    const std::wstring folder = ExeFolder() + L"\\nr\\";
    const std::string name = argv[4];
    const std::wstring engine = name == "nvidia" ? folder + L"forwarder\\nvngx.dll_dlssnr.dll"
                                : name == "port" ? folder + L"port\\nvngx.dll_dlssnr.dll"
                                                 : std::wstring(name.begin(), name.end());

    Gpu gpu(debug);
    VideoReader decoder(gpu, argv[2]);
    YuvToRgb convert(gpu);
    std::ofstream file(argv[3], std::ios::binary);
    if (!file)
        throw std::runtime_error("cannot write the output file");

    ComPtr<ID3D12QueryHeap> queries;
    const D3D12_QUERY_HEAP_DESC queryDesc { D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 2, 0 };
    Check(gpu.Device()->CreateQueryHeap(&queryDesc, IID_PPV_ARGS(&queries)), "CreateQueryHeap");
    ComPtr<ID3D12Resource> times = gpu.Buffer(16, D3D12_HEAP_TYPE_READBACK);
    UINT64 frequency = 0;
    Check(gpu.Queue()->GetTimestampFrequency(&frequency), "GetTimestampFrequency");

    std::unique_ptr<Motion> motion;
    std::unique_ptr<NeuralRendering> nr;
    ComPtr<ID3D12Resource> rgb;
    Picture p;
    std::vector<double> gpuMs, wallMs;
    double memoryBefore = 0, memoryAfter = 0, createMs = 0, error = 0, mean = 0, black = 0;
    int done = 0, cuts = 0;
    std::string modulesBefore;
    for (int n = 0; done < frames && decoder.Next(p); ++n)
    {
        if (n < start)
            continue;
        if (!nr)
        {
            if (p.color.pq)
                throw std::runtime_error("Neural Rendering takes SDR video only: HDR10 is not supported yet");
            settings.width = p.width;
            settings.height = p.height;
            rgb = gpu.Texture(p.width, p.height, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            motion = std::make_unique<Motion>(gpu, p.width, p.height, DXGI_FORMAT_R8G8B8A8_UNORM, false);
            memoryBefore = VideoMemory(gpu);
            modulesBefore = NvidiaModules();
            const double a = Now();
            nr = std::make_unique<NeuralRendering>(gpu, engine, folder + L"model\\nvngx_dlssnr.dll", settings);
            createMs = Now() - a;
        }
        convert.Record(gpu.Begin(), p, rgb.Get());
        gpu.Run();
        const Motion::Result m = motion->Next(rgb.Get());
        cuts += m.cut;

        const double a = Now();
        ID3D12GraphicsCommandList* list = gpu.Begin();
        list->EndQuery(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0);
        ID3D12Resource* out = nr->Record(list, rgb.Get(), m.motion, m.cut);
        list->EndQuery(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 1);
        list->ResolveQueryData(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, 2, times.Get(), 0);
        gpu.Run();
        wallMs.push_back(Now() - a);
        const UINT64* stamps = nullptr;
        Check(times->Map(0, nullptr, reinterpret_cast<void**>(const_cast<UINT64**>(&stamps))), "Map");
        gpuMs.push_back(static_cast<double>(stamps[1] - stamps[0]) * 1000.0 / static_cast<double>(frequency));
        times->Unmap(0, nullptr);
        memoryAfter = std::max(memoryAfter, VideoMemory(gpu));

        const Image in = gpu.Read(rgb.Get()), made = gpu.Read(out);
        double squares = 0, sum = 0, dark = 0;
        for (size_t i = 0; i < made.pixels.size(); i += 4)
        {
            int light = 0;
            for (size_t c = 0; c < 3; ++c)
            {
                const double d = static_cast<double>(made.pixels[i + c]) - in.pixels[i + c];
                squares += d * d;
                light += made.pixels[i + c];
            }
            sum += light / 3.0;
            dark += light < 6;
        }
        const double pixels = static_cast<double>(made.pixels.size() / 4);
        error += squares / (pixels * 3);
        mean += sum / pixels;
        black += dark / pixels;
        file.write(reinterpret_cast<const char*>(made.pixels.data()), static_cast<std::streamsize>(made.pixels.size()));
        ++done;
    }
    if (done == 0)
        throw std::runtime_error("no picture to work on");
    error /= done;
    const uint64_t errors = gpu.DebugErrors();
    printf("engine: %s\n%ux%u, model %ux%u, intensity %.2f%s, %d frames, %d cuts, created in %.0f ms\n",
           nr->IsPort() ? "vendor-neutral port (intensity and preset are ignored; see nr_port.ini)" : "NVIDIA model through our forwarder",
           p.width, p.height, nr->ModelWidth(), nr->ModelHeight(), settings.intensity, nr->IsPort() ? " (ignored)" : "", done, cuts, createMs);
    printf("Neural Rendering per source frame (median): GPU %.2f ms, wall %.2f ms; video memory +%.0f MB\n", Median(gpuMs, 2), Median(wallMs, 2),
           memoryAfter - memoryBefore);
    printf("against the input: PSNR %.2f dB, mean level %.1f, black pixels %.2f %%; debug errors %llu\n",
           error > 0 ? 10 * std::log10(255.0 * 255.0 / error) : 99.0, mean / done, 100 * black / done, static_cast<unsigned long long>(errors));
    const std::string modules = NvidiaModules();
    printf("NVIDIA modules in the process: %s\nof these, loaded by Neural Rendering: %s\n", modules.c_str(), Added(modulesBefore, modules).c_str());
    return errors == 0 && file ? 0 : 1;
}
