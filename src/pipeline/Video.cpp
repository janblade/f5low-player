// The video thread: decode, colour, smaller if the screen is smaller (or larger by AI if asked for), Optical F5Low and the cut, Neural Rendering; then the
// picture is ready to be shown and, when pictures are to be made between, goes on to the generator.
#include "State.h"
#include "fg/Motion.h"
#include "media/YuvToRgb.h"
#include "nr/NeuralRendering.h"
#include "upscale/AiUpscale.h"
#include "upscale/ComputePass.h"

#include <cmath>
#include <cstdio>
#include <thread>

namespace
{
// Each pixel is the average of the area it covers.
const char kShrink[] = R"(
cbuffer C : register(b0) { uint2 size; float2 step; };
Texture2D<float4> In : register(t0);
RWTexture2D<float4> Out : register(u0);

[numthreads(8, 8, 1)]
void main(uint2 id : SV_DispatchThreadID)
{
    if (any(id >= size))
        return;
    float2 from = id * step, to = from + step;
    float3 sum = 0;
    float area = 0;
    for (int y = int(from.y); y < to.y; ++y)
        for (int x = int(from.x); x < to.x; ++x)
        {
            float w = (min(to.x, x + 1) - max(from.x, x)) * (min(to.y, y + 1) - max(from.y, y));
            sum += In.Load(int3(x, y, 0)).rgb * w;
            area += w;
        }
    Out[id] = float4(sum / area, 1);
}
)";

constexpr auto kUav = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
constexpr auto kCommon = D3D12_RESOURCE_STATE_COMMON;
constexpr uint32_t kLeastSide = 128; // of a picture that is worked on, pixels

// The size pictures are worked on: the source's, or what fits the limit as it will be seen. most: how many times larger
// than the source it may be.
std::pair<uint32_t, uint32_t> Fit(const Picture& p, uint32_t maxWidth, uint32_t maxHeight, double most)
{
    if (p.rotation % 180 != 0)
        std::swap(maxWidth, maxHeight);
    double scale = maxWidth > 0 && maxHeight > 0 ? most : 1;
    if (maxWidth > 0)
        scale = std::min(scale, maxWidth / (p.width * p.pixelAspect));
    if (maxHeight > 0)
        scale = std::min(scale, maxHeight / static_cast<double>(p.height));
    if (scale >= 1 && scale < 1.02) // a few pixels are not worth it
        return { p.width, p.height };
    const auto even = [&](uint32_t v) { return std::max(2u, static_cast<uint32_t>(std::lround(v * scale)) & ~1u); };
    return { even(p.width), even(p.height) };
}

// Neural Rendering being started on a thread of its own (it takes seconds; the pictures go on without it meanwhile).
// Nothing of the player is used there, so a start that is no longer wanted, or one that hangs, is simply left behind.
struct NeuralStart
{
    std::unique_ptr<Gpu> gpu; // before nr: it lives longer
    std::unique_ptr<NeuralRendering> nr;
    std::string why; // why it could not start
    std::atomic<bool> done = false;
    uint32_t width = 0, height = 0;
    uint64_t serial = 0, file = 0;
};

// NVIDIA's model where it runs, else the port.
void StartNeural(NeuralStart& start, const std::wstring& folder, bool nvidia, float strength)
{
    for (const bool port : { false, true })
    {
        const std::wstring engine = folder + (port ? L"port" : L"forwarder") + L"\\nvngx.dll_dlssnr.dll";
        if ((!port && !nvidia) || GetFileAttributesW(engine.c_str()) == INVALID_FILE_ATTRIBUTES)
            continue;
        try
        {
            NrSettings settings;
            settings.width = start.width;
            settings.height = start.height;
            settings.model = port ? 0.5f : 1.0f;
            settings.intensity = strength;
            start.nr = std::make_unique<NeuralRendering>(*start.gpu, engine, folder + L"model\\nvngx_dlssnr.dll", settings);
            return;
        }
        catch (const std::exception& e)
        {
            start.why = e.what();
        }
    }
}

struct Video
{
    State& s;
    uint64_t& file; // the one being worked on
    std::unique_ptr<Gpu> gpu;
    std::unique_ptr<Decoder> decoder;
    std::unique_ptr<YuvToRgb> convert;

    // For one size and format
    std::shared_ptr<Pool> colors, motions;
    ComPtr<ID3D12Resource> full, rgb; // the source size before it is made smaller; the picture Neural Rendering reads
    uint32_t sourceWidth = 0, sourceHeight = 0;
    std::unique_ptr<ComputePass> shrink;
    std::unique_ptr<AiUpscale> ai; // for this size
    bool aiOver = false;           // it gave up with this file, until it is asked for anew
    uint64_t aiAsked = 0;          // State's, when it was last tried
    Times aiShare;                 // of the time a picture is shown, how much it took
    double aiRate = 1;             // the speed those are for
    uint32_t aiMostWidth = 0, aiMostHeight = 0; // the screen it was tried for
    std::unique_ptr<Motion> motion;
    bool pqMotion = false;
    bool neuralAsked = false; // for the picture before
    std::shared_ptr<NeuralStart> neural, starting; // in use; being started
    uint64_t nrFailed = 0; // the settings it failed with
    uint32_t nrLate = 0;   // pictures dropped as too late since nrLateFrom, with it or AI upscale on
    double nrLateFrom = 0;

    uint64_t epoch = 0;
    bool first = true;     // nothing published in this epoch yet
    bool moving = false;   // the estimator saw the picture before this one
    bool broken = false;   // the next picture has nothing in common with the last handed on
    double previous = 0, expected = 0; // times of the pictures before: they always rise (the reader repairs jumps)
    double published = 0;  // when
    uint64_t index = 0;

    void Release()
    {
        neural.reset();
        motion.reset();
        shrink.reset();
        colors.reset();
        motions.reset();
        full.Reset();
        rgb.Reset();
    }

    void Prepare(const Picture& p, uint32_t w, uint32_t h, DXGI_FORMAT format)
    {
        const bool same = colors && colors->width == w && colors->height == h && colors->format == format && sourceWidth == p.width &&
                          sourceHeight == p.height && pqMotion == p.color.pq;
        if (same)
            return;
        gpu->WaitIdle();
        Release();
        sourceWidth = p.width;
        sourceHeight = p.height;
        pqMotion = p.color.pq;
        colors = std::make_shared<Pool>(*s.root, w, h, format, kUav);
        if (w != p.width || h != p.height)
        {
            full = gpu->Texture(p.width, p.height, format, kUav);
            shrink = std::make_unique<ComputePass>(*gpu, ComputePass::Compile(kShrink, sizeof(kShrink) - 1, "main").Get(), 1, 4, 1);
        }
        broken = true;
    }

    // Not again with this file, unless the user asks for it anew.
    void AiOver(const char* why, const std::string& detail)
    {
        gpu->WaitIdle();
        ai.reset();
        aiOver = true;
        nrLate = 0;
        std::lock_guard lock(s.m);
        if (file != s.file)
            return;
        s.status.aiProblem = why;
        s.status.detail = "AI upscale: " + detail;
        s.prepare = {}; // the rest is judged without it
        s.workWidth = s.workHeight = 0; // the next picture says
        s.LessToDo(true);
    }

    bool Ai(uint32_t w, uint32_t h, uint32_t outW, uint32_t outH, bool fail)
    {
        if (ai && ai->Is(w, h, outW, outH))
            return true;
        gpu->WaitIdle(); // the old one's work
        ai.reset();
        aiShare = {};
        nrLate = 0;
        {
            std::lock_guard lock(s.m);
            s.prepare = {};
        }
        try
        {
            if (fail)
                throw std::runtime_error("made to fail");
            ai = std::make_unique<AiUpscale>(*gpu, w, h, outW, outH);
            return true;
        }
        catch (const std::exception& e)
        {
            AiOver("Does not work here with this video", e.what());
            return false;
        }
    }

    // The one for this size if it is there; else one is started, or its result taken.
    NeuralRendering* Neural(uint32_t w, uint32_t h, float strength, uint64_t serial)
    {
        if (starting && starting->done)
        {
            const std::shared_ptr<NeuralStart> result = std::move(starting);
            const bool current = result->width == w && result->height == h;
            std::lock_guard lock(s.m);
            if (result->nr && current)
            {
                neural = result;
                s.neuralUnavailable.clear();
                s.status.neuralProblem.clear();
            }
            else if (!result->nr && current && result->file == file && file == s.file) // an earlier file's failure says nothing
            {
                nrFailed = result->serial;
                NeuralOver("Does not work here with this video", result->why);
            }
        }
        if (!neural && !starting && nrFailed != serial)
        {
            starting = std::make_shared<NeuralStart>();
            starting->width = w;
            starting->height = h;
            starting->serial = serial;
            starting->file = file;
            starting->gpu = s.root->NewContext();
            std::thread(
                [start = starting, folder = s.folder + L"\\nr\\", nvidia = s.nvidia, strength]
                {
                    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
                    StartNeural(*start, folder, nvidia, strength);
                    start->done = true;
                    if (com)
                        CoUninitialize();
                })
                .detach();
        }
        return neural ? neural->nr.get() : nullptr;
    }

    // Under s.m. Off until the next file.
    void NeuralOver(const char* why, const std::string& detail, bool slow = false)
    {
        s.status.neuralProblem = why;
        s.status.detail = "Neural Rendering: " + detail;
        if (file == s.file)
            s.neuralUnavailable = why, s.neuralSlow = slow;
    }

    void NeuralProblem(const std::string& why)
    {
        std::lock_guard lock(s.m);
        s.status.neuralProblem = why;
    }

    void Show(Picture& p)
    {
        const double start = State::Now();
        PlayerSettings settings;
        uint64_t serial;
        uint32_t wanted;
        double target;
        uint64_t tryAi;
        bool generatorStarts;
        {
            std::lock_guard lock(s.m);
            if (epoch != s.epoch)
                return;
            settings = s.settings;
            serial = s.settingsSerial;
            wanted = s.Wanted();
            target = s.target;
            tryAi = s.aiAsked;
            generatorStarts = s.starting;
        }

        if (!(p.pixelAspect >= 0.1 && p.pixelAspect <= 10)) // a broken header
            p.pixelAspect = 1;

        // Media time, rising whatever the file says
        double seconds = p.seconds;
        const double duration = p.duration > 0 ? std::min(p.duration, 10.0) : 1.0 / 25;
        bool gap = false;
        if (!first && seconds <= previous)
            seconds = previous + 0.001;
        else if (!first)
            gap = seconds - expected > kLongGap;
        const bool late = !first && seconds + duration < s.clock.Now() - 0.15 && !s.clock.Paused() && start - published < 0.1;
        previous = seconds;
        expected = seconds + duration;
        if (late) // too late to be shown: straight to the next one
        {
            broken = true;
            moving = false;
            // a second of dropped pictures within some seconds: too much. A single hitch drops a few at most
            const bool heavy = neural || ai;
            if (heavy && start - nrLateFrom > 5)
                nrLate = 0, nrLateFrom = start;
            // not when the file or the server was what stalled: then it is not the work on a picture that takes long
            double median;
            size_t known;
            {
                std::lock_guard lock(s.m);
                median = s.prepare.Median();
                known = s.prepare.last.size();
            }
            bool tooSlow = heavy && ++nrLate * duration >= 1 && known >= 5 && median > 600 * duration / s.clock.Rate();
            if (tooSlow && ai) // it goes first: Neural Rendering may do well without the larger pictures
            {
                AiOver("Too slow on this computer for this video", "pictures dropped, " + std::to_string(median) + " ms per picture");
                tooSlow = false;
            }
            if (tooSlow)
            {
                gpu->WaitIdle();
                neural.reset();
            }
            std::lock_guard lock(s.m);
            ++s.status.late;
            if (tooSlow)
            {
                nrLate = 0;
                nrFailed = serial;
                NeuralOver("Too slow on this computer for this video", "pictures dropped", true);
            }
            return;
        }

        // AI upscale: what is not enlarged needs none
        if (aiAsked != tryAi || aiMostWidth != settings.maxWidth || aiMostHeight != settings.maxHeight)
        {
            aiAsked = tryAi;
            aiMostWidth = settings.maxWidth;
            aiMostHeight = settings.maxHeight;
            aiOver = false;
        }
        std::pair<uint32_t, uint32_t> size = Fit(p, settings.maxWidth, settings.maxHeight, 1);
        const char* aiProblem = "";
        bool enlarge = false, idle = false;
        if (settings.ai && !aiOver)
        {
            const std::pair<uint32_t, uint32_t> larger = Fit(p, settings.maxWidth, settings.maxHeight, 2);
            if (larger.first <= p.width)
                idle = true; // as large as the screen already
            else if (p.color.pq || p.color.hlg)
                aiProblem = "Does not work with HDR video yet";
            else if (std::min(p.width, p.height) < kLeastSide)
                aiProblem = "This video is too small for it";
            else if (Ai(p.width, p.height, larger.first, larger.second, settings.slowAi == UINT32_MAX))
            {
                enlarge = true;
                size = larger;
            }
        }
        if (ai && !enlarge)
        {
            gpu->WaitIdle();
            ai.reset();
        }
        if (!aiOver)
        {
            std::lock_guard lock(s.m);
            if (file == s.file)
            {
                s.status.aiProblem = aiProblem;
                s.status.aiIdle = idle;
            }
        }
        // The generators take 10 bits for HDR10 only, Neural Rendering 8 bits only: SDR (and HLG) pictures are 8-bit
        const DXGI_FORMAT format = p.color.pq ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
        std::shared_ptr<Held> shown;
        while (!shown)
            try
            {
                Prepare(p, size.first, size.second, format);
                if (settings.neural && !p.color.pq && !rgb)
                    rgb = gpu->Texture(size.first, size.second, format, kUav);
                shown = std::make_shared<Held>(colors);
            }
            catch (const std::exception& e)
            {
                if (!enlarge || FAILED(gpu->Device()->GetDeviceRemovedReason()))
                    throw;
                enlarge = false; // too little memory for the larger ones
                size = Fit(p, settings.maxWidth, settings.maxHeight, 1);
                AiOver("Not enough graphics memory for this video", e.what());
            }
        const uint32_t w = size.first, h = size.second;
        // Tiny pictures are only shown: a 48x48 one with Neural Rendering hung the graphics driver
        const uint32_t side = std::min(w, h);
        if (side < kLeastSide)
            wanted = 0;
        const bool asked = settings.neural && !p.color.pq && side >= kLeastSide;
        neuralAsked = asked;
        if (settings.neural && p.color.pq)
            NeuralProblem("Does not work with HDR video yet");
        else if (settings.neural && !asked)
            NeuralProblem("This video is too small for it");
        {
            std::lock_guard lock(s.m);
            if (file == s.file)
                s.workWidth = w, s.workHeight = h;
            s.sourcesAhead = std::clamp(static_cast<size_t>(kAheadBytes / (uint64_t { w } * h * 4 * (wanted + 1))), kLeastAhead, kMostAhead);
        }
        NeuralRendering* const nr = asked ? Neural(w, h, settings.neuralStrength, serial) : nullptr;
        if (!settings.neural)
        {
            neural.reset();
            NeuralProblem("");
        }
        if (nr)
            nr->SetIntensity(settings.neuralStrength);

        ID3D12Resource* converted = shown->texture.Get();
        if (nr)
        {
            converted = rgb.Get();
        }
        ID3D12GraphicsCommandList* list = gpu->Begin();
        if (enlarge)
        {
            convert->Record(list, p, full.Get());
            ID3D12Resource* const larger = ai->Record(list, full.Get());
            Gpu::Barrier(list, larger, kCommon, D3D12_RESOURCE_STATE_COPY_SOURCE);
            Gpu::Barrier(list, converted, kCommon, D3D12_RESOURCE_STATE_COPY_DEST);
            list->CopyResource(converted, larger);
            Gpu::Barrier(list, converted, D3D12_RESOURCE_STATE_COPY_DEST, kCommon);
            Gpu::Barrier(list, larger, D3D12_RESOURCE_STATE_COPY_SOURCE, kCommon);
        }
        else if (full)
        {
            constexpr auto kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
            constexpr auto kWrite = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            convert->Record(list, p, full.Get());
            Gpu::Barrier(list, full.Get(), kCommon, kRead);
            Gpu::Barrier(list, converted, kCommon, kWrite);
            const float step[4] = { 0, 0, static_cast<float>(p.width) / w, static_cast<float>(p.height) / h };
            uint32_t constants[4] = { w, h };
            memcpy(&constants[2], &step[2], 8);
            shrink->Record(list, 0, { full.Get() }, converted, constants, (w + 7) / 8, (h + 7) / 8);
            Gpu::Barrier(list, converted, kWrite, kCommon);
            Gpu::Barrier(list, full.Get(), kRead, kCommon);
        }
        else
            convert->Record(list, p, converted);
        const double sent = State::Now();
        gpu->Run();
        if (enlarge && settings.slowAi)
            Sleep(settings.slowAi);
        // Not paused: a card at rest is slow, and nothing is in a hurry then. Nor while something else starts
        if (enlarge && !first && !s.clock.Paused() && !starting && !generatorStarts)
        {
            // What it leaves has to do for the pictures in between, the window and the rest: with half the time gone
            // on a run of pictures the next ones are enlarged plainly
            if (const double rate = s.clock.Rate(); rate != aiRate)
                aiShare = {}, aiRate = rate;
            aiShare.Add((State::Now() - sent) * aiRate / duration);
            if (aiShare.last.size() >= 24 && aiShare.Median() > 0.5)
                AiOver("Too slow on this computer for this video", std::to_string(aiShare.Median()) + " of the time per picture");
        }

        const bool generate = wanted > 0;
        ID3D12Resource* vectors = nullptr;
        bool reset = first || gap || broken;
        if (generate || nr)
        {
            try
            {
                if (!motion)
                {
                    auto pool = std::make_shared<Pool>(*s.root, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D12_RESOURCE_FLAG_NONE);
                    motion = std::make_unique<Motion>(*gpu, w, h, format, p.color.pq);
                    motions = std::move(pool); // both or neither
                    moving = false;
                }
                if (!moving || reset)
                    motion->Reset();
                const Motion::Result result = motion->Next(converted);
                vectors = result.motion;
                if (result.cut && moving && !reset)
                {
                    std::lock_guard lock(s.m);
                    ++s.status.cuts;
                }
                reset = reset || result.cut;
                moving = true;
            }
            catch (const std::exception& e)
            {
                moving = false;
                if (enlarge && ai && SUCCEEDED(gpu->Device()->GetDeviceRemovedReason()))
                    AiOver("Not enough graphics memory for this video", e.what());
                std::lock_guard lock(s.m);
                s.status.generationProblem = "the movement in this video could not be measured";
                s.status.detail = e.what();
            }
        }
        else
            moving = false;

        if (nr)
        {
            ID3D12Resource* result = nullptr;
            if (vectors)
            {
                try
                {
                    list = gpu->Begin();
                    result = nr->Record(list, converted, vectors, reset);
                    list->CopyResource(shown->texture.Get(), result); // both rest in COMMON
                    Gpu::Barrier(list, shown->texture.Get(), D3D12_RESOURCE_STATE_COPY_DEST, kCommon);
                    gpu->Run();
                }
                catch (const std::exception& e)
                {
                    result = nullptr;
                    gpu->WaitIdle();
                    neural.reset();
                    nrFailed = serial;
                    std::lock_guard lock(s.m);
                    NeuralOver("Stopped working with this video", e.what());
                }
            }
            if (!result) // the picture without it
            {
                list = gpu->Begin();
                list->CopyResource(shown->texture.Get(), converted);
                Gpu::Barrier(list, shown->texture.Get(), D3D12_RESOURCE_STATE_COPY_DEST, kCommon);
                gpu->Run();
            }
        }

        std::unique_ptr<Prepared> next;
        if (generate && vectors)
        {
            next = std::make_unique<Prepared>();
            next->colors = colors;
            next->motions = motions;
            try
            {
                next->picture = colors->textures.Take();
                next->motion = motions->textures.Take();
            }
            catch (const std::exception& e)
            {
                if (!ai || FAILED(gpu->Device()->GetDeviceRemovedReason()))
                    throw;
                AiOver("Not enough graphics memory for this video", e.what());
                next.reset();
            }
        }
        if (next)
        {
            list = gpu->Begin();
            list->CopyResource(next->picture.Get(), shown->texture.Get());
            Gpu::Barrier(list, next->picture.Get(), D3D12_RESOURCE_STATE_COPY_DEST, kCommon);
            list->CopyResource(next->motion.Get(), vectors);
            Gpu::Barrier(list, next->motion.Get(), D3D12_RESOURCE_STATE_COPY_DEST, kCommon);
            gpu->Run();
            next->file = file;
            next->epoch = epoch;
            next->index = ++index;
            next->seconds = seconds;
            next->duration = duration;
            next->sourceWidth = p.width;
            next->sourceHeight = p.height;
            next->ai = enlarge;
            next->pixelAspect = p.pixelAspect;
            next->rotation = p.rotation;
            next->color = p.color;
            next->reset = reset;
        }

        const bool worked = nr && nrFailed != serial;
        shown->seconds = seconds;
        shown->duration = duration;
        shown->sourceWidth = p.width;
        shown->sourceHeight = p.height;
        shown->ai = enlarge;
        shown->pixelAspect = p.pixelAspect;
        shown->rotation = p.rotation;
        shown->color = p.color;

        std::unique_lock lock(s.m);
        if (epoch != s.epoch)
            return;
        // Containers that land after the place asked for: go back further
        if (first && decoder->Overshot() && target - s.back > 0)
        {
            s.NewEpoch(target, s.back > 0 ? s.back * 4 : 1);
            return;
        }
        s.prepare.Add((State::Now() - start) * 1000);
        s.status.neuralWorking = worked;
        s.status.videoOnGpu = decoder->OnGpu();
        s.status.damaged = decoder->Damaged();
        s.status.videoCodec = decoder->Codec();
        s.videoEnd = std::max(s.videoEnd, seconds + duration);
        published = State::Now();
        if (first)
        {
            first = false;
            s.videoReady = true;
            s.firstAt = published;
            if (s.paused) // the clock stands on the picture that is shown
                s.clock.Seek(seconds, true);
        }
        s.hadPicture = true;
        s.Insert(std::move(shown));
        broken = false;
        if (!next)
        {
            broken = generate; // none for the generator: nothing may be made across it
            return;
        }
        // Wait for the generator, but not past this picture's time: a slow or stuck one never holds the pictures back
        while (s.gen.size() >= kGenQueue && epoch == s.epoch && file == s.file && !s.stop && !s.pending &&
               (s.clock.Paused() || s.clock.Now() < seconds - duration / 2))
            s.Wait(lock, 5);
        if (epoch == s.epoch && s.gen.size() < kGenQueue)
            s.gen.push_back(std::move(next));
        s.cv.notify_all();
    }

    void Run()
    {
        std::unique_lock lock(s.m);
        PacketPtr packet;
        bool have = false; // `packet` waits to be sent
        bool ended = false;
        while (!s.stop)
        {
            if (file != s.file)
            {
                file = s.file;
                lock.unlock();
                if (gpu)
                    gpu->WaitIdle();
                decoder.reset();
                Release();
                nrFailed = 0;
                ai.reset();
                aiOver = false;
                lock.lock();
                epoch = 0;
                have = false;
                continue;
            }
            if (!s.trash.empty())
            {
                lock.unlock();
                s.Empty();
                lock.lock();
                continue;
            }
            if (s.lend && !decoder)
            {
                const Demuxer* source = s.lend;
                s.lend = nullptr;
                s.lent = true;
                lock.unlock();
                std::string error;
                try
                {
                    if (!gpu)
                        gpu = s.root->NewContext();
                    if (!convert)
                        convert = std::make_unique<YuvToRgb>(*gpu);
                    decoder = std::make_unique<Decoder>(*gpu, *source);
                }
                catch (const std::exception& e)
                {
                    error = e.what();
                }
                if (!error.empty())
                    s.Fail(file, error);
                lock.lock();
                s.lent = false;
                if (file == s.file) // else another file was asked for meanwhile: its own decoder is still to come
                    s.opened = true;
                epoch = 0;
                // a fresh decoder at the start needs no flush
                if (s.target == 0 && file == s.file)
                {
                    epoch = s.epoch;
                    first = true;
                    broken = moving = false;
                    ended = false;
                    previous = expected = 0;
                }
                s.cv.notify_all();
                continue;
            }
            if (!decoder || s.failed)
            {
                s.Wait(lock, 200);
                continue;
            }
            if (epoch != s.epoch)
            {
                epoch = s.epoch;
                const double to = s.target;
                first = true;
                have = ended = broken = moving = false;
                previous = expected = 0;
                lock.unlock();
                gpu->WaitIdle();
                decoder->Flush();
                decoder->SkipTo(to);
                lock.lock();
                continue;
            }
            // A start that is not asked for any more is dropped: nothing would take it, and the pause below waits for that
            if (starting && starting->done && (!s.settings.neural || !neuralAsked))
            {
                std::shared_ptr<NeuralStart> unused = std::move(starting);
                lock.unlock();
                unused.reset(); // the model goes with it
                lock.lock();
                continue;
            }
            // Paused, no picture would come to show what has just been started
            if (starting && starting->done && s.paused && !s.ended && !first)
            {
                s.Seek(s.clock.Now());
                s.Wait(lock, 100);
                continue;
            }
            // Pictures whose time is over go even when nobody picks (the window is minimised)
            while (s.store.size() > 1 && !s.clock.Paused() && s.store[1]->seconds <= s.clock.Now() - 0.1)
                s.DropFront();
            if (ended || s.Ahead() >= s.sourcesAhead)
            {
                s.Wait(lock, s.paused || s.ended ? 100 : 5);
                continue;
            }
            lock.unlock();
            Picture picture;
            const bool got = decoder->Receive(picture);
            if (got)
                Show(picture);
            lock.lock();
            if (got || epoch != s.epoch || file != s.file)
                continue;
            if (!have)
            {
                if (s.videoPackets.empty())
                {
                    s.Wait(lock, 100);
                    continue;
                }
                packet = std::move(s.videoPackets.front());
                s.videoPackets.pop_front();
                s.packetBytes -= PacketCost(packet);
                have = true;
                s.cv.notify_all();
            }
            lock.unlock();
            const bool end = !packet;
            const bool sent = decoder->Send(packet.get());
            if (sent && end) // drained: take what is left
                while (true)
                {
                    {
                        std::unique_lock wait(s.m);
                        while (s.Ahead() >= s.sourcesAhead && epoch == s.epoch && file == s.file && !s.stop)
                        {
                            while (s.store.size() > 1 && !s.clock.Paused() && s.store[1]->seconds <= s.clock.Now() - 0.1)
                                s.DropFront();
                            s.Wait(wait, s.paused ? 100 : 5);
                        }
                        if (epoch != s.epoch || file != s.file || s.stop)
                            break;
                    }
                    if (!decoder->Receive(picture))
                    {
                        std::lock_guard done(s.m);
                        if (epoch == s.epoch)
                        {
                            ended = s.videoDone = true;
                            s.cv.notify_all();
                        }
                        break;
                    }
                    Show(picture);
                }
            lock.lock();
            if (sent)
                have = false;
        }
        lock.unlock();
        if (gpu)
            gpu->WaitIdle();
        decoder.reset();
        Release();
        ai.reset();
    }
};
} // namespace

void VideoThread(State& s, uint64_t& file)
{
    Video { s, file }.Run();
}
