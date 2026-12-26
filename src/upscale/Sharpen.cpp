#include "Sharpen.h"

Sharpen::Sharpen(Gpu& gpu, const std::wstring& folder, Kind kind, uint32_t width, uint32_t height, float strength)
{
    // As OptiScaler fills them with its defaults on an SDR picture: twice the UI's strength, Model A / no edge
    // response for BaBa, no motion, no clamp (the UNORM target clamps anyway).
    SetStrength(strength);
    _constants.width = static_cast<int>(width);
    _constants.height = static_cast<int>(height);
    const bool crisp = kind == Kind::OptiCrisp;
    _constants.model = crisp ? 1 : 0;
    const D3D_SHADER_MACRO preset[] = { { "OPTI_MODEL", crisp ? "1" : "0" }, { nullptr, nullptr } };
    const std::wstring file = folder + (kind == Kind::Baba ? L"\\baba_neural_sharpen.hlsl" : L"\\opti_sharpen_fp32.hlsl");
    const ComPtr<ID3DBlob> code = ComputePass::CompileFile(file, "CSMain", kind == Kind::Baba ? nullptr : preset);
    _pass = std::make_unique<ComputePass>(gpu, code.Get(), 2, static_cast<uint32_t>(sizeof(Constants) / 4), 1);
    _out = gpu.Texture(width, height, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
}

void Sharpen::SetStrength(float strength)
{
    if (!(strength >= 0.0f && strength <= 1.0f))
        throw std::runtime_error("strength is 0 to 1");
    _constants.sharpness = strength * 2.0f;
}

ID3D12Resource* Sharpen::Record(ID3D12GraphicsCommandList* list, ID3D12Resource* color)
{
    Gpu::Barrier(list, color, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    Gpu::Barrier(list, _out.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    _pass->Record(list, 0, { color, nullptr }, _out.Get(), &_constants, static_cast<uint32_t>(_constants.width + 15) / 16,
                  static_cast<uint32_t>(_constants.height + 15) / 16);
    Gpu::Barrier(list, _out.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
    Gpu::Barrier(list, color, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
    return _out.Get();
}
