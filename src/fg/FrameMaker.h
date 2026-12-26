#pragma once
// What every frame generator looks like to the player: pictures in, in-between pictures out as textures.
#include "media/Gpu.h"

#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

struct SourceFrame
{
    ID3D12Resource* color = nullptr;  // R8G8B8A8_UNORM or R10G10B10A2_UNORM, COMMON state
    ID3D12Resource* motion = nullptr; // R16G16B16A16_FLOAT, xy = picture pixels to where the content was before; COMMON
    bool reset = false;               // a cut or a seek: nothing in common with the frame before
    float milliseconds = 1000.0f / 30; // from the frame before to this one
};

struct MakerSetup
{
    uint32_t width = 0, height = 0;
    DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM;
    bool hdr10 = false;
    uint32_t count = 1;     // frames to make between two source frames
    float flatDepth = 0.5f; // a video has no depth: every pixel gets this one
};

// Thrown by a maker that runs here, but makes no more than `most` pictures between two
struct TooMany : std::runtime_error
{
    uint32_t most;
    TooMany(const std::string& name, uint32_t m) : std::runtime_error(name + " makes 1 to " + std::to_string(m) + " frames here"), most(m) {}
};

class FrameMaker
{
  public:
    virtual ~FrameMaker() = default;
    virtual const char* Name() const = 0;
    // Makes setup.count pictures between the frame before and this one, evenly spaced, into targets (COMMON state).
    // Returns how many were made: count, or 0 where there is no frame before or the generator cannot take this one.
    // Waits until they are done. frame's textures are complete on the GPU when called (another context's work: Wait for
    // it first). The targets stay alive as long as the maker. A maker is used by the thread of the context it was made with.
    virtual uint32_t Make(const SourceFrame& frame, const std::vector<ID3D12Resource*>& targets) = 0;
};

// f5low.dll's own generator (NVIDIA). Throws with the reason when it cannot run here.
std::unique_ptr<FrameMaker> MakeTensorMaker(Gpu& gpu, const MakerSetup& setup, const std::wstring& f5lowDll);
// AMD's FSR through amd_fidelityfx_loader_dx12.dll; any GPU. Throws like the above.
std::unique_ptr<FrameMaker> MakeFsrMaker(Gpu& gpu, const MakerSetup& setup, const std::wstring& loaderDll);
// Intel XeFG ("intel") or DLSS-G ("dlssg") through f5low.dll's capture mode (f5low_capture.h). DLSS-G takes the focus.
// One such maker at a time. Throws like the above.
std::unique_ptr<FrameMaker> MakeSinkMaker(Gpu& gpu, const MakerSetup& setup, const std::string& generator, const std::wstring& f5lowDll);
