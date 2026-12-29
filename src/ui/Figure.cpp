#include "Figure.h"

#include <RmlUi/Core.h>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <vector>

// The cheetah's own units: a box of 280 x 150, y down, facing right; kSize makes them dp.
namespace
{
constexpr float kPi = 3.14159265f, kGround = 134;

struct P
{
    float x, y;
};
struct Limb // two circles and what is between them
{
    P a;
    float ra;
    P b;
    float rb;
};
struct Pose
{
    std::vector<Limb> limbs;
    std::vector<P> spots;
};

float Lerp(float a, float b, float t) { return a + (b - a) * t; }
P Lerp(P a, P b, float t) { return { Lerp(a.x, b.x, t), Lerp(a.y, b.y, t) }; }
P Add(P a, float x, float y) { return { a.x + x, a.y + y }; }
float Ease(double t)
{
    const float c = static_cast<float>(std::clamp(t, 0.0, 1.0));
    return c * c * (3 - 2 * c);
}
Limb Dot(P p, float r) { return { p, r, p, r }; }

// Through a and b with z before and c behind them
float Spline(float z, float a, float b, float c, float t) { return a + 0.5f * t * (b - z + t * (2 * z - 5 * a + 4 * b - c + t * (3 * (a - b) + c - z))); }

std::vector<Limb> Chain(std::initializer_list<P> points, std::initializer_list<float> radii)
{
    std::vector<Limb> out;
    for (size_t k = 0; k + 1 < points.size(); ++k)
        out.push_back({ points.begin()[k], radii.begin()[k], points.begin()[k + 1], radii.begin()[k + 1] });
    return out;
}

// The same, bent instead of kinked
std::vector<Limb> Smooth(std::initializer_list<P> points, std::initializer_list<float> radii)
{
    constexpr int kSteps = 4;
    const int last = static_cast<int>(points.size()) - 1;
    std::vector<Limb> out;
    P from = points.begin()[0];
    float fromR = radii.begin()[0];
    for (int k = 0; k < last; ++k)
        for (int step = 1; step <= kSteps; ++step)
        {
            const float t = static_cast<float>(step) / kSteps;
            const int n[4] = { (std::max)(k - 1, 0), k, k + 1, (std::min)(k + 2, last) };
            const auto at = [&](auto value) { return Spline(value(n[0]), value(n[1]), value(n[2]), value(n[3]), t); };
            const P to { at([&](int i) { return points.begin()[i].x; }), at([&](int i) { return points.begin()[i].y; }) };
            const float r = at([&](int i) { return radii.begin()[i]; });
            out.push_back({ from, fromR, to, r });
            from = to, fromR = r;
        }
    return out;
}

// A foot's way over one stride: when, how far from the joint, how high over the ground, how far the heel leans
struct Step
{
    float when, x, height, lean;
};
constexpr Step kHind[8] = { { 0, 36, 4, .1f },       { .10f, 30, 0, .25f },    { .22f, -6, 0, .75f },  { .34f, -44, 2, 1.25f },
                            { .46f, -64, 20, 1.9f }, { .62f, -48, 36, 2.2f }, { .78f, 2, 28, 1.2f }, { .90f, 34, 14, .4f } };
constexpr Step kFore[8] = { { 0, -34, 16, 0 },   { .14f, -18, 32, 0 }, { .30f, 26, 36, 0 },  { .44f, 60, 24, 0 },
                            { .56f, 54, 3, 0 }, { .66f, 24, 0, 0 },   { .78f, -14, 0, 0 }, { .90f, -42, 5, 0 } };

Step Along(const Step (&way)[8], float phase)
{
    phase -= std::floor(phase);
    int k = 7;
    while (k > 0 && way[k].when > phase)
        --k;
    const Step &z = way[(k + 7) % 8], &a = way[k], &b = way[(k + 1) % 8], &c = way[(k + 2) % 8];
    const float t = (phase - a.when) / ((k == 7 ? 1 : b.when) - a.when);
    return { phase, Spline(z.x, a.x, b.x, c.x, t), (std::max)(Spline(z.height, a.height, b.height, c.height, t), 0.0f), Spline(z.lean, a.lean, b.lean, c.lean, t) };
}

// The knee between a and b (side: which way it bends); b comes nearer when the limb is too short
P Knee(P a, P& b, float upper, float lower, float side)
{
    const float dx = b.x - a.x, dy = b.y - a.y, far = (std::max)(std::hypot(dx, dy), 0.001f);
    const float d = (std::min)(far, (upper + lower) * 0.995f), ux = dx / far, uy = dy / far;
    const float along = (upper * upper - lower * lower + d * d) / (2 * d);
    const float off = std::sqrt((std::max)(upper * upper - along * along, 0.0f)) * side;
    b = { a.x + ux * d, a.y + uy * d };
    return { a.x + ux * along - uy * off, a.y + uy * along + ux * off };
}

Pose Cheetah(float phase)
{
    const float turn = 2 * kPi * phase, gathered = std::cos(turn); // -1: stretched
    const float y = -3 * std::sin(2 * turn + 0.2f * kPi);
    const P hip { 96 + 7 * gathered, 82 + y + 2 * gathered }, middle { 131, 75 + y - 9 * gathered }, shoulder { 164 - 6 * gathered, 80 + y - gathered };
    Pose p;
    const auto add = [&](const std::vector<Limb>& limbs) { p.limbs.insert(p.limbs.end(), limbs.begin(), limbs.end()); };
    add(Smooth({ hip, middle, shoulder }, { 11.5f, 9.6f, 13.5f }));
    add({ { Add(shoulder, -8, 3), 12.5f, Add(shoulder, 8, -3), 9.5f } });
    const P nape = Add(shoulder, 27, -17 - 2 * gathered);
    add({ { Add(shoulder, 3, -3), 10, nape, 6.6f } });
    add({ { Add(nape, -1, -1), 7.6f, Add(nape, 6, 1), 6.6f }, { Add(nape, 6, 2.5f), 5, Add(nape, 13, 4.5f), 3.6f } }); // head
    add({ { Add(nape, -3, -6), 3, Add(nape, -4.5f, -9.5f), 2 } });                                                    // ear
    const float swing = std::sin(turn - 1);
    const P end = Add(hip, -72, -14 + 13 * std::sin(turn - 1.8f));
    add(Smooth({ Add(hip, -6, -5), Add(hip, -24, -8 + 4 * swing), Add(hip, -49, -3 + 9 * swing), end }, { 5, 3.4f, 3, 3.4f }));
    for (int far = 0; far < 2; ++far)
    {
        const Step hind = Along(kHind, phase + 0.09f * far), fore = Along(kFore, phase + 0.09f * far);
        const P top = Add(hip, 3.0f * far, 2);
        const float heel = kPi / 2 + hind.lean * 0.62f;
        const P shank { 23 * std::cos(heel), -23 * std::sin(heel) }; // from the toe up
        P hock { top.x + hind.x + shank.x, kGround - 2.2f - hind.height + shank.y };
        const P knee = Knee(top, hock, 30, 29, -1);
        const P toe = Add(hock, -shank.x, -shank.y);
        add(Chain({ top, knee, hock, toe }, { 11, 6.6f, 3.5f, 2.6f }));
        const bool down = hind.height < 3;
        add({ { toe, 2.6f, Add(toe, down ? 6.5f : 4, down ? 0 : 5.0f), 2.3f } });

        const P joint = Add(shoulder, 2 + 3.0f * far, 5);
        P wrist { joint.x + fore.x, kGround - 2.2f - fore.height };
        const P elbow = Knee(joint, wrist, 25, 34, 1);
        add(Chain({ joint, elbow, wrist }, { 8.5f, 5, 2.7f }));
        add({ { wrist, 2.7f, Add(wrist, 6, fore.height < 3 ? 0 : 3.0f), 2.4f } });
    }
    constexpr P coat[] = { { -.05f, -5 }, { .1f, 2 },   { .33f, -5 }, { .5f, 2 },  { .75f, -4.5f }, { .95f, 1.5f },
                           { 1.2f, -4.5f }, { 1.4f, 2 }, { 1.62f, -5 }, { 1.85f, 1 }, { 2, -6 } }; // along the back, down from it
    for (const P& s : coat)
        p.spots.push_back(Add(s.x <= 1 ? Lerp(hip, middle, s.x) : Lerp(middle, shoulder, s.x - 1), 0, s.y));
    return p;
}

// One round of kRound seconds: a sprint, the cheetah gathers itself, a burst with a boom at its start, slower again
constexpr double kRound = 4, kBoom = 3.02;
constexpr float kSpeed = 150, kStride = .52f, kSize = .3f; // dp a second, seconds a stride
constexpr float kStart = -100, kBeyond = 140;              // a crossing begins and ends this far outside the box

float Pace(double t)
{
    t -= kRound * std::floor(t / kRound);
    if (t < 2.6)
        return 1;
    if (t < 2.9)
        return 1 - .25f * Ease((t - 2.6) / .3);
    return t < 3.6 ? 2.8f : 2.8f - 1.8f * Ease((t - 3.6) / .4);
}

struct Way
{
    double x = 0, phase = 0; // dp run and strides made since 0 s
};

Way Run(double t)
{
    constexpr int kSteps = 960;
    static const std::vector<Way> round = [] {
        std::vector<Way> out(kSteps + 1);
        for (int k = 0; k < kSteps; ++k)
        {
            const double step = kRound / kSteps, pace = Pace((k + .5) * step);
            out[k + 1] = { out[k].x + step * kSpeed * pace, out[k].phase + step * std::pow(pace, .6) / kStride };
        }
        return out;
    }();
    const double rounds = std::floor(t / kRound), at = (t / kRound - rounds) * kSteps;
    const int k = (std::min)(static_cast<int>(at), kSteps - 1);
    const Way &a = round[k], &b = round[k + 1], &all = round.back();
    return { rounds * all.x + a.x + (at - k) * (b.x - a.x), rounds * all.phase + a.phase + (at - k) * (b.phase - a.phase) };
}

using Colour = Rml::ColourbPremultiplied;
constexpr Rml::byte kInk[3] = { 13, 12, 12 };

// Premultiplied; on the title bar's ink
Colour Seen(int r, int g, int b, float alpha)
{
    const auto one = [&](int c) { return static_cast<Rml::byte>(c * alpha + .5f); };
    return { one(r), one(g), one(b), one(255) };
}

// The outline with one pixel of fade around it: the target has no multisampling. In pixels
void Draw(Rml::Mesh& mesh, const Limb& limb, Colour colour)
{
    const float dx = limb.b.x - limb.a.x, dy = limb.b.y - limb.a.y, length = std::hypot(dx, dy);
    const bool inside = length <= std::abs(limb.ra - limb.rb) + 0.001f; // one circle holds the other
    const Limb l = !inside ? limb : limb.ra >= limb.rb ? Dot(limb.a, limb.ra) : Dot(limb.b, limb.rb);
    const float along = inside ? 0 : std::atan2(dy, dx);
    const float open = inside ? kPi / 2 : std::acos(std::clamp((l.ra - l.rb) / length, -1.0f, 1.0f)); // where the straight sides touch
    constexpr int kArc = 7;
    const int first = static_cast<int>(mesh.vertices.size());
    const Colour clear(0, 0, 0, 0);
    const auto arc = [&](P centre, float r, float from, float to) {
        for (int k = 0; k <= kArc; ++k)
        {
            const float angle = Lerp(from, to, static_cast<float>(k) / kArc);
            const Rml::Vector2f out(std::cos(angle), std::sin(angle)), at(centre.x, centre.y);
            mesh.vertices.push_back({ at + out * (std::max)(r - .5f, 0.0f), colour, {} });
            mesh.vertices.push_back({ at + out * (r + .5f), clear, {} });
        }
    };
    arc(l.b, l.rb, along - open, along + open);
    arc(l.a, l.ra, along + open, along + 2 * kPi - open);
    constexpr int kPoints = 2 * (kArc + 1);
    for (int k = 0; k < kPoints; ++k)
    {
        const int a = first + 2 * k, b = first + 2 * ((k + 1) % kPoints);
        if (k > 0 && k + 1 < kPoints)
            mesh.indices.insert(mesh.indices.end(), { first, a, b });
        mesh.indices.insert(mesh.indices.end(), { a, a + 1, b + 1, a, b + 1, b });
    }
}

// An ellipse's line, faded the same way
void Ring(Rml::Mesh& mesh, P centre, float rx, float ry, float width, Colour colour)
{
    constexpr int kSides = 40;
    const int first = static_cast<int>(mesh.vertices.size());
    const Colour clear(0, 0, 0, 0);
    for (int k = 0; k < kSides; ++k)
    {
        const float angle = 2 * kPi * k / kSides;
        Rml::Vector2f on(centre.x + rx * std::cos(angle), centre.y + ry * std::sin(angle)), out(std::cos(angle) / rx, std::sin(angle) / ry);
        out = out.Normalise();
        const float half = width / 2;
        mesh.vertices.push_back({ on - out * (half + .5f), clear, {} });
        mesh.vertices.push_back({ on - out * (std::max)(half - .5f, 0.0f), colour, {} });
        mesh.vertices.push_back({ on + out * (std::max)(half - .5f, 0.0f), colour, {} });
        mesh.vertices.push_back({ on + out * (half + .5f), clear, {} });
        const int a = first + 4 * k, b = first + 4 * ((k + 1) % kSides);
        for (int band = 0; band < 3; ++band)
            mesh.indices.insert(mesh.indices.end(), { a + band, a + band + 1, b + band + 1, a + band, b + band + 1, b + band });
    }
}

double g_time = 0; // one Ui at a time
bool g_still = false;

class Figure : public Rml::Element
{
  public:
    using Rml::Element::Element;

  protected:
    void OnRender() override
    {
        const Rml::Vector2f size = GetBox().GetSize();
        const float dp = size.y / 48, width = size.x / dp; // dp: pixels in one
        if (dp <= 0 || width <= 0)
            return;
        Rml::Mesh mesh;
        const auto cheetah = [&](double phase, double x, Colour colour, bool spots) {
            const Pose pose = Cheetah(static_cast<float>(phase - std::floor(phase)));
            const auto at = [&](P p) { return P { (static_cast<float>(x) + p.x * kSize) * dp, (4 + p.y * kSize) * dp }; };
            const auto thick = [&](float r) { return (std::max)(r * kSize, .6f) * dp; };
            for (const Limb& l : pose.limbs)
                Draw(mesh, { at(l.a), thick(l.ra), at(l.b), thick(l.rb) }, colour);
            for (size_t k = 0; spots && k < pose.spots.size(); ++k)
                Draw(mesh, Dot(at(pose.spots[k]), .7f * dp), Seen(kInk[0], kInk[1], kInk[2], 1));
        };

        const int first = static_cast<int>(mesh.vertices.size()); // the ground
        const float ground = std::round(45 * dp), under = ground + (std::max)(std::round(dp), 1.0f);
        for (const Rml::Vector2f at : { Rml::Vector2f(0, ground), Rml::Vector2f(size.x, ground), Rml::Vector2f(size.x, under), Rml::Vector2f(0, under) })
            mesh.vertices.push_back({ at, Seen(58, 51, 48, 1), {} });
        mesh.indices.insert(mesh.indices.end(), { first, first + 1, first + 2, first, first + 2, first + 3 });

        const Way now = Run(g_time);
        const double crossing = width + kBeyond - kStart, begun = crossing * std::floor(now.x / crossing);
        const double x = g_still ? width * .3 : kStart + now.x - begun;
        const float pace = g_still ? 1 : Pace(g_time);
        if (pace > 1.3f)
            for (int k = 0; k < 4; ++k)
            {
                constexpr float kLines[4][2] = { { 14, 90 }, { 22, 150 }, { 29, 110 }, { 36, 70 } }; // height, length
                const float from = static_cast<float>(x) + 8, y = kLines[k][0] * dp;
                Draw(mesh, { { (from - kLines[k][1]) * dp, y }, .75f * dp, { from * dp, y }, .75f * dp }, Seen(37, 224, 240, (std::min)((pace - 1.3f) / 1.3f, 1.0f) * (.35f + .15f * k)));
            }
        const double round = std::floor((g_time - kBoom) / kRound), age = g_time - kBoom - round * kRound;
        for (const double other : { 0.0, crossing }) // one made just before the cheetah left stays till it is over
            for (int k = 0; k < 3 && !g_still; ++k)
            {
                const float q = static_cast<float>(std::clamp((age - k * .09) / .65, 0.0, 1.0));
                if (q <= 0 || q >= 1)
                    continue;
                const float centre = static_cast<float>(kStart + Run(g_time - age).x - begun + other) + 62 - k * 12, line = (2.2f - .5f * k) * dp;
                Ring(mesh, { (centre + 2.5f) * dp, 24 * dp }, (3 + 12 * q) * dp, (8 + 30 * q) * dp, line, Seen(232, 17, 60, (1 - q) * .9f));
                Ring(mesh, { centre * dp, 24 * dp }, (3 + 12 * q) * dp, (8 + 30 * q) * dp, line, Seen(37, 224, 240, (1 - q) * .9f));
            }

        // the pictures between, oldest first; the two oldest only in a burst
        constexpr struct
        {
            float ago, back;
            int r, g, b;
        } kBehind[] = { { .25f, 55, 15, 49, 56 }, { .20f, 44, 18, 65, 74 }, { .15f, 33, 21, 92, 102 }, { .10f, 22, 27, 143, 153 }, { .05f, 11, 37, 224, 240 } };
        const float burst = std::clamp((pace - 1) / 1.2f, 0.0f, 1.0f);
        for (const auto& b : kBehind)
        {
            const float seen = b.ago > .17f ? burst : 1;
            if (seen <= 0)
                continue;
            const auto faded = [&](int c, int k) { return static_cast<int>(Lerp(kInk[k], static_cast<float>(c), seen)); }; // the limbs lie over each other: solid
            const Way then = Run(g_time - b.ago);
            cheetah(g_still ? 1.3 - b.ago * 2 : then.phase, (g_still ? x : x + then.x - now.x) - b.back * kSize * pace, Seen(faded(b.r, 0), faded(b.g, 1), faded(b.b, 2), 1), false);
        }
        cheetah(g_still ? .3 : now.phase, x, Seen(255, 106, 19, 1), true);
        GetRenderManager()->MakeGeometry(std::move(mesh)).Render(GetAbsoluteOffset(Rml::BoxArea::Content));
    }
};
} // namespace

std::unique_ptr<Rml::ElementInstancer> RegisterFigure()
{
    auto instancer = std::make_unique<Rml::ElementInstancerGeneric<Figure>>();
    Rml::Factory::RegisterElementInstancer("figure", instancer.get());
    return instancer;
}

void SetFigureTime(double seconds, bool still) { g_time = seconds, g_still = still; }
