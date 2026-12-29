// The pictures of listed videos: a JPEG from the internet read safely, and the thread that fetches them. No internet.
#include "check.h"
#include "make_jpeg.h"
#include "media/Jpeg.h"
#include "player/Pictures.h"

#include <algorithm>

namespace
{
void Jpegs()
{
    const std::string good = MakeJpeg(320, 180);
    const Image image = DecodeJpeg(good, 640, 360);
    CHECK(image.width == 320 && image.height == 180 && image.pixels.size() == 320u * 180 * 4);
    bool orange = !image.pixels.empty();
    for (size_t k = 0; k + 3 < image.pixels.size(); k += 4)
        orange = orange && std::abs(image.pixels[k] - 220) < 8 && std::abs(image.pixels[k + 1] - 120) < 8 && std::abs(image.pixels[k + 2] - 20) < 8 && image.pixels[k + 3] == 255;
    CHECK(orange);
    CHECK(DecodeJpeg(MakeJpeg(641, 100), 640, 360).width == 0 && DecodeJpeg(MakeJpeg(100, 361), 640, 360).width == 0);
    CHECK(DecodeJpeg(MakeJpeg(3, 5), 640, 360).width == 3); // odd sizes
    for (const std::string& bad : { std::string(), std::string("<html>"), std::string("\xFF\xD8\xFF\xE0"), "\x89PNG" + good, std::string("\xFF\xD8\xFF") + std::string(2 << 20, 'x') })
        CHECK(DecodeJpeg(bad, 640, 360).width == 0);
    // cut and damaged ones: no crash, and what comes out has its size
    for (size_t k = 0; k < good.size(); k += 7)
    {
        std::string broken = good;
        broken[k] = static_cast<char>(broken[k] ^ 0x5A);
        for (const std::string& data : { good.substr(0, k), broken })
        {
            const Image i = DecodeJpeg(data, 640, 360);
            if (i.pixels.size() != size_t(i.width) * i.height * 4 || i.width > 640 || i.height > 360)
                CHECK(false);
        }
    }
}

std::string jpeg;
std::atomic<int> asked { 0 }, cancelled { 0 };
std::atomic<bool> held { true };
std::string Fetch(const std::vector<player::Source>&, const std::string& link, const std::atomic<bool>& cancel)
{
    ++asked;
    if (link == "bad")
        throw std::runtime_error("no");
    for (int k = 0; link == "slow" && k < 1000; ++k, Sleep(10))
        if (cancel)
        {
            ++cancelled;
            throw youtube::Cancelled();
        }
    for (int k = 0; link == "deaf" && held && k < 500; ++k) // hears of its end only when it is done
        Sleep(10);
    if (link == "deaf" && cancel)
        throw youtube::Cancelled();
    return link == "none" ? "" : link == "hero" ? MakeJpeg(1280, 720) : jpeg;
}

void Fetching()
{
    jpeg = MakeJpeg(320, 180);
    player::LinkBackend backend {};
    backend.picture = Fetch;
    const auto until = [](auto done) {
        for (int k = 0; k < 300 && !done(); ++k)
            Sleep(10);
        return done();
    };
    {
        player::Pictures p(backend);
        p.Want({ "bad", "none", "a", "b" });
        CHECK(until([&] { return p.Get("b") != nullptr; }));
        CHECK(p.Get("a") && !p.Get("bad") && !p.Get("none") && !p.Get("never") && p.News() && !p.News());
        p.Want({ "a", "b", "bad" });
        Sleep(100);
        CHECK(asked == 4); // each once
        p.Want({ "slow", "c" });
        CHECK(until([&] { return p.Get("c") != nullptr; }) && asked == 6 && cancelled == 0); // a slow one keeps no other back
        p.Want({ "c" });
        CHECK(until([] { return cancelled == 1; }));
        p.Want({ "slow" });
        CHECK(until([] { return asked == 7; }));
    }
    CHECK(cancelled == 2); // the end stops it
    {
        player::Pictures p(backend);
        p.Want({ "hero", "a" }, "hero");
        CHECK(until([&] { return p.Get("hero") && p.Get("a"); }) && p.Get("hero")->width == 1280 && p.Get("hero")->height == 720);
        // wanted again while its cancelled fetch still goes on: asked anew, and the old one's end takes nothing away
        const int before = asked;
        p.Want({ "deaf" });
        CHECK(until([&] { return asked == before + 1; }));
        p.Want({});
        p.Want({ "deaf" });
        CHECK(until([&] { return asked == before + 2; }));
        held = false;
        CHECK(until([&] { return p.Get("deaf") != nullptr; }));
        Sleep(100);
        CHECK(p.Get("deaf") && asked == before + 2);
    }
}

// A source with a thousand large pictures, every one of them wanted: memory stays under the budget (64 MB)
void Budget()
{
    jpeg = MakeJpeg(640, 360);
    player::LinkBackend backend {};
    backend.picture = Fetch;
    std::vector<std::string> links;
    for (int k = 0; k < 1000; ++k)
        links.push_back("many" + std::to_string(k));
    player::Pictures p(backend);
    const auto held = [&] {
        size_t bytes = 0;
        for (const std::string& link : links)
            if (const auto image = p.Get(link))
                bytes += image->pixels.size();
        return bytes;
    };
    const auto settled = [&] {
        for (int now = -1, same = 0; same < 5; Sleep(50))
            same = asked == now ? same + 1 : 0, now = asked;
    };
    p.Want(links);
    settled();
    printf("  %.1f MB held of a thousand wanted\n", held() / 1048576.0);
    CHECK(held() <= 64u << 20);
    CHECK(p.Get(links[0]) && p.Get(links[50])); // the first named come first
    CHECK(p.Get(links[0]) && p.Get(links[0])->width == 480 && p.Get(links[0])->height == 270); // no larger than a card needs
    // through the whole list, as somebody scrolls
    for (size_t k = 0; k < links.size(); k += 40)
    {
        const std::vector<std::string> now(links.begin() + k, links.begin() + k + 40);
        p.Want(now);
        for (int n = 0; n < 300 && !std::all_of(now.begin(), now.end(), [&](const std::string& l) { return p.Get(l) != nullptr; }); ++n)
            Sleep(10);
        CHECK(std::all_of(now.begin(), now.end(), [&](const std::string& l) { return p.Get(l) != nullptr; }));
        CHECK(held() <= 64u << 20);
    }
    // one that is still wanted is not given up on because its neighbours changed
    const int before = cancelled;
    p.Want({ "slow", "x" });
    Sleep(100);
    p.Want({ "y", "slow" });
    Sleep(100);
    CHECK(cancelled == before);
}
} // namespace

int main()
{
    Check(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "COM");
    Jpegs();
    Fetching();
    Budget();
    return Report("pictures_test");
}
