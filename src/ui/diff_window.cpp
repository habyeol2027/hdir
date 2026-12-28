#include <windows.h>
#include <commdlg.h>
#include <imm.h>
#include <windowsx.h>

#include <algorithm>
#include <climits>
#include <map>
#include <memory>
#include <thread>

#include "core/path_util.h"
#include "core/text_diff.h"
#include "core/text_edit.h"
#include "ui/dialog.h"
#include "ui/shell.h"
#include "ui/scrollbars.h"
#include "ui/path_list.h"
#include "ui/tool_window.h"
#include "ui/tools.h"
#include "ui/widgets.h"

namespace ui {
using namespace core;

namespace {

constexpr UINT WM_DIFFED = WM_APP + 1, WM_TEXT_SIZE = WM_APP + 2;
enum { D_LEFT = 100, D_RIGHT, D_PICK_L, D_PICK_R, D_GO, D_PREV, D_NEXT, D_SPACE, D_CASE, D_ONLY, D_EDIT, D_SAVE, D_BLANKS };

struct Done { unsigned run; TextComparison c; int cells = 0; };

// Tabs reach to the next fourth column. at: where each character of s has gone, and the end.
std::wstring Expand(const std::wstring& s, std::vector<int>& at) {
    std::wstring r;
    at.clear();
    for (wchar_t c : s) {
        at.push_back((int)r.size());
        if (c == L'\t') r.append(4 - r.size() % 4, L' ');
        else r += c < 32 ? L'·' : c;
    }
    at.push_back((int)r.size());
    return r;
}
int Cells(const std::wstring& s) {
    int n = 0;
    for (wchar_t c : s) n += c == L'\t' ? 4 - n % 4 : c >= 0x1100 ? 2 : 1;
    return n;
}

std::wstring ClipboardText(HWND owner) {
    std::wstring s;
    if (!OpenClipboard(owner)) return s;
    if (HANDLE m = GetClipboardData(CF_UNICODETEXT))
        if (auto* p = (const wchar_t*)GlobalLock(m)) {
            s.assign(p, wcsnlen(p, GlobalSize(m) / sizeof(wchar_t)));
            GlobalUnlock(m);
        }
    CloseClipboard();
    return s;
}

// The two texts side by side, scrolled together, with arrows between them that copy a line to the other side.
class DiffView {
    using Pos = TextEdits::Pos;

public:
    std::function<void()> onEdit;    // the text has changed
    std::function<void()> onMove;    // the cursor is at another place
    std::function<void(bool)> onStep;  // F3: the next difference; true: the one before
    std::function<void(POINT screen)> onMenu;
    std::wstring empty;

    ~DiffView() { for (HFONT f : {mono_, wide_, tiny_}) if (f) DeleteObject(f); }

    HWND Create(HWND parent) {
        static ATOM cls = [] {
            WNDCLASSW wc{};
            wc.lpfnWndProc = Proc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = L"HDirDiff";
            return RegisterClassW(&wc);
        }();
        CreateWindowExW(0, MAKEINTATOM(cls), L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPCHILDREN, 0, 0, 0, 0, parent,
                        nullptr, GetModuleHandleW(nullptr), this);
        AttachBars(hwnd_);
        // The scroll bar of the left side: a window that is nothing but its bar. The two always stand at the same place.
        static ATOM strip = [] {
            WNDCLASSW wc{};
            wc.lpfnWndProc = BarProc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = L"HDirDiffBar";
            return RegisterClassW(&wc);
        }();
        bar_ = CreateWindowExW(0, MAKEINTATOM(strip), L"", WS_CHILD, 0, 0, 0, 0, hwnd_, nullptr, GetModuleHandleW(nullptr), nullptr);
        AttachBars(bar_);
        ApplyThemeTo(hwnd_);
        Fonts();
        return hwnd_;
    }
    HWND hwnd() const { return hwnd_; }

    void Set(TextComparison c, int cells, DiffOptions o) {
        c_ = std::move(c);
        cells_ = cells;
        opt_ = o;
        edits_.Reset(o);
        caret_ = mark_ = {};
        Fold(only_, false);
    }
    TextEdits& edits() { return edits_; }
    TextSide& side(int i) { return i ? c_.right : c_.left; }
    void SetOptions(DiffOptions o) {  // without reading the files again
        opt_ = o;
        edits_.SetOptions(o);
        Fold(only_);
        Follow();
    }
    void Lock(bool on) { locked_ = on; }  // while other texts are on their way
    void ShowBlanks(bool on) { blanks_ = on; Bars(); Redraw(); PlaceCaret(); }  // a dot for each space, an arrow for each tab, and how each line ends
    // Without it, the text can be read, gone through with the caret, marked and copied, but not changed.
    void SetEdit(bool on) {
        edit_ = on;
        gap_ = -1;
        Redraw();
        PlaceCaret();
    }
    const TextComparison& data() const { return c_; }

    // only: leave out the equal lines, but for three around each difference.
    void Fold(bool only, bool keep = true) {
        int row = keep && cursor_ < (int)shown_.size() ? shown_[cursor_] : -1;
        only_ = only;
        words_.clear();
        shown_.clear();
        blocks_.clear();
        const int n = (int)c_.rows.size();
        int hidden = 0;
        std::vector<char> show(n, !only);
        if (only) for (int i = 0; i < n; ++i) show[i] = !c_.rows[i].same;  // every equal line folds, one alone as well
        for (int i = 0; i <= n; ++i) {
            if (i < n && !show[i]) { ++hidden; continue; }
            if (hidden) shown_.push_back(-hidden);
            hidden = 0;
            if (i == n) break;
            if (!c_.rows[i].same) {
                int at = (int)shown_.size();
                if (!blocks_.empty() && blocks_.back().to == at) ++blocks_.back().to;
                else blocks_.push_back({at, at + 1});
            }
            shown_.push_back(i);
        }
        cursor_ = anchor_ = 0;
        if (row >= 0) for (size_t i = 0; i < shown_.size(); ++i) if (shown_[i] >= row) { cursor_ = anchor_ = (int)i; break; }
        if (!keep) left_ = top_ = 0;
        Fonts();
        Bars();
        Reveal(false);
    }

    int differences() const { return (int)blocks_.size(); }
    int caretSide() const { return side_; }  // the side of the cursor: 0 left, 1 right
    int current() const {  // the difference at the cursor, or -1
        for (size_t i = 0; i < blocks_.size(); ++i) if (cursor_ >= blocks_[i].from && cursor_ < blocks_[i].to) return (int)i;
        return -1;
    }
    bool Step(bool back) {  // false: there is none further on
        int to = -1;
        for (auto& b : blocks_) {
            if (back ? b.to <= cursor_ : b.from > cursor_ && to < 0) to = b.from;
        }
        if (to < 0) return false;
        cursor_ = anchor_ = to;
        Aside();
        Reveal(true);
        ToCursor();
        return true;
    }
    void First() {
        if (blocks_.empty()) return;
        cursor_ = anchor_ = blocks_[0].from;
        Aside();
        Reveal(true);
        ToCursor();
    }
    int top() const { return top_; }
    void Place(int cursor, int top) {
        cursor_ = anchor_ = std::clamp(cursor, 0, std::max(0, (int)shown_.size() - 1));
        ScrollTo(top);
        ToCursor();
        if (onMove) onMove();
    }
    int cursor() const { return cursor_; }
    void Redraw() { InvalidateRect(hwnd_, nullptr, FALSE); }
    // Of the text, in every text comparison that is open. The line at the top stays there.
    static void Resize(int size) {
        size = std::clamp(size, kDiffTextMin, kDiffTextMax);
        if (size == g.diffText) return;
        g.diffText = size;
        EnumThreadWindows(GetCurrentThreadId(), [](HWND top, LPARAM) {
            EnumChildWindows(top, [](HWND h, LPARAM) {
                wchar_t cls[16];
                if (GetClassNameW(h, cls, 16) && !wcscmp(cls, L"HDirDiff")) SendMessageW(h, WM_TEXT_SIZE, 0, 0);
                return TRUE;
            }, 0);
            return TRUE;
        }, 0);
    }
    void Restyle() {
        const int was = charW_;
        Fonts();
        if (was > 0) left_ = MulDiv(left_, charW_, was);
        Bars();
        Redraw();
        if (hasCaret_) { Caret(false); Caret(true); }  // of another size
    }

private:
    static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
        if (m == WM_NCCREATE) {
            auto* self = (DiffView*)((CREATESTRUCTW*)l)->lpCreateParams;
            self->hwnd_ = h;
            SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)self);
        }
        auto* self = (DiffView*)GetWindowLongPtrW(h, GWLP_USERDATA);
        return self ? self->Handle(m, w, l) : DefWindowProcW(h, m, w, l);
    }

    static LRESULT CALLBACK BarProc(HWND h, UINT m, WPARAM w, LPARAM l) {
        if (m != WM_VSCROLL) return DefWindowProcW(h, m, w, l);  // the wheel goes on to the text from there
        if (LOWORD(w) != SB_THUMBTRACK) return SendMessageW(GetParent(h), m, w, l);
        SCROLLINFO s{sizeof s, SIF_ALL, 0, 0, 0, 0, 0};
        GetBar(h, SB_VERT, s);
        if (auto* self = (DiffView*)GetWindowLongPtrW(GetParent(h), GWLP_USERDATA)) self->ScrollTo(s.nTrackPos);
        return 0;
    }

    void Fonts() {
        if (dpi_ != g.dpi || size_ != g.diffText) {
            dpi_ = g.dpi;
            size_ = g.diffText;
            for (HFONT f : {mono_, wide_, tiny_}) if (f) DeleteObject(f);
            tiny_ = CreateFontW(-S(std::max(8, size_ * 3 / 4)), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
            mono_ = CreateFontW(-S(size_), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
            // Consolas has no Korean glyphs; what GDI would take instead is a tiny bitmap font.
            wide_ = CreateFontW(-S(size_), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Malgun Gothic");
            HDC dc = GetDC(hwnd_);
            HGDIOBJ o = SelectObject(dc, mono_);
            TEXTMETRICW tm;
            GetTextMetricsW(dc, &tm);
            SelectObject(dc, o);
            ReleaseDC(hwnd_, dc);
            rowH_ = tm.tmHeight + S(3);
            charW_ = tm.tmAveCharWidth;
        }
        size_t lines = std::max<size_t>({c_.left.lines.size(), c_.right.lines.size(), 100});
        gutter_ = ((int)std::to_wstring(lines).size() + 2) * charW_;  // a space before the number and one after
    }

    RECT Client() const { RECT r; GetClientRect(hwnd_, &r); return r; }
    int MapW() const { return S(12); }
    int MidW() const { return S(46); }  // for the arrows
    // Each side has its text and a scroll bar, that of the right side beside the client area, with the map of the differences before it.
    int BarW() const { RECT r; GetWindowRect(hwnd_, &r); return (int)(r.right - r.left - Client().right); }
    int Half() const { return std::max(1, (int)(Client().right - MapW() - BarW() - MidW()) / 2); }  // the text
    int MidX() const { return Half() + BarW(); }
    int LeftOf(int side) const { return side ? MidX() + MidW() : 0; }
    bool OnMap(int x) const { return x >= LeftOf(1) + Half(); }
    int Visible() const { return std::max(1, (int)Client().bottom / rowH_); }
    int TextW() const { return std::max(1, Half() - gutter_ - S(6)); }

    void Bars() {
        top_ = std::clamp(top_, 0, std::max(0, (int)shown_.size() - Visible()));
        SCROLLINFO v{sizeof v, SIF_ALL, 0, std::max(0, (int)shown_.size() - 1), (UINT)Visible(), top_, 0};
        SetBar(hwnd_, SB_VERT, v);
        if (bar_) {
            SetBar(bar_, SB_VERT, v);
            const RECT to{Half(), 0, MidX(), Client().bottom};
            RECT now;
            GetWindowRect(bar_, &now);
            MapWindowPoints(nullptr, hwnd_, (POINT*)&now, 2);
            if (!EqualRect(&now, &to)) MoveWindow(bar_, to.left, to.top, to.right - to.left, to.bottom, TRUE);
            ShowWindow(bar_, BarW() ? SW_SHOWNA : SW_HIDE);
        }
        int all = cells_ * (charW_ + 1) + (blanks_ ? 6 * charW_ : 0);  // with room for the sign of the line end
        left_ = std::clamp(left_, 0, std::max(0, all - TextW()));
        SCROLLINFO h{sizeof h, SIF_ALL | SIF_DISABLENOSCROLL, 0, std::max(0, all - 1), (UINT)TextW(), left_, 0};
        SetBar(hwnd_, SB_HORZ, h);
    }
    void ScrollTo(int top) { top_ = top; Bars(); Redraw(); PlaceCaret(); }
    void ScrollSide(int left) { left_ = left; Bars(); Redraw(); PlaceCaret(); }
    void Reveal(bool middle) {
        if (cursor_ < top_ || cursor_ >= top_ + Visible() - (middle ? 2 : 0)) top_ = middle ? cursor_ - Visible() / 3 : cursor_ < top_ ? cursor_ : cursor_ - Visible() + 1;
        ScrollTo(top_);
        if (onMove) onMove();
    }
    // Scrolls sideways when the first difference in a long line would be out of sight.
    void Aside() {
        const int row = shown_[cursor_];
        const DiffRow& d = c_.rows[row];
        int x = 0;
        if (d.left >= 0 && d.right >= 0) {
            auto& w = WordsOf(row);
            HDC dc = GetDC(hwnd_);
            int save = SaveDC(dc), a = w.first.empty() ? INT_MAX : Width(dc, c_.left.lines[d.left], w.first[0].from),
                b = w.second.empty() ? INT_MAX : Width(dc, c_.right.lines[d.right], w.second[0].from);
            RestoreDC(dc, save);
            ReleaseDC(hwnd_, dc);
            x = std::min(a, b) == INT_MAX ? 0 : std::min(a, b);
        }
        if (x < left_ || x > left_ + TextW() * 3 / 4) left_ = x > TextW() * 3 / 4 ? x - TextW() / 3 : 0;
    }
    int Width(HDC dc, const std::wstring& s, int chars) {
        std::vector<int> at;
        std::wstring t = Expand(s.substr(0, chars), at);
        int x = 0;
        for (size_t i = 0, j; i < t.size(); i = j) x += Run(dc, t, i, j, nullptr).cx;
        return x;
    }
    // The size of what can be drawn in one go from i on, and its end j.
    SIZE Run(HDC dc, const std::wstring& t, size_t i, size_t& j, const std::vector<char>* on) {
        for (j = i + 1; j < t.size() && j - i < 1000 && (!on || (*on)[j] == (*on)[i]) && (t[j] < 128) == (t[i] < 128);) ++j;
        SelectObject(dc, t[i] < 128 ? mono_ : wide_);
        SIZE z{};
        GetTextExtentPoint32W(dc, t.c_str() + i, (int)(j - i), &z);
        return z;
    }
    void MoveTo(int i) {
        if (shown_.empty()) return;
        cursor_ = std::clamp(i, 0, (int)shown_.size() - 1);
        if (GetKeyState(VK_SHIFT) >= 0) anchor_ = cursor_;
        Reveal(false);
    }

    // ---- Changing the text ----

    bool CanEdit(int side) const { return c_.compared && !locked_ && TextEdits::CanEdit(side ? c_.right : c_.left); }
    const std::vector<std::wstring>& LinesOf(int side) const { return (side ? c_.right : c_.left).lines; }
    int LineAt(int row) const { return side_ ? c_.rows[row].right : c_.rows[row].left; }
    int Near(int row) const {  // the line of this side in a row, or else the one before
        while (row > 0 && LineAt(row) < 0) --row;
        return row < (int)c_.rows.size() ? std::max(0, LineAt(row)) : 0;
    }
    // After a change of the rows. top: what was the first one in sight.
    void Renew(int top) {
        gap_ = -1;
        Fold(only_);
        top_ = top;
        Bars();
        Follow();
        Redraw();
        if (onEdit) onEdit();
    }
    // A click on the arrow in a row. to: the side that changes.
    // to: the side that changes. Lines with a difference among them are copied; equal ones only go (×).
    void Arrow(int at, int to) {
        if (!CanEdit(to)) return;
        int a, b;
        if (!Marked(a, b) || at < a || at > b) {  // the line itself, or else all the lines marked
            if (at >= (int)shown_.size() || shown_[at] < 0) return;
            a = b = at;
        }
        if (Differ(a, b)) CopyShown(a, b, to);
        else RemoveShown(a, b, to);
    }
public:
    // Ctrl+L and Ctrl+R: the lines marked, or else the difference at the cursor, copied to that side.
    void CopyKey(int to) {
        int a, b;
        if (ToCopy(a, b)) CopyShown(a, b, to);
    }
    // For the menu: whether the keys above and below would do something.
    bool CanCopyTo(int to) const { int a, b; return CanEdit(to) && ToCopy(a, b); }
    bool CanRemove() const {
        int a, b;
        if (!Marked(a, b)) a = b = cursor_;
        if (!CanEdit(side_)) return false;
        for (int i = a; i <= b && i < (int)shown_.size(); ++i) if (shown_[i] >= 0 && LineAt(shown_[i]) >= 0) return true;
        return false;
    }
    bool HasText() const { return !LinesOf(side_).empty(); }
    bool HasSelection() const { return !(caret_ == mark_); }
    bool CanType() const { return edit_ && CanEdit(side_); }
    bool Locked() const { return locked_; }
    void WithCtrl(WPARAM key) {  // X, C, V, A, Z and Y, chosen in the menu
        if (key == 'Z' || key == 'Y') Back(key == 'Z');
        else EditKey(key, true, false);
    }
    // Ctrl+D: the lines marked, or else the line at the cursor, taken away from the side of the cursor.
    void RemoveKey() {
        int a, b;
        if (!Marked(a, b)) {
            if (cursor_ >= (int)shown_.size() || shown_[cursor_] < 0) return;
            a = b = cursor_;
        }
        RemoveShown(a, b, side_);
    }

private:
    bool ToCopy(int& a, int& b) const {
        if (!Marked(a, b)) {
            const int here = current();
            if (here < 0) return false;
            a = blocks_[here].from;
            b = blocks_[here].to - 1;
        }
        return Differ(a, b);
    }
    bool Differ(int a, int b) const {
        for (int i = a; i <= b && i < (int)shown_.size(); ++i) if (shown_[i] >= 0 && !c_.rows[shown_[i]].same) return true;
        return false;
    }
    // Several lines marked share one pair of arrows: in the edit, the lines of the text marked.
    bool Marked(int& a, int& b) const {
        a = std::min(anchor_, cursor_);
        b = std::min(std::max(anchor_, cursor_), (int)shown_.size() - 1);
        {
            Pos from = std::min(caret_, mark_), to = std::max(caret_, mark_);
            if (to.line > from.line && to.col == 0) --to.line;  // up to the start of a line: not that one
            if (to.line <= from.line) return false;
            a = b = -1;
            for (int i = 0; i < (int)shown_.size(); ++i) {
                if (shown_[i] < 0) continue;
                const int n = LineAt(shown_[i]);
                if (n == from.line && a < 0) a = i;
                if (n == to.line) b = i;
            }
            if (a < 0 || b <= a) return false;
        }
        if (a >= b) return false;
        for (int i = a; i <= b; ++i) if (shown_[i] >= 0) return true;
        return false;
    }
    void RemoveShown(int a, int b, int side) {
        while (a <= b && shown_[a] < 0) ++a;
        while (b >= a && shown_[b] < 0) --b;
        if (a > b || !CanEdit(side) || !edits_.RemoveRows(shown_[a], shown_[b] + 1, side)) return;
        const int top = top_;
        anchor_ = cursor_ = std::min(a, cursor_);
        side_ = side;
        caret_ = mark_ = {c_.rows.empty() ? 0 : Near(std::min(shown_[a], (int)c_.rows.size() - 1)), 0};
        Renew(top);
    }
    void CopyShown(int a, int b, int to) {
        while (a <= b && shown_[a] < 0) ++a;
        while (b >= a && shown_[b] < 0) --b;
        if (a > b || !CanEdit(to) || !edits_.CopyRows(shown_[a], shown_[b] + 1, to)) return;
        const int top = top_;
        anchor_ = cursor_;
        side_ = to;
        caret_ = mark_ = {c_.rows.empty() ? 0 : Near(std::min(shown_[a], (int)c_.rows.size() - 1)), 0};
        Renew(top);
    }
    void Back(bool undo) {
        if (locked_) return;
        const int top = top_;
        int side = 0;
        Pos at;
        if (!(undo ? edits_.Undo(side, at) : edits_.Redo(side, at))) return;
        side_ = side;
        caret_ = mark_ = at;
        Renew(top);
    }
    void Type(const std::wstring& s) {
        if (gap_ >= 0 && gap_ < (int)shown_.size() && shown_[gap_] >= 0 && caret_ == mark_ && !s.empty()) {
            // A new line in the gap: after the line of this side before it, or else as the first one.
            int before = -1;
            for (int r = shown_[gap_]; r-- > 0;) if (LineAt(r) >= 0) { before = LineAt(r); break; }
            const std::wstring text = s == L"\n" ? L"" : s;
            if (LinesOf(side_).empty()) return Change({}, {}, text);
            if (before >= 0) {
                const Pos end{before, (int)LinesOf(side_)[before].size()};
                return Change(end, end, L"\n" + text);
            }
            Change({}, {}, text + L"\n");
            if (text.find_first_of(L"\r\n") == std::wstring::npos) Go({0, (int)text.size()}, false);
            return;
        }
        Change(std::min(caret_, mark_), std::max(caret_, mark_), s);
    }
    void Change(Pos from, Pos to, const std::wstring& s) {
        if (!edit_ || (from == to && s.empty())) return;
        if (!CanEdit(side_)) { MessageBeep(MB_OK); return; }  // a document, for example
        if (to < from) std::swap(from, to);
        gap_ = -1;
        caret_ = mark_ = edits_.Replace(side_, from, to, s);
        for (int i = from.line; i <= caret_.line && i < (int)LinesOf(side_).size(); ++i) cells_ = std::max(cells_, Cells(LinesOf(side_)[i]));
        wantX_ = -1;
        Renew(top_);
    }
    std::wstring Selected() const {
        const Pos a = std::min(caret_, mark_), b = std::max(caret_, mark_);
        const auto& v = LinesOf(side_);
        if (a == b || b.line >= (int)v.size()) return L"";
        if (a.line == b.line) return v[a.line].substr(a.col, b.col - a.col);
        std::wstring s = v[a.line].substr(a.col) + L"\r\n";
        for (int i = a.line + 1; i < b.line; ++i) s += v[i] + L"\r\n";
        return s + v[b.line].substr(0, b.col);
    }
    void Caret(bool on) {
        if (on == hasCaret_) return;
        hasCaret_ = on;
        if (!on) { DestroyCaret(); return; }
        CreateCaret(hwnd_, nullptr, std::max(1, S(1)), rowH_ - S(2));
        PlaceCaret();
        ShowCaret(hwnd_);
    }
    int CaretX() {
        const auto& v = LinesOf(side_);
        if (caret_.line >= (int)v.size()) return 0;
        HDC dc = GetDC(hwnd_);
        int save = SaveDC(dc), x = Width(dc, v[caret_.line], caret_.col);
        RestoreDC(dc, save);
        ReleaseDC(hwnd_, dc);
        return x;
    }
    void PlaceCaret() {
        if (!hasCaret_) return;
        const int x = (gap_ >= 0 ? 0 : CaretX()) - left_, y = ((gap_ >= 0 ? gap_ : cursor_) - top_) * rowH_ + S(1);
        const bool out = x < 0 || x > TextW() || y < 0;
        SetCaretPos(out ? -S(100) : LeftOf(side_) + gutter_ + x, out ? -S(100) : y);
    }
    // Keeps the caret within the text, and in sight
    void Follow() {
        const auto& v = LinesOf(side_);
        for (Pos* p : {&caret_, &mark_}) {
            p->line = std::clamp(p->line, 0, std::max(0, (int)v.size() - 1));
            p->col = v.empty() ? 0 : std::clamp(p->col, 0, (int)v[p->line].size());
        }
        cursor_ = std::clamp(cursor_, 0, std::max(0, (int)shown_.size() - 1));
        int best = -1, off = INT_MAX;  // the row of the caret's line, or the nearest one that shows when it is folded away
        for (size_t i = 0; i < shown_.size() && off; ++i)
            if (shown_[i] >= 0 && LineAt(shown_[i]) >= 0 && std::abs(LineAt(shown_[i]) - caret_.line) < off) { best = (int)i; off = std::abs(LineAt(shown_[i]) - caret_.line); }
        if (best >= 0) {
            cursor_ = best;
            if (off) {
                const bool alone = caret_ == mark_;
                caret_ = {LineAt(shown_[best]), std::min(caret_.col, (int)v[LineAt(shown_[best])].size())};
                if (alone) mark_ = caret_;
            }
        }
        anchor_ = cursor_;
        const int x = CaretX();
        if (x < left_ || x > left_ + TextW() - charW_ * 2) left_ = x < TextW() - charW_ * 2 ? 0 : x - TextW() * 2 / 3;
        Reveal(false);
    }
    void ToCursor() {  // the other way round: after a step to a difference
        if (cursor_ >= (int)shown_.size() || shown_[cursor_] < 0) return;
        caret_ = mark_ = {Near(shown_[cursor_]), 0};
        PlaceCaret();
    }
    void Go(Pos p, bool extend, bool keepX = false) {
        gap_ = -1;
        caret_ = p;
        if (!extend) mark_ = p;
        if (!keepX) wantX_ = -1;
        Follow();
    }
    int ColAt(int line, int x) {
        const auto& v = LinesOf(side_);
        if (line >= (int)v.size()) return 0;
        const std::wstring& s = v[line];
        HDC dc = GetDC(hwnd_);
        int save = SaveDC(dc), lo = 0, hi = (int)s.size();
        while (lo < hi) {  // the first character whose middle is beyond x
            int mid = (lo + hi) / 2;
            if ((Width(dc, s, mid) + Width(dc, s, mid + 1)) / 2 > x) hi = mid;
            else lo = mid + 1;
        }
        RestoreDC(dc, save);
        ReleaseDC(hwnd_, dc);
        if (lo > 0 && lo < (int)s.size() && IS_LOW_SURROGATE(s[lo])) --lo;
        return lo;
    }
    Pos PosAt(int x, int y) {
        if (shown_.empty() || LinesOf(side_).empty()) return {};
        const int row = shown_[std::clamp(top_ + (y < 0 ? -1 : y / rowH_), 0, (int)shown_.size() - 1)], line = Near(row);
        return {line, LineAt(row) < 0 ? (int)LinesOf(side_)[line].size() : ColAt(line, x - LeftOf(side_) - gutter_ + left_)};
    }
    // In a gap of this side: the caret waits there, at its start, for a new line.
    void ToGap(int y) {
        const int i = top_ + y / rowH_;
        if (!edit_ || i >= (int)shown_.size() || shown_[i] < 0 || LineAt(shown_[i]) >= 0 || !CanEdit(side_)) return;
        gap_ = cursor_ = anchor_ = i;
        PlaceCaret();
        Redraw();
    }
    Pos Beside(Pos p, int step, bool word) const {
        const auto& v = LinesOf(side_);
        if (v.empty()) return {};
        const std::wstring& s = v[p.line];
        if (step < 0 ? p.col == 0 : p.col == (int)s.size()) {
            if (step < 0 ? p.line == 0 : p.line + 1 == (int)v.size()) return p;
            return step < 0 ? Pos{p.line - 1, (int)v[p.line - 1].size()} : Pos{p.line + 1, 0};
        }
        auto kind = [&](int i) { return iswspace(s[i]) ? 0 : iswalnum(s[i]) || s[i] == L'_' ? 1 : 2; };
        int c = p.col;
        if (!word) c += step;
        else if (step > 0) {
            for (int k = kind(c); c < (int)s.size() && kind(c) == k;) ++c;
            while (c < (int)s.size() && !kind(c)) ++c;
        } else {
            while (c > 0 && !kind(c - 1)) --c;
            if (c > 0) for (int k = kind(c - 1); c > 0 && kind(c - 1) == k;) --c;
        }
        if (c > 0 && c < (int)s.size() && IS_LOW_SURROGATE(s[c])) c += step;
        return {p.line, c};
    }
    // true: done
    bool EditKey(WPARAM w, bool ctrl, bool shift) {
        const auto& v = LinesOf(side_);
        const int last = std::max(0, (int)v.size() - 1);
        const bool some = !(caret_ == mark_);
        auto vertical = [&](int n) {
            if (wantX_ < 0) wantX_ = CaretX();
            int line = std::clamp(caret_.line + n, 0, last);
            if (only_) {  // lines folded away: over the ones that show, of this side
                line = caret_.line;
                for (int i = cursor_ + (n > 0 ? 1 : -1), left = std::abs(n); left > 0 && i >= 0 && i < (int)shown_.size(); i += n > 0 ? 1 : -1)
                    if (shown_[i] >= 0 && LineAt(shown_[i]) >= 0) { line = LineAt(shown_[i]); --left; }
            }
            Go({line, ColAt(line, wantX_)}, shift, true);
        };
        if (gap_ >= 0 && (w == VK_BACK || w == VK_DELETE)) return true;  // nothing there to take away
        if (!edit_ && (w == VK_BACK || w == VK_DELETE || w == VK_RETURN || w == VK_TAB)) return false;
        switch (w) {
            case VK_UP: vertical(-1); return true;
            case VK_DOWN: vertical(1); return true;
            case VK_PRIOR: vertical(1 - Visible()); return true;
            case VK_NEXT: vertical(Visible() - 1); return true;
            case VK_LEFT: Go(some && !shift && !ctrl ? std::min(caret_, mark_) : Beside(caret_, -1, ctrl), shift); return true;
            case VK_RIGHT: Go(some && !shift && !ctrl ? std::max(caret_, mark_) : Beside(caret_, 1, ctrl), shift); return true;
            case VK_HOME: Go({ctrl ? 0 : caret_.line, 0}, shift); return true;
            case VK_END: { const int l = ctrl ? last : caret_.line; Go({l, v.empty() ? 0 : (int)v[l].size()}, shift); return true; }
            case VK_BACK: if (some) Type(L""); else Change(Beside(caret_, -1, ctrl), caret_, L""); return true;
            case VK_DELETE: if (some) Type(L""); else Change(caret_, Beside(caret_, 1, ctrl), L""); return true;
            case VK_RETURN: if (!ctrl) Type(L"\n"); return true;
            case VK_TAB: if (!ctrl) Type(L"\t"); return true;
            case VK_ESCAPE: PostMessageW(GetParent(hwnd_), WM_COMMAND, IDCANCEL, 0); return true;
            case 'C':
            case 'X':
                if (!ctrl) break;
                if (!some) { if (w == 'C') Copy(); return true; }  // the line, as before
                if (CopyText(hwnd_, Selected()) && w == 'X' && edit_) Type(L"");
                return true;
            case 'V': if (!ctrl || !edit_) break; if (auto s = ClipboardText(hwnd_); !s.empty()) Type(s); return true;
            case 'A': if (!ctrl) break; mark_ = {}; caret_ = {last, v.empty() ? 0 : (int)v[last].size()}; Redraw(); PlaceCaret(); return true;
        }
        return false;
    }

    const std::pair<std::vector<Span>, std::vector<Span>>& WordsOf(int row) {
        auto it = words_.find(row);
        if (it != words_.end()) return it->second;
        if (words_.size() > 2000) words_.clear();
        auto& w = words_[row];
        DiffWords(c_.left.lines[c_.rows[row].left], c_.right.lines[c_.rows[row].right], opt_, w.first, w.second);
        return w;
    }

    // The sign at the end of a line. A last line without a line end has none, and neither has a document.
    static const wchar_t* EndSign(const TextSide& s, int n) {
        if (n >= (int)s.source.size()) return nullptr;
        LineEnd e = s.source[(size_t)n].end;
        if (e == LineEnd::None && n + 1 < (int)s.lines.size()) e = s.eol;  // it was the last one, and is saved with this
        return e == LineEnd::CrLf ? L"CRLF" : e == LineEnd::Lf ? L"LF" : e == LineEnd::Cr ? L"CR" : nullptr;
    }

    // end: the sign after the text, or null.
    void Line(HDC dc, const std::wstring& s, const wchar_t* end, const std::vector<Span>* marks, COLORREF markBg, Span sel, RECT r) {
        int save = SaveDC(dc);
        IntersectClipRect(dc, r.left, r.top, r.right, r.bottom);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, g.th.text);
        std::vector<int> at;
        std::wstring t = Expand(s, at);
        std::vector<char> on(t.size(), 0);
        // The words that changed are red; a change of spaces alone, which red would not show, has a light ground.
        if (marks)
            for (auto& m : *marks) {
                const bool blank = std::all_of(s.begin() + m.from, s.begin() + m.to, [](wchar_t c) { return iswspace(c) != 0; });
                std::fill(on.begin() + at[m.from], on.begin() + at[m.to], blank ? 3 : 1);
            }
        for (int i = at[std::min<size_t>(sel.from, s.size())], n = at[std::min<size_t>(sel.to, s.size())]; i < n; ++i) on[i] = 2;
        const COLORREF selBg = Mix(g.th.surface, g.th.text, 30);
        std::vector<int> spots;  // where the marks of spaces and tabs go, drawn over the text
        if (blanks_)
            for (size_t c = 0; c < s.size(); ++c)
                if (s[c] == L' ' || s[c] == L'\t') spots.push_back((int)c);
        std::vector<int> xs(t.size() + 1, INT_MIN);  // the left of each character drawn
        int x = r.left - left_;
        for (size_t i = 0; i < t.size() && x < r.right;) {
            size_t j;
            SIZE z = Run(dc, t, i, j, &on);
            if (!spots.empty()) for (size_t k = i; k <= j; ++k) xs[k] = x + (int)((long long)z.cx * (long long)(k - i) / (long long)(j - i));
            if (x + z.cx > r.left) {
                if (on[i] >= 2) Fill(dc, {x, r.top, x + z.cx, r.bottom}, on[i] == 2 ? selBg : markBg);
                SetTextColor(dc, on[i] == 1 ? (g.th.dark ? RGB(255, 128, 128) : RGB(200, 30, 30)) : g.th.text);
                TextOutW(dc, x, r.top + (rowH_ - z.cy) / 2, t.c_str() + i, (int)(j - i));
            }
            x += z.cx;
            i = j;
        }
        if (sel.to > (int)s.size()) Fill(dc, {x, r.top, x + charW_, r.bottom}, selBg);  // the line end
        const COLORREF mark = Mix(g.th.surface, g.th.text, g.th.dark ? 45 : 40);
        const int my = r.top + rowH_ / 2, dot = std::max(2, S(2));
        for (int c : spots) {
            const int a = xs[at[c]], b = xs[at[c + 1]];
            if (a == INT_MIN || b == INT_MIN || b < r.left || a > r.right) continue;
            if (s[c] == L' ') {
                const int cx = (a + b) / 2;
                Fill(dc, {cx - dot / 2, my - dot / 2, cx - dot / 2 + dot, my - dot / 2 + dot}, mark);
            } else {  // a line over all its width, and a head at the end: a tab of one column has the head alone
                const int l = a + S(2), e = b - std::max(1, S(1)), w = std::max(1, S(1)), head = std::clamp((b - a) / 2 - 1, 2, std::max(2, S(3)));
                if (e - l > head * 2) Fill(dc, {l, my - w / 2, e, my - w / 2 + w}, mark);
                for (int k = 0; k < head; ++k) Fill(dc, {e - head + k, my - head + k, e - head + k + 1, my + head - k}, mark);
            }
        }
        if (end && x < r.right) {  // small and in a frame, so that it is not taken for text
            SelectObject(dc, tiny_);
            SIZE z{};
            GetTextExtentPoint32W(dc, end, (int)wcslen(end), &z);
            const int l = x + S(3), h = std::min(rowH_ - 2, (int)z.cy), top = r.top + (rowH_ - h) / 2;
            const RECT box{l, top, l + z.cx + S(6), top + h};
            HGDIOBJ pen = SelectObject(dc, CreatePen(PS_SOLID, 1, Mix(g.th.surface, g.th.text, 25))), brush = SelectObject(dc, GetStockObject(NULL_BRUSH));
            RoundRect(dc, box.left, box.top, box.right, box.bottom, S(4), S(4));
            SelectObject(dc, brush);
            DeleteObject(SelectObject(dc, pen));
            SetTextColor(dc, Mix(g.th.surface, g.th.text, 55));
            TextOutW(dc, l + S(3), r.top + (rowH_ - z.cy) / 2, end, (int)wcslen(end));
        }
        RestoreDC(dc, save);
    }

    void Paint() {
        Painter p(hwnd_);
        const Theme& t = g.th;
        Fill(p.dc, p.rc, t.surface);
        const int half = Half(), mid = MidW(), midX = MidX(), wide = LeftOf(1) + half;
        const Pos from = std::min(caret_, mark_), to = std::max(caret_, mark_);
        if (shown_.empty()) {
            Text(p.dc, empty, {S(20), S(30), p.rc.right - S(20), S(60)}, t.dim, g.font, DT_CENTER);
            return;
        }
        const COLORREF red = SideTone(true, false), green = SideTone(false, true), blue = SideTone(true, true);
        const bool focused = GetFocus() == hwnd_;
        const int a = std::min(anchor_, cursor_), b = std::max(anchor_, cursor_), here = current();
        int ma = 0, mb = -1;
        const bool together = Marked(ma, mb);
        for (int i = top_, y = 0; i < (int)shown_.size() && y < p.rc.bottom; ++i, y += rowH_) {
            if (shown_[i] < 0) {
                RECT r{0, y, wide, y + rowH_};
                Fill(p.dc, r, t.window);
                for (int side = 0; side < 2; ++side)
                    Text(p.dc, L"⋯  " + Tr(L"{0} equal {0:line|lines}", -shown_[i]) + L"  ⋯", {LeftOf(side), y, LeftOf(side) + half, y + rowH_}, i >= a && i <= b ? t.accent : t.dim, g.font, DT_CENTER);
                continue;
            }
            const DiffRow& d = c_.rows[shown_[i]];
            const bool both = d.left >= 0 && d.right >= 0;
            for (int side = 0; side < 2; ++side) {
                const int x = LeftOf(side), n = side ? d.right : d.left;
                RECT r{x, y, x + half, y + rowH_};
                COLORREF tone = both ? blue : side ? green : red;
                const bool sel = i >= a && i <= b && side == side_ && a != b;
                COLORREF bg = n < 0 ? t.window : d.same ? t.surface : SideBack(tone);
                if (sel) bg = focused ? t.accentBg : t.inactiveBg;
                Fill(p.dc, r, bg);
                if (n < 0) continue;
                // The number quieter than the text; the colour of the row says how it differs.
                Text(p.dc, std::to_wstring(n + 1), {x, y, x + gutter_ - charW_, y + rowH_}, i == cursor_ ? t.accent : Mix(t.dim, bg, 40), mono_, DT_RIGHT);
                const std::vector<Span>* marks = nullptr;
                if (!d.same && both) marks = side ? &WordsOf(shown_[i]).second : &WordsOf(shown_[i]).first;
                const TextSide& text = side ? c_.right : c_.left;
                Line(p.dc, text.lines[n], blanks_ ? EndSign(text, n) : nullptr, marks, Mix(t.surface, blue, t.dark ? 55 : 35),
                     side == side_ && n >= from.line && n <= to.line ? Span{n == from.line ? from.col : 0, n == to.line ? to.col : INT_MAX} : Span{0, 0},
                     {x + gutter_, y, x + half - S(4), y + rowH_});
            }
            // To the left: copies to it, or takes away the line that only it has. And the same to the right.
            for (int k = 0; k < 2 && (!d.same || hot_ == i) && !(together && i >= ma && i <= mb); ++k) {
                if (!CanEdit(k)) continue;
                if (d.same) {  // an equal line goes from one side only, with the cross under the mouse
                    RECT r{midX + k * (mid / 2), y, k ? midX + mid : midX + mid / 2, y + rowH_};
                    if (hotTo_ == k) Fill(p.dc, r, t.inactiveBg);
                    DrawSign(p.dc, r, Sign::Cross, red);
                    continue;
                }
                RECT r{midX + k * (mid / 2), y, k ? midX + mid : midX + mid / 2, y + rowH_};
                const bool gone = (k ? d.left : d.right) < 0;
                if (hot_ == i && hotTo_ == k) Fill(p.dc, r, t.inactiveBg);
                DrawSign(p.dc, r, gone ? Sign::Cross : k ? Sign::Right : Sign::Left, gone ? red : t.accent);
            }
            if (i == cursor_) {
                Fill(p.dc, {0, y, wide, y + 1}, focused ? t.accent : t.border);
                Fill(p.dc, {0, y + rowH_ - 1, wide, y + rowH_}, focused ? t.accent : t.border);
            }
            if (here >= 0 && i >= blocks_[here].from && i < blocks_[here].to) Fill(p.dc, {0, y, S(3), y + rowH_}, t.accent);
        }
        if (together && mb >= top_) {  // one pair of arrows for all the lines marked, in the middle of what shows of them
            const int y0 = std::max(0, (ma - top_) * rowH_), y1 = std::min((int)p.rc.bottom, (mb + 1 - top_) * rowH_);
            for (int k = 0; k < 2 && y0 < y1; ++k) {
                if (!CanEdit(k)) continue;
                bool gone = true;  // equal lines, or only lines of the side that changes: they go
                for (int i = ma; i <= mb; ++i)
                    if (shown_[i] >= 0 && !c_.rows[shown_[i]].same && (k ? c_.rows[shown_[i]].left : c_.rows[shown_[i]].right) >= 0) gone = false;
                RECT r{midX + k * (mid / 2) + S(2), y0 + S(2), (k ? midX + mid : midX + mid / 2) - S(2), y1 - S(2)};
                Round(p.dc, r, hot_ >= ma && hot_ <= mb && hotTo_ == k ? t.inactiveBg : t.surface, gone ? red : t.accent, 3);
                DrawSign(p.dc, r, gone ? Sign::Cross : k ? Sign::Right : Sign::Left, gone ? red : t.accent);
            }
        }
        for (int x : {midX, midX + mid - 1}) Fill(p.dc, {x, 0, x + 1, p.rc.bottom}, t.border);
        // The side of the caret, framed as the panel in use is in the main window.
        const int fx = LeftOf(side_), fw = std::max(1, S(2));
        for (RECT f : {RECT{fx, 0, fx + half, fw}, RECT{fx, p.rc.bottom - fw, fx + half, p.rc.bottom}, RECT{fx, 0, fx + fw, p.rc.bottom}, RECT{fx + half - fw, 0, fx + half, p.rc.bottom}})
            Fill(p.dc, f, t.accent);
        // Where in the file the differences are
        const RECT m{wide, 0, p.rc.right, p.rc.bottom};
        Fill(p.dc, m, t.window);
        const double k = (double)m.bottom / (double)std::max<size_t>(shown_.size(), Visible());
        for (int last = -1; auto& q : blocks_) {
            int y0 = (int)(q.from * k), y1 = std::max(y0 + S(2), (int)(q.to * k));
            if (y1 <= last) continue;
            const DiffRow& d = c_.rows[shown_[q.from]];
            Fill(p.dc, {m.left + S(3), std::max(y0, last), m.right - S(2), y1}, d.left < 0 ? green : d.right < 0 ? red : blue);
            last = y1;
        }
        RECT v{m.left, (int)(top_ * k), m.right, std::min((int)m.bottom, (int)((top_ + Visible()) * k))};
        FrameRect(p.dc, &v, (SetDCBrushColor(p.dc, t.dim), (HBRUSH)GetStockObject(DC_BRUSH)));
    }

    void Copy() {
        std::wstring s;
        const auto& lines = (side_ ? c_.right : c_.left).lines;
        for (int i = std::min(anchor_, cursor_); i <= std::max(anchor_, cursor_) && i < (int)shown_.size(); ++i) {
            if (shown_[i] < 0) continue;
            int n = side_ ? c_.rows[shown_[i]].right : c_.rows[shown_[i]].left;
            if (n >= 0) s += lines[n] + L"\r\n";
        }
        if (!s.empty()) CopyText(hwnd_, s);
    }

    LRESULT Handle(UINT m, WPARAM w, LPARAM l) {
        auto bar = [&](int which) {
            SCROLLINFO s{sizeof s, SIF_ALL, 0, 0, 0, 0, 0};
            GetBar(hwnd_, which, s);
            return s;
        };
        switch (m) {
            case WM_PAINT: Paint(); return 0;
            case WM_ERASEBKGND: return 1;
            case WM_SIZE: Bars(); Redraw(); return 0;
            case WM_SETFOCUS:
            case WM_KILLFOCUS: Caret(m == WM_SETFOCUS); Redraw(); return 0;
            case WM_GETDLGCODE: return edit_ ? DLGC_WANTALLKEYS : DLGC_WANTARROWS;
            case WM_CHAR:
                if (edit_ && w >= 32 && w != 127) Type(std::wstring(1, (wchar_t)w));
                return 0;
            case WM_IME_STARTCOMPOSITION:  // what is being put together shows at the caret
                if (HIMC ime = edit_ ? ImmGetContext(hwnd_) : nullptr) {
                    POINT at;
                    GetCaretPos(&at);
                    COMPOSITIONFORM f{CFS_POINT, at, {}};
                    LOGFONTW font;
                    GetObjectW(wide_, sizeof font, &font);
                    ImmSetCompositionWindow(ime, &f);
                    ImmSetCompositionFontW(ime, &font);
                    ImmReleaseContext(hwnd_, ime);
                }
                break;
            case WM_MOUSELEAVE: if (hot_ >= 0) { hot_ = -1; Redraw(); } return 0;
            case WM_SETCURSOR: {
                POINT at;
                GetCursorPos(&at);
                ScreenToClient(hwnd_, &at);
                const int x = at.x - (at.x >= LeftOf(1) ? LeftOf(1) : 0);
                if (LOWORD(l) != HTCLIENT || x < gutter_ || x >= Half()) break;
                SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
                return TRUE;
            }
            case WM_LBUTTONDOWN: {
                SetFocus(hwnd_);
                int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
                if (const int to = ArrowSide(x); to >= 0) {
                    // Not twice by a double click: another line may have moved up to this place.
                    const LONG now = GetMessageTime();
                    const bool twice = (DWORD)(now - clicked_) < GetDoubleClickTime() && std::abs(x - clickedAt_.x) < S(4) && std::abs(y - clickedAt_.y) < S(4);
                    clicked_ = now;
                    clickedAt_ = {x, y};
                    if (!twice) Arrow(top_ + y / rowH_, to);
                    return 0;
                }
                if (!shown_.empty() && !OnMap(x)) {
                    side_ = x >= LeftOf(1);
                    onMap_ = false;
                    SetCapture(hwnd_);
                    Go(PosAt(x, y), (w & MK_SHIFT) != 0);
                    if (!(w & MK_SHIFT)) ToGap(y);
                    return 0;
                }
                if (shown_.empty()) return 0;
                SetCapture(hwnd_);
                onMap_ = true;
                [[fallthrough]];
            }
            case WM_MOUSEMOVE: {
                int y = GET_Y_LPARAM(l);
                if (GetCapture() != hwnd_) {
                    const int to = ArrowSide(GET_X_LPARAM(l)), i = to < 0 ? -1 : top_ + y / rowH_;
                    if (i != hot_ || to != hotTo_) { hot_ = i; hotTo_ = to; Redraw(); }
                    TRACKMOUSEEVENT tm{sizeof tm, TME_LEAVE, hwnd_, 0};
                    TrackMouseEvent(&tm);
                    return 0;
                }
                if (shown_.empty()) return 0;
                if (onMap_) {
                    ScrollTo((int)((double)y / std::max(1, (int)Client().bottom) * (double)std::max<size_t>(shown_.size(), Visible())) - Visible() / 2);
                } else {
                    if (Pos p = PosAt(GET_X_LPARAM(l), y); !(p == caret_)) Go(p, true);
                }
                return 0;
            }
            case WM_LBUTTONUP: if (GetCapture() == hwnd_) ReleaseCapture(); return 0;
            case WM_RBUTTONDOWN: {  // the menu, which comes when it is let go, is for the place under the mouse
                if (GetCapture() == hwnd_) return 0;
                SetFocus(hwnd_);
                const int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l), i = top_ + y / rowH_;
                if (i >= (int)shown_.size() || shown_[i] < 0 || OnMap(x)) return 0;
                const bool middle = x >= MidX() && x < LeftOf(1);  // the arrows: that row, on the side of the caret
                const int side = middle ? side_ : x >= LeftOf(1), n = side ? c_.rows[shown_[i]].right : c_.rows[shown_[i]].left;
                if (side == side_ && !(caret_ == mark_)) {  // what is marked stays so when the mouse is on it
                    const Pos from = std::min(caret_, mark_), to = std::max(caret_, mark_), at = PosAt(x, y);
                    if (n >= 0 && (middle ? n >= from.line && n <= to.line : !(at < from) && !(to < at))) return 0;
                }
                side_ = side;
                Go(PosAt(middle ? LeftOf(side) + gutter_ : x, y), false);
                ToGap(y);
                return 0;
            }
            case WM_CONTEXTMENU: {
                if (!onMenu || shown_.empty() || GetCapture() == hwnd_) return 0;
                POINT at{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                if (l == -1) {  // from the keyboard: below the caret
                    at = {LeftOf(side_) + gutter_ + std::clamp(CaretX() - left_, 0, TextW()), std::clamp(((gap_ >= 0 ? gap_ : cursor_) - top_ + 1) * rowH_, 0, (int)Client().bottom)};
                    ClientToScreen(hwnd_, &at);
                } else {
                    POINT c = at;
                    ScreenToClient(hwnd_, &c);
                    if (const RECT r = Client(); !PtInRect(&r, c)) return 0;  // the scroll bars
                }
                onMenu(at);
                return 0;
            }
            case WM_KEYDOWN: {
                bool ctrl = GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) >= 0, shift = GetKeyState(VK_SHIFT) < 0;  // AltGr is both
                if (ctrl && (w == 'Z' || w == 'Y')) { Back(w == 'Z' && !shift); return 0; }
                if (EditKey(w, ctrl, shift)) return 0;
                break;
            }
            case WM_TEXT_SIZE: Restyle(); return 0;
            case WM_MOUSEWHEEL: {
                if (GET_KEYSTATE_WPARAM(w) & MK_CONTROL) {
                    zoomWheel_ += GET_WHEEL_DELTA_WPARAM(w);
                    const int n = zoomWheel_ / WHEEL_DELTA;
                    zoomWheel_ -= n * WHEEL_DELTA;
                    Resize(g.diffText + n);
                    return 0;
                }
                if (GET_KEYSTATE_WPARAM(w) & MK_SHIFT) { ScrollSide(left_ - GET_WHEEL_DELTA_WPARAM(w) * charW_ * 8 / WHEEL_DELTA); return 0; }
                wheel_ += GET_WHEEL_DELTA_WPARAM(w) * 3;
                int n = wheel_ / WHEEL_DELTA;
                wheel_ -= n * WHEEL_DELTA;
                if (n) ScrollTo(top_ - n);
                return 0;
            }
            case WM_MOUSEHWHEEL: ScrollSide(left_ + GET_WHEEL_DELTA_WPARAM(w) * charW_ * 8 / WHEEL_DELTA); return 0;
            case WM_VSCROLL:
                switch (LOWORD(w)) {
                    case SB_LINEUP: ScrollTo(top_ - 1); break;
                    case SB_LINEDOWN: ScrollTo(top_ + 1); break;
                    case SB_PAGEUP: ScrollTo(top_ - Visible()); break;
                    case SB_PAGEDOWN: ScrollTo(top_ + Visible()); break;
                    case SB_THUMBTRACK: ScrollTo(bar(SB_VERT).nTrackPos); break;
                }
                return 0;
            case WM_HSCROLL:
                switch (LOWORD(w)) {
                    case SB_LINEUP: ScrollSide(left_ - charW_ * 4); break;
                    case SB_LINEDOWN: ScrollSide(left_ + charW_ * 4); break;
                    case SB_PAGEUP: ScrollSide(left_ - TextW()); break;
                    case SB_PAGEDOWN: ScrollSide(left_ + TextW()); break;
                    case SB_THUMBTRACK: ScrollSide(bar(SB_HORZ).nTrackPos); break;
                }
                return 0;
        }
        return DefWindowProcW(hwnd_, m, w, l);
    }

    int ArrowSide(int x) const { return x < MidX() || x >= LeftOf(1) ? -1 : x >= MidX() + MidW() / 2; }

    HWND hwnd_ = nullptr, bar_ = nullptr;
    HFONT mono_ = nullptr, wide_ = nullptr, tiny_ = nullptr;
    int size_ = 0, zoomWheel_ = 0;
    UINT dpi_ = 0;
    int rowH_ = 16, charW_ = 8, gutter_ = 40, cells_ = 0;
    TextComparison c_;
    TextEdits edits_{c_};
    DiffOptions opt_;
    bool edit_ = false, locked_ = false, hasCaret_ = false, blanks_ = false;
    Pos caret_, mark_;           // on side_; what is between them is marked
    int gap_ = -1;               // the row, shown, where the caret is in a gap of side_: what is typed there is a new line
    int wantX_ = -1;             // while going up and down
    int hot_ = -1, hotTo_ = -1;  // the arrow under the mouse
    LONG clicked_ = 0;
    POINT clickedAt_{-99, -99};
    std::vector<int> shown_;    // rows; below 0: that many are left out
    std::vector<Span> blocks_;  // the differences, as ranges of shown_
    std::map<int, std::pair<std::vector<Span>, std::vector<Span>>> words_;
    bool only_ = false, onMap_ = false;
    int side_ = 0, cursor_ = 0, anchor_ = 0, top_ = 0, left_ = 0, wheel_ = 0;
};

class DiffWindow : public ToolWindow {
public:
    DiffWindow(const std::wstring& l, const std::wstring& r) : left_(l), right_(r) {
        all_.push_back(this);
        Create(1160, 720);
        if (!l.empty()) Compare();
        else Status(Tr(L"Choose the two files, then press 'Compare'."));
    }
    ~DiffWindow() override {
        if (stop_) *stop_ = true;
        std::erase(all_, this);
    }
    // The same two files once more: this window, read again unless it has changes not saved.
    static bool Again(const std::wstring& l, const std::wstring& r) {
        if (l.empty() || r.empty()) return false;
        for (DiffWindow* w : all_) {
            if (!SamePath(w->left_, l) || !SamePath(w->right_, r)) continue;
            w->Raise();
            if (!w->running_ && !w->dirty_) {
                SetWindowTextW(w->leftE_, l.c_str());
                SetWindowTextW(w->rightE_, r.c_str());
                w->Run(l, r);
            }
            return true;
        }
        return false;
    }
    static inline std::vector<DiffWindow*> all_;

private:
    HWND Body() const override { return view_.hwnd(); }
    const ShortcutSheet* Shortcuts() const override { return &TextCompareShortcuts(); }
    std::wstring Title() const override {
        return (dirty_ ? L"* " : L"") + (shownL_.empty() && !running_ ? std::wstring(Tr(L"Compare text")) : LeafName(left_) + (right_.empty() ? L"" : L" ↔ " + LeafName(right_)));
    }
    const wchar_t* TabArt() const override { return L"difftext"; }
    std::wstring TabTip() const override { return left_.empty() ? Title() : right_.empty() ? left_ : left_ + L"\n" + right_; }
    void Relabel() override {
        if (running_) return;
        if (shownL_.empty()) return Status(Tr(L"Choose the two files, then press 'Compare'."));
        view_.empty = Explain(view_.data());
        Summary();
    }

    void Build() override {
        leftE_ = Edit(D_LEFT, left_, Mark(L"Left file"));
        pickL_ = Button(D_PICK_L, L"…");
        rightE_ = Edit(D_RIGHT, right_, Mark(L"Right file"));
        for (HWND e : {leftE_, rightE_}) {
            SelectOnClick(e);
            AttachPathList(e, true);
        }
        pickR_ = Button(D_PICK_R, L"…");
        go_ = Button(D_GO, Mark(L"Compare"), true);
        next_ = Tile(D_NEXT, Mark(L"Next"), L"down");
        prev_ = Tile(D_PREV, Mark(L"Previous"), L"up");
        only_ = Tile(D_ONLY, Mark(L"Differences"), L"onlydiff", true);
        space_ = Tile(D_SPACE, Mark(L"Skip spaces"), L"space", true);
        case_ = Tile(D_CASE, Mark(L"Any case"), L"case", true);
        blanks_ = Tile(D_BLANKS, Mark(L"Spaces"), L"blanks", true);
        SetTip(only_, Mark(L"Only differences"));  // the tiles are short
        SetTip(space_, Mark(L"Ignore spaces"));
        SetTip(case_, Mark(L"Ignore case"));
        SetTip(blanks_, Mark(L"Show spaces"));
        edit_ = Tile(D_EDIT, Mark(L"Edit"), L"edit", true);
        save_ = Tile(D_SAVE, Mark(L"Save"), L"save-left");
        EnableWindow(save_, FALSE);
        view_.onMove = [this] { SaveButton(); Summary(); };
        view_.onEdit = [this] { Count(); Dirty(); Summary(); };
        view_.onStep = [this](bool back) { Step(back); };
        view_.onMenu = [this](POINT p) { Menu(p); };
        view_.Create(hwnd_);
    }

    int Margin() const override { return S(8); }  // of the buttons and the text below; the list goes from edge to edge
    void Layout(int w, int h) override {
        int x = Margin(), y = S(12), right = w - Margin(), bw = ButtonWidth(go_, 90, {Mark(L"Compare"), Mark(L"Stop")}), each = (right - x - bw - S(24)) / 2, e = S(26), dots = S(30);
        Place(leftE_, x, y, each - dots - S(4), e);
        Place(pickL_, x + each - dots, y, dots, e);
        Place(rightE_, x + each + S(12), y, each - dots - S(4), e);
        Place(pickR_, x + each + S(12) + each - dots, y, dots, e);
        Place(go_, right - bw, y - 1, bw, S(28));
        y += S(36);
        const int th = TileHeight(), vw = TileWidth(save_);
        int cx = x;
        for (HWND tile : {next_, prev_, only_, space_, case_, blanks_, edit_}) {  // the next one first: it is the one most wanted
            if (tile == only_) cx += S(16);                              // the switches apart from the moves
            const int tw = TileWidth(tile);
            Place(tile, cx, y, tw, th);
            cx += tw + S(2);
        }
        Place(save_, right - vw, y, vw, th);
        y += th + S(8);
        Place(view_.hwnd(), 0, y, w, h - y - S(40));
        view_.Restyle();
    }

    void Command(int id) override {
        switch (id) {
            case IDCANCEL: running_ ? (void)(*stop_ = true) : (void)PostMessageW(hwnd_, WM_CLOSE, 0, 0); break;
            case D_GO: running_ ? (void)(*stop_ = true) : Compare(); break;
            case D_SPACE:
            case D_CASE:
                if (shownL_.empty()) break;
                if (running_ || !view_.edits().Touched()) { Compare(); break; }
                opt_ = {TileOn(space_), TileOn(case_)};  // the text as it is now, not that of the files
                view_.SetOptions(opt_);
                Count();
                Summary();
                break;
            case D_EDIT: {
                const bool on = TileOn(edit_);
                view_.Fold(!on && TileOn(only_));  // what is out of sight is not to be changed
                view_.SetEdit(on);
                EnableWindow(only_, !on);
                SetFocus(view_.hwnd());
                break;
            }
            case D_SAVE: Save(1 << view_.caretSide()); break;
            case D_ONLY: view_.Fold(TileOn(only_)); break;
            case D_BLANKS: view_.ShowBlanks(TileOn(blanks_)); break;
            case D_PREV: Step(true); break;
            case D_NEXT: Step(false); break;
            case D_PICK_L: Pick(leftE_); break;
            case D_PICK_R: Pick(rightE_); break;
        }
    }

    void Menu(POINT p) {
        const std::wstring path = view_.caretSide() ? shownR_ : shownL_;
        HMENU m = CreatePopupMenu();
        auto add = [&](int id, const wchar_t* text, const wchar_t* keys, bool on, bool checked = false) {
            AppendMenuW(m, MF_STRING | (on ? 0 : MF_GRAYED) | (checked ? MF_CHECKED : 0), (UINT_PTR)id, keys ? Keyed(text, keys).c_str() : text);
        };
        auto line = [&] { AppendMenuW(m, MF_SEPARATOR, 0, nullptr); };
        const bool some = view_.differences() > 0;
        const bool marked = view_.HasSelection();  // without it, there is nothing to cut or copy
        if (marked && view_.CanType()) add('X', Tr(L"Cut"), L"Ctrl+X", true);
        if (marked) add('C', Tr(L"Copy"), L"Ctrl+C", true);
        if (view_.CanType()) add('V', Tr(L"Paste"), L"Ctrl+V", IsClipboardFormatAvailable(CF_UNICODETEXT));
        add('A', Tr(L"Select all"), L"Ctrl+A", view_.HasText());
        line();
        add('R', Tr(L"Copy to the right"), L"Ctrl+R", view_.CanCopyTo(1));
        add('L', Tr(L"Copy to the left"), L"Ctrl+L", view_.CanCopyTo(0));
        add('D', Tr(L"Remove"), L"Ctrl+D", view_.CanRemove());
        line();
        add('Z', Tr(L"Undo"), L"Ctrl+Z", view_.edits().CanUndo() && !view_.Locked());
        add('Y', Tr(L"Redo"), L"Ctrl+Y", view_.edits().CanRedo() && !view_.Locked());
        line();
        add('N', Tr(L"Next"), L"Ctrl+N", some);
        add('P', Tr(L"Previous"), L"Ctrl+P", some);
        line();
        add(D_EDIT, Tr(L"Edit"), L"F2", IsWindowEnabled(edit_), TileOn(edit_));
        add('S', Tr(L"Save"), L"Ctrl+S", IsWindowEnabled(save_));
        line();
        add(1, Tr(L"Copy the full path"), nullptr, !path.empty());
        const int id = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, hwnd_, nullptr);
        DestroyMenu(m);
        switch (id) {
            case 0: break;
            case 1: CopyText(hwnd_, path); break;
            case D_EDIT: Toggle(edit_, D_EDIT); break;
            case 'X': case 'C': case 'V': case 'A': case 'Z': case 'Y': view_.WithCtrl((WPARAM)id); break;
            default: Shortcut((WPARAM)id);
        }
    }

    void Pick(HWND edit) {
        std::wstring file(32768, L'\0'), dir = ParentPath(left_.empty() ? right_ : left_);
        OPENFILENAMEW o{};
        o.lStructSize = sizeof o;
        o.hwndOwner = GetAncestor(hwnd_, GA_ROOT);
        std::wstring types = FileTypes({{Tr(L"All files"), L"*.*"}});
        o.lpstrFilter = types.c_str();
        o.lpstrFile = file.data();
        o.nMaxFile = (DWORD)file.size();
        o.lpstrInitialDir = dir.c_str();
        o.lpstrTitle = Tr(L"Choose a file to compare");
        o.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
        if (!GetOpenFileNameW(&o)) return;
        SetWindowTextW(edit, file.c_str());
        if (!TextOf(leftE_).empty() && !TextOf(rightE_).empty()) Compare();
    }

    void Compare() {
        std::wstring l = TextOf(leftE_), r = TextOf(rightE_);
        if (l.empty()) return Status(Tr(L"Choose the two files to compare."), true);
        if (MayClose()) Run(l, r);  // with no right file, the left one alone
    }
    void Run(const std::wstring& l, const std::wstring& r) {
        view_.Lock(true);
        left_ = NormalizePath(l, ParentPath(left_));
        right_ = r.empty() ? L"" : NormalizePath(r, ParentPath(right_));
        if (stop_) *stop_ = true;
        // The same files once more, after an edit or with other options: stay at the same place.
        again_ = SamePath(left_, shownL_) && SamePath(right_, shownR_);
        running_ = true;
        SetLabel(go_, Mark(L"Stop"));
        UpdateTitle();
        Status(Tr(L"Comparing…"));
        stop_ = std::make_shared<std::atomic<bool>>(false);
        opt_ = {TileOn(space_), TileOn(case_)};
        std::thread([l = left_, r = right_, o = opt_, stop = stop_, run = ++run_, h = hwnd_] {
            HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);  // for the text of HWPX documents
            auto* d = new Done{run, CompareTexts(l, r, o, *stop)};
            for (auto* t : {&d->c.left, &d->c.right}) for (auto& s : t->lines) d->cells = std::max(d->cells, Cells(s));
            if (SUCCEEDED(com)) CoUninitialize();
            if (!PostMessageW(h, WM_DIFFED, 0, (LPARAM)d)) delete d;
        }).detach();
    }

    void Message(UINT m, WPARAM, LPARAM l) override {
        if (m != WM_DIFFED) return;
        std::unique_ptr<Done> d((Done*)l);
        if (d->run != run_) return;
        running_ = false;
        view_.Lock(false);
        SetLabel(go_, Mark(L"Compare"));
        if (*stop_) return Status(Tr(L"Stopped"));
        const TextComparison& c = d->c;
        view_.empty = Explain(c);
        int cursor = view_.cursor(), top = view_.top();
        view_.Set(std::move(d->c), d->cells, opt_);
        Count();
        Dirty();
        shownL_ = left_;
        shownR_ = right_;
        Alone();
        if (again_) view_.Place(cursor, top);
        else view_.First();
        Summary();
        Focus(view_.hwnd());
    }

    // One file alone has nothing to fold, change or copy over.
    bool OneFile() const { return !shownL_.empty() && shownR_.empty(); }
    void Alone() {
        const bool one = OneFile();
        if (one && TileOn(edit_)) {
            SetTileOn(edit_, false);
            view_.SetEdit(false);
        }
        view_.Fold(!one && TileOn(only_) && !TileOn(edit_));
        EnableWindow(edit_, !one);
        EnableWindow(only_, !one && !TileOn(edit_));
    }

    void Count() {
        changed_ = onlyL_ = onlyR_ = 0;
        for (auto& q : view_.data().rows) if (!q.same) ++(q.left < 0 ? onlyR_ : q.right < 0 ? onlyL_ : changed_);
        view_.empty = Explain(view_.data());
    }
    void Dirty() {
        const int now = view_.edits().Changed(0) + 2 * view_.edits().Changed(1);
        SaveButton();
        if (now == dirty_) return;
        dirty_ = now;
        UpdateTitle();
    }
    // One button, for the side of the cursor: its arrow shows which file it writes, and it is on when that one has changes.
    void SaveButton() {
        const int s = view_.caretSide();
        if (shownSave_ != s) { shownSave_ = s; SetTileArt(save_, s ? L"save-right" : L"save-left"); }
        EnableWindow(save_, view_.edits().Changed(s));
    }
    // The keys of the window, wherever the keyboard is.
    bool Shortcut(WPARAM key) override {
        switch (key) {
            case 'S': if (view_.edits().Changed(view_.caretSide())) Save(1 << view_.caretSide()); return true;
            case 'N': Press(next_, D_NEXT); return true;
            case 'P': Press(prev_, D_PREV); return true;
            case 'L': view_.CopyKey(0); return true;
            case 'R': view_.CopyKey(1); return true;
            case 'D': view_.RemoveKey(); return true;
            case 'O': Toggle(only_, D_ONLY); return true;
            case 'B': Toggle(space_, D_SPACE); return true;
            case 'I': Toggle(case_, D_CASE); return true;
            case 'H': Toggle(blanks_, D_BLANKS); return true;
            case 'W': Command(IDCANCEL); return true;  // as Esc
            case VK_OEM_PLUS: case VK_ADD: DiffView::Resize(g.diffText + 1); return true;
            case VK_OEM_MINUS: case VK_SUBTRACT: DiffView::Resize(g.diffText - 1); return true;
            case VK_NUMPAD0:
            case '0': DiffView::Resize(kDiffText); return true;
            case '1': Press(pickL_, D_PICK_L); return true;
            case '2': Press(pickR_, D_PICK_R); return true;
        }
        return false;
    }
    bool ShiftShortcut(WPARAM key) override { return key == VK_OEM_PLUS && Shortcut(key); }  // where + needs Shift
    bool FunctionKey(WPARAM key) override {
        if (key == VK_F2) Toggle(edit_, D_EDIT);
        else if (key == VK_F5) Press(go_, D_GO);
        else return false;
        return true;
    }
    void Press(HWND button, int id) { if (IsWindowEnabled(button)) Command(id); }
    void Toggle(HWND tile, int id) {
        if (!IsWindowEnabled(tile)) return;
        SetTileOn(tile, !TileOn(tile));
        Command(id);
    }
    int Ask(const std::wstring& text, const std::wstring& yes, const std::wstring& no = L"") {
        Dialog d;
        d.title = Tr(L"Compare text");
        d.text = text;
        if (!yes.empty()) d.buttons.push_back({IDOK, yes});
        if (!no.empty()) d.buttons.push_back({IDNO, no});
        d.buttons.push_back({IDCANCEL, yes.empty() ? Tr(L"Close") : Tr(L"Cancel")});
        d.defaultId = no.empty() ? IDCANCEL : IDOK;
        return RunDialog(hwnd_, d);
    }
    // false: something is still not saved.
    // sides: 1 the left, 2 the right, 3 both; only what was changed is written.
    bool Save(int sides = 3) {
        if (running_) return false;
        static const wchar_t* enc[] = {L"UTF-8", L"UTF-16 LE", L"UTF-16 BE", L"CP949"};
        for (int i = 0; i < 2; ++i) {
            if (!(sides & (1 << i)) || !view_.edits().Changed(i)) continue;
            const std::wstring& path = i ? shownR_ : shownL_;
            TextSide& s = view_.side(i);
            const Encoding was = s.enc;
            SaveResult r = SaveText(path, s, false);
            for (bool force = false; !r.ok();) {
                if (r.error) {
                    Ask(Tr(L"The file could not be saved: {0}", path) + L"\n" + ErrorText(r.error), L"");
                    break;
                }
                if (r.lost >= 0) {
                    const std::wstring why = Tr(L"The encoding {0} does not have all characters of the text, the first in line {1}. Save the file as UTF-8 instead?", enc[(int)s.enc], r.lost + 1);
                    if (Ask(path + L"\n\n" + why, Tr(L"Save as UTF-8")) != IDOK) break;
                    s.enc = Encoding::Utf8;
                } else {
                    if (Ask(path + L"\n\n" + Tr(L"Another program has changed this file in the meantime. Overwrite it?"), Tr(L"Overwrite")) != IDOK) break;
                    force = true;
                }
                r = SaveText(path, s, force);
            }
            if (!r.ok()) { s.enc = was; Dirty(); Summary(); return false; }
            view_.edits().Saved(i);
        }
        Dirty();
        Status(Tr(L"Saved."));
        return true;
    }
    bool MayClose() override {
        if (!dirty_) return true;
        Front();
        std::wstring text = Tr(L"Save the changes?") + std::wstring(L"\n");
        for (int i = 0; i < 2; ++i) if (view_.edits().Changed(i)) text += L"\n" + (i ? shownR_ : shownL_);
        const int a = Ask(text, Tr(L"Save"), Tr(L"Don't save"));
        if (a == IDOK) return Save();
        return a == IDNO;  // they are still there as long as the window is
    }

    // What is shown instead of the lines, if anything.
    static std::wstring Explain(const TextComparison& c) {
        if (c.compared) return c.rows.empty() ? Tr(L"Both files are empty.") : L"";
        std::wstring s = !c.left.problem.empty() ? Tr(L"Left: {0}", c.left.problem) : Tr(L"Right: {0}", c.right.problem);
        if (c.bytes == 1) s += std::wstring(L"  ") + Tr(L"The content of the two files is exactly the same.");
        if (c.bytes == 0)
            s += L"  " + Tr(L"The content of the two files differs. ({0} / {1}, first at byte {2})", FormatSize(c.left.size), FormatSize(c.right.size), c.at + 1);
        return s;
    }

    void Step(bool back) {
        if (view_.Step(back) || running_ || !view_.data().compared) return;
        Status(!view_.differences() ? Tr(L"There are no differences.") : back ? Tr(L"This is the first difference.") : Tr(L"This is the last difference."));
    }

    void Summary() {
        if (running_) return;
        const TextComparison& c = view_.data();
        const bool some = view_.differences() > 0;
        EnableWindow(prev_, some);
        EnableWindow(next_, some);
        if (!c.compared) return Status(view_.empty, c.bytes < 0);
        if (OneFile()) return Status(Tr(L"Choose the two files, then press 'Compare'."));
        static const wchar_t* enc[] = {L"UTF-8", L"UTF-16 LE", L"UTF-16 BE", L"CP949"};
        std::wstring s;
        if (!some) {
            s = view_.edits().Touched() ? Tr(L"There are no differences.")
                : c.bytes == 1 ? Tr(L"The two files are exactly the same.")
                : opt_.ignoreSpace || opt_.ignoreCase ? Tr(L"The files are the same, but for the differences ignored.")
                : c.left.hwp || c.right.hwp ? Tr(L"The text is the same. The files themselves differ, in formatting or pictures for example.")
                                            : Tr(L"The text is the same, but the encoding or the line breaks differ.");
        } else {
            int at = view_.current();
            s = at >= 0 ? Tr(L"Difference {0} of {1}", at + 1, view_.differences()) : Tr(L"{0} {0:difference|differences}", view_.differences());
            s += L"   ·   " + Tr(L"lines changed: {0}, only left: {1}, only right: {2}", changed_, onlyL_, onlyR_);
        }
        s += L"   ·   ";
        s += c.left.hwp ? Tr(L"HWP document") : enc[(int)c.left.enc];
        s += L" / ";
        s += c.right.hwp ? Tr(L"HWP document") : enc[(int)c.right.enc];
        if (some) s += std::wstring(L"   ·   ") + Tr(L"Click ← →: copy the line, ×: remove it, Ctrl+L / Ctrl+R: copy to the left / right, Ctrl+D: remove, Ctrl+N / Ctrl+P: next / previous, Ctrl+Z: undo");
        if (dirty_) s = Tr(L"Not saved yet") + std::wstring(L"   ·   ") + s;
        Status(s);
    }

    std::wstring left_, right_, shownL_, shownR_;
    HWND leftE_, rightE_, pickL_, pickR_, go_, prev_, next_, save_;
    int shownSave_ = 0;  // the side the save button is for
    HWND only_, space_, case_, blanks_, edit_;
    DiffView view_;
    DiffOptions opt_;
    bool running_ = false, again_ = false;
    int dirty_ = 0;  // 1: the left one is not saved, 2: the right one
    unsigned run_ = 0;
    int changed_ = 0, onlyL_ = 0, onlyR_ = 0;
    std::shared_ptr<std::atomic<bool>> stop_;
};

}  // namespace

void OpenTextCompare(const std::wstring& left, const std::wstring& right) {
    if (!DiffWindow::Again(left, right)) new DiffWindow(left, right);
}

}  // namespace ui
