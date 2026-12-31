// Draws a graph with GDI+. Knows nothing about windows, so the same code makes
// the on-screen picture and the exported image.
#pragma once
#include "core.h"

#include <windows.h>
#include <objidl.h>

#include <algorithm>
namespace Gdiplus { using std::max; using std::min; }
#include <gdiplus.h>

#include <array>
#include <memory>
#include <string>
#include <vector>

namespace mtn {

struct Theme {
    bool dark;
    COLORREF surface, ink, ink2, grid, axis, raised;
};
const Theme& theme(bool dark);

struct PaletteColor { const char* key; const wchar_t* name; COLORREF light, dark; };
const std::vector<PaletteColor>& palette();
// "auto" gives every kind of sensor its own colour: temperature is red.
COLORREF resolveColor(const std::string& setting, Kind kind, bool dark);

enum Button { kPause, kReset, kNew, kSettings, kButtonCount };

struct Scene {
    const Theme* theme = nullptr;
    COLORREF color = 0;
    Kind kind = Kind::Temperature;
    std::wstring unit;
    bool fahrenheit = false;
    int decimals = 0;

    std::wstring title, subtitle;
    Bins shape;               // time per value, smoothed if asked: what the curve shows
    Range range;              // left and right end of the axis
    double top = 1;           // seconds at the top of the plot
    bool logHeight = false;

    bool hasData = false;
    double min = 0, max = 0, average = 0, total = 0;
    uint64_t samples = 0;
    double rate = 0;
    bool hasNow = false;
    double now = 0;
    bool paused = false;

    std::wstring message, detail, action, link;  // shown instead of data

    bool showButtons = true;
    int hotButton = -1;
    int hotAction = -1;       // 0 = action, 1 = link
    bool hover = false;
    float hoverX = 0;
};

struct Layout {
    Gdiplus::RectF plot;
    float rangeY = 0;         // the min-max line
    bool compact = false;
    std::array<Gdiplus::RectF, kButtonCount> buttons;
    Gdiplus::RectF action, link;
};

class Painter {
public:
    Layout layout(float width, float height, float scale) const;
    // Fills in layout.action / layout.link when the scene shows them.
    void paint(Gdiplus::Graphics& g, Layout& layout, const Scene& s, float width, float height, float scale);

private:
    struct Fonts;
    std::shared_ptr<Fonts> fonts_;
    float fontScale_ = 0;
};

}  // namespace mtn
