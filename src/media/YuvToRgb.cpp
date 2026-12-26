#include "YuvToRgb.h"

#include <d3dcompiler.h>

namespace
{
const char kShader[] = R"(
cbuffer C : register(b0) { float2 lumaScale, chromaScale; float lumaOffset, kr, kb, unused; uint2 size; float2 chromaPos; };
Texture2DArray<float> Luma : register(t0);
Texture2DArray<float2> Chroma : register(t1);
RWTexture2D<float4> Out : register(u0);
SamplerState Linear : register(s0);

[numthreads(8, 8, 1)]
void main(uint2 id : SV_DispatchThreadID)
{
    if (any(id >= size))
        return;
    uint w, h, n;
    Chroma.GetDimensions(w, h, n);
    // 4:2:0: one chroma sample per 2x2 luma pixels, the first at chromaPos. Stay inside the visible part: the texture
    // can be larger and its rest holds anything.
    float2 at = (float2(id.xy) - chromaPos) * 0.5 + 0.5;
    at = clamp(at, 0.5, float2((size + 1) / 2) - 0.5);
    float y = Luma[uint3(id, 0)] * lumaScale.x - lumaOffset;
    float2 c = Chroma.SampleLevel(Linear, float3(at / float2(w, h), 0), 0) * chromaScale.x - chromaScale.y;
    float r = y + 2 * (1 - kr) * c.y;
    float b = y + 2 * (1 - kb) * c.x;
    float g = (y - kr * r - kb * b) / (1 - kr - kb);
    Out[id] = float4(saturate(float3(r, g, b)), 1);
}
)";

struct Constants
{
    float lumaScale[2], chromaScale[2], lumaOffset, kr, kb, unused;
    uint32_t size[2];
    float chromaPos[2];
};
} // namespace

YuvToRgb::YuvToRgb(Gpu& gpu) : _gpu(gpu)
{
    D3D12_DESCRIPTOR_RANGE ranges[2] {};
    ranges[0] = { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 0, 0, 0 };
    ranges[1] = { D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 2 };
    D3D12_ROOT_PARAMETER params[2] {};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants.Num32BitValues = sizeof(Constants) / 4;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable = { 2, ranges };
    D3D12_STATIC_SAMPLER_DESC sampler {};
    sampler.Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    D3D12_ROOT_SIGNATURE_DESC desc { 2, params, 1, &sampler, D3D12_ROOT_SIGNATURE_FLAG_NONE };
    ComPtr<ID3DBlob> blob, error;
    Check(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error), "root signature");
    Check(gpu.Device()->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&_root)), "root signature");
    ComPtr<ID3DBlob> code;
    if (FAILED(D3DCompile(kShader, sizeof(kShader) - 1, "YuvToRgb", nullptr, nullptr, "main", "cs_5_1", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &error)))
        throw std::runtime_error(error ? static_cast<const char*>(error->GetBufferPointer()) : "shader compile failed");
    D3D12_COMPUTE_PIPELINE_STATE_DESC pso {};
    pso.pRootSignature = _root.Get();
    pso.CS = { code->GetBufferPointer(), code->GetBufferSize() };
    Check(gpu.Device()->CreateComputePipelineState(&pso, IID_PPV_ARGS(&_pipeline)), "colour conversion pipeline");
    D3D12_DESCRIPTOR_HEAP_DESC heap { D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 3, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0 };
    Check(gpu.Device()->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&_heap)), "descriptor heap");
}

void YuvToRgb::Record(ID3D12GraphicsCommandList* list, const Picture& in, ID3D12Resource* out)
{
    const D3D12_RESOURCE_DESC target = out->GetDesc();
    if (target.Width != in.width || target.Height != in.height) // a size change in the middle of a video: never cropped
        throw std::runtime_error("the picture's size changed");
    const bool ten = in.color.bits > 8;
    ID3D12Device* device = _gpu.Device();
    const UINT step = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_CPU_DESCRIPTOR_HANDLE cpu = _heap->GetCPUDescriptorHandleForHeapStart();
    for (UINT plane = 0; plane < 2; ++plane)
    {
        D3D12_SHADER_RESOURCE_VIEW_DESC srv {};
        srv.Format = plane == 0 ? (ten ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R8_UNORM) : (ten ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R8G8_UNORM);
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2DArray.MipLevels = 1;
        srv.Texture2DArray.FirstArraySlice = in.slice;
        srv.Texture2DArray.ArraySize = 1;
        srv.Texture2DArray.PlaneSlice = plane;
        device->CreateShaderResourceView(in.texture, &srv, cpu);
        cpu.ptr += step;
    }
    device->CreateUnorderedAccessView(out, nullptr, nullptr, cpu);

    // A texture value v is code / max (P010: 10 bits at the top of 16). Limited range: 16..235 and 16..240 of 255, times 4 at 10 bits.
    const float full = ten ? 65535.0f / 64.0f : 255.0f, unit = ten ? 4.0f : 1.0f, top = ten ? 1023.0f : 255.0f;
    Constants c {};
    c.lumaScale[0] = in.color.fullRange ? full / top : full / (219 * unit);
    c.lumaOffset = in.color.fullRange ? 0.0f : 16.0f / 219.0f;
    c.chromaScale[0] = in.color.fullRange ? full / top : full / (224 * unit);
    c.chromaScale[1] = 128 * unit / (in.color.fullRange ? top : 224 * unit);
    c.kr = in.color.kr;
    c.kb = in.color.kb;
    c.size[0] = in.width;
    c.size[1] = in.height;
    c.chromaPos[0] = in.color.chromaX;
    c.chromaPos[1] = in.color.chromaY;

    Gpu::Barrier(list, out, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    ID3D12DescriptorHeap* heaps[] = { _heap.Get() };
    list->SetDescriptorHeaps(1, heaps);
    list->SetComputeRootSignature(_root.Get());
    list->SetPipelineState(_pipeline.Get());
    list->SetComputeRoot32BitConstants(0, sizeof(c) / 4, &c, 0);
    list->SetComputeRootDescriptorTable(1, _heap->GetGPUDescriptorHandleForHeapStart());
    list->Dispatch((in.width + 7) / 8, (in.height + 7) / 8, 1); // the video texture promotes from COMMON and decays back
    Gpu::Barrier(list, out, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
}
