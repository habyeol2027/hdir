#include "ui/tool_window.h"

#include <windowsx.h>

#include <algorithm>
#include <cstring>

#include "core/columns.h"
#include "core/icon_art.h"
#include "ui/scrollbars.h"
#include "ui/tools.h"
#include "ui/tool_tabs.h"
#include "ui/widgets.h"

namespace ui {
using core::Msg, core::Tr;

// ---- Grid ----

HWND Grid::Create(HWND parent) {
    static ATOM cls = [] {
        WNDCLASSW wc{};
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = Proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"HDirGrid";
        return RegisterClassW(&wc);
    }();
    CreateWindowExW(0, MAKEINTATOM(cls), L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPCHILDREN, 0, 0, 0, 0, parent, nullptr,
                    GetModuleHandleW(nullptr), this);
    AttachBars(hwnd_);
    if (halves) {  // windows that are nothing but a scroll bar
        static ATOM strip = [] {
            WNDCLASSW wc{};
            wc.lpfnWndProc = BarProc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = L"HDirGridBar";
            return RegisterClassW(&wc);
        }();
        for (HWND& b : bars_) {
            b = CreateWindowExW(0, MAKEINTATOM(strip), L"", WS_CHILD, 0, 0, 0, 0, hwnd_, nullptr, GetModuleHandleW(nullptr), nullptr);
            AttachBars(b);
        }
    }
    ApplyThemeTo(hwnd_);
    return hwnd_;
}

LRESULT CALLBACK Grid::BarProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m != WM_HSCROLL) return DefWindowProcW(h, m, w, l);
    auto* self = (Grid*)GetWindowLongPtrW(GetParent(h), GWLP_USERDATA);
    if (!self) return 0;
    const int half = h == self->bars_[1];
    SCROLLINFO s{sizeof s, SIF_ALL, 0, 0, 0, 0, 0};
    GetBar(h, SB_HORZ, s);
    switch (LOWORD(w)) {
        case SB_LINELEFT: self->SideBy(half, -S(40)); break;
        case SB_LINERIGHT: self->SideBy(half, S(40)); break;
        case SB_PAGELEFT: self->SideBy(half, -(int)s.nPage); break;
        case SB_PAGERIGHT: self->SideBy(half, (int)s.nPage); break;
        case SB_THUMBTRACK: self->SideBy(half, s.nTrackPos - self->side_[half]); break;
    }
    return 0;
}

int Grid::Bottom() const {
    RECT r;
    GetClientRect(hwnd_, &r);
    for (HWND b : bars_) if (b && (GetWindowLongPtrW(b, GWL_STYLE) & WS_VISIBLE)) return r.bottom - S(14);
    return r.bottom;
}

// Each half scrolls by itself, with its bar below it, when its columns are wider than it is.
void Grid::ScrollHalves() {
    RECT r;
    GetClientRect(hwnd_, &r);
    for (int k = 0; k < 2; ++k) {
        const RECT part = Part(k ? halves : 0);
        const Spans x = Edges(r.right);
        const int all = (k ? x.r.back() : x.r[halves - 2]) - (k ? x.l[halves] : x.l[0]), page = std::max(1L, part.right - part.left);
        side_[k] = std::clamp(side_[k], 0, std::max(0, all - page));
        SetBar(bars_[k], SB_HORZ, {sizeof(SCROLLINFO), SIF_RANGE | SIF_PAGE | SIF_POS, 0, std::max(0, all - 1), (UINT)page, side_[k], 0});
        const RECT to{part.left, r.bottom - S(14), part.right, r.bottom};
        RECT now;
        GetWindowRect(bars_[k], &now);
        MapWindowPoints(nullptr, hwnd_, (POINT*)&now, 2);
        if (!EqualRect(&now, &to)) MoveWindow(bars_[k], to.left, to.top, to.right - to.left, to.bottom - to.top, TRUE);
        ShowWindow(bars_[k], all > page ? SW_SHOWNA : SW_HIDE);
    }
}

void Grid::SideBy(int half, int dx) {
    if (!halves) return ScrollSide(left_ + dx);
    side_[half] += dx;
    ScrollTo(top_);
}

int Grid::Visible() const {
    return std::max(1, (Bottom() - HeadH()) / RowH());
}

void Grid::SetRows(int n, bool keep) {
    rows_ = n;
    if (!keep) cursor_ = top_ = anchor_ = 0;
    cursor_ = std::clamp(cursor_, 0, std::max(0, n - 1));
    anchor_ = std::clamp(anchor_, 0, std::max(0, n - 1));
    ScrollTo(top_);
}

void Grid::ScrollTo(int t) {
    if (halves) ScrollHalves();  // first: they take room from the rows
    top_ = std::clamp(t, 0, std::max(0, rows_ - Visible()));
    SCROLLINFO s{sizeof s, SIF_ALL, 0, std::max(0, rows_ - 1), (UINT)Visible(), top_, 0};
    SetBar(hwnd_, SB_VERT, s);
    if (sizable && !halves) ScrollSide(left_);
    Redraw();
}

void Grid::ScrollSide(int left) {
    RECT r;
    GetClientRect(hwnd_, &r);
    const int all = Edges(r.right).r.back() + left_;
    left_ = std::clamp(left, 0, std::max(0, all - (int)r.right));
    SCROLLINFO h{sizeof h, SIF_RANGE | SIF_PAGE | SIF_POS, 0, std::max(0, all - 1), (UINT)std::max(1L, r.right), left_, 0};
    SetBar(hwnd_, SB_HORZ, h);
    Redraw();
}

bool Grid::HasLine(int c) const {
    return sizable && !columns[c].off && (!halves || c != halves - 1);
}

std::wstring Grid::HeadText(int c) const {
    return Tr(columns[c].title) + std::wstring(c != sorted ? L"" : sortedDown ? L" \u2193" : L" \u2191");
}

int Grid::HeadLine(int px, int y) const {
    if (!sizable || y < 0 || y >= HeadH()) return -1;
    RECT r;
    GetClientRect(hwnd_, &r);
    auto x = Edges(r.right);
    for (int c = (int)columns.size() - 1; c >= 0; --c)  // the last first: a column made very narrow leaves its end reachable
        if (HasLine(c) && std::abs(px - (x.r[c] - HeadGap())) <= S(4) && (!halves || (px >= Part(c).left && px < Part(c).right))) return c;
    return -1;
}

void Grid::SetWidth(int col, int width) {
    using W = core::ColumnWidths;
    widths.resize(columns.size());
    widths[col] = width ? std::clamp(width, !col || (halves && col == halves) ? W::kMinName : W::kMin, W::kMaxWidth) : 0;
    ScrollTo(top_);
}

// As wide as what is in it in the rows in sight, as one long text among very many would make it useless (in halves, in all
// rows, as in the panels), and at least as its title; the usual width when there is nothing.
void Grid::Fit(int col) {
    HDC dc = GetDC(hwnd_);
    HGDIOBJ old = SelectObject(dc, g.font);
    auto width = [&](const std::wstring& s) {
        SIZE z{};
        GetTextExtentPoint32W(dc, s.c_str(), (int)s.size(), &z);
        return (int)z.cx;
    };
    int most = 0, tw = 16, th = 16;
    if (g.icons) ImageList_GetIconSize(g.icons, &tw, &th);
    for (int r = halves ? 0 : top_; r < (halves ? rows_ : std::min(rows_, top_ + Visible() + 1)); ++r) {
        const std::wstring s = text(r, col);
        if (s.empty()) continue;
        const Lead a = lead ? lead(r, col) : Lead{};
        most = std::max(most, width(s) + (a.icon < 0 ? 0 : a.depth * S(16) + S(16) + tw + S(6)));
    }
    const int title = width(Tr(columns[col].title) + std::wstring(sorted < 0 ? L"" : L" \u2191"));
    SelectObject(dc, old);
    ReleaseDC(hwnd_, dc);
    int iw = 0, ih = 0;
    if (!col && icon && g.icons) { ImageList_GetIconSize(g.icons, &iw, &ih); iw += S(6); }
    SetWidth(col, most ? MulDiv(std::max(most + iw, title) + S(8) + S(6), 96, (int)g.dpi) + 1 : 0);
}

void Grid::MoveTo(int r) {
    if (!rows_) return;
    cursor_ = std::clamp(r, 0, rows_ - 1);
    ScrollTo(std::clamp(top_, cursor_ - Visible() + 1, cursor_));
}

std::vector<int> Grid::Selected() const {
    std::vector<int> v;
    for (int i = 0; marked && i < rows_; ++i)
        if (marked(i)) v.push_back(i);
    if (v.empty() && rows_) v.push_back(cursor_);
    return v;
}

bool Grid::AnyMarked() const {
    for (int i = 0; marked && i < rows_; ++i)
        if (marked(i)) return true;
    return false;
}

void Grid::DragTo(POINT p) {
    const int y = p.y;
    RECT c;
    GetClientRect(hwnd_, &c);
    const bool above = y < HeadH(), below = y >= Bottom();
    if (above || below) SetTimer(hwnd_, 1, 60, nullptr);
    else KillTimer(hwnd_, 1);
    if (band_) {
        const POINT to{p.x, y - HeadH() + top_ * RowH()};
        if (band_ == 1 && std::abs(to.x - bandFrom_.x) + std::abs(to.y - bandFrom_.y) < S(4)) return;
        band_ = 2;
        if (above || below) ScrollTo(top_ + (below ? 1 : -1));
        bandTo_ = {p.x, y - HeadH() + top_ * RowH()};
        const int h = RowH(), lo = std::min(bandFrom_.y, bandTo_.y), hi = std::max(bandFrom_.y, bandTo_.y);
        const int first = std::max(0, lo / h), last = std::min(rows_ - 1, hi / h);
        if (lo >= rows_ * h || first > last) MarkRange(0, -1);
        else {
            MarkRange(first, last);
            anchor_ = bandFrom_.y < bandTo_.y ? first : last;
            cursor_ = anchor_ == first ? last : first;
        }
        if (onMarks) onMarks();
        Redraw();
        return;
    }
    int r = above ? cursor_ - 1 : below ? cursor_ + 1 : top_ + (y - HeadH()) / RowH();
    r = std::clamp(r, 0, rows_ - 1);
    if (!rows_ || r == cursor_) return;
    MarkRange(std::min(anchor_, r), std::max(anchor_, r));
    MoveTo(r);
    if (onMarks) onMarks();
    Redraw();
}

void Grid::MarkRange(int from, int to) {
    for (int i = 0; i < rows_; ++i) mark(i, i >= from && i <= to);
    Redraw();
    if (onMarks) onMarks();
}

void Grid::Step(int r) {
    MoveTo(r);
    if (mark && GetKeyState(VK_SHIFT) < 0) MarkRange(std::min(anchor_, cursor_), std::max(anchor_, cursor_));
    else anchor_ = cursor_;
}

Grid::Spans Grid::Edges(int width) const {
    std::vector<int> own;
    HDC dc = GetDC(hwnd_);
    for (auto& c : columns) {
        const size_t i = own.size();
        const int set = i < widths.size() ? S(widths[i]) : 0;
        own.push_back(c.off ? 0 : set ? set : c.width ? std::max(S(c.width), TextWidth(dc, Tr(c.title) + std::wstring(sorted < 0 || c.title.empty() ? L"" : L" \u2191"), g.font) + S(18)) : 0);
    }
    ReleaseDC(hwnd_, dc);
    Spans s;
    // The columns from first to before last, from x on; those without a width share what is left of the room.
    auto put = [&](int first, int last, int x, int room, int least) {
        int fixed = 0, flex = 0;
        for (int i = first; i < last; ++i) { fixed += own[i]; flex += !own[i] && !columns[i].off; }
        for (int i = first; i < last; ++i) {
            s.l.push_back(x);
            x += own[i] || columns[i].off ? own[i] : std::max(least, (room - fixed) / std::max(1, flex));
            s.r.push_back(x);
        }
    };
    const int n = (int)columns.size();
    if (!halves) put(0, n, -left_, width, S(sizable ? 120 : 60));
    else {
        const int mid = halves - 1, at = (width - own[mid]) / 2, right = at + own[mid];
        put(0, mid, -side_[0], at, S(core::ColumnWidths::kReadable));
        put(mid, halves, at, own[mid], 0);
        put(halves, n, right - side_[1], width - right, S(core::ColumnWidths::kReadable));
    }
    return s;
}

RECT Grid::Part(int c) const {
    RECT r;
    GetClientRect(hwnd_, &r);
    if (!halves) return r;
    const Spans x = Edges(r.right);
    const int mid = halves - 1;
    if (c < mid) r.right = x.l[mid];
    else if (c == mid) { r.left = x.l[mid]; r.right = x.r[mid]; }
    else r.left = x.r[mid];
    return r;
}

int Grid::ColAt(int px) const {
    RECT c;
    GetClientRect(hwnd_, &c);
    const Spans x = Edges(c.right);
    int first = 0, last = (int)columns.size() - 1;
    if (halves) {
        const int mid = halves - 1;
        if (px < x.l[mid]) last = mid - 1;
        else if (px < x.r[mid]) return mid;
        else first = halves;
    }
    while (last > first && x.l[last] > px) --last;
    return last;
}

void Grid::Paint() {
    Painter p(hwnd_);
    const Theme& t = g.th;
    Fill(p.dc, p.rc, t.surface);
    auto x = Edges(p.rc.right);
    auto cell = [&](int c, int y, int h) {
        return RECT{x.l[c] + S(8), y, x.r[c] - S(6), y + h};
    };
    std::vector<RECT> parts;
    for (size_t c = 0; c < columns.size(); ++c) parts.push_back(Part((int)c));
    struct Within {  // draws in the half of a column only
        HDC dc;
        int saved = 0;
        Within(HDC d, bool on, const RECT& r) : dc(d) { if (on) { saved = SaveDC(dc); IntersectClipRect(dc, r.left, r.top, r.right, r.bottom); } }
        ~Within() { if (saved) RestoreDC(dc, saved); }
    };
    for (size_t c = 0; c < columns.size(); ++c) if (Within in(p.dc, halves, parts[c]); !columns[c].off) Text(p.dc, HeadText((int)c), cell((int)c, 0, HeadH()), (int)c == sorted ? t.text : t.dim, g.font, columns[c].align);
    Fill(p.dc, {0, HeadH() - 1, p.rc.right, HeadH()}, t.border);
    for (size_t c = 0; c < columns.size() && sizable; ++c)
        if (const int at = x.r[c] - HeadGap(); HasLine((int)c) && at >= parts[c].left && at < parts[c].right) Fill(p.dc, {at, S(5), at + std::max(1, S(1)), HeadH() - S(5)}, t.border);
    if (!rows_) Text(p.dc, problem.empty() ? Tr(empty) : problem, {0, HeadH() + S(30), p.rc.right, HeadH() + S(60)}, t.dim, g.font, DT_CENTER);
    bool focused = GetFocus() == hwnd_;
    int y = HeadH();
    for (int r = top_; r < rows_ && y < p.rc.bottom; ++r, y += RowH()) {
        bool on = marked && marked(r);
        COLORREF bg = on ? SelBack(focused) : t.surface;
        bool white = !back && (mark ? on : r == cursor_) && Classic() && focused;  // on dark blue
        RECT line{S(2), y, p.rc.right - S(2), y + RowH()};
        if (mark && !back && r == cursor_ && Classic()) {
            Fill(p.dc, line, bg);
            if (focused) DrawFocusRect(p.dc, &line);
        } else if (mark && !back && r == cursor_) Round(p.dc, line, bg, focused ? t.accent : t.border, 3);
        else if (back) for (size_t c = 0; c < columns.size(); ++c) {
            const bool last = c + 1 == columns.size() || (halves && (int)c >= halves - 2 && (int)c < halves);  // the rest of its half too
            const RECT q{std::max((LONG)x.l[c], parts[c].left), y, last ? parts[c].right : std::min((LONG)x.r[c], parts[c].right), y + RowH()};
            if (q.right > q.left) Fill(p.dc, q, back(r, (int)c));
        }
        else if (mark ? on : r == cursor_) Fill(p.dc, {0, y, p.rc.right, y + RowH()}, SelBack(focused));
        if (mark && on && !back) SelBar(p.dc, line, focused);
        for (size_t c = 0; c < columns.size(); ++c) {
            if (columns[c].off) continue;
            Within in(p.dc, halves, parts[c]);
            RECT q = cell((int)c, y, RowH());
            if (!c && icon && g.icons) {
                int iw = 16, ih = 16;
                ImageList_GetIconSize(g.icons, &iw, &ih);
                ImageList_Draw(g.icons, icon(r), p.dc, q.left, y + (RowH() - ih) / 2, ILD_TRANSPARENT);
                q.left += iw + S(6);
            }
            if (Lead a = lead ? lead(r, (int)c) : Lead{}; a.icon >= 0 && g.icons) {
                q.left += a.depth * S(16);
                int save = SaveDC(p.dc);
                IntersectClipRect(p.dc, x.l[c], y, x.r[c], y + RowH());  // deep in a narrow column
                if (a.fold) Text(p.dc, a.fold > 0 ? L"\xE70D" : L"\xE76C", {q.left - S(4), y, q.left + S(14), y + RowH()}, t.dim, g.caption, DT_CENTER);
                q.left += S(16);
                int iw = 16, ih = 16;
                ImageList_GetIconSize(g.icons, &iw, &ih);
                ImageList_Draw(g.icons, a.icon, p.dc, q.left, y + (RowH() - ih) / 2, ILD_TRANSPARENT);
                RestoreDC(p.dc, save);
                q.left += iw + S(6);
            }
            if (double v = c == 1 && bar ? bar(r) : -1; v >= 0) {
                int w = q.right - q.left - S(48), m = S(8);
                RECT b{q.left, y + m, q.left + w, y + RowH() - m};
                Fill(p.dc, b, t.border);
                b.right = b.left + (int)(w * std::min(v, 1.0));
                Fill(p.dc, b, t.accent);
                wchar_t s[16];
                swprintf(s, 16, L"%.1f%%", v * 100);
                Text(p.dc, s, {q.left + w, y, q.right, y + RowH()}, t.dim, g.font, DT_RIGHT);
                continue;
            }
            COLORREF ink = white ? RGB(255, 255, 255) : color ? color(r, (int)c) : c ? t.dim : t.text;
            if (int a = sign ? sign(r, (int)c) : 0) DrawSign(p.dc, q, (Sign)(a - 1), ink);
            else Text(p.dc, text(r, (int)c), q, ink, g.font, columns[c].align);
        }
        if (back && r == cursor_)
            for (int at : {y, y + RowH() - 1}) Fill(p.dc, {0, at, p.rc.right, at + 1}, focused ? t.accent : t.border);
    }
    for (size_t c = 0; c < columns.size() && rows_; ++c) if (const int at = halves ? parts[c].left : x.l[c]; columns[c].rule) Fill(p.dc, {at, 0, at + 1, p.rc.bottom}, t.border);
    if (band_ == 2) {
        const int shift = HeadH() - top_ * RowH();
        RECT b{std::min(bandFrom_.x, bandTo_.x), std::min(bandFrom_.y, bandTo_.y) + shift, std::max(bandFrom_.x, bandTo_.x) + 1, std::max(bandFrom_.y, bandTo_.y) + shift + 1};
        b.top = std::max(b.top, (LONG)HeadH() - 10);
        b.bottom = std::min(b.bottom, p.rc.bottom + 10);
        int saved = SaveDC(p.dc);
        IntersectClipRect(p.dc, 0, HeadH(), p.rc.right, p.rc.bottom);
        DrawBand(p.dc, b);
        RestoreDC(p.dc, saved);
    }
}

LRESULT CALLBACK Grid::Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCREATE) {
        auto* self = (Grid*)((CREATESTRUCTW*)l)->lpCreateParams;
        self->hwnd_ = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)self);
    }
    auto* self = (Grid*)GetWindowLongPtrW(h, GWLP_USERDATA);
    return self ? self->Handle(m, w, l) : DefWindowProcW(h, m, w, l);
}

LRESULT Grid::Handle(UINT m, WPARAM w, LPARAM l) {
    if (m == WM_RBUTTONDBLCLK) m = WM_RBUTTONDOWN;
    auto wheelX = [&] {
        POINT q{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        ScreenToClient(hwnd_, &q);
        return (int)q.x;
    };
    switch (m) {
        case WM_PAINT: Paint(); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_SIZE: ScrollTo(top_); return 0;
        case WM_SETFOCUS:
        case WM_KILLFOCUS: Redraw(); return 0;
        case WM_GETDLGCODE: {
            auto* k = (MSG*)l;
            return DLGC_WANTARROWS | (k && k->message == WM_KEYDOWN && k->wParam == VK_RETURN ? DLGC_WANTMESSAGE : 0);
        }
        case WM_RBUTTONDOWN:
            if (!onMenu && !onRight) break;
            [[fallthrough]];
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK: {
            SetFocus(hwnd_);
            RECT c;
            GetClientRect(hwnd_, &c);
            auto x = Edges(c.right);
            const int px = GET_X_LPARAM(l), y = GET_Y_LPARAM(l), col = ColAt(px);
            if (int line = HeadLine(px, y); line >= 0 && m != WM_RBUTTONDOWN) {
                if (m == WM_LBUTTONDBLCLK) {
                    Fit(line);
                    if (onWidths) onWidths();
                    return 0;
                }
                sizing_ = line;
                sizeX_ = px;
                sized_ = false;
                sizedFrom_.clear();
                for (int c = 0; c < (int)columns.size(); ++c) {
                    const bool other = halves && (c == halves - 1 || (c >= halves) != (line >= halves));  // stays as it is
                    sizedFrom_.push_back(columns[c].off || other ? (c < (int)widths.size() ? widths[c] : 0) : MulDiv(x.r[c] - x.l[c], 96, (int)g.dpi));
                }
                SetCapture(hwnd_);
                return 0;
            }
            if (sizable && y < HeadH() && px >= x.r[col]) return 0;  // after the last column
            if (y < HeadH()) { if (onHead && m != WM_RBUTTONDOWN) onHead(col); return 0; }
            int r = top_ + (y - HeadH()) / RowH();
            if (r >= rows_) {
                if (onPress) onPress(-1, col, w, m == WM_RBUTTONDOWN);
                if (mark && AnyMarked()) {
                    MarkRange(0, -1);
                    if (onMarks) onMarks();
                }
                if (onBlank && m != WM_RBUTTONDOWN) onBlank(col);
                if (drag && mark && m == WM_LBUTTONDOWN && !(w & (MK_SHIFT | MK_CONTROL))) {
                    band_ = 1;
                    bandFrom_ = bandTo_ = {px, y - HeadH() + top_ * RowH()};
                    dragging_ = true;
                    SetCapture(hwnd_);
                }
                return 0;
            }
            bool fold = false;
            if (Lead a = lead ? lead(r, col) : Lead{}; a.fold && a.icon >= 0) {  // where Paint draws the arrow
                int left = x.l[col] + S(8), iw = 16, ih = 16;
                if (!col && icon && g.icons) { ImageList_GetIconSize(g.icons, &iw, &ih); left += iw + S(6); }
                left += a.depth * S(16);
                fold = px >= left - S(6) && px < left + S(14);
            }
            if (fold && onPress && AnyMarked() && m != WM_RBUTTONDOWN) {  // what is marked stays so
                onFold_ = true;
                if (onClick) onClick(r, col);
                return 0;
            }
            const bool alone = mark && onPress && onPress(r, col, w, m == WM_RBUTTONDOWN);
            if (mark) {
                if (alone && (w & MK_SHIFT)) anchor_ = r;
                if (w & MK_SHIFT) MarkRange(std::min(anchor_, r), std::max(anchor_, r));
                else if (w & MK_CONTROL) {
                    // Click, then Ctrl+click: both end up marked, as in the file list.
                    if (cursor_ != r && !alone && !AnyMarked()) mark(cursor_, true);
                    if (m != WM_RBUTTONDOWN || !marked(r)) mark(r, !marked(r));  // Ctrl may still be down for the menu
                    anchor_ = r;
                    if (onMarks) onMarks();
                } else {
                    if (AnyMarked() && (m != WM_RBUTTONDOWN || !marked(r))) MarkRange(0, -1);
                    anchor_ = r;
                }
            }
            MoveTo(r);
            if (m == WM_RBUTTONDOWN) {
                if (onRight) onRight(r, col);
                return 0;
            }
            twice_ = m == WM_LBUTTONDBLCLK;
            onFold_ = fold;
            if (onClick) onClick(r, col);
            if (m == WM_LBUTTONDBLCLK && onOpen) onOpen(r);
            if (drag && mark && m == WM_LBUTTONDOWN && !(w & (MK_SHIFT | MK_CONTROL)) && !onFold_) {
                pressRow_ = r;
                pressCol_ = col;
                dragging_ = true;
                SetCapture(hwnd_);
            }
            return 0;
        }
        case WM_SETCURSOR: {
            POINT q;
            GetCursorPos(&q);
            ScreenToClient(hwnd_, &q);
            if (LOWORD(l) != HTCLIENT || HeadLine(q.x, q.y) < 0) break;
            SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
            return TRUE;
        }
        case WM_MOUSEMOVE:
            if (sizing_ >= 0) {
                // Only that column changes; those after it keep their widths and move along.
                if (int dx = MulDiv(GET_X_LPARAM(l) - sizeX_, 96, (int)g.dpi); dx || sized_) {
                    sized_ = true;
                    widths = sizedFrom_;
                    SetWidth(sizing_, std::max(1, sizedFrom_[sizing_] + dx));
                }
                return 0;
            }
            if (dragging_) DragTo({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
            return 0;
        case WM_TIMER: {  // while the pointer is held above or below the rows: on, a row at a time
            if (w != 1 || !dragging_) break;
            POINT q;
            GetCursorPos(&q);
            ScreenToClient(hwnd_, &q);
            DragTo(q);
            return 0;
        }
        case WM_LBUTTONUP: {
            const bool click = dragging_ && !band_ && !AnyMarked();  // a drag over other rows has marked some, even when it came back
            if (dragging_ || sizing_ >= 0) ReleaseCapture();
            if (!click || !onRelease) return 0;
            RECT c;
            GetClientRect(hwnd_, &c);
            const auto x = Edges(c.right);
            const POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            if (p.y < HeadH() || p.y >= c.bottom || p.x < x.l[pressCol_] || p.x >= x.r[pressCol_]) return 0;
            if (const int r = top_ + (p.y - HeadH()) / RowH(); r == pressRow_ && r < rows_) onRelease(r, pressCol_);
            return 0;
        }
        case WM_CAPTURECHANGED:
            if (sizing_ >= 0 && sized_ && onWidths) onWidths();
            sizing_ = -1;
            dragging_ = false;
            KillTimer(hwnd_, 1);
            if (band_) { band_ = 0; Redraw(); }
            return 0;
        case WM_CONTEXTMENU: {
            if (POINT q{GET_X_LPARAM(l), GET_Y_LPARAM(l)}; sizable && l != -1 && ScreenToClient(hwnd_, &q) && q.y >= 0 && q.y < HeadH()) {
                HMENU menu = CreatePopupMenu();
                for (size_t c = 0; c < columns.size(); ++c)
                    if (columns[c].optional) AppendMenuW(menu, MF_STRING | (columns[c].off ? 0 : MF_CHECKED), 10 + c, Tr(columns[c].title));
                if (GetMenuItemCount(menu) > 0) AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(menu, MF_STRING, 1, Tr(L"Usual column widths"));
                int id = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, GET_X_LPARAM(l), GET_Y_LPARAM(l), 0, hwnd_, nullptr);
                DestroyMenu(menu);
                if (id >= 10) columns[id - 10].off = !columns[id - 10].off;
                else if (id == 1 && halves) {  // of the half that was clicked
                    widths.resize(columns.size());
                    for (int c = 0; c < (int)columns.size(); ++c) if ((c >= halves) == HalfAt(q.x)) widths[c] = 0;
                } else if (id == 1) widths.clear();
                else return 0;
                ScrollTo(top_);
                if (onWidths) onWidths();
                return 0;
            }
            if (!onMenu || !rows_) break;
            POINT q{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            if (l == -1) {  // from the keyboard: at the cursor row
                MoveTo(cursor_);
                q = {S(40), HeadH() + (cursor_ - top_ + 1) * RowH()};
                ClientToScreen(hwnd_, &q);
            } else {
                POINT c = q;
                ScreenToClient(hwnd_, &c);
                if (c.y < HeadH() || top_ + (c.y - HeadH()) / RowH() >= rows_) return 0;
            }
            onMenu(q);
            return 0;
        }
        case WM_KEYDOWN:
            if (rows_ && onKey && onKey(cursor_, w)) return 0;
            switch (w) {
                case VK_UP: Step(cursor_ - 1); return 0;
                case VK_DOWN: Step(cursor_ + 1); return 0;
                case VK_PRIOR: Step(cursor_ - Visible() + 1); return 0;
                case VK_NEXT: Step(cursor_ + Visible() - 1); return 0;
                case VK_HOME: Step(0); return 0;
                case VK_END: Step(rows_ - 1); return 0;
                case VK_RETURN: onFold_ = false; if (rows_ && onOpen) onOpen(cursor_); return 0;
                case VK_INSERT:
                case VK_SPACE:
                    if (!mark || !rows_) break;
                    mark(cursor_, !marked(cursor_));
                    if (onMarks) onMarks();
                    MoveTo(cursor_ + (w == VK_INSERT));
                    anchor_ = cursor_;
                    return 0;
                case 'A':
                    if (!mark || GetKeyState(VK_CONTROL) >= 0) break;
                    MarkRange(0, rows_ - 1);
                    return 0;
            }
            break;
        case WM_HSCROLL: {
            SCROLLINFO s{sizeof s, SIF_ALL, 0, 0, 0, 0, 0};
            GetBar(hwnd_, SB_HORZ, s);
            switch (LOWORD(w)) {
                case SB_LINELEFT: ScrollSide(left_ - S(40)); break;
                case SB_LINERIGHT: ScrollSide(left_ + S(40)); break;
                case SB_PAGELEFT: ScrollSide(left_ - (int)s.nPage); break;
                case SB_PAGERIGHT: ScrollSide(left_ + (int)s.nPage); break;
                case SB_THUMBTRACK: ScrollSide(s.nTrackPos); break;
            }
            return 0;
        }
        case WM_MOUSEHWHEEL:
            if (!sizable) break;
            SideBy(HalfAt(wheelX()), MulDiv(GET_WHEEL_DELTA_WPARAM(w), S(80), WHEEL_DELTA));
            return 0;
        case WM_MOUSEWHEEL: {
            if (sizable && (w & MK_SHIFT)) { SideBy(HalfAt(wheelX()), -MulDiv(GET_WHEEL_DELTA_WPARAM(w), S(80), WHEEL_DELTA)); return 0; }
            wheel_ += GET_WHEEL_DELTA_WPARAM(w) * 3;
            int n = wheel_ / WHEEL_DELTA;
            wheel_ -= n * WHEEL_DELTA;
            if (n) ScrollTo(top_ - n);
            return 0;
        }
        case WM_VSCROLL: {
            SCROLLINFO s{sizeof s, SIF_ALL, 0, 0, 0, 0, 0};
            GetBar(hwnd_, SB_VERT, s);
            switch (LOWORD(w)) {
                case SB_LINEUP: ScrollTo(top_ - 1); break;
                case SB_LINEDOWN: ScrollTo(top_ + 1); break;
                case SB_PAGEUP: ScrollTo(top_ - Visible()); break;
                case SB_PAGEDOWN: ScrollTo(top_ + Visible()); break;
                case SB_THUMBTRACK: ScrollTo(s.nTrackPos); break;
            }
            return 0;
        }
    }
    return DefWindowProcW(hwnd_, m, w, l);
}

// ---- Tool window ----

static std::vector<HWND>& Open() {
    static std::vector<HWND> v;
    return v;
}

bool ToolWindow::Translate(MSG* m) {
    for (HWND h : Open())
        if (m->hwnd == h || IsChild(h, m->hwnd)) {
            if (m->message == WM_KEYDOWN && m->wParam == VK_TAB && GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) >= 0 &&
                ((ToolWindow*)GetWindowLongPtrW(h, GWLP_USERDATA))->tab_) {
                if (ToolTabs* t = ToolTabs::Now()) t->Step(GetKeyState(VK_SHIFT) < 0 ? -1 : 1);
                return true;
            }
            if (m->message == WM_KEYDOWN && GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_SHIFT) >= 0 && GetKeyState(VK_MENU) >= 0 &&
                ((ToolWindow*)GetWindowLongPtrW(h, GWLP_USERDATA))->Shortcut(m->wParam)) return true;
            if (m->message == WM_KEYDOWN && GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_SHIFT) < 0 && GetKeyState(VK_MENU) >= 0 &&
                ((ToolWindow*)GetWindowLongPtrW(h, GWLP_USERDATA))->ShiftShortcut(m->wParam)) return true;
            if (m->message == WM_KEYDOWN && m->wParam == VK_F1 && GetKeyState(VK_CONTROL) >= 0 && GetKeyState(VK_MENU) >= 0 && GetKeyState(VK_SHIFT) >= 0)
                if (auto* sheet = ((ToolWindow*)GetWindowLongPtrW(h, GWLP_USERDATA))->Shortcuts()) {
                    OpenShortcuts(*sheet, h);
                    return true;
                }
            if (m->message == WM_KEYDOWN && m->wParam >= VK_F1 && m->wParam <= VK_F24 && GetKeyState(VK_CONTROL) >= 0 && GetKeyState(VK_MENU) >= 0 &&
                ((ToolWindow*)GetWindowLongPtrW(h, GWLP_USERDATA))->FunctionKey(m->wParam)) return true;
            return IsDialogMessageW(h, m) != 0;
        }
    return false;
}

static void SetEditMargins(HWND h) { SendMessageW(h, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(S(4), S(4))); }

void ToolWindow::RestyleAll(UINT oldDpi) {
    if (ToolTabs* t = ToolTabs::Now()) t->Restyle(oldDpi);
    for (HWND h : Open()) {
        const bool tab = ((ToolWindow*)GetWindowLongPtrW(h, GWLP_USERDATA))->tab_;
        if (!tab) ApplyTitleBar(h);
        if (HWND tips = ((ToolWindow*)GetWindowLongPtrW(h, GWLP_USERDATA))->tips_) ApplyThemeTo(tips);
        EnumChildWindows(h, [](HWND c, LPARAM) { ApplyThemeTo(c); return TRUE; }, 0);
        if (oldDpi != g.dpi) {
            EnumChildWindows(h, [](HWND c, LPARAM) {
                SendMessageW(c, WM_SETFONT, (WPARAM)g.font, 0);
                if (SendMessageW(c, WM_GETDLGCODE, 0, 0) & DLGC_HASSETSEL) SetEditMargins(c);
                return TRUE;
            }, 0);
            if (!tab) ScaleWindow(h, oldDpi);
            for (auto& i : ((ToolWindow*)GetWindowLongPtrW(h, GWLP_USERDATA))->icons_) ((ToolWindow*)GetWindowLongPtrW(h, GWLP_USERDATA))->PutIcon(i);
            RECT c;
            GetClientRect(h, &c);
            if (!IsIconic(h)) ((ToolWindow*)GetWindowLongPtrW(h, GWLP_USERDATA))->Layout(c.right, c.bottom);
        }
        RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME);
    }
}

bool ToolWindow::MayCloseAll() {
    for (HWND h : std::vector<HWND>(Open()))
        if (!((ToolWindow*)GetWindowLongPtrW(h, GWLP_USERDATA))->MayClose()) return false;
    return true;
}

void ToolWindow::RelabelAll() {
    for (HWND h : Open()) {
        auto* w = (ToolWindow*)GetWindowLongPtrW(h, GWLP_USERDATA);
        for (auto& x : w->words_) w->Put(x);
        for (auto& x : w->tipTexts_) w->PutTip(x);
        w->UpdateTitle();
        w->Relabel();
        RECT c;
        GetClientRect(h, &c);
        if (!IsIconic(h)) w->Layout(c.right, c.bottom);
        RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    }
}

void ToolWindow::UpdateTitle() {
    SetWindowTextW(hwnd_, (Title() + L" - HDir").c_str());
    if (ToolTabs* t = ToolTabs::Now(); t && tab_) t->Changed(this);
}
void ToolWindow::KeepFocus() {
    if (HWND f = GetFocus(); f && IsChild(hwnd_, f)) focus_ = f;
}
void ToolWindow::TakeFocus() {
    if (built_) SetFocus(focus_ && IsWindowEnabled(focus_) ? focus_ : Body());
}
void ToolWindow::Focus(HWND h) {
    if (tab_ && !IsWindowVisible(hwnd_)) focus_ = h;
    else SetFocus(h);
}

void ToolWindow::Create(int w, int h) {
    static ATOM cls = [] {
        WNDCLASSW wc{};
        wc.lpfnWndProc = Proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1));  // res/hdir.rc
        wc.lpszClassName = L"HDirTool";
        return RegisterClassW(&wc);
    }();
    RECT m;
    GetWindowRect(g.main, &m);
    int W = S(w), H = S(h);
    tab_ = TabArt() != nullptr;
    if (tab_) {
        ToolTabs& tabs = ToolTabs::Get(W, H);
        GetClientRect(tabs.hwnd(), &m);
        CreateWindowExW(WS_EX_CONTROLPARENT, MAKEINTATOM(cls), L"", WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, m.right, m.bottom, tabs.hwnd(), nullptr,
                        GetModuleHandleW(nullptr), this);
    } else CreateWindowExW(WS_EX_CONTROLPARENT, MAKEINTATOM(cls), L"", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                    std::max(m.left, (m.left + m.right - W) / 2), std::max(m.top, (m.top + m.bottom - H) / 2), W, H, nullptr, nullptr,
                    GetModuleHandleW(nullptr), this);
    UpdateTitle();
    if (!tab_) ApplyTitleBar(hwnd_);
    Open().push_back(hwnd_);
    Build();
    built_ = true;
    RECT c;
    GetClientRect(hwnd_, &c);
    Layout(c.right, c.bottom);
    if (tab_) return ToolTabs::Get(W, H).Add(this);
    ShowWindow(hwnd_, SW_SHOW);
    SetForegroundWindow(hwnd_);
    SetFocus(focus_ ? focus_ : Body());
}

void ToolWindow::Front() {
    if (tab_) return ToolTabs::Now() ? ToolTabs::Now()->Raise(this, true) : (void)0;
    if (IsIconic(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
    SetForegroundWindow(hwnd_);
}

HWND ToolWindow::Add(const wchar_t* cls, const std::wstring& text, DWORD style, int id) {
    HWND k = CreateWindowExW(0, cls, text.c_str(), WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, hwnd_, (HMENU)(INT_PTR)id,
                             GetModuleHandleW(nullptr), nullptr);
    SendMessageW(k, WM_SETFONT, (WPARAM)g.font, 0);
    ApplyThemeTo(k);
    return k;
}
void ToolWindow::Put(const Wording& w) {
    if (w.cue) SendMessageW(w.h, EM_SETCUEBANNER, TRUE, (LPARAM)Tr(w.text));
    else SetWindowTextW(w.h, (std::wstring(Tr(w.text)) + w.after).c_str());
}
void ToolWindow::SetLabel(HWND h, Msg text, const wchar_t* after) {
    std::erase_if(words_, [&](auto& x) { return x.h == h; });
    words_.push_back({h, text, after, false});
    Put(words_.back());
}
void ToolWindow::SetTip(HWND h, Msg text) {
    if (!tips_) {
        tips_ = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0, 0, 0, hwnd_, nullptr,
                                GetModuleHandleW(nullptr), nullptr);
        ApplyThemeTo(tips_);
    }
    tipTexts_.push_back({h, text});
    PutTip(tipTexts_.back());
}
void ToolWindow::PutTip(const Tip& t) {
    TOOLINFOW ti{};
    ti.cbSize = sizeof ti;
    ti.uFlags = TTF_SUBCLASS | TTF_IDISHWND;
    ti.hwnd = hwnd_;
    ti.uId = (UINT_PTR)t.h;
    SendMessageW(tips_, TTM_DELTOOLW, 0, (LPARAM)&ti);
    ti.lpszText = const_cast<wchar_t*>((const wchar_t*)Tr(t.text));
    SendMessageW(tips_, TTM_ADDTOOLW, 0, (LPARAM)&ti);
}
int ToolWindow::LabelW(HWND h, int least) {
    HDC dc = GetDC(h);
    int w = TextWidth(dc, TextOf(h), g.font) + S(8);
    ReleaseDC(h, dc);
    return std::max(S(least), w);
}
int ToolWindow::ButtonWidth(HWND h, int least, const std::vector<Msg>& others, const wchar_t* after) {
    HDC dc = GetDC(h);
    int w = TextWidth(dc, TextOf(h), g.font);
    for (Msg m : others) w = std::max(w, TextWidth(dc, std::wstring(Tr(m)) + after, g.font));
    ReleaseDC(h, dc);
    // With an icon: the icon and the text together in the middle, as the button is no wider than they are.
    if (BUTTON_IMAGELIST bl{}; SendMessageW(h, BCM_GETIMAGELIST, 0, (LPARAM)&bl) && bl.himl) return w + S(8) + S(16) + S(4) + S(14);
    return std::max(S(least), w + S(24));
}

HWND ToolWindow::Label(Msg t) {
    HWND h = Add(L"STATIC", L"", SS_NOPREFIX | SS_CENTERIMAGE | SS_ENDELLIPSIS, -1);
    if (!t.empty()) SetLabel(h, t);
    return h;
}
HWND ToolWindow::Edit(int id, const std::wstring& t, Msg cue) {
    HWND h = Add(L"EDIT", t, WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, id);
    SetEditMargins(h);
    if (!cue.empty()) {
        words_.push_back({h, cue, L"", true});
        Put(words_.back());
    }
    if (!focus_) focus_ = h;
    return h;
}
namespace {
constexpr DWORD_PTR kFresh = 1, kPressed = 2;  // it has just got the keyboard; the first click since then is under way
LRESULT CALLBACK PathProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR state) {
    auto set = [&](DWORD_PTR s) { SetWindowSubclass(h, PathProc, id, s); };
    switch (m) {
        case WM_SETFOCUS: set(kFresh); break;
        case WM_KEYDOWN: set(0); break;  // being edited: a click is for the caret
        case WM_LBUTTONDOWN: {
            const bool fresh = GetFocus() != h || (state & kFresh);
            const LRESULT r = DefSubclassProc(h, m, w, l);  // takes the keyboard
            set(fresh && !(w & MK_SHIFT) ? kPressed : 0);
            return r;
        }
        case WM_LBUTTONUP: {
            const LRESULT r = DefSubclassProc(h, m, w, l);
            DWORD from = 0, to = 0;
            SendMessageW(h, EM_GETSEL, (WPARAM)&from, (LPARAM)&to);
            if ((state & kPressed) && from == to) SendMessageW(h, EM_SETSEL, 0, -1);  // else a drag has selected a part
            set(0);
            return r;
        }
        case WM_NCDESTROY: RemoveWindowSubclass(h, PathProc, id); break;
    }
    return DefSubclassProc(h, m, w, l);
}
}  // namespace
void ToolWindow::SelectOnClick(HWND edit) { SetWindowSubclass(edit, PathProc, 1, 0); }

ToolWindow::~ToolWindow() {
    for (auto& i : icons_) if (i.list) ImageList_Destroy(i.list);
}
void ToolWindow::ButtonIcon(HWND button, const wchar_t* art) {
    for (auto& i : icons_)
        if (i.h == button) {
            if (i.art != art) { i.art = art; PutIcon(i); }
            return;
        }
    icons_.push_back({button, art, nullptr});
    SetWindowLongPtrW(button, GWL_STYLE, GetWindowLongPtrW(button, GWL_STYLE) | BS_LEFT);  // the text right after the icon
    PutIcon(icons_.back());
}
void ToolWindow::PutIcon(Icon& i) {  // again at another scale
    const int px = S(16);
    auto pixels = core::DrawIcon(i.art, px);
    if (pixels.empty()) return;
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), px, -px, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    void* bits = nullptr;
    HBITMAP b = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!b) return;
    memcpy(bits, pixels.data(), pixels.size() * 4);
    HIMAGELIST list = ImageList_Create(px, px, ILC_COLOR32, 1, 0);
    ImageList_Add(list, b, nullptr);
    DeleteObject(b);
    BUTTON_IMAGELIST bl{list, {S(8), 0, S(4), 0}, BUTTON_IMAGELIST_ALIGN_LEFT};
    SendMessageW(i.h, BCM_SETIMAGELIST, 0, (LPARAM)&bl);
    if (i.list) ImageList_Destroy(i.list);
    i.list = list;
}
namespace {
struct TileState { std::wstring art; bool toggle = false, on = false, hover = false, down = false; };
TileState* StateOf(HWND h) { return (TileState*)GetWindowLongPtrW(h, GWLP_USERDATA); }

LRESULT CALLBACK TileProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    TileState* s = StateOf(h);
    switch (m) {
        case WM_NCCREATE: SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams); break;
        case WM_NCDESTROY: delete s; SetWindowLongPtrW(h, GWLP_USERDATA, 0); break;
        case WM_ERASEBKGND: return 1;
        case WM_SETTEXT:
        case WM_ENABLE: {
            LRESULT r = DefWindowProcW(h, m, w, l);
            InvalidateRect(h, nullptr, FALSE);
            return r;
        }
        case WM_MOUSEMOVE:
            if (!s->hover) {
                s->hover = true;
                TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0};
                TrackMouseEvent(&t);
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        case WM_MOUSELEAVE: s->hover = false; InvalidateRect(h, nullptr, FALSE); return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK: s->down = true; SetCapture(h); InvalidateRect(h, nullptr, FALSE); return 0;
        case WM_LBUTTONUP: {
            if (!s->down) return 0;
            s->down = false;
            ReleaseCapture();
            RECT c;
            GetClientRect(h, &c);
            POINT p{(short)LOWORD(l), (short)HIWORD(l)};
            InvalidateRect(h, nullptr, FALSE);
            if (!PtInRect(&c, p) || !IsWindowEnabled(h)) return 0;
            if (s->toggle) s->on = !s->on;
            SendMessageW(GetParent(h), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(h), BN_CLICKED), (LPARAM)h);
            return 0;
        }
        case WM_CAPTURECHANGED: if (s->down) { s->down = false; InvalidateRect(h, nullptr, FALSE); } return 0;
        case WM_PAINT: {
            Painter p(h);
            const Theme& t = g.th;
            const bool on = IsWindowEnabled(h);
            Fill(p.dc, p.rc, t.window);
            COLORREF fill = t.window, line = t.window;
            if (s->on) { fill = Mix(t.window, t.accent, t.dark ? 30 : 16); line = Mix(t.window, t.accent, t.dark ? 60 : 45); }
            if (on && (s->hover || s->down)) {
                fill = Mix(fill, t.text, s->down ? 16 : 8);
                if (!s->on) line = t.border;
            }
            if (fill != t.window || line != t.window) Round(p.dc, p.rc, fill, line, S(4));
            const int px = S(24), top = S(6);
            DrawArt(p.dc, s->art, (p.rc.right - px) / 2, top, px, on);
            std::wstring text(GetWindowTextLengthW(h) + 1, L'\0');
            text.resize(GetWindowTextW(h, text.data(), (int)text.size()));
            Text(p.dc, text, {S(4), top + px + S(2), p.rc.right - S(4), p.rc.bottom - S(4)}, on ? t.text : t.dim, g.font, DT_CENTER);
            return 0;
        }
    }
    return DefWindowProcW(h, m, w, l);
}
}  // namespace

void ToolWindow::Raise() {
    if (tab_) return ToolTabs::Now() ? ToolTabs::Now()->Raise(this, false) : (void)0;
    if (IsIconic(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
    SetForegroundWindow(hwnd_);
}

HWND ToolWindow::Tile(int id, Msg text, const wchar_t* art, bool toggle) {
    static ATOM cls = [] {
        WNDCLASSW wc{};
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = TileProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"HDirTile";
        return RegisterClassW(&wc);
    }();
    HWND h = CreateWindowExW(0, MAKEINTATOM(cls), L"", WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd_, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr),
                             new TileState{art, toggle});
    SetLabel(h, text);
    return h;
}
bool ToolWindow::TileOn(HWND tile) { return StateOf(tile)->on; }
void ToolWindow::SetTileOn(HWND tile, bool on) {
    if (StateOf(tile)->on == on) return;
    StateOf(tile)->on = on;
    InvalidateRect(tile, nullptr, FALSE);
}
void ToolWindow::SetTileArt(HWND tile, const wchar_t* art) {
    if (StateOf(tile)->art == art) return;
    StateOf(tile)->art = art;
    InvalidateRect(tile, nullptr, FALSE);
}
int ToolWindow::TileWidth(HWND tile, const std::vector<Msg>& others) {
    HDC dc = GetDC(tile);
    int w = TextWidth(dc, TextOf(tile), g.font);
    for (Msg m : others) w = std::max(w, TextWidth(dc, Tr(m), g.font));
    ReleaseDC(tile, dc);
    return std::max(S(56), w + S(20));
}
int ToolWindow::TileHeight() { return S(52); }

HWND ToolWindow::Button(int id, Msg t, bool main) {
    if (main) defId_ = id;
    HWND h = Add(L"BUTTON", L"", WS_TABSTOP | (main ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON), id);
    if (!t.empty()) SetLabel(h, t);
    return h;
}
ToolWindow::Check ToolWindow::AddCheck(int id, Msg t, bool on) {
    Check c;
    c.box = Add(L"BUTTON", L"", WS_TABSTOP | BS_AUTOCHECKBOX, id);
    SendMessageW(c.box, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
    c.label = Add(L"STATIC", L"", SS_NOPREFIX | SS_NOTIFY | SS_CENTERIMAGE, id + 1000);  // its own text would stay black in the dark theme
    SetLabel(c.label, t);
    return c;
}
// Moves a control and has it drawn again: a moved button whose size stays the same would otherwise only be copied, with
// whatever was drawn around it in the old place.
static void MoveDrawn(HWND h, int x, int y, int w, int hgt) {
    SetWindowPos(h, nullptr, x, y, w, hgt, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
}
void ToolWindow::Place(HWND h, int x, int y, int w, int hgt) {
    if (GetDlgCtrlID(h) > 0 && (SendMessageW(h, WM_GETDLGCODE, 0, 0) & DLGC_HASSETSEL)) {  // an edit writes at its top: fit it to the text
        y += S(2);
        hgt -= S(4);
    }
    MoveDrawn(h, x, y, w, hgt);
}
int ToolWindow::CheckW(const Check& c) {
    HDC dc = GetDC(c.label);
    int w = TextWidth(dc, TextOf(c.label), g.font);
    ReleaseDC(c.label, dc);
    return S(20) + w + S(4) + S(12);
}
int ToolWindow::PlaceCheck(const Check& c, int x, int y) {
    int w = CheckW(c);
    MoveDrawn(c.box, x, y, S(18), S(26));
    MoveDrawn(c.label, x + S(20), y, w - S(20) - S(12), S(26));
    return x + w;
}

std::wstring ToolWindow::TextOf(HWND h) {
    std::wstring s(GetWindowTextLengthW(h), L'\0');
    GetWindowTextW(h, s.data(), (int)s.size() + 1);
    return s;
}
int ToolWindow::NumberOf(HWND h, int fallback) {
    std::wstring s = TextOf(h);
    wchar_t* e;
    long v = wcstol(s.c_str(), &e, 10);
    return s.empty() || *e ? fallback : (int)std::clamp(v, -1000000000l, 1000000000l);
}

int ToolWindow::PopupUnder(HWND b, const std::vector<Msg>& items, int current) {
    std::vector<std::wstring> v;
    for (Msg m : items) v.push_back(Tr(m));
    return PopupUnder(b, v, current);
}
int ToolWindow::PopupUnder(HWND b, const std::vector<std::wstring>& items, int current) {
    HMENU m = CreatePopupMenu();
    for (size_t i = 0; i < items.size(); ++i) AppendMenuW(m, MF_STRING | ((int)i == current ? MF_CHECKED : 0), i + 1, items[i].c_str());
    RECT r;
    GetClientRect(b, &r);
    int id = ButtonMenu(m, hwnd_, b, r);
    DestroyMenu(m);
    return id - 1;
}

void ToolWindow::Status(const std::wstring& s, bool problem) {
    if (s == status_ && problem == problem_) return;
    status_ = s;
    problem_ = problem;
    RECT c;
    GetClientRect(hwnd_, &c);
    c.top = c.bottom - S(40);
    InvalidateRect(hwnd_, &c, FALSE);
}

std::wstring ToolWindow::Date(const FILETIME& f) {
    if (!f.dwLowDateTime && !f.dwHighDateTime) return L"";
    SYSTEMTIME u{}, t{};
    FileTimeToSystemTime(&f, &u);
    SystemTimeToTzSpecificLocalTime(nullptr, &u, &t);
    wchar_t b[32];
    swprintf(b, 32, L"%04d-%02d-%02d %02d:%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute);
    return b;
}

LRESULT CALLBACK ToolWindow::Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCREATE) {
        auto* self = (ToolWindow*)((CREATESTRUCTW*)l)->lpCreateParams;
        self->hwnd_ = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)self);
    }
    auto* self = (ToolWindow*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (!self) return DefWindowProcW(h, m, w, l);
    if (m == WM_NCDESTROY) {
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
        auto& v = Open();
        v.erase(std::remove(v.begin(), v.end(), h), v.end());
        delete self;
        return DefWindowProcW(h, m, w, l);
    }
    return self->Handle(m, w, l);
}

LRESULT ToolWindow::Handle(UINT m, WPARAM w, LPARAM l) {
    const Theme& t = g.th;
    switch (m) {
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            Painter p(hwnd_);
            Fill(p.dc, p.rc, t.window);
            Text(p.dc, status_, {Margin(), p.rc.bottom - S(32), p.rc.right - Margin(), p.rc.bottom - S(6)},
                 problem_ ? (t.dark ? RGB(255, 153, 164) : RGB(196, 43, 28)) : t.dim, g.font);
            RECT r;
            GetWindowRect(Body(), &r);
            MapWindowPoints(nullptr, hwnd_, (POINT*)&r, 2);
            InflateRect(&r, 1, 1);
            Fill(p.dc, r, t.border);
            return 0;
        }
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
        case WM_CTLCOLOREDIT: {
            COLORREF bg = m == WM_CTLCOLOREDIT ? t.surface : t.window;
            const int id = GetDlgCtrlID((HWND)l);  // a label goes with its check box
            HWND box = m == WM_CTLCOLORSTATIC && id >= 1000 && id < 3000 ? GetDlgItem(hwnd_, id - 1000) : nullptr;
            SetTextColor((HDC)w, box && !IsWindowEnabled(box) ? t.dim : t.text);
            SetBkColor((HDC)w, bg);
            SetDCBrushColor((HDC)w, bg);
            return (LRESULT)GetStockObject(DC_BRUSH);
        }
        case WM_SIZE:
            if (built_ && w != SIZE_MINIMIZED) {
                Layout(LOWORD(l), HIWORD(l));
                RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);  // the controls as well, wherever they went
            }
            return 0;
        case WM_GETMINMAXINFO: ((MINMAXINFO*)l)->ptMinTrackSize = {S(least_.cx), S(least_.cy)}; return 0;
        case DM_GETDEFID: return MAKELRESULT(defId_, DC_HASDEFID);
        case WM_ACTIVATE:
            if (LOWORD(w) == WA_INACTIVE) { HWND f = GetFocus(); if (f && IsChild(hwnd_, f)) focus_ = f; }
            else if (built_ && focus_) SetFocus(focus_);
            return 0;
        case WM_COMMAND: {
            int id = LOWORD(w), code = HIWORD(w);
            if (!built_) return 0;
            if (id >= 1000 && id < 3000 && code == STN_CLICKED && l) {
                HWND box = GetDlgItem(hwnd_, id - 1000);
                if (box && !IsWindowEnabled(box)) return 0;
                if (box) SendMessageW(box, BM_CLICK, 0, 0);
            } else if (code == EN_CHANGE && l) {
                Edited(id);
            } else if (code == BN_CLICKED) {
                Command(id);
            }
            return 0;
        }
        case WM_TIMER: Message(m, w, l); return 0;
        case WM_CLOSE:
            if (CloseMenuFirst(hwnd_)) return 0;
            if (tab_) { if (ToolTabs* t = ToolTabs::Now()) t->Close(this); }
            else if (MayClose()) DestroyWindow(hwnd_);
            return 0;
        case WM_QUERYENDSESSION: return MayClose();
    }
    if (m >= WM_APP && m < 0xC000) { Message(m, w, l); return 0; }
    return DefWindowProcW(hwnd_, m, w, l);
}

}  // namespace ui
