// Dark title bars, menus and dialog controls.
#pragma once
#include <windows.h>

namespace mtn {

bool systemPrefersDark();
void allowDarkMenus(bool dark);
void darkTitleBar(HWND window, bool dark, COLORREF background);

// Call from a dialog: once for all its controls, then for its messages.
void themeDialog(HWND dialog, bool dark);
// Returns true when handled; `result` is what the dialog procedure must return.
bool themeDialogMessage(HWND dialog, UINT msg, WPARAM wp, LPARAM lp, bool dark, INT_PTR& result);

}  // namespace mtn
