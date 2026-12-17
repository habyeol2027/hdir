#pragma once
#include <string>
#include <vector>

#include "ui/app.h"

namespace ui {

// Double-buffered WM_PAINT.
class Painter {
public:
    explicit Painter(HWND h);
    ~Painter();
    Painter(const Painter&) = delete;
    Painter& operator=(const Painter&) = delete;
    HDC dc;
    RECT rc;

private:
    HWND hwnd_;
    PAINTSTRUCT ps_;
    HDC target_;
    HBITMAP bmp_;
    HGDIOBJ old_;
};

void Fill(HDC dc, const RECT& r, COLORREF c);
void Round(HDC dc, const RECT& r, COLORREF fill, COLORREF line, int radius = 4);
void Text(HDC dc, const std::wstring& s, RECT r, COLORREF c, HFONT f, UINT fmt = DT_LEFT);
int TextWidth(HDC dc, const std::wstring& s, HFONT f);

struct Button {
    int id;
    wchar_t glyph;          // 0: none
    std::wstring text, tip;
    RECT rc{};
    bool enabled = true, checked = false;
    int bar = 0;            // -1 / 1: a line on the left / right of the glyph (move direction)
    int turn = 0;           // of the arrow, in degrees clockwise
    bool arrow = false;     // one after the text, instead of the glyph being the arrow
    HBITMAP picture = nullptr;  // drawn instead of the glyph: 32 bits, premultiplied alpha; not owned
    SIZE size{};
};

// Flat buttons drawn inside a parent window, with hover state and tooltips.
class ButtonRow {
public:
    std::vector<Button> items;
    void Attach(HWND parent);
    void UpdateTips();      // after button positions or texts change
    void Paint(HDC dc) const;
    void MouseMove(POINT p);
    void MouseLeave();
    const Button* Hit(POINT p) const;
    Button* Find(int id);

private:
    HWND parent_ = nullptr, tips_ = nullptr;
    size_t added_ = 0;
    int hot_ = -1;
};

}  // namespace ui
