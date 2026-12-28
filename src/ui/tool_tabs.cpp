#include "ui/tool_tabs.h"

#include <windowsx.h>

#include <algorithm>

#include "core/i18n.h"
#include "core/icon_art.h"
#include "core/tab_widths.h"
#include "ui/tool_window.h"
#include "ui/widgets.h"

namespace ui {
using namespace core;

ToolTabs& ToolTabs::Get(int w, int h) {
    if (one_) return *one_;
    static ATOM cls = [] {
        WNDCLASSW wc{};
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = Proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1));  // res/hdir.rc
        wc.lpszClassName = L"HDirTabs";
        return RegisterClassW(&wc);
    }();
    RECT m;
    GetWindowRect(g.main, &m);
    one_ = new ToolTabs;
    CreateWindowExW(WS_EX_CONTROLPARENT, MAKEINTATOM(cls), L"", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                    std::max(m.left, (m.left + m.right - w) / 2), std::max(m.top, (m.top + m.bottom - h) / 2), w, h, nullptr, nullptr,
                    GetModuleHandleW(nullptr), one_);
    ApplyTitleBar(one_->hwnd_);
    one_->tips_ = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0, 0, 0, one_->hwnd_, nullptr,
                                  GetModuleHandleW(nullptr), nullptr);
    SendMessageW(one_->tips_, TTM_SETMAXTIPWIDTH, 0, S(1000));  // for its two lines
    ApplyThemeTo(one_->tips_);
    return *one_;
}

int ToolTabs::Find(const ToolWindow* p) const {
    const auto i = std::find(pages_.begin(), pages_.end(), p);
    return i == pages_.end() ? -1 : (int)(i - pages_.begin());
}

void ToolTabs::Add(ToolWindow* p) {
    pages_.push_back(p);
    if (open_ < 0) Show(0);
    else Arrange();
    Raise(p, false);
}

void ToolTabs::Raise(ToolWindow* p, bool force) {
    const bool asked = !IsWindowEnabled(hwnd_);  // that question belongs to the tab that is open
    if (force || !asked) Show(Find(p));
    ShowWindow(hwnd_, IsIconic(hwnd_) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(asked ? GetLastActivePopup(hwnd_) : hwnd_);
}

void ToolTabs::Show(int i) {
    if (i < 0 || i >= (int)pages_.size() || i == open_) return;
    ToolWindow* old = Open();
    const bool active = GetActiveWindow() == hwnd_;
    if (old && active) old->KeepFocus();
    open_ = i;
    Arrange();
    SetWindowPos(pages_[i]->hwnd(), HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    if (active) pages_[i]->TakeFocus();
    if (old) ShowWindow(old->hwnd(), SW_HIDE);
    Changed(pages_[i]);
}

void ToolTabs::Close(ToolWindow* p) {
    if (Find(p) < 0 || !p->MayClose()) return;
    const int i = Find(p);  // the question may have taken a while
    if (i < 0) return;
    if (pages_.size() == 1) return (void)DestroyWindow(hwnd_);
    const bool shown = i == open_;
    pages_.erase(pages_.begin() + i);
    if (i < open_) --open_;
    if (shown) {
        open_ = -1;
        if (GetActiveWindow() == hwnd_) SetFocus(hwnd_);  // not left in what goes
        Show(std::min(i, (int)pages_.size() - 1));
    } else {
        Arrange();
    }
    DestroyWindow(p->hwnd());
}

void ToolTabs::CloseOthers(ToolWindow* p) {
    for (ToolWindow* q : std::vector<ToolWindow*>(pages_)) {
        if (q == p) continue;
        Close(q);
        if (Find(q) >= 0) return;  // the user wants to keep it
    }
    Show(Find(p));
}

bool ToolTabs::MayClose() {
    for (ToolWindow* p : std::vector<ToolWindow*>(pages_)) if (Find(p) >= 0 && !p->MayClose()) return false;
    return true;
}

void ToolTabs::Step(int by) {
    const int n = (int)pages_.size();
    if (n > 1) Show((open_ + by + n) % n);
}

void ToolTabs::Changed(ToolWindow* p) {
    if (Find(p) < 0) return;
    if (p == Open()) SetWindowTextW(hwnd_, (p->Title() + L" - HDir").c_str());
    Arrange();
}

void ToolTabs::Restyle(UINT oldDpi) {
    ApplyTitleBar(hwnd_);
    ApplyThemeTo(tips_);
    if (oldDpi != g.dpi) ScaleWindow(hwnd_, oldDpi);
    Arrange();
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
}

int ToolTabs::StripH() const { return pages_.size() < 2 ? 0 : S(5) + S(28) + 1; }

// Where the tabs are, and the comparison that is open below them. The others follow when they are opened.
void ToolTabs::Arrange() {
    if (IsIconic(hwnd_)) return;
    RECT c;
    GetClientRect(hwnd_, &c);
    rects_.clear();
    if (StripH()) {
        std::vector<int> wish;
        HDC dc = GetDC(hwnd_);
        for (ToolWindow* p : pages_) wish.push_back(std::clamp(S(9) + S(16) + S(6) + TextWidth(dc, p->TabText(), Classic() ? g.bold : g.font) + S(4) + S(25), S(80), S(280)));
        ReleaseDC(hwnd_, dc);
        int x = S(6);
        for (int w : TabWidths(wish, c.right - 2 * S(6), std::max(0, open_), S(100))) {
            rects_.push_back({x, S(5), x + w, StripH() - 1});
            x += w;
        }
    }
    Tips();
    if (ToolWindow* p = Open()) SetWindowPos(p->hwnd(), nullptr, 0, StripH(), c.right, std::max(0, (int)c.bottom - StripH()), SWP_NOZORDER | SWP_NOACTIVATE);
    const RECT strip{0, 0, c.right, StripH()};
    InvalidateRect(hwnd_, &strip, FALSE);
}

void ToolTabs::Tips() {
    TOOLINFOW ti{};
    ti.cbSize = sizeof ti;
    ti.hwnd = hwnd_;
    ti.uFlags = TTF_SUBCLASS;
    for (; tipped_; --tipped_) {
        ti.uId = tipped_;
        SendMessageW(tips_, TTM_DELTOOLW, 0, (LPARAM)&ti);
    }
    for (RECT r : rects_) {
        std::wstring text = pages_[tipped_]->TabTip();
        ti.uId = ++tipped_;
        ti.rect = r;
        ti.lpszText = text.data();
        SendMessageW(tips_, TTM_ADDTOOLW, 0, (LPARAM)&ti);
    }
}

int ToolTabs::TabAt(POINT p) const {
    for (size_t i = 0; i < rects_.size(); ++i) if (PtInRect(&rects_[i], p)) return (int)i;
    return -1;
}

RECT ToolTabs::CloseRect(int i) const {
    const RECT& r = rects_[i];
    if (i != open_ && r.right - r.left < S(80)) return {};
    const int s = S(20), y = (r.top + r.bottom - s) / 2;
    return {r.right - S(5) - s, y, r.right - S(5), y + s};
}

// As those of a panel, see Panel::PaintTabs; but here the page below has the colour of a window, so the strip is a little darker.
void ToolTabs::Paint() {
    Painter p(hwnd_);
    const Theme& t = g.th;
    const int bottom = StripH() - 1;
    const COLORREF back = Classic() ? t.window : Mix(t.window, t.text, t.dark ? 5 : 7);
    Fill(p.dc, p.rc, back);
    if (rects_.empty()) return;
    Fill(p.dc, {0, bottom, p.rc.right, bottom + 1}, Classic() ? RGB(255, 255, 255) : t.border);
    for (int i = 0; i < (int)rects_.size(); ++i) {
        const RECT r = rects_[i], x = CloseRect(i);
        const bool on = i == open_, hot = i == hot_;
        if (Classic()) {
            const RECT q{r.left, r.top + (on ? 0 : S(2)), r.right, r.bottom + (on ? 1 : 0)};
            Fill(p.dc, q, on ? t.accent : t.window);
            Bevel(p.dc, {q.left, q.top, q.right, q.bottom + (on ? S(4) : 0)}, true);
        } else if (g.style == Style::Lines) {
            Round(p.dc, {r.left, r.top, r.right + 1, r.bottom + (on ? S(8) : 1)}, on ? t.window : hot ? t.hover : back, t.border, on ? 0 : 4);
            if (on) Fill(p.dc, {r.left, r.top, r.right + 1, r.top + S(2)}, t.accent);
        } else if (on) Round(p.dc, {r.left, r.top, r.right, r.bottom + S(8)}, t.window, t.border, 6);  // its lower end is under the page
        else if (hot) Round(p.dc, {r.left + S(2), r.top + S(2), r.right - S(2), r.bottom - S(3)}, t.hover, t.hover);
        else if (i + 1 < (int)rects_.size() && i + 1 != open_ && i + 1 != hot_) Fill(p.dc, {r.right - 1, r.top + S(8), r.right, r.bottom - S(8)}, t.border);
        int left = r.left + S(9);
        const int px = S(16), end = x.right ? (int)x.left : (int)r.right - S(6);
        if (left + px <= r.right) DrawArt(p.dc, pages_[i]->TabArt(), left, (r.top + r.bottom - px) / 2, px);
        left += px + S(6);
        const COLORREF ink = Classic() && on ? RGB(255, 255, 255) : on ? t.text : t.dim;
        if (left + S(8) < end) Text(p.dc, pages_[i]->TabText(), {left, r.top, end, r.bottom}, ink, Classic() && on ? g.bold : g.font);
        if (!x.right) continue;
        if (hot && hotClose_) Round(p.dc, x, t.inactiveBg, t.inactiveBg);
        Text(p.dc, L"×", x, Classic() && on ? ink : hot && hotClose_ ? t.text : t.dim, g.font, DT_CENTER);
    }
}

// The open tab follows the mouse past the middle of its neighbours.
void ToolTabs::Drag(int x) {
    for (int step : {-1, 1})
        for (int to; (to = open_ + step) >= 0 && to < (int)pages_.size(); Arrange()) {
            const int mid = (rects_[to].left + rects_[to].right) / 2;
            if (step < 0 ? x >= mid : x <= mid) break;
            std::swap(pages_[open_], pages_[to]);
            open_ = to;
        }
}

void ToolTabs::Menu(int i) {
    if (i < 0) return;
    enum { CLOSE = 1, OTHERS };
    ToolWindow* p = pages_[i];
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, CLOSE, Keyed(Tr(L"Close the tab"), L"Ctrl+W").c_str());
    AppendMenuW(m, MF_STRING, OTHERS, Tr(L"Close the other tabs"));
    POINT at;
    GetCursorPos(&at);
    const int id = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, at.x, at.y, 0, hwnd_, nullptr);
    DestroyMenu(m);
    if (Find(p) < 0) return;
    if (id == CLOSE) Close(p);
    else if (id == OTHERS) CloseOthers(p);
}

LRESULT CALLBACK ToolTabs::Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCREATE) {
        auto* self = (ToolTabs*)((CREATESTRUCTW*)l)->lpCreateParams;
        self->hwnd_ = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)self);
    }
    auto* self = (ToolTabs*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (!self) return DefWindowProcW(h, m, w, l);
    if (m == WM_DESTROY) {  // the comparisons go next, by themselves
        one_ = nullptr;
        self->pages_.clear();
        self->rects_.clear();
        self->open_ = -1;
    }
    if (m == WM_NCDESTROY) {
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
        delete self;
        return DefWindowProcW(h, m, w, l);
    }
    return self->Handle(m, w, l);
}

LRESULT ToolTabs::Handle(UINT m, WPARAM w, LPARAM l) {
    const POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    switch (m) {
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: Paint(); return 0;
        case WM_SIZE: if (w != SIZE_MINIMIZED) Arrange(); return 0;
        case WM_GETMINMAXINFO: {
            SIZE s{};
            for (ToolWindow* p : pages_) s = {std::max(s.cx, p->least_.cx), std::max(s.cy, p->least_.cy)};
            ((MINMAXINFO*)l)->ptMinTrackSize = {S(s.cx), S(s.cy) + StripH()};
            return 0;
        }
        case WM_ACTIVATE:
            if (ToolWindow* p = Open()) LOWORD(w) == WA_INACTIVE ? p->KeepFocus() : p->TakeFocus();
            return 0;
        case WM_SETFOCUS: if (ToolWindow* p = Open()) p->TakeFocus(); return 0;
        // A list that hangs below a path field goes; the field does not see that the window moves.
        case WM_MOVE:
        case WM_NCLBUTTONDOWN: if (ToolWindow* p = Open()) SendMessageW(p->hwnd(), WM_MOVE, 0, 0); break;
        case WM_CLOSE: if (!CloseMenuFirst(hwnd_) && MayClose()) DestroyWindow(hwnd_); return 0;
        case WM_QUERYENDSESSION: return MayClose();
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
            if (const int i = TabAt(pt); i >= 0) {
                if (RECT x = CloseRect(i); PtInRect(&x, pt)) return Close(pages_[i]), 0;
                Show(i);
                drag_ = true;
                SetCapture(hwnd_);
            }
            return 0;
        case WM_LBUTTONUP: if (drag_) ReleaseCapture(); return 0;
        case WM_CAPTURECHANGED: drag_ = false; return 0;
        case WM_MBUTTONDOWN: if (const int i = TabAt(pt); i >= 0) Close(pages_[i]); return 0;
        case WM_RBUTTONUP: Menu(TabAt(pt)); return 0;
        case WM_MOUSEMOVE: {
            if (drag_) return Drag(pt.x), 0;
            const int i = TabAt(pt);
            const RECT x = i < 0 ? RECT{} : CloseRect(i);
            const bool close = PtInRect(&x, pt);
            if (i != hot_ || close != hotClose_) {
                hot_ = i;
                hotClose_ = close;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            TRACKMOUSEEVENT e{sizeof e, TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&e);
            return 0;
        }
        case WM_MOUSELEAVE: if (hot_ >= 0) { hot_ = -1; InvalidateRect(hwnd_, nullptr, FALSE); } return 0;
    }
    return DefWindowProcW(hwnd_, m, w, l);
}

}  // namespace ui
