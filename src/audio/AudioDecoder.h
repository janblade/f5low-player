#pragma once
// Turns one audio stream's packets into float blocks in the device's format, each stamped with its media time.
#include "AudioDevice.h"

#include <functional>
#include <memory>

extern "C"
{
#include <libavcodec/avcodec.h>
}

struct AudioBlock
{
    double seconds = 0; // media time of the first frame
    const float* samples = nullptr;
    uint32_t frames = 0;
    AudioFormat format;
};

class AudioDecoder
{
  public:
    using Sink = std::function<void(const AudioBlock&)>;

    // Throws when the stream cannot be decoded.
    AudioDecoder(const AVCodecParameters* parameters, AVRational timeBase, const AudioFormat& output);
    ~AudioDecoder();
    AudioDecoder(const AudioDecoder&) = delete;
    AudioDecoder& operator=(const AudioDecoder&) = delete;

    // For a device that changed (AudioOutput::Format).
    void SetOutput(const AudioFormat& output);
    // null: end of stream. A damaged packet is skipped.
    void Decode(const AVPacket* packet, const Sink& sink);
    // After a seek.
    void Reset();

  private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};
