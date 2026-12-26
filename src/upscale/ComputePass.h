#pragma once
// One compute shader with root constants at b0, SRVs from t0, one UAV at u0 and a linear clamp sampler at s0.
#include "media/Gpu.h"

#include <d3dcompiler.h>

#include <initializer_list>

class ComputePass
{
  public:
    // slots: descriptor tables that can be in one command list at once.
    ComputePass(Gpu& gpu, ID3DBlob* code, uint32_t srvs, uint32_t constants, uint32_t slots);
    static ComPtr<ID3DBlob> Compile(const char* source, size_t size, const char* entry);
    static ComPtr<ID3DBlob> CompileFile(const std::wstring& file, const char* entry, const D3D_SHADER_MACRO* macros);
    // in: NON_PIXEL_SHADER_RESOURCE, nullptr = an empty view; out: UNORDERED_ACCESS. groups of the dispatch.
    void Record(ID3D12GraphicsCommandList* list, uint32_t slot, std::initializer_list<ID3D12Resource*> in, ID3D12Resource* out,
                const void* constants, uint32_t groupsX, uint32_t groupsY);

  private:
    Gpu& _gpu;
    uint32_t _srvs, _constants;
    ComPtr<ID3D12RootSignature> _root;
    ComPtr<ID3D12PipelineState> _pipeline;
    ComPtr<ID3D12DescriptorHeap> _heap;
};
