// The reader of a split source's sound: a demuxer of its own, so that a slow or dead sound stream does not hold up the
// video's. It only fills the sound's queue; what the sound is, the main reader publishes (Read.cpp).
#include "State.h"

#include <cstdio>

namespace
{
struct SoundReader
{
    State& s;
    uint64_t& file; // the one being worked on
    std::shared_ptr<std::atomic<bool>> cancel;
    std::unique_ptr<Demuxer> demux;
    uint64_t at = 0; // State::soundSeek the demuxer stands for

    // Under the lock (given up while working).
    void Open(std::unique_lock<std::mutex>& lock)
    {
        file = s.file;
        const std::shared_ptr<std::atomic<bool>> next = s.cancel;
        const MediaSource source = s.source;
        lock.unlock();
        demux.reset(); // closing still reads the old flag
        cancel = next;
        if (source.sound.empty())
        {
            lock.lock();
            return;
        }
        std::string error;
        bool refused = false;
        Track track;
        try
        {
            demux = std::make_unique<Demuxer>(source.sound, cancel.get(), source.network ? &source : nullptr);
            if (demux->Selected(Kind::Audio) < 0)
                throw std::runtime_error("the link's sound stream has no sound");
            for (const Track& t : demux->Tracks())
                if (t.index == demux->Selected(Kind::Audio))
                    track = t;
            demux->Select(Kind::Video, -1);
            demux->Select(Kind::Subtitle, -1);
        }
        catch (const std::exception& e)
        {
            error = std::string("the sound: ") + e.what();
            refused = dynamic_cast<const SourceRefused*>(&e) != nullptr;
            demux.reset();
        }
        lock.lock();
        if (file != s.file)
            return;
        if (!demux)
        {
            lock.unlock();
            s.Fail(file, error, refused);
            lock.lock();
            return;
        }
        s.linkSound = SoundOf(*demux);
        s.linkTrack = track;
        s.linkTrack.index = kLinkSound;
        s.linkDuration = demux->Duration();
        s.soundOf = file;
        at = s.soundAt > 0 ? 0 : s.soundSeek; // a fresh demuxer stands at the start
        s.cv.notify_all();
    }

    // Under the lock. Nothing more comes; why: a link's stream broke off.
    void End(const std::string& why)
    {
        s.audioPackets.push_back(nullptr);
        s.soundEof = true;
        if (s.source.network && !why.empty())
            s.Lose(s.audioRead, why);
        s.cv.notify_all();
    }

    void Run()
    {
        PacketPtr packet = MakePacket();
        std::unique_lock lock(s.m);
        while (!s.stop)
        {
            if (file != s.file)
            {
                Open(lock);
                continue;
            }
            if (!demux || s.failed)
            {
                s.Wait(lock, 200);
                continue;
            }
            std::string why;
            if (at != s.soundSeek)
            {
                at = s.soundSeek;
                const double to = s.soundAt;
                lock.unlock();
                try
                {
                    demux->Seek(to);
                }
                catch (const std::exception& e)
                {
                    why = e.what();
                }
                lock.lock();
                if (!why.empty() && file == s.file && at == s.soundSeek)
                {
                    if (!*cancel)
                        fprintf(stderr, "player: %s\n", why.c_str());
                    if (s.source.network) // a file goes on from where it is
                        End(why);
                }
                continue;
            }
            const bool full = s.source.network ? s.audioRead >= s.clock.Now() + kReadAhead || s.audioPackets.size() >= kMostSoundPackets
                                               : s.audioPackets.size() >= kAudioPackets;
            if (!s.opened || !s.hasSound || s.soundEof || full)
            {
                s.Wait(lock, s.paused ? 100 : 20);
                continue;
            }
            lock.unlock();
            bool got = false;
            try
            {
                got = demux->Read(packet.get());
            }
            catch (const std::exception& e)
            {
                why = e.what();
                if (!*cancel)
                    fprintf(stderr, "player: %s\n", e.what());
            }
            lock.lock();
            // a seek, another file or the sound switched off and on while it read: this packet is of no use
            if (file != s.file || at != s.soundSeek || !s.hasSound)
                continue;
            if (!got)
            {
                End(why);
                continue;
            }
            if (packet->pts != AV_NOPTS_VALUE)
                s.audioRead = std::max(s.audioRead, (packet->pts + packet->duration) * av_q2d(packet->time_base));
            s.packetBytes += PacketCost(packet);
            s.audioPackets.push_back(std::move(packet));
            packet = MakePacket();
            s.cv.notify_all();
        }
        lock.unlock();
        demux.reset();
    }
};
} // namespace

void ReadSoundThread(State& s, uint64_t& file)
{
    SoundReader { s, file }.Run();
}
