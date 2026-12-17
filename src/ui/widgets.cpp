#include "ui/widgets.h"

#include <windowsx.h>

#include <algorithm>
#include <cmath>

namespace ui {

Painter::Painter(HWND h) : hwnd_(h) {
    target_ = BeginPaint(h, &ps_);
    GetClientRect(h, &rc);
    dc = CreateCompatibleDC(target_);
    bmp_ = CreateCompatibleBitmap(target_, std::max(1L, rc.right), std::max(1L, rc.bottom));
    old_ = SelectObject(dc, bmp_);
    SetBkMode(dc, TRANSPARENT);
}
Painter::~Painter() {
    const RECT& r = ps_.rcPaint;
    BitBlt(target_, r.left, r.top, r.right - r.left, r.bottom - r.top, dc, r.left, r.top, SRCCOPY);
    SelectObject(dc, old_);
    DeleteObject(bmp_);
    DeleteDC(dc);
    EndPaint(hwnd_, &ps_);
}

void Fill(HDC dc, const RECT& r, COLORREF c) {
    SetDCBrushColor(dc, c);
    FillRect(dc, &r, (HBRUSH)GetStockObject(DC_BRUSH));
}
void Round(HDC dc, const RECT& r, COLORREF fill, COLORREF line, int rad) {
    HGDIOBJ p = SelectObject(dc, GetStockObject(DC_PEN)), b = SelectObject(dc, GetStockObject(DC_BRUSH));
    SetDCPenColor(dc, line);
    SetDCBrushColor(dc, fill);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, S(rad) * 2, S(rad) * 2);
    SelectObject(dc, p);
    SelectObject(dc, b);
}
void Text(HDC dc, const std::wstring& s, RECT r, COLORREF c, HFONT f, UINT fmt) {
    HGDIOBJ o = SelectObject(dc, f);
    SetTextColor(dc, c);
    DrawTextW(dc, s.c_str(), (int)s.size(), &r, fmt | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(dc, o);
}
int TextWidth(HDC dc, const std::wstring& s, HFONT f) {
    HGDIOBJ o = SelectObject(dc, f);
    SIZE z{};
    GetTextExtentPoint32W(dc, s.c_str(), (int)s.size(), &z);
    SelectObject(dc, o);
    return z.cx;
}

void ButtonRow::Attach(HWND parent) {
    parent_ = parent;
    tips_ = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                            0, 0, 0, 0, parent, nullptr, GetModuleHandleW(nullptr), nullptr);
}

void ButtonRow::UpdateTips() {
    TOOLINFOW ti{};
    ti.cbSize = sizeof ti;
    ti.hwnd = parent_;
    ti.uFlags = TTF_SUBCLASS;
    for (size_t i = 0; i < added_; ++i) {
        ti.uId = i + 1;
        SendMessageW(tips_, TTM_DELTOOLW, 0, (LPARAM)&ti);
    }
    added_ = items.size();
    for (size_t i = 0; i < added_; ++i) {
        ti.uId = i + 1;
        ti.rect = items[i].rc;
        ti.lpszText = const_cast<wchar_t*>(items[i].tip.c_str());
        SendMessageW(tips_, TTM_ADDTOOLW, 0, (LPARAM)&ti);
    }
    ApplyThemeTo(tips_);
}

// The glyph turned around the middle of r.
static void TurnedGlyph(HDC dc, wchar_t glyph, const RECT& r, COLORREF c, int degrees) {
    double a = degrees * 3.14159265358979 / 180, cx = (r.left + r.right) / 2.0, cy = (r.top + r.bottom) / 2.0;
    FLOAT cs = (FLOAT)cos(a), sn = (FLOAT)sin(a);
    XFORM x{cs, sn, -sn, cs, (FLOAT)(cx - cs * cx + sn * cy), (FLOAT)(cy - sn * cx - cs * cy)};
    int mode = SetGraphicsMode(dc, GM_ADVANCED);
    SetWorldTransform(dc, &x);
    Text(dc, std::wstring(1, glyph), r, c, g.glyph, DT_CENTER | DT_NOCLIP);
    ModifyWorldTransform(dc, nullptr, MWT_IDENTITY);
    SetGraphicsMode(dc, mode);
}

void ButtonRow::Paint(HDC dc) const {
    const Theme& t = g.th;
    auto color = [&](const Button& b) { return !b.enabled ? t.border : b.checked ? t.accent : t.text; };
    auto icon = [&](const Button& b, RECT r, UINT fmt) {
        if (!b.picture) return Text(dc, std::wstring(1, b.glyph), r, color(b), g.glyph, fmt);
        HDC mem = CreateCompatibleDC(dc);
        HGDIOBJ old = SelectObject(mem, b.picture);
        int x = fmt == DT_CENTER ? (r.left + r.right - b.size.cx) / 2 : r.left, y = (r.top + r.bottom - b.size.cy) / 2;
        AlphaBlend(dc, x, y, b.size.cx, b.size.cy, mem, 0, 0, b.size.cx, b.size.cy, {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA});
        SelectObject(mem, old);
        DeleteDC(mem);
    };
    for (size_t i = 0; i < items.size(); ++i) {
        const Button& b = items[i];
        if (b.rc.right <= b.rc.left) continue;
        COLORREF c = color(b);
        if (b.checked) Round(dc, b.rc, t.accentBg, t.accentBg);
        else if ((int)i == hot_ && b.enabled) Round(dc, b.rc, t.inactiveBg, t.inactiveBg);
        RECT r = b.rc;
        if ((b.glyph || b.picture) && b.text.empty()) {
            icon(b, r, DT_CENTER);
        } else {
            r.left += S(8);
            if (b.glyph || b.picture) {
                RECT q = r;
                q.right = q.left + S(18);
                if (b.turn && !b.arrow) TurnedGlyph(dc, b.glyph, q, c, b.turn);
                else icon(b, q, DT_LEFT | DT_NOCLIP);
                if (b.bar) {
                    int mid = (r.top + r.bottom) / 2, x = b.bar > 0 ? q.left + S(17) : q.left - S(2);
                    Fill(dc, {x, mid - S(7), x + std::max(1, S(1)), mid + S(7)}, c);
                }
                r.left += b.picture ? b.size.cx + S(6) : S(23);
            }
            Text(dc, b.text, r, b.enabled && (!b.glyph || b.checked) ? t.text : t.dim, g.font);
            if (b.arrow) TurnedGlyph(dc, 0xE72A, {r.right - S(24), r.top, r.right - S(6), r.bottom}, t.dim, b.turn);
        }
    }
}

const Button* ButtonRow::Hit(POINT p) const {
    for (auto& b : items)
        if (PtInRect(&b.rc, p)) return &b;
    return nullptr;
}
Button* ButtonRow::Find(int id) {
    for (auto& b : items)
        if (b.id == id) return &b;
    return nullptr;
}
void ButtonRow::MouseMove(POINT p) {
    const Button* b = Hit(p);
    int h = b ? (int)(b - items.data()) : -1;
    if (h != hot_) {
        hot_ = h;
        InvalidateRect(parent_, nullptr, FALSE);
    }
    TRACKMOUSEEVENT tm{sizeof tm, TME_LEAVE, parent_, 0};
    TrackMouseEvent(&tm);
}
void ButtonRow::MouseLeave() {
    if (hot_ < 0) return;
    hot_ = -1;
    InvalidateRect(parent_, nullptr, FALSE);
}

}  // namespace ui
