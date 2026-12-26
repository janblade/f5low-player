// What a tester's computer is: graphics cards, driver, shader model, what is decoded in hardware, screens. No names of the
// computer or its user.
#include "bench.h"
#include "media/Gpu.h"

#include <d3d12video.h>
#include <dxgi1_6.h>

#include <cstdio>

int RunInfo()
{
    using Rtl = LONG(WINAPI*)(OSVERSIONINFOW*);
    OSVERSIONINFOW os { sizeof(os) };
    if (const auto version = reinterpret_cast<Rtl>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")))
        version(&os);
    printf("Windows build %lu\n", os.dwBuildNumber);
    ComPtr<IDXGIFactory6> factory;
    Check(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "CreateDXGIFactory2");
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT i = 0; SUCCEEDED(factory->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter))); ++i)
    {
        DXGI_ADAPTER_DESC1 desc {};
        adapter->GetDesc1(&desc);
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
            continue;
        LARGE_INTEGER driver {};
        adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &driver);
        printf("card %u%s: %ls, vendor %04x device %04x, %llu MB, driver %u.%u.%u.%u\n", i, i == 0 ? " (used)" : "", desc.Description, desc.VendorId,
               desc.DeviceId, static_cast<unsigned long long>(desc.DedicatedVideoMemory >> 20), HIWORD(driver.HighPart), LOWORD(driver.HighPart),
               HIWORD(driver.LowPart), LOWORD(driver.LowPart));
        ComPtr<ID3D12Device> device;
        if (const HRESULT made = D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device)); FAILED(made))
        {
            printf("  no Direct3D 12 device with feature level 12_0 (%08lx)\n", static_cast<unsigned long>(made));
            continue;
        }
        D3D12_FEATURE_DATA_SHADER_MODEL model {};
        for (int m = D3D_SHADER_MODEL_6_7; m >= D3D_SHADER_MODEL_6_0; --m) // a runtime refuses the ones it does not know
        {
            model.HighestShaderModel = static_cast<D3D_SHADER_MODEL>(m);
            if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &model, sizeof(model))))
                break;
        }
        D3D12_FEATURE_DATA_D3D12_OPTIONS1 waves {};
        device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS1, &waves, sizeof(waves));
        D3D12_FEATURE_DATA_D3D12_OPTIONS4 half {};
        device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS4, &half, sizeof(half));
        printf("  shader model %x, waves %d (%u to %u lanes), 16-bit %d\n", model.HighestShaderModel, waves.WaveOps, waves.WaveLaneCountMin,
               waves.WaveLaneCountMax, half.Native16BitShaderOpsSupported);
        ComPtr<ID3D12VideoDevice> video;
        if (FAILED(device.As(&video)))
        {
            printf("  no video decoding\n");
            continue;
        }
        const struct
        {
            const char* name;
            GUID profile;
            DXGI_FORMAT format;
        } codecs[] = { { "H.264", D3D12_VIDEO_DECODE_PROFILE_H264, DXGI_FORMAT_NV12 },
                       { "HEVC", D3D12_VIDEO_DECODE_PROFILE_HEVC_MAIN, DXGI_FORMAT_NV12 },
                       { "HEVC 10-bit", D3D12_VIDEO_DECODE_PROFILE_HEVC_MAIN10, DXGI_FORMAT_P010 },
                       { "VP9", D3D12_VIDEO_DECODE_PROFILE_VP9, DXGI_FORMAT_NV12 },
                       { "AV1", D3D12_VIDEO_DECODE_PROFILE_AV1_PROFILE0, DXGI_FORMAT_NV12 } };
        printf("  decodes at 1080p / 2160p:");
        for (const auto& c : codecs)
        {
            printf(" %s", c.name);
            for (const UINT height : { 1080u, 2160u })
            {
                D3D12_FEATURE_DATA_VIDEO_DECODE_SUPPORT can {};
                can.Configuration.DecodeProfile = c.profile;
                can.Width = height * 16 / 9;
                can.Height = height;
                can.DecodeFormat = c.format;
                can.FrameRate = { 60, 1 };
                const bool yes = SUCCEEDED(video->CheckFeatureSupport(D3D12_FEATURE_VIDEO_DECODE_SUPPORT, &can, sizeof(can))) &&
                                 (can.SupportFlags & D3D12_VIDEO_DECODE_SUPPORT_FLAG_SUPPORTED);
                printf(height == 1080 ? " %s /" : " %s;", yes ? "yes" : "no");
            }
        }
        printf("\n");
    }
    DISPLAY_DEVICEW screen { sizeof(screen) };
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &screen, 0); ++i)
    {
        DEVMODEW mode {};
        mode.dmSize = sizeof(mode);
        if ((screen.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) && EnumDisplaySettingsW(screen.DeviceName, ENUM_CURRENT_SETTINGS, &mode))
            printf("screen %lu: %lux%lu at %lu Hz, on %ls\n", i, mode.dmPelsWidth, mode.dmPelsHeight, mode.dmDisplayFrequency, screen.DeviceString);
    }
    return 0;
}
