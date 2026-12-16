#pragma once
#include <functional>
#include <string>
#include <vector>

#include "ui/app.h"

namespace ui {

struct PaletteItem {
    std::wstring group, title, detail;  // detail: shortcut or path, on the right
    std::function<void()> run;
    bool whenTyped = false;  // left out while nothing has been typed
    std::wstring find = {};  // further words to find it by
};

// A list under `anchor` (in screen coordinates) that narrows down while typing, as the quick
// filter does: parts of words, or Korean initials. dynamic gives items for the text itself.
void OpenPalette(const RECT& anchor, std::vector<PaletteItem> items,
                 std::function<std::vector<PaletteItem>(const std::wstring&)> dynamic);

}  // namespace ui
