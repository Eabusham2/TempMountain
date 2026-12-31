#include "core.h"

#include <cmath>
#include <cstdio>
#include <numeric>

using namespace mtn;

static int failures = 0;
#define CHECK(x) \
    do { if (!(x)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)
static bool near(double a, double b, double eps = 1e-6) { return std::fabs(a - b) < eps; }
static double sum(const Bins& b) { return std::accumulate(b.seconds.begin(), b.seconds.end(), 0.0); }

int main() {
    {   // Time is weighted by how long each reading lasted, not by sample count.
        Histogram h(0.125);
        CHECK(h.empty());
        for (int i = 0; i < 1000; ++i) h.add(50, 0.001);
        h.add(60, 3);
        CHECK(near(h.totalSeconds(), 4) && h.samples() == 1001);
        CHECK(near(h.min(), 50) && near(h.max(), 60) && near(h.average(), 57.5) && near(h.last(), 60));
        Bins b = h.bins(1);
        CHECK(b.first == 50 && b.seconds.size() == 11);
        CHECK(near(b.seconds[0], 1) && near(b.seconds[10], 3) && near(b.seconds[5], 0));
        CHECK(near(b.center(tallest(b)), 60));
        h.add(45, 1);  // grows to the left
        CHECK(h.bins(1).first == 45 && near(sum(h.bins(1)), 5) && near(sum(h.bins(5)), 5));
        CHECK(!h.add(NAN, 1) && !h.add(1, -1) && h.samples() == 1002);
        h.clear();
        CHECK(h.empty() && h.bins(1).seconds.empty());
    }
    {   // Bins are centred: 59.5 up to (not including) 60.5 is "60".
        Histogram h(0.125);
        h.add(59.5, 1);
        h.add(60.375, 1);
        h.add(60.5, 1);
        Bins b = h.bins(1);
        CHECK(b.first == 60 && near(b.seconds[0], 2) && near(b.seconds[1], 1));
    }
    {   // Extreme spread stays bounded in memory and loses no time.
        Histogram h(0.1);
        h.add(0, 1);
        h.add(5e8, 2);
        h.add(-3, 1);
        CHECK(near(sum(h.bins(1)), 4) && h.bins(1).seconds.size() < 60001);
    }
    {   // Save and load.
        Histogram h(0.125), r;
        h.add(40.25, 1.5);
        h.add(71, 2.25);
        CHECK(Histogram::deserialize(h.serialize(), r));
        CHECK(near(r.min(), 40.25) && near(r.max(), 71) && near(r.totalSeconds(), 3.75) && r.samples() == 2);
        CHECK(r.bins(1).seconds == h.bins(1).seconds);
        CHECK(!Histogram::deserialize("", r) && !Histogram::deserialize("TempMountain 1\n0 0 0", r));
        CHECK(!Histogram::deserialize("TempMountain 1\n1 0 0 0 1 1 1\n0 1\n999999999 1\n", r));
        CHECK(!Histogram::deserialize("garbage 1 2 3", r));
    }
    {   // Smoothing preserves total time.
        Bins b;
        b.first = 10;
        b.seconds = {0, 5, 0, 1};
        Bins s = smooth(b, 1.5);
        CHECK(near(sum(s), 6) && s.first < b.first);
        CHECK(smooth(b, 0).seconds == b.seconds);
    }
    {   // Never bin finer than the sensor's own steps.
        CHECK(near(autoBinWidth(Kind::Temperature, 1, 60), 1));
        CHECK(near(autoBinWidth(Kind::Power, 0.001, 300), 2));
        CHECK(near(autoBinWidth(Kind::Voltage, 0.01, 0.4), 0.01));
    }
    {   // Axes.
        CHECK(near(niceStep(0.7), 1) && near(niceStep(13), 20) && near(niceStep(50), 50) && near(niceStep(0.03), 0.05));
        for (double lo : {-10.0, 33.0, 60.0})
            for (double span : {0.0, 3.0, 40.0, 70.0})
                for (bool f : {false, true}) {
                    Range r = fitRange(Kind::Temperature, lo, lo + span, f);
                    CHECK(r.lo < lo && r.hi > lo + span && r.hi - r.lo >= 40 - 1e-6 && r.hi - r.lo < 2 * std::max(span, 40.0));
                    auto t = valueTicks(r, 8, Kind::Temperature, f);
                    CHECK(t.size() >= 3 && t.size() <= 9);
                    double d = toDisplay(t[1], Kind::Temperature, f);
                    CHECK(near(d, std::round(d), 1e-6));
                }
        Range p = fitRange(Kind::Power, 0.5, 12, false);
        CHECK(near(p.lo, 0) && p.hi >= 40);
        p = fitRange(Kind::Power, 6, 225, false);
        CHECK(near(p.lo, 0) && near(p.hi, 250));
        Range l = fitRange(Kind::Load, 3, 60, false);
        CHECK(near(l.lo, 0) && near(l.hi, 100));
        for (double top : {0.02, 0.9, 7.0, 95.0, 4000.0, 90000.0, 9e6})
            for (bool log : {false, true}) {
                auto t = timeTicks(top, 5, log);
                CHECK(!t.empty() && t.size() <= 5 && t.back().seconds <= top + 1e-9);
            }
        CHECK(near(heightFraction(5, 10, false), 0.5) && near(heightFraction(10, 10, true), 1));
        CHECK(heightFraction(0.1, 1000, true) > heightFraction(0.1, 1000, false) && heightFraction(0, 10, true) == 0);
    }
    {   // The curve passes through every point and never dips below the baseline.
        std::vector<Pt> p = {{0, 0}, {1, 9}, {2, 0}, {3, 0}, {4, 5}, {5, 6}, {6, 0}};
        auto b = monotoneBezier(p);
        CHECK(b.size() == 3 * (p.size() - 1) + 1);
        for (const Pt& q : p) CHECK(near(curveY(b, q.x), q.y));
        for (double x = 0; x <= 6; x += 0.01) CHECK(curveY(b, x) >= -1e-9 && curveY(b, x) <= 9 + 1e-9);
        CHECK(near(curveY(b, 2.5), 0));
    }
    {   // Text.
        CHECK(formatNumber(4850, 0) == L"4,850" && formatNumber(-1234567.5, 1) == L"-1,234,567.5");
        CHECK(formatNumber(999, 0) == L"999" && formatNumber(-0.2, 0) == L"0");
        CHECK(formatDuration(0.25) == L"250 ms" && formatDuration(4.24) == L"4.2s" && formatDuration(42) == L"42s");
        CHECK(formatDuration(60) == L"1m" && formatDuration(192) == L"3m 12s" && formatDuration(7500) == L"2h 5m");
        CHECK(formatDuration(59.7) == L"1m" && formatDuration(100000) == L"1d 3h");
        CHECK(formatValue(100, Kind::Temperature, 0, false) == L"100 \u00B0C");
        CHECK(formatValue(100, Kind::Temperature, 0, true) == L"212 \u00B0F");
        CHECK(formatValue(12, Kind::Load, 0, false) == L"12%" && formatValue(65.25, Kind::Power, 1, false) == L"65.2 W");
        CHECK(formatTick(40, Kind::Temperature, 10, false) == L"40\u00B0" && formatTick(1.25, Kind::Voltage, 0.05, false) == L"1.25 V");
    }
    {   // Settings survive a round trip, and bad files fall back to defaults.
        AppConfig c;
        c.fahrenheit = true;
        c.theme = "dark";
        c.graphs.resize(2);
        c.graphs[1].sensor = "gpu.nv0.power";
        c.graphs[1].title = "My=GPU \xC2\xB0";
        c.graphs[1].autoRange = false;
        c.graphs[1].lo = 12.5;
        c.graphs[1].hi = 300;
        c.graphs[1].x = -1900;
        c.graphs[1].w = 800;
        c.graphs[1].hz = 50;
        AppConfig r = readConfig(writeConfig(c));
        CHECK(r.fahrenheit && r.theme == "dark" && r.graphs.size() == 2);
        CHECK(r.graphs[0].sensor == "cpu.package.temp" && r.graphs[0].hz == 1000);
        CHECK(r.graphs[1].sensor == "gpu.nv0.power" && r.graphs[1].title == c.graphs[1].title);
        CHECK(!r.graphs[1].autoRange && near(r.graphs[1].lo, 12.5) && r.graphs[1].x == -1900 && r.graphs[1].hz == 50);
        AppConfig bad = readConfig("junk\n[graph]\nhz=999999\nlo=9\nhi=1\nautoRange=0\nbin=nan\nsmoothing=x\n");
        CHECK(bad.graphs.size() == 1 && bad.graphs[0].hz == 1000 && bad.graphs[0].autoRange && bad.graphs[0].bin == 0);
        CHECK(readConfig("").graphs.empty());
    }
    std::printf(failures ? "%d check(s) failed\n" : "All checks passed\n", failures);
    return failures != 0;
}
