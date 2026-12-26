#include "Track.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

namespace
{
constexpr size_t kFontBytes = 128 << 20;
constexpr int kFonts = 256, kOutput = 16384;

// One series for all renderers: an overlay outlives them and tells pictures apart by the number alone
std::atomic<uint64_t> versions { 0 };

// x * y / 255, rounded.
inline uint32_t Mul(uint32_t x, uint32_t y)
{
    const uint32_t v = x * y + 128;
    return (v + (v >> 8)) >> 8;
}

SubtitleRect Clip(const SubtitleRect& r, int width, int height)
{
    const int x = std::max(r.x, 0), y = std::max(r.y, 0);
    const int right = std::min(r.x + r.width, width), bottom = std::min(r.y + r.height, height);
    return right > x && bottom > y ? SubtitleRect { x, y, right - x, bottom - y } : SubtitleRect {};
}

SubtitleRect Union(const SubtitleRect& a, const SubtitleRect& b)
{
    if (!a.width)
        return b;
    if (!b.width)
        return a;
    const int x = std::min(a.x, b.x), y = std::min(a.y, b.y);
    return { x, y, std::max(a.x + a.width, b.x + b.width) - x, std::max(a.y + a.height, b.y + b.height) - y };
}

// libass's coverage bitmaps over each other, into a premultiplied picture of their bounding box.
void Blend(const ASS_Image* images, int shiftX, int shiftY, int width, int height, std::vector<uint8_t>& out,
           SubtitleRect& place)
{
    place = {};
    for (const ASS_Image* i = images; i != nullptr; i = i->next)
        if ((i->color & 255) != 255)
            place = Union(place, Clip({ i->dst_x + shiftX, i->dst_y + shiftY, i->w, i->h }, width, height));
    out.assign(size_t(place.width) * place.height * 4, 0);
    for (const ASS_Image* i = images; i != nullptr && place.width; i = i->next)
    {
        const uint32_t r = i->color >> 24, g = i->color >> 16 & 255, b = i->color >> 8 & 255, a = 255 - (i->color & 255);
        const SubtitleRect c = Clip({ i->dst_x + shiftX, i->dst_y + shiftY, i->w, i->h }, width, height);
        if (a == 0 || !c.width)
            continue;
        for (int y = c.y; y < c.y + c.height; ++y)
        {
            const uint8_t* in = i->bitmap + size_t(y - i->dst_y - shiftY) * i->stride + (c.x - i->dst_x - shiftX);
            uint8_t* to = out.data() + (size_t(y - place.y) * place.width + (c.x - place.x)) * 4;
            for (int x = 0; x < c.width; ++x, to += 4)
            {
                if (in[x] == 0)
                    continue;
                const uint32_t k = Mul(in[x], a), keep = 255 - k;
                to[0] = static_cast<uint8_t>(Mul(r, k) + Mul(to[0], keep));
                to[1] = static_cast<uint8_t>(Mul(g, k) + Mul(to[1], keep));
                to[2] = static_cast<uint8_t>(Mul(b, k) + Mul(to[2], keep));
                to[3] = static_cast<uint8_t>(k + Mul(to[3], keep));
            }
        }
    }
}

// A picture subtitle stretched (bilinear) to its place in the output, over what is there.
void Stretch(const SubtitleBitmap& in, const SubtitleRect& to, const SubtitleRect& canvas, uint8_t* out)
{
    const SubtitleRect c = Clip({ to.x - canvas.x, to.y - canvas.y, to.width, to.height }, canvas.width, canvas.height);
    const int w = in.place.width, h = in.place.height;
    std::vector<uint8_t> rgba(in.pixels.size() * 4);
    for (size_t i = 0; i < in.pixels.size(); ++i)
        memcpy(&rgba[i * 4], &in.palette[in.pixels[i]], 4);
    std::vector<int> column(c.width), weight(c.width);
    for (int x = 0; x < c.width; ++x)
    {
        const double s = std::clamp((x + c.x - (to.x - canvas.x) + 0.5) * w / to.width - 0.5, 0.0, w - 1.0);
        column[x] = int(s);
        weight[x] = int((s - column[x]) * 256);
    }
    for (int y = 0; y < c.height; ++y)
    {
        const double s = std::clamp((y + c.y - (to.y - canvas.y) + 0.5) * h / to.height - 0.5, 0.0, h - 1.0);
        const int row = int(s), wy = int((s - row) * 256);
        const uint8_t* top = rgba.data() + size_t(row) * w * 4;
        const uint8_t* bottom = rgba.data() + size_t(std::min(row + 1, h - 1)) * w * 4;
        uint8_t* d = out + (size_t(c.y + y) * canvas.width + c.x) * 4;
        for (int x = 0; x < c.width; ++x, d += 4)
        {
            const int left = column[x] * 4, right = std::min(column[x] + 1, w - 1) * 4, wx = weight[x];
            uint32_t p[4];
            for (int n = 0; n < 4; ++n)
                p[n] = ((top[left + n] * (256 - wx) + top[right + n] * wx) * (256 - wy) +
                        (bottom[left + n] * (256 - wx) + bottom[right + n] * wx) * wy + 32768) >>
                       16;
            for (int n = 0; n < 4; ++n)
                d[n] = static_cast<uint8_t>(p[n] + Mul(d[n], 255 - p[3]));
        }
    }
}
} // namespace

SubtitleCore::SubtitleCore() : library(ass_library_init())
{
    if (library == nullptr)
        throw std::runtime_error("libass cannot start");
    ass_set_message_cb(library, [](int, const char*, va_list, void*) {}, nullptr);
    ass_set_extract_fonts(library, 1); // [Fonts] inside a script, held in memory
}

struct SubtitleRenderer::Impl
{
    ASS_Renderer* renderer = nullptr;
    SubtitleOptions options;
    int videoWidth = 0, videoHeight = 0;

    // what the picture was made from
    uint64_t track = 0, cue = 0;
    int width = 0, height = 0;
    SubtitleRect video;
    bool stale = true; // options or sizes changed

    std::vector<uint8_t> pixels, next;
    SubtitlePicture picture;

    // Takes over `next`; the same pixels in the same place are no change.
    void Set(const SubtitleRect& place)
    {
        if (place == picture.place && next == pixels)
            return;
        pixels.swap(next);
        picture = { pixels.data(), place, ++versions, true };
    }

    SubtitleRect Text(SubtitleTrackData& t, double seconds, bool fresh, bool& same)
    {
        const SubtitleRect frame = options.inBars ? SubtitleRect { 0, 0, width, height } : video;
        if (fresh) // several of these setters drop libass's caches, also for an unchanged value
        {
            ass_set_frame_size(renderer, frame.width, frame.height);
            const bool sized = videoWidth > 0 && videoHeight > 0;
            ass_set_storage_size(renderer, sized ? videoWidth : video.width, sized ? videoHeight : video.height);
            const int top = video.y - frame.y, left = video.x - frame.x;
            ass_set_margins(renderer, top, frame.height - top - video.height, left, frame.width - left - video.width);
            ass_set_use_margins(renderer, options.inBars);
            ass_set_font_scale(renderer, std::clamp(options.scale, 0.1, 10.0));
            ass_set_line_position(renderer, std::clamp(options.raise, 0.0, 100.0));
            ASS_Style style {};
            style.FontName = options.font.data();
            ass_set_selective_style_override(renderer, &style);
            ass_set_selective_style_override_enabled(renderer, t.plain ? ASS_OVERRIDE_BIT_FONT_NAME : ASS_OVERRIDE_DEFAULT);
        }
        int detect = 2;
        const ASS_Image* images = ass_render_frame(renderer, t.text, llround(seconds * 1000), &detect);
        same = !fresh && detect == 0;
        SubtitleRect place;
        if (!same)
            Blend(images, frame.x, frame.y, width, height, next, place);
        return place;
    }

    SubtitleRect Pictures(const SubtitleCue& c)
    {
        const int cw = c.canvasWidth > 0 ? c.canvasWidth : videoWidth > 0 ? videoWidth : video.width;
        const int ch = c.canvasHeight > 0 ? c.canvasHeight : videoHeight > 0 ? videoHeight : video.height;
        // A canvas of the video's size is stretched with it (DVD); another one keeps its shape, on the picture's width.
        const bool same = c.canvasWidth <= 0 || (cw == videoWidth && ch == videoHeight);
        const double sx = double(video.width) / cw, sy = same ? double(video.height) / ch : sx;
        const double oy = video.y + (video.height - ch * sy) / 2;
        const double scale = std::clamp(options.scale, 0.1, 10.0);
        const double up = std::clamp(options.raise, 0.0, 100.0) / 100 * video.height;
        const SubtitleRect bounds = options.inBars ? SubtitleRect { 0, 0, width, height } : video;
        std::vector<std::pair<const SubtitleBitmap*, SubtitleRect>> items;
        SubtitleRect place;
        for (const SubtitleBitmap& b : c.images)
        {
            if (options.forcedOnly && !b.forced)
                continue;
            // the size option grows a picture around the middle of its lower edge
            const double w = b.place.width * sx * scale, h = b.place.height * sy * scale;
            const double middle = video.x + (b.place.x + b.place.width / 2.0) * sx;
            const double bottom = oy + (b.place.y + b.place.height) * sy - up;
            SubtitleRect to { int(std::lround(middle - w / 2)), int(std::lround(bottom - h)),
                              std::clamp(int(std::lround(w)), 1, kOutput), std::clamp(int(std::lround(h)), 1, kOutput) };
            to.x = std::max(bounds.x, std::min(to.x, bounds.x + bounds.width - to.width));
            to.y = std::max(bounds.y, std::min(to.y, bounds.y + bounds.height - to.height));
            items.push_back({ &b, to });
            place = Union(place, Clip(to, width, height));
        }
        next.assign(size_t(place.width) * place.height * 4, 0);
        for (const auto& [bitmap, to] : items)
            if (place.width)
                Stretch(*bitmap, to, place, next.data());
        return place;
    }
};

SubtitleRenderer::SubtitleRenderer() : _core(std::make_shared<SubtitleCore>()), _impl(std::make_unique<Impl>())
{
    _impl->renderer = ass_renderer_init(_core->library);
    if (_impl->renderer == nullptr)
        throw std::runtime_error("libass cannot start a renderer");
    ass_set_cache_limits(_impl->renderer, 10000, 256);
}

SubtitleRenderer::~SubtitleRenderer()
{
    const std::lock_guard lock(_core->mutex);
    ass_renderer_done(_impl->renderer);
}

void SubtitleRenderer::AddFont(const std::string& name, const void* data, size_t size)
{
    const std::lock_guard lock(_core->mutex);
    if (data == nullptr || size == 0 || size > kFontBytes - _core->fontBytes || _core->fonts >= kFonts)
        return;
    _core->fontBytes += size;
    ++_core->fonts;
    ass_add_font(_core->library, name.c_str(), static_cast<const char*>(data), static_cast<int>(size));
    _core->fontsChanged = true;
}

void SubtitleRenderer::SetVideoSize(int width, int height)
{
    _impl->stale |= width != _impl->videoWidth || height != _impl->videoHeight;
    _impl->videoWidth = width;
    _impl->videoHeight = height;
}

void SubtitleRenderer::SetOptions(const SubtitleOptions& options)
{
    if (options == _impl->options)
        return;
    if (options.font != _impl->options.font)
    {
        const std::lock_guard lock(_core->mutex);
        _core->fontsChanged = true;
    }
    _impl->options = options;
    _impl->stale = true;
}

const SubtitlePicture& SubtitleRenderer::Render(const SubtitleDecoder* track, double seconds, int outputWidth,
                                                int outputHeight, SubtitleRect video)
{
    Impl& m = *_impl;
    m.picture.changed = false;
    SubtitleTrackData* t = track ? track->_data.get() : nullptr;
    if (t == nullptr || t->core != _core || outputWidth <= 0 || outputHeight <= 0 || outputWidth > kOutput || outputHeight > kOutput ||
        video.width <= 0 || video.height <= 0 || video.width > kOutput || video.height > kOutput)
    {
        m.track = 0;
        m.next.clear();
        m.Set({});
        return m.picture;
    }
    const std::lock_guard lock(_core->mutex);
    bool fresh = m.stale || t->id != m.track || outputWidth != m.width || outputHeight != m.height || video != m.video;
    m.stale = false;
    m.track = t->id;
    m.width = outputWidth;
    m.height = outputHeight;
    m.video = video;
    seconds -= m.options.delay;

    if (t->text != nullptr)
    {
        if (_core->fontsChanged)
        {
            // DirectWrite finds the system's fonts and a fallback for missing glyphs.
            ass_set_fonts(m.renderer, nullptr, m.options.font.c_str(), ASS_FONTPROVIDER_AUTODETECT, nullptr, 0);
            _core->fontsChanged = false;
            fresh = true;
        }
        bool same = false;
        const SubtitleRect place = m.Text(*t, seconds, fresh, same);
        if (!same)
            m.Set(place);
        return m.picture;
    }

    auto at = std::upper_bound(t->cues.begin(), t->cues.end(), seconds + 0.0005,
                               [](double s, const SubtitleCue& c) { return s < c.start; });
    const SubtitleCue* cue = at != t->cues.begin() && seconds + 0.0005 < std::prev(at)->end ? &*std::prev(at) : nullptr;
    const uint64_t id = cue ? cue->id : 0;
    if (fresh || id != m.cue)
    {
        m.cue = id;
        m.next.clear();
        m.Set(cue ? m.Pictures(*cue) : SubtitleRect {});
    }
    return m.picture;
}
