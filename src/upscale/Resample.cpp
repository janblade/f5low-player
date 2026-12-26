#include "Resample.h"

namespace
{
const char kShader[] = R"(
cbuffer C : register(b0) { uint2 size; uint axis; uint inLength; uint outLength; };
Texture2D<float4> In : register(t0);
RWTexture2D<float4> Out : register(u0);

float Weight(float x)
{
    x = abs(x);
    if (x < 1e-4)
        return 1;
    if (x >= 3)
        return 0;
    const float p = 3.14159265358979 * x;
    return 3 * sin(p) * sin(p / 3) / (p * p);
}

[numthreads(8, 8, 1)]
void main(uint2 id : SV_DispatchThreadID)
{
    if (any(id >= size))
        return;
    // pixel centres line up: output centre (i + 0.5) is input position (i + 0.5) * in / out
    const float at = ((axis == 0 ? id.x : id.y) + 0.5) * inLength / outLength - 0.5;
    const float wide = max(1, float(inLength) / outLength); // smaller: the curve covers as much more
    const int last = int(floor(at + 3 * wide));
    float3 sum = 0;
    float total = 0;
    for (int k = int(ceil(at - 3 * wide)); k <= last; ++k)
    {
        const float w = Weight((at - k) / wide);
        const int c = clamp(k, 0, int(inLength) - 1);
        const int2 from = axis == 0 ? int2(c, id.y) : int2(id.x, c);
        sum += In.Load(int3(from, 0)).rgb * w;
        total += w;
    }
    Out[id] = float4(sum / total, 1); // an UNORM target clamps; the one between the passes keeps the overshoot
}
)";

constexpr auto kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr auto kWrite = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
constexpr auto kCommon = D3D12_RESOURCE_STATE_COMMON;
} // namespace

Resample::Resample(Gpu& gpu, uint32_t width, uint32_t height, uint32_t outWidth, uint32_t outHeight)
    : _width(width), _height(height), _outWidth(outWidth), _outHeight(outHeight),
      _pass(gpu, ComputePass::Compile(kShader, sizeof(kShader) - 1, "main").Get(), 1, 5, 2)
{
    _wide = gpu.Texture(outWidth, height, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    _out = gpu.Texture(outWidth, outHeight, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
}

ID3D12Resource* Resample::Record(ID3D12GraphicsCommandList* list, ID3D12Resource* color)
{
    const uint32_t x[5] = { _outWidth, _height, 0, _width, _outWidth };
    const uint32_t y[5] = { _outWidth, _outHeight, 1, _height, _outHeight };
    Gpu::Barrier(list, color, kCommon, kRead);
    Gpu::Barrier(list, _wide.Get(), kCommon, kWrite);
    _pass.Record(list, 0, { color }, _wide.Get(), x, (x[0] + 7) / 8, (x[1] + 7) / 8);
    Gpu::Barrier(list, _wide.Get(), kWrite, kRead);
    Gpu::Barrier(list, _out.Get(), kCommon, kWrite);
    _pass.Record(list, 1, { _wide.Get() }, _out.Get(), y, (y[0] + 7) / 8, (y[1] + 7) / 8);
    Gpu::Barrier(list, _out.Get(), kWrite, kCommon);
    Gpu::Barrier(list, _wide.Get(), kRead, kCommon);
    Gpu::Barrier(list, color, kRead, kCommon);
    return _out.Get();
}
