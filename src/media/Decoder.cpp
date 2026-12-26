#include "Decoder.h"

#include <algorithm>
#include <cmath>
#include <deque>

#include <d3d12video.h>

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavutil/display.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d12va.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

namespace
{
constexpr int64_t kMostPixels = 8192 * 8192; // a file that asks for more is not one to make room for
// The GPU decoder for this stream, or null. FFmpeg hands the decoders other streams too, and the pictures are then
// silently wrong (lossless H.264 is "High 4:4:4 Predictive" even in 4:2:0), so what is not listed goes to the CPU.
const GUID* GpuProfile(AVCodecID codec, int profile, AVPixelFormat format)
{
    const bool eight = format == AV_PIX_FMT_YUV420P || format == AV_PIX_FMT_YUVJ420P;
    const bool ten = format == AV_PIX_FMT_YUV420P10;
    switch (codec)
    {
    case AV_CODEC_ID_H264:
        if (eight && (profile == AV_PROFILE_H264_CONSTRAINED_BASELINE || profile == AV_PROFILE_H264_MAIN || profile == AV_PROFILE_H264_HIGH))
            return &D3D12_VIDEO_DECODE_PROFILE_H264;
        break;
    case AV_CODEC_ID_HEVC:
        if (eight && profile == AV_PROFILE_HEVC_MAIN)
            return &D3D12_VIDEO_DECODE_PROFILE_HEVC_MAIN;
        if ((eight || ten) && profile == AV_PROFILE_HEVC_MAIN_10)
            return &D3D12_VIDEO_DECODE_PROFILE_HEVC_MAIN10;
        break;
    case AV_CODEC_ID_VP9:
        if (eight && profile == AV_PROFILE_VP9_0)
            return &D3D12_VIDEO_DECODE_PROFILE_VP9;
        if (ten && profile == AV_PROFILE_VP9_2)
            return &D3D12_VIDEO_DECODE_PROFILE_VP9_10BIT_PROFILE2;
        break;
    case AV_CODEC_ID_AV1:
        if ((eight || ten) && profile == AV_PROFILE_AV1_MAIN)
            return &D3D12_VIDEO_DECODE_PROFILE_AV1_PROFILE0;
        break;
    case AV_CODEC_ID_MPEG2VIDEO:
        if (eight && (profile == AV_PROFILE_MPEG2_MAIN || profile == AV_PROFILE_MPEG2_SIMPLE))
            return &D3D12_VIDEO_DECODE_PROFILE_MPEG2;
        break;
    case AV_CODEC_ID_VC1:
    case AV_CODEC_ID_WMV3:
        if (eight)
            return &D3D12_VIDEO_DECODE_PROFILE_VC1;
        break;
    default: break;
    }
    return nullptr;
}

// Asked before FFmpeg tries: its own failed attempt at a size the GPU does not do lost the device (seen with AV1 at
// 64x64 and H.264 at 8208x256, which the query below even calls supported; hence the floor and the ceiling).
bool GpuDecodes(ID3D12Device* device, const AVCodecContext* codec)
{
    const GUID* profile = GpuProfile(codec->codec_id, codec->profile, codec->sw_pix_fmt);
    ComPtr<ID3D12VideoDevice> video;
    const bool odd = (codec->coded_width | codec->coded_height) & 1; // FFmpeg asks for such an NV12 texture: there is none
    const auto [least, most] = std::minmax(codec->coded_width, codec->coded_height);
    if (profile == nullptr || odd || least < 128 || most > 8192 || FAILED(device->QueryInterface(IID_PPV_ARGS(&video))))
        return false;
    D3D12_FEATURE_DATA_VIDEO_DECODE_SUPPORT ask {};
    ask.Configuration.DecodeProfile = *profile;
    ask.Width = static_cast<UINT>(codec->coded_width);
    ask.Height = static_cast<UINT>(codec->coded_height);
    ask.DecodeFormat = codec->sw_pix_fmt == AV_PIX_FMT_YUV420P10 ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12;
    ask.FrameRate = { 30, 1 };
    return SUCCEEDED(video->CheckFeatureSupport(D3D12_FEATURE_VIDEO_DECODE_SUPPORT, &ask, sizeof(ask))) &&
           (ask.SupportFlags & D3D12_VIDEO_DECODE_SUPPORT_FLAG_SUPPORTED) != 0;
}

// FFmpeg offers what it can do for this stream; take D3D12 when it is there and right, else its first CPU format.
AVPixelFormat PickFormat(AVCodecContext* codec, const AVPixelFormat* formats)
{
    for (const AVPixelFormat* f = formats; *f != AV_PIX_FMT_NONE; ++f)
        if (*f == AV_PIX_FMT_D3D12 && GpuDecodes(static_cast<ID3D12Device*>(codec->opaque), codec))
            return *f;
    for (const AVPixelFormat* f = formats; *f != AV_PIX_FMT_NONE; ++f)
        if (!(av_pix_fmt_desc_get(*f)->flags & AV_PIX_FMT_FLAG_HWACCEL))
            return *f;
    return AV_PIX_FMT_NONE;
}

// The colour description of a picture; rgb: its source has no luma and chroma (converted here with BT.709, full range).
ColorInfo ColorOf(const AVFrame* f, int bits, bool rgb)
{
    ColorInfo c;
    c.bits = bits;
    c.fullRange = rgb || f->color_range == AVCOL_RANGE_JPEG;
    c.primaries = f->color_primaries;
    c.transfer = f->color_trc;
    c.pq = f->color_trc == AVCOL_TRC_SMPTE2084;
    c.hlg = f->color_trc == AVCOL_TRC_ARIB_STD_B67;
    if (rgb)
        return c;
    AVColorSpace matrix = f->colorspace;
    if (matrix == AVCOL_SPC_UNSPECIFIED) // untagged: by size. Wide films are often lower than 720 lines and still HD.
        matrix = f->width >= 1280 || f->height > 576 ? AVCOL_SPC_BT709 : AVCOL_SPC_SMPTE170M;
    switch (matrix)
    {
    case AVCOL_SPC_BT709: break;
    case AVCOL_SPC_BT470BG:
    case AVCOL_SPC_SMPTE170M: c.kr = 0.299f, c.kb = 0.114f; break;
    case AVCOL_SPC_SMPTE240M: c.kr = 0.212f, c.kb = 0.087f; break;
    case AVCOL_SPC_FCC: c.kr = 0.30f, c.kb = 0.11f; break;
    case AVCOL_SPC_BT2020_NCL: c.kr = 0.2627f, c.kb = 0.0593f; break;
    default: // YCgCo, ICtCp, constant luminance: not this kind of matrix, the colours would be wrong
    {
        const char* name = av_color_space_name(matrix);
        throw std::runtime_error(std::string("this video's colour format (") + (name ? name : "unknown") + ") is not supported");
    }
    }
    int x = 0, y = 128; // in 1/256 luma pixel; untagged: left, between two rows
    if (f->chroma_location != AVCHROMA_LOC_UNSPECIFIED)
        av_chroma_location_enum_to_pos(&x, &y, f->chroma_location);
    c.chromaX = x / 256.0f;
    c.chromaY = y / 256.0f;
    return c;
}

double Seconds(int64_t ticks, AVRational base) { return ticks * av_q2d(base); }
} // namespace

struct Decoder::Impl
{
    Gpu& gpu;
    AVCodecParameters* par = avcodec_parameters_alloc();
    AVRational timeBase {};
    double frameTime = 1.0 / 25;
    AVCodecContext* codec = nullptr;
    AVBufferRef* hardware = nullptr;
    AVFrame* frame = av_frame_alloc();
    AVFrame* dropped = av_frame_alloc(); // the last picture skipped over, in case the video ends there
    AVFrame* converted = av_frame_alloc();
    SwsContext* scaler = nullptr;
    int scalerFor[4] {}; // width, height, source format, source chroma place
    ComPtr<ID3D12Resource> uploadBuffer, uploaded;

    // A GPU decoder that has not given a picture yet may still turn out not to work: keep what it was given, to give it
    // to the CPU decoder instead. replay: packets still to be sent again (null: the end).
    bool trying = false;
    std::vector<PacketPtr> kept;
    std::deque<PacketPtr> replay;

    double next = 0; // where a picture without a timestamp belongs
    double skipTo = -1;
    double asked = 0;
    bool overshot = false, seen = false;
    bool ended = false; // drained: every picture is out
    uint64_t damaged = 0;
    int errors = 0; // in a row
    int beforeKey = 0; // packets dropped while waiting for a key frame; -1: not waiting
    Picture last;
    bool onGpu = false;

    explicit Impl(Gpu& g) : gpu(g) {}
    ~Impl()
    {
        sws_freeContext(scaler);
        av_frame_free(&converted);
        av_frame_free(&dropped);
        av_frame_free(&frame);
        avcodec_free_context(&codec);
        av_buffer_unref(&hardware);
        avcodec_parameters_free(&par);
    }

    void Open(bool allowGpu)
    {
        if (allowGpu)
        {
            // FFmpeg's preferred AV1 decoder is the CPU one, its own takes D3D12
            const AVCodec* own = par->codec_id == AV_CODEC_ID_AV1 ? avcodec_find_decoder_by_name("av1") : avcodec_find_decoder(par->codec_id);
            if (own && TryOpen(own, true))
            {
                trying = true;
                return;
            }
        }
        OpenCpu();
    }

    void OpenCpu()
    {
        const AVCodec* decoder = nullptr;
        if (par->codec_id == AV_CODEC_ID_AV1) // FFmpeg's own AV1 decoder has no CPU path
            for (const char* name : { "libdav1d", "libaom-av1" })
                if (decoder == nullptr)
                    decoder = avcodec_find_decoder_by_name(name);
        if (decoder == nullptr)
            decoder = avcodec_find_decoder(par->codec_id);
        if (decoder == nullptr || !TryOpen(decoder, false))
            throw std::runtime_error("no decoder can open this video");
    }

    bool TryOpen(const AVCodec* decoder, bool useGpu)
    {
        avcodec_free_context(&codec);
        codec = avcodec_alloc_context3(decoder);
        if (codec == nullptr || avcodec_parameters_to_context(codec, par) < 0)
            return false;
        codec->pkt_timebase = timeBase;
        codec->max_pixels = kMostPixels;
        // The GPU does the work; with frame threads, pictures after a seek into an open GOP came out wrong.
        codec->thread_count = useGpu ? 1 : 0;
        if (useGpu)
        {
            if (hardware == nullptr)
            {
                hardware = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D12VA);
                if (hardware == nullptr)
                    return false;
                auto* d3d = static_cast<AVD3D12VADeviceContext*>(reinterpret_cast<AVHWDeviceContext*>(hardware->data)->hwctx);
                d3d->device = gpu.Device();
                d3d->device->AddRef(); // FFmpeg releases it with the context
                // We read a picture on our queue while the video queue may still use it as a reference of later ones.
                d3d->resource_flags = D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
                if (av_hwdevice_ctx_init(hardware) < 0)
                {
                    av_buffer_unref(&hardware);
                    return false; // this GPU has no D3D12 video decoding
                }
            }
            codec->hw_device_ctx = av_buffer_ref(hardware);
            codec->get_format = PickFormat;
            codec->opaque = gpu.Device();
            codec->extra_hw_frames = 2; // `dropped` and the picture the caller holds
        }
        return avcodec_open2(codec, decoder, nullptr) >= 0;
    }

    // The GPU did not manage this stream: the CPU gets it from the start.
    void FallBack()
    {
        trying = false;
        for (PacketPtr& p : kept)
            replay.push_back(std::move(p));
        kept.clear();
        errors = 0;
        OpenCpu();
    }

    // Damaged data is counted and skipped, whatever the decoder calls it. A GPU attempt that fails in any other way goes
    // to the CPU; playback ends only when nothing but errors comes.
    void Failed(int result, const char* what)
    {
        if (++errors < 200 && (result == AVERROR_INVALIDDATA || !trying))
        {
            ++damaged;
            return;
        }
        if (!trying)
            CheckAv(result, what);
        FallBack();
    }

    bool Send(const AVPacket* packet)
    {
        if (!replay.empty())
            return false;
        // A seek can land between key frames (MPEG-TS): without their reference pictures the others come out wrong.
        if (beforeKey >= 0 && packet)
        {
            if (!(packet->flags & AV_PKT_FLAG_KEY) && ++beforeKey < 600) // some streams never mark one
                return true;
            beforeKey = -1;
            // In an open GOP the pictures shown before this key frame need the group before it, which was not decoded.
            const bool timed = packet->pts != AV_NOPTS_VALUE; // program streams: not every packet; then dts, a frame early
            if (skipTo >= 0 && (timed || packet->dts != AV_NOPTS_VALUE))
                overshot = Seconds(timed ? packet->pts : packet->dts, timeBase) + (timed ? 0 : frameTime) > asked + frameTime / 2;
        }
        if (trying)
        {
            PacketPtr copy;
            if (packet)
            {
                copy.reset(av_packet_clone(packet));
                if (!copy)
                    throw std::bad_alloc();
            }
            kept.push_back(std::move(copy));
        }
        const int sent = avcodec_send_packet(codec, packet);
        if (sent == AVERROR(EAGAIN))
        {
            if (trying)
                kept.pop_back();
            return false;
        }
        if (sent < 0 && sent != AVERROR_EOF)
            Failed(sent, "decoding");
        else if (trying && kept.size() > 64) // far more than any decoder holds back
            FallBack();
        return true;
    }

    // The next good frame of the codec into `frame`; false: it needs a packet, or it has no more.
    bool Decode()
    {
        for (;;)
        {
            const int got = avcodec_receive_frame(codec, frame);
            if (got >= 0)
            {
                errors = 0;
                if (frame->flags & AV_FRAME_FLAG_CORRUPT)
                {
                    ++damaged;
                    continue;
                }
                trying = false;
                kept.clear();
                return true;
            }
            if (got == AVERROR(EAGAIN))
            {
                if (replay.empty())
                    return false;
                const int sent = avcodec_send_packet(codec, replay.front().get());
                if (sent == AVERROR(EAGAIN))
                    throw std::runtime_error("the decoder neither takes nor gives");
                replay.pop_front();
                if (sent < 0 && sent != AVERROR_EOF)
                    Failed(sent, "decoding");
                continue;
            }
            if (got == AVERROR_EOF)
            {
                if (!trying || kept.size() <= 1) // only the end itself: nothing to try again
                {
                    ended = true;
                    return false;
                }
                FallBack();
                continue;
            }
            Failed(got, "decoding");
        }
    }

    // `frame`'s times.
    void Stamp(double& seconds, double& duration)
    {
        duration = frame->duration > 0 ? Seconds(frame->duration, timeBase) : frameTime;
        int64_t ticks = frame->best_effort_timestamp;
        if (ticks == AV_NOPTS_VALUE)
            ticks = frame->pkt_dts;
        seconds = ticks == AV_NOPTS_VALUE ? next : Seconds(ticks, timeBase);
        next = seconds + duration;
    }

    bool Receive(Picture& out)
    {
        for (;;)
        {
            double seconds = 0, duration = 0;
            if (!Decode())
            {
                // At the end with everything skipped over: the last one is what is shown at the asked time.
                if (!ended || skipTo < 0 || dropped->buf[0] == nullptr)
                    return false;
                av_frame_unref(frame);
                av_frame_move_ref(frame, dropped);
                skipTo = -1;
                Stamp(seconds, duration);
            }
            else
            {
                Stamp(seconds, duration);
                if (skipTo >= 0)
                {
                    const double half = std::min(duration, frameTime) / 2;
                    if (!seen)
                        overshot = overshot || seconds > skipTo + half;
                    seen = true;
                    if (seconds + duration <= skipTo + half)
                    {
                        av_frame_unref(dropped);
                        av_frame_move_ref(dropped, frame);
                        continue;
                    }
                    skipTo = -1;
                }
            }
            av_frame_unref(dropped);
            Give(out, seconds, duration);
            return true;
        }
    }

    void Give(Picture& out, double seconds, double duration)
    {
        out.seconds = seconds;
        out.duration = duration;
        out.width = static_cast<uint32_t>(frame->width);
        out.height = static_cast<uint32_t>(frame->height);
        AVRational aspect = frame->sample_aspect_ratio.num > 0 ? frame->sample_aspect_ratio : par->sample_aspect_ratio;
        out.pixelAspect = aspect.num > 0 && aspect.den > 0 ? av_q2d(aspect) : 1;
        out.rotation = Rotation();
        onGpu = frame->format == AV_PIX_FMT_D3D12;
        if (onGpu)
            FromGpu(out);
        else
            FromCpu(out);
        const ColorInfo &a = out.color, &b = last.color;
        out.changed = last.texture &&
                      (out.width != last.width || out.height != last.height || a.bits != b.bits || a.kr != b.kr || a.kb != b.kb ||
                       a.fullRange != b.fullRange || a.primaries != b.primaries || a.transfer != b.transfer || a.chromaX != b.chromaX || a.chromaY != b.chromaY);
        last = out;
    }

    int Rotation() const
    {
        const int32_t* matrix = nullptr;
        if (const AVFrameSideData* side = av_frame_get_side_data(frame, AV_FRAME_DATA_DISPLAYMATRIX))
            matrix = reinterpret_cast<const int32_t*>(side->data);
        else if (const AVPacketSideData* stream = av_packet_side_data_get(par->coded_side_data, par->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX))
            matrix = reinterpret_cast<const int32_t*>(stream->data);
        const double turn = matrix ? -av_display_rotation_get(matrix) : 0; // FFmpeg counts anticlockwise
        return std::isfinite(turn) ? (static_cast<int>(std::lround(turn / 90)) % 4 + 4) % 4 * 90 : 0;
    }

    void FromGpu(Picture& out)
    {
        auto* f = reinterpret_cast<AVD3D12VAFrame*>(frame->data[0]);
        Check(gpu.Queue()->Wait(f->sync_ctx.fence, f->sync_ctx.fence_value), "waiting for the decoder");
        out.texture = f->texture;
        out.slice = static_cast<uint32_t>(f->subresource_index);
        const auto* frames = reinterpret_cast<const AVHWFramesContext*>(frame->hw_frames_ctx->data);
        out.color = ColorOf(frame, frames->sw_format == AV_PIX_FMT_NV12 ? 8 : 10, false);
    }

    // Any CPU format -> NV12 / P010 with the values' range kept. 4:2:0 keeps its chroma samples where they are; the
    // rest is brought to the usual place (left, between two rows).
    void FromCpu(Picture& out)
    {
        const auto from = static_cast<AVPixelFormat>(frame->format);
        const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get(from);
        const bool rgb = (desc->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL)) != 0;
        const int bits = desc->comp[0].depth > 8 ? 10 : 8;
        const AVPixelFormat want = bits > 8 ? AV_PIX_FMT_P010 : AV_PIX_FMT_NV12;
        const int w = frame->width, h = frame->height;
        ColorInfo color = ColorOf(frame, bits, rgb);
        const bool keep = !rgb && desc->log2_chroma_w == 1 && desc->log2_chroma_h == 1;
        if (!keep)
            color.chromaX = 0, color.chromaY = 0.5f;
        const int x = static_cast<int>(color.chromaX * 256), y = static_cast<int>(color.chromaY * 256);
        const int full = frame->color_range == AVCOL_RANGE_JPEG || color.fullRange;
        const int now[4] { w, h, from, x * 1000 + y * 2 + full };
        if (scaler == nullptr || memcmp(scalerFor, now, sizeof(now)) != 0)
        {
            sws_freeContext(scaler);
            scaler = sws_alloc_context();
            if (scaler == nullptr)
                throw std::bad_alloc();
            av_opt_set_int(scaler, "srcw", w, 0);
            av_opt_set_int(scaler, "srch", h, 0);
            av_opt_set_int(scaler, "src_format", from, 0);
            av_opt_set_int(scaler, "dstw", w, 0);
            av_opt_set_int(scaler, "dsth", h, 0);
            av_opt_set_int(scaler, "dst_format", want, 0);
            av_opt_set_int(scaler, "sws_flags", SWS_BILINEAR | SWS_ACCURATE_RND, 0);
            if (keep)
            {
                av_opt_set_int(scaler, "src_h_chr_pos", x, 0);
                av_opt_set_int(scaler, "src_v_chr_pos", y, 0);
            }
            av_opt_set_int(scaler, "dst_h_chr_pos", x, 0);
            av_opt_set_int(scaler, "dst_v_chr_pos", y, 0);
            if (sws_init_context(scaler, nullptr, nullptr) < 0)
                throw std::runtime_error("this pixel format is not supported");
            // Without this swscale turns a full-range picture into limited range.
            const int* matrix = sws_getCoefficients(rgb ? SWS_CS_ITU709 : SWS_CS_DEFAULT);
            sws_setColorspaceDetails(scaler, matrix, full, matrix, full, 0, 1 << 16, 1 << 16);
            memcpy(scalerFor, now, sizeof(now));
        }
        const int evenW = (w + 1) & ~1, evenH = (h + 1) & ~1; // 4:2:0 textures have even sizes
        if (converted->width != evenW || converted->height != evenH || converted->format != want)
        {
            av_frame_unref(converted);
            converted->width = evenW;
            converted->height = evenH;
            converted->format = want;
            CheckAv(av_frame_get_buffer(converted, 0), "allocating a picture");
            const DXGI_FORMAT format12 = bits > 8 ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12;
            uploaded = gpu.Texture(evenW, evenH, format12, D3D12_RESOURCE_FLAG_NONE);
            uploadBuffer.Reset();
        }
        CheckAv(sws_scale(scaler, frame->data, frame->linesize, 0, h, converted->data, converted->linesize), "converting a picture");

        const D3D12_RESOURCE_DESC texture = uploaded->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT foot[2] {};
        UINT rows[2] {};
        UINT64 rowBytes[2] {}, total = 0;
        gpu.Device()->GetCopyableFootprints(&texture, 0, 2, 0, foot, rows, rowBytes, &total);
        if (!uploadBuffer)
            uploadBuffer = gpu.Buffer(total, D3D12_HEAP_TYPE_UPLOAD);
        uint8_t* mapped = nullptr;
        Check(uploadBuffer->Map(0, nullptr, reinterpret_cast<void**>(&mapped)), "Map");
        for (int plane = 0; plane < 2; ++plane)
            for (UINT row = 0; row < rows[plane]; ++row)
                memcpy(mapped + foot[plane].Offset + static_cast<size_t>(row) * foot[plane].Footprint.RowPitch,
                       converted->data[plane] + static_cast<ptrdiff_t>(row) * converted->linesize[plane], rowBytes[plane]);
        uploadBuffer->Unmap(0, nullptr);
        ID3D12GraphicsCommandList* list = gpu.Begin();
        for (UINT plane = 0; plane < 2; ++plane)
        {
            D3D12_TEXTURE_COPY_LOCATION to { uploaded.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {} };
            to.SubresourceIndex = plane;
            D3D12_TEXTURE_COPY_LOCATION source { uploadBuffer.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {} };
            source.PlacedFootprint = foot[plane];
            list->CopyTextureRegion(&to, 0, 0, 0, &source, nullptr);
        }
        Gpu::Barrier(list, uploaded.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
        gpu.Run();
        out.texture = uploaded.Get();
        out.slice = 0;
        out.color = color;
    }
};

Decoder::Decoder(Gpu& gpu, const Demuxer& source, bool allowGpu) : _impl(std::make_unique<Impl>(gpu))
{
    const int video = source.Selected(Kind::Video);
    if (video < 0)
        throw std::runtime_error("the file has no video");
    Impl& d = *_impl;
    if (d.par == nullptr || d.frame == nullptr || d.dropped == nullptr || d.converted == nullptr)
        throw std::bad_alloc();
    CheckAv(avcodec_parameters_copy(d.par, source.Params(video)), "reading the video's settings");
    if (int64_t { d.par->width } * d.par->height > kMostPixels)
        throw std::runtime_error("this video is too large (" + std::to_string(d.par->width) + "x" + std::to_string(d.par->height) +
                                 "; at most as many pixels as 8192x8192)");
    d.timeBase = source.TimeBase(video);
    if (source.FrameRate() > 0)
        d.frameTime = 1 / source.FrameRate();
    d.Open(allowGpu);
}
Decoder::~Decoder() = default;

bool Decoder::Send(const AVPacket* packet) { return _impl->Send(packet); }
bool Decoder::Receive(Picture& out) { return _impl->Receive(out); }

void Decoder::Flush()
{
    Impl& d = *_impl;
    // MPEG-2 on the GPU kept state over a flush: a picture after a seek came out with a wrong reference. A new decoder.
    const AVCodecID id = d.par->codec_id;
    if (d.codec->hw_device_ctx && (id == AV_CODEC_ID_MPEG2VIDEO || id == AV_CODEC_ID_VC1 || id == AV_CODEC_ID_WMV3))
    {
        if (!d.TryOpen(d.codec->codec, true))
            throw std::runtime_error("the video decoder could not be reopened");
    }
    else
        avcodec_flush_buffers(d.codec);
    av_frame_unref(d.dropped);
    d.kept.clear();
    d.replay.clear();
    d.ended = false;
    d.beforeKey = 0;
    d.errors = 0;
    d.skipTo = -1;
    d.next = 0;
}

void Decoder::SkipTo(double seconds)
{
    Impl& d = *_impl;
    d.skipTo = d.asked = d.next = seconds > 0 ? seconds : 0;
    d.seen = d.overshot = false;
}

bool Decoder::Overshot() const { return _impl->overshot; }
bool Decoder::OnGpu() const { return _impl->onGpu; }
const char* Decoder::Codec() const { return _impl->codec->codec->name; }
uint64_t Decoder::Damaged() const { return _impl->damaged; }

VideoReader::VideoReader(Gpu& gpu, const std::string& file, bool allowGpu) : source(file), video(gpu, source, allowGpu)
{
    source.Select(Kind::Audio, -1);
    source.Select(Kind::Subtitle, -1);
}

bool VideoReader::Next(Picture& out)
{
    for (;;)
    {
        if (video.Receive(out))
            return true;
        if (_ended)
            return false;
        _ended = !source.Read(_packet.get());
        if (!video.Send(_ended ? nullptr : _packet.get()))
            throw std::runtime_error("the decoder does not take data");
    }
}

bool VideoReader::Seek(double seconds, Picture& out)
{
    // Some containers (MPEG-TS) seek to a place after the key frame needed: go further back until the first picture
    // decoded is not later than asked for.
    for (double back = 0;; back = back > 0 ? back * 4 : 1)
    {
        source.Seek(seconds - back);
        video.Flush();
        video.SkipTo(seconds);
        _ended = false;
        const bool got = Next(out);
        if ((got && !video.Overshot()) || seconds - back <= 0)
            return got;
    }
}
