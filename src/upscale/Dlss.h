#pragma once
// DLSS Super Resolution on video pictures: NVIDIA's nvngx_dlss.dll through the driver's NGX core, fed with Optical
// F5Low's motion, one flat depth and no jitter. A video has none of the sub-pixel jitter DLSS expects from a game.
#include "nr/Ngx.h"

class Dlss
{
  public:
    // dll: the folder of nvngx_dlss.dll. mvScale: 1 = the motion as it is (this picture to the one before, in input
    // pixels); other values exist to test that convention.
    Dlss(Gpu& gpu, const std::wstring& dll, uint32_t width, uint32_t height, uint32_t outWidth, uint32_t outHeight, float mvScale);
    ~Dlss();
    Dlss(const Dlss&) = delete;
    Dlss& operator=(const Dlss&) = delete;

    // color, motion: COMMON before and after. reset: the first picture or a cut. The result is COMMON and valid until
    // the next call. One list at a time.
    ID3D12Resource* Record(ID3D12GraphicsCommandList* list, ID3D12Resource* color, ID3D12Resource* motion, bool reset);

  private:
    Gpu& _gpu;
    uint32_t _width, _height;
    float _mvScale;
    bool _first = true;
    NgxCore _core;
    void* _feature = nullptr;
    int(__cdecl* _create)(ID3D12GraphicsCommandList*, int, NgxParameters*, void**) = nullptr;
    int(__cdecl* _evaluate)(ID3D12GraphicsCommandList*, const void*, NgxParameters*, void*) = nullptr;
    int(__cdecl* _release)(void*) = nullptr;
    ComPtr<ID3D12Resource> _depth, _out;
};
