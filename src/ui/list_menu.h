#pragma once
#include <windows.h>

#include <functional>

namespace ui {

// A menu in a window of its own, for what is too long for the screen: the menus of Windows have no scroll bar there,
// only two small arrows, and ignore the wheel. button: in the client area of at; a click on it closes the list, and
// the caller may move it meanwhile. align: as for ButtonMenu. Returns the id of the chosen item.
// toggle: choosing an item calls this instead and leaves the list open. Returns whether the item has a check mark now.
int ListMenu(HMENU m, HWND owner, HWND at, const RECT& button, UINT align = 0, const std::function<bool(int id)>& toggle = {});

// Whether the menu would not fit at its side of the button, and can be shown as a list.
bool NeedsList(HMENU m, HWND at, const RECT& button, UINT align);

}  // namespace ui
