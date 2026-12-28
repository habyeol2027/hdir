#include "ui/path_list.h"

#include <commctrl.h>
#include <windowsx.h>

#include <algorithm>
#include <thread>

#include "core/dir_listing.h"
#include "core/path_complete.h"
#include "core/path_util.h"
#include "ui/widgets.h"

namespace ui {
using namespace core;

namespace {

constexpr UINT WM_LISTED = WM_APP + 1;
struct Listed { unsigned run; ListResult r; };

class PathList {
public:
    PathList(HWND edit, bool files) : edit_(edit), files_(files) {
        static ATOM cls = [] {
            WNDCLASSW wc{};
            wc.style = CS_DROPSHADOW;
            wc.lpfnWndProc = Proc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = L"HDirPathList";
            return RegisterClassW(&wc);
        }();
        CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, MAKEINTATOM(cls), L"", WS_POPUP, 0, 0, 0, 0, GetParent(edit), nullptr,
                        GetModuleHandleW(nullptr), this);
        SetWindowSubclass(edit, EditProc, kEdit, (DWORD_PTR)this);
        SetWindowSubclass(GetParent(edit), OwnerProc, (UINT_PTR)this, (DWORD_PTR)this);
    }

private:
    static constexpr int kRows = 12;
    static constexpr UINT_PTR kEdit = 2;  // beside other subclasses of the same control
    static int RowH() { return RowHeight(25); }
    static int Pad() { return S(4); }

    // ---- The text ----

    std::wstring Typed() const {
        std::wstring s(GetWindowTextLengthW(edit_), L'\0');
        GetWindowTextW(edit_, s.data(), (int)s.size() + 1);
        return s;
    }
    // After the user has changed the text.
    void Update() {
        const std::wstring text = Typed();
        DWORD from = 0, to = 0;
        SendMessageW(edit_, EM_GETSEL, (WPARAM)&from, (LPARAM)&to);
        const TypedPath t = SplitTypedPath(text);
        if (t.dir.empty() || to < text.size()) return Hide();  // in the middle of a path, there is nothing to go on with
        prefix_ = t.prefix;
        wanted_ = true;
        if (known_ && t.dir == dir_) return Show();
        // Another folder: read by a thread, as a drive of the network can take long.
        ShowWindow(hwnd_, SW_HIDE);
        if (t.dir == dir_ && reading_) return;
        dir_ = t.dir;
        known_ = false;
        reading_ = true;
        std::thread([h = hwnd_, run = ++run_, path = NormalizePath(dir_), hidden = g.showHidden] {
            auto* d = new Listed{run, ListDirectory(path, {hidden})};
            SortEntries(d->r.entries, {});
            if (!PostMessageW(h, WM_LISTED, 0, (LPARAM)d)) delete d;
        }).detach();
    }
    void Show() {
        shown_ = StartingWith(all_, prefix_);
        if (shown_.empty() || (shown_.size() == 1 && shown_[0].name.size() == prefix_.size()) || GetFocus() != edit_) return Hide();
        cursor_ = -1;
        top_ = wheel_ = 0;
        RECT r;
        GetWindowRect(edit_, &r);
        const int h = std::min(kRows, (int)shown_.size()) * RowH() + 2 * Pad();
        MONITORINFO mi{};
        mi.cbSize = sizeof mi;
        GetMonitorInfoW(MonitorFromWindow(edit_, MONITOR_DEFAULTTONEAREST), &mi);
        const int y = r.bottom + h > mi.rcWork.bottom && r.top - h >= mi.rcWork.top ? r.top - h - S(1) : r.bottom + S(1);
        SetWindowPos(hwnd_, HWND_TOP, r.left, y, r.right - r.left, h, SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
    bool Open() const { return IsWindowVisible(hwnd_); }
    // The folder is read anew the next time, as it may have changed by then.
    void Hide() {
        wanted_ = known_ = reading_ = false;
        ++run_;
        dir_.clear();
        if (GetCapture() == hwnd_) ReleaseCapture();
        ShowWindow(hwnd_, SW_HIDE);
    }
    bool CanTake(int i) const { return i >= 0 && i < (int)shown_.size() && (files_ || shown_[(size_t)i].isDir()); }
    void Take(int i) {
        if (!CanTake(i)) return;
        const bool folder = shown_[(size_t)i].isDir();
        const std::wstring path = dir_ + shown_[(size_t)i].name + (folder ? L"\\" : L"");
        SetWindowTextW(edit_, path.c_str());  // hides the list
        SendMessageW(edit_, EM_SETSEL, path.size(), path.size());
        if (folder) Update();
    }

    // ---- Choosing ----

    void Move(int d) {
        int last = (int)shown_.size() - 1;
        while (last >= 0 && !CanTake(last)) --last;  // files, which come last
        if (last < 0) return ScrollTo(top_ + d);
        cursor_ = cursor_ < 0 ? (d > 0 ? 0 : last) : std::clamp(cursor_ + d, 0, last);
        top_ = std::clamp(top_, cursor_ - kRows + 1, cursor_);
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
    int MaxTop() const { return std::max(0, (int)shown_.size() - kRows); }
    int BarW() const { return MaxTop() ? S(14) : 0; }
    // The buttons at both ends of the scroll bar, which go up or down by a row, again and again while they are held.
    int ButtonAt(POINT p) const {  // -1: the upper one, 1: the lower one
        return !MaxTop() ? 0 : p.y < Pad() + BarW() ? -1 : p.y >= Pad() + kRows * RowH() - BarW() ? 1 : 0;
    }
    RECT ButtonRect(int way) const {
        RECT c;
        GetClientRect(hwnd_, &c);
        const int y = way < 0 ? Pad() : Pad() + kRows * RowH() - BarW();
        return {c.right - BarW() - 1, y, c.right - 1, y + BarW()};
    }
    void PressButton(int way) {
        button_ = way;
        SetCapture(hwnd_);
        ScrollTo(top_ + way);
        SetTimer(hwnd_, kRepeat, 350, nullptr);
    }
    void Repeat() {
        POINT p;
        GetCursorPos(&p);
        ScreenToClient(hwnd_, &p);
        const RECT r = ButtonRect(button_);
        if (button_ && PtInRect(&r, p)) ScrollTo(top_ + button_);
        SetTimer(hwnd_, kRepeat, 50, nullptr);
    }
    void PaintButtons(HDC dc) const {
        for (int way : {-1, 1}) DrawScrollButton(dc, ButtonRect(way), way < 0, way < 0 ? !top_ : top_ >= MaxTop(), !button_ && over_ == way, button_ == way);
    }
    void Thumb(int& y, int& h) const {
        const int all = kRows * RowH() - 2 * BarW();
        h = std::max(S(28), MulDiv(all, kRows, (int)shown_.size()));
        y = Pad() + BarW() + MulDiv(all - h, top_, std::max(1, MaxTop()));
    }
    void ScrollTo(int top) {
        top_ = std::clamp(top, 0, MaxTop());
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
    void DragTo(int mouseY) {
        int y, h;
        Thumb(y, h);
        ScrollTo(MulDiv(mouseY - grab_ - Pad() - BarW(), MaxTop(), std::max(1, kRows * RowH() - 2 * BarW() - h)));
    }
    void Wheel(WPARAM w) {
        wheel_ += GET_WHEEL_DELTA_WPARAM(w) * 3;  // touchpads send small steps
        if (int n = wheel_ / WHEEL_DELTA) { wheel_ -= n * WHEEL_DELTA; ScrollTo(top_ - n); }
    }

    void Paint() {
        Painter p(hwnd_);
        const Theme& t = g.th;
        Fill(p.dc, p.rc, t.border);
        Fill(p.dc, {1, 1, p.rc.right - 1, p.rc.bottom - 1}, t.surface);
        const int left = S(8), text = left + S(22), right = p.rc.right - std::max(S(8), BarW());
        // The end of a long folder says more than its beginning. The same for all rows, so that the names line up.
        int widest = S(60);
        for (int i = top_; i < (int)shown_.size() && i < top_ + kRows; ++i) widest = std::max(widest, TextWidth(p.dc, shown_[(size_t)i].name, g.font));
        std::wstring dir = dir_;
        const int room = std::max(right - text - widest, S(60));
        for (size_t at = 0; TextWidth(p.dc, dir, g.font) > room;) {
            at = dir_.find_first_of(L"\\/", at);
            if (at == std::wstring::npos || at + 1 >= dir_.size()) break;
            dir = L"…" + dir_.substr(at++);
        }
        const int dw = std::min(TextWidth(p.dc, dir, g.font), room);
        for (int i = top_; i < (int)shown_.size() && i < top_ + kRows; ++i) {
            const Entry& e = shown_[(size_t)i];
            const RECT r{Pad(), Pad() + (i - top_) * RowH(), p.rc.right - std::max(Pad(), BarW()), Pad() + (i - top_ + 1) * RowH()};
            const bool on = i == cursor_;
            if (on) Round(p.dc, r, SelBack(true), SelBack(true), 3);
            if (g.icons) {
                int iw = 16, ih = 16;
                ImageList_GetIconSize(g.icons, &iw, &ih);
                ImageList_Draw(g.icons, IconFor(e), p.dc, left, r.top + (RowH() - ih) / 2, ILD_TRANSPARENT);
            }
            Text(p.dc, dir, {text, r.top, text + dw, r.bottom}, SelInk(on, t.dim), g.font);
            Text(p.dc, e.name, {text + dw, r.top, right, r.bottom}, SelInk(on, CanTake(i) ? t.text : t.dim), g.font);
        }
        if (MaxTop()) {
            PaintButtons(p.dc);
            int y, h;
            Thumb(y, h);
            const COLORREF c = grab_ >= 0 ? t.accent : t.dim;
            Round(p.dc, {p.rc.right - S(9), y, p.rc.right - S(3), y + h}, c, c, 2);
        }
    }

    // ---- Messages ----

    static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
        if (m == WM_NCCREATE) {
            auto* self = (PathList*)((CREATESTRUCTW*)l)->lpCreateParams;
            self->hwnd_ = h;
            SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)self);
        }
        auto* self = (PathList*)GetWindowLongPtrW(h, GWLP_USERDATA);
        return self ? self->Handle(m, w, l) : DefWindowProcW(h, m, w, l);
    }
    LRESULT Handle(UINT m, WPARAM w, LPARAM l) {
        const POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        switch (m) {
            case WM_PAINT: Paint(); return 0;
            case WM_ERASEBKGND: return 1;
            case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
            case WM_LISTED: {
                Listed* d = (Listed*)l;
                if (d->run == run_ && wanted_) {
                    all_ = std::move(d->r.entries);
                    known_ = true;
                    reading_ = false;
                    Show();
                }
                delete d;
                return 0;
            }
            case WM_MOUSEWHEEL: Wheel(w); return 0;
            case WM_LBUTTONDOWN: {
                RECT c;
                GetClientRect(hwnd_, &c);
                if (MaxTop() && pt.x >= c.right - BarW()) {
                    if (int way = ButtonAt(pt)) return PressButton(way), 0;
                    int y, h;
                    Thumb(y, h);
                    const bool on = pt.y >= y && pt.y < y + h;
                    grab_ = on ? pt.y - y : h / 2;  // beside it: it jumps there and can be dragged on
                    SetCapture(hwnd_);
                    DragTo(pt.y);
                } else if (pt.y >= Pad()) {
                    Take(top_ + (pt.y - Pad()) / RowH());
                }
                return 0;
            }
            case WM_LBUTTONUP: if (GetCapture() == hwnd_) ReleaseCapture(); return 0;
            case WM_TIMER: if (w == kRepeat) Repeat(); return 0;
            case WM_MOUSELEAVE: over_ = 0; InvalidateRect(hwnd_, nullptr, FALSE); return 0;
            case WM_CAPTURECHANGED: grab_ = -1; button_ = 0; KillTimer(hwnd_, kRepeat); InvalidateRect(hwnd_, nullptr, FALSE); return 0;
            case WM_MOUSEMOVE: {
                POINT q = pt;
                ClientToScreen(hwnd_, &q);
                const bool moved = last_.x != -1 && (q.x != last_.x || q.y != last_.y);  // not just because the list appeared below it
                last_ = q;
                if (button_) return 0;
                if (grab_ >= 0) { DragTo(pt.y); return 0; }
                RECT c;
                GetClientRect(hwnd_, &c);
                const bool bar = MaxTop() && pt.x >= c.right - BarW();
                if (const int way = bar ? ButtonAt(pt) : 0; way != over_) {
                    over_ = way;
                    InvalidateRect(hwnd_, nullptr, FALSE);
                    TRACKMOUSEEVENT tm{sizeof tm, TME_LEAVE, hwnd_, 0};
                    TrackMouseEvent(&tm);
                }
                if (bar) return 0;
                const int i = top_ + (pt.y - Pad()) / RowH();
                if (moved && pt.y >= Pad() && i < top_ + kRows && i != cursor_ && CanTake(i)) { cursor_ = i; InvalidateRect(hwnd_, nullptr, FALSE); }
                return 0;
            }
        }
        return DefWindowProcW(hwnd_, m, w, l);
    }

    // The keys that mean something else to the window: Tab, Enter and Esc.
    bool Mine(WPARAM key) const {
        if (!Open()) return false;
        return key == VK_ESCAPE || ((key == VK_RETURN || (key == VK_TAB && GetKeyState(VK_SHIFT) >= 0)) && CanTake(cursor_));
    }
    static LRESULT CALLBACK EditProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR d) {
        auto* self = (PathList*)d;
        switch (m) {
            case WM_GETDLGCODE:
                if (l && ((MSG*)l)->message == WM_KEYDOWN && self->Mine(((MSG*)l)->wParam)) return DLGC_WANTMESSAGE | DefSubclassProc(h, m, w, l);
                break;
            case WM_KEYDOWN:
                if (!self->Open()) break;
                if (self->Mine(w)) {
                    if (w == VK_ESCAPE) self->Hide();
                    else self->Take(self->cursor_);
                    return 0;
                }
                switch (w) {
                    case VK_UP: self->Move(-1); return 0;
                    case VK_DOWN: self->Move(1); return 0;
                    case VK_PRIOR: self->Move(-kRows + 1); return 0;
                    case VK_NEXT: self->Move(kRows - 1); return 0;
                }
                break;
            case WM_CHAR: if (w == L'\r' || w == 27 || w == L'\t') return 0; break;  // of the keys above
            case WM_MOUSEWHEEL: if (self->Open()) { self->Wheel(w); return 0; } break;
            case WM_KILLFOCUS:
            case WM_SETTEXT: self->Hide(); break;  // set by the window, not typed
            case WM_NCDESTROY: {  // before the owner, which takes the list with it
                RemoveWindowSubclass(h, EditProc, id);
                RemoveWindowSubclass(GetParent(h), OwnerProc, (UINT_PTR)self);
                SetWindowLongPtrW(self->hwnd_, GWLP_USERDATA, 0);
                DestroyWindow(self->hwnd_);
                delete self;
                return DefSubclassProc(h, m, w, l);
            }
        }
        const LRESULT r = DefSubclassProc(h, m, w, l);
        // What can change the text by hand; EN_CHANGE also comes when the window sets it.
        const bool input = m == WM_CHAR || m == WM_KEYDOWN || m == WM_PASTE || m == WM_CUT || m == WM_CLEAR || m == WM_UNDO || m == EM_UNDO ||
                           m == WM_IME_COMPOSITION || m == WM_IME_ENDCOMPOSITION;
        if (input || m == WM_SETTEXT || m == WM_SETFOCUS) {
            if (std::wstring now = self->Typed(); now != self->last_text_) {
                self->last_text_ = std::move(now);
                if (input) self->Update();
            }
        }
        return r;
    }
    static LRESULT CALLBACK OwnerProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR d) {
        auto* self = (PathList*)d;
        // Moved or sized, or WM_MOVE from the window it is a tab of; the order of the windows alone changes when the list appears.
        const bool moved = m == WM_WINDOWPOSCHANGED && (((WINDOWPOS*)l)->flags & (SWP_NOMOVE | SWP_NOSIZE)) != (SWP_NOMOVE | SWP_NOSIZE);
        if (self->Open() && (moved || m == WM_MOVE || m == WM_NCLBUTTONDOWN || (m == WM_COMMAND && HIWORD(w) == BN_CLICKED))) self->Hide();
        if (m == WM_NCDESTROY) RemoveWindowSubclass(h, OwnerProc, id);
        return DefSubclassProc(h, m, w, l);
    }

    HWND hwnd_ = nullptr, edit_;
    const bool files_;
    std::wstring last_text_;
    std::wstring dir_, prefix_;          // as typed
    std::vector<Entry> all_, shown_;     // what is in dir_, and what of it starts with prefix_
    bool known_ = false, reading_ = false, wanted_ = false;
    unsigned run_ = 0;
    int cursor_ = -1, top_ = 0, wheel_ = 0;
    int button_ = 0, over_ = 0;          // the button of the scroll bar that is held, and the one under the mouse: see ButtonAt
    static constexpr UINT_PTR kRepeat = 1;
    int grab_ = -1;                      // while the scroll bar is held: how far down on it
    POINT last_{-1, -1};
};

}  // namespace

void AttachPathList(HWND edit, bool files) { new PathList(edit, files); }  // deleted with the edit control

}  // namespace ui
