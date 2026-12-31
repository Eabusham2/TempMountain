// GPU sensors through the libraries that ship with the graphics drivers: NVML
// for NVIDIA and ADL for AMD. Loaded only when a GPU sensor is listed or used.
#include "sensors.h"

#include <windows.h>

#include <cstdlib>
#include <cstring>

namespace mtn {
namespace {

HMODULE systemLibrary(const wchar_t* name) { return LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32); }
template <class F> bool bind(HMODULE m, const char* name, F& f) {
    f = reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(m, name)));
    return f != nullptr;
}

struct Metric { const char* key; const wchar_t* name; Kind kind; int code; double resolution, hz; };

const Metric kNvidia[] = {
    {"temp", L"GPU temperature", Kind::Temperature, 0, 1, 50}, {"power", L"GPU power", Kind::Power, 1, 0, 50},
    {"load", L"GPU usage", Kind::Load, 2, 1, 20},              {"clock", L"GPU clock", Kind::Clock, 3, 0, 50},
    {"memclock", L"Memory clock", Kind::Clock, 4, 0, 50},      {"fan", L"GPU fan", Kind::Load, 5, 1, 10},
};
// Codes are ADL_PMLOG sensor numbers.
const Metric kAmd[] = {
    {"temp", L"GPU temperature", Kind::Temperature, 8, 1, 20}, {"hotspot", L"GPU hot spot", Kind::Temperature, 27, 1, 20},
    {"memtemp", L"GPU memory temperature", Kind::Temperature, 9, 1, 20},
    {"power", L"GPU power", Kind::Power, 23, 1, 20},           {"load", L"GPU usage", Kind::Load, 19, 1, 20},
    {"clock", L"GPU clock", Kind::Clock, 1, 0, 20},            {"memclock", L"Memory clock", Kind::Clock, 2, 0, 20},
    {"fan", L"GPU fan", Kind::Fan, 14, 0, 10},
};

// ---- NVIDIA -----------------------------------------------------------------

struct Nvml {
    using Dev = void*;
    struct Util { unsigned gpu, memory; };
    int (*init)() = nullptr;
    int (*count)(unsigned*) = nullptr;
    int (*handle)(unsigned, Dev*) = nullptr;
    int (*name)(Dev, char*, unsigned) = nullptr;
    int (*temperature)(Dev, int, unsigned*) = nullptr;
    int (*power)(Dev, unsigned*) = nullptr;
    int (*utilization)(Dev, Util*) = nullptr;
    int (*clock)(Dev, int, unsigned*) = nullptr;
    int (*fan)(Dev, unsigned*) = nullptr;
    bool ok = false;

    Nvml() {
        HMODULE m = systemLibrary(L"nvml.dll");
        ok = m && bind(m, "nvmlInit_v2", init) && bind(m, "nvmlDeviceGetCount_v2", count) &&
             bind(m, "nvmlDeviceGetHandleByIndex_v2", handle) && bind(m, "nvmlDeviceGetName", name) &&
             bind(m, "nvmlDeviceGetTemperature", temperature) && bind(m, "nvmlDeviceGetPowerUsage", power) &&
             bind(m, "nvmlDeviceGetUtilizationRates", utilization) && bind(m, "nvmlDeviceGetClockInfo", clock) &&
             bind(m, "nvmlDeviceGetFanSpeed", fan) && init() == 0;
    }
    bool read(Dev d, int code, double& v) const {
        unsigned u = 0;
        Util rates{};
        int e = 1;
        switch (code) {
            case 0: e = temperature(d, 0, &u); break;
            case 1: e = power(d, &u); break;
            case 2: e = utilization(d, &rates); u = rates.gpu; break;
            case 3: e = clock(d, 0, &u); break;
            case 4: e = clock(d, 2, &u); break;
            case 5: e = fan(d, &u); break;
        }
        v = code == 1 ? u / 1000.0 : u;  // power comes in milliwatts
        return e == 0;
    }
};

class NvReader : public Reader {
    const Nvml& nv_;
    Nvml::Dev dev_;
    int code_;
public:
    NvReader(const Nvml& nv, Nvml::Dev d, int code) : nv_(nv), dev_(d), code_(code) {}
    bool read(double& v) override { return nv_.read(dev_, code_, v); }
};

// ---- AMD --------------------------------------------------------------------

struct Adl {
    struct AdapterInfo {
        int size, index;
        char udid[256];
        int bus, device, function, vendor;
        char name[256], display[256];
        int present, exist;
        char driverPath[256], driverPathExt[256], pnp[256];
        int osDisplay;
    };
    struct Log { int size; struct { int supported, value; } sensors[256]; };
    struct Gpu { int index; std::wstring name; };

    void* context = nullptr;
    int (*create)(void* (__stdcall*)(int), int, void**) = nullptr;
    int (*adapterCount)(void*, int*) = nullptr;
    int (*adapterInfo)(void*, AdapterInfo*, int) = nullptr;
    int (*query)(void*, int, Log*) = nullptr;
    std::vector<Gpu> gpus;

    static void* __stdcall allocate(int n) { return std::malloc(size_t(n)); }

    Adl() {
        HMODULE m = systemLibrary(L"atiadlxx.dll");
        if (!m || !bind(m, "ADL2_Main_Control_Create", create) || !bind(m, "ADL2_Adapter_NumberOfAdapters_Get", adapterCount) ||
            !bind(m, "ADL2_Adapter_AdapterInfo_Get", adapterInfo) || !bind(m, "ADL2_New_QueryPMLogData_Get", query))
            return;
        int n = 0;
        if (create(allocate, 1, &context) != 0 || adapterCount(context, &n) != 0 || n <= 0 || n > 256) return;
        std::vector<AdapterInfo> info(static_cast<size_t>(n));
        if (adapterInfo(context, info.data(), int(sizeof(AdapterInfo)) * n) != 0) return;
        std::vector<int> buses;  // one card shows up once per output
        for (const AdapterInfo& a : info) {
            bool seen = false;
            for (int b : buses) seen = seen || b == a.bus;
            Log log{};
            if (seen || query(context, a.index, &log) != 0) continue;
            buses.push_back(a.bus);
            const std::string name(a.name, strnlen(a.name, sizeof a.name));
            gpus.push_back({a.index, widen(name)});
        }
    }
    bool read(int adapter, int code, double& v) const {
        Log log{};
        log.size = sizeof log;
        if (query(context, adapter, &log) != 0 || !log.sensors[code].supported) return false;
        v = log.sensors[code].value;
        return true;
    }
};

class AmdReader : public Reader {
    const Adl& adl_;
    int adapter_, code_;
public:
    AmdReader(const Adl& a, int adapter, int code) : adl_(a), adapter_(adapter), code_(code) {}
    bool read(double& v) override { return adl_.read(adapter_, code_, v); }
};

// ---- Provider ---------------------------------------------------------------

class GpuProvider : public Provider {
    // Kept for the life of the process: readers on other threads use them.
    static const Nvml& nvidia() { static const Nvml* n = new Nvml; return *n; }
    static const Adl& amd() { static const Adl* a = new Adl; return *a; }

    // Calls visit(info, make reader) for every sensor that answers.
    template <class Visit> void each(Visit visit) {
        const Nvml& nv = nvidia();
        unsigned n = 0;
        if (nv.ok && nv.count(&n) == 0)
            for (unsigned i = 0; i < n; ++i) {
                Nvml::Dev d;
                char name[96] = "NVIDIA GPU";
                if (nv.handle(i, &d) != 0) continue;
                nv.name(d, name, sizeof name);
                for (const Metric& m : kNvidia) {
                    double v;
                    if (nv.read(d, m.code, v))
                        visit(info("gpu.nv", i, widen(name), m), [&] { return std::make_unique<NvReader>(nv, d, m.code); });
                }
            }
        const Adl& adl = amd();
        for (size_t i = 0; i < adl.gpus.size(); ++i)
            for (const Metric& m : kAmd) {
                double v;
                if (adl.read(adl.gpus[i].index, m.code, v))
                    visit(info("gpu.amd", unsigned(i), adl.gpus[i].name, m),
                          [&] { return std::make_unique<AmdReader>(adl, adl.gpus[i].index, m.code); });
            }
    }
    static SensorInfo info(const char* prefix, unsigned i, const std::wstring& device, const Metric& m) {
        SensorInfo s;
        s.id = prefix + std::to_string(i) + "." + m.key;
        s.device = device;
        s.name = m.name;
        s.kind = m.kind;
        s.resolution = m.resolution;
        s.maxHz = m.hz;
        return s;
    }

public:
    void list(std::vector<SensorInfo>& out) override {
        each([&](const SensorInfo& s, auto) { out.push_back(s); });
    }
    bool open(const std::string& id, OpenResult& r) override {
        if (id.compare(0, 4, "gpu.")) return false;
        r.health = Health::NotFound;
        each([&](const SensorInfo& s, auto make) {
            if (s.id != id || r.reader) return;
            r.info = s;
            r.reader = make();
            r.health = Health::Ok;
        });
        return true;
    }
};

}  // namespace

std::unique_ptr<Provider> makeGpuProvider() { return std::make_unique<GpuProvider>(); }

}  // namespace mtn
