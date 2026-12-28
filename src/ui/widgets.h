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

COLORREF Mix(COLORREF a, COLORREF b, int percent);  // percent of b
// In the comparisons: what only the left or only the right has, and what both have but not the same.
COLORREF SideTone(bool left, bool right);
COLORREF SideBack(COLORREF tone);  // behind text
void Fill(HDC dc, const RECT& r, COLORREF c);
enum class Sign { Right, Left, NotEqual, DeleteLeft, DeleteRight, Cross };  // DeleteLeft and DeleteRight: × on that side; Cross: in the middle
void DrawSign(HDC dc, const RECT& r, Sign s, COLORREF c);
// The button at an end of a scroll bar that goes up and down: a triangle, for the classic design on a raised button.
// off: there is nothing more that way.
void DrawScrollButton(HDC dc, const RECT& r, bool up, bool off, bool hot, bool pressed);
void DrawBand(HDC dc, const RECT& r);  // the see-through box a drag over empty space draws  // thick and smooth, in the middle of r
// What is selected: in the classic design dark blue with white text where the focus is, and grey elsewhere.
inline COLORREF SelBack(bool focused) {
    if (Classic()) return focused ? g.th.accent : g.th.window;
    return focused ? g.th.accentBg : Mix(g.th.inactiveBg, g.th.dim, 12);  // clearly darker than CursorBack, without the blue to help
}
inline COLORREF SelInk(bool focused, COLORREF normal) { return Classic() && focused ? RGB(255, 255, 255) : normal; }
// The row with the cursor: like a marked one, but fainter, as commands take the marked ones when there are any.
inline COLORREF CursorBack(bool focused, bool hot) {
    const COLORREF full = focused || Classic() ? SelBack(focused) : g.th.inactiveBg;
    return Mix(g.th.surface, full, (Classic() && focused ? 15 : 55) + (hot ? 10 : 0));
}
// The other designs mark a selected row with a bar at its left edge as well, in the accent where the focus is.
inline void SelBar(HDC dc, const RECT& row, bool focused) {
    if (!Classic()) Fill(dc, {row.left, row.top, row.left + S(3), row.bottom}, focused ? g.th.accent : g.th.dim);
}
void Round(HDC dc, const RECT& r, COLORREF fill, COLORREF line, int radius = 4);
void Text(HDC dc, const std::wstring& s, RECT r, COLORREF c, HFONT f, UINT fmt = DT_LEFT);
// The edges of the classic design, inside r: raised like a button or sunken like a field. thin: one line on each side, else two.
void Bevel(HDC dc, const RECT& r, bool raised, bool thin = false);
int TextWidth(HDC dc, const std::wstring& s, HFONT f);

struct Button {
    int id;
    wchar_t glyph;          // 0: none
    std::wstring text, tip;
    RECT rc{};
    bool enabled = true, checked = false;
    HBITMAP picture = nullptr;  // drawn instead of the glyph: 32 bits, premultiplied alpha; not owned
    SIZE size{};
    COLORREF tint = CLR_INVALID;  // of the glyph, in place of that of the theme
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
    // The classic design shows the button at p pressed in until the mouse button is let go, also while a menu or a
    // window that it opened is still there. Call it before the button does what it does.
    void Press(POINT p);
    ~ButtonRow();
    const Button* Hit(POINT p) const;
    Button* Find(int id);

private:
    HWND parent_ = nullptr, tips_ = nullptr;
    size_t added_ = 0;
    int hot_ = -1, pressed_ = -1;
    void Release();
    static void CALLBACK Watch(HWND, UINT, UINT_PTR, DWORD);
};

// One of HDir's own icons, see core/icon_art.h, px large. on: false, faint as on a button that is off.
void DrawArt(HDC dc, const std::wstring& art, int x, int y, int px, bool on = true);

// A picture of g.icons for a menu item, to be deleted after the menu. Null: there is none.
HBITMAP MenuPicture(int icon);
HBITMAP MenuPicture(const std::wstring& art);  // one of HDir's own icons, see core/icon_art.h, in the same size

// Shows the menu of a button below it, or above it or ending at its right edge with TPM_BOTTOMALIGN and TPM_RIGHTALIGN.
// A click on the button closes the menu again. What is too long for the screen comes as a ListMenu, with a scroll bar. button: in the client area of at. Returns the id of the chosen item.
int ButtonMenu(HMENU m, HWND owner, HWND at, RECT button, UINT align = 0);

// An item of a menu chosen by a letter, the same one in every language, written as "File(F)", without an
// underline. key 0: none, for the other items of such a menu. The owner of the menu answers WM_MENUCHAR with MenuKey.
void AppendKeyed(HMENU m, UINT flags, UINT_PTR id, std::wstring text, wchar_t key);
LRESULT MenuKey(HMENU m, wchar_t typed);

}  // namespace ui
