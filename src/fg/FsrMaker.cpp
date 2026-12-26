// FSR frame generation through the FidelityFX API, without its swap chain: the made pictures land in our textures.
#include "FrameMaker.h"
#include "media/Dll.h"

#include <dx12/ffx_api_dx12.h>
#include <ffx_framegeneration.h>

#include <cstdio>

namespace
{
void Message(uint32_t type, const wchar_t* text)
{
    fprintf(stderr, "FSR %s: %ls\n", type == FFX_API_MESSAGE_TYPE_ERROR ? "error" : "warning", text);
}

void Ffx(ffxReturnCode_t code, const char* what)
{
    if (code != FFX_API_RETURN_OK)
        throw std::runtime_error(std::string("FSR: ") + what + " failed (" + std::to_string(code) + ")");
}

class FsrMaker final : public FrameMaker
{
  public:
    FsrMaker(Gpu& gpu, const MakerSetup& s, const std::wstring& dll) : _gpu(gpu), _setup(s)
    {
        if (s.count < 1 || s.count > std::size(ffxDispatchDescFrameGeneration {}.outputs))
            throw std::runtime_error("FSR makes 1 to 4 frames");
        _dll = LoadLibraryExW(dll.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (_dll == nullptr)
            throw std::runtime_error("amd_fidelityfx_loader_dx12.dll could not be loaded");
        PfnFfxCreateContext create = nullptr;
        PfnFfxQuery query = nullptr;
        Load(_dll, create, "ffxCreateContext");
        Load(_dll, query, "ffxQuery");
        Load(_dll, _destroy, "ffxDestroyContext");
        Load(_dll, _configure, "ffxConfigure");
        Load(_dll, _dispatch, "ffxDispatch");

        _depth = gpu.Filled(s.width, s.height, s.flatDepth);

        ffxCreateBackendDX12Desc backend {};
        backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
        backend.device = gpu.Device();
        ffxCreateContextDescFrameGenerationVersion version {};
        version.header = { FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_VERSION, &backend.header };
        version.version = FFX_FRAMEGENERATION_VERSION;
        ffxCreateContextDescFrameGeneration desc {};
        desc.header = { FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION, &version.header };
        desc.flags = FFX_FRAMEGENERATION_ENABLE_DEPTH_INVERTED | (s.hdr10 ? FFX_FRAMEGENERATION_ENABLE_HIGH_DYNAMIC_RANGE : 0);
        desc.displaySize = desc.maxRenderSize = { s.width, s.height };
        desc.backBufferFormat = ffxApiGetSurfaceFormatDX12(s.format);
        Ffx(create(&_context, &desc.header, nullptr), "creating frame generation");

        // The loader picks the provider (the machine-learned one only on the cards it supports): say which it was
        ffxQueryGetProviderVersion provider {};
        provider.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
        if (query(&_context, &provider.header) == FFX_API_RETURN_OK && provider.versionName != nullptr)
            _name += std::string(" ") + provider.versionName;
        // FSR 3's provider writes only outputs[0], at the halfway point, whatever it is asked for. Other providers are
        // untested: `f5bench square fsr 4 truth` has to pass before the player offers them.
        if (s.count > 1 && _name.rfind("FSR 3.", 0) == 0)
        {
            _destroy(&_context, nullptr);
            throw std::runtime_error(_name + " makes 1 frame per source frame (2x only)");
        }
        ffxConfigureDescGlobalDebug1 log {};
        log.header.type = FFX_API_CONFIGURE_DESC_TYPE_GLOBALDEBUG1;
        log.fpMessage = Message;
        log.debugLevel = FFX_API_CONFIGURE_GLOBALDEBUG_LEVEL_WARNINGS;
        _configure(&_context, &log.header);

    }
    ~FsrMaker() override // the DLL stays loaded
    {
        try
        {
            _gpu.WaitIdle(); // a Make that threw may have left work behind
        }
        catch (const std::exception&)
        {
            _depth.Detach(); // stuck: leaked rather than freed under the GPU, like the context
            return;
        }
        _destroy(&_context, nullptr);
    }

    const char* Name() const override { return _name.c_str(); }

    uint32_t Make(const SourceFrame& frame, const std::vector<ID3D12Resource*>& targets) override
    {
        const uint64_t id = _frame++; // FSR resets itself unless this steps by exactly 1
        const bool reset = frame.reset || id == 0;
        const FfxApiRect2D all { 0, 0, static_cast<int32_t>(_setup.width), static_cast<int32_t>(_setup.height) };

        ffxConfigureDescFrameGeneration config {};
        config.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
        config.frameGenerationEnabled = true;
        config.flags = FFX_FRAMEGENERATION_FLAG_NO_SWAPCHAIN_CONTEXT_NOTIFY;
        config.generationRect = all;
        config.frameID = id;
        Ffx(_configure(&_context, &config.header), "configure");

        ID3D12GraphicsCommandList* list = _gpu.Begin();
        ffxDispatchDescFrameGenerationPrepareV2 prepare {};
        prepare.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_V2;
        prepare.frameID = id;
        prepare.flags = config.flags;
        prepare.commandList = list;
        prepare.renderSize = { _setup.width, _setup.height };
        prepare.motionVectorScale = { 1.0f, 1.0f }; // already pixels, this frame -> the one before, as FSR wants them
        prepare.frameTimeDelta = frame.milliseconds;
        prepare.reset = reset;
        // A video has no camera: any sane one, standing still
        prepare.cameraNear = 0.1f;
        prepare.cameraFar = 1000.0f;
        prepare.cameraFovAngleVertical = 1.0f;
        prepare.viewSpaceToMetersFactor = 1.0f;
        prepare.cameraUp[1] = prepare.cameraRight[0] = prepare.cameraForward[2] = 1.0f;
        prepare.depth = ffxApiGetResourceDX12(_depth.Get(), FFX_API_RESOURCE_STATE_COMMON);
        prepare.motionVectors = ffxApiGetResourceDX12(frame.motion, FFX_API_RESOURCE_STATE_COMMON);
        Ffx(_dispatch(&_context, &prepare.header), "prepare");

        ffxDispatchDescFrameGeneration generate {};
        generate.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION;
        generate.commandList = list;
        generate.presentColor = ffxApiGetResourceDX12(frame.color, FFX_API_RESOURCE_STATE_COMMON);
        for (uint32_t k = 0; k < _setup.count; ++k)
            generate.outputs[k] = ffxApiGetResourceDX12(targets.at(k), FFX_API_RESOURCE_STATE_COMMON);
        generate.numGeneratedFrames = _setup.count;
        generate.reset = reset;
        generate.backbufferTransferFunction = _setup.hdr10 ? FFX_API_BACKBUFFER_TRANSFER_FUNCTION_PQ : FFX_API_BACKBUFFER_TRANSFER_FUNCTION_SRGB;
        generate.minMaxLuminance[0] = 0.001f; // nits of an ordinary HDR10 master; only read for HDR
        generate.minMaxLuminance[1] = 1000.0f;
        generate.generationRect = all;
        generate.frameID = id;
        Ffx(_dispatch(&_context, &generate.header), "frame generation"); // a reset frame is dispatched too: it is the next one's history
        _gpu.Run();
        return reset ? 0 : _setup.count;
    }

  private:
    Gpu& _gpu;
    MakerSetup _setup;
    std::string _name = "FSR";
    HMODULE _dll = nullptr;
    PfnFfxDestroyContext _destroy = nullptr;
    PfnFfxConfigure _configure = nullptr;
    PfnFfxDispatch _dispatch = nullptr;
    ffxContext _context = nullptr;
    ComPtr<ID3D12Resource> _depth;
    uint64_t _frame = 0;
};
} // namespace

std::unique_ptr<FrameMaker> MakeFsrMaker(Gpu& gpu, const MakerSetup& setup, const std::wstring& dll)
{
    return std::make_unique<FsrMaker>(gpu, setup, dll);
}
