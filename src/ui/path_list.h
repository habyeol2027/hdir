#pragma once
#include <windows.h>

namespace ui {

// While a path is typed into the edit control, a list below it shows what is in that folder and starts with the last
// part: folders first, then files. Up and Down choose, Enter, Tab or a click takes it, Esc closes the list. A folder
// that is taken shows what is in it in turn. The keyboard stays in the edit control all the time.
// files: whether a file can be taken. If not, files are shown dimmed, only to see what the folder holds.
void AttachPathList(HWND edit, bool files);

}  // namespace ui
