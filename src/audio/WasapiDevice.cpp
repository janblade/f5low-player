#include "AudioDevice.h"

#include <atomic>

#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace
{
constexpr REFERENCE_TIME kBuffer = 600000; // 60 ms

// Lives inside the device object, so it is not counted.
struct DefaultWatch : IMMNotificationClient
{
    std::atomic<bool> changed = false;

    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override
    {
        if (id != __uuidof(IUnknown) && id != __uuidof(IMMNotificationClient))
            return *out = nullptr, E_NOINTERFACE;
        *out = this;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override
    {
        if (flow == eRender && role == eConsole)
            changed = true;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
};

struct WasapiDevice : IAudioDevice
{
    ComPtr<IMMDeviceEnumerator> devices;
    ComPtr<IAudioClient> client;
    ComPtr<IAudioRenderClient> render;
    ComPtr<IAudioClock> clock;
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    DefaultWatch watch;
    bool watching = false;
    AudioFormat format;
    UINT32 buffer = 0;
    UINT64 frequency = 0;

    ~WasapiDevice() override
    {
        if (watching)
            devices->UnregisterEndpointNotificationCallback(&watch);
        if (client)
            client->Stop();
        client.Reset();
        if (event)
            CloseHandle(event);
    }

    bool Open()
    {
        ComPtr<IMMDevice> device;
        if (!event || FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices))) ||
            FAILED(devices->GetDefaultAudioEndpoint(eRender, eConsole, &device)) ||
            FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client)))
            return false;
        WAVEFORMATEX* mix = nullptr;
        if (FAILED(client->GetMixFormat(&mix)))
            return false;
        format.rate = mix->nSamplesPerSec;
        format.channels = mix->nChannels;
        format.mask = 0;
        if (mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE)
            format.mask = reinterpret_cast<WAVEFORMATEXTENSIBLE*>(mix)->dwChannelMask;
        CoTaskMemFree(mix);
        if (format.mask == 0)
            format.mask = format.channels == 1 ? 0x4 : format.channels == 2 ? 0x3 : format.channels == 6 ? 0x3F : 0x63F;

        WAVEFORMATEXTENSIBLE wanted = {};
        wanted.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
        wanted.Format.nChannels = static_cast<WORD>(format.channels);
        wanted.Format.nSamplesPerSec = format.rate;
        wanted.Format.wBitsPerSample = 32;
        wanted.Format.nBlockAlign = static_cast<WORD>(format.channels * sizeof(float));
        wanted.Format.nAvgBytesPerSec = format.rate * wanted.Format.nBlockAlign;
        wanted.Format.cbSize = sizeof(wanted) - sizeof(wanted.Format);
        wanted.Samples.wValidBitsPerSample = 32;
        wanted.dwChannelMask = format.mask;
        wanted.SubFormat = { WAVE_FORMAT_IEEE_FLOAT, 0, 0x10, { 0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71 } };
        const DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                            AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        if (FAILED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, kBuffer, 0, &wanted.Format, nullptr)) ||
            FAILED(client->SetEventHandle(event)) || FAILED(client->GetBufferSize(&buffer)) ||
            FAILED(client->GetService(IID_PPV_ARGS(&render))) || FAILED(client->GetService(IID_PPV_ARGS(&clock))) ||
            FAILED(clock->GetFrequency(&frequency)) || frequency == 0)
            return false;
        watching = SUCCEEDED(devices->RegisterEndpointNotificationCallback(&watch));
        return true;
    }

    AudioFormat Format() const override { return format; }
    uint32_t BufferFrames() const override { return buffer; }
    void Wait() override { WaitForSingleObject(event, 10); }

    bool FreeFrames(uint32_t& frames) override
    {
        UINT32 padding = 0;
        if (watch.changed || FAILED(client->GetCurrentPadding(&padding)))
            return false;
        frames = buffer - padding;
        return true;
    }

    float* Lock(uint32_t frames) override
    {
        BYTE* data = nullptr;
        return SUCCEEDED(render->GetBuffer(frames, &data)) ? reinterpret_cast<float*>(data) : nullptr;
    }

    bool Unlock(uint32_t frames) override { return SUCCEEDED(render->ReleaseBuffer(frames, 0)); }

    // IAudioClock gives the sample now at the speakers, so the stream's latency is already in it.
    bool Position(uint64_t& frames, double& at) override
    {
        UINT64 position = 0, qpc = 0;
        if (FAILED(clock->GetPosition(&position, &qpc)))
            return false;
        frames = static_cast<uint64_t>(static_cast<double>(position) * format.rate / static_cast<double>(frequency));
        at = static_cast<double>(qpc) * 1e-7;
        return true;
    }

    bool Start() override { return SUCCEEDED(client->Start()); }
    void Stop() override { client->Stop(); }
    void Reset() override { client->Reset(); }
};
} // namespace

std::unique_ptr<IAudioDevice> MakeWasapiDevice()
{
    auto device = std::make_unique<WasapiDevice>();
    if (!device->Open())
        return nullptr;
    return device;
}
