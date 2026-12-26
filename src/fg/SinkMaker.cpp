// Intel XeFG and DLSS-G through f5low.dll's capture mode (f5low_capture.h): the host drives the XeFG API as a game would, and
// the frames the library presents arrive in a callback as textures instead of being shown.
#include "FrameMaker.h"
#include "media/Dll.h"

#include <f5low_capture.h>
#include <xell/xell_d3d12.h>
#include <xess_fg/xefg_swapchain_d3d12.h>

#include <condition_variable>
#include <cstdio>
#include <mutex>

namespace
{
// The window the library's swap chain is made for. Intel is content with a hidden one. DLSS-G generates only while the
// top-level window is the foreground one: a visible child of `parent` when the player gives one, else a window of our own
// that takes the focus.
class ChainWindow
{
  public:
    ChainWindow(bool needsForeground, HWND parent) : _takesFocus(needsForeground && parent == nullptr)
    {
        WNDCLASSW wc {};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"f5low_chain";
        RegisterClassW(&wc); // fails harmlessly the second time
        const DWORD style = needsForeground && parent ? WS_CHILD | WS_VISIBLE : WS_OVERLAPPEDWINDOW;
        _window = CreateWindowW(wc.lpszClassName, L"frame generation", style, 0, 0, 64, 64,
                                needsForeground ? parent : nullptr, nullptr, wc.hInstance, nullptr);
        if (_window == nullptr)
            throw std::runtime_error("could not create the frame generation window");
        if (_takesFocus)
        {
            ShowWindow(_window, SW_SHOW);
            TakeFocus();
        }
    }
    ~ChainWindow() { DestroyWindow(_window); }
    ChainWindow(const ChainWindow&) = delete;
    ChainWindow& operator=(const ChainWindow&) = delete;

    HWND Handle() const { return _window; }
    void Update(uint64_t frame)
    {
        for (MSG m; PeekMessageW(&m, _window, 0, 0, PM_REMOVE);)
            DispatchMessageW(&m);
        if (_takesFocus && frame % 30 == 0)
            TakeFocus();
    }

  private:
    void TakeFocus()
    {
        if (GetForegroundWindow() == _window)
            return;
        INPUT alt[2] {}; // a synthetic Alt lets a background process take the focus
        alt[0].type = alt[1].type = INPUT_KEYBOARD;
        alt[0].ki.wVk = alt[1].ki.wVk = VK_MENU;
        alt[1].ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(2, alt, sizeof(INPUT));
        SetForegroundWindow(_window);
    }

    HWND _window = nullptr;
    bool _takesFocus;
};

std::wstring Folder(const std::wstring& path)
{
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? L"." : path.substr(0, slash);
}

// Intel's libxell.dll sits with its libxess_fg.dll: where XEFG_CUDA_INTEL_LIBRARY points, else by f5low.dll
HMODULE LoadXell(const std::wstring& f5lowDll)
{
    std::vector<std::wstring> folders;
    wchar_t intel[MAX_PATH] {};
    const DWORD n = GetEnvironmentVariableW(L"XEFG_CUDA_INTEL_LIBRARY", intel, MAX_PATH);
    if (n > 0 && n < MAX_PATH)
        folders.push_back(Folder(intel));
    folders.push_back(Folder(f5lowDll));
    folders.push_back(Folder(Folder(f5lowDll)));
    for (const std::wstring& folder : folders)
    {
        wchar_t full[MAX_PATH] {};
        if (GetFullPathNameW((folder + L"\\libxell.dll").c_str(), MAX_PATH, full, nullptr) == 0)
            continue;
        if (HMODULE dll = LoadLibraryExW(full, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32))
            return dll;
    }
    throw std::runtime_error("libxell.dll was not found next to libxess_fg.dll or f5low.dll");
}

// The capture callback is one per process, so is this maker
bool g_inUse = false;

class SinkMaker final : public FrameMaker
{
  public:
    SinkMaker(Gpu& gpu, const MakerSetup& s, const std::string& generator, const std::wstring& dll)
        : _gpu(gpu), _setup(s), _name(generator == "dlssg" ? "DLSS-G" : "Intel XeFG")
    {
        if (g_inUse)
            throw std::runtime_error("only one Intel XeFG / DLSS-G maker can exist at a time");
        g_inUse = true;
        try
        {
            Create(generator, dll);
        }
        catch (...)
        {
            Destroy();
            throw;
        }
    }
    ~SinkMaker() override
    {
        Destroy(); // first: after it no callback runs
        if (_unknown > 0 || _short > 0)
            fprintf(stderr, "%s: %llu frames of unknown kind, %llu source frames without all their made ones\n", _name.c_str(),
                    static_cast<unsigned long long>(_unknown), static_cast<unsigned long long>(_short));
    }

    const char* Name() const override { return _name.c_str(); }

    uint32_t Make(const SourceFrame& frame, const std::vector<ID3D12Resource*>& targets) override
    {
        const uint32_t id = _frame++;
        const bool reset = frame.reset || id == 0;
        _window->Update(id);
        WaitForSingleObject(_waitable, 1000);
        {
            std::lock_guard lock(_mutex);
            _wanted = id;
            _targets.assign(targets.begin(), targets.begin() + _setup.count);
            _got = 0;
        }
        const Forget forget { *this }; // on every way out: the targets are the caller's again
        Mark(id, XELL_SIMULATION_START);
        Mark(id, XELL_SIMULATION_END);
        Mark(id, XELL_RENDERSUBMIT_START);

        ComPtr<ID3D12Resource> back;
        Check(_chain->GetBuffer(_chain->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&back)), "GetBuffer");
        ID3D12GraphicsCommandList* list = _gpu.Begin();
        Gpu::Barrier(list, back.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_DEST);
        list->CopyResource(back.Get(), frame.color);
        Gpu::Barrier(list, back.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PRESENT);
        Tag(list, id, XEFG_SWAPCHAIN_RES_MOTION_VECTOR, frame.motion);
        Tag(list, id, XEFG_SWAPCHAIN_RES_DEPTH, _depth.Get());

        // A video has no camera: one that stands still, inverted depth with the far plane at infinity
        xefg_swapchain_frame_constant_data_t constants {};
        for (int i = 0; i < 4; ++i)
            constants.viewMatrix[i * 5] = 1.0f;
        constants.projectionMatrix[0] = 1.0f;
        constants.projectionMatrix[5] = static_cast<float>(_setup.width) / static_cast<float>(_setup.height);
        constants.projectionMatrix[11] = 1.0f;
        constants.projectionMatrix[14] = 0.1f;
        constants.motionVectorScaleX = constants.motionVectorScaleY = 1.0f; // already pixels, this frame -> the one before
        constants.frameRenderTime = frame.milliseconds;
        constants.resetHistory = reset;
        Xefg(_setPresentId(_context, id), "SetPresentId");
        Xefg(_tagConstants(_context, id, &constants), "TagFrameConstants");
        Mark(id, XELL_RENDERSUBMIT_END);
        _gpu.Run();
        back.Reset();
        Mark(id, XELL_PRESENT_START);
        Check(_chain->Present(0, DXGI_PRESENT_ALLOW_TEARING), "Present");
        Mark(id, XELL_PRESENT_END);

        // Present returns once the library's frames reached f5low; wait until the callback has seen every one of them
        std::unique_lock lock(_mutex);
        const uint64_t start = GetTickCount64();
        while (_seen < Delivering())
        {
            if (GetTickCount64() - start > 5000)
                throw std::runtime_error(_name + ": the frames did not arrive within 5 s");
            _arrived.wait_for(lock, std::chrono::milliseconds(1));
        }
        const uint64_t copied = _copies;
        const uint32_t got = _got;
        const std::string failure = _failure;
        lock.unlock();
        _copy->Wait(copied);
        Check(_gpu.Device()->GetDeviceRemovedReason(), "the GPU device");
        if (!failure.empty())
            throw std::runtime_error(_name + ": " + failure);
        if (reset)
            return 0;
        if (got != (1u << _setup.count) - 1)
        {
            ++_short;
            return 0;
        }
        return _setup.count;
    }

  private:
    struct Forget
    {
        SinkMaker& self;
        ~Forget()
        {
            std::lock_guard lock(self._mutex);
            self._targets.clear();
            try
            {
                self._copy->WaitIdle(); // copies into them that a failed Make did not wait for
            }
            catch (const std::exception&)
            {
                // the device is gone or stuck
            }
        }
    };

    void Create(const std::string& generator, const std::wstring& dll)
    {
        const MakerSetup& s = _setup;
        ID3D12Device* device = _gpu.Device();
        HMODULE f5low = LoadLibraryExW(dll.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (f5low == nullptr)
            throw std::runtime_error("f5low.dll could not be loaded");
        // f5low.dll stays loaded: it owns threads
        Load(f5low, _capture, "f5lowCaptureSet"); // first: a release without capture mode lacks it
        Load(f5low, _stats, "f5lowCaptureGetStats");
        int(__cdecl * status)(char*, int) = nullptr;
        Load(f5low, status, "f5lowGetStatus");
        decltype(&xefgSwapChainD3D12CreateContext) createContext = nullptr;
        decltype(&xefgSwapChainD3D12BuildPipelines) build = nullptr;
        decltype(&xefgSwapChainD3D12InitFromSwapChainDesc) init = nullptr;
        decltype(&xefgSwapChainD3D12GetSwapChainPtr) getChain = nullptr;
        decltype(&xefgSwapChainGetProperties) properties = nullptr;
        decltype(&xefgSwapChainSetLoggingCallback) setLog = nullptr;
        decltype(&xefgSwapChainSetLatencyReduction) setLatency = nullptr;
        decltype(&xefgSwapChainSetNumInterpolatedFrames) setCount = nullptr;
        Load(f5low, createContext, "xefgSwapChainD3D12CreateContext");
        Load(f5low, build, "xefgSwapChainD3D12BuildPipelines");
        Load(f5low, init, "xefgSwapChainD3D12InitFromSwapChainDesc");
        Load(f5low, getChain, "xefgSwapChainD3D12GetSwapChainPtr");
        Load(f5low, properties, "xefgSwapChainGetProperties");
        Load(f5low, setLog, "xefgSwapChainSetLoggingCallback");
        Load(f5low, setLatency, "xefgSwapChainSetLatencyReduction");
        Load(f5low, setCount, "xefgSwapChainSetNumInterpolatedFrames");
        Load(f5low, _tag, "xefgSwapChainD3D12TagFrameResource");
        Load(f5low, _tagConstants, "xefgSwapChainTagFrameConstants");
        Load(f5low, _setEnabled, "xefgSwapChainSetEnabled");
        Load(f5low, _setPresentId, "xefgSwapChainSetPresentId");
        Load(f5low, _destroy, "xefgSwapChainDestroy");

        HMODULE xell = LoadXell(dll);
        decltype(&xellD3D12CreateContext) xellCreate = nullptr;
        decltype(&xellSetSleepMode) xellMode = nullptr;
        Load(xell, xellCreate, "xellD3D12CreateContext");
        Load(xell, xellMode, "xellSetSleepMode");
        Load(xell, _marker, "xellAddMarkerData");
        Load(xell, _xellDestroy, "xellDestroyContext");

        _copy = _gpu.NewContext();
        _depth = _gpu.Filled(s.width, s.height, s.flatDepth);

        SetEnvironmentVariableA("F5LOW_GENERATOR", generator.c_str());
        const F5LowCaptureInfo info { F5LOW_CAPTURE_API_VERSION, sizeof(F5LowCaptureInfo), Callback, this };
        if (_capture(&info) != F5LOW_CAPTURE_OK) // before the swap chain: that makes it a capture chain
            throw std::runtime_error(_name + ": f5low refused the capture callback");
        _capturing = true;
        F5LowCaptureStats stats = Stats();
        _base = stats.presented - stats.lost;

        const xefg_swapchain_result_t made = createContext(device, &_context);
        // f5low does not fall back to another generator, but make sure the name on the pictures is the right one
        char reason[512] {};
        const int state = status(reason, sizeof(reason));
        if (made != XEFG_SWAPCHAIN_RESULT_SUCCESS || state != 1 || std::string(reason).rfind(generator + " generator", 0) != 0)
            throw std::runtime_error(_name + " is not available: " + reason);
        setLog(_context, XEFG_SWAPCHAIN_LOGGING_LEVEL_ERROR, Log, this);
        Check(xellCreate(device, &_xell) == XELL_RESULT_SUCCESS ? S_OK : E_FAIL, "xellD3D12CreateContext");
        xell_sleep_params_t sleep {};
        sleep.bLowLatencyMode = 1; // XeFG wants it
        xellMode(_xell, &sleep);
        Xefg(setLatency(_context, _xell), "SetLatencyReduction");
        Xefg(build(_context, nullptr, 1, XEFG_SWAPCHAIN_INIT_FLAG_INVERTED_DEPTH), "BuildPipelines");

        _window = std::make_unique<ChainWindow>(generator == "dlssg", nullptr);
        ComPtr<IDXGIFactory4> factory;
        Check(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "CreateDXGIFactory2");
        DXGI_SWAP_CHAIN_DESC1 desc {};
        desc.Width = s.width;
        desc.Height = s.height;
        desc.Format = s.format;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 3;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        desc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT | DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
        xefg_swapchain_d3d12_init_params_t params {};
        params.initFlags = XEFG_SWAPCHAIN_INIT_FLAG_INVERTED_DEPTH;
        params.maxInterpolatedFrames = XEFG_SWAPCHAIN_USE_MAX_SUPPORTED_INTERPOLATED_FRAMES;
        Xefg(init(_context, _window->Handle(), &desc, nullptr, _gpu.Queue(), factory.Get(), &params), "InitFromSwapChainDesc");
        Xefg(getChain(_context, IID_PPV_ARGS(&_chain)), "GetSwapChainPtr");
        xefg_swapchain_properties_t props {};
        Xefg(properties(_context, &props), "GetProperties");
        if (props.maxSupportedInterpolations < 1)
            throw std::runtime_error(_name + " makes no frames here");
        if (s.count < 1 || s.count > props.maxSupportedInterpolations)
            throw TooMany(_name, props.maxSupportedInterpolations);
        Xefg(setCount(_context, s.count), "SetNumInterpolatedFrames");
        if (s.hdr10 && FAILED(_chain->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020)))
            throw std::runtime_error(_name + " cannot run HDR10 here");
        _waitable = _chain->GetFrameLatencyWaitableObject();
        Xefg(_setEnabled(_context, 1), "SetEnabled");
    }

    // Also after a Create that stopped half way
    void Destroy()
    {
        {
            std::lock_guard lock(_mutex);
            _targets.clear(); // the caller may free them now
        }
        try
        {
            _gpu.WaitIdle();
        }
        catch (const std::exception&)
        {
            // the device is gone or stuck: nothing left to wait for
        }
        if (_waitable)
            CloseHandle(_waitable);
        if (_chain)
            _setEnabled(_context, 0);
        _chain.Reset(); // before Destroy, which wants the last reference
        if (_context)
            _destroy(_context); // ends the callbacks
        if (_capturing)
        {
            // A call of the callback still in progress: each try waits 2 s more, and it cannot take longer than our own
            // bounded waits
            for (int i = 0; i < 10 && _capture(nullptr) == F5LOW_CAPTURE_STILL_RUNNING; ++i)
                fprintf(stderr, "%s: waiting for a frame callback to return\n", _name.c_str());
        }
        {
            std::lock_guard lock(_mutex); // Frame() holds it from start to end
        }
        _copy.reset(); // waits for its copies
        if (_xell)
            _xellDestroy(_xell);
        _window.reset();
        g_inUse = false;
    }

    void Tag(ID3D12GraphicsCommandList* list, uint32_t id, xefg_swapchain_resource_type_t type, ID3D12Resource* resource)
    {
        xefg_swapchain_d3d12_resource_data_t data {};
        data.type = type;
        data.validity = XEFG_SWAPCHAIN_RV_UNTIL_NEXT_PRESENT;
        data.resourceSize = { _setup.width, _setup.height };
        data.pResource = resource;
        data.incomingState = D3D12_RESOURCE_STATE_COMMON;
        Xefg(_tag(_context, list, id, &data), "TagFrameResource");
    }

    void Mark(uint32_t id, xell_latency_marker_type_t marker) { _marker(_xell, id, marker); }

    void Xefg(xefg_swapchain_result_t result, const char* what)
    {
        if (result >= XEFG_SWAPCHAIN_RESULT_SUCCESS) // above 0: warnings
            return;
        std::lock_guard lock(_logMutex);
        throw std::runtime_error(_name + ": " + what + " failed (" + std::to_string(result) + ") " + _log);
    }

    static void Log(const char* message, xefg_swapchain_logging_level_t, void* user)
    {
        SinkMaker& self = *static_cast<SinkMaker*>(user);
        std::lock_guard lock(self._logMutex);
        self._log = message;
    }

    F5LowCaptureStats Stats() const
    {
        F5LowCaptureStats stats {};
        stats.structSize = sizeof(stats);
        _stats(&stats);
        return stats;
    }
    // Frames the callback will have seen once all of this chain's presented ones arrived
    uint64_t Delivering() const
    {
        const F5LowCaptureStats stats = Stats();
        return stats.presented - stats.lost - _base;
    }

    static void __cdecl Callback(void* user, const F5LowCaptureFrame* frame, F5LowCaptureRelease* release)
    {
        static_cast<SinkMaker*>(user)->Frame(*frame, *release);
    }

    // On the chain's thread. Frames are matched by what f5low says they are, never by when they arrive.
    void Frame(const F5LowCaptureFrame& f, F5LowCaptureRelease& release)
    {
        std::lock_guard lock(_mutex);
        if (f.kind == F5LOW_CAPTURE_FRAME_UNKNOWN)
            ++_unknown;
        else if (f.kind == F5LOW_CAPTURE_FRAME_GENERATED && f.sourceFrame == _wanted && f.count == _setup.count + 1 && f.index >= 1 &&
                 f.index <= _targets.size())
        {
            try
            {
                Copy(f, _targets[f.index - 1]);
                release = { _copy->Fence(), _copies };
                _got |= 1u << (f.index - 1);
            }
            catch (const std::exception& e)
            {
                _failure = e.what();
            }
        }
        ++_seen;
        _arrived.notify_all();
    }

    void Copy(const F5LowCaptureFrame& f, ID3D12Resource* target)
    {
        Check(_copy->Queue()->Wait(f.readyFence, f.readyValue), "Wait");
        ID3D12GraphicsCommandList* list = _copy->Begin();
        // both rest in COMMON: the source is promoted and decays back, the target needs the way back spelled out
        list->CopyResource(target, f.texture);
        Gpu::Barrier(list, target, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
        _copies = _copy->Submit();
    }

    Gpu& _gpu;
    MakerSetup _setup;
    std::string _name;

    decltype(&f5lowCaptureSet) _capture = nullptr;
    decltype(&f5lowCaptureGetStats) _stats = nullptr;
    decltype(&xefgSwapChainD3D12TagFrameResource) _tag = nullptr;
    decltype(&xefgSwapChainTagFrameConstants) _tagConstants = nullptr;
    decltype(&xefgSwapChainSetEnabled) _setEnabled = nullptr;
    decltype(&xefgSwapChainSetPresentId) _setPresentId = nullptr;
    decltype(&xefgSwapChainDestroy) _destroy = nullptr;
    decltype(&xellAddMarkerData) _marker = nullptr;
    decltype(&xellDestroyContext) _xellDestroy = nullptr;

    std::unique_ptr<ChainWindow> _window;
    xefg_swapchain_handle_t _context = nullptr;
    xell_context_handle_t _xell = nullptr;
    ComPtr<IDXGISwapChain4> _chain;
    HANDLE _waitable = nullptr;
    ComPtr<ID3D12Resource> _depth;
    uint32_t _frame = 0;
    bool _capturing = false;

    std::unique_ptr<Gpu> _copy; // used on the chain's thread, under _mutex

    std::mutex _mutex; // what Make() and the callback share
    std::condition_variable _arrived;
    std::vector<ID3D12Resource*> _targets;
    std::string _failure;
    uint64_t _wanted = 0, _copies = 0, _seen = 0, _base = 0, _unknown = 0, _short = 0;
    uint32_t _got = 0;

    std::mutex _logMutex;
    std::string _log; // the library's last error
};
} // namespace

std::unique_ptr<FrameMaker> MakeSinkMaker(Gpu& gpu, const MakerSetup& setup, const std::string& generator, const std::wstring& dll)
{
    return std::make_unique<SinkMaker>(gpu, setup, generator, dll);
}
