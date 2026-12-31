// CPU temperature and power straight from the processor's own registers, via the
// signed PawnIO driver. One register read takes microseconds, which is what
// makes a thousand samples per second cheap.
#include "cpu_math.h"
#include "resource.h"
#include "sensors.h"

#include <windows.h>

#if defined(_MSC_VER)
#include <intrin.h>
static void cpuid(int out[4], int leaf) { __cpuidex(out, leaf, 0); }
#else
#include <cpuid.h>
static void cpuid(int out[4], int leaf) { __cpuid_count(leaf, 0, out[0], out[1], out[2], out[3]); }
#endif

#include <algorithm>
#include <cstring>

namespace mtn {
namespace {

// ---- PawnIO -----------------------------------------------------------------

class PawnIo {
    HANDLE device_;
    explicit PawnIo(HANDLE h) : device_(h) {}
    static constexpr DWORD kLoad = 41394u << 16 | 0x821 << 2;
    static constexpr DWORD kExecute = 41394u << 16 | 0x841 << 2;
public:
    PawnIo(const PawnIo&) = delete;
    ~PawnIo() { CloseHandle(device_); }

    static std::shared_ptr<PawnIo> load(int resource, Health& why) {
        HANDLE h = CreateFileW(L"\\\\?\\GLOBALROOT\\Device\\PawnIO", GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            why = GetLastError() == ERROR_ACCESS_DENIED ? Health::NeedsAdmin : Health::NeedsDriver;
            return nullptr;
        }
        std::shared_ptr<PawnIo> io(new PawnIo(h));
        HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(resource), RT_RCDATA);
        HGLOBAL g = r ? LoadResource(nullptr, r) : nullptr;
        DWORD got = 0;
        if (!g || !DeviceIoControl(h, kLoad, LockResource(g), SizeofResource(nullptr, r), nullptr, 0, &got, nullptr)) {
            why = Health::DriverOutdated;
            return nullptr;
        }
        why = Health::Ok;
        return io;
    }

    // Calls one of the module's read functions: one number in, one out.
    bool call(const char* function, uint64_t in, uint64_t& out) const {
        struct { char name[32]; uint64_t arg; } msg{};
        std::strncpy(msg.name, function, sizeof msg.name - 1);
        msg.arg = in;
        DWORD got = 0;
        out = 0;
        return DeviceIoControl(device_, kExecute, &msg, sizeof msg, &out, sizeof out, &got, nullptr) && got == sizeof out;
    }
    bool msr(uint32_t index, uint64_t& out) const { return call("ioctl_read_msr", index, out); }
};
using Io = std::shared_ptr<PawnIo>;

// ---- What CPU is this? ------------------------------------------------------

struct Cpu {
    bool intel = false, amd = false;
    unsigned family = 0, model = 0;
    bool packageSensor = false;
    std::string brand;
    std::vector<GROUP_AFFINITY> cores;  // one logical processor per physical core
    std::vector<BYTE> efficiency;

    Cpu() {
        int r[4];
        cpuid(r, 0);
        const int maxLeaf = r[0];
        char vendor[13] = {};
        std::memcpy(vendor, &r[1], 4);
        std::memcpy(vendor + 4, &r[3], 4);
        std::memcpy(vendor + 8, &r[2], 4);
        intel = !std::strcmp(vendor, "GenuineIntel");
        amd = !std::strcmp(vendor, "AuthenticAMD");
        cpuid(r, 1);
        family = (r[0] >> 8) & 15;
        model = (r[0] >> 4) & 15;
        if (family == 6 || family == 15) model |= ((r[0] >> 16) & 15) << 4;
        if (family == 15) family += (r[0] >> 20) & 255;
        if (maxLeaf >= 6) {
            cpuid(r, 6);
            packageSensor = r[0] & 0x40;
        }
        char name[49] = {};
        for (int i = 0; i < 3; ++i) {
            cpuid(r, int(0x80000002u + unsigned(i)));
            std::memcpy(name + 16 * i, r, 16);
        }
        for (const char* p = name; *p; ++p)  // the string comes padded with spaces
            if (*p != ' ' || (!brand.empty() && brand.back() != ' ')) brand += *p;
        for (const char* junk : {"(R)", "(TM)", "(tm)", " CPU", " Processor"})
            for (size_t at; (at = brand.find(junk)) != std::string::npos;) brand.erase(at, std::strlen(junk));
        const size_t at = brand.find(" @");
        if (at != std::string::npos) brand.resize(at);
        while (!brand.empty() && brand.back() == ' ') brand.pop_back();

        DWORD bytes = 0;
        GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &bytes);
        std::vector<char> buf(bytes);
        auto* info = reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buf.data());
        if (bytes && GetLogicalProcessorInformationEx(RelationProcessorCore, info, &bytes))
            for (DWORD o = 0; o < bytes;) {
                auto* p = reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buf.data() + o);
                GROUP_AFFINITY a = p->Processor.GroupMask[0];
                a.Mask &= ~a.Mask + 1;  // lowest set bit
                cores.push_back(a);
                // Second byte: EfficiencyClass, which older SDK headers call reserved.
                efficiency.push_back(reinterpret_cast<const BYTE*>(&p->Processor)[1]);
                o += p->Size;
            }
    }

    bool hybrid() const {
        return !efficiency.empty() && *std::min_element(efficiency.begin(), efficiency.end()) !=
                                          *std::max_element(efficiency.begin(), efficiency.end());
    }
    std::wstring coreName(size_t i) const {
        std::wstring s = L"Core " + std::to_wstring(i + 1);
        if (hybrid()) s += efficiency[i] == *std::max_element(efficiency.begin(), efficiency.end()) ? L" (P)" : L" (E)";
        return s;
    }
    bool atomEnergy() const {
        for (unsigned m : {0x37u, 0x4Au, 0x4Du, 0x5Au, 0x5Du, 0x4Cu})
            if (family == 6 && model == m) return true;
        return false;
    }
    // SMN address of the first core complex's temperature, 0 if unknown.
    uint32_t ccdBase() const {
        if (family == 0x17 && (model == 0x31 || model == 0x71)) return 0x59954;  // Zen 2
        if (family == 0x19 && model == 0x21) return 0x59954;                     // Zen 3
        if (family == 0x19 && model == 0x61) return 0x59B08;                     // Zen 4
        if (family == 0x1A && model == 0x44) return 0x59B08;                     // Zen 5
        return 0;
    }
};

const Cpu& cpu() {
    static const Cpu c;
    return c;
}

// ---- Readers ----------------------------------------------------------------

class IntelPackageTemp : public Reader {
    Io io_;
    double tjMax_ = 100;
public:
    explicit IntelPackageTemp(Io io) : io_(std::move(io)) {
        uint64_t v;
        if (io_->msr(0x1A2, v)) tjMax_ = intelTjMax(v);
    }
    bool read(double& out) override {
        uint64_t v;
        if (!io_->msr(0x1B1, v) || !v) return false;
        out = intelTemperature(v, tjMax_);
        return true;
    }
};

// One core, or the hottest of several. Core sensors can only be read from the
// core itself, so the sampling thread moves there.
class IntelCoreTemp : public Reader {
    Io io_;
    std::vector<GROUP_AFFINITY> cores_;
    std::vector<double> tjMax_;
public:
    IntelCoreTemp(Io io, std::vector<GROUP_AFFINITY> cores) : io_(std::move(io)), cores_(std::move(cores)) {}
    bool read(double& out) override {
        const bool first = tjMax_.empty();
        bool any = false;
        for (size_t i = 0; i < cores_.size(); ++i) {
            if ((first || cores_.size() > 1) && !SetThreadGroupAffinity(GetCurrentThread(), &cores_[i], nullptr)) return false;
            uint64_t v = 0;
            if (first) tjMax_.push_back(io_->msr(0x1A2, v) ? intelTjMax(v) : 100);
            if (!io_->msr(0x19C, v) || !(v & 0x80000000)) continue;  // bit 31: reading valid
            const double t = intelTemperature(v, tjMax_[i]);
            out = any ? std::max(out, t) : t;
            any = true;
        }
        return any;
    }
};

class EnergyReader : public Reader {
    Io io_;
    uint32_t msr_;
    EnergyWindow window_;
public:
    EnergyReader(Io io, uint32_t msr, double unit) : io_(std::move(io)), msr_(msr), window_(unit) {}
    bool read(double& out) override {
        uint64_t v;
        return io_->msr(msr_, v) && window_.add(nowSeconds(), uint32_t(v), out);
    }
};

class AmdSmnTemp : public Reader {
    Io io_;
    uint32_t address_;
    double offset_;
    bool ccd_;
    HANDLE pci_;  // shared by all monitoring tools: the register window is one per PC
public:
    AmdSmnTemp(Io io, uint32_t address, double offset, bool ccd)
        : io_(std::move(io)), address_(address), offset_(offset), ccd_(ccd), pci_(CreateMutexW(nullptr, FALSE, L"Global\\Access_PCI")) {
        if (!pci_) pci_ = OpenMutexW(SYNCHRONIZE, FALSE, L"Global\\Access_PCI");
    }
    ~AmdSmnTemp() override { if (pci_) CloseHandle(pci_); }
    bool read(double& out) override {
        if (pci_ && WaitForSingleObject(pci_, 20) == WAIT_TIMEOUT) return false;
        uint64_t v = 0;
        const bool ok = io_->call("ioctl_read_smn", address_, v);
        if (pci_) ReleaseMutex(pci_);
        const uint32_t reg = uint32_t(v);
        if (!ok || !reg || reg == 0xFFFFFFFF || (ccd_ && !amdCcdValid(reg))) return false;
        out = (ccd_ ? amdCcd(reg) : amdTctl(reg)) - offset_;
        return true;
    }
};

// ---- Provider ---------------------------------------------------------------

class CpuProvider : public Provider {
    Io io_;

    Health connect() {
        if (io_) return Health::Ok;
        const Cpu& c = cpu();
        if (!(c.intel && c.family == 6) && !(c.amd && c.family >= 0x17 && c.family <= 0x1A)) return Health::Unsupported;
        Health why;
        io_ = PawnIo::load(c.intel ? IDR_PAWNIO_INTEL : IDR_PAWNIO_AMD, why);
        return why;
    }
    static SensorInfo make(std::string id, std::wstring name, Kind kind, double resolution, double hz) {
        SensorInfo s;
        s.id = std::move(id);
        s.device = widen(cpu().brand);
        s.name = std::move(name);
        s.kind = kind;
        s.resolution = resolution;
        s.maxHz = hz;
        return s;
    }
    static std::vector<SensorInfo> temps(bool connected) {
        const Cpu& c = cpu();
        const double res = c.intel ? 1 : 0.125;
        std::vector<SensorInfo> v = {make("cpu.package.temp", L"CPU Package", Kind::Temperature, res, 1000)};
        if (c.intel) {
            v.push_back(make("cpu.hottest.temp", L"Hottest core", Kind::Temperature, 1, 50));
            for (size_t i = 0; i < c.cores.size(); ++i)
                v.push_back(make("cpu.core" + std::to_string(i + 1) + ".temp", c.coreName(i), Kind::Temperature, 1, 1000));
        } else if (connected && c.ccdBase()) {
            for (int i = 0; i < 12; ++i)
                v.push_back(make("cpu.ccd" + std::to_string(i + 1) + ".temp", L"CCD " + std::to_wstring(i + 1), Kind::Temperature, 0.125, 1000));
        }
        return v;
    }
    static std::vector<SensorInfo> powers() {
        std::vector<SensorInfo> v = {make("cpu.package.power", L"CPU Package", Kind::Power, 0, 100)};
        if (cpu().intel) {
            v.push_back(make("cpu.cores.power", L"CPU Cores", Kind::Power, 0, 100));
            v.push_back(make("cpu.graphics.power", L"Integrated graphics", Kind::Power, 0, 100));
        }
        return v;
    }
    std::unique_ptr<Reader> reader(const std::string& id) {
        const Cpu& c = cpu();
        if (id.size() > 6 && !id.compare(id.size() - 6, 6, ".power")) {
            uint64_t u;
            if (!io_->msr(c.intel ? 0x606 : 0xC0010299, u)) return nullptr;
            const double unit = c.intel ? intelEnergyUnit(u, c.atomEnergy()) : amdEnergyUnit(u);
            const uint32_t msr = c.amd ? 0xC001029B : id == "cpu.cores.power" ? 0x639 : id == "cpu.graphics.power" ? 0x641 : 0x611;
            return io_->msr(msr, u) && u ? std::make_unique<EnergyReader>(io_, msr, unit) : nullptr;
        }
        if (id == "cpu.package.temp" && c.amd) return std::make_unique<AmdSmnTemp>(io_, 0x59800, amdTctlOffset(c.brand), false);
        if (id == "cpu.package.temp" && c.packageSensor) return std::make_unique<IntelPackageTemp>(io_);
        // CPUs from before the package sensor existed: its value is the hottest core.
        if (id == "cpu.package.temp" || id == "cpu.hottest.temp") return std::make_unique<IntelCoreTemp>(io_, c.cores);
        const size_t n = size_t(std::max(1, std::atoi(id.c_str() + (c.intel ? 8 : 7)))) - 1;
        if (c.intel && !id.compare(0, 8, "cpu.core") && n < c.cores.size())
            return std::make_unique<IntelCoreTemp>(io_, std::vector<GROUP_AFFINITY>{c.cores[n]});
        if (c.amd && !id.compare(0, 7, "cpu.ccd") && c.ccdBase())
            return std::make_unique<AmdSmnTemp>(io_, c.ccdBase() + uint32_t(n) * 4, 0, true);
        return nullptr;
    }

public:
    void list(std::vector<SensorInfo>& out) override {
        const bool on = connect() == Health::Ok;
        for (auto& s : temps(on)) {
            // Only offer core complexes that are really there.
            double v;
            if (!s.id.compare(0, 7, "cpu.ccd")) {
                auto r = reader(s.id);
                if (!r || !r->read(v)) continue;
            }
            out.push_back(s);
        }
        for (auto& s : powers())
            if (!on || reader(s.id)) out.push_back(s);
    }
    bool open(const std::string& id, OpenResult& r) override {
        if (id.compare(0, 4, "cpu.")) return false;
        r.health = connect();
        for (auto& list : {temps(true), powers()})
            for (auto& s : list)
                if (s.id == id) r.info = s;
        if (r.health != Health::Ok) return true;
        if (!r.info.id.empty()) r.reader = reader(id);
        if (!r.reader) r.health = Health::NotFound;
        return true;
    }
};

}  // namespace

std::unique_ptr<Provider> makeCpuProvider() { return std::make_unique<CpuProvider>(); }

}  // namespace mtn
