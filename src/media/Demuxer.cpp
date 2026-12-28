#include "Demuxer.h"

#include <cstdint>
#include <cstring>
#include <mutex>

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avstring.h>
#include <libavutil/opt.h>
#include <libavutil/time.h>
}

void PacketFree::operator()(AVPacket* packet) const { av_packet_free(&packet); }

PacketPtr MakePacket()
{
    PacketPtr p(av_packet_alloc());
    if (!p)
        throw std::bad_alloc();
    return p;
}

void CheckAv(int result, const char* what)
{
    if (result < 0)
    {
        char text[AV_ERROR_MAX_STRING_SIZE] = {};
        av_strerror(result, text, sizeof(text));
        throw std::runtime_error(std::string(what) + ": " + text);
    }
}

namespace
{
std::string Tag(const AVDictionary* from, const char* key)
{
    const AVDictionaryEntry* e = av_dict_get(from, key, nullptr, 0);
    return e ? e->value : "";
}

// A name from the file, for a menu: at most some 200 characters, cut between two
std::string Short(std::string text)
{
    size_t n = 0;
    for (size_t characters = 0; n < text.size() && n < 800; ++n)
        if ((text[n] & 0xC0) != 0x80 && ++characters > 200)
            break;
    while (n > 0 && n < text.size() && (text[n] & 0xC0) == 0x80)
        --n;
    text.resize(n);
    return text;
}

int64_t StartOf(const AVFormatContext* f) { return f->start_time == AV_NOPTS_VALUE ? 0 : f->start_time; }

// Every format but those that are lists of other files or of network streams
std::string SingleFileFormats()
{
    std::string names;
    void* at = nullptr;
    while (const AVInputFormat* f = av_demuxer_iterate(&at))
        if (!av_match_list(f->name, "concat,dash,hls,imf,sdp,rtp,rtsp,sap,vobsub", ','))
            names += std::string(f->name) + ",";
    return names;
}
// A link. One wait for the server may take kWait (then FFmpeg connects again, twice at most), one call kCall in all.
constexpr int64_t kWait = 8'000'000, kCall = 15'000'000; // microseconds
bool g_testHttp = false;
constexpr const char* kSentOn = "the link was sent on to a server that is not the video service's";
constexpr const char* kSentHome = "the link was sent on to an address that the player does not open";

bool StreamAddress(const std::string& url)
{
    return url.starts_with("https://") || (g_testHttp && url.starts_with("http://127.0.0.1:"));
}

std::string HostOf(const std::string& url) // of an https address; "": anything else
{
    char scheme[16] = {}, user[8] = {}, host[256] = {};
    int port = -1;
    av_url_split(scheme, sizeof(scheme), user, sizeof(user), host, sizeof(host), &port, nullptr, 0, url.c_str());
    if (g_testHttp && std::strcmp(host, "127.0.0.1") == 0)
        return host;
    const std::string name = host;
    return std::strcmp(scheme, "https") == 0 && !*user && (port == -1 || port == 443) && name.size() < sizeof(host) - 1 ? name : "";
}

// Where a link's redirect or a playlist's piece may lead: the same server, or another one of the same video service
bool SameService(const std::string& link, const std::string& url)
{
    const std::string from = HostOf(link), to = HostOf(url);
    if (to.empty() || from == to)
        return !to.empty();
    for (const char* service : { ".googlevideo.com", ".ttvnw.net" })
        if (from.ends_with(service) && to.ends_with(service))
            return true;
    return false;
}

// An address of a link to any other site: on whatever public server, but nowhere else
bool PublicAddress(const std::string& url)
{
    char scheme[16] = {}, user[8] = {}, host[256] = {};
    int port = -1;
    av_url_split(scheme, sizeof(scheme), user, sizeof(user), host, sizeof(host), &port, nullptr, 0, url.c_str());
    if (g_testHttp && std::strcmp(host, "127.0.0.1") == 0)
        return true;
    std::string name = host;
    for (char& c : name)
        c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return std::strcmp(scheme, "https") == 0 && !*user && name.size() < sizeof(host) - 1 && PublicHost(name);
}

bool Refused(int result)
{
    return result == AVERROR_HTTP_BAD_REQUEST || result == AVERROR_HTTP_UNAUTHORIZED || result == AVERROR_HTTP_FORBIDDEN ||
           result == AVERROR_HTTP_NOT_FOUND || result == AVERROR_HTTP_OTHER_4XX;
}

// FFmpeg prints addresses, and a link's are secrets: what its network layer says is dropped, and so is any other line
// with an address in it. For the whole process, from the first link on.
void Quiet(void* from, int level, const char* format, va_list arguments)
{
    if (level > av_log_get_level())
        return;
    const AVClass* of = from ? *static_cast<const AVClass**>(from) : nullptr;
    if (of && (std::strcmp(of->class_name, "URLContext") == 0 || (of->item_name && std::strcmp(of->item_name(from), "hls") == 0)))
        return; // the playlist reader prints lines of the playlist: an address without its server is one too
    char line[2048];
    va_list copy;
    va_copy(copy, arguments);
    vsnprintf(line, sizeof(line), format, copy);
    va_end(copy);
    if (!std::strstr(line, "://") && !std::strstr(line, "googlevideo") && !std::strstr(line, "ttvnw") && !std::strstr(line, "twitchcdn") && !std::strstr(line, "Packet corrupt") && !std::strstr(line, "cloudfront"))
        av_log_default_callback(from, level, format, arguments);
}
} // namespace

void SetTestHttp(bool allow) { g_testHttp = allow; }

void OpenOnly(AVFormatContext* format, const std::vector<std::string>* files, const char* protocols)
{
    format->opaque = const_cast<std::vector<std::string>*>(files);
    format->protocol_whitelist = av_strdup(protocols);
    format->io_open = [](AVFormatContext* s, AVIOContext** io, const char* url, int flags, AVDictionary** options) -> int {
        const auto* allowed = static_cast<const std::vector<std::string>*>(s->opaque);
        for (size_t i = 0; allowed && i < allowed->size(); ++i)
            if (av_strcasecmp(url, (*allowed)[i].c_str()) == 0)
            {
                av_dict_set(options, "protocol_whitelist", s->protocol_whitelist, 0);
                return avio_open2(io, url, flags, &s->interrupt_callback, options);
            }
        return AVERROR(EPERM);
    };
}

Demuxer::Demuxer(const std::string& file, const std::atomic<bool>* cancel, const MediaSource* link) : _cancel(cancel)
{
    try
    {
        Open(file, link);
    }
    catch (...)
    {
        avformat_close_input(&_format);
        throw;
    }
}

Demuxer::~Demuxer() { avformat_close_input(&_format); }

bool Demuxer::Allowed(const std::string& url) const
{
    return _anySite ? PublicAddress(url.starts_with("crypto+") ? url.substr(7) : url) : SameService(_files[0], url);
}

void Demuxer::CheckCancel() const
{
    if (_cancel && _cancel->load())
        throw std::runtime_error("reading was stopped");
}

void Demuxer::Check(int result, const char* what) const
{
    CheckCancel();
    if (result >= 0)
        return;
    if (!_network)
        return CheckAv(result, what);
    if (_moved)
        throw std::runtime_error(_anySite ? kSentHome : kSentOn);
    if (_lost)
        result = _lost;
    if (Refused(result))
        throw SourceRefused("the server refused the link; it may have run out");
    if (result == AVERROR_EXIT || result == AVERROR(ETIMEDOUT)) // the time limit
        throw std::runtime_error(std::string(what) + ": the server did not answer in time");
    CheckAv(result, what); // FFmpeg's words for the number: no address in them
}

void Demuxer::Limit()
{
    if (_network)
        _deadline = av_gettime_relative() + kCall;
}

// FFmpeg follows redirects by itself, to https only (the protocol list). It cannot be asked before it does, so where it
// is now is looked at after every call: nothing from anywhere else is taken.
void Demuxer::CheckMoved() const
{
    uint8_t* at = nullptr;
    if (!_network || _playlist || !_format->pb || av_opt_get(_format->pb, "location", AV_OPT_SEARCH_CHILDREN, &at) < 0 || !at)
        return;
    const std::string location = reinterpret_cast<const char*>(at);
    av_free(at);
    if (location != _files[0] && !Allowed(location))
        throw std::runtime_error(_anySite ? kSentHome : kSentOn);
}

// The same for what a playlist opened, a piece or itself
bool Demuxer::Astray(AVIOContext* io)
{
    uint8_t* at = nullptr;
    if (!io || av_opt_get(io, "location", AV_OPT_SEARCH_CHILDREN, &at) < 0 || !at)
        return false;
    const bool away = !Allowed(reinterpret_cast<const char*>(at));
    av_free(at);
    if (away)
        _moved = true, _lost = AVERROR(EPERM);
    return away;
}

// All of a link's addresses pass here: the link itself and, of a playlist, every reload and every piece. (An address of
// a kind the playlist reader does not know at all, "ftp:", never comes: it is skipped, nothing is opened.)
int Demuxer::OpenAddress(AVIOContext** io, const char* url, int flags, AVDictionary** options)
{
    if (_lost)
        return AVERROR_EXIT;
    if (!Allowed(url)) // FFmpeg would skip such a piece and go on
    {
        _moved = true;
        return _lost = AVERROR(EPERM);
    }
    int result = 0;
    for (int tries = _playlist ? 3 : 1; tries > 0; --tries)
    {
        AVDictionary* own = nullptr;
        av_dict_copy(&own, *options, 0);
        av_dict_set(&own, "protocol_whitelist", _format->protocol_whitelist, 0);
        if (!_userAgent.empty())
            av_dict_set(&own, "user_agent", _userAgent.c_str(), 0);
        if (!_referer.empty())
            av_dict_set(&own, "referer", _referer.c_str(), 0);
        if (!_cookies.empty()) // FFmpeg sends each to the servers it is for; for a piece it has these and the playlist's own
            av_dict_set(&own, "cookies", _cookies.c_str(), AV_DICT_DONT_OVERWRITE);
        av_dict_set(&own, "tls_verify", "1", 0); // the default of this build; not to depend on that
        // one long request is held to about the speed of playing; pieces come as fast as the line is
        if (!_playlist)
            av_dict_set(&own, "request_size", "10485760", 0);
        // a connection the server dropped, during a long pause too, is made again from where it was
        av_dict_set(&own, "reconnect", "1", 0);
        av_dict_set(&own, "reconnect_on_network_error", "1", 0);
        av_dict_set(&own, "reconnect_max_retries", "2", 0);
        av_dict_set(&own, "reconnect_delay_max", "2", 0);
        av_dict_set(&own, "reconnect_delay_total_max", "4", 0);
        av_dict_set_int(&own, "timeout", kWait, 0);
        av_dict_set_int(&own, "rw_timeout", kWait, 0);
        result = avio_open2(io, url, flags, &_format->interrupt_callback, &own);
        av_dict_free(&own);
        if (result >= 0)
        {
            if (_playlist && Astray(*io))
            {
                avio_closep(io);
                return _lost;
            }
            if (_files[0] != url)
                _missed = 0;
            return result;
        }
        if (result == AVERROR_EXIT || Refused(result))
            break;
        av_usleep(200'000);
    }
    // FFmpeg skips a piece it cannot get. One that a live stream has dropped, yes; but not a whole recording, one by one.
    if (_playlist && result != AVERROR_EXIT && (!_live || !Refused(result) || _files[0] == url || ++_missed >= 3))
        _lost = result;
    return result;
}

void Demuxer::Open(const std::string& file, const MediaSource* link)
{
    _format = avformat_alloc_context();
    if (_format == nullptr)
        throw std::bad_alloc();
    _format->interrupt_callback = { [](void* self) -> int {
                                       const auto* d = static_cast<Demuxer*>(self);
                                       return (d->_cancel && d->_cancel->load()) ||
                                              (d->_network && (d->_lost || av_gettime_relative() > d->_deadline));
                                   },
                                   this };
    _network = link != nullptr;
    _playlist = _network && link->playlist;
    _live = _playlist && link->live;
    _files = { file };
    AVDictionary* options = nullptr;
    if (_network)
    {
        _anySite = link->anySite;
        if (!StreamAddress(file) || (_anySite && !Allowed(file)))
            throw std::runtime_error("this is not a stream of a link that the player opens");
        for (const std::string* words : { &link->userAgent, &link->referer, &link->cookies })
            for (const char c : *words) // a line break would add headers of the sender's choice
                if ((c < 0x20 || c > 0x7E) && !(c == '\n' && words == &link->cookies)) // there it parts one from the next
                    throw std::runtime_error("the link came with a damaged user agent, referer or cookie");
        static std::once_flag once;
        std::call_once(once, [] { av_log_set_callback(Quiet); });
        _userAgent = link->userAgent;
        _referer = link->referer;
        _cookies = link->cookies;
        // crypto: a playlist whose pieces are encrypted with a key it names itself (no copy protection)
        OpenOnly(_format, nullptr, (std::string(g_testHttp ? "http," : "") + (_anySite && _playlist ? "crypto," : "") + "https,tls,tcp").c_str());
        _format->opaque = this;
        _format->io_open = [](AVFormatContext* s, AVIOContext** io, const char* url, int flags, AVDictionary** o) -> int {
            return static_cast<Demuxer*>(s->opaque)->OpenAddress(io, url, flags, o);
        };
        if (_playlist) // a piece whose connection was made again on the way may have been sent on only then
            _format->io_close2 = [](AVFormatContext* s, AVIOContext* io) -> int {
                static_cast<Demuxer*>(s->opaque)->Astray(io);
                return avio_close(io);
            };
        // the two containers YouTube's and Twitch's come in, neither a list of other addresses; or a playlist and what its pieces are
        _format->format_whitelist = av_strdup(_playlist ? "hls,mpegts,mov,aac" : _anySite ? "mov,matroska,mp3,aac" : "mov,matroska");
        if (_playlist)
        {
            // every piece by OpenAddress, on a connection of its own
            av_dict_set(&options, "http_persistent", "0", 0);
            av_dict_set(&options, "http_multiple", "0", 0);
            if (!_live) // a recording begins at its beginning, also one that still grows
                av_dict_set(&options, "live_start_index", "0", 0);
            if (_anySite) // pieces may be called anything; what they are is held to the list above
            {
                av_dict_set(&options, "allowed_segment_extensions", "ALL", 0);
                av_dict_set(&options, "extension_picky", "0", 0);
            }
        }
    }
    else
    {
        if (file.find("://") != std::string::npos)
            throw std::runtime_error("the player opens files on this computer and links it has looked up itself, not addresses");
        OpenOnly(_format, &_files);
        _format->format_whitelist = av_strdup(SingleFileFormats().c_str());
    }
    Limit();
    const int opened = avformat_open_input(&_format, file.c_str(), nullptr, &options); // frees the context when it fails
    av_dict_free(&options);
    Check(opened, _network ? "opening the link" : "opening the file");
    CheckMoved();
    Limit();
    Check(avformat_find_stream_info(_format, nullptr), _network ? "reading the link" : "reading the file");

    _opened = static_cast<int>(_format->nb_streams);
    for (unsigned i = 0; i < _format->nb_streams; ++i)
    {
        const AVStream* s = _format->streams[i];
        Track t;
        t.index = static_cast<int>(i);
        switch (s->codecpar->codec_type)
        {
        case AVMEDIA_TYPE_VIDEO: t.kind = s->disposition & AV_DISPOSITION_ATTACHED_PIC ? Kind::Attachment : Kind::Video; break;
        case AVMEDIA_TYPE_AUDIO: t.kind = Kind::Audio; break;
        case AVMEDIA_TYPE_SUBTITLE: t.kind = Kind::Subtitle; break;
        case AVMEDIA_TYPE_ATTACHMENT: t.kind = Kind::Attachment; break;
        default: continue;
        }
        t.codec = avcodec_get_name(s->codecpar->codec_id);
        t.language = Short(Tag(s->metadata, "language"));
        t.title = Short(Tag(s->metadata, t.kind == Kind::Attachment ? "filename" : "title"));
        t.isDefault = (s->disposition & AV_DISPOSITION_DEFAULT) != 0;
        t.forced = (s->disposition & AV_DISPOSITION_FORCED) != 0;
        _tracks.push_back(std::move(t));
    }
    const double start = StartOf(_format) / static_cast<double>(AV_TIME_BASE);
    for (unsigned i = 0; i < _format->nb_chapters; ++i)
    {
        const AVChapter* c = _format->chapters[i];
        _chapters.push_back({ c->start * av_q2d(c->time_base) - start, c->end * av_q2d(c->time_base) - start, Short(Tag(c->metadata, "title")) });
    }

    // av_find_best_stream weighs the default flag and the hearing / visually impaired ones.
    int& video = _selected[static_cast<int>(Kind::Video)];
    int& audio = _selected[static_cast<int>(Kind::Audio)];
    int& subtitle = _selected[static_cast<int>(Kind::Subtitle)];
    video = av_find_best_stream(_format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (video >= 0 && (_format->streams[video]->disposition & AV_DISPOSITION_ATTACHED_PIC))
        video = -1; // only a cover picture
    audio = av_find_best_stream(_format, AVMEDIA_TYPE_AUDIO, -1, video, nullptr, 0);
    video = video < 0 ? -1 : video;
    audio = audio < 0 ? -1 : audio;
    // Subtitles: the default track, else a forced one (signs, foreign lines) in the sound's language, else none.
    const std::string language = audio >= 0 ? Short(Tag(_format->streams[audio]->metadata, "language")) : "";
    for (const Track& t : _tracks)
        if (t.kind == Kind::Subtitle && t.isDefault && subtitle < 0)
            subtitle = t.index;
    for (const Track& t : _tracks)
        if (t.kind == Kind::Subtitle && t.forced && t.language == language && subtitle < 0)
            subtitle = t.index;
    Discard();
}

void Demuxer::Discard()
{
    for (unsigned i = 0; i < _format->nb_streams; ++i)
    {
        const int n = static_cast<int>(i);
        _format->streams[i]->discard = n == _selected[0] || n == _selected[1] || n == _selected[2] ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
    }
}

void Demuxer::Select(Kind kind, int index)
{
    if (kind == Kind::Attachment)
        throw std::runtime_error("an attachment is not a track to play");
    bool there = index == -1;
    for (const Track& t : _tracks)
        there |= t.index == index && t.kind == kind;
    if (!there)
        throw std::runtime_error("no such track");
    _selected[static_cast<int>(kind)] = index;
    Discard();
}

double Demuxer::Duration() const
{
    return _format->duration == AV_NOPTS_VALUE ? 0 : _format->duration / static_cast<double>(AV_TIME_BASE);
}

bool Demuxer::Read(AVPacket* out)
{
    for (int failures = 0;;)
    {
        av_packet_unref(out);
        Limit();
        const int read = av_read_frame(_format, out);
        CheckCancel(); // an interrupted read can look like the end of the file
        CheckMoved();
        if (_lost)
            Check(_lost, "reading the link");
        if (read == AVERROR_EOF)
        {
            // and so can a connection that broke
            if (_network && _format->pb && _format->pb->error < 0 && _format->pb->error != AVERROR_EOF)
                Check(_format->pb->error, "reading the link");
            return false;
        }
        if (read < 0)
        {
            // a damaged place in a file: FFmpeg usually finds the next good one. A link that failed has failed.
            if (_network || ++failures > 100)
                Check(read, _network ? "reading the link" : "reading the file");
            continue;
        }
        if (_playlist) // pieces do not continue each other's packet counters: nothing is damaged
            out->flags &= ~AV_PKT_FLAG_CORRUPT;
        int n = out->stream_index;
        const AVRational base = _format->streams[n]->time_base;
        if (_live && n >= _opened) // after a break (an advertisement) the same picture or sound may come as a new stream
            for (const int chosen : _selected)
                if (chosen >= 0 && _format->streams[chosen]->codecpar->codec_id == _format->streams[n]->codecpar->codec_id)
                    out->stream_index = n = chosen;
        if (n != _selected[0] && n != _selected[1] && n != _selected[2])
            continue;
        // a live playlist's own start is that of its oldest piece, and playing begins near the newest
        if (_live && _began == INT64_MIN && (out->dts != AV_NOPTS_VALUE || out->pts != AV_NOPTS_VALUE))
            _began = av_rescale_q(out->pts != AV_NOPTS_VALUE ? out->pts : out->dts, base, AV_TIME_BASE_Q);
        const int64_t start = av_rescale_q(_live && _began != INT64_MIN ? _began : StartOf(_format), AV_TIME_BASE_Q, base);
        if (out->pts != AV_NOPTS_VALUE)
            out->pts -= start;
        if (out->dts != AV_NOPTS_VALUE)
            out->dts -= start;
        out->time_base = base;
        return true;
    }
}

void Demuxer::Seek(double seconds)
{
    // For the start, ask for a place well before it: with B-frames the first key frame's decode time is earlier than it.
    const int64_t at = static_cast<int64_t>((seconds > 0 ? seconds : -10) * AV_TIME_BASE) + StartOf(_format);
    Limit();
    if (_network && _format->pb) // a read that gave up before this seek says nothing about what comes after it
        _format->pb->error = 0;
    int got = avformat_seek_file(_format, -1, INT64_MIN, at, at, 0);
    if (got < 0)
        got = av_seek_frame(_format, -1, at, AVSEEK_FLAG_BACKWARD);
    if (got < 0 && seconds <= 0) // no index and no timestamps (raw streams): back to the first byte
        got = av_seek_frame(_format, -1, 0, AVSEEK_FLAG_BYTE);
    Check(got, "seeking");
    CheckMoved();
}

const AVCodecParameters* Demuxer::Params(int index) const { return _format->streams[index]->codecpar; }
AVRational Demuxer::TimeBase(int index) const { return _format->streams[index]->time_base; }

double Demuxer::FrameRate() const
{
    const int video = Selected(Kind::Video);
    if (video < 0)
        return 0;
    const AVRational rate = av_guess_frame_rate(_format, _format->streams[video], nullptr);
    return rate.num > 0 && rate.den > 0 ? av_q2d(rate) : 0;
}
