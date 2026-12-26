// Subtitle checks. No argument: CPU checks (ctest). tests/subs_test.py drives the rest:
//   subs_test render <media|-> <prefix> [options] <seconds>...   pictures drawn by the GPU pass over black, as PPM
//   subs_test bench <media|-> [options]                        times per changed and unchanged picture; --flight:
//                                                              lists stay in flight (--from, --to)
// options: --sub <file>  --track <n>  --out WxH  --video x,y,w,h  --size <k>  --delay <s>  --font <name>
//          --nobars  --forced  --raise <percent>  --seek <s>  --preroll <s>  --codepage <n>  --back <grey 0..255>
#include "check.h"
#include "media/Demuxer.h"
#include "subs/SubtitleOverlay.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>

extern "C"
{
#include <libavformat/avformat.h>
}

namespace
{
double Now()
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct Options
{
    std::string media, prefix, sub;
    int track = 0, width = 1280, height = 720, back = 0;
    unsigned codepage = 0;
    SubtitleRect video;
    SubtitleOptions look;
    bool flight = false;
    double seek = -1, preroll = SubtitleDecoder::kSeekPreroll, from = 0, to = 10;
    std::vector<double> times;
};

// The file as the player would use it: fonts first, then the track's packets.
struct Source
{
    SubtitleRenderer renderer;
    std::unique_ptr<SubtitleDecoder> track;
    AVFormatContext* format = nullptr;
    AVPacket* packet = av_packet_alloc();
    int videoWidth = 0, videoHeight = 0;
    ~Source()
    {
        avformat_close_input(&format);
        av_packet_free(&packet);
    }

    explicit Source(Options& o)
    {
        int stream = -1;
        double start = 0;
        if (!o.media.empty())
        {
            if (avformat_open_input(&format, o.media.c_str(), nullptr, nullptr) < 0 || avformat_find_stream_info(format, nullptr) < 0)
                throw std::runtime_error("cannot open " + o.media);
            int n = 0;
            for (unsigned i = 0; i < format->nb_streams; ++i)
            {
                const AVStream* s = format->streams[i];
                const AVCodecParameters* p = s->codecpar;
                if (p->codec_type == AVMEDIA_TYPE_VIDEO)
                    videoWidth = p->width, videoHeight = p->height;
                if (p->codec_type == AVMEDIA_TYPE_ATTACHMENT)
                {
                    const AVDictionaryEntry* name = av_dict_get(s->metadata, "filename", nullptr, 0);
                    renderer.AddFont(name ? name->value : "", p->extradata, p->extradata_size);
                }
                if (p->codec_type == AVMEDIA_TYPE_SUBTITLE && n++ == o.track)
                    stream = int(i);
            }
            if (format->start_time != AV_NOPTS_VALUE)
                start = format->start_time / double(AV_TIME_BASE);
        }
        renderer.SetVideoSize(videoWidth, videoHeight);
        renderer.SetOptions(o.look);
        if (!o.sub.empty())
        {
            track = SubtitleDecoder::Open(renderer, o.sub, start, o.codepage);
            if (o.seek >= 0)
                track->Reset();
        }
        else if (stream >= 0)
        {
            track = std::make_unique<SubtitleDecoder>(renderer, format->streams[stream]->codecpar, format->streams[stream]->time_base);
            if (o.seek >= 0)
            {
                const int64_t to = int64_t(std::max(0.0, o.seek - o.preroll) * AV_TIME_BASE);
                if (avformat_seek_file(format, -1, INT64_MIN, to, to, 0) < 0)
                    throw std::runtime_error("seek failed");
                track->Reset();
            }
            while (av_read_frame(format, packet) >= 0)
            {
                // without the preroll: only what starts at or after the target, as a player that does not go back would read
                const double at = packet->pts * av_q2d(format->streams[stream]->time_base);
                if (packet->stream_index == stream && !(o.seek >= 0 && o.preroll == 0 && at < o.seek))
                    track->Decode(packet);
                av_packet_unref(packet);
            }
        }
        else
            throw std::runtime_error("no subtitle track");
    }
};

int Render(Options& o, bool bench)
{
    Source source(o);
    Gpu gpu(true);
    SubtitleOverlay overlay(gpu, DXGI_FORMAT_R8G8B8A8_UNORM);
    const auto target = gpu.Texture(o.width, o.height, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
    Image black { std::vector<uint8_t>(size_t(o.width) * o.height * 4, uint8_t(o.back)), uint32_t(o.width), uint32_t(o.height),
                  DXGI_FORMAT_R8G8B8A8_UNORM };
    for (size_t i = 3; i < black.pixels.size(); i += 4)
        black.pixels[i] = 255;

    const auto draw = [&](const SubtitlePicture& picture)
    {
        ID3D12GraphicsCommandList* list = gpu.Begin();
        Gpu::Barrier(list, target.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);
        overlay.Record(list, target.Get(), picture);
        Gpu::Barrier(list, target.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON);
        const uint64_t value = gpu.Submit();
        overlay.Submitted(gpu.Fence(), value);
        return value;
    };

    if (bench)
    {
        std::vector<double> changed, unchanged, record;
        for (double t = o.from; t < o.to; t += 1.0 / 60)
        {
            for (int again = 0; again < 2; ++again)
            {
                const double a = Now();
                const SubtitlePicture& p = source.renderer.Render(source.track.get(), t, o.width, o.height, o.video);
                const double b = Now();
                (p.changed ? changed : unchanged).push_back(b - a);
                const bool fresh = p.changed;
                const double c = Now();
                const uint64_t value = draw(p);
                if (fresh)
                    record.push_back(Now() - c);
                if (!o.flight) // else the overlay has to find textures the GPU is done with
                    gpu.Wait(value);
            }
        }
        const auto report = [](const char* what, std::vector<double>& v)
        {
            std::sort(v.begin(), v.end());
            if (v.empty())
                return void(printf("  %-22s none\n", what));
            printf("  %-22s n=%4zu  median %6.3f  p95 %6.3f  max %6.3f ms\n", what, v.size(), v[v.size() / 2],
                   v[v.size() * 95 / 100], v.back());
        };
        printf("%dx%d, %s\n", o.width, o.height, o.media.empty() ? o.sub.c_str() : o.media.c_str());
        report("render, changed", changed);
        report("render, unchanged", unchanged);
        report("upload+record changed", record);
    }
    else
    {
        for (size_t i = 0; i < o.times.size(); ++i)
        {
            gpu.Write(target.Get(), black);
            const SubtitlePicture& p = source.renderer.Render(source.track.get(), o.times[i], o.width, o.height, o.video);
            draw(p);
            const uint64_t first = p.version;
            const bool again = source.renderer.Render(source.track.get(), o.times[i], o.width, o.height, o.video).changed;
            CHECK(!again && p.version == first);
            gpu.WaitIdle();
            const Image image = gpu.Read(target.Get());
            std::ofstream file(o.prefix + "_" + std::to_string(i) + ".ppm", std::ios::binary);
            file << "P6\n" << o.width << " " << o.height << "\n255\n";
            for (size_t k = 0; k < image.pixels.size(); k += 4)
                file.write(reinterpret_cast<const char*>(&image.pixels[k]), 3);
            printf("t=%.3f place %d,%d %dx%d\n", o.times[i], p.place.x, p.place.y, p.place.width, p.place.height);
        }
    }
    const auto errors = static_cast<unsigned long long>(gpu.DebugErrors());
    printf("debug errors %llu\n", errors);
    return errors == 0 && failures == 0 ? 0 : 1;
}

// ---- CPU checks

struct Picture
{
    std::vector<uint8_t> pixels;
    SubtitleRect place;
    bool operator==(const Picture&) const = default;
};

Picture Take(SubtitleRenderer& r, const SubtitleDecoder& d, double t, SubtitleRect video = { 0, 0, 640, 360 })
{
    const SubtitlePicture& p = r.Render(&d, t, 640, 360, video);
    return { std::vector<uint8_t>(p.pixels, p.pixels + size_t(p.place.width) * p.place.height * 4), p.place };
}

void Feed(SubtitleDecoder& d, const std::vector<uint8_t>& data, int64_t ms, int64_t duration)
{
    AVPacket* p = av_packet_alloc();
    av_new_packet(p, int(data.size()));
    memcpy(p->data, data.data(), data.size());
    p->pts = p->dts = ms;
    p->duration = duration;
    d.Decode(p);
    av_packet_free(&p);
}

std::unique_ptr<SubtitleDecoder> Track(SubtitleRenderer& r, AVCodecID codec)
{
    AVCodecParameters* p = avcodec_parameters_alloc();
    p->codec_type = AVMEDIA_TYPE_SUBTITLE;
    p->codec_id = codec;
    auto d = std::make_unique<SubtitleDecoder>(r, p, AVRational { 1, 1000 });
    avcodec_parameters_free(&p);
    return d;
}

void Text(SubtitleDecoder& d, const char* text, int64_t ms, int64_t duration)
{
    Feed(d, std::vector<uint8_t>(text, text + strlen(text)), ms, duration);
}

// A PGS display set: one opaque white box, or none to clear the screen.
std::vector<uint8_t> Pgs(int x, int y, int w, int h, bool forced)
{
    std::vector<uint8_t> out;
    const auto two = [](std::vector<uint8_t>& v, int n) { v.insert(v.end(), { uint8_t(n >> 8), uint8_t(n) }); };
    const auto segment = [&](int type, const std::vector<uint8_t>& body)
    {
        out.push_back(uint8_t(type));
        two(out, int(body.size()));
        out.insert(out.end(), body.begin(), body.end());
    };
    std::vector<uint8_t> pcs;
    two(pcs, 640);
    two(pcs, 360);
    pcs.insert(pcs.end(), { 0x10, 0, 0, 0x80, 0, 0, uint8_t(w ? 1 : 0) });
    if (w)
    {
        pcs.insert(pcs.end(), { 0, 0, 0, uint8_t(forced ? 0x40 : 0) });
        two(pcs, x);
        two(pcs, y);
    }
    segment(0x16, pcs);
    if (w)
    {
        segment(0x14, { 0, 0, 1, 235, 128, 128, 255 }); // palette: entry 1 white, opaque
        std::vector<uint8_t> rle;
        for (int row = 0; row < h; ++row)
            rle.insert(rle.end(), { 0, uint8_t(0xC0 | w >> 8), uint8_t(w), 1, 0, 0 });
        std::vector<uint8_t> ods { 0, 0, 0, 0xC0 };
        const int size = int(rle.size()) + 4;
        ods.push_back(0);
        two(ods, size);
        two(ods, w);
        two(ods, h);
        ods.insert(ods.end(), rle.begin(), rle.end());
        segment(0x15, ods);
    }
    segment(0x80, {});
    return out;
}

void Write(const std::filesystem::path& file, const std::string& bytes)
{
    std::ofstream(file, std::ios::binary) << bytes;
}

// A playlist or manifest under a video's name must not make FFmpeg open the file it names.
void OtherFiles(const std::filesystem::path& folder)
{
    // 0.1 s of silence: a second file that opens when a list is followed
    std::string wav("RIFF\0\0\0\0WAVEfmt \x10\0\0\0\x01\0\x01\0\x40\x1F\0\0\x80\x3E\0\0\x02\0\x10\0data\x40\x06\0\0", 44);
    wav.resize(44 + 1600);
    wav[4] = 0x64, wav[5] = 0x06;
    Write(folder / "second.wav", wav);
    const std::string name = (folder / "film.mp4").string();
    const char* const lists[] = {
        "ffconcat version 1.0\nfile second.wav\n",
        "#EXTM3U\n#EXT-X-TARGETDURATION:1\n#EXTINF:1,\nsecond.wav\n#EXT-X-ENDLIST\n",
        "<?xml version=\"1.0\"?><MPD xmlns=\"urn:mpeg:dash:schema:mpd:2011\" type=\"static\"><Period><AdaptationSet "
        "contentType=\"audio\"><Representation id=\"1\"><BaseURL>second.wav</BaseURL></Representation></AdaptationSet></Period></MPD>",
        "<?xml version=\"1.0\"?><CompositionPlaylist xmlns=\"http://www.smpte-ra.org/schemas/2067-3/2016\"/>",
    };
    for (const char* list : lists)
    {
        Write(folder / "film.mp4", list);
        bool refused = false;
        try
        {
            Demuxer opened(name);
        }
        catch (const std::exception&)
        {
            refused = true;
        }
        CHECK(refused);
    }
    // the second guard, for the demuxers that open through the context (concat does not: the format list stops that one)
    {
        AVFormatContext* format = avformat_alloc_context();
        const std::vector<std::string> files { name };
        OpenOnly(format, &files);
        AVIOContext* io = nullptr;
        AVDictionary* options = nullptr;
        CHECK(format->io_open(format, &io, (folder / "second.wav").string().c_str(), AVIO_FLAG_READ, &options) < 0 && !io);
        CHECK(format->io_open(format, &io, name.c_str(), AVIO_FLAG_READ, &options) >= 0);
        avio_closep(&io);
        av_dict_free(&options);
        avformat_free_context(format);
    }
    Demuxer plain((folder / "second.wav").string()); // a single file still opens
    CHECK(plain.Selected(Kind::Audio) == 0);

    std::string title = "a";
    for (int i = 0; i < 300; ++i)
        title += "\xC3\xA9";
    Write(folder / "names.txt", ";FFMETADATA1\n[CHAPTER]\nTIMEBASE=1/1\nSTART=0\nEND=1\ntitle=" + title + "\n");
    Demuxer named((folder / "names.txt").string());
    CHECK(named.Chapters().size() == 1 && named.Chapters()[0].title == title.substr(0, 1 + 199 * 2));
}

void Checks()
{
    SubtitleRenderer renderer;
    SubtitleOptions look;
    {
        auto d = Track(renderer, AV_CODEC_ID_SUBRIP);
        Text(*d, "Hello there", 1000, 2000);
        CHECK(Take(renderer, *d, 0.5).place.width == 0);
        const Picture first = Take(renderer, *d, 1.5);
        CHECK(first.place.width > 0 && first.place.y > 180);
        CHECK(!renderer.Render(d.get(), 1.6, 640, 360, { 0, 0, 640, 360 }).changed);
        CHECK(Take(renderer, *d, 3.5).place.width == 0);
        // After a seek the same packets come again, FFmpeg counting from 0 again: once on screen, not twice
        d->Reset();
        Text(*d, "Hello there", 1000, 2000);
        CHECK(Take(renderer, *d, 1.5) == first);
        // A second event at the same time stacks above; it is not mistaken for the first
        Text(*d, "General", 1200, 2000);
        CHECK(Take(renderer, *d, 1.5).place.height > first.place.height * 3 / 2);

        look.delay = 1;
        renderer.SetOptions(look);
        CHECK(Take(renderer, *d, 1.5).place.width == 0);
        CHECK(Take(renderer, *d, 2.1) == first);
        look.delay = 0;

        look.scale = 2;
        renderer.SetOptions(look);
        CHECK(Take(renderer, *d, 1.1).place.height > first.place.height * 3 / 2);
        look.scale = 1;
        look.raise = 50;
        renderer.SetOptions(look);
        CHECK(Take(renderer, *d, 1.1).place.y < first.place.y - 100);
        look.raise = 0;
        renderer.SetOptions(look);

        // 640x200 picture with bars of 80 above and below
        const SubtitleRect film { 0, 80, 640, 200 };
        const Picture inBars = Take(renderer, *d, 1.1, film);
        CHECK(inBars.place.y + inBars.place.height > 300);
        look.inBars = false;
        renderer.SetOptions(look);
        const Picture inside = Take(renderer, *d, 1.1, film);
        CHECK(inside.place.width > 0 && inside.place.y >= 80 && inside.place.y + inside.place.height <= 280);
        look.inBars = true;
        renderer.SetOptions(look);
        CHECK(renderer.Render(nullptr, 1.1, 640, 360, film).place.width == 0);

        // an overlay outlives the renderers: their numbers must not meet
        SubtitleRenderer other;
        auto second = Track(other, AV_CODEC_ID_SUBRIP);
        Text(*second, "Something else", 1000, 2000);
        const uint64_t mine = renderer.Render(d.get(), 1.1, 640, 360, film).version;
        CHECK(other.Render(second.get(), 1.1, 640, 360, film).version != mine);
    }
    {
        auto d = Track(renderer, AV_CODEC_ID_HDMV_PGS_SUBTITLE);
        Feed(*d, Pgs(100, 300, 200, 20, false), 1000, 0);
        Feed(*d, Pgs(0, 0, 0, 0, false), 2000, 0);
        Feed(*d, Pgs(50, 20, 40, 10, true), 3000, 0);
        CHECK(Take(renderer, *d, 0.9).place.width == 0);
        CHECK((Take(renderer, *d, 1.5).place == SubtitleRect { 100, 300, 200, 20 }));
        CHECK(Take(renderer, *d, 2.5).place.width == 0);
        CHECK((Take(renderer, *d, 60).place == SubtitleRect { 50, 20, 40, 10 })); // until the next one
        look.forcedOnly = true;
        renderer.SetOptions(look);
        CHECK(Take(renderer, *d, 1.5).place.width == 0);
        CHECK(Take(renderer, *d, 3.5).place.width == 40);
        look.forcedOnly = false;
        renderer.SetOptions(look);
        // twice the output: twice the size; half transparent stays premultiplied
        const SubtitlePicture& big = renderer.Render(d.get(), 1.5, 1280, 720, { 0, 0, 1280, 720 });
        CHECK((big.place == SubtitleRect { 200, 600, 400, 40 }));
        CHECK(big.pixels[0] == big.pixels[3] && big.pixels[3] == 255);
        d->Reset();
        CHECK(Take(renderer, *d, 1.5).place.width == 0);
        d->Decode(nullptr);
        Feed(*d, { 0x16, 0xFF, 0xFF, 1, 2 }, 5000, 0); // damaged: skipped
    }
    {
        const std::filesystem::path folder = std::filesystem::temp_directory_path() / "f5subs_test";
        std::filesystem::create_directories(folder);
        const std::string head = "1\n00:00:01,000 --> 00:00:03,000\n";
        Write(folder / "film.en.srt", head + "Caf\xC3\xA9 \xC3\xA0 No\xC3\xABl\n");
        Write(folder / "film.srt", head + "Caf\xE9 \xE0 No\xEBl\n"); // Windows-1252
        const char16_t wide[] = u"\uFEFF1\n00:00:01,000 --> 00:00:03,000\nCaf\u00E9 \u00E0 No\u00EBl\n";
        Write(folder / "film.u16.srt", std::string(reinterpret_cast<const char*>(wide), sizeof(wide) - 2));
        Write(folder / "filmx.srt", head);
        Write(folder / "film.txt", head);
        const auto found = SubtitleDecoder::FindBeside(folder / "film.mkv");
        CHECK(found.size() == 3);
        std::vector<Picture> pictures;
        for (const auto& file : found)
            pictures.push_back(Take(renderer, *SubtitleDecoder::Open(renderer, file), 2));
        CHECK(pictures.size() == 3 && pictures[0].place.width > 0 && pictures[1] == pictures[0] && pictures[2] == pictures[0]);
        // a file was read whole: a seek takes nothing away (pictures: VobSub, by tests/subs_test.py)
        const auto kept = SubtitleDecoder::Open(renderer, folder / "film.srt");
        kept->Reset();
        CHECK(Take(renderer, *kept, 2) == pictures[0]);
        // the video's first timestamp is not 0
        const auto late = SubtitleDecoder::Open(renderer, folder / "film.srt", 10);
        CHECK(Take(renderer, *late, 2).place.width == 0 && Take(renderer, *late, 12).place.width > 0);
        // a name that is not valid UTF-16 is only another file
        Write(folder / L"film.a\xD800", head);
        CHECK(SubtitleDecoder::FindBeside(folder / "film.mkv").size() == 3);

        std::string many = "[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n";
        for (int i = 0; i <= 200000; ++i)
            many += "Dialogue: 0,0:00:01.00,0:00:02.00,Default,,0,0,0,,x\n";
        Write(folder / "many.ass", many);
        bool refused = false;
        try
        {
            SubtitleDecoder::Open(renderer, folder / "many.ass");
        }
        catch (const std::exception&)
        {
            refused = true;
        }
        CHECK(refused);

        OtherFiles(folder);
        std::error_code error;
        std::filesystem::remove_all(folder, error);
    }
}
} // namespace

int main(int argc, char** argv)
{
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    av_log_set_level(AV_LOG_ERROR);
    try
    {
        if (argc < 2)
        {
            av_log_set_level(AV_LOG_QUIET);
            Checks();
            return Report("subs_test");
        }
        const std::string command = argv[1];
        Options o;
        int i = 2;
        if (argc > i && strncmp(argv[i], "--", 2))
            o.media = argv[i++];
        if (o.media == "-") // only --sub
            o.media.clear();
        if (o.media == "-") // only --sub
            o.media.clear();
        if (command == "render" && argc > i)
            o.prefix = argv[i++];
        for (; i < argc; ++i)
        {
            const std::string a = argv[i];
            const auto next = [&] { return i + 1 < argc ? argv[++i] : ""; };
            if (a == "--sub") o.sub = next();
            else if (a == "--track") o.track = atoi(next());
            else if (a == "--out") sscanf_s(next(), "%dx%d", &o.width, &o.height);
            else if (a == "--video") sscanf_s(next(), "%d,%d,%d,%d", &o.video.x, &o.video.y, &o.video.width, &o.video.height);
            else if (a == "--size") o.look.scale = atof(next());
            else if (a == "--back") o.back = atoi(next());
            else if (a == "--delay") o.look.delay = atof(next());
            else if (a == "--raise") o.look.raise = atof(next());
            else if (a == "--font") o.look.font = next();
            else if (a == "--flight") o.flight = true;
            else if (a == "--nobars") o.look.inBars = false;
            else if (a == "--forced") o.look.forcedOnly = true;
            else if (a == "--seek") o.seek = atof(next());
            else if (a == "--preroll") o.preroll = atof(next());
            else if (a == "--codepage") o.codepage = unsigned(atoi(next()));
            else if (a == "--from") o.from = atof(next());
            else if (a == "--to") o.to = atof(next());
            else o.times.push_back(atof(a.c_str()));
        }
        if (!o.video.width)
            o.video = { 0, 0, o.width, o.height };
        return Render(o, command == "bench");
    }
    catch (const std::exception& e)
    {
        printf("error: %s\n", e.what());
        return 1;
    }
}
