// A stand-in for the playback pipeline, for the window and presenter: src/pipeline/Player.h with numbered test pictures
// at exact times and no sound. The "file" says what it plays: fake:fps=24,size=1280x720,dur=600,late=0,rot=0,par=1
// (late: seconds the pictures are behind their time; a name containing "broken" fails to open; any other name plays the
// defaults). lost=N: the streams end N seconds of video after the open, as a link's do; atopen=1: a link refused
// when it is opened; leak=1: the pipeline's
// sentences then hold the address, as FFmpeg's may (the window must not repeat them). gives=N: the generator in use gives
// up N seconds after its start; dies=1: the first generator takes the whole program down 0.5 s after its start.
#include "pipeline/Player.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <deque>
#include <thread>

namespace
{
struct Config
{
    double fps = 24, duration = 600, late = 0, par = 1, lost = 0, gives = 0;
    bool dies = false;
    bool leak = false, refused = false;
    uint32_t width = 1280, height = 720;
    int rotation = 0;
};

Config Read(const std::string& file)
{
    Config c;
    const auto value = [&](const char* key, double otherwise) {
        const size_t at = file.find(key);
        return at == std::string::npos ? otherwise : atof(file.c_str() + at + strlen(key));
    };
    c.fps = std::clamp(value("fps=", c.fps), 1.0, 240.0);
    c.duration = value("dur=", c.duration);
    c.late = value("late=", c.late);
    c.par = value("par=", c.par);
    c.lost = value("lost=", 0);
    c.gives = value("gives=", 0);
    c.dies = value("dies=", 0) != 0;
    c.leak = value("leak=", 0) != 0;
    c.refused = value("atopen=", 0) != 0;
    c.rotation = static_cast<int>(value("rot=", 0));
    c.width = static_cast<uint32_t>(std::clamp(value("size=", c.width), 16.0, 8192.0));
    if (const size_t at = file.find("size="); at != std::string::npos)
        if (const size_t x = file.find('x', at); x != std::string::npos)
            c.height = static_cast<uint32_t>(std::clamp(atof(file.c_str() + x + 1), 16.0, 8192.0));
    return c;
}

struct Pool
{
    Pool(const Gpu& gpu, uint32_t width, uint32_t height)
        : textures(gpu, width, height, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET)
    {
    }
    TexturePool textures;
};

struct FakePicture : ShownPicture
{
    std::shared_ptr<Pool> pool;
    ComPtr<ID3D12Fence> fence;
    uint64_t value = 0;
    void UsedUntil(ID3D12Fence* f, uint64_t v) override { fence = f, value = v; }
    ~FakePicture() override
    {
        if (pool && texture)
            pool->textures.Give(std::move(texture), fence.Get(), value);
    }
};

// seven segments of a digit
void Digit(std::vector<D3D12_RECT>& rects, int digit, int x, int y, int s)
{
    static const uint8_t segments[10] = { 0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f };
    const D3D12_RECT all[7] = { { 0, 0, 5, 1 }, { 4, 0, 5, 5 }, { 4, 4, 5, 9 }, { 0, 8, 5, 9 }, { 0, 4, 1, 9 }, { 0, 0, 1, 5 }, { 0, 4, 5, 5 } };
    for (int k = 0; k < 7; ++k)
        if (segments[digit] & (1 << k))
            rects.push_back({ x + all[k].left * s, y + all[k].top * s, x + all[k].right * s, y + all[k].bottom * s });
}
} // namespace

struct Player::Impl
{
    std::unique_ptr<Gpu> gpu;
    ComPtr<ID3D12DescriptorHeap> rtv;
    std::vector<GeneratorInfo> generators { { "tensor", 6 }, { "fsr", 2 }, { "intel", 6, false, "Not in the test stand-in", true } };
    std::vector<GeneratorInfo> told = generators; // the caller's copy
    double since = 0; // the generator in use started

    mutable std::mutex mutex;
    Clock clock;
    Config config;
    std::shared_ptr<Pool> pool;
    std::deque<ShownPicturePtr> queue;
    ShownPicturePtr last;
    PlayerStatus::State state = PlayerStatus::Closed;
    PlayerSettings settings;
    uint64_t epoch = 0, number = 0, made = 0, late = 0;
    int64_t index = 0; // next source picture, and which of its `multiplier` pictures
    uint32_t step = 0;
    int audioTrack = 1;
    double lostAt = 0; // media time; 0: never
    bool lost = false, live = false;
    std::string address;
    std::atomic<bool> stop { false };
    std::thread thread;

    void SeekLocked(double seconds)
    {
        ++epoch;
        queue.clear();
        last.reset();
        seconds = std::clamp(seconds, 0.0, config.duration);
        index = static_cast<int64_t>(std::floor(seconds * config.fps + 1e-6));
        step = 0;
        clock.Seek(seconds);
        if (state == PlayerStatus::Ended)
            state = PlayerStatus::Paused;
    }

    bool Produce() // one picture, if one is due
    {
        ComPtr<ID3D12Resource> texture;
        std::shared_ptr<Pool> from;
        auto picture = std::make_shared<FakePicture>();
        {
            std::lock_guard lock(mutex);
            if (state != PlayerStatus::Playing && state != PlayerStatus::Paused)
                return false;
            const double now = clock.Now();
            if (state == PlayerStatus::Playing && now >= config.duration)
            {
                state = PlayerStatus::Ended;
                clock.Pause();
                return false;
            }
            if (state == PlayerStatus::Playing && lostAt > 0 && now >= lostAt)
            {
                state = PlayerStatus::Failed;
                lost = true;
                clock.Pause();
                return false;
            }
            const uint32_t m = (std::max)(settings.multiplier, 1u);
            if ((index + 1) / config.fps < now - 0.5) // far behind (a stall): jump to now
                index = static_cast<int64_t>(now * config.fps), step = 0;
            const double pts = (index + double(step % m) / m) / config.fps;
            if (queue.size() >= 16 || pts > (std::max)(now + 0.12 * clock.Rate() - config.late, now - config.late) || pts >= config.duration)
                return false;
            from = pool;
            picture->pool = pool;
            picture->seconds = pts;
            picture->duration = 1 / (config.fps * m);
            picture->epoch = epoch;
            picture->number = ++number;
            picture->isSource = step % m == 0;
            picture->width = config.width;
            picture->height = config.height;
            picture->sourceWidth = config.width;
            picture->sourceHeight = config.height;
            picture->ai = settings.ai;
            picture->pixelAspect = config.par;
            picture->rotation = config.rotation;
            if (++step >= m)
                step = 0, ++index;
        }
        picture->texture = from->textures.Take();
        Draw(*picture);
        std::lock_guard lock(mutex);
        if (picture->epoch != epoch)
            return true;
        late += state == PlayerStatus::Playing && picture->seconds < clock.Now();
        made += !picture->isSource;
        queue.push_back(picture);
        return true;
    }

    void Draw(const ShownPicture& p)
    {
        const D3D12_CPU_DESCRIPTOR_HANDLE view = rtv->GetCPUDescriptorHandleForHeapStart();
        gpu->Device()->CreateRenderTargetView(p.texture.Get(), nullptr, view);
        ID3D12GraphicsCommandList* list = gpu->Begin();
        Gpu::Barrier(list, p.texture.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);
        const float source[4] = { 0.05f, 0.10f, 0.30f, 1 }, between[4] = { 0.18f, 0.18f, 0.20f, 1 };
        list->ClearRenderTargetView(view, p.isSource ? source : between, 0, nullptr);
        const int w = static_cast<int>(p.width), h = static_cast<int>(p.height), unit = (std::max)(h / 90, 1);
        std::vector<D3D12_RECT> white { { 0, 0, w, unit }, { 0, h - unit, w, h }, { 0, 0, unit, h }, { w - unit, 0, w, h } };
        uint64_t n = p.number % 1000000;
        for (int k = 5; k >= 0; --k, n /= 10)
            Digit(white, static_cast<int>(n % 10), w / 2 - 6 * 7 * unit * 2 / 2 + k * 7 * unit * 2, h / 2 - 9 * unit, unit * 2);
        for (int x = w / 8; x < w / 4; x += 2) // one-pixel lines, for the scalers
            white.push_back({ x, h / 8, x + 1, h / 4 });
        const int bar = static_cast<int>(std::fmod(p.seconds / 2, 1.0) * (w - 4 * unit));
        const float ink[4] = { 0.95f, 0.95f, 0.95f, 1 }, orange[4] = { 1, 0.42f, 0.07f, 1 };
        for (size_t k = 0; k < white.size(); k += 16) // NVIDIA's driver overruns its stack with a long list
            list->ClearRenderTargetView(view, ink, static_cast<UINT>((std::min)(white.size() - k, size_t { 16 })), white.data() + k);
        const D3D12_RECT moving { bar, h * 3 / 4, bar + 4 * unit, h * 7 / 8 }, corner { unit * 2, unit * 2, unit * 12, unit * 8 };
        const D3D12_RECT marks[2] = { moving, corner }; // the orange corner is the picture's top left
        list->ClearRenderTargetView(view, orange, 2, marks);
        Gpu::Barrier(list, p.texture.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON);
        gpu->Run();
    }

    void Run()
    {
        while (!stop)
        {
            try
            {
                if (!Produce())
                    Sleep(1); // up to 15.6 ms: hence no sleep while pictures are due
            }
            catch (const std::exception& e)
            {
                fprintf(stderr, "fake player: %s\n", e.what());
                return;
            }
        }
    }
};

Player::Player(const Gpu& gpu, const std::wstring&) : _impl(std::make_unique<Impl>())
{
    _impl->gpu = gpu.NewContext();
    D3D12_DESCRIPTOR_HEAP_DESC heap { D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1 };
    Check(_impl->gpu->Device()->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&_impl->rtv)), "RTV heap");
    _impl->thread = std::thread([i = _impl.get()] { i->Run(); });
}

Player::~Player()
{
    _impl->stop = true;
    _impl->thread.join();
    _impl->queue.clear();
    _impl->last.reset();
}

const std::vector<GeneratorInfo>& Player::Generators() const
{
    Impl& i = *_impl;
    std::lock_guard lock(i.mutex);
    if (i.state == PlayerStatus::Playing && i.settings.multiplier > 1)
    {
        const double on = Clock::Qpc() - i.since;
        if (i.config.dies && i.settings.generator == 0 && on > 0.5)
            TerminateProcess(GetCurrentProcess(), 99);
        if (i.config.gives > 0 && on > i.config.gives && i.settings.generator < 2)
            i.generators[i.settings.generator].unavailable = "Does not work here with this video";
    }
    return i.told = i.generators;
}
void Player::TryAgain(int generator)
{
    std::lock_guard lock(_impl->mutex);
    _impl->generators[generator].unavailable.clear();
}
std::string Player::NeuralUnavailable() const { return "not in the test stand-in"; }

void Player::Open(const MediaSource& source, double at)
{
    const std::string& file = source.video;
    Close();
    std::lock_guard lock(_impl->mutex);
    _impl->config = Read(file);
    _impl->live = source.live;
    _impl->since = Clock::Qpc();
    _impl->lost = false;
    _impl->lostAt = _impl->config.lost > 0 ? at + _impl->config.lost : 0;
    _impl->address = source.network ? file : std::string();
    _impl->lost = _impl->config.refused;
    if (file.find("broken") != std::string::npos || _impl->config.refused)
    {
        _impl->state = PlayerStatus::Failed;
        return;
    }
    _impl->pool = std::make_shared<Pool>(*_impl->gpu, _impl->config.width, _impl->config.height);
    _impl->state = PlayerStatus::Playing;
    _impl->SeekLocked(at);
    _impl->clock.Resume();
}

void Player::Close()
{
    std::lock_guard lock(_impl->mutex);
    ++_impl->epoch;
    _impl->queue.clear();
    _impl->last.reset();
    _impl->pool.reset();
    _impl->state = PlayerStatus::Closed;
}

void Player::Play()
{
    std::lock_guard lock(_impl->mutex);
    if (_impl->state != PlayerStatus::Paused)
        return;
    _impl->state = PlayerStatus::Playing;
    _impl->clock.Resume();
}

void Player::Pause()
{
    std::lock_guard lock(_impl->mutex);
    if (_impl->state != PlayerStatus::Playing)
        return;
    _impl->state = PlayerStatus::Paused;
    _impl->clock.Pause();
}

void Player::Seek(double seconds)
{
    std::lock_guard lock(_impl->mutex);
    _impl->SeekLocked(seconds);
}

void Player::Step(int pictures) { Seek(_impl->clock.Now() + pictures / _impl->config.fps); }
void Player::SetSpeed(double speed) { _impl->clock.SetRate(speed); }
void Player::SetVolume(float) {}
void Player::SetMuted(bool) {}
void Player::SelectAudio(int index) { _impl->audioTrack = index; }
void Player::SetForeground(bool) {}

void Player::Apply(const PlayerSettings& settings)
{
    std::lock_guard lock(_impl->mutex);
    if (settings.generator != _impl->settings.generator || settings.multiplier != _impl->settings.multiplier)
        _impl->since = Clock::Qpc();
    if (settings.multiplier != _impl->settings.multiplier)
        _impl->step = 0;
    _impl->settings = settings;
}

PlayerStatus Player::Status() const
{
    Impl& i = *_impl;
    std::lock_guard lock(i.mutex);
    PlayerStatus s;
    s.state = i.state;
    if (s.state == PlayerStatus::Failed)
        s.error = "The file ends early or is damaged.";
    s.sourceLost = i.lost && s.state == PlayerStatus::Failed;
    if (s.sourceLost)
        s.error = "reading " + i.address + " failed";
    if (i.config.leak && !i.address.empty())
        s.soundProblem = "the sound of " + i.address + " could not be read";
    if (s.state == PlayerStatus::Closed || (s.state == PlayerStatus::Failed && !s.sourceLost))
        return s;
    s.position = (std::min)(i.clock.Now(), i.config.duration);
    s.duration = i.live ? 0 : i.config.duration;
    s.bufferedTo = (std::min)(s.position + 20, s.duration);
    s.sourceFps = i.config.fps;
    s.width = i.config.width;
    s.height = i.config.height;
    s.videoCodec = "test pictures";
    s.tracks = { { 0, Kind::Video }, { 1, Kind::Audio, "aac", "eng", "" } };
    s.videoTrack = 0;
    s.audioTrack = i.audioTrack;
    s.generating = i.settings.multiplier > 1 && s.state == PlayerStatus::Playing;
    if (s.generating && !(i.config.dies && i.settings.generator == 0))
        s.madeBy = i.settings.generator;
    s.made = i.made;
    s.late = i.late;
    return s;
}

Clock& Player::MediaClock() { return _impl->clock; }

ShownPicturePtr Player::Pick(double seconds)
{
    Impl& i = *_impl;
    std::lock_guard lock(i.mutex);
    while (!i.queue.empty() && (!i.last || std::abs(i.queue.front()->seconds - seconds) <= std::abs(i.last->seconds - seconds)))
    {
        i.last = std::move(i.queue.front());
        i.queue.pop_front();
    }
    return i.last;
}
