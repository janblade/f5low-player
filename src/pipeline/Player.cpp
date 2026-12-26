// The player's side of the pipeline: commands, the picture to show, the status. The threads are in Read.cpp, Video.cpp
// and Generate.cpp.
#include "State.h"
#include "TestSeam.h"
#include "media/Dll.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <thread>

namespace
{
// Its own thread: the readers of a link may be waiting for the server.
void BufferThread(State& s, uint64_t& file)
{
    std::unique_lock lock(s.m);
    while (!s.stop)
    {
        file = s.file;
        if (s.source.network)
        {
            s.TrySeek();
            s.Stall();
        }
        s.Wait(lock, s.source.network ? 10 : 200);
    }
}

bool Exists(const std::wstring& file)
{
    std::error_code ec;
    return std::filesystem::is_regular_file(file, ec);
}

// What the card says it is; vendor 0 if it does not.
DXGI_ADAPTER_DESC1 Card(ID3D12Device* device)
{
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter1> adapter;
    DXGI_ADAPTER_DESC1 desc {};
    if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))) ||
        FAILED(factory->EnumAdapterByLuid(device->GetAdapterLuid(), IID_PPV_ARGS(&adapter))) || FAILED(adapter->GetDesc1(&desc)))
        return {};
    return desc;
}

// What can be told without starting a generator. rtx: false: a card known to have no tensor cores.
void FindGenerators(State& s, bool rtx)
{
    constexpr const char* kMissing = "A part of the player is missing: unpack its zip again";
    const std::wstring f5low = s.folder + L"\\f5low\\";
    const bool have = Exists(f5low + L"f5low.dll");
    // the first that can run is the one used until the user picks. DLSS-G (SinkMaker has it) is left out for now
    s.generators = { { "tensor", 6, false, "" }, { "intel", 6, false, "" }, { "fsr", 2, false, "" } };
    auto& tensor = s.generators[0];
    if (!have)
        tensor.unavailable = kMissing;
    else if (!Exists(f5low + L"libxess_fg.dll"))
        tensor.unavailable = kMissing;
    else if (!rtx)
        tensor.unavailable = "Needs an NVIDIA RTX card";
    if (!Exists(s.folder + L"\\amd_fidelityfx_loader_dx12.dll") || !Exists(s.folder + L"\\amd_fidelityfx_framegeneration_dx12.dll"))
        s.generators[2].unavailable = "Run get-fsr.cmd in the player's folder to add it";
    auto& intel = s.generators[1];
    if (!have)
        intel.unavailable = kMissing;
    else if (!Exists(f5low + L"libxess_fg.dll") || !Exists(f5low + L"libxell.dll"))
        intel.unavailable = kMissing;
    else
    {
        // stays loaded, as with every use of it
        const HMODULE dll = LoadLibraryExW((f5low + L"f5low.dll").c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (dll == nullptr)
            intel.unavailable = kMissing;
        else if (GetProcAddress(dll, "f5lowCaptureSet") == nullptr)
            intel.unavailable = "The player's f5low.dll is too old for it";
    }
    if (HasTestMaker()) // a stand-in needs no files
        for (GeneratorInfo& g : s.generators)
            g.unavailable.clear();
    s.generatorBlocked.clear();
    for (const GeneratorInfo& g : s.generators)
        s.generatorBlocked.push_back(!g.unavailable.empty());
    s.generatorFound.resize(s.generators.size());
    s.generatorSlow.resize(s.generators.size());

    std::string& nr = s.neuralBlocked;
    if (!Exists(s.folder + L"\\nr\\model\\nvngx_dlssnr.dll"))
        nr = "Not included in this copy of the player";
    else if (!(s.nvidia && Exists(s.folder + L"\\nr\\forwarder\\nvngx.dll_dlssnr.dll")) && !Exists(s.folder + L"\\nr\\port\\nvngx.dll_dlssnr.dll"))
        nr = s.nvidia ? "Not included in this copy of the player" : "Needs an NVIDIA RTX card";
}
} // namespace

struct Player::Impl
{
    std::shared_ptr<State> s = std::make_shared<State>();
    std::vector<std::thread> threads;
    std::vector<std::shared_ptr<std::atomic<bool>>> done;
    mutable std::vector<GeneratorInfo> generators; // the caller's copy

    void Start(void (*body)(State&, uint64_t&), const char* name)
    {
        auto finished = std::make_shared<std::atomic<bool>>(false);
        done.push_back(finished);
        ++s->running;
        threads.emplace_back(
            [state = s, body, name, finished]
            {
                const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
                // After an error the thread starts over: idle until the next file, not gone
                for (bool again = true; again;)
                {
                    uint64_t file = 0;
                    try
                    {
                        body(*state, file);
                        again = false;
                    }
                    catch (const std::exception& e)
                    {
                        state->Fail(file, std::string(name) + ": " + e.what());
                    }
                    catch (...)
                    {
                        state->Fail(file, std::string(name) + " stopped unexpectedly");
                    }
                    std::lock_guard lock(state->m);
                    again = again && !state->stop;
                }
                state->Empty();
                if (com)
                    CoUninitialize();
                std::lock_guard lock(state->m);
                *finished = true;
                --state->running;
                state->cv.notify_all();
            });
    }

    // Under s->m. A new serial for every thread to see; the pictures and packets go at once.
    void NewFile(const MediaSource& source, double at)
    {
        State& st = *s;
        *st.cancel = true;
        st.cancel = std::make_shared<std::atomic<bool>>(false);
        ++st.file;
        st.source = source;
        st.failed = false;
        st.error.clear();
        st.paused = false;
        st.pending.reset();
        st.opened = st.hasVideo = st.hasSound = st.hadPicture = false;
        st.lend = nullptr;
        st.sound.reset();
        st.soundOf = 0;
        st.linkSound = {};
        st.linkTrack = {};
        st.audioWanted = -2;
        st.status = {};
        // what one file could not have does not count for the next
        for (std::string& why : st.generatorFound)
            why.clear();
        st.generatorSlow.assign(st.generatorSlow.size(), false);
        st.neuralUnavailable.clear();
        st.neuralSlow = false;
        st.prepare = {};
        st.generate = {};
        st.underrunBase = st.audio->Underruns();
        st.NewEpoch(std::max(at, 0.0), 0);
        if (source.video.empty())
            st.clock.Pause();
        else
            st.Go();
    }
};

Player::Player(const Gpu& gpu, const std::wstring& folder) : _impl(std::make_unique<Impl>())
{
    State& s = *_impl->s;
    // the player takes its DLLs from its own folder only
    SetEnvironmentVariableW(L"XEFG_CUDA_INTEL_LIBRARY", nullptr);
    s.root = gpu.NewContext();
    s.folder = std::filesystem::absolute(folder).wstring();
    const DXGI_ADAPTER_DESC1 card = Card(s.root->Device());
    s.nvidia = card.VendorId == 0x10DE;
    const std::wstring name = card.Description;
    const auto called = [&](const wchar_t* part) { return name.find(part) != std::wstring::npos; };
    // the others are tried: a start that fails is noticed
    FindGenerators(s, s.nvidia && !called(L" GTX ") && !called(L" GT ") && !called(L" MX"));
    _impl->generators = s.generators;
    s.clock.Pause();
    s.audio = std::make_unique<AudioOutput>(s.clock);
    _impl->Start(ReadThread, "reading");
    _impl->Start(ReadSoundThread, "reading the sound");
    _impl->Start(BufferThread, "buffering");
    _impl->Start(AudioThread, "sound");
    _impl->Start(VideoThread, "video");
    _impl->Start(GenerateThread, "frame generation");
}

Player::~Player()
{
    State& s = *_impl->s;
    {
        std::unique_lock lock(s.m);
        _impl->NewFile({}, 0);
        s.stop = true;
        s.cv.notify_all();
        s.audio->Close();
        s.cv.wait_for(lock, std::chrono::milliseconds(2000), [&] { return s.running == 0; });
    }
    // the order they were started in
    const char* const names[] = { "reading", "reading the sound", "buffering", "sound", "video", "frame generation" };
    for (size_t i = 0; i < _impl->threads.size(); ++i)
    {
        if (*_impl->done[i])
            _impl->threads[i].join();
        else
        {
            // The thread keeps the shared state alive: nothing it may still use is freed
            fprintf(stderr, "player: the %s thread did not stop within 2 s; it is left running with what it holds\n", names[i]);
            _impl->threads[i].detach();
        }
    }
    s.Empty();
}

const std::vector<GeneratorInfo>& Player::Generators() const
{
    State& s = *_impl->s;
    std::lock_guard lock(s.m);
    for (size_t i = 0; i < s.generators.size(); ++i)
    {
        _impl->generators[i].maxCount = s.generators[i].maxCount; // a start can find it lower
        if (!s.generatorBlocked[i])
            _impl->generators[i].unavailable = s.generatorFound[i];
        _impl->generators[i].never = s.generatorBlocked[i];
    }
    return _impl->generators;
}

void Player::TryAgain(int generator)
{
    State& s = *_impl->s;
    std::lock_guard lock(s.m);
    if (generator < 0 || generator >= static_cast<int>(s.generators.size()))
        return;
    s.generatorFound[static_cast<size_t>(generator)].clear();
    s.generatorSlow[static_cast<size_t>(generator)] = false;
    ++s.settingsSerial;
}

std::string Player::NeuralUnavailable() const
{
    std::lock_guard lock(_impl->s->m);
    return _impl->s->neuralBlocked.empty() ? _impl->s->neuralUnavailable : _impl->s->neuralBlocked;
}

void Player::Open(const MediaSource& source, double at)
{
    {
        std::lock_guard lock(_impl->s->m);
        _impl->NewFile(source, at);
    }
    _impl->s->cv.notify_all();
}

void Player::Close() { Open("", 0); }

void Player::Play()
{
    State& s = *_impl->s;
    std::lock_guard lock(s.m);
    if (s.source.video.empty() || s.failed)
        return;
    const bool again = s.ended;
    s.paused = false;
    s.ended = false;
    if (again)
        s.Seek(0);
    else if (s.stale)
        s.Seek(s.clock.Now());
    s.Go();
    s.cv.notify_all();
}

void Player::Pause()
{
    State& s = *_impl->s;
    std::lock_guard lock(s.m);
    if (s.source.video.empty())
        return;
    s.paused = true;
    s.clock.Pause();
    s.cv.notify_all();
}

void Player::Seek(double seconds)
{
    State& s = *_impl->s;
    std::lock_guard lock(s.m);
    if (!std::isfinite(seconds))
        return;
    const bool ended = s.ended;
    s.Seek(seconds);
    if (ended)
        s.clock.Pause();
}

void Player::Step(int pictures)
{
    State& s = *_impl->s;
    std::lock_guard lock(s.m);
    if (s.source.video.empty() || s.source.live || s.failed || !s.hasVideo || pictures == 0 || s.store.empty())
        return;
    s.paused = true;
    s.ended = false;
    s.clock.Pause();
    const double now = s.sourceAt;
    const double duration = s.sourceDuration > 0 ? s.sourceDuration : 1.0 / 25;
    if (pictures > 0)
    {
        int left = pictures;
        for (size_t i = 0; i < s.store.size(); ++i)
            if (s.store[i]->isSource && s.store[i]->seconds > now && --left == 0)
            {
                // It is here already: no decoding again. The sound follows at the next Play.
                const double to = s.store[i]->seconds;
                for (size_t k = 0; k < i; ++k)
                    s.DropFront();
                s.Passed(*s.store.front());
                s.clock.Seek(to, true);
                s.stale = true;
                s.cv.notify_all();
                return;
            }
        s.Seek(now + duration * pictures);
    }
    else // a seek shows the first picture that ends more than half a picture after the time asked for
        s.Seek(now - duration * (-pictures - 1) - duration * 0.6);
}

void Player::SetSpeed(double speed)
{
    if (std::isfinite(speed))
    {
        std::lock_guard lock(_impl->s->m);
        if (_impl->s->source.live)
            speed = 1;
        if (speed < _impl->s->clock.Rate())
            _impl->s->LessToDo(false), ++_impl->s->aiAsked;
        _impl->s->clock.SetRate(speed);
    }
    _impl->s->cv.notify_all();
}

void Player::SetVolume(float volume) { _impl->s->audio->SetVolume(std::clamp(volume, 0.0f, 1.0f)); }
void Player::SetMuted(bool muted) { _impl->s->audio->SetMuted(muted); }
void Player::SetForeground(bool) {} // only DLSS-G needs it, which is not here yet

void Player::SelectAudio(int streamIndex)
{
    std::lock_guard lock(_impl->s->m);
    _impl->s->audioWanted = streamIndex;
    _impl->s->cv.notify_all();
}

void Player::Apply(const PlayerSettings& settings)
{
    State& s = *_impl->s;
    std::lock_guard lock(s.m);
    const PlayerSettings old = s.settings;
    s.settings = settings;
    s.settings.neuralStrength = std::clamp(settings.neuralStrength, 0.0f, 1.0f);
    const bool look = old.ai != settings.ai || old.neural != settings.neural || (settings.neural && old.neuralStrength != s.settings.neuralStrength);
    if (look || old.generator != settings.generator || old.multiplier != settings.multiplier)
        ++s.settingsSerial; // what failed is tried again
    if (old.generator != settings.generator || old.multiplier != settings.multiplier)
        s.status.slowedTo = 0;
    if (old.neural && !settings.neural) // also when it is off because it gave up: it is not forgiven itself
        s.ForgiveSlow();
    if (old.ai && !settings.ai)
        s.LessToDo(true);
    if (old.ai != settings.ai)
        ++s.aiAsked;
    // paused, nothing new would be made: show the picture again with the new look
    if (look && s.paused && !s.ended && s.hasVideo)
        s.Seek(s.clock.Now());
    s.cv.notify_all();
}

PlayerStatus Player::Status() const
{
    State& s = *_impl->s;
    std::lock_guard lock(s.m);
    PlayerStatus out = s.status;
    out.error = s.error;
    if (s.source.video.empty())
        return out;
    const double now = State::Now();
    out.position = std::max(0.0, s.clock.Now());
    if (s.pending)
        out.position = *s.pending;
    if (out.duration > 0)
        out.position = std::min(out.position, out.duration);
    out.underruns = s.audio->Underruns() - s.underrunBase;
    out.prepareMs = s.prepare.Median();
    out.generateMs = s.generate.Median();
    out.generating = !s.paused && !s.ended && now - s.lastMade < 1.0;
    // building one takes seconds as it is
    if (s.makeSince > 0 && now - s.makeSince > (s.starting ? 10.0 : 2.0) && s.Wanted() > 0)
        out.stuck = s.making, out.generationProblem = "it stopped answering. Close the player and open it again";
    if (s.failed)
        out.state = PlayerStatus::Failed;
    else if (!s.opened || (s.hasVideo && !s.hadPicture))
        out.state = PlayerStatus::Opening;
    else if (s.ended)
        out.state = PlayerStatus::Ended;
    else if (s.paused)
        out.state = PlayerStatus::Paused;
    else if (s.holding || (s.hasVideo && !s.videoDone && (s.videoReady ? s.clock.Now() > s.videoEnd + 0.25 : now - s.epochAt > 0.3)))
        out.state = PlayerStatus::Buffering;
    else
        out.state = PlayerStatus::Playing;
    return out;
}

Clock& Player::MediaClock() { return _impl->s->clock; }

ShownPicturePtr Player::Pick(double seconds)
{
    State& s = *_impl->s;
    std::lock_guard lock(s.m);
    if (s.store.empty())
        return nullptr;
    size_t best = 0;
    while (best + 1 < s.store.size() && s.store[best + 1]->seconds <= seconds)
        ++best;
    // The nearer of the two around it. With a picture for every refresh the refreshes can sit half way between them for
    // minutes (the clocks drift apart by a few millionths): there the last choice stays, or every tremor repeats one and
    // skips the next.
    if (best + 1 < s.store.size() && seconds > s.store[best]->seconds)
    {
        const double step = s.store[best + 1]->seconds - s.store[best]->seconds;
        const double keep = (std::min)(step * 0.2, 0.0015);
        s.pickedLater = seconds - s.store[best]->seconds > step / 2 + (s.pickedLater ? -keep : keep);
        best += s.pickedLater;
    }
    for (size_t i = 0; i < best; ++i)
    {
        s.Passed(*s.store.front());
        s.DropFront();
    }
    const std::shared_ptr<Held>& shown = s.store.front();
    s.Passed(*shown);
    if (best > 0 || !s.picked)
    {
        s.picked = true;
        s.cv.notify_all();
    }
    return shown;
}
