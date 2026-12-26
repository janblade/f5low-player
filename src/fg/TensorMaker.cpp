// XeFG Tensor through f5low.dll's "frames only" API (f5low_frames.h).
#include "FrameMaker.h"
#include "media/Dll.h"

#include <f5low_frames.h>

#include <algorithm>

namespace
{
class TensorMaker final : public FrameMaker
{
  public:
    TensorMaker(Gpu& gpu, const MakerSetup& s, const std::wstring& dll) : _gpu(gpu), _setup(s)
    {
        if (s.count < 1 || s.count > F5LOW_FRAMES_MAX_GENERATED)
            throw std::runtime_error("XeFG Tensor makes 1 to 5 frames");
        _dll = LoadLibraryExW(dll.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (_dll == nullptr)
            throw std::runtime_error("f5low.dll could not be loaded");
        Load(_dll, _create, "f5lowFramesCreate");
        Load(_dll, _status, "f5lowFramesBuildStatus");
        Load(_dll, _generate, "f5lowFramesGenerate");
        Load(_dll, _destroy, "f5lowFramesDestroy");
        Load(_dll, _error, "f5lowFramesLastError");
        ID3D12Device* device = gpu.Device();
        Check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&_consumed)), "CreateFence");
        Check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&_done)), "CreateFence");

        _depth = gpu.Filled(s.width, s.height, s.flatDepth);

        F5LowFramesCreateInfo info {};
        info.apiVersion = F5LOW_FRAMES_API_VERSION;
        info.device = device;
        info.width = s.width;
        info.height = s.height;
        info.colorFormat = s.format;
        info.maxGenerated = s.count;
        info.flags = F5LOW_FRAMES_FLAG_DEPTH_INVERTED | (s.hdr10 ? F5LOW_FRAMES_FLAG_HDR10 : 0);
        if (_create(&info, &_context) != F5LOW_FRAMES_OK)
            throw std::runtime_error(std::string("XeFG Tensor: ") + _error(nullptr));
        for (int waited = 0; _status(_context) != F5LOW_FRAMES_OK; waited += 10)
        {
            if (_status(_context) != F5LOW_FRAMES_NOT_READY || waited > 60000)
            {
                const std::string why = _error(_context);
                _destroy(_context);
                throw std::runtime_error("XeFG Tensor could not be built: " + why);
            }
            Sleep(10);
        }
    }
    ~TensorMaker() override // the DLL stays loaded: it owns threads
    {
        // Destroy waits without a bound, and f5low may still use what it was given: after a timeout both are leaked
        if (_done->GetCompletedValue() >= _signalled && _consumed->GetCompletedValue() >= _signalled)
            _destroy(_context);
        else
            _depth.Detach();
    }

    const char* Name() const override { return "XeFG Tensor"; }

    uint32_t Make(const SourceFrame& frame, const std::vector<ID3D12Resource*>& targets) override
    {
        const uint64_t id = _frame++;
        F5LowFramesInput in {};
        in.color = frame.color;
        in.motion = frame.motion;
        in.depth = _depth.Get();
        in.motionWidth = in.depthWidth = _setup.width;
        in.motionHeight = in.depthHeight = _setup.height;
        in.motionScale[0] = in.motionScale[1] = 1.0f;
        in.cameraNear = 0.1f;
        in.cameraFar = 1000.0f;
        in.depthInverted = 1;
        in.reset = frame.reset;
        in.frameId = id;
        in.consumedFence = _consumed.Get();
        in.consumedValue = id + 1;
        F5LowFramesOutput out {};
        out.count = std::min(_setup.count, static_cast<uint32_t>(targets.size())); // fewer need no rebuild
        for (uint32_t k = 0; k < out.count; ++k)
            out.targets[k] = targets.at(k);
        out.doneFence = _done.Get();
        out.doneValue = id + 1;
        const F5LowFramesResult result = _generate(_context, &in, &out);
        _signalled = id + 1;
        // f5low signals both on every return, also after an error
        WaitFence(_consumed.Get(), id + 1, "XeFG Tensor");
        WaitFence(_done.Get(), id + 1, "XeFG Tensor");
        Check(_gpu.Device()->GetDeviceRemovedReason(), "the GPU device");
        if (result == F5LOW_FRAMES_NOT_READY) // the frame was not taken: no made pictures this time
            return 0;
        if (result != F5LOW_FRAMES_OK)
            throw std::runtime_error(std::string("XeFG Tensor: ") + _error(_context));
        return out.generated;
    }

  private:
    Gpu& _gpu;
    MakerSetup _setup;
    HMODULE _dll = nullptr;
    decltype(&f5lowFramesCreate) _create = nullptr;
    decltype(&f5lowFramesBuildStatus) _status = nullptr;
    decltype(&f5lowFramesGenerate) _generate = nullptr;
    decltype(&f5lowFramesDestroy) _destroy = nullptr;
    decltype(&f5lowFramesLastError) _error = nullptr;
    F5LowFramesContext _context = nullptr;
    ComPtr<ID3D12Fence> _consumed, _done;
    ComPtr<ID3D12Resource> _depth;
    uint64_t _frame = 0, _signalled = 0;
};
} // namespace

std::unique_ptr<FrameMaker> MakeTensorMaker(Gpu& gpu, const MakerSetup& setup, const std::wstring& dll)
{
    return std::make_unique<TensorMaker>(gpu, setup, dll);
}
