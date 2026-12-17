#pragma once
#include <functional>
#include <string>
#include <vector>

#include "ui/app.h"

namespace ui {

struct PaletteItem {
    std::wstring group, title, detail;  // group: the heading it stands under; detail: a path, on the right
    std::function<void()> run;
    bool whenTyped = false;  // left out while nothing has been typed
};

// A list under `anchor` (in screen coordinates) that narrows down while typing, as the quick
// filter does: parts of words, or Korean initials. dynamic gives items for the text itself.
void OpenPalette(const RECT& anchor, std::vector<PaletteItem> items,
                 std::function<std::vector<PaletteItem>(const std::wstring&)> dynamic);

}  // namespace ui
