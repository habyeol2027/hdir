#include "ui/list_menu.h"

#include <windowsx.h>

#include <algorithm>
#include <string>
#include <vector>

#include "core/popup_place.h"
#include "ui/scrollbars.h"
#include "ui/widgets.h"

namespace ui {
namespace {

int RowH() { return S(24); }
int LineH() { return S(9); }
int Pad() { return S(4); }
int IconW() { return S(28); }

struct Row {
    std::wstring text, keys;
    int id = 0;
    HMENU sub = nullptr;
    HBITMAP picture = nullptr;
    bool line = false, off = false, on = false, strong = false;
    wchar_t key = 0;  // the letter after &
    int y = 0, h = 0;
};

// The text as it is shown: without the & before its letter.
std::wstring Plain(const std::wstring& s, wchar_t& key) {
    std::wstring r;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'\x200B') continue;  // see AppendKeyed
        if (s[i] == L'&' && i + 1 < s.size() && s[++i] != L'&') key = s[i];
        r += s[i];
    }
    return r;
}

std::vector<Row> RowsOf(HMENU m, bool icons = false) {
    std::vector<Row> rows;
    int y = Pad();
    for (int i = 0; i < GetMenuItemCount(m); ++i) {
        wchar_t buf[1024] = L"";
        MENUITEMINFOW x{};
        x.cbSize = sizeof x;
        x.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_SUBMENU | MIIM_BITMAP | MIIM_STRING;
        x.dwTypeData = buf;
        x.cch = 1024;
        Row r;
        if (GetMenuItemInfoW(m, (UINT)i, TRUE, &x)) {
            std::wstring s = buf;
            size_t tab = s.find(L'\t');
            wchar_t none = 0;
            r.text = Plain(s.substr(0, tab), r.key);
            if (tab != std::wstring::npos) r.keys = Plain(s.substr(tab + 1), none);
            r.id = (int)x.wID;
            r.sub = x.hSubMenu;
            r.picture = x.hbmpItem;
            r.line = x.fType & MFT_SEPARATOR;
            r.off = r.line || (x.fState & MFS_DISABLED);
            r.on = x.fState & MFS_CHECKED;
            r.strong = x.fState & MFS_DEFAULT;
        }
        r.y = y;
        r.h = r.line ? LineH() : icons ? S(26) : RowH();
        y += r.h;
        rows.push_back(std::move(r));
    }
    return rows;
}

RECT OnScreen(HWND at, RECT b) {
    MapWindowPoints(at, nullptr, (POINT*)&b, 2);
    return b;
}
RECT WorkArea(const RECT& b) {
    MONITORINFO mi{};
    mi.cbSize = sizeof mi;
    GetMonitorInfoW(MonitorFromPoint({b.left, b.top}, MONITOR_DEFAULTTONEAREST), &mi);
    return mi.rcWork;
}

class List {
public:
    List(HMENU m, HWND at, const RECT& button, const std::function<bool(int)>& toggle, const std::function<ListIcon(int)>& icon)
        : menu_(m), at_(at), button_(button), toggle_(toggle), icon_(icon), rows_(RowsOf(m, (bool)icon)) {}

    Row* Show(HWND owner, UINT align, int most) {
        static ATOM cls = [] {
            WNDCLASSW wc{};
            wc.style = CS_DROPSHADOW;
            wc.lpfnWndProc = Proc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = L"HDirListMenu";
            return RegisterClassW(&wc);
        }();
        const RECT b = OnScreen(at_, button_), work = WorkArea(b);
        const int gap = most ? S(16) : 0;
        auto place = core::PlacePopup(most ? std::min(Total(), most) : Total(), b.top - S(2), b.bottom + S(2), work.top + gap, work.bottom - gap, align & TPM_BOTTOMALIGN);
        int w = std::min(Width() + (place.height < Total() ? S(14) : 0), (int)(work.right - work.left));
        int x = std::clamp((int)(align & TPM_RIGHTALIGN ? b.right - w : b.left), (int)work.left, (int)work.right - w);
        // Never the active window: the one below keeps its look and the focus, as with a menu.
        hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, MAKEINTATOM(cls), L"", WS_POPUP, x, place.top, w, place.height,
                                owner, nullptr, GetModuleHandleW(nullptr), this);
        if (!hwnd_) return nullptr;
        RoundCorners(hwnd_);
        AttachBars(hwnd_);
        GetCursorPos(&last_);
        Scroll(0);
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
        Loop();
        DestroyWindow(hwnd_);
        return chosen_;
    }

private:
    static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
        if (m == WM_NCCREATE) {
            SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams);
            ((List*)((CREATESTRUCTW*)l)->lpCreateParams)->hwnd_ = h;
        }
        auto* self = (List*)GetWindowLongPtrW(h, GWLP_USERDATA);
        return self ? self->Handle(m, w, l) : DefWindowProcW(h, m, w, l);
    }

    void Loop() {
        bool* before = g.listDone;
        g.listDone = &done_;
        const HWND active = GetActiveWindow();
        const UINT_PTR timer = SetTimer(hwnd_, 1, 100, nullptr);  // another program comes to the front without a message to us
        MSG m;
        while (!done_) {
            if (GetMessageW(&m, nullptr, 0, 0) <= 0) {
                PostQuitMessage((int)m.wParam);
                break;
            }
            const bool mine = m.hwnd == hwnd_;
            if (mine && m.message == WM_TIMER && m.wParam == timer) {
                if (GetActiveWindow() != active) done_ = true;
                continue;
            }
            switch (m.message) {
                case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: case WM_XBUTTONDOWN: case WM_LBUTTONDBLCLK: case WM_RBUTTONDBLCLK:
                case WM_NCLBUTTONDOWN: case WM_NCRBUTTONDOWN: case WM_NCMBUTTONDOWN: case WM_NCLBUTTONDBLCLK: {
                    if (mine) break;
                    done_ = true;
                    const RECT b = OnScreen(at_, button_);
                    // It still goes to what is there, except for the button, which would open the list again.
                    if (!PtInRect(&b, m.pt) || (m.message != WM_LBUTTONDOWN && m.message != WM_LBUTTONDBLCLK)) PostMessageW(m.hwnd, m.message, m.wParam, m.lParam);
                    continue;
                }
                case WM_MOUSEMOVE: case WM_NCMOUSEMOVE: if (mine) break; continue;  // no button below lights up
                case WM_MOUSEWHEEL: Wheel(GET_WHEEL_DELTA_WPARAM(m.wParam)); continue;
                case WM_KEYDOWN: if (!Key(m.wParam)) TranslateMessage(&m); continue;
                case WM_SYSKEYDOWN:
                    done_ = true;
                    if (m.wParam != VK_MENU && m.wParam != VK_F10) PostMessageW(m.hwnd, m.message, m.wParam, m.lParam);
                    continue;
                case WM_CHAR: Typed((wchar_t)m.wParam); continue;
            }
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        g.listDone = before;
    }

    // ---- Rows ----

    int Total() const { return (rows_.empty() ? Pad() : rows_.back().y + rows_.back().h) + Pad(); }
    int Page() const {
        RECT r;
        GetClientRect(hwnd_, &r);
        return r.bottom;
    }
    int Width() const {
        int text = 0, keys = 0;
        HDC dc = GetDC(nullptr);
        for (auto& r : rows_) {
            text = std::max(text, TextWidth(dc, r.text, r.strong ? g.bold : g.font));
            if (!r.keys.empty()) keys = std::max(keys, TextWidth(dc, r.keys, g.font) + S(28));
            if (r.sub) keys = std::max(keys, S(28));
        }
        ReleaseDC(nullptr, dc);
        return S(36) + (icon_ ? IconW() : 0) + text + keys + S(18);
    }
    int At(int y) const {
        y += pos_;
        for (size_t i = 0; i < rows_.size(); ++i) if (y >= rows_[i].y && y < rows_[i].y + rows_[i].h) return rows_[i].off ? -1 : (int)i;
        return -1;
    }
    void Choose(int i) {
        if (i < 0) return;
        Row& r = rows_[(size_t)i];
        cursor_ = i;
        if (toggle_ && !r.sub) {
            r.on = toggle_(r.id);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
        chosen_ = &r;
        done_ = true;
    }
    void Select(int i) {
        if (i == cursor_) return;
        cursor_ = i;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
    // The first row that can be chosen from i on, or else the last one before it.
    void Move(int i, int step) {
        const int n = (int)rows_.size();
        i = std::clamp(i, 0, std::max(0, n - 1));
        int k = i;
        while (k >= 0 && k < n && rows_[(size_t)k].off) k += step;
        if (k < 0 || k >= n) for (k = i; k >= 0 && k < n && rows_[(size_t)k].off;) k -= step;
        if (k < 0 || k >= n) return;
        Select(k);
        const Row& r = rows_[(size_t)k];
        int top = r.y, end = r.y + r.h;
        for (int h = k - 1; h >= 0 && rows_[(size_t)h].off; --h) top = rows_[(size_t)h].y;  // its heading as well
        if (top <= RowH()) top = 0;
        if (pos_ > top) Scroll(top);
        else if (end + Pad() > pos_ + Page()) Scroll(end + Pad() - Page());
    }

    // ---- Input ----

    void Scroll(int to) {
        pos_ = std::clamp(to, 0, std::max(0, Total() - Page()));
        SCROLLINFO s{sizeof s, SIF_RANGE | SIF_PAGE | SIF_POS, 0, Total() - 1, (UINT)Page(), pos_, 0};
        SetBar(hwnd_, SB_VERT, s);
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
    void Wheel(int delta) {
        wheel_ += delta * 3 * RowH();  // touchpads send small steps
        const int d = wheel_ / WHEEL_DELTA;
        wheel_ -= d * WHEEL_DELTA;
        Scroll(pos_ - d);
        POINT p;
        GetCursorPos(&p);
        RECT r;
        ScreenToClient(hwnd_, &p);
        GetClientRect(hwnd_, &r);
        if (PtInRect(&r, p)) Select(At(p.y));
    }
    bool Key(WPARAM vk) {
        const int n = (int)rows_.size(), page = std::max(1, Page() / RowH() - 1);
        switch (vk) {
            case VK_ESCAPE: case VK_F10: case VK_TAB: done_ = true; return true;
            case VK_RETURN: case VK_SPACE: Choose(cursor_); return true;
            case VK_UP: Move(cursor_ < 0 ? n - 1 : cursor_ == First() ? n - 1 : cursor_ - 1, -1); return true;
            case VK_DOWN: Move(cursor_ < 0 || cursor_ == Last() ? 0 : cursor_ + 1, 1); return true;
            case VK_PRIOR: Move(cursor_ - page, -1); return true;
            case VK_NEXT: Move(cursor_ + page, 1); return true;
            case VK_HOME: Move(0, 1); return true;
            case VK_END: Move(n - 1, -1); return true;
        }
        return false;
    }
    int First() const { for (size_t i = 0; i < rows_.size(); ++i) if (!rows_[i].off) return (int)i; return -1; }
    int Last() const { for (size_t i = rows_.size(); i-- > 0;) if (!rows_[i].off) return (int)i; return -1; }
    void Typed(wchar_t c) {
        if (LRESULT r = MenuKey(menu_, c); HIWORD(r) == MNC_EXECUTE) return Choose(LOWORD(r));
        auto same = [](wchar_t a, wchar_t b) { return CharUpperW((LPWSTR)(ULONG_PTR)a) == CharUpperW((LPWSTR)(ULONG_PTR)b); };
        for (size_t i = 0; i < rows_.size(); ++i) if (!rows_[i].off && rows_[i].key && same(rows_[i].key, c)) return Choose((int)i);
        // Without a letter of its own: the next one that begins with it.
        const int n = (int)rows_.size();
        for (int k = 1; k <= n; ++k) {
            const int i = (cursor_ + k + n) % n;
            if (!rows_[(size_t)i].off && !rows_[(size_t)i].text.empty() && same(rows_[(size_t)i].text[0], c)) return Move(i, 1);
        }
    }

    void Paint() {
        Painter p(hwnd_);
        const Theme& t = g.th;
        Fill(p.dc, p.rc, t.surface);
        for (size_t i = 0; i < rows_.size(); ++i) {
            const Row& r = rows_[i];
            RECT b{S(4), r.y - pos_, p.rc.right - S(4), r.y - pos_ + r.h};
            if (b.bottom <= 0 || b.top >= p.rc.bottom) continue;
            if (r.line) {
                const int y = (b.top + b.bottom) / 2;
                Fill(p.dc, {b.left + S(4), y, b.right - S(4), y + std::max(1, S(1))}, t.border);
                continue;
            }
            if ((int)i == cursor_) Round(p.dc, b, SelBack(true), SelBack(true), 3);
            const COLORREF ink = (int)i == cursor_ ? SelInk(true, t.text) : t.text;
            auto draw = [&](HBITMAP picture, int x) {
                BITMAP k{};
                GetObjectW(picture, sizeof k, &k);
                HDC mem = CreateCompatibleDC(p.dc);
                HGDIOBJ old = SelectObject(mem, picture);
                AlphaBlend(p.dc, x, (b.top + b.bottom - k.bmHeight) / 2, k.bmWidth, k.bmHeight, mem, 0, 0, k.bmWidth, k.bmHeight, {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA});
                SelectObject(mem, old);
                DeleteDC(mem);
            };
            if (r.picture) {
                draw(r.picture, b.left + S(8));
            } else if (r.on) {
                Text(p.dc, L"\xE73E", {b.left, b.top, b.left + S(32), b.bottom}, ink, g.caption, DT_CENTER);
            }
            int left = b.left + S(32);
            if (icon_ && !r.off) {  // the headings begin where the icons do
                const ListIcon i = icon_(r.id);
                if (i.picture) draw(i.picture, left);
                else if (i.glyph) Text(p.dc, std::wstring(1, i.glyph), {left, b.top, left + S(20), b.bottom}, ink, g.glyph, DT_CENTER);
                left += IconW();
            }
            const std::wstring keys = r.sub ? L"›" : r.keys;
            const int right = b.right - S(10), kw = keys.empty() ? 0 : std::min(TextWidth(p.dc, keys, g.font), (right - left) * 2 / 3);
            Text(p.dc, r.text, {left, b.top, right - (kw ? kw + S(12) : 0), b.bottom}, r.off ? t.dim : ink, r.strong ? g.bold : g.font);
            if (kw) Text(p.dc, keys, {right - kw, b.top, right, b.bottom}, r.off ? t.dim : ink, g.font, DT_RIGHT);
        }
    }

    LRESULT Handle(UINT m, WPARAM w, LPARAM l) {
        switch (m) {
            case WM_PAINT: Paint(); return 0;
            case WM_ERASEBKGND: return 1;
            case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
            case WM_VSCROLL: {
                SCROLLINFO s;
                if (!GetBar(hwnd_, SB_VERT, s)) return 0;
                switch (LOWORD(w)) {
                    case SB_LINEUP: Scroll(pos_ - RowH()); break;
                    case SB_LINEDOWN: Scroll(pos_ + RowH()); break;
                    case SB_PAGEUP: Scroll(pos_ - Page() + RowH()); break;
                    case SB_PAGEDOWN: Scroll(pos_ + Page() - RowH()); break;
                    case SB_THUMBTRACK: Scroll(s.nTrackPos); break;
                }
                return 0;
            }
            case WM_MOUSEMOVE: {
                POINT p;
                GetCursorPos(&p);
                if (p.x == last_.x && p.y == last_.y) return 0;  // not just because the list appeared or moved below it
                last_ = p;
                Select(At(GET_Y_LPARAM(l)));
                return 0;
            }
            case WM_LBUTTONDOWN:
            case WM_LBUTTONDBLCLK: pressed_ = At(GET_Y_LPARAM(l)); return 0;
            case WM_LBUTTONUP:
                if (int i = At(GET_Y_LPARAM(l)), was = pressed_; pressed_ = -1, i >= 0 && i == was) Choose(i);
                return 0;
        }
        return DefWindowProcW(hwnd_, m, w, l);
    }

    HMENU menu_;
    HWND at_, hwnd_ = nullptr;
    const RECT& button_;
    const std::function<bool(int)>& toggle_;
    const std::function<ListIcon(int)>& icon_;
    std::vector<Row> rows_;
    Row* chosen_ = nullptr;
    int cursor_ = -1, pressed_ = -1, pos_ = 0, wheel_ = 0;
    POINT last_{};
    bool done_ = false;
};

}  // namespace

int ListMenu(HMENU m, HWND owner, HWND at, const RECT& button, UINT align, const std::function<bool(int id)>& toggle,
             const std::function<ListIcon(int id)>& icon, int most) {
    List list(m, at, button, toggle, icon);
    Row* r = list.Show(owner, align, most);
    if (!r) return 0;
    return r->sub ? ListMenu(r->sub, owner, at, button, align, toggle, icon, most) : r->id;
}

bool NeedsList(HMENU m, HWND at, const RECT& button, UINT align) {
    int want = 2 * Pad();
    bool nested = false;
    for (auto& r : RowsOf(m)) {
        want += r.h;
        nested |= r.sub != nullptr;
    }
    const RECT b = OnScreen(at, button), work = WorkArea(b);
    if (nested) return want > work.bottom - work.top;  // better as a menu of Windows, which may cover the button
    return want > (align & TPM_BOTTOMALIGN ? b.top - work.top : work.bottom - b.bottom) - S(2);
}

}  // namespace ui
