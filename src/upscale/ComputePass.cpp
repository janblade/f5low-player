#include "ComputePass.h"

ComputePass::ComputePass(Gpu& gpu, ID3DBlob* code, uint32_t srvs, uint32_t constants, uint32_t slots)
    : _gpu(gpu), _srvs(srvs), _constants(constants)
{
    D3D12_DESCRIPTOR_RANGE ranges[2] {};
    ranges[0] = { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, srvs, 0, 0, 0 };
    ranges[1] = { D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, srvs };
    D3D12_ROOT_PARAMETER params[2] {};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants.Num32BitValues = constants;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable = { 2, ranges };
    D3D12_STATIC_SAMPLER_DESC sampler {};
    sampler.Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    D3D12_ROOT_SIGNATURE_DESC desc { 2, params, 1, &sampler, D3D12_ROOT_SIGNATURE_FLAG_NONE };
    ComPtr<ID3DBlob> blob, error;
    Check(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error), "root signature");
    Check(gpu.Device()->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&_root)), "root signature");
    D3D12_COMPUTE_PIPELINE_STATE_DESC pso {};
    pso.pRootSignature = _root.Get();
    pso.CS = { code->GetBufferPointer(), code->GetBufferSize() };
    Check(gpu.Device()->CreateComputePipelineState(&pso, IID_PPV_ARGS(&_pipeline)), "compute pipeline");
    D3D12_DESCRIPTOR_HEAP_DESC heap { D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, (srvs + 1) * slots,
                                      D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0 };
    Check(gpu.Device()->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&_heap)), "descriptor heap");
}

ComPtr<ID3DBlob> ComputePass::Compile(const char* source, size_t size, const char* entry)
{
    ComPtr<ID3DBlob> code, error;
    if (FAILED(D3DCompile(source, size, entry, nullptr, nullptr, entry, "cs_5_1", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &error)))
        throw std::runtime_error(error ? static_cast<const char*>(error->GetBufferPointer()) : "shader compile failed");
    return code;
}

ComPtr<ID3DBlob> ComputePass::CompileFile(const std::wstring& file, const char* entry, const D3D_SHADER_MACRO* macros)
{
    ComPtr<ID3DBlob> code, error;
    if (FAILED(D3DCompileFromFile(file.c_str(), macros, D3D_COMPILE_STANDARD_FILE_INCLUDE, entry, "cs_5_1", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                                  &code, &error)))
        throw std::runtime_error(error ? static_cast<const char*>(error->GetBufferPointer()) : "a shader file is missing");
    return code;
}

void ComputePass::Record(ID3D12GraphicsCommandList* list, uint32_t slot, std::initializer_list<ID3D12Resource*> in, ID3D12Resource* out,
                         const void* constants, uint32_t groupsX, uint32_t groupsY)
{
    ID3D12Device* device = _gpu.Device();
    const UINT step = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_CPU_DESCRIPTOR_HANDLE cpu = _heap->GetCPUDescriptorHandleForHeapStart();
    D3D12_GPU_DESCRIPTOR_HANDLE table = _heap->GetGPUDescriptorHandleForHeapStart();
    cpu.ptr += SIZE_T { slot } * (_srvs + 1) * step;
    table.ptr += UINT64 { slot } * (_srvs + 1) * step;
    for (ID3D12Resource* r : in)
    {
        D3D12_SHADER_RESOURCE_VIEW_DESC srv {};
        srv.Format = r ? r->GetDesc().Format : DXGI_FORMAT_R16G16_FLOAT;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MipLevels = 1;
        device->CreateShaderResourceView(r, &srv, cpu);
        cpu.ptr += step;
    }
    device->CreateUnorderedAccessView(out, nullptr, nullptr, cpu);
    ID3D12DescriptorHeap* heaps[] = { _heap.Get() };
    list->SetDescriptorHeaps(1, heaps);
    list->SetComputeRootSignature(_root.Get());
    list->SetPipelineState(_pipeline.Get());
    list->SetComputeRoot32BitConstants(0, _constants, constants, 0);
    list->SetComputeRootDescriptorTable(1, table);
    list->Dispatch(groupsX, groupsY, 1);
}
