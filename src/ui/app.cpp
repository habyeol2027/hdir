#include "ui/app.h"

#include <dwmapi.h>
#include <uxtheme.h>

#include <algorithm>
#include <iterator>
#include <map>

#include "core/i18n.h"

namespace ui {

App g;

// Dark scroll bars and menus have no documented API. These uxtheme ordinals have been
// stable since Windows 10 1903 (build 18362); on older builds the controls stay light.
static BOOL(WINAPI* pAllowDark)(HWND, BOOL);
static int(WINAPI* pSetAppMode)(int);
static void(WINAPI* pFlushMenus)();

void InitDarkMode() {
    auto ver = (LONG(WINAPI*)(OSVERSIONINFOW*))(void*)GetProcAddress(GetModuleHandleW(L"ntdll"), "RtlGetVersion");
    OSVERSIONINFOW v{};
    v.dwOSVersionInfoSize = sizeof v;
    if (!ver || ver(&v) != 0 || v.dwBuildNumber < 18362) return;
    HMODULE m = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!m) return;
    pAllowDark = (decltype(pAllowDark))(void*)GetProcAddress(m, MAKEINTRESOURCEA(133));
    pSetAppMode = (decltype(pSetAppMode))(void*)GetProcAddress(m, MAKEINTRESOURCEA(135));
    pFlushMenus = (decltype(pFlushMenus))(void*)GetProcAddress(m, MAKEINTRESOURCEA(136));
}

void UpdateTheme() {
    bool dark = g.mode == ThemeMode::Dark;
    if (g.mode == ThemeMode::System) {
        DWORD light = 1, n = sizeof light;
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &n);
        dark = !light;
    }
    Theme& t = g.th;
    // window, surface, text, dim, border, accent, accentBg, inactiveBg, hover
    static const struct { bool dark; unsigned c[9]; } kColours[] = {
        {true, {0x10294F, 0x163463, 0xEAF1FB, 0xA9C0DF, 0x335688, 0x6CC0FF, 0x245A9A, 0x23487D, 0x1C3E72}},   // DeepBlue
        {true, {0x2E3440, 0x343B49, 0xECEFF4, 0xACB7C9, 0x4C566A, 0x9AD4E4, 0x2F5266, 0x434C5E, 0x3B4353}},   // Nord
        {true, {0x14231C, 0x1A2D24, 0xE4F0E8, 0x9DB8A8, 0x2F4A3C, 0x6FD08C, 0x24573A, 0x274435, 0x203829}},   // Forest
        {true, {0x1E1A2E, 0x262139, 0xECE8F8, 0xABA2C8, 0x40385E, 0xB69CFF, 0x47387A, 0x383057, 0x2F294A}},   // Purple
        {false, {0xF1E7D6, 0xFBF5EA, 0x3B3024, 0x75644E, 0xD9C9AF, 0xA84F14, 0xF3D6B5, 0xE6D9C3, 0xF5ECDC}},  // Sepia
        {false, {0xE1ECF8, 0xFAFCFF, 0x1B2A3D, 0x52677F, 0xBFD2E7, 0x1565C0, 0xC3DDF9, 0xD2E2F4, 0xEDF5FD}},  // Sky
    };
    static_assert(std::size(kColours) + (int)ThemeMode::DeepBlue == kThemes);
    if (int i = (int)g.mode - (int)ThemeMode::DeepBlue; i >= 0) {
        COLORREF* to[] = {&t.window, &t.surface, &t.text, &t.dim, &t.border, &t.accent, &t.accentBg, &t.inactiveBg, &t.hover};
        for (int k = 0; k < 9; ++k) {
            unsigned c = kColours[i].c[k];
            *to[k] = RGB(c >> 16, c >> 8 & 255, c & 255);
        }
        dark = kColours[i].dark;
    } else if (dark) {
        t.window = RGB(32, 32, 32);    t.surface = RGB(40, 40, 40);
        t.text = RGB(240, 240, 240);   t.dim = RGB(165, 165, 165);
        t.border = RGB(64, 64, 64);    t.accent = RGB(76, 194, 255);
        t.accentBg = RGB(28, 66, 92);  t.inactiveBg = RGB(56, 56, 56);
        t.hover = RGB(50, 50, 50);
    } else {
        t.window = RGB(243, 243, 243); t.surface = RGB(255, 255, 255);
        t.text = RGB(28, 28, 28);      t.dim = RGB(100, 100, 100);
        t.border = RGB(218, 218, 218); t.accent = RGB(0, 103, 192);
        t.accentBg = RGB(205, 230, 250); t.inactiveBg = RGB(232, 232, 232);
        t.hover = RGB(243, 246, 249);
    }
    if (g.style == Style::Classic) {  // the grey of old Windows, whatever the theme
        t.window = RGB(212, 208, 200);  t.surface = RGB(255, 255, 255);
        t.text = RGB(0, 0, 0);          t.dim = RGB(96, 96, 96);
        t.border = RGB(128, 128, 128);  t.accent = RGB(10, 36, 106);
        t.accentBg = RGB(166, 202, 240); t.inactiveBg = RGB(226, 223, 216);
        t.hover = RGB(236, 242, 250);
        dark = false;
    }
    t.dark = dark;
    // Clear lines: lines that stand out more, as every button has one
    if (g.style == Style::Lines) t.border = RGB((GetRValue(t.border) * 3 + GetRValue(t.dim)) / 4, (GetGValue(t.border) * 3 + GetGValue(t.dim)) / 4,
                                                (GetBValue(t.border) * 3 + GetBValue(t.dim)) / 4);
    if (pSetAppMode) pSetAppMode(dark ? 2 : 3);  // ForceDark : ForceLight
    if (pFlushMenus) pFlushMenus();
}

static int CALLBACK Found(const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM p) { *(bool*)p = true; return 0; }

static bool HasFont(const wchar_t* face) {
    bool found = false;
    LOGFONTW lf{};
    lf.lfCharSet = DEFAULT_CHARSET;
    wcscpy(lf.lfFaceName, face);
    HDC dc = GetDC(nullptr);
    EnumFontFamiliesExW(dc, &lf, Found, (LPARAM)&found, 0);
    ReleaseDC(nullptr, dc);
    return found;
}

static const wchar_t* fontOf = nullptr;  // the language font last asked for

void UpdateFonts() {
    for (HFONT* f : {&g.font, &g.bold, &g.glyph, &g.smallGlyph, &g.caption, &g.arrow})
        if (*f) DeleteObject(*f);
    auto make = [](const wchar_t* face, int px, int weight, DWORD quality = CLEARTYPE_QUALITY) {
        return CreateFontW(-S(px), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, quality, 0, face);
    };
    const wchar_t* face = fontOf = core::CurrentLanguage().font;
    if (wcscmp(face, L"Segoe UI") && !HasFont(face)) face = L"Segoe UI";
    g.font = make(face, 12, FW_NORMAL);
    g.bold = make(face, 12, FW_SEMIBOLD);
    bool fluent = HasFont(L"Segoe Fluent Icons");  // Windows 11 only; Windows 10 has MDL2 with the same code points
    g.glyph = make(fluent ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets", 16, FW_NORMAL);
    g.smallGlyph = make(fluent ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets", 13, FW_NORMAL, ANTIALIASED_QUALITY);  // no coloured fringes on thin lines
    g.caption = make(fluent ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets", 10, FW_NORMAL);
    g.arrow = make(L"Segoe UI Symbol", 20, FW_NORMAL);  // with the filled arrows ➡ and ⬅
}

void ChangeLanguageFont() {
    if (fontOf && !wcscmp(fontOf, core::CurrentLanguage().font)) return;
    HFONT old = g.font;
    UpdateFonts();
    EnumThreadWindows(GetCurrentThreadId(), [](HWND h, LPARAM p) {
        EnumChildWindows(h, [](HWND c, LPARAM p) {
            if ((HFONT)SendMessageW(c, WM_GETFONT, 0, 0) != (HFONT)p) return TRUE;
            bool edit = SendMessageW(c, WM_GETDLGCODE, 0, 0) & DLGC_HASSETSEL;
            LRESULT margins = edit ? SendMessageW(c, EM_GETMARGINS, 0, 0) : 0;
            SendMessageW(c, WM_SETFONT, (WPARAM)g.font, 0);
            if (edit) SendMessageW(c, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, margins);  // a new font resets them
            return TRUE;
        }, p);
        return TRUE;
    }, (LPARAM)old);
}

void ScaleWindow(HWND h, UINT oldDpi) {
    WINDOWPLACEMENT p{};
    p.length = sizeof p;
    if (!GetWindowPlacement(h, &p)) return;
    RECT& r = p.rcNormalPosition;
    r.right = r.left + MulDiv(r.right - r.left, (int)g.dpi, (int)oldDpi);
    r.bottom = r.top + MulDiv(r.bottom - r.top, (int)g.dpi, (int)oldDpi);
    if (p.showCmd == SW_SHOWMINIMIZED) p.showCmd = SW_SHOWMINNOACTIVE;
    else if (p.showCmd == SW_SHOWNORMAL) p.showCmd = SW_SHOWNOACTIVATE;
    SetWindowPlacement(h, &p);
}

void ApplyThemeTo(HWND h) {
    if (pAllowDark) pAllowDark(h, g.th.dark);
    if (Classic()) SetWindowTheme(h, L"", L"");  // buttons, check boxes and fields as in old Windows
    else SetWindowTheme(h, g.th.dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
}

void ApplyTitleBar(HWND h) {
    BOOL d = g.th.dark;
    DwmSetWindowAttribute(h, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &d, sizeof d);
    // The themes with colours of their own extend to the title bar. Windows 10 ignores this.
    bool own = g.mode >= ThemeMode::DeepBlue;
    COLORREF back = own ? g.th.window : 0xFFFFFFFF /* DWMWA_COLOR_DEFAULT */, text = own ? g.th.text : 0xFFFFFFFF;
    if (Classic()) back = g.th.accent, text = RGB(255, 255, 255);  // the dark blue title bar
    DwmSetWindowAttribute(h, 35 /* DWMWA_CAPTION_COLOR */, &back, sizeof back);
    DwmSetWindowAttribute(h, 36 /* DWMWA_TEXT_COLOR */, &text, sizeof text);
}

static int TypeIcon(const wchar_t* name, DWORD attr) {
    SHFILEINFOW fi{};
    HIMAGELIST il = (HIMAGELIST)SHGetFileInfoW(name, attr, &fi, sizeof fi,
        SHGFI_USEFILEATTRIBUTES | SHGFI_SYSICONINDEX | SHGFI_SMALLICON);
    if (il) g.icons = il;
    return fi.iIcon;
}

int IconFor(const core::Entry& e) {
    static int folder = TypeIcon(L"folder", FILE_ATTRIBUTE_DIRECTORY);
    static std::map<std::wstring, int> cache;  // by extension: the file itself is never opened
    if (e.place == core::Entry::Computer) {
        static int computer = StockIcon(SIID_DESKTOPPC);
        return computer;
    }
    if (e.place == core::Entry::Share) {
        static int share = StockIcon(SIID_DRIVENET);
        return share;
    }
    if (e.isDir()) return folder;
    std::wstring x = e.ext();
    CharLowerBuffW(x.data(), (DWORD)x.size());
    auto it = cache.find(x);
    if (it == cache.end()) it = cache.emplace(x, TypeIcon((L"f" + x).c_str(), FILE_ATTRIBUTE_NORMAL)).first;
    return it->second;
}

int StockIcon(SHSTOCKICONID id) {
    SHSTOCKICONINFO si{};
    si.cbSize = sizeof si;
    return SUCCEEDED(SHGetStockIconInfo(id, SHGSI_SYSICONINDEX | SHGSI_SMALLICON, &si)) ? si.iSysImageIndex : 0;
}

std::wstring ErrorText(DWORD err) {
    wchar_t buf[512];
    const DWORD from = FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS;
    DWORD n = FormatMessageW(from, nullptr, err, core::CurrentLanguage().windows, buf, 512, nullptr);
    if (!n) n = FormatMessageW(from, nullptr, err, 0, buf, 512, nullptr);  // Windows has only the languages installed
    std::wstring s(buf, n);
    s.erase(std::find_if(s.begin(), s.end(), [](wchar_t c) { return c == L'\r' || c == L'\n'; }), s.end());
    return s.empty() ? core::Tr(L"Error {0}", err) : s;
}

std::wstring FileTypes(std::initializer_list<std::pair<std::wstring, const wchar_t*>> types) {
    std::wstring s;
    for (auto& [name, pattern] : types) s += name + L" (" + pattern + L")" + L'\0' + pattern + L'\0';
    return s + L'\0';
}

void RoundCorners(HWND h) {
    int corner = g.style == Style::Standard ? 3 : 1;  // DWMWCP_ROUNDSMALL, DWMWCP_DONOTROUND
    DwmSetWindowAttribute(h, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &corner, sizeof corner);
    DwmSetWindowAttribute(h, 34 /* DWMWA_BORDER_COLOR */, &g.th.border, sizeof g.th.border);
}

// A menu runs a message loop of its own, which does not end when its window is destroyed. The code that
// opened the menu goes on after it as well, and must still find its window.
bool CloseMenuFirst(HWND h) {
    if (g.listDone) {
        *g.listDone = true;
        PostMessageW(h, WM_CLOSE, 0, 0);
        return true;
    }
    GUITHREADINFO i{};
    i.cbSize = sizeof i;
    if (!GetGUIThreadInfo(GetCurrentThreadId(), &i) || !(i.flags & GUI_INMENUMODE)) return false;
    EndMenu();
    PostMessageW(h, WM_CLOSE, 0, 0);
    return true;
}

void ShowStatus(const std::wstring& t) {
    auto* p = new std::wstring(t);
    if (!PostMessageW(g.main, WM_APP_MESSAGE, 0, (LPARAM)p)) delete p;
}

}  // namespace ui
