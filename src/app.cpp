// TempMountain: windows, menus and files.
#include "core.h"
#include "dark.h"
#include "painter.h"
#include "resource.h"
#include "sampler.h"
#include "settings.h"
#include "version.h"

#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>

#include <cmath>
#include <cstdio>
#include <memory>
#include <random>

namespace mtn {
namespace {

constexpr wchar_t kClass[] = L"TempMountain.Graph";
constexpr wchar_t kWebsite[] = L"https://github.com/Eabusham2/TempMountain";
constexpr UINT_PTR kFrameTimer = 1;
constexpr UINT kFrameMs = 33, kHiddenMs = 1000;
UINT g_activate;  // broadcast by a second copy of the app

// ---- Files ------------------------------------------------------------------

std::wstring g_folder;

std::wstring defaultFolder() {
    PWSTR p = nullptr;
    std::wstring s;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_CREATE, nullptr, &p))) s = std::wstring(p) + L"\\TempMountain";
    CoTaskMemFree(p);
    return s;
}
std::string readFile(const std::wstring& path) {
    std::string s;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return s;
    LARGE_INTEGER size{};
    GetFileSizeEx(h, &size);
    if (size.QuadPart > 0 && size.QuadPart < 64 << 20) {
        s.resize(size_t(size.QuadPart));
        DWORD got = 0;
        if (!ReadFile(h, &s[0], DWORD(s.size()), &got, nullptr)) got = 0;
        s.resize(got);
    }
    CloseHandle(h);
    return s;
}
// Writes next to the target first, so a crash never leaves half a file.
bool writeFile(const std::wstring& path, const std::string& text) {
    const std::wstring temp = path + L".tmp";
    HANDLE h = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD put = 0;
    const bool ok = WriteFile(h, text.data(), DWORD(text.size()), &put, nullptr) && put == text.size();
    CloseHandle(h);
    if (ok && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    DeleteFileW(temp.c_str());
    return false;
}
std::string newUid() {
    std::random_device r;
    char b[17];
    snprintf(b, sizeof b, "%08x%08x", unsigned(r()), unsigned(r()));
    return b;
}
std::wstring dataPath(const std::string& uid) {
    for (char c : uid)
        if (!std::isxdigit(static_cast<unsigned char>(c))) return {};
    return uid.empty() ? std::wstring() : g_folder + L"\\" + widen(uid) + L".data";
}

bool savePng(Gdiplus::Bitmap& image, const std::wstring& path) {
    UINT n = 0, size = 0;
    Gdiplus::GetImageEncodersSize(&n, &size);
    std::vector<char> buf(size);
    auto* codecs = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buf.data());
    if (!size || Gdiplus::GetImageEncoders(n, size, codecs) != Gdiplus::Ok) return false;
    for (UINT i = 0; i < n; ++i)
        if (!std::wcscmp(codecs[i].MimeType, L"image/png")) return image.Save(path.c_str(), &codecs[i].Clsid, nullptr) == Gdiplus::Ok;
    return false;
}

// ---- The app ----------------------------------------------------------------

struct Options {
    bool simulated = false, settings = false;
    double prefill = 0, seconds = 2;
    std::wstring snapshot;
};

class GraphWindow;

struct App {
    Options options;
    AppConfig config;
    std::vector<std::unique_ptr<GraphWindow>> windows;
    bool exiting = false;
    double nextAutosave = 0;

    bool dark() const { return config.theme == "dark" || (config.theme != "light" && systemPrefersDark()); }
    void save();
    GraphWindow* openGraph(const GraphConfig& g, const GraphWindow* beside);
    void closed(GraphWindow* w);
    void exitAll();
    void refreshAll();
    void bringForward();
};
App g_app;

// ---- One graph --------------------------------------------------------------

class GraphWindow {
public:
    HWND hwnd = nullptr;
    GraphConfig config;

    explicit GraphWindow(GraphConfig g) : config(std::move(g)) {}
    ~GraphWindow() {
        if (IsWindow(hwnd)) SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);  // no more messages to this object
        dropBuffer();
    }

    bool create(const GraphWindow* beside) {
        const HINSTANCE inst = GetModuleHandleW(nullptr);
        hwnd = CreateWindowExW(config.topmost ? WS_EX_TOPMOST : 0, kClass, L"TempMountain", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                               CW_USEDEFAULT, CW_USEDEFAULT, nullptr, nullptr, inst, this);
        if (!hwnd) return false;
        place(beside);
        Histogram seed;
        if (config.keepData) Histogram::deserialize(readFile(dataPath(config.uid)), seed);
        startSampling(std::move(seed));
        ShowWindow(hwnd, config.maximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
        return true;
    }

    // Copies the window's place into its settings.
    void rememberPlace() {
        WINDOWPLACEMENT p{};
        p.length = sizeof p;
        if (!GetWindowPlacement(hwnd, &p)) return;
        const RECT& r = p.rcNormalPosition;
        config.x = r.left;
        config.y = r.top;
        config.w = r.right - r.left;
        config.h = r.bottom - r.top;
        config.maximized = p.showCmd == SW_SHOWMAXIMIZED || (p.showCmd == SW_SHOWMINIMIZED && p.flags & WPF_RESTORETOMAXIMIZED);
    }
    void saveData() {
        const std::wstring path = dataPath(config.uid);
        if (path.empty()) return;
        const Histogram h = config.keepData ? sampler_.copy() : Histogram();
        if (h.empty()) DeleteFileW(path.c_str());  // else another sensor's data could come back
        else writeFile(path, h.serialize());
    }
    void refreshTheme() {
        dark_ = g_app.dark();
        darkTitleBar(hwnd, dark_, theme(dark_).surface);
        dirty_ = true;
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    bool snapshot(const std::wstring& path) {
        tick(true);
        std::unique_ptr<Gdiplus::Bitmap> image = render(2);
        return image && savePng(*image, path);
    }
    void openSettings(bool isNew = false) {
        GraphConfig g = config;
        if (isNew) {
            g = GraphConfig();
            g.sensor = config.sensor;
            g.hz = config.hz;
        }
        if (!editGraph(hwnd, g, g_app.config, isNew, dark_)) return;
        if (isNew) {
            g.uid = newUid();
            g_app.openGraph(g, this);
        } else {
            const bool newSensor = g.sensor != config.sensor, newSpeed = g.hz != config.hz;
            config = g;
            if (newSensor) {
                undo_ = Histogram();
                config.sensorName.clear();
            }
            if (newSensor || newSpeed) startSampling(newSensor ? Histogram() : sampler_.copy());
            SetWindowPos(hwnd, config.topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        g_app.refreshAll();
        g_app.save();
    }

private:
    Sampler sampler_;
    Sampler::State state_;
    Painter painter_;
    Layout layout_;
    Scene scene_;
    Bins bins_;
    HWND tips_ = nullptr;
    bool dark_ = true, paused_ = false, dirty_ = true, tracking_ = false, slow_ = false, fresh_ = true;
    Histogram undo_;
    Range range_{0, 1};
    double top_ = 1, lastTick_ = 0, nextTitle_ = 0, nextLook_ = 0;
    bool seen_ = true;
    std::wstring caption_;

    HDC memory_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ oldBitmap_ = nullptr;
    void* bits_ = nullptr;
    int bufferW_ = 0, bufferH_ = 0;

    float scale() const { return float(GetDpiForWindow(hwnd)) / 96; }

    void place(const GraphWindow* beside) {
        const float s = scale();
        RECT r{config.x, config.y, config.x + config.w, config.y + config.h};
        const bool known = config.w > 100 && config.h > 100 && MonitorFromRect(&r, MONITOR_DEFAULTTONULL);
        if (known) {
            WINDOWPLACEMENT p{};
            p.length = sizeof p;
            p.showCmd = SW_HIDE;
            p.rcNormalPosition = r;
            SetWindowPlacement(hwnd, &p);
            return;
        }
        int x = 0, y = 0;
        UINT flags = SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOMOVE;
        if (beside) {
            GetWindowRect(beside->hwnd, &r);
            x = r.left + int(36 * s);
            y = r.top + int(36 * s);
            flags &= ~UINT(SWP_NOMOVE);
        }
        SetWindowPos(hwnd, nullptr, x, y, int(880 * s), int(560 * s), flags);
    }

    void startSampling(Histogram seed) {
        fresh_ = true;
        sampler_.start(config.sensor, config.hz, std::move(seed), g_app.options.prefill);
        sampler_.setPaused(paused_);
    }

    // ---- Every frame

    // Fully covered windows are not worth drawing, e.g. behind a game.
    bool onScreen() {
        if (IsIconic(hwnd) || !IsWindowVisible(hwnd)) return false;
        RECT r;
        GetWindowRect(hwnd, &r);
        for (int i = 1; i < 6; ++i)
            for (int j = 1; j < 6; ++j) {
                const POINT p{r.left + (r.right - r.left) * i / 6, r.top + (r.bottom - r.top) * j / 6};
                HWND w = WindowFromPoint(p);
                if (w && GetAncestor(w, GA_ROOT) == hwnd) return true;
            }
        return false;
    }

    void tick(bool force = false) {
        const double t = nowSeconds();
        if (t >= nextLook_) {
            nextLook_ = t + 0.5;
            const bool seen = onScreen();
            if (seen && !seen_) dirty_ = true;
            seen_ = seen;
            const bool slow = !seen;
            if (slow != slow_) {
                slow_ = slow;
                SetTimer(hwnd, kFrameTimer, slow ? kHiddenMs : kFrameMs, nullptr);
            }
        }
        const bool changed = sampler_.update(state_);
        if (changed && !state_.info.name.empty()) config.sensorName = narrow(state_.info.name);
        if (t >= nextTitle_) {
            nextTitle_ = t + 1;
            updateCaption();
        }
        if (g_app.nextAutosave < t) {
            if (g_app.nextAutosave > 0) g_app.save();
            g_app.nextAutosave = t + 60;
        }
        if (!force && !seen_) return;
        const bool moving = compose(force ? 1e9 : t - lastTick_);
        lastTick_ = t;
        if (changed || moving || dirty_) {
            dirty_ = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    }

    std::wstring title() const {
        if (!config.title.empty()) return widen(config.title);
        if (!state_.info.name.empty()) return state_.info.name;
        return config.sensorName.empty() ? L"Sensor" : widen(config.sensorName);
    }
    int decimals() const {
        const KindInfo& k = kindInfo(state_.info.kind);
        if (state_.info.kind == Kind::Temperature) return state_.info.resolution >= 1 || state_.info.id.empty() ? 0 : 1;
        return k.decimals;
    }
    void updateCaption() {
        std::wstring c = title();
        if (state_.hasNow) c = formatValue(state_.now, state_.info.kind, decimals(), g_app.config.fahrenheit, state_.info.unit) + L"  " + c;
        if (c == caption_) return;
        caption_ = c;
        SetWindowTextW(hwnd, c.c_str());
    }

    // Builds the scene from the latest data. Returns true while axes still move.
    bool compose(double dt) {
        Scene& s = scene_;
        const bool f = g_app.config.fahrenheit;
        s.theme = &theme(dark_);
        s.kind = state_.info.kind;
        s.unit = state_.info.unit;
        s.fahrenheit = f;
        s.decimals = decimals();
        s.color = resolveColor(config.color, s.kind, dark_);
        s.title = title();
        s.subtitle = state_.info.device;
        s.logHeight = config.logHeight;
        s.paused = paused_;
        s.hasNow = state_.hasNow;
        s.now = state_.now;
        s.rate = state_.rate;
        const Histogram& h = state_.hist;
        s.hasData = !h.empty();
        s.min = h.min();
        s.max = h.max();
        s.average = h.average();
        s.total = h.totalSeconds();
        s.samples = h.samples();

        Range want{config.lo, config.hi};
        if (config.autoRange) {
            const double idle = s.kind == Kind::Temperature ? 50 : 0;
            want = fitRange(s.kind, s.hasData ? s.min : idle, s.hasData ? s.max : idle, f);
        }
        double wantTop = 1;
        if (s.hasData) {
            const double width = config.bin > 0 ? std::max(config.bin, state_.info.resolution)
                                                : autoBinWidth(s.kind, state_.info.resolution, want.hi - want.lo);
            bins_ = h.bins(width);
            static const double sigma[] = {0, 0.7, 1.8};
            s.shape = smooth(bins_, sigma[config.smoothing]);
            wantTop = std::max(1e-3, s.shape.seconds[tallest(s.shape)]) * (config.logHeight ? 3.5 : 1.16);
        } else {
            bins_ = s.shape = Bins();
        }
        // Glide to new axes instead of jumping.
        const double a = fresh_ ? 1 : 1 - std::exp(-std::max(0.0, dt) / 0.09);
        const double span = want.hi - want.lo;
        bool moving = false;
        const auto ease = [&](double& v, double to, double close) {
            if (std::fabs(to - v) <= close) v = to;
            else v += (to - v) * a, moving = true;
        };
        ease(range_.lo, want.lo, span * 5e-4);
        ease(range_.hi, want.hi, span * 5e-4);
        ease(top_, wantTop, wantTop * 2e-3);
        fresh_ = fresh_ && !s.hasData;
        s.range = range_;
        s.top = top_;
        composeMessage();
        return moving;
    }

    enum class Action { None, Install, Choose };
    Action action_ = Action::None;
    void composeMessage() {
        Scene& s = scene_;
        s.message = s.detail = s.action = s.link = L"";
        action_ = Action::None;
        const auto say = [&](const wchar_t* m, const wchar_t* d, const wchar_t* button, Action a, const wchar_t* link = L"") {
            s.message = m;
            s.detail = d;
            s.action = button;
            s.link = link;
            action_ = a;
        };
        const Health h = state_.health;
        if (s.hasData && h != Health::Ok && h != Health::Starting) {
            s.subtitle += L"  \u00B7  no readings right now";  // keep showing the data
            return;
        }
        switch (h) {
            case Health::NeedsDriver:
                say(L"One thing to install: PawnIO",
                    L"Windows can't read the CPU's own sensors without a driver. PawnIO is a free, signed one that many monitoring "
                    L"tools use. The graph starts by itself once it's installed.",
                    L"Install PawnIO", Action::Install, L"What is it?");
                break;
            case Health::DriverOutdated:
                say(L"PawnIO needs an update", L"The installed version can't run this app's sensor module.", L"Update PawnIO", Action::Install,
                    L"What is it?");
                break;
            case Health::NeedsAdmin:
                say(L"Administrator rights needed", L"Close TempMountain, then right-click it and choose Run as administrator.", L"", Action::None);
                break;
            case Health::Unsupported:
                say(L"This CPU isn't supported", L"TempMountain reads Intel Core and AMD Ryzen sensors directly. You can still graph another sensor.",
                    L"Choose a sensor", Action::Choose);
                break;
            case Health::NotFound:
                say(L"Sensor not found", L"Its hardware or program may not be running. The graph starts when it comes back.", L"Choose a sensor",
                    Action::Choose);
                break;
            case Health::NoData:
                say(L"No readings from this sensor", L"Still trying. You can also graph another sensor.", L"Choose a sensor", Action::Choose);
                break;
            default:
                if (s.subtitle.empty()) s.subtitle = L"Connecting to the sensor\u2026";
        }
    }

    // ---- Drawing

    void dropBuffer() {
        if (memory_) {
            SelectObject(memory_, oldBitmap_);
            DeleteObject(bitmap_);
            DeleteDC(memory_);
        }
        memory_ = nullptr;
    }
    void paint() {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT r;
        GetClientRect(hwnd, &r);
        if (r.right > 0 && r.bottom > 0) {
            if (!memory_ || bufferW_ != r.right || bufferH_ != r.bottom) {
                dropBuffer();
                BITMAPINFO b{};
                b.bmiHeader = {sizeof(BITMAPINFOHEADER), r.right, -r.bottom, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
                memory_ = CreateCompatibleDC(dc);
                bitmap_ = CreateDIBSection(dc, &b, DIB_RGB_COLORS, &bits_, nullptr, 0);
                oldBitmap_ = SelectObject(memory_, bitmap_);
                bufferW_ = r.right;
                bufferH_ = r.bottom;
            }
            if (!scene_.theme) compose(0);
            if (bits_) {
                Gdiplus::Bitmap target(r.right, r.bottom, r.right * 4, PixelFormat32bppRGB, static_cast<BYTE*>(bits_));
                Gdiplus::Graphics g(&target);
                g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
                const float s = scale();
                layout_ = painter_.layout(float(r.right), float(r.bottom), s);
                painter_.paint(g, layout_, scene_, float(r.right), float(r.bottom), s);
            }
            BitBlt(dc, 0, 0, r.right, r.bottom, memory_, 0, 0, SRCCOPY);
        }
        EndPaint(hwnd, &ps);
    }
    // The graph as a picture, without buttons or pointer.
    std::unique_ptr<Gdiplus::Bitmap> render(float s) {
        RECT r;
        GetClientRect(hwnd, &r);
        if (r.right <= 0 || r.bottom <= 0) SetRect(&r, 0, 0, int(864 * scale()), int(520 * scale()));
        const float w = std::round(float(r.right) / scale() * s), h = std::round(float(r.bottom) / scale() * s);
        auto image = std::make_unique<Gdiplus::Bitmap>(INT(w), INT(h), PixelFormat32bppRGB);
        if (image->GetLastStatus() != Gdiplus::Ok) return nullptr;
        Gdiplus::Graphics g(image.get());
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);
        Scene still = scene_;
        still.showButtons = still.hover = false;
        still.hotAction = -1;
        Painter p;
        Layout l = p.layout(w, h, s);
        p.paint(g, l, still, w, h, s);
        return image;
    }

    // ---- Commands

    bool canExport() const { return !state_.hist.empty(); }

    void copyImage() {
        auto image = render(2);
        HBITMAP bmp = nullptr;
        if (!image || image->GetHBITMAP(Gdiplus::Color(), &bmp) != Gdiplus::Ok) return;
        // The clipboard wants a plain device bitmap rather than a DIB section.
        HBITMAP copy = static_cast<HBITMAP>(CopyImage(bmp, IMAGE_BITMAP, 0, 0, 0));
        DeleteObject(bmp);
        if (copy && OpenClipboard(hwnd)) {
            EmptyClipboard();
            if (SetClipboardData(CF_BITMAP, copy)) copy = nullptr;
            CloseClipboard();
        }
        if (copy) DeleteObject(copy);
    }
    std::wstring askPath(const wchar_t* filter, const wchar_t* extension) {
        SYSTEMTIME t;
        GetLocalTime(&t);
        std::wstring name;
        for (wchar_t c : title()) name += std::wcschr(L"\\/:*?\"<>|", c) || c < 32 ? L'-' : c;
        wchar_t path[MAX_PATH];
        swprintf(path, MAX_PATH, L"%.80ls %04d-%02d-%02d %02d.%02d", name.c_str(), t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute);
        OPENFILENAMEW o{};
        o.lStructSize = sizeof o;
        o.hwndOwner = hwnd;
        o.lpstrFilter = filter;
        o.lpstrFile = path;
        o.nMaxFile = MAX_PATH;
        o.lpstrDefExt = extension;
        o.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        return GetSaveFileNameW(&o) ? path : L"";
    }
    void failed(const wchar_t* what) { MessageBoxW(hwnd, what, L"TempMountain", MB_ICONWARNING); }
    void saveImage() {
        const std::wstring path = askPath(L"PNG image (*.png)\0*.png\0", L"png");
        if (path.empty()) return;
        auto image = render(2);
        if (!image || !savePng(*image, path)) failed(L"The image couldn't be saved there. Try another folder.");
    }
    void exportCsv() {
        const std::wstring path = askPath(L"CSV table (*.csv)\0*.csv\0", L"csv");
        if (path.empty()) return;
        const Kind kind = state_.info.kind;
        const bool f = g_app.config.fahrenheit;
        std::wstring unit = kind == Kind::Other ? state_.info.unit : kind == Kind::Temperature && f ? L"\u00B0F" : kindInfo(kind).unit;
        std::string out = "\xEF\xBB\xBF" + narrow(std::wstring(kindInfo(kind).label) + (unit.empty() ? L"" : L" (" + unit + L")")) +
                          ",Seconds,Percent of time\r\n";
        const Bins& b = bins_;  // the measurements, never smoothed
        for (size_t i = 0; i < b.seconds.size(); ++i) {
            char row[96];
            snprintf(row, sizeof row, "%.10g,%.3f,%.4f\r\n", toDisplay(b.center(i), kind, f), b.seconds[i], 100 * b.seconds[i] / std::max(1e-9, scene_.total));
            out += row;
        }
        if (!writeFile(path, out)) failed(L"The table couldn't be saved there. Try another folder.");
    }
    void installDriver() {
        wchar_t found[MAX_PATH], system[MAX_PATH];
        GetSystemDirectoryW(system, MAX_PATH);
        // winget checks the download against its published hash. Its window stays
        // open so the result can be read.
        if (SearchPathW(nullptr, L"winget.exe", nullptr, MAX_PATH, found, nullptr)) {
            const std::wstring cmd = std::wstring(system) + L"\\cmd.exe";
            ShellExecuteW(hwnd, L"open", cmd.c_str(), L"/c title Installing PawnIO & winget install --id namazso.PawnIO --exact & echo. & pause", system,
                          SW_SHOWNORMAL);
        } else {
            ShellExecuteW(hwnd, L"open", L"https://pawnio.eu/", nullptr, nullptr, SW_SHOWNORMAL);
        }
    }
    void setPaused(bool p) {
        paused_ = p;
        sampler_.setPaused(p);
        updateTips();
        dirty_ = true;
    }

    void command(int id) {
        switch (id) {
            case IDM_PAUSE: setPaused(!paused_); break;
            case IDM_RESET:
                if (!canExport()) break;
                undo_ = sampler_.take();
                fresh_ = true;
                break;
            case IDM_UNDO_RESET:
                if (undo_.empty()) break;
                sampler_.restore(std::move(undo_));
                undo_ = Histogram();
                break;
            case IDM_COPY: if (canExport()) copyImage(); break;
            case IDM_SAVE_IMAGE: if (canExport()) saveImage(); break;
            case IDM_EXPORT: if (canExport()) exportCsv(); break;
            case IDM_TOPMOST:
                config.topmost = !config.topmost;
                SetWindowPos(hwnd, config.topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
                break;
            case IDM_SETTINGS: openSettings(); break;
            case IDM_NEW: openSettings(true); break;
            case IDM_FORGET: {
                auto& g = g_app.config.graphs;
                for (size_t i = g.size(); i-- > 0;)
                    if (!g[i].open) {
                        const std::wstring path = dataPath(g[i].uid);
                        if (!path.empty()) DeleteFileW(path.c_str());
                        g.erase(g.begin() + ptrdiff_t(i));
                    }
                g_app.save();
                break;
            }
            case IDM_WEBSITE: ShellExecuteW(hwnd, L"open", kWebsite, nullptr, nullptr, SW_SHOWNORMAL); break;
            case IDM_CLOSE: SendMessageW(hwnd, WM_CLOSE, 0, 0); break;
            case IDM_EXIT: g_app.exitAll(); break;
            default:
                if (id >= IDM_REOPEN_FIRST && id <= IDM_REOPEN_LAST) {
                    int n = id - IDM_REOPEN_FIRST;
                    for (const GraphConfig& g : g_app.config.graphs)
                        if (!g.open && n-- == 0) {
                            const GraphConfig copy = g;
                            g_app.openGraph(copy, this);
                            break;
                        }
                }
        }
    }

    void showMenu(POINT at) {
        HMENU m = CreatePopupMenu(), closed = CreatePopupMenu();
        const auto add = [&](int id, const wchar_t* text, bool enabled = true, bool checked = false) {
            AppendMenuW(m, MF_STRING | (enabled ? 0u : MF_GRAYED) | (checked ? MF_CHECKED : 0u), UINT_PTR(id), text);
        };
        const auto line = [&] { AppendMenuW(m, MF_SEPARATOR, 0, nullptr); };
        int n = 0;
        for (const GraphConfig& g : g_app.config.graphs)
            if (!g.open && IDM_REOPEN_FIRST + n <= IDM_REOPEN_LAST) {
                std::wstring name = widen(!g.title.empty() ? g.title : !g.sensorName.empty() ? g.sensorName : g.sensor);
                AppendMenuW(closed, MF_STRING, UINT_PTR(IDM_REOPEN_FIRST + n++), name.c_str());
            }
        if (n) {
            AppendMenuW(closed, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(closed, MF_STRING, IDM_FORGET, L"Forget these");
        }
        add(IDM_SETTINGS, L"&Settings\u2026\tF2");
        add(IDM_NEW, L"&New graph\u2026\tCtrl+N");
        AppendMenuW(m, MF_POPUP | (n ? 0u : MF_GRAYED), reinterpret_cast<UINT_PTR>(closed), L"Reopen &closed graph");
        line();
        add(IDM_PAUSE, paused_ ? L"&Resume\tSpace" : L"&Pause\tSpace");
        add(IDM_RESET, L"Start &over\tCtrl+R", canExport());
        add(IDM_UNDO_RESET, L"&Undo start over\tCtrl+Z", !undo_.empty());
        line();
        add(IDM_COPY, L"Copy &image\tCtrl+C", canExport());
        add(IDM_SAVE_IMAGE, L"Sa&ve image\u2026\tCtrl+S", canExport());
        add(IDM_EXPORT, L"&Export table\u2026\tCtrl+E", canExport());
        line();
        add(IDM_TOPMOST, L"&Always on top\tCtrl+T", true, config.topmost);
        add(IDM_WEBSITE, L"TempMountain " MTN_VERSION L" on &GitHub");
        add(IDM_EXIT, L"E&xit\tCtrl+Q");
        TrackPopupMenu(m, TPM_RIGHTBUTTON, at.x, at.y, 0, hwnd, nullptr);
        DestroyMenu(m);
    }

    // ---- Pointer

    void updateTips() {
        if (!tips_) {
            tips_ = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP, 0, 0, 0, 0, hwnd, nullptr,
                                    GetModuleHandleW(nullptr), nullptr);
            if (!tips_) return;
        }
        RECT r;
        GetClientRect(hwnd, &r);
        const Layout l = painter_.layout(float(r.right), float(r.bottom), scale());
        const wchar_t* text[] = {paused_ ? L"Resume (Space)" : L"Pause (Space)", L"Start over (Ctrl+R)", L"New graph (Ctrl+N)", L"Settings (F2)"};
        for (int i = 0; i < kButtonCount; ++i) {
            const Gdiplus::RectF& b = l.buttons[size_t(i)];
            TTTOOLINFOW t{};
            t.cbSize = sizeof t;
            t.uFlags = TTF_SUBCLASS;
            t.hwnd = hwnd;
            t.uId = UINT_PTR(i + 1);
            t.rect = {LONG(b.X), LONG(b.Y), LONG(b.GetRight()), LONG(b.GetBottom())};
            t.lpszText = const_cast<wchar_t*>(text[i]);
            SendMessageW(tips_, TTM_DELTOOLW, 0, reinterpret_cast<LPARAM>(&t));
            SendMessageW(tips_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&t));
        }
    }
    void pointer(float x, float y, bool inside) {
        Scene& s = scene_;
        const int button = s.hotButton, action = s.hotAction;
        s.hotButton = s.hotAction = -1;
        if (inside) {
            for (int i = 0; i < kButtonCount; ++i)
                if (layout_.buttons[size_t(i)].Contains(x, y)) s.hotButton = i;
            if (layout_.action.Contains(x, y)) s.hotAction = 0;
            if (layout_.link.Contains(x, y)) s.hotAction = 1;
        }
        const bool hover = inside && layout_.plot.Contains(x, y) && s.message.empty();
        if (hover || s.hover || button != s.hotButton || action != s.hotAction) dirty_ = true;
        s.hover = hover;
        s.hoverX = x;
        if (dirty_) {
            dirty_ = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    }
    void click() {
        static const int commands[] = {IDM_PAUSE, IDM_RESET, IDM_NEW, IDM_SETTINGS};
        if (scene_.hotButton >= 0) command(commands[scene_.hotButton]);
        else if (scene_.hotAction == 1) ShellExecuteW(hwnd, L"open", L"https://pawnio.eu/", nullptr, nullptr, SW_SHOWNORMAL);
        else if (scene_.hotAction == 0 && action_ == Action::Install) installDriver();
        else if (scene_.hotAction == 0 && action_ == Action::Choose) openSettings();
    }

    LRESULT message(UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
            case WM_CREATE:
                refreshTheme();
                updateTips();
                SetTimer(hwnd, kFrameTimer, kFrameMs, nullptr);
                return 0;
            case WM_TIMER:
                tick();
                return 0;
            case WM_PAINT:
                paint();
                return 0;
            case WM_ERASEBKGND:
                return 1;
            case WM_SIZE:
                if (wp != SIZE_MINIMIZED) {
                    updateTips();
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                nextLook_ = 0;
                if (slow_) SetTimer(hwnd, kFrameTimer, kFrameMs, nullptr), slow_ = false;
                return 0;
            case WM_ACTIVATE:
                nextLook_ = 0;
                if (slow_) SetTimer(hwnd, kFrameTimer, kFrameMs, nullptr), slow_ = false;
                break;
            case WM_GETMINMAXINFO:
                reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize = {LONG(340 * scale()), LONG(240 * scale())};
                return 0;
            case WM_DPICHANGED: {
                const RECT& r = *reinterpret_cast<RECT*>(lp);
                SetWindowPos(hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
                return 0;
            }
            case WM_SETTINGCHANGE:
                if (lp && !lstrcmpW(reinterpret_cast<const wchar_t*>(lp), L"ImmersiveColorSet")) g_app.refreshAll();
                break;
            case WM_MOUSEMOVE:
                if (!tracking_) {
                    TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, hwnd, 0};
                    tracking_ = TrackMouseEvent(&t);
                }
                pointer(float(GET_X_LPARAM(lp)), float(GET_Y_LPARAM(lp)), true);
                return 0;
            case WM_MOUSELEAVE:
                tracking_ = false;
                pointer(0, 0, false);
                return 0;
            case WM_SETCURSOR:
                if (LOWORD(lp) == HTCLIENT) {
                    SetCursor(LoadCursorW(nullptr, scene_.hotAction >= 0 ? IDC_HAND : IDC_ARROW));
                    return TRUE;
                }
                break;
            case WM_LBUTTONUP:
                pointer(float(GET_X_LPARAM(lp)), float(GET_Y_LPARAM(lp)), true);
                click();
                return 0;
            case WM_CONTEXTMENU: {
                POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                if (p.x == -1 && p.y == -1) {  // from the keyboard
                    p = {LONG(20 * scale()), LONG(40 * scale())};
                    ClientToScreen(hwnd, &p);
                } else {
                    POINT c = p;
                    ScreenToClient(hwnd, &c);
                    if (c.y < 0) break;  // the title bar has its own menu
                }
                showMenu(p);
                return 0;
            }
            case WM_COMMAND:
                command(LOWORD(wp));
                return 0;
            case WM_ENDSESSION:
                if (wp) g_app.save();
                if (wp && lp & ENDSESSION_CLOSEAPP) g_app.exitAll();  // an installer is about to replace the app
                return 0;
            case WM_CLOSE:
                rememberPlace();
                DestroyWindow(hwnd);
                return 0;
            case WM_DESTROY:
                KillTimer(hwnd, kFrameTimer);
                saveData();
                sampler_.stop();
                return 0;
        }
        if (msg == g_activate && g_activate) {
            g_app.bringForward();
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

public:
    static LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_NCCREATE) {
            auto* self = static_cast<GraphWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            self->hwnd = h;
            SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        auto* self = reinterpret_cast<GraphWindow*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (!self) return DefWindowProcW(h, msg, wp, lp);
        const LRESULT r = self->message(msg, wp, lp);
        if (msg == WM_NCDESTROY) {
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            g_app.closed(self);  // deletes self
        }
        return r;
    }
};

// ---- App --------------------------------------------------------------------

void App::save() {
    for (auto& w : windows) {
        w->rememberPlace();
        w->saveData();
        for (GraphConfig& g : config.graphs)
            if (g.uid == w->config.uid) g = w->config;
    }
    CreateDirectoryW(g_folder.c_str(), nullptr);
    writeFile(g_folder + L"\\settings.ini", writeConfig(config));
}

GraphWindow* App::openGraph(const GraphConfig& graph, const GraphWindow* beside) {
    auto w = std::make_unique<GraphWindow>(graph);
    w->config.open = true;
    if (w->config.uid.empty()) w->config.uid = newUid();
    bool known = false;
    for (GraphConfig& g : config.graphs)
        if (g.uid == w->config.uid) g = w->config, known = true;
    if (!known) config.graphs.push_back(w->config);
    GraphWindow* p = w.get();
    windows.push_back(std::move(w));
    if (p->create(beside)) return p;
    windows.pop_back();
    return nullptr;
}

void App::closed(GraphWindow* w) {
    for (size_t i = 0; i < windows.size(); ++i) {
        if (windows[i].get() != w) continue;
        // Closing one of several graphs puts it in the "Reopen" list. Closing
        // the last one ends the app, and it comes back next time.
        w->config.open = exiting || windows.size() == 1;
        for (GraphConfig& g : config.graphs)
            if (g.uid == w->config.uid) g = w->config;
        windows.erase(windows.begin() + ptrdiff_t(i));
        break;
    }
    save();
    if (windows.empty()) PostQuitMessage(0);
}

void App::exitAll() {
    exiting = true;
    std::vector<HWND> all;
    for (auto& w : windows) all.push_back(w->hwnd);
    for (HWND h : all) PostMessageW(h, WM_CLOSE, 0, 0);
}

void App::refreshAll() {
    allowDarkMenus(dark());
    for (auto& w : windows) w->refreshTheme();
}

void App::bringForward() {
    for (auto& w : windows) {
        if (IsIconic(w->hwnd)) ShowWindow(w->hwnd, SW_RESTORE);
        SetForegroundWindow(w->hwnd);
    }
}

// ---- Start ------------------------------------------------------------------

// Windows slows the timers of apps that are minimised or behind others. This
// one has to keep sampling there: that is when games run.
void refuseThrottling() {
    PROCESS_POWER_THROTTLING_STATE s{};
    s.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    s.ControlMask = 0x1 | 0x4;  // execution speed, timer resolution
    s.StateMask = 0;
    if (!SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &s, sizeof s)) {
        s.ControlMask = 0x1;  // Windows 10 only knows the first
        SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &s, sizeof s);
    }
}

Options parseOptions() {
    Options o;
    int n = 0;
    LPWSTR* a = CommandLineToArgvW(GetCommandLineW(), &n);
    for (int i = 1; a && i < n; ++i) {
        const std::wstring s = a[i];
        const auto next = [&] { return i + 1 < n ? std::wstring(a[++i]) : std::wstring(); };
        if (s == L"--demo") o.simulated = true;
        else if (s == L"--prefill") o.prefill = 60 * std::wcstod(next().c_str(), nullptr);
        else if (s == L"--snapshot") o.snapshot = next();
        else if (s == L"--seconds") o.seconds = std::wcstod(next().c_str(), nullptr);
        else if (s == L"--config") g_folder = next();
        else if (s == L"--settings") o.settings = true;
    }
    LocalFree(a);
    return o;
}

int run() {
    g_app.options = parseOptions();
    const Options& o = g_app.options;
    if (o.simulated) useSimulatedSensors();
    const bool own = !g_folder.empty();
    if (!own) g_folder = defaultFolder();

    g_activate = RegisterWindowMessageW(L"TempMountain.Activate");
    if (!own) {
        CreateMutexW(nullptr, FALSE, L"TempMountain.Single");
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            if (HWND first = FindWindowW(kClass, nullptr)) {
                DWORD pid = 0;
                GetWindowThreadProcessId(first, &pid);
                AllowSetForegroundWindow(pid);
                PostMessageW(first, g_activate, 0, 0);
                return 0;
            }
        }
    }

    refuseThrottling();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    INITCOMMONCONTROLSEX cc{sizeof cc, ICC_STANDARD_CLASSES | ICC_TREEVIEW_CLASSES | ICC_BAR_CLASSES};
    InitCommonControlsEx(&cc);
    ULONG_PTR token;
    Gdiplus::GdiplusStartupInput input;
    if (Gdiplus::GdiplusStartup(&token, &input, nullptr) != Gdiplus::Ok) return 1;

    const HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = GraphWindow::proc;
    wc.hInstance = inst;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(IDI_APP));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClass;
    RegisterClassExW(&wc);

    g_app.config = readConfig(readFile(g_folder + L"\\settings.ini"));
    allowDarkMenus(g_app.dark());
    for (GraphConfig& g : g_app.config.graphs)
        if (g.uid.empty() || dataPath(g.uid).empty()) g.uid = newUid();
    const std::vector<GraphConfig> saved = g_app.config.graphs;
    for (const GraphConfig& g : saved)
        if (g.open) g_app.openGraph(g, nullptr);
    if (g_app.windows.empty()) g_app.openGraph(saved.empty() ? GraphConfig() : saved[0], nullptr);
    if (g_app.windows.empty()) return 1;

    if (o.settings) PostMessageW(g_app.windows[0]->hwnd, WM_COMMAND, IDM_SETTINGS, 0);
    const double deadline = nowSeconds() + o.seconds;
    int code = 0;
    HACCEL keys = LoadAcceleratorsW(inst, MAKEINTRESOURCEW(IDR_ACCEL));
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (!o.snapshot.empty() && nowSeconds() > deadline && !g_app.windows.empty()) {
            code = g_app.windows[0]->snapshot(o.snapshot) ? 0 : 2;
            break;
        }
        HWND root = m.hwnd ? GetAncestor(m.hwnd, GA_ROOT) : nullptr;
        if (root && TranslateAcceleratorW(root, keys, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    g_app.windows.clear();
    Gdiplus::GdiplusShutdown(token);
    return code;
}

}  // namespace
}  // namespace mtn

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) { return mtn::run(); }
