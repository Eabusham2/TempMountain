#include "dark.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <vssym32.h>

namespace mtn {
namespace {

constexpr COLORREF kBack = RGB(0x20, 0x20, 0x20), kField = RGB(0x2D, 0x2D, 0x2D), kInk = RGB(0xEF, 0xEF, 0xEF),
                   kDim = RGB(0x9C, 0x9C, 0x9C);

DWORD windowsBuild() {
    static const DWORD build = [] {
        using Fn = LONG(WINAPI*)(OSVERSIONINFOW*);
        OSVERSIONINFOW v{};
        v.dwOSVersionInfoSize = sizeof v;
        if (auto f = reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"))))
            f(&v);
        return v.dwBuildNumber;
    }();
    return build;
}

// Windows has no documented switch for dark menus and controls. These entry
// points have been stable since Windows 10 1903; without them the app simply
// keeps light menus.
template <class F> F uxthemeOrdinal(int ordinal) {
    static HMODULE m = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!m || windowsBuild() < 18362) return nullptr;
    return reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(m, MAKEINTRESOURCEA(ordinal))));
}

HBRUSH brush(COLORREF c) {
    static HBRUSH back = CreateSolidBrush(kBack), field = CreateSolidBrush(kField);
    return c == kBack ? back : field;
}

// Themed check boxes ignore the text colour a dialog asks for, so draw them.
LRESULT drawCheckBox(NMCUSTOMDRAW* d) {
    if (d->dwDrawStage != CDDS_PREPAINT) return CDRF_DODEFAULT;
    HWND h = d->hdr.hwndFrom;
    HTHEME theme = OpenThemeData(h, L"Button");
    if (!theme) return CDRF_DODEFAULT;
    const bool checked = SendMessageW(h, BM_GETCHECK, 0, 0) == BST_CHECKED;
    const bool disabled = !IsWindowEnabled(h);
    int state = checked ? CBS_CHECKEDNORMAL : CBS_UNCHECKEDNORMAL;
    state += disabled ? 3 : d->uItemState & CDIS_SELECTED ? 2 : d->uItemState & CDIS_HOT ? 1 : 0;
    RECT r = d->rc;
    FillRect(d->hdc, &r, brush(kBack));
    SIZE box{};
    GetThemePartSize(theme, d->hdc, BP_CHECKBOX, state, nullptr, TS_DRAW, &box);
    RECT b{r.left, r.top + (r.bottom - r.top - box.cy) / 2, 0, 0};
    b.right = b.left + box.cx;
    b.bottom = b.top + box.cy;
    DrawThemeBackground(theme, d->hdc, BP_CHECKBOX, state, &b, nullptr);
    CloseThemeData(theme);
    wchar_t text[128];
    GetWindowTextW(h, text, 128);
    r.left = b.right + box.cx / 3;
    SetBkMode(d->hdc, TRANSPARENT);
    SetTextColor(d->hdc, disabled ? kDim : kInk);
    const bool cues = !(SendMessageW(h, WM_QUERYUISTATE, 0, 0) & UISF_HIDEACCEL);
    DrawTextW(d->hdc, text, -1, &r, DT_SINGLELINE | DT_VCENTER | (cues ? 0 : DT_HIDEPREFIX));
    if ((d->uItemState & CDIS_FOCUS) && !(SendMessageW(h, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS)) DrawFocusRect(d->hdc, &r);
    return CDRF_SKIPDEFAULT;
}

}  // namespace

bool systemPrefersDark() {
    DWORD light = 1, size = sizeof light;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme",
                 RRF_RT_REG_DWORD, nullptr, &light, &size);
    return light == 0;
}

void allowDarkMenus(bool dark) {
    if (auto setMode = uxthemeOrdinal<int(WINAPI*)(int)>(135)) setMode(dark ? 2 : 3);  // 2 = force dark, 3 = force light
    if (auto flush = uxthemeOrdinal<void(WINAPI*)()>(136)) flush();
}

void darkTitleBar(HWND w, bool dark, COLORREF background) {
    BOOL on = dark;
    DwmSetWindowAttribute(w, 20, &on, sizeof on);                  // DWMWA_USE_IMMERSIVE_DARK_MODE
    DwmSetWindowAttribute(w, 35, &background, sizeof background);  // DWMWA_CAPTION_COLOR, Windows 11
}

void themeDialog(HWND dialog, bool dark) {
    darkTitleBar(dialog, dark, dark ? kBack : GetSysColor(COLOR_3DFACE));
    if (!dark) return;
    const auto allow = uxthemeOrdinal<bool(WINAPI*)(HWND, bool)>(133);
    if (!allow) return;
    allow(dialog, true);
    for (HWND c = GetWindow(dialog, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
        wchar_t name[32];
        GetClassNameW(c, name, 32);
        allow(c, true);
        const bool combo = !lstrcmpiW(name, L"ComboBox") || !lstrcmpiW(name, L"Edit");
        SetWindowTheme(c, combo ? L"DarkMode_CFD" : L"DarkMode_Explorer", nullptr);
        if (!lstrcmpiW(name, WC_TREEVIEWW)) {
            TreeView_SetBkColor(c, kField);
            TreeView_SetTextColor(c, kInk);
        }
    }
}

bool themeDialogMessage(HWND dialog, UINT msg, WPARAM wp, LPARAM lp, bool dark, INT_PTR& result) {
    if (!dark) return false;
    HDC dc = reinterpret_cast<HDC>(wp);
    switch (msg) {
        case WM_CTLCOLORDLG:
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX: {
            const bool field = msg == WM_CTLCOLOREDIT || msg == WM_CTLCOLORLISTBOX;
            const COLORREF back = field ? kField : kBack;
            SetTextColor(dc, msg == WM_CTLCOLORSTATIC && !IsWindowEnabled(reinterpret_cast<HWND>(lp)) ? kDim : kInk);
            SetBkColor(dc, back);
            result = reinterpret_cast<INT_PTR>(brush(back));
            return true;
        }
        case WM_NOTIFY: {
            auto* n = reinterpret_cast<NMHDR*>(lp);
            wchar_t name[16];
            if (n->code != NM_CUSTOMDRAW || !GetClassNameW(n->hwndFrom, name, 16) || lstrcmpiW(name, L"Button")) return false;
            if ((GetWindowLongW(n->hwndFrom, GWL_STYLE) & BS_TYPEMASK) != BS_AUTOCHECKBOX) return false;
            SetWindowLongPtrW(dialog, DWLP_MSGRESULT, drawCheckBox(reinterpret_cast<NMCUSTOMDRAW*>(lp)));
            result = TRUE;
            return true;
        }
    }
    return false;
}

}  // namespace mtn
