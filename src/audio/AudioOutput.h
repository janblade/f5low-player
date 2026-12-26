#pragma once
// Plays the decoded blocks and drives the media clock. Its own thread feeds the device; a ring holds half a second
// between the decoder and that thread. The device's frames map to media frames by straight pieces, one per speed
// (Clock::Rate). So a gap or a late block becomes silence, never a shift.
// Other speeds than 1 keep the pitch (waveform-similarity overlap-add); below 0.5 and above 2 the sound is muted:
// there it would repeat every piece several times, or skip whole parts of words.
#include "AudioDecoder.h"
#include "core/Clock.h"

#include <array>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

class AudioOutput
{
  public:
    using Factory = std::function<std::unique_ptr<IAudioDevice>()>;

    struct Options
    {
        double ringSeconds = 0.5;
        bool thread = true; // false: the owner calls Pump (tests)
    };

    // Pause and resume through the clock. Without a device the clock runs on its own and the blocks are thrown away
    // as their time passes.
    AudioOutput(Clock& clock, Factory factory, Options options);
    explicit AudioOutput(Clock& clock) : AudioOutput(clock, MakeWasapiDevice, Options()) {}
    ~AudioOutput();
    AudioOutput(const AudioOutput&) = delete;
    AudioOutput& operator=(const AudioOutput&) = delete;

    // What to decode to; changes when the device does.
    AudioFormat Format() const;

    // A start or a seek: drop everything, the next sound heard is the one at `seconds`. Returns the epoch for Write.
    uint64_t Flush(double seconds);
    // Waits for room. false: the epoch is old or the output is closing.
    bool Write(const AudioBlock& block, uint64_t epoch);
    // No more blocks in this epoch: the clock goes on through silence.
    void Finish(uint64_t epoch);
    // Frees a writer that waits, for shutdown.
    void Close();

    void SetVolume(float volume) { _volume = volume; } // 0..1
    void SetMuted(bool muted) { _muted = muted; }
    uint64_t Underruns() const { return _underruns; }
    bool HasDevice() const { return _hasDevice; }

    // One round of the device thread.
    void Pump();

  private:
    struct Piece // from device frame `frame` on: media = media + (n - frame) * rate
    {
        int64_t frame;
        double media, rate;
    };

    void Prepare();
    const float* At(int64_t frame) const;
    int64_t Search(int64_t nominal);
    bool NextHop(double rate, int64_t deviceFrame);
    void Push(int64_t deviceFrame, double media, double rate);
    int64_t Ready(double rate) const;
    void Run();
    void Open();
    void Lose();
    void Restart(int64_t frame);
    void Fill(float* out, uint32_t frames);
    int64_t Frame(double seconds) const;

    Clock& _clock;
    const Factory _factory;
    const Options _options;

    // Guarded by _mutex.
    mutable std::mutex _mutex;
    std::condition_variable _room;
    AudioFormat _format;
    std::vector<float> _ring;
    int64_t _capacity = 0;          // frames
    int64_t _head = 0, _tail = 0;   // the ring holds these media frames
    int64_t _play = 0;              // the next media frame for the device
    int64_t _next = 0;              // where the writer's last block ended
    bool _haveNext = false;
    double _start = 0; // of the last flush

    // Speed other than 1: the sound is made in hops, each fading from the continuation of the last into the piece of
    // input that fits it best near where the speed says it should be.
    bool _stretching = false, _leaving = false, _haveContinuation = false;
    double _position = 0;              // media frame the next hop stands for
    int64_t _continuation = 0;         // input that would follow the last hop seamlessly
    uint32_t _hopFrames = 0, _hopAt = 0;
    std::vector<float> _hop, _fade, _wanted, _around, _silence;
    std::array<Piece, 16> _pieces = {}; // the newest few: older ones have been heard
    uint64_t _pieceCount = 0;
    int64_t _written = 0;              // frames handed to the device since its reset
    uint64_t _epoch = 0;
    bool _finished = false, _closed = false;

    // The device thread's own.
    std::unique_ptr<IAudioDevice> _device;
    uint64_t _session = 0; // epoch the device plays
    double _flushedAt = 0, _triedAt = -1e9;
    float _gain = 0;
    bool _running = false, _primed = false, _fresh = true;

    std::atomic<float> _volume = 1;
    std::atomic<bool> _muted = false, _hasDevice = false, _stop = false;
    std::atomic<uint64_t> _underruns = 0;
    std::thread _thread;
};
