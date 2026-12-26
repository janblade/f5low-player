#include "Track.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <functional>
#include <string_view>

extern "C"
{
#include <libavutil/mathematics.h>
}

// Limits for what a file may make us keep.
namespace
{
constexpr size_t kEventBytes = 64 << 10, kTextBytes = 64 << 20, kCueBytes = 256 << 20;
constexpr int kCanvas = 8192;

std::atomic<uint64_t> nextId { 1 };

void AddText(SubtitleTrackData& t, const char* line, double start, double seconds)
{
    const size_t length = strnlen(line, kEventBytes + 1);
    if (length > kEventBytes || t.seen.size() >= size_t(kEvents) || t.textBytes + length > kTextBytes)
        return;
    // The first field is FFmpeg's counter: it starts over after a flush, except for ASS where it is the file's.
    std::string_view text(line, length);
    if (t.plain)
        text.remove_prefix(std::min(text.find(',') + 1, text.size()));
    const long long ms = llround(start * 1000), duration = llround(std::clamp(seconds < 0 ? 5.0 : seconds, 0.0, 86400.0) * 1000);
    const size_t hash = std::hash<std::string_view> {}(text) ^ std::hash<long long> {}(ms * 1000003 + duration);
    if (!t.seen.insert(hash).second)
        return;
    t.textBytes += length;
    const int before = t.text->n_events;
    ass_process_chunk(t.text, const_cast<char*>(line), static_cast<int>(length), ms, duration);
    if (t.plain && t.text->n_events > before)
        t.text->events[before].ReadOrder = before; // FFmpeg's counter repeats after a flush
}

SubtitleBitmap Convert(const AVSubtitleRect& r)
{
    SubtitleBitmap b { { r.x, r.y, r.w, r.h }, (r.flags & AV_SUBTITLE_FLAG_FORCED) != 0, {}, std::vector<uint32_t>(256) };
    const uint32_t* palette = reinterpret_cast<const uint32_t*>(r.data[1]); // 0xAARRGGBB
    for (int i = 0; i < std::clamp(r.nb_colors, 0, 256); ++i)
    {
        const uint32_t c = palette[i], a = c >> 24;
        const auto times = [a](uint32_t v) { return ((v & 255) * a + 127) / 255; };
        b.palette[i] = times(c >> 16) | times(c >> 8) << 8 | times(c) << 16 | a << 24;
    }
    b.pixels.reserve(size_t(r.w) * r.h);
    for (int y = 0; y < r.h; ++y)
        b.pixels.insert(b.pixels.end(), r.data[0] + y * r.linesize[0], r.data[0] + y * r.linesize[0] + r.w);
    return b;
}

size_t Bytes(const SubtitleCue& cue)
{
    size_t n = sizeof(cue);
    for (const SubtitleBitmap& b : cue.images)
        n += b.pixels.size() + b.palette.size() * 4;
    return n;
}

// Of the cues that began, the last one shows (a display replaces the one before it); the same one given again replaces
// itself.
void AddCue(SubtitleTrackData& t, SubtitleCue cue)
{
    auto at = std::lower_bound(t.cues.begin(), t.cues.end(), cue.start,
                               [](const SubtitleCue& c, double start) { return c.start < start - 0.0005; });
    if (at != t.cues.end() && at->start < cue.start + 0.0005)
    {
        t.cueBytes -= Bytes(*at);
        at = t.cues.erase(at);
    }
    t.cueBytes += Bytes(cue);
    t.cues.insert(at, std::move(cue));
    while (t.cueBytes > kCueBytes && t.cues.size() > 1)
    {
        t.cueBytes -= Bytes(t.cues.front());
        t.cues.erase(t.cues.begin());
    }
}
} // namespace

SubtitleTrackData::~SubtitleTrackData()
{
    if (text != nullptr)
    {
        const std::lock_guard lock(core->mutex);
        ass_free_track(text);
    }
    avcodec_free_context(&codec);
}

SubtitleDecoder::SubtitleDecoder(std::shared_ptr<SubtitleCore> core) : _data(std::make_unique<SubtitleTrackData>())
{
    _data->core = std::move(core);
    _data->id = nextId++;
}

SubtitleDecoder::SubtitleDecoder(SubtitleRenderer& renderer, const AVCodecParameters* parameters, AVRational timeBase)
    : SubtitleDecoder(renderer._core)
{
    SubtitleTrackData& t = *_data;
    const AVCodec* decoder = avcodec_find_decoder(parameters->codec_id);
    if (decoder != nullptr && decoder->type == AVMEDIA_TYPE_SUBTITLE)
        t.codec = avcodec_alloc_context3(decoder);
    if (t.codec == nullptr || avcodec_parameters_to_context(t.codec, parameters) < 0)
        throw std::runtime_error("no decoder for this subtitle track");
    t.codec->pkt_timebase = t.timeBase = timeBase;
    if (avcodec_open2(t.codec, decoder, nullptr) < 0)
        throw std::runtime_error("the subtitle decoder cannot open this track");
    const AVCodecDescriptor* kind = avcodec_descriptor_get(parameters->codec_id);
    if (kind != nullptr && (kind->props & AV_CODEC_PROP_TEXT_SUB) != 0)
    {
        t.plain = parameters->codec_id != AV_CODEC_ID_ASS && parameters->codec_id != AV_CODEC_ID_SSA;
        const std::lock_guard lock(t.core->mutex);
        t.text = ass_new_track(t.core->library);
        if (t.text == nullptr)
            throw std::runtime_error("libass cannot make a track");
        ass_set_check_readorder(t.text, 0); // AddText knows the repeats
        if (t.codec->subtitle_header != nullptr)
            ass_process_codec_private(t.text, reinterpret_cast<char*>(t.codec->subtitle_header),
                                      t.codec->subtitle_header_size);
        for (int i = 0; t.plain && i < t.text->n_styles; ++i)
            t.text->styles[i].Encoding = -1; // the line's own first letters say whether it reads right to left
        t.core->fontsChanged = true; // a header may carry fonts
    }
}

SubtitleDecoder::~SubtitleDecoder() = default;

void SubtitleDecoder::Decode(const AVPacket* packet)
{
    SubtitleTrackData& t = *_data;
    if (t.codec == nullptr || packet == nullptr || packet->size <= 0)
        return;
    AVSubtitle sub {};
    int got = 0;
    if (avcodec_decode_subtitle2(t.codec, &sub, &got, packet) < 0 || !got)
        return;
    const int64_t stamp = sub.pts != AV_NOPTS_VALUE ? sub.pts : 0;
    const double start = stamp / double(AV_TIME_BASE) + sub.start_display_time / 1000.0 + t.offset;
    double seconds = -1; // unknown: until the next one
    if (sub.end_display_time != UINT32_MAX && sub.end_display_time > sub.start_display_time)
        seconds = (sub.end_display_time - sub.start_display_time) / 1000.0;
    else if (packet->duration > 0)
        seconds = packet->duration * av_q2d(t.timeBase);
    {
        const std::lock_guard lock(t.core->mutex);
        if (t.text != nullptr)
        {
            for (unsigned i = 0; i < sub.num_rects; ++i)
                if (sub.rects[i]->ass != nullptr)
                    AddText(t, sub.rects[i]->ass, start, seconds);
        }
        else
        {
            SubtitleCue cue { start, seconds < 0 ? std::numeric_limits<double>::infinity() : start + seconds,
                              t.codec->width, t.codec->height, nextId++, {} };
            for (unsigned i = 0; i < sub.num_rects; ++i)
            {
                const AVSubtitleRect& r = *sub.rects[i];
                if (r.type == SUBTITLE_BITMAP && r.w > 0 && r.h > 0 && r.w <= kCanvas && r.h <= kCanvas &&
                    std::abs(r.x) <= kCanvas && std::abs(r.y) <= kCanvas && r.data[0] != nullptr && r.data[1] != nullptr)
                    cue.images.push_back(Convert(r));
            }
            if (cue.canvasWidth > kCanvas || cue.canvasHeight > kCanvas)
                cue.canvasWidth = cue.canvasHeight = 0;
            AddCue(t, std::move(cue));
        }
    }
    avsubtitle_free(&sub);
}

void SubtitleDecoder::Reset()
{
    const std::lock_guard lock(_data->core->mutex);
    if (_data->codec != nullptr && _data->text == nullptr && !_data->whole)
    {
        avcodec_flush_buffers(_data->codec);
        _data->cues.clear();
        _data->cueBytes = 0;
    }
}
