#include "settings.h"

#include "dark.h"
#include "painter.h"
#include "resource.h"
#include "sensors.h"

#include <commctrl.h>
#include <commdlg.h>
#include <windowsx.h>

#include <cwctype>
#include <map>
#include <memory>
#include <thread>

namespace mtn {
namespace {

constexpr UINT WM_SENSORS = WM_APP + 1;
constexpr int kSpeeds[] = {1000, 500, 100, 50, 10, 1};

struct Dialog {
    HWND hwnd = nullptr;
    GraphConfig graph;
    AppConfig app;
    bool isNew = false, dark = false;

    std::vector<SensorInfo> sensors;
    bool loaded = false, filling = false;
    Kind kind = Kind::Temperature;
    std::wstring unit;
    std::vector<double> details;
    std::string customColor = "#808080";

    HWND item(int id) const { return GetDlgItem(hwnd, id); }
    bool fahrenheit() const { return ComboBox_GetCurSel(item(IDC_UNIT)) == 1; }

    // ---- Sensor list

    void loadSensors() {
        setTreeMessage(L"Looking for sensors\u2026");
        HWND target = hwnd;
        std::thread([target] {
            auto list = std::make_unique<std::vector<SensorInfo>>(listSensors());
            if (PostMessageW(target, WM_SENSORS, 0, reinterpret_cast<LPARAM>(list.get()))) list.release();
        }).detach();
    }
    void setTreeMessage(const wchar_t* text) {
        TreeView_DeleteAllItems(item(IDC_TREE));
        insert(TVI_ROOT, text, -1);
    }
    HTREEITEM insert(HTREEITEM parent, const std::wstring& text, int index) {
        TVINSERTSTRUCTW t{};
        t.hParent = parent;
        t.hInsertAfter = TVI_LAST;
        t.item.mask = TVIF_TEXT | TVIF_PARAM;
        t.item.pszText = const_cast<wchar_t*>(text.c_str());
        t.item.lParam = index;
        return TreeView_InsertItem(item(IDC_TREE), &t);
    }
    void fillTree() {
        wchar_t buf[128];
        GetDlgItemTextW(hwnd, IDC_SEARCH, buf, 128);
        std::vector<std::wstring> words(1);
        for (const wchar_t* c = buf; *c; ++c)
            if (*c == L' ') words.emplace_back();
            else words.back() += wchar_t(std::towlower(*c));

        HWND tree = item(IDC_TREE);
        filling = true;
        SendMessageW(tree, WM_SETREDRAW, FALSE, 0);
        TreeView_DeleteAllItems(tree);
        std::map<std::wstring, HTREEITEM> groups;
        HTREEITEM selected = nullptr;
        const bool searching = buf[0] != 0;
        bool any = false;
        for (size_t i = 0; i < sensors.size(); ++i) {
            const SensorInfo& s = sensors[i];
            std::wstring all = s.device + L" " + kindInfo(s.kind).label + L" " + s.name + L" " + s.unit;
            for (wchar_t& c : all) c = wchar_t(std::towlower(c));
            bool match = true;
            for (const std::wstring& w : words) match = match && all.find(w) != std::wstring::npos;
            if (!match) continue;
            any = true;
            HTREEITEM& device = groups[s.device];
            if (!device) device = insert(TVI_ROOT, s.device, -1);
            HTREEITEM& type = groups[s.device + L"\n" + kindInfo(s.kind).label];
            if (!type) type = insert(device, kindInfo(s.kind).label, -1);
            HTREEITEM leaf = insert(type, s.name, int(i));
            if (s.id == graph.sensor) selected = leaf;
        }
        for (auto& g : groups)
            if (searching || groups.size() <= 12) TreeView_Expand(tree, g.second, TVE_EXPAND);
        if (selected) {
            TreeView_SelectItem(tree, selected);
            TreeView_EnsureVisible(tree, selected);
        } else if (HTREEITEM root = TreeView_GetRoot(tree)) {
            TreeView_EnsureVisible(tree, root);
        }
        SendMessageW(tree, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(tree, nullptr, TRUE);
        filling = false;
        if (!any) setTreeMessage(searching ? L"No sensor matches" : L"No sensors found");
    }
    void onSelect(int index) {
        if (filling || index < 0 || index >= int(sensors.size())) return;
        graph.sensor = sensors[size_t(index)].id;
        useSensor();
    }
    // Adapts the fields to what the selected sensor measures.
    void useSensor() {
        const SensorInfo* s = nullptr;
        for (const SensorInfo& c : sensors)
            if (c.id == graph.sensor) s = &c;
        const Kind old = kind;
        const bool changed = s && (s->kind != kind || s->unit != unit);
        if (s) {
            kind = s->kind;
            unit = s->unit;
            SendDlgItemMessageW(hwnd, IDC_TITLE, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(s->name.c_str()));
        }
        if (changed && kind != old) {  // the old numbers mean nothing for another quantity
            graph.bin = 0;
            graph.autoRange = true;
            const Range r = fitRange(kind, kind == Kind::Voltage ? 1 : 0, 0, false);
            graph.lo = r.lo;
            graph.hi = r.hi;
            CheckDlgButton(hwnd, IDC_FIT, BST_CHECKED);
            showRange();
        }
        fillDetail();
        InvalidateRect(item(IDC_COLOR), nullptr, TRUE);
    }

    // ---- Fields

    void fillDetail() {
        HWND c = item(IDC_DETAIL);
        ComboBox_ResetContent(c);
        ComboBox_AddString(c, L"Automatic");
        details = {0};
        for (double b : kindInfo(kind).binChoices) {
            details.push_back(b);
            const int places = b >= 1 ? 0 : b >= 0.1 ? 1 : 3;
            std::wstring text = L"Every " + formatNumber(b, places);
            const std::wstring u = kind == Kind::Other ? unit : kindInfo(kind).unit;
            if (!u.empty()) text += (kind == Kind::Load ? L"" : L" ") + u;
            ComboBox_AddString(c, text.c_str());
        }
        int sel = 0;
        for (size_t i = 0; i < details.size(); ++i)
            if (details[i] == graph.bin) sel = int(i);
        ComboBox_SetCurSel(c, sel);
    }
    void showRange() {
        const auto put = [&](int id, double v) {
            std::wstring s = formatNumber(toDisplay(v, kind, fahrenheit()), 3);
            while (s.back() == L'0') s.pop_back();
            if (s.back() == L'.') s.pop_back();
            SetDlgItemTextW(hwnd, id, s.c_str());
        };
        put(IDC_FROM, graph.lo);
        put(IDC_TO, graph.hi);
        enableRange();
    }
    void enableRange() {
        const BOOL on = !IsDlgButtonChecked(hwnd, IDC_FIT);
        for (int id : {IDC_FROM, IDC_TO}) EnableWindow(item(id), on);  // Windows smears disabled labels in dark dialogs
    }
    bool number(int id, double& out) {
        wchar_t buf[64], *end;
        GetDlgItemTextW(hwnd, id, buf, 64);
        std::wstring s;
        for (const wchar_t* c = buf; *c; ++c)
            if (*c != L',' && *c != L' ') s += *c;
        const double v = std::wcstod(s.c_str(), &end);
        if (s.empty() || *end || !(v > -1e9 && v < 1e9)) return false;
        out = fromDisplay(v, kind, fahrenheit());
        return true;
    }
    void fillColors() {
        HWND c = item(IDC_COLOR);
        ComboBox_AddString(c, L"Automatic");
        for (const PaletteColor& p : palette()) ComboBox_AddString(c, p.name);
        ComboBox_AddString(c, L"Custom\u2026");
        int sel = 0;
        for (size_t i = 0; i < palette().size(); ++i)
            if (graph.color == palette()[i].key) sel = int(i) + 1;
        if (graph.color.size() == 7 && graph.color[0] == '#') {
            customColor = graph.color;
            sel = int(palette().size()) + 1;
        }
        ComboBox_SetCurSel(c, sel);
    }
    std::string colorAt(int i) const {
        return i <= 0 ? "auto" : i <= int(palette().size()) ? palette()[size_t(i) - 1].key : customColor;
    }
    void onColor() {
        const int i = ComboBox_GetCurSel(item(IDC_COLOR));
        if (i == int(palette().size()) + 1) {
            static COLORREF recent[16];
            CHOOSECOLORW cc{};
            cc.lStructSize = sizeof cc;
            cc.hwndOwner = hwnd;
            cc.lpCustColors = recent;
            cc.rgbResult = resolveColor(customColor, kind, dark);
            cc.Flags = CC_RGBINIT | CC_FULLOPEN;
            if (ChooseColorW(&cc)) {
                char b[8];
                snprintf(b, sizeof b, "#%02X%02X%02X", GetRValue(cc.rgbResult), GetGValue(cc.rgbResult), GetBValue(cc.rgbResult));
                customColor = b;
            }
            InvalidateRect(item(IDC_COLOR), nullptr, TRUE);
        }
        graph.color = colorAt(i);
    }
    void drawColor(const DRAWITEMSTRUCT& d) {
        const bool selected = d.itemState & ODS_SELECTED && !(d.itemState & ODS_COMBOBOXEDIT);
        const COLORREF back = selected ? (dark ? RGB(0x45, 0x45, 0x45) : GetSysColor(COLOR_HIGHLIGHT))
                                       : dark ? RGB(0x2D, 0x2D, 0x2D) : GetSysColor(COLOR_WINDOW);
        SetBkColor(d.hDC, back);
        ExtTextOutW(d.hDC, 0, 0, ETO_OPAQUE, &d.rcItem, nullptr, 0, nullptr);
        if (d.itemID == UINT(-1)) return;
        const int h = d.rcItem.bottom - d.rcItem.top, m = h / 5;
        const RECT swatch{d.rcItem.left + m, d.rcItem.top + m, d.rcItem.left + m + (h - 2 * m) * 3 / 2, d.rcItem.bottom - m};
        HBRUSH b = CreateSolidBrush(resolveColor(colorAt(int(d.itemID)), kind, dark));
        FillRect(d.hDC, &swatch, b);
        DeleteObject(b);
        wchar_t text[64];
        SendMessageW(d.hwndItem, CB_GETLBTEXT, d.itemID, reinterpret_cast<LPARAM>(text));
        RECT r = d.rcItem;
        r.left = swatch.right + m * 2;
        SetTextColor(d.hDC, dark ? RGB(0xEF, 0xEF, 0xEF) : GetSysColor(selected ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT));
        DrawTextW(d.hDC, text, -1, &r, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    }

    void init() {
        const auto choices = [&](int id, std::initializer_list<const wchar_t*> list, int sel) {
            for (const wchar_t* s : list) ComboBox_AddString(item(id), s);
            ComboBox_SetCurSel(item(id), sel);
        };
        SetWindowTextW(hwnd, isNew ? L"New graph" : L"Graph settings");
        SendDlgItemMessageW(hwnd, IDC_SEARCH, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Search, e.g. power"));
        SetDlgItemTextW(hwnd, IDC_TITLE, widen(graph.title).c_str());
        SendDlgItemMessageW(hwnd, IDC_TITLE, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Name of the sensor"));
        choices(IDC_UNIT, {L"\u00B0C", L"\u00B0F"}, app.fahrenheit);
        choices(IDC_THEME, {L"Same as Windows", L"Dark", L"Light"}, app.theme == "dark" ? 1 : app.theme == "light" ? 2 : 0);
        choices(IDC_LINE, {L"Exact", L"Slightly smooth", L"Smooth"}, graph.smoothing);
        choices(IDC_HEIGHT, {L"Time", L"Compressed, shows rare values"}, graph.logHeight);
        int speed = 0;
        for (int i = 0; i < int(std::size(kSpeeds)); ++i) {
            const std::wstring n = std::to_wstring(kSpeeds[i]) + L" per second";
            ComboBox_AddString(item(IDC_SPEED), i == 0 ? (L"Fastest, up to " + n).c_str() : n.c_str());
            if (kSpeeds[i] >= graph.hz) speed = i;
        }
        ComboBox_SetCurSel(item(IDC_SPEED), speed);
        CheckDlgButton(hwnd, IDC_FIT, graph.autoRange);
        CheckDlgButton(hwnd, IDC_KEEP, graph.keepData);
        CheckDlgButton(hwnd, IDC_TOPMOST, graph.topmost);
        fillColors();
        fillDetail();
        showRange();
        themeDialog(hwnd, dark);
        loadSensors();
    }

    bool accept() {
        const bool fit = IsDlgButtonChecked(hwnd, IDC_FIT);
        double lo = graph.lo, hi = graph.hi;
        if (!fit && (!number(IDC_FROM, lo) || !number(IDC_TO, hi) || !(hi > lo))) {
            MessageBoxW(hwnd, L"The axis needs two numbers, with the first one lower.", L"Graph settings", MB_ICONINFORMATION);
            SetFocus(item(IDC_FROM));
            return false;
        }
        graph.autoRange = fit;
        graph.lo = lo;
        graph.hi = hi;
        wchar_t title[128];
        GetDlgItemTextW(hwnd, IDC_TITLE, title, 128);
        graph.title = narrow(title);
        graph.bin = details[size_t(std::max(0, ComboBox_GetCurSel(item(IDC_DETAIL))))];
        graph.smoothing = ComboBox_GetCurSel(item(IDC_LINE));
        graph.logHeight = ComboBox_GetCurSel(item(IDC_HEIGHT)) == 1;
        graph.hz = kSpeeds[ComboBox_GetCurSel(item(IDC_SPEED))];
        graph.keepData = IsDlgButtonChecked(hwnd, IDC_KEEP);
        graph.topmost = IsDlgButtonChecked(hwnd, IDC_TOPMOST);
        app.fahrenheit = fahrenheit();
        const int t = ComboBox_GetCurSel(item(IDC_THEME));
        app.theme = t == 1 ? "dark" : t == 2 ? "light" : "system";
        return true;
    }

    INT_PTR message(UINT msg, WPARAM wp, LPARAM lp) {
        INT_PTR themed;
        if (themeDialogMessage(hwnd, msg, wp, lp, dark, themed)) return themed;
        switch (msg) {
            case WM_INITDIALOG:
                init();
                return TRUE;
            case WM_SENSORS: {
                std::unique_ptr<std::vector<SensorInfo>> list(reinterpret_cast<std::vector<SensorInfo>*>(lp));
                sensors = std::move(*list);
                loaded = true;
                fillTree();
                useSensor();
                return TRUE;
            }
            case WM_MEASUREITEM: {
                auto* m = reinterpret_cast<MEASUREITEMSTRUCT*>(lp);
                RECT r{0, 0, 0, 9};
                MapDialogRect(hwnd, &r);
                m->itemHeight = UINT(r.bottom);
                return TRUE;
            }
            case WM_DRAWITEM:
                drawColor(*reinterpret_cast<DRAWITEMSTRUCT*>(lp));
                return TRUE;
            case WM_NOTIFY: {
                auto* n = reinterpret_cast<NMHDR*>(lp);
                if (n->idFrom == IDC_TREE && n->code == TVN_SELCHANGEDW) onSelect(int(reinterpret_cast<NMTREEVIEWW*>(lp)->itemNew.lParam));
                return FALSE;
            }
            case WM_COMMAND:
                switch (LOWORD(wp)) {
                    case IDC_SEARCH:
                        if (HIWORD(wp) == EN_CHANGE && loaded) fillTree();
                        break;
                    case IDC_FIT:
                        enableRange();
                        break;
                    case IDC_COLOR:
                        if (HIWORD(wp) == CBN_SELENDOK) onColor();
                        break;
                    case IDC_UNIT:
                        if (HIWORD(wp) == CBN_SELCHANGE && kind == Kind::Temperature) showRange();
                        break;
                    case IDOK:
                        if (accept()) EndDialog(hwnd, IDOK);
                        break;
                    case IDCANCEL:
                        EndDialog(hwnd, IDCANCEL);
                        break;
                }
                return TRUE;
        }
        return FALSE;
    }

    static INT_PTR CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_INITDIALOG) {
            SetWindowLongPtrW(h, DWLP_USER, lp);
            reinterpret_cast<Dialog*>(lp)->hwnd = h;
        }
        auto* d = reinterpret_cast<Dialog*>(GetWindowLongPtrW(h, DWLP_USER));
        if (!d && msg == WM_MEASUREITEM) {  // arrives before WM_INITDIALOG
            RECT r{0, 0, 0, 9};
            MapDialogRect(h, &r);
            reinterpret_cast<MEASUREITEMSTRUCT*>(lp)->itemHeight = UINT(r.bottom);
            return TRUE;
        }
        return d ? d->message(msg, wp, lp) : FALSE;
    }
};

}  // namespace

bool editGraph(HWND owner, GraphConfig& graph, AppConfig& app, bool isNew, bool dark) {
    Dialog d;
    d.graph = graph;
    d.app = app;
    d.isNew = isNew;
    d.dark = dark;
    if (DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_SETTINGS), owner, Dialog::proc, reinterpret_cast<LPARAM>(&d)) != IDOK)
        return false;
    graph = d.graph;
    app.fahrenheit = d.app.fahrenheit;
    app.theme = d.app.theme;
    return true;
}

}  // namespace mtn
