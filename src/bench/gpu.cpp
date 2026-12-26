// f5bench gpu [seconds=20]: the texture pool keeps a texture until its fence, a throw while recording leaves the
// context usable, and two threads record, submit and pool at once, all under the D3D12 debug layer.
#include "bench.h"
#include "fg/Motion.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <set>
#include <thread>

namespace
{
int g_failures = 0;

void Expect(bool ok, const char* what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    g_failures += !ok;
}

constexpr uint32_t kSize = 256;

Image Flat(uint8_t value)
{
    return { std::vector<uint8_t>(size_t { 4 } * kSize * kSize, value), kSize, kSize, DXGI_FORMAT_R8G8B8A8_UNORM };
}

void Pool(Gpu& gpu)
{
    ComPtr<ID3D12Fence> gate;
    Check(gpu.Device()->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate)), "CreateFence");
    TexturePool pool(gpu, kSize, kSize, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE);
    ComPtr<ID3D12Resource> first = pool.Take();
    pool.Give(first, gate.Get(), 1);
    ComPtr<ID3D12Resource> second = pool.Take();
    Expect(second != first, "a texture whose fence has not come is not handed out");
    Check(gate->Signal(1), "Signal");
    Expect(pool.Take() == first, "and is once it has");

    // The same with real GPU work, held back on its queue
    std::unique_ptr<Gpu> context = gpu.NewContext();
    Check(context->Queue()->Wait(gate.Get(), 2), "queue Wait");
    ID3D12GraphicsCommandList* list = context->Begin();
    list->CopyResource(first.Get(), second.Get());
    Gpu::Barrier(list, first.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
    const uint64_t value = context->Submit(); // returns although nothing can run yet
    pool.Give(first, context->Fence(), value);
    Expect(pool.Take() != first, "nor while the GPU work before its fence is held back");
    bool timedOut = false;
    try
    {
        WaitFence(context->Fence(), value, "the held back work", 100);
    }
    catch (const std::exception&)
    {
        timedOut = true;
    }
    Expect(timedOut, "a bounded wait throws");
    Check(gate->Signal(2), "Signal");
    context->Wait(value);
    Expect(pool.Take() == first, "and after the wait that timed out, the next one is right");
    pool.Give(second);
}

void Throw(Gpu& gpu)
{
    std::unique_ptr<Gpu> context = gpu.NewContext();
    ComPtr<ID3D12Resource> a = context->Texture(kSize, kSize, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE);
    ComPtr<ID3D12Resource> b = context->Texture(kSize, kSize, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE);
    Motion motion(*context, kSize, kSize, DXGI_FORMAT_R8G8B8A8_UNORM, false);
    context->Write(a.Get(), Flat(10));
    motion.Next(a.Get());
    for (int i = 0; i < 20; ++i) // more often than there are allocators
    {
        try
        {
            ID3D12GraphicsCommandList* list = context->Begin();
            list->CopyResource(b.Get(), a.Get());
            throw std::runtime_error("while recording");
        }
        catch (const std::runtime_error&)
        {
        }
    }
    context->Write(b.Get(), Flat(200));
    Expect(context->Read(b.Get()).pixels == Flat(200).pixels, "after a throw while recording, the next picture is right");
    motion.Next(b.Get());
    Expect(true, "and Optical F5Low runs on it");
}

// Thread A fills pooled textures and hands them to thread B, which waits for A on its queue, copies each out and gives it
// back. Neither waits on the CPU for the other; B checks a copy only when its read-back slot comes round again.
void Stress(Gpu& gpu, double seconds)
{
    constexpr uint32_t kPatterns = 4, kSlots = 6, kQueued = 4;
    std::unique_ptr<Gpu> a = gpu.NewContext(), b = gpu.NewContext();
    TexturePool pool(gpu, kSize, kSize, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE);
    ComPtr<ID3D12Resource> patterns[kPatterns];
    for (uint32_t i = 0; i < kPatterns; ++i)
    {
        patterns[i] = gpu.Texture(kSize, kSize, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE);
        gpu.Write(patterns[i].Get(), Flat(static_cast<uint8_t>(40 + 50 * i)));
    }
    struct Sent
    {
        ComPtr<ID3D12Resource> texture; // null: the end
        uint64_t value;
        uint32_t pattern;
    };
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<Sent> queue;
    bool stop = false;
    std::string failure;
    std::set<ID3D12Resource*> textures;
    uint64_t sent = 0, checked = 0, wrong = 0;
    const auto send = [&](Sent s) {
        std::unique_lock lock(mutex);
        changed.wait(lock, [&] { return queue.size() < kQueued || stop; });
        if (!stop)
            queue.push_back(std::move(s));
        changed.notify_all();
    };
    const auto fail = [&](const char* why) {
        std::lock_guard lock(mutex);
        failure = why;
        stop = true;
        changed.notify_all();
    };
    std::thread producer([&] {
        try
        {
            for (const double until = Now() + seconds * 1000; Now() < until; ++sent)
            {
                const uint32_t pattern = sent % kPatterns;
                ComPtr<ID3D12Resource> texture = pool.Take();
                textures.insert(texture.Get());
                ID3D12GraphicsCommandList* list = a->Begin();
                list->CopyResource(texture.Get(), patterns[pattern].Get());
                Gpu::Barrier(list, texture.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
                const uint64_t value = a->Submit();
                send({ texture, value, pattern });
            }
        }
        catch (const std::exception& e)
        {
            fail(e.what());
        }
        send({});
    });
    std::thread consumer([&] {
        try
        {
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT foot {};
            UINT64 bytes = 0;
            const D3D12_RESOURCE_DESC desc = patterns[0]->GetDesc();
            gpu.Device()->GetCopyableFootprints(&desc, 0, 1, 0, &foot, nullptr, nullptr, &bytes);
            struct Slot
            {
                ComPtr<ID3D12Resource> buffer;
                uint64_t value = 0;
                uint32_t pattern = 0;
            } slots[kSlots];
            for (Slot& s : slots)
                s.buffer = gpu.Buffer(bytes, D3D12_HEAP_TYPE_READBACK);
            const auto check = [&](Slot& s) {
                if (s.value == 0)
                    return;
                b->Wait(s.value);
                const uint8_t* pixels = nullptr;
                Check(s.buffer->Map(0, nullptr, reinterpret_cast<void**>(const_cast<uint8_t**>(&pixels))), "Map");
                const uint8_t want = static_cast<uint8_t>(40 + 50 * s.pattern);
                bool good = true;
                for (uint32_t y = 0; y < kSize; ++y)
                    for (uint32_t x = 0; x < kSize * 4; ++x)
                        good &= pixels[size_t { y } * foot.Footprint.RowPitch + x] == want;
                s.buffer->Unmap(0, nullptr);
                wrong += !good;
                ++checked;
                s.value = 0;
            };
            for (uint64_t n = 0;; ++n)
            {
                Sent in;
                {
                    std::unique_lock lock(mutex);
                    changed.wait(lock, [&] { return !queue.empty() || stop; });
                    if (queue.empty())
                        break;
                    in = std::move(queue.front());
                    queue.pop_front();
                    changed.notify_all();
                }
                if (!in.texture)
                    break;
                Slot& s = slots[n % kSlots];
                check(s);
                b->WaitFor(*a, in.value);
                ID3D12GraphicsCommandList* list = b->Begin();
                D3D12_TEXTURE_COPY_LOCATION from { in.texture.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {} };
                D3D12_TEXTURE_COPY_LOCATION to { s.buffer.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {} };
                to.PlacedFootprint = foot;
                list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
                s.value = b->Submit();
                s.pattern = in.pattern;
                pool.Give(std::move(in.texture), b->Fence(), s.value);
            }
            for (Slot& s : slots)
                check(s);
        }
        catch (const std::exception& e)
        {
            fail(e.what());
        }
    });
    producer.join();
    consumer.join();
    printf("two threads: %llu pictures handed over, %llu checked, %llu wrong, %zu textures made%s%s\n", static_cast<unsigned long long>(sent),
           static_cast<unsigned long long>(checked), static_cast<unsigned long long>(wrong), textures.size(), failure.empty() ? "" : ", error: ",
           failure.c_str());
    Expect(failure.empty() && checked > 0 && checked == sent && wrong == 0, "every picture arrived as it was sent");
    Expect(textures.size() < 32, "and the textures were used again");
}
} // namespace

int RunGpu(int argc, char** argv)
{
    Gpu gpu(true);
    Pool(gpu);
    Throw(gpu);
    Stress(gpu, argc > 2 ? atof(argv[2]) : 20);
    const uint64_t errors = gpu.DebugErrors();
    printf("%s: %d failed, debug errors %llu\n", g_failures || errors ? "FAIL" : "ok", g_failures, static_cast<unsigned long long>(errors));
    return g_failures || errors ? 1 : 0;
}
