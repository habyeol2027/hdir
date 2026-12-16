#include "ui/app.h"

#include <dwmapi.h>
#include <uxtheme.h>

#include <algorithm>
#include <map>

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
    t.dark = dark;
    if (dark) {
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
    if (pSetAppMode) pSetAppMode(dark ? 2 : 3);  // ForceDark : ForceLight
    if (pFlushMenus) pFlushMenus();
}

static int CALLBACK Found(const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM p) { *(bool*)p = true; return 0; }

void UpdateFonts() {
    for (HFONT* f : {&g.font, &g.bold, &g.glyph})
        if (*f) DeleteObject(*f);
    auto make = [](const wchar_t* face, int px, int weight) {
        return CreateFontW(-S(px), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, face);
    };
    g.font = make(L"Segoe UI", 12, FW_NORMAL);
    g.bold = make(L"Segoe UI", 12, FW_SEMIBOLD);
    bool fluent = false;  // Windows 11 only; Windows 10 has MDL2 with the same code points
    LOGFONTW lf{};
    lf.lfCharSet = DEFAULT_CHARSET;
    wcscpy(lf.lfFaceName, L"Segoe Fluent Icons");
    HDC dc = GetDC(nullptr);
    EnumFontFamiliesExW(dc, &lf, Found, (LPARAM)&fluent, 0);
    ReleaseDC(nullptr, dc);
    g.glyph = make(fluent ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets", 16, FW_NORMAL);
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
    SetWindowTheme(h, g.th.dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
}

void ApplyTitleBar(HWND h) {
    BOOL d = g.th.dark;
    DwmSetWindowAttribute(h, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &d, sizeof d);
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
    DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, err, 0, buf, 512, nullptr);
    std::wstring s(buf, n);
    s.erase(std::find_if(s.begin(), s.end(), [](wchar_t c) { return c == L'\r' || c == L'\n'; }), s.end());
    return s.empty() ? L"오류 " + std::to_wstring(err) : s;
}

void ShowStatus(const std::wstring& t) {
    auto* p = new std::wstring(t);
    if (!PostMessageW(g.main, WM_APP_MESSAGE, 0, (LPARAM)p)) delete p;
}

}  // namespace ui
