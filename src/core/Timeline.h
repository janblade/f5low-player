#pragma once
// One timeline for a file whose timestamps jump: all its streams get the same offset, worked out from their decode times.
#include <algorithm>
#include <cmath>
#include <utility>

class Timeline
{
  public:
    static constexpr double kJump = 10; // further than this from every stream: a discontinuity
    // Also one: a stream's own decode times do not go back. Joined or restarted files often step back only seconds.
    static constexpr double kBack = 1;

    // After a seek: the file's own times again.
    // jump: a live stream closes shorter gaps (pieces it lost) than a file, which may hold a picture for seconds.
    // length: the container's word for the file's length; a file with one stream has nothing else to tell a long still
    // picture from a damaged timestamp.
    void Reset(double length = 0, double jump = kJump)
    {
        *this = {};
        _length = length;
        _jump = jump;
    }
    // The same place read once more (another sound track): the offset stays.
    void Forget() { _seen[0] = _seen[1] = false; }

    // What to add to the times of a packet of stream 0 or 1 with this decode time and length (seconds).
    double Place(int stream, double time, double duration)
    {
        // The offset before this one goes on better: the last jump was one damaged timestamp, or two streams cross it at
        // different places
        if (!Close(time + _offset) && Close(time + _before))
            std::swap(_offset, _before);
        else if (!Fits(stream, time + _offset))
        {
            if (Fits(stream, time + _before))
                std::swap(_offset, _before);
            else
                _before = std::exchange(_offset, Fits(stream, time) ? 0 : End(stream) - time); // go on where it was
        }
        _seen[stream] = true;
        _next[stream] = time + _offset + std::clamp(duration, 0.0, 1.0);
        return _offset;
    }

  private:
    bool Fits(int stream, double time) const
    {
        const double back = _seen[stream] ? kBack : kJump;
        for (int other = 0; other < 2; ++other)
            if (_seen[other] && time - _next[other] >= -back && time - _next[other] <= _jump)
                return true;
        if (_seen[stream] && !_seen[1 - stream] && time > _next[stream] && time <= _length)
            return true;
        return !_seen[0] && !_seen[1];
    }
    bool Close(double time) const // right where a stream is expected
    {
        for (int other = 0; other < 2; ++other)
            if (_seen[other] && std::abs(time - _next[other]) <= kBack)
                return true;
        return false;
    }
    double End(int stream) const { return _seen[stream] ? _next[stream] : _next[1 - stream]; }

    double _length = 0, _jump = kJump;
    double _offset = 0, _before = 0; // the one in use and the one before it
    double _next[2] = {};            // where each stream's next packet is expected
    bool _seen[2] = {};
};
