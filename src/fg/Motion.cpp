#include "Motion.h"

namespace
{
constexpr uint32_t kCellsX = 32, kCellsY = 18;
// Over a 12-minute film (17,620 pictures) nothing scored between 0.60 and 0.65: cuts above, motion, flashes and fades below.
constexpr float kCut = 0.62f;

// Optical F5Low's own cut flag compares brightness histograms: two shots of one scene pass as one and a flash passes as a
// cut. Here: does the picture before, moved by the motion, look like this one? Correlation per cell, whatever the brightness.
const char kCompare[] = R"(
cbuffer C : register(b0) { float2 size; float perFlow; float unused; }; // the flow's size; picture pixels per flow pixel
Texture2D<float> Now : register(t0);
Texture2D<float> Before : register(t1);
Texture2D<float4> Flow : register(t2);
RWTexture2D<float4> Out : register(u0); // the correlation, the contrast now and before
SamplerState Linear : register(s0);

[numthreads(1, 1, 1)]
void main(uint2 cell : SV_DispatchThreadID)
{
    float n = 0, b = 0, nn = 0, bb = 0, nb = 0;
    for (uint i = 0; i < 144; ++i)
    {
        float2 at = (cell + (float2(i % 12, i / 12) + 0.5) / 12) / float2(32, 18);
        float2 from = at + Flow.SampleLevel(Linear, at, 0).xy / (perFlow * size);
        float x = Now.SampleLevel(Linear, at, 0), y = Before.SampleLevel(Linear, from, 0);
        n += x; b += y; nn += x * x; bb += y * y; nb += x * y;
    }
    n /= 144; b /= 144;
    float vn = max(nn / 144 - n * n, 0), vb = max(bb / 144 - b * b, 0);
    Out[cell] = float4((nb / 144 - n * b) / sqrt(max(vn * vb, 1e-12)), sqrt(vn), sqrt(vb), 0);
}
)";
} // namespace

Motion::Motion(Gpu& gpu, uint32_t width, uint32_t height, DXGI_FORMAT format, bool pq)
    : _gpu(gpu), _width(width), _height(height), _format(format), _pq(pq)
{
    Build();
    _motion = gpu.Texture(width, height, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D12_RESOURCE_FLAG_NONE);
    _flag = gpu.Buffer(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT, D3D12_HEAP_TYPE_READBACK);
    static const ComPtr<ID3DBlob> code = ComputePass::Compile(kCompare, sizeof(kCompare) - 1, "main"); // once a run
    _compare = std::make_unique<ComputePass>(gpu, code.Get(), 3, 4, 1);
    _likeness = gpu.Texture(kCellsX, kCellsY, DXGI_FORMAT_R32G32B32A32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    _cells = gpu.Buffer(kCellsX * 16 * kCellsY, D3D12_HEAP_TYPE_READBACK);
}

void Motion::Build()
{
    _flow = std::make_unique<OpticalFlowDx12>();
    _trust = std::make_unique<TrustMaskDx12>();
    if (!_flow->Init(_gpu.Device()))
        throw std::runtime_error("Optical F5Low: " + _flow->Error());
    if (!_trust->Init(_gpu.Device()))
        throw std::runtime_error("Optical F5Low: " + _trust->Error());
}

void Motion::Reset()
{
    _flow->Reset();
    _trust->Reset();
}

Motion::Result Motion::Next(ID3D12Resource* color)
{
    try
    {
        return Record(color);
    }
    catch (...)
    {
        // The estimator tracks its textures' states as it records: a list that never ran leaves it wrong
        _gpu.WaitIdle(); // throws again if the GPU is stuck, and then nothing of it is freed
        Build();
        throw;
    }
}

Motion::Result Motion::Record(ID3D12Resource* color)
{
    constexpr auto kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    ID3D12GraphicsCommandList* list = _gpu.Begin();
    Gpu::Barrier(list, color, D3D12_RESOURCE_STATE_COMMON, kRead);
    if (!_flow->Dispatch(list, color, _format, nullptr, DXGI_FORMAT_UNKNOWN, true, _pq ? OpticalFlowDx12::Encoding::Pq : OpticalFlowDx12::Encoding::Srgb))
        throw std::runtime_error("Optical F5Low: " + _flow->Error());
    Gpu::Barrier(list, color, kRead, D3D12_RESOURCE_STATE_COMMON);
    const bool valid = _flow->FlowValid();
    ID3D12Resource* flag = valid ? _flow->SceneCutFlag() : nullptr;
    if (valid)
    {
        TrustMaskDx12::Inputs in;
        in.flow = _flow->Flow();
        in.flowWidth = _flow->FlowWidth();
        in.flowHeight = _flow->FlowHeight();
        in.fullPerFlow = static_cast<float>(_width) / static_cast<float>(in.flowWidth);
        in.lumaNow = _flow->LumaOfLastFrame();
        in.lumaBefore = _flow->LumaOfFrameBefore();
        in.sceneCut = flag;
        if (!_trust->Dispatch(list, in) || !_trust->BuildGuides(list, in, _width, _height))
            throw std::runtime_error("Optical F5Low: " + _trust->Error());
        Gpu::Barrier(list, _trust->GuideMotion(), kRead, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list->CopyResource(_motion.Get(), _trust->GuideMotion()); // ours, so that its state is ours: COMMON between lists
        Gpu::Barrier(list, _trust->GuideMotion(), D3D12_RESOURCE_STATE_COPY_SOURCE, kRead);
        Gpu::Barrier(list, _motion.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);

        const float constants[4] = { static_cast<float>(in.flowWidth), static_cast<float>(in.flowHeight), in.fullPerFlow, 0 };
        Gpu::Barrier(list, _likeness.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        _compare->Record(list, 0, { in.lumaNow, in.lumaBefore, in.flow }, _likeness.Get(), constants, kCellsX, kCellsY);
        Gpu::Barrier(list, _likeness.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_TEXTURE_COPY_LOCATION from { _likeness.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {} };
        D3D12_TEXTURE_COPY_LOCATION to { _cells.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {} };
        to.PlacedFootprint.Footprint = { DXGI_FORMAT_R32G32B32A32_FLOAT, kCellsX, kCellsY, 1, kCellsX * 16 };
        list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        Gpu::Barrier(list, _likeness.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
    }
    if (flag != nullptr)
    {
        D3D12_TEXTURE_COPY_LOCATION from { flag, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {} };
        D3D12_TEXTURE_COPY_LOCATION to { _flag.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {} };
        to.PlacedFootprint.Footprint = { DXGI_FORMAT_R32_UINT, 2, 1, 1, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT };
        Gpu::Barrier(list, flag, kRead, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        Gpu::Barrier(list, flag, D3D12_RESOURCE_STATE_COPY_SOURCE, kRead);
    }
    _gpu.Run();
    bool cut = !valid;
    if (flag != nullptr)
    {
        const uint32_t* texels = nullptr;
        Check(_flag->Map(0, nullptr, reinterpret_cast<void**>(const_cast<uint32_t**>(&texels))), "Map");
        cut = texels[0] != 0; // 1 = a cut
        _flag->Unmap(0, nullptr);
    }
    float unlike = -1;
    if (valid)
    {
        const float(*cells)[4] = nullptr;
        Check(_cells->Map(0, nullptr, reinterpret_cast<void**>(const_cast<float(**)[4]>(&cells))), "Map");
        uint32_t telling = 0, different = 0;
        for (uint32_t i = 0; i < kCellsX * kCellsY; ++i)
            if ((std::max)(cells[i][1], cells[i][2]) > 0.02f)
                ++telling, different += cells[i][0] < 0.5f;
        _cells->Unmap(0, nullptr);
        if (telling >= kCellsX * kCellsY / 20)
            unlike = static_cast<float>(different) / static_cast<float>(telling);
    }
    return { _motion.Get(), unlike >= 0 ? unlike > kCut : cut, cut, unlike };
}
