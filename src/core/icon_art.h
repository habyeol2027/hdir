#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace core {

// The coloured icons of the toolbar, drawn from shapes and so sharp at any size. name: that of a toolbar
// command, or "copy-left", "move-left", "folder", "program", "document", "up", "down", "save",
// "onlydiff", "space", "case", "subtree", "same". Returns px * px pixels, 0xAARRGGBB with the colours multiplied
// by alpha, from the top down; none for a name it does not know.
std::vector<uint32_t> DrawIcon(const std::wstring& name, int px);

}  // namespace core
