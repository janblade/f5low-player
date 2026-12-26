#pragma once
// NV12 / P010 picture -> RGB texture (R8G8B8A8_UNORM, or R10G10B10A2_UNORM for 10-bit), values as encoded in the video.
#include "Decoder.h"

class YuvToRgb
{
  public:
    explicit YuvToRgb(Gpu& gpu);
    // out: ALLOW_UNORDERED_ACCESS, COMMON state before and after, the picture's visible size.
    void Record(ID3D12GraphicsCommandList* list, const Picture& in, ID3D12Resource* out);

  private:
    Gpu& _gpu;
    ComPtr<ID3D12RootSignature> _root;
    ComPtr<ID3D12PipelineState> _pipeline;
    ComPtr<ID3D12DescriptorHeap> _heap;
};
