#pragma once
#include <functional>
#include <string>
#include <vector>

#include "core/i18n.h"
#include "core/shortcuts.h"
#include "ui/app.h"

namespace ui {

// A list with columns that asks for the text of visible rows only.
class Grid {
public:
    struct Column { core::Msg title; int width; UINT align; bool rule = false, off = false, optional = false; };  // width in 96-DPI pixels, at least that of the title; 0 takes what is left; rule: a line before it; off: not shown; optional: with sizable, the user can turn it on and off
    std::vector<Column> columns;
    std::function<std::wstring(int row, int col)> text;
    std::function<COLORREF(int row, int col)> color;  // optional
    std::function<int(int row, int col)> sign;        // optional; 1 + a Sign, drawn in place of the text
    std::function<int(int row)> icon;                 // optional; drawn in the first column
    struct Lead { int depth = 0, icon = -1, fold = 0; };  // of a tree; fold: 1 open, -1 closed, 0 nothing to open
    std::function<Lead(int row, int col)> lead;       // optional, instead of icon, for any column; icon -1: nothing at all
    std::function<COLORREF(int row, int col)> back;   // optional; the cursor is then a frame, to leave the colours visible
    std::function<double(int row)> bar;               // optional; 0..1 drawn in the second column, below 0 for none
    std::function<void(int row)> onOpen;
    std::function<void(int row, int col)> onClick;
    std::function<void(int row, int col)> onRelease;  // with drag: a plain click let go where it began, so not a drag
    // With mark, before a click marks anything; row -1: below the rows. keys: MK_CONTROL, MK_SHIFT. true: the row at the
    // cursor is not to be marked along with the one that is clicked.
    std::function<bool(int row, int col, WPARAM keys, bool right)> onPress;
    std::function<void(int row, int col)> onRight;    // a right click
    std::function<void(int col)> onHead;
    std::function<bool(int row, WPARAM key)> onKey;   // true: handled
    // With these two, several rows can be marked, by the same keys and clicks as in the file list.
    std::function<bool(int row)> marked;
    std::function<void(int row, bool on)> mark;
    std::function<void()> onMarks;                    // after a change
    bool drag = false;                                // with mark: a drag with the left button marks the rows it goes over,
                                                      // and one from the empty space below them those its box touches
    std::function<void(int col)> onBlank;             // a click on the empty space below the rows
    std::function<void(POINT screen)> onMenu;         // for the marked rows, or the one at the cursor
    // Lines between the titles, by which the widths are changed as in the file list: a drag, a double click to fit the
    // rows in sight, a right click for the usual ones and the optional columns. Wider than the window, it scrolls sideways.
    bool sizable = false;
    std::vector<int> widths;                          // set by that, in 96-DPI pixels; 0 or missing: the usual one
    std::function<void()> onWidths;                   // after a change, also of which columns are shown
    // With sizable, for two lists side by side with one column between them: how many columns further the right one begins.
    // Each has half of the window, widths of its own and, when they need more, a scroll bar of its own, as two panels.
    int halves = 0;
    int sorted = -1;                                  // the column whose title has the arrow; -1: no arrows here
    bool sortedDown = false;
    core::Msg empty;                                  // shown when there are no rows
    std::wstring problem;                             // shown instead, when there is one

    HWND Create(HWND parent);
    HWND hwnd() const { return hwnd_; }
    void SetRows(int n, bool keepPosition);
    void Select(int row) { MoveTo(row); }
    int cursor() const { return rows_ ? cursor_ : -1; }
    // Where a range of marked rows begins. To be set again when that row has moved.
    int anchor() const { return rows_ ? anchor_ : -1; }
    void SetAnchor(int row) { anchor_ = std::clamp(row, 0, std::max(0, rows_ - 1)); }
    bool dragging() const { return dragging_ || sizing_ >= 0; }  // the rows should not change now
    std::vector<int> Selected() const;                // the marked rows, or else the one at the cursor
    bool AnyMarked() const;
    bool twice() const { return twice_; }             // within onClick: the second click of a double click
    bool onFold() const { return onFold_; }           // within onClick and onOpen: the click is on the arrow that opens or closes
    void MarkRange(int from, int to);                 // these and no others; from > to: none
    void Redraw() { InvalidateRect(hwnd_, nullptr, FALSE); }

private:
    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT Handle(UINT, WPARAM, LPARAM);
    void Paint();
    void ScrollTo(int top);
    void MoveTo(int row);
    void Step(int row);  // by a key; marks the rows on the way when Shift is down
    void DragTo(POINT p);  // in the client area, or out of it
    struct Spans { std::vector<int> l, r; };  // where each column begins and ends, scrolled and maybe out of sight
    Spans Edges(int width) const;
    RECT Part(int col) const;          // the part of the client area that column is seen in: all, or its half
    int ColAt(int x) const;            // the last column that begins before it
    int Bottom() const;                // of the rows, above the scroll bars of the halves
    static LRESULT CALLBACK BarProc(HWND, UINT, WPARAM, LPARAM);
    void ScrollHalves();
    void SideBy(int half, int dx);     // half: 0 also without halves
    int HalfAt(int x) const { return halves && ColAt(x) >= halves; }
    int HeadLine(int x, int y) const;  // the column whose end is there, or -1
    bool HasLine(int col) const;       // at its end, by which its width is changed
    std::wstring HeadText(int col) const;
    static int HeadGap() { return S(3); }  // the line is that far before the end of the column
    void SetWidth(int col, int width);
    void Fit(int col);
    void ScrollSide(int left);
    int RowH() const { return RowHeight(25); }
    int HeadH() const { return S(26); }
    int Visible() const;

    HWND hwnd_ = nullptr;
    HWND bars_[2] = {};            // of the halves
    int side_[2] = {0, 0};         // how far these are scrolled
    int rows_ = 0, cursor_ = 0, top_ = 0, left_ = 0, wheel_ = 0, anchor_ = 0;
    int sizing_ = -1, sizeX_ = 0;  // the column whose end is being dragged, and where that began
    bool sized_ = false;           // it has been moved
    std::vector<int> sizedFrom_;   // the widths then
    bool twice_ = false, onFold_ = false, dragging_ = false;
    int pressRow_ = 0, pressCol_ = 0;  // where the button went down
    int band_ = 0;                // 1: pressed on the empty space, 2: and dragged from there
    POINT bandFrom_{}, bandTo_{};  // x in the client area; y from the top of the first row, scrolled or not
};

// Base of the search, rename and comparison windows. Deletes itself when it is closed.
class ToolWindow {
    friend class ToolTabs;
public:
    virtual ~ToolWindow();
    HWND hwnd() const { return hwnd_; }
    void Front();

    // Tab, Enter and Esc for all tool windows. true: the message has been dealt with.
    static bool Translate(MSG* m);
    static void RestyleAll(UINT oldDpi);  // the theme or g.dpi changed
    static bool MayCloseAll();            // asks about what has not been saved; false: the user wants to stay
    static void RelabelAll();             // the language changed

protected:
    void Create(int w, int h);               // calls Build
    void Raise();                            // to the front, out of the taskbar too
    virtual std::wstring Title() const = 0;  // without the name of the program
    void UpdateTitle();
    // An icon of core/icon_art.h: it is not a window of its own, but a tab of the one in tool_tabs.h.
    virtual const wchar_t* TabArt() const { return nullptr; }
    virtual std::wstring TabText() const { return Title(); }
    virtual std::wstring TabTip() const { return Title(); }
    void Focus(HWND h);                      // the keyboard; for a tab that is not open, once it is
    virtual void Build() = 0;
    virtual void Relabel() {}                // after the language changed: what SetLabel does not know of
    virtual HWND Body() const { return grid_.hwnd(); }  // the framed part, which gets the keyboard at first
    virtual void Layout(int w, int h) = 0;
    virtual int Margin() const { return S(14); }  // at the left and right of the status text
    virtual void Command(int id) = 0;        // a button, IDOK for Enter, IDCANCEL for Esc
    virtual bool MayClose() { return true; }
    virtual void Edited(int id) { (void)id; }
    virtual bool Shortcut(WPARAM key) { (void)key; return false; }  // with Ctrl, wherever the keyboard is; true: handled
    virtual bool ShiftShortcut(WPARAM key) { (void)key; return false; }  // with Ctrl and Shift
    virtual bool FunctionKey(WPARAM key) { (void)key; return false; }  // F1 to F24 without Ctrl or Alt, wherever the keyboard is
    virtual const core::ShortcutSheet* Shortcuts() const { return nullptr; }  // what F1 shows
    virtual void Message(UINT m, WPARAM w, LPARAM l) { (void)m; (void)w; (void)l; }  // WM_APP.. and WM_TIMER

    HWND Label(core::Msg text);
    HWND Edit(int id, const std::wstring& text, core::Msg cue = {});
    // For a path: the first click selects all of it, to type or paste another over it. The next click puts the caret
    // there, and a drag selects a part, as ever.
    static void SelectOnClick(HWND edit);
    HWND Button(int id, core::Msg text, bool main = false);
    void ButtonIcon(HWND button, const wchar_t* art);  // one of core/icon_art.h, before the text; again for another one
    // A big icon over its text, without a frame until the pointer is on it. toggle: each click turns it on or off, and on it is tinted.
    // Command(id) after a click. Its text is set by SetLabel, as a button's.
    HWND Tile(int id, core::Msg text, const wchar_t* art, bool toggle = false);
    static bool TileOn(HWND tile);
    static void SetTileOn(HWND tile, bool on);
    static void SetTileArt(HWND tile, const wchar_t* art);
    static int TileWidth(HWND tile, const std::vector<core::Msg>& others = {});  // for its text, or the longest of these
    static int TileHeight();
    struct Check { HWND box, label; };
    Check AddCheck(int id, core::Msg text, bool on);  // Command(id) when it changes
    void SetLabel(HWND h, core::Msg text, const wchar_t* after = L"");  // follows the language from then on
    void SetTip(HWND h, core::Msg text);  // shown while the pointer rests on it; follows the language too
    // Widths for Layout, which depend on the language. others: what else the button may say.
    static int LabelW(HWND h, int least);
    static int ButtonWidth(HWND h, int least, const std::vector<core::Msg>& others = {}, const wchar_t* after = L"");
    static void Place(HWND h, int x, int y, int w, int hgt);
    static int CheckW(const Check& c);                          // what PlaceCheck adds to x
    static int PlaceCheck(const Check& c, int x, int y);        // returns the x after it
    static bool IsOn(const Check& c) { return SendMessageW(c.box, BM_GETCHECK, 0, 0) == BST_CHECKED; }
    static std::wstring TextOf(HWND h);
    static int NumberOf(HWND h, int fallback);
    int PopupUnder(HWND button, const std::vector<std::wstring>& items, int current);  // -1: none chosen
    int PopupUnder(HWND button, const std::vector<core::Msg>& items, int current);
    void Status(const std::wstring& s, bool problem = false);
    static std::wstring Date(const FILETIME& f);

    HWND hwnd_ = nullptr;
    Grid grid_;
    SIZE least_{720, 420};  // the smallest size the user can give it, in 96-DPI pixels

private:
    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT Handle(UINT, WPARAM, LPARAM);
    void KeepFocus();                        // remembers what has the keyboard
    void TakeFocus();                        // and gives it back
    HWND Add(const wchar_t* cls, const std::wstring& text, DWORD style, int id);

    struct Wording { HWND h; core::Msg text; const wchar_t* after; bool cue; };
    void Put(const Wording& w);
    std::vector<Wording> words_;
    struct Tip { HWND h; core::Msg text; };
    void PutTip(const Tip& t);
    std::vector<Tip> tipTexts_;
    HWND tips_ = nullptr;
    struct Icon { HWND h; const wchar_t* art; HIMAGELIST list; };
    std::vector<Icon> icons_;
    void PutIcon(Icon& i);
    std::wstring status_;
    bool problem_ = false, built_ = false, tab_ = false;
    int defId_ = IDOK;
    HWND focus_ = nullptr;
};

}  // namespace ui
