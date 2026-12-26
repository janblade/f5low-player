#pragma once
// OptiScaler-F5's two neural sharpeners (third_party/sharpen, unchanged) on the enlarged picture.
#include "ComputePass.h"

#include <memory>

class Sharpen
{
  public:
    enum class Kind { Baba, OptiNatural, OptiCrisp };
    // folder: where the two .hlsl files are. strength: OptiScaler's Sharpness, 0 .. 1.
    Sharpen(Gpu& gpu, const std::wstring& folder, Kind kind, uint32_t width, uint32_t height, float strength);
    void SetStrength(float strength);
    // color: R8G8B8A8_UNORM, COMMON before and after. The result likewise, valid until the next call.
    ID3D12Resource* Record(ID3D12GraphicsCommandList* list, ID3D12Resource* color);

  private:
    // the shaders' cbuffer Params (RCAS_Common's InternalConstantsBaba)
    struct Constants
    {
        float sharpness, edgeResponse;
        int model, viewMode, clampOutput, dynamicSharpen, displaySizeMV, debug;
        float motionSharpness, mvScaleX, mvScaleY, motionThreshold, motionScaleLimit;
        int width, height, motionWidth, motionHeight, hdr, padding;
    } _constants {};
    ComPtr<ID3D12Resource> _out;
    std::unique_ptr<ComputePass> _pass;
};
