#include <windows.h>
#include <commdlg.h>
#include <windowsx.h>

#include <algorithm>
#include <climits>
#include <map>
#include <memory>
#include <thread>

#include "core/path_util.h"
#include "core/text_diff.h"
#include "ui/shell.h"
#include "ui/scrollbars.h"
#include "ui/tool_window.h"
#include "ui/tools.h"
#include "ui/widgets.h"

namespace ui {
using namespace core;

namespace {

constexpr UINT WM_DIFFED = WM_APP + 1;
enum { D_LEFT = 100, D_RIGHT, D_PICK_L, D_PICK_R, D_GO, D_SWAP, D_PREV, D_NEXT, D_SPACE, D_CASE, D_ONLY };

struct Done { unsigned run; TextComparison c; int cells = 0; };

COLORREF Mix(COLORREF a, COLORREF b, int percent) {  // percent of b
    auto m = [&](int x, int y) { return x + (y - x) * percent / 100; };
    return RGB(m(GetRValue(a), GetRValue(b)), m(GetGValue(a), GetGValue(b)), m(GetBValue(a), GetBValue(b)));
}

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

// The two texts side by side, scrolled together.
class DiffView {
public:
    std::function<void()> onMove;    // the cursor is at another place
    std::function<void(bool)> onStep;  // F3: the next difference; true: the one before
    std::wstring empty;

    ~DiffView() { for (HFONT f : {mono_, wide_}) if (f) DeleteObject(f); }

    HWND Create(HWND parent) {
        static ATOM cls = [] {
            WNDCLASSW wc{};
            wc.lpfnWndProc = Proc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = L"HDirDiff";
            return RegisterClassW(&wc);
        }();
        CreateWindowExW(0, MAKEINTATOM(cls), L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 0, 0, parent,
                        nullptr, GetModuleHandleW(nullptr), this);
        AttachBars(hwnd_);
        ApplyThemeTo(hwnd_);
        Fonts();
        return hwnd_;
    }
    HWND hwnd() const { return hwnd_; }

    void Set(TextComparison c, int cells, DiffOptions o) {
        c_ = std::move(c);
        cells_ = cells;
        opt_ = o;
        Fold(only_, false);
    }
    const TextComparison& data() const { return c_; }

    // only: leave out the equal lines, but for three around each difference.
    void Fold(bool only, bool keep = true) {
        int row = keep && cursor_ < (int)shown_.size() ? shown_[cursor_] : -1;
        only_ = only;
        words_.clear();
        shown_.clear();
        blocks_.clear();
        const int n = (int)c_.rows.size(), kAround = 3;
        int hidden = 0;
        std::vector<char> show(n, !only);
        if (only)
            for (int i = 0, last = -1 - kAround; i < n; ++i) {
                if (!c_.rows[i].same) {
                    for (int k = std::max({0, i - kAround, last + 1}); k <= i; ++k) show[k] = 1;
                    last = i;
                } else if (last >= 0 && i - last <= kAround) show[i] = 1;
            }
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
        return true;
    }
    void First() {
        if (blocks_.empty()) return;
        cursor_ = anchor_ = blocks_[0].from;
        Aside();
        Reveal(true);
    }
    int top() const { return top_; }
    void Place(int cursor, int top) {
        cursor_ = anchor_ = std::clamp(cursor, 0, std::max(0, (int)shown_.size() - 1));
        ScrollTo(top);
        if (onMove) onMove();
    }
    int cursor() const { return cursor_; }
    void Redraw() { InvalidateRect(hwnd_, nullptr, FALSE); }
    void Restyle() { Fonts(); Bars(); Redraw(); }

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

    void Fonts() {
        if (dpi_ != g.dpi) {
            dpi_ = g.dpi;
            for (HFONT f : {mono_, wide_}) if (f) DeleteObject(f);
            mono_ = CreateFontW(-S(14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
            // Consolas has no Korean glyphs; what GDI would take instead is a tiny bitmap font.
            wide_ = CreateFontW(-S(14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Malgun Gothic");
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
        gutter_ = ((int)std::to_wstring(lines).size() + 3) * charW_;
    }

    RECT Client() const { RECT r; GetClientRect(hwnd_, &r); return r; }
    int MapW() const { return S(12); }
    int Half() const { return std::max(1, (int)(Client().right - MapW()) / 2); }
    int Visible() const { return std::max(1, (int)Client().bottom / rowH_); }
    int TextW() const { return std::max(1, Half() - gutter_ - S(6)); }

    void Bars() {
        top_ = std::clamp(top_, 0, std::max(0, (int)shown_.size() - Visible()));
        SCROLLINFO v{sizeof v, SIF_ALL | SIF_DISABLENOSCROLL, 0, std::max(0, (int)shown_.size() - 1), (UINT)Visible(), top_, 0};
        SetBar(hwnd_, SB_VERT, v);
        int all = cells_ * (charW_ + 1);
        left_ = std::clamp(left_, 0, std::max(0, all - TextW()));
        SCROLLINFO h{sizeof h, SIF_ALL | SIF_DISABLENOSCROLL, 0, std::max(0, all - 1), (UINT)TextW(), left_, 0};
        SetBar(hwnd_, SB_HORZ, h);
    }
    void ScrollTo(int top) { top_ = top; Bars(); Redraw(); }
    void ScrollSide(int left) { left_ = left; Bars(); Redraw(); }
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

    const std::pair<std::vector<Span>, std::vector<Span>>& WordsOf(int row) {
        auto it = words_.find(row);
        if (it != words_.end()) return it->second;
        if (words_.size() > 2000) words_.clear();
        auto& w = words_[row];
        DiffWords(c_.left.lines[c_.rows[row].left], c_.right.lines[c_.rows[row].right], opt_, w.first, w.second);
        return w;
    }

    void Line(HDC dc, const std::wstring& s, const std::vector<Span>* marks, COLORREF markBg, RECT r) {
        int save = SaveDC(dc);
        IntersectClipRect(dc, r.left, r.top, r.right, r.bottom);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, g.th.text);
        std::vector<int> at;
        std::wstring t = Expand(s, at);
        std::vector<char> on(t.size(), 0);
        if (marks) for (auto& m : *marks) std::fill(on.begin() + at[m.from], on.begin() + at[m.to], 1);
        int x = r.left - left_;
        for (size_t i = 0; i < t.size() && x < r.right;) {
            size_t j;
            SIZE z = Run(dc, t, i, j, &on);
            if (x + z.cx > r.left) {
                if (on[i]) Fill(dc, {x, r.top, x + z.cx, r.bottom}, markBg);
                TextOutW(dc, x, r.top + (rowH_ - z.cy) / 2, t.c_str() + i, (int)(j - i));
            }
            x += z.cx;
            i = j;
        }
        RestoreDC(dc, save);
    }

    void Paint() {
        Painter p(hwnd_);
        const Theme& t = g.th;
        Fill(p.dc, p.rc, t.surface);
        const int half = Half();
        if (shown_.empty()) {
            Text(p.dc, empty, {S(20), S(30), p.rc.right - S(20), S(60)}, t.dim, g.font, DT_CENTER);
            return;
        }
        const COLORREF red = t.dark ? RGB(255, 100, 110) : RGB(220, 50, 47), green = t.dark ? RGB(80, 200, 120) : RGB(30, 150, 70),
                       blue = t.accent;
        const bool focused = GetFocus() == hwnd_;
        const int a = std::min(anchor_, cursor_), b = std::max(anchor_, cursor_), here = current();
        for (int i = top_, y = 0; i < (int)shown_.size() && y < p.rc.bottom; ++i, y += rowH_) {
            if (shown_[i] < 0) {
                RECT r{0, y, half * 2, y + rowH_};
                Fill(p.dc, r, t.window);
                Text(p.dc, L"⋯  " + Tr(L"{0} equal {0:line|lines}", -shown_[i]) + L"  ⋯", r, i >= a && i <= b ? t.accent : t.dim, g.font, DT_CENTER);
                continue;
            }
            const DiffRow& d = c_.rows[shown_[i]];
            const bool both = d.left >= 0 && d.right >= 0;
            for (int side = 0; side < 2; ++side) {
                const int x = side * half, n = side ? d.right : d.left;
                RECT r{x, y, x + half, y + rowH_};
                COLORREF tone = both ? blue : side ? green : red;
                const bool sel = i >= a && i <= b && side == side_ && a != b;
                COLORREF bg = n < 0 ? t.window : d.same ? t.surface : Mix(t.surface, tone, t.dark ? 22 : 12);
                if (sel) bg = focused ? t.accentBg : t.inactiveBg;
                Fill(p.dc, r, bg);
                if (n < 0) continue;
                // The sign says the same as the colour.
                const wchar_t* sign = d.same ? L" " : both ? L"≠" : side ? L"+" : L"−";
                Text(p.dc, std::to_wstring(n + 1), {x, y, x + gutter_ - charW_ * 2 - S(3), y + rowH_}, i == cursor_ ? t.accent : t.dim, mono_, DT_RIGHT);
                Text(p.dc, sign, {x + gutter_ - charW_ * 2, y, x + gutter_, y + rowH_}, tone, wide_, DT_LEFT);
                const std::vector<Span>* marks = nullptr;
                if (!d.same && both) marks = side ? &WordsOf(shown_[i]).second : &WordsOf(shown_[i]).first;
                Line(p.dc, (side ? c_.right : c_.left).lines[n], marks, Mix(t.surface, blue, t.dark ? 55 : 35), {x + gutter_, y, x + half - S(4), y + rowH_});
            }
            if (i == cursor_) {
                Fill(p.dc, {0, y, half * 2, y + 1}, focused ? t.accent : t.border);
                Fill(p.dc, {0, y + rowH_ - 1, half * 2, y + rowH_}, focused ? t.accent : t.border);
            }
            if (here >= 0 && i >= blocks_[here].from && i < blocks_[here].to) Fill(p.dc, {0, y, S(3), y + rowH_}, t.accent);
        }
        Fill(p.dc, {half, 0, half + 1, p.rc.bottom}, t.border);
        // Where in the file the differences are
        RECT m{p.rc.right - MapW(), 0, p.rc.right, p.rc.bottom};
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
            case WM_KILLFOCUS: Redraw(); return 0;
            case WM_GETDLGCODE: return DLGC_WANTARROWS;
            case WM_LBUTTONDOWN: {
                SetFocus(hwnd_);
                int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
                if (shown_.empty()) return 0;
                SetCapture(hwnd_);
                onMap_ = x >= Client().right - MapW();
                if (!onMap_) {
                    side_ = x >= Half();
                    MoveTo(top_ + y / rowH_);
                    return 0;
                }
                [[fallthrough]];
            }
            case WM_MOUSEMOVE: {
                if (GetCapture() != hwnd_ || shown_.empty()) return 0;
                int y = GET_Y_LPARAM(l);
                if (onMap_) {
                    ScrollTo((int)((double)y / std::max(1, (int)Client().bottom) * (double)std::max<size_t>(shown_.size(), Visible())) - Visible() / 2);
                } else {
                    int i = std::clamp(top_ + (y < 0 ? -1 : y / rowH_), 0, (int)shown_.size() - 1);
                    if (i != cursor_) { cursor_ = i; Reveal(false); }
                }
                return 0;
            }
            case WM_LBUTTONUP: if (GetCapture() == hwnd_) ReleaseCapture(); return 0;
            case WM_SYSKEYDOWN:
                if (w != VK_UP && w != VK_DOWN) break;
                if (onStep) onStep(w == VK_UP);
                return 0;
            case WM_KEYDOWN: {
                bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
                switch (w) {
                    case VK_UP: MoveTo(cursor_ - 1); return 0;
                    case VK_DOWN: MoveTo(cursor_ + 1); return 0;
                    case VK_PRIOR: MoveTo(cursor_ - Visible() + 1); return 0;
                    case VK_NEXT: MoveTo(cursor_ + Visible() - 1); return 0;
                    case VK_HOME: MoveTo(0); return 0;
                    case VK_END: MoveTo((int)shown_.size() - 1); return 0;
                    case VK_LEFT: ScrollSide(left_ - charW_ * 8); return 0;
                    case VK_RIGHT: ScrollSide(left_ + charW_ * 8); return 0;
                    case VK_F3: if (onStep) onStep(shift); return 0;
                    case 'C': if (ctrl) Copy(); return 0;
                    case 'A':
                        if (!ctrl || shown_.empty()) return 0;
                        anchor_ = 0;
                        cursor_ = (int)shown_.size() - 1;
                        Redraw();
                        return 0;
                }
                break;
            }
            case WM_MOUSEWHEEL: {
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

    HWND hwnd_ = nullptr;
    HFONT mono_ = nullptr, wide_ = nullptr;
    UINT dpi_ = 0;
    int rowH_ = 16, charW_ = 8, gutter_ = 40, cells_ = 0;
    TextComparison c_;
    DiffOptions opt_;
    std::vector<int> shown_;    // rows; below 0: that many are left out
    std::vector<Span> blocks_;  // the differences, as ranges of shown_
    std::map<int, std::pair<std::vector<Span>, std::vector<Span>>> words_;
    bool only_ = false, onMap_ = false;
    int side_ = 0, cursor_ = 0, anchor_ = 0, top_ = 0, left_ = 0, wheel_ = 0;
};

class DiffWindow : public ToolWindow {
public:
    DiffWindow(const std::wstring& l, const std::wstring& r) : left_(l), right_(r) {
        Create(1160, 720);
        if (!l.empty() && !r.empty()) Compare();
        else Status(Tr(L"Choose the two files, then press 'Compare'."));
    }
    ~DiffWindow() override { if (stop_) *stop_ = true; }

private:
    HWND Body() const override { return view_.hwnd(); }
    std::wstring Title() const override {
        return shownL_.empty() && !running_ ? std::wstring(Tr(L"Compare text")) : LeafName(left_) + L" ↔ " + LeafName(right_);
    }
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
        pickR_ = Button(D_PICK_R, L"…");
        go_ = Button(D_GO, Mark(L"Compare"), true);
        prev_ = Button(D_PREV, Mark(L"Previous"));
        next_ = Button(D_NEXT, Mark(L"Next"));
        swap_ = Button(D_SWAP, Mark(L"Swap sides"));
        only_ = AddCheck(D_ONLY, Mark(L"Only differences"), false);
        space_ = AddCheck(D_SPACE, Mark(L"Ignore spaces"), false);
        case_ = AddCheck(D_CASE, Mark(L"Ignore case"), false);
        view_.onMove = [this] { Summary(); };
        view_.onStep = [this](bool back) { Step(back); };
        view_.Create(hwnd_);
    }

    void Layout(int w, int h) override {
        int x = S(14), y = S(12), right = w - S(14), bw = ButtonWidth(go_, 90, {Mark(L"Compare"), Mark(L"Stop")}), each = (right - x - bw - S(24)) / 2, e = S(26), dots = S(30);
        Place(leftE_, x, y, each - dots - S(4), e);
        Place(pickL_, x + each - dots, y, dots, e);
        Place(rightE_, x + each + S(12), y, each - dots - S(4), e);
        Place(pickR_, x + each + S(12) + each - dots, y, dots, e);
        Place(go_, right - bw, y - 1, bw, S(28));
        y += S(36);
        int pw = ButtonWidth(prev_, 86), nw = ButtonWidth(next_, 86), sw = ButtonWidth(swap_, 100);
        Place(prev_, x, y, pw, S(27));
        Place(next_, x + pw + S(6), y, nw, S(27));
        Place(swap_, right - sw, y, sw, S(27));
        int cx = x + pw + nw + S(24);
        if (cx + CheckW(only_) + CheckW(space_) + CheckW(case_) > right - sw) { cx = x; y += S(32); }  // a line of their own
        cx = PlaceCheck(only_, cx, y);
        cx = PlaceCheck(space_, cx, y);
        PlaceCheck(case_, cx, y);
        y += S(38);
        Place(view_.hwnd(), x, y, right - x, h - y - S(40));
        view_.Restyle();
    }

    void Command(int id) override {
        switch (id) {
            case IDCANCEL: running_ ? (void)(*stop_ = true) : (void)PostMessageW(hwnd_, WM_CLOSE, 0, 0); break;
            case D_GO: running_ ? (void)(*stop_ = true) : Compare(); break;
            case D_SPACE:
            case D_CASE: if (!shownL_.empty()) Compare(); break;
            case D_ONLY: view_.Fold(IsOn(only_)); break;
            case D_PREV: Step(true); break;
            case D_NEXT: Step(false); break;
            case D_PICK_L: Pick(leftE_); break;
            case D_PICK_R: Pick(rightE_); break;
            case D_SWAP: {
                std::wstring a = TextOf(leftE_), b = TextOf(rightE_);
                SetWindowTextW(leftE_, b.c_str());
                SetWindowTextW(rightE_, a.c_str());
                if (!a.empty() && !b.empty()) Compare();
                break;
            }
        }
    }

    void Pick(HWND edit) {
        std::wstring file(32768, L'\0'), dir = ParentPath(left_.empty() ? right_ : left_);
        OPENFILENAMEW o{};
        o.lStructSize = sizeof o;
        o.hwndOwner = hwnd_;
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
        if (l.empty() || r.empty()) return Status(Tr(L"Choose the two files to compare."), true);
        left_ = NormalizePath(l, ParentPath(left_));
        right_ = NormalizePath(r, ParentPath(right_));
        if (stop_) *stop_ = true;
        // The same files once more, after an edit or with other options: stay at the same place.
        again_ = SamePath(left_, shownL_) && SamePath(right_, shownR_);
        running_ = true;
        SetLabel(go_, Mark(L"Stop"));
        UpdateTitle();
        Status(Tr(L"Comparing…"));
        stop_ = std::make_shared<std::atomic<bool>>(false);
        opt_ = {IsOn(space_), IsOn(case_)};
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
        SetLabel(go_, Mark(L"Compare"));
        if (*stop_) return Status(Tr(L"Stopped"));
        const TextComparison& c = d->c;
        view_.empty = Explain(c);
        changed_ = onlyL_ = onlyR_ = 0;
        for (auto& q : c.rows) if (!q.same) ++(q.left < 0 ? onlyR_ : q.right < 0 ? onlyL_ : changed_);
        int cursor = view_.cursor(), top = view_.top();
        view_.Set(std::move(d->c), d->cells, opt_);
        shownL_ = left_;
        shownR_ = right_;
        if (again_) view_.Place(cursor, top);
        else view_.First();
        Summary();
        SetFocus(view_.hwnd());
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
        static const wchar_t* enc[] = {L"UTF-8", L"UTF-16 LE", L"UTF-16 BE", L"CP949"};
        std::wstring s;
        if (!some) {
            s = c.bytes == 1 ? Tr(L"The two files are exactly the same.")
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
        if (some) s += std::wstring(L"   ·   ") + Tr(L"F3: next, Shift+F3: previous, Ctrl+C: copy the selected lines");
        Status(s);
    }

    std::wstring left_, right_, shownL_, shownR_;
    HWND leftE_, rightE_, pickL_, pickR_, go_, prev_, next_, swap_;
    Check only_, space_, case_;
    DiffView view_;
    DiffOptions opt_;
    bool running_ = false, again_ = false;
    unsigned run_ = 0;
    int changed_ = 0, onlyL_ = 0, onlyR_ = 0;
    std::shared_ptr<std::atomic<bool>> stop_;
};

}  // namespace

void OpenTextCompare(const std::wstring& left, const std::wstring& right) { new DiffWindow(left, right); }

}  // namespace ui
