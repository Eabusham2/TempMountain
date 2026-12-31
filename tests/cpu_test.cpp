#include "cpu_math.h"

#include <cmath>
#include <cstdio>

using namespace mtn;

static int failures = 0;
#define CHECK(x) \
    do { if (!(x)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)
static bool near(double a, double b, double eps = 1e-6) { return std::fabs(a - b) < eps; }

int main() {
    // Intel: TjMax 100, 38 degrees below it, "reading valid" and status bits set.
    CHECK(near(intelTjMax(0x00640000), 100) && near(intelTjMax(0x1E690000), 105));
    CHECK(near(intelTjMax(0), 100));  // implausible: assume 100
    CHECK(near(intelTemperature(0x88260000, 100), 62));
    CHECK(near(intelTemperature(0x88000003, 100), 100));  // throttling

    // Energy units: 2^-14 J on Core, 2^5 uJ on Silvermont, 2^-16 J on Zen.
    CHECK(near(intelEnergyUnit(0x000A0E03, false), 1.0 / 16384, 1e-12));
    CHECK(near(intelEnergyUnit(0x00000505, true), 32e-6, 1e-12));
    CHECK(near(amdEnergyUnit(0x000A1003), 1.0 / 65536, 1e-12));

    // AMD: 111 degrees on the scale that starts at -49.
    CHECK(near(amdTctl((111u * 8) << 21 | 0x80000), 62));
    CHECK(near(amdTctl((111u * 8) << 21 | 0x30000), 62));
    CHECK(near(amdTctl((45u * 8 + 5) << 21), 45.625));
    CHECK(amdCcdValid(0x800 | 111 * 8) && !amdCcdValid(111 * 8) && near(amdCcd(0x800 | 111 * 8), 62));
    CHECK(near(amdTctlOffset("AMD Ryzen 7 1700X Eight-Core"), 20) && near(amdTctlOffset("AMD Ryzen 7 2700X"), 10));
    CHECK(near(amdTctlOffset("AMD Ryzen Threadripper 2950X"), 27) && near(amdTctlOffset("AMD Ryzen 9 7950X"), 0));

    {   // 65 W for a second, across a counter wrap, read every 10 ms.
        const double unit = 1.0 / 16384;
        EnergyWindow w(unit);
        const uint32_t start = 0xFFFFFFFFu - 100000;
        int results = 0;
        for (int i = 0; i <= 100; ++i) {
            double watts = 0;
            const double t = 5 + i * 0.01;
            if (!w.add(t, start + uint32_t(65 * i * 0.01 / unit), watts)) continue;
            CHECK(near(watts, 65, 0.05));
            ++results;
        }
        CHECK(results >= 95);
        double watts = 0;
        CHECK(!w.add(500, 12345, watts));  // after sleep: start over
    }
    std::printf(failures ? "%d check(s) failed\n" : "All checks passed\n", failures);
    return failures != 0;
}
