#pragma once
// NVIDIA RTX Video Super Resolution: the D3D11 video processor with NVIDIA's stream extension, fed with the decoder's
// NV12. The extension's GUID and struct are from mpv's video/filter/vf_d3d11vpp.c (and Chromium's swap chain
// presenter, which it names); the code is our own. The driver may ignore the extension without saying so, so a second
// processor does the same blit without it and the two results can be compared.
#include "media/Decoder.h"

#include <memory>

class RtxVideo
{
  public:
    RtxVideo(Gpu& gpu, uint32_t width, uint32_t height, uint32_t outWidth, uint32_t outHeight, bool debug);
    ~RtxVideo();

    struct Result
    {
        Image enhanced, plain; // with and without the extension, R8G8B8A8
        double gpuMs, wallMs;  // of the blit with the extension: D3D11 timestamps, and submit to done
    };
    // in: the decoder's 8-bit SDR picture. Its pixels go through system memory to the D3D11 device.
    Result Next(const Picture& in);

    long ExtensionResult() const; // HRESULT of switching the extension on
    uint64_t DebugErrors() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};
