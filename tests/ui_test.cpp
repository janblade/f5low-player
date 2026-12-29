// The player's controls, without a window.
//   ui_test shots <folder> [background.png]   every state at every size, as PNG
//   ui_test input                             mouse and keys in, commands out
//   ui_test debug                             1000 frames in flight with resizes, under the D3D12 debug layer
//   ui_test bench                             CPU and GPU time per frame at 2560x1440 with the panel open
#include "player/Logic.h"
#include "ui/Text.h"
#include "ui/Ui.h"

#include <wincodec.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <set>

namespace fs = std::filesystem;

namespace
{
int failures = 0;
std::vector<std::string> messages;

void Expect(bool ok, const std::string& what)
{
    if (ok)
        return;
    ++failures;
    printf("FAIL %s\n", what.c_str());
}

fs::path ExeFolder()
{
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    return fs::path(path).parent_path();
}

std::unique_ptr<Ui> MakeUi(Gpu& gpu)
{
    return std::make_unique<Ui>(gpu.Device(), DXGI_FORMAT_R8G8B8A8_UNORM, ExeFolder() / "ui", [](const std::string& m) {
        messages.push_back(m);
        printf("%s\n", m.c_str());
    }, [] { return std::string("pasted"); });
}

Image Picture(uint32_t w, uint32_t h)
{
    Image image;
    image.width = w;
    image.height = h;
    image.format = DXGI_FORMAT_R8G8B8A8_UNORM;
    image.pixels.resize(size_t(w) * h * 4);
    return image;
}

std::shared_ptr<const Image> Thumbnail(int kind)
{
    auto image = std::make_shared<Image>(Picture(320, 180));
    const int sky[4][3] = { { 47, 100, 112 }, { 242, 185, 166 }, { 124, 196, 221 }, { 236, 220, 195 } };
    const int ground[4][3] = { { 16, 28, 34 }, { 51, 41, 77 }, { 95, 143, 78 }, { 168, 106, 66 } };
    for (int y = 0; y < 180; ++y)
        for (int x = 0; x < 320; ++x)
        {
            const bool low = y > 110 + 14 * std::sin((x + kind * 70) / 43.0);
            const bool sun = std::hypot(x - 100 - kind * 40, y - 70) < 22;
            uint8_t* p = image->pixels.data() + (size_t(y) * 320 + x) * 4;
            for (int c = 0; c < 3; ++c)
                p[c] = static_cast<uint8_t>(low ? ground[kind % 4][c] : sun ? 255 - c * 25 : sky[kind % 4][c]);
            p[3] = 255;
        }
    return image;
}

UiState Sample() // the mockup's example
{
    UiState s;
    s.open = true;
    s.paused = true;
    s.title = "Harbour Light";
    s.detail = "Sample film, 1080p, 24 fps";
    s.position = 2536;
    s.duration = 6138;
    s.buffered = 3300;
    s.audioTracks = { "English, 5.1", "Commentary, stereo" };
    s.subtitleTracks = { "English", "Deutsch", "Lietuvi\xc5\xb3" };
    s.subtitleTrack = 0;
    s.generators = { { "XeFG Tensor", 6, "" }, { "FSR", 2, "" }, { "Intel XeFG", 6, "" }, { "DLSS-G", 6, "" } };
    s.multiplier = 6;
    s.sourceFps = 24;
    s.screenHz = 144;
    s.neural = true;
    s.videoHeight = 1080;
    s.shownHeight = 1440;
    s.shownSize = 1;
    s.sharpened = true;
    return s;
}

UiState Home(bool recent)
{
    UiState s = Sample();
    s.open = false;
    if (recent)
        s.recent = { { "a", "Harbour Light", "1 h left, plays at 144 fps", 0.41f, Thumbnail(0) },
                     { "b", "Paper Mountains, episode 4", "7 min left, plays at 120 fps", 0.72f, Thumbnail(1) },
                     { "c", "Sunday lap, onboard", "14 min left, plays at 120 fps", 0.18f, Thumbnail(2) },
                     { "d", "Noodles in ten minutes <draft> & \"notes\" with a very long name that has to be cut", "5 min left", 0.55f, nullptr } };
    return s;
}

UiState On(player::SourceId source, player::Tab tab, bool recent = false)
{
    UiState s = Home(recent);
    s.source = source;
    s.tab = tab;
    return s;
}

std::shared_ptr<const Image> Poster(int kind) // upright
{
    auto image = std::make_shared<Image>(Picture(200, 300));
    for (int y = 0; y < 300; ++y)
        for (int x = 0; x < 200; ++x)
        {
            uint8_t* p = image->pixels.data() + (size_t(y) * 200 + x) * 4;
            const bool ring = std::abs(std::hypot(x - 100, y - 110) - 50 - kind % 3 * 8) < 6;
            p[0] = static_cast<uint8_t>(ring ? 240 : 40 + kind * 37 % 120), p[1] = static_cast<uint8_t>(ring ? 230 : 50 + y / 4), p[2] = static_cast<uint8_t>(ring ? 210 : 70 + kind * 53 % 130), p[3] = 255;
        }
    return image;
}

UiState Crunchyroll(player::Tab tab, bool in)
{
    UiState s = On(player::SourceCrunchyroll, tab);
    s.accountOffered = s.recentFixed = true;
    s.recent.clear();
    if (!in)
        return s;
    s.connected = true, s.accountName = "Moonjar";
    s.recentNote = "This list comes from your Crunchyroll account.";
    s.recent = { { "https://www.crunchyroll.com/watch/GEP4", "Lantern Courier", "S1 E4 \xC2\xB7 9 min left", 0.62f, Thumbnail(0) }, { "https://www.crunchyroll.com/watch/GEP5", "Tidewater Kitchen", "S2 E11 \xC2\xB7 Watched", 1, Thumbnail(1) },
                 { "https://www.crunchyroll.com/watch/GEP6", "A show with a very long name that has to be cut somewhere <b>", "E3 \xC2\xB7 24 min", 0, Thumbnail(2) }, { "https://www.crunchyroll.com/watch/GEP7", "No picture", "", -1, nullptr },
                 { "https://www.crunchyroll.com/watch/GEP8", "Night Bus", "S1 E1 \xC2\xB7 20 min left", 0.1f, Thumbnail(3) } };
    s.onAir.done = true;
    const char* const shows[] = { "Lantern Courier", "Tidewater Kitchen", "The Clockmaker's Cat", "A show with a very long name that has to be cut", "Night Bus", "Paper Kites", "Second Snow", "Iron Orchard", "Low Tide", "Glass Harbour", "Ember", "Last Row" };
    s.onAir.rows = { { "Watchlist", "", "", nullptr, "w", true }, { "All shows", "", "", nullptr, "bp.0.", true } };
    for (const bool large : { true, false })
        s.onAir.rows.push_back({ shows[large ? 7 : 4], "TV-14 \xC2\xB7 Sub | Dub \xC2\xB7 Action, Drama, Fantasy", "", Thumbnail(large ? 4 : 1), large ? "vh.1" : "vf.1", true, false,
                                 "An orchard of iron trees bears fruit once in a hundred years, and the family that tends it has forgotten what for. This autumn the first bud opens." });
    for (int k = 0; k < 4; ++k)
        s.onAir.rows.insert(s.onAir.rows.begin() + 3 + k, { s.recent[k].title, s.recent[k].detail, "", s.recent[k].thumbnail, s.recent[k].path, false, false, "", s.recent[k].progress });
    for (int part = 0; part < 3; ++part)
        for (int k = 0; k < 12; ++k)
            s.onAir.rows.push_back({ shows[(k + part * 5) % 12], "", "", k == 6 ? nullptr : k == 2 && part == 0 ? Thumbnail(k) : Poster(k + part * 5), "v" + std::to_string(part) + "." + std::to_string(k), true });
    s.onAir.sections = { { player::AsChips, "", "", "", 2 }, { player::AsHero, "", "", "", 1 }, { player::AsPosters, "Continue Watching", "", "", 4 }, { player::AsFeature, "", "", "", 1 },
                         { player::AsTall, "Your Watchlist", "", "", 12 }, { player::AsTall, "New this week", "", "", 12 }, { player::AsTall, "Popular", "", "", 12 } };
    return s;
}

UiList AllShows() // the orders, the categories, the shows
{
    UiList list;
    list.done = true;
    for (const char* order : { "Most popular", "Newly added", "A to Z" })
        list.rows.push_back({ order, "", "", nullptr, order[0] == 'M' ? "bp.0." : order[0] == 'N' ? "bn.0." : "ba.0.", true });
    for (const char* kind : { "Every category", "Action", "Adventure", "Comedy", "Drama", "Fantasy", "Music", "Romance", "Sci-fi", "Seinen", "Shojo", "Shonen", "Slice of life", "Sports", "Supernatural", "Thriller" })
        list.rows.push_back({ kind, "", "", nullptr, "bp.0." + std::string(kind), true });
    list.rows[0].here = list.rows[3].here = true;
    for (int k = 0; k < 40; ++k)
        list.rows.push_back({ "Show " + std::to_string(k + 1), "", "", Poster(k), "vs." + std::to_string(k), true });
    list.sections = { { player::AsChips, "", "", "", 3 }, { player::AsChips, "", "", "", 16 }, { player::AsTallGrid, "", "", "", 40 } };
    return list;
}

UiList Show()
{
    UiList list;
    list.done = list.about = true;
    list.line = "Season one, 12 episodes", list.picture = Poster(1);
    list.text = "A courier carries lanterns from town to town, and what people ask her to take along is never only light. In the second winter the road over the pass closes, and she stays with the keeper of an "
                "old clock tower who has not spoken to anybody for a year. What the two of them find in it changes the way the valley counts its days, and nobody but them knows why it had to be so, or what it costs.";
    for (int k = 1; k <= 12; ++k)
        list.rows.push_back({ std::to_string(k) + ". " + (k == 4 ? "The clock tower route, and a name that is so long that it is cut at the end of the row" : "The road"), "24 min", "", k == 3 ? nullptr : Thumbnail(k), "https://www.crunchyroll.com/watch/GEP" + std::to_string(k) });
    list.sections = { { player::AsPictureList, "", "", "", 12 } };
    return list;
}

UiState Folders()
{
    UiState s = On(player::SourceLocal, player::TabBrowse);
    s.addOn = "Link add-on 2026.12.20 (yt-dlp and Deno)";
    s.folders = { { "D:\\Films\\Harbour", "14 videos", "", nullptr, "D:\\Films\\Harbour" },
                  { "E:\\Recordings\\2026\\A folder with a very long name\\and one more inside it <b>&amp;</b>\\that has to be cut", "203 videos", "", nullptr, "E:\\long" },
                  { "\\\\attic\\video", "", "", nullptr, "\\\\attic\\video" } };
    return s;
}

UiState InFolder()
{
    UiState s = Folders();
    s.folder = s.folders[0].link;
    s.files.done = true;
    for (int k = 1; k <= 14; ++k)
        s.files.rows.push_back({ "Harbour Light, part " + std::to_string(k) + (k == 3 ? " <i>&lt;</i> with a very long name that somebody gave it because nobody stopped them from doing so.mkv" : ".mkv"), "", "",
                                 nullptr, "file " + std::to_string(k) });
    return s;
}

UiList Videos(int count, bool channels)
{
    static const char* const names[] = { "Glazing a moon jar, start to finish", "Why my kiln shelves keep cracking", "A week at the wood kiln: firing, waiting, opening, and everything that went wrong in between",
                                         "Trimming feet: three ways", "Studio tour 2026", "Mixing a celadon from scratch" };
    UiList list;
    list.done = true;
    for (int k = 0; k < count; ++k)
        list.rows.push_back({ names[k % 6], channels ? "Kiln & Compass" : "", k == 4 ? "LIVE" : "18:4" + std::to_string(k % 10), k % 5 == 3 ? nullptr : Thumbnail(k), "", false, k == 4 });
    return list;
}

UiState AtEnd(bool link)
{
    UiState s = Sample();
    s.ended = true;
    s.position = s.duration;
    s.recent = Home(true).recent;
    if (link)
        s.channel = "Kiln & Compass", s.more = Videos(20, false);
    return s;
}

// A render target the UI draws on, several frames in flight as a swap chain has them.
class Screen
{
  public:
    static constexpr int Frames = 3;
    Screen(Gpu& g) : gpu(g)
    {
        D3D12_DESCRIPTOR_HEAP_DESC heap { D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1 };
        Check(gpu.Device()->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&rtv)), "RTV heap");
        for (auto& a : allocators)
            Check(gpu.Device()->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&a)), "allocator");
        Check(gpu.Device()->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators[0].Get(), nullptr, IID_PPV_ARGS(&list)), "list");
        Check(list->Close(), "Close");
        Check(gpu.Device()->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "fence");
        event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        D3D12_QUERY_HEAP_DESC queries { D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 2 };
        Check(gpu.Device()->CreateQueryHeap(&queries, IID_PPV_ARGS(&stamps)), "queries");
        stampBuffer = gpu.Buffer(16, D3D12_HEAP_TYPE_READBACK);
    }
    ~Screen()
    {
        Wait(value);
        CloseHandle(event);
    }

    void Wait(uint64_t v)
    {
        if (fence->GetCompletedValue() < v)
        {
            Check(fence->SetEventOnCompletion(v, event), "SetEventOnCompletion");
            Expect(WaitForSingleObject(event, 10000) == WAIT_OBJECT_0, "the GPU finishes");
        }
    }

    void Resize(uint32_t w, uint32_t h, const Image* behind)
    {
        Wait(value);
        width = w;
        height = h;
        target = gpu.Texture(w, h, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        gpu.Device()->CreateRenderTargetView(target.Get(), nullptr, rtv->GetCPUDescriptorHandleForHeapStart());
        background.Reset();
        if (behind) // the video: fill the screen, centred
        {
            Image fit = Picture(w, h);
            const double scale = (std::max)(double(w) / behind->width, double(h) / behind->height);
            for (uint32_t y = 0; y < h; ++y)
                for (uint32_t x = 0; x < w; ++x)
                {
                    const auto from = [&](uint32_t at, uint32_t size, uint32_t full) {
                        return static_cast<uint32_t>(std::clamp((at + 0.5 - size / 2.0) / scale + full / 2.0, 0.0, full - 1.0));
                    };
                    memcpy(&fit.pixels[(size_t(y) * w + x) * 4],
                           &behind->pixels[(size_t(from(y, h, behind->height)) * behind->width + from(x, w, behind->width)) * 4], 4);
                }
            background = gpu.Texture(w, h, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE);
            gpu.Write(background.Get(), fit);
        }
    }

    // One frame: the video (or black) and the controls over it. gpuMs: the controls' GPU time (waits).
    void Draw(Ui& ui, double* gpuMs = nullptr, double* recordMs = nullptr)
    {
        const int slot = static_cast<int>(value % Frames);
        Wait(value >= Frames ? value - Frames + 1 : 0);
        Check(allocators[slot]->Reset(), "allocator Reset");
        Check(list->Reset(allocators[slot].Get(), nullptr), "list Reset");
        const D3D12_CPU_DESCRIPTOR_HANDLE view = rtv->GetCPUDescriptorHandleForHeapStart();
        if (background)
        {
            Gpu::Barrier(list.Get(), target.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
            list->CopyResource(target.Get(), background.Get());
            Gpu::Barrier(list.Get(), target.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_RENDER_TARGET);
        }
        else
        {
            Gpu::Barrier(list.Get(), target.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);
            const float black[4] = { 0, 0, 0, 1 };
            list->ClearRenderTargetView(view, black, 0, nullptr);
        }
        list->EndQuery(stamps.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0);
        const auto start = std::chrono::steady_clock::now();
        ui.Render(list.Get(), view, value + 1, fence->GetCompletedValue());
        if (recordMs)
            *recordMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        list->EndQuery(stamps.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 1);
        list->ResolveQueryData(stamps.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, 2, stampBuffer.Get(), 0);
        Gpu::Barrier(list.Get(), target.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON);
        Check(list->Close(), "Close");
        ID3D12CommandList* lists[] = { list.Get() };
        gpu.Queue()->ExecuteCommandLists(1, lists);
        Check(gpu.Queue()->Signal(fence.Get(), ++value), "Signal");
        if (gpuMs)
        {
            Wait(value);
            uint64_t* t = nullptr;
            uint64_t frequency = 0;
            Check(stampBuffer->Map(0, nullptr, reinterpret_cast<void**>(&t)), "Map");
            gpu.Queue()->GetTimestampFrequency(&frequency);
            *gpuMs = (t[1] - t[0]) * 1000.0 / frequency;
            stampBuffer->Unmap(0, nullptr);
        }
    }

    Image Read()
    {
        Wait(value);
        return gpu.Read(target.Get());
    }

    Gpu& gpu;
    uint32_t width = 0, height = 0;
    ComPtr<ID3D12Resource> target, background, stampBuffer;
    ComPtr<ID3D12DescriptorHeap> rtv;
    ComPtr<ID3D12CommandAllocator> allocators[Frames];
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12QueryHeap> stamps;
    HANDLE event = nullptr;
    uint64_t value = 0;
};

ComPtr<IWICImagingFactory> Wic()
{
    ComPtr<IWICImagingFactory> factory;
    Check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)), "WIC");
    return factory;
}

Image LoadPng(const fs::path& path)
{
    auto wic = Wic();
    ComPtr<IWICBitmapDecoder> decoder;
    Check(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder), "opening the picture");
    ComPtr<IWICBitmapFrameDecode> frame;
    Check(decoder->GetFrame(0, &frame), "GetFrame");
    ComPtr<IWICFormatConverter> rgba;
    Check(wic->CreateFormatConverter(&rgba), "converter");
    Check(rgba->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom), "convert");
    UINT w = 0, h = 0;
    rgba->GetSize(&w, &h);
    Image image = Picture(w, h);
    Check(rgba->CopyPixels(nullptr, w * 4, static_cast<UINT>(image.pixels.size()), image.pixels.data()), "CopyPixels");
    return image;
}

void SavePng(const fs::path& path, Image image)
{
    for (size_t i = 0; i < image.pixels.size(); i += 4)
    {
        std::swap(image.pixels[i], image.pixels[i + 2]); // WIC's PNG writer takes BGRA
        image.pixels[i + 3] = 255;
    }
    auto wic = Wic();
    ComPtr<IWICStream> stream;
    Check(wic->CreateStream(&stream), "stream");
    Check(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE), "writing the picture");
    ComPtr<IWICBitmapEncoder> encoder;
    Check(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder), "encoder");
    Check(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache), "encoder");
    ComPtr<IWICBitmapFrameEncode> frame;
    Check(encoder->CreateNewFrame(&frame, nullptr), "frame");
    Check(frame->Initialize(nullptr), "frame");
    Check(frame->SetSize(image.width, image.height), "size");
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    Check(frame->SetPixelFormat(&format), "format");
    Check(frame->WritePixels(image.height, image.width * 4, static_cast<UINT>(image.pixels.size()), image.pixels.data()), "pixels");
    Check(frame->Commit(), "Commit");
    Check(encoder->Commit(), "Commit");
}

UiList As(UiList list, int as, const char* head = "", const char* hint = "", const char* none = "")
{
    list.done = true;
    list.sections = { { as, head, hint, none, list.rows.size() } };
    return list;
}

void Shots(Gpu& gpu, const fs::path& folder, const Image* behind)
{
    struct State
    {
        const char* name;
        UiState state;
        std::vector<int> keys;
        double wait = 1;
    };
    UiState playing = Sample();
    playing.paused = false;
    UiState limited = Sample();
    limited.generators = { { "XeFG Tensor", 6, "Needs an NVIDIA RTX card" }, { "FSR", 2, "" }, { "Intel XeFG", 6, "", "Closed the player last time. Click to try again" } };
    limited.generator = 1;
    limited.multiplier = 2;
    limited.generationProblem = "it stopped answering. Close the player and open it again";
    limited.neural = false;
    limited.sharpenFailed = true;
    limited.upscale = 1;
    limited.aiProblem = "Too slow on this computer for this video";
    limited.neuralUnavailable = "Needs an NVIDIA RTX card";
    UiState slowed = Sample();
    slowed.multiplier = 6;
    slowed.slowedTo = 4;
    slowed.sharpen = 0;
    slowed.videoHeight = slowed.shownHeight = 1440;
    slowed.shownSize = 0;
    UiState none = Sample();
    none.generators = { { "XeFG Tensor", 6, "Needs an NVIDIA RTX card" }, { "Intel XeFG", 6, "", "Too slow on this computer for this video. Click to try again" },
                        { "FSR", 2, "AMD's files for it are not installed" } };
    none.noGenerator = true;
    none.generator = 0;
    none.multiplier = 1;
    UiState error = Sample();
    error.error = "The file ends early or is damaged.";
    UiState loading = Sample();
    loading.paused = false;
    loading.buffering = true;
    UiState live = playing;
    live.live = true;
    live.duration = 0;
    live.title = "christmas radio \xF0\x9F\x8E\x84 to relax \xE2\x9D\xA4\xEF\xB8\x8F \xF0\x9F\xA5\xB3 now";
    live.detail = "720p, 30 fps";
    live.qualities = { "720p", "480p" };
    live.quality = 0;
    UiState moving = Home(true);
    moving.animate = true;
    UiState resting = Home(true);
    resting.still = true;
    UiState first = On(player::SourceLocal, player::TabBrowse);
    UiState refusedLink = Folders();
    refusedLink.linkProblem = "This does not look like a link to a video. Copy it from the browser's address bar.";
    refusedLink.siteNote = "Dailymotion opened in your browser. Copy a video's link there and come back.";
    UiState emptyFolder = InFolder();
    emptyFolder.files.rows.clear();
    UiState goneFolder = emptyFolder;
    goneFolder.files.error = "This folder cannot be read. It may have been moved or its drive is not connected.";
    UiState clearing = Home(true);
    clearing.cardHead = text::ClearHead, clearing.cardHead.replace(clearing.cardHead.find("{source}"), 8, text::SourceNames[0]), clearing.cardText = text::ClearText, clearing.cardYes = text::Clear, clearing.cardNo = "Cancel";
    UiState youtube = On(player::SourceYouTube, player::TabBrowse);
    UiState youtubeResults = youtube;
    youtubeResults.found = As(Videos(20, true), player::AsGrid);
    for (const char* name : { "Kiln & Compass", "Old Iron Workshop", "Quiet Clay", "Far Road Films" })
        youtube.channels.push_back({ name, "", "", nullptr, name, true });
    UiState youtubeMany = youtube;
    for (const char* name : { "A channel with a very long name that has to be cut somewhere, and it goes on", "\xE5\xB0\x8F\xE3\x81\x95\xE3\x81\xAA\xE5\xB7\xA5\xE6\x88\xBF", "K", "Mudlark Studio" })
        youtubeMany.channels.push_back({ name, "", "", nullptr, name, true });
    UiState youtubeInside = youtube;
    youtubeInside.opened = true, youtubeInside.insideHead = "Old Iron Workshop", youtubeInside.inside = youtubeResults.found;
    UiState youtubeWaiting = youtube;
    youtubeWaiting.found.loading = true;
    UiState youtubeNone = youtube;
    youtubeNone.found = As({}, player::AsGrid, "", "", "No videos found. Try other words.");
    UiState youtubeAddOn = youtube;
    youtubeAddOn.addOnWhy = "Playing a link needs two free programs: yt-dlp (finds the video on its page) and Deno (runs YouTube's page code for it). They are downloaded from their official GitHub pages "
                            "into the player's own folder, about 66 MB.";
    UiState refused = AtEnd(true);
    refused.cardHead = "YouTube did not play this video";
    refused.cardText = "YouTube asked to confirm that you are not a bot. This often passes after a while. The browser may still play it.";
    refused.cardYes = "Try again", refused.cardMore = "Open in browser", refused.cardNo = "Close";
    UiState noList = AtEnd(true);
    noList.more = {};
    noList.more.error = "YouTube did not answer.";
    UiState offer = Home(true);
    offer.cardHead = "Play the link you copied?";
    offer.cardLink = "www.youtube.com/watch?v=Qx7mB2tLw9k";
    offer.cardText = "You opened YouTube from here, so the player looked at the clipboard once. Nothing plays unless you say so.";
    offer.cardYes = "Play", offer.cardNo = "Not now";
    UiState results = playing;
    results.found = Videos(20, true);
    UiState counting = AtEnd(true);
    counting.inList = counting.previous = counting.next = true;
    counting.upNext = 3.2f, counting.upTitle = "Paper Mountains, episode 5: the long way down to the harbour";
    UiState inList = Sample();
    inList.inList = inList.next = true;
    UiState connect = On(player::SourceTwitch, player::TabBrowse);
    connect.accountOffered = true;
    UiState connected = connect;
    connected.connected = true, connected.accountName = "moonjar_fan";
    connected.onAir.done = true;
    for (const char* name : { "Kiln & Compass", "PaperMountains", "A channel with a very long name that has to be cut somewhere", "tin_lantern", "ridge_runner", "quietclay", "farroadfilms" })
        connected.onAir.rows.push_back({ name, "A week at the wood kiln: firing, waiting, opening, and everything that went wrong", "LIVE", connected.onAir.rows.size() == 1 ? nullptr : Thumbnail(static_cast<int>(connected.onAir.rows.size())), name, false, true });
    connected.onAir = As(connected.onAir, player::AsPosters, "Live now", "Channels you follow. The first 20 that are live.", "None of them is live right now.");
    UiState nobody = connected;
    nobody.onAir.rows.clear(), nobody.onAir.sections[0].rows = 0;
    UiState twitchFound = connected;
    twitchFound.twitch.done = true;
    twitchFound.twitch.rows = { { "Kiln Simulator 2026", "Game: most watched videos this week", "", nullptr, "game 1", true },
                                { "KilnAndCompass", "A week at the wood kiln: firing, waiting, opening, and everything that went wrong", "LIVE", nullptr, "l1", false, true },
                                { "KilnAndCompass", "Past videos", "", nullptr, "channel 1", true }, { "kiln_of_the_north", "Past videos", "", nullptr, "channel 2", true } };
    twitchFound.twitch = As(twitchFound.twitch, player::AsList);
    UiState inside = twitchFound;
    inside.opened = true, inside.insideHead = "Past videos of KilnAndCompass", inside.inside.done = true;
    for (int k = 0; k < 20; ++k)
        inside.inside.rows.push_back({ "Building a kiln from scratch, part " + std::to_string(20 - k), "2026-12-" + std::to_string(28 - k), "3:08:33", k % 5 ? Thumbnail(k) : nullptr, "v" + std::to_string(k) });
    inside.inside = As(inside.inside, player::AsGrid);
    UiState insideFailed = inside;
    insideFailed.inside = {}, insideFailed.inside.done = true, insideFailed.inside.error = "Twitch did not answer. Check the internet connection.";
    UiState sign = connect;
    sign.signing = true;
    sign.cardHead = "Connect Twitch", sign.cardText = "Lets you search Twitch and shows which channels you follow are live, here in the player. It does not unlock subscriber-only videos.", sign.cardNo = "Cancel";
    sign.signCode = "ABCDWXYZ", sign.signMinutes = 28;
    UiState signOver = sign;
    signOver.signCode.clear();
    signOver.cardText = "The code ran out. Nothing was connected.", signOver.cardYes = "Get a new code";
    const auto playingWith = [&](UiState search) { // the same search, in the column beside a video
        search.open = true;
        search.paused = false;
        return search;
    };
    UiState failedSearch = youtube;
    failedSearch.found.done = true;
    failedSearch.found.error = "YouTube did not answer. Check the internet connection.";
    UiState shelves = connected; // a page of several sections, as a service's front page has them
    shelves.onAir.rows.insert(shelves.onAir.rows.end(), inside.inside.rows.begin(), inside.inside.rows.begin() + 9);
    shelves.onAir.sections.push_back({ player::AsPictureList, "Go on with", "", "", 2 });
    shelves.onAir.sections.push_back({ player::AsPosters, "Nothing here", "A row that is empty", "Nothing new. Come back later.", 0 });
    shelves.onAir.sections.push_back({ player::AsPosters, "New this week", "", "", 7 });
    UiState twitchRecents = On(player::SourceTwitch, player::TabRecents, true);
    twitchRecents.accountOffered = true, twitchRecents.connected = true, twitchRecents.accountName = "moonjar_fan";
    twitchRecents.recent = { { "a", "tin_lantern", "Live", -1, Thumbnail(1), true }, { "b", "ridge_runner", "Channel", -1, Thumbnail(2) }, { "c", "Day 40: the whole port in one sitting", "1 h 12 min left", 0.6f, Thumbnail(3) } };
    const UiState crunchyConnect = Crunchyroll(player::TabRecents, false), crunchyBrowse = Crunchyroll(player::TabBrowse, true), crunchyRecents = Crunchyroll(player::TabRecents, true);
    UiState crunchyAll = crunchyBrowse;
    crunchyAll.opened = true, crunchyAll.insideHead = "All shows", crunchyAll.insidePage = "bp.0.", crunchyAll.inside = AllShows();
    UiState crunchyNone = crunchyRecents, crunchyFound = crunchyBrowse, crunchyShow = crunchyBrowse, crunchyNoSeason, crunchyBlocked = On(player::SourceCrunchyroll, player::TabRecents);
    crunchyNone.recent.clear(), crunchyNone.recentNote.clear(), crunchyNone.accountName.clear();
    crunchyFound.twitch = As(crunchyBrowse.onAir, player::AsTallGrid);
    crunchyShow.opened = true, crunchyShow.insideHead = "Lantern Courier", crunchyShow.inside = Show();
    crunchyNoSeason = crunchyShow;
    crunchyNoSeason.inside = As({}, player::AsPictureList, "", "", "Crunchyroll did not say which seasons this show has. Open it from a row with one of its episodes to see that season.");
    crunchyNoSeason.inside.about = true, crunchyNoSeason.inside.text = crunchyShow.inside.text;
    crunchyBlocked.blocked = "Windows gave the player no folder of its own, so it cannot keep a Crunchyroll sign-in. Local files, YouTube and Twitch still work.";
    UiState crunchySign = crunchyConnect, notYet = crunchyShow;
    crunchySign.signing = true, crunchySign.signsTo = player::SourceCrunchyroll, crunchySign.cardHead = "Sign in to Crunchyroll", crunchySign.cardNo = "Cancel", crunchySign.signCode = "ABCD12", crunchySign.signMinutes = 5;
    crunchySign.cardText = "Shows what you watched on Crunchyroll and lets you look through its shows, here in the player. Its episodes do not play here yet.";
    notYet.cardHead = text::NotYetHead, notYet.cardText = text::CrunchyNoPlay, notYet.cardNo = "Close";
    UiState twitchNoAnswer = connected, crunchyNoAnswer = crunchyBrowse, crunchyNoRecents = crunchyNone;
    for (UiState* s : { &twitchNoAnswer, &crunchyNoAnswer })
        s->onAir = {}, s->onAir.error = "It did not answer. Check the internet connection.";
    crunchyNoRecents.recentFailed = true, crunchyNoRecents.recentNote = "The list did not load. Crunchyroll did not answer. Check the internet connection.";
    std::vector<State> states = {
        { "end", AtEnd(true), {} },              { "end-local", AtEnd(false), {} },
        { "end-nolist", noList, {} },            { "refused", refused, {} },
        { "offer", offer, {} },                  { "find", results, { 'Y', VK_DOWN, VK_DOWN } },
        { "find-start", playing, { 'Y' } },      { "find-failed", playingWith(failedSearch), { 'Y' } },
        { "live", live, {} },
        { "upnext", counting, {} },              { "in-list", inList, {} },
        { "acct", playingWith(connect), { 'Y', VK_UP, VK_RIGHT, VK_RETURN } }, { "acct-in", playingWith(connected), { 'Y', VK_UP, VK_RIGHT, VK_RETURN } },
        { "find-tabs", playingWith(connected), { 'Y', VK_UP } },
        { "twitch", playingWith(twitchFound), { 'Y', VK_UP, VK_RIGHT, VK_RETURN, -2, VK_DOWN } }, { "twitch-inside", playingWith(inside), { 'Y', VK_UP, VK_RIGHT, VK_RETURN } },
        { "twitch-failed", playingWith(insideFailed), { 'Y', VK_UP, VK_RIGHT, VK_RETURN } },
        { "sign", sign, {} },                    { "sign-over", signOver, {} },
        { "panel", Sample(), { 'G' } },          { "playing", playing, {} },
        { "limited", limited, { 'G' } },         { "tracks", Sample(), { 'S' } },
        { "slowed", slowed, { 'G' } },          { "none", none, { 'G' } },
        { "speed", Sample(), { VK_TAB, -1 } },   { "focus", Sample(), { VK_TAB, VK_TAB, VK_TAB, VK_TAB, VK_TAB, VK_TAB, VK_TAB } },
        { "error", error, {} },                  { "loading", loading, {} },
        { "hidden", playing, {}, 10 },
        { "local-recents", Home(true), {} },     { "local-recents-empty", Home(false), {} },
        { "local-first", first, {} },            { "local-browse", Folders(), {} },
        { "local-refused", refusedLink, {} },    { "local-folder", InFolder(), { VK_DOWN, VK_DOWN, VK_DOWN } },
        { "local-folder-empty", emptyFolder, {} }, { "local-folder-gone", goneFolder, {} },
        { "clear", clearing, {} },
        { "focus-source", Home(true), { VK_TAB, VK_TAB, VK_TAB, VK_TAB, VK_RIGHT } },
        { "focus-tab", Home(true), { VK_TAB, VK_TAB, VK_TAB, VK_TAB, VK_TAB, VK_RIGHT } },
        { "focus-card", Home(true), { VK_TAB, VK_TAB, VK_TAB, VK_TAB, VK_TAB, VK_DOWN, VK_RIGHT } },
        { "youtube-recents", On(player::SourceYouTube, player::TabRecents, true), {} },
        { "youtube-browse", youtube, {} }, { "focus-field", youtube, { VK_TAB, VK_TAB, VK_TAB, VK_TAB, VK_TAB, VK_TAB } },  { "youtube-results", youtubeResults, { 'Y', VK_LEFT, -2, VK_DOWN, VK_RIGHT } },
        { "youtube-end", youtubeResults, { 'Y', VK_LEFT, -2, VK_TAB, VK_TAB, VK_DOWN, VK_DOWN, VK_DOWN, VK_DOWN, VK_DOWN } },
        { "youtube-failed", failedSearch, { 'Y', VK_LEFT, -2 } }, { "youtube-waiting", youtubeWaiting, { 'Y', VK_LEFT, -2 } }, { "youtube-none", youtubeNone, { 'Y', VK_LEFT, -2 } },
        { "youtube-channels", youtubeMany, { 'Y', VK_DOWN } }, { "youtube-opened", youtubeInside, {} }, { "youtube-addon", youtubeAddOn, {} },
        { "twitch-recents", twitchRecents, {} }, { "twitch-nobody", nobody, {} }, { "shelves", shelves, {} },
        { "twitch-scrolled", connected, { VK_TAB, VK_TAB, VK_TAB, VK_TAB, VK_TAB, VK_TAB, VK_TAB, VK_TAB, VK_TAB, VK_RIGHT, VK_RIGHT, VK_RIGHT, VK_RIGHT, VK_RIGHT } },
        { "twitch-connect", connect, {} },       { "twitch-browse", connected, {} },
        { "twitch-results", twitchFound, { 'Y', VK_LEFT, -2, VK_DOWN } }, { "twitch-opened", inside, { VK_TAB, VK_TAB, VK_TAB, VK_TAB, VK_TAB, VK_TAB, VK_TAB, VK_DOWN } },
        { "twitch-opened-failed", insideFailed, {} },
        { "twitch-blocked", On(player::SourceTwitch, player::TabBrowse), {} },
        { "crunchyroll-blocked", On(player::SourceCrunchyroll, player::TabBrowse), {} }, { "crunchyroll-blocked-folder", crunchyBlocked, {} },
        { "crunchyroll-recents", crunchyRecents, {} }, { "crunchyroll-recents-empty", crunchyNone, {} }, { "crunchyroll-browse", crunchyBrowse, {} },
        { "crunchyroll-all", crunchyAll, {} },
        { "crunchyroll-results", crunchyFound, { VK_TAB, VK_TAB, VK_TAB, VK_TAB, VK_TAB, VK_TAB, VK_TAB, -2, VK_DOWN } }, { "crunchyroll-show", crunchyShow, {} }, { "crunchyroll-show-noseason", crunchyNoSeason, {} },
        { "twitch-noanswer", twitchNoAnswer, {} }, { "crunchyroll-noanswer", crunchyNoAnswer, {} }, { "crunchyroll-recents-noanswer", crunchyNoRecents, {} },
        { "crunchyroll-signin", crunchyConnect, {} }, { "crunchyroll-sign", crunchySign, {} }, { "crunchyroll-notyet", notYet, {} },
        // the cheetah starts at 0.6 s: sprint, gathering, the boom, easing off, leaving under the window buttons' edge
        { "cheetah-sprint", moving, {}, 1.2 },   { "cheetah-gathering", moving, {}, 2.2 },
        { "cheetah-boom", moving, {}, 2.7 },     { "cheetah-easing", moving, {}, 3.2 },
        { "cheetah-leaving", moving, {}, 3.95 },  { "cheetah-still", resting, {}, 5 },
    };
    const struct
    {
        uint32_t w, h;
        float scale;
    } sizes[] = { { 2560, 1440, 1 }, { 1920, 1080, 1 }, { 1280, 720, 1 }, { 1280, 720, 1.5f }, { 1920, 1080, 1.5f }, { 1440, 900, 1 }, { 960, 540, 1.5f } };
    fs::create_directories(folder);
    Screen screen(gpu);
    for (const auto& size : sizes)
    {
        screen.Resize(size.w, size.h, behind);
        for (const State& state : states)
        {
            auto ui = MakeUi(gpu);
            ui->Resize(size.w, size.h, size.scale);
            ui->Update(state.state, 0);
            for (int key : state.keys)
            {
                if (key == -1) // the speed menu, opened with the mouse
                {
                    int x = 0, y = 0;
                    Expect(ui->Find("speedbtn", x, y), "speed button");
                    ui->MouseDown(0);
                    ui->MouseMove(x, y);
                    ui->MouseDown(0);
                    ui->MouseUp(0);
                    ui->MouseMove(2, size.h / 2);
                }
                else if (key == -2)
                    ui->Text('k');
                else
                    ui->Key(key, false, false);
                ui->Update(state.state, 0);
            }
            ui->Update(state.state, state.wait);
            screen.Draw(*ui);
            const std::string name = std::string(state.name) + "_" + std::to_string(size.w) + "x" + std::to_string(size.h) + "_" +
                                     std::to_string(int(size.scale * 100)) + ".png";
            SavePng(folder / name, screen.Read());
            screen.Wait(screen.value);
        }
    }
    printf("%zu states at %zu sizes in %s\n", states.size(), std::size(sizes), folder.string().c_str());
}

struct Input
{
    Gpu& gpu;
    std::unique_ptr<Ui> ui;
    UiState state;
    double time = 0;

    Input(Gpu& g, const UiState& s) : gpu(g), ui(MakeUi(g)), state(s)
    {
        ui->Resize(1280, 800, 1);
        Step();
    }
    void Step(double seconds = 0.01)
    {
        time += seconds;
        ui->Update(state, time);
    }
    UiInView seen; // which rows were on screen last: not an answer to a key or a click
    std::vector<UiCommand> Commands()
    {
        auto c = ui->TakeCommands();
        std::erase_if(c, [this](const UiCommand& one) { return one.type == UiCommand::InView && (seen = UiInView::Of(one.number), true); });
        return c;
    }
    std::vector<UiCommand> Take()
    {
        auto c = Commands();
        Step();
        return c;
    }
    std::vector<UiCommand> Key(int key, bool shift = false)
    {
        ui->Key(key, false, shift);
        return Take();
    }
    bool Point(const std::string& id)
    {
        int x = 0, y = 0;
        const bool there = ui->Find(id, x, y);
        Expect(there, "shown: " + id);
        if (there)
            ui->MouseMove(x, y);
        return there;
    }
    std::vector<UiCommand> Click(const std::string& id)
    {
        if (Point(id))
        {
            Step(1); // apart from the click before: not a double click
            ui->MouseDown(0);
            ui->MouseUp(0);
        }
        return Take();
    }
};

void One(const std::vector<UiCommand>& c, UiCommand::Type type, double number, const std::string& what)
{
    Expect(c.size() == 1 && c[0].type == type && std::abs(c[0].number - number) < 0.6,
           what + ": got " + std::to_string(c.size()) + (c.empty() ? "" : " first " + std::to_string(c[0].type) + " " + std::to_string(c[0].number)));
}

// Every name Tab reaches, once around.
std::set<std::string> Reach(Input& in)
{
    std::set<std::string> found;
    for (int k = 0; k < 80; ++k)
    {
        in.Key(VK_TAB);
        if (const std::string id = in.ui->Focused(); !id.empty())
            found.insert(id);
    }
    return found;
}

void Same(const std::set<std::string>& found, const std::set<std::string>& wanted, const std::string& what)
{
    for (const auto& id : wanted)
        Expect(found.count(id) == 1, what + ": Tab does not reach " + id);
    for (const auto& id : found)
        Expect(wanted.count(id) == 1, what + ": Tab also stops at " + id);
}

void Inputs(Gpu& gpu)
{
    UiState playing = Sample();
    playing.paused = false;
    playing.multiplier = 2;
    {
        Input in(gpu, playing);
        One(in.Key(VK_SPACE), UiCommand::Pause, 0, "space");
        One(in.Key('K'), UiCommand::Pause, 0, "K");
        One(in.Key(VK_LEFT), UiCommand::Seek, 2526, "left");
        One(in.Key(VK_RIGHT), UiCommand::Seek, 2566, "right");
        One(in.Key(VK_UP), UiCommand::SetVolume, 0.75, "up");
        One(in.Key(VK_DOWN), UiCommand::SetVolume, 0.65, "down");
        One(in.Key('M'), UiCommand::SetMuted, 1, "M");
        One(in.Key('F'), UiCommand::SetFullscreen, 1, "F");
        One(in.Key('N'), UiCommand::SetNeural, 0, "N");
        One(in.Key('O'), UiCommand::OpenFileDialog, 0, "O");
        One(in.Key(VK_BACK), UiCommand::GoHome, 0, "backspace");
        auto speed = in.Key(VK_OEM_4);
        Expect(speed.size() == 1 && speed[0].type == UiCommand::SetSpeed && speed[0].number == 0.75, "[ slows down");
        speed = in.Key(VK_OEM_6);
        Expect(speed.size() == 1 && speed[0].number == 1.25, "] speeds up");
        Expect(in.Key(VK_ESCAPE).empty(), "escape with nothing to close");

        One(in.Click("playbtn"), UiCommand::Pause, 0, "play button");
        One(in.Click("back10"), UiCommand::Seek, 2526, "-10");
        One(in.Click("fwd30"), UiCommand::Seek, 2566, "+30");
        One(in.Key(VK_SPACE), UiCommand::Pause, 0, "space after a click still pauses");
        One(in.Click("mutebtn"), UiCommand::SetMuted, 1, "speaker");
        One(in.Click("fsbtn"), UiCommand::SetFullscreen, 1, "full screen button");
        One(in.Click("minbtn"), UiCommand::Minimise, 0, "minimise");
        One(in.Click("maxbtn"), UiCommand::ToggleMaximise, 0, "maximise");
        One(in.Click("closebtn"), UiCommand::Close, 0, "close");
        One(in.Click("backbtn"), UiCommand::GoHome, 0, "back arrow");
        One(in.Click("seek"), UiCommand::Seek, 3069, "click on the timeline");
        One(in.Click("volume"), UiCommand::SetVolume, 0.5, "click on the volume");

        // drag along the timeline
        in.Point("seek");
        in.ui->MouseDown(0);
        in.Take();
        int x = 0, y = 0;
        in.ui->Find("seek", x, y);
        in.ui->MouseMove(2000, y + 100);
        in.ui->MouseUp(0);
        One(in.Take(), UiCommand::Seek, 6138, "drag past the end of the timeline");
        in.ui->MouseMove(400, 300);
        Expect(in.Take().empty(), "no seek after the button is up");
        in.ui->MouseWheel(1);
        One(in.Take(), UiCommand::SetVolume, 0.75, "wheel over the video");
        Expect(!in.ui->DragArea(400, 300), "the video is not the title bar");
        Expect(in.ui->DragArea(700, 24), "the title bar drags the window");
        in.ui->Find("closebtn", x, y);
        Expect(!in.ui->DragArea(x, y), "the close button does not drag");

        in.Step(1);
        in.ui->MouseDown(0);
        in.ui->MouseUp(0);
        One(in.Take(), UiCommand::Pause, 0, "click on the video");
        in.ui->MouseDown(0);
        in.ui->MouseUp(0);
        const auto twice = in.Take();
        Expect(std::any_of(twice.begin(), twice.end(), [](const UiCommand& c) { return c.type == UiCommand::SetFullscreen; }),
               "double click on the video: full screen");

        // the panel
        in.Click("fpsbtn");
        One(in.Click("gen2"), UiCommand::SetGenerator, 2, "a generator");
        auto fsr = in.Click("gen1");
        Expect(fsr.size() == 1 && fsr[0].type == UiCommand::SetGenerator, "FSR at 2x keeps the multiplier");
        One(in.Click("mult4"), UiCommand::SetMultiplier, 4, "4x");
        One(in.Click("up1"), UiCommand::SetUpscale, 1, "AI upscale");
        One(in.Click("sharp2"), UiCommand::SetSharpen, 2, "OptiSharpen always");
        One(in.Click("sharpness"), UiCommand::SetSharpenStrength, 0.5, "OptiSharpen strength");
        Expect(in.Click("panelhead").empty(), "a click on the panel is not a click on the video");
        in.ui->MouseWheel(-20); // the last rows lie below the edge in a window this low
        Expect(in.Take().empty(), "the wheel over the panel scrolls it");
        for (int k = 0; k < 100; ++k) // it glides there
        {
            in.Step();
            Sleep(5);
        }
        One(in.Click("nrswitch"), UiCommand::SetNeural, 0, "Neural Rendering switch");
        One(in.Click("strength"), UiCommand::SetNeuralStrength, 0.5, "strength");
        in.Point("strength");
        Expect(in.Key(VK_ESCAPE).empty(), "escape closes the panel, commands nothing");
        int px = 0, py = 0;
        Expect(!in.ui->Find("gen0", px, py), "escape closed the panel");
    }
    {
        UiState fsr = playing;
        fsr.generator = 1;
        Input in(gpu, fsr);
        in.Click("fpsbtn");
        Expect(in.Click("mult6").empty(), "6x cannot be picked with a 2x generator");
        fsr.generator = 0;
        fsr.multiplier = 6;
        in.state = fsr;
        in.Step();
        auto c = in.Click("gen1");
        Expect(c.size() == 2 && c[1].type == UiCommand::SetMultiplier && c[1].number == 2, "switching to FSR at 6x asks for 2x");
    }
    {
        // menus
        Input in(gpu, playing);
        in.Click("tracksbtn");
        One(in.Click("sub1"), UiCommand::SetSubtitleTrack, 1, "subtitle track");
        int x = 0, y = 0;
        Expect(!in.ui->Find("sub1", x, y), "the menu closes after a pick");
        in.Click("tracksbtn");
        One(in.Click("sub-1"), UiCommand::SetSubtitleTrack, -1, "subtitles off");
        in.Click("tracksbtn");
        One(in.Click("aud1"), UiCommand::SetAudioTrack, 1, "sound track");
        in.Click("speedbtn");
        auto c = in.Click("spd150");
        Expect(c.size() == 1 && c[0].type == UiCommand::SetSpeed && c[0].number == 1.5, "speed 1.5x");
        in.Click("speedbtn");
            }
    std::set<std::string> bar = { "minbtn", "maxbtn", "closebtn", "backbtn", "seek",    "back10",   "playbtn",
                                  "fwd30",  "fpsbtn", "tracksbtn", "speedbtn", "mutebtn", "volume", "fsbtn" };
    {
        UiState live = playing;
        live.live = true;
        live.duration = 0;
        Input on(gpu, live);
        std::set<std::string> rest = bar;
        for (const char* id : { "seek", "back10", "fwd30", "speedbtn" })
            rest.erase(id);
        Same(Reach(on), rest, "live");
        for (const int key : { VK_LEFT, VK_RIGHT, VK_OEM_4, VK_OEM_6 })
            Expect(on.Key(key).empty(), "a live stream has no other place and no other speed");
    }
    {
        // keyboard only
        Input in(gpu, playing);
        Same(Reach(in), bar, "playing");
        in.Key('G');
        std::set<std::string> panel = bar;
        panel.insert({ "gen0", "gen1", "gen2", "gen3", "mult1", "mult2", "mult3", "mult4", "mult5", "mult6", "nrswitch", "strength",
                       "up0", "up1", "sharp0", "sharp1", "sharp2", "sharpness" });
        Same(Reach(in), panel, "panel");
        const auto to = [&](const std::string& id) {
            for (int k = 0; k < 80 && in.ui->Focused() != id; ++k)
                in.Key(VK_TAB);
            Expect(in.ui->Focused() == id, "Tab to " + id);
        };
        to("gen2");
        One(in.Key(VK_RETURN), UiCommand::SetGenerator, 2, "Enter on a generator");
        to("mult3");
        One(in.Key(VK_SPACE), UiCommand::SetMultiplier, 3, "Space on a multiplier");
        to("nrswitch");
        One(in.Key(VK_RETURN), UiCommand::SetNeural, 0, "Enter on the switch");
        to("strength");
        One(in.Key(VK_LEFT), UiCommand::SetNeuralStrength, 0.95, "arrow on the strength slider");
        to("sharpness");
        One(in.Key(VK_RIGHT), UiCommand::SetSharpenStrength, 0.45, "arrow on the OptiSharpen slider");
        to("volume");
        One(in.Key(VK_LEFT), UiCommand::SetVolume, 0.65, "arrow on the volume slider");
        to("seek");
        One(in.Key(VK_RIGHT), UiCommand::Seek, 2566, "arrow on the timeline");
        One(in.Key(VK_SPACE), UiCommand::Pause, 0, "Space on the timeline pauses");
        to("playbtn");
        in.Key(VK_TAB, true);
        Expect(in.ui->Focused() == "back10", "Shift+Tab goes back");
        in.Key(VK_ESCAPE); // the panel
        to("tracksbtn");
        in.Key(VK_RETURN);
        Expect(in.ui->Focused() == "sub-1", "the menu takes the focus");
        in.Key(VK_DOWN);
        Expect(in.ui->Focused() == "sub0", "Down moves in the menu");
        One(in.Key(VK_RETURN), UiCommand::SetSubtitleTrack, 0, "Enter in the menu");
        Expect(in.ui->Focused() == "tracksbtn", "focus returns to the menu's button");
        in.Key(VK_RETURN);
        Expect(in.Key(VK_ESCAPE).empty() && in.ui->Focused() == "tracksbtn", "Escape closes the menu");
    }
    {
        UiState home = Home(true);
        Input in(gpu, home);
        Expect(!in.ui->Animating(), "Home's figure stands still when told to");
        in.state.animate = true;
        in.Step();
        Expect(in.ui->Animating(), "Home's figure moves");
        in.state.still = true;
        in.Step();
        Expect(!in.ui->Animating(), "not where Windows' animation effects are off");
        in.state.still = false;
        in.ui->Resize(640, 360, 1);
        in.Step();
        Expect(in.ui->Animating(), "also in a small window");
        in.ui->Resize(1280, 800, 1);
        in.Step();
        Expect(in.ui->DragArea(700, 24) && in.ui->DragArea(400, 40), "the figure is the title bar, which drags the window");
        in.ui->MouseMove(700, 24);
        in.ui->MouseDown(0);
        in.ui->MouseUp(0);
        Expect(in.Take().empty(), "and takes no click");
        in.state.open = true;
        in.Step();
        Expect(!in.ui->Animating(), "but not behind a video");
    }
    {
        UiState home = Home(true);
        Input in(gpu, home);
        Same(Reach(in), { "minbtn", "maxbtn", "closebtn", "src0", "tab0", "rec0", "rec1", "rec2", "rec3", "clearlist" }, "Local, Recents");
        for (int k = 0; k < 20 && in.ui->Focused() != "rec1"; ++k)
            in.Key(VK_TAB);
        auto c = in.Key(VK_RETURN);
        Expect(c.size() == 1 && c[0].type == UiCommand::OpenRecent && c[0].text == "b", "Enter on a recent file");
        c = in.Click("rec2");
        Expect(c.size() == 1 && c[0].text == "c", "click on a recent file");
        in.state = Folders();
        in.Step();
        Same(Reach(in), { "minbtn", "maxbtn", "closebtn", "src0", "tab1", "choose", "folder0", "folder1", "folder2", "linkfield", "linkplay", "addonupdate", "addonremove", "site1", "site2" }, "Local, Browse");
        One(in.Click("choose"), UiCommand::OpenFileDialog, 0, "choose file");
        Expect(in.Click("linkplay").empty(), "an empty link box plays nothing");
    }
    {
        UiState error = playing;
        error.error = "damaged";
        Input in(gpu, error);
        One(in.Click("erroropen"), UiCommand::OpenFileDialog, 0, "open another file");
        in.Key(VK_TAB); // the click left the focus there: from here on by keyboard
        for (int k = 0; k < 30 && in.ui->Focused() != "erroropen"; ++k)
            in.Key(VK_TAB);
        One(in.Key(VK_RETURN), UiCommand::OpenFileDialog, 0, "open another file by keyboard");
    }
    {
        // which rows are on screen is told, for their pictures; and a picture that is not kept any more leaves its place empty again
        UiState many = On(player::SourceTwitch, player::TabBrowse);
        many.accountOffered = many.connected = many.onAir.done = true;
        for (int k = 0; k < 1000; ++k)
            many.onAir.rows.push_back({ "Channel " + std::to_string(k), "", "", nullptr, "live" + std::to_string(k) });
        many.onAir.sections = { { .as = player::AsGrid, .rows = 1000 } };
        Input in(gpu, many);
        in.Take();
        Expect(in.seen.list == UiInView::OnAir && in.seen.first == 0 && in.seen.end >= 8 && in.seen.end <= 24, "the first rows: " + std::to_string(in.seen.end));
        in.ui->MouseMove(600, 500);
        in.ui->MouseWheel(-40);
        for (int k = 0; k < 100; ++k) // it glides there
            in.Take(), Sleep(5);
        Expect(in.seen.first > 8 && in.seen.first % 4 == 0 && in.seen.end > in.seen.first && in.seen.end <= in.seen.first + 24, "further down after the wheel: " + std::to_string(in.seen.first));
        const UiInView there = in.seen;
        in.seen = {};
        in.Step(), in.Take();
        Expect(in.seen == UiInView {}, "it is told once");
        in.state.onAir.rows[there.first].picture = Thumbnail(3);
        in.Step(), in.Step();
        const size_t said = messages.size();
        in.state.onAir.rows[there.first].picture = nullptr;
        in.Step(), in.Step();
        Expect(messages.size() == said, "a picture that is gone is no trouble");
        in.state.tab = player::TabRecents;
        in.state.recent.clear();
        in.Step(), in.Take();
        Expect(in.seen == UiInView {}, "no rows, nothing to fetch");
    }
    {
        // the wheel moves the page over rows that scroll sideways too, wherever the pointer is
        UiState shelves = On(player::SourceTwitch, player::TabBrowse);
        shelves.accountOffered = shelves.connected = shelves.onAir.done = true;
        for (int k = 0; k < 20 * 20; ++k)
            shelves.onAir.rows.push_back({ "Channel " + std::to_string(k), "", "", nullptr, "live" + std::to_string(k) });
        for (int k = 0; k < 20; ++k)
            shelves.onAir.sections.push_back({ .as = player::AsTall, .rows = 20 });
        Input in(gpu, shelves);
        in.Take();
        in.ui->MouseMove(600, 500);
        size_t before = in.seen.first;
        for (int turn = 0; turn < 4; ++turn)
        {
            for (int k = 0; k < 8; ++k)
                in.ui->MouseWheel(-1), in.Take(), Sleep(5);
            for (int k = 0; k < 100; ++k)
                in.Take(), Sleep(5);
            Expect(in.seen.first >= before + 20, "the wheel over a row of posters moves the page: " + std::to_string(in.seen.first));
            before = in.seen.first;
        }
    }
    {
        // auto-hide
        Input in(gpu, playing);
        in.ui->MouseMove(400, 300);
        in.Step();
        in.Step(2);
        Expect(!in.ui->CursorHidden(), "shown for 3 s after input");
        in.Step(2);
        Expect(in.ui->CursorHidden(), "hidden after a pause in input");
        int x = 0, y = 0;
        Expect(!in.ui->Find("playbtn", x, y), "the controls are hidden");
        in.ui->MouseMove(410, 300);
        in.Step();
        Expect(!in.ui->CursorHidden() && in.ui->Find("playbtn", x, y), "the mouse brings them back");
        in.Step(10);
        in.Key(VK_TAB);
        Expect(!in.ui->CursorHidden() && !in.ui->Focused().empty(), "Tab brings them back");
    }
    {
        Input paused(gpu, Sample());
        paused.Step(60);
        Expect(!paused.ui->CursorHidden(), "paused: the controls stay");
    }
    {
        // a link's title comes from a web page: on the player, its quality menu, a message and a recent card
        const std::string hostile = "<button id=\"evil\" data-cmd=\"close\">x</button>{{x}} & \"q\" '{}'";
        UiState link = playing;
        link.title = hostile;
        link.qualities = { "1440p60", hostile };
        link.quality = 0;
        Input in(gpu, link);
        int x = 0, y = 0;
        Expect(!in.ui->Find("evil", x, y), "a title is text on the player");
        in.Click("qualbtn");
        Expect(!in.ui->Find("evil", x, y), "and in the quality menu");
        One(in.Click("qual1"), UiCommand::SetQuality, 1, "a quality");
        link.cardHead = link.cardText = link.cardYes = link.cardNo = hostile;
        in.state = link;
        in.Step();
        Expect(!in.ui->Find("evil", x, y), "and in a message");
        One(in.Click("cardyes"), UiCommand::CardYes, 0, "the message's first button");
        One(in.Click("cardno"), UiCommand::CardNo, 0, "the message's second button");
        One(in.Key(VK_ESCAPE), UiCommand::CardNo, 0, "Escape answers no");
        Expect(in.Key(VK_SPACE).empty(), "no shortcut behind a message");
        in.Key(VK_TAB);
        Expect(in.ui->Focused() == "cardyes", "Tab reaches the message's buttons only: " + in.ui->Focused());
        in.state.cardHead = in.state.cardYes = in.state.cardNo = "";
        in.Step();
        One(in.Key(VK_SPACE), UiCommand::Pause, 0, "a gone message keeps no focus");
    }
    {
        // one Ui at a time: RmlUi is global
        const std::string hostile = "<button id=\"evil\" data-cmd=\"close\">x</button>{{x}} & \"q\" '{}'";
        int x = 0, y = 0;
        UiState home = Home(false);
        home.recent = { { "https://www.youtube.com/watch?v=abcdefghij1", hostile, hostile, 0.5f, nullptr } };
        home.linkProblem = home.addOn = home.siteNote = hostile;
        Input there(gpu, home);
        Expect(there.ui->Find("rec0", x, y) && !there.ui->Find("evil", x, y), "and on Home");
        there.state.tab = player::TabBrowse;
        there.state.folders = { { hostile, hostile, "", nullptr, hostile } };
        there.Step();
        Expect(there.ui->Find("folder0", x, y) && there.ui->Find("linkwhy", x, y) && !there.ui->Find("evil", x, y), "and in Browse: a folder's name, what is said about a link");
        there.state.folder = hostile;
        there.state.files.rows = { { hostile, "", hostile, nullptr, hostile } };
        there.Step();
        Expect(there.ui->Find("file0", x, y) && !there.ui->Find("evil", x, y), "and the names in a folder");
        const auto c = there.Click("file0");
        Expect(c.size() == 1 && c[0].type == UiCommand::PlayFile && c[0].text == hostile, "which open what they stand for");
        there.state.source = player::SourceTwitch, there.state.accountOffered = true, there.state.connected = true, there.state.accountName = hostile;
        there.Step();
        Expect(there.ui->Find("homename", x, y) && !there.ui->Find("evil", x, y), "and an account's name");
    }
    {
        // the link box: typing, the keys that edit it, pasting, and no shortcut while it has the focus
        Input in(gpu, On(player::SourceLocal, player::TabBrowse));
        const auto type = [&](const char* words) {
            for (const char* c = words; *c; ++c)
                in.ui->Key(toupper(*c), false, false), in.ui->Text(*c);
        };
        type("o"); // outside the box: the shortcut
        One(in.Take(), UiCommand::OpenFileDialog, 0, "O outside the box");
        in.Click("linkfield");
        Expect(in.ui->Typing(), "a click in the box");
        type("youtu.be/o m");
        Expect(in.Take().empty(), "no shortcut while typing");
        in.ui->Key(VK_BACK, false, false);
        in.ui->Key(VK_BACK, false, false);
        in.ui->Text(8), in.ui->Text(13), in.ui->Text(22); // what Windows sends with Back, Enter and Ctrl+V
        in.ui->Key(VK_RETURN, false, false);
        auto c = in.Take();
        Expect(c.size() == 1 && c[0].type == UiCommand::OpenLink && c[0].text == "youtu.be/o", "Enter plays what was typed: " +
               (c.empty() ? std::string("nothing") : c[0].text));
        in.ui->Key('A', true, false);
        in.ui->Key('V', true, false);
        c = in.Click("linkplay");
        Expect(c.size() == 1 && c[0].text == "pasted", "Ctrl+A, Ctrl+V replaces; the button plays");
        in.Click("linkfield");
        in.Key(VK_ESCAPE);
        Expect(!in.ui->Typing(), "Escape leaves the box");
        in.ui->Key('V', true, false);
        c = in.Take();
        Expect(c.size() == 1 && c[0].type == UiCommand::PasteLink && c[0].text == "pasted", "Ctrl+V outside the box");
        in.state.linkProblem = "no";
        in.Step();
        in.Click("linkfield");
        in.Take();
        in.ui->Text('x');
        c = in.Take();
        Expect(c.size() == 1 && c[0].type == UiCommand::LinkEdited, "typing takes the sentence under the box away");
        in.state.linkProblem.clear();
        in.Step();
        // the question that follows a typed link: the keyboard reaches its buttons
        in.Click("linkfield");
        in.ui->Key(VK_RETURN, false, false);
        in.state.cardHead = "?", in.state.cardYes = "Yes", in.state.cardNo = "No";
        in.Step();
        in.Take();
        in.Key(VK_TAB);
        Expect(in.ui->Focused() == "cardyes", "Tab after typing reaches the message: " + in.ui->Focused());
        One(in.Key(VK_RETURN), UiCommand::CardYes, 0, "and Enter answers");
    }
    {
        // the end of a video: what the keys and the mouse do there
        Input in(gpu, AtEnd(true));
        Expect(in.ui->Focused() == "again", "Play again has the focus: " + in.ui->Focused());
        One(in.Key(VK_SPACE), UiCommand::Play, 0, "Space plays again");
        One(in.Key(VK_RETURN), UiCommand::Play, 0, "Enter plays again");
        in.Key(VK_RIGHT);
        Expect(in.ui->Focused() == "more0", "Right goes to the list: " + in.ui->Focused());
        Expect(in.Key(VK_UP).empty() && in.ui->Focused() == "more0", "Up stays in the list: " + in.ui->Focused());
        in.Key(VK_DOWN), in.Key(VK_DOWN);
        Expect(in.ui->Focused() == "more2", "Down moves in the list: " + in.ui->Focused());
        in.state.more.rows[2].picture = Thumbnail(3); // a picture arrives
        in.Step();
        Expect(in.ui->Focused() == "more2", "an arriving picture moves nothing");
        One(in.Key(VK_RETURN), UiCommand::PlayListed, 2, "Enter plays the row");
        // a refused one: the message, and back to the same row
        in.state.cardHead = "no", in.state.cardYes = "again", in.state.cardMore = "browser", in.state.cardNo = "close";
        in.Step();
        in.Key(VK_TAB), in.Key(VK_TAB);
        Expect(in.ui->Focused() == "cardmore", "Tab reaches the third button: " + in.ui->Focused());
        One(in.Key(VK_RETURN), UiCommand::CardMore, 0, "the browser");
        One(in.Key(VK_ESCAPE), UiCommand::CardNo, 0, "Escape closes the message");
        in.state.cardHead = in.state.cardYes = in.state.cardMore = in.state.cardNo = "";
        in.Step();
        Expect(in.ui->Focused() == "more2", "the row has the focus again: " + in.ui->Focused());
        in.Key(VK_LEFT);
        Expect(in.ui->Focused() == "again", "Left goes back: " + in.ui->Focused());
        One(in.Click("more1"), UiCommand::PlayListed, 1, "a click on a row");
        One(in.Click("minis0"), UiCommand::OpenRecent, 0, "a click on a recent one");
        in.state.fullscreen = true;
        in.Step();
        One(in.Key(VK_ESCAPE), UiCommand::GoHome, 0, "Escape goes home");
        in.state.more = {};
        in.state.more.error = "no";
        in.Step();
        One(in.Click("moreagain"), UiCommand::ListAgain, 0, "Try again");
        in.state = playing;
        in.Step();
        One(in.Key(VK_SPACE), UiCommand::Pause, 0, "the gone card keeps no focus");
    }
    {
        // the search over a playing video
        UiState s = playing;
        Input in(gpu, s);
        in.Key('Y');
        in.ui->Text('y'); // Windows sends the key's character after it
        Expect(in.ui->Typing() && in.ui->Focused() == "findfield", "Y opens the search: " + in.ui->Focused());
        Expect(in.Key(VK_RETURN).empty(), "no words, no search");
        for (const char c : std::string("my cats"))
            in.ui->Key(toupper(c), false, false), in.ui->Text(c);
        auto c = in.Key(VK_RETURN);
        Expect(c.size() == 1 && c[0].type == UiCommand::Search && c[0].text == "my cats", "Enter searches, letters do nothing else");
        in.state.found.loading = true;
        in.Step();
        One(in.Click("findcancel"), UiCommand::CancelSearch, 0, "Cancel");
        in.state.found = Videos(20, true);
        in.Step();
        in.Click("findfield");
        in.Key(VK_DOWN), in.Key(VK_DOWN);
        Expect(in.ui->Focused() == "found1", "Down goes into the results: " + in.ui->Focused());
        One(in.Key(VK_RETURN), UiCommand::PlayFound, 1, "Enter plays it");
        One(in.Click("playbtn"), UiCommand::Pause, 0, "the player works beside it");
        in.Step(20);
        Expect(!in.ui->CursorHidden(), "nothing hides while it is open");
        in.Key(VK_ESCAPE);
        int x = 0, y = 0;
        Expect(!in.ui->Find("find", x, y), "Escape closes it");
        in.Key('Y');
        Expect(in.ui->Find("found1", x, y), "the results are still there");
        ++in.state.started;
        in.Step();
        Expect(!in.ui->Find("find", x, y), "a video that starts closes it");
        One(in.Key(VK_SPACE), UiCommand::Pause, 0, "and the keys are the player's again");
    }
    {
        // Home: the sites, and the search in YouTube's Browse
        int x = 0, y = 0;
        Input in(gpu, On(player::SourceLocal, player::TabBrowse));
        Expect(in.ui->Shown("site1").find("Dailymotion") != std::string::npos && !in.ui->Find("site0", x, y) && !in.ui->Find("site3", x, y), "only sites that are no source");
        One(in.Click("site2"), UiCommand::OpenSite, 2, "a site");
        const auto c = in.Key('Y');
        in.ui->Text('y');
        Expect(c.size() == 2 && c[0].type == UiCommand::PickSource && int(c[0].number) == player::SourceYouTube && c[1].type == UiCommand::PickTab && int(c[1].number) == player::TabBrowse, "Y on Home");
        in.state.source = player::SourceYouTube;
        in.Step();
        Expect(in.ui->Typing() && in.ui->Focused() == "findfield", "opens the search: " + in.ui->Focused());
        Same(Reach(in), { "minbtn", "maxbtn", "closebtn", "src1", "tab1", "findfield", "findgo", "openyt" }, "the search on Home");
        One(in.Click("openyt"), UiCommand::OpenSite, 0, "YouTube in the browser");
    }
    {
        // Crunchyroll: the same pane on both tabs until it is connected, then its rows, a show and the way back
        int x = 0, y = 0;
        Input in(gpu, Crunchyroll(player::TabRecents, false));
        Expect(in.ui->Find("connect", x, y) && in.ui->Find("tab0", x, y) && !in.ui->Find("findfield", x, y) && !in.ui->Find("norecent", x, y), "not connected: the pane on Recents");
        in.state.tab = player::TabBrowse, in.Step();
        Expect(!in.ui->Find("findfield", x, y), "and on Browse, with no field");
        One(in.Click("connect"), UiCommand::ConnectAccount, 0, "its button");

        in.state = Crunchyroll(player::TabRecents, true);
        in.state.accountName.clear();
        in.Commands(), in.Step();
        in.ui->MouseMove(5, 300), in.Step();
        Expect(in.ui->Find("homename", x, y) && in.ui->Find("homeout", x, y) && in.ui->Find("rec0", x, y) && in.ui->Find("recentnote", x, y), "connected without a name: said so, and the list");
        Expect(!in.ui->Find("clearlist", x, y), "it is not the player's to clear");
        in.Point("rec0"), in.Step(1);
        Expect(!in.ui->Find("recremove", x, y), "or to remove from");
        in.Commands();
        auto c = in.Click("rec0");
        One(c, UiCommand::OpenRecent, 0, "a card gives one command");
        Expect(!c.empty() && c[0].text == in.state.recent[0].path, "with the checked link");
        for (int k = 0; k < 12 && in.ui->Focused() != "rec1"; ++k)
            in.Key(VK_TAB);
        Expect(in.ui->Focused() == "rec1" && in.Key(VK_DELETE).empty(), "Delete does nothing there");

        in.state.source = player::SourceTwitch, in.Step(), in.Commands(); // each is asked when it shows
        in.state.source = player::SourceCrunchyroll, in.state.tab = player::TabBrowse;
        in.ui->Key(VK_SHIFT, false, false), in.Step();
        One(in.Commands(), UiCommand::LookLive, 0, "its page is asked for once it shows");
        Expect(in.ui->Find("findfield", x, y) && in.ui->Find("onair0", x, y) && in.ui->Find("onair2", x, y) && !in.ui->Find("tab2", x, y), "a field over the buttons, the large show and the rows; two tabs");
        in.ui->Key(VK_SHIFT, false, false);
        for (int k = 0; k < 40 && in.ui->Focused() != "onair21"; ++k)
            in.Key(VK_TAB);
        in.Commands();
        c = in.Key(VK_RETURN);
        One(c, UiCommand::OpenInside, 0, "a show opens");
        Expect(!c.empty() && c[0].text == "v1.1", "by its id");
        in.Key(VK_DOWN); // the keyboard is used
        in.state.opened = true, in.state.insideHead = "Lantern Courier", in.state.inside.loading = true;
        in.Step();
        Expect(in.ui->Find("findback", x, y) && !in.ui->Find("about", x, y), "on its way");
        in.state.inside = Show(), in.Step();
        Expect(in.ui->Find("abouthead", x, y) && in.ui->Find("found0", x, y) && !in.ui->Find("insidehead", x, y), "one show, its name once");
        {
            const std::string all = in.state.inside.text, shown = in.ui->Shown("abouttext"), words = shown.substr(0, (std::max)(shown.size(), size_t(3)) - 3);
            Expect(shown.ends_with("...") && words.size() > 150 && all.starts_with(words) && all[words.size()] == ' ', "a long text ends behind a word, with ...: " + shown);
            in.state.inside.text = "A courier carries lanterns.", in.Step();
            Expect(in.ui->Shown("abouttext") == in.state.inside.text, "a short one is whole");
            in.state.inside = Show(), in.Step();
        }
        c = in.Click("found1");
        One(c, UiCommand::PlayFound, 1, "an episode gives one command");
        Expect(!c.empty() && c[0].text == "https://www.crunchyroll.com/watch/GEP2", "with the checked link");
        in.state.cardHead = text::NotYetHead, in.state.cardNo = "Close", in.Step();
        One(in.Key(VK_ESCAPE), UiCommand::CardNo, 0, "its message closes");
        in.state.cardHead.clear(), in.state.cardNo.clear(), in.Step();
        in.Key(VK_DOWN);
        One(in.Key(VK_BACK), UiCommand::LeaveInside, 0, "Backspace goes back");
        in.state.opened = false, in.state.inside = {}, in.Step();
        Expect(in.ui->Focused() == "onair21", "to the show it came from: " + in.ui->Focused());
        in.Key(VK_RIGHT);
        Expect(in.ui->Focused() == "onair22", "Right goes along the row");
        in.Key(VK_DOWN);
        Expect(in.ui->Focused().starts_with("onair3") && in.ui->Focused().size() == 7, "Down to the next one: " + in.ui->Focused());

        // All shows: from page to page and back
        in.Commands();
        for (int k = 0; k < 60 && in.ui->Focused() != "onair1"; ++k)
            in.Key(VK_UP), in.Key(VK_LEFT);
        for (int k = 0; k < 60 && in.ui->Focused() != "onair1"; ++k)
            in.Key(VK_TAB);
        c = in.Key(VK_RETURN);
        Expect(c.size() == 1 && c[0].type == UiCommand::OpenInside && c[0].text == "bp.0.", "the list of all shows opens");
        in.state.opened = true, in.state.insidePage = "bp.0.", in.state.insideHead = "All shows", in.state.inside = {}, in.state.inside.loading = true, in.Step();
        in.state.inside = AllShows(), in.Step();
        Expect(in.ui->Focused() == "found0" && in.ui->Find("insidehead", x, y), "on the order it is in: " + in.ui->Focused());
        Expect(in.Key(VK_RETURN).empty(), "the order that is there already: nothing to open");
        in.Key(VK_RIGHT);
        c = in.Key(VK_RETURN);
        Expect(c.size() == 1 && c[0].type == UiCommand::OpenInside && c[0].text == "bn.0.", "another order");
        in.state.insidePage = "bn.0.", in.state.inside = {}, in.state.inside.loading = true, in.Step();
        in.state.inside = AllShows(), in.state.inside.rows[0].here = false, in.state.inside.rows[1].here = true, in.Step();
        Expect(in.ui->Focused() == "found1", "stays on what was picked: " + in.ui->Focused());
        for (int k = 0; k < 60 && in.ui->Focused() != "found24"; ++k)
            in.Key(VK_TAB);
        c = in.Key(VK_RETURN);
        Expect(c.size() == 1 && c[0].text == "vs.5", "a show from there");
        const UiList shows = in.state.inside;
        in.state.insidePage = "vs.5", in.state.deeper = true, in.state.inside = Show(), in.Step();
        Expect(in.ui->Shown("findbackwords") == "Back" && in.ui->Find("abouthead", x, y), "and it says Back");
        One(in.Key(VK_BACK), UiCommand::LeaveInside, 0, "back");
        in.state.insidePage = "bn.0.", in.state.deeper = false, in.state.inside = shows, in.Step();
        Expect(in.ui->Focused() == "found24", "to the show in the list: " + in.ui->Focused());
        in.Key(VK_BACK);
        in.state.opened = false, in.state.insidePage.clear(), in.state.inside = {}, in.Step();
        Expect(in.ui->Focused() == "onair1", "and to the button: " + in.ui->Focused());
        in.Commands();

        in.Click("findfield");
        for (const char letter : std::string("tower"))
            in.ui->Text(letter);
        in.Step();
        c = in.Key(VK_RETURN);
        One(c, UiCommand::SearchTwitch, 0, "a search");
        Expect(!c.empty() && c[0].text == "tower", "of the words");
        in.state.twitch = As(in.state.onAir, player::AsTallGrid), in.Step();
        Expect(in.ui->Find("found0", x, y) && !in.ui->Find("onair0", x, y), "what it found takes the rows' place");
        c = in.Click("found2");
        One(c, UiCommand::OpenInside, 0, "a show from there");
        // a video that is opened now has no Crunchyroll beside it
        in.state = Sample(), in.state.accountOffered = true, in.state.started = 1, in.Step(), in.Key('Y');
        Expect(in.ui->Find("findfield", x, y) && in.Key(VK_RETURN).empty(), "its words stay on Home");
        in.ui->Text('k'), in.Step();
        One(in.Key(VK_RETURN), UiCommand::Search, 0, "the search there is YouTube's");
        in.state = Crunchyroll(player::TabBrowse, true), in.state.started = 1, in.Step();
        in.Click("findfield");
        c = in.Key(VK_RETURN);
        Expect(c.size() == 1 && c[0].type == UiCommand::SearchTwitch && c[0].text == "tower", "and back on Home they are there");
    }
    {
        // what a source shows by itself did not come: why, and a way to ask again; and "Asking" only while somebody is asked
        int x = 0, y = 0;
        UiState none = Crunchyroll(player::TabBrowse, true);
        none.onAir = {}, none.recent.clear(), none.recentNote.clear();
        for (const int source : { int(player::SourceCrunchyroll), int(player::SourceTwitch) })
        {
            none.source = source, none.recentFixed = source == player::SourceCrunchyroll;
            Input in(gpu, none);
            in.Key(VK_SHIFT), in.Take(); // used once: it is asked
            Expect(!in.ui->Find("acctnote", x, y) && !in.ui->Find("acctagain", x, y), "nobody was asked: nothing is said");
            in.state.onAir.loading = true, in.Step();
            Expect(in.ui->Find("acctnote", x, y) && !in.ui->Find("acctagain", x, y), "while it is asked: said so");
            in.state.onAir.loading = false, in.state.onAir.error = "It did not answer.", in.Step();
            Expect(in.ui->Find("acctnote", x, y) && in.ui->Find("findfield", x, y), "a failure: why, and the field stays");
            in.Take();
            One(in.Click("acctagain"), UiCommand::LookLive, 1, "Try again");
            const std::set<std::string> stops = Reach(in);
            Expect(stops.count("acctagain") == 1, "also with the keys");
        }
        none.source = player::SourceCrunchyroll, none.tab = player::TabRecents, none.recentFixed = true;
        none.recentKnown = false;
        Input in(gpu, none);
        in.Key(VK_SHIFT), in.Take();
        Expect(!in.ui->Find("norecent", x, y) && !in.ui->Find("recentagain", x, y), "its Recents before it was asked: nothing is said");
        in.state.recentKnown = in.state.recentFailed = true, in.state.recentNote = "The list did not load. It did not answer.", in.Step();
        Expect(in.ui->Find("norecent", x, y), "a failure is said there");
        in.Take();
        One(in.Click("recentagain"), UiCommand::LookLive, 1, "with Try again");
        // behind a message nothing is pasted
        in.state.cardHead = "?", in.state.cardYes = "Yes", in.state.cardNo = "No", in.Step(), in.Take();
        in.ui->Key('V', true, false);
        Expect(in.Take().empty(), "Ctrl+V behind a message");
    }
    {
        // the sources and the two tabs, with the mouse and with the keys
        int x = 0, y = 0;
        Input in(gpu, Home(true));
        One(in.Click("src2"), UiCommand::PickSource, player::SourceTwitch, "a click on a source");
        One(in.Click("tab1"), UiCommand::PickTab, player::TabBrowse, "a click on a tab");
        const auto lands = [&](int source, int tab, const std::string& id, const std::string& what) { // the player did as it was told
            in.state.source = source, in.state.tab = tab;
            in.Step();
            Expect(in.ui->Focused() == id, what + ": " + in.ui->Focused());
        };
        for (int k = 0; k < player::Sources; ++k)
        {
            in.ui->Key('1' + k, true, false);
            const auto c = in.Commands();
            if (k == player::SourceLocal)
                Expect(c.empty(), "the source that shows is not picked again");
            else
                One(c, UiCommand::PickSource, k, "Ctrl and a number");
            in.state.accountOffered = k != player::SourceCrunchyroll;
            lands(k, player::TabRecents, k == player::SourceCrunchyroll ? "src3" : "rec0", "the focus goes into the view");
        }
        Expect(in.ui->Find("blockedhead", x, y) && !in.ui->Find("tab0", x, y) && !in.ui->Find("rec0", x, y), "a source that cannot work: a sentence, no tabs");
        in.ui->Key(VK_TAB, true, false);
        Expect(in.Commands().empty(), "and none to change");
        lands(player::SourceLocal, player::TabRecents, "src3", "the focus stays on the bar");
        in.Key(VK_LEFT), in.Key(VK_LEFT), in.Key(VK_LEFT);
        Expect(in.ui->Focused() == "src0" && in.Key(VK_LEFT).empty() && in.ui->Focused() == "src0", "Left on the bar moves, and stops at its end");
        in.Key(VK_RIGHT);
        One(in.Key(VK_RETURN), UiCommand::PickSource, player::SourceYouTube, "only Enter picks");
        in.Key(VK_DOWN);
        Expect(in.ui->Focused() == "tab0", "Down to the tabs: " + in.ui->Focused());
        in.Key(VK_RIGHT);
        One(in.Key(VK_SPACE), UiCommand::PickTab, player::TabBrowse, "Space picks a tab");
        in.Key(VK_DOWN);
        Expect(in.ui->Focused() == "rec0", "Down to the first card: " + in.ui->Focused());
        in.Key(VK_RIGHT), in.Key(VK_RIGHT);
        Expect(in.ui->Focused() == "rec2", "Right along the cards: " + in.ui->Focused());
        in.Key(VK_UP);
        Expect(in.ui->Focused() == "tab0", "Up from the first row: " + in.ui->Focused());
        in.Key(VK_UP);
        Expect(in.ui->Focused() == "src0", "and to the bar: " + in.ui->Focused());
        in.ui->Key(VK_TAB, true, false);
        One(in.Commands(), UiCommand::PickTab, player::TabBrowse, "Ctrl+Tab");
        lands(player::SourceLocal, player::TabBrowse, "tab1", "the focus is on the new tab");
        for (const int back : { player::TabRecents, player::TabBrowse }) // from one tab to the other
        {
            in.ui->Key(VK_TAB, true, false);
            One(in.Commands(), UiCommand::PickTab, back, "Ctrl+Tab again");
            lands(player::SourceLocal, back, back == player::TabBrowse ? "tab1" : "tab0", "and it stays there");
            in.Step();
            Expect(!in.ui->Focused().empty(), "a frame later too");
        }
        in.Click("linkfield");
        in.Key(VK_ESCAPE);
        Expect(in.ui->Focused() == "tab1" && in.Key(VK_ESCAPE).empty() && in.Key(VK_BACK).empty(), "Escape leaves a field for the tabs, and then does nothing: " + in.ui->Focused());
        in.state.fullscreen = true;
        in.Step();
        One(in.Key(VK_ESCAPE), UiCommand::SetFullscreen, 0, "but it leaves full screen");
        One(in.Click("src1"), UiCommand::PickSource, player::SourceYouTube, "in full screen too");
        in.state.cardHead = "?", in.state.cardNo = "No";
        in.Step();
        in.ui->Key('2', true, false);
        in.ui->Key(VK_TAB, true, false);
        Expect(in.Commands().empty(), "nothing behind a message");
    }
    {
        // Recents: an entry goes away, the focus stays near; the whole list
        int x = 0, y = 0;
        Input in(gpu, Home(true));
        const auto removed = [&](const std::vector<UiCommand>& c, const std::string& path) {
            Expect(c.size() == 1 && c[0].type == UiCommand::RemoveRecent && c[0].text == path, "Remove " + path + (c.empty() ? "" : ", got " + c[0].text));
            std::erase_if(in.state.recent, [&](const UiRecent& r) { return r.path == path; });
            in.Step();
        };
        Expect(!in.ui->Find("recremove", x, y) && in.Key(VK_DELETE).empty(), "nothing in focus, nothing to remove");
        in.Point("rec2");
        in.Step();
        removed(in.Click("recremove"), "c");
        in.ui->MouseMove(2, 700);
        for (int k = 0; k < 20 && in.ui->Focused() != "rec1"; ++k)
            in.Key(VK_TAB);
        Expect(in.ui->Find("recremove", x, y), "Remove shows on the card in focus");
        removed(in.Key(VK_DELETE), "b");
        Expect(in.ui->Focused() == "rec1", "the next one has the focus: " + in.ui->Focused());
        removed(in.Key(VK_DELETE), "d");
        Expect(in.ui->Focused() == "rec0", "or the one before: " + in.ui->Focused());
        One(in.Click("clearlist"), UiCommand::ClearRecent, 0, "Clear this list");
        in.Key(VK_TAB, true);
        Expect(in.ui->Focused() == "rec0", "back on the card: " + in.ui->Focused());
        removed(in.Key(VK_DELETE), "a");
        Expect(in.ui->Focused() == "tab0" && in.ui->Find("norecent", x, y) && !in.ui->Find("clearlist", x, y), "or the tab: " + in.ui->Focused());
    }
    {
        // Browse of Local: a folder and back
        int x = 0, y = 0;
        Input in(gpu, Folders());
        for (int k = 0; k < 20 && in.ui->Focused() != "folder0"; ++k)
            in.Key(VK_TAB);
        in.Key(VK_DOWN);
        auto c = in.Key(VK_RETURN);
        Expect(in.ui->Focused() == "folder1" && c.size() == 1 && c[0].type == UiCommand::OpenFolder && c[0].text == "E:\\long", "Enter opens a folder");
        in.state.folder = "E:\\long", in.state.files = {}, in.state.files.loading = true;
        in.Step();
        Expect(in.ui->Focused() == "folderback" && !in.ui->Find("choose", x, y), "inside, waiting: " + in.ui->Focused());
        in.state.files = InFolder().files;
        in.Step();
        Expect(in.ui->Focused() == "file0", "its first video: " + in.ui->Focused());
        in.Key(VK_DOWN);
        c = in.Key(VK_RETURN);
        Expect(c.size() == 1 && c[0].type == UiCommand::PlayFile && c[0].text == "file 2", "Enter plays it");
        One(in.Key(VK_ESCAPE), UiCommand::LeaveFolder, 0, "Escape goes back");
        One(in.Key(VK_BACK), UiCommand::LeaveFolder, 0, "Backspace too");
        One(in.Click("folderback"), UiCommand::LeaveFolder, 0, "and the button");
        in.Key(VK_TAB);
        in.state.folder.clear(), in.state.files = {};
        in.Step();
        Expect(in.ui->Focused() == "folder1", "the folder it came from has the focus: " + in.ui->Focused());
        // a link that was pasted
        in.state.fill = "https://example.org/v", ++in.state.fills;
        in.Step();
        Expect(in.ui->Focused() == "linkfield", "a pasted link waits in its box: " + in.ui->Focused());
        c = in.Key(VK_RETURN);
        Expect(c.size() == 1 && c[0].type == UiCommand::OpenLink && c[0].text == "https://example.org/v", "Enter plays it");
    }
    {
        // Twitch's Browse on Home
        int x = 0, y = 0;
        UiState s = On(player::SourceTwitch, player::TabBrowse);
        s.accountOffered = true;
        Input in(gpu, s);
        Same(Reach(in), { "minbtn", "maxbtn", "closebtn", "src2", "tab1", "connect" }, "Twitch, not connected");
        One(in.Click("connect"), UiCommand::ConnectAccount, 0, "Connect");
        in.state.connected = true, in.state.accountName = "me", in.state.onAir.done = true;
        in.state.onAir.rows = { { "a", "a", "LIVE", nullptr, "a" }, { "b", "b", "LIVE", nullptr, "b" } };
        in.Step();
        in.Commands(); // it asks who is live
        Same(Reach(in), { "minbtn", "maxbtn", "closebtn", "src2", "tab1", "homeout", "findfield", "findgo", "onair0", "onair1" }, "Twitch, connected");
        One(in.Click("homeout"), UiCommand::SignOut, 0, "Sign out");
        in.Click("findfield");
        in.Key(VK_DOWN);
        Expect(in.ui->Focused() == "onair0", "Down from the field: " + in.ui->Focused());
        One(in.Key(VK_RETURN), UiCommand::PlayLive, 0, "a live channel");
        in.Key(VK_UP);
        Expect(in.ui->Focused() == "findfield", "Up from the first row: " + in.ui->Focused());
        in.Key(VK_UP);
        Expect(in.ui->Focused() == "tab1", "Up from the field: " + in.ui->Focused());
        // each source keeps the words of its own field
        in.Click("findfield");
        in.ui->Text('k');
        in.state.source = player::SourceYouTube;
        in.Step();
        in.Click("findfield");
        Expect(in.Key(VK_RETURN).empty(), "YouTube's field is empty");
        in.ui->Text('v');
        auto c = in.Key(VK_RETURN);
        Expect(c.size() == 1 && c[0].type == UiCommand::Search && c[0].text == "v", "a search of YouTube");
        in.state.source = player::SourceTwitch;
        in.Step();
        in.Click("findfield");
        in.Commands(); // it asks who is live
        c = in.Key(VK_RETURN);
        Expect(c.size() == 1 && c[0].type == UiCommand::SearchTwitch && c[0].text == "k", "Twitch's words are still there");
        in.state.accountOffered = in.state.connected = false, in.state.accountName.clear();
        in.Step();
        Expect(in.ui->Find("blockedtext", x, y) && !in.ui->Find("tab0", x, y) && !in.ui->Find("findfield", x, y), "a build without Twitch says so");
    }
    {
        // YouTube's Browse on Home: the channels, a search, an opened channel
        const std::string hostile = "<button id=\"evil\" data-cmd=\"close\">x</button>{{x}}";
        int x = 0, y = 0;
        UiState s = On(player::SourceYouTube, player::TabBrowse);
        s.channels = { { "One", "", "", nullptr, "cone", true }, { hostile, "", "", nullptr, "ctwo", true } };
        Input in(gpu, s);
        Expect(in.Commands().empty(), "showing it asks for nothing");
        Expect(!in.ui->Find("evil", x, y), "a channel's name is text");
        Same(Reach(in), { "minbtn", "maxbtn", "closebtn", "src1", "tab1", "findfield", "findgo", "chip0", "chip1", "openyt" }, "YouTube before a search");
        in.Click("findfield");
        in.Key(VK_DOWN);
        Expect(in.ui->Focused() == "chip0", "Down from the field: " + in.ui->Focused());
        in.Key(VK_RIGHT);
        Expect(in.ui->Focused() == "chip1", "Right to the next channel: " + in.ui->Focused());
        auto c = in.Key(VK_RETURN);
        Expect(c.size() == 1 && c[0].type == UiCommand::OpenInside && c[0].text == "ctwo", "Enter opens a channel");
        in.state.opened = true, in.state.insideHead = hostile, in.state.inside.loading = true;
        in.Step();
        Expect(in.ui->Focused() == "findback" && !in.ui->Find("findfield", x, y) && !in.ui->Find("chip0", x, y) && !in.ui->Find("openyt", x, y) && !in.ui->Find("evil", x, y), "inside, waiting: " + in.ui->Focused());
        in.state.inside = {}, in.state.inside.error = hostile;
        in.Step();
        Expect(!in.ui->Find("evil", x, y), "what went wrong is text");
        c = in.Click("findcancel");
        Expect(c.size() == 1 && c[0].type == UiCommand::OpenInside && c[0].text.empty(), "a failed list: once more");
        in.state.inside = As({}, player::AsGrid);
        for (int k = 0; k < 6; ++k)
            in.state.inside.rows.push_back({ "v", "", "1:00", nullptr, "link-" + std::to_string(k) });
        in.state.inside.sections[0].rows = 6;
        in.Key(VK_TAB);
        in.Step();
        in.Click("findback");
        in.Key(VK_DOWN);
        Expect(in.ui->Focused() == "found0", "Down from Back: " + in.ui->Focused());
        in.Key(VK_DOWN);
        Expect(in.ui->Focused() == "found4", "four beside each other: " + in.ui->Focused());
        c = in.Key(VK_RETURN);
        Expect(c.size() == 1 && c[0].type == UiCommand::PlayFound && c[0].text == "link-4", "a video plays");
        Expect(in.Key(VK_LEFT).empty(), "Left at the first card does not leave the list");
        One(in.Key(VK_ESCAPE), UiCommand::LeaveInside, 0, "Escape goes back");
        One(in.Key(VK_BACK), UiCommand::LeaveInside, 0, "Backspace too");
        One(in.Click("findback"), UiCommand::LeaveInside, 0, "and the button");
        in.Key(VK_TAB);
        in.state.opened = false, in.state.inside = {};
        in.Step();
        Expect(in.ui->Focused() == "chip1", "the channel it came from has the focus: " + in.ui->Focused());
        // Y brings the field, out of an opened list too
        in.state.opened = true, in.state.inside.loading = true;
        in.Step();
        in.Key('Y');
        One(in.Take(), UiCommand::LeaveInside, 0, "Y leaves the list first");
        in.state.opened = false, in.state.inside = {};
        in.Step(), in.Take(); // it was said again while the list was still there
        Expect(in.ui->Focused() == "findfield", "and the field is ready: " + in.ui->Focused());
        // the results take the channels' place, and give it back when the words are gone
        in.ui->Key('K', false, false), in.ui->Text('k');
        c = in.Key(VK_RETURN);
        Expect(c.size() == 1 && c[0].type == UiCommand::Search && c[0].text == "k", "a search");
        in.state.found = As({ .rows = { { hostile, hostile, "1:00", nullptr, "link-a" }, { "b", "b", "LIVE", nullptr, "link-b", false, true } } }, player::AsGrid);
        in.Step();
        Expect(in.ui->Find("found1", x, y) && !in.ui->Find("chip0", x, y) && in.ui->Find("openyt", x, y) && !in.ui->Find("evil", x, y), "the results");
        in.Key(VK_DOWN);
        in.Key(VK_UP);
        Expect(in.ui->Focused() == "findfield", "Up from the first card: " + in.ui->Focused());
        in.Key(VK_BACK);
        in.Step();
        Expect(in.ui->Find("chip0", x, y) && !in.ui->Find("found0", x, y), "no words: the channels again");
    }
    {
        // YouTube without its add-on: one pane, one button
        int x = 0, y = 0;
        UiState s = On(player::SourceYouTube, player::TabBrowse);
        s.channels = { { "One", "", "", nullptr, "cone", true } };
        s.addOnWhy = "It is needed.";
        {
            Input first(gpu, s);
            first.Key('Y');
            One(first.Key(VK_RETURN), UiCommand::GetAddOn, 0, "Y, Enter, as the first keys at all");
        }
        Input in(gpu, s);
        Same(Reach(in), { "minbtn", "maxbtn", "closebtn", "src1", "tab1", "addonget" }, "no add-on");
        in.Key('Y');
        Expect(in.ui->Focused() == "addonget", "Y goes to its button: " + in.ui->Focused());
        One(in.Key(VK_RETURN), UiCommand::GetAddOn, 0, "Download the add-on");
        in.state.addOnWhy.clear();
        in.Step();
        Expect(in.ui->Find("findfield", x, y) && in.ui->Find("chip0", x, y) && !in.ui->Find("addonget", x, y), "then the field");
    }
    {
        // a page of several sections, as a source may give it: heads are text, the rows are numbered through, a live one wears its tag
        const std::string hostile = "<button id=\"evil\" data-cmd=\"close\">x</button>{{x}}";
        int x = 0, y = 0;
        UiState s = On(player::SourceTwitch, player::TabBrowse);
        s.accountOffered = s.connected = true, s.accountName = "me", s.onAir.done = true;
        for (int k = 0; k < 10; ++k)
            s.onAir.rows.push_back({ hostile, hostile, "LIVE", nullptr, "l" + std::to_string(k), false, true });
        s.onAir.sections = { { player::AsPosters, hostile, hostile, "", 7 }, { player::AsList, hostile, "", hostile, 0 }, { player::AsPosters, "Two", "", "", 3 } };
        Input in(gpu, s);
        in.Commands();
        Expect(!in.ui->Find("evil", x, y), "heads, hints and what an empty one says are text");
        in.Click("findfield");
        in.Key(VK_DOWN);
        for (int k = 0; k < 6; ++k)
            in.Key(VK_RIGHT);
        Expect(in.ui->Focused() == "onair6", "Right goes to the row's end: " + in.ui->Focused());
        in.Key(VK_DOWN);
        const std::string below = in.ui->Focused();
        Expect(below == "onair7" || below == "onair8" || below == "onair9", "Down goes to the next section: " + below);
        auto c = in.Key(VK_RETURN);
        Expect(c.size() == 1 && c[0].type == UiCommand::PlayLive && c[0].text == "l" + below.substr(5), "and its own row plays");
        // the counts do not fit the rows: what is there is drawn, nothing more
        in.state.onAir.sections = { { player::AsGrid, "", "", "", 4 }, { 99, "", "", "", 50 } };
        in.Step();
        Expect(in.ui->Find("onair0", x, y) && !in.ui->Find("onair10", x, y), "counts and kinds that are wrong");
    }
    {
        // what is hidden is not pressed by Space or Enter
        UiState s = playing;
        s.found.done = true;
        s.found.rows = { { "a", "a", "1:00", nullptr, "link-a" }, { "b", "b", "1:00", nullptr, "link-b" } };
        Input in(gpu, s);
        in.Key('Y');
        in.Key(VK_DOWN);
        Expect(in.ui->Focused() == "found0", "a result has the focus");
        in.Key('G');
        One(in.Key(VK_SPACE), UiCommand::Pause, 0, "after G Space pauses");
        in.Key('G');
        in.state = AtEnd(true);
        in.state.more = {};
        in.state.more.error = "no";
        in.Step();
        in.Key(VK_RIGHT);
        Expect(in.ui->Focused() == "moreagain", "Right goes to the list's side: " + in.ui->Focused());
        One(in.Key(VK_RETURN), UiCommand::ListAgain, 0, "Try again");
        in.state.more = {};
        in.state.more.loading = true;
        in.Step();
        for (const UiCommand& c : in.Key(VK_SPACE))
            Expect(c.type == UiCommand::Play, "asked once, then Space plays again");
        // another list comes under the focus: it stays with the video or goes
        in.state.more = {};
        in.state.more.done = true;
        in.state.more.rows = s.found.rows;
        in.Step();
        in.Key(VK_RIGHT);
        in.Key(VK_DOWN);
        in.state.more.rows.insert(in.state.more.rows.begin(), { "new", "new", "1:00", nullptr, "link-new" });
        in.Step();
        auto c = in.Key(VK_RETURN);
        Expect(c.size() == 1 && c[0].type == UiCommand::PlayListed && c[0].text == "link-b", "the same video in the new list: " + in.ui->Focused() + (c.empty() ? "" : " " + c[0].text));
        in.state.more.rows.pop_back();
        in.Step();
        c = in.Key(VK_RIGHT);
        Expect(c.empty() && in.ui->Focused() == "more0", "its video is gone: from the start, " + in.ui->Focused());
        in.state.cardHead = "?", in.state.cardNo = "No";
        in.Step();
        Expect(in.Key(VK_BACK).empty(), "Backspace does nothing behind a message");
    }
    {
        // a playlist: beside the play button, and the next one's countdown
        int x = 0, y = 0;
        UiState s = playing;
        Input in(gpu, s);
        Expect(in.Key(VK_NEXT).empty() && !in.ui->Find("nextbtn", x, y), "no playlist, no next");
        in.state.inList = in.state.next = true;
        in.Step();
        One(in.Click("nextbtn"), UiCommand::NextVideo, 0, "next");
        One(in.Key(VK_NEXT), UiCommand::NextVideo, 0, "Page Down");
        Expect(in.Key(VK_PRIOR).empty(), "the first has none before it");
        in.state = AtEnd(true);
        in.state.inList = in.state.next = true, in.state.upNext = 5, in.state.upTitle = "<button id=\"evil\">x</button>";
        in.Step();
        Expect(!in.ui->Find("evil", x, y) && in.ui->Focused() == "playnow", "Play now has the focus: " + in.ui->Focused());
        One(in.Click("playnow"), UiCommand::NextVideo, 0, "Play now");
        One(in.Click("upcancel"), UiCommand::CancelNext, 0, "Cancel");
        One(in.Key(VK_ESCAPE), UiCommand::CancelNext, 0, "Escape stops the countdown first");
        One(in.Key('Y'), UiCommand::CancelNext, 0, "and so does the search");
        in.Key(VK_ESCAPE);
        in.Key(VK_ESCAPE);
        in.state.upNext = 0;
        in.Step();
        Expect(!in.ui->Find("upnext", x, y), "then it is gone");
        in.Key('Y');
        in.state.upNext = 5;
        in.Step();
        in.state.upNext = 0;
        One(in.Take(), UiCommand::CancelNext, 0, "a search that was open already stops it too");
        Expect(in.Key(VK_NEXT).empty(), "Page Down in the search opens nothing");
        in.state.upNext = 0;
        in.Step();
        in.Key(VK_ESCAPE);
        in.Key(VK_ESCAPE);
        One(in.Key(VK_ESCAPE), UiCommand::GoHome, 0, "and Escape goes home");
    }
    {
        // the connection to Twitch, in the search only
        int x = 0, y = 0;
        UiState s = playing;
        Input in(gpu, s);
        in.Key('Y'), in.ui->Text('y');
        Expect(!in.ui->Find("acct", x, y), "no sign-in without the player's registration");
        in.state.accountOffered = true;
        in.Step();
        Expect(!in.ui->Find("acct", x, y) && in.ui->Find("findfield", x, y), "YouTube's side is as it was");
        Expect(in.Click("findtw").empty() && !in.ui->Find("findfield", x, y), "Twitch's side without a connection: no field, nobody is asked");
        One(in.Click("connect"), UiCommand::ConnectAccount, 0, "Connect");
        in.state.signing = true, in.state.cardHead = "Connect", in.state.cardText = "wait", in.state.cardNo = "Cancel";
        in.Step();
        Expect(!in.ui->Find("signopen", x, y), "no steps before there is a code");
        in.state.signCode = "ABCDEFGH", in.state.signMinutes = 30;
        in.Step();
        Same(Reach(in), { "signopen", "signcopy", "cardno" }, "the sign-in's buttons");
        One(in.Click("signopen"), UiCommand::OpenSignIn, 0, "Twitch's page");
        One(in.Click("signcopy"), UiCommand::CopyCode, 0, "copy the code");
        One(in.Key(VK_ESCAPE), UiCommand::CardNo, 0, "Escape cancels");
        in.state.signing = false, in.state.signCode = in.state.cardHead = in.state.cardText = in.state.cardNo = "";
        in.state.connected = true, in.state.accountName = "<button id=\"evil\">x</button>";
        in.state.onAir.done = true;
        in.state.onAir.rows = { { in.state.accountName, in.state.accountName, "LIVE", nullptr }, { "b", "b", "LIVE", nullptr } };
        in.Step();
        Expect(in.ui->Find("signout", x, y) && in.ui->Find("findfield", x, y) && !in.ui->Find("connect", x, y) && !in.ui->Find("evil", x, y), "connected");
        One(in.Click("signout"), UiCommand::SignOut, 0, "Sign out");
        in.Click("findfield");
        in.Key(VK_DOWN);
        in.Key(VK_DOWN);
        One(in.Key(VK_RETURN), UiCommand::PlayLive, 1, "a live channel by the keys");
        in.Click("findfield");
        in.ui->Text('c');
        in.state.twitch.loading = true;
        in.Step();
        Expect(!in.ui->Find("acct", x, y), "a search takes its place");
        in.state.twitch = {};
        in.Key(VK_ESCAPE);
        in.Key(VK_ESCAPE);
        One(in.Key('Y'), UiCommand::LookLive, 0, "opening the search asks who is live");
        in.Key(VK_UP);
        Expect(in.ui->Focused() == "findtw", "Up goes to the side that shows: " + in.ui->Focused());
        in.Key(VK_LEFT);
        Expect(in.ui->Focused() == "findyt" && in.Key(VK_RETURN).empty() && in.ui->Focused() == "findfield", "the other side, by the keys");
        in.Key(VK_ESCAPE);
        in.Key(VK_ESCAPE);
        Expect(in.Key('Y').empty(), "YouTube's side does not ask Twitch");
    }
    {
        // the same with the mouse: a click puts the focus on what is inside the row, which has no name of its own
        int x = 0, y = 0;
        UiState s = playing;
        s.accountOffered = s.connected = true, s.accountName = "me", s.onAir.done = true;
        Input in(gpu, s);
        in.Key('Y'), in.Click("findtw"), in.Click("findfield");
        in.ui->Key('K', false, false), in.ui->Text('k');
        in.Click("findgo");
        in.state.twitch.done = true;
        in.state.twitch.rows = { { "g", "Game", "", nullptr, "game 1", true }, { "a", "Past videos", "", nullptr, "channel 1", true } };
        in.Step();
        for (const std::string& row : { "found0", "found1" })
        {
            const auto c = in.Click(row);
            Expect(c.size() == 1 && c[0].type == UiCommand::OpenInside && c[0].text == (row == "found0" ? "game 1" : "channel 1"), "a click opens a list: " + row);
            in.state.opened = true, in.state.inside.loading = true;
            in.Step();
            Expect(in.ui->Find("findback", x, y) && !in.ui->Find("found0", x, y), "inside, waiting, after a click");
            in.state.inside = {}, in.state.inside.done = true;
            in.state.inside.rows = { { "v1", "1:00", "", nullptr, "link-1" }, { "v2", "1:00", "", nullptr, "link-2" } };
            in.Step();
            Expect(in.ui->Find("found1", x, y), "its videos, after a click");
            One(in.Click("findback"), UiCommand::LeaveInside, 0, "back by the mouse");
            in.state.opened = false, in.state.inside = {};
            in.Step();
            Expect(in.ui->Find("found1", x, y), "the results again, after a click");
        }
    }
    {
        // rows that are clicked and then built anew: the end card's
        Input in(gpu, AtEnd(true));
        One(in.Click("more0"), UiCommand::PlayListed, 0, "a click on the channel's video");
        in.state.more.rows.clear();
        in.Step();
        One(in.Click("minis0"), UiCommand::OpenRecent, 0, "a click on a recent file");
        in.state.recent.clear();
        in.Step();
    }
    {
        // and the first page's
        Input in(gpu, Home(true));
        One(in.Click("rec0"), UiCommand::OpenRecent, 0, "a click on a recent card");
        in.state.recent.erase(in.state.recent.begin());
        in.Step();
    }
    {
        // Twitch's search: rows that play, rows that open a list, and back
        int x = 0, y = 0;
        UiState s = playing;
        s.accountOffered = s.connected = true, s.accountName = "me", s.onAir.done = true;
        Input in(gpu, s);
        in.Key('Y'), in.ui->Text('y');
        in.Key(VK_UP), in.Key(VK_RIGHT);
        One(in.Key(VK_RETURN), UiCommand::LookLive, 0, "Twitch's side asks who is live");
        Expect(in.ui->Focused() == "findfield", "and the field is ready: " + in.ui->Focused());
        in.ui->Key('K', false, false), in.ui->Text('k');
        auto c = in.Key(VK_RETURN);
        Expect(c.size() == 1 && c[0].type == UiCommand::SearchTwitch && c[0].text == "k", "Enter searches Twitch");
        in.state.twitch.loading = true;
        in.Step();
        One(in.Click("findcancel"), UiCommand::StopTwitch, 0, "Cancel");
        in.state.twitch = {}, in.state.twitch.done = true;
        const std::string hostile = "<button id=\"evil\">x</button>";
        in.state.twitch.rows = { { hostile, hostile, "", nullptr, "game 1", true }, { "a", "LIVE", "", nullptr, "live-a" }, { "a", "Past videos", "", nullptr, "channel 1", true } };
        in.Step();
        Expect(!in.ui->Find("evil", x, y), "names are text");
        in.Click("findfield");
        in.Key(VK_DOWN), in.Key(VK_DOWN);
        Expect(in.Key(VK_RIGHT).empty(), "Right on a row that plays does nothing");
        c = in.Key(VK_RETURN);
        Expect(c.size() == 1 && c[0].type == UiCommand::PlayFound && c[0].text == "live-a", "a live row plays");
        in.Key(VK_DOWN);
        c = in.Key(VK_RIGHT);
        Expect(c.size() == 1 && c[0].type == UiCommand::OpenInside && c[0].text == "channel 1", "Right opens a list");
        in.state.opened = true, in.state.inside.loading = true, in.state.insideHead = hostile;
        in.Step();
        Expect(in.ui->Focused() == "findback" && !in.ui->Find("findfield", x, y) && !in.ui->Find("findtw", x, y) && !in.ui->Find("found0", x, y), "inside, waiting: " + in.ui->Focused());
        in.state.inside = {}, in.state.inside.done = true;
        in.state.inside.rows = { { "v1", "1:00", "", nullptr, "link-1" }, { "v2", "1:00", "", nullptr, "link-2" } };
        in.Step();
        Expect(in.ui->Focused() == "found0" && !in.ui->Find("evil", x, y), "its first row: " + in.ui->Focused());
        in.Key(VK_DOWN);
        c = in.Key(VK_RETURN);
        Expect(c.size() == 1 && c[0].type == UiCommand::PlayFound && c[0].text == "link-2", "a video plays");
        One(in.Key(VK_LEFT), UiCommand::LeaveInside, 0, "Left goes back");
        One(in.Key(VK_ESCAPE), UiCommand::LeaveInside, 0, "Escape too");
        One(in.Click("findback"), UiCommand::LeaveInside, 0, "and the button");
        in.Key(VK_TAB);
        in.state.opened = false, in.state.inside = {};
        in.Step();
        Expect(in.ui->Focused() == "found2", "the row it came from has the focus: " + in.ui->Focused());
        in.Key(VK_UP);
        Expect(in.ui->Focused() == "found1", "and the arrows go on: " + in.ui->Focused());
        in.state.opened = true, in.state.inside.done = true, in.state.inside.error = "no";
        in.Step();
        One(in.Click("findcancel"), UiCommand::OpenInside, 0, "a failed list: once more");
        in.state.inside = {}, in.state.inside.loading = true;
        in.Click("findclose");
        const UiState search = in.state;
        in.state = AtEnd(true);
        in.state.accountOffered = true, in.state.connected = true, in.state.accountName = "me", in.state.opened = true, in.state.twitch = search.twitch;
        in.Step();
        in.Key(VK_RIGHT), in.Key(VK_LEFT);
        Expect(in.ui->Focused() == "again" && in.Key(VK_LEFT).empty(), "Left on the end card leaves the opened list alone: " + in.ui->Focused());
        in.state = search;
        in.Step();
        in.Key('Y');
        Expect(in.ui->Find("findback", x, y) && in.ui->Focused() == "findback", "opened again while the list is on its way: " + in.ui->Focused());
        in.state.connected = false, in.state.accountName.clear(), in.state.opened = false, in.state.twitch = in.state.inside = {};
        in.Step();
        Expect(!in.ui->Find("found0", x, y) && in.ui->Find("connect", x, y), "signed out: nothing of it is left");
        in.Key(VK_ESCAPE);
        Expect(!in.ui->Find("find", x, y), "Escape closes the search");
    }
    {
        const std::string hostile = "<button id=\"evil\" data-cmd=\"close\">x</button>{{x}} & \"q\" '{}'";
        int x = 0, y = 0;
        UiState s = AtEnd(true);
        s.channel = s.title = hostile;
        s.more.rows = { { hostile, hostile, hostile, nullptr } };
        s.found = s.more;
        s.recent = { { "a", hostile, hostile, 0.5f, nullptr } };
        Input in(gpu, s);
        Expect(!in.ui->Find("evil", x, y), "titles in the lists are text");
        in.Key('Y');
        Expect(!in.ui->Find("evil", x, y), "and in the search");
        in.state.more.error = in.state.found.error = hostile;
        in.Step();
        Expect(!in.ui->Find("evil", x, y), "and what went wrong");
        in.state.cardHead = in.state.cardLink = hostile;
        in.Step();
        Expect(in.ui->Find("cardlink", x, y) && !in.ui->Find("evil", x, y), "and a copied link");
    }
    {
        // Home after the player: a focused button that is gone does not keep Tab among its hidden neighbours
        Input in(gpu, playing);
        in.Key(VK_TAB), in.Key(VK_TAB);
        in.state = Home(false);
        in.Step();
        in.Take();
        in.Key(VK_TAB);
        Expect(in.ui->Focused() == "minbtn", "Tab starts anew on Home: " + in.ui->Focused());
    }
    {
        // file names are untrusted text
        UiState odd = playing;
        odd.title = "<button data-cmd=\"close\">{{x}}</button> & \"quotes\"";
        Input in(gpu, odd);
        int x = 0, y = 0;
        Expect(in.ui->Find("title", x, y), "title shown");
        in.ui->MouseMove(x, y);
        in.ui->MouseDown(0);
        in.ui->MouseUp(0);
        Expect(in.Take().empty(), "a title is text, not markup");
    }
}

// Frames in flight, states changing, the window resized: nothing may upset the debug layer.
void Debug(Gpu& gpu)
{
    Screen screen(gpu);
    auto ui = MakeUi(gpu);
    const uint32_t sizes[][2] = { { 1280, 720 }, { 2560, 1440 }, { 853, 480 }, { 1920, 1080 }, { 640, 360 } };
    double time = 0;
    for (int frame = 0; frame < 1000; ++frame)
    {
        if (frame % 50 == 0)
        {
            const auto& size = sizes[frame / 50 % std::size(sizes)];
            screen.Resize(size[0], size[1], nullptr);
            ui->Resize(size[0], size[1], frame / 50 % 3 == 2 ? 1.5f : 1.0f);
        }
        UiState s = frame / 100 % 3 == 2 ? Home(frame % 200 < 100) : Sample(); // new thumbnails each time
        s.animate = true;
        s.source = frame / 25 % 4, s.tab = frame / 50 % 2, s.accountOffered = frame / 200 % 2 == 0;
        if (s.source == player::SourceYouTube)
            s.found = Videos(20, true);
        s.position = frame;
        s.paused = frame / 100 % 2 == 0;
        if (frame % 90 == 0)
            ui->Key('G', false, false);
        if (frame % 130 == 0)
            ui->Key('S', false, false);
        if (frame % 7 == 0)
            ui->Key(VK_TAB, false, false);
        ui->MouseMove(frame * 13 % screen.width, frame * 7 % screen.height);
        ui->TakeCommands();
        ui->Update(s, time += 0.05);
        screen.Draw(*ui);
    }
    screen.Wait(screen.value);
    printf("1000 frames, %llu debug layer errors\n", gpu.DebugErrors());
    Expect(gpu.DebugErrors() == 0, "debug layer");
}

void Bench(Gpu& gpu)
{
    Screen screen(gpu);
    screen.Resize(2560, 1440, nullptr);
    auto ui = MakeUi(gpu);
    ui->Resize(2560, 1440, 1);
    UiState s = Sample();
    s.paused = false;
    ui->Key('G', false, false);
    std::vector<double> update, record, work;
    double time = 0;
    for (int frame = 0; frame < 660; ++frame)
    {
        s.position += 1.0 / 144;
        ui->MouseMove(1200 + frame % 2 * 4, 700); // controls stay shown
        const auto start = std::chrono::steady_clock::now();
        ui->Update(s, time += 1.0 / 144);
        const double u = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        double g = 0, r = 0;
        screen.Draw(*ui, &g, &r);
        if (frame >= 60)
            update.push_back(u), record.push_back(r), work.push_back(g);
    }
    const auto report = [](const char* name, std::vector<double> v) {
        std::sort(v.begin(), v.end());
        printf("%-22s median %.3f ms, 99th %.3f ms, longest %.3f ms\n", name, v[v.size() / 2], v[v.size() * 99 / 100], v.back());
    };
    printf("%ls, 2560x1440, controls and panel shown, %zu frames\n", gpu.Name().c_str(), work.size());
    report("CPU update and layout", update);
    report("CPU recording", record);
    report("GPU", work);
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    try
    {
        Check(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "COM");
        const std::wstring mode = argc > 1 ? argv[1] : L"";
        Gpu gpu(mode == L"debug" || mode == L"input");
        if (mode == L"shots" && argc > 2)
        {
            Image behind;
            if (argc > 3)
                behind = LoadPng(argv[3]);
            Shots(gpu, argv[2], argc > 3 ? &behind : nullptr);
        }
        else if (mode == L"input")
        {
            Inputs(gpu);
            Expect(gpu.DebugErrors() == 0, "debug layer");
        }
        else if (mode == L"debug")
            Debug(gpu);
        else if (mode == L"bench")
            Bench(gpu);
        else
        {
            puts("ui_test shots <folder> [background.png] | input | debug | bench");
            return 2;
        }
        Expect(messages.empty(), "no messages from the UI (" + std::to_string(messages.size()) + ")");
    }
    catch (const std::exception& e)
    {
        printf("ERROR %s\n", e.what());
        return 1;
    }
    printf("%d failures\n", failures);
    return failures ? 1 : 0;
}
