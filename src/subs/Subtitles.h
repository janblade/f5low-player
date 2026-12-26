#pragma once
// Subtitles to one picture at output resolution: SubtitleDecoder holds a track (text drawn by libass, or the pictures
// of PGS / DVD / DVB), SubtitleRenderer turns the track at a time into premultiplied RGBA; SubtitleOverlay draws that.
// Decoding and rendering may be on different threads.
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

extern "C"
{
#include <libavcodec/avcodec.h>
}

struct SubtitleRect
{
    int x = 0, y = 0, width = 0, height = 0;
    bool operator==(const SubtitleRect&) const = default;
};

struct SubtitlePicture
{
    const uint8_t* pixels = nullptr; // premultiplied RGBA, width * 4 bytes a row; valid until the next Render
    SubtitleRect place;              // in the output; width 0 = nothing to show
    uint64_t version = 0;            // another number = other pixels or another place
    bool changed = false;            // since the last Render
};

struct SubtitleOptions
{
    double scale = 1;              // size
    double raise = 0;              // moves unpositioned subtitles up, in percent of the picture
    double delay = 0;              // seconds, positive = later
    std::string font = "Segoe UI"; // for SRT, WebVTT and the like (ASS names its own), and the fallback
    bool inBars = true;            // unpositioned subtitles may use the black bars
    bool forcedOnly = false;       // picture subtitles: only those marked forced
    bool operator==(const SubtitleOptions&) const = default;
};

struct SubtitleCore;
struct SubtitleTrackData;
class SubtitleDecoder;

// One per opened file (the fonts are the file's).
class SubtitleRenderer
{
  public:
    SubtitleRenderer();
    ~SubtitleRenderer();
    // A font attachment of the file. Too large or too many are dropped.
    void AddFont(const std::string& name, const void* data, size_t size);
    // The decoded video's size in pixels; 0 = take the rectangle's.
    void SetVideoSize(int width, int height);
    void SetOptions(const SubtitleOptions& options);
    // video: where the picture is shown inside the output. track: nullptr = subtitles off; else one of this renderer's.
    // An unchanged picture costs next to nothing; a new one some ms (first letters, blur), so not at the last moment.
    const SubtitlePicture& Render(const SubtitleDecoder* track, double seconds, int outputWidth, int outputHeight,
                                  SubtitleRect video);

  private:
    friend class SubtitleDecoder;
    struct Impl;
    std::shared_ptr<SubtitleCore> _core;
    std::unique_ptr<Impl> _impl;
};

class SubtitleDecoder
{
  public:
    // How far before a seek's target packets have to be given again (see Reset).
    static constexpr double kSeekPreroll = 30;

    // A track of the file. Throws when the codec cannot be decoded.
    SubtitleDecoder(SubtitleRenderer& renderer, const AVCodecParameters* parameters, AVRational timeBase);
    ~SubtitleDecoder();
    SubtitleDecoder(const SubtitleDecoder&) = delete;
    SubtitleDecoder& operator=(const SubtitleDecoder&) = delete;

    // .srt .ass .ssa .vtt, or .idx / .sub (VobSub, both files), read whole. startTime: the video's first timestamp.
    // codepage: of a text file that is neither UTF-8 nor UTF-16; 0 = guess. stream: the language of a VobSub.
    static std::unique_ptr<SubtitleDecoder> Open(SubtitleRenderer& renderer, const std::filesystem::path& file,
                                                 double startTime = 0, unsigned codepage = 0, int stream = 0);
    // Subtitle files next to the video: the same name, or name.anything.
    static std::vector<std::filesystem::path> FindBeside(const std::filesystem::path& video);

    // Decode and Reset: one thread. A damaged packet is skipped. A packet given twice shows once.
    void Decode(const AVPacket* packet);
    // After a seek. Text events stay (so a text track may also be given whole at the start); pictures are dropped.
    // An event that began before the target shows only if its packet was given: read the subtitle packets again from
    // kSeekPreroll before the target.
    void Reset();

  private:
    friend class SubtitleRenderer;
    explicit SubtitleDecoder(std::shared_ptr<SubtitleCore> core);
    std::unique_ptr<SubtitleTrackData> _data;
};
