#pragma once
// What the pipeline's threads share. One mutex and one condition variable for all of it: the rates are low, and every
// wait also has to end for a seek, a new file or the end of the player.
#include "Player.h"
#include "audio/AudioOutput.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>

extern "C"
{
#include <libavcodec/avcodec.h>
}

// Textures of one size and format. Shared with every picture taken from it, which may outlive the player.
struct Pool
{
    TexturePool textures;
    const uint32_t width, height;
    const DXGI_FORMAT format;

    Pool(const Gpu& root, uint32_t w, uint32_t h, DXGI_FORMAT f, D3D12_RESOURCE_FLAGS flags)
        : textures(root, w, h, f, flags), width(w), height(h), format(f)
    {
    }
};

struct Held final : ShownPicture
{
    std::shared_ptr<Pool> pool;
    ComPtr<ID3D12Fence> fence;
    uint64_t value = 0;

    explicit Held(std::shared_ptr<Pool> from) : pool(std::move(from))
    {
        texture = pool->textures.Take();
        width = pool->width;
        height = pool->height;
    }
    void UsedUntil(ID3D12Fence* f, uint64_t v) override
    {
        fence = f;
        value = v;
    }
    ~Held() override
    {
        if (texture)
            pool->textures.Give(std::move(texture), fence.Get(), value);
    }
};

// A source picture on its way to the generator. Its textures are the generator's own: it changes their state, which the
// window must not see happen to a picture it reads. The GPU is done with them whenever no Make is running.
struct Prepared
{
    uint64_t file = 0, epoch = 0, index = 0;
    double seconds = 0, duration = 0;
    double pixelAspect = 1;
    int rotation = 0;
    ColorInfo color;
    bool reset = false;
    uint32_t sourceWidth = 0, sourceHeight = 0;
    bool ai = false;
    std::shared_ptr<Pool> colors, motions;
    ComPtr<ID3D12Resource> picture, motion;

    Prepared() = default;
    Prepared(const Prepared&) = delete;
    ~Prepared()
    {
        if (picture)
            colors->textures.Give(std::move(picture));
        if (motion)
            motions->textures.Give(std::move(motion));
    }
};

// Median of the last few times.
struct Times
{
    std::deque<double> last;
    void Add(double ms)
    {
        last.push_back(ms);
        if (last.size() > 48)
            last.pop_front();
    }
    double Median() const
    {
        if (last.empty())
            return 0;
        std::vector<double> v(last.begin(), last.end());
        std::nth_element(v.begin(), v.begin() + static_cast<ptrdiff_t>(v.size() / 2), v.end());
        return v[v.size() / 2];
    }
};

struct AudioSetup // for the audio thread: a new track, or none
{
    std::shared_ptr<AVCodecParameters> parameters; // null: no sound
    AVRational timeBase {};
};

// Source pictures kept beyond the shown one (made ones ride along): as many as fit the budget, so that a short stall of
// the computer does not show
constexpr size_t kLeastAhead = 2, kMostAhead = 6;
constexpr uint64_t kAheadBytes = 400u << 20;
constexpr size_t kGenQueue = 1;     // prepared pictures waiting for the generator
constexpr size_t kVideoPackets = 8, kAudioPackets = 32;
constexpr size_t kPacketBytes = 96u << 20; // whatever the counts say
constexpr double kLongGap = 0.25;          // a gap in the timestamps longer than this: nothing made across it
// A link: read this far ahead of the place played (within kPacketBytes), and never fewer packets than of a file: behind a
// hole longer than that the decoders need some before anything comes out, and the clock waits for it. The clock and
// the sound hold when less than kDry of the picture or the sound is left, and go on when both have kEnough.
constexpr double kReadAhead = 5, kDry = 0.5, kEnough = 2;
constexpr size_t kMostSoundPackets = 4000; // whatever their times say: kReadAhead is some 250
constexpr int kLinkSound = 1 << 20;        // the track of a split source's sound: no stream index of the video's file
constexpr double kNever = 1e30;

// The sound track of a demuxer, for the audio thread; none selected: none
AudioSetup SoundOf(const Demuxer& demux);

// What a queued packet counts against kPacketBytes: its payload and what comes with it; null is the end mark
inline size_t PacketCost(const PacketPtr& p) { return p ? static_cast<size_t>(p->size) + 512 : 0; }

struct State
{
    // Fixed after the constructor
    std::unique_ptr<Gpu> root; // only for NewContext and the device
    std::wstring folder;
    bool nvidia = false;

    std::mutex m;
    std::condition_variable cv;
    bool stop = false;
    int running = 0; // threads not yet returned

    Clock clock;
    std::unique_ptr<AudioOutput> audio; // after the clock it drives

    // The file asked for. A new serial: everybody lets go of the old one.
    uint64_t file = 0;
    MediaSource source; // video empty: nothing open
    std::shared_ptr<std::atomic<bool>> cancel = std::make_shared<std::atomic<bool>>(false);

    // The place played from. A new epoch: everything queued is dropped.
    uint64_t epoch = 1;
    double target = 0, back = 0; // back: seek this much before the target (containers that land too late)
    std::optional<double> pending; // a seek waiting for the one before to show its picture
    double epochAt = 0, firstAt = 0;
    bool pickedLater = false; // Player::Pick: of the two pictures around the time it took the later one
    bool videoReady = false, picked = false, videoDone = false, audioDone = false, eof = false;
    double videoEnd = 0, audioEnd = 0;
    double sourceAt = 0, sourceDuration = 0; // the source picture on the screen, or the one before the made picture there
    uint64_t audioEpoch = 0;

    bool paused = false; // by the user
    bool holding = false; // a link: the clock waits for data
    bool ended = false, failed = false, stale = false; // stale: stepped, the sound is elsewhere
    std::string error;

    PlayerSettings settings;
    uint64_t settingsSerial = 1;
    int audioWanted = -2; // -2: nothing asked

    // Opening: the reader lends its demuxer to the video thread, which makes the decoder from it
    Demuxer* lend = nullptr;
    bool lent = false;                // the video thread is using it
    std::optional<AudioSetup> sound;  // for the audio thread
    bool hasVideo = false, hasSound = false, opened = false;
    bool hadPicture = false; // of this file

    std::deque<PacketPtr> videoPackets, audioPackets; // null: the end
    double videoRead = 0, audioRead = 0; // media time each has been read up to

    // A split source. Its sound has a reader and a demuxer of its own; the main reader publishes what it found.
    uint64_t soundOf = 0; // the file the next three are about
    AudioSetup linkSound;
    Track linkTrack;
    double linkDuration = 0;
    uint64_t soundSeek = 0; // another one: the sound reader goes to soundAt
    double soundAt = 0;
    bool soundEof = false;

    // A link's stream that stopped before its end: it is played up to there
    double lostAt = kNever;
    std::string lostWhy;
    size_t packetBytes = 0;
    size_t sourcesAhead = kLeastAhead;       // for the size and the multiplier of now
    std::deque<std::shared_ptr<Held>> store; // ordered by time; the front one is the shown one once picked
    std::deque<std::unique_ptr<Prepared>> gen;
    // Dropped under the lock, destroyed without it
    std::vector<std::shared_ptr<void>> trash;
    uint64_t number = 0;

    PlayerStatus status; // the fields that do not follow from the above
    uint64_t underrunBase = 0;
    Times prepare, generate;
    double makeSince = 0, lastMade = -1e9;
    int making = -1; // the generator of the call under way
    bool starting = false; // the call under way since makeSince builds a generator

    std::vector<GeneratorInfo> generators;
    std::vector<std::string> generatorFound; // why one cannot be used with this file, for Generators() to take over
    std::vector<bool> generatorSlow;         // ... because it was too slow
    std::vector<bool> generatorBlocked;      // cannot run whatever is tried
    std::string neuralBlocked, neuralUnavailable; // cannot run whatever is tried; a start with this file failed
    bool neuralSlow = false;                      // ... because it was too slow
    uint32_t workWidth = 0, workHeight = 0;       // of the pictures worked on now; what failed at another size says nothing
    uint64_t aiAsked = 1;                         // a new one: AI upscale may be tried again with this file

    // Under m. Is there a generator besides this one that has not failed with this file?
    bool AnotherGenerator(int but) const
    {
        for (size_t g = 0; g < generators.size(); ++g)
            if (static_cast<int>(g) != but && !generatorBlocked[g] && generatorFound[g].empty() && !(settings.avoided >> g & 1))
                return true;
        return false;
    }

    // Under m. What was too slow gets another chance: there is less to do now.
    void ForgiveSlow()
    {
        for (size_t g = 0; g < generators.size(); ++g)
            if (generatorSlow[g])
            {
                generatorSlow[g] = false;
                generatorFound[g].clear();
                ++settingsSerial;
            }
    }

    // Under m. The same for Neural Rendering too. smaller: the pictures are, so what failed for any reason may work now.
    void LessToDo(bool smaller)
    {
        ForgiveSlow();
        if (smaller)
            for (size_t g = 0; g < generators.size(); ++g)
                if (!generatorBlocked[g])
                    generatorFound[g].clear();
        if (neuralSlow || smaller)
        {
            neuralSlow = false;
            neuralUnavailable.clear();
        }
        ++settingsSerial;
    }

    static double Now() { return Clock::Qpc(); }

    void Wait(std::unique_lock<std::mutex>& lock, int ms) { cv.wait_for(lock, std::chrono::milliseconds(ms)); }

    // Destroys what was dropped. Call without the lock.
    void Empty()
    {
        std::vector<std::shared_ptr<void>> out;
        std::lock_guard lock(m);
        out.swap(trash);
        // `out` was declared before the guard: destroyed after it
    }

    // Under m.
    void Passed(const Held& p)
    {
        if (p.isSource)
        {
            sourceAt = p.seconds;
            sourceDuration = p.duration;
        }
    }
    void DropFront()
    {
        trash.push_back(std::move(store.front()));
        store.pop_front();
    }
    void DropPictures()
    {
        while (!store.empty())
            DropFront();
        for (auto& g : gen)
            trash.push_back(std::shared_ptr<Prepared>(std::move(g)));
        gen.clear();
    }
    void DropPackets()
    {
        videoPackets.clear();
        audioPackets.clear();
        packetBytes = 0;
    }

    void NewEpoch(double to, double before)
    {
        ++epoch;
        target = to;
        back = before;
        epochAt = Now();
        videoReady = picked = videoDone = audioDone = eof = soundEof = false;
        videoEnd = audioEnd = 0;
        videoRead = audioRead = soundAt = to;
        ++soundSeek;
        lostAt = kNever;
        lostWhy.clear();
        ended = stale = false;
        DropPictures();
        DropPackets();
        holding = source.network;
        if (holding)
            clock.Pause();
        audioEpoch = audio->Flush(to);
        cv.notify_all();
    }

    // The clock runs, unless the user or a link's missing data says otherwise.
    void Go()
    {
        if (!paused && !holding)
            clock.Resume();
    }

    // Under m. A link's stream is over before its time; `read`: how far it came.
    void Lose(double read, const std::string& why)
    {
        lostAt = std::min(lostAt, read);
        if (lostWhy.empty())
            lostWhy = why;
    }

    // Under m, for a link: the one rule for data that is not there. The clock and the sound hold when the picture or the
    // sound runs out, and both go on when both are there again.
    void Stall()
    {
        if (!source.network || failed || !opened || ended || pending)
            return;
        const double now = clock.Now();
        if (now >= lostAt - 0.05)
        {
            status.sourceLost = true;
            FailLocked("the link's stream stopped before its end (" + lostWhy + ")");
            return;
        }
        // read to their end (or to where they broke off), or not wanted: they never run out
        const double videoLeft = !hasVideo || eof ? kNever : videoRead - now;
        const double soundLeft = !hasSound || (source.sound.empty() ? eof : soundEof) ? kNever : audioRead - now;
        if (!holding)
        {
            if (std::min(videoLeft, soundLeft) >= kDry)
                return;
            holding = true;
            clock.Pause();
        }
        else
        {
            // there, and through the decoders: a clock that starts before the sound is in the ring would skip it
            const bool enough = (videoLeft >= kEnough || packetBytes >= kPacketBytes) && soundLeft >= kEnough;
            const bool decoded = (!hasVideo || videoReady || videoDone) && (!hasSound || audioDone || audioEnd > now + 0.1);
            if (!enough || !decoded)
                return;
            holding = false;
            Go();
        }
        cv.notify_all();
    }

    // A waiting seek starts once the one before has shown something, so that dragging keeps showing pictures.
    void TrySeek()
    {
        if (!pending)
            return;
        const double now = Now();
        if (hasVideo && !failed && !picked && !(videoReady && now - firstAt > 0.1) && now - epochAt < 1.0)
            return;
        const double to = *pending;
        pending.reset();
        NewEpoch(to, 0);
    }

    void Seek(double seconds)
    {
        if (source.video.empty() || source.live || failed) // a live stream only goes on
            return;
        if (ended)
        {
            paused = true;
            ended = false;
        }
        if (status.duration > 0)
            seconds = std::min(seconds, status.duration - 0.001);
        pending = std::max(seconds, 0.0);
        const uint64_t before = epoch;
        TrySeek();
        if (epoch == before)
            audio->Flush(*pending); // the old sound stops and the clock is already there
        cv.notify_all();
    }

    // serial: the file the failure is about; one that is gone does not fail its successor
    void Fail(uint64_t serial, const std::string& why, bool sourceLost = false)
    {
        std::lock_guard lock(m);
        if (serial != file)
            return;
        status.sourceLost |= sourceLost;
        FailLocked(why);
    }

    void FailLocked(const std::string& why)
    {
        const HRESULT reason = root->Device()->GetDeviceRemovedReason();
        const bool lost = FAILED(reason);
        char code[16];
        snprintf(code, sizeof(code), "0x%08lX", static_cast<unsigned long>(reason));
        if (!failed)
            error = lost ? "The graphics device was lost by the driver. Close the player and start it again. (" + why + ", " + code + ")" : why;
        failed = true;
        clock.Pause();
        audio->Flush(clock.Now());
        cv.notify_all();
    }

    // Source pictures beyond the shown one.
    size_t Ahead() const
    {
        size_t n = 0;
        for (size_t i = 1; i < store.size(); ++i)
            n += store[i]->isSource;
        return n;
    }

    // Keeps the store ordered. Under m.
    void Insert(std::shared_ptr<Held> picture)
    {
        picture->number = ++number;
        picture->epoch = epoch;
        auto at = store.end();
        while (at != store.begin() && (*(at - 1))->seconds > picture->seconds)
            --at;
        store.insert(at, std::move(picture));
        cv.notify_all();
    }

    // How many pictures to make per source picture, from the settings and the speed. Under m.
    uint32_t Wanted() const
    {
        const size_t g = static_cast<size_t>(settings.generator);
        if (settings.generator < 0 || g >= generators.size() || generatorBlocked[g])
            return 0;
        uint32_t multiplier = std::min(settings.multiplier, generators[g].maxCount);
        const double speed = clock.Rate();
        if (speed > 1) // the screen shows no more pictures a second than at 1x
            multiplier = static_cast<uint32_t>(multiplier / speed + 0.01);
        return multiplier > 1 ? multiplier - 1 : 0;
    }
};

// file: kept up to date by each thread with the serial of the file it works on, for Fail after a throw
void ReadThread(State& s, uint64_t& file);
void ReadSoundThread(State& s, uint64_t& file);
void AudioThread(State& s, uint64_t& file);
void VideoThread(State& s, uint64_t& file);
void GenerateThread(State& s, uint64_t& file);
