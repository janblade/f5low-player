#pragma once
// Video packets -> pictures as NV12 / P010 textures on our device: decoded there by the GPU where it can (D3D12 video
// decoding), else decoded by the CPU and uploaded. No threads of its own.
#include "Demuxer.h"
#include "Gpu.h"

struct ColorInfo
{
    float kr = 0.2126f, kb = 0.0722f; // luma weights (BT.709)
    bool fullRange = false;
    bool pq = false, hlg = false; // HDR10's and HLG's transfer curves
    int bits = 8;
    int primaries = 2, transfer = 2;     // H.273 code points (AVColorPrimaries, AVColorTransferCharacteristic); 2: untagged
    float chromaX = 0.0f, chromaY = 0.5f; // where the first chroma sample sits, in luma pixels from the first one
};

struct Picture
{
    ID3D12Resource* texture = nullptr; // NV12 or P010, COMMON state; valid until the next call on the decoder
    uint32_t slice = 0;
    uint32_t width = 0, height = 0; // the visible part, from the top left; can be odd
    double seconds = 0, duration = 0;
    double pixelAspect = 1; // width of a pixel : its height
    int rotation = 0;       // degrees to turn it clockwise for showing: 0, 90, 180, 270
    bool changed = false;   // size, depth or colours differ from the picture before
    ColorInfo color;
};

class Decoder
{
  public:
    // For the video track chosen in `source` (copied: the two can live on different threads afterwards).
    Decoder(Gpu& gpu, const Demuxer& source, bool allowGpu = true);
    ~Decoder();
    Decoder(const Decoder&) = delete;
    Decoder& operator=(const Decoder&) = delete;

    // packet: one of the video track, or null at the end. False: take pictures with Receive first, then send it again
    // (that cannot happen right after Receive returned false).
    bool Send(const AVPacket* packet);
    // The next picture in display order; false: send a packet (after the null one: there are no more). The caller must
    // have finished all GPU work on the picture before (the decoder reuses its textures).
    bool Receive(Picture& out);
    // Forgets everything sent: after a seek.
    void Flush();
    // Receive drops the pictures before the one shown at `seconds` (the last one, if the video ends before it).
    void SkipTo(double seconds);
    // The key frame decoding started from after SkipTo, or the first picture, was later than asked for: the seek did
    // not go back far enough.
    bool Overshot() const;

    bool OnGpu() const;
    const char* Codec() const;
    uint64_t Damaged() const; // packets and pictures skipped as broken

  private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

// Demuxer and decoder of one file's video, for callers with no use for the other tracks (their packets are dropped).
class VideoReader
{
  public:
    VideoReader(Gpu& gpu, const std::string& file, bool allowGpu = true);

    bool Next(Picture& out); // false at the end
    // The picture shown at `seconds` (the last one, if the video is shorter); false if there is none.
    bool Seek(double seconds, Picture& out);

    bool OnGpu() const { return video.OnGpu(); }
    const char* Codec() const { return video.Codec(); }
    double FrameRate() const { return source.FrameRate(); }

    Demuxer source;
    Decoder video;

  private:
    PacketPtr _packet = MakePacket();
    bool _ended = false;
};
