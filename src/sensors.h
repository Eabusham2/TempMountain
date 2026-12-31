// Sensors: what can be graphed, and how to read it quickly.
#pragma once
#include "core.h"

#include <memory>
#include <string>
#include <vector>

namespace mtn {

struct SensorInfo {
    std::string id;            // stable across restarts, e.g. "cpu.package.temp"
    std::wstring device;       // "Intel Core i7-13700K"
    std::wstring name;         // "CPU Package"
    Kind kind = Kind::Temperature;
    std::wstring unit;         // only used for Kind::Other
    double resolution = 0;     // smallest step the sensor reports, 0 if fine
    double maxHz = 1000;       // reading faster than this gives nothing new
};

// Reads one sensor. Created and used on a single sampling thread.
class Reader {
public:
    virtual ~Reader() = default;
    virtual bool read(double& value) = 0;
};

enum class Health { Starting, Ok, NeedsDriver, DriverOutdated, NeedsAdmin, Unsupported, NotFound, NoData };

struct OpenResult {
    Health health = Health::NotFound;
    SensorInfo info;
    std::unique_ptr<Reader> reader;
};

// One family of sensors. Calls are serialised by the hub.
class Provider {
public:
    virtual ~Provider() = default;
    virtual void list(std::vector<SensorInfo>& out) = 0;
    // Returns false if the id is not one of this provider's.
    virtual bool open(const std::string& id, OpenResult& out) = 0;
};

std::unique_ptr<Provider> makeCpuProvider();
std::unique_ptr<Provider> makeGpuProvider();
std::unique_ptr<Provider> makeWindowsProvider();
std::unique_ptr<Provider> makeHwinfoProvider();
std::unique_ptr<Provider> makeSimulatedProvider();

void useSimulatedSensors();  // for screenshots and tests
std::vector<SensorInfo> listSensors();
OpenResult openSensor(const std::string& id);

// Fast-forwards a simulated sensor so a graph can start with data in it.
bool prefillSimulated(Reader& reader, Histogram& into, double seconds);

double nowSeconds();  // monotonic, sub-microsecond
std::wstring widen(const std::string& utf8);
std::string narrow(const std::wstring& text);

}  // namespace mtn
