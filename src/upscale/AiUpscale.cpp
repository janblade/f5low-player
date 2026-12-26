#include "AiUpscale.h"

// compiled by the build from AiUpscale.hlsl
#include "AiUpscale_FIRST.h"
#include "AiUpscale_LAST.h"
#include "AiUpscale_MIDDLE.h"
#include "AiUpscale_SUM.h"
#include "AiUpscale_TOGETHER.h"
#include "AiNetwork.h"

#include <cstring>
#include <iterator>

namespace
{

constexpr auto kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr auto kWrite = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
constexpr auto kCommon = D3D12_RESOURCE_STATE_COMMON;

// Of each of the seven layers: 1 -> 8, five times 8 -> 8, 8 -> 4
constexpr uint32_t Ins(uint32_t layer) { return layer == 0 ? 1 : 8; }
constexpr uint32_t Outs(uint32_t layer) { return layer == 6 ? 4 : 8; }
static_assert(std::size(kAiNetwork) == 8 * 9 + 8 + 5 * (8 * 8 * 9 + 8) + 4 * 8 * 9 + 4);

} // namespace

void AiUpscale::Target::To(ID3D12GraphicsCommandList* list, D3D12_RESOURCE_STATES next)
{
    if (state != next)
        Gpu::Barrier(list, texture.Get(), state, next);
    state = next;
}

AiUpscale::AiUpscale(Gpu& gpu, uint32_t width, uint32_t height, uint32_t outWidth, uint32_t outHeight)
    : _gpu(gpu), _width(width), _height(height), _outWidth(outWidth), _outHeight(outHeight)
{
    if (width > kMostSide || height > kMostSide || outWidth > width * 2 || outHeight > height * 2)
        throw std::runtime_error("AI upscale does not do this size");
    ID3D12Device* device = gpu.Device();

    D3D12_DESCRIPTOR_RANGE ranges[2] {};
    ranges[0] = { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 0, 0, 0 };
    ranges[1] = { D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 2 };
    D3D12_ROOT_PARAMETER params[3] {};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[1].Constants = { 1, 0, 2 };
    params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[2].DescriptorTable = { 2, ranges };
    const D3D12_ROOT_SIGNATURE_DESC desc { 3, params, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE };
    ComPtr<ID3DBlob> blob, error;
    Check(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error), "root signature");
    Check(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&_root)), "root signature");
    const D3D12_DESCRIPTOR_HEAP_DESC heap { D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 3 * 8, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0 };
    Check(device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&_heap)), "descriptor heap");

    const auto pipeline = [&](const BYTE* code, size_t size) {
        D3D12_COMPUTE_PIPELINE_STATE_DESC pso {};
        pso.pRootSignature = _root.Get();
        pso.CS = { code, size };
        ComPtr<ID3D12PipelineState> made;
        Check(device->CreateComputePipelineState(&pso, IID_PPV_ARGS(&made)), "compute pipeline");
        return made;
    };
    std::vector<ComPtr<ID3D12Resource>> staging;
    ID3D12GraphicsCommandList* list = gpu.Begin();
    const float* given = kAiNetwork;
    for (uint32_t k = 0; k < 7; ++k)
    {
        Layer layer;
        layer.pipeline = k == 0   ? pipeline(kFirst, sizeof(kFirst))
                         : k == 1 ? pipeline(kMiddle, sizeof(kMiddle))
                         : k < 5  ? _layers[1].pipeline // the same but for the numbers
                         : k == 5 ? pipeline(kSum, sizeof(kSum))
                                  : pipeline(kLast, sizeof(kLast));
        // [out / 4][tap][in / 4][in % 4] -> the four of out % 4
        const uint32_t outs = Outs(k), ins = Ins(k), inParts = (ins + 3) / 4;
        std::vector<float> numbers(size_t { outs } * inParts * 4 * 9 + outs);
        for (uint32_t o = 0; o < outs; ++o)
        {
            for (uint32_t i = 0; i < ins; ++i)
                for (uint32_t tap = 0; tap < 9; ++tap)
                    numbers[((((o / 4) * 9 + tap) * inParts + i / 4) * 4 + i % 4) * 4 + o % 4] = given[(o * ins + i) * 9 + tap];
            numbers[numbers.size() - outs + o] = given[outs * ins * 9 + o];
        }
        given += outs * ins * 9 + outs;
        const uint64_t bytes = numbers.size() * 4;
        ComPtr<ID3D12Resource> upload = gpu.Buffer(bytes, D3D12_HEAP_TYPE_UPLOAD);
        void* mapped = nullptr;
        Check(upload->Map(0, nullptr, &mapped), "Map");
        memcpy(mapped, numbers.data(), static_cast<size_t>(bytes));
        upload->Unmap(0, nullptr);
        layer.weights = gpu.Buffer((bytes + 255) & ~255ull, D3D12_HEAP_TYPE_DEFAULT);
        list->CopyBufferRegion(layer.weights.Get(), 0, upload.Get(), 0, bytes); // buffers go to and from COMMON by themselves
        staging.push_back(std::move(upload));
        _layers.push_back(std::move(layer));
    }
    gpu.Run();
    _layers.push_back({ pipeline(kTogether, sizeof(kTogether)), nullptr });

    constexpr auto kFloat = DXGI_FORMAT_R16G16B16A16_FLOAT;
    constexpr auto kUav = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    for (Target* t : { &_first, &_even, &_odd })
        t->texture = gpu.Texture(width * 2, height, kFloat, kUav);
    _luma.texture = gpu.Texture(width, height, kFloat, kUav);
    if (outWidth != width * 2 || outHeight != height * 2)
        _down = std::make_unique<Resample>(gpu, width * 2, height * 2, outWidth, outHeight);
    _twice.texture = gpu.Texture(width * 2, height * 2, _down ? kFloat : DXGI_FORMAT_R8G8B8A8_UNORM, kUav);
}

void AiUpscale::Pass(ID3D12GraphicsCommandList* list, uint32_t slot, const Layer& layer, ID3D12Resource* in, ID3D12Resource* second, Target& out,
                     uint32_t width, uint32_t height)
{
    ID3D12Device* device = _gpu.Device();
    const UINT step = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_CPU_DESCRIPTOR_HANDLE cpu = _heap->GetCPUDescriptorHandleForHeapStart();
    D3D12_GPU_DESCRIPTOR_HANDLE table = _heap->GetGPUDescriptorHandleForHeapStart();
    cpu.ptr += SIZE_T { slot } * 3 * step;
    table.ptr += UINT64 { slot } * 3 * step;
    for (ID3D12Resource* r : { in, second })
    {
        device->CreateShaderResourceView(r, nullptr, cpu);
        cpu.ptr += step;
    }
    device->CreateUnorderedAccessView(out.texture.Get(), nullptr, nullptr, cpu);
    out.To(list, kWrite);
    list->SetPipelineState(layer.pipeline.Get());
    if (layer.weights)
        list->SetComputeRootConstantBufferView(0, layer.weights->GetGPUVirtualAddress());
    const uint32_t size[2] = { _width, _height };
    list->SetComputeRoot32BitConstants(1, 2, size, 0);
    list->SetComputeRootDescriptorTable(2, table);
    list->Dispatch((width + 7) / 8, (height + 7) / 8, 1);
    out.To(list, kRead);
}

ID3D12Resource* AiUpscale::Record(ID3D12GraphicsCommandList* list, ID3D12Resource* color)
{
    Gpu::Barrier(list, color, kCommon, kRead);
    ID3D12DescriptorHeap* heaps[] = { _heap.Get() };
    list->SetDescriptorHeaps(1, heaps);
    list->SetComputeRootSignature(_root.Get());
    ID3D12Resource* const first = _first.texture.Get();
    Pass(list, 0, _layers[0], color, color, _first, _width, _height);
    Pass(list, 1, _layers[1], first, first, _odd, _width, _height);
    Pass(list, 2, _layers[2], _odd.texture.Get(), first, _even, _width, _height);
    Pass(list, 3, _layers[3], _even.texture.Get(), first, _odd, _width, _height);
    Pass(list, 4, _layers[4], _odd.texture.Get(), first, _even, _width, _height);
    Pass(list, 5, _layers[5], _even.texture.Get(), first, _odd, _width, _height);
    Pass(list, 6, _layers[6], _odd.texture.Get(), first, _luma, _width, _height);
    Pass(list, 7, _layers[7], color, _luma.texture.Get(), _twice, _width * 2, _height * 2);
    Gpu::Barrier(list, color, kRead, kCommon);
    _twice.To(list, kCommon);
    return _down ? _down->Record(list, _twice.texture.Get()) : _twice.texture.Get();
}
