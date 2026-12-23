#pragma once
#include <vector>

#include "core/i18n.h"

namespace core {

// What F1 shows: the keys of the main window, or of one tool window.
// keys: the keys in English, separated by ", "; "Ctrl+1~4" stands for Ctrl+1 to Ctrl+4. Given to Tr, for "Num +" and such.
struct ShortcutLine { Msg title, keys; };
struct ShortcutGroup { Msg title; int column; std::vector<ShortcutLine> lines; };  // column: where it goes when there is room
struct ShortcutSheet {
    Msg title;    // of the window the keys belong to; empty for the main window
    int columns;  // when there is room
    std::vector<ShortcutGroup> groups;
};

const ShortcutSheet& MainShortcuts();
const ShortcutSheet& TextCompareShortcuts();
const ShortcutSheet& FolderCompareShortcuts();
const ShortcutSheet& SearchShortcuts();
const ShortcutSheet& PcSearchShortcuts();
const ShortcutSheet& ViewerShortcuts();

// The keys of a line one by one, the ranges spelled out: "Ctrl+1~3, F5" gives Ctrl+1, Ctrl+2, Ctrl+3 and F5.
std::vector<std::wstring> SplitKeys(const wchar_t* keys);

}  // namespace core
