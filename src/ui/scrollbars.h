#pragma once
#include "ui/app.h"

namespace ui {

// Scroll bars in the colours of the theme, as those of Windows only come in light and dark. They take their
// place beside the client area and send WM_VSCROLL and WM_HSCROLL, so a window uses them like the others, but
// is made without WS_VSCROLL and WS_HSCROLL. which: SB_VERT or SB_HORZ.
void AttachBars(HWND h);
void SetBar(HWND h, int which, const SCROLLINFO& s);  // SIF_DISABLENOSCROLL: stays when there is nothing to scroll
bool GetBar(HWND h, int which, SCROLLINFO& s);

// For a control of Windows that has scroll bars of its own: draws these over them.
void CoverBars(HWND h);

}  // namespace ui
