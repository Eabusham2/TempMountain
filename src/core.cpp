#include "core.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <sstream>

namespace mtn {

const KindInfo& kindInfo(Kind kind) {
    static const KindInfo table[] = {
        {L"Temperature", L"temperature", L"\u00B0C", 0.125, 1, 40, -60, 200, 0, {0.5, 1, 2, 5}},
        {L"Power", L"power level", L"W", 0.125, 1, 40, 0, 5000, 1, {0.5, 1, 2, 5, 10}},
        {L"Load", L"load level", L"%", 0.125, 1, 100, 0, 1000, 0, {1, 2, 5, 10}},
        {L"Clock speed", L"clock speed", L"MHz", 1, 25, 1000, 0, 100000, 0, {10, 25, 50, 100}},
        {L"Fan speed", L"fan speed", L"RPM", 1, 25, 1000, 0, 100000, 0, {10, 25, 50, 100}},
        {L"Voltage", L"voltage", L"V", 0.001, 0.005, 0.4, -100, 1000, 3, {0.001, 0.005, 0.01, 0.05}},
        {L"Current", L"current", L"A", 0.125, 1, 20, -1000, 5000, 1, {0.5, 1, 2, 5}},
        {L"Other", L"value", L"", 0.1, 1, 10, -1e9, 1e9, 1, {1, 2, 5, 10, 100}},
    };
    return table[size_t(kind)];
}

double toDisplay(double v, Kind kind, bool f) {
    return f && kind == Kind::Temperature ? v * 9 / 5 + 32 : v;
}
double fromDisplay(double v, Kind kind, bool f) {
    return f && kind == Kind::Temperature ? (v - 32) * 5 / 9 : v;
}

// ---- Histogram --------------------------------------------------------------

namespace {
constexpr long long kMaxBins = 60000;

long long binIndex(double value, double width) {
    return (long long)std::floor(value / width + 0.5 + 1e-9);
}
}  // namespace

bool Histogram::add(double value, double seconds) {
    if (!std::isfinite(value) || !std::isfinite(seconds) || seconds < 0) return false;
    long long i = binIndex(value, fine_);
    if (sec_.empty()) {
        first_ = i;
        sec_.push_back(0);
    }
    // Widely spread values: use coarser storage instead of a huge array.
    while (std::max(first_ + (long long)sec_.size(), i + 1) - std::min(first_, i) > kMaxBins) {
        coarsen();
        i = binIndex(value, fine_);
    }
    if (i < first_) {
        sec_.insert(sec_.begin(), size_t(first_ - i), 0.0);
        first_ = i;
    } else if (i >= first_ + (long long)sec_.size()) {
        sec_.resize(size_t(i - first_ + 1), 0.0);
    }
    sec_[size_t(i - first_)] += seconds;

    min_ = samples_ ? std::min(min_, value) : value;
    max_ = samples_ ? std::max(max_, value) : value;
    last_ = value;
    total_ += seconds;
    weighted_ += value * seconds;
    ++samples_;
    return true;
}

void Histogram::coarsen() {
    Bins b = bins(fine_ * 10);
    fine_ = b.width;
    first_ = b.first;
    sec_ = std::move(b.seconds);
}

Bins Histogram::bins(double width) const {
    Bins out;
    out.width = std::max(width, fine_);
    if (sec_.empty()) return out;
    out.first = binIndex(double(first_) * fine_, out.width);
    const long long last = binIndex(double(first_ + (long long)sec_.size() - 1) * fine_, out.width);
    out.seconds.assign(size_t(last - out.first + 1), 0.0);
    for (size_t i = 0; i < sec_.size(); ++i)
        if (sec_[i] > 0)
            out.seconds[size_t(binIndex(double(first_ + (long long)i) * fine_, out.width) - out.first)] += sec_[i];
    return out;
}

std::string Histogram::serialize() const {
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s.precision(12);
    s << "TempMountain 1\n"
      << fine_ << ' ' << min_ << ' ' << max_ << ' ' << last_ << ' ' << total_ << ' ' << weighted_
      << ' ' << samples_ << '\n';
    for (size_t i = 0; i < sec_.size(); ++i)
        if (sec_[i] > 0) s << first_ + (long long)i << ' ' << sec_[i] << '\n';
    return s.str();
}

bool Histogram::deserialize(const std::string& text, Histogram& out) {
    std::istringstream s(text);
    s.imbue(std::locale::classic());
    std::string magic;
    int version = 0;
    Histogram h;
    if (!(s >> magic >> version) || magic != "TempMountain" || version != 1) return false;
    if (!(s >> h.fine_ >> h.min_ >> h.max_ >> h.last_ >> h.total_ >> h.weighted_ >> h.samples_)) return false;
    if (!(h.fine_ > 0) || !std::isfinite(h.total_)) return false;
    std::vector<std::pair<long long, double>> rows;
    long long i;
    double sec;
    while (s >> i >> sec) {
        if (!std::isfinite(sec) || sec < 0) return false;
        rows.push_back({i, sec});
    }
    if (rows.empty()) return false;
    const auto lohi = std::minmax_element(rows.begin(), rows.end());
    if (lohi.second->first - lohi.first->first >= kMaxBins) return false;
    h.first_ = lohi.first->first;
    h.sec_.assign(size_t(lohi.second->first - h.first_ + 1), 0.0);
    for (const auto& r : rows) h.sec_[size_t(r.first - h.first_)] += r.second;
    out = std::move(h);
    return true;
}

double autoBinWidth(Kind kind, double resolution, double span) {
    // Aim for at most about 150 points across the axis, but never finer than
    // the sensor itself: that would leave empty gaps between its steps.
    return std::max({kindInfo(kind).bin, resolution, niceStep(span / 150)});
}

Bins smooth(const Bins& in, double sigma) {
    if (sigma <= 0 || in.seconds.empty()) return in;
    const int r = std::max(1, int(std::ceil(sigma * 3)));
    std::vector<double> k(size_t(2 * r + 1));
    double sum = 0;
    for (int i = -r; i <= r; ++i) sum += k[size_t(i + r)] = std::exp(-0.5 * i * i / (sigma * sigma));
    for (double& v : k) v /= sum;
    Bins out;
    out.width = in.width;
    out.first = in.first - r;
    out.seconds.assign(in.seconds.size() + size_t(2 * r), 0.0);
    for (size_t i = 0; i < in.seconds.size(); ++i)
        if (in.seconds[i] > 0)
            for (size_t j = 0; j < k.size(); ++j) out.seconds[i + j] += in.seconds[i] * k[j];
    return out;
}

size_t tallest(const Bins& b) {
    return size_t(std::max_element(b.seconds.begin(), b.seconds.end()) - b.seconds.begin());
}

// ---- Axes -------------------------------------------------------------------

double niceStep(double rough) {
    if (!(rough > 0)) return 1;
    const double p = std::pow(10, std::floor(std::log10(rough) + 1e-9));
    const double m = rough / p;
    return (m <= 1 + 1e-9 ? 1 : m <= 2 + 1e-9 ? 2 : m <= 5 + 1e-9 ? 5 : 10) * p;
}

Range fitRange(Kind kind, double min, double max, bool f) {
    const KindInfo& info = kindInfo(kind);
    if (kind == Kind::Load && min >= 0 && max <= 100) return {0, 100};
    double lo = toDisplay(min, kind, f), hi = toDisplay(max, kind, f);
    const double minSpan = info.minSpan * (f && kind == Kind::Temperature ? 1.8 : 1);
    const double span = std::max(hi - lo, minSpan);
    const double step = niceStep(span / 10);
    lo = std::floor((lo - span * 0.05) / step) * step;
    hi = std::ceil((hi + span * 0.05) / step) * step;
    while (hi - lo < minSpan - 1e-9) {
        hi += step;
        if (hi - lo < minSpan - 1e-9) lo -= step;
    }
    if (min >= 0 && kind != Kind::Temperature && lo < 0) {
        lo = 0;
        hi = std::max(hi, std::ceil(minSpan / step - 1e-9) * step);
    }
    return {fromDisplay(lo, kind, f), fromDisplay(hi, kind, f)};
}

std::vector<double> valueTicks(Range r, int maxTicks, Kind kind, bool f) {
    const double lo = toDisplay(r.lo, kind, f), hi = toDisplay(r.hi, kind, f);
    std::vector<double> out;
    if (!(hi > lo) || maxTicks < 1) return out;
    double step = niceStep((hi - lo) / maxTicks);
    if (kind == Kind::Temperature) step = std::max(step, 1.0);
    for (double k = std::ceil(lo / step - 1e-6); k * step <= hi + step * 1e-6; ++k)
        out.push_back(fromDisplay(k * step, kind, f));
    return out;
}

namespace {
constexpr double kLogUnit = 0.1;  // seconds; the knee of the compressed scale
}

double heightFraction(double s, double top, bool logScale) {
    if (!(top > 0) || !(s > 0)) return 0;
    return logScale ? std::log1p(s / kLogUnit) / std::log1p(top / kLogUnit) : s / top;
}

std::vector<TimeTick> timeTicks(double top, int maxTicks, bool logScale) {
    std::vector<TimeTick> out;
    if (!(top > 0) || maxTicks < 1) return out;
    static const double nice[] = {1,    2,    5,     10,    15,    30,    60,     120,    300,   600,   900,
                                  1800, 3600, 7200,  10800, 21600, 43200, 86400,  172800, 432000};
    if (logScale) {
        for (double t : {1.0, 10.0, 60.0, 600.0, 3600.0, 36000.0, 360000.0, 3600000.0})
            if (t <= top) out.push_back({t, formatDuration(t)});
        if (out.empty()) out.push_back({top, formatDuration(top)});
        while (int(out.size()) > maxTicks) out.erase(out.begin());
        return out;
    }
    const double rough = top / maxTicks;
    double step = 0;
    if (rough < 1) step = niceStep(rough);
    for (size_t i = 0; !step && i < sizeof nice / sizeof *nice; ++i)
        if (nice[i] >= rough) step = nice[i];
    if (!step) step = niceStep(rough / 86400) * 86400;
    for (int k = 1; k * step <= top; ++k) out.push_back({k * step, formatDuration(k * step)});
    return out;
}

// ---- Curve ------------------------------------------------------------------

std::vector<Pt> monotoneBezier(const std::vector<Pt>& p) {
    const size_t n = p.size();
    if (n < 2) return p;
    std::vector<double> d(n - 1), m(n);
    for (size_t i = 0; i + 1 < n; ++i) d[i] = (p[i + 1].y - p[i].y) / (p[i + 1].x - p[i].x);
    m[0] = d[0];
    m[n - 1] = d[n - 2];
    for (size_t i = 1; i + 1 < n; ++i) m[i] = d[i - 1] * d[i] <= 0 ? 0 : (d[i - 1] + d[i]) / 2;
    for (size_t i = 0; i + 1 < n; ++i) {  // Fritsch-Carlson limiter
        if (d[i] == 0) {
            m[i] = m[i + 1] = 0;
            continue;
        }
        const double a = m[i] / d[i], b = m[i + 1] / d[i], s = a * a + b * b;
        if (s > 9) {
            const double t = 3 / std::sqrt(s);
            m[i] = t * a * d[i];
            m[i + 1] = t * b * d[i];
        }
    }
    std::vector<Pt> out;
    out.reserve(3 * n);
    out.push_back(p[0]);
    for (size_t i = 0; i + 1 < n; ++i) {
        const double h = (p[i + 1].x - p[i].x) / 3;
        out.push_back({p[i].x + h, p[i].y + m[i] * h});
        out.push_back({p[i + 1].x - h, p[i + 1].y - m[i + 1] * h});
        out.push_back(p[i + 1]);
    }
    return out;
}

double curveY(const std::vector<Pt>& b, double x) {
    if (b.empty()) return 0;
    if (x <= b.front().x) return b.front().y;
    for (size_t i = 0; i + 3 < b.size(); i += 3) {
        if (x > b[i + 3].x) continue;
        // Control points are evenly spaced in x, so x is linear in t.
        const double t = (x - b[i].x) / (b[i + 3].x - b[i].x), u = 1 - t;
        return u * u * u * b[i].y + 3 * u * u * t * b[i + 1].y + 3 * u * t * t * b[i + 2].y + t * t * t * b[i + 3].y;
    }
    return b.back().y;
}

// ---- Text -------------------------------------------------------------------

std::wstring formatNumber(double v, int decimals) {
    wchar_t buf[64];
    std::swprintf(buf, 64, L"%.*f", decimals, v);
    std::wstring s = buf;
    if (std::wcstod(buf, nullptr) == 0 && s[0] == L'-') s.erase(0, 1);
    size_t end = s.find_first_of(L".,");
    if (end == std::wstring::npos) end = s.size();
    const size_t begin = s[0] == L'-' ? 1 : 0;
    for (size_t i = end; i > begin + 3; i -= 3) s.insert(i - 3, 1, L',');
    return s;
}

std::wstring formatDuration(double s) {
    wchar_t b[64];
    if (s < 0.9995) {
        std::swprintf(b, 64, L"%.0f ms", s * 1000);
    } else if (s < 9.95) {
        const bool whole = std::fabs(s - std::round(s)) < 0.05;
        std::swprintf(b, 64, whole ? L"%.0fs" : L"%.1fs", s);
    } else {
        const long long t = std::llround(s);
        const long long dd = t / 86400, hh = t / 3600 % 24, mm = t / 60 % 60, ss = t % 60;
        if (t < 60) std::swprintf(b, 64, L"%llds", t);
        else if (t < 3600) std::swprintf(b, 64, ss ? L"%lldm %llds" : L"%lldm", mm, ss);
        else if (t < 86400) std::swprintf(b, 64, mm ? L"%lldh %lldm" : L"%lldh", hh, mm);
        else std::swprintf(b, 64, hh ? L"%lldd %lldh" : L"%lldd", dd, hh);
    }
    return b;
}

std::wstring formatValue(double v, Kind kind, int decimals, bool f, const std::wstring& unit) {
    const std::wstring u = kind == Kind::Temperature ? (f ? L"\u00B0F" : L"\u00B0C")
                           : kind == Kind::Other     ? unit
                                                     : kindInfo(kind).unit;
    std::wstring s = formatNumber(toDisplay(v, kind, f), decimals);
    if (u.empty()) return s;
    return s + (u == L"%" ? L"" : L" ") + u;
}

std::wstring formatTick(double v, Kind kind, double step, bool f, const std::wstring& unit) {
    const int decimals = step >= 1 ? 0 : std::min(4, int(std::ceil(-std::log10(step) - 1e-9)));
    if (kind == Kind::Temperature) return formatNumber(toDisplay(v, kind, f), decimals) + L"\u00B0";
    return formatValue(v, kind, decimals, f, unit);
}

// ---- Settings ---------------------------------------------------------------

namespace {

std::string oneLine(std::string s) {
    for (char& c : s)
        if (c == '\n' || c == '\r') c = ' ';
    return s;
}
bool toBool(const std::string& v) { return v == "1"; }
int toInt(const std::string& v, int lo, int hi, int fallback) {
    char* end = nullptr;
    const long n = std::strtol(v.c_str(), &end, 10);
    return end == v.c_str() || n < lo || n > hi ? fallback : int(n);
}
double toDouble(const std::string& v, double fallback) {
    std::istringstream s(v);
    s.imbue(std::locale::classic());
    double d;
    return s >> d && std::isfinite(d) ? d : fallback;
}

}  // namespace

std::string writeConfig(const AppConfig& c) {
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s.precision(10);
    s << "[app]\nfahrenheit=" << c.fahrenheit << "\ntheme=" << c.theme << "\n";
    for (const GraphConfig& g : c.graphs) {
        s << "\n[graph]\nuid=" << oneLine(g.uid) << "\nsensor=" << oneLine(g.sensor) << "\nsensorName=" << oneLine(g.sensorName)
          << "\ntitle=" << oneLine(g.title)
          << "\ncolor=" << oneLine(g.color) << "\nbin=" << g.bin << "\nautoRange=" << g.autoRange << "\nlo=" << g.lo
          << "\nhi=" << g.hi << "\nsmoothing=" << g.smoothing << "\nlogHeight=" << g.logHeight << "\nhz=" << g.hz
          << "\nkeepData=" << g.keepData << "\ntopmost=" << g.topmost << "\nopen=" << g.open;
        if (g.w > 0) s << "\nx=" << g.x << "\ny=" << g.y << "\nw=" << g.w << "\nh=" << g.h;
        s << "\nmaximized=" << g.maximized << "\n";
    }
    return s.str();
}

AppConfig readConfig(const std::string& text) {
    AppConfig c;
    std::istringstream in(text);
    std::string line, section;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        if (line[0] == '[') {
            section = line;
            if (section == "[graph]") c.graphs.emplace_back();
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (section == "[app]") {
            if (k == "fahrenheit") c.fahrenheit = toBool(v);
            else if (k == "theme" && (v == "dark" || v == "light")) c.theme = v;
        } else if (section == "[graph]") {
            GraphConfig& g = c.graphs.back();
            if (k == "uid") g.uid = v;
            else if (k == "sensor" && !v.empty()) g.sensor = v;
            else if (k == "sensorName") g.sensorName = v;
            else if (k == "title") g.title = v;
            else if (k == "color") g.color = v;
            else if (k == "bin") g.bin = std::max(0.0, toDouble(v, 0));
            else if (k == "autoRange") g.autoRange = toBool(v);
            else if (k == "lo") g.lo = toDouble(v, g.lo);
            else if (k == "hi") g.hi = toDouble(v, g.hi);
            else if (k == "smoothing") g.smoothing = toInt(v, 0, 2, 0);
            else if (k == "logHeight") g.logHeight = toBool(v);
            else if (k == "hz") g.hz = toInt(v, 1, 1000, 1000);
            else if (k == "keepData") g.keepData = toBool(v);
            else if (k == "topmost") g.topmost = toBool(v);
            else if (k == "open") g.open = toBool(v);
            else if (k == "x") g.x = toInt(v, -100000, 100000, INT32_MIN);
            else if (k == "y") g.y = toInt(v, -100000, 100000, INT32_MIN);
            else if (k == "w") g.w = toInt(v, 0, 100000, 0);
            else if (k == "h") g.h = toInt(v, 0, 100000, 0);
            else if (k == "maximized") g.maximized = toBool(v);
        }
    }
    for (GraphConfig& g : c.graphs)
        if (!(g.hi > g.lo)) g.autoRange = true;
    return c;
}

}  // namespace mtn
