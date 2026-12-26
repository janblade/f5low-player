#include "AudioOutput.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <future>

#include <windows.h>
#include <objbase.h>
#include <avrt.h>

namespace
{
constexpr double kJitter = 0.005;  // see AudioDecoder
constexpr double kPrimeWait = 1.0; // start without sound after this: the video must not wait for a late track for ever
constexpr double kRetry = 0.5;     // between tries to open a device
constexpr double kFade = 0.01;     // a volume change takes this long
constexpr uint32_t kLowWater = 50; // 1/50 s: below this much in the device, silence is better than a glitch
constexpr uint32_t kHop = 15;      // ms; a piece of sound is two of these, searched half a hop to either side
constexpr double kSlowest = 0.5, kFastest = 2.0; // speeds with sound
} // namespace

AudioOutput::AudioOutput(Clock& clock, Factory factory, Options options)
    : _clock(clock), _factory(std::move(factory)), _options(options)
{
    _capacity = Frame(_options.ringSeconds);
    Prepare();
    _clock.Seek(0, true);
    _flushedAt = _clock.Time();
    if (!_options.thread)
    {
        Open();
        return;
    }
    std::promise<void> opened;
    auto ready = opened.get_future();
    _thread = std::thread(
        [this, &opened]
        {
            const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
            DWORD task = 0;
            const HANDLE boost = AvSetMmThreadCharacteristicsW(L"Audio", &task);
            Open();
            opened.set_value(); // Format() is right once the constructor returns
            Run();
            _device.reset();
            if (boost)
                AvRevertMmThreadCharacteristics(boost);
            if (com)
                CoUninitialize();
        });
    ready.wait();
}

AudioOutput::~AudioOutput()
{
    Close();
    _stop = true;
    if (_thread.joinable())
        _thread.join();
}

void AudioOutput::Close()
{
    {
        std::lock_guard lock(_mutex);
        _closed = true;
    }
    _room.notify_all();
}

void AudioOutput::Run()
{
    while (!_stop)
    {
        if (_device && _running)
            _device->Wait();
        else
            Sleep(5);
        Pump();
    }
}

int64_t AudioOutput::Frame(double seconds) const { return std::llround(seconds * _format.rate); }

AudioFormat AudioOutput::Format() const
{
    std::lock_guard lock(_mutex);
    return _format;
}

uint64_t AudioOutput::Flush(double seconds)
{
    uint64_t epoch;
    {
        std::lock_guard lock(_mutex);
        epoch = ++_epoch;
        _start = seconds;
        _head = _tail = _play = Frame(seconds);
        _haveNext = false;
        _finished = false;
        _clock.Seek(seconds, true);
    }
    _room.notify_all();
    return epoch;
}

void AudioOutput::Finish(uint64_t epoch)
{
    std::lock_guard lock(_mutex);
    if (epoch == _epoch)
        _finished = true;
}

bool AudioOutput::Write(const AudioBlock& block, uint64_t epoch)
{
    std::unique_lock lock(_mutex);
    if (_closed || epoch != _epoch)
        return false;
    if (!(block.format == _format))
        return true; // decoded for the device before this one
    int64_t first = Frame(block.seconds);
    if (_haveNext && std::llabs(first - _next) <= Frame(kJitter))
        first = _next;
    const int64_t end = first + block.frames;
    _next = end;
    _haveNext = true;

    const AudioFormat format = block.format;
    const int64_t channels = format.channels;
    while (true)
    {
        if (_tail < _play)
            _head = _tail = _play;
        if (_tail >= end) // all of it is in, or too late
            return true;
        const int64_t room = _capacity - (_tail - _head);
        if (room == 0)
        {
            _room.wait(lock);
            if (_closed || epoch != _epoch)
                return false;
            if (!(format == _format))
                return true;
            continue;
        }
        // Up to the block: silence (a gap in the timestamps). From there: its samples.
        const bool gap = _tail < first;
        const int64_t slot = ((_tail % _capacity) + _capacity) % _capacity;
        const int64_t count = std::min({ room, _capacity - slot, (gap ? first : end) - _tail });
        float* to = _ring.data() + slot * channels;
        const size_t bytes = static_cast<size_t>(count * channels) * sizeof(float);
        if (gap)
            memset(to, 0, bytes);
        else
            memcpy(to, block.samples + (_tail - first) * channels, bytes);
        _tail += count;
    }
}

// Everything whose size follows the format; the device thread does not allocate while it plays.
void AudioOutput::Prepare()
{
    _ring.assign(static_cast<size_t>(_capacity) * _format.channels, 0.0f);
    _hopFrames = _format.rate * kHop / 1000;
    _hop.resize(static_cast<size_t>(_hopFrames) * _format.channels);
    _wanted.resize(_hopFrames);
    _around.resize(2 * static_cast<size_t>(_hopFrames));
    _silence.assign(_format.channels, 0.0f);
    _fade.resize(_hopFrames);
    for (uint32_t i = 0; i < _hopFrames; ++i)
        _fade[i] = static_cast<float>(0.5 - 0.5 * std::cos(3.14159265358979 * (i + 0.5) / _hopFrames));
}

// The input frame, silence where the ring has none.
const float* AudioOutput::At(int64_t frame) const
{
    if (frame < _head || frame >= _tail)
        return _silence.data();
    return _ring.data() + (((frame % _capacity) + _capacity) % _capacity) * _format.channels;
}

// The start near `nominal` whose first hop looks most like the continuation (all channels summed).
int64_t AudioOutput::Search(int64_t nominal)
{
    const int64_t hop = _hopFrames, reach = hop / 2;
    const auto sum = [&](int64_t frame)
    {
        const float* from = At(frame);
        float total = 0;
        for (uint32_t c = 0; c < _format.channels; ++c)
            total += from[c];
        return total;
    };
    for (int64_t i = 0; i < hop; ++i)
        _wanted[i] = sum(_continuation + i);
    for (int64_t i = 0; i < hop + 2 * reach; ++i)
        _around[i] = sum(nominal - reach + i);
    double energy = 0;
    for (int64_t i = 0; i < hop; ++i)
        energy += static_cast<double>(_around[i]) * _around[i];
    double best = -1e30, atNominal = 0;
    int64_t found = reach;
    for (int64_t k = 0; k <= 2 * reach; ++k)
    {
        float dot = 0;
        for (int64_t i = 0; i < hop; ++i)
            dot += _wanted[i] * _around[k + i];
        const double score = dot / std::sqrt(std::max(energy, 0.0) + 1e-9);
        if (k == reach)
            atNominal = score;
        if (score > best)
            best = score, found = k;
        if (k < 2 * reach)
            energy += static_cast<double>(_around[k + hop]) * _around[k + hop] - static_cast<double>(_around[k]) * _around[k];
    }
    return nominal - reach + (best > atNominal ? found : reach); // nothing to choose from: stay
}

void AudioOutput::Push(int64_t deviceFrame, double media, double rate)
{
    _pieces[_pieceCount++ % _pieces.size()] = { deviceFrame, media, rate };
}

// Under _mutex. Makes the next hop at `rate`; rate 1 is the last one, which leads back into the plain copy.
// true: the input had run out.
bool AudioOutput::NextHop(double rate, int64_t deviceFrame)
{
    const int64_t hop = _hopFrames;
    const bool sound = rate >= kSlowest && rate <= kFastest;
    _leaving = rate == 1;
    if (_leaving)
        _position = std::round(_position);
    if (rate != _pieces[(_pieceCount - 1) % _pieces.size()].rate)
        Push(deviceFrame, _position, rate);
    // The middle of the two-hop piece is what should be heard one hop from now.
    int64_t start = std::llround(_position + (rate - 1) * hop);
    if (sound && !_leaving && _haveContinuation)
        start = Search(start);
    const bool dry = std::max(sound ? start + hop : 0, _haveContinuation ? _continuation + hop : 0) > _tail;
    float* out = _hop.data();
    for (int64_t i = 0; i < hop; ++i)
    {
        const float* old = _haveContinuation ? At(_continuation + i) : _silence.data();
        const float* fresh = sound ? At(start + i) : _silence.data();
        for (uint32_t c = 0; c < _format.channels; ++c)
            *out++ = old[c] + (fresh[c] - old[c]) * _fade[i];
    }
    _hopAt = 0;
    _haveContinuation = sound;
    _continuation = start + hop;
    _position += rate * hop;
    _play = std::max(_play, _leaving ? start + hop : static_cast<int64_t>(_position));
    return dry;
}

// Under _mutex. Device frames that can be made from what the ring holds.
int64_t AudioOutput::Ready(double rate) const
{
    if (!_stretching && rate == 1)
        return std::max<int64_t>(_tail - _play, 0);
    const double step = rate * _hopFrames;
    const double ahead = static_cast<double>(_tail) - (_stretching ? _position : static_cast<double>(_play));
    const double hops = _finished ? std::ceil(ahead / step) : std::floor((ahead - 1.5 * _hopFrames) / step);
    return (_stretching ? _hopFrames - _hopAt : 0) + static_cast<int64_t>(std::max(hops, 0.0)) * _hopFrames;
}

// Under _mutex. The device's frame 0 becomes media frame `frame`.
void AudioOutput::Restart(int64_t frame)
{
    _play = frame;
    _written = 0;
    _pieceCount = 0;
    Push(0, static_cast<double>(frame), 1);
    _stretching = _leaving = false;
    _head = std::max(_head, _play);
    _tail = std::max(_tail, _head);
    _fresh = true;
    _running = _primed = false;
}

void AudioOutput::Open()
{
    _triedAt = _clock.Time();
    _device = _factory();
    _hasDevice = _device != nullptr;
    if (!_device)
        return;
    const AudioFormat format = _device->Format();
    std::lock_guard lock(_mutex);
    const double now = _clock.Now();
    if (!(format == _format))
    {
        _format = format;
        _capacity = Frame(_options.ringSeconds);
        Prepare();
        _head = _tail = _play = Frame(now);
        _haveNext = false;
        _room.notify_all();
    }
    // A seek that is still waiting keeps its own start.
    if (_session != _epoch)
        _flushedAt = _clock.Time();
    Restart(Frame(_session == _epoch ? now : _start));
    _session = _epoch;
}

void AudioOutput::Lose()
{
    _device.reset();
    _hasDevice = false;
    _running = false;
    _triedAt = -1e9; // another default device may be there at once
}

void AudioOutput::Pump()
{
    const double now = _clock.Time();
    if (!_device && now - _triedAt >= kRetry)
        Open();

    uint64_t epoch;
    {
        std::unique_lock lock(_mutex);
        epoch = _epoch;
        if (_session != epoch)
        {
            _session = epoch;
            _flushedAt = now;
            if (_device)
            {
                _device->Stop();
                _device->Reset();
            }
            Restart(Frame(_start));
        }
        if (!_primed)
        {
            const double rate = _clock.Rate();
            const double need = rate == 1 ? 1 : (rate + 1.5) * _hopFrames;
            _primed = static_cast<double>(_tail - _play) >= need || _finished || now - _flushedAt > kPrimeWait;
        }
        if (!_device)
        {
            // No sound: the clock runs on the counter, and the ring is emptied as time passes.
            if (!_primed)
                return;
            _clock.Release();
            _play = std::max(_play, Frame(_clock.Now()));
            _head = std::clamp(_play, _head, _tail);
            lock.unlock();
            _room.notify_all();
            return;
        }
    }

    if (_clock.Paused())
    {
        if (_running)
            _device->Stop();
        _running = false;
        return;
    }
    if (!_primed)
        return;

    uint32_t free = 0;
    if (!_device->FreeFrames(free))
        return Lose();
    const uint32_t queued = _device->BufferFrames() - free;
    const uint32_t low = _device->Format().rate / kLowWater;
    int64_t have;
    {
        std::lock_guard lock(_mutex);
        have = Ready(_clock.Rate());
    }
    // All we have, and silence only as far as the device would otherwise run dry.
    const uint32_t frames = static_cast<uint32_t>(std::min<int64_t>(free, std::max<int64_t>(have, low > queued ? low - queued : 0)));
    if (frames > 0)
    {
        float* out = _device->Lock(frames);
        if (out == nullptr)
            return Lose();
        Fill(out, frames);
        _room.notify_all();
        if (!_device->Unlock(frames))
            return Lose();
    }
    if (!_running)
    {
        if (!_device->Start())
            return Lose();
        _running = true;
    }

    uint64_t heard = 0;
    double at = 0;
    if (!_device->Position(heard, at))
        return Lose();
    std::lock_guard lock(_mutex);
    if (heard == 0 || epoch != _epoch) // nothing heard yet: the clock still waits
        return;
    uint64_t i = _pieceCount - 1;
    const uint64_t oldest = _pieceCount > _pieces.size() ? _pieceCount - _pieces.size() : 0;
    while (i > oldest && _pieces[i % _pieces.size()].frame > static_cast<int64_t>(heard))
        --i;
    const Piece& piece = _pieces[i % _pieces.size()];
    const double media = piece.media + static_cast<double>(static_cast<int64_t>(heard) - piece.frame) * piece.rate;
    _clock.Sync(media / _format.rate, at, piece.rate);
}

void AudioOutput::Fill(float* out, uint32_t frames)
{
    const float target = _muted ? 0.0f : _volume.load();
    std::lock_guard lock(_mutex);
    if (_epoch != _session) // a seek came in: leave the new sound alone, the next round resets the device
    {
        std::fill_n(out, static_cast<size_t>(frames) * _format.channels, 0.0f);
        return;
    }
    if (_fresh)
        _gain = target;
    _fresh = false;
    const float step = static_cast<float>(1.0 / (kFade * _format.rate));
    const uint32_t channels = _format.channels;
    const double rate = _clock.Rate();
    bool dry = false;
    for (uint32_t i = 0; i < frames; ++i)
    {
        _gain += std::clamp(target - _gain, -step, step);
        if (_stretching && _hopAt == _hopFrames)
        {
            if (_leaving)
                _stretching = false;
            else
                dry = NextHop(rate, _written + i) || dry;
        }
        if (!_stretching && rate != 1)
        {
            _stretching = true;
            _haveContinuation = _written + i > 0; // at a session's start there is nothing to fade from
            _position = static_cast<double>(_play);
            _continuation = _play;
            dry = NextHop(rate, _written + i) || dry;
        }
        const float* from;
        if (_stretching)
            from = _hop.data() + static_cast<size_t>(_hopAt++) * channels;
        else
        {
            dry = dry || _play >= _tail;
            from = At(_play++);
        }
        for (uint32_t c = 0; c < channels; ++c)
            *out++ = from[c] * _gain;
    }
    _written += frames;
    // Two hops of what was played stay: a slower speed reaches back.
    _head = std::clamp(_play - 2 * static_cast<int64_t>(_hopFrames), _head, _tail);
    if (dry && !_finished)
        ++_underruns;
}
