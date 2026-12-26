#include "Video.h"

#include <chrono>

namespace
{
const char kBlit[] = R"(
cbuffer C : register(b0) { uint turn; uint2 taps; uint hdr; float2 step; }; // hdr: 1 PQ, 2 HLG, + 4 BT.2020 primaries
Texture2D<float4> In : register(t0);
SamplerState Linear : register(s0);

struct V { float4 at : SV_Position; float2 uv : TEXCOORD; };

V vs(uint id : SV_VertexID)
{
    V v;
    v.uv = float2((id << 1) & 2, id & 2);
    v.at = float4(v.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return v;
}

// HDR pictures for the SDR window. Light with 1 = 203 nits, HDR's reference white (BT.2408)
float3 Pq(float3 e)
{
    const float3 p = pow(saturate(e), 1 / 78.84375);
    return pow(max(p - 0.8359375, 0) / (18.8515625 - 18.6875 * p), 1 / 0.1593017578125) * (10000.0 / 203);
}

float3 Hlg(float3 e) // as shown on a 1000 nit screen (BT.2100)
{
    const float3 scene = e <= 0.5 ? e * e / 3 : (exp((e - 0.55991073) / 0.17883277) + 0.28466892) / 12;
    return scene * pow(max(dot(scene, float3(0.2627, 0.6780, 0.0593)), 1e-6), 0.2) * (1000.0 / 203);
}

float3 Sdr(float3 e)
{
    float3 c = (hdr & 1) ? Pq(e) : Hlg(e);
    if (hdr & 4)
        c = max(mul(float3x3(1.6605, -0.5876, -0.0728, -0.1246, 1.1329, -0.0083, -0.0182, -0.1006, 1.1187), c), 0);
    // as it is up to 0.75, everything brighter smoothly into what is left up to white; the hue stays
    const float peak = max(c.r, max(c.g, c.b));
    if (peak > 0.75)
        c *= (0.75 + 0.25 * (peak - 0.75) / (peak - 0.5)) / peak;
    return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1 / 2.4) - 0.055; // sRGB
}

float4 ps(V v) : SV_Target
{
    float3 sum = 0;
    for (uint y = 0; y < taps.y; ++y)
        for (uint x = 0; x < taps.x; ++x)
        {
            // the screen pixel cut into taps, each turned into the source's place
            const float2 s = v.uv + ((float2(x, y) + 0.5) / taps - 0.5) * step;
            const float2 uv = turn == 1 ? float2(s.y, 1 - s.x) : turn == 2 ? 1 - s : turn == 3 ? float2(1 - s.y, s.x) : s;
            sum += In.SampleLevel(Linear, uv, 0).rgb;
        }
    if (hdr)
        return float4(Sdr(sum / (taps.x * taps.y)), 1);
    return float4(sum / (taps.x * taps.y), 1);
}
)";

constexpr auto kCommon = D3D12_RESOURCE_STATE_COMMON;
} // namespace

Video::Video(Gpu& gpu, std::wstring sharpenFolder, std::function<void(const std::string&)> log)
    : _gpu(gpu), _folder(std::move(sharpenFolder)), _log(std::move(log))
{
    ID3D12Device* device = gpu.Device();
    D3D12_DESCRIPTOR_RANGE range { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0 };
    D3D12_ROOT_PARAMETER params[2] {};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants.Num32BitValues = 6;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable = { 1, &range };
    D3D12_STATIC_SAMPLER_DESC sampler {};
    sampler.Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    D3D12_ROOT_SIGNATURE_DESC desc { 2, params, 1, &sampler, D3D12_ROOT_SIGNATURE_FLAG_NONE };
    ComPtr<ID3DBlob> blob, error, vs, ps;
    Check(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error), "root signature");
    Check(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&_root)), "root signature");
    Check(D3DCompile(kBlit, sizeof(kBlit) - 1, nullptr, nullptr, nullptr, "vs", "vs_5_1", 0, 0, &vs, &error), "video shader");
    Check(D3DCompile(kBlit, sizeof(kBlit) - 1, nullptr, nullptr, nullptr, "ps", "ps_5_1", 0, 0, &ps, &error), "video shader");
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso {};
    pso.pRootSignature = _root.Get();
    pso.VS = { vs->GetBufferPointer(), vs->GetBufferSize() };
    pso.PS = { ps->GetBufferPointer(), ps->GetBufferSize() };
    pso.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pso.SampleMask = UINT_MAX;
    pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso.NumRenderTargets = 1;
    pso.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    pso.SampleDesc.Count = 1;
    Check(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&_pipeline)), "video pipeline");
    // one view per list: Gpu::Begin allows fewer lists in flight than there are slots
    D3D12_DESCRIPTOR_HEAP_DESC heap { D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 16, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0 };
    Check(device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&_heap)), "descriptor heap");
    D3D12_DESCRIPTOR_HEAP_DESC rtv { D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1 };
    Check(device->CreateDescriptorHeap(&rtv, IID_PPV_ARGS(&_rtv)), "RTV heap");
}

Video::~Video()
{
    if (_building.valid())
        _building.wait();
}

void Video::Blit(ID3D12GraphicsCommandList* list, D3D12_CPU_DESCRIPTOR_HANDLE target, ID3D12Resource* texture, const player::Rect& r, int rotation,
                 const ColorInfo& color)
{
    ID3D12Device* device = _gpu.Device();
    const UINT step = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    _slot = (_slot + 1) % 16;
    D3D12_CPU_DESCRIPTOR_HANDLE cpu = _heap->GetCPUDescriptorHandleForHeapStart();
    D3D12_GPU_DESCRIPTOR_HANDLE gpu = _heap->GetGPUDescriptorHandleForHeapStart();
    cpu.ptr += SIZE_T { _slot } * step;
    gpu.ptr += UINT64 { _slot } * step;
    device->CreateShaderResourceView(texture, nullptr, cpu);
    const D3D12_RESOURCE_DESC desc = texture->GetDesc();
    const uint32_t turn = static_cast<uint32_t>(((rotation % 360) + 360) % 360 / 90);
    const float across = static_cast<float>(turn % 2 ? desc.Height : desc.Width) / r.width; // source pixels per screen pixel
    const float down = static_cast<float>(turn % 2 ? desc.Width : desc.Height) / r.height;
    struct
    {
        uint32_t turn, tapsX, tapsY, hdr;
        float stepX, stepY;
    } c { turn,
          static_cast<uint32_t>(std::clamp(std::ceil(across / 2 - 0.01f), 1.0f, 4.0f)),
          static_cast<uint32_t>(std::clamp(std::ceil(down / 2 - 0.01f), 1.0f, 4.0f)),
          color.pq || color.hlg ? (color.pq ? 1u : 2u) | (color.primaries == 9 || color.primaries == 2 ? 4u : 0u) : 0u,
          1.0f / r.width,
          1.0f / r.height };
    Gpu::Barrier(list, texture, kCommon, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    ID3D12DescriptorHeap* heaps[] = { _heap.Get() };
    list->SetDescriptorHeaps(1, heaps);
    list->SetGraphicsRootSignature(_root.Get());
    list->SetPipelineState(_pipeline.Get());
    list->SetGraphicsRoot32BitConstants(0, 6, &c, 0);
    list->SetGraphicsRootDescriptorTable(1, gpu);
    const D3D12_VIEWPORT view { float(r.x), float(r.y), float(r.width), float(r.height), 0, 1 };
    const D3D12_RECT scissor { r.x, r.y, r.x + r.width, r.y + r.height };
    list->RSSetViewports(1, &view);
    list->RSSetScissorRects(1, &scissor);
    list->OMSetRenderTargets(1, &target, FALSE, nullptr);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list->DrawInstanced(3, 1, 0, 0);
    Gpu::Barrier(list, texture, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, kCommon);
}

void Video::SetSharpen(int which, float strength)
{
    if (which != _sharpen || strength != _strength)
        _scaled = nullptr; // the picture on the screen is made anew
    _sharpen = which;
    _strength = strength;
}

void Video::Draw(ID3D12GraphicsCommandList* list, D3D12_CPU_DESCRIPTOR_HANDLE target, const ShownPicture& p, int width, int height,
                 ID3D12Fence* fence, uint64_t value, double now)
{
    const player::Rect rect = player::VideoRect(p.width, p.height, p.pixelAspect, p.rotation, width, height);
    _pending = false;
    if (!rect.width)
        return;
    const bool turned = p.rotation % 180 != 0;
    const uint32_t outWidth = turned ? rect.height : rect.width, outHeight = turned ? rect.width : rect.height;
    // against the video's own size, whatever was done to the picture on its way here
    const player::Shown size = player::ShownSize(p.sourceWidth, p.sourceHeight, outWidth, outHeight);
    const bool sharp = player::Sharpens(_sharpen, _strength, size, p.color.pq);
    const bool enlarge = !_failed && (size == player::Shown::Enlarged || sharp);

    if (_building.valid() && _building.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        try
        {
            std::unique_ptr<Scaler> built = _building.get();
            if (_fence) // the old textures are still in the lists that showed them
                WaitFence(_fence.Get(), _drawnAt, "the last enlarged picture");
            _scaler = std::move(built);
            _scaled = nullptr;
        }
        catch (const std::exception& e)
        {
            _failed = true; // plain bilinear from now on
            _log(std::string("enlargement is off: ") + e.what());
        }
    }
    const bool fits = _scaler && _scaler->width == p.width && _scaler->height == p.height && _scaler->outWidth == outWidth &&
                      _scaler->outHeight == outHeight;
    if (enlarge && !fits)
    {
        // Building compiles shaders: on a thread of its own, and only for a size that stays
        _pending = true;
        if (_wantWidth != outWidth || _wantHeight != outHeight)
            _wantWidth = outWidth, _wantHeight = outHeight, _wantSince = now;
        if (!_building.valid() && (!_scaler || now - _wantSince > 0.25))
            _building = std::async(std::launch::async, [this, w = p.width, h = p.height, outWidth, outHeight] {
                auto s = std::make_unique<Scaler>(Scaler { w, h, outWidth, outHeight });
                s->resample = std::make_unique<Resample>(_gpu, w, h, outWidth, outHeight);
                s->sharpen = std::make_unique<Sharpen>(_gpu, _folder, Sharpen::Kind::OptiNatural, outWidth, outHeight, 0.0f);
                return s;
            });
    }
    if (!enlarge || !fits)
    {
        Blit(list, target, p.texture.Get(), rect, p.rotation, p.color);
        return;
    }
    if (!_scaled || _number != p.number || _epoch != p.epoch)
    {
        if (_fence) // a pass has one set of descriptors: not while the list that used it last is in flight
            WaitFence(_fence.Get(), _scaledAt, "the last enlargement");
        _scaled = _scaler->resample->Record(list, p.texture.Get());
        if (sharp)
        {
            _scaler->sharpen->SetStrength(_strength);
            _scaled = _scaler->sharpen->Record(list, _scaled);
        }
        _number = p.number;
        _epoch = p.epoch;
        _scaledAt = value;
    }
    _fence = fence;
    _drawnAt = value;
    Blit(list, target, _scaled, rect, p.rotation, p.color);
}

Image Video::Thumbnail(ShownPicture& p, uint32_t width, uint32_t height)
{
    ComPtr<ID3D12Resource> out = _gpu.Texture(width, height, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
    const D3D12_CPU_DESCRIPTOR_HANDLE view = _rtv->GetCPUDescriptorHandleForHeapStart();
    _gpu.Device()->CreateRenderTargetView(out.Get(), nullptr, view);
    ID3D12GraphicsCommandList* list = _gpu.Begin();
    Gpu::Barrier(list, out.Get(), kCommon, D3D12_RESOURCE_STATE_RENDER_TARGET);
    const float black[4] = { 0, 0, 0, 1 };
    list->ClearRenderTargetView(view, black, 0, nullptr);
    Blit(list, view, p.texture.Get(), player::VideoRect(p.width, p.height, p.pixelAspect, p.rotation, width, height), p.rotation, p.color);
    Gpu::Barrier(list, out.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, kCommon);
    const uint64_t done = _gpu.Submit();
    p.UsedUntil(_gpu.Fence(), done);
    _gpu.Wait(done);
    return _gpu.Read(out.Get());
}
