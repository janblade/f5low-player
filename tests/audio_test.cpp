// Decoder + output against a fake device (nothing is played).
//   audio_test                                  timelines, gaps, seek, speed, channel mapping (packets made here)
//   audio_test file <media> <ref.f32> <seek> <tolerance> <click seconds>...   (tests/audio_test.py)
//   audio_test device                           5 s on the real device, muted and silent
#include "audio/AudioOutput.h"
#include "check.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

#include <objbase.h>

extern "C"
{
#include <libavformat/avformat.h>
}

namespace
{
struct Speaker
{
    AudioFormat format;
    double now = 1000;
    bool present = true, lost = false, running = false;
    uint32_t buffer = 2880;
    uint64_t played = 0;
    std::deque<float> queued;
    std::vector<float> heard;

    void Advance(double seconds)
    {
        now += seconds;
        if (!running)
            return;
        const size_t frames = std::min<size_t>(std::llround(seconds * format.rate), queued.size() / format.channels);
        heard.insert(heard.end(), queued.begin(), queued.begin() + frames * format.channels);
        queued.erase(queued.begin(), queued.begin() + frames * format.channels);
        played += frames;
    }
    size_t Frames() const { return heard.size() / format.channels; }
};

struct FakeDevice : IAudioDevice
{
    Speaker& s;
    std::vector<float> locked;
    explicit FakeDevice(Speaker& speaker) : s(speaker)
    {
        s.lost = s.running = false;
        s.played = 0;
        s.queued.clear();
    }
    AudioFormat Format() const override { return s.format; }
    uint32_t BufferFrames() const override { return s.buffer; }
    void Wait() override { Sleep(1); }
    bool FreeFrames(uint32_t& frames) override
    {
        frames = s.buffer - static_cast<uint32_t>(s.queued.size() / s.format.channels);
        return !s.lost;
    }
    float* Lock(uint32_t frames) override
    {
        locked.assign(static_cast<size_t>(frames) * s.format.channels, 99.0f);
        return locked.data();
    }
    bool Unlock(uint32_t) override
    {
        s.queued.insert(s.queued.end(), locked.begin(), locked.end());
        return !s.lost;
    }
    bool Position(uint64_t& frames, double& at) override
    {
        frames = s.played;
        at = s.now;
        return !s.lost;
    }
    bool Start() override { return s.running = true; }
    void Stop() override { s.running = false; }
    void Reset() override
    {
        s.queued.clear();
        s.played = 0;
    }
};

struct Rig
{
    Speaker speaker;
    Clock clock{ [this] { return speaker.now; } };
    AudioOutput out;
    explicit Rig(AudioFormat format = {}, double ringSeconds = 30)
        : speaker{ format },
          out(clock,
              [this]() -> std::unique_ptr<IAudioDevice>
              { return speaker.present ? std::make_unique<FakeDevice>(speaker) : nullptr; },
              { ringSeconds, false })
    {
    }
    void Run(double seconds)
    {
        for (int i = std::lround(seconds * 100); i > 0; --i)
        {
            out.Pump();
            speaker.Advance(0.01);
        }
    }
    // A constant-value block: what is heard tells which block it was.
    bool Tone(double at, double seconds, float value, uint64_t epoch)
    {
        std::vector<float> s(std::llround(seconds * speaker.format.rate) * speaker.format.channels, value);
        return out.Write({ at, s.data(), static_cast<uint32_t>(s.size() / speaker.format.channels), speaker.format }, epoch);
    }
    float At(double second) const
    {
        const size_t i = std::llround(second * speaker.format.rate) * speaker.format.channels;
        return i < speaker.heard.size() ? speaker.heard[i] : -99.0f;
    }
    // First heard frame that holds `value`.
    long long First(float value) const
    {
        for (size_t i = 0; i < speaker.heard.size(); i += speaker.format.channels)
            if (speaker.heard[i] == value)
                return static_cast<long long>(i / speaker.format.channels);
        return -1;
    }
};

bool Near(double a, double b, double within = 1e-6) { return std::abs(a - b) <= within; }

void Timelines()
{
    { // gap kept, late part dropped, underrun is silence with no shift
        Rig rig;
        const uint64_t e = rig.out.Flush(10);
        rig.Run(0.2);
        CHECK(Near(rig.clock.Now(), 10)); // held until there is sound
        rig.Tone(10, 0.5, 0.1f, e);
        rig.Tone(11.5, 0.5, 0.2f, e); // one second missing in the timestamps
        rig.Run(1.9); // not to the end: that would be an underrun
        CHECK(Near(rig.clock.Now(), 10 + rig.speaker.Frames() / 48000.0));
        CHECK(rig.First(0.1f) == 0);
        CHECK(rig.First(0.2f) == 72000);
        CHECK(rig.At(1.0) == 0);
        const uint64_t dry = rig.out.Underruns();
        CHECK(dry == 0);
        rig.Run(1.0); // nothing left: silence, the clock goes on
        CHECK(rig.out.Underruns() > 0);
        CHECK(Near(rig.clock.Now(), 10 + rig.speaker.Frames() / 48000.0) && rig.clock.Now() > 12.85);
        const double late = rig.clock.Now() - 0.1;
        rig.Tone(late, 0.5, 0.3f, e); // 0.1 s of it is in the past
        rig.Run(1.0);
        const long long first = rig.First(0.3f);
        CHECK(first >= std::llround((late - 10) * 48000) + 4800);
        CHECK(rig.At(late - 10 + 0.49) == 0.3f && rig.At(late - 10 + 0.51) == 0);
    }
    { // blocks around the seek point, and nothing of the old epoch after it
        Rig rig;
        uint64_t e = rig.out.Flush(0);
        rig.Tone(0, 5, 0.1f, e);
        rig.Run(1);
        const size_t before = rig.speaker.Frames();
        const uint64_t old = e;
        e = rig.out.Flush(100.005);
        CHECK(Near(rig.clock.Now(), 100.005));
        CHECK(!rig.Tone(1, 1, 0.9f, old));
        rig.Tone(99.99, 0.015, 0.2f, e); // ends where the seek lands: all before it
        rig.Tone(100.005, 0.1, 0.3f, e);
        rig.Run(0.2);
        CHECK(rig.First(0.2f) == -1 && rig.First(0.9f) == -1);
        CHECK(rig.First(0.3f) == static_cast<long long>(before));
        e = rig.out.Flush(200);
        const size_t mid = rig.speaker.Frames();
        std::vector<float> ramp(4800 * 2);
        for (size_t i = 0; i < ramp.size(); ++i)
            ramp[i] = static_cast<float>(i / 2) / 4800;
        rig.out.Write({ 199.99, ramp.data(), 4800, rig.speaker.format }, e); // 480 frames before the point
        rig.Run(0.2);
        CHECK(rig.speaker.heard[mid * 2] == 480.0f / 4800);
    }
    { // pause, soft volume, mute
        Rig rig;
        const uint64_t e = rig.out.Flush(0);
        rig.Tone(0, 5, 0.5f, e);
        rig.Run(1);
        rig.clock.Pause();
        const double stood = rig.clock.Now();
        const size_t frames = rig.speaker.Frames();
        rig.Run(1);
        CHECK(Near(rig.clock.Now(), stood) && rig.speaker.Frames() == frames);
        rig.clock.Resume();
        rig.Run(0.5);
        CHECK(Near(rig.clock.Now(), rig.speaker.Frames() / 48000.0));
        rig.out.SetMuted(true);
        rig.Run(0.5);
        float step = 0;
        for (size_t i = frames * 2; i + 2 < rig.speaker.heard.size(); i += 2)
            step = std::max(step, std::abs(rig.speaker.heard[i + 2] - rig.speaker.heard[i]));
        CHECK(rig.speaker.heard.back() == 0 && step > 0 && step < 0.002f);
    }
    { // finished with nothing: the clock does not wait
        Rig rig;
        rig.out.Finish(rig.out.Flush(5));
        rig.Run(1);
        CHECK(rig.clock.Now() > 5.9 && rig.out.Underruns() == 0);
    }
    { // no device, then one; then lost; then another format
        Speaker* s = nullptr;
        Rig rig;
        s = &rig.speaker;
        s->present = false;
        rig.speaker.lost = true;
        rig.out.Pump(); // the constructor's device goes away
        const uint64_t e = rig.out.Flush(0);
        rig.Tone(0, 4, 0.1f, e);
        rig.Run(1);
        CHECK(!rig.out.HasDevice() && Near(rig.clock.Now(), 1, 0.03));
        s->present = true;
        s->heard.clear();
        double previous = rig.clock.Now();
        rig.Run(1);
        CHECK(rig.out.HasDevice() && rig.clock.Now() >= previous + 0.9 && rig.First(0.1f) >= 0);
        s->lost = true;
        previous = rig.clock.Now();
        rig.Run(0.5);
        CHECK(rig.out.HasDevice() && !s->lost && rig.clock.Now() >= previous + 0.4);
        s->lost = true;
        s->format = { 44100, 6, 0x3F };
        rig.Run(0.1);
        CHECK(rig.out.Format() == s->format);
    }
}

// Speed. Clicks are 30 ms bursts, one piece of the overlap-add long: at 2x a much shorter one can fall between two.
constexpr double kPi = 3.14159265358979;

struct Speeds
{
    Rig rig;
    std::vector<std::pair<size_t, double>> log; // heard frames -> the clock there
    explicit Speeds(AudioFormat format = {}, double ringSeconds = 30) : rig(format, ringSeconds) {}

    void Run(double seconds)
    {
        for (int i = std::lround(seconds * 100); i > 0; --i)
        {
            const double before = rig.clock.Now();
            rig.Run(0.01);
            CHECK(rig.clock.Now() >= before);
            log.push_back({ rig.speaker.Frames(), rig.clock.Now() });
        }
    }
    uint64_t Write(double from, double seconds, const std::function<float(double)>& signal, uint64_t epoch)
    {
        const uint32_t rate = rig.speaker.format.rate, channels = rig.speaker.format.channels;
        std::vector<float> s;
        for (long long i = 0; i < std::llround(seconds * rate); ++i)
            s.insert(s.end(), channels, signal(from + static_cast<double>(i) / rate));
        rig.out.Write({ from, s.data(), static_cast<uint32_t>(s.size() / channels), rig.speaker.format }, epoch);
        return epoch;
    }
    // The clock when heard frame `frame` was at the speakers.
    double Media(size_t frame) const
    {
        const auto at = std::lower_bound(log.begin(), log.end(), frame,
                                         [](const auto& entry, size_t f) { return entry.first < f; });
        if (at == log.begin() || at == log.end())
            return -1e9;
        const auto from = at - 1;
        return from->second + (at->second - from->second) * static_cast<double>(frame - from->first) /
                                  static_cast<double>(at->first - from->first);
    }
    // Every click between `from` and `to` (media) is heard where the clock says it is.
    void Clicks(double from, double to, const std::vector<double>& clicks, const char* what)
    {
        const uint32_t channels = rig.speaker.format.channels;
        double worst = 0;
        int count = 0;
        for (double click : clicks)
        {
            if (click < from || click > to)
                continue;
            double energy = 0, weighted = 0;
            for (size_t i = log.front().first; i < log.back().first; ++i)
            {
                const double media = Media(i);
                if (std::abs(media - click) > 0.06)
                    continue;
                const double v = rig.speaker.heard[i * channels];
                energy += v * v;
                weighted += v * v * media;
            }
            const double error = energy > 0.2 ? std::abs(weighted / energy - (click + 0.015)) : 1;
            worst = std::max(worst, error);
            ++count;
        }
        printf("  %s: %d clicks, worst %.1f ms of media time\n", what, count, worst * 1000);
        CHECK(count > 2 && worst < 0.020);
    }
};

std::vector<double> ClickTimes(double to)
{
    std::vector<double> times;
    for (double t = 0.3137; t < to; t += 0.4871)
        times.push_back(t);
    return times;
}

float Burst(const std::vector<double>& times, double t)
{
    const auto next = std::upper_bound(times.begin(), times.end(), t + 1e-9);
    if (next == times.begin() || t - next[-1] >= 0.03 - 1e-9)
        return 0;
    return static_cast<float>(0.8 * std::sin(2 * kPi * 2000 * (t - next[-1])));
}

void SpeedClicks()
{
    const auto times = ClickTimes(20);
    const auto signal = [&](double t) { return Burst(times, t); };
    for (double rate : { 0.5, 1.25, 2.0 })
    {
        Speeds s;
        s.rig.clock.SetRate(rate);
        s.Write(0, 12, signal, s.rig.out.Flush(0));
        s.Run(5);
        CHECK(Near(s.rig.clock.Now(), rate * s.rig.speaker.Frames() / 48000.0, 0.001));
        s.Clicks(0.1, s.rig.clock.Now() - 0.1, times, ("at " + std::to_string(rate) + "x").c_str());
    }
    Speeds s;
    uint64_t e = s.Write(0, 14, signal, s.rig.out.Flush(0));
    // How fast the clock goes from 0.2 s after a change: the new speed is what is heard by then.
    const auto change = [&](double rate)
    {
        s.rig.clock.SetRate(rate);
        s.Run(0.2);
        const double before = s.rig.clock.Now();
        s.Run(1);
        CHECK(Near(s.rig.clock.Now() - before, rate, 0.002));
    };
    s.Run(1);
    change(2);
    change(0.5);
    change(1.25);
    s.rig.clock.Pause();
    s.Run(0.5);
    s.rig.clock.Resume();
    s.Run(1);
    change(1);
    change(1.5);
    s.Clicks(0.1, s.rig.clock.Now() - 0.1, times, "through changes and a pause");
    e = s.rig.out.Flush(9.013);
    s.log.clear();
    s.Write(9, 8, signal, e);
    s.Run(2);
    change(0.75);
    s.Clicks(9.05, s.rig.clock.Now() - 0.1, times, "after a seek at 1.5x, then 0.75x");
}

void SpeedPitch()
{
    const auto tone = [](double t) { return static_cast<float>(0.8 * std::sin(2 * kPi * 440 * t)); };
    for (double rate : { 0.5, 0.75, 1.25, 1.5, 2.0 })
    {
        Speeds s;
        const uint64_t e = s.Write(0, 10, tone, s.rig.out.Flush(0));
        s.Run(0.5);
        s.rig.clock.SetRate(rate); // from 1x, in the middle of the tone
        const double begun = Clock::Qpc();
        s.Run(2.7);
        const double cost = (Clock::Qpc() - begun) / 2.7;
        (void) e;
        const auto& h = s.rig.speaker.heard;
        int crossings = 0;
        float step = 0;
        double quietest = 1;
        for (size_t i = 48000; i < 144000; ++i)
            crossings += h[i * 2] <= 0 && h[i * 2 + 2] > 0;
        for (size_t i = 0; i + 1 < s.rig.speaker.Frames(); ++i)
            step = std::max(step, std::abs(h[i * 2 + 2] - h[i * 2]));
        for (size_t i = 4800; i + 960 < s.rig.speaker.Frames(); i += 960)
        {
            double sum = 0;
            for (size_t j = i; j < i + 960; ++j)
                sum += static_cast<double>(h[j * 2]) * h[j * 2];
            quietest = std::min(quietest, std::sqrt(sum / 960));
        }
        printf("  440 Hz at %.2fx: %.1f Hz, quietest 20 ms %.3f rms, largest step %.3f, %.1f ms of CPU a second\n", rate, crossings / 2.0,
               quietest, step, cost * 1000);
        // 0.047 is the tone's own largest step: no clicks, no holes.
        CHECK(std::abs(crossings / 2.0 - 440) < 4.4 && quietest > 0.45 && step < 0.07);
    }
}

void SpeedMute()
{
    for (double rate : { 0.25, 0.4, 2.5, 4.0 })
    {
        Speeds s;
        s.rig.clock.SetRate(rate);
        s.Write(0, 16, [](double) { return 0.5f; }, s.rig.out.Flush(0));
        s.Run(3);
        CHECK(std::all_of(s.rig.speaker.heard.begin(), s.rig.speaker.heard.end(), [](float v) { return v == 0; }));
        CHECK(Near(s.rig.clock.Now(), rate * s.rig.speaker.Frames() / 48000.0, 0.001) && s.rig.clock.Now() > rate * 2.9);
        s.rig.clock.SetRate(1);
        s.Run(0.5);
        CHECK(s.rig.speaker.heard.back() == 0.5f && s.rig.out.Underruns() == 0);
    }
    Speeds s; // no device: the clock keeps the speed, the writer is not held back
    s.rig.speaker.present = false;
    s.rig.speaker.lost = true;
    s.rig.out.Pump();
    s.rig.clock.SetRate(2);
    s.Write(0, 8, [](double) { return 0.0f; }, s.rig.out.Flush(0));
    s.Run(3);
    CHECK(Near(s.rig.clock.Now(), 6, 0.05));
}

void SpeedOne()
{
    std::vector<float> noise(48000 * 6 * 2);
    uint32_t seed = 1;
    for (float& v : noise)
        v = static_cast<float>(static_cast<int32_t>(seed = seed * 1664525 + 1013904223)) / 4294967296.0f;
    Speeds s;
    const uint64_t e = s.rig.out.Flush(0);
    s.rig.out.Write({ 0, noise.data(), 48000 * 6, s.rig.speaker.format }, e);
    s.Run(1);
    const size_t plain = s.rig.speaker.heard.size();
    CHECK(std::equal(s.rig.speaker.heard.begin(), s.rig.speaker.heard.end(), noise.begin()));
    s.rig.clock.SetRate(1.5);
    s.Run(1);
    CHECK(!std::equal(s.rig.speaker.heard.begin() + plain, s.rig.speaker.heard.end(), noise.begin() + plain));
    s.rig.clock.SetRate(1);
    s.Run(1);
    // Every sample again, from where the clock says.
    const size_t end = static_cast<size_t>(std::llround(s.rig.clock.Now() * 48000)) * 2;
    CHECK(end <= noise.size() && std::equal(s.rig.speaker.heard.end() - 48000, s.rig.speaker.heard.end(), noise.begin() + end - 48000));
}

// Ten minutes of media, fed as it goes. 8 kHz mono keeps the test short; the arithmetic is the same.
void SpeedDrift()
{
    for (double rate : { 0.8, 1.25 })
    {
        Speeds s({ 8000, 1, 0x4 }, 1);
        s.rig.speaker.buffer = 480;
        s.rig.clock.SetRate(rate);
        const uint64_t e = s.rig.out.Flush(0);
        const auto times = ClickTimes(605);
        const auto signal = [&](double t) { return Burst(times, t); };
        int blocks = 0;
        double worst = 0;
        for (int step = 0; s.rig.clock.Now() < 600; ++step)
        {
            while (blocks * 0.1 < s.rig.clock.Now() + 0.5)
                s.Write(blocks++ * 0.1, 0.1, signal, e);
            const bool late = s.rig.clock.Now() > 596;
            if (late)
                s.Run(0.01);
            else
                s.rig.Run(0.01);
            if (step > 0) // the first one is over before anything was heard
                worst = std::max(worst, std::abs(s.rig.clock.Now() - rate * s.rig.speaker.Frames() / 8000.0));
        }
        printf("  %.2fx for 600 s of media: largest drift %.4f ms\n", rate, worst * 1000);
        CHECK(worst < 0.001 && s.rig.out.Underruns() == 0);
        s.Clicks(596.5, 599.5, times, "at the end of it");
    }
}

// The writer waits while the ring is full; a flush and Close free it. Real thread, fake device.
void Waiting()
{
    Speaker speaker;
    Clock clock;
    AudioOutput out(clock, [&] { return std::make_unique<FakeDevice>(speaker); }, { 0.1, true });
    clock.Pause();
    std::vector<float> s(48000 * 2, 0.0f);
    for (int close = 0; close < 2; ++close)
    {
        const uint64_t e = out.Flush(0);
        std::atomic<int> result = -1;
        std::thread writer([&] { result = out.Write({ 0, s.data(), 48000, {} }, e); });
        Sleep(30);
        CHECK(result == -1);
        close ? out.Close() : void(out.Flush(0));
        writer.join();
        CHECK(result == 0);
    }
}

// One packet of float PCM with the given layout, through the real decoder, into the output layout.
std::vector<float> Mix(uint32_t inMask, const std::vector<float>& frame, AudioFormat output)
{
    AVCodecParameters* par = avcodec_parameters_alloc();
    par->codec_type = AVMEDIA_TYPE_AUDIO;
    par->codec_id = AV_CODEC_ID_PCM_F32LE;
    par->sample_rate = 48000;
    par->format = AV_SAMPLE_FMT_FLT;
    av_channel_layout_from_mask(&par->ch_layout, inMask);
    AudioDecoder decoder(par, { 1, 48000 }, output);
    avcodec_parameters_free(&par);

    AVPacket* packet = av_packet_alloc();
    std::vector<float> in;
    for (int i = 0; i < 480; ++i)
        in.insert(in.end(), frame.begin(), frame.end());
    av_new_packet(packet, static_cast<int>(in.size() * sizeof(float)));
    memcpy(packet->data, in.data(), in.size() * sizeof(float));
    packet->pts = 0;
    std::vector<float> got;
    const auto sink = [&](const AudioBlock& b)
    { got.insert(got.end(), b.samples, b.samples + static_cast<size_t>(b.frames) * output.channels); };
    decoder.Decode(packet, sink);
    decoder.Decode(nullptr, sink);
    av_packet_free(&packet);
    CHECK(got.size() == 480 * output.channels);
    got.resize(output.channels);
    return got;
}

void Channels()
{
    // Windows' bits: FL FR FC LFE BL BR . . . SL SR
    const AudioFormat stereo{ 48000, 2, 0x3 }, back51{ 48000, 6, 0x3F }, side51{ 48000, 6, 0x60F },
        full71{ 48000, 8, 0x63F }, mono{ 48000, 1, 0x4 };
    const AudioFormat layouts[] = { mono, stereo, back51, side51, full71 };
    for (const auto& in : layouts)
        for (const auto& out : layouts)
        {
            // All channels at full scale: no output above it.
            for (float v : Mix(in.mask, std::vector<float>(in.channels, 1.0f), out))
                CHECK(std::abs(v) <= 1.0001f);
            for (uint32_t c = 0; c < in.channels; ++c)
            {
                std::vector<float> one(in.channels, 0.0f);
                one[c] = 0.5f;
                const auto got = Mix(in.mask, one, out);
                uint32_t bit = 0, left = c + 1;
                for (; left; ++bit)
                    left -= (in.mask >> bit) & 1;
                --bit;
                const uint32_t speaker = 1u << bit;
                const bool isLeft = speaker == 0x1 || speaker == 0x10 || speaker == 0x200;
                const bool isRight = speaker == 0x2 || speaker == 0x20 || speaker == 0x400;
                float sum = 0;
                uint32_t o = 0;
                for (uint32_t b = 0; b < 32; ++b)
                {
                    if (!((out.mask >> b) & 1))
                        continue;
                    const float v = std::abs(got[o++]);
                    sum += v;
                    const uint32_t s = 1u << b;
                    // Left stays left, right stays right.
                    if (out.channels > 1 && ((isLeft && (s == 0x2 || s == 0x20 || s == 0x400)) ||
                                             (isRight && (s == 0x1 || s == 0x10 || s == 0x200))))
                        CHECK(v < 1e-4f);
                    // The same speaker on both sides gets it, and it alone.
                    if (in == out)
                        CHECK(s == speaker ? Near(v, 0.5, 1e-4) : v < 1e-4f);
                }
                CHECK(sum > 0.01f || speaker == 0x8); // only the LFE may vanish
            }
        }
    const auto fiveOne = Mix(0x3F, { 0, 0, 0.5f, 0, 0, 0 }, stereo);
    CHECK(Near(fiveOne[0], fiveOne[1]) && fiveOne[0] > 0.1f);
}

void Rates()
{
    const auto opens = [](int rate)
    {
        AVCodecParameters* p = avcodec_parameters_alloc();
        p->codec_type = AVMEDIA_TYPE_AUDIO;
        p->codec_id = AV_CODEC_ID_PCM_F32LE;
        p->sample_rate = rate;
        av_channel_layout_default(&p->ch_layout, 2);
        bool made = true;
        try
        {
            AudioDecoder decoder(p, { 1, 48000 }, AudioFormat {});
        }
        catch (const std::exception&)
        {
            made = false;
        }
        avcodec_parameters_free(&p);
        return made;
    };
    CHECK(opens(8000) && opens(48000) && opens(768000));
    CHECK(!opens(500) && !opens(1000000));
}

int File(const char* path, const char* refPath, double seek, int tolerance, const std::vector<double>& clicks)
{
    AVFormatContext* format = nullptr;
    if (avformat_open_input(&format, path, nullptr, nullptr) < 0 || avformat_find_stream_info(format, nullptr) < 0)
        return printf("cannot open %s\n", path), 1;
    const int stream = av_find_best_stream(format, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (stream < 0)
        return printf("no sound in %s\n", path), 1;
    const AVStream* st = format->streams[stream];
    const double start = format->start_time == AV_NOPTS_VALUE ? 0 : static_cast<double>(format->start_time) / AV_TIME_BASE;

    Rig rig;
    AudioDecoder decoder(st->codecpar, st->time_base, rig.out.Format());
    const uint64_t epoch = rig.out.Flush(start + seek);
    if (seek > 0 && av_seek_frame(format, -1, static_cast<int64_t>((start + seek) * AV_TIME_BASE), AVSEEK_FLAG_BACKWARD) < 0)
        return printf("cannot seek %s\n", path), 1;
    const auto sink = [&](const AudioBlock& b) { rig.out.Write(b, epoch); };
    AVPacket* packet = av_packet_alloc();
    while (av_read_frame(format, packet) >= 0)
    {
        if (packet->stream_index == stream)
            decoder.Decode(packet, sink);
        av_packet_unref(packet);
    }
    decoder.Decode(nullptr, sink);
    rig.out.Finish(epoch);
    av_packet_free(&packet);
    avformat_close_input(&format);

    std::vector<float> ref;
    FILE* f = nullptr;
    if (fopen_s(&f, refPath, "rb") != 0)
        return printf("no reference %s\n", refPath), 1;
    float chunk[4096];
    for (size_t n; (n = fread(chunk, sizeof(float), 4096, f)) > 0;)
        ref.insert(ref.end(), chunk, chunk + n);
    fclose(f);
    rig.Run(ref.size() / 2 / 48000.0 - seek + 0.2);

    // Loudest frame within 0.1 s of a click; index on the media timeline.
    const auto peak = [](const std::vector<float>& s, long long first, double click)
    {
        long long best = -1;
        float loud = 0.05f;
        for (long long i = std::llround((click - 0.1) * 48000); i < std::llround((click + 0.1) * 48000); ++i)
        {
            const long long j = (i - first) * 2;
            if (j >= 0 && j < static_cast<long long>(s.size()) && std::abs(s[j]) > loud)
                loud = std::abs(s[j]), best = i;
        }
        return best;
    };
    const long long first = std::llround(seek * 48000);
    for (double click : clicks)
    {
        if (click < seek + 0.1)
            continue;
        const long long want = peak(ref, 0, click), got = peak(rig.speaker.heard, first, click);
        printf("  click %.4f: heard %+lld samples from the reference (reference %+lld from the true time)\n", click,
               got - want, want - std::llround(click * 48000));
        CHECK(want >= 0 && got >= 0 && std::llabs(got - want) <= tolerance);
    }
    if (tolerance == 0) // lossless at the device's rate: every sample, from the first one heard
    {
        double worst = 0;
        size_t count = 0;
        for (size_t i = 0; i < rig.speaker.heard.size() && first * 2 + i < ref.size(); ++i, ++count)
            worst = std::max(worst, static_cast<double>(std::abs(rig.speaker.heard[i] - ref[first * 2 + i])));
        printf("  %zu samples compared, largest difference %.6f\n", count, worst);
        CHECK(count > 48000 && worst < 1e-3);
    }
    return Report(path);
}

int RealDevice()
{
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool present = MakeWasapiDevice() != nullptr;
    Clock clock;
    AudioOutput out(clock);
    out.SetVolume(0); // and the data is zero too: nothing can be heard
    const AudioFormat format = out.Format();
    printf("  device %d: %u Hz, %u channels, mask 0x%X\n", present, format.rate, format.channels, format.mask);
    const uint64_t epoch = out.Flush(0);
    std::atomic<bool> stop = false;
    std::thread writer(
        [&]
        {
            const std::vector<float> zero(static_cast<size_t>(format.rate / 100) * format.channels, 0.0f);
            for (int i = 0; !stop; ++i)
                if (!out.Write({ i / 100.0, zero.data(), format.rate / 100, format }, epoch))
                    return;
        });
    const double begun = Clock::Qpc();
    while (clock.Now() == 0 && Clock::Qpc() - begun < 2)
        Sleep(1);
    printf("  first sound after %.0f ms\n", (Clock::Qpc() - begun) * 1000);
    Sleep(300);
    const double qpc0 = Clock::Qpc(), media0 = clock.Now();
    double previous = media0, worst = 0;
    bool back = false;
    while (Clock::Qpc() - qpc0 < 5)
    {
        Sleep(7);
        const double media = clock.Now(), at = Clock::Qpc();
        back = back || media < previous;
        previous = media;
        worst = std::max(worst, std::abs((media - media0) - (at - qpc0)));
    }
    printf("  5 s: largest distance from the counter %.3f ms, underruns %llu\n", worst * 1000,
           static_cast<unsigned long long>(out.Underruns()));
    CHECK(present && out.HasDevice() && !back && worst < 0.005);
    clock.Pause();
    const double stood = clock.Now();
    Sleep(200);
    CHECK(clock.Now() == stood);
    clock.Resume();
    Sleep(300);
    printf("  0.3 s after a 0.2 s pause the clock moved %.1f ms\n", (clock.Now() - stood) * 1000);
    CHECK(clock.Now() > stood + 0.25 && clock.Now() < stood + 0.35);
    for (double rate : { 2.0, 0.5, 1.0 })
    {
        clock.SetRate(rate);
        Sleep(200);
        const double from = clock.Now(), at = Clock::Qpc();
        Sleep(1000);
        const double run = (clock.Now() - from) / (Clock::Qpc() - at);
        printf("  at %.1fx the clock ran %.4f, underruns %llu\n", rate, run, static_cast<unsigned long long>(out.Underruns()));
        CHECK(std::abs(run - rate) < 0.01 * rate);
    }
    stop = true;
    out.Close();
    writer.join();
    return Report("audio_test device");
}
} // namespace

int main(int argc, char** argv)
{
    if (argc > 6 && std::string(argv[1]) == "file")
    {
        std::vector<double> clicks;
        for (int i = 6; i < argc; ++i)
            clicks.push_back(atof(argv[i]));
        return File(argv[2], argv[3], atof(argv[4]), atoi(argv[5]), clicks);
    }
    if (argc > 1 && std::string(argv[1]) == "device")
        return RealDevice();
    Timelines();
    Waiting();
    Channels();
    SpeedClicks();
    SpeedPitch();
    SpeedMute();
    SpeedOne();
    SpeedDrift();
    Rates();
    return Report("audio_test");
}
