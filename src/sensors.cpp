// Sensor hub, plus the sources that need no driver: Windows itself, HWiNFO's
// shared memory, and the simulator.
#include "sensors.h"

#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <mutex>
#include <random>

namespace mtn {

double nowSeconds() {
    static const double period = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return 1.0 / double(f.QuadPart);
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return double(t.QuadPart) * period;
}

static std::wstring toWide(UINT codePage, const char* s, int len) {
    const int n = MultiByteToWideChar(codePage, 0, s, len, nullptr, 0);
    std::wstring w(size_t(std::max(n, 0)), 0);
    if (n > 0) MultiByteToWideChar(codePage, 0, s, len, &w[0], n);
    return w;
}
std::wstring widen(const std::string& s) { return s.empty() ? L"" : toWide(CP_UTF8, s.data(), int(s.size())); }
std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(std::max(n, 0)), 0);
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), &s[0], n, nullptr, nullptr);
    return s;
}

// ---- Hub --------------------------------------------------------------------

namespace {

struct Hub {
    std::mutex lock;
    bool simulated = false;
    std::vector<std::unique_ptr<Provider>> providers;

    std::vector<std::unique_ptr<Provider>>& get() {
        if (providers.empty()) {
            if (simulated) {
                providers.push_back(makeSimulatedProvider());
            } else {
                providers.push_back(makeCpuProvider());
                providers.push_back(makeGpuProvider());
                providers.push_back(makeWindowsProvider());
                providers.push_back(makeHwinfoProvider());
            }
        }
        return providers;
    }
};
Hub& hub() {
    static Hub* h = new Hub;  // sampling threads may outlive static destruction
    return *h;
}

}  // namespace

void useSimulatedSensors() { hub().simulated = true; }

std::vector<SensorInfo> listSensors() {
    std::lock_guard<std::mutex> g(hub().lock);
    std::vector<SensorInfo> out;
    for (auto& p : hub().get()) p->list(out);
    return out;
}

OpenResult openSensor(const std::string& id) {
    std::lock_guard<std::mutex> g(hub().lock);
    OpenResult r;
    for (auto& p : hub().get())
        if (p->open(id, r)) break;
    // Windows can report CPU wattage by itself on many PCs. Use that until the
    // driver is there.
    if (id == "cpu.package.power" && !r.reader) {
        OpenResult alt;
        for (auto& p : hub().get())
            if (p->open("win.energy.RAPL_Package0_PKG", alt)) break;
        if (alt.reader) {
            alt.info.id = id;
            return alt;
        }
    }
    return r;
}

// ---- Windows: load, memory, speed, energy meter, thermal zones --------------

namespace {

class LoadReader : public Reader {
    struct Sample { double t; ULONGLONG idle, total; };
    std::deque<Sample> window_;
public:
    bool read(double& v) override {
        FILETIME i, k, u;
        if (!GetSystemTimes(&i, &k, &u)) return false;
        auto n = [](FILETIME f) { return ULONGLONG(f.dwHighDateTime) << 32 | f.dwLowDateTime; };
        window_.push_back({nowSeconds(), n(i), n(k) + n(u)});  // kernel time includes idle
        while (window_.size() > 2 && window_.back().t - window_[1].t >= 0.5) window_.pop_front();
        const Sample &a = window_.front(), &b = window_.back();
        if (b.total <= a.total || b.t - a.t < 0.2) return false;
        v = 100.0 * (1.0 - double(b.idle - a.idle) / double(b.total - a.total));
        v = std::min(100.0, std::max(0.0, v));
        return true;
    }
};

class MemoryReader : public Reader {
public:
    bool read(double& v) override {
        MEMORYSTATUSEX m{};
        m.dwLength = sizeof m;
        if (!GlobalMemoryStatusEx(&m) || !m.ullTotalPhys) return false;
        v = 100.0 * double(m.ullTotalPhys - m.ullAvailPhys) / double(m.ullTotalPhys);
        return true;
    }
};

class PdhReader : public Reader {
    PDH_HQUERY query_ = nullptr;
    PDH_HCOUNTER counter_ = nullptr;
    double scale_, offset_;
public:
    PdhReader(const std::wstring& path, double scale, double offset) : scale_(scale), offset_(offset) {
        if (PdhOpenQueryW(nullptr, 0, &query_) != ERROR_SUCCESS) {
            query_ = nullptr;
            return;
        }
        if (PdhAddEnglishCounterW(query_, path.c_str(), 0, &counter_) != ERROR_SUCCESS) counter_ = nullptr;
        if (counter_) PdhCollectQueryData(query_);
    }
    ~PdhReader() override { if (query_) PdhCloseQuery(query_); }
    bool ok() const { return counter_ != nullptr; }
    bool read(double& v) override {
        PDH_FMT_COUNTERVALUE f{};
        if (!counter_ || PdhCollectQueryData(query_) != ERROR_SUCCESS) return false;
        if (PdhGetFormattedCounterValue(counter_, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, nullptr, &f) != ERROR_SUCCESS) return false;
        if (f.CStatus != PDH_CSTATUS_VALID_DATA && f.CStatus != PDH_CSTATUS_NEW_DATA) return false;
        v = f.doubleValue * scale_ + offset_;
        return v > 0;  // every quantity read this way is positive when it works
    }
};

std::vector<std::wstring> pdhInstances(const wchar_t* path) {
    std::vector<std::wstring> out;
    PDH_HQUERY q;
    PDH_HCOUNTER c;
    if (PdhOpenQueryW(nullptr, 0, &q) != ERROR_SUCCESS) return out;
    if (PdhAddEnglishCounterW(q, path, 0, &c) == ERROR_SUCCESS && PdhCollectQueryData(q) == ERROR_SUCCESS) {
        DWORD bytes = 0, count = 0;
        PdhGetRawCounterArrayW(c, &bytes, &count, nullptr);
        std::vector<char> buf(bytes);
        auto* items = reinterpret_cast<PDH_RAW_COUNTER_ITEM_W*>(buf.data());
        if (bytes && PdhGetRawCounterArrayW(c, &bytes, &count, items) == ERROR_SUCCESS)
            for (DWORD i = 0; i < count; ++i)
                if (std::wcscmp(items[i].szName, L"_Total")) out.push_back(items[i].szName);
    }
    PdhCloseQuery(q);
    return out;
}

double baseMhz() {
    DWORD mhz = 0, size = sizeof mhz;
    RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"~MHz", RRF_RT_REG_DWORD,
                 nullptr, &mhz, &size);
    return mhz;
}

constexpr const wchar_t* kEnergyDevice = L"Windows energy meter";

class WindowsProvider : public Provider {
    static SensorInfo make(std::string id, const wchar_t* device, std::wstring name, Kind kind, double hz) {
        SensorInfo s;
        s.id = std::move(id);
        s.device = device;
        s.name = std::move(name);
        s.kind = kind;
        s.maxHz = hz;
        return s;
    }
    static SensorInfo energy(const std::wstring& inst) {
        std::wstring name = inst;
        auto has = [&](const wchar_t* t) { return inst.find(t) != std::wstring::npos; };
        if (has(L"_PKG")) name = L"CPU Package";
        else if (has(L"_PP0")) name = L"CPU Cores";
        else if (has(L"_PP1")) name = L"Integrated graphics";
        else if (has(L"_DRAM")) name = L"Memory";
        return make("win.energy." + narrow(inst), kEnergyDevice, name, Kind::Power, 10);
    }
    static std::vector<SensorInfo> basics() {
        std::vector<SensorInfo> v = {make("win.cpu.load", L"Windows", L"CPU usage", Kind::Load, 20),
                                     make("win.mem.load", L"Windows", L"Memory in use", Kind::Load, 10)};
        if (baseMhz() > 0) v.push_back(make("win.cpu.clock", L"Windows", L"CPU speed", Kind::Clock, 10));
        return v;
    }
public:
    void list(std::vector<SensorInfo>& out) override {
        for (auto& s : basics()) out.push_back(s);
        for (auto& i : pdhInstances(L"\\Energy Meter(*)\\Power")) out.push_back(energy(i));
        for (auto& i : pdhInstances(L"\\Thermal Zone Information(*)\\High Precision Temperature"))
            out.push_back(make("win.zone." + narrow(i), L"Windows thermal zones", i, Kind::Temperature, 2));
    }
    bool open(const std::string& id, OpenResult& r) override {
        if (id.compare(0, 4, "win.")) return false;
        std::unique_ptr<PdhReader> pdh;
        for (auto& s : basics())
            if (s.id == id) r.info = s;
        if (id == "win.cpu.load") r.reader = std::make_unique<LoadReader>();
        else if (id == "win.mem.load") r.reader = std::make_unique<MemoryReader>();
        else if (id == "win.cpu.clock")
            pdh = std::make_unique<PdhReader>(L"\\Processor Information(_Total)\\% Processor Performance", baseMhz() / 100, 0);
        else if (!id.compare(0, 11, "win.energy.")) {
            const std::wstring inst = widen(id.substr(11));
            r.info = energy(inst);
            pdh = std::make_unique<PdhReader>(L"\\Energy Meter(" + inst + L")\\Power", 0.001, 0);
        } else if (!id.compare(0, 9, "win.zone.")) {
            const std::wstring inst = widen(id.substr(9));
            r.info = make(id, L"Windows thermal zones", inst, Kind::Temperature, 2);
            pdh = std::make_unique<PdhReader>(L"\\Thermal Zone Information(" + inst + L")\\High Precision Temperature", 0.1, -273.15);
        }
        if (pdh && pdh->ok()) r.reader = std::move(pdh);
        r.health = r.reader ? Health::Ok : Health::NotFound;
        return true;
    }
};

// ---- HWiNFO shared memory ---------------------------------------------------
// Everything HWiNFO can see (motherboard, fans, voltages, other GPUs) while it
// runs with "Shared Memory Support" switched on.

#pragma pack(push, 1)
struct HwiHeader {
    DWORD signature, version, revision;
    int64_t pollTime;
    DWORD sensorOffset, sensorSize, sensorCount;
    DWORD readingOffset, readingSize, readingCount;
};
struct HwiSensor {
    DWORD id, instance;
    char nameOriginal[128], nameUser[128];
};
struct HwiReading {
    DWORD type, sensorIndex, id;
    char labelOriginal[128], labelUser[128], unit[16];
    double value, min, max, average;
};
#pragma pack(pop)
constexpr DWORD kHwiActive = 0x53695748;  // "HWiS"

class HwiMap {
    HANDLE map_ = nullptr, mutex_ = nullptr;
    const char* view_ = nullptr;
    size_t size_ = 0;
    template <class T> const T* at(size_t offset) const {
        return offset <= size_ && sizeof(T) <= size_ - offset ? reinterpret_cast<const T*>(view_ + offset) : nullptr;
    }
public:
    HwiMap() {
        map_ = OpenFileMappingW(FILE_MAP_READ, FALSE, L"Global\\HWiNFO_SENS_SM2");
        if (!map_) return;
        view_ = static_cast<const char*>(MapViewOfFile(map_, FILE_MAP_READ, 0, 0, 0));
        MEMORY_BASIC_INFORMATION m{};
        if (view_ && VirtualQuery(view_, &m, sizeof m)) size_ = m.RegionSize;
        mutex_ = OpenMutexW(SYNCHRONIZE, FALSE, L"Global\\HWiNFO_SM2_MUTEX");
    }
    HwiMap(const HwiMap&) = delete;
    ~HwiMap() {
        if (view_) UnmapViewOfFile(view_);
        if (map_) CloseHandle(map_);
        if (mutex_) CloseHandle(mutex_);
    }
    const HwiHeader* header() const {
        const HwiHeader* h = at<HwiHeader>(0);
        return h && h->signature == kHwiActive && h->readingSize >= sizeof(HwiReading) &&
                       h->sensorSize >= sizeof(HwiSensor) ? h : nullptr;
    }
    const HwiReading* reading(DWORD i) const {
        const HwiHeader* h = header();
        return h && i < h->readingCount ? at<HwiReading>(h->readingOffset + size_t(i) * h->readingSize) : nullptr;
    }
    const HwiSensor* sensor(DWORD i) const {
        const HwiHeader* h = header();
        return h && i < h->sensorCount ? at<HwiSensor>(h->sensorOffset + size_t(i) * h->sensorSize) : nullptr;
    }
    std::string idOf(DWORD i) const {
        const HwiReading* r = reading(i);
        const HwiSensor* s = r ? sensor(r->sensorIndex) : nullptr;
        if (!s) return {};
        char b[64];
        snprintf(b, sizeof b, "hwinfo.%lx.%lx.%lx", s->id, s->instance, r->id);
        return b;
    }
    bool lock() { return !mutex_ || WaitForSingleObject(mutex_, 50) != WAIT_TIMEOUT; }
    void unlock() { if (mutex_) ReleaseMutex(mutex_); }
};

std::wstring ansi(const char* s, size_t max) {
    const size_t n = strnlen(s, max);
    return n ? toWide(CP_ACP, s, int(n)) : L"";
}

bool describe(const HwiMap& m, DWORD i, SensorInfo& s, bool& fahrenheit) {
    const HwiReading* r = m.reading(i);
    const HwiSensor* dev = r ? m.sensor(r->sensorIndex) : nullptr;
    if (!dev || r->type == 0) return false;
    static const Kind kinds[] = {Kind::Other, Kind::Temperature, Kind::Voltage, Kind::Fan,  Kind::Current,
                                 Kind::Power, Kind::Clock,       Kind::Load,    Kind::Other};
    s.kind = r->type < 9 ? kinds[r->type] : Kind::Other;
    s.id = m.idOf(i);
    s.device = L"HWiNFO: " + ansi(dev->nameUser, 128);
    s.name = ansi(r->labelUser, 128);
    s.unit = ansi(r->unit, 16);
    s.maxHz = 10;
    fahrenheit = s.kind == Kind::Temperature && s.unit.find(L'F') != std::wstring::npos;
    // Units such as "GHz" or "mV" would be mislabelled, so show those as they are.
    if (s.kind != Kind::Temperature && s.kind != Kind::Other && s.unit != kindInfo(s.kind).unit) s.kind = Kind::Other;
    return true;
}

class HwiReader : public Reader {
    std::unique_ptr<HwiMap> map_ = std::make_unique<HwiMap>();
    std::string id_;
    DWORD index_ = 0;
    bool fahrenheit_;
public:
    HwiReader(std::string id, DWORD index, bool f) : id_(std::move(id)), index_(index), fahrenheit_(f) {}
    bool read(double& v) override {
        if (!map_->lock()) return false;
        bool ok = map_->idOf(index_) == id_;
        for (DWORD i = 0; !ok && map_->reading(i); ++i)
            if (map_->idOf(i) == id_) index_ = i, ok = true;
        if (ok) std::memcpy(&v, &map_->reading(index_)->value, sizeof v);
        map_->unlock();
        if (ok && fahrenheit_) v = (v - 32) * 5 / 9;
        return ok;
    }
};

class HwinfoProvider : public Provider {
public:
    void list(std::vector<SensorInfo>& out) override {
        HwiMap m;
        if (!m.header() || !m.lock()) return;
        SensorInfo s;
        bool f;
        for (DWORD i = 0; m.reading(i); ++i)
            if (describe(m, i, s, f)) out.push_back(s);
        m.unlock();
    }
    bool open(const std::string& id, OpenResult& r) override {
        if (id.compare(0, 7, "hwinfo.")) return false;
        r.health = Health::NotFound;
        HwiMap m;
        if (!m.header() || !m.lock()) return true;
        bool f = false;
        for (DWORD i = 0; m.reading(i); ++i)
            if (m.idOf(i) == id && describe(m, i, r.info, f)) {
                r.reader = std::make_unique<HwiReader>(id, i, f);
                r.health = Health::Ok;
                break;
            }
        m.unlock();
        return true;
    }
};

// ---- Simulator --------------------------------------------------------------

class SimReader : public Reader {
    std::mt19937 rng_{20260101};
    std::normal_distribution<double> noise_{0, 1};
    bool power_;
    double level_ = 0, target_ = 0, heat_ = 41, until_ = 0, clock_ = 0, last_ = 0;
public:
    explicit SimReader(bool power) : power_(power) {}
    double step(double dt) {
        clock_ += dt;
        if (clock_ >= until_) {  // switch between idle, browsing, gaming and full load
            const double u = std::uniform_real_distribution<double>(0, 1)(rng_);
            target_ = u < 0.34 ? 14 : u < 0.55 ? 38 : u < 0.93 ? 96 : 165;
            until_ = clock_ + 15 + 90 * std::uniform_real_distribution<double>(0, 1)(rng_);
        }
        const double pull = std::min(1.0, dt * 1.5);
        level_ += (target_ - level_) * pull + noise_(rng_) * std::sqrt(dt) * (3 + target_ * 0.16);
        level_ = std::max(6.0, level_);
        heat_ += (35 + level_ * 0.33 - heat_) * std::min(1.0, dt * 0.35) + noise_(rng_) * std::sqrt(dt) * 1.1;
        return power_ ? level_ : std::round(heat_);
    }
    bool read(double& v) override {
        const double t = nowSeconds();
        v = step(last_ > 0 ? std::min(0.5, t - last_) : 0.001);
        last_ = t;
        return true;
    }
};

class SimulatedProvider : public Provider {
    static std::vector<SensorInfo> all() {
        std::vector<SensorInfo> v(2);
        v[0].id = "cpu.package.temp";
        v[0].resolution = 1;
        v[1].id = "cpu.package.power";
        v[1].kind = Kind::Power;
        for (auto& s : v) {
            s.device = L"Simulated data";
            s.name = L"CPU Package";
        }
        return v;
    }
public:
    void list(std::vector<SensorInfo>& out) override { out = all(); }
    bool open(const std::string& id, OpenResult& r) override {
        for (auto& s : all())
            if (s.id == id) {
                r.info = s;
                r.health = Health::Ok;
                r.reader = std::make_unique<SimReader>(s.kind == Kind::Power);
            }
        return true;
    }
};

}  // namespace

std::unique_ptr<Provider> makeWindowsProvider() { return std::make_unique<WindowsProvider>(); }
std::unique_ptr<Provider> makeHwinfoProvider() { return std::make_unique<HwinfoProvider>(); }
std::unique_ptr<Provider> makeSimulatedProvider() { return std::make_unique<SimulatedProvider>(); }

bool prefillSimulated(Reader& reader, Histogram& into, double seconds) {
    auto* sim = dynamic_cast<SimReader*>(&reader);
    if (!sim) return false;
    constexpr double dt = 0.001;
    for (double t = 0; t < seconds; t += dt) into.add(sim->step(dt), dt);
    return true;
}

}  // namespace mtn
