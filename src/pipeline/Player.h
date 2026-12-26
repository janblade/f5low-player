#pragma once
// Plays one file: reads, decodes, makes the pictures in between and keeps them ready with their times; sound and clock
// included. The window (src/player) shows what Pick gives it and passes the user's commands on. Nothing here waits for
// the screen, and Pick never waits for the pipeline.
#include "core/Clock.h"
#include "media/Source.h"
#include "media/Decoder.h"

#include <memory>
#include <string>
#include <vector>

// One picture to show. Its texture stays untouched as long as somebody holds the pointer.
struct ShownPicture
{
    ComPtr<ID3D12Resource> texture; // R8G8B8A8_UNORM (sRGB values) or R10G10B10A2_UNORM, COMMON state, complete on the GPU
    uint32_t width = 0, height = 0;
    uint32_t sourceWidth = 0, sourceHeight = 0; // the video's own: the texture may be smaller, or larger with AI upscale
    bool ai = false;                            // enlarged by it
    double seconds = 0, duration = 0; // media time
    uint64_t epoch = 0;               // a seek or a new file starts another one
    uint64_t number = 0;              // 1, 2, ... in the order made, which is not the order shown: skips cannot be counted
    bool isSource = true;             // false: made by the generator
    double pixelAspect = 1;
    int rotation = 0;
    ColorInfo color;
    // Before letting go of the pointer: the last GPU work that reads the texture. Not called: none is left.
    virtual void UsedUntil(ID3D12Fence* fence, uint64_t value) = 0;
    virtual ~ShownPicture() = default;
};
using ShownPicturePtr = std::shared_ptr<ShownPicture>;

struct GeneratorInfo
{
    std::string name;
    uint32_t maxCount = 6;        // highest multiplier
    bool needsForeground = false; // makes pictures only while the window is in front
    std::string unavailable;      // why it cannot run here (with this file), in plain words; empty: it can
    bool never = false;           // unavailable whatever is tried; else TryAgain may help
};

struct PlayerSettings // changed at any time with Player::Apply
{
    int generator = 0;       // index in Player::Generators
    uint32_t avoided = 0;    // bit k: generator k is not to be counted on when another one is too slow
    uint32_t multiplier = 6; // 1: off. The highest that stays at or below the screen's rate is the window's choice
    bool neural = false;
    float neuralStrength = 1;
    bool ai = false; // pictures smaller than the screen are enlarged to it by AI, at most twice
    uint32_t maxWidth = 0, maxHeight = 0; // the screen. Pictures larger than it are made smaller first; 0: no limit
    uint32_t slowAi = 0; // for the tests: AI takes this many ms longer per picture; UINT32_MAX: it cannot start
};

struct PlayerStatus // a copy, any time
{
    enum State { Closed, Opening, Playing, Paused, Buffering, Ended, Failed } state = Closed;
    std::string error;             // Failed: why, for the user
    double position = 0, duration = 0, bufferedTo = 0;
    double sourceFps = 0;
    uint32_t width = 0, height = 0;
    std::string videoCodec;
    bool videoOnGpu = false;
    std::vector<Track> tracks;
    std::vector<Chapter> chapters;
    int videoTrack = -1, audioTrack = -1; // FFmpeg's stream index
    bool generating = false;       // pictures are being made right now
    int madeBy = -1;               // index of the generator that made the last ones; -1: none with this file yet
    std::string generationProblem; // why not, when they should be; in plain words
    int stuck = -1;                // index of the generator that does not come back from a call; -1: none
    uint32_t slowedTo = 0;         // the multiplier in use because the one asked for is too much for this computer; 0: it is not
    bool neuralWorking = false;    // it is in use
    std::string neuralProblem;     // why Neural Rendering is off although asked for; in plain words
    std::string aiProblem;         // why AI upscale is off although asked for; in plain words
    bool aiIdle = false;           // asked for, but this video is as large as the screen already
    std::string detail;            // the technical reason behind the last of these, for the log
    std::string soundProblem;      // why the chosen sound track is silent
    uint64_t made = 0, cuts = 0, underruns = 0, damaged = 0, late = 0; // late: pictures ready only after their time
    bool sourceLost = false; // state Failed: a link's streams ended or were refused; resolve it again and Open at `position`
    double prepareMs = 0, generateMs = 0; // median of the last seconds, per source picture
};

// To be called from one thread (Generators updates a list inside).
class Player
{
  public:
    // gpu: the window's context; the pipeline makes its own from it. folder: where f5low\, nr\, ai\ lie (full path).
    Player(const Gpu& gpu, const std::wstring& folder);
    ~Player(); // stops everything; bounded
    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;

    const std::vector<GeneratorInfo>& Generators() const; // also with nothing open
    void TryAgain(int generator);                         // one that gave up with this file
    std::string NeuralUnavailable() const;                // empty: it can run

    // None of these wait for the pipeline (at most a few ms). Errors arrive in Status.
    void Open(const MediaSource& source, double at = 0); // starts playing
    void Open(const std::string& file, double at = 0) { Open(MediaSource { file }, at); } // UTF-8 path
    void Close();
    void Play();
    void Pause();
    void Seek(double seconds);
    void Step(int pictures); // paused: that many source pictures forward or back
    void SetSpeed(double speed);
    void SetVolume(float volume);
    void SetMuted(bool muted);
    void SelectAudio(int streamIndex);    // -1: off
    void Apply(const PlayerSettings& settings);
    void SetForeground(bool foreground);

    PlayerStatus Status() const;
    Clock& MediaClock();

    // The picture to show at media time `seconds` (Clock::Now plus the time until it is on the screen): the one whose time
    // is nearest. Older ones are let go. Null: nothing yet since the last seek or open; keep showing what you have.
    ShownPicturePtr Pick(double seconds);

  private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};
