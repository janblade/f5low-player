#pragma once
// AI enlargement with ArtCNN C4F16 (Artoriuz, MIT licence): a small network that makes the brightness exactly twice as large
// and cleans up compression on the way. The colours are enlarged plainly, and the result is brought to the size asked for.
// Plain compute shaders, so any card. The network's numbers are read from its author's unchanged .onnx file.
#include "Resample.h"

#include <string>
#include <vector>

class AiUpscale
{
  public:
    static constexpr uint32_t kMostSide = 8192; // of the picture given: what the textures allow

    // model: ArtCNN_C4F16*.onnx. Throws when it is missing or another one.
    // The size out: at most twice the size in.
    AiUpscale(Gpu& gpu, const std::wstring& model, uint32_t width, uint32_t height, uint32_t outWidth, uint32_t outHeight);
    bool Is(uint32_t width, uint32_t height, uint32_t outWidth, uint32_t outHeight) const
    {
        return width == _width && height == _height && outWidth == _outWidth && outHeight == _outHeight;
    }
    // color: R8G8B8A8_UNORM SDR video values, COMMON before and after. The result likewise, valid until the next call.
    // One set of descriptors: the list with the call before must be finished on the GPU.
    ID3D12Resource* Record(ID3D12GraphicsCommandList* list, ID3D12Resource* color);

  private:
    struct Target
    {
        ComPtr<ID3D12Resource> texture;
        D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
        void To(ID3D12GraphicsCommandList* list, D3D12_RESOURCE_STATES next);
    };
    struct Layer
    {
        ComPtr<ID3D12PipelineState> pipeline;
        ComPtr<ID3D12Resource> weights;
    };
    void Pass(ID3D12GraphicsCommandList* list, uint32_t slot, const Layer& layer, ID3D12Resource* in, ID3D12Resource* second, Target& out,
              uint32_t width, uint32_t height);

    Gpu& _gpu;
    uint32_t _width, _height, _outWidth, _outHeight;
    ComPtr<ID3D12RootSignature> _root;
    ComPtr<ID3D12DescriptorHeap> _heap;
    std::vector<Layer> _layers; // the network's seven, then the one that puts brightness and colour together
    Target _first, _even, _odd, _luma, _twice;
    Resample _down;
};
