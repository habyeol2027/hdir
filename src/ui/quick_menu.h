#pragma once
#include <windows.h>

#include <functional>

#include "core/toolbar.h"

namespace ui {

// The menu at the right end of the bottom row: some programs of Windows, and those the user has added.
// It opens above the button. Returns whether own has changed.
bool QuickMenu(HWND owner, const RECT& button, core::ToolItems& own, const std::function<void(const core::ToolItem&)>& open);

}  // namespace ui
