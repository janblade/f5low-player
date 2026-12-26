#include "SubtitleOverlay.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <cstring>

namespace
{
const char kShader[] = R"(
cbuffer C : register(b0) { float2 origin; float2 size; float2 output; float white; };
Texture2D<float4> picture : register(t0);
float4 VS(uint v : SV_VertexID) : SV_Position
{
    const float2 p = (origin + size * float2(v & 1, v >> 1)) / output;
    return float4(p.x * 2 - 1, 1 - p.y * 2, 0, 1);
}
float4 PS(float4 p : SV_Position) : SV_Target
{
    const float4 c = picture.Load(int3(p.xy - origin, 0));
    return float4(c.rgb * white, c.a);
}
)";

ComPtr<ID3DBlob> Compile(const char* entry, const char* profile)
{
    ComPtr<ID3DBlob> code, error;
    Check(D3DCompile(kShader, sizeof(kShader) - 1, "subtitles", nullptr, nullptr, entry, profile, 0, 0, &code, &error),
          "subtitle shader");
    return code;
}
} // namespace

SubtitleOverlay::SubtitleOverlay(Gpu& gpu, DXGI_FORMAT targetFormat) : _gpu(gpu)
{
    D3D12_DESCRIPTOR_RANGE range { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0 };
    D3D12_ROOT_PARAMETER params[2] {};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants.Num32BitValues = 7;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable = { 1, &range };
    D3D12_ROOT_SIGNATURE_DESC desc { 2, params, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE };
    ComPtr<ID3DBlob> blob, error;
    Check(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error), "root signature");
    ID3D12Device* device = gpu.Device();
    Check(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&_root)),
          "root signature");

    const ComPtr<ID3DBlob> vs = Compile("VS", "vs_5_1"), ps = Compile("PS", "ps_5_1");
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso {};
    pso.pRootSignature = _root.Get();
    pso.VS = { vs->GetBufferPointer(), vs->GetBufferSize() };
    pso.PS = { ps->GetBufferPointer(), ps->GetBufferSize() };
    D3D12_RENDER_TARGET_BLEND_DESC& blend = pso.BlendState.RenderTarget[0];
    blend.BlendEnable = TRUE; // premultiplied over
    blend.SrcBlend = blend.SrcBlendAlpha = D3D12_BLEND_ONE;
    blend.DestBlend = blend.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
    blend.BlendOp = blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    blend.LogicOp = D3D12_LOGIC_OP_NOOP;
    blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pso.SampleMask = UINT_MAX;
    pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso.NumRenderTargets = 1;
    pso.RTVFormats[0] = targetFormat;
    pso.SampleDesc.Count = 1;
    Check(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&_pipeline)), "subtitle pipeline");

    D3D12_DESCRIPTOR_HEAP_DESC heap { D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kSlots,
                                      D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0 };
    Check(device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&_textures)), "descriptor heap");
    heap = { D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0 };
    Check(device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&_target)), "descriptor heap");
}

SubtitleOverlay::~SubtitleOverlay()
{
    for (Slot& s : _slots)
    {
        try
        {
            if (s.fence)
                WaitFence(s.fence.Get(), s.value, "subtitles");
        }
        catch (const std::exception&)
        {
            if (SUCCEEDED(_gpu.Device()->GetDeviceRemovedReason())) // stuck: leak what it may still use
            {
                s.texture.Detach();
                s.upload.Detach();
                _textures.Detach();
                _pipeline.Detach();
                _root.Detach();
            }
        }
    }
}

SubtitleOverlay::Slot& SubtitleOverlay::Upload(ID3D12GraphicsCommandList* list, const SubtitlePicture& picture)
{
    if (_slots[_current].version == picture.version)
        return _slots[_current];
    int free = -1, oldest = -1;
    for (int n = 1; n <= kSlots && free < 0; ++n)
    {
        const int i = (_current + n) % kSlots;
        const Slot& s = _slots[i];
        if (s.recorded)
            continue;
        if (!s.fence || s.fence->GetCompletedValue() >= s.value)
            free = i;
        else if (oldest < 0)
            oldest = i;
    }
    if (free < 0)
    {
        if (oldest < 0)
            throw std::runtime_error("subtitle overlay: Submitted was not called");
        WaitFence(_slots[oldest].fence.Get(), _slots[oldest].value, "subtitles");
        free = oldest;
    }
    Slot& s = _slots[_current = free];
    ID3D12Device* device = _gpu.Device();
    const uint32_t width = picture.place.width, height = picture.place.height;
    const bool made = width > s.width || height > s.height;
    if (made)
    {
        s.version = 0;
        s.width = std::max(s.width, (width + 255) & ~255u);
        s.height = std::max(s.height, (height + 63) & ~63u);
        s.texture = _gpu.Texture(s.width, s.height, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE);
        s.upload = _gpu.Buffer(uint64_t(s.width) * 4 * s.height, D3D12_HEAP_TYPE_UPLOAD);
        D3D12_RANGE none {};
        Check(s.upload->Map(0, &none, reinterpret_cast<void**>(&s.mapped)), "map");
        D3D12_CPU_DESCRIPTOR_HANDLE cpu = _textures->GetCPUDescriptorHandleForHeapStart();
        cpu.ptr += SIZE_T(free) * device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        device->CreateShaderResourceView(s.texture.Get(), nullptr, cpu);
    }
    const uint32_t pitch = s.width * 4; // a multiple of 1024, so of D3D12's 256
    for (uint32_t y = 0; y < height; ++y)
        memcpy(s.mapped + size_t(y) * pitch, picture.pixels + size_t(y) * width * 4, size_t(width) * 4);

    // Filled textures rest as shader resources, new ones in COMMON.
    Gpu::Barrier(list, s.texture.Get(), made ? D3D12_RESOURCE_STATE_COMMON : D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                 D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION from {}, to {};
    from.pResource = s.upload.Get();
    from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    from.PlacedFootprint.Footprint = { DXGI_FORMAT_R8G8B8A8_UNORM, width, height, 1, pitch };
    to.pResource = s.texture.Get();
    to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    Gpu::Barrier(list, s.texture.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    s.version = picture.version;
    return s;
}

void SubtitleOverlay::Record(ID3D12GraphicsCommandList* list, ID3D12Resource* target, const SubtitlePicture& picture,
                             float white)
{
    if (picture.place.width <= 0)
        return;
    Slot& s = Upload(list, picture);
    s.recorded = true;
    const D3D12_RESOURCE_DESC t = target->GetDesc();
    ID3D12Device* device = _gpu.Device();
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = _target->GetCPUDescriptorHandleForHeapStart();
    device->CreateRenderTargetView(target, nullptr, rtv);
    D3D12_GPU_DESCRIPTOR_HANDLE srv = _textures->GetGPUDescriptorHandleForHeapStart();
    srv.ptr += UINT64(_current) * device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    const float constants[7] = { float(picture.place.x),      float(picture.place.y), float(picture.place.width),
                                 float(picture.place.height), float(t.Width),         float(t.Height),
                                 white };
    const D3D12_VIEWPORT viewport { 0, 0, float(t.Width), float(t.Height), 0, 1 };
    const D3D12_RECT scissor { 0, 0, LONG(t.Width), LONG(t.Height) };
    ID3D12DescriptorHeap* heaps[] = { _textures.Get() };
    list->SetDescriptorHeaps(1, heaps);
    list->SetGraphicsRootSignature(_root.Get());
    list->SetPipelineState(_pipeline.Get());
    list->SetGraphicsRoot32BitConstants(0, 7, constants, 0);
    list->SetGraphicsRootDescriptorTable(1, srv);
    list->RSSetViewports(1, &viewport);
    list->RSSetScissorRects(1, &scissor);
    list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    list->DrawInstanced(4, 1, 0, 0);
}

void SubtitleOverlay::Submitted(ID3D12Fence* fence, uint64_t value)
{
    for (Slot& s : _slots)
        if (s.recorded)
        {
            s.recorded = false;
            s.fence = fence;
            s.value = value;
        }
}
