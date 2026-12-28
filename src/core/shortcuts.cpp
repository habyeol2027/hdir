#include "core/shortcuts.h"

#include <string>

namespace core {

// The titles are those of the menus where there is one, so that a command has one name everywhere.
const ShortcutSheet& MainShortcuts() {
    static const ShortcutSheet s{{}, 3, {
        {Mark(L"Navigation"), 0, {
            {Mark(L"Switch panel"), L"Tab"},
            {Mark(L"Previous panel"), L"Shift+Tab"},
            {Mark(L"Panel by number"), L"Ctrl+1~4"},
            {Mark(L"Back"), L"Alt+←"},
            {Mark(L"Forward"), L"Alt+→"},
            {Mark(L"Parent folder"), L"Alt+↑, Backspace"},
            {Mark(L"Root of the drive"), L"Ctrl+\\"},
            {Mark(L"Type a path"), L"Ctrl+L, Alt+D"},
            {Mark(L"Drives of the left and right panels"), L"Alt+F1, Alt+F2"},
            {Mark(L"Refresh"), L"F5, Ctrl+R"},
            {Mark(L"Recent folders"), L"Alt+↓"},
            {Mark(L"Favorites"), L"Ctrl+D"},
            {Mark(L"Sidebar"), L"F9"},
            {Mark(L"Menu"), L"F10"},
            {Mark(L"Keyboard shortcuts"), L"F1"}}},
        {Mark(L"Tabs"), 0, {
            {Mark(L"New tab"), L"Ctrl+T"},
            {Mark(L"Close the tab"), L"Ctrl+W"},
            {Mark(L"Next tab"), L"Ctrl+Tab"},
            {Mark(L"Previous tab"), L"Ctrl+Shift+Tab"},
            {Mark(L"Open in a new tab"), L"Ctrl+Enter"},
            {Mark(L"Tab by number"), L"Alt+1~9, Alt+0"}}},
        {Mark(L"File"), 1, {
            {Mark(L"View"), L"F3"},
            {Mark(L"Edit"), L"F4"},
            {Mark(L"Copy to the other panel"), L"F6"},
            {Mark(L"Move to the other panel"), L"Shift+F6"},
            {Mark(L"New folder"), L"F7, Ctrl+Shift+N"},
            {Mark(L"Create a new file"), L"Ctrl+N"},
            {Mark(L"Rename"), L"F2"},
            {Mark(L"Rename multiple files"), L"Ctrl+M"},
            {Mark(L"Delete"), L"F8, Del"},
            {Mark(L"Delete permanently"), L"Shift+F8, Shift+Del"},
            {Mark(L"Compress to ZIP"), L"Alt+F5"},
            {Mark(L"Extract archives"), L"Alt+F9"},
            {Mark(L"Properties"), L"Alt+Enter"}}},
        {Mark(L"Edit"), 1, {
            {Mark(L"Undo"), L"Ctrl+Z"},
            {Mark(L"Cut"), L"Ctrl+X"},
            {Mark(L"Copy"), L"Ctrl+C"},
            {Mark(L"Paste"), L"Ctrl+V"},
            {Mark(L"Copy the full path"), L"Ctrl+Shift+C"},
            {Mark(L"Copy the name only"), L"Alt+Shift+C"}}},
        {Mark(L"Selection"), 1, {
            {Mark(L"Mark and go down"), L"Insert"},
            {Mark(L"Mark; a folder is measured"), L"Space"},
            {Mark(L"Mark the rows on the way"), L"Shift+↑, Shift+↓"},
            {Mark(L"Select all"), L"Ctrl+A"},
            {Mark(L"Clear the selection"), L"Esc"},
            {Mark(L"Select by pattern"), Mark(L"Num +, Ctrl++")},
            {Mark(L"Deselect by pattern"), Mark(L"Num -, Ctrl+-")},
            {Mark(L"Invert the selection"), Mark(L"Num *, Ctrl+I")}}},
        {Mark(L"View"), 2, {
            {Mark(L"Preview"), L"Ctrl+Q"},
            {Mark(L"Four panels"), L"Ctrl+Shift+Q"},
            {Mark(L"Swap the left and right panels"), L"Ctrl+U"},
            {Mark(L"Swap the upper and lower panels"), L"Ctrl+Shift+U"},
            {Mark(L"Thumbnails"), L"Ctrl+Shift+2"},
            {Mark(L"Show hidden files"), L"Ctrl+H"},
            {Mark(L"Show the Git status"), L"Ctrl+G"},
            {Mark(L"Quick filter"), L"Ctrl+S"},
            {Mark(L"Sort by name"), L"Ctrl+F3"},
            {Mark(L"Sort by extension"), L"Ctrl+F4"},
            {Mark(L"Sort by date"), L"Ctrl+F5"},
            {Mark(L"Sort by size"), L"Ctrl+F6"}}},
        {Mark(L"Path bar"), 2, {
            {Mark(L"Complete the name"), L"Tab"},
            {Mark(L"The name before"), L"Shift+Tab"}}},
        {Mark(L"Tools"), 2, {
            {Mark(L"Find files and folders"), L"Ctrl+E"},
            {Mark(L"Search for files"), L"Ctrl+F"},
            {Mark(L"Find on this PC"), L"Ctrl+Shift+F"},
            {Mark(L"Compare the two folders"), L"Shift+F2"},
            {Mark(L"Compare the text of two files"), L"Ctrl+F2"},
            {Mark(L"Calculate and check checksums"), L"Ctrl+Shift+K"},
            {Mark(L"Disk usage"), L"Ctrl+Shift+D"},
            {Mark(L"Calculate the size of all folders"), L"Alt+Shift+Enter"},
            {Mark(L"Open a terminal here"), L"Ctrl+`"},
            {Mark(L"Connect to a server"), L"Ctrl+K"}}},
    }};
    return s;
}

const ShortcutSheet& TextCompareShortcuts() {
    static const ShortcutSheet s{Mark(L"Compare text"), 2, {
        {Mark(L"Compare"), 0, {
            {Mark(L"Compare"), L"F5"},
            {Mark(L"Next"), L"Ctrl+N"},
            {Mark(L"Previous"), L"Ctrl+P"},
            {Mark(L"Only differences"), L"Ctrl+O"},
            {Mark(L"Ignore spaces"), L"Ctrl+B"},
            {Mark(L"Ignore case"), L"Ctrl+I"},
            {Mark(L"Show spaces, tabs and line ends"), L"Ctrl+H"},
            {Mark(L"Text size (Ctrl+wheel)"), L"Ctrl++, Ctrl+-, Ctrl+0"},
            {Mark(L"Choose the left file"), L"Ctrl+1"},
            {Mark(L"Choose the right file"), L"Ctrl+2"},
            {Mark(L"Next tab"), L"Ctrl+Tab"},
            {Mark(L"Previous tab"), L"Ctrl+Shift+Tab"},
            {Mark(L"Close"), L"Ctrl+W, Esc"}}},
        {Mark(L"Edit"), 1, {
            {Mark(L"Edit"), L"F2"},
            {Mark(L"Copy to the left"), L"Ctrl+L"},
            {Mark(L"Copy to the right"), L"Ctrl+R"},
            {Mark(L"Remove"), L"Ctrl+D"},
            {Mark(L"Undo"), L"Ctrl+Z"},
            {Mark(L"Redo"), L"Ctrl+Y, Ctrl+Shift+Z"},
            {Mark(L"Save"), L"Ctrl+S"}}},
    }};
    return s;
}

const ShortcutSheet& FolderCompareShortcuts() {
    static const ShortcutSheet s{Mark(L"Compare folders"), 2, {
        {Mark(L"Copy"), 0, {
            {Mark(L"Copy to the right"), L"Ctrl+R"},
            {Mark(L"Copy to the left"), L"Ctrl+L"},
            {Mark(L"Copy all that is newer to the right"), L"Ctrl+Shift+R"},
            {Mark(L"Copy all that is newer to the left"), L"Ctrl+Shift+L"},
            {Mark(L"Delete"), L"Del"}}},
        {Mark(L"View"), 1, {
            {Mark(L"Open the folder"), L"→"},
            {Mark(L"Close the folder"), L"←"},
            {Mark(L"Compare the text of two files"), L"Enter"},
            {Mark(L"Next tab"), L"Ctrl+Tab"},
            {Mark(L"Previous tab"), L"Ctrl+Shift+Tab"},
            {Mark(L"Close"), L"Ctrl+W, Esc"}}},
    }};
    return s;
}

const ShortcutSheet& SearchShortcuts() {
    static const ShortcutSheet s{Mark(L"Search for files"), 1, {
        {Mark(L"File"), 0, {
            {Mark(L"Show in the panel"), L"Enter"},
            {Mark(L"View"), L"F3"},
            {Mark(L"Copy"), L"F6"},
            {Mark(L"Move"), L"Shift+F6"},
            {Mark(L"Delete"), L"F8, Del"},
            {Mark(L"Delete permanently"), L"Shift+F8, Shift+Del"}}},
    }};
    return s;
}

const ShortcutSheet& PcSearchShortcuts() {
    static const ShortcutSheet s = [] {
        ShortcutSheet v = SearchShortcuts();
        v.title = Mark(L"Find on this PC");
        v.groups[0].lines.push_back({Mark(L"Refresh"), L"F5"});
        v.groups.push_back({Mark(L"Edit"), 0, {{Mark(L"Copy"), L"Ctrl+C"}, {Mark(L"Select all"), L"Ctrl+A"}}});
        return v;
    }();
    return s;
}

const ShortcutSheet& ViewerShortcuts() {
    static const ShortcutSheet s{Mark(L"View"), 2, {
        {Mark(L"View"), 0, {
            {Mark(L"Show as text"), L"1"},
            {Mark(L"Show as hexadecimal"), L"2"},
            {Mark(L"Show as an image"), L"3"},
            {Mark(L"Show the text of the document"), L"4"},
            {Mark(L"Wrap lines at the width of the window"), L"W"},
            {Mark(L"Choose the encoding"), L"E"},
            {Mark(L"Text size (Ctrl+wheel)"), L"Ctrl++, Ctrl+-, Ctrl+0"},
            {Mark(L"Zoom the pages"), L"+, -, 0"}}},
        {Mark(L"Navigation"), 1, {
            {Mark(L"Previous file"), L"P"},
            {Mark(L"Next file"), L"N"},
            {Mark(L"Start and end of the file"), L"Ctrl+Home, Ctrl+End"},
            {Mark(L"Close"), L"Esc"}}},
        {Mark(L"Find"), 1, {
            {Mark(L"Find"), L"Ctrl+F"},
            {Mark(L"Find next"), L"F3"},
            {Mark(L"Copy"), L"Ctrl+C"},
            {Mark(L"Select all"), L"Ctrl+A"}}},
    }};
    return s;
}

std::vector<std::wstring> SplitKeys(const wchar_t* keys) {
    std::vector<std::wstring> v;
    std::wstring s = keys;
    for (size_t a = 0; a <= s.size();) {
        size_t b = s.find(L", ", a);
        if (b == std::wstring::npos) b = s.size();
        std::wstring k = s.substr(a, b - a);
        size_t t = k.find(L'~');
        if (t != std::wstring::npos && t > 0 && t + 2 == k.size() && iswdigit(k[t - 1]) && iswdigit(k[t + 1])) {
            for (wchar_t d = k[t - 1]; d <= k[t + 1]; ++d) v.push_back(k.substr(0, t - 1) + d);
        } else if (!k.empty()) {
            v.push_back(k);
        }
        a = b + 2;
    }
    return v;
}

}  // namespace core
