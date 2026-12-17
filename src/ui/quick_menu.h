#pragma once
#include <windows.h>

#include <functional>

#include "core/toolbar.h"

namespace ui {

// The menu at the right end of the bottom row: some programs of Windows, and those the user has added.
// corner: the lower right one of the menu, on the screen. Returns whether own has changed.
bool QuickMenu(HWND owner, POINT corner, core::ToolItems& own, const std::function<void(const core::ToolItem&)>& open);

}  // namespace ui
