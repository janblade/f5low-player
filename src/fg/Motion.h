#pragma once
// Optical F5Low on a video: motion from this picture to the one before, and whether there is a cut between them.
#include "media/Gpu.h"
#include "motion/OpticalFlow_Dx12.h"
#include "motion/TrustMask_Dx12.h"
#include "upscale/ComputePass.h"

class Motion
{
  public:
    Motion(Gpu& gpu, uint32_t width, uint32_t height, DXGI_FORMAT format, bool pq);

    struct Result
    {
        ID3D12Resource* motion; // R16G16B16A16_FLOAT, picture size, picture pixels; COMMON state, valid until the next Next()
        bool cut;               // the first picture, or nothing in common with the one before
        bool histogramCut;      // what Optical F5Low said on its own
        float unlike;           // share of the picture that is not found in the one before, 0..1; -1 = too plain to tell
    };
    // color: COMMON state. Waits until the motion is there. After a throw the next call starts afresh.
    Result Next(ID3D12Resource* color);
    void Reset();

  private:
    void Build();
    Result Record(ID3D12Resource* color);

    Gpu& _gpu;
    uint32_t _width, _height;
    DXGI_FORMAT _format;
    bool _pq;
    ComPtr<ID3D12Resource> _motion, _flag; // _flag: the cut flag read back
    ComPtr<ID3D12Resource> _likeness, _cells;  // per cell; read back
    std::unique_ptr<ComputePass> _compare;
    std::unique_ptr<OpticalFlowDx12> _flow;
    std::unique_ptr<TrustMaskDx12> _trust;
};
