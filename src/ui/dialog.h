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
    std::wstring link;                  // an address below the text, opened with a click, Space or Enter; empty for none
    int picture = 0;                    // number of an icon in res/hdir.rc, shown large to the left of the text; 0: none
    std::vector<DialogButton> buttons;  // left to right; IDCANCEL also answers Esc and the close box
    int defaultId = IDOK;
    bool hasInput = false;
    std::wstring input;                 // in: initial text, out: what the user typed
    std::function<std::wstring(const std::wstring&)> validate;  // for defaultId; returns the problem or ""
    bool secret = false;                // a password: shown as dots unless the checkbox, added for that, is on
    std::wstring problem;               // shown below the input at first
    std::wstring check;                 // checkbox label, empty for none
    bool checked = false;
};

// Modal. Returns the id of the chosen button.
int RunDialog(HWND mainWindow, Dialog& d);

}  // namespace ui
