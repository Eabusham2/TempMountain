// Portable logic: histogram, axes, curve and settings. No Windows headers here,
// so it can be unit tested anywhere.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace mtn {

enum class Kind { Temperature, Power, Load, Clock, Fan, Voltage, Current, Other };

struct KindInfo {
    const wchar_t* label;   // "Temperature"
    const wchar_t* phrase;  // "Time spent at each <phrase>"
    const wchar_t* unit;    // "W"
    double fine;            // storage resolution
    double bin;             // smallest automatic bin width
    double minSpan;         // the axis never gets narrower than this
    double lowest, highest; // readings outside are sensor glitches and are ignored
    int decimals;           // for single readings
    std::vector<double> binChoices;
};
const KindInfo& kindInfo(Kind kind);

double toDisplay(double value, Kind kind, bool fahrenheit);
double fromDisplay(double value, Kind kind, bool fahrenheit);

// ---- Histogram: how many seconds were spent at each value -------------------

struct Bins {
    double width = 1;
    long long first = 0;          // bin i is centred on (first + i) * width
    std::vector<double> seconds;
    double center(size_t i) const { return double(first + (long long)i) * width; }
};

class Histogram {
public:
    explicit Histogram(double fine = 1) : fine_(fine) {}

    bool add(double value, double seconds);
    void clear() { *this = Histogram(fine_); }

    bool empty() const { return samples_ == 0; }
    double fine() const { return fine_; }
    double min() const { return min_; }
    double max() const { return max_; }
    double average() const { return total_ > 0 ? weighted_ / total_ : last_; }
    double last() const { return last_; }
    double totalSeconds() const { return total_; }
    uint64_t samples() const { return samples_; }

    // Regroups into bins of the given width. Total time is preserved.
    Bins bins(double width) const;

    std::string serialize() const;
    static bool deserialize(const std::string& text, Histogram& out);

private:
    void coarsen();
    double fine_;
    long long first_ = 0;
    std::vector<double> sec_;
    double min_ = 0, max_ = 0, last_ = 0, total_ = 0, weighted_ = 0;
    uint64_t samples_ = 0;
};

double autoBinWidth(Kind kind, double resolution, double span);
Bins smooth(const Bins& in, double sigmaBins);  // Gaussian, preserves total time
size_t tallest(const Bins& bins);               // index of the tallest bin

// ---- Axes -------------------------------------------------------------------

struct Range { double lo = 0, hi = 1; };
double niceStep(double rough);
Range fitRange(Kind kind, double min, double max, bool fahrenheit);
std::vector<double> valueTicks(Range r, int maxTicks, Kind kind, bool fahrenheit);

struct TimeTick { double seconds; std::wstring label; };
std::vector<TimeTick> timeTicks(double top, int maxTicks, bool logScale);
double heightFraction(double seconds, double top, bool logScale);  // 0..1

// ---- Curve ------------------------------------------------------------------

struct Pt { double x, y; };
// Smooth curve through every point that never overshoots them. Returns 3n+1
// Bezier points for n+1 inputs.
std::vector<Pt> monotoneBezier(const std::vector<Pt>& points);
double curveY(const std::vector<Pt>& bezier, double x);

// ---- Text -------------------------------------------------------------------

std::wstring formatNumber(double v, int decimals);  // 4,850.5
std::wstring formatDuration(double seconds);        // 3m 12s
// "62 °C". `unit` overrides the kind's unit for Kind::Other.
std::wstring formatValue(double v, Kind kind, int decimals, bool fahrenheit,
                         const std::wstring& unit = L"");
// "62°" - the short form for axis labels.
std::wstring formatTick(double v, Kind kind, double step, bool fahrenheit,
                        const std::wstring& unit = L"");

// ---- Settings ---------------------------------------------------------------

struct GraphConfig {
    std::string uid;                        // names the saved-data file
    std::string sensor = "cpu.package.temp";
    std::string sensorName;                 // last known, for when it is missing
    std::string title;                      // empty = the sensor's name
    std::string color = "auto";             // auto, a palette name, or #RRGGBB
    double bin = 0;                         // 0 = automatic
    bool autoRange = true;
    double lo = 20, hi = 100;
    int smoothing = 0;                      // 0 exact, 1 soft, 2 smooth
    bool logHeight = false;
    int hz = 1000;
    bool keepData = false;
    bool topmost = false;
    bool open = true;
    int x = INT32_MIN, y = INT32_MIN, w = 0, h = 0;
    bool maximized = false;
};

struct AppConfig {
    bool fahrenheit = false;
    std::string theme = "system";           // system, dark, light
    std::vector<GraphConfig> graphs;
};

std::string writeConfig(const AppConfig& config);
AppConfig readConfig(const std::string& text);

}  // namespace mtn
