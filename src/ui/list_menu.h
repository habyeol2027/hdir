#pragma once
#include <windows.h>

#include <functional>

namespace ui {

struct ListIcon {
    HBITMAP picture = nullptr;  // 32 bits, premultiplied alpha; not owned
    wchar_t glyph = 0;          // instead of a picture
};

// A menu in a window of its own, for what is too long for the screen: the menus of Windows have no scroll bar there,
// only two small arrows, and ignore the wheel. button: in the client area of at; a click on it closes the list, and
// the caller may move it meanwhile. align: as for ButtonMenu. Returns the id of the chosen item.
// toggle: choosing an item calls this instead and leaves the list open. Returns whether the item has a check mark now.
// icon: gives each item one, in a column of its own beside the check marks. Asked with every drawing.
// most: how high it may get, and then it keeps away from the edges of the screen too; 0: as high as there is room.
int ListMenu(HMENU m, HWND owner, HWND at, const RECT& button, UINT align = 0, const std::function<bool(int id)>& toggle = {},
             const std::function<ListIcon(int id)>& icon = {}, int most = 0);

// Whether the menu would not fit at its side of the button, and can be shown as a list.
bool NeedsList(HMENU m, HWND at, const RECT& button, UINT align);

}  // namespace ui
