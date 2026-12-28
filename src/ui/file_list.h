#pragma once
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/columns.h"
#include "core/filter.h"
#include "core/grid.h"
#include "ui/app.h"

namespace ui {

// Draws only the visible rows, so the cost does not depend on the folder size.
// With thumbnails a row ("line") holds several items; all that counts rows works for both.
// As in Total Commander, the cursor row and the marked rows are separate.
class FileList {
public:
    std::function<void(int)> onOpen;
    std::function<void(int)> onOpenTab;  // the middle button
    std::function<void()> onFocus, onChange;
    std::function<void(core::SortBy)> onSort;
    core::ColumnWidths columns;  // each list has widths of its own
    std::function<void(const std::wstring& from, const std::wstring& to)> onRename;
    std::function<std::wstring(const std::wstring& from, const std::wstring& to)> renameProblem;  // why not, or ""
    std::function<void(POINT screen, bool background)> onMenu;
    std::function<void()> onDrag, onEscape;
    std::function<void(int step)> onZoom;  // Ctrl+wheel on thumbnails
    std::function<void(const std::vector<std::wstring>&)> onMeasure;  // Space on a folder: its size is wanted

    void Create(HWND parent);
    HWND hwnd() const { return hwnd_; }

    // keepView: a refresh, so marks and scroll position survive.
    // show: scroll to focusName, wherever it is. alone: it was just made, so nothing else stays marked: what is done next
    // is meant for it.
    void SetItems(std::vector<core::Entry> items, const std::wstring& focusName, bool keepView, bool show = false, bool alone = false);
    // What is selected and what is in view, for coming back to a folder. Names that are gone by then are left out.
    struct View {
        std::wstring cursor;
        std::vector<std::wstring> marks;
        int top = 0;
    };
    View GetView() const;
    void SetView(const View& v);  // after SetItems, which was given the cursor
    void Sort(core::SortSpec spec);
    void SetActive(bool a);
    void MetricsChanged();
    void SetThumbs(int size);  // in 96-DPI pixels; 0: an ordinary list
    std::vector<std::wstring> Selected() const;  // marked names, or else the one under the cursor
    void Unmark() { ClearMarks(); Changed(); }
    int MarkMatching(const core::NamePattern& p, bool mark, bool folders);  // how many rows changed
    void InvertMarks();
    void SetSizing(const std::wstring& folder, core::Entry::Sizing s, unsigned long long size = 0);
    void BeginRename();
    bool editing() const { return edit_ != nullptr; }

    // Shows only matching names. Marks on hidden rows are cleared, so that no operation
    // can touch a file that is not visible.
    void SetFilter(const std::wstring& query);
    bool filtered() const { return !filter_.empty(); }
    size_t total() const { return items_.size() + hidden_.size(); }

    int RowAtScreen(POINT screen) const;  // -1: none
    enum { DropNone = -1, DropAll = -2 };
    void ShowDrop(int row);

    const std::vector<core::Entry>& items() const { return items_; }
    int cursor() const { return cursor_; }
    std::wstring CursorName() const { return items_.empty() ? L"" : items_[cursor_].name; }

    // Git marks by lower-case name, as in core::GitInfo. allNew marks every row as new.
    void SetMarks(std::unordered_map<std::wstring, wchar_t> m, bool allNew);

    // What is shown in place of the name and its icon, by name: see core/places.h. Set before SetItems.
    struct Look { std::wstring label; int icon; };
    std::unordered_map<std::wstring, Look> looks;
    const std::wstring& Label(const core::Entry& e) const;
    int IconOf(const core::Entry& e) const;

    core::SortSpec sort;
    std::wstring folder;  // to read thumbnails from; "" inside an archive, which has only icons
    bool loading = false, blank = false;  // blank: say nothing about the missing rows yet
    std::wstring note;    // said in place of missing rows, when there is more to say about them

private:
    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT Handle(UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK EditProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    void EndRename(bool commit);
    void TryRename(bool leaving);
    void ShowProblem(const std::wstring& why);
    void HideProblem();
    void Paint();
    void PaintThumbs(HDC dc, const RECT& rc);
    void UpdateScroll();
    void ScrollTo(int top);
    void ScrollSide(int left);
    void MoveCursor(int i, bool extend);
    void MarkRange(int a, int b);
    void ClearMarks();
    void ApplyFilter();
    void Toggle(int i);
    void Find(wchar_t c);
    void Changed();
    // Small thumbnails leave names little width, so those get three lines instead of two.
    int RowH() const { return thumb_ ? S(thumb_) + S(thumb_ < 96 ? 54 : 39) : RowHeight(27); }
    int CellW() const { return std::max(S(78), S(thumb_) + S(8)); }
    int Cols() const;
    core::Grid Cells() const { return {Cols(), (int)items_.size()}; }
    RECT CellRect(int i) const;
    int HeadH() const { return Margin(26, 22, 20); }
    static int HeadGap() { return S(5); }  // the line between two headings is that far before the text of the second
    int Visible() const;
    int HitRow(int x, int y) const;
    bool OnName(int i, POINT p) const;  // on the letters, not just in the row
    bool OnItem(int i, POINT p) const;  // on the name or the picture: dragging from there moves the files
    // Dragging from elsewhere draws a rectangle, which marks all that it touches.
    POINT ToContent(POINT p) const;     // from the window to a place that scrolls along with the items
    void DragBand(POINT p);
    void EndBand(bool keep);            // false: the marks become what they were
    void PaintBand(HDC dc, const RECT& rc) const;
    void CancelSlowClick();
    wchar_t GitMark(const core::Entry& e, COLORREF& c) const;  // 0: none
    // Where each column that is shown begins and ends, and where the last one ends, in a window of that width as
    // it is scrolled.
    struct Edges { int left[core::ColumnWidths::kCols], right[core::ColumnWidths::kCols], end; };
    Edges Columns(int width) const;
    int HeadLine(int x, int y) const;  // the column whose end is the line between two headings at that point; -1: none
    int Wanted(int col) const;         // how wide that column must be, in 96-DPI pixels; 0: it shows nothing
    std::wstring CellText(const core::Entry& e, int col) const;  // of the columns after the name
    std::wstring HeadText(int col) const;                         // with the arrow of the order, if it is that column's
    core::SortBy SortOf(int col) const;
    void HeadMenu(POINT screen);

    HWND hwnd_ = nullptr, edit_ = nullptr;
    HWND problem_ = nullptr;  // at the box for the new name: why that name cannot be had
    std::wstring editing_;
    std::vector<core::Entry> items_, hidden_;
    std::wstring filter_;
    std::unordered_map<std::wstring, wchar_t> git_;
    bool allNew_ = false;
    int drop_ = DropNone;
    bool pressed_ = false, clearOnUp_ = false;
    // Marking with the right button: the row it was pressed on, the last one passed while dragging, and the state that
    // the dragging gives to the rows. from -1: not held.
    struct RightPress { int from = -1, last = -1; bool dragging = false, to = false; ULONGLONG since = 0; } right_;
    double HoldPart() const;                            // how far the right button is held toward the menu, 0 to 1
    void DrawHold(HDC dc, int i, RECT r, COLORREF bg);  // fills that part of row i from the left
    void EndRight(bool apply);
    // A click on the name of the item that is selected already renames it, as in Explorer. It waits for
    // the time of a double click, which opens the item instead.
    bool activating_ = false, renameOnUp_ = false;
    POINT press_{};
    enum { NoBand, BandReady, Banding } band_ = NoBand;
    POINT bandFrom_{}, bandTo_{};       // as of ToContent
    std::vector<bool> bandWas_;         // the marks before
    bool bandAdds_ = false, bandFlips_ = false;  // with Shift and with Ctrl; else it replaces the marks
    int sizing_ = -1;  // the column whose end is being dragged
    core::ColumnWidths sizedFrom_;
    int left_ = 0;     // how far an ordinary list is scrolled to the right, in pixels
    int sizedIn_ = 0;  // the width of the list then
    int thumb_ = 0, cols_ = 1;  // cols_: those that top_ was counted with
    int cursor_ = 0, top_ = 0, anchor_ = 0, hot_ = -1, wheel_ = 0, zoom_ = 0;
    bool active_ = false, clicked_ = false;
    std::wstring typed_;
    DWORD typedAt_ = 0;
};

}  // namespace ui
