#include "Figure.h"

#include <RmlUi/Core.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <vector>

// Units: dp in a box of 280 x 150, y down, facing right.
namespace
{
constexpr float kPi = 3.14159265f, kGround = 134;
constexpr int kFeathers = 10;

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
enum Part { Body, Neck, Head, Ear, Tail, TailFan, Leg, Foot = Leg + 2, Arm = Foot + 2, Hand = Arm + 2, Feathers = Hand + 2, Spots = Feathers + 2, Parts };
// Every animal gives each part the same number of limbs
using Pose = std::array<std::vector<Limb>, Parts>;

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

// Feathers not grown yet: points along the limb
std::vector<Limb> Bare(P a, P b, P c)
{
    std::vector<Limb> out;
    for (int k = 0; k < kFeathers; ++k)
    {
        const float t = 2.0f * k / (kFeathers - 1);
        out.push_back(Dot(t < 1 ? Lerp(a, b, t) : Lerp(b, c, t - 1), 0.8f));
    }
    return out;
}

Pose Cheetah(float phase)
{
    const float turn = 2 * kPi * phase, gathered = std::cos(turn); // -1: stretched
    const float y = -3 * std::sin(2 * turn + 0.2f * kPi);
    const P hip { 96 + 7 * gathered, 82 + y + 2 * gathered }, middle { 131, 75 + y - 9 * gathered }, shoulder { 164 - 6 * gathered, 80 + y - gathered };
    Pose p;
    p[Body] = Smooth({ hip, middle, shoulder }, { 11.5f, 9.6f, 13.5f });
    p[Body].push_back({ Add(shoulder, -8, 3), 12.5f, Add(shoulder, 8, -3), 9.5f });
    const P nape = Add(shoulder, 27, -17 - 2 * gathered);
    p[Neck] = { { Add(shoulder, 3, -3), 10, nape, 6.6f } };
    p[Head] = { { Add(nape, -1, -1), 7.6f, Add(nape, 6, 1), 6.6f }, { Add(nape, 6, 2.5f), 5, Add(nape, 13, 4.5f), 3.6f } };
    p[Ear] = { { Add(nape, -3, -6), 3, Add(nape, -4.5f, -9.5f), 2 } };
    const float swing = std::sin(turn - 1);
    const P end = Add(hip, -72, -14 + 13 * std::sin(turn - 1.8f));
    p[Tail] = Smooth({ Add(hip, -6, -5), Add(hip, -24, -8 + 4 * swing), Add(hip, -49, -3 + 9 * swing), end }, { 5, 3.4f, 3, 3.4f });
    p[TailFan].assign(3, Dot(end, 1));
    for (int far = 0; far < 2; ++far)
    {
        const Step hind = Along(kHind, phase + 0.09f * far), fore = Along(kFore, phase + 0.09f * far);
        const P top = Add(hip, 3.0f * far, 2);
        const float heel = kPi / 2 + hind.lean * 0.62f;
        const P shank { 23 * std::cos(heel), -23 * std::sin(heel) }; // from the toe up
        P hock { top.x + hind.x + shank.x, kGround - 2.2f - hind.height + shank.y };
        const P knee = Knee(top, hock, 30, 29, -1);
        const P toe = Add(hock, -shank.x, -shank.y);
        p[Leg + far] = Chain({ top, knee, hock, toe }, { 11, 6.6f, 3.5f, 2.6f });
        const bool down = hind.height < 3;
        p[Foot + far] = { { toe, 2.6f, Add(toe, down ? 6.5f : 4, down ? 0 : 5.0f), 2.3f } };

        const P joint = Add(shoulder, 2 + 3.0f * far, 5);
        P wrist { joint.x + fore.x, kGround - 2.2f - fore.height };
        const P elbow = Knee(joint, wrist, 25, 34, 1);
        p[Arm + far] = Chain({ joint, elbow, wrist }, { 8.5f, 5, 2.7f });
        p[Hand + far] = { { wrist, 2.7f, Add(wrist, 6, fore.height < 3 ? 0 : 3.0f), 2.4f } };
        p[Feathers + far] = Bare(joint, elbow, wrist);
    }
    constexpr P coat[] = { { -.05f, -5 }, { .1f, 2 },   { .33f, -5 }, { .5f, 2 },  { .75f, -4.5f }, { .95f, 1.5f },
                           { 1.2f, -4.5f }, { 1.4f, 2 }, { 1.62f, -5 }, { 1.85f, 1 }, { 2, -6 } }; // along the back, down from it
    for (const P& s : coat)
        p[Spots].push_back(Dot(Add(s.x <= 1 ? Lerp(hip, middle, s.x) : Lerp(middle, shoulder, s.x - 1), 0, s.y), 1.7f));
    return p;
}

// flare 0: level flight; 1: upright, braking
Pose Hawk(float phase, float flare)
{
    const float turn = 2 * kPi * phase;
    const P centre { 138, 84 - 4 * std::cos(turn) * (1 - flare) + 4 * flare };
    const float tilt = Lerp(-.08f, -1.05f, flare), look = tilt * 0.35f;
    const auto turned = [](P o, float angle, float x, float y) { return P { o.x + x * std::cos(angle) - y * std::sin(angle), o.y + x * std::sin(angle) + y * std::cos(angle) }; };
    const auto at = [&](float x, float y) { return turned(centre, tilt, x, y); };
    const P hip = at(-15, 1), shoulder = at(13, 0), skull = at(27, -4);
    const auto face = [&](float x, float y) { return turned(skull, look, x, y); };
    Pose p;
    p[Body] = Smooth({ hip, at(0, 1), shoulder }, { 7, 10, 9.5f });
    p[Body].push_back({ at(6, 2), 9.6f, at(15, -1), 8 });
    p[Neck] = { { shoulder, 8.5f, skull, 6.6f } };
    p[Head] = { { skull, 7, face(3, 0), 6.3f }, { face(7, 0), 4, face(12.5f, 4), 1.3f } };
    p[Ear] = { { face(-2, -3), 3, face(-4, -4), 3 } };
    p[Tail] = Smooth({ hip, at(-18, 1), at(-26, 1), at(-36, 1.5f) }, { 6.5f, 5.2f, 4.6f, 4 });
    for (int k = -1; k <= 1; ++k)
        p[TailFan].push_back({ at(-19, 1), 3, at(-46 + 2.0f * std::abs(k), k * Lerp(6, 10, flare) + 1), 3.2f });
    for (int n = 0; n < 2; ++n)
    {
        const float far = static_cast<float>(n), beat = turn - 0.06f * kPi * far;
        const float up = std::sin(beat), lag = std::cos(beat);
        const float raised = Lerp(.95f, 1, (Lerp(up, .75f + .25f * up, flare) + 1) / 2) * Lerp(up, .75f + .25f * up, flare);
        const P joint = at(9 + 4 * far, -4);
        const P elbow = Add(joint, -9 + 13 * far, -15 * raised - 3);
        const P wrist = Add(elbow, 9 + 7 * far, -18 * (raised - .12f * lag));
        const P tip = Add(wrist, -17 + 20 * far, -24 * (raised - .30f * lag));
        p[Arm + n] = Chain({ joint, elbow, wrist }, { 6.5f, 4.6f, 3.6f });
        p[Hand + n] = { { wrist, 3.4f, tip, 1.6f } };
        const float length = (std::max)(std::hypot(tip.x - wrist.x, tip.y - wrist.y), 0.001f);
        const P outward { (tip.x - wrist.x) / length, (tip.y - wrist.y) / length };
        for (int k = 0; k < kFeathers; ++k)
        {
            const float t = static_cast<float>(k) / (kFeathers - 1);
            const P root = t < .5f ? Lerp(joint, elbow, t * 2) : t < .75f ? Lerp(elbow, wrist, (t - .5f) * 4) : Lerp(wrist, tip, (t - .75f) * 2.2f);
            const P way = Lerp(P { -1, .18f }, outward, std::pow((std::max)(0.0f, (t - .45f) / .55f), 1.2f) * .85f); // the inner ones trail
            const float reach = Lerp(25, 30, t) / (std::max)(std::hypot(way.x, way.y), 0.001f);
            p[Feathers + n].push_back({ root, Lerp(5.5f, 4.6f, t), Add(root, way.x * reach, way.y * reach), Lerp(4.6f, 2.1f, t) });
        }
        const P thigh = at(-6 + 4 * far, 8);
        const P knee = Lerp(at(-14 + 3 * far, 11), Add(thigh, 4 + 6 * far, 10), flare), claw = Lerp(at(-24 + 3 * far, 9), Add(thigh, 5 + 9 * far, 24), flare);
        p[Leg + n] = Chain({ thigh, knee, Lerp(knee, claw, .5f), claw }, { 5.5f, 3.8f, 2.2f, 1.8f });
        p[Foot + n] = { { claw, 1.9f, Add(claw, Lerp(-3, 6, flare), 2), 1.5f } };
    }
    p[Spots].assign(11, Dot(at(0, 1), 0));
    return p;
}

Pose Man(float phase, float lean)
{
    const float bob = 1.6f * std::cos(4 * kPi * phase);
    const P hip { 136, 86 + bob }, middle { 137.5f + lean * 4, 71 + bob }, shoulder { 139 + lean * 10, 56 + bob }, skull = Add(shoulder, 2.5f + lean * 4, -21);
    Pose p;
    p[Body] = Smooth({ hip, middle, shoulder }, { 7.8f, 7.6f, 9.2f });
    p[Body].push_back({ Add(shoulder, -1, 1), 8.6f, Add(shoulder, 1.5f, 8), 8.2f });
    p[Neck] = { { Add(shoulder, -.5f, -4), 5.2f, Add(skull, -1.5f, 4), 4.4f } };
    p[Head] = { { Add(skull, -.8f, -1.6f), 7.8f, Add(skull, 2.6f, 4), 4.6f }, { Add(skull, 4, .6f), 3, Add(skull, 7.6f, 1.6f), 1.2f } };
    p[Ear] = { { Add(skull, -1.6f, -2.2f), 7.4f, Add(skull, -.6f, -2.6f), 7.4f } };
    p[Tail].assign(12, Dot(hip, 4));
    p[TailFan].assign(3, Dot(hip, 3));
    float lowest = 0;
    for (int n = 0; n < 2; ++n)
    {
        const float turn = 2 * kPi * phase + kPi * n;
        const auto down = [](P from, float angle, float length) { return Add(from, length * std::sin(angle), length * std::cos(angle)); };
        const float thigh = .46f * std::sin(turn), shin = thigh - .16f - .95f * std::pow((std::max)(0.0f, std::cos(turn - .25f)), 1.6f);
        const P top = Add(hip, 0, 2), knee = down(top, thigh, 23), ankle = down(knee, shin, 22);
        p[Leg + n] = Chain({ top, knee, Add(Lerp(knee, ankle, .45f), -.8f, 0), ankle }, { 7, 5, 4.5f, 3 });
        const float sole = -shin * .9f;
        const P toe = Add(ankle, 8.5f * std::cos(sole), 1.8f + 8.5f * std::sin(sole));
        p[Foot + n] = { { Add(ankle, -1.5f, 1.2f), 2.9f, toe, 2.1f } };
        lowest = (std::max)({ lowest, ankle.y + 4.1f, toe.y + 2.1f });
        const float upper = -.62f * std::sin(turn) - .08f, lower = upper + .22f + .35f * (std::max)(0.0f, -std::sin(turn));
        const P joint = Add(shoulder, 0, 1), elbow = down(joint, upper, 18), wrist = down(elbow, lower, 16);
        p[Arm + n] = Chain({ joint, elbow, wrist }, { 5.2f, 3.8f, 2.9f });
        p[Hand + n] = { { wrist, 3, down(wrist, lower, 4), 2.5f } };
        p[Feathers + n] = Bare(joint, elbow, wrist);
    }
    p[Spots].assign(11, Dot(middle, 0));
    for (auto& part : p) // the lower foot stands on the ground
        for (Limb& l : part)
            l.a.y += kGround - lowest, l.b.y += kGround - lowest;
    return p;
}

Pose Between(const Pose& a, const Pose& b, float t)
{
    Pose out = a;
    for (int part = 0; part < Parts; ++part)
        for (size_t k = 0; k < (std::min)(a[part].size(), b[part].size()); ++k)
        {
            const Limb &x = a[part][k], &y = b[part][k];
            out[part][k] = { Lerp(x.a, y.a, t), Lerp(x.ra, y.ra, t), Lerp(x.b, y.b, t), Lerp(x.rb, y.rb, t) };
        }
    return out;
}

constexpr double kLoop = 8;

Pose At(double t)
{
    t -= kLoop * std::floor(t / kLoop);
    const auto run = [&] { return Cheetah(static_cast<float>(t / .52)); };
    const auto fly = [&](float flare) { return Hawk(static_cast<float>(t / .62), flare); };
    const auto walk = [&](float lean) { return Man(static_cast<float>(t), lean); };
    if (t < 2.2)
        return run();
    if (t < 2.75)
        return Between(run(), fly(0), Ease((t - 2.2) / .55));
    if (t < 4.9)
        return fly(Ease((t - 4.3) / .6));
    if (t < 5.4)
        return Between(fly(1), walk(0), Ease((t - 4.9) / .5));
    if (t < 7.4)
        return walk(1.5f * Ease((t - 7) / .4));
    return Between(walk(1.5f), run(), Ease((t - 7.4) / .6));
}

// The outline with one pixel of fade around it: the target has no multisampling
void Draw(Rml::Mesh& mesh, const Limb& limb, float scale, float shift, Rml::ColourbPremultiplied colour)
{
    const float dx = limb.b.x - limb.a.x, dy = limb.b.y - limb.a.y, length = std::hypot(dx, dy);
    const bool inside = length <= std::abs(limb.ra - limb.rb) + 0.001f; // one circle holds the other
    const Limb l = !inside ? limb : limb.ra >= limb.rb ? Dot(limb.a, limb.ra) : Dot(limb.b, limb.rb);
    const float along = inside ? 0 : std::atan2(dy, dx);
    const float open = inside ? kPi / 2 : std::acos(std::clamp((l.ra - l.rb) / length, -1.0f, 1.0f)); // where the straight sides touch
    constexpr int kArc = 9;
    const int first = static_cast<int>(mesh.vertices.size());
    const Rml::ColourbPremultiplied clear(0, 0, 0, 0);
    const auto arc = [&](P centre, float r, float from, float to) {
        for (int k = 0; k <= kArc; ++k)
        {
            const float angle = Lerp(from, to, static_cast<float>(k) / kArc);
            const Rml::Vector2f out(std::cos(angle), std::sin(angle)), at((centre.x + shift) * scale, centre.y * scale);
            mesh.vertices.push_back({ at + out * (std::max)(r * scale - .5f, 0.0f), colour, {} });
            mesh.vertices.push_back({ at + out * (r * scale + .5f), clear, {} });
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

double g_time = 0; // one Ui at a time

class Figure : public Rml::Element
{
  public:
    using Rml::Element::Element;

  protected:
    bool GetIntrinsicDimensions(Rml::Vector2f& dimensions, float& ratio) override
    {
        dimensions = { 280, 150 };
        ratio = 280.0f / 150;
        return true;
    }
    void OnRender() override
    {
        const float scale = GetBox().GetSize().x / 280;
        // oldest first; the older, the nearer to the orange behind it
        const struct
        {
            float ago, back;
            Rml::ColourbPremultiplied colour;
        } pictures[] = { { .15f, 33, { 177, 157, 111, 255 } }, { .10f, 22, { 107, 190, 176, 255 } }, { .05f, 11, { 37, 224, 240, 255 } }, { 0, 0, { 13, 12, 12, 255 } } };
        Rml::Mesh mesh;
        for (const auto& picture : pictures)
        {
            const Pose pose = At(g_time - picture.ago);
            for (int part = 0; part < Spots; ++part)
                for (const Limb& l : pose[part])
                    Draw(mesh, l, scale, 16 - picture.back, picture.colour);
            if (picture.ago == 0)
                for (const Limb& l : pose[Spots])
                    if (l.ra > .3f)
                        Draw(mesh, l, scale, 16, { 255, 106, 19, 255 });
        }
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

void SetFigureTime(double seconds) { g_time = seconds; }
