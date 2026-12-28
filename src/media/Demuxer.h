#pragma once
// Opens a file (or a URL) with FFmpeg, lists its streams and chapters and hands out the packets of the chosen ones.
// Times are seconds from the start of the file. No threads of its own: use one object from one thread at a time.
#include "Source.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

struct AVCodecParameters;
struct AVDictionary;
struct AVFormatContext;
struct AVIOContext;
struct AVPacket;
struct AVRational;

enum class Kind { Video, Audio, Subtitle, Attachment };

struct Track
{
    int index = 0; // FFmpeg's stream index: AVPacket::stream_index
    Kind kind = Kind::Video;
    std::string codec, language, title; // an attachment's title is its file name (fonts); the bytes: Params()->extradata
    bool isDefault = false, forced = false;
};

struct Chapter
{
    double start = 0, end = 0;
    std::string title;
};

struct PacketFree
{
    void operator()(AVPacket* packet) const;
};
using PacketPtr = std::unique_ptr<AVPacket, PacketFree>;
PacketPtr MakePacket();

// Before avformat_open_input: the context may open the named files and nothing else, by these protocols. A playlist or a
// manifest inside a video would reach other files and network paths (and with them hand out the Windows sign-in hash).
// files must live as long as the context.
void OpenOnly(AVFormatContext* format, const std::vector<std::string>* files, const char* protocols = "file");

// Throws the message of a failed FFmpeg call.
void CheckAv(int result, const char* what);

// A link's stream was refused by its server (HTTP 4xx): the link itself is of no use any more.
struct SourceRefused : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

// For tests only: links may also be http://127.0.0.1. Not to be changed while a link plays.
void SetTestHttp(bool allow);

class Demuxer
{
  public:
    // cancel: setting it (from any thread) makes opening, reading and seeking throw, also while they wait on the
    // network. A file on a stalled network share is read by Windows itself and cannot be interrupted.
    // link: given, `file` is one of its https streams; else it is a file on this computer and anything like an address
    // is refused. A playlist opens its own pieces, from its own servers only
    // (anySite: from public ones). A link's failures are final: every call
    // has a time limit and nothing is tried a second time here.
    explicit Demuxer(const std::string& file, const std::atomic<bool>* cancel = nullptr, const MediaSource* link = nullptr);
    ~Demuxer();
    Demuxer(const Demuxer&) = delete;
    Demuxer& operator=(const Demuxer&) = delete;

    const std::vector<Track>& Tracks() const { return _tracks; }
    const std::vector<Chapter>& Chapters() const { return _chapters; }
    double Duration() const; // 0: unknown

    int Selected(Kind kind) const { return _selected[static_cast<int>(kind)]; } // -1: none
    // index -1: off. A new track is read from the current place on: seek to where you are, and use a new decoder.
    void Select(Kind kind, int index);

    // The next packet of a selected stream; false at the end.
    bool Read(AVPacket* out);
    // To the key frame at or before `seconds`.
    void Seek(double seconds);

    const AVCodecParameters* Params(int index) const;
    AVRational TimeBase(int index) const;
    double FrameRate() const; // of the chosen video; 0: unknown

  private:
    void Open(const std::string& file, const MediaSource* link);
    int OpenAddress(AVIOContext** io, const char* url, int flags, AVDictionary** options); // whatever FFmpeg wants of a link
    void CheckCancel() const;
    void Check(int result, const char* what) const; // CheckCancel and CheckAv, in a link's words for a link
    void Limit(); // a link's call starts: it has so long
    bool Allowed(const std::string& url) const; // may this link lead there?
    bool Astray(AVIOContext* io);
    void CheckMoved() const; // throws when a redirect has led away from the video service
    void Discard();

    AVFormatContext* _format = nullptr;
    std::vector<std::string> _files; // what a local one may open
    const std::atomic<bool>* _cancel;
    bool _network = false, _playlist = false, _live = false, _anySite = false;
    std::string _userAgent, _referer, _cookies;
    int _missed = 0; // addresses in a row that could not be opened
    int _lost = 0;   // why nothing more is tried: the FFmpeg error of the last one
    bool _moved = false; // sent on to somewhere else
    int64_t _began = INT64_MIN; // of a live stream: the first time read, in AV_TIME_BASE
    int _opened = 0; // streams there at the start: a live one may bring others later
    int64_t _deadline = 0; // of the call under way, for a link
    std::vector<Track> _tracks;
    std::vector<Chapter> _chapters;
    int _selected[3] { -1, -1, -1 };
};
