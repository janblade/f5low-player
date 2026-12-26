#pragma once
// The classic change of size: Lanczos, 3 lobes, one pass along x and one along y. Smaller: every pixel counts.
#include "ComputePass.h"

class Resample
{
  public:
    Resample(Gpu& gpu, uint32_t width, uint32_t height, uint32_t outWidth, uint32_t outHeight);
    // color: video values, R8G8B8A8_UNORM or finer, COMMON before and after. The result: R8G8B8A8_UNORM, COMMON, valid until the next call.
    ID3D12Resource* Record(ID3D12GraphicsCommandList* list, ID3D12Resource* color);

  private:
    uint32_t _width, _height, _outWidth, _outHeight;
    ComPtr<ID3D12Resource> _wide, _out;
    ComputePass _pass;
};
