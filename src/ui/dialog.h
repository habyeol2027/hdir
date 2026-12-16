#pragma once
#include <functional>
#include <string>
#include <vector>

#include "ui/app.h"

namespace ui {

struct DialogButton {
    int id;
    std::wstring text;
};
struct Dialog {
    std::wstring title, text;
    std::vector<DialogButton> buttons;  // left to right; IDCANCEL also answers Esc and the close box
    int defaultId = IDOK;
    bool hasInput = false;
    std::wstring input;                 // in: initial text, out: what the user typed
    std::function<std::wstring(const std::wstring&)> validate;  // for defaultId; returns the problem or ""
    std::wstring check;                 // checkbox label, empty for none
    bool checked = false;
};

// Modal. Returns the id of the chosen button.
int RunDialog(HWND mainWindow, Dialog& d);

}  // namespace ui
