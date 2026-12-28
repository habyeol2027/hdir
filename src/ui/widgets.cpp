#include "ui/widgets.h"

#include <windowsx.h>

#include <algorithm>

#include "core/icon_art.h"
#include "ui/list_menu.h"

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

COLORREF Mix(COLORREF a, COLORREF b, int percent) {
    auto m = [&](int x, int y) { return x + (y - x) * percent / 100; };
    return RGB(m(GetRValue(a), GetRValue(b)), m(GetGValue(a), GetGValue(b)), m(GetBValue(a), GetBValue(b)));
}
COLORREF SideTone(bool left, bool right) {
    if (left && right) return g.th.accent;
    if (left) return g.th.dark ? RGB(255, 100, 110) : RGB(220, 50, 47);
    return g.th.dark ? RGB(80, 200, 120) : RGB(30, 150, 70);
}
COLORREF SideBack(COLORREF tone) { return Mix(g.th.surface, tone, g.th.dark ? 22 : 12); }

void Fill(HDC dc, const RECT& r, COLORREF c) {
    SetDCBrushColor(dc, c);
    FillRect(dc, &r, (HBRUSH)GetStockObject(DC_BRUSH));
}
// On a grid of 24 by 16: an arrow with a shaft a quarter as thick as it is high and a head three quarters as high, or ≠ or × with
// strokes as thick. The same in both comparisons.
// Smoothed by 4 x 4 samples.
void DrawSign(HDC dc, const RECT& r, Sign s, COLORREF c) {
    const int w = S(18), h = S(12);  // the grid drawn smaller
    const float k = 24.0f / (float)w;
    auto arrow = [](float x, float y) {
        if (x >= 1.5f && x <= 14 && y >= 6 && y <= 10) return true;        // the shaft
        if (x < 13 || x > 22.5f) return false;                              // the head: (13,2) (22.5,8) (13,14)
        const float half = 6 * (22.5f - x) / 9.5f;
        return y >= 8 - half && y <= 8 + half;
    };
    auto stroke = [](float x, float y, float ax, float ay, float bx, float by) {
        const float t = std::clamp(((x - ax) * (bx - ax) + (y - ay) * (by - ay)) / ((bx - ax) * (bx - ax) + (by - ay) * (by - ay)), 0.0f, 1.0f);
        const float dx = x - ax - t * (bx - ax), dy = y - ay - t * (by - ay);
        return dx * dx + dy * dy <= 1.25f * 1.25f;
    };
    auto notEqual = [&](float x, float y) {
        if (x >= 6 && x <= 18 && ((y >= 3.75f && y <= 6.25f) || (y >= 9.75f && y <= 12.25f))) return true;  // the bars
        return stroke(x, y, 15, 0.5f, 9, 15.5f);                                                         // the stroke across
    };
    auto cross = [&](float x, float y) { return stroke(x, y, 7, 3, 17, 13) || stroke(x, y, 17, 3, 7, 13); };
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    void* bits = nullptr;
    HBITMAP b = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!b) return;
    auto* px = (uint32_t*)bits;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            int n = 0;
            for (int sy = 0; sy < 4; ++sy)
                for (int sx = 0; sx < 4; ++sx) {
                    const float ux = (x + (sx + 0.5f) / 4) * k, uy = (y + (sy + 0.5f) / 4) * k;
                    n += s == Sign::NotEqual      ? notEqual(ux, uy)
                         : s == Sign::DeleteLeft  ? cross(ux + 6, uy)
                         : s == Sign::DeleteRight ? cross(ux - 6, uy)
                         : s == Sign::Cross       ? cross(ux, uy)
                                                  : arrow(s == Sign::Right ? ux : 24 - ux, uy);
                }
            const uint32_t a = n * 255 / 16;  // the colours multiplied by alpha, as AlphaBlend wants
            px[y * w + x] = a << 24 | (GetRValue(c) * a / 255) << 16 | (GetGValue(c) * a / 255) << 8 | GetBValue(c) * a / 255;
        }
    HDC mem = CreateCompatibleDC(dc);
    HGDIOBJ old = SelectObject(mem, b);
    AlphaBlend(dc, (r.left + r.right - w) / 2, (r.top + r.bottom - h) / 2, w, h, mem, 0, 0, w, h, {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA});
    SelectObject(mem, old);
    DeleteDC(mem);
    DeleteObject(b);
}
void DrawBand(HDC dc, const RECT& r) {
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP dot = CreateCompatibleBitmap(dc, 1, 1);
    HGDIOBJ old = SelectObject(mem, dot);
    SetPixel(mem, 0, 0, g.th.accent);
    AlphaBlend(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, mem, 0, 0, 1, 1, {AC_SRC_OVER, 0, 50, 0});
    SelectObject(mem, old);
    DeleteObject(dot);
    DeleteDC(mem);
    SetDCBrushColor(dc, g.th.accent);
    FrameRect(dc, &r, (HBRUSH)GetStockObject(DC_BRUSH));
}
void Round(HDC dc, const RECT& r, COLORREF fill, COLORREF line, int rad) {
    HGDIOBJ p = SelectObject(dc, GetStockObject(DC_PEN)), b = SelectObject(dc, GetStockObject(DC_BRUSH));
    SetDCPenColor(dc, line);
    SetDCBrushColor(dc, fill);
    int d = g.style == Style::Standard ? S(rad) * 2 : 0;  // the other styles have square corners
    RoundRect(dc, r.left, r.top, r.right, r.bottom, d, d);
    SelectObject(dc, p);
    SelectObject(dc, b);
}
void Bevel(HDC dc, const RECT& r, bool raised, bool thin) {
    const COLORREF light = RGB(255, 255, 255), face = RGB(212, 208, 200), shadow = RGB(128, 128, 128), dark = RGB(64, 64, 64);
    int w = std::max(1, S(1));
    auto edge = [&](RECT q, COLORREF topLeft, COLORREF bottomRight) {
        Fill(dc, {q.left, q.bottom - w, q.right, q.bottom}, bottomRight);
        Fill(dc, {q.right - w, q.top, q.right, q.bottom}, bottomRight);
        Fill(dc, {q.left, q.top, q.right - w, q.top + w}, topLeft);
        Fill(dc, {q.left, q.top, q.left + w, q.bottom - w}, topLeft);
    };
    RECT in{r.left + w, r.top + w, r.right - w, r.bottom - w};
    if (thin) return edge(r, raised ? light : shadow, raised ? shadow : light);
    if (raised) edge(r, face, dark), edge(in, light, shadow);
    else edge(r, shadow, light), edge(in, dark, face);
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

void ButtonRow::Paint(HDC dc) const {
    const Theme& t = g.th;
    auto color = [&](const Button& b) { return !b.enabled ? t.border : b.tint != CLR_INVALID ? b.tint : b.checked ? t.accent : t.text; };
    auto icon = [&](const Button& b, RECT r, UINT fmt) {
        if (!b.picture) return Text(dc, std::wstring(1, b.glyph), r, color(b), b.rc.bottom - b.rc.top < S(26) ? g.smallGlyph : g.glyph, fmt);
        HDC mem = CreateCompatibleDC(dc);
        HGDIOBJ old = SelectObject(mem, b.picture);
        int x = fmt == DT_CENTER ? (r.left + r.right - b.size.cx) / 2 : r.left, y = (r.top + r.bottom - b.size.cy) / 2;
        AlphaBlend(dc, x, y, b.size.cx, b.size.cy, mem, 0, 0, b.size.cx, b.size.cy, {AC_SRC_OVER, 0, (BYTE)(b.enabled ? 255 : 80), AC_SRC_ALPHA});
        SelectObject(mem, old);
        DeleteDC(mem);
    };
    for (size_t i = 0; i < items.size(); ++i) {
        const Button& b = items[i];
        if (b.rc.right <= b.rc.left) continue;
        bool hot = (int)i == hot_ && b.enabled;
        bool in = Classic() && (b.checked || (int)i == pressed_);
        if (Classic()) {  // raised, or pressed in while it is on or held down
            Fill(dc, b.rc, b.checked ? Mix(t.window, t.surface, 50) : t.window);
            Bevel(dc, b.rc, !in);
        } else if (g.style == Style::Lines) Round(dc, b.rc, b.checked ? t.accentBg : hot ? t.inactiveBg : t.window, b.checked ? t.accent : t.border);
        else if (b.checked) Round(dc, b.rc, t.accentBg, t.accentBg);
        else if (hot) Round(dc, b.rc, t.inactiveBg, t.inactiveBg);
        RECT r = b.rc;
        if (in) OffsetRect(&r, std::max(1, S(1)), std::max(1, S(1)));  // what is pressed in moves a little
        if ((b.glyph || b.picture) && b.text.empty()) {
            icon(b, r, DT_CENTER);
        } else {
            r.left += S(8);
            if (b.glyph || b.picture) {
                RECT q = r;
                q.right = q.left + S(18);
                icon(b, q, DT_LEFT | DT_NOCLIP);
                r.left += b.picture ? b.size.cx + S(6) : S(23);
            }
            Text(dc, b.text, r, b.enabled && (!b.glyph || b.checked) ? t.text : t.dim, g.font);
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
static ButtonRow* gPressed = nullptr;  // only one button is held down at a time
constexpr UINT_PTR kWatch = 0x4857;

void ButtonRow::Press(POINT p) {
    const Button* b = Hit(p);
    if (!Classic() || !b || !b->enabled) return;
    if (gPressed && gPressed != this) gPressed->Release();
    pressed_ = (int)(b - items.data());
    gPressed = this;
    InvalidateRect(parent_, &b->rc, FALSE);
    UpdateWindow(parent_);  // at once, as what the button does may take a while
    SetTimer(parent_, kWatch, 50, Watch);  // a timer runs in the loops of menus as well
}

void CALLBACK ButtonRow::Watch(HWND h, UINT, UINT_PTR, DWORD) {
    if (GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON) & 0x8000) return;
    GUITHREADINFO gui{};
    gui.cbSize = sizeof gui;
    if (g.listDone || (GetGUIThreadInfo(GetCurrentThreadId(), &gui) && (gui.flags & GUI_INMENUMODE))) return;  // a menu of the button is open
    KillTimer(h, kWatch);
    if (gPressed) gPressed->Release();
}

void ButtonRow::Release() {
    if (gPressed == this) gPressed = nullptr;
    if (pressed_ < 0) return;
    if ((size_t)pressed_ < items.size()) InvalidateRect(parent_, &items[(size_t)pressed_].rc, FALSE);
    pressed_ = -1;
}

ButtonRow::~ButtonRow() {
    if (gPressed == this) gPressed = nullptr;
}

void ButtonRow::MouseLeave() {
    if (hot_ < 0) return;
    hot_ = -1;
    InvalidateRect(parent_, nullptr, FALSE);
}

HBITMAP MenuPicture(const std::wstring& art) {
    int w = 16, h = 16;
    if (g.icons) ImageList_GetIconSize(g.icons, &w, &h);
    auto pixels = core::DrawIcon(art, w);
    if (pixels.empty()) return nullptr;
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -w, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    void* bits = nullptr;
    HBITMAP b = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (b) memcpy(bits, pixels.data(), pixels.size() * 4);
    return b;
}

void DrawScrollButton(HDC dc, const RECT& r, bool up, bool off, bool hot, bool pressed) {
    const Theme& t = g.th;
    COLORREF c = Mix(t.surface, t.dim, off ? 30 : hot || pressed ? 100 : 75);
    if (pressed && !off) c = t.accent;
    if (Classic()) {
        Fill(dc, r, t.window);
        Bevel(dc, r, !pressed);
        c = off ? t.dim : t.text;
    } else if (hot && !off) {
        Round(dc, {r.left + S(1), r.top + S(1), r.right - S(1), r.bottom - S(1)}, t.hover, t.hover, 3);
    }
    const int w = S(8), h = S(5);
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    void* bits = nullptr;
    HBITMAP b = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!b) return;
    auto* px = (uint32_t*)bits;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            int n = 0;  // of 16 points, how many are inside
            for (int i = 0; i < 16; ++i) {
                const float ux = (x + (i % 4 + 0.5f) / 4) / w, uy = (y + (i / 4 + 0.5f) / 4) / h;
                const float half = (up ? uy : 1 - uy) / 2;
                n += ux >= 0.5f - half && ux <= 0.5f + half;
            }
            const uint32_t a = n * 255 / 16;
            px[y * w + x] = a << 24 | (GetRValue(c) * a / 255) << 16 | (GetGValue(c) * a / 255) << 8 | GetBValue(c) * a / 255;
        }
    HDC mem = CreateCompatibleDC(dc);
    HGDIOBJ old = SelectObject(mem, b);
    AlphaBlend(dc, (r.left + r.right - w) / 2, (r.top + r.bottom - h) / 2, w, h, mem, 0, 0, w, h, {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA});
    SelectObject(mem, old);
    DeleteDC(mem);
    DeleteObject(b);
}

void DrawArt(HDC dc, const std::wstring& art, int x, int y, int px, bool on) {
    auto pixels = core::DrawIcon(art, px);
    if (pixels.empty()) return;
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), px, -px, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    void* bits = nullptr;
    HBITMAP b = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!b) return;
    memcpy(bits, pixels.data(), pixels.size() * 4);
    HDC mem = CreateCompatibleDC(dc);
    HGDIOBJ old = SelectObject(mem, b);
    AlphaBlend(dc, x, y, px, px, mem, 0, 0, px, px, {AC_SRC_OVER, 0, (BYTE)(on ? 255 : 80), AC_SRC_ALPHA});
    SelectObject(mem, old);
    DeleteDC(mem);
    DeleteObject(b);
}

HBITMAP MenuPicture(int icon) {
    int w = 16, h = 16;
    if (!g.icons || icon < 0) return nullptr;
    ImageList_GetIconSize(g.icons, &w, &h);
    HICON ic = ImageList_GetIcon(g.icons, icon, ILD_TRANSPARENT);
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    void* bits = nullptr;
    HBITMAP b = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (b && ic) {
        memset(bits, 0, (size_t)w * h * 4);
        HDC dc = CreateCompatibleDC(nullptr);
        HGDIOBJ old = SelectObject(dc, b);
        DrawIconEx(dc, 0, 0, ic, w, h, 0, nullptr, DI_NORMAL);  // on clear ground this gives premultiplied alpha
        SelectObject(dc, old);
        DeleteDC(dc);
    }
    if (ic) DestroyIcon(ic);
    return b;
}

int ButtonMenu(HMENU m, HWND owner, HWND at, RECT b, UINT align) {
    if (NeedsList(m, at, b, align)) return ListMenu(m, owner, at, b, align);
    MapWindowPoints(at, nullptr, (POINT*)&b, 2);
    int id = TrackPopupMenu(m, TPM_RETURNCMD | align, align & TPM_RIGHTALIGN ? b.right : b.left,
                            align & TPM_BOTTOMALIGN ? b.top - S(2) : b.bottom + S(2), 0, owner, nullptr);
    // A click outside closes a menu, and still goes to what is there. On the button it would open the menu again.
    MSG click;
    if (!id && PeekMessageW(&click, nullptr, WM_LBUTTONDOWN, WM_LBUTTONDBLCLK, PM_NOREMOVE) && click.message != WM_LBUTTONUP && PtInRect(&b, click.pt))
        PeekMessageW(&click, nullptr, click.message, click.message, PM_REMOVE);
    return id;
}

constexpr ULONG_PTR kMenuKey = 0x48440000;  // in the data of the item, with the letter

void AppendKeyed(HMENU m, UINT flags, UINT_PTR id, std::wstring text, wchar_t key) {
    if (key) {
        size_t end = text.find(L'\t');
        if (end == std::wstring::npos) end = text.size();
        if (end && text[end - 1] == L'…') --end;
        text.insert(end, {L'(', key, L')'});
    }
    // Without an underlined letter Windows goes by the first one, so "Add a separator(S)" would lose to "Show the toolbar(V)".
    // A character of no width in front leaves every letter to MenuKey.
    text.insert(0, 1, L'\x200B');
    AppendMenuW(m, flags, id, text.c_str());
    MENUITEMINFOW i{};
    i.cbSize = sizeof i;
    i.fMask = MIIM_DATA;
    i.dwItemData = key ? kMenuKey | key : 0;
    SetMenuItemInfoW(m, (UINT)GetMenuItemCount(m) - 1, TRUE, &i);
}

LRESULT MenuKey(HMENU m, wchar_t typed) {
    bool latin = typed < 0x80;
    wchar_t up = latin && typed >= L'a' && typed <= L'z' ? (wchar_t)(typed - 32) : typed;
    for (int n = 0; n < GetMenuItemCount(m); ++n) {
        MENUITEMINFOW i{};
        i.cbSize = sizeof i;
        i.fMask = MIIM_DATA | MIIM_STATE;
        if (!GetMenuItemInfoW(m, (UINT)n, TRUE, &i) || (i.dwItemData & ~(ULONG_PTR)0xFFFF) != kMenuKey || i.fState & MFS_DISABLED) continue;
        wchar_t key = (wchar_t)(i.dwItemData & 0xFFFF);
        // A Korean or Cyrillic keyboard types another letter: then the key itself counts.
        if (latin ? key == up : GetKeyState(key) < 0) return MAKELRESULT(n, MNC_EXECUTE);
    }
    return MAKELRESULT(0, MNC_IGNORE);
}

}  // namespace ui
