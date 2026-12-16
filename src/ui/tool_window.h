#pragma once
#include <functional>
#include <string>
#include <vector>

#include "ui/app.h"

namespace ui {

// A list with columns that asks for the text of visible rows only.
class Grid {
public:
    struct Column { std::wstring title; int width; UINT align; };  // width in 96-DPI pixels; 0 takes what is left
    std::vector<Column> columns;
    std::function<std::wstring(int row, int col)> text;
    std::function<COLORREF(int row, int col)> color;  // optional
    std::function<int(int row)> icon;                 // optional; drawn in the first column
    std::function<double(int row)> bar;               // optional; 0..1 drawn in the second column, below 0 for none
    std::function<void(int row)> onOpen;
    std::function<void(int row, int col)> onClick;
    std::function<void(int col)> onHead;
    std::function<bool(int row, WPARAM key)> onKey;   // true: handled
    // With these two, several rows can be marked, by the same keys and clicks as in the file list.
    std::function<bool(int row)> marked;
    std::function<void(int row, bool on)> mark;
    std::function<void()> onMarks;                    // after a change
    std::function<void(POINT screen)> onMenu;         // for the marked rows, or the one at the cursor
    std::wstring empty;                               // shown when there are no rows

    HWND Create(HWND parent);
    HWND hwnd() const { return hwnd_; }
    void SetRows(int n, bool keepPosition);
    void Select(int row) { MoveTo(row); }
    int cursor() const { return rows_ ? cursor_ : -1; }
    std::vector<int> Selected() const;                // the marked rows, or else the one at the cursor
    bool AnyMarked() const;
    void MarkRange(int from, int to);                 // these and no others; from > to: none
    void Redraw() { InvalidateRect(hwnd_, nullptr, FALSE); }

private:
    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT Handle(UINT, WPARAM, LPARAM);
    void Paint();
    void ScrollTo(int top);
    void MoveTo(int row);
    void Step(int row);  // by a key; marks the rows on the way when Shift is down
    std::vector<int> Edges(int width) const;
    int RowH() const { return S(g.compact ? 21 : 25); }
    int HeadH() const { return S(26); }
    int Visible() const;

    HWND hwnd_ = nullptr;
    int rows_ = 0, cursor_ = 0, top_ = 0, wheel_ = 0, anchor_ = 0;
};

// Base of the search, rename and comparison windows. Deletes itself when it is closed.
class ToolWindow {
public:
    virtual ~ToolWindow() = default;
    HWND hwnd() const { return hwnd_; }
    void Front();

    // Tab, Enter and Esc for all tool windows. true: the message has been dealt with.
    static bool Translate(MSG* m);
    static void RestyleAll(UINT oldDpi);  // the theme or g.dpi changed

protected:
    void Create(const std::wstring& title, int w, int h);  // calls Build
    virtual void Build() = 0;
    virtual HWND Body() const { return grid_.hwnd(); }  // the framed part, which gets the keyboard at first
    virtual void Layout(int w, int h) = 0;
    virtual void Command(int id) = 0;        // a button, IDOK for Enter, IDCANCEL for Esc
    virtual void Edited(int id) { (void)id; }
    virtual void Message(UINT m, WPARAM w, LPARAM l) { (void)m; (void)w; (void)l; }  // WM_APP.. and WM_TIMER

    HWND Label(const std::wstring& text);
    HWND Edit(int id, const std::wstring& text, const wchar_t* cue = L"");
    HWND Button(int id, const std::wstring& text, bool main = false);
    struct Check { HWND box, label; };
    Check AddCheck(int id, const std::wstring& text, bool on);  // Command(id) when it changes
    static void Place(HWND h, int x, int y, int w, int hgt);
    static int PlaceCheck(const Check& c, int x, int y);        // returns the x after it
    static bool IsOn(const Check& c) { return SendMessageW(c.box, BM_GETCHECK, 0, 0) == BST_CHECKED; }
    static std::wstring TextOf(HWND h);
    static int NumberOf(HWND h, int fallback);
    int PopupUnder(HWND button, const std::vector<std::wstring>& items, int current);  // -1: none chosen
    void Status(const std::wstring& s, bool problem = false);
    static std::wstring Date(const FILETIME& f);

    HWND hwnd_ = nullptr;
    Grid grid_;

private:
    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT Handle(UINT, WPARAM, LPARAM);
    HWND Add(const wchar_t* cls, const std::wstring& text, DWORD style, int id);

    std::wstring status_;
    bool problem_ = false, built_ = false;
    int defId_ = IDOK;
    HWND focus_ = nullptr;
};

}  // namespace ui
