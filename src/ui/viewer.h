#pragma once
#include <functional>
#include <string>
#include <vector>

#include "ui/app.h"

namespace ui {

// Opens files[index] in its own window: text, code in colour, hex, image, PDF pages, or the text of
// a Hangul document. The other files are reached
// with the previous and next keys.
void OpenViewer(std::vector<std::wstring> files, size_t index);
void RestyleViewers(UINT oldDpi);  // the theme or g.dpi changed
void RelabelViewers();             // the language changed

// The same as a child window, for the quick view. leave: Esc or Tab was pressed in it.
HWND CreatePreview(HWND parent, std::function<void()> leave);
void ShowPreview(HWND preview, const std::wstring& path, const std::wstring& message);  // message: shown instead, unless ""

}  // namespace ui
