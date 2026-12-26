// Subtitle files beside the video. Untrusted: size capped, and nothing is opened that their content names (VobSub
// reads the .sub with the .idx's name).
#include "Track.h"
#include "media/Demuxer.h"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <fstream>

extern "C"
{
#include <libavformat/avformat.h>
}

namespace
{
constexpr uintmax_t kFileBytes = 32 << 20;

// The extension, ASCII letters in lower case. Kept wide: a name on the disk need not be valid UTF-16.
std::wstring Lower(const std::filesystem::path& path)
{
    std::wstring out = path.extension().native();
    for (wchar_t& c : out)
        c = c >= L'A' && c <= L'Z' ? static_cast<wchar_t>(c - L'A' + L'a') : c;
    return out;
}

std::string Utf8(const std::wstring& wide)
{
    const int n = WideCharToMultiByte(CP_UTF8, 0, wide.data(), int(wide.size()), nullptr, 0, nullptr, nullptr);
    std::string out(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), int(wide.size()), out.data(), n, nullptr, nullptr);
    return out;
}

bool Wide(const std::string& text, unsigned codepage, DWORD flags, std::wstring& out)
{
    const int n = MultiByteToWideChar(codepage, flags, text.data(), int(text.size()), nullptr, 0);
    out.resize(n);
    return n > 0 && MultiByteToWideChar(codepage, flags, text.data(), int(text.size()), out.data(), n) > 0;
}

unsigned Guess(const std::string& text)
{
    std::wstring w;
    const unsigned system = GetACP();
    if ((system == 932 || system == 936 || system == 949 || system == 950) && Wide(text, system, MB_ERR_INVALID_CHARS, w))
        return system;
    // Cyrillic (and Greek, Hebrew, Arabic) words are made of high bytes; Western ones hold single accented letters.
    size_t high = 0, pairs = 0;
    for (size_t i = 0; i < text.size(); ++i)
        if (static_cast<unsigned char>(text[i]) >= 0xC0)
        {
            ++high;
            pairs += i > 0 && static_cast<unsigned char>(text[i - 1]) >= 0xC0;
        }
    const bool other = system >= 1250 && system <= 1258 && system != 1252;
    if (high > 8 && pairs * 2 > high)
        return other ? system : 1251;
    return other ? system : 1252;
}

std::string ReadText(const std::filesystem::path& file, unsigned codepage)
{
    std::error_code error;
    const uintmax_t size = std::filesystem::file_size(file, error);
    if (error || size > kFileBytes)
        throw std::runtime_error("the subtitle file cannot be read or is too large");
    std::string bytes(static_cast<size_t>(size), 0);
    std::ifstream in(file, std::ios::binary);
    if (!in.read(bytes.data(), static_cast<std::streamsize>(size)))
        throw std::runtime_error("the subtitle file cannot be read");
    if (bytes.starts_with("\xEF\xBB\xBF"))
        return bytes.substr(3);
    const bool le = bytes.starts_with("\xFF\xFE"), be = bytes.starts_with("\xFE\xFF");
    if (le || be)
    {
        std::wstring w((bytes.size() - 2) / 2, 0);
        memcpy(w.data(), bytes.data() + 2, w.size() * 2);
        if (be)
            for (wchar_t& c : w)
                c = static_cast<wchar_t>(c << 8 | c >> 8);
        return Utf8(w);
    }
    std::wstring w;
    if (bytes.empty() || Wide(bytes, CP_UTF8, MB_ERR_INVALID_CHARS, w))
        return bytes;
    if (!Wide(bytes, codepage ? codepage : Guess(bytes), 0, w))
        throw std::runtime_error("unknown code page");
    return Utf8(w);
}

struct Memory
{
    const std::string& text;
    int64_t at = 0;
    static int Read(void* opaque, uint8_t* buffer, int size)
    {
        Memory& m = *static_cast<Memory*>(opaque);
        const int n = int(std::min<int64_t>(size, int64_t(m.text.size()) - m.at));
        if (n <= 0)
            return AVERROR_EOF;
        memcpy(buffer, m.text.data() + m.at, n);
        m.at += n;
        return n;
    }
    static int64_t Seek(void* opaque, int64_t offset, int whence)
    {
        Memory& m = *static_cast<Memory*>(opaque);
        if (whence == AVSEEK_SIZE)
            return int64_t(m.text.size());
        const int64_t to = whence == SEEK_CUR ? m.at + offset : whence == SEEK_END ? int64_t(m.text.size()) + offset : offset;
        if (to < 0 || to > int64_t(m.text.size()))
            return -1;
        return m.at = to;
    }
};

struct Input
{
    AVFormatContext* format = nullptr;
    AVIOContext* io = nullptr;
    AVPacket* packet = av_packet_alloc();
    ~Input()
    {
        avformat_close_input(&format);
        if (io != nullptr)
            av_freep(&io->buffer);
        avio_context_free(&io);
        av_packet_free(&packet);
    }
};
} // namespace

std::unique_ptr<SubtitleDecoder> SubtitleDecoder::Open(SubtitleRenderer& renderer, const std::filesystem::path& file,
                                                       double startTime, unsigned codepage, int stream)
{
    std::filesystem::path path = file;
    std::wstring kind = Lower(path);
    if (kind == L".sub")
    {
        path.replace_extension(".idx");
        kind = L".idx";
    }
    if (kind == L".ass" || kind == L".ssa")
    {
        std::string text = ReadText(path, codepage);
        std::unique_ptr<SubtitleDecoder> d(new SubtitleDecoder(renderer._core));
        SubtitleTrackData& t = *d->_data;
        const std::lock_guard lock(t.core->mutex);
        t.text = ass_new_track(t.core->library);
        if (t.text == nullptr)
            throw std::runtime_error("libass cannot make a track");
        ass_process_data(t.text, text.data(), int(text.size()));
        if (t.text->n_events > kEvents)
            throw std::runtime_error("the subtitle file has too many lines");
        for (int i = 0; i < t.text->n_events; ++i)
        {
            t.text->events[i].Start += llround(startTime * 1000);
            t.text->events[i].ReadOrder = i; // the order of the file decides which of two overlapping ones is on top
        }
        t.core->fontsChanged = true;
        return d;
    }

    const bool vobsub = kind == L".idx";
    const char* demuxer = vobsub ? "vobsub" : kind == L".srt" ? "srt" : kind == L".vtt" ? "webvtt" : nullptr;
    if (demuxer == nullptr)
        throw std::runtime_error("not a kind of subtitle file we read");
    std::error_code missing;
    if (vobsub && (std::filesystem::file_size(path, missing) > kFileBytes || missing))
        throw std::runtime_error("the subtitle file cannot be read or is too large");
    const std::string text = vobsub ? std::string() : ReadText(path, codepage);
    Memory memory { text };
    std::vector<std::string> files; // what the demuxer may open: nothing for a text already read
    Input input;
    input.format = avformat_alloc_context();
    if (input.format == nullptr || input.packet == nullptr)
        throw std::bad_alloc();
    std::string url;
    if (vobsub)
    {
        url = Utf8(path.native());
        std::filesystem::path sub = path;
        files = { url, Utf8(sub.replace_extension(".sub").native()) };
    }
    OpenOnly(input.format, &files);
    if (!vobsub)
    {
        input.io = avio_alloc_context(static_cast<unsigned char*>(av_malloc(4096)), 4096, 0, &memory, Memory::Read, nullptr,
                                      Memory::Seek);
        if (input.io == nullptr)
            throw std::bad_alloc();
        input.format->pb = input.io;
    }
    const int opened = avformat_open_input(&input.format, url.c_str(), av_find_input_format(demuxer), nullptr);
    if (opened < 0 || stream < 0 || stream >= int(input.format->nb_streams))
        throw std::runtime_error("this subtitle file cannot be opened");
    const AVStream* s = input.format->streams[stream];
    auto d = std::make_unique<SubtitleDecoder>(renderer, s->codecpar, s->time_base);
    d->_data->offset = startTime;
    while (av_read_frame(input.format, input.packet) >= 0)
    {
        if (input.packet->stream_index == stream)
            d->Decode(input.packet);
        av_packet_unref(input.packet);
    }
    d->_data->whole = true;
    return d;
}

std::vector<std::filesystem::path> SubtitleDecoder::FindBeside(const std::filesystem::path& video)
{
    std::vector<std::filesystem::path> found;
    const std::wstring name = video.stem().wstring();
    const std::filesystem::path folder = video.has_parent_path() ? video.parent_path() : L".";
    std::error_code error;
    for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error))
    {
        const std::wstring kind = Lower(it->path());
        if (kind != L".srt" && kind != L".ass" && kind != L".ssa" && kind != L".vtt" && kind != L".idx")
            continue;
        const std::wstring stem = it->path().stem().wstring();
        if (stem.size() >= name.size() && _wcsnicmp(stem.c_str(), name.c_str(), name.size()) == 0 &&
            (stem.size() == name.size() || stem[name.size()] == L'.'))
            found.push_back(it->path());
    }
    std::sort(found.begin(), found.end());
    return found;
}
