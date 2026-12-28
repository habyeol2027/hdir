#include "ui/palette.h"

#include <windowsx.h>

#include <algorithm>

#include "core/filter.h"
#include "core/i18n.h"
#include "ui/widgets.h"

namespace ui {

using core::Tr;

namespace {

class Palette {
public:
    Palette(std::vector<PaletteItem> items, std::function<std::vector<PaletteItem>(const std::wstring&)> dynamic)
        : items_(std::move(items)), dynamic_(std::move(dynamic)) {}

    void Create(const RECT& a) {
        static ATOM cls = [] {
            WNDCLASSW wc{};
            wc.style = CS_DROPSHADOW;
            wc.lpfnWndProc = Proc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = L"HDirPalette";
            return RegisterClassW(&wc);
        }();
        int w = std::clamp((int)(a.right - a.left), S(420), S(860)), x = (a.left + a.right - w) / 2;
        CreateWindowExW(WS_EX_TOOLWINDOW, MAKEINTATOM(cls), L"", WS_POPUP | WS_CLIPCHILDREN, x, a.top, w, EditH() + kRows * RowH() + S(6), g.main,
                        nullptr, GetModuleHandleW(nullptr), this);
        edit_ = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, S(38), S(11), w - S(50), S(20), hwnd_, nullptr,
                                GetModuleHandleW(nullptr), nullptr);
        SendMessageW(edit_, WM_SETFONT, (WPARAM)g.font, 0);
        SendMessageW(edit_, EM_SETCUEBANNER, TRUE, (LPARAM)Tr(L"Files, favorites, recent folders, folder paths"));
        ApplyThemeTo(edit_);
        SetWindowSubclass(edit_, EditProc, 1, (DWORD_PTR)this);
        Filter();
        ShowWindow(hwnd_, SW_SHOW);
        SetFocus(edit_);
        SendMessageW(g.main, WM_NCACTIVATE, TRUE, 0);  // the window behind should not look left
    }

private:
    static constexpr int kRows = 15;
    static int RowH() { return S(28); }
    static int EditH() { return S(42); }

    static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
        if (m == WM_NCCREATE) {
            auto* self = (Palette*)((CREATESTRUCTW*)l)->lpCreateParams;
            self->hwnd_ = h;
            SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)self);
        }
        auto* self = (Palette*)GetWindowLongPtrW(h, GWLP_USERDATA);
        if (self && m == WM_NCDESTROY) {
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            delete self;
            return DefWindowProcW(h, m, w, l);
        }
        return self ? self->Handle(m, w, l) : DefWindowProcW(h, m, w, l);
    }
    static LRESULT CALLBACK EditProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR d) {
        auto* self = (Palette*)d;
        if (m == WM_KEYDOWN) {
            switch (w) {
                case VK_ESCAPE: PostMessageW(self->hwnd_, WM_CLOSE, 0, 0); return 0;
                case VK_RETURN: PostMessageW(self->hwnd_, WM_APP, self->cursor_, 0); return 0;
                case VK_UP: self->Move(-1); return 0;
                case VK_DOWN: self->Move(1); return 0;
                case VK_PRIOR: self->Move(-kRows + 1); return 0;
                case VK_NEXT: self->Move(kRows - 1); return 0;
            }
        }
        if (m == WM_CHAR && (w == L'\r' || w == 27 || w == L'\t')) return 0;
        if (m == WM_NCDESTROY) RemoveWindowSubclass(h, EditProc, 1);
        return DefSubclassProc(h, m, w, l);
    }

    void Filter() {
        std::wstring q(GetWindowTextLengthW(edit_), L'\0');
        GetWindowTextW(edit_, q.data(), (int)q.size() + 1);
        core::NameFilter f(q);
        shown_.clear();
        std::vector<PaletteItem> exact, rest;
        if (!f.empty()) exact = dynamic_(q);
        size_t own = 0;
        while (own < exact.size() && exact[own].whenTyped) ++own;  // those that go on top
        for (size_t i = 0; i < own; ++i) shown_.push_back(exact[i]);
        for (auto& i : items_) {
            if (f.empty() ? i.whenTyped : !f.Match(i.title + L" " + i.group)) continue;
            bool starts = !f.empty() && i.title.size() >= q.size() && !_wcsnicmp(i.title.c_str(), q.c_str(), q.size());
            if (starts) shown_.push_back(i); else rest.push_back(i);
        }
        shown_.insert(shown_.end(), rest.begin(), rest.end());
        for (size_t i = own; i < exact.size(); ++i) shown_.push_back(exact[i]);
        // Each group once, in the order of the best match of each.
        std::vector<std::wstring> groups;
        for (auto& i : shown_) if (std::find(groups.begin(), groups.end(), i.group) == groups.end()) groups.push_back(i.group);
        rows_.clear();
        for (auto& name : groups) {
            rows_.push_back({-1, name});
            for (size_t i = 0; i < shown_.size(); ++i) if (shown_[i].group == name) rows_.push_back({(int)i, L""});
        }
        top_ = wheel_ = 0;
        cursor_ = rows_.empty() ? 0 : 1;
        if (GetCapture() == hwnd_) ReleaseCapture();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void Move(int d) {
        int n = (int)rows_.size();
        if (!n) return;
        cursor_ = std::clamp(cursor_ + d, 1, n - 1);  // the first row is a heading, the last one never is
        if (Heading(cursor_)) cursor_ += d < 0 ? -1 : 1;
        top_ = std::clamp(top_, cursor_ - kRows + 1, Heading(cursor_ - 1) ? cursor_ - 1 : cursor_);
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    bool Heading(int row) const { return rows_[(size_t)row].item < 0; }

    // ---- Scrolling ----

    int MaxTop() const { return std::max(0, (int)rows_.size() - kRows); }
    int BarW() const { return MaxTop() ? S(14) : 0; }  // what the mouse can take hold of; drawn narrower
    // The buttons at both ends of the scroll bar, which go up or down by a row, again and again while they are held.
    int ButtonAt(POINT p) const {  // -1: the upper one, 1: the lower one
        return !MaxTop() ? 0 : p.y < EditH() + S(3) + BarW() ? -1 : p.y >= EditH() + S(3) + kRows * RowH() - BarW() ? 1 : 0;
    }
    RECT ButtonRect(int way) const {
        RECT c;
        GetClientRect(hwnd_, &c);
        const int y = way < 0 ? EditH() + S(3) : EditH() + S(3) + kRows * RowH() - BarW();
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
        int all = kRows * RowH() - 2 * BarW();
        h = std::max(S(28), MulDiv(all, kRows, (int)rows_.size()));
        y = EditH() + S(3) + BarW() + MulDiv(all - h, top_, std::max(1, MaxTop()));
    }
    bool OnBar(POINT p) const {
        RECT r;
        GetClientRect(hwnd_, &r);
        return p.x >= r.right - BarW() && p.y >= EditH();
    }
    void ScrollTo(int top) {
        if (rows_.empty()) return;
        top_ = std::clamp(top, 0, MaxTop());
        int last = std::min(top_ + kRows, (int)rows_.size()) - 1;
        cursor_ = std::clamp(cursor_, top_, last);  // Enter must not run what is out of sight
        if (Heading(cursor_)) cursor_ += cursor_ < last ? 1 : -1;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
    void DragTo(int mouseY) {
        int y, h;
        Thumb(y, h);
        int room = std::max(1, kRows * RowH() - 2 * BarW() - h);
        ScrollTo(MulDiv(mouseY - grab_ - EditH() - S(3) - BarW(), MaxTop(), room));
    }

    void Run(int i) {
        if (i < 0 || i >= (int)rows_.size() || Heading(i)) return;
        auto run = shown_[(size_t)rows_[(size_t)i].item].run;
        closing_ = true;
        SetForegroundWindow(g.main);
        DestroyWindow(hwnd_);  // deletes this
        run();
    }

    void Paint() {
        Painter p(hwnd_);
        const Theme& t = g.th;
        Round(p.dc, p.rc, t.surface, t.accent);
        Text(p.dc, L"\xE721", {S(14), 0, S(36), EditH()}, t.dim, g.glyph);
        Fill(p.dc, {1, EditH() - 1, p.rc.right - 1, EditH()}, t.border);
        if (shown_.empty()) Text(p.dc, Tr(L"Nothing matches."), {S(16), EditH() + S(8), p.rc.right, EditH() + S(36)}, t.dim, g.font);
        for (int i = top_; i < (int)rows_.size() && i < top_ + kRows; ++i) {
            RECT r{S(5), EditH() + S(3) + (i - top_) * RowH(), p.rc.right - std::max(S(5), BarW()), 0};
            r.bottom = r.top + RowH();
            int right = r.right - S(10), left = r.left + S(24);
            if (Heading(i)) {
                if (i) Fill(p.dc, {r.left + S(10), r.top, right, r.top + std::max(1, S(1))}, t.border);
                Text(p.dc, rows_[(size_t)i].heading, {r.left + S(10), r.top, right, r.bottom}, t.dim, g.bold);
                continue;
            }
            if (i == cursor_) Round(p.dc, r, SelBack(true), SelBack(true), 3);
            const COLORREF ink = i == cursor_ ? SelInk(true, t.text) : t.text, dim = i == cursor_ ? SelInk(true, t.dim) : t.dim;
            auto& x = shown_[(size_t)rows_[(size_t)i].item];
            int dw = x.detail.empty() ? 0 : std::min(TextWidth(p.dc, x.detail, g.font), (right - left) / 2);
            Text(p.dc, x.title, {left, r.top, right - dw - S(12), r.bottom}, ink, g.font);
            if (dw) Text(p.dc, x.detail, {right - dw, r.top, right, r.bottom}, dim, g.font, DT_RIGHT);
        }
        if (MaxTop()) {
            PaintButtons(p.dc);
            int y, h;
            Thumb(y, h);
            bool held = grab_ >= 0;
            int w = held || overBar_ ? S(8) : S(6), x = p.rc.right - S(3) - w;
            Round(p.dc, {x, y, x + w, y + h}, held ? t.accent : overBar_ ? t.dim : t.border, held ? t.accent : overBar_ ? t.dim : t.border, 2);
        }
    }

    LRESULT Handle(UINT m, WPARAM w, LPARAM l) {
        switch (m) {
            case WM_PAINT: Paint(); return 0;
            case WM_ERASEBKGND: return 1;
            case WM_CTLCOLOREDIT:
                SetTextColor((HDC)w, g.th.text);
                SetBkColor((HDC)w, g.th.surface);
                SetDCBrushColor((HDC)w, g.th.surface);
                return (LRESULT)GetStockObject(DC_BRUSH);
            case WM_COMMAND: if (HIWORD(w) == EN_CHANGE) Filter(); return 0;
            case WM_MOUSEWHEEL:
                wheel_ += GET_WHEEL_DELTA_WPARAM(w) * 3;  // touchpads send small steps
                if (int n = wheel_ / WHEEL_DELTA) { wheel_ -= n * WHEEL_DELTA; ScrollTo(top_ - n); }
                return 0;
            case WM_LBUTTONUP: if (GetCapture() == hwnd_) ReleaseCapture(); return 0;
            case WM_TIMER: if (w == kRepeat) Repeat(); return 0;
            case WM_CAPTURECHANGED: grab_ = -1; button_ = 0; KillTimer(hwnd_, kRepeat); InvalidateRect(hwnd_, nullptr, FALSE); return 0;
            case WM_MOUSELEAVE: overBar_ = false; over_ = 0; InvalidateRect(hwnd_, nullptr, FALSE); return 0;
            case WM_LBUTTONDOWN: {
                if (POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)}; OnBar(pt)) {
                    if (int way = ButtonAt(pt)) return PressButton(way), 0;
                    int ty, h;
                    Thumb(ty, h);
                    bool on = pt.y >= ty && pt.y < ty + h;
                    grab_ = on ? pt.y - ty : h / 2;  // beside it: it jumps there and can be dragged on
                    SetCapture(hwnd_);
                    if (!on) DragTo(pt.y);
                    InvalidateRect(hwnd_, nullptr, FALSE);
                    return 0;
                }
                int y = GET_Y_LPARAM(l) - EditH() - S(3);
                if (y >= 0) Run(top_ + y / RowH());
                return 0;
            }
            case WM_MOUSEMOVE: {
                POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                bool moved = last_.x != -1 && (pt.x != last_.x || pt.y != last_.y);  // not just because the list appeared below it
                last_ = pt;
                if (button_) return 0;
                if (grab_ >= 0) { DragTo(pt.y); return 0; }
                const int way = OnBar(pt) ? ButtonAt(pt) : 0;
                if (bool over = OnBar(pt); over != overBar_ || way != over_) {
                    overBar_ = over;
                    over_ = way;
                    InvalidateRect(hwnd_, nullptr, FALSE);
                    TRACKMOUSEEVENT tm{sizeof tm, TME_LEAVE, hwnd_, 0};
                    TrackMouseEvent(&tm);
                }
                if (overBar_) return 0;
                int y = pt.y - EditH() - S(3), i = top_ + y / RowH();
                if (moved && y >= 0 && i < (int)rows_.size() && i != cursor_ && !Heading(i)) { cursor_ = i; InvalidateRect(hwnd_, nullptr, FALSE); }
                return 0;
            }
            case WM_APP: Run((int)w); return 0;
            case WM_ACTIVATE: if (LOWORD(w) == WA_INACTIVE && !closing_) PostMessageW(hwnd_, WM_CLOSE, 0, 0); return 0;
            case WM_CLOSE:
                if (closing_) return 0;
                closing_ = true;
                DestroyWindow(hwnd_);
                return 0;
        }
        return DefWindowProcW(hwnd_, m, w, l);
    }

    HWND hwnd_ = nullptr, edit_ = nullptr;
    std::vector<PaletteItem> items_, shown_;
    std::function<std::vector<PaletteItem>(const std::wstring&)> dynamic_;
    struct Row { int item; std::wstring heading; };  // item: an index into shown_, or -1 for a heading
    std::vector<Row> rows_;
    int cursor_ = 0, top_ = 0, wheel_ = 0;  // cursor_, top_: rows
    int grab_ = -1;  // while the scroll bar is held: how far down on it
    bool overBar_ = false;
    int button_ = 0, over_ = 0;  // the button of the bar that is held, and the one under the mouse: see ButtonAt
    static constexpr UINT_PTR kRepeat = 1;
    POINT last_{-1, -1};
    bool closing_ = false;
};

}  // namespace

void OpenPalette(const RECT& anchor, std::vector<PaletteItem> items, std::function<std::vector<PaletteItem>(const std::wstring&)> dynamic) {
    (new Palette(std::move(items), std::move(dynamic)))->Create(anchor);  // deleted with its window
}

}  // namespace ui
