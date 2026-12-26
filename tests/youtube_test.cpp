// src/youtube. Without arguments: everything that needs no network (files in %TEMP%\ytaddon-test).
//   youtube_test net <folder>           the real Install into <folder>, a real cancel, an id that does not exist
//   youtube_test resolve <folder> <id>  title, qualities and time of one video; no addresses
#include "check.h"
#include "youtube/Internal.h"

#include <chrono>
#include <fstream>
#include <map>
#include <thread>

namespace fs = std::filesystem;
using namespace youtube;

namespace
{
double Seconds(std::chrono::steady_clock::time_point from)
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count();
}

// What the call threw; "": nothing
template <class F> std::string Thrown(F&& f)
{
    try
    {
        f();
    }
    catch (const std::exception& e)
    {
        return e.what();
    }
    return {};
}
bool Has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

void WriteText(const fs::path& file, const std::string& text) { std::ofstream(file, std::ios::binary) << text; }
std::string ReadText(const fs::path& file)
{
    std::ifstream in(file, std::ios::binary);
    return { std::istreambuf_iterator<char>(in), {} };
}

// --- links

void Links()
{
    const std::string id = "dQw4w9WgXcQ";
    for (const char* good : { "https://www.youtube.com/watch?v=dQw4w9WgXcQ", "https://youtube.com/watch?v=dQw4w9WgXcQ",
                              "http://m.youtube.com/watch?v=dQw4w9WgXcQ", "music.youtube.com/watch?v=dQw4w9WgXcQ&si=x",
                              "www.youtube.com/watch?feature=share&v=dQw4w9WgXcQ#t=3", "  https://youtu.be/dQw4w9WgXcQ \r\n",
                              "https://youtu.be/dQw4w9WgXcQ?list=RDdQw4w9WgXcQ", "https://youtu.be/dQw4w9WgXcQ?si=abc&t=10",
                              "https://www.youtube.com/shorts/dQw4w9WgXcQ", "https://www.youtube.com/embed/dQw4w9WgXcQ?start=3",
                              "https://www.youtube.com/live/dQw4w9WgXcQ/", "https://www.youtube-nocookie.com/embed/dQw4w9WgXcQ",
                              "HTTPS://WWW.YouTube.com/watch?v=dQw4w9WgXcQ&calc", "youtu.be/dQw4w9WgXcQ" })
    {
        const auto got = VideoId(good);
        if (got != id)
            printf("  refused: %s\n", good);
        CHECK(got == id);
    }
    const std::string overlong = "https://youtu.be/dQw4w9WgXcQ?x=" + std::string(3000, 'a');
    for (const std::string bad :
         { "https://youtube.com.evil.com/watch?v=dQw4w9WgXcQ", "https://evil.com/youtube.com/watch?v=dQw4w9WgXcQ",
           "https://evil.com/?u=https://youtu.be/dQw4w9WgXcQ", "https://evilyoutube.com/watch?v=dQw4w9WgXcQ",
           "https://youtube.com@evil.com/watch?v=dQw4w9WgXcQ", "https://evil.com@youtube.com/watch?v=dQw4w9WgXcQ",
           "https://youtube.com:8443/watch?v=dQw4w9WgXcQ", "https://evil.com#@youtube.com/watch?v=dQw4w9WgXcQ",
           "https://evil.com\\@youtube.com/watch?v=dQw4w9WgXcQ", "ftp://youtube.com/watch?v=dQw4w9WgXcQ",
           "https://youtube.com/watch?v=dQw4w9WgXcQ\"", "\"https://youtu.be/dQw4w9WgXcQ\"", "https://youtu.be/dQw4w9WgXcQ&calc",
           "https://youtu.be/dQw4w9WgXcQ & calc", "https://youtu.be/dQw4\nw9WgXcQ", "https://youtube.com/watch?v=&calc",
           "https://youtube.com/watch?v=dQw4w9WgXc", "https://youtube.com/watch?v=dQw4w9WgXcQQ", "https://youtu.be/dQw4w9WgXc",
           "https://youtu.be/dQw4w9WgXcQQ", "https://youtu.be/dQw4w9WgXc.", "https://youtube.com/playlist?list=dQw4w9WgXcQ",
           "https://youtube.com/embed/videoseries?list=x", "https://youtube.com/channel/dQw4w9WgXcQ", "youtube.com", "",
           "   ", "dQw4w9WgXcQ", "C:\\film.mp4", overlong.c_str() })
    {
        if (VideoId(bad))
            printf("  accepted: %s\n", bad.substr(0, 100).c_str());
        CHECK(!VideoId(bad));
    }
    CHECK(WatchLink(id) == "https://www.youtube.com/watch?v=dQw4w9WgXcQ");

    for (const char* good : { "https://rr1---sn-abc.googlevideo.com/videoplayback?a=1&b=%2F", "https://x.googlevideo.com:443/v",
                              "https://X.GoogleVideo.com/v" })
        CHECK(StreamUrl(good));
    for (const char* bad :
         { "http://x.googlevideo.com/v", "https://x.googlevideo.com:8443/v", "https://user@x.googlevideo.com/v",
           "https://x.googlevideo.com@evil.com/v", "https://googlevideo.com.evil.com/v", "https://evilgooglevideo.com/v",
           "https://googlevideo.com/v", "https://.googlevideo.com/v", "https://x..googlevideo.com/v",
           "https://evil.com/x.googlevideo.com/v", "https://evil.com?.googlevideo.com/v", "https://evil.com\\.googlevideo.com/v",
           "https://x.googlevideo.com", "file:///C:/x.googlevideo.com/v", "https://x.googlevideo.com/v\r\nHost: evil.com",
           "https://x.googlevideo.com/a b", "HTTPS://x.googlevideo.com/v", "" })
    {
        if (StreamUrl(bad))
            printf("  accepted: %s\n", bad);
        CHECK(!StreamUrl(bad));
    }
}

// --- yt-dlp's answer. A fixture made by hand; the addresses are invented

std::string Format(const std::string& id, const std::string& vcodec, const std::string& acodec, int height, double fps,
                   double tbr, const std::string& more = "", const std::string& url = "", const std::string& protocol = "https")
{
    return "{\"format_id\":\"" + id + "\",\"vcodec\":\"" + vcodec + "\",\"acodec\":\"" + acodec +
           "\",\"height\":" + std::to_string(height) + ",\"width\":" + std::to_string(height * 16 / 9) +
           ",\"fps\":" + std::to_string(fps) + ",\"tbr\":" + std::to_string(tbr) + ",\"protocol\":\"" + protocol +
           "\",\"url\":\"" + (url.empty() ? "https://test.googlevideo.com/" + id : url) +
           "\",\"http_headers\":{\"User-Agent\":\"Agent/1\",\"Cookie\":\"no\"}" + more + "}";
}

std::string Json(const std::string& formats, const std::string& more = "")
{
    return "{\"id\":\"dQw4w9WgXcQ\",\"title\":\"A \\ufe0f\\u0007\\u202eti\\ntle \\ud55c\",\"duration\":266,\"live_status\":\"not_live\"" +
           more + ",\"formats\":[" + formats + "]}";
}

void Pages()
{
    const std::string clip = "https://clips.twitch.tv/ColorfulNimbleVanillaItsBoshyTime-ucwa1Fc9gzVBWg5L", recording = "https://www.twitch.tv/videos/2604728354";
    const std::string channel = "https://www.youtube.com/channel/UCSJ4gkVC6NrvII8umztf0Ow/live";
    for (const auto& [given, page] : std::vector<std::pair<std::string, std::string>> {
             { "youtu.be/dQw4w9WgXcQ", "https://www.youtube.com/watch?v=dQw4w9WgXcQ" },
             { "https://www.youtube.com/live/dQw4w9WgXcQ?si=x", "https://www.youtube.com/watch?v=dQw4w9WgXcQ" },
             { " https://youtube.com/@Lofi.Girl-x/live/\n", "https://www.youtube.com/@Lofi.Girl-x/live" },
             { channel + "?a=b", channel },
             { "https://www.twitch.tv/BobRoss?referrer=raid", "https://www.twitch.tv/bobross" },
             { "m.twitch.tv/a_1/", "https://www.twitch.tv/a_1" },
             { "https://www.twitch.tv/videos/2604728354?t=1h2m", recording },
             { "https://www.twitch.tv/bobross/video/2604728354", recording },
             { "https://www.twitch.tv/bobross/clip/ColorfulNimbleVanillaItsBoshyTime-ucwa1Fc9gzVBWg5L?filter=clips", clip },
             { clip, clip } })
    {
        const auto got = PageLink(given);
        if (got != page)
            printf("  %s -> %s\n", given.c_str(), got ? got->c_str() : "nothing");
        CHECK(got == page && PageLink(page) == page);
        CHECK(std::string(Service(page)) == (page.find("twitch") == std::string::npos ? "YouTube" : "Twitch"));
    }
    for (const char* bad : { "https://twitch.tv", "https://www.twitch.tv/directory", "https://www.twitch.tv/Settings", "https://www.twitch.tv/bobross/videos",
                             "https://www.twitch.tv/videos/12x", "https://www.twitch.tv/videos/", "https://www.twitch.tv/a%2fb", "https://www.twitch.tv/../x",
                             "https://www.twitch.tv.evil.org/bobross", "https://eviltwitch.tv/bobross", "https://user@www.twitch.tv/bobross",
                             "https://www.twitch.tv:81/bobross", "https://clips.twitch.tv/", "https://clips.twitch.tv/a/b", "https://player.twitch.tv/?channel=x",
                             "https://www.youtube.com/@name", "https://www.youtube.com/@a%20b/live", "https://www.youtube.com/channel/UCx/live",
                             "https://www.youtube.com/@name/live/x", "bobross", "--exec" })
    {
        if (PageLink(bad))
            printf("  taken: %s\n", bad);
        CHECK(!PageLink(bad));
    }
    const std::string host = "https://x.playlist.ttvnw.net/a.m3u8";
    CHECK(StreamUrl(host, true) && !StreamUrl(host) && StreamUrl("https://d1.cloudfront.net/a", true) && !StreamUrl("https://x.googlevideo.com/a", true));
    CHECK(!StreamUrl("http://x.playlist.ttvnw.net/a.m3u8", true) && !StreamUrl("https://ttvnw.net.evil.org/a", true));
}

// What yt-dlp 2026.12.12 gave for real streams, shortened
void Live()
{
    const auto f = [](const char* id, const char* protocol, const char* codecs, const char* size, const std::string& host)
    {
        return std::string("{\"format_id\":\"") + id + "\",\"protocol\":\"" + protocol + "\"," + codecs + "," + size + ",\"tbr\":" + (strstr(id, "source") ? "2300" : "2373") +
               ",\"dynamic_range\":\"SDR\",\"url\":\"https://" + host + "/" + id + "\",\"http_headers\":{\"User-Agent\":\"agent\"}}";
    };
    const char* both = "\"vcodec\":\"avc1.640028\",\"acodec\":\"mp4a.40.2\"";
    const char* silent = "\"vcodec\":\"avc1.640028\",\"acodec\":\"none\"";
    const char* hd = "\"width\":1920,\"height\":1080,\"fps\":30.0";
    const std::string google = "manifest.googlevideo.com", twitch = "aps11.playlist.ttvnw.net", cloud = "d1m7jfoe9zdc1j.cloudfront.net";

    const std::string onAir = "{\"title\":\"t (live) 2026-12-26 15:00\",\"duration\":null,\"is_live\":true,\"live_status\":\"is_live\",\"formats\":[";
    Video v = ParseVideo(onAir + f("270", "m3u8_native", silent, hd, google) + "," + f("96", "m3u8_native", both, hd, google) + "," +
                             f("95", "m3u8_native", both, "\"width\":1280,\"height\":720,\"fps\":30.0", "evil.org") + "]}",
                         "https://www.youtube.com/@LofiGirl/live", {});
    CHECK(v.live && v.duration == 0 && v.qualities.size() == 1);
    CHECK(v.qualities[0].source.video == "https://" + google + "/96" && v.qualities[0].source.sound.empty());
    CHECK(v.qualities[0].source.live && v.qualities[0].source.playlist && v.qualities[0].source.network && v.qualities[0].source.fps == 30);

    const char* p720 = "\"width\":1280,\"height\":720,\"fps\":30.0";
    v = ParseVideo(onAir + f("audio_only", "m3u8_native", "\"vcodec\":\"none\",\"acodec\":\"mp4a.40.2\"", "\"height\":null", twitch) + "," +
                       f("720p__source_", "m3u8_native", both, p720, twitch) + "," + f("720p", "m3u8_native", both, p720, twitch) + "]}",
                   "https://www.twitch.tv/bobross", {});
    CHECK(v.live && v.title == "t" && v.qualities.size() == 1 && v.qualities[0].height == 720);

    const std::string over = "{\"title\":\"t\",\"duration\":7556,\"is_live\":false,\"live_status\":\"was_live\",\"formats\":[";
    v = ParseVideo(over + f("sb0", "mhtml", "\"vcodec\":\"none\",\"acodec\":\"none\"", p720, cloud) + "," + f("1080p", "m3u8_native", both, hd, cloud) + "]}",
                   "https://www.twitch.tv/videos/2604728354", {});
    CHECK(!v.live && v.duration == 7556 && v.qualities.size() == 1 && v.qualities[0].source.playlist && !v.qualities[0].source.live &&
          v.qualities[0].source.duration == 7556);

    v = ParseVideo("{\"title\":\"t (live) 2026-12-26 15:00\",\"duration\":900,\"is_live\":true,\"live_status\":\"is_live\",\"formats\":[" + f("1080p", "m3u8_native", both, hd, cloud) + "]}",
                   "https://www.twitch.tv/videos/2604728354", {});
    CHECK(!v.live && v.title == "t" && v.duration == 900 && !v.qualities[0].source.live); // still being recorded

    const char* unknown = "\"vcodec\":null,\"acodec\":null";
    v = ParseVideo("{\"title\":\"t\",\"duration\":42,\"formats\":[" + f("720", "https", unknown, "\"width\":null,\"height\":720,\"fps\":0.0", cloud) + "," +
                       f("portrait-1080", "https", unknown, "\"height\":1080,\"fps\":0.0", cloud) + "]}",
                   "https://clips.twitch.tv/AggressiveResourcefulGoblin", {});
    CHECK(v.qualities.size() == 1 && v.qualities[0].width == 1280 && !v.qualities[0].source.playlist && v.duration == 42);

    // an ordinary YouTube video still has no use for playlists
    CHECK(Has(Thrown([&] { ParseVideo(over + f("96", "m3u8_native", both, hd, google) + "]}", "https://www.youtube.com/watch?v=dQw4w9WgXcQ", {}); }), "no streams"));
    CHECK(ErrorSentence("ERROR: [twitch:stream] monstercat: The channel is not currently live", true) == "This channel is not live right now.");
    CHECK(ErrorSentence("ERROR: [twitch:vod] 1: Video 1 does not exist", true) == "This video is not available. It may have been removed.");
    CHECK(Has(ErrorSentence("ERROR: x: timed out", true), "No connection to Twitch"));
}

void Parse()
{
    const std::string sdr = ",\"dynamic_range\":\"SDR\"";
    const auto V = [&](const std::string& id, const std::string& codec, int height, double fps, double tbr)
    { return Format(id, codec, "none", height, fps, tbr, sdr); };
    const auto A = [](const std::string& id, const std::string& codec, double abr, int language)
    {
        return Format(id, "none", codec, 0, 0, abr,
                      ",\"abr\":" + std::to_string(abr) + ",\"language_preference\":" + std::to_string(language));
    };
    const std::string formats =
        V("av1-2160", "av01.0.12M.08", 2160, 24, 5700) + "," + V("vp9-2160", "vp9", 2160, 24, 12000) + "," +
        V("av1-1080", "av01.0.08M.08", 1080, 30, 1300) + "," + V("vp9-1080", "vp9", 1080, 30, 1500) + "," +
        V("avc-1080", "avc1.640028", 1080, 30, 1900) + "," + V("av1-120", "av01.0.12M.08", 1440, 120, 9000) + "," +
        V("vp9-720-60", "vp09.00.40.08", 720, 60, 900) + "," + V("avc-720-30", "avc1.4D401F", 720, 30, 800) + "," +
        Format("hdr", "vp09.02.51.10", "none", 4320, 30, 1, ",\"dynamic_range\":\"HDR10\"") + "," +
        Format("m3u8", "vp9", "none", 1440, 30, 1, sdr, "", "m3u8_native") + "," +
        Format("evil", "vp9", "none", 480, 30, 1, sdr, "https://test.googlevideo.com.evil.com/x") + "," +
        Format("muxed", "avc1.42001E", "mp4a.40.2", 360, 24, 600, sdr) + "," + A("139", "mp4a.40.5", 48, 10) + "," +
        A("251", "opus", 128, 10) + "," + A("250", "opus", 66, 10) + "," + A("251-drc", "opus", 200, 10) + "," +
        A("251-dub", "opus", 300, -1) + "," + A("140", "mp4a.40.2", 129, 10);

    const auto names = [](const Video& v)
    {
        std::string s;
        for (const Quality& q : v.qualities)
            s += q.source.video.substr(q.source.video.rfind('/') + 1) + " ";
        return s;
    };
    const Video both = ParseVideo(Json(formats), "dQw4w9WgXcQ", { true, true });
    CHECK(names(both) == "av1-2160 av1-1080 vp9-720-60 ");
    const Video vp9 = ParseVideo(Json(formats), "dQw4w9WgXcQ", { false, true });
    CHECK(names(vp9) == "vp9-2160 vp9-1080 vp9-720-60 ");
    const Video none = ParseVideo(Json(formats), "dQw4w9WgXcQ", {});
    CHECK(names(none) == "av1-2160 avc-1080 vp9-720-60 "); // 2160: no H.264, the fewer bits
    CHECK(both.title == "A title \xed\x95\x9c");
    CHECK(both.duration == 266);
    CHECK(!both.qualities.empty());
    for (const Quality& q : both.qualities)
    {
        CHECK(q.source.sound == "https://test.googlevideo.com/251");
        CHECK(q.source.network && q.source.userAgent == "Agent/1" && q.source.duration == 266);
    }
    if (both.qualities.size() == 3)
        CHECK(both.qualities[1].codec == "AV1" && both.qualities[1].height == 1080 && both.qualities[1].width == 1920 &&
              both.qualities[1].fps == 30);
    // the latest time any usable stream starts to answer
    double latest = -1;
    ParseVideo(Json(V("v", "vp9", 720, 30, 1) + "," + Format("251", "none", "opus", 0, 0, 1, ",\"available_at\":1800000005") +
                    "," + Format("w", "vp9", "none", 480, 30, 1, ",\"available_at\":1800000002")),
               "dQw4w9WgXcQ", {}, &latest);
    CHECK(latest == 1800000005);
    const auto now = []
    { return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(); };
    std::atomic<bool> stop = false;
    auto from = std::chrono::steady_clock::now();
    WaitUntil(0, stop);
    WaitUntil(now() - 100, stop);
    CHECK(Seconds(from) < 0.2);
    from = std::chrono::steady_clock::now();
    WaitUntil(now() + 0.5, stop);
    printf("  wait for a stream 0.5 s away (+1): %.2f s\n", Seconds(from));
    CHECK(Seconds(from) > 1.4 && Seconds(from) < 1.8);
    std::thread later([&] { Sleep(200), stop = true; });
    from = std::chrono::steady_clock::now();
    CHECK(Thrown([&] { WaitUntil(now() + 1000, stop); }) == "cancelled");
    CHECK(Seconds(from) < 1.0);
    later.join();
    // no opus: AAC
    const Video aac = ParseVideo(Json(V("v", "vp9", 720, 30, 1) + "," + A("139", "mp4a.40.5", 48, -1) + "," +
                                      A("140", "mp4a.40.2", 129, -1)),
                                 "dQw4w9WgXcQ", {});
    CHECK(aac.qualities.size() == 1 && aac.qualities[0].source.sound == "https://test.googlevideo.com/140");

    CHECK(Choose(both.qualities, 1440) == 1);
    CHECK(Choose(both.qualities, 2160) == 0);
    CHECK(Choose(both.qualities, 1080) == 1);
    CHECK(Choose(both.qualities, 480) == 0); // nothing small enough: the highest
    CHECK(Choose({}, 1080) == -1);
    std::vector<Quality> fast(2);
    fast[0].height = 1080, fast[0].fps = 120, fast[1].height = 720, fast[1].fps = 30;
    CHECK(Choose(fast, 1080) == 1);

    // a long title is cut between characters
    std::string longTitle;
    for (int i = 0; i < 300; ++i)
        longTitle += "\\ud83d\\ude00";
    const std::string v1 = V("v", "vp9", 720, 30, 1) + "," + A("251", "opus", 100, 10);
    CHECK(ParseVideo("{\"title\":\"" + longTitle + "\",\"formats\":[" + v1 + "]}", "x", {}).title.size() == 200 * 4);
    // an agent that could split a header, or is too long, is left out
    for (const std::string agent : { std::string("a\\r\\nHost: evil"), std::string(301, 'a') })
    {
        std::string f = v1;
        for (size_t at; (at = f.find("Agent/1")) != std::string::npos;)
            f.replace(at, 7, agent);
        CHECK(ParseVideo(Json(f), "x", {}).qualities[0].source.userAgent.empty());
    }

    const auto error = [](const std::string& json) { return Thrown([&] { ParseVideo(json, "dQw4w9WgXcQ", {}); }); };
    const std::string good = Json(formats);
    CHECK(error(good).empty());
    // good in every other way, only nested deeper than any real answer
    CHECK(error(Json(formats, ",\"x\":" + std::string(20, '[') + std::string(20, ']'))).empty());
    CHECK(Has(error(Json(formats, ",\"x\":" + std::string(40, '[') + std::string(40, ']'))), "could not be read"));
    CHECK(Has(error(""), "could not be read"));
    CHECK(Has(error(good.substr(0, good.size() / 2)), "could not be read"));
    CHECK(Has(error("[1,2]"), "could not be read"));
    CHECK(Has(error(std::string(2000000, '[')), "could not be read"));
    CHECK(Has(error("{\"a\":" + std::string(100000, '[') + std::string(100000, ']') + "}"), "could not be read"));
    CHECK(Has(error(good + std::string(9u << 20, ' ')), "could not be read"));
    CHECK(Has(error("{\"formats\":\"none\"}"), "no streams"));
    CHECK(Has(error("{\"formats\":[1,null,\"x\",[],{}]}"), "no streams"));
    CHECK(Has(error("{\"formats\":[{\"url\":5,\"protocol\":[],\"height\":\"tall\",\"http_headers\":[]}]}"), "no streams"));
    CHECK(Has(error(Json(V("v", "vp9", 720, 30, 1))), "no streams")); // no sound
    CHECK(Has(error(Json(A("251", "opus", 1, 1))), "no streams"));
    CHECK(Has(error(Json(Format("v", "vp9", "none", 2000000000, 30, 1) + "," + A("251", "opus", 1, 1))), "no streams"));
    CHECK(error("{\"title\":7,\"duration\":\"x\",\"is_live\":\"yes\",\"formats\":[" + v1 + "]}").empty());
    CHECK(Has(error("{\"live_status\":\"is_live\",\"formats\":[]}"), "no streams"));
    CHECK(Has(error("{\"live_status\":\"is_upcoming\"}"), "not started"));

    const auto says = [](const char* stderrLine, const char* part)
    {
        const std::string s = ErrorSentence(std::string("WARNING: timed out, private video\n") + stderrLine + "\n");
        if (!Has(s, part))
            printf("  %s -> %s\n", stderrLine, s.c_str());
        CHECK(Has(s, part));
        CHECK(!Has(s, "http") && !Has(s, "googlevideo"));
    };
    says("ERROR: [youtube] x: Private video. Sign in if you've been granted access", "private");
    says("ERROR: [youtube] x: Sign in to confirm your age. This video may be inappropriate", "age-restricted");
    says("ERROR: [youtube] x: Sign in to confirm you're not a bot", "sign-in from this connection");
    says("ERROR: [youtube] x: Video unavailable. The uploader has not made this video available in your country", "country");
    says("ERROR: [youtube] x: Video unavailable. This video has been removed by the uploader", "removed");
    says("ERROR: [youtube] x: This video is not available", "removed");
    says("ERROR: [youtube] x: This live event will begin in 3 hours.", "not started");
    says("ERROR: [youtube] x: Unable to download API page: [Errno 11001] getaddrinfo failed", "No connection");
    says("ERROR: [youtube] x: Requested format is not available", "out of date");
    says("ERROR: unable to read https://test.googlevideo.com/x", "out of date");
}

// --- child processes: this program plays the child

void Spawn(const std::wstring& arguments, const fs::path& pidFile)
{
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring line = L"\"" + std::wstring(self) + L"\" " + arguments;
    STARTUPINFOW start { sizeof(start) };
    PROCESS_INFORMATION process {};
    // takes the pipes with it, as a real helper would
    if (CreateProcessW(self, line.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &start, &process))
        std::ofstream(pidFile) << process.dwProcessId;
}

int Child(int argc, wchar_t** argv)
{
    const std::wstring mode = argv[2];
    if (mode == L"echo")
    {
        for (int i = 3; i < argc; ++i)
            printf("[%ls]\n", argv[i]);
        for (wchar_t** e = _wenviron; *e; ++e)
            printf("env %ls\n", *e);
        return 7;
    }
    if (mode == L"grand" || mode == L"leave")
    {
        Spawn(L"child sleep", argv[3]);
        if (mode == L"grand")
            Sleep(60000);
        return 0;
    }
    const std::string block(65536, 'x');
    if (mode == L"flood")
        for (;;)
            fwrite(block.data(), 1, block.size(), stdout);
    if (mode == L"errors")
    {
        for (int i = 0; i < 300; ++i)
            fwrite(block.data(), 1, block.size(), stderr);
        fprintf(stderr, "\nERROR: the end\n");
        printf("done");
        return 0;
    }
    Sleep(60000); // sleep
    return 0;
}

bool Gone(const fs::path& pidFile)
{
    const DWORD pid = strtoul(ReadText(pidFile).c_str(), nullptr, 10);
    if (!pid)
        return false; // never started: not a proof
    const HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!h)
        return true;
    const bool gone = WaitForSingleObject(h, 500) == WAIT_OBJECT_0;
    CloseHandle(h);
    return gone;
}

void Processes(const fs::path& work)
{
    {
        const fs::path tmp = work / L"leftovers" / L"tmp";
        fs::create_directories(tmp / L"old");
        fs::create_directories(tmp / L"new");
        WriteText(tmp / L"old" / L"a", "a");
        fs::last_write_time(tmp / L"old", fs::file_time_type::clock::now() - std::chrono::hours(25));
        const youtube::TempDir one(work / L"leftovers");
        CHECK(!fs::exists(tmp / L"old") && fs::exists(tmp / L"new") && fs::exists(one.path));
    }
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::atomic<bool> cancel = false;
    const auto run = [&](std::vector<std::wstring> args, DWORD limit, size_t maxOut)
    {
        args.insert(args.begin(), L"child");
        return Run(self, args, work, work, limit, maxOut, cancel);
    };

    const RunResult echo = run({ L"echo", L"a b", L"q\"uote", L"end\\", L"a\\\\\"b", L"", L"&calc", L"%PATH%" }, 10000, 1 << 20);
    CHECK(echo.code == 7);
    CHECK(Has(echo.out, "[a b]\r\n[q\"uote]\r\n[end\\]\r\n[a\\\\\"b]\r\n[]\r\n[&calc]\r\n[%PATH%]\r\n"));
    size_t variables = 0;
    for (size_t at = 0; (at = echo.out.find("\nenv ", at)) != std::string::npos; ++at)
        if (echo.out[at + 5] != '=') // Windows' own per-drive entries
            ++variables;
    CHECK(variables == 3);
    CHECK(Has(echo.out, "env TEMP=") && Has(echo.out, "env PATH=") && Has(echo.out, "env SystemRoot="));

    const fs::path pid = work / L"pid.txt";
    auto from = std::chrono::steady_clock::now();
    CHECK(Has(Thrown([&] { run({ L"grand", pid.wstring() }, 1500, 1 << 20); }), "too long"));
    double took = Seconds(from);
    printf("  time limit 1.5 s: %.2f s\n", took);
    CHECK(took >= 1.4 && took < 2.5);
    CHECK(Gone(pid));

    fs::remove(pid);
    std::thread later([&] { Sleep(700), cancel = true; });
    from = std::chrono::steady_clock::now();
    bool cancelled = false;
    try
    {
        run({ L"grand", pid.wstring() }, 30000, 1 << 20);
    }
    catch (const Cancelled&)
    {
        cancelled = true;
    }
    took = Seconds(from) - 0.7;
    later.join();
    cancel = false;
    printf("  cancel: %.3f s after it was set\n", took);
    CHECK(cancelled && took < 1.0);
    CHECK(Gone(pid));

    fs::remove(pid);
    from = std::chrono::steady_clock::now();
    CHECK(run({ L"leave", pid.wstring() }, 30000, 1 << 20).code == 0); // the grandchild holds the pipes
    CHECK(Seconds(from) < 5);
    CHECK(Gone(pid));

    from = std::chrono::steady_clock::now();
    CHECK(Has(Thrown([&] { run({ L"flood" }, 30000, 8u << 20); }), "too much"));
    printf("  endless output stopped after %.2f s\n", Seconds(from));

    const RunResult errors = run({ L"errors" }, 30000, 1 << 20);
    CHECK(errors.out == "done" && errors.err.size() <= 1u << 17 && Has(errors.err, "ERROR: the end"));
}

// --- install, with a pretend GitHub

struct GitHub
{
    std::string tag = "2030.01.02", ytdlp = "new yt-dlp", sumsFor = ytdlp, zip, redirect;
    int cutAfter = -1;    // the yt-dlp download stops after this many bytes, without an error
    bool breakDeno = false; // the deno download fails half way
    std::atomic<bool>* cancelDuringDeno = nullptr;
    bool wentElsewhere = false; // a request to where the redirect pointed, which would have served the file
    std::map<std::string, int> asked;

    std::string Hop(const fs::path& work, const std::string& url, const Sink& sink)
    {
        const std::string releases = "https://github.com/yt-dlp/yt-dlp/releases/";
        const std::string name = url.substr(url.rfind('/') + 1);
        ++asked[name];
        if (url == releases + "latest/download/SHA2-256SUMS")
            return releases + "download/" + tag + "/SHA2-256SUMS";
        if (name == "SHA2-256SUMS")
        {
            WriteText(work / L"sums", sumsFor);
            const std::string sums = std::string(64, '0') + "  yt-dlp\n" + Sha256File(work / L"sums") + "  yt-dlp.exe\n";
            sink(sums.data(), sums.size());
            return {};
        }
        const std::string assets = "https://release-assets.githubusercontent.com/";
        if (!redirect.empty() && url == redirect && url != "https://github.com/loop")
            wentElsewhere = true; // and serve it, as whoever is there would
        else if (url.rfind(assets, 0) != 0)
            return redirect.empty() ? assets + name : redirect;
        if (name == "yt-dlp.exe" || url == redirect)
        {
            sink(ytdlp.data(), cutAfter < 0 ? ytdlp.size() : cutAfter);
            return {};
        }
        sink(zip.data(), zip.size() / 2);
        if (breakDeno)
            throw std::runtime_error("The download failed.");
        if (cancelDuringDeno)
            *cancelDuringDeno = true;
        sink(zip.data() + zip.size() / 2, zip.size() - zip.size() / 2);
        return {};
    }
};

void Installs(const fs::path& work)
{
    std::atomic<bool> cancel = false;
    // a zip with deno.exe and something that must stay in it
    const fs::path pack = work / L"pack";
    fs::create_directories(pack);
    WriteText(pack / L"deno.exe", "a new deno");
    WriteText(pack / L"other.dll", "not wanted");
    wchar_t system[MAX_PATH];
    GetSystemDirectoryW(system, MAX_PATH);
    CHECK(Run(fs::path(system) / L"tar.exe", { L"-a", L"-cf", L"deno.zip", L"deno.exe", L"other.dll" }, pack, pack, 30000,
              1 << 16, cancel)
              .code == 0);
    GitHub hub;
    hub.zip = ReadText(pack / L"deno.zip");

    // a folder name with a space and characters no ANSI code page has
    const fs::path home = work / L"F5Low \u00e9 \ud55c" / L"youtube";
    Supply supply;
    supply.hop = [&](const std::string& url, const Sink& sink, const std::atomic<bool>&) { return hub.Hop(work, url, sink); };
    supply.denoVersion = Real().denoVersion;
    supply.denoZipSha = Sha256File(pack / L"deno.zip");
    supply.denoExeSha = Sha256File(pack / L"deno.exe");
    bool signedOk = true;
    supply.denoSigned = [&](const fs::path&) { return signedOk; };

    double last = 0;
    bool rising = true;
    const auto progress = [&](const char*, double share) { rising = rising && share >= last && share <= 1, last = share; };
    const auto install = [&] { return Thrown([&] { InstallFrom(supply, home, progress, cancel); }); };
    const auto state = [&] { return ReadText(home / L"yt-dlp.exe") + "|" + ReadText(home / L"deno.exe"); };
    const auto leftovers = [&]
    {
        std::string names;
        for (const auto& e : fs::recursive_directory_iterator(home))
            names += e.path().filename().string() + " ";
        return names;
    };

    CHECK(!State(home).installed && State(home).downloadBytes > 60'000'000);
    CHECK(install().empty());
    CHECK(rising && last > 0);
    CHECK(state() == "new yt-dlp|a new deno");
    CHECK(State(home).installed && State(home).ytdlp == "2030.01.02" && State(home).deno == supply.denoVersion);
    CHECK(State(home).downloadBytes == 0);
    CHECK(leftovers() == "deno.exe tmp versions.txt yt-dlp.exe ");

    hub.asked.clear();
    CHECK(install().empty());
    CHECK(hub.asked.count("yt-dlp.exe") == 0 && hub.asked.count("deno-x86_64-pc-windows-msvc.zip") == 0);

    // an old installation, and every way the next one can fail: the old files stay as they were
    WriteText(home / L"deno.exe", "old deno"); // not the pinned one, so Install fetches it again
    hub.tag = "2030.02.01";
    hub.ytdlp = hub.sumsFor = "newer yt-dlp";
    const std::string old = "new yt-dlp|old deno", versions = ReadText(home / L"versions.txt");
    const auto fails = [&](const char* what)
    {
        const std::string why = install();
        printf("  %s: %s\n", what, why.c_str());
        CHECK(!why.empty());
        CHECK(state() == old);
        CHECK(ReadText(home / L"versions.txt") == versions);
        CHECK(leftovers() == "deno.exe tmp versions.txt yt-dlp.exe ");
        cancel = false;
    };
    hub.sumsFor = "something else";
    fails("wrong yt-dlp hash");
    hub.sumsFor = hub.ytdlp;
    hub.cutAfter = 5;
    fails("cut download");
    hub.cutAfter = -1;
    hub.breakDeno = true;
    fails("broken deno download");
    hub.breakDeno = false;
    hub.cancelDuringDeno = &cancel;
    fails("cancel");
    hub.cancelDuringDeno = nullptr;
    const std::string zipSha = supply.denoZipSha, exeSha = supply.denoExeSha;
    supply.denoZipSha[0] ^= 1;
    fails("wrong zip hash");
    supply.denoZipSha = zipSha;
    supply.denoExeSha[0] ^= 1;
    fails("wrong deno.exe hash");
    supply.denoExeSha = exeSha;
    signedOk = false;
    fails("bad signature");
    signedOk = true;
    for (const char* place : { "https://evil.com/yt-dlp.exe", "http://release-assets.githubusercontent.com/x",
                               "https://release-assets.githubusercontent.com.evil.com/x", "https://github.com:8443/x" })
    {
        hub.redirect = place;
        hub.asked.clear();
        fails("redirect elsewhere");
        CHECK(!hub.wentElsewhere);
        hub.wentElsewhere = false;
    }
    hub.redirect = "https://github.com/loop";
    fails("endless redirect");
    hub.redirect.clear();
    for (const char* tag : { "..", "2030.02.01/../..", "v1", "" })
    {
        hub.tag = tag;
        fails("odd tag");
    }

    // an older release does not replace a newer yt-dlp
    hub.tag = "2029.12.31";
    CHECK(install().empty());
    CHECK(state() == "new yt-dlp|a new deno");
    CHECK(State(home).ytdlp == "2030.01.02");
    hub.tag = "2030.02.01";
    CHECK(install().empty());
    CHECK(state() == "newer yt-dlp|a new deno" && State(home).ytdlp == "2030.02.01");
    // a damaged file of the current version is fetched again
    WriteText(home / L"yt-dlp.exe", "damaged");
    CHECK(install().empty());
    CHECK(state() == "newer yt-dlp|a new deno");

    WriteText(home / L"mine.txt", "not the add-on's");
    Remove(home);
    CHECK(leftovers() == "mine.txt ");
    CHECK(!State(home).installed);
}

void Signatures()
{
    wchar_t given[MAX_PATH] {}; // F5P_DENO: a deno.exe of the pinned version
    GetEnvironmentVariableW(L"F5P_DENO", given, MAX_PATH);
    const fs::path deno = given;
    std::error_code ec;
    if (!fs::is_regular_file(deno, ec))
    {
        printf("  signature of the real deno.exe: skipped, no copy here\n");
        return;
    }
    CHECK(SignedBy(deno, L"Deno Land Inc."));
    CHECK(!SignedBy(deno, L"Somebody Else"));
    CHECK(Sha256File(deno) == Real().denoExeSha);
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    CHECK(!SignedBy(self, L"Deno Land Inc."));
}

// --- with the network

int ResolveOne(const fs::path& folder, const std::string& id)
{
    const std::atomic<bool> cancel = false;
    const auto from = std::chrono::steady_clock::now();
    try
    {
        const Video v = Resolve(folder, PageLink(id).value_or(WatchLink(id)), { true, true }, cancel);
        printf("%s: \"%s\", %.0f s long, resolved in %.1f s\n", v.link.c_str(), v.title.c_str(), v.duration, Seconds(from));
        const int chosen = Choose(v.qualities, 1440);
        for (int i = 0; i < (int) v.qualities.size(); ++i)
        {
            const Quality& q = v.qualities[i];
            printf("  %s %dx%d %.0f %s%s\n", i == chosen ? "*" : " ", q.width, q.height, q.fps, q.codec.c_str(),
                   StreamUrl(q.source.video) && StreamUrl(q.source.sound) && !q.source.userAgent.empty() ? "" : "  BAD SOURCE");
        }
        // and both streams of the one to start with really answer
        int failed = 0;
        for (const std::string* url : { &v.qualities[chosen].source.video, &v.qualities[chosen].source.sound })
        {
            // (the server may send a stream on to another of its hosts)
            std::string next = *url, why;
            int moved = 0;
            for (; why.empty() && moved < 4 && StreamUrl(next); ++moved)
                why = Thrown([&] { next = HttpHop(next, [](const char*, size_t) { throw std::runtime_error("data"); }, cancel); });
            printf("  stream %s%s\n", why == "data" ? "answers" : why.empty() ? "redirected somewhere unexpected" : why.c_str(),
                   moved > 1 ? " (after a redirect)" : "");
            failed += why != "data";
        }
        return failed ? 1 : 0;
    }
    catch (const std::exception& e)
    {
        printf("%s: %s (%.1f s)\n", id.c_str(), e.what(), Seconds(from));
        return 1;
    }
}

int Network(const fs::path& folder)
{
    std::atomic<bool> cancel = false;
    // cancel a real download once it is under way
    const fs::path other = folder.parent_path() / (folder.filename().wstring() + L"-cancel");
    std::chrono::steady_clock::time_point at {};
    bool cancelled = false;
    try
    {
        Install(
            other,
            [&](const char*, double share)
            {
                if (share > 0.05 && !cancel)
                    at = std::chrono::steady_clock::now(), cancel = true;
            },
            cancel);
    }
    catch (const Cancelled&)
    {
        cancelled = true;
    }
    catch (const std::exception& e)
    {
        printf("%s\n", e.what());
    }
    printf("cancel in a real download: %.3f s\n", Seconds(at));
    CHECK(cancelled && Seconds(at) < 1.0 && !State(other).installed);
    CHECK(!fs::exists(other / L"yt-dlp.exe") && !fs::exists(other / L"deno.exe"));
    Remove(other);

    // cancel while waiting for the server
    cancel = false;
    std::thread later([&] { Sleep(30), cancel = true; });
    auto from = std::chrono::steady_clock::now();
    Thrown([&] { Install(other, {}, cancel); });
    printf("cancel 30 ms into the first request: over after %.3f s\n", Seconds(from));
    CHECK(Seconds(from) < 1.0);
    later.join();
    Remove(other);

    cancel = false;
    from = std::chrono::steady_clock::now();
    const std::string why = Thrown([&] { Install(folder, {}, cancel); });
    printf("install: %.1f s %s\n", Seconds(from), why.c_str());
    CHECK(why.empty());
    const AddOn a = State(folder);
    printf("yt-dlp %s, deno %s\n", a.ytdlp.c_str(), a.deno.c_str());
    CHECK(a.installed);
    from = std::chrono::steady_clock::now();
    CHECK(Thrown([&] { Install(folder, {}, cancel); }).empty());
    printf("install again (nothing to fetch): %.1f s\n", Seconds(from));

    CHECK(ResolveOne(folder, "aaaaaaaaaaa") == 1);

    // cancel a running yt-dlp
    std::thread stop([&] { Sleep(1500), cancel = true; });
    from = std::chrono::steady_clock::now();
    CHECK(Thrown([&] { Resolve(folder, "dQw4w9WgXcQ", {}, cancel); }) == "cancelled");
    printf("cancel of a resolve: %.3f s after it was set\n", Seconds(from) - 1.5);
    CHECK(Seconds(from) < 2.5);
    stop.join();
    std::error_code ec;
    CHECK(fs::is_empty(folder / L"tmp", ec));
    return Report("youtube network");
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    SetConsoleOutputCP(CP_UTF8);
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc >= 3 && std::wstring(argv[1]) == L"child")
        return Child(argc, argv);
    if (argc == 3 && std::wstring(argv[1]) == L"net")
        return Network(fs::absolute(argv[2]));
    if (argc == 4 && std::wstring(argv[1]) == L"resolve")
        return ResolveOne(fs::absolute(argv[2]), fs::path(argv[3]).string());

    const fs::path work = fs::temp_directory_path() / L"ytaddon-test" / (L"unit-" + std::to_wstring(GetCurrentProcessId()));
    fs::create_directories(work);
    Links();
    Pages();
    Live();
    Parse();
    Signatures();
    Processes(work);
    Installs(work);
    std::error_code ec;
    fs::remove_all(work, ec);
    return Report("youtube");
}
