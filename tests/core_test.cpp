// Clock and Timeline.
#include "check.h"
#include "core/Clock.h"
#include "core/Timeline.h"

#include <cmath>

static bool Near(double a, double b) { return std::abs(a - b) < 1e-9; }

static void ClockTimelines()
{
    double t = 100;
    Clock clock([&] { return t; });
    clock.Seek(0);
    t += 2;
    CHECK(Near(clock.Now(), 2)); // no sound: the counter
    clock.Pause();
    t += 5;
    CHECK(Near(clock.Now(), 2) && clock.Paused());
    clock.Resume();
    t += 1;
    CHECK(Near(clock.Now(), 3));
    clock.Seek(60);
    CHECK(Near(clock.Now(), 60));
    clock.Seek(10, true); // back, waiting for sound
    t += 1;
    CHECK(Near(clock.Now(), 10));
    clock.Sync(10.02, t); // first sample heard
    t += 0.5;
    CHECK(Near(clock.Now(), 10.52));
    // The device runs slower than the counter: no step back, it stands until the sound catches up.
    clock.Sync(10.50, t);
    CHECK(Near(clock.Now(), 10.52));
    t += 0.03;
    CHECK(Near(clock.Now(), 10.53));
    // A device 0.1 % fast for ten minutes: the clock follows it, not the counter.
    double media = 10.53, previous = clock.Now();
    bool steady = true;
    for (int i = 0; i < 60000; ++i)
    {
        t += 0.01;
        media += 0.01001;
        clock.Sync(media, t);
        steady = steady && clock.Now() >= previous;
        previous = clock.Now();
    }
    CHECK(steady && Near(previous, media));
    clock.Release(); // not held: nothing
    CHECK(Near(clock.Now(), media));
}

static void ClockRates()
{
    double t = 0;
    Clock clock([&] { return t; });
    clock.Seek(0);
    t += 1;
    clock.SetRate(2); // no jump
    CHECK(Near(clock.Now(), 1) && clock.Rate() == 2);
    t += 1;
    CHECK(Near(clock.Now(), 3));
    clock.SetRate(0.5);
    t += 2;
    CHECK(Near(clock.Now(), 4));
    clock.Pause();
    clock.SetRate(4);
    t += 1;
    CHECK(Near(clock.Now(), 4));
    clock.Resume();
    t += 0.5;
    CHECK(Near(clock.Now(), 6));
    clock.Seek(10, true);
    clock.SetRate(3);
    t += 1;
    CHECK(Near(clock.Now(), 10));
    clock.Release();
    t += 1;
    CHECK(Near(clock.Now(), 13));
    clock.SetRate(100);
    CHECK(clock.Rate() == 4);
    clock.SetRate(0);
    CHECK(clock.Rate() == 0.25);
    // With sound the heard sample decides how fast the clock runs, not the speed just asked for.
    clock.Seek(0, true);
    clock.SetRate(1);
    clock.Sync(1, t, 1);
    clock.SetRate(2);
    t += 0.01;
    CHECK(Near(clock.Now(), 1.01));
    clock.Sync(1.02, t, 2);
    t += 0.01;
    CHECK(Near(clock.Now(), 1.04));
    clock.Release(); // the device went: on at the speed asked for
    clock.SetRate(4);
    t += 0.01;
    CHECK(Near(clock.Now(), 1.08));
}

// Two streams, pictures every 40 ms and sound every 20 ms, read in file order.
static void Timelines()
{
    Timeline line;
    double video = 0, audio = 0; // the file's decode times
    const auto v = [&](double t) { return t + line.Place(0, t, 0.04); };
    const auto a = [&](double t) { return t + line.Place(1, t, 0.02); };
    const auto run = [&](int pictures, double jump, double expected)
    {
        double worst = 0;
        for (int i = 0; i < pictures; ++i, expected += 0.04)
        {
            worst = std::max(worst, std::abs(v(video + jump) - expected));
            worst = std::max(worst, std::abs(a(audio + jump) - expected));
            worst = std::max(worst, std::abs(a(audio + jump + 0.02) - expected - 0.02));
            video += 0.04;
            audio += 0.04;
        }
        return worst < 0.05;
    };
    CHECK(run(100, 0, 0));
    // one damaged timestamp, forward and back, costs nothing
    CHECK(Near(v(video + 1000), video));
    video += 0.04;
    audio += 0.04; // the sound of that picture
    CHECK(run(50, 0, video));
    v(0);
    video += 0.04;
    audio += 0.04;
    CHECK(run(50, 0, video));
    // the whole rest jumps forward, then back: the timeline goes on
    CHECK(run(100, 3600, video));
    CHECK(run(100, -video + 1, video));
    CHECK(run(100, 0, video)); // and the first times are right again

    // a step back of a few seconds (files joined together)
    line.Reset();
    video = audio = 0;
    CHECK(run(50, 0, 0));
    CHECK(run(50, -2, 2));

    // sound that pauses for 30 s, or starts late, shifts nothing
    line.Reset();
    CHECK(Near(a(0), 0));
    for (double t = 0; t < 30.5; t += 0.04)
        CHECK(Near(v(t), t));
    CHECK(Near(a(30), 30));
    line.Reset();
    for (double t = 0; t < 30; t += 0.04)
        v(t);
    CHECK(Near(a(30), 30));
    // nor do pictures that pause while the sound goes on
    for (double t = 30; t < 50; t += 0.02)
        CHECK(Near(a(t), t));
    CHECK(Near(v(50), 50));

    // a silent recording that stands still for a minute: as long as the container says; past its end: damaged
    line.Reset(100);
    CHECK(Near(v(0), 0) && Near(v(60), 60) && Near(v(60.04), 60.04));
    CHECK(Near(v(5000), 60.08) && Near(v(60.12), 60.12));

    // after a seek the file's own times
    line.Reset();
    CHECK(Near(v(500), 500));
    // the same place again with another track: the offset stays
    CHECK(Near(v(1500), 500.04));
    line.Forget();
    CHECK(Near(a(1499), 499.04));

    // a live stream that lost 4 s of both goes straight on; sound a little ahead of the picture is no gap
    line.Reset(0, 1.5);
    CHECK(Near(v(100), 100) && Near(a(101), 101) && Near(v(100.04), 100.04));
    const double on = v(104.08);
    CHECK(on < 101.2 && Near(v(104.12), on + 0.04) && a(105.02) < 102.2);
}

int main()
{
    ClockTimelines();
    ClockRates();
    Timelines();
    return Report("core_test");
}
