// Parameter names and values are those of NVIDIA's public DLSS headers (nvsdk_ngx_defs.h).
#include "Dlss.h"

namespace
{
constexpr int kSuperSampling = 1;                                                   // NVSDK_NGX_Feature
constexpr int kMaxPerf = 0, kBalanced = 1, kMaxQuality = 2, kUltraPerf = 3, kDlaa = 5; // NVSDK_NGX_PerfQuality_Value
constexpr int kMvLowRes = 1 << 1;                                                   // create flag: motion at input size
constexpr auto kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr auto kWrite = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
constexpr auto kCommon = D3D12_RESOURCE_STATE_COMMON;

int Mode(float ratio)
{
    return ratio > 2.5f ? kUltraPerf : ratio > 1.85f ? kMaxPerf : ratio > 1.6f ? kBalanced : ratio > 1.01f ? kMaxQuality : kDlaa;
}
} // namespace

Dlss::Dlss(Gpu& gpu, const std::wstring& dll, uint32_t width, uint32_t height, uint32_t outWidth, uint32_t outHeight, float mvScale)
    : _gpu(gpu), _width(width), _height(height), _mvScale(mvScale)
{
    std::error_code ec;
    const std::filesystem::path folder = std::filesystem::absolute(dll, ec);
    if (ec || !std::filesystem::is_regular_file(folder / L"nvngx_dlss.dll", ec))
        throw std::runtime_error("DLSS: nvngx_dlss.dll (NVIDIA's DLSS) is missing: give its folder with dlss=");
    _core.Open(gpu.Device(), std::filesystem::temp_directory_path(), "DLSS", folder.wstring());
    Load(_core.module, _create, "NVSDK_NGX_D3D12_CreateFeature");
    Load(_core.module, _evaluate, "NVSDK_NGX_D3D12_EvaluateFeature");
    Load(_core.module, _release, "NVSDK_NGX_D3D12_ReleaseFeature");

    _depth = gpu.Filled(width, height, 0.5f);
    _out = gpu.Texture(outWidth, outHeight, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);

    NgxParameters& p = *_core.params;
    p.Set("CreationNodeMask", 1u);
    p.Set("VisibilityNodeMask", 1u);
    p.Set("Width", width);
    p.Set("Height", height);
    p.Set("OutWidth", outWidth);
    p.Set("OutHeight", outHeight);
    p.Set("PerfQualityValue", Mode(static_cast<float>(outWidth) / static_cast<float>(width)));
    p.Set("DLSS.Feature.Create.Flags", kMvLowRes);
    ID3D12GraphicsCommandList* list = gpu.Begin();
    const int result = _create(list, kSuperSampling, &p, &_feature);
    gpu.Run(); // also on failure: the list is open
    if (result != kNgxSuccess || _feature == nullptr)
        throw std::runtime_error("DLSS could not start for this size (" + Hex(result) + ")");
}

Dlss::~Dlss()
{
    if (_feature != nullptr)
        _release(_feature);
    // the DLLs stay loaded: they own GPU objects and threads
}

ID3D12Resource* Dlss::Record(ID3D12GraphicsCommandList* list, ID3D12Resource* color, ID3D12Resource* motion, bool reset)
{
    Gpu::Barrier(list, color, kCommon, kRead);
    Gpu::Barrier(list, motion, kCommon, kRead);
    Gpu::Barrier(list, _depth.Get(), kCommon, kRead);
    Gpu::Barrier(list, _out.Get(), kCommon, kWrite);
    NgxParameters& p = *_core.params;
    p.Set("Color", color);
    p.Set("Output", _out.Get());
    p.Set("Depth", _depth.Get());
    p.Set("MotionVectors", motion);
    p.Set("Jitter.Offset.X", 0.0f);
    p.Set("Jitter.Offset.Y", 0.0f);
    p.Set("MV.Scale.X", _mvScale);
    p.Set("MV.Scale.Y", _mvScale);
    p.Set("Sharpness", 0.0f);
    p.Set("Reset", reset || _first ? 1 : 0);
    p.Set("DLSS.Render.Subrect.Dimensions.Width", _width);
    p.Set("DLSS.Render.Subrect.Dimensions.Height", _height);
    const int result = _evaluate(list, _feature, &p, nullptr);
    if (result != kNgxSuccess)
        throw std::runtime_error("DLSS failed (" + Hex(result) + ")");
    _first = false;
    Gpu::Barrier(list, _out.Get(), kWrite, kCommon);
    Gpu::Barrier(list, _depth.Get(), kRead, kCommon);
    Gpu::Barrier(list, motion, kRead, kCommon);
    Gpu::Barrier(list, color, kRead, kCommon);
    return _out.Get();
}
