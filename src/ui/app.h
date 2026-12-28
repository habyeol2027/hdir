#pragma once
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>

#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include "core/dir_listing.h"
#include "core/remote.h"

namespace ui {

struct Theme {
    bool dark = false;
    COLORREF window, surface, text, dim, border, accent, accentBg, inactiveBg, hover;
};
enum class Style { Standard, Lines, Classic };  // how the bars and buttons are drawn; the settings hold the number
constexpr int kStyles = 3;
enum class ThemeMode { System, Light, Dark, DeepBlue, Nord, Forest, Purple, Sepia, Sky };  // the settings hold the number
constexpr int kThemes = 9;

constexpr int kDiffText = 12, kDiffTextMin = 8, kDiffTextMax = 40;  // as large as the rest of the program, unless changed
constexpr int kViewText = 14;  // of the viewer, with the same limits

struct Favourite { std::wstring label, path; };

// State shared by every window.
struct App {
    Theme th{};
    ThemeMode mode = ThemeMode::System;
    Style style = Style::Standard;
    UINT dpi = 96;
    HFONT font = nullptr, bold = nullptr, glyph = nullptr, smallGlyph = nullptr, caption = nullptr;  // smallGlyph: on small buttons  // caption: small glyphs, to close the window and such
    HIMAGELIST icons = nullptr;  // owned by the shell
    int thumb = 128;  // size of thumbnails when they are turned on, in 96-DPI pixels
    bool showHidden = false, git = true;
    bool favTree = false;  // opening a favorite also opens the folders above it under This PC
    bool pcNetwork = false;  // "Find on this PC" looks on the network drives too
    int diffText = kDiffText;         // the text of the text comparison, in 96-DPI pixels
    int viewText = kViewText;         // the same of the viewer and the previews
    bool pcCreated = false;    // the date created is shown there
    std::vector<int> pcWidths;  // of the columns there, as in Grid::widths
    std::vector<int> compareWidths;  // the same of the comparison of folders
    bool rightSelects = true;  // a right click marks a file, as in Total Commander; held for a second, it opens the menu
    int density = 0;  // of the rows in all lists: 0 normal, 1 dense, 2 very dense
    int margins = 0;  // around the bars: the toolbar, the tabs, the paths, the column heads and the status line. 0 normal, 1 narrow, 2 very narrow
    HWND main = nullptr;
    std::vector<Favourite> favs;
    std::vector<std::wstring> recent;  // folders opened in any panel, the latest first
    std::vector<core::RemoteServer> servers;  // those that the user has saved
    bool* listDone = nullptr;  // while a ListMenu is open: true ends it
};
extern App g;

inline int S(int px) { return MulDiv(px, (int)g.dpi, 96); }
inline bool Classic() { return g.style == Style::Classic; }
// A size that depends on the margins chosen in the View menu. veryNarrow -1: as narrow.
inline int Margin(int normal, int narrow, int veryNarrow = -1) { return S(g.margins == 2 && veryNarrow >= 0 ? veryNarrow : g.margins ? narrow : normal); }
// The size of a button or an icon in the bars: with very narrow margins, they are smaller as well.
inline int BarSize(int px) { return S(g.margins == 2 ? px * 4 / 5 : px); }
// The height of a row. The closest one leaves one pixel above and below the icons.
inline int RowHeight(int normal) { return S(g.density == 2 ? 18 : g.density ? 21 : normal); }

void InitDarkMode();               // before the first window is created
void UpdateTheme();                // recomputes g.th from g.mode and Windows
void UpdateFonts();                // after g.dpi changes
void ChangeLanguageFont();         // after the language changes, for all windows
bool CloseMenuFirst(HWND h);       // for WM_CLOSE. true: a menu was open, and WM_CLOSE comes again once it is gone
void ScaleWindow(HWND h, UINT oldDpi);  // resizes a window of its own after g.dpi changes
void ApplyThemeTo(HWND control);   // scroll bars and common controls
void ApplyTitleBar(HWND top);
void RoundCorners(HWND popup);      // with a thin frame, from Windows 11 on

int IconFor(const core::Entry& e);
int StockIcon(SHSTOCKICONID id);
std::wstring ErrorText(DWORD err);

inline std::wstring Keyed(const std::wstring& text, const wchar_t* keys) { return text + L"\t" + keys; }        // in a menu
inline std::wstring Tip(const std::wstring& text, const wchar_t* keys) { return text + L" (" + keys + L")"; }
std::wstring FileTypes(std::initializer_list<std::pair<std::wstring, const wchar_t*>> types);  // for lpstrFilter: name and pattern

// Posted to the main window; LPARAM is a new std::wstring.
constexpr UINT WM_APP_MESSAGE = WM_APP + 1;
// Said at the bottom of the main window for a while. Error: in red, and for longer. Passing: what goes on at the moment;
// it does not take the place of an error, nor does "", which ends it.
enum class Say { Info, Error, Passing };
void ShowStatus(const std::wstring& text, Say how = Say::Info);
inline void ShowError(const std::wstring& text) { ShowStatus(text, Say::Error); }

}  // namespace ui
