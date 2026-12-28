#include "Art.h"

#include <RmlUi/Core.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>

namespace
{
struct Point
{
    float x, y;
};
struct Shape
{
    float stroke = 0; // 0: filled
    std::vector<std::vector<Point>> lines;
    std::vector<std::pair<Point, float>> circles;
};
struct Icon
{
    float width, height;
    std::vector<Shape> shapes;
};

// An SVG path with absolute M, L, H, V, Z only.
std::vector<std::vector<Point>> Path(const char* p)
{
    std::vector<std::vector<Point>> lines;
    Point at {};
    char command = 'M';
    const auto number = [&] {
        char* end = nullptr;
        const float v = std::strtof(p, &end);
        p = end;
        return v;
    };
    while (*p)
    {
        if (*p == ' ')
        {
            ++p;
            continue;
        }
        if (*p >= 'A')
            command = *p++;
        if (command == 'Z')
        {
            if (!lines.empty() && !lines.back().empty())
                lines.back().push_back(at = lines.back().front());
            command = 'M';
            continue;
        }
        if (command == 'H')
            at.x = number();
        else if (command == 'V')
            at.y = number();
        else
        {
            at.x = number();
            at.y = number();
        }
        if (command == 'M')
        {
            lines.emplace_back();
            command = 'L';
        }
        lines.back().push_back(at);
    }
    return lines;
}

Shape Stroke(float width, const char* path) { return { width, Path(path), {} }; }
Shape Fill(const char* path) { return { 0, Path(path), {} }; }

std::map<std::string, Icon> Icons()
{
    std::map<std::string, Icon> i;
    i["back"] = { 20, 20, { Stroke(2.2f, "M9 4L3 10L9 16M3 10H17") } };
    i["minimise"] = { 12, 12, { Stroke(1.5f, "M0 6H12") } };
    i["maximise"] = { 12, 12, { Stroke(1.5f, "M1 1H11V11H1Z") } };
    i["restore"] = { 12, 12, { Stroke(1.3f, "M1 3H9V11H1ZM3 3V1H11V9H9") } };
    i["close"] = { 12, 12, { Stroke(1.5f, "M1 1L11 11M11 1L1 11") } };
    i["barcode"] = { 49, 14, { Fill("M0 0H2V14H0ZM4 0H5V14H4ZM7 0H11V14H7ZM13 0H14V14H13ZM16 0H18V14H16ZM20 0H23V14H20ZM25 0H26V14H25ZM28 0H29V14H28Z"
                                   "M31 0H35V14H31ZM37 0H39V14H37ZM41 0H42V14H41ZM44 0H47V14H44Z") } };
    // the F5 mark in its two parts (tools/make_icon.py draws the program's icon)
    i["markf"] = { 18.1f, 24.2f, { Fill("M0 0 18.1 0 18.1 4 4 4 4 8.05 11 8.05 7 12.1 4 12.1 4 18.75 0 18.75Z") } };
    i["mark5"] = { 18.1f, 24.2f, { Fill("M12.64 8.528 13.68 8.967 14.66 9.547 15.54 10.26 16.31 11.09 16.96 12.01 17.47 13.02 17.83 14.09 18.04 "
                                     "15.21 18.1 16.34 17.99 17.46 17.73 18.56 17.32 19.62 16.76 20.6 16.07 21.5 15.26 22.29 14.35 22.96 13.35 "
                                     "23.49 12.29 23.88 11.18 24.12 10.05 24.2 0 24.2 0 20.2 10.05 20.2 10.84 20.12 11.6 19.89 12.3 19.52 12.91 "
                                     "19.01 13.42 18.4 13.79 17.7 14.02 16.94 14.1 16.15 14.02 15.36 13.79 14.6 13.42 13.9 12.91 13.29 12.3 12.78 "
                                     "11.6 12.41 10.84 12.18 10.05 12.1 9.05 12.1Z") } };
    i["play"] = { 22, 22, { Fill("M4 1L20 11L4 21Z") } };
    i["pause"] = { 22, 22, { Fill("M4 2H9V20H4ZM13 2H18V20H13Z") } };
    i["tracks"] = { 20, 20, { Stroke(1.8f, "M2 3H18V15H9L5 18V15H2ZM5 8H10M12 8H15M5 11.5H8M10 11.5H15") } };
    i["speaker"] = { 20, 20, { Stroke(1.8f, "M2 7H6L11 3V17L6 13H2ZM14 7L15.2 8.4L15.3 10L15.2 11.6L14 13") } };
    i["muted"] = { 20, 20, { Stroke(1.8f, "M2 7H6L11 3V17L6 13H2ZM13.5 7.5L18.5 12.5M18.5 7.5L13.5 12.5") } };
    i["fullscreen"] = { 18, 18, { Stroke(1.8f, "M1 6V1H6M12 1H17V6M17 12V17H12M6 17H1V12") } };
    i["windowed"] = { 18, 18, { Stroke(1.8f, "M6 1V6H1M12 1V6H17M17 12H12V17M6 17V12H1") } };
    i["check"] = { 16, 16, { Stroke(2.2f, "M2 8.5L6 12.5L14 4") } };
    i["arrow"] = { 26, 16, { Stroke(3, "M0 8H23M16 1L23 8L16 15") } };
    i["search"] = { 18, 18, { Stroke(2, "M13 7.5L12.3 10.3L10.3 12.3L7.5 13L4.7 12.3L2.7 10.3L2 7.5L2.7 4.7L4.7 2.7L7.5 2L10.3 2.7L12.3 4.7L13 7.5M11.5 11.5L16.5 16.5") } };
    i["out"] = { 16, 16, { Stroke(1.6f, "M7 3H2.5V13.5H13V9M9.5 2H14V6.5M14 2L7.5 8.5") } };
    i["again"] = { 22, 22, { Stroke(2.4f, "M4 4V9.5H9.5M4.6 9L7 5.8L11 4.4L15 5.6L17.6 9L17.6 13L15 16.5L11 17.8L7 16.6L4.6 13.8") } };
    i["next"] = { 18, 18, { Fill("M2 2L12 9L2 16ZM13 2H16V16H13Z") } };
    i["previous"] = { 18, 18, { Fill("M16 2L6 9L16 16ZM2 2H5V16H2Z") } };
    i["folder"] = { 20, 20, { Stroke(1.5f, "M2 4H7.5L9.5 6.5H18V16.5H2Z") } };
    i["chevron"] = { 10, 16, { Stroke(1.8f, "M2 3L7.5 8L2 13") } };
    return i;
}

bool Inside(const Shape& s, float x, float y)
{
    if (s.stroke == 0)
    {
        for (const auto& c : s.circles)
            if (std::hypot(x - c.first.x, y - c.first.y) <= c.second)
                return true;
        bool odd = false;
        for (const auto& line : s.lines)
            for (size_t k = 0; k < line.size(); ++k)
            {
                const Point a = line[k], b = line[(k + 1) % line.size()];
                if ((a.y > y) != (b.y > y) && x < a.x + (y - a.y) * (b.x - a.x) / (b.y - a.y))
                    odd = !odd;
            }
        return odd;
    }
    const float half = s.stroke / 2;
    for (const auto& c : s.circles)
        if (std::abs(std::hypot(x - c.first.x, y - c.first.y) - c.second) <= half)
            return true;
    for (const auto& line : s.lines)
        for (size_t k = 0; k + 1 < line.size(); ++k)
        {
            const Point a = line[k], b = line[k + 1];
            const float dx = b.x - a.x, dy = b.y - a.y, length = dx * dx + dy * dy;
            const float t = length > 0 ? std::clamp(((x - a.x) * dx + (y - a.y) * dy) / length, 0.0f, 1.0f) : 0;
            if (std::hypot(x - a.x - t * dx, y - a.y - t * dy) <= half)
                return true;
        }
    return false;
}

struct CutData
{
    Rml::Geometry geometry;
};

class Cut : public Rml::Decorator
{
  public:
    Rml::NumericValue cuts[4], slant; // top-left, top-right, bottom-right, bottom-left
    Rml::Colourb colour;

    Rml::DecoratorDataHandle GenerateElementData(Rml::Element* element, Rml::BoxArea paintArea) const override
    {
        const Rml::RenderBox box = element->GetRenderBox(paintArea);
        const float w = box.GetFillSize().x, h = box.GetFillSize().y;
        const Rml::Vector2f at = box.GetFillOffset();
        float c[4];
        for (int k = 0; k < 4; ++k)
            c[k] = element->ResolveLength(cuts[k]);
        const float s = element->ResolveLength(slant);
        const Rml::Vector2f points[8] = { { c[0], 0 },          { w - c[1], 0 }, { w, c[1] }, { w, s > 0 ? 0 : h - c[2] },
                                          { w - (s > 0 ? s : c[2]), h }, { c[3], h },   { 0, h - c[3] }, { 0, c[0] } };
        const auto fill = colour.ToPremultiplied(element->GetComputedValues().opacity());
        Rml::Mesh mesh;
        for (const auto& p : points)
            mesh.vertices.push_back({ at + p, fill, {} });
        for (int k = 1; k + 1 < 8; ++k)
            mesh.indices.insert(mesh.indices.end(), { 0, k, k + 1 });
        // one pixel of fade along the slanted edges: the target has no multisampling
        const Rml::ColourbPremultiplied clear(0, 0, 0, 0);
        for (int k = 0; k < 8; ++k)
        {
            const Rml::Vector2f a = points[k], b = points[(k + 1) % 8], d = b - a;
            if (std::abs(d.x) < 0.5f || std::abs(d.y) < 0.5f)
                continue;
            const Rml::Vector2f out = Rml::Vector2f(d.y, -d.x) / d.Magnitude();
            const int first = static_cast<int>(mesh.vertices.size());
            mesh.vertices.push_back({ at + a, fill, {} });
            mesh.vertices.push_back({ at + b, fill, {} });
            mesh.vertices.push_back({ at + b + out, clear, {} });
            mesh.vertices.push_back({ at + a + out, clear, {} });
            for (auto v : { 0, 1, 2, 0, 2, 3 })
                mesh.indices.push_back(first + v);
        }
        return reinterpret_cast<Rml::DecoratorDataHandle>(new CutData { element->GetRenderManager()->MakeGeometry(std::move(mesh)) });
    }
    void ReleaseElementData(Rml::DecoratorDataHandle data) const override { delete reinterpret_cast<CutData*>(data); }
    void RenderElement(Rml::Element* element, Rml::DecoratorDataHandle data) const override
    {
        reinterpret_cast<CutData*>(data)->geometry.Render(element->GetAbsoluteOffset(Rml::BoxArea::Border));
    }
};

class CutInstancer : public Rml::DecoratorInstancer
{
  public:
    CutInstancer()
    {
        const char* names[5] = { "tl", "tr", "br", "bl", "slant" };
        for (int k = 0; k < 5; ++k)
            _ids[k] = RegisterProperty(names[k], "0px").AddParser("length").GetId();
        _colour = RegisterProperty("colour", "#000").AddParser("color").GetId();
        RegisterShorthand("decorator", "tl, tr, br, bl, slant, colour", Rml::ShorthandType::FallThrough);
    }
    Rml::SharedPtr<Rml::Decorator> InstanceDecorator(const Rml::String&, const Rml::PropertyDictionary& properties,
                                                     const Rml::DecoratorInstancerInterface&) override
    {
        auto cut = Rml::MakeShared<Cut>();
        for (int k = 0; k < 4; ++k)
            cut->cuts[k] = properties.GetProperty(_ids[k])->GetNumericValue();
        cut->slant = properties.GetProperty(_ids[4])->GetNumericValue();
        cut->colour = properties.GetProperty(_colour)->Get<Rml::Colourb>();
        return cut;
    }

  private:
    Rml::PropertyId _ids[5] {}, _colour {};
};
} // namespace

Image DrawIcon(const std::string& name, float scale)
{
    static const std::map<std::string, Icon> icons = Icons();
    Image image;
    image.format = DXGI_FORMAT_R8G8B8A8_UNORM;
    const auto found = icons.find(name);
    if (found == icons.end())
    {
        image.width = image.height = 1;
        image.pixels.assign(4, 0);
        return image;
    }
    const Icon& icon = found->second;
    image.width = static_cast<uint32_t>((std::max)(1L, std::lround(icon.width * scale)));
    image.height = static_cast<uint32_t>((std::max)(1L, std::lround(icon.height * scale)));
    image.pixels.resize(size_t(image.width) * image.height * 4);
    constexpr int N = 4; // samples per pixel and direction
    for (uint32_t y = 0; y < image.height; ++y)
        for (uint32_t x = 0; x < image.width; ++x)
        {
            int hits = 0;
            for (int j = 0; j < N * N; ++j)
            {
                const float px = (x + (j % N + 0.5f) / N) * icon.width / image.width;
                const float py = (y + (j / N + 0.5f) / N) * icon.height / image.height;
                hits += std::any_of(icon.shapes.begin(), icon.shapes.end(), [&](const Shape& s) { return Inside(s, px, py); });
            }
            std::fill_n(image.pixels.data() + (size_t(y) * image.width + x) * 4, 4, static_cast<uint8_t>(hits * 255 / (N * N)));
        }
    return image;
}

std::unique_ptr<Rml::DecoratorInstancer> RegisterCutDecorator()
{
    auto instancer = std::make_unique<CutInstancer>();
    Rml::Factory::RegisterDecoratorInstancer("cut", instancer.get());
    return instancer;
}
