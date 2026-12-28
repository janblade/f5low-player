// The pictures of listed videos: a JPEG from the internet read safely, and the thread that fetches them. No internet.
#include "check.h"
#include "media/Jpeg.h"
#include "player/Pictures.h"

#include <wincodec.h>

namespace
{
std::string MakeJpeg(UINT width, UINT height)
{
    ComPtr<IWICImagingFactory> wic;
    Check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)), "WIC");
    ComPtr<IStream> stream;
    Check(CreateStreamOnHGlobal(nullptr, TRUE, &stream), "stream");
    ComPtr<IWICBitmapEncoder> encoder;
    Check(wic->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder), "encoder");
    Check(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache), "encoder");
    ComPtr<IWICBitmapFrameEncode> frame;
    Check(encoder->CreateNewFrame(&frame, nullptr), "frame");
    Check(frame->Initialize(nullptr), "frame");
    Check(frame->SetSize(width, height), "size");
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    Check(frame->SetPixelFormat(&format), "format");
    std::vector<BYTE> pixels(size_t(width) * height * 3);
    for (size_t k = 0; k < pixels.size(); k += 3)
        pixels[k] = 20, pixels[k + 1] = 120, pixels[k + 2] = 220; // orange
    Check(frame->WritePixels(height, width * 3, UINT(pixels.size()), pixels.data()), "pixels");
    Check(frame->Commit(), "Commit");
    Check(encoder->Commit(), "Commit");
    HGLOBAL memory = nullptr;
    Check(GetHGlobalFromStream(stream.Get(), &memory), "memory");
    STATSTG stat {};
    Check(stream->Stat(&stat, STATFLAG_NONAME), "size");
    const std::string out(static_cast<const char*>(GlobalLock(memory)), stat.cbSize.LowPart);
    GlobalUnlock(memory);
    return out;
}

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
    return link == "none" ? "" : jpeg;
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
        CHECK(until([] { return asked == 5; }));
        p.Want({ "c" });
        CHECK(until([&] { return p.Get("c") != nullptr; }) && cancelled == 1);
        p.Want({ "slow" });
        CHECK(until([] { return asked == 7; }));
    }
    CHECK(cancelled == 2); // the end stops it
}
} // namespace

int main()
{
    Check(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "COM");
    Jpegs();
    Fetching();
    return Report("pictures_test");
}
