#include "AudioDecoder.h"

#include <cmath>
#include <stdexcept>
#include <vector>

extern "C"
{
#include <libavutil/channel_layout.h>
#include <libavutil/mathematics.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

namespace
{
constexpr double kJitter = 0.005; // timestamps closer than this to the sample count are rounding, not a gap

bool Believable(int rate) { return rate >= 1000 && rate <= 768000; }
}

struct AudioDecoder::Impl
{
    AVCodecContext* codec = nullptr;
    AVFrame* frame = av_frame_alloc();
    SwrContext* swr = nullptr;
    AVRational timeBase;
    AudioFormat output;
    // what swr was set up for
    int inRate = 0, inFormat = -1;
    AVChannelLayout inLayout = {};
    double expected = NAN; // media time of the next decoded sample
    std::vector<float> samples;

    ~Impl()
    {
        swr_free(&swr);
        av_channel_layout_uninit(&inLayout);
        av_frame_free(&frame);
        avcodec_free_context(&codec);
    }

    void Drop()
    {
        swr_free(&swr);
        expected = NAN;
    }

    bool Configure()
    {
        swr_free(&swr);
        inRate = frame->sample_rate;
        inFormat = frame->format;
        if (!Believable(inRate))
            return false;
        if (av_channel_layout_copy(&inLayout, &frame->ch_layout) < 0)
            return false;
        AVChannelLayout in = {}, out = {};
        if (inLayout.order == AV_CHANNEL_ORDER_UNSPEC)
            av_channel_layout_default(&in, inLayout.nb_channels);
        else
            av_channel_layout_copy(&in, &inLayout);
        av_channel_layout_from_mask(&out, output.mask);
        const int set = swr_alloc_set_opts2(&swr, &out, AV_SAMPLE_FMT_FLT, static_cast<int>(output.rate), &in,
                                            static_cast<AVSampleFormat>(inFormat), inRate, 0, nullptr);
        av_channel_layout_uninit(&in);
        av_channel_layout_uninit(&out);
        if (set < 0)
            return false;
        av_opt_set_double(swr, "rematrix_maxval", 1.0, 0); // a downmix of full-scale channels must not clip
        return swr_init(swr) >= 0;
    }

    // in = null: what the resampler still holds.
    void Convert(const uint8_t* const* in, int count, double seconds, const Sink& sink)
    {
        const int room = swr_get_out_samples(swr, count);
        if (room <= 0)
            return;
        samples.resize(static_cast<size_t>(room) * output.channels);
        uint8_t* out = reinterpret_cast<uint8_t*>(samples.data());
        const int made = swr_convert(swr, &out, room, in, count);
        if (made > 0)
            sink({ seconds, samples.data(), static_cast<uint32_t>(made), output });
    }

    void Drain(const Sink& sink)
    {
        if (swr != nullptr && !std::isnan(expected))
            Convert(nullptr, 0, expected - static_cast<double>(swr_get_delay(swr, inRate)) / inRate, sink);
        swr_free(&swr);
    }

    void Take(const Sink& sink)
    {
        const int64_t stamp = frame->pts != AV_NOPTS_VALUE ? frame->pts : frame->best_effort_timestamp;
        double seconds = stamp != AV_NOPTS_VALUE ? static_cast<double>(stamp) * av_q2d(timeBase)
                         : std::isnan(expected)  ? 0.0
                                                 : expected;
        const bool jump = std::abs(seconds - expected) > kJitter;
        if (swr == nullptr || jump || frame->sample_rate != inRate || frame->format != inFormat ||
            av_channel_layout_compare(&frame->ch_layout, &inLayout) != 0)
        {
            Drain(sink); // what is inside belongs before the jump
            if (!Configure())
                return swr_free(&swr);
        }
        else
            seconds = expected;
        expected = seconds + static_cast<double>(frame->nb_samples) / inRate;
        const double first = seconds - static_cast<double>(swr_get_delay(swr, inRate)) / inRate;
        Convert(frame->extended_data, frame->nb_samples, first, sink);
    }

    void Receive(const Sink& sink)
    {
        // Anything but a frame ends the loop: more input wanted, the end, or a damaged frame.
        while (avcodec_receive_frame(codec, frame) >= 0)
            Take(sink);
    }
};

AudioDecoder::AudioDecoder(const AVCodecParameters* parameters, AVRational timeBase, const AudioFormat& output)
    : _impl(std::make_unique<Impl>())
{
    if (parameters->sample_rate != 0 && !Believable(parameters->sample_rate)) // 0: only the frames will tell
        throw std::runtime_error("this sound track's sample rate is out of range");
    const AVCodec* decoder = avcodec_find_decoder(parameters->codec_id);
    if (decoder != nullptr)
        _impl->codec = avcodec_alloc_context3(decoder);
    if (_impl->codec == nullptr || _impl->frame == nullptr ||
        avcodec_parameters_to_context(_impl->codec, parameters) < 0)
        throw std::runtime_error("no decoder for this sound track");
    _impl->codec->pkt_timebase = timeBase; // lets FFmpeg trim the codec's priming and move the timestamps with it
    if (avcodec_open2(_impl->codec, decoder, nullptr) < 0)
        throw std::runtime_error("the sound decoder cannot open this track");
    _impl->timeBase = timeBase;
    _impl->output = output;
}

AudioDecoder::~AudioDecoder() = default;

void AudioDecoder::SetOutput(const AudioFormat& output)
{
    if (output == _impl->output)
        return;
    _impl->output = output;
    swr_free(&_impl->swr);
}

void AudioDecoder::Decode(const AVPacket* packet, const Sink& sink)
{
    if (avcodec_send_packet(_impl->codec, packet) == AVERROR(EAGAIN))
    {
        _impl->Receive(sink);
        avcodec_send_packet(_impl->codec, packet);
    }
    _impl->Receive(sink);
    if (packet == nullptr)
        _impl->Drain(sink);
}

void AudioDecoder::Reset()
{
    avcodec_flush_buffers(_impl->codec);
    _impl->Drop();
}
