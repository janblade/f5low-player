#pragma once
// Media time. It runs on the performance counter, at Rate() media seconds a second; with sound, the audio output keeps
// re-anchoring it to the sample that is being heard. It never steps back, except by Seek.
#include <algorithm>
#include <functional>
#include <mutex>

#include <windows.h>

class Clock
{
  public:
    using TimeSource = std::function<double()>; // seconds, monotonic

    static double Qpc()
    {
        LARGE_INTEGER now, frequency;
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&frequency);
        return static_cast<double>(now.QuadPart) / static_cast<double>(frequency.QuadPart);
    }

    explicit Clock(TimeSource time = Qpc) : _time(std::move(time)), _at(_time()) {}

    double Time() const { return _time(); }

    // hold: stand at `media` until Sync or Release (sound is not there yet).
    void Seek(double media, bool hold = false)
    {
        std::lock_guard lock(_mutex);
        _media = _last = media;
        _at = _time();
        _held = hold;
        _synced = false;
        _run = _rate;
    }

    void Release()
    {
        std::lock_guard lock(_mutex);
        if (!_held && !_synced)
            return;
        if (_held)
            _at = _time(); // it stood
        else
            Anchor();
        _held = _synced = false;
        _run = _rate;
    }

    // Playback speed, 0.25 to 4. With sound it takes effect when the sound at the new speed is heard.
    void SetRate(double rate)
    {
        std::lock_guard lock(_mutex);
        _rate = std::clamp(rate, 0.25, 4.0);
        if (_synced)
            return;
        Anchor();
        _run = _rate;
    }

    double Rate() const
    {
        std::lock_guard lock(_mutex);
        return _rate;
    }

    // `media` was being heard at time `at`, in sound that moves at `rate`.
    void Sync(double media, double at, double rate = 1)
    {
        std::lock_guard lock(_mutex);
        if (_paused)
            return;
        _media = media;
        _at = at;
        _run = rate;
        _held = false;
        _synced = true;
    }

    void Pause()
    {
        std::lock_guard lock(_mutex);
        if (_paused)
            return;
        _media = Value();
        _paused = true;
    }

    void Resume()
    {
        std::lock_guard lock(_mutex);
        if (!_paused)
            return;
        _at = _time();
        _paused = false;
    }

    bool Paused() const
    {
        std::lock_guard lock(_mutex);
        return _paused;
    }

    double Now() const
    {
        std::lock_guard lock(_mutex);
        return Value();
    }

  private:
    void Anchor()
    {
        if (_paused || _held)
            return;
        _media = Value();
        _at = _time();
    }

    double Value() const
    {
        const double value = _paused || _held ? _media : _media + (_time() - _at) * _run;
        return _last = std::max(_last, value);
    }

    TimeSource _time;
    mutable std::mutex _mutex;
    double _media = 0, _at = 0;
    double _rate = 1; // asked for
    double _run = 1;  // what the counter is scaled by now
    mutable double _last = 0;
    bool _paused = false, _held = false, _synced = false;
};
