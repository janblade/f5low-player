#pragma once
// Neural Rendering (DLSS-NR) on one source picture: NVIDIA's model (nvngx_dlssnr.dll) through our forwarder, or our
// vendor-neutral port. Both are a DLL named nvngx.dll_dlssnr.dll with the same calls; the port exports
// dlssnr_backend_id, and only the NVIDIA one needs the driver's NGX core.
#include "media/Gpu.h"

#include <memory>

struct NrSettings
{
    uint32_t width = 0, height = 0; // the picture
    float model = 1.0f;             // the model's size as a share of the picture's, 0.25 .. 1
    float intensity = 1.0f;         // 0 .. 1; NVIDIA gives the same picture above 1, the port ignores it
    int preset = 0;                 // the model's render preset, 0 = its default (the port's network is set in nr_port.ini)
};

class NeuralRendering
{
  public:
    // engine: the nvngx.dll_dlssnr.dll to use. model: nvngx_dlssnr.dll (the port only reads its weights from it).
    NeuralRendering(Gpu& gpu, const std::wstring& engine, const std::wstring& model, const NrSettings& settings);
    ~NeuralRendering();
    NeuralRendering(const NeuralRendering&) = delete;
    NeuralRendering& operator=(const NeuralRendering&) = delete;

    // color: SDR R8G8B8A8 video values. motion: Optical F5Low's (picture size, picture pixels). Both COMMON before and
    // after. reset: nothing before this picture (first one, cut). The result is COMMON and valid until the next call.
    // One list at a time: the one before must have finished on the GPU.
    ID3D12Resource* Record(ID3D12GraphicsCommandList* list, ID3D12Resource* color, ID3D12Resource* motion, bool reset);

    // Takes effect with the next Record.
    void SetIntensity(float intensity);
    bool IsPort() const;
    uint32_t ModelWidth() const;
    uint32_t ModelHeight() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};
