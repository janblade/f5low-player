#pragma once
// The sound device as the output sees it: 32-bit float, interleaved. A fake one drives the tests.
#include <cstdint>
#include <memory>

struct AudioFormat
{
    uint32_t rate = 48000;
    uint32_t channels = 2;
    uint32_t mask = 3; // speakers, Windows' bits (the same as FFmpeg's)
    bool operator==(const AudioFormat&) const = default;
};

class IAudioDevice
{
  public:
    virtual ~IAudioDevice() = default;
    virtual AudioFormat Format() const = 0;
    virtual uint32_t BufferFrames() const = 0;
    // Waits until the device wants data, or a few milliseconds.
    virtual void Wait() = 0;
    // The calls below return false (Lock: null) when the device is gone or no longer the default one.
    virtual bool FreeFrames(uint32_t& frames) = 0;
    virtual float* Lock(uint32_t frames) = 0;
    virtual bool Unlock(uint32_t frames) = 0;
    // Frames that have been heard since the last Reset, and the time of that reading (Clock::Qpc's base).
    virtual bool Position(uint64_t& frames, double& at) = 0;
    virtual bool Start() = 0;
    virtual void Stop() = 0;  // keeps what is buffered
    virtual void Reset() = 0; // stopped only: drops it
};

// The default output in shared mode, at its mix rate and speaker layout; null when there is none. The calling thread
// must have COM initialised, and only it may use the device.
std::unique_ptr<IAudioDevice> MakeWasapiDevice();
