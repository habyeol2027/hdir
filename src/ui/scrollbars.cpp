#include "ui/scrollbars.h"

#include <windowsx.h>

#include <algorithm>
#include <utility>

#include "core/scroll_span.h"
#include "ui/widgets.h"

namespace ui {
namespace {

constexpr UINT_PTR kId = 0x5B, kRepeat = 0x5B01;

struct Bar {
    SCROLLINFO si{sizeof(SCROLLINFO), SIF_ALL, 0, 0, 0, 0, 0};
    bool shown = false;
    core::ScrollSpan Span() const { return {si.nMax - si.nMin + 1, (int)si.nPage, si.nPos - si.nMin}; }
};
struct Bars {
    bool cover = false;   // over the bars of a control, which keeps their place and their numbers
    bool inside = false;  // in the client area, between top and bottom
    int top = 0, bottom = 0;
    int resizing = 0;     // how often the window is being told its new size, one within the other
    Bar bar[2];           // SB_HORZ, SB_VERT
    int hot = -1;         // the bar under the mouse
    int held = -1;        // the bar that has the mouse
    bool thumb = false;   // held by its thumb, or else by the track
    int grab = 0, at = 0; // where the thumb was taken; where it is now
};

int Size() { return S(14); }
int Least() { return S(28); }

// What the bars leave free.
RECT Body(HWND h, const Bars& b) {
    RECT c;
    GetClientRect(h, &c);
    if (!b.inside) return c;
    c.top += S(b.top);
    c.bottom = std::max(c.top, c.bottom - S(b.bottom));
    if (b.bar[SB_VERT].shown) c.right = std::max(c.left, c.right - Size());
    if (b.bar[SB_HORZ].shown) c.bottom = std::max(c.top, c.bottom - Size());
    return c;
}

// In screen coordinates.
RECT Area(HWND h, const Bars& b, int which) {
    RECT c = Body(h, b);
    MapWindowPoints(h, nullptr, (POINT*)&c, 2);
    if (!b.bar[which].shown) return {};
    int size = b.cover ? GetSystemMetricsForDpi(which == SB_VERT ? SM_CXVSCROLL : SM_CYHSCROLL, GetDpiForWindow(h)) : Size();
    if (which == SB_VERT) return {c.right, c.top, c.right + size, c.bottom};
    return {c.left, c.bottom, c.right, c.bottom + size};
}
int Along(const RECT& r, int which) { return which == SB_VERT ? r.bottom - r.top : r.right - r.left; }
int Offset(const RECT& r, int which, POINT p) { return which == SB_VERT ? p.y - r.top : p.x - r.left; }
int BarAt(HWND h, const Bars& b, POINT p) {
    for (int k : {SB_VERT, SB_HORZ})
        if (RECT r = Area(h, b, k); PtInRect(&r, p)) return k;
    return -1;
}

void Draw(HWND h, const Bars& b) {
    if (!b.bar[0].shown && !b.bar[1].shown) return;
    RECT w;
    GetWindowRect(h, &w);
    HDC dc = GetWindowDC(h);
    const Theme& t = g.th;
    for (int k : {SB_VERT, SB_HORZ}) {
        if (!b.bar[k].shown) continue;
        RECT r = Area(h, b, k);
        int track = Along(r, k), width = r.right - r.left, height = r.bottom - r.top;
        if (width <= 0 || height <= 0) continue;
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, width, height);
        HGDIOBJ old = SelectObject(mem, bmp);
        Fill(mem, {0, 0, width, height}, Classic() ? Mix(t.window, t.surface, 50) : t.surface);
        core::ScrollSpan s = b.bar[k].Span();
        if (int size = s.ThumbSize(track, Least())) {
            bool held = b.held == k && b.thumb, wide = held || b.hot == k;
            int across = k == SB_VERT ? width : height;
            int at = held ? b.at : s.ThumbAt(track, Least()), in = (across - S(wide ? 8 : 4)) / 2, end = S(2);
            COLORREF c = t.dim;
            if (!wide) {  // half way to the background
                auto mix = [&](int shift) { return (((t.dim >> shift & 255) * 3 + (t.surface >> shift & 255) * 2) / 5) << shift; };
                c = mix(0) | mix(8) | mix(16);
            }
            RECT q = k == SB_VERT ? RECT{in, at + end, across - in, at + size - end} : RECT{at + end, in, at + size - end, across - in};
            if (Classic()) {  // a raised button, across the whole bar
                q = k == SB_VERT ? RECT{0, at, across, at + size} : RECT{at, 0, at + size, across};
                Fill(mem, q, t.window);
                Bevel(mem, q, true);
            } else Round(mem, q, c, c, wide ? 4 : 2);
        }
        BitBlt(dc, r.left - w.left, r.top - w.top, width, height, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteObject(bmp);
        DeleteDC(mem);
    }
    if (b.bar[0].shown && b.bar[1].shown) {
        RECT r = Area(h, b, SB_VERT), q = Area(h, b, SB_HORZ);
        Fill(dc, {r.left - w.left, q.top - w.top, r.right - w.left, q.bottom - w.top}, t.surface);
    }
    ReleaseDC(h, dc);
}

void Send(HWND h, int which, int code) { SendMessageW(h, which == SB_VERT ? WM_VSCROLL : WM_HSCROLL, (WPARAM)code, 0); }

// One page towards the mouse, until the thumb is under it.
void Page(HWND h, Bars& b) {
    POINT p;
    GetCursorPos(&p);
    RECT r = Area(h, b, b.held);
    int track = Along(r, b.held), o = Offset(r, b.held, p);
    core::ScrollSpan s = b.bar[b.held].Span();
    int at = s.ThumbAt(track, Least()), size = s.ThumbSize(track, Least());
    if (o < at) Send(h, b.held, SB_PAGEUP);
    else if (o >= at + size) Send(h, b.held, SB_PAGEDOWN);
}

void Press(HWND h, Bars& b, int which, POINT p) {
    RECT r = Area(h, b, which);
    int track = Along(r, which), o = Offset(r, which, p);
    core::ScrollSpan s = b.bar[which].Span();
    if (!s.Needed()) return;
    b.at = s.ThumbAt(track, Least());
    b.thumb = o >= b.at && o < b.at + s.ThumbSize(track, Least());
    b.grab = o - b.at;
    SetCapture(h);
    b.held = which;  // after it: whoever had the mouse before is told so
    if (!b.thumb) {
        Page(h, b);
        SetTimer(h, kRepeat, 350, nullptr);
    }
    Draw(h, b);
}

void Drag(HWND h, Bars& b, POINT p) {
    RECT r = Area(h, b, b.held);
    int track = Along(r, b.held);
    Bar& bar = b.bar[b.held];
    core::ScrollSpan s = bar.Span();
    b.at = std::clamp(Offset(r, b.held, p) - b.grab, 0, std::max(0, track - s.ThumbSize(track, Least())));
    bar.si.nTrackPos = bar.si.nMin + s.PosFrom(b.at, track, Least());
    if (b.cover) {  // a control asks its own bar where the thumb is
        SCROLLINFO i{sizeof i, SIF_POS, 0, 0, 0, bar.si.nTrackPos, 0};
        SetScrollInfo(h, b.held, &i, FALSE);
    }
    Send(h, b.held, SB_THUMBTRACK);
    Draw(h, b);
}

// The control has moved its own bars, and drawn them, whatever message it was that made it.
void Follow(HWND h, Bars& b) {
    bool changed = false;
    LONG_PTR style = GetWindowLongPtrW(h, GWL_STYLE);
    for (int k : {SB_VERT, SB_HORZ}) {
        Bar& bar = b.bar[k];
        bool shown = style & (k == SB_VERT ? WS_VSCROLL : WS_HSCROLL);
        SCROLLINFO s{sizeof s, SIF_RANGE | SIF_PAGE | SIF_POS, 0, 0, 0, 0, 0};
        if (shown) GetScrollInfo(h, k, &s);
        if (shown == bar.shown && s.nMin == bar.si.nMin && s.nMax == bar.si.nMax && s.nPage == bar.si.nPage && s.nPos == bar.si.nPos) continue;
        bar.shown = shown;
        bar.si = s;
        changed = true;
    }
    if (changed) Draw(h, b);
}

Bars* Of(HWND h);

LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR d) {
    Bars& b = *(Bars*)d;
    switch (m) {
        case WM_NCCALCSIZE: {
            if (b.cover || b.inside) break;
            LRESULT r = DefSubclassProc(h, m, w, l);
            RECT& c = w ? ((NCCALCSIZE_PARAMS*)l)->rgrc[0] : *(RECT*)l;
            if (b.bar[SB_VERT].shown) c.right = std::max(c.left, c.right - Size());
            if (b.bar[SB_HORZ].shown) c.bottom = std::max(c.top, c.bottom - Size());
            return r;
        }
        case WM_PAINT: {
            if (!b.inside) break;
            // The window does not draw where the bars are, so that they do not flicker.
            for (int k : {SB_VERT, SB_HORZ}) {
                RECT r = Area(h, b, k);
                MapWindowPoints(nullptr, h, (POINT*)&r, 2);
                if (b.bar[k].shown) ValidateRect(h, &r);
            }
            LRESULT r = DefSubclassProc(h, m, w, l);
            Draw(h, b);
            return r;
        }
        case WM_NCPAINT:
        case WM_NCACTIVATE:
        case WM_THEMECHANGED: {
            LRESULT r = DefSubclassProc(h, m, w, l);
            Draw(h, b);
            return r;
        }
        case WM_NCHITTEST: {
            LRESULT r = DefSubclassProc(h, m, w, l);
            if (r == HTCLIENT || r == HTNOWHERE || r == HTBORDER)
                if (int k = BarAt(h, b, {GET_X_LPARAM(l), GET_Y_LPARAM(l)}); k >= 0) return k == SB_VERT ? HTVSCROLL : HTHSCROLL;
            return r;
        }
        case WM_NCMOUSEMOVE: {
            int k = w == HTVSCROLL ? SB_VERT : w == HTHSCROLL ? SB_HORZ : -1;
            if (k != b.hot) { b.hot = k; Draw(h, b); }
            TRACKMOUSEEVENT t{sizeof t, TME_LEAVE | TME_NONCLIENT, h, 0};
            if (k >= 0) TrackMouseEvent(&t);
            break;
        }
        case WM_NCMOUSELEAVE:
            if (b.hot >= 0) { b.hot = -1; Draw(h, b); }
            break;
        case WM_NCLBUTTONDOWN:
        case WM_NCLBUTTONDBLCLK:
            if (w != HTVSCROLL && w != HTHSCROLL) break;
            Press(h, b, w == HTVSCROLL ? SB_VERT : SB_HORZ, {GET_X_LPARAM(l), GET_Y_LPARAM(l)});
            return 0;
        case WM_NCRBUTTONDOWN:
        case WM_NCRBUTTONUP:
            if (w == HTVSCROLL || w == HTHSCROLL) return 0;
            break;
        case WM_MOUSEMOVE:
            if (b.held < 0) break;
            if (b.thumb) {
                POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                ClientToScreen(h, &p);
                Drag(h, b, p);
            }
            return 0;
        case WM_TIMER:
            if (w != kRepeat) break;
            if (b.held < 0 || b.thumb) { KillTimer(h, kRepeat); return 0; }
            Page(h, b);
            SetTimer(h, kRepeat, 50, nullptr);
            return 0;
        case WM_LBUTTONUP:
            if (b.held < 0) break;
            ReleaseCapture();
            return 0;
        case WM_CAPTURECHANGED:
            if (b.held < 0) break;
            KillTimer(h, kRepeat);
            Send(h, std::exchange(b.held, -1), SB_ENDSCROLL);
            Draw(h, b);
            return 0;
        case WM_NCDESTROY: {
            RemoveWindowSubclass(h, Proc, kId);
            LRESULT r = DefSubclassProc(h, m, w, l);
            delete &b;
            return r;
        }
    }
    const bool cover = b.cover;
    LRESULT r = DefSubclassProc(h, m, w, l);
    if (cover && Of(h) == &b) Follow(h, b);  // the message may have closed the window, and b with it
    return r;
}

Bars* Of(HWND h) {
    DWORD_PTR d = 0;
    return GetWindowSubclass(h, Proc, kId, &d) ? (Bars*)d : nullptr;
}

}  // namespace

void AttachBars(HWND h) { SetWindowSubclass(h, Proc, kId, (DWORD_PTR) new Bars); }
void AttachBarsInside(HWND h, int top, int bottom) {
    auto* b = new Bars;
    b->inside = true;
    b->top = top;
    b->bottom = bottom;
    SetWindowSubclass(h, Proc, kId, (DWORD_PTR)b);
}
RECT BarsBody(HWND h) {
    const Bars* b = Of(h);
    return Body(h, b ? *b : Bars{});
}
void CoverBars(HWND h) {
    auto* b = new Bars;
    b->cover = true;
    SetWindowSubclass(h, Proc, kId, (DWORD_PTR)b);
}

void SetBar(HWND h, int which, const SCROLLINFO& s) {
    Bars* b = Of(h);
    if (!b) return;
    Bar& bar = b->bar[which];
    if (s.fMask & SIF_RANGE) { bar.si.nMin = s.nMin; bar.si.nMax = s.nMax; }
    if (s.fMask & SIF_PAGE) bar.si.nPage = s.nPage;
    if (s.fMask & SIF_POS) bar.si.nPos = s.nPos;
    core::ScrollSpan span = bar.Span();
    bar.si.nPos = bar.si.nMin + std::clamp(span.pos, 0, span.MaxPos());
    bool show = span.Needed() || (s.fMask & SIF_DISABLENOSCROLL);
    if (b->resizing > 1) show |= bar.shown;  // what fits only without the bar would make it come and go for ever
    if (show != bar.shown) {
        bar.shown = show;  // before it: the window is told its new size and may call this again
        ++b->resizing;
        if (b->inside) {
            RECT c;
            GetClientRect(h, &c);
            SendMessageW(h, WM_SIZE, SIZE_RESTORED, MAKELPARAM(c.right, c.bottom));
        } else {
            SetWindowPos(h, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        --b->resizing;
    }
    Draw(h, *b);
}

bool GetBar(HWND h, int which, SCROLLINFO& s) {
    Bars* b = Of(h);
    if (!b) return false;
    s = b->bar[which].si;
    return true;
}

}  // namespace ui
