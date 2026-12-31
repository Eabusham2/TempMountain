// Turns raw CPU register values into degrees and watts. Kept apart from the
// driver code so it can be unit tested.
//
// Sources: Intel SDM vol. 3 "Thermal Monitoring" and "RAPL Interfaces", vol. 4
// (MSR list); the Linux kernel's coretemp, intel_rapl and k10temp drivers.
#pragma once
#include <cstdint>
#include <deque>
#include <string>

namespace mtn {

// IA32_TEMPERATURE_TARGET (0x1A2) bits 23:16: the temperature that readings
// count down from.
inline double intelTjMax(uint64_t msr) {
    const unsigned t = unsigned(msr >> 16) & 0xFF;
    return t >= 50 && t <= 150 ? t : 100;
}

// IA32_PACKAGE_THERM_STATUS (0x1B1) / IA32_THERM_STATUS (0x19C) bits 23:16:
// degrees below TjMax.
inline double intelTemperature(uint64_t msr, double tjMax) { return tjMax - double((msr >> 16) & 0xFF); }

// MSR_RAPL_POWER_UNIT (0x606) bits 12:8. Silvermont-era Atoms count in
// microjoules times 2^n, everything else in joules over 2^n.
inline double intelEnergyUnit(uint64_t msr, bool atomStyle) {
    const double p = double(1ull << ((msr >> 8) & 0x1F));
    return atomStyle ? p * 1e-6 : 1 / p;
}
inline double amdEnergyUnit(uint64_t msr) { return 1 / double(1ull << ((msr >> 8) & 0x1F)); }  // 0xC0010299

// THM_TCON_CUR_TMP (SMN 0x59800): bits 31:21 in 1/8 degree. When RANGE_SEL
// (bit 19) or TJ_SEL (bits 17:16 = 3) is set the scale starts at -49.
inline double amdTctl(uint32_t reg) {
    double t = (reg >> 21) * 0.125;
    if ((reg & 0x80000) || (reg & 0x30000) == 0x30000) t -= 49;
    return t;
}
// Per-CCD register: bit 11 = valid, bits 10:0 in 1/8 degree above -49.
inline bool amdCcdValid(uint32_t reg) { return (reg & 0x800) != 0; }
inline double amdCcd(uint32_t reg) { return (reg & 0x7FF) * 0.125 - 49; }

// Some first and second generation Ryzens report Tctl above the real die
// temperature to steer fans.
inline double amdTctlOffset(const std::string& cpu) {
    auto has = [&](const char* s) { return cpu.find(s) != std::string::npos; };
    if (has("1600X") || has("1700X") || has("1800X")) return 20;
    if (has("2700X")) return 10;
    if (has("Threadripper 19") || has("Threadripper 29")) return 27;
    return 0;
}

// Watts from a 32-bit energy counter that wraps. The counter itself only ticks
// about once per millisecond, so each result covers the last ~50 ms: steady
// numbers, still a fresh one at every read.
class EnergyWindow {
    struct Sample { double t; uint32_t e; };
    std::deque<Sample> s_;
    double unit_;
public:
    explicit EnergyWindow(double joulesPerCount) : unit_(joulesPerCount) {}
    bool add(double t, uint32_t energy, double& watts) {
        if (!s_.empty() && t - s_.back().t > 1) s_.clear();  // asleep or stalled
        s_.push_back({t, energy});
        while (s_.size() > 2 && t - s_[1].t >= 0.05) s_.pop_front();
        const double dt = t - s_.front().t;
        if (dt < 0.045) return false;
        watts = double(uint32_t(energy - s_.front().e)) * unit_ / dt;
        return true;
    }
};

}  // namespace mtn
