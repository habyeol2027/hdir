#include "ui/dialog.h"

#include <algorithm>

#include "core/i18n.h"
#include "ui/widgets.h"

namespace ui {

using core::Tr;

enum { ID_INPUT = 900, ID_CHECK, ID_CHECK_TEXT, ID_PROBLEM, ID_LINK };
constexpr wchar_t kDot = L'●';

namespace {
struct State {
    Dialog& d;
    HWND hwnd = nullptr, input = nullptr, check = nullptr, problem = nullptr, link = nullptr;
    HFONT linkFont = nullptr;
    HICON picture = nullptr;
    RECT pictureAt{};
    int result = 0;
    bool done = false;
};
}  // namespace

static void Choose(State& s, int id) {
    if (s.input) {
        std::wstring t(GetWindowTextLengthW(s.input), L'\0');
        GetWindowTextW(s.input, t.data(), (int)t.size() + 1);
        if (id == s.d.defaultId && s.d.validate) {
            std::wstring why = s.d.validate(t);
            if (!why.empty()) {
                SetWindowTextW(s.problem, why.c_str());
                SetFocus(s.input);
                return;
            }
        }
        s.d.input = t;
    }
    if (s.check) s.d.checked = SendMessageW(s.check, BM_GETCHECK, 0, 0) == BST_CHECKED;
    s.result = id;
    s.done = true;
}

static LRESULT CALLBACK DlgProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCREATE) SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams);
    auto* s = (State*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (!s) return DefWindowProcW(h, m, w, l);
    const Theme& t = g.th;
    switch (m) {
        case WM_ERASEBKGND: {
            RECT r;
            GetClientRect(h, &r);
            Fill((HDC)w, r, t.window);
            const RECT& p = s->pictureAt;
            if (s->picture) DrawIconEx((HDC)w, p.left, p.top, s->picture, p.right - p.left, p.bottom - p.top, 0, nullptr, DI_NORMAL);
            return 1;
        }
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
        case WM_CTLCOLOREDIT: {
            COLORREF bg = m == WM_CTLCOLOREDIT ? t.surface : t.window;
            SetTextColor((HDC)w, (HWND)l == s->problem ? (t.dark ? RGB(255, 153, 164) : RGB(196, 43, 28)) : t.text);
            SetBkColor((HDC)w, bg);
            SetDCBrushColor((HDC)w, bg);
            return (LRESULT)GetStockObject(DC_BRUSH);
        }
        case WM_DRAWITEM: {
            auto& di = *(DRAWITEMSTRUCT*)l;
            if (di.CtlID != ID_LINK) break;
            Fill(di.hDC, di.rcItem, t.window);
            SetBkMode(di.hDC, TRANSPARENT);
            SetTextColor(di.hDC, t.accent);
            HGDIOBJ old = SelectObject(di.hDC, s->linkFont);
            RECT r = di.rcItem;
            DrawTextW(di.hDC, s->d.link.c_str(), -1, &r, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
            SelectObject(di.hDC, old);
            if ((di.itemState & ODS_FOCUS) && !(di.itemState & ODS_NOFOCUSRECT)) {
                SetTextColor(di.hDC, t.text);
                SetBkColor(di.hDC, t.window);
                DrawFocusRect(di.hDC, &di.rcItem);
            }
            return TRUE;
        }
        case WM_SETCURSOR:
            if (!s->link || (HWND)w != s->link) break;
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        case DM_GETDEFID: return MAKELRESULT(s->link && GetFocus() == s->link ? ID_LINK : s->d.defaultId, DC_HASDEFID);  // Enter
        case WM_COMMAND: {
            int id = LOWORD(w);
            if (id == ID_INPUT && HIWORD(w) == EN_CHANGE) SetWindowTextW(s->problem, L"");
            if (id == ID_CHECK && HIWORD(w) == BN_CLICKED && s->d.secret) {
                SendMessageW(s->input, EM_SETPASSWORDCHAR, SendMessageW(s->check, BM_GETCHECK, 0, 0) == BST_CHECKED ? 0 : kDot, 0);
                InvalidateRect(s->input, nullptr, TRUE);
            }
            if (id == ID_CHECK_TEXT && HIWORD(w) == STN_CLICKED) SendMessageW(s->check, BM_CLICK, 0, 0);
            if (HIWORD(w) != BN_CLICKED) return 0;
            if (id == ID_LINK) {
                ShellExecuteW(h, L"open", s->d.link.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                return 0;
            }
            for (auto& b : s->d.buttons) if (b.id == id) { Choose(*s, id); return 0; }
            if (id == IDCANCEL) Choose(*s, IDCANCEL);
            return 0;
        }
        case WM_CLOSE: Choose(*s, IDCANCEL); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int RunDialog(HWND mainWindow, Dialog& d) {
    static ATOM cls = [] {
        WNDCLASSW wc{};
        wc.lpfnWndProc = DlgProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"HDirDialog";
        return RegisterClassW(&wc);
    }();
    if (d.secret) d.check = Tr(L"Show the password");
    mainWindow = GetAncestor(mainWindow, GA_ROOT);  // of a tab, the window it is in
    HWND owner = GetLastActivePopup(mainWindow);  // a question can arrive while another one is open
    HINSTANCE inst = GetModuleHandleW(nullptr);
    State s{d};

    // Measure first
    int pad = S(20), W = S(440);
    HDC dc = GetDC(owner);
    std::vector<int> bw;
    int total = 0;
    for (auto& b : d.buttons) {
        bw.push_back(std::max(S(84), TextWidth(dc, b.text, g.font) + S(28)));
        total += bw.back() + S(8);
    }
    W = std::max({W, 2 * pad + total - S(8), 2 * pad + S(24) + TextWidth(dc, d.check, g.font)});  // some languages are long
    int inner = W - 2 * pad;
    int side = d.picture ? S(96) : 0, textX = pad;
    if (side) s.picture = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(d.picture), IMAGE_ICON, side, side, LR_DEFAULTCOLOR);
    if (s.picture) {
        s.pictureAt = {pad, pad, pad + side, pad + side};
        textX += side + S(20);
    } else {
        side = 0;
    }
    SIZE link{};
    if (!d.link.empty()) {
        LOGFONTW lf{};
        GetObjectW(g.font, sizeof lf, &lf);
        lf.lfUnderline = TRUE;
        s.linkFont = CreateFontIndirectW(&lf);
        link = {TextWidth(dc, d.link, s.linkFont) + S(2), S(22)};
        W = std::max(W, textX + (int)link.cx + pad);
        inner = W - 2 * pad;
    }
    const int linkGap = link.cy ? S(10) : 0;
    int textW = pad + inner - textX;
    HGDIOBJ old = SelectObject(dc, g.font);
    RECT tr{0, 0, textW, 0};
    DrawTextW(dc, d.text.c_str(), -1, &tr, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX | DT_EDITCONTROL);
    SelectObject(dc, old);
    ReleaseDC(owner, dc);
    const int textH = tr.bottom + linkGap + link.cy, top = std::max(textH, side);  // the text is centred beside the picture
    int H = pad + top + S(14) + (d.hasInput ? S(28) + S(26) : 0) + (d.check.empty() ? 0 : S(30)) + S(30) + pad;

    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    RECT wr{0, 0, W, H}, o;
    AdjustWindowRectExForDpi(&wr, style, FALSE, 0, g.dpi);
    GetWindowRect(mainWindow, &o);
    int ww = wr.right - wr.left, wh = wr.bottom - wr.top;
    s.hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, MAKEINTATOM(cls), d.title.c_str(), style,
                             (o.left + o.right - ww) / 2, (o.top + o.bottom - wh) / 2, ww, wh, owner, nullptr, inst, &s);
    if (!s.hwnd) {
        if (s.linkFont) DeleteObject(s.linkFont);
        if (s.picture) DestroyIcon(s.picture);
        return IDCANCEL;
    }
    ApplyTitleBar(s.hwnd);

    auto add = [&](const wchar_t* c, const std::wstring& text, DWORD st, int x, int y, int w, int h, int id, DWORD ex = 0) {
        HWND k = CreateWindowExW(ex, c, text.c_str(), WS_CHILD | WS_VISIBLE | st, x, y, w, h, s.hwnd, (HMENU)(INT_PTR)id, inst, nullptr);
        SendMessageW(k, WM_SETFONT, (WPARAM)g.font, 0);
        ApplyThemeTo(k);
        return k;
    };
    int y = pad;
    add(L"STATIC", d.text, SS_NOPREFIX | SS_EDITCONTROL, textX, y + (top - textH) / 2, textW, tr.bottom, -1);
    if (link.cy) s.link = add(L"BUTTON", d.link, WS_TABSTOP | BS_OWNERDRAW, textX, y + (top - textH) / 2 + tr.bottom + linkGap, link.cx, link.cy, ID_LINK);
    y += top + S(14);
    if (d.hasInput) {
        s.input = add(L"EDIT", d.input, WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL | (d.secret ? ES_PASSWORD : 0), pad, y, inner, S(26), ID_INPUT);
        if (d.secret) SendMessageW(s.input, EM_SETPASSWORDCHAR, kDot, 0);
        SendMessageW(s.input, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(S(4), S(4)));
        y += S(28);
        s.problem = add(L"STATIC", d.problem, SS_NOPREFIX | SS_ENDELLIPSIS, pad, y + S(3), inner, S(18), ID_PROBLEM);
        y += S(26);
    }
    if (!d.check.empty()) {
        s.check = add(L"BUTTON", L"", WS_TABSTOP | BS_AUTOCHECKBOX, pad, y, S(18), S(20), ID_CHECK);
        SendMessageW(s.check, BM_SETCHECK, d.checked ? BST_CHECKED : BST_UNCHECKED, 0);
        add(L"STATIC", d.check, SS_NOTIFY | SS_NOPREFIX, pad + S(22), y + S(2), inner - S(22), S(18), ID_CHECK_TEXT);
        y += S(30);
    }
    int x = W - pad - total + S(8);
    HWND focus = s.input;
    for (size_t i = 0; i < d.buttons.size(); ++i) {
        bool def = d.buttons[i].id == d.defaultId;
        HWND b = add(L"BUTTON", d.buttons[i].text, WS_TABSTOP | (def ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON), x, y, bw[i], S(30), d.buttons[i].id);
        if (def && !focus) focus = b;
        x += bw[i] + S(8);
    }

    EnableWindow(owner, FALSE);
    ShowWindow(s.hwnd, SW_SHOW);
    if (s.input) SendMessageW(s.input, EM_SETSEL, 0, -1);
    SetFocus(focus);
    MSG m;
    while (!s.done) {
        BOOL r = GetMessageW(&m, nullptr, 0, 0);
        if (r <= 0) {  // the program is closing
            if (r == 0) PostQuitMessage((int)m.wParam);
            s.result = IDCANCEL;
            break;
        }
        if (!IsDialogMessageW(s.hwnd, &m)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
    EnableWindow(owner, TRUE);  // before the dialog goes, or another program gets the focus
    DestroyWindow(s.hwnd);
    if (s.linkFont) DeleteObject(s.linkFont);
    if (s.picture) DestroyIcon(s.picture);
    return s.result;
}

}  // namespace ui
