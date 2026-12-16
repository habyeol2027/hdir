#include "ui/palette.h"

#include <windowsx.h>

#include <algorithm>

#include "core/filter.h"
#include "ui/widgets.h"

namespace ui {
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
        SendMessageW(edit_, EM_SETCUEBANNER, TRUE, (LPARAM)L"명령, 파일, 즐겨찾기, 폴더 경로 — 초성도 됩니다 (ㄷㅅㅋ → 디스크 사용량)");
        ApplyThemeTo(edit_);
        SetWindowSubclass(edit_, EditProc, 1, (DWORD_PTR)this);
        Filter();
        ShowWindow(hwnd_, SW_SHOW);
        SetFocus(edit_);
        SendMessageW(g.main, WM_NCACTIVATE, TRUE, 0);  // the window behind should not look left
    }

private:
    static constexpr int kRows = 13;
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
            if (f.empty() ? i.whenTyped : !f.Match(i.title + L" " + i.group + L" " + i.find)) continue;
            bool starts = !f.empty() && i.title.size() >= q.size() && !_wcsnicmp(i.title.c_str(), q.c_str(), q.size());
            if (starts) shown_.push_back(i); else rest.push_back(i);
        }
        shown_.insert(shown_.end(), rest.begin(), rest.end());
        for (size_t i = own; i < exact.size(); ++i) shown_.push_back(exact[i]);
        cursor_ = top_ = 0;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void Move(int d) {
        int n = (int)shown_.size();
        if (!n) return;
        cursor_ = std::clamp(cursor_ + d, 0, n - 1);
        top_ = std::clamp(top_, cursor_ - kRows + 1, cursor_);
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void Run(int i) {
        if (i < 0 || i >= (int)shown_.size()) return;
        auto run = shown_[i].run;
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
        if (shown_.empty()) Text(p.dc, L"맞는 항목이 없습니다.", {S(16), EditH() + S(8), p.rc.right, EditH() + S(36)}, t.dim, g.font);
        for (int i = top_; i < (int)shown_.size() && i < top_ + kRows; ++i) {
            auto& x = shown_[i];
            RECT r{S(5), EditH() + S(3) + (i - top_) * RowH(), p.rc.right - S(5), 0};
            r.bottom = r.top + RowH();
            if (i == cursor_) Round(p.dc, r, t.accentBg, t.accentBg, 3);
            bool head = i == top_ || shown_[i - 1].group != x.group;
            if (head) Text(p.dc, x.group, {r.left + S(10), r.top, r.left + S(96), r.bottom}, t.dim, g.font);
            int right = r.right - S(10), left = r.left + S(100);
            int dw = x.detail.empty() ? 0 : std::min(TextWidth(p.dc, x.detail, g.font), (right - left) / 2);
            Text(p.dc, x.title, {left, r.top, right - dw - S(12), r.bottom}, t.text, g.font);
            if (dw) Text(p.dc, x.detail, {right - dw, r.top, right, r.bottom}, t.dim, g.font, DT_RIGHT);
        }
        if ((int)shown_.size() > kRows) {  // a thin position mark instead of a scroll bar
            int h = kRows * RowH(), n = (int)shown_.size(), y = EditH() + S(3) + MulDiv(h, top_, n);
            Fill(p.dc, {p.rc.right - S(4), y, p.rc.right - S(2), y + std::max(S(16), MulDiv(h, kRows, n))}, t.border);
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
                top_ = std::clamp(top_ - GET_WHEEL_DELTA_WPARAM(w) / WHEEL_DELTA * 3, 0, std::max(0, (int)shown_.size() - kRows));
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            case WM_LBUTTONDOWN: {
                int y = GET_Y_LPARAM(l) - EditH() - S(3);
                if (y >= 0) Run(top_ + y / RowH());
                return 0;
            }
            case WM_MOUSEMOVE: {
                POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                bool moved = last_.x != -1 && (pt.x != last_.x || pt.y != last_.y);  // not just because the list appeared below it
                last_ = pt;
                int y = pt.y - EditH() - S(3), i = top_ + y / RowH();
                if (moved && y >= 0 && i < (int)shown_.size() && i != cursor_) { cursor_ = i; InvalidateRect(hwnd_, nullptr, FALSE); }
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
    int cursor_ = 0, top_ = 0;
    POINT last_{-1, -1};
    bool closing_ = false;
};

}  // namespace

void OpenPalette(const RECT& anchor, std::vector<PaletteItem> items, std::function<std::vector<PaletteItem>(const std::wstring&)> dynamic) {
    (new Palette(std::move(items), std::move(dynamic)))->Create(anchor);  // deleted with its window
}

}  // namespace ui
