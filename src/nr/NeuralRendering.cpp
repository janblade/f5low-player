// The calls, parameters and resource states are those of OptiScaler-F5's forwarder and DlssNr_Dx12 (release/0.1.44).
// Colour: the fork hands a finished SDR picture to the model untouched (display-encoded values, no tone curve, no
// white point) and takes its answer as the picture, so we do the same.
#include "NeuralRendering.h"
#include "Ngx.h"
#include "upscale/ComputePass.h"

#include <algorithm>
#include <cmath>

namespace
{
// The forwarder's exports (dlssnr_forwarder.cpp); the port has the same ones.
struct Exports
{
    void*(__cdecl* create)(const wchar_t*, const wchar_t*, ID3D12Device*, ID3D12GraphicsCommandList*, void*, unsigned, unsigned, int,
                           float, int, float, float, float, int, int) = nullptr;
    int(__cdecl* evaluate)(ID3D12GraphicsCommandList*, void*, void*, ID3D12Resource*, ID3D12Resource*, ID3D12Resource*,
                           ID3D12Resource*, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned,
                           unsigned, int, int, float, int, float, float, float, int, float, float) = nullptr;
    void(__cdecl* release)(void*) = nullptr;
    const char*(__cdecl* error)() = nullptr;
    void(__cdecl* setFloatSlot)(int) = nullptr;
    void(__cdecl* probeFloat)(void*, const char*, float, int) = nullptr;
};

// mode 0: the picture shrunk by the average of the covered area. mode 1: the model's change at its size, enlarged and
// added to the full picture, so the detail the small model never saw stays.
const char kShader[] = R"(
cbuffer C : register(b0) { uint mode; uint2 size; uint unused; float2 step; };
Texture2D<float4> Picture : register(t0);
Texture2D<float4> Small : register(t1);
Texture2D<float4> Answer : register(t2);
RWTexture2D<float4> Out : register(u0);
SamplerState Linear : register(s0);

[numthreads(8, 8, 1)]
void main(uint2 id : SV_DispatchThreadID)
{
    if (any(id >= size))
        return;
    if (mode == 0)
    {
        float2 from = id * step, to = from + step;
        float3 sum = 0;
        float area = 0;
        for (int y = int(from.y); y < to.y; ++y)
            for (int x = int(from.x); x < to.x; ++x)
            {
                float w = (min(to.x, x + 1) - max(from.x, x)) * (min(to.y, y + 1) - max(from.y, y));
                sum += Picture.Load(int3(x, y, 0)).rgb * w;
                area += w;
            }
        Out[id] = float4(sum / area, 1);
        return;
    }
    float2 uv = (id + 0.5) / size;
    float3 change = Answer.SampleLevel(Linear, uv, 0).rgb - Small.SampleLevel(Linear, uv, 0).rgb;
    Out[id] = float4(saturate(Picture.Load(int3(id, 0)).rgb + change), 1);
}
)";

struct Constants
{
    uint32_t mode, width, height, unused;
    float step[2];
};

constexpr auto kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr auto kWrite = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
constexpr auto kCommon = D3D12_RESOURCE_STATE_COMMON;
} // namespace

struct NeuralRendering::Impl
{
    Gpu& gpu;
    NrSettings settings;
    bool port = false, first = true;
    Exports nr;
    NgxCore core;
    void* feature = nullptr;
    uint32_t width = 0, height = 0; // the model's
    ComPtr<ID3D12Resource> depth, answer, shrunk, full; // the last two only below 100 %
    std::unique_ptr<ComputePass> pass; // below 100 %: slot 0 shrinks, slot 1 composes

    Impl(Gpu& g, const NrSettings& s) : gpu(g), settings(s) {}
    ~Impl()
    {
        if (feature != nullptr)
            nr.release(feature);
        // the DLLs stay loaded: they own GPU objects and threads
    }

    void Resize(ID3D12GraphicsCommandList* list, uint32_t mode, ID3D12Resource* t0, ID3D12Resource* t1, ID3D12Resource* t2,
                ID3D12Resource* out);
};

// Inputs in NON_PIXEL_SHADER_RESOURCE, out in UNORDERED_ACCESS; t1 / t2 may be null.
void NeuralRendering::Impl::Resize(ID3D12GraphicsCommandList* list, uint32_t mode, ID3D12Resource* t0, ID3D12Resource* t1,
                                   ID3D12Resource* t2, ID3D12Resource* out)
{
    const D3D12_RESOURCE_DESC desc = out->GetDesc();
    Constants c {};
    c.mode = mode;
    c.width = static_cast<uint32_t>(desc.Width);
    c.height = desc.Height;
    c.step[0] = static_cast<float>(settings.width) / static_cast<float>(c.width);
    c.step[1] = static_cast<float>(settings.height) / static_cast<float>(c.height);
    pass->Record(list, mode, { t0, t1, t2 }, out, &c, (c.width + 7) / 8, (c.height + 7) / 8);
}

NeuralRendering::NeuralRendering(Gpu& gpu, const std::wstring& engine, const std::wstring& model, const NrSettings& settings)
    : _impl(std::make_unique<Impl>(gpu, settings))
{
    Impl& m = *_impl;
    const NrSettings& s = m.settings;
    if (s.width == 0 || s.height == 0 || s.width > 8192 || s.height > 8192)
        throw std::runtime_error("Neural Rendering: unsupported picture size");
    if (!(s.model >= 0.25f && s.model <= 1.0f) || !(s.intensity >= 0.0f && s.intensity <= 1.0f) || s.preset < 0)
        throw std::runtime_error("Neural Rendering: model size must be 25-100 %, intensity 0-1, preset 0 or more");
    // even sizes below 100 %; at 100 % the picture's own
    const auto scaled = [&](uint32_t v) { return s.model == 1.0f ? v : 2 * static_cast<uint32_t>(std::lround(v * s.model / 2)); };
    m.width = scaled(s.width);
    m.height = scaled(s.height);

    std::error_code ec;
    if (!std::filesystem::is_regular_file(model, ec))
        throw std::runtime_error("Neural Rendering: nvngx_dlssnr.dll (NVIDIA's model, 310.9 or newer) is missing: put it at " +
                                 std::filesystem::path(model).string());
    const HMODULE module = LoadFull(engine, "Neural Rendering: nvngx.dll_dlssnr.dll (our forwarder, or the vendor-neutral port) is missing: put it there");
    m.port = GetProcAddress(module, "dlssnr_backend_id") != nullptr;
    Load(module, m.nr.create, "dlssnr_call_create");
    Load(module, m.nr.evaluate, "dlssnr_call_evaluate_v2");
    Load(module, m.nr.release, "dlssnr_call_release");
    Load(module, m.nr.error, "dlssnr_call_error");

    const std::filesystem::path dataPath = std::filesystem::temp_directory_path();
    if (!m.port)
    {
        m.core.Open(gpu.Device(), dataPath, "Neural Rendering");
        // The driver's block does not keep floats where the header says: find the slot by writing and reading back.
        Load(module, m.nr.setFloatSlot, "dlssnr_call_set_float_slot");
        Load(module, m.nr.probeFloat, "dlssnr_call_probe_float");
        bool found = false;
        for (const int slot : { 1, 2, 5, 6, 7, 4, 3, 0 })
        {
            float back = 0;
            m.nr.probeFloat(m.core.params, "DLSSNR.FloatProbe", 0.375f, slot);
            if (m.core.params->Get("DLSSNR.FloatProbe", &back) == kNgxSuccess && back == 0.375f)
            {
                m.nr.setFloatSlot(slot);
                found = true;
                break;
            }
        }
        if (!found)
            throw std::runtime_error("Neural Rendering: this driver's parameter block takes no numbers; intensity would be ignored");
    }

    m.depth = gpu.Filled(s.width, s.height, 0.5f); // no depth in a video: one flat plane, as for XeFG Tensor
    m.answer = gpu.Texture(m.width, m.height, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    if (m.width != s.width || m.height != s.height)
    {
        m.shrunk = gpu.Texture(m.width, m.height, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        m.full = gpu.Texture(s.width, s.height, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        m.pass = std::make_unique<ComputePass>(gpu, ComputePass::Compile(kShader, sizeof(kShader) - 1, "main").Get(), 3,
                                               static_cast<uint32_t>(sizeof(Constants) / 4), 2);
    }

    ID3D12GraphicsCommandList* list = gpu.Begin();
    // style 0, local structure and tone 1, skin default, automatic mask and UI correction on: the fork's defaults
    m.feature = m.nr.create(model.c_str(), dataPath.c_str(), gpu.Device(), list, m.core.params, m.width, m.height, s.preset,
                            s.intensity, 0, 1.0f, 1.0f, -1.0f, 1, 1);
    gpu.Run(); // also on failure: the list is open
    if (m.feature == nullptr)
        throw std::runtime_error(std::string("Neural Rendering could not start: ") + m.nr.error());
}

NeuralRendering::~NeuralRendering() = default;
void NeuralRendering::SetIntensity(float intensity) { _impl->settings.intensity = std::clamp(intensity, 0.0f, 1.0f); }
bool NeuralRendering::IsPort() const { return _impl->port; }
uint32_t NeuralRendering::ModelWidth() const { return _impl->width; }
uint32_t NeuralRendering::ModelHeight() const { return _impl->height; }

ID3D12Resource* NeuralRendering::Record(ID3D12GraphicsCommandList* list, ID3D12Resource* color, ID3D12Resource* motion, bool reset)
{
    Impl& m = *_impl;
    const NrSettings& s = m.settings;
    const D3D12_RESOURCE_DESC desc = color->GetDesc();
    if (desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM)
        throw std::runtime_error("Neural Rendering takes SDR 8-bit pictures only: HDR10 is not supported yet");
    if (desc.Width != s.width || desc.Height != s.height)
        throw std::runtime_error("Neural Rendering: the picture's size changed");

    Gpu::Barrier(list, color, kCommon, kRead);
    Gpu::Barrier(list, motion, kCommon, kRead);
    Gpu::Barrier(list, m.depth.Get(), kCommon, kRead);
    ID3D12Resource* input = color;
    if (m.shrunk)
    {
        Gpu::Barrier(list, m.shrunk.Get(), kCommon, kWrite);
        m.Resize(list, 0, color, nullptr, nullptr, m.shrunk.Get());
        Gpu::Barrier(list, m.shrunk.Get(), kWrite, kRead);
        input = m.shrunk.Get();
    }
    Gpu::Barrier(list, m.answer.Get(), kCommon, kWrite);
    // Motion and depth stay at the picture's size; the scale turns picture pixels into the model's.
    const int result = m.nr.evaluate(list, m.feature, m.core.params, input, m.depth.Get(), motion, m.answer.Get(), m.width, m.height,
                                     s.width, s.height, s.width, s.height, 0, 0, 0, 0, 1 /*depth inverted*/, reset || m.first,
                                     s.intensity, 0, 1.0f, 1.0f, -1.0f, 1,
                                     static_cast<float>(m.width) / static_cast<float>(s.width),
                                     static_cast<float>(m.height) / static_cast<float>(s.height));
    if (result != kNgxSuccess)
        throw std::runtime_error("Neural Rendering failed (" + Hex(result) + "): " + m.nr.error());
    m.first = false;

    D3D12_RESOURCE_BARRIER written {};
    written.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    written.UAV.pResource = m.answer.Get();
    list->ResourceBarrier(1, &written);
    ID3D12Resource* out = m.answer.Get();
    if (m.shrunk)
    {
        Gpu::Barrier(list, m.answer.Get(), kWrite, kRead);
        Gpu::Barrier(list, m.full.Get(), kCommon, kWrite);
        m.Resize(list, 1, color, m.shrunk.Get(), m.answer.Get(), m.full.Get());
        Gpu::Barrier(list, m.full.Get(), kWrite, kCommon);
        Gpu::Barrier(list, m.answer.Get(), kRead, kCommon);
        Gpu::Barrier(list, m.shrunk.Get(), kRead, kCommon);
        out = m.full.Get();
    }
    else
        Gpu::Barrier(list, m.answer.Get(), kWrite, kCommon);
    Gpu::Barrier(list, color, kRead, kCommon);
    Gpu::Barrier(list, motion, kRead, kCommon);
    Gpu::Barrier(list, m.depth.Get(), kRead, kCommon);
    return out;
}
