#include "painter.h"

#include <cmath>
#include <cstdlib>

using namespace Gdiplus;

namespace mtn {

const Theme& theme(bool dark) {
    static const Theme d{true, RGB(0x19, 0x19, 0x19), RGB(0xEF, 0xEF, 0xEF), RGB(0x9C, 0x9C, 0x9C),
                         RGB(0x30, 0x30, 0x30), RGB(0x47, 0x47, 0x47), RGB(0x2B, 0x2B, 0x2B)};
    static const Theme l{false, RGB(0xFF, 0xFF, 0xFF), RGB(0x19, 0x19, 0x19), RGB(0x66, 0x66, 0x66),
                         RGB(0xE7, 0xE7, 0xE7), RGB(0xC2, 0xC2, 0xC2), RGB(0xFF, 0xFF, 0xFF)};
    return dark ? d : l;
}

const std::vector<PaletteColor>& palette() {
    static const std::vector<PaletteColor> p = {
        {"red", L"Red", RGB(0xEC, 0x46, 0x47), RGB(0xEB, 0x62, 0x63)},
        {"orange", L"Orange", RGB(0xF4, 0x72, 0x30), RGB(0xE7, 0x66, 0x24)},
        {"yellow", L"Yellow", RGB(0xF2, 0xA6, 0x00), RGB(0xD2, 0x8E, 0x05)},
        {"green", L"Green", RGB(0x00, 0x8A, 0x17), RGB(0x0A, 0xAC, 0x23)},
        {"aqua", L"Aqua", RGB(0x00, 0xB8, 0x94), RGB(0x00, 0xA8, 0x88)},
        {"blue", L"Blue", RGB(0x25, 0x7D, 0xE0), RGB(0x33, 0x8C, 0xED)},
        {"violet", L"Violet", RGB(0x6A, 0x4C, 0xE2), RGB(0x98, 0x87, 0xEF)},
        {"magenta", L"Magenta", RGB(0xEE, 0x7F, 0xAC), RGB(0xE2, 0x4D, 0x8B)},
    };
    return p;
}

COLORREF resolveColor(const std::string& setting, Kind kind, bool dark) {
    if (setting.size() == 7 && setting[0] == '#') {
        const unsigned long v = std::strtoul(setting.c_str() + 1, nullptr, 16);
        return RGB(v >> 16 & 255, v >> 8 & 255, v & 255);
    }
    static const char* byKind[] = {"red", "yellow", "blue", "violet", "aqua", "green", "orange", "magenta"};
    std::string key = setting;
    for (int pass = 0; pass < 2; ++pass) {
        for (const PaletteColor& c : palette())
            if (key == c.key) return dark ? c.dark : c.light;
        key = byKind[size_t(kind)];
    }
    return palette()[0].dark;
}

struct Painter::Fonts {
    Font title, body, note, hero, value, heading;
    explicit Fonts(float s)
        : title(family(true), 15 * s, FontStyleRegular, UnitPixel),
          body(family(false), 13 * s, FontStyleRegular, UnitPixel),
          note(family(false), 12 * s, FontStyleRegular, UnitPixel),
          hero(family(true), 40 * s, FontStyleRegular, UnitPixel),
          value(family(true), 19 * s, FontStyleRegular, UnitPixel),
          heading(family(true), 18 * s, FontStyleRegular, UnitPixel) {}
    static const FontFamily* family(bool strong) {
        // Never deleted: that would happen after GDI+ has shut down, and crash.
        static const FontFamily &semibold = *new FontFamily(L"Segoe UI Semibold"), &regular = *new FontFamily(L"Segoe UI");
        const FontFamily& f = strong ? semibold : regular;
        return f.IsAvailable() ? &f : FontFamily::GenericSansSerif();
    }
};

namespace {

Color argb(COLORREF c, int alpha = 255) { return Color(BYTE(alpha), GetRValue(c), GetGValue(c), GetBValue(c)); }

enum Align { Left, Center, Right };

struct Pen2 : Pen {
    Pen2(Color c, float w) : Pen(c, w) {
        SetLineJoin(LineJoinRound);
        SetStartCap(LineCapRound);
        SetEndCap(LineCapRound);
    }
};

class Text {
    Graphics& g_;
    StringFormat f_{StringFormat::GenericTypographic()};
public:
    explicit Text(Graphics& g) : g_(g) {
        f_.SetFormatFlags(StringFormatFlagsNoWrap | StringFormatFlagsMeasureTrailingSpaces);
        f_.SetTrimming(StringTrimmingEllipsisCharacter);
    }
    float width(const std::wstring& s, const Font& font) {
        RectF r;
        g_.MeasureString(s.c_str(), int(s.size()), &font, PointF(0, 0), &f_, &r);
        return r.Width;
    }
    // Returns the width drawn.
    float draw(const std::wstring& s, const Font& font, COLORREF c, float x, float y, Align a = Left) {
        const float w = width(s, font);
        SolidBrush b(argb(c));
        g_.DrawString(s.c_str(), int(s.size()), &font, PointF(std::round(x - (a == Center ? w / 2 : a == Right ? w : 0)), std::round(y)), &f_, &b);
        return w;
    }
    void clipped(const std::wstring& s, const Font& font, COLORREF c, RectF box) {
        SolidBrush b(argb(c));
        g_.DrawString(s.c_str(), int(s.size()), &font, box, &f_, &b);
    }
    void wrapped(const std::wstring& s, const Font& font, COLORREF c, RectF box) {
        StringFormat f(StringFormat::GenericTypographic());
        f.SetAlignment(StringAlignmentCenter);
        SolidBrush b(argb(c));
        g_.DrawString(s.c_str(), int(s.size()), &font, box, &f, &b);
    }
    float wrappedHeight(const std::wstring& s, const Font& font, float w) {
        StringFormat f(StringFormat::GenericTypographic());
        RectF r;
        g_.MeasureString(s.c_str(), int(s.size()), &font, RectF(0, 0, w, 10000), &f, &r);
        return r.Height;
    }
};

void roundRect(GraphicsPath& p, RectF r, float radius) {
    const float d = radius * 2;
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.GetRight() - d, r.Y, d, d, 270, 90);
    p.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0, 90);
    p.AddArc(r.X, r.GetBottom() - d, d, d, 90, 90);
    p.CloseFigure();
}

void dot(Graphics& g, float x, float y, float r, float ring, COLORREF fill, COLORREF surface) {
    SolidBrush s(argb(surface)), f(argb(fill));
    g.FillEllipse(&s, x - r - ring, y - r - ring, 2 * (r + ring), 2 * (r + ring));
    g.FillEllipse(&f, x - r, y - r, 2 * r, 2 * r);
}

void icon(Graphics& g, int which, RectF r, COLORREF ink, bool paused, float s) {
    Pen2 pen(argb(ink), 1.6f * s);
    SolidBrush fill(argb(ink));
    const float cx = r.X + r.Width / 2, cy = r.Y + r.Height / 2;
    switch (which) {
        case kPause:
            if (paused) {
                PointF t[] = {{cx - 4 * s, cy - 6 * s}, {cx + 6 * s, cy}, {cx - 4 * s, cy + 6 * s}};
                g.FillPolygon(&fill, t, 3);
            } else {
                g.DrawLine(&pen, cx - 3 * s, cy - 5 * s, cx - 3 * s, cy + 5 * s);
                g.DrawLine(&pen, cx + 3 * s, cy - 5 * s, cx + 3 * s, cy + 5 * s);
            }
            break;
        case kReset: {
            const float q = 5.5f * s;
            g.DrawArc(&pen, cx - q, cy - q, 2 * q, 2 * q, -40, 300);
            const float a = -40 * 3.14159f / 180, x = cx + q * std::cos(a), y = cy + q * std::sin(a);
            PointF t[] = {{x + 1.2f * s, y - 4.8f * s}, {x + 1.2f * s, y + 0.8f * s}, {x - 4.4f * s, y + 0.8f * s}};
            g.FillPolygon(&fill, t, 3);
            break;
        }
        case kNew:
            g.DrawLine(&pen, cx - 6 * s, cy, cx + 6 * s, cy);
            g.DrawLine(&pen, cx, cy - 6 * s, cx, cy + 6 * s);
            break;
        case kSettings: {  // sliders
            const float knob[] = {2.5f, -3, 1};
            for (int i = 0; i < 3; ++i) {
                const float y = cy + (i - 1) * 4.8f * s, kx = cx + knob[i] * s;
                g.DrawLine(&pen, cx - 6.5f * s, y, cx + 6.5f * s, y);
                g.FillEllipse(&fill, kx - 2.3f * s, y - 2.3f * s, 4.6f * s, 4.6f * s);
            }
            break;
        }
    }
}

}  // namespace

Layout Painter::layout(float w, float h, float s) const {
    Layout l;
    l.compact = h < 380 * s;
    const float pad = 20 * s, size = 30 * s;
    for (int i = 0; i < kButtonCount; ++i)
        l.buttons[size_t(i)] = RectF(w - pad + 6 * s - (kButtonCount - i) * (size + 2 * s), 12 * s, size, size);
    const float top = (l.compact ? 62 : 156) * s;
    const float below = (l.compact ? 66 : 96) * s;  // ticks, min-max line, footer
    const float left = 66 * s;
    l.plot = RectF(left, top, std::max(10.0f, w - left - pad - 4 * s), std::max(10.0f, h - top - below));
    l.rangeY = l.plot.GetBottom() + 33 * s;
    return l;
}

void Painter::paint(Graphics& g, Layout& l, const Scene& s, float w, float h, float k) {
    if (!fonts_ || fontScale_ != k) {
        fonts_ = std::make_shared<Fonts>(k);
        fontScale_ = k;
    }
    const Fonts& f = *fonts_;
    const Theme& t = *s.theme;
    Text text(g);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.Clear(argb(t.surface));

    const RectF& p = l.plot;
    const float base = p.GetBottom(), pad = 20 * k;
    const auto px = [&](double v) { return float(p.X + (v - s.range.lo) / (s.range.hi - s.range.lo) * p.Width); };
    const auto py = [&](double sec) { return float(base - heightFraction(sec, s.top, s.logHeight) * p.Height); };
    const auto value = [&](double v) { return formatValue(v, s.kind, s.decimals, s.fahrenheit, s.unit); };
    const double width = s.shape.width;  // of one step along the axis
    const auto step = [&](double v) {
        return formatValue(v, s.kind, width >= 1 ? 0 : width >= 0.1 ? 1 : 3, s.fahrenheit, s.unit);
    };
    const size_t peak = s.shape.seconds.empty() ? 0 : tallest(s.shape);

    // ---- Header
    const float headerRight = s.showButtons ? l.buttons[0].X - 12 * k : w - pad;
    if (l.compact) {
        const std::wstring now = s.hasNow ? value(s.now) : L"";
        const float nw = text.width(now, f.value);
        text.clipped(s.title, f.title, t.ink, RectF(pad, 14 * k, std::max(1.0f, headerRight - pad - nw - 12 * k), 22 * k));
        if (!now.empty()) text.draw(now, f.value, t.ink, headerRight, 12 * k, Right);
    } else {
        text.clipped(s.title, f.title, t.ink, RectF(pad, 13 * k, std::max(1.0f, headerRight - pad), 22 * k));
        text.clipped(s.subtitle, f.note, t.ink2, RectF(pad, 34 * k, std::max(1.0f, headerRight - pad), 18 * k));
        float x = pad;
        x += text.draw(s.hasNow ? value(s.now) : L"\u2013", f.hero, t.ink, pad - 2 * k, 56 * k);
        // Reserve room for the widest reading so the row does not wobble.
        x = std::max(x, pad + text.width(value(s.kind == Kind::Clock || s.kind == Kind::Fan ? 8888 : 188.8), f.hero)) + 34 * k;
        if (s.hasData) {
            struct Tile { const wchar_t* label; std::wstring v; };
            const Tile tiles[] = {
                {L"Average", value(s.average)},
                {L"Most time at", step(s.shape.center(peak))},
            };
            for (const Tile& tile : tiles) {
                const float tw = std::max({text.width(tile.label, f.note), text.width(tile.v, f.value), 62 * k});
                if (x + tw > w - pad) break;
                text.draw(tile.label, f.note, t.ink2, x, 64 * k);
                text.draw(tile.v, f.value, t.ink, x, 80 * k);
                x += tw + 26 * k;
            }
        }
        text.draw(std::wstring(L"Time spent at each ") + kindInfo(s.kind).phrase, f.note, t.ink2, pad, 124 * k);
    }
    if (s.showButtons)
        for (int i = 0; i < kButtonCount; ++i) {
            const RectF& b = l.buttons[size_t(i)];
            if (i == s.hotButton) {
                GraphicsPath path;
                roundRect(path, b, 5 * k);
                SolidBrush hot(argb(t.ink, 26));
                g.FillPath(&hot, &path);
            }
            icon(g, i, b, i == s.hotButton || (i == kPause && s.paused) ? t.ink : t.ink2, s.paused, k);
        }

    // ---- Axes
    Pen grid(argb(t.grid), std::max(1.0f, std::floor(k)));
    const auto hline = [&](Pen& pen, float x0, float x1, float y) {  // crisp
        g.SetSmoothingMode(SmoothingModeNone);
        g.DrawLine(&pen, x0, y, x1, y);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
    };
    if (s.hasData)
        for (const TimeTick& tick : timeTicks(s.top, std::max(1, int(p.Height / (44 * k))), s.logHeight)) {
            const float y = py(tick.seconds);
            hline(grid, p.X, p.GetRight(), y);
            text.draw(tick.label, f.note, t.ink2, p.X - 8 * k, y - 8 * k, Right);
        }
    const std::vector<double> ticks = valueTicks(s.range, std::max(2, int(p.Width / (64 * k))), s.kind, s.fahrenheit);
    const double tickStep = ticks.size() > 1 ? toDisplay(ticks[1], s.kind, s.fahrenheit) - toDisplay(ticks[0], s.kind, s.fahrenheit) : 1;
    Pen axis(argb(t.axis), std::max(1.0f, std::floor(k)));
    for (double v : ticks) {
        const float x = std::round(px(v));
        g.SetSmoothingMode(SmoothingModeNone);
        g.DrawLine(&axis, x, base + 2 * k, x, base + 6 * k);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        const std::wstring label = formatTick(v, s.kind, tickStep, s.fahrenheit, s.unit);
        const float half = text.width(label, f.note) / 2;
        text.draw(label, f.note, t.ink2, std::min(std::max(x, half + 2 * k), w - half - 2 * k), base + 8 * k, Center);
    }

    // ---- The mountain: flat along the bottom, rising wherever time was spent
    std::vector<Pt> pts{{double(p.X), double(base)}};
    if (s.hasData && !s.shape.seconds.empty()) {
        const Bins& b = s.shape;
        const auto add = [&](double v, double sec) {
            const double x = px(v);
            if (x > pts.back().x + 0.01 && x < p.GetRight() - 0.01) pts.push_back({x, double(py(sec))});
        };
        // Where a fixed axis cuts through the mountain, start at its real height.
        const double c = (s.range.lo - b.center(0)) / b.width;
        if (c > 0 && c < double(b.seconds.size() - 1)) {
            const size_t i = size_t(c);
            pts[0].y = py(b.seconds[i] + (b.seconds[i + 1] - b.seconds[i]) * (c - double(i)));
        }
        add(b.center(0) - b.width, 0);
        for (size_t i = 0; i < b.seconds.size(); ++i) add(b.center(i), b.seconds[i]);
        add(b.center(b.seconds.size() - 1) + b.width, 0);
        const double e = (s.range.hi - b.center(0)) / b.width;
        double endY = base;
        if (e > 0 && e < double(b.seconds.size() - 1)) {
            const size_t i = size_t(e);
            endY = py(b.seconds[i] + (b.seconds[i + 1] - b.seconds[i]) * (e - double(i)));
        }
        pts.push_back({double(p.GetRight()), endY});
    } else {
        pts.push_back({double(p.GetRight()), double(base)});
    }
    const std::vector<Pt> curve = monotoneBezier(pts);
    {
        std::vector<PointF> q;
        q.reserve(curve.size());
        for (const Pt& c : curve) q.push_back({float(c.x), float(c.y)});
        if (s.hasData) {
            GraphicsPath area;
            area.AddBeziers(q.data(), int(q.size()));
            area.AddLine(q.back(), PointF(p.GetRight(), base));
            area.AddLine(PointF(p.GetRight(), base), PointF(p.X, base));
            area.CloseFigure();
            LinearGradientBrush shade(PointF(0, p.Y - 1), PointF(0, base + 1), argb(s.color, 150), argb(s.color, 26));
            shade.SetWrapMode(WrapModeTileFlipXY);
            g.FillPath(&shade, &area);
        }
        Pen2 line(argb(s.color), 2 * k);
        g.DrawBeziers(&line, q.data(), int(q.size()));
    }

    // ---- Min-max line under the temperatures
    if (!s.hasData) {
        Pen2 track(argb(t.grid), 3 * k);
        g.DrawLine(&track, p.X, l.rangeY, p.GetRight(), l.rangeY);
    } else {
        const auto clampX = [&](float x) { return std::min(std::max(x, p.X), p.GetRight()); };
        const float x0 = clampX(px(s.min)), x1 = clampX(px(s.max));
        Pen2 track(argb(t.grid), 3 * k), span(argb(s.color), 3 * k), cap(argb(s.color), 2 * k);
        g.DrawLine(&track, p.X, l.rangeY, p.GetRight(), l.rangeY);
        g.DrawLine(&span, x0, l.rangeY, x1, l.rangeY);
        const auto onAxis = [&](double v) { return v >= s.range.lo && v <= s.range.hi; };
        for (double v : {s.min, s.max})  // no end mark when the end is off the axis
            if (onAxis(v)) g.DrawLine(&cap, px(v), l.rangeY - 5 * k, px(v), l.rangeY + 5 * k);
        if (s.hasNow && onAxis(s.now)) dot(g, clampX(px(s.now)), l.rangeY, 4 * k, 2 * k, s.color, t.surface);

        const float y = l.rangeY + 9 * k;
        const std::wstring lo = L"Min " + value(s.min), hi = L"Max " + value(s.max);
        const float wl = text.width(lo, f.note), wh = text.width(hi, f.note), gap = 14 * k;
        float cl = std::max(x0, p.X - 40 * k + wl / 2), ch = std::min(x1, w - 6 * k - wh / 2);
        const float overlap = cl + wl / 2 + gap - (ch - wh / 2);
        if (overlap > 0) {  // close together: push the labels apart evenly
            cl -= overlap / 2;
            ch += overlap / 2;
            const float right = std::max(0.0f, ch + wh / 2 - (w - 6 * k)), leftOver = std::max(0.0f, 6 * k - (cl - wl / 2));
            cl += leftOver - right;
            ch += leftOver - right;
        }
        text.draw(lo, f.note, t.ink, cl, y, Center);
        text.draw(hi, f.note, t.ink, ch, y, Center);
    }

    // ---- Where it is right now, and where it was most
    const bool hover = s.hover && s.hasData && s.hoverX >= p.X && s.hoverX <= p.GetRight();
    if (s.hasNow && s.hasData && s.now >= s.range.lo && s.now <= s.range.hi) {
        const float x = px(s.now), y = float(curveY(curve, x));
        dot(g, x, y, 4.5f * k, 2 * k, s.color, t.surface);
    }
    if (s.hasData && !hover && !s.shape.seconds.empty()) {
        const double v = s.shape.center(peak);
        if (v > s.range.lo && v < s.range.hi) {
            const std::wstring a = step(v), b = L"  " + formatDuration(s.shape.seconds[peak]);
            const float wa = text.width(a, f.title), wb = text.width(b, f.note);
            const float left = std::min(std::max(px(v) - (wa + wb) / 2, p.X + 4 * k), p.GetRight() - wa - wb);
            const float y = std::max(p.Y - 6 * k, py(s.shape.seconds[peak]) - 30 * k);
            const SolidBrush plate(argb(t.surface));  // keeps grid lines out of the text
            g.FillRectangle(&plate, left - 3 * k, y + 2 * k, wa + wb + 6 * k, 18 * k);
            text.draw(a, f.title, t.ink, left, y);
            text.draw(b, f.note, t.ink2, left + wa, y + 3 * k);
        }
    }

    // ---- Footer
    if (!l.compact && s.hasData) {
        std::wstring foot = formatNumber(double(s.samples), 0) + L" readings in " + formatDuration(s.total);
        if (s.paused) foot += L"  \u00B7  paused";
        else if (s.rate > 0) foot += L"  \u00B7  " + formatNumber(s.rate, s.rate < 9.95 ? 1 : 0) + L" per second";
        text.draw(foot, f.note, t.ink2, pad, h - 27 * k);
    }

    // ---- Pointer readout
    if (hover) {
        const double v = s.range.lo + (s.hoverX - p.X) / p.Width * (s.range.hi - s.range.lo);
        const Bins& b = s.shape;
        const long long bin = (long long)std::floor(v / b.width + 0.5);
        const long long i = bin - b.first;
        const double sec = i >= 0 && i < (long long)b.seconds.size() ? b.seconds[size_t(i)] : 0;
        const double center = double(bin) * b.width;
        const float x = std::min(std::max(px(center), p.X), p.GetRight()), y = float(curveY(curve, x));
        Pen cross(argb(t.ink2, 150), std::max(1.0f, std::floor(k)));
        g.SetSmoothingMode(SmoothingModeNone);
        g.DrawLine(&cross, std::round(x), p.Y, std::round(x), base);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        dot(g, x, y, 4.5f * k, 2 * k, s.color, t.surface);

        const std::wstring head = sec > 0 ? formatDuration(sec) : L"No time";
        std::wstring sub = L"at " + step(center);
        if (sec > 0 && s.total > 0) {
            const double pct = 100 * sec / s.total;
            sub += L", " + (pct < 0.1 ? std::wstring(L"under 0.1") : formatNumber(pct, 1)) + L"% of the time";
        }
        const float tw = std::max(text.width(head, f.title), text.width(sub, f.note)) + 24 * k, th = 50 * k;
        float tx = x + 12 * k;
        if (tx + tw > w - 8 * k) tx = x - 12 * k - tw;
        tx = std::max(tx, 4 * k);
        const RectF box(tx, std::min(std::max(p.Y, y - th - 10 * k), base - th - 6 * k), tw, th);
        GraphicsPath path;
        roundRect(path, box, 6 * k);
        SolidBrush fill(argb(t.raised, 245));
        Pen border(argb(t.axis), 1);
        g.FillPath(&fill, &path);
        g.DrawPath(&border, &path);
        text.draw(head, f.title, t.ink, box.X + 12 * k, box.Y + 6 * k);
        text.draw(sub, f.note, t.ink2, box.X + 12 * k, box.Y + 27 * k);
    }

    // ---- Message card
    l.action = l.link = RectF();
    if (!s.message.empty()) {
        const float bw = std::min(430 * k, w - 32 * k);
        const float dh = s.detail.empty() ? 0 : text.wrappedHeight(s.detail, f.body, bw - 40 * k);
        const float bh = 26 * k + 24 * k + (dh > 0 ? dh + 8 * k : 0) + (s.action.empty() ? 0 : 48 * k) + 14 * k;
        const RectF box((w - bw) / 2, std::max(l.compact ? 50 * k : 60 * k, p.Y + (p.Height - bh) / 2 - 10 * k), bw, bh);
        GraphicsPath path;
        roundRect(path, box, 8 * k);
        SolidBrush fill(argb(t.raised));
        Pen border(argb(t.axis), 1);
        g.FillPath(&fill, &path);
        g.DrawPath(&border, &path);
        float y = box.Y + 20 * k;
        text.wrapped(s.message, f.heading, t.ink, RectF(box.X + 12 * k, y, bw - 24 * k, 28 * k));
        y += 32 * k;
        if (dh > 0) text.wrapped(s.detail, f.body, t.ink2, RectF(box.X + 20 * k, y, bw - 40 * k, dh + 4 * k));
        y += dh + 14 * k;
        if (!s.action.empty()) {
            const float aw = text.width(s.action, f.body) + 32 * k, lw = s.link.empty() ? 0 : text.width(s.link, f.body) + 24 * k;
            l.action = RectF(box.X + (bw - aw - lw) / 2, y, aw, 32 * k);
            GraphicsPath button;
            roundRect(button, l.action, 5 * k);
            SolidBrush ink(argb(t.ink, s.hotAction == 0 ? 225 : 255));
            g.FillPath(&ink, &button);
            text.draw(s.action, f.body, t.surface, l.action.X + 16 * k, y + 7 * k);
            if (!s.link.empty()) {
                l.link = RectF(l.action.GetRight(), y, lw, 32 * k);
                text.draw(s.link, f.body, s.hotAction == 1 ? t.ink : t.ink2, l.link.X + 14 * k, y + 7 * k);
            }
        }
    }
}

}  // namespace mtn
