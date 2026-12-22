// What F1 opens: all the keys of the main window, or those of one tool window, at one glance.
#include <algorithm>
#include <utility>

#include "core/shortcuts.h"
#include "ui/tool_window.h"
#include "ui/tools.h"
#include "ui/widgets.h"

namespace ui {
using namespace core;

namespace {

// The groups in columns, painted; scrolled when the window is too low for them.
class Sheet {
public:
    const ShortcutSheet* sheet = nullptr;

    HWND Create(HWND parent) {
        static ATOM cls = [] {
            WNDCLASSW wc{};
            wc.lpfnWndProc = Proc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = L"HDirKeys";
            return RegisterClassW(&wc);
        }();
        hwnd_ = CreateWindowExW(0, MAKEINTATOM(cls), L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL, 0, 0, 0, 0, parent, nullptr,
                                GetModuleHandleW(nullptr), this);
        return hwnd_;
    }
    HWND hwnd() const { return hwnd_; }

    // The room all of it takes with the columns it asks for, in pixels.
    SIZE Wanted() {
        Measure();
        auto cols = Columns(sheet->columns);
        int h = 0;
        for (auto& c : cols) h = std::max(h, Height(c));
        int n = (int)cols.size();
        return {2 * Pad() + n * colW_ + (n - 1) * Gap(), 2 * Pad() + h};
    }

    void Update() {  // after a change of size, language or theme
        Measure();
        RECT c;
        GetClientRect(hwnd_, &c);
        RECT outer;  // with the scroll bar, which must not take a column away
        GetWindowRect(hwnd_, &outer);
        int n = std::clamp((int)(outer.right - outer.left - 2 * Pad() + Gap()) / (colW_ + Gap()), 1, sheet->columns);
        cols_ = Columns(n);
        content_ = 0;
        for (auto& col : cols_) content_ = std::max(content_, Height(col));
        content_ += 2 * Pad();
        SCROLLINFO si{};
        si.cbSize = sizeof si;
        si.fMask = SIF_RANGE | SIF_PAGE;
        si.nMax = content_ - 1;
        si.nPage = (UINT)c.bottom;
        ShowScrollBar(hwnd_, SB_VERT, content_ > c.bottom);
        SetScrollInfo(hwnd_, SB_VERT, &si, TRUE);
        ScrollTo(top_);
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

private:
    int Pad() const { return S(14); }
    int Gap() const { return S(28); }

    // The width of a column and the height of a row, for the language and the size of the text.
    void Measure() {
        HDC dc = GetDC(hwnd_);
        TEXTMETRICW tm{};
        HGDIOBJ old = SelectObject(dc, g.font);
        GetTextMetricsW(dc, &tm);
        SelectObject(dc, old);
        rowH_ = tm.tmHeight + S(6);
        colW_ = S(200);
        for (auto& grp : sheet->groups) {
            colW_ = std::max(colW_, TextWidth(dc, Tr(grp.title), g.bold));
            for (auto& l : grp.lines) colW_ = std::max(colW_, TextWidth(dc, Tr(l.title), g.font) + S(24) + TextWidth(dc, Tr(l.keys), g.font));
        }
        ReleaseDC(hwnd_, dc);
    }
    int GroupH(const ShortcutGroup& grp) const { return rowH_ + S(6) + (int)grp.lines.size() * rowH_; }
    int Height(const std::vector<int>& col) const {
        int h = 0;
        for (size_t i = 0; i < col.size(); ++i) h += (i ? S(14) : 0) + GroupH(sheet->groups[col[i]]);
        return h;
    }
    // Which groups go into each of n columns: where they belong when all the columns are there, else in their order,
    // a new column whenever the present one would grow past its share.
    std::vector<std::vector<int>> Columns(int n) const {
        const int count = (int)sheet->groups.size();
        std::vector<std::vector<int>> cols(n);
        if (n == sheet->columns) {
            for (int i = 0; i < count; ++i) cols[std::clamp(sheet->groups[i].column, 0, n - 1)].push_back(i);
            return cols;
        }
        int all = 0;
        for (auto& grp : sheet->groups) all += GroupH(grp);
        int c = 0, h = 0;
        for (int i = 0; i < count; ++i) {
            int gh = GroupH(sheet->groups[i]);
            if (h && c + 1 < n && h + gh / 2 > all / n) { ++c; h = 0; }
            cols[c].push_back(i);
            h += gh;
        }
        return cols;
    }

    void ScrollTo(int top) {
        RECT c;
        GetClientRect(hwnd_, &c);
        top = std::clamp(top, 0, std::max(0, content_ - (int)c.bottom));
        if (top == top_) return;
        top_ = top;
        SCROLLINFO si{};
        si.cbSize = sizeof si;
        si.fMask = SIF_POS;
        si.nPos = top_;
        SetScrollInfo(hwnd_, SB_VERT, &si, TRUE);
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void Paint() {
        Painter p(hwnd_);
        const Theme& t = g.th;
        Fill(p.dc, p.rc, t.surface);
        for (size_t c = 0; c < cols_.size(); ++c) {
            int x = Pad() + (int)c * (colW_ + Gap()), y = Pad() - top_;
            for (size_t k = 0; k < cols_[c].size(); ++k) {
                const ShortcutGroup& grp = sheet->groups[cols_[c][k]];
                if (k) y += S(14);
                Text(p.dc, Tr(grp.title), {x, y, x + colW_, y + rowH_}, t.accent, g.bold);
                y += rowH_ + S(2);
                Fill(p.dc, {x, y, x + colW_, y + std::max(1, S(1))}, t.border);
                y += S(4);
                for (auto& l : grp.lines) {
                    RECT r{x, y, x + colW_, y + rowH_};
                    Text(p.dc, Tr(l.keys), r, t.dim, g.font, DT_RIGHT);
                    r.right -= TextWidth(p.dc, Tr(l.keys), g.font) + S(16);
                    Text(p.dc, Tr(l.title), r, t.text, g.font);
                    y += rowH_;
                }
            }
        }
    }

    static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
        if (m == WM_NCCREATE) SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams);
        auto* self = (Sheet*)GetWindowLongPtrW(h, GWLP_USERDATA);
        if (!self) return DefWindowProcW(h, m, w, l);
        RECT c;
        GetClientRect(h, &c);
        switch (m) {
            case WM_ERASEBKGND: return 1;
            case WM_PAINT: self->Paint(); return 0;
            case WM_SIZE: self->Update(); return 0;
            case WM_GETDLGCODE: return DLGC_WANTARROWS;
            case WM_LBUTTONDOWN: SetFocus(h); return 0;
            case WM_MOUSEWHEEL: self->ScrollTo(self->top_ - GET_WHEEL_DELTA_WPARAM(w) * self->rowH_ * 3 / WHEEL_DELTA); return 0;
            case WM_VSCROLL: {
                SCROLLINFO si{};
                si.cbSize = sizeof si;
                si.fMask = SIF_TRACKPOS;
                GetScrollInfo(h, SB_VERT, &si);
                switch (LOWORD(w)) {
                    case SB_LINEUP: self->ScrollTo(self->top_ - self->rowH_); break;
                    case SB_LINEDOWN: self->ScrollTo(self->top_ + self->rowH_); break;
                    case SB_PAGEUP: self->ScrollTo(self->top_ - c.bottom); break;
                    case SB_PAGEDOWN: self->ScrollTo(self->top_ + c.bottom); break;
                    case SB_THUMBTRACK:
                    case SB_THUMBPOSITION: self->ScrollTo(si.nTrackPos); break;
                }
                return 0;
            }
            case WM_KEYDOWN:
                switch (w) {
                    case VK_UP: self->ScrollTo(self->top_ - self->rowH_); return 0;
                    case VK_DOWN: self->ScrollTo(self->top_ + self->rowH_); return 0;
                    case VK_PRIOR: self->ScrollTo(self->top_ - c.bottom); return 0;
                    case VK_NEXT: self->ScrollTo(self->top_ + c.bottom); return 0;
                    case VK_HOME: self->ScrollTo(0); return 0;
                    case VK_END: self->ScrollTo(self->content_); return 0;
                }
                break;
        }
        return DefWindowProcW(h, m, w, l);
    }

    HWND hwnd_ = nullptr;
    int rowH_ = 20, colW_ = 200, top_ = 0, content_ = 0;
    std::vector<std::vector<int>> cols_;
};

class ShortcutWindow;
std::vector<ShortcutWindow*>& Shown() {
    static std::vector<ShortcutWindow*> v;
    return v;
}

class ShortcutWindow : public ToolWindow {
public:
    ShortcutWindow(const ShortcutSheet& sheet, HWND owner) {
        sheet_.sheet = &sheet;
        least_ = {360, 260};
        Shown().push_back(this);
        Create(least_.cx, least_.cy);
        FitTo(owner);
    }
    ~ShortcutWindow() override { std::erase(Shown(), this); }
    const ShortcutSheet* sheet() const { return sheet_.sheet; }

private:
    std::wstring Title() const override {
        std::wstring s = Tr(L"Keyboard shortcuts");
        return sheet_.sheet->title.empty() ? s : s + L" - " + Tr(sheet_.sheet->title);
    }
    HWND Body() const override { return sheet_.hwnd(); }
    void Build() override {
        sheet_.Create(hwnd_);
        close_ = Button(IDOK, Mark(L"Close"), true);
        Status(Tr(L"F1 or Esc closes this window."));
    }
    void Relabel() override {
        Status(Tr(L"F1 or Esc closes this window."));
        sheet_.Update();
    }
    void Layout(int w, int h) override {
        int bw = ButtonWidth(close_, 90);
        Place(close_, w - S(14) - bw, h - S(36), bw, S(28));
        Place(sheet_.hwnd(), S(14), S(12), w - S(28), h - S(12) - S(48));
    }
    void Command(int id) override {
        if (id == IDOK || id == IDCANCEL) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
    }
    bool FunctionKey(WPARAM key) override {
        if (key != VK_F1) return false;
        PostMessageW(hwnd_, WM_CLOSE, 0, 0);
        return true;
    }

    // As large as all of it wants, within the screen, over the middle of the window it belongs to.
    void FitTo(HWND owner) {
        SIZE in = sheet_.Wanted();
        RECT r{0, 0, in.cx + S(28) + S(4), in.cy + S(12) + S(48) + S(4)};  // and the frame around the sheet
        AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, WS_EX_CONTROLPARENT, g.dpi);
        MONITORINFO mi{};
        mi.cbSize = sizeof mi;
        GetMonitorInfoW(MonitorFromWindow(owner ? owner : g.main, MONITOR_DEFAULTTONEAREST), &mi);
        const RECT& work = mi.rcWork;
        int w = std::min<int>(r.right - r.left, (work.right - work.left) * 95 / 100), h = std::min<int>(r.bottom - r.top, (work.bottom - work.top) * 95 / 100);
        w = std::max(w, S(least_.cx));
        h = std::max(h, S(least_.cy));
        RECT o;
        GetWindowRect(owner ? owner : g.main, &o);
        int x = std::clamp((int)(o.left + o.right - w) / 2, (int)work.left, (int)work.right - w);
        int y = std::clamp((int)(o.top + o.bottom - h) / 2, (int)work.top, (int)work.bottom - h);
        SetWindowPos(hwnd_, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    }

    Sheet sheet_;
    HWND close_ = nullptr;
};

}  // namespace

void OpenShortcuts(const ShortcutSheet& sheet, HWND owner) {
    for (ShortcutWindow* w : Shown())
        if (w->sheet() == &sheet) return w->Front();
    new ShortcutWindow(sheet, owner);
}

}  // namespace ui
