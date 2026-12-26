// The reading thread (demuxer -> packet queues, the end of the file) and the sound thread (packets -> AudioOutput).
#include "State.h"
#include "audio/AudioDecoder.h"
#include "core/Timeline.h"

#include <cmath>
#include <cstdio>

AudioSetup SoundOf(const Demuxer& demux)
{
    AudioSetup setup;
    const int index = demux.Selected(Kind::Audio);
    if (index < 0)
        return setup;
    setup.parameters = std::shared_ptr<AVCodecParameters>(avcodec_parameters_alloc(), [](AVCodecParameters* p) { avcodec_parameters_free(&p); });
    if (!setup.parameters || avcodec_parameters_copy(setup.parameters.get(), demux.Params(index)) < 0)
        throw std::bad_alloc();
    setup.timeBase = demux.TimeBase(index);
    return setup;
}

namespace
{
std::string NoSound(const std::exception& e)
{
    fprintf(stderr, "player: no sound: %s\n", e.what());
    return std::string("this sound track cannot be played: ") + e.what();
}

// Where a video packet is in the file's order: its decode time, else its byte position.
int64_t Order(const AVPacket& p) { return p.dts != AV_NOPTS_VALUE ? p.dts : p.pos; }

struct Reader
{
    State& s;
    uint64_t& file; // the one being worked on
    uint64_t epoch = 0;
    std::shared_ptr<std::atomic<bool>> cancel;
    std::unique_ptr<Demuxer> demux;
    int64_t last = INT64_MIN; // Order of the last video packet handed on
    bool skipping = false;    // after a track change: video packets up to `last` are there already
    bool videoEnded = false;
    double skipBack = 0;
    Timeline timeline; // the one repair of jumping timestamps, for everything behind the queues

    // Under the lock (given up while working).
    void Open(std::unique_lock<std::mutex>& lock)
    {
        file = s.file;
        const std::shared_ptr<std::atomic<bool>> next = s.cancel;
        const MediaSource source = s.source;
        const bool split = !source.sound.empty();
        // the video thread may still be making its decoder from the old one
        while (s.lent)
            s.Wait(lock, 20);
        s.lend = nullptr;
        lock.unlock();
        demux.reset(); // closing still reads the old flag
        cancel = next;
        if (source.video.empty())
        {
            lock.lock();
            return;
        }
        std::string error;
        bool refused = false;
        try
        {
            demux = std::make_unique<Demuxer>(source.video, cancel.get(), source.network ? &source : nullptr);
            if (split)
            {
                if (demux->Selected(Kind::Video) < 0)
                    throw std::runtime_error("the link's video stream has no video");
                demux->Select(Kind::Audio, -1);
            }
            if (demux->Selected(Kind::Video) < 0 && demux->Selected(Kind::Audio) < 0)
                throw std::runtime_error("this file has no video and no sound");
            demux->Select(Kind::Subtitle, -1); // the player's subtitle part reads them itself
        }
        catch (const std::exception& e)
        {
            error = e.what();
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
        // the sound's reader opens its stream meanwhile; what is published covers both
        while (split && file == s.file && !s.stop && !s.failed && s.soundOf != file)
            s.Wait(lock, 20);
        if (file != s.file || s.stop || s.failed)
            return;
        PlayerStatus& status = s.status;
        status.tracks = demux->Tracks();
        status.chapters = demux->Chapters();
        status.duration = demux->Duration();
        status.videoTrack = demux->Selected(Kind::Video);
        status.audioTrack = demux->Selected(Kind::Audio);
        if (split)
        {
            std::erase_if(status.tracks, [](const Track& t) { return t.kind == Kind::Audio; });
            status.tracks.push_back(s.linkTrack);
            status.audioTrack = kLinkSound;
            status.duration = std::max(status.duration, s.linkDuration);
        }
        if (source.network && status.duration <= 0)
            status.duration = source.duration;
        s.hasVideo = status.videoTrack >= 0;
        s.hasSound = status.audioTrack >= 0;
        if (s.hasVideo)
        {
            status.sourceFps = source.fps > 0 ? source.fps : demux->FrameRate();
            status.width = static_cast<uint32_t>(demux->Params(status.videoTrack)->width);
            status.height = static_cast<uint32_t>(demux->Params(status.videoTrack)->height);
        }
        s.sound = split ? s.linkSound : SoundOf(*demux);
        s.lend = s.hasVideo ? demux.get() : nullptr;
        s.opened = !s.hasVideo;
        s.cv.notify_all();
        while (file == s.file && !s.stop && !s.failed && !s.opened)
            s.Wait(lock, 20);
        // a start at 0 needs no seek
        epoch = s.target > 0 || s.epoch == 0 ? 0 : s.epoch;
        last = INT64_MIN;
        skipping = videoEnded = false;
        timeline.Reset(s.hasVideo && s.hasSound ? 0 : s.status.duration, source.live ? 1.5 : Timeline::kJump);
    }

    // Empty, or why a link's stream is of no use any more
    std::string Seek(double to)
    {
        try
        {
            demux->Seek(to);
        }
        catch (const std::exception& e) // a file that cannot seek goes on from where it is
        {
            if (!*cancel)
                fprintf(stderr, "player: %s\n", e.what());
            return e.what();
        }
        return {};
    }

    // Under the lock. Nothing more comes from this reader; why: a link's stream broke off.
    void End(const std::string& why)
    {
        const bool split = !s.source.sound.empty();
        if (s.hasVideo && !videoEnded)
            s.videoPackets.push_back(nullptr);
        if (!split)
            s.audioPackets.push_back(nullptr);
        videoEnded = true;
        s.eof = true;
        if (s.source.network && !why.empty())
            s.Lose(split || s.hasVideo ? s.videoRead : s.audioRead, why);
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
            if (!s.trash.empty())
            {
                lock.unlock();
                s.Empty();
                lock.lock();
                continue;
            }
            if (!demux || s.failed || !s.opened)
            {
                s.Wait(lock, 200);
                continue;
            }
            s.TrySeek();
            if (epoch != s.epoch)
            {
                epoch = s.epoch;
                const double to = s.target - s.back;
                last = INT64_MIN;
                skipping = videoEnded = false;
                timeline.Reset(s.hasVideo && s.hasSound ? 0 : s.status.duration, s.source.live ? 1.5 : Timeline::kJump);
                const uint64_t seeking = epoch;
                lock.unlock();
                const std::string why = Seek(to);
                lock.lock();
                if (!why.empty() && s.source.network && file == s.file && seeking == s.epoch)
                    End(why);
                continue;
            }
            if (s.audioWanted != -2)
            {
                ChangeTrack(lock);
                continue;
            }
            if (s.eof)
            {
                CheckEnd();
                s.Wait(lock, s.paused || s.ended ? 100 : 10);
                continue;
            }
            if (!s.hasVideo && s.status.audioTrack < 0) // sound only, switched off: nothing to read
            {
                s.eof = true;
                continue;
            }
            const bool link = s.source.network, split = !s.source.sound.empty();
            const double until = s.clock.Now() + kReadAhead;
            const bool videoFull = !s.hasVideo || (link ? s.videoRead >= until : s.videoPackets.size() >= kVideoPackets);
            const bool audioFull = split || s.status.audioTrack < 0 ||
                                   (link ? s.audioRead >= until || s.audioPackets.size() >= kMostSoundPackets
                                         : s.audioPackets.size() >= kAudioPackets);
            if ((videoFull && audioFull) || s.packetBytes >= kPacketBytes)
            {
                s.Wait(lock, s.paused ? 100 : 20);
                continue;
            }
            const uint64_t reading = epoch;
            lock.unlock();
            bool got = false;
            std::string why;
            try
            {
                got = demux->Read(packet.get());
            }
            catch (const std::exception& e) // what cannot be read on: play what there is
            {
                why = e.what();
                if (!*cancel)
                    fprintf(stderr, "player: %s\n", e.what());
            }
            lock.lock();
            if (file != s.file || reading != s.epoch)
                continue;
            if (!got)
            {
                End(why);
                continue;
            }
            Hand(packet);
        }
        while (s.lent) // the video thread is making its decoder from it
            s.Wait(lock, 20);
        s.lend = nullptr;
        lock.unlock();
        demux.reset();
    }

    // Under the lock.
    void Hand(PacketPtr& packet)
    {
        const bool video = packet->stream_index == s.status.videoTrack;
        if (!video && packet->stream_index != s.status.audioTrack)
            return;
        if (video && skipping)
        {
            if (Order(*packet) <= last)
                return;
            skipping = false;
        }
        if (video)
            last = Order(*packet); // the file's own, before the repair
        if (s.source.sound.empty()) // the two streams of a split source have no times in common to be repaired by
            Place(*packet, video);
        if (packet->pts != AV_NOPTS_VALUE)
        {
            double& read = video ? s.videoRead : s.audioRead;
            read = std::max(read, (packet->pts + packet->duration) * av_q2d(packet->time_base));
        }
        if ((video || !s.hasVideo) && packet->pts != AV_NOPTS_VALUE)
            s.status.bufferedTo = packet->pts * av_q2d(packet->time_base);
        s.packetBytes += PacketCost(packet);
        (video ? s.videoPackets : s.audioPackets).push_back(std::move(packet));
        packet = MakePacket();
        s.cv.notify_all();
    }

    void Place(AVPacket& p, bool video)
    {
        const double unit = av_q2d(p.time_base);
        if (p.pts != AV_NOPTS_VALUE && p.dts != AV_NOPTS_VALUE && std::abs((p.pts - p.dts) * unit) > Timeline::kJump)
            p.pts = p.dts; // a damaged one: no reordering takes that long
        const int64_t time = p.dts != AV_NOPTS_VALUE ? p.dts : p.pts;
        if (time == AV_NOPTS_VALUE)
            return;
        const int64_t shift = std::llround(timeline.Place(video ? 0 : 1, time * unit, p.duration * unit) / unit);
        if (p.pts != AV_NOPTS_VALUE)
            p.pts += shift;
        if (p.dts != AV_NOPTS_VALUE)
            p.dts += shift;
    }

    // Another sound track: the file is read again from where the sound is; the video packets already handed on are
    // dropped, so the picture goes on as if nothing had happened.
    void ChangeTrack(std::unique_lock<std::mutex>& lock)
    {
        const int wanted = s.audioWanted;
        s.audioWanted = -2;
        const bool split = !s.source.sound.empty();
        if (wanted == s.status.audioTrack || s.source.live || (split && wanted != -1 && wanted != kLinkSound))
            return;
        if (!split)
        {
            try
            {
                demux->Select(Kind::Audio, wanted);
            }
            catch (const std::exception& e)
            {
                fprintf(stderr, "player: %s\n", e.what());
                return;
            }
        }
        s.status.audioTrack = wanted;
        s.hasSound = wanted >= 0;
        s.sound = !split ? SoundOf(*demux) : wanted >= 0 ? s.linkSound : AudioSetup {};
        for (const PacketPtr& p : s.audioPackets)
            s.packetBytes -= PacketCost(p);
        s.audioPackets.clear();
        const double now = s.pending ? *s.pending : s.clock.Now();
        s.audioDone = false;
        s.audioEnd = 0;
        s.audioEpoch = s.audio->Flush(now);
        s.audioRead = now;
        if (split) // only the sound's reader goes back; the picture's goes on
        {
            s.soundAt = now;
            s.soundEof = false;
            ++s.soundSeek;
            s.cv.notify_all();
            return;
        }
        s.eof = false;
        skipping = last != INT64_MIN;
        timeline.Forget();
        s.cv.notify_all();
        const uint64_t seeking = epoch;
        lock.unlock();
        const std::string why = Seek(now);
        lock.lock();
        if (!why.empty() && s.source.network && file == s.file && seeking == s.epoch)
            End(why);
    }

    // Under the lock: everything read, decoded and heard.
    void CheckEnd()
    {
        // a link that broke off does not end: Stall fails it
        if (s.ended || s.paused || !s.audioDone || (s.hasVideo && !s.videoDone) || s.pending || s.lostAt < kNever)
            return;
        // with nothing read, the length the container says is all there is to go by
        const double end = s.hasVideo || s.hasSound ? std::max(s.videoEnd, s.audioEnd) : s.status.duration;
        if (s.clock.Now() + 0.002 < end)
            return;
        s.ended = true;
        s.clock.Pause();
        s.cv.notify_all();
    }
};
} // namespace

void ReadThread(State& s, uint64_t& file)
{
    Reader { s, file }.Run();
}

void AudioThread(State& s, uint64_t& file)
{
    std::unique_ptr<AudioDecoder> decoder;
    uint64_t epoch = 0;
    bool finished = false;
    std::unique_lock lock(s.m);
    while (!s.stop)
    {
        if (file != s.file)
        {
            file = s.file;
            decoder.reset();
            finished = false;
        }
        if (s.sound)
        {
            const AudioSetup setup = *s.sound;
            s.sound.reset();
            lock.unlock();
            decoder.reset();
            std::string why;
            try
            {
                if (setup.parameters)
                    decoder = std::make_unique<AudioDecoder>(setup.parameters.get(), setup.timeBase, s.audio->Format());
            }
            catch (const std::exception& e) // the video plays without it
            {
                why = NoSound(e);
            }
            lock.lock();
            if (file == s.file)
                s.status.soundProblem = why;
            epoch = 0;
            continue;
        }
        if (epoch != s.audioEpoch)
        {
            epoch = s.audioEpoch;
            finished = false;
            if (decoder)
            {
                decoder->Reset();
                decoder->SetOutput(s.audio->Format());
            }
        }
        // the sound starts when there is a picture to go with it
        const bool ready = s.opened && (!s.hasVideo || s.videoReady || State::Now() - s.epochAt > 2.0);
        if (!ready || s.failed || s.source.video.empty())
        {
            s.Wait(lock, 100);
            continue;
        }
        if (!decoder) // no track, or one that cannot be decoded: the clock goes on through silence
        {
            for (const PacketPtr& p : s.audioPackets)
                s.packetBytes -= PacketCost(p);
            s.audioPackets.clear();
            if (!finished)
            {
                finished = s.audioDone = true;
                s.audio->Finish(epoch);
                s.cv.notify_all();
            }
            s.Wait(lock, 100);
            continue;
        }
        if (finished || s.audioPackets.empty())
        {
            s.Wait(lock, 100);
            continue;
        }
        const PacketPtr packet = std::move(s.audioPackets.front());
        s.audioPackets.pop_front();
        s.packetBytes -= PacketCost(packet);
        s.cv.notify_all();
        const uint64_t writing = epoch;
        lock.unlock();
        double end = 0;
        std::string why;
        try
        {
            decoder->Decode(packet.get(),
                            [&](const AudioBlock& block)
                            {
                                end = std::max(end, block.seconds + static_cast<double>(block.frames) / block.format.rate);
                                if (!(block.format == s.audio->Format()))
                                    decoder->SetOutput(s.audio->Format()); // the device changed
                                {
                                    // before Write: it waits for room, which a held clock never makes
                                    std::lock_guard known(s.m);
                                    if (writing == s.audioEpoch)
                                        s.audioEnd = std::max(s.audioEnd, end);
                                }
                                s.audio->Write(block, writing);
                            });
        }
        catch (const std::exception& e) // on without sound, as with a track that cannot be decoded
        {
            why = NoSound(e);
            decoder.reset();
        }
        if (!packet)
            s.audio->Finish(writing);
        lock.lock();
        if (!why.empty() && file == s.file)
            s.status.soundProblem = why;
        if (writing != s.audioEpoch)
            continue;
        s.audioEnd = std::max(s.audioEnd, end);
        if (!packet)
        {
            finished = s.audioDone = true;
            s.cv.notify_all();
        }
    }
}
