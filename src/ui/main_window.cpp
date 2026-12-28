#include "ui/main_window.h"

#include <commdlg.h>
#include <dbt.h>
#include <psapi.h>
#include <shlobj.h>
#include <windowsx.h>

#include <algorithm>
#include <array>
#include <memory>
#include <utility>

#include "core/command_line.h"
#include "core/i18n.h"
#include "core/remote_ops.h"
#include "core/columns.h"
#include "core/tab_widths.h"
#include "core/terminal.h"
#include "core/zip.h"
#include "ui/dialog.h"
#include "ui/palette.h"
#include "ui/quick_menu.h"
#include "ui/thumbs.h"
#include "ui/tool_window.h"
#include "ui/tools.h"
#include "ui/viewer.h"

namespace ui {
using namespace core;

enum Cmd {
    C_BACK = 100, C_FWD, C_REFRESH, C_MENU, C_SEARCH,
    C_VIEW, C_EDIT, C_COPY, C_MOVE, C_NEWDIR, C_DELETE,
    C_SWITCH, C_UP, C_ROOT, C_PATH, C_SIDEBAR, C_SWAP, C_HIDDEN, C_ROWS, C_ROWS_LAST = C_ROWS + 2,  // in the order of g.density
    C_MARGINS, C_MARGINS_LAST = C_MARGINS + 2, C_RIGHT_SELECTS, C_RIGHT_MENU, C_FAV_TREE, C_STYLE, C_STYLE_LAST = C_STYLE + kStyles - 1,  // in the order of Style
    C_TAB_NEW, C_TAB_CLOSE, C_TAB_NEXT, C_TAB_PREV, C_DRIVE_L, C_DRIVE_R,
    C_SORT_NAME, C_SORT_EXT, C_SORT_DATE, C_SORT_SIZE,
    C_THEME_SYS, C_THEME_LAST = C_THEME_SYS + kThemes - 1,  // in the order of ThemeMode
    C_LANG_SYS, C_LANG_LAST = C_LANG_SYS + 30,  // as Windows, then in the order of UiLanguages()
    C_RENAME, C_DELETE_FOREVER, C_UNDO, C_CANCEL_JOBS,
    C_FAVS, C_FILTER, C_CLIP_COPY, C_CLIP_CUT, C_PASTE, C_EDITOR, C_RESET,
    C_MULTI_RENAME, C_COMPARE, C_PACK, C_UNPACK,
    C_FIND, C_USAGE, C_QUICK, C_GIT,
    C_SELECT, C_DESELECT, C_INVERT, C_DIR_SIZES, C_NEWFILE, C_COPY_PATH, C_COPY_NAME, C_TERMINAL, C_RECENT,
    C_DIFF, C_THUMBS, C_TOOLBAR, C_TAB_OPEN, C_QUAD, C_SWAP_ROWS, C_SWITCH_BACK, C_PROPERTIES,
    C_PANEL, C_PANEL_LAST = C_PANEL + 3, C_SERVERS, C_DISCONNECT, C_QUICK_MENU, C_ABOUT,
    C_TAB_DIGIT, C_TAB_DIGIT_LAST = C_TAB_DIGIT + 9,  // Alt+0 to Alt+9
    C_KEYS, C_HASH, C_EXPORT, C_IMPORT, C_PC_SEARCH, C_PC_CLEAR,
    C_PREVIEW_BESIDE, C_PREVIEW_BELOW, C_PREVIEW_TWO
};
constexpr UINT WM_APP_REMOTE = WM_APP + 4;  // sent by worker threads; LPARAM is a RemoteAsk
enum { TIMER_MESSAGE = 1, TIMER_PROGRESS, TIMER_QUICK, TIMER_ICONS, TIMER_DRIVES };

// Names and shortcuts for the toolbar and for the menus.
static const struct { int id; Msg title, keys; } kCommands[] = {
    {C_SEARCH, Mark(L"Search for files"), L"Ctrl+F"},
    {C_PC_SEARCH, Mark(L"Find on this PC"), L"Ctrl+Shift+F"},
    {C_QUICK, Mark(L"Preview"), L"Ctrl+Q"},
    {C_MULTI_RENAME, Mark(L"Rename multiple files"), L"Ctrl+M"},
    {C_COMPARE, Mark(L"Compare the two folders"), L"Shift+F2"},
    {C_DIFF, Mark(L"Compare the text of two files"), L"Ctrl+F2"},
    {C_HASH, Mark(L"Calculate and check checksums"), L"Ctrl+Shift+K"},
    {C_USAGE, Mark(L"Disk usage"), L"Ctrl+Shift+D"},
    {C_SERVERS, Mark(L"Connect to a server"), L"Ctrl+K"},
    {C_PACK, Mark(L"Compress to ZIP"), L"Alt+F5"},
    {C_UNPACK, Mark(L"Extract archives"), L"Alt+F9"},
    {C_NEWFILE, Mark(L"Create a new file"), L"Ctrl+N"},
    {C_SELECT, Mark(L"Select by pattern"), L"Ctrl++"},
    {C_DESELECT, Mark(L"Deselect by pattern"), L"Ctrl+-"},
    {C_INVERT, Mark(L"Invert the selection"), L"Ctrl+I"},
    {C_DIR_SIZES, Mark(L"Calculate the size of all folders"), L"Alt+Shift+Enter"},
    {C_COPY_PATH, Mark(L"Copy the full path"), L"Ctrl+Shift+C"},
    {C_COPY_NAME, Mark(L"Copy the name only"), L"Alt+Shift+C"},
    {C_TERMINAL, Mark(L"Open a terminal here"), L"Ctrl+`"},
    {C_RECENT, Mark(L"Recent folders"), L"Alt+↓"},
    {C_UNDO, Mark(L"Undo"), L"Ctrl+Z"},
    {C_CLIP_COPY, Mark(L"Copy"), L"Ctrl+C"},
    {C_CLIP_CUT, Mark(L"Cut"), L"Ctrl+X"},
    {C_PASTE, Mark(L"Paste"), L"Ctrl+V"},
    {C_VIEW, Mark(L"View"), L"F3"},
    {C_EDIT, Mark(L"Edit"), L"F4"},
    {C_COPY, Mark(L"Copy to the other panel"), L"F6"},
    {C_MOVE, Mark(L"Move to the other panel"), L"Shift+F6"},
    {C_DELETE, Mark(L"Delete"), L"F8"},
    {C_PROPERTIES, Mark(L"Properties"), L"Alt+Enter"},
    {C_FAVS, Mark(L"Favorites"), L"Ctrl+D"},
    {C_FILTER, Mark(L"Quick filter"), L"Ctrl+S"},
    {C_SWAP, Mark(L"Swap the left and right panels"), L"Ctrl+U"},
    {C_SWAP_ROWS, Mark(L"Swap the upper and lower panels"), L"Ctrl+Shift+U"},
    {C_QUAD, Mark(L"Four panels"), L"Ctrl+Shift+Q"},
    {C_SORT_NAME, Mark(L"Sort by name"), L"Ctrl+F3"},
    {C_SORT_EXT, Mark(L"Sort by extension"), L"Ctrl+F4"},
    {C_SORT_DATE, Mark(L"Sort by date"), L"Ctrl+F5"},
    {C_SORT_SIZE, Mark(L"Sort by size"), L"Ctrl+F6"},
    {C_THUMBS, Mark(L"Thumbnails"), L"Ctrl+Shift+2"},
    {C_HIDDEN, Mark(L"Show hidden files"), L"Ctrl+H"},
    {C_GIT, Mark(L"Show the Git status"), L"Ctrl+G"},
    {C_NEWDIR, Mark(L"New folder"), L"F7"},
    {C_TOOLBAR, Mark(L"Show the toolbar"), L""},
    {C_EDITOR, Mark(L"Choose the editor (F4)"), L""},
    {C_EXPORT, Mark(L"Export the settings"), L""},
    {C_IMPORT, Mark(L"Import the settings"), L""},
    {C_PC_CLEAR, Mark(L"Delete the file list of this PC"), L""},
    {C_RESET, Mark(L"Reset all settings"), L""},
    {C_ABOUT, Mark(L"About HDir"), L""},
    {C_KEYS, Mark(L"Keyboard shortcuts"), L"F1"},
    {C_ROWS, Mark(L"Normal row spacing"), L""},
    {C_ROWS + 1, Mark(L"Dense row spacing"), L""},
    {C_ROWS + 2, Mark(L"Very dense row spacing"), L""},
    {C_MARGINS, Mark(L"Normal margins"), L""},
    {C_MARGINS + 1, Mark(L"Narrow margins"), L""},
    {C_MARGINS + 2, Mark(L"Very narrow margins"), L""},
    {C_PREVIEW_BESIDE, Mark(L"Preview on the left or right"), L""},
    {C_PREVIEW_BELOW, Mark(L"Preview above or below"), L""},
    {C_PREVIEW_TWO, Mark(L"Two previews with four panels"), L""},
    {C_RIGHT_SELECTS, Mark(L"Right click selects, holding it opens the menu"), L""},
    {C_RIGHT_MENU, Mark(L"Right click opens the menu"), L""},
    {C_FAV_TREE, Mark(L"Expand the folder tree for favorites"), L""},
    {C_STYLE, Mark(L"Standard design"), L""},
    {C_STYLE + 1, Mark(L"Clear lines design"), L""},
    {C_STYLE + 2, Mark(L"Classic design"), L""},
    {C_THEME_SYS, Mark(L"Follow the Windows theme"), L""},
    {C_THEME_SYS + 1, Mark(L"Light theme"), L""},
    {C_THEME_SYS + 2, Mark(L"Dark theme"), L""},
    {C_THEME_SYS + 3, Mark(L"Deep Blue theme"), L""},
    {C_THEME_SYS + 4, Mark(L"Nord theme"), L""},
    {C_THEME_SYS + 5, Mark(L"Forest theme"), L""},
    {C_THEME_SYS + 6, Mark(L"Purple Night theme"), L""},
    {C_THEME_SYS + 7, Mark(L"Sepia theme"), L""},
    {C_THEME_SYS + 8, Mark(L"Sky theme"), L""},
};
// The commands by subject. The main menu has all of them, and the toolbar offers its own in the same order and under the
// same names, so that what is learned in one place holds in the other. key: opens the group from the keyboard. 0: a line.
static const struct { Msg title; wchar_t key; std::vector<int> ids; } kGroups[] = {
    {Mark(L"File"), L'F', {C_NEWFILE, C_NEWDIR, 0, C_VIEW, C_EDIT, 0, C_COPY, C_MOVE, C_MULTI_RENAME, 0, C_PACK, C_UNPACK, 0, C_DELETE, 0, C_PROPERTIES}},
    {Mark(L"Edit"), L'E', {C_UNDO, 0, C_CLIP_CUT, C_CLIP_COPY, C_PASTE, C_COPY_PATH, 0, C_SELECT, C_DESELECT, C_INVERT}},
    {Mark(L"View"), L'V', {C_QUICK, C_PREVIEW_BESIDE, C_QUAD, C_SWAP, C_SWAP_ROWS, 0, C_THUMBS, C_HIDDEN, C_GIT, C_FILTER, 0, C_ROWS, C_MARGINS}},
    {Mark(L"Tools"), L'T', {C_SEARCH, C_PC_SEARCH, C_COMPARE, C_DIFF, C_HASH, 0, C_USAGE, C_DIR_SIZES, 0, C_TERMINAL, C_SERVERS}},
    {Mark(L"Settings"), L'S', {C_THEME_SYS, C_STYLE, C_LANG_SYS, 0, C_RIGHT_SELECTS, C_FAV_TREE, 0, C_TOOLBAR, C_EDITOR, 0, C_EXPORT, C_IMPORT, C_PC_CLEAR, C_RESET}},
};
static const int kUngrouped[] = {C_RECENT, C_FAVS};  // below the groups
static const int kAsking[] = {C_NEWFILE, C_NEWDIR, C_COPY, C_MOVE, C_MULTI_RENAME, C_PACK, C_UNPACK, C_SELECT, C_DESELECT,  // open a window first
                              C_SEARCH, C_PC_SEARCH, C_COMPARE, C_DIFF, C_HASH, C_USAGE, C_SERVERS, C_EDITOR, C_EXPORT, C_IMPORT, C_PC_CLEAR, C_RESET, C_RECENT, C_FAVS};
// Those that can be put on the toolbar. The names are in the users' settings, so they must never change.
// core/icon_art.cpp has an icon for each.
// Left out: those of kMoves, and what has a button in every panel: the quick filter and the thumbnails.
static const struct { int id; const wchar_t* name; } kTools[] = {
    {C_SEARCH, L"search"}, {C_PC_SEARCH, L"findpc"}, {C_QUICK, L"quickview"}, {C_MULTI_RENAME, L"multirename"},
    {C_COMPARE, L"compare"}, {C_DIFF, L"difftext"}, {C_HASH, L"checksum"},
    {C_USAGE, L"diskusage"}, {C_PACK, L"pack"}, {C_UNPACK, L"unpack"},
    {C_TERMINAL, L"terminal"}, {C_NEWFILE, L"newfile"}, {C_NEWDIR, L"newfolder"},
    {C_VIEW, L"view"}, {C_EDIT, L"edit"}, {C_COPY, L"copy"}, {C_MOVE, L"move"},
    {C_SELECT, L"select"}, {C_DESELECT, L"deselect"}, {C_INVERT, L"invert"},
    {C_DIR_SIZES, L"foldersizes"}, {C_COPY_PATH, L"copypath"},
    {C_CLIP_COPY, L"clipcopy"}, {C_CLIP_CUT, L"clipcut"}, {C_PASTE, L"paste"}, {C_DELETE, L"delete"},
    {C_UNDO, L"undo"}, {C_RECENT, L"recent"}, {C_FAVS, L"favourites"},
    {C_SWAP, L"swap"}, {C_SWAP_ROWS, L"swaprows"}, {C_QUAD, L"quad"}, {C_HIDDEN, L"hidden"},
    {C_GIT, L"git"}, {C_SERVERS, L"server"},
};
// At the left of the toolbar, where each can be shown or hidden. key: in the settings, 0 when it is hidden.
static const Msg kMovesTitle = Mark(L"Navigation");
static const struct { int id; Msg title, keys; const char* key; bool standard; wchar_t glyph; } kMoves[] = {
    {C_BACK, Mark(L"Back"), L"Alt+←", "showBack", true, 0xE72B}, {C_FWD, Mark(L"Forward"), L"Alt+→", "showForward", true, 0xE72A},
    {C_UP, Mark(L"Parent folder"), L"Alt+↑", "showUp", false, 0xE74A}, {C_REFRESH, Mark(L"Refresh"), L"F5", "showRefresh", false, 0xE72C}};
// The favorites of the first start, see Create. They change their names with the language, unless the user gave them others.
static const struct { const KNOWNFOLDERID* id; Msg label; } kKnown[] = {
    {&FOLDERID_Desktop, Mark(L"Desktop")}, {&FOLDERID_Downloads, Mark(L"Downloads")}, {&FOLDERID_Documents, Mark(L"Documents")},
    {&FOLDERID_Pictures, Mark(L"Pictures")}, {&FOLDERID_Music, Mark(L"Music")}, {&FOLDERID_Videos, Mark(L"Videos")}};

static int TopH() { return Margin(48, 42, 33); }
static int BottomH() { return Margin(32, 28, 24); }
static const char* const kPanelKeys[] = {"left.", "right.", "panel3.", "panel4."};  // in the settings file

bool MainWindow::Create(const StartOptions& o, int show) {
    opt_ = o;
    set_.Load(o.config);
    language_ = set_.Get("language");
    SetLanguage(language_);
    g.mode = (ThemeMode)std::clamp(set_.GetInt("theme", 0), 0, kThemes - 1);
    g.style = (Style)std::clamp(set_.GetInt("design", 0), 0, kStyles - 1);
    g.showHidden = set_.GetInt("showHidden", 0) != 0;
    g.pcNetwork = set_.GetInt("pcSearchNetwork", 0) != 0;
    g.pcCreated = set_.GetInt("pcSearchCreated", 0) != 0;
    g.diffText = std::clamp(set_.GetInt("compareTextSize", kDiffText), kDiffTextMin, kDiffTextMax);
    g.viewText = std::clamp(set_.GetInt("viewTextSize", kViewText), kDiffTextMin, kDiffTextMax);
    g.pcWidths.clear();
    for (int i = 0; i < 5; ++i) g.pcWidths.push_back(std::clamp(set_.GetInt("pcSearchWidth" + std::to_string(i), 0), 0, core::ColumnWidths::kMaxWidth));
    g.compareWidths.clear();
    for (int i = 0; i < 7; ++i) g.compareWidths.push_back(std::clamp(set_.GetInt("compareWidth" + std::to_string(i), 0), 0, core::ColumnWidths::kMaxWidth));
    g.density = std::clamp(set_.GetInt("compact", 0), 0, 2);
    g.rightSelects = set_.GetInt("rightClick", 0) == 0;
    g.margins = std::clamp(set_.GetInt("narrowMargins", 0), 0, 2);
    g.thumb = std::clamp(set_.GetInt("thumb", 128), 32, 256);
    split_ = std::clamp(set_.GetInt("split", 500), 150, 850);
    splitRows_ = std::clamp(set_.GetInt("splitRows", 500), 200, 800);
    grid_.quad = set_.GetInt("quad", 0) != 0;
    if (grid_.quad) grid_.closed = std::clamp(set_.GetInt("closedPanel", -1), -1, 3);
    grid_.previewRows = set_.GetInt("previewRows", 0) != 0;
    grid_.previewTwo = set_.GetInt("previewTwo", 0) != 0;
    if ((grid_.closed == 0 && !o.left.empty()) || (grid_.closed == 1 && !o.right.empty())) grid_.closed = -1;  // asked for
    for (std::string key : {"nameWidth", "sizeWidth", "dateWidth"})  // earlier versions had the same for all panels
        for (std::string panel : kPanelKeys) if (set_.Has(key) && !set_.Has(panel + key)) set_.Set(panel + key, set_.Get(key));
    editor_ = set_.Get("editor");
    g.git = set_.GetInt("git", 1) != 0;
    g.favTree = set_.GetInt("favTree", 0) != 0;
    toolbar_.visible = set_.GetInt("toolbar", 1) != 0;
    toolbar_.items = LoadTools(set_);
    const bool saved = set_.Has("tools");  // by an earlier version, perhaps one that always showed them all
    for (auto& k : kMoves) toolbar_.fixed.push_back({k.id, k.title, k.keys, kMovesTitle, k.standard, set_.GetInt(k.key, k.standard || saved) != 0, k.glyph});
    quickItems_ = LoadQuick(set_);
    int favs = set_.GetInt("favs", -1);
    for (int i = 0; i < std::min(favs, 200); ++i) {
        std::string k = "fav" + std::to_string(i);
        std::wstring path = set_.Get(k);
        if (!path.empty()) g.favs.push_back({set_.Get(k + ".label", LeafName(path)), path});
    }
    for (int i = std::clamp(set_.GetInt("recents", 0), 0, 30); i-- > 0;) PushRecent(g.recent, set_.Get("recent" + std::to_string(i)), 30);
    // The known folders come first: at the first start, and once in a list saved before there were six of them.
    // Those removed after that stay away.
    if (set_.GetInt("favsVersion", 0) < 1) {
        std::vector<Favourite> first;
        for (auto& k : kKnown) {
            PWSTR p = nullptr;
            if (SUCCEEDED(SHGetKnownFolderPath(*k.id, 0, nullptr, &p))) {
                auto had = std::find_if(g.favs.begin(), g.favs.end(), [&](auto& f) { return SamePath(f.path, p); });
                first.push_back(had == g.favs.end() ? Favourite{Tr(k.label), p} : *had);
                if (had != g.favs.end()) g.favs.erase(had);
            }
            CoTaskMemFree(p);
        }
        g.favs.insert(g.favs.begin(), first.begin(), first.end());
    }
    LoadServers();
    InitDarkMode();
    UpdateTheme();

    WNDCLASSW wc{};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = Proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1));  // res/hdir.rc
    wc.lpszClassName = L"HDirMain";
    RegisterClassW(&wc);
    if (!CreateWindowExW(0, wc.lpszClassName, L"HDir", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT,
                         CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, nullptr, nullptr, wc.hInstance, this))
        return false;
    g.main = hwnd_;
    g.dpi = GetDpiForWindow(hwnd_);
    UpdateFonts();
    ApplyTitleBar(hwnd_);

    jobs_.Init(hwnd_);
    // If the window is gone, SendMessage fails and the answer stays no.
    SetRemoteAsker([main = hwnd_](RemoteAsk& a) { SendMessageW(main, WM_APP_REMOTE, 0, (LPARAM)&a); });
    btns_.Attach(hwnd_);
    btns_.items = {{C_MENU, 0xE700, L"", L""}, {C_FIND, 0xE721, L"", L""}, {C_CANCEL_JOBS, 0xE711, L"", L""}, {C_QUICK_MENU, 0xE71D, L"", L""}};
    for (auto& k : kMoves) btns_.items.push_back({k.id, k.glyph, L"", L""});
    Tips();
    InitToolbar();

    SetUp(p_[0]);
    SetUp(p_[1]);
    p_[0]->LoadSettings(set_, "left.", o.left);
    p_[1]->LoadSettings(set_, "right.", o.right);
    if (grid_.quad) SetUpLower();
    if (grid_.closed >= 0) p_[grid_.closed]->SetShown(false);
    ready_ = true;

    int w = set_.GetInt("width", 0), h = set_.GetInt("height", 0);
    if (w >= 400 && h >= 300) {  // SetWindowPlacement moves it back if that monitor is gone
        int x = set_.GetInt("x", 0), y = set_.GetInt("y", 0);
        WINDOWPLACEMENT wp{};
        wp.length = sizeof wp;
        wp.rcNormalPosition = {x, y, x + w, y + h};
        wp.showCmd = set_.GetInt("maximized", 0) ? SW_SHOWMAXIMIZED : show;
        SetWindowPlacement(hwnd_, &wp);
    } else {
        SetWindowPos(hwnd_, nullptr, 0, 0, S(1180), S(720), SWP_NOMOVE | SWP_NOZORDER);
        ShowWindow(hwnd_, show);
    }
    FitQuad();
    grid_.active = std::clamp(set_.GetInt("activePanel", 0), 0, grid_.quad ? 3 : 1);
    FocusPanel(grid_.Shows(grid_.active) ? grid_.active : grid_.Beside(grid_.active));
    UpdateWindow(hwnd_);
    SetTimer(hwnd_, TIMER_ICONS, 300, nullptr);
    CheckMeasure();  // folders on servers are not read now, so nothing else may follow
    return true;
}

void MainWindow::SetUp(Panel* p) {
    p->Create(hwnd_);
    p->onFocus = [this, p] { Activate((int)(std::find(p_, p_ + 4, p) - p_)); };
    p->onClose = [this, p] { ClosePanel((int)(std::find(p_, p_ + 4, p) - p_)); };
    p->list().onRename = [this, p](const std::wstring& a, const std::wstring& b) { StartRename(*p, a, b); };
    p->list().renameProblem = [p](const std::wstring& from, const std::wstring& to) -> std::wstring {
        const std::wstring dir = p->path();
        const bool remote = IsRemote(dir);
        if (!remote && !dir.starts_with(L"\\\\") && GetDriveTypeW(dir.substr(0, 3).c_str()) != DRIVE_REMOTE) return CheckRename(JoinPath(dir, from), to);
        // Asking a server could hold up the window: what the list shows has to do. The job itself looks again.
        if (std::wstring why = remote ? CheckRemoteName(to) : CheckName(to); !why.empty()) return why;
        for (auto& e : p->list().items())
            if (e.name != from && (remote ? e.name == to : SamePath(e.name, to))) return Tr(L"This name already exists: {0}", to);
        return L"";
    };
    p->list().onMenu = [this](POINT pt, bool bg) { ItemMenu(pt, bg); };
    p->onArchiveFile = [this](const std::wstring& inner) {
        WithTempCopy(inner, [](const std::wstring& f) {
            OpenWithShell(f);
            ShowStatus(Tr(L"This is a temporary copy. Changes to it are not saved in the archive."));
        });
    };
    p->onRemoteFile = [this](const std::wstring& path) { OpenRemote(path, false); };
    p->onRun = [this](const CommandLine& c) { Run(c); };
    p->onServers = [this] { Servers(); };
    p->onDisconnect = [this] { Disconnect(); };
    p->list().onDrag = [this, p] {
        if (ReadOnly(*p)) return;
        dragging_ = true;
        DragFiles(p->list().hwnd(), p->path(), p->list().Selected());
        dragging_ = false;
    };
    p->onDrop = [this](const Names& f, const std::wstring& d, bool m) { Dropped(f, d, m); };
    p->onFavourites = [this] { for (Panel* q : Made()) q->FavouritesChanged(); };
    p->onChange = [this, p] {
        if (p == &cur()) UpdateButtons();
        if (grid_.covered && (p == &cur() || grid_.TwoPreviews())) SetTimer(hwnd_, TIMER_QUICK, 120, nullptr);  // not for every row while a key is held
        CheckMeasure();
    };
}

void MainWindow::SetUpLower() {
    if (p_[2]->hwnd()) return;
    for (int i : {2, 3}) {
        SetUp(p_[i]);
        bool known = set_.Has(std::string(kPanelKeys[i]) + "tabs");  // else as the one above it
        p_[i]->LoadSettings(set_, kPanelKeys[i], known || p_[i - 2]->remote() ? L"" : p_[i - 2]->path());
    }
}

void MainWindow::Tips() {
    const struct { int id; std::wstring tip; } tips[] = {
        {C_MENU, Tip(Tr(L"Menu"), L"F10")},
        {C_FIND, Tip(Tr(L"Find files and folders"), L"Ctrl+E")},
        {C_CANCEL_JOBS, Tr(L"Cancel the operation")}, {C_QUICK_MENU, Tr(L"Quick menu")}};
    for (auto& t : tips) btns_.Find(t.id)->tip = t.tip;
    for (auto& k : kMoves) btns_.Find(k.id)->tip = Tip(Tr(k.title), Tr(k.keys));
}

// code: empty to follow Windows
void MainWindow::ChangeLanguage(const std::wstring& code) {
    std::vector<std::pair<size_t, Msg>> known;
    for (size_t i = 0; i < g.favs.size(); ++i)
        for (auto& k : kKnown) if (g.favs[i].label == Tr(k.label)) known.push_back({i, k.label});
    language_ = code;
    SetLanguage(code);
    ChangeLanguageFont();
    for (auto& [i, label] : known) g.favs[i].label = Tr(label);
    Tips();
    for (Panel* p : Made()) p->LanguageChanged();
    ToolWindow::RelabelAll();
    RelabelViewers();
    RemakePreviews();  // made anew in the new language
    UpdateButtons();
    Layout();
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
    Save();
}

// What the user has collected.
void MainWindow::SaveLists(Settings& s) {
    SaveQuick(s, quickItems_);
    s.SetInt("favs", (int)g.favs.size());
    s.SetInt("favsVersion", 1);
    for (size_t i = 0; i < g.favs.size(); ++i) {
        std::string k = "fav" + std::to_string(i);
        s.Set(k, g.favs[i].path);
        s.Set(k + ".label", g.favs[i].label);
    }
    s.SetInt("servers", (int)g.servers.size());  // never a password
    for (size_t i = 0; i < g.servers.size(); ++i) {
        std::string k = "server" + std::to_string(i);
        const RemoteServer &v = g.servers[i], now = GetRemoteServer(RemoteBase(v.url));
        s.Set(k + ".url", v.url);
        s.Set(k + ".name", v.name);
        if (!v.keyFile.empty()) s.Set(k + ".key", v.keyFile);
        if (!now.certificate.empty()) s.Set(k + ".certificate", now.certificate);
        if (now.plainOk) s.SetInt(k + ".plainOk", 1);
        if (now.oldNames) s.SetInt(k + ".oldNames", 1);
    }
}

void MainWindow::Save() {
    if (!opt_.measure.empty() || reset_) return;
    Settings s;
    WINDOWPLACEMENT wp{};
    wp.length = sizeof wp;
    GetWindowPlacement(hwnd_, &wp);
    RECT r = wp.rcNormalPosition;
    s.SetInt("x", r.left);
    s.SetInt("y", r.top);
    s.SetInt("width", r.right - r.left);
    s.SetInt("height", r.bottom - r.top);
    s.SetInt("maximized", wp.showCmd == SW_SHOWMAXIMIZED);
    s.SetInt("theme", (int)g.mode);
    s.SetInt("design", (int)g.style);
    if (!language_.empty()) s.Set("language", language_);
    s.SetInt("showHidden", g.showHidden);
    s.SetInt("pcSearchNetwork", g.pcNetwork);
    s.SetInt("pcSearchCreated", g.pcCreated);
    s.SetInt("compareTextSize", g.diffText);
    s.SetInt("viewTextSize", g.viewText);
    for (size_t i = 0; i < g.pcWidths.size(); ++i) s.SetInt("pcSearchWidth" + std::to_string(i), g.pcWidths[i]);
    for (size_t i = 0; i < g.compareWidths.size(); ++i) s.SetInt("compareWidth" + std::to_string(i), g.compareWidths[i]);
    s.SetInt("compact", g.density);
    s.SetInt("rightClick", g.rightSelects ? 0 : 1);
    s.SetInt("narrowMargins", g.margins);
    s.SetInt("thumb", g.thumb);
    s.SetInt("split", split_);
    s.SetInt("splitRows", splitRows_);
    s.SetInt("quad", grid_.quad);
    s.SetInt("closedPanel", grid_.closed);
    s.SetInt("activePanel", grid_.active);
    s.SetInt("previewRows", grid_.previewRows);
    s.SetInt("previewTwo", grid_.previewTwo);
    s.SetInt("git", g.git);
    s.SetInt("favTree", g.favTree);
    s.SetInt("toolbar", toolbar_.visible);
    SaveTools(s, toolbar_.items);
    for (size_t i = 0; i < std::size(kMoves); ++i) s.SetInt(kMoves[i].key, toolbar_.fixed[i].shown);
    if (!editor_.empty()) s.Set("editor", editor_);
    SaveLists(s);
    s.SetInt("recents", (int)g.recent.size());
    for (size_t i = 0; i < g.recent.size(); ++i) s.Set("recent" + std::to_string(i), g.recent[i]);
    p_[0]->SaveSettings(s, "left.");
    p_[1]->SaveSettings(s, "right.");
    for (int i : {2, 3}) {
        if (p_[i]->hwnd()) p_[i]->SaveSettings(s, kPanelKeys[i]);
        else s.CopyFrom(set_, kPanelKeys[i]);  // not shown since the start
    }
    s.Save(opt_.config);
}

// Starts the program again with a settings file that says nothing, as at the very first time.
void MainWindow::ResetSettings() {
    if (jobs_.busy()) return ShowStatus(Tr(L"You can reset the settings once the current operation has finished."));
    Dialog d;
    d.title = Tr(L"Reset all settings");
    d.text = Tr(L"HDir closes and opens again as at the first time. The theme, the language, the toolbar, the open tabs, the recent folders and all other settings are lost.\nYour files stay as they are.");
    d.check = Tr(L"Also remove my favorites, saved servers with their passwords, and quick menu programs");
    d.buttons = {{IDOK, Tr(L"Reset")}, {IDCANCEL, Tr(L"Cancel")}};
    d.defaultId = IDCANCEL;
    if (RunDialog(hwnd_, d) != IDOK) return;
    Settings s;
    if (!d.checked) SaveLists(s);
    if (!s.Save(opt_.config)) return ShowError(Tr(L"Could not save the settings."));
    if (!Restart()) return;
    if (d.checked) {
        for (auto& v : g.servers) DeleteSavedPassword(RemoteBase(v.url));
        DeleteKnownHosts();
    }
}

// Starts HDir again on the settings file as it is now, and closes this one without saving over it.
bool MainWindow::Restart() {
    wchar_t exe[32768];
    GetModuleFileNameW(nullptr, exe, 32768);
    std::wstring args = L"--config \"" + opt_.config + L"\"";
    SHELLEXECUTEINFOW x{};
    x.cbSize = sizeof x;
    x.fMask = SEE_MASK_FLAG_NO_UI;
    x.hwnd = hwnd_;
    x.lpFile = exe;
    x.lpParameters = args.c_str();
    x.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&x)) {
        Save();  // all as before
        ShowError(Tr(L"Could not run: {0}", exe));
        return false;
    }
    reset_ = true;
    PostMessageW(hwnd_, WM_CLOSE, 0, 0);
    return true;
}

// A copy of the settings file, to keep or to take to another computer. Passwords are kept by Windows, not in it.
void MainWindow::ExportSettings() {
    Save();
    Settings s;
    if (!s.Load(opt_.config)) return ShowError(Tr(L"Could not save the settings."));
    wchar_t docs[MAX_PATH] = L"";
    SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, 0, docs);
    std::wstring file(32768, L'\0');
    wcscpy(file.data(), L"hdir-settings.ini");
    std::wstring types = FileTypes({{Tr(L"HDir settings"), L"*.ini"}});
    OPENFILENAMEW o{};
    o.lStructSize = sizeof o;
    o.hwndOwner = hwnd_;
    o.lpstrFilter = types.c_str();
    o.lpstrFile = file.data();
    o.nMaxFile = (DWORD)file.size();
    o.lpstrInitialDir = docs;
    o.lpstrDefExt = L"ini";
    o.lpstrTitle = Tr(L"Export the settings");
    o.Flags = OFN_OVERWRITEPROMPT | OFN_HIDEREADONLY | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&o)) return;
    std::wstring to = file.c_str();
    if (SamePath(to, opt_.config)) return ShowStatus(Tr(L"This is the settings file in use. Choose another place."));
    if (!s.Save(to)) return ShowError(Tr(L"Could not save: {0}", to));
    ShowStatus(Tr(L"The settings were exported to {0}. Saved passwords stay in Windows and are not in the file.", to));
}

// Replaces the settings with those of a file that ExportSettings wrote, and starts HDir again with them.
void MainWindow::ImportSettings() {
    if (jobs_.busy()) return ShowStatus(Tr(L"You can import settings once the current operation has finished."));
    wchar_t docs[MAX_PATH] = L"";
    SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, 0, docs);
    std::wstring file(32768, L'\0');
    std::wstring types = FileTypes({{Tr(L"HDir settings"), L"*.ini"}});
    OPENFILENAMEW o{};
    o.lStructSize = sizeof o;
    o.hwndOwner = hwnd_;
    o.lpstrFilter = types.c_str();
    o.lpstrFile = file.data();
    o.nMaxFile = (DWORD)file.size();
    o.lpstrInitialDir = docs;
    o.lpstrTitle = Tr(L"Import the settings");
    o.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&o)) return;
    std::wstring from = file.c_str();
    Settings s;
    if (!s.Load(from) || !s.IsHDir()) return ShowError(Tr(L"This file does not hold settings of HDir: {0}", LeafName(from)));
    Dialog d;
    d.title = Tr(L"Import the settings");
    d.text = Tr(L"HDir closes and opens again with the settings of {0}. The settings of now are replaced.\nYour files stay as they are. Passwords of servers are not in the file: enter them again where they are missing.", LeafName(from));
    d.buttons = {{IDOK, Tr(L"Import")}, {IDCANCEL, Tr(L"Cancel")}};
    d.defaultId = IDCANCEL;
    if (RunDialog(hwnd_, d) != IDOK) return;
    if (!s.Save(opt_.config)) return ShowError(Tr(L"Could not save the settings."));
    Restart();  // if HDir cannot start again, this one saves what it has over the file
}

// Time from process creation until both folders are on screen.
void MainWindow::CheckMeasure() {
    if (opt_.measure.empty() || !ready_) return;
    for (Panel* p : Shown()) if (p->list().items().empty() && !p->parked()) return;
    ready_ = false;
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_UPDATENOW | RDW_ALLCHILDREN);
    GdiFlush();
    FILETIME c, e, k, u, now;
    GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
    GetSystemTimePreciseAsFileTime(&now);
    auto v = [](FILETIME f) { return ((long long)f.dwHighDateTime << 32) | f.dwLowDateTime; };
    PROCESS_MEMORY_COUNTERS_EX mc{};
    GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&mc, sizeof mc);
    Settings s;
    s.SetInt("ms", (int)((v(now) - v(c)) / 10000));
    s.SetInt("privateKB", (int)(mc.PrivateUsage / 1024));
    s.SetInt("workingSetKB", (int)(mc.WorkingSetSize / 1024));
    s.SetInt("leftItems", (int)p_[0]->list().items().size());
    s.SetInt("rightItems", (int)p_[1]->list().items().size());
    s.Save(opt_.measure);
    PostMessageW(hwnd_, WM_CLOSE, 0, 0);
}

void MainWindow::Activate(int i) {
    if (grid_.Covers(i)) return;
    bool other = i != grid_.active;
    grid_.active = i;
    for (int k = 0; k < 4; ++k) {
        if (!grid_.Shows(k)) continue;
        p_[k]->SetActive(k == i);
        p_[k]->SetQuad(grid_.quad);
    }
    if (grid_.covered && other) SetTimer(hwnd_, TIMER_QUICK, 120, nullptr);
    UpdateButtons();
}

void MainWindow::FocusPanel(int i) {
    if (grid_.Covers(i)) {
        for (auto& q : previews_) if (q.hwnd && q.panel == i) SetFocus(q.hwnd);
        return;
    }
    Activate(i);
    SetFocus(cur().list().hwnd());
}

void MainWindow::SetQuad(bool on) {
    grid_.SetQuad(on);
    if (on) SetUpLower();
    ShowPanels();
}

void MainWindow::ClosePanel(int i) {
    // The panel beside it may have grown to here, and the second one of two quick clicks would close that as well.
    if (!grid_.quad || GetTickCount64() - closedAt_ < GetDoubleClickTime()) return;
    closedAt_ = GetTickCount64();
    auto from = grid_.Close(i);
    Panel* old[4];
    std::copy(p_, p_ + 4, old);
    for (int k = 0; k < 4; ++k) p_[k] = old[from[k]];
    ShowPanels();
    ShowStatus(Tr(L"The panel is closed. Ctrl+Shift+Q brings it back with its tabs."));
}

void MainWindow::ShowPanels() {
    for (int i = 0; i < (int)Made().size(); ++i) p_[i]->SetShown(grid_.Shows(i));
    FitQuad();
    FitPreviews();
    Layout();  // first, as a preview may have covered the panel
    FocusPanel(grid_.active);
    Layout();
    Save();
}

int MainWindow::MinHeight() const {
    if (!grid_.quad) return S(400);
    MONITORINFO mi{};
    mi.cbSize = sizeof mi;
    GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &mi);
    return std::clamp((int)(mi.rcWork.bottom - mi.rcWork.top), S(400), S(560));
}

void MainWindow::FitQuad() {
    if (!grid_.quad || IsZoomed(hwnd_) || IsIconic(hwnd_)) return;
    RECT r;
    GetWindowRect(hwnd_, &r);
    int h = MinHeight();
    if (r.bottom - r.top >= h) return;
    MONITORINFO mi{};
    mi.cbSize = sizeof mi;
    GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &mi);
    int y = std::max((int)mi.rcWork.top, std::min((int)r.top, (int)mi.rcWork.bottom - h));
    SetWindowPos(hwnd_, nullptr, r.left, y, r.right - r.left, h, SWP_NOZORDER | SWP_NOACTIVATE);
}

void MainWindow::UpdateButtons() {
    if (cur().path().empty()) return;
    btns_.Find(C_BACK)->enabled = cur().CanBack();
    btns_.Find(C_FWD)->enabled = cur().CanForward();
    btns_.Find(C_UP)->enabled = cur().CanUp();
    int target = !other() ? -1 : grid_.active & 1;
    if (target != target_) {
        target_ = target;
        toolbar_.UpdateLooks();
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

std::wstring MainWindow::StatusText() {
    if (!message_.empty()) return message_;
    if (jobs_.busy()) return jobs_.Status();
    std::wstring git;
    if (const GitInfo& i = cur().git(); !i.root.empty()) {
        git = L"Git " + i.branch;
        if (i.ahead) git += L" ↑" + std::to_wstring(i.ahead);
        if (i.behind) git += L" ↓" + std::to_wstring(i.behind);
        if (i.changed) git = Tr(L"{0}, {1} changed", git, i.changed);
        git += L"   ·   ";
    }
    int marked = 0, dirs = 0, files = 0, counting = 0, unknown = 0;
    unsigned long long size = 0;
    for (auto& e : cur().list().items()) {
        if (e.isParent()) continue;
        ++(e.isDir() ? dirs : files);
        if (e.marked) {
            ++marked;
            if (!e.isDir() || e.sizing == Entry::Known) size += e.size;
            else ++(e.sizing == Entry::Counting ? counting : unknown);
        }
    }
    if (!marked) return git + Tr(L"{0} {0:folder|folders}, {1} {1:file|files}", dirs, files);
    return git + (counting  ? Tr(L"{0} selected, {1} (measuring folders…)", marked, FormatSize(size))
                  : unknown ? Tr(L"{0} selected, {1} (without {2} {2:folder|folders})", marked, FormatSize(size), unknown)
                            : Tr(L"{0} selected, {1}", marked, FormatSize(size)));
}

void MainWindow::Layout() {
    RECT c;
    GetClientRect(hwnd_, &c);
    int CW = c.right, CH = c.bottom;
    int y = Margin(8, 5, 4), h = BarSize(32), x = S(10);
    auto put = [&](int id, bool shown) {
        btns_.Find(id)->rc = shown ? RECT{x, y, x + h + S(2), y + h} : RECT{};
        if (shown) x += h + S(4);
    };
    put(C_MENU, true);
    for (auto& f : toolbar_.fixed) put(f.id, f.shown);
    barLeft_ = x;
    int right = (int)CaptionButton(HTMINBUTTON).left - S(11);
    // Between the button to search and those of the window, some room always stays free to move the window by.
    int end = toolbar_.visible ? toolbar_.Layout(x + S(9), y, h, right - S(60) - S(43)) + S(9) : toolbar_.Layout(x, y, h, x);
    btns_.Find(C_FIND)->rc = {end, y, end + h + S(2), y + h};

    int bh = BarSize(26), by = CH - (BottomH() + bh) / 2;
    btns_.Find(C_QUICK_MENU)->rc = {CW - S(42), by, CW - S(10), by + bh};
    status_ = {S(14), by, CW - S(54), by + bh};
    btns_.Find(C_CANCEL_JOBS)->rc = {};
    if (jobs_.busy()) {
        btns_.Find(C_CANCEL_JOBS)->rc = {CW - S(78), by, CW - S(46), by + bh};
        status_.right = CW - S(84);
    }
    btns_.UpdateTips();

    HDWP d = BeginDeferWindowPos(4);
    for (int i = 0; i < 4; ++i) {
        if (!grid_.Shows(i)) continue;
        RECT r = PanelRect(i);
        d = DeferWindowPos(d, p_[i]->hwnd(), nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    EndDeferWindowPos(d);
    for (int i = 0; i < (int)Made().size(); ++i) {
        for (auto& q : previews_) {
            if (!q.hwnd || q.panel != i) continue;
            RECT r = PanelRect(i);
            InflateRect(&r, -p_[i]->Edge(), -p_[i]->Edge());  // for the frame, which Paint draws
            MoveWindow(q.hwnd, r.left, r.top, r.right - r.left, r.bottom - r.top, TRUE);
        }
        ShowWindow(p_[i]->hwnd(), grid_.Covers(i) || !grid_.Shows(i) ? SW_HIDE : SW_SHOWNA);
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

RECT MainWindow::PanelRect(int i) const {
    RECT c;
    GetClientRect(hwnd_, &c);
    int m = S(8), gap = S(8), W = c.right - 2 * m - gap, H = c.bottom - TopH() - BottomH();
    int lw = MulDiv(W, split_, 1000), x = i & 1 ? m + lw + gap : m, w = i & 1 ? W - lw : lw;
    if (grid_.Wide(i)) { x = m; w = W + gap; }
    if (!grid_.quad) return {x, TopH(), x + w, TopH() + H};
    int uh = MulDiv(H - gap, splitRows_, 1000);
    if (i < 2) return {x, TopH(), x + w, TopH() + uh};
    return {x, TopH() + uh + gap, x + w, TopH() + H};
}

void MainWindow::Paint() {
    Painter p(hwnd_);
    const Theme& t = g.th;
    Fill(p.dc, p.rc, t.window);
    btns_.Paint(p.dc);
    toolbar_.Paint(p.dc);
    for (auto& q : previews_) {  // framed like the panels
        if (!q.hwnd) continue;
        RECT r = PanelRect(q.panel);
        if (Classic()) Bevel(p.dc, r, false);
        else Fill(p.dc, r, t.border);
    }
    auto line = [&](int x, const RECT& b) {  // engraved in the classic design
        Fill(p.dc, {x, b.top + S(6), x + std::max(1, S(1)), b.bottom - S(6)}, t.border);
        if (Classic()) Fill(p.dc, {x + std::max(1, S(1)), b.top + S(6), x + 2 * std::max(1, S(1)), b.bottom - S(6)}, RGB(255, 255, 255));
    };
    if (toolbar_.visible) line(barLeft_ + S(3), btns_.Find(C_MENU)->rc);
    if (toolbar_.visible) line(btns_.Find(C_FIND)->rc.left - S(6), btns_.Find(C_FIND)->rc);
    for (int hit : {HTMINBUTTON, HTMAXBUTTON, HTCLOSE}) {
        RECT b = CaptionButton(hit);
        bool hot = hit == captionHot_, red = hot && hit == HTCLOSE;
        if (Classic()) {  // raised buttons, in line with those of the toolbar
            const RECT& tool = btns_.Find(C_MENU)->rc;
            RECT q{b.left, tool.top, b.right, tool.bottom};
            Fill(p.dc, q, t.window);
            Bevel(p.dc, q, !(hot && GetKeyState(VK_LBUTTON) < 0));
            Text(p.dc, std::wstring(1, hit == HTCLOSE ? 0xE8BB : hit == HTMINBUTTON ? 0xE921 : IsZoomed(hwnd_) ? 0xE923 : 0xE922), q, t.text, g.caption, DT_CENTER);  // small, as in Windows
            continue;
        }
        if (hot) Fill(p.dc, b, red ? RGB(196, 43, 28) : t.inactiveBg);
        wchar_t glyph = hit == HTCLOSE ? 0xE8BB : hit == HTMINBUTTON ? 0xE921 : IsZoomed(hwnd_) ? 0xE923 : 0xE922;
        Text(p.dc, std::wstring(1, glyph), b, red ? RGB(255, 255, 255) : lit_ || hot ? t.text : t.dim, g.caption, DT_CENTER);
    }
    if (jobs_.busy()) {
        RECT bar{status_.left, status_.bottom - S(2), status_.right, status_.bottom + S(1)};
        Fill(p.dc, bar, t.border);
        bar.right = bar.left + (int)((bar.right - bar.left) * jobs_.Fraction());
        Fill(p.dc, bar, t.accent);
    }
    if (Classic()) Bevel(p.dc, {status_.left - S(6), status_.top, status_.right, status_.bottom}, false, true);  // a sunken field
    const std::wstring text = StatusText();
    if (message_.empty() || !messageBad_) return Text(p.dc, text, status_, message_.empty() ? t.dim : t.text, g.font);
    const COLORREF red = t.dark ? RGB(255, 153, 164) : RGB(196, 43, 28);
    RECT r = status_;
    if (!Classic()) {  // which has a field of its own
        r.left -= S(6);
        r.right = std::min((int)status_.right, (int)status_.left + S(24) + TextWidth(p.dc, text, g.bold) + S(10));
        Round(p.dc, r, Mix(t.window, red, 14), Mix(t.window, red, 45));
        r.left += S(6);
    }
    Text(p.dc, L"\xE7BA", {r.left, r.top, r.left + S(20), r.bottom}, red, g.smallGlyph);
    r.left += S(24);
    r.right -= S(4);
    Text(p.dc, text, r, red, g.bold);
}

void MainWindow::Restyle(UINT oldDpi) {
    ApplyTitleBar(hwnd_);
    for (Panel* p : Made()) p->Restyle();
    ToolWindow::RestyleAll(oldDpi);
    RestyleViewers(oldDpi);
    RemakePreviews();  // made anew in the new colours
    Layout();
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_FRAME);
}

void MainWindow::MainMenu() {
    auto add = [this](HMENU m, int id) {
        if (!id) return (void)AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        for (auto& c : kCommands) {
            if (c.id != id) continue;
            std::wstring s = Tr(c.title);
            if (id == C_UNDO && !undo_.empty()) {
                std::wstring what = undo_.back().title;
                if (what.size() > 50) what = what.substr(0, 50) + L"…";
                for (size_t i = 0; (i = what.find(L'&', i)) != std::wstring::npos; i += 2) what.insert(i, 1, L'&');
                s = Tr(L"Undo ({0})", what);
            }
            if (std::find(std::begin(kAsking), std::end(kAsking), id) != std::end(kAsking)) s += L"…";
            if (!c.keys.empty()) s = Keyed(s, Tr(c.keys));
            bool off = (id == C_UNDO && undo_.empty()) || ((id == C_SWAP || id == C_SWAP_ROWS) && grid_.Across(id == C_SWAP_ROWS) < 0) || ((id == C_COPY || id == C_MOVE) && !other());
            AppendKeyed(m, MF_STRING | (IsOn(id) ? MF_CHECKED : 0) | (off ? MF_GRAYED : 0), (UINT_PTR)id, s, 0);
        }
    };
    // One of several: the command of each, a check mark at the present one.
    auto choice = [](HMENU m, int from, int to, int now, Msg title) {
        HMENU sub = CreatePopupMenu();
        for (auto& c : kCommands) {
            if (c.id < from || c.id > to) continue;
            if (c.id == C_THEME_SYS + (int)ThemeMode::DeepBlue) AppendMenuW(sub, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(sub, MF_STRING | (c.id == now ? MF_CHECKED : 0), (UINT_PTR)c.id, Tr(c.title));
        }
        AppendMenuW(m, MF_POPUP, (UINT_PTR)sub, Tr(title));
        return sub;
    };
    HMENU m = CreatePopupMenu();
    for (auto& group : kGroups) {
        HMENU sub = CreatePopupMenu();
        for (int id : group.ids) {
            if (id == C_PREVIEW_BESIDE) {
                HMENU how = choice(sub, C_PREVIEW_BESIDE, C_PREVIEW_BELOW, grid_.previewRows ? C_PREVIEW_BELOW : C_PREVIEW_BESIDE, Mark(L"Preview with four panels"));
                add(how, 0);
                add(how, C_PREVIEW_TWO);
            } else if (id == C_ROWS) choice(sub, C_ROWS, C_ROWS_LAST, C_ROWS + g.density, Mark(L"Row spacing"));
            else if (id == C_MARGINS) choice(sub, C_MARGINS, C_MARGINS_LAST, C_MARGINS + g.margins, Mark(L"Margins"));
            else if (id == C_RIGHT_SELECTS) choice(sub, C_RIGHT_SELECTS, C_RIGHT_MENU, g.rightSelects ? C_RIGHT_SELECTS : C_RIGHT_MENU, Mark(L"Right click"));
            else if (id == C_STYLE) choice(sub, C_STYLE, C_STYLE_LAST, C_STYLE + (int)g.style, Mark(L"Design"));
            else if (id == C_THEME_SYS) choice(sub, C_THEME_SYS, C_THEME_LAST, C_THEME_SYS + (int)g.mode, Mark(L"Theme"));
            else if (id == C_LANG_SYS) {
                HMENU langs = CreatePopupMenu();
                AppendMenuW(langs, MF_STRING | (language_.empty() ? MF_CHECKED : 0), C_LANG_SYS, Tr(L"Follow the Windows language"));
                AppendMenuW(langs, MF_SEPARATOR, 0, nullptr);
                for (size_t i = 0; i < UiLanguages().size(); ++i) {
                    auto& l = UiLanguages()[i];
                    if (l.ready()) AppendMenuW(langs, MF_STRING | (language_ == l.code ? MF_CHECKED : 0), C_LANG_SYS + 1 + i, l.name);
                }
                AppendMenuW(sub, MF_POPUP, (UINT_PTR)langs, Tr(L"Language"));
            } else add(sub, id);
        }
        AppendKeyed(m, MF_POPUP, (UINT_PTR)sub, Tr(group.title), group.key);
    }
    add(m, 0);
    for (int id : kUngrouped) add(m, id);
    add(m, 0);
    add(m, C_KEYS);
    add(m, C_ABOUT);
    int id = ButtonMenu(m, hwnd_, hwnd_, btns_.Find(C_MENU)->rc);
    DestroyMenu(m);
    if (id) Command(id);
}

void MainWindow::About() {
    Dialog d;
    d.title = Tr(L"About HDir");
    d.picture = 2;  // the logo of Habyeol
    d.text = L"HDir\n\n" + Tr(L"Version {0}", HDIR_VERSION) + L"\n" + Tr(L"Made by {0}", L"Habyeol");
    d.buttons = {{IDOK, Tr(L"OK")}};
    RunDialog(hwnd_, d);
}

void MainWindow::Command(int id) {
    Panel& p = cur();
    if ((id == C_DRIVE_L || id == C_DRIVE_R) && grid_.Covers(grid_.Side(id == C_DRIVE_R))) QuickView();  // that panel is covered
    if (id >= C_THEME_SYS && id <= C_THEME_LAST) {
        g.mode = (ThemeMode)(id - C_THEME_SYS);
        UpdateTheme();
        return Restyle(g.dpi);
    }
    if (id >= C_STYLE && id <= C_STYLE_LAST) {
        g.style = (Style)(id - C_STYLE);
        UpdateTheme();
        return Restyle(g.dpi);
    }
    if (id >= C_LANG_SYS && id <= C_LANG_LAST) return ChangeLanguage(id == C_LANG_SYS ? L"" : UiLanguages()[(size_t)(id - C_LANG_SYS - 1)].code);
    if (id >= C_TAB_DIGIT && id <= C_TAB_DIGIT_LAST) return p.ShowTab(TabOfDigit(id - C_TAB_DIGIT, p.tabCount()));
    if (id >= C_PANEL && id <= C_PANEL_LAST) {
        if (int i = grid_.Numbered(id - C_PANEL + 1); i >= 0) FocusPanel(i);
        return;
    }
    switch (id) {
        case C_BACK: p.Back(); break;
        case C_FWD: p.Forward(); break;
        case C_REFRESH: RetryThumbs(); p.Reload(); for (Panel* q : Made()) q->SyncDrives(); break;
        case C_THUMBS: p.ToggleThumbs(); break;
        case C_UP: p.GoUp(); break;
        case C_ROOT: p.GoRoot(); break;
        case C_PATH: p.EditPath(); break;
        case C_SIDEBAR: p.ToggleSidebar(); break;
        case C_SWITCH:
            if (previews_[0].hwnd && !grid_.quad) SetFocus(previews_[0].hwnd);
            else FocusPanel(grid_.Next(1));
            break;
        case C_SWITCH_BACK: if (grid_.quad) FocusPanel(grid_.Next(-1)); break;
        case C_QUAD: SetQuad(!IsOn(C_QUAD)); break;
        case C_TAB_NEW: p.NewTab(); break;
        case C_TAB_CLOSE:  // the last one takes the program along, as in Explorer; its tabs come back with the next start
            if (p.tabCount() < 2) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
            else p.CloseTab(p.activeTab());
            break;
        case C_TAB_OPEN: p.OpenInTab(p.list().cursor(), true); break;
        case C_TAB_NEXT: p.NextTab(1); break;
        case C_TAB_PREV: p.NextTab(-1); break;
        case C_DRIVE_L: p_[grid_.Side(0)]->DriveMenu(); break;
        case C_DRIVE_R: p_[grid_.Side(1)]->DriveMenu(); break;
        case C_SORT_NAME: p.SortByColumn(SortBy::Name); break;
        case C_SORT_EXT: p.SortByColumn(SortBy::Ext); break;
        case C_SORT_DATE: p.SortByColumn(SortBy::Date); break;
        case C_SORT_SIZE: p.SortByColumn(SortBy::Size); break;
        case C_MENU: MainMenu(); break;
        case C_ABOUT: About(); break;
        case C_KEYS: OpenShortcuts(MainShortcuts(), hwnd_); break;
        case C_QUICK_MENU:
            if (QuickMenu(hwnd_, btns_.Find(C_QUICK_MENU)->rc, quickItems_, [this](const ToolItem& t) { OpenTool(t); })) Save();
            break;
        case C_SWAP:
        case C_SWAP_ROWS: {
            int other = grid_.Across(id == C_SWAP_ROWS);
            if (other < 0) {
                ShowStatus(id == C_SWAP ? Tr(L"There is no panel beside this one.") : Tr(L"There is no panel above or below this one. Ctrl+Shift+Q shows four panels."));
                break;
            }
            for (auto [a, b] : grid_.Swap(other)) std::swap(p_[a], p_[b]);  // the active panel stays so in its new place
            FitPreviews();
            Layout();
            Activate(grid_.active);
            break;
        }
        case C_HIDDEN:
            g.showHidden = !g.showHidden;
            for (Panel* q : Shown()) q->Refresh();
            break;
        case C_ROWS:
        case C_ROWS + 1:
        case C_ROWS_LAST:
            g.density = id - C_ROWS;
            Restyle(g.dpi);
            break;
        case C_RIGHT_SELECTS:
        case C_RIGHT_MENU: g.rightSelects = id == C_RIGHT_SELECTS; break;
        case C_MARGINS:
        case C_MARGINS + 1:
        case C_MARGINS_LAST:
            g.margins = id - C_MARGINS;
            Restyle(g.dpi);
            break;
        case C_TOOLBAR:
            toolbar_.visible = !toolbar_.visible;
            toolbar_.onEdit();
            break;
        case C_SERVERS: Servers(); break;
        case C_DISCONNECT: Disconnect(); break;
        case C_SEARCH: Search(); break;
        case C_PC_SEARCH: OpenPcSearch(IndexFolder(), FoundHost()); break;
        case C_PC_CLEAR: ClearIndex(); break;
        case C_FIND: FindBox(); break;
        case C_USAGE: Usage(); break;
        case C_QUICK: QuickView(); break;
        case C_PREVIEW_BESIDE:
        case C_PREVIEW_BELOW:
        case C_PREVIEW_TWO:
            if (id == C_PREVIEW_TWO) grid_.previewTwo = !grid_.previewTwo;
            else grid_.previewRows = id == C_PREVIEW_BELOW;
            if (grid_.covered) {
                grid_.PlacePreviews();
                FitPreviews();
                Layout();
            }
            break;
        case C_FAV_TREE:
            g.favTree = !g.favTree;
            for (Panel* q : Made()) q->SyncTree();
            break;
        case C_GIT:
            g.git = !g.git;
            for (Panel* q : Shown()) q->StartGit();
            UpdateButtons();
            ShowStatus(g.git ? Tr(L"The Git status is shown.") : Tr(L"The Git status is no longer shown."));
            break;
        case C_MULTI_RENAME: MultiRename(); break;
        case C_COMPARE: Compare(); break;
        case C_DIFF: CompareText(); break;
        case C_HASH: Checksums(); break;
        case C_PACK: Pack(); break;
        case C_UNPACK: Unpack(); break;
        case C_VIEW: View(); break;
        case C_EDIT: EditFile(); break;
        case C_EDITOR: ChooseEditor(); break;
        case C_RESET: ResetSettings(); break;
        case C_EXPORT: ExportSettings(); break;
        case C_IMPORT: ImportSettings(); break;
        case C_FAVS: p.FavouritesMenu(); break;
        case C_RECENT: p.RecentMenu(); break;
        case C_FILTER: p.OpenFilter(); break;
        case C_SELECT: SelectPattern(true); break;
        case C_DESELECT: SelectPattern(false); break;
        case C_INVERT: p.list().InvertMarks(); break;
        case C_DIR_SIZES: p.MeasureAllFolders(); break;
        case C_COPY_PATH: CopyNames(true); break;
        case C_COPY_NAME: CopyNames(false); break;
        case C_TERMINAL:
            if (p.remote() || p.place()) { ShowStatus(Tr(L"A terminal can only be opened in a folder of this computer.")); break; }
            if (!OpenTerminal(hwnd_, p.inArchive() ? ParentPath(p.archive()) : p.path())) ShowError(Tr(L"Could not open a terminal."));
            break;
        case C_NEWFILE: StartNewFile(); break;
        case C_CLIP_COPY:
        case C_CLIP_CUT: {
            if (ReadOnly(p)) break;
            auto names = p.list().Selected();
            if (names.empty()) break;
            bool cut = id == C_CLIP_CUT;
            if (CopyToClipboard(hwnd_, p.path(), names, cut))
                ShowStatus(cut ? Tr(L"{0} {0:item|items} cut. Pasting moves {0:it|them}.", names.size())
                               : Tr(L"{0} {0:item|items} copied to the clipboard.", names.size()));
            else ShowError(Tr(L"Could not copy to the clipboard."));
            break;
        }
        case C_PROPERTIES:
            if (ReadOnly(p)) break;
            if (!ShowProperties(hwnd_, p.path(), p.list().Selected())) ShowError(Tr(L"The command could not be run."));
            break;
        case C_PASTE: Paste(); break;
        case C_COPY: StartTransfer(false); break;
        case C_MOVE: StartTransfer(true); break;
        case C_NEWDIR: StartNewFolder(); break;
        case C_RENAME: if (!ReadOnly(p, true)) p.list().BeginRename(); break;
        case C_DELETE: StartDelete(false); break;
        case C_DELETE_FOREVER: StartDelete(true); break;
        case C_UNDO: StartUndo(); break;
        case C_CANCEL_JOBS: jobs_.CancelAll(); break;
    }
    InvalidateRect(hwnd_, nullptr, FALSE);  // buttons of what is switched on
}

static std::vector<std::wstring> FullPaths(const std::wstring& dir, const std::vector<std::wstring>& names) {
    std::vector<std::wstring> v;
    for (auto& n : names) v.push_back(JoinPath(dir, n));
    return v;
}

// ---- Toolbar ----

void MainWindow::InitToolbar() {
    auto offer = [this](int id, Msg group) {
        for (auto& t : kTools)
            for (auto& c : kCommands)
                if (t.id == id && c.id == id) toolbar_.offers.push_back({t.name, id, c.title, c.keys, group});
    };
    for (auto& group : kGroups) for (int id : group.ids) offer(id, group.title);
    for (int id : kUngrouped) offer(id, {});
    toolbar_.Attach(hwnd_);
    toolbar_.onCommand = [this](int id) {
        RECT b = toolbar_.RectOf(id);
        if ((id != C_RECENT && id != C_FAVS) || IsRectEmpty(&b)) return Command(id);
        if (id == C_FAVS) cur().FavouritesMenu(&b);  // their menus open below the button
        else cur().RecentMenu(&b);
    };
    toolbar_.isOn = [this](int id) { return IsOn(id); };
    toolbar_.look = [this](int id) -> Toolbar::Look {  // copy and move show where to
        // Comparing takes the panel beside: in a panel alone the two do not work.
        if (id == C_COMPARE || id == C_DIFF) return other() ? Toolbar::Look{} : Toolbar::Look{Tr(L"There is no panel beside this one."), false, true};
        if (id != C_COPY && id != C_MOVE) return {};
        const bool left = grid_.active & 1;
        if (!other()) return {Tr(L"There is no panel beside this one."), left, true};
        return {id == C_COPY ? left ? Tr(L"Copy to the left") : Tr(L"Copy to the right") : left ? Tr(L"Move to the left") : Tr(L"Move to the right"), left, false};
    };
    toolbar_.onOpen = [this](const ToolItem& t) { OpenTool(t); };
    toolbar_.onEdit = [this] { Layout(); Save(); };
    toolDrop_.link = [this](POINT p) {
        ScreenToClient(hwnd_, &p);
        bool over = p.y >= 0 && p.y < TopH() && p.x > barLeft_ && p.x < CaptionButton(HTMINBUTTON).left && toolbar_.DragOver(p);
        if (!over) toolbar_.DragLeave();
        return over;
    };
    toolDrop_.leave = [this] { toolbar_.DragLeave(); };
    toolDrop_.drop = [this](const Names& f, const std::wstring&, bool) { toolbar_.Drop(f); };
    toolDrop_.Register(hwnd_);
}

bool MainWindow::IsOn(int id) {
    switch (id) {
        case C_QUICK: return grid_.covered != 0;
        case C_PREVIEW_TWO: return grid_.previewTwo;
        case C_QUAD: return grid_.Count() == 4;
        case C_THUMBS: return cur().thumbs();
        case C_HIDDEN: return g.showHidden;
        case C_GIT: return g.git;
        case C_FAV_TREE: return g.favTree;
        case C_TOOLBAR: return toolbar_.visible;
    }
    return false;
}

std::wstring MainWindow::WorkFolder() {
    Panel& p = cur();
    if (!p.remote() && !p.place()) return p.inArchive() ? ParentPath(p.archive()) : p.path();
    wchar_t home[MAX_PATH] = L"C:\\";  // a program knows nothing of the server, and cannot start in a list of computers
    GetEnvironmentVariableW(L"USERPROFILE", home, MAX_PATH);
    return home;
}

void MainWindow::Run(const CommandLine& c) {
    std::wstring dir = WorkFolder(), args = c.args, name = LeafName(c.program);
    if (args.empty() && !_wcsicmp(name.c_str(), L"wt.exe") && OpenTerminal(hwnd_, dir)) return;  // by itself it starts in a folder of its own
    if (args.empty() && !_wcsicmp(name.c_str(), L"powershell.exe")) args = PowerShellArguments(dir);
    SHELLEXECUTEINFOW x{};
    x.cbSize = sizeof x;
    x.fMask = SEE_MASK_FLAG_NO_UI;
    x.hwnd = hwnd_;
    x.lpFile = c.program.c_str();
    x.lpParameters = args.c_str();
    x.lpDirectory = dir.c_str();
    x.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&x) && GetLastError() != ERROR_CANCELLED) ShowError(Tr(L"Could not run: {0}", c.program));
}

void MainWindow::OpenTool(const ToolItem& t) {
    Panel& p = cur();
    if (t.kind == ToolItem::Folder) return p.Go(t.target);
    std::wstring dir = WorkFolder();
    std::vector<std::wstring> files;
    if (t.pass && !p.inArchive() && !p.remote()) {
        // A folder only if it was marked: most programs cannot open the one the cursor happens to be on.
        auto& v = p.list().items();
        bool marked = std::any_of(v.begin(), v.end(), [](auto& e) { return e.marked; });
        if (marked || (!v.empty() && !v[p.list().cursor()].isDir())) files = FullPaths(dir, p.list().Selected());
    }
    std::wstring args = ToolArguments(t, dir, files);
    if (args.size() > 30000) return ShowError(Tr(L"Too many files are selected to pass them to the program."));
    if ((INT_PTR)ShellExecuteW(hwnd_, nullptr, t.target.c_str(), args.c_str(), dir.c_str(), SW_SHOWNORMAL) <= 32)
        ShowError(Tr(L"Could not run: {0}", t.target));
    else if (t.pass && p.remote()) ShowStatus(Tr(L"Started without the selected files, because they are on a server."));
    else if (t.pass && p.inArchive()) ShowStatus(Tr(L"Started without the selected files, because they are inside an archive."));
}

// ---- File operations ----

static std::wstring Listing(const std::vector<std::wstring>& names) {
    std::wstring s;
    for (size_t i = 0; i < names.size() && i < 5; ++i) s += L"\n  " + names[i];
    if (names.size() > 5) s += L"\n  " + Tr(L"… and {0} more", names.size() - 5);
    return s;
}
void MainWindow::Enqueue(Job j) {
    jobs_.Add(std::move(j));
    SetTimer(hwnd_, TIMER_PROGRESS, 100, nullptr);
    Layout();
}

static std::wstring Outcome(const std::wstring& verb, const OpResult& r) {
    std::wstring s = r.cancelled ? (r.done ? Tr(L"{0}: cancelled, {1} {1:item|items} done", verb, r.done) : Tr(L"{0}: cancelled", verb))
                                 : (r.done ? Tr(L"{0}: {1} {1:item|items} done", verb, r.done) : Tr(L"{0}: finished", verb));
    if (r.skipped) s += L", " + Tr(L"{0} skipped", r.skipped);
    if (r.overwritten) s += L", " + Tr(L"{0} overwritten (cannot be undone)", r.overwritten);
    if (!r.note.empty()) s = r.done ? s + L" — " + r.note : r.note;
    return s;
}

// A note tells of something that did not work, unless the user has stopped it all.
static Say How(const OpResult& r) { return r.note.empty() || r.cancelled ? Say::Info : Say::Error; }

void MainWindow::Finished(const std::wstring& verb, const OpResult& r, Panel* fp, const std::wstring& focus, const std::wstring& server) {
    if (!r.undo.steps.empty()) {
        undo_.push_back(r.undo);
        if (undo_.size() > 50) undo_.erase(undo_.begin());
    }
    // What has left its place can come back. Copies stay out of this, as nothing is missed then.
    const bool back = !r.overwritten && std::any_of(r.undo.steps.begin(), r.undo.steps.end(),
                                                    [](auto& s) { return s.kind == UndoStep::Moved || s.kind == UndoStep::Recycled; });
    ShowStatus(Outcome(verb, r) + (back && r.note.empty() ? std::wstring(L"   ·   ") + Tr(L"Ctrl+Z undoes it") : L""), How(r));
    std::vector<std::wstring> dirs;
    for (Panel* p : Shown()) dirs.push_back(p->path());
    for (auto& s2 : r.undo.steps) {  // places outside the panels, such as a typed destination
        std::wstring d = ParentPath(s2.a);
        if (dirs.size() < 20 && !SamePath(dirs.back(), d)) dirs.push_back(d);
    }
    for (Panel* p : Shown()) {
        if (p->place() || (p->remote() && RemoteBase(p->path()) != server)) continue;  // reading it again would take time for nothing
        p->Refresh(p == fp ? focus : L"");
        p->RefreshTree(dirs);
    }
    Layout();
    if (closing_ && !jobs_.busy()) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
}

static std::wstring TransferQuestion(bool move, size_t n) {
    return move ? Tr(L"Move {0} {0:item|items} to this folder:", n) : Tr(L"Copy {0} {0:item|items} to this folder:", n);
}

// dest: in: where a relative path starts, out: the folder.
bool MainWindow::AskFolder(HWND owner, const std::wstring& verb, const std::wstring& question, const std::vector<std::wstring>& names, std::wstring& dest) {
    Panel* to = other() ? other() : &cur();
    Dialog d;
    d.title = verb;
    d.text = question + Listing(names);
    d.hasInput = true;
    d.input = to->inArchive() ? ParentPath(to->archive()) : IsOwnPlace(to->path()) ? L"" : to->path();
    const std::wstring proposed = d.input;
    d.buttons = {{IDOK, verb}, {IDCANCEL, Tr(L"Cancel")}};
    d.validate = [](const std::wstring& s) {
        return s.find_first_not_of(L" \"") == std::wstring::npos ? Tr(L"Enter the path of a folder.") : L"";
    };
    if (RunDialog(owner, d) != IDOK) return false;
    dest = d.input == proposed ? proposed : NormalizePath(d.input, dest);
    return true;
}

static bool AskDelete(HWND owner, bool permanent, const std::vector<std::wstring>& names) {
    Dialog d;
    d.title = permanent ? Tr(L"Delete permanently") : Tr(L"Delete");
    d.text = (permanent ? Tr(L"Delete {0} {0:item|items} permanently? This cannot be undone.", names.size())
                        : Tr(L"Move {0} {0:item|items} to the Recycle Bin?", names.size())) + Listing(names);
    d.buttons = {{IDOK, d.title}, {IDCANCEL, Tr(L"Cancel")}};
    d.defaultId = permanent ? IDCANCEL : IDOK;
    return RunDialog(owner, d) == IDOK;
}

void MainWindow::StartTransfer(bool move) {
    Panel *from = &cur(), *to = other();
    if (!to) return ShowStatus(Tr(L"There is no panel beside this one."));
    if (from->place()) { ReadOnly(*from); return; }
    auto names = from->list().Selected();
    if (names.empty()) return ShowStatus(Tr(L"Nothing is selected."));
    bool unpack = from->inArchive();
    if (unpack && move) { ReadOnly(*from); return; }
    if (move && (from->remote() || to->remote()))
        return ShowStatus(Tr(L"Files cannot be moved from or to a server. Copy them with F6, then delete the originals."));
    if (!unpack && !from->remote() && to->inArchive()) {
        if (Fixed(to->path())) return;
        if (move) return ShowStatus(Tr(L"Files cannot be moved into a ZIP file. Add them with F6."));
        return AddTo(to->path(), FullPaths(from->path(), names), from);
    }
    std::wstring verb = unpack ? Tr(L"Extract") : move ? Tr(L"Move") : Tr(L"Copy"), base = from->path();
    std::wstring dest = unpack ? ParentPath(from->archive()) : base;
    std::wstring question = unpack ? Tr(L"Extract {0} {0:item|items} to this folder:", names.size()) : TransferQuestion(move, names.size());
    if (!AskFolder(hwnd_, verb, question, names, dest)) return;
    if (move && IsRemote(dest)) return ShowStatus(Tr(L"Files cannot be moved from or to a server. Copy them with F6, then delete the originals."));
    if (unpack) {
        for (auto& n : names) n = from->Inner(n);
        return Extract(from->archive(), names, dest, from);
    }
    RunTransfer(FullPaths(base, names), dest, move, from);
}

void MainWindow::AddTo(const std::wstring& place, const Names& src, Panel* from) {
    std::wstring zip, inner;
    if (!SplitArchive(place, zip, inner)) return ShowError(Tr(L"The ZIP file was not found."));
    Names names;
    for (auto& s : src) names.push_back(LeafName(s));
    Dialog d;
    d.title = Tr(L"Add to ZIP");
    d.text = Tr(L"Add {0} {0:item|items} to this ZIP file:", src.size()) + L"\n" + LeafName(zip) + (inner.empty() ? L"" : L"\\" + inner) +
             L"\n" + Listing(names);
    d.buttons = {{IDOK, Tr(L"Add")}, {IDCANCEL, Tr(L"Cancel")}};
    if (RunDialog(hwnd_, d) == IDOK) RunTransfer(src, place, false, from);
}

// dest may be a place in a ZIP file. Files are only ever copied there.
void MainWindow::RunTransfer(const std::vector<std::wstring>& src, const std::wstring& dest, bool move, Panel* from,
                             std::shared_ptr<bool> finished) {
    std::wstring zip, inner;
    if (Fixed(dest)) {
        if (finished) *finished = true;
        return;
    }
    if (bool up = IsRemote(dest); up || IsRemote(src[0])) {
        bool down = IsRemote(src[0]);
        if (down && (up || SplitArchive(dest, zip, inner))) {
            ShowStatus(up ? Tr(L"Files cannot be copied from one place on a server to another. Copy them to this computer first.")
                          : Tr(L"Files on a server cannot be put into a ZIP file. Copy them to this computer first."));
            if (finished) *finished = true;
            return;
        }
        std::wstring verb = up ? Tr(L"Upload") : Tr(L"Download"), base = from ? from->path() : L"";
        return Enqueue({verb, [=](Hooks& h, Progress& p) {
                            OpResult r = up ? Upload(src, dest, h, p) : Download(src, dest, h, p);
                            if (move && r.done && r.note.empty()) r.note = Tr(L"The originals were left in place.");
                            return r;
                        },
                        [=, this](const OpResult& r) {
                            if (from && !r.skipped && !r.cancelled && SamePath(from->path(), base)) from->list().Unmark();
                            if (finished) *finished = true;
                            Finished(verb, r, nullptr, L"", up ? RemoteBase(dest) : L"");
                        }});
    }
    if (SplitArchive(dest, zip, inner)) {
        std::wstring base = from ? from->path() : L"";
        return Enqueue({Tr(L"Add to ZIP"), [=](Hooks& h, Progress& p) {
                            OpResult r = AddToZip(src, zip, inner, h, p);
                            if (move && r.done && r.note.empty()) r.note = Tr(L"The originals were left in place.");
                            return r;
                        },
                        [=, this](const OpResult& r) {
                            if (from && !r.skipped && !r.cancelled && SamePath(from->path(), base)) from->list().Unmark();
                            if (finished) *finished = true;
                            Finished(Tr(L"Add to ZIP"), r);
                        }});
    }
    std::wstring verb = move ? Tr(L"Move") : Tr(L"Copy"), base = from ? from->path() : L"";
    Enqueue({verb, [=](Hooks& h, Progress& p) { return move ? MoveItems(src, dest, h, p) : CopyItems(src, dest, h, p); },
             [=, this](const OpResult& r) {
                 if (from && !r.skipped && !r.cancelled && SamePath(from->path(), base)) from->list().Unmark();
                 if (finished) *finished = true;
                 Finished(verb, r);
             }});
}

void MainWindow::Dropped(const Names& files, const std::wstring& dest, bool move) {
    // Archivers and mail programs drag files from a temporary folder that they delete as soon
    // as the drop returns, so such a drop must not return before the copy is done.
    wchar_t tmp[MAX_PATH + 1] = L"";
    GetTempPathW(MAX_PATH, tmp);
    std::wstring t = NormalizePath(tmp);
    bool wait = !dragging_ && files[0].size() > t.size() && SamePath(files[0].substr(0, t.size()), t);
    auto finished = std::make_shared<bool>(false);
    RunTransfer(files, dest, move, nullptr, finished);
    MSG m;
    while (wait && !*finished) {
        BOOL r = GetMessageW(&m, nullptr, 0, 0);
        if (r <= 0) { if (r == 0) PostQuitMessage(0); break; }
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}

void MainWindow::Paste() {
    if (Fixed(cur().path())) return;
    if (cur().parked()) { ReadOnly(cur()); return; }
    bool move = false;
    Names files = FilesFromClipboard(move);
    if (files.empty()) return ShowStatus(Tr(L"There are no files on the clipboard."));
    if (move && !cur().inArchive() && !cur().remote()) OleSetClipboard(nullptr);  // cut files can be pasted only once
    RunTransfer(files, cur().path(), move);
}

// What HDir adds to the menu of the list, whatever is shown in it.
std::vector<OwnItem> MainWindow::ListItems(bool background) {
    auto item = [](int id, const wchar_t* after = L"") {
        for (auto& c : kCommands)
            if (c.id == id) return OwnItem{id, Keyed(std::wstring(Tr(c.title)) + after, Tr(c.keys))};
        return OwnItem{};
    };
    if (!background) {
        std::vector<OwnItem> v{item(C_COPY_PATH), item(C_COPY_NAME)};
        if (!cur().inArchive() && !cur().remote() && !cur().place()) v.push_back(item(C_HASH, L"…"));  // of files on a disk
        return v;
    }
    OwnItem sort{0, Tr(L"Sort")}, select{0, Tr(L"Select"), false, {item(C_SELECT, L"…"), item(C_DESELECT, L"…"), item(C_INVERT)}};
    const std::pair<int, SortBy> by[] = {{C_SORT_NAME, SortBy::Name}, {C_SORT_EXT, SortBy::Ext}, {C_SORT_DATE, SortBy::Date}, {C_SORT_SIZE, SortBy::Size}};
    for (auto& [id, s] : by) {
        sort.sub.push_back(item(id));
        sort.sub.back().checked = cur().list().sort.by == s;
    }
    std::vector<OwnItem> v{sort, select};
    if (!cur().remote() && !cur().place()) v.push_back(item(C_DIR_SIZES));  // a server does not tell them
    return v;
}

void MainWindow::ItemMenu(POINT pt, bool background) {
    Panel& p = cur();
    HWND h = p.list().hwnd();
    if (p.remote() || p.place()) return RemoteMenu(pt, background);
    if (p.inArchive()) {
        HMENU m = CreatePopupMenu();
        if (!background) {
            AppendMenuW(m, MF_STRING, 1, Keyed(Tr(L"Open"), L"Enter").c_str());
            if (!p.list().items()[p.list().cursor()].isDir()) AppendMenuW(m, MF_STRING, C_VIEW, Keyed(Tr(L"View"), L"F3").c_str());
            AppendMenuW(m, MF_STRING, C_COPY, Keyed(std::wstring(Tr(L"Extract the selected items")) + L"…", L"F6").c_str());
            if (!p.fixedArchive()) AppendMenuW(m, MF_STRING, C_DELETE, Keyed(std::wstring(Tr(L"Delete from ZIP")) + L"…", L"F8").c_str());
            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
            AddItems(m, GetMenuItemCount(m), ListItems(false));
            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        }
        bool move;
        if (!p.fixedArchive()) AppendMenuW(m, MF_STRING | (FilesFromClipboard(move).empty() ? MF_GRAYED : 0), C_PASTE, Keyed(Tr(L"Paste into the ZIP file"), L"Ctrl+V").c_str());
        AppendMenuW(m, MF_STRING, C_UNPACK, Keyed(std::wstring(Tr(L"Extract all")) + L"…", L"Alt+F9").c_str());
        if (background) {
            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
            AddItems(m, GetMenuItemCount(m), ListItems(true));
        }
        int id = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd_, nullptr);
        DestroyMenu(m);
        if (id == 1) p.OpenItem(p.list().cursor());
        else if (id) Command(id);
        return;
    }
    int own = 0;
    MenuResult r = background ? ShowFolderMenu(h, p.path(), pt, ListItems(true), own) : ShowItemMenu(h, p.path(), p.list().Selected(), pt, ListItems(false), own);
    switch (r) {
        case MenuResult::None: break;
        case MenuResult::Own: Command(own); break;
        case MenuResult::Open: p.OpenItem(p.list().cursor()); break;
        case MenuResult::OpenTab: p.OpenInTab(p.list().cursor(), true); break;
        case MenuResult::Delete: StartDelete(false); break;
        case MenuResult::Rename: p.list().BeginRename(); break;
        case MenuResult::Paste: Paste(); break;
        case MenuResult::NewFolder: StartNewFolder(); break;
        case MenuResult::NewFile: StartNewFile(); break;
        case MenuResult::Refresh: p.Refresh(); break;
    }
}

void MainWindow::View() {
    auto& list = cur().list();
    if (list.items().empty() || list.items()[list.cursor()].isDir()) return ShowStatus(Tr(L"Select a file to view."));
    if (cur().remote()) return OpenRemote(JoinPath(cur().path(), list.CursorName()), true);
    if (cur().inArchive())
        return WithTempCopy(cur().Inner(list.CursorName()), [](const std::wstring& f) { OpenViewer({f}, 0); });
    std::vector<std::wstring> files;
    size_t at = 0;
    for (size_t i = 0; i < list.items().size(); ++i) {
        if (list.items()[i].isDir()) continue;
        if ((int)i == list.cursor()) at = files.size();
        files.push_back(JoinPath(cur().path(), list.items()[i].name));
    }
    OpenViewer(std::move(files), at);
}

void MainWindow::EditFile() {
    if (ReadOnly(cur())) return;
    auto& list = cur().list();
    if (list.items().empty() || list.items()[list.cursor()].isDir()) return ShowStatus(Tr(L"Select a file to edit."));
    RunEditor(JoinPath(cur().path(), list.items()[list.cursor()].name));
}

void MainWindow::RunEditor(const std::wstring& path) {
    std::wstring file = L"\"" + path + L"\"";
    std::wstring editor = editor_.empty() ? L"notepad.exe" : editor_, dir = ParentPath(path);
    if ((INT_PTR)ShellExecuteW(hwnd_, nullptr, editor.c_str(), file.c_str(), dir.c_str(), SW_SHOWNORMAL) <= 32)
        ShowError(Tr(L"Could not start the editor: {0}", editor));
}

void MainWindow::ChooseEditor() {
    wchar_t file[MAX_PATH] = L"";
    if (editor_.size() < MAX_PATH) wcscpy(file, editor_.c_str());
    OPENFILENAMEW o{};
    o.lStructSize = sizeof o;
    o.hwndOwner = hwnd_;
    std::wstring types = FileTypes({{Tr(L"Programs"), L"*.exe"}});
    o.lpstrFilter = types.c_str();
    o.lpstrFile = file;
    o.nMaxFile = MAX_PATH;
    o.lpstrTitle = Tr(L"Choose the editor for F4");
    o.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&o)) return;
    editor_ = file;
    ShowStatus(Tr(L"Editor: {0}", LeafName(editor_)));
}

void MainWindow::StartDelete(bool permanent) {
    auto names = cur().list().Selected();
    if (names.empty()) return ShowStatus(Tr(L"Nothing is selected."));
    if (Fixed(cur().path())) return;
    if (cur().inArchive()) {
        std::wstring zip = cur().archive();
        Dialog d;
        d.title = Tr(L"Delete from ZIP");
        d.text = Tr(L"Delete {0} {0:item|items} from {1}? This cannot be undone.", names.size(), LeafName(zip)) + Listing(names);
        d.buttons = {{IDOK, Tr(L"Delete")}, {IDCANCEL, Tr(L"Cancel")}};
        d.defaultId = IDCANCEL;
        Names inner;  // before asking: the panel may go to another folder meanwhile
        for (auto& n : names) inner.push_back(cur().Inner(n));
        if (RunDialog(hwnd_, d) != IDOK) return;
        return Enqueue({Tr(L"Delete from ZIP"), [=](Hooks& h, Progress& p) { return RemoveFromZip(zip, inner, h, p); },
                        [this](const OpResult& r) { Finished(Tr(L"Delete from ZIP"), r); }});
    }
    if (cur().remote()) {
        std::wstring server = RemoteBase(cur().path());
        Dialog d;
        d.title = Tr(L"Delete on the server");
        d.text = Tr(L"Delete {0} {0:item|items} on {1}? A server has no Recycle Bin, so this cannot be undone.", names.size(), LeafName(server + L"/")) + Listing(names);
        d.buttons = {{IDOK, Tr(L"Delete")}, {IDCANCEL, Tr(L"Cancel")}};
        d.defaultId = IDCANCEL;
        auto src = FullPaths(cur().path(), names);
        if (RunDialog(hwnd_, d) != IDOK) return;
        return Enqueue({Tr(L"Delete"), [=](Hooks& h, Progress& p) { return RemoteDelete(src, h, p); },
                        [=, this](const OpResult& r) { Finished(Tr(L"Delete"), r, nullptr, L"", server); }});
    }
    auto src = FullPaths(cur().path(), names);  // before asking, as above
    if (!AskDelete(hwnd_, permanent, names)) return;
    Enqueue({Tr(L"Delete"), [=](Hooks& h, Progress& p) { return DeleteItems(src, permanent, h, p); },
             [this](const OpResult& r) { Finished(Tr(L"Delete"), r); }});
}

void MainWindow::StartNewFolder() {
    if (ReadOnly(cur(), true)) return;
    Panel* p = &cur();
    std::wstring dir = p->path();
    Dialog d;
    d.title = Tr(L"New folder");
    d.text = Tr(L"Enter a name for the new folder.");
    d.hasInput = true;
    d.input = Tr(L"New folder");
    d.buttons = {{IDOK, Tr(L"Create")}, {IDCANCEL, Tr(L"Cancel")}};
    d.validate = IsRemote(dir) ? CheckRemoteName : CheckName;
    if (RunDialog(hwnd_, d) != IDOK) return;
    std::wstring name = d.input;
    if (IsRemote(dir))  // in the queue, where it can be cancelled
        return Enqueue({Tr(L"New folder"), [=](Hooks& h, Progress& q) { return RemoteMakeFolder(dir, name, h, q); },
                        [=, this](const OpResult& r) { Finished(Tr(L"New folder"), r, SamePath(p->path(), dir) ? p : nullptr, name, RemoteBase(dir)); }});
    jobs_.Quick({Tr(L"New folder"), [=](Hooks& h, Progress&) { return MakeFolder(dir, name, h); },
                 [=, this](const OpResult& r) { Finished(Tr(L"New folder"), r, SamePath(p->path(), dir) ? p : nullptr, name); }});
}

void MainWindow::StartNewFile() {
    if (ReadOnly(cur())) return;
    Panel* p = &cur();
    std::wstring dir = p->path();
    Dialog d;
    d.title = Tr(L"New file");
    d.text = Tr(L"Enter a name for the new file, with its extension.");
    d.hasInput = true;
    d.input = Tr(L"New file.txt");
    d.check = Tr(L"Open it in the editor");
    d.checked = true;
    d.buttons = {{IDOK, Tr(L"Create")}, {IDCANCEL, Tr(L"Cancel")}};
    d.validate = CheckName;
    if (RunDialog(hwnd_, d) != IDOK) return;
    std::wstring name = d.input;
    jobs_.Quick({Tr(L"New file"), [=](Hooks& h, Progress&) { return MakeFile(dir, name, h); },
                 [=, this, edit = d.checked](const OpResult& r) {
                     Finished(Tr(L"New file"), r, SamePath(p->path(), dir) ? p : nullptr, name);
                     if (edit && r.done) RunEditor(JoinPath(dir, name));
                 }});
}

void MainWindow::SelectPattern(bool mark) {
    Dialog d;
    d.title = mark ? Tr(L"Select by pattern") : Tr(L"Deselect by pattern");
    d.text = Tr(L"Enter a part of the name, or a pattern with * and ?.\n"
                L"Separate several with ; and write what to leave out after |.\n\n"
                L"Examples: *.jpg;*.png     *.* | *.bak");
    d.hasInput = true;
    d.input = pattern_;
    d.check = Tr(L"Folders too");
    d.checked = patternDirs_;
    d.buttons = {{IDOK, mark ? Tr(L"Select") : Tr(L"Deselect")}, {IDCANCEL, Tr(L"Cancel")}};
    d.validate = [](const std::wstring& s) { return NamePattern(s).empty() ? Tr(L"Enter a pattern.") : L""; };
    if (RunDialog(hwnd_, d) != IDOK) return;
    pattern_ = d.input;
    patternDirs_ = d.checked;
    if (!cur().list().MarkMatching(NamePattern(pattern_), mark, patternDirs_))
        ShowStatus(mark ? Tr(L"No item matches the pattern: {0}", pattern_) : Tr(L"No selected item matches the pattern: {0}", pattern_));
}

// One per line. On ".." it is the open folder itself.
void MainWindow::CopyNames(bool paths) {
    Panel& p = cur();
    auto names = p.list().Selected();
    std::wstring s;
    for (auto& n : names) s += (s.empty() ? L"" : L"\r\n") + (paths ? JoinPath(p.path(), n) : IsOwnPlace(p.path()) ? LeafName(n) : n);
    if (names.empty()) s = paths && !IsOwnPlace(p.path()) ? p.path() : LeafName(p.path());
    if (!CopyText(hwnd_, s)) return ShowError(Tr(L"Could not copy to the clipboard."));
    if (names.size() > 1) ShowStatus(paths ? Tr(L"Copied {0} {0:path|paths}.", names.size()) : Tr(L"Copied {0} {0:name|names}.", names.size()));
    else ShowStatus(paths ? Tr(L"Copied the path: {0}", s) : Tr(L"Copied the name: {0}", s));
}

void MainWindow::StartRename(Panel& panel, const std::wstring& from, const std::wstring& to) {
    Panel* p = &panel;
    std::wstring dir = p->path(), path = JoinPath(dir, from);
    if (IsRemote(dir)) {
        if (std::wstring why = CheckRemoteName(to); !why.empty()) return ShowError(why);
        return Enqueue({Tr(L"Rename"), [=](Hooks& h, Progress& q) { return RemoteRename(path, to, h, q); },
                        [=, this](const OpResult& r) { Finished(Tr(L"Rename"), r, SamePath(p->path(), dir) ? p : nullptr, r.done ? to : from, RemoteBase(dir)); }});
    }
    jobs_.Quick({Tr(L"Rename"), [=](Hooks& h, Progress&) { return RenameItem(path, to, h); },
                 [=, this](const OpResult& r) {
                     Finished(Tr(L"Rename"), r, SamePath(p->path(), dir) ? p : nullptr, r.done ? to : from);
                 }});
}

void MainWindow::StartUndo() {
    if (jobs_.busy()) return ShowStatus(Tr(L"You can undo once the current operation has finished."));
    if (undo_.empty()) return ShowStatus(Tr(L"There is nothing to undo."));
    UndoRecord rec = undo_.back();
    bool bins = std::any_of(rec.steps.begin(), rec.steps.end(), [](auto& s) { return s.kind == UndoStep::CreatedTree; });
    if (bins) {
        Dialog d;
        d.title = Tr(L"Undo");
        d.text = rec.title + L"\n\n" + Tr(L"The files that this operation created go to the Recycle Bin.");
        d.buttons = {{IDOK, Tr(L"Undo it")}, {IDCANCEL, Tr(L"Cancel")}};
        if (RunDialog(hwnd_, d) != IDOK) return;
    }
    undo_.pop_back();
    Enqueue({Tr(L"Undo"), [=](Hooks& h, Progress& p) { return Undo(rec, h, p); },
             [this](const OpResult& r) { Finished(Tr(L"Undo"), r); }});
}

// ---- Tools ----

bool MainWindow::ReadOnly(const Panel& p, bool worksOnServer) {
    if (p.remote()) {
        if (p.parked()) ShowStatus(Tr(L"Not connected. F5 connects to the server."));
        else if (!worksOnServer) ShowStatus(Tr(L"This is not possible on a server. Copy the files to this computer with F6 first."));
        return p.parked() || !worksOnServer;
    }
    if (p.place()) return Fixed(p.path());
    if (p.inArchive()) ShowStatus(Tr(L"This is not possible inside an archive. Extract the files with F6 first."));
    return p.inArchive();
}

bool MainWindow::Fixed(const std::wstring& place) {
    if (IsOwnPlace(place)) {
        ShowStatus(Tr(L"This is only a list of places. Open a folder first."));
        return true;
    }
    if (IsPlace(place)) {
        ShowStatus(Tr(L"This is only a list of computers and shared folders. Open a shared folder first."));
        return true;
    }
    std::wstring zip, inner;
    if (!SplitArchive(place, zip, inner) || IsZipName(zip)) return false;
    ShowStatus(Tr(L"Only ZIP files can be changed. This archive can only be read."));
    return true;
}

void MainWindow::Search(const std::wstring& name) {
    Panel& p = cur();
    if (p.remote() || p.place()) return ShowStatus(Tr(L"Only folders of this computer can be searched. Ctrl+S filters the open folder."));
    OpenSearch(p.inArchive() ? ParentPath(p.archive()) : p.path(), FoundHost(), name);
}

// What the search windows can do with what they have found.
SearchHost MainWindow::FoundHost() {
    SearchHost host;
    host.reveal = [this](const std::wstring& path) {
        SetForegroundWindow(hwnd_);
        cur().Go(ParentPath(path), LeafName(path));
    };
    host.run = [this](HWND owner, FoundAction a, const std::vector<std::wstring>& paths, SearchHost::Done done) {
        return RunFound(owner, a, paths, std::move(done));
    };
    return host;
}

// The lists of all files are for this computer only, so they do not go into the folder that may travel to others with the
// user. With a settings file elsewhere, as beside the program on a stick, they stay next to it.
std::wstring MainWindow::IndexFolder() const {
    wchar_t roaming[MAX_PATH]{}, local[MAX_PATH]{};
    const std::wstring config = ParentPath(NormalizePath(opt_.config));
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, roaming)) && SamePath(config, JoinPath(roaming, L"HDir")) &&
        SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, local))) {
        CreateDirectoryW(JoinPath(local, L"HDir").c_str(), nullptr);
        return JoinPath(JoinPath(local, L"HDir"), L"index");
    }
    return JoinPath(config, L"hdir-index");
}

void MainWindow::ClearIndex() {
    const std::wstring folder = IndexFolder();
    const unsigned long long size = PcSearchStored(folder);
    Dialog d;
    d.title = Tr(L"Delete the file list of this PC");
    d.text = Tr(L"\"Find on this PC\" keeps the names of all files in a list on this computer ({0}). It is made again the next time you search.\nYour files stay as they are.", FormatSize(size));
    d.buttons = {{IDOK, Tr(L"Delete")}, {IDCANCEL, Tr(L"Cancel")}};
    if (RunDialog(hwnd_, d) != IDOK) return;
    HCURSOR before = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    bool ok = ClearPcSearch(folder);
    SetCursor(before);
    if (ok) ShowStatus(Tr(L"The file list was deleted."));
    else ShowError(Tr(L"The file list could not be deleted."));
}

bool MainWindow::RunFound(HWND owner, FoundAction a, const std::vector<std::wstring>& found, SearchHost::Done done) {
    auto src = WithoutNested(found);  // what is inside a chosen folder goes along with it
    bool move = a == FoundAction::Move, transfer = move || a == FoundAction::Copy;
    std::wstring verb = !transfer ? Tr(L"Delete") : move ? Tr(L"Move") : Tr(L"Copy");
    std::wstring dest = cur().inArchive() ? ParentPath(cur().archive()) : cur().path();
    std::vector<std::wstring> names;  // the same name can be there twice, so each with its folder
    for (auto& s : src) names.push_back(LeafName(s) + L"  (" + LeafName(ParentPath(s)) + L")");
    if (transfer ? !AskFolder(owner, verb, TransferQuestion(move, names.size()), names, dest) : !AskDelete(owner, a == FoundAction::Erase, names)) return false;
    if (transfer && (IsRemote(dest) || IsPlace(dest))) {
        Dialog d;
        d.title = verb;
        d.text = Tr(L"Choose a folder of this computer. Files are copied to a server with F6.");
        d.buttons = {{IDOK, Tr(L"OK")}};
        RunDialog(owner, d);
        return false;
    }
    auto gone = std::make_shared<std::vector<std::wstring>>();
    Enqueue({verb, [=](Hooks& h, Progress& p) {
                 std::vector<std::wstring> there;  // the list can be older than the disk
                 for (auto& s : src) if (Stat(s).exists()) there.push_back(s);
                 OpResult r;
                 if (!there.empty())
                     r = !transfer ? DeleteItems(there, a == FoundAction::Erase, h, p) : move ? MoveItems(there, dest, h, p) : CopyItems(there, dest, h, p);
                 if (there.size() < src.size()) {
                     r.skipped += (int)(src.size() - there.size());
                     if (r.note.empty()) r.note = Tr(L"Some items were already gone.");
                 }
                 for (auto& s : src) if (!Stat(s).exists()) gone->push_back(s);
                 return r;
             },
             [=, this](const OpResult& r) {
                 Finished(verb, r);
                 done(Outcome(verb, r), !r.skipped && !r.cancelled, *gone);
             },
             owner});
    return true;
}

void MainWindow::Usage() {
    Panel& p = cur();
    if (IsOwnPlace(p.path())) { Fixed(p.path()); return; }
    if (p.remote() || p.place()) return ShowStatus(Tr(L"The sizes of folders on a server cannot be calculated."));
    OpenUsage(p.inArchive() ? ParentPath(p.archive()) : p.path(), [this](const std::wstring& path) {
        SetForegroundWindow(hwnd_);
        if (IsRoot(path)) cur().Go(path);
        else cur().Go(ParentPath(path), LeafName(path));
    });
}

void MainWindow::FindBox() {
    std::vector<PaletteItem> v;
    for (auto& f : g.favs) v.push_back({Tr(L"Favorite"), f.label, f.path, [this, p = f.path] { cur().GoFavourite(p); }});
    for (auto& f : g.recent)
        if (!SamePath(f, cur().path())) v.push_back({Tr(L"Recent"), LeafName(f), f, [this, f] { cur().Go(f); }});
    std::wstring here = cur().path();
    for (auto& e : cur().list().items()) {
        if (e.isParent()) continue;
        std::wstring name = e.name;
        v.push_back({e.isDir() ? Tr(L"Folder") : Tr(L"File"), cur().list().Label(e), L"", [=, this] {
                         if (!SamePath(cur().path(), here)) return;
                         auto& now = cur().list().items();
                         for (size_t i = 0; i < now.size(); ++i)
                             if (now[i].name == name) { if (now[i].isDir()) cur().OpenItem((int)i); else cur().Refresh(name); return; }
                     }, true});
    }
    RECT a;
    GetClientRect(hwnd_, &a);
    int width = std::min(S(520), (int)a.right - S(16));
    a.left = std::min((int)btns_.Find(C_FIND)->rc.left, (int)a.right - S(8) - width);
    a.right = a.left + width;
    a.top = TopH();
    MapWindowPoints(hwnd_, nullptr, (POINT*)&a, 2);
    OpenPalette(a, std::move(v), [this, here](const std::wstring& q) {
        std::vector<PaletteItem> r;
        if (q.find_first_of(L":\\/%") != std::wstring::npos) {
            std::wstring p = NormalizePath(q, here);
            r.push_back({Tr(L"Go to"), p, L"", [this, p] { cur().Go(p); }, true});
        }
        r.push_back({Tr(L"Search"), Tr(L"Find the name '{0}' here and in subfolders", q), L"", [this, q] { Search(q); }});
        return r;
    });
}

// ---- Quick view ----

void MainWindow::QuickView() {
    if (grid_.covered) grid_.covered = 0;
    else grid_.PlacePreviews();
    FitPreviews();
    Layout();
}

// One window for each covered panel. A window that stays keeps its panel if it can, so that nothing is loaded again.
void MainWindow::FitPreviews() {
    unsigned left = grid_.covered;
    for (auto& q : previews_) {
        if (q.hwnd && left >> q.panel & 1) left &= ~(1u << q.panel);
        else q.panel = -1;
    }
    for (auto& q : previews_) {
        if (q.panel >= 0) continue;
        for (int i = 0; i < 4 && q.panel < 0; ++i) if (left >> i & 1) q.panel = i;
        if (q.panel >= 0) {
            left &= ~(1u << q.panel);
            if (!q.hwnd) q.hwnd = CreatePreview(hwnd_, [this] { SetFocus(cur().list().hwnd()); });
        } else if (HWND h = q.hwnd) {
            q = {};
            if (GetFocus() == h) SetFocus(cur().list().hwnd());
            DestroyWindow(h);
        }
    }
    UpdateQuickView();
}

// In the colours and the language of now.
void MainWindow::RemakePreviews() {
    unsigned covered = std::exchange(grid_.covered, 0);
    FitPreviews();
    grid_.covered = covered;
    FitPreviews();
}

void MainWindow::UpdateQuickView() {
    KillTimer(hwnd_, TIMER_QUICK);
    for (auto& q : previews_) if (q.hwnd) UpdatePreview(q, *p_[grid_.Source(q.panel)]);
}

void MainWindow::UpdatePreview(Preview& q, Panel& p) {
    auto& list = p.list();
    std::wstring path, note;
    if (list.items().empty() || list.items()[list.cursor()].isParent()) note = Tr(L"Select a file to preview it here.");
    else {
        const Entry& e = list.items()[list.cursor()];
        path = JoinPath(p.path(), e.name);
        if (e.isDir()) note = Tr(L"This is a folder: {0}", list.Label(e));
        else if (p.remote()) note = Tr(L"Press F3 to view a file on a server.");
        else if (p.inArchive()) note = Tr(L"Press F3 to view a file inside an archive.");
        else if (e.attr & (FILE_ATTRIBUTE_OFFLINE | 0x00400000 /* RECALL_ON_DATA_ACCESS */)) note = Tr(L"This file is online-only. Opening it would download it, so there is no preview.");
        FILETIME t = e.mtime;
        path += L"|" + std::to_wstring(e.size) + L"|" + std::to_wstring(((ULONGLONG)t.dwHighDateTime << 32) | t.dwLowDateTime);
    }
    if (path + note == q.shown && !q.shown.empty()) return;  // nothing new, after a mere refresh
    q.shown = path + note;
    ShowPreview(q.hwnd, path.substr(0, path.find(L'|')), note);
}

void MainWindow::MultiRename() {
    Panel& p = cur();
    if (ReadOnly(p)) return;
    auto& all = p.list().items();
    bool marked = std::any_of(all.begin(), all.end(), [](auto& e) { return e.marked; });
    std::vector<RenameItemIn> items;
    for (auto& e : all)
        if (!e.isParent() && (marked ? e.marked : !e.isDir())) items.push_back({e.name, e.isDir(), e.mtime});
    if (items.empty()) return ShowStatus(Tr(L"There are no files to rename."));
    // Hidden files take part in the check for clashes, so the folder is read once more.
    std::wstring dir = p.path();
    auto present = std::make_shared<std::vector<std::wstring>>();
    jobs_.Quick({L"", [=](Hooks&, Progress&) {
                     for (auto& e : ListDirectory(dir, {true, false}).entries) present->push_back(e.name);
                     return OpResult{};
                 },
                 [=, this](const OpResult&) {
                     OpenMultiRename(dir, items, *present, [this](const std::wstring& d, const RenameList& v) {
                         Enqueue({Tr(L"Rename"), [=](Hooks& h, Progress& q) { return RenameMany(d, v, h, q); },
                                  [this](const OpResult& r) { Finished(Tr(L"Rename"), r); }});
                     });
                 }});
}

// What is marked in all the panels shown, from left to right: files, or folders. false: one of those panels is where
// comparing does not work, and the user has been told.
bool MainWindow::MarkedEverywhere(bool folders, std::vector<std::vector<std::wstring>>& out) {
    for (int i : grid_.LeftToRight()) {
        Panel& p = *p_[i];
        std::vector<std::wstring> v;
        for (auto& e : p.list().items())
            if (e.marked && !e.isParent() && e.isDir() == folders) v.push_back(JoinPath(p.path(), e.name));
        if (!v.empty() && ReadOnly(p)) return false;
        out.push_back(std::move(v));
    }
    return true;
}

// As the text: two selected folders in all the panels, or one alone on the left. With none selected, the folder at
// the cursor, against the one of the same name beside it or the one at the cursor there.
void MainWindow::Compare() {
    auto folders = [](Panel& p, bool marked) {
        std::vector<std::wstring> v;
        auto& all = p.list().items();
        for (size_t i = 0; i < all.size(); ++i)
            if (all[i].isDir() && !all[i].isParent() && (marked ? all[i].marked : (int)i == p.list().cursor()))
                v.push_back(JoinPath(p.path(), all[i].name));
        return v;
    };
    const bool onRight = grid_.active & 1;
    std::vector<std::vector<std::wstring>> marked;
    if (!MarkedEverywhere(true, marked)) return;
    auto [count, left, right] = PickTwo(marked);
    if (count > 2) {
        Dialog d;
        d.title = Tr(L"Compare folders");
        d.text = Tr(L"Select only two folders to compare.");
        d.buttons = {{IDOK, Tr(L"OK")}};
        RunDialog(hwnd_, d);
        return;
    }
    if (count == 0) {
        if (ReadOnly(cur())) return;
        std::vector<std::wstring> here = folders(cur(), false), there;
        if (here.empty()) return ShowStatus(Tr(L"Select a folder to compare."));
        left = here[0];
        if (Panel* o = other(); o && !ReadOnly(*o)) {
            for (auto& e : o->list().items())
                if (e.isDir() && !e.isParent() && SamePath(e.name, LeafName(left))) there = {JoinPath(o->path(), e.name)};
            if (there.empty()) there = folders(*o, false);
            if (!there.empty() && !SamePath(there[0], left)) right = there[0];
            if (onRight && !right.empty()) std::swap(left, right);
        }
    }
    OpenCompare(left, right, [this](const std::vector<SyncOp>& ops, std::function<void()> after) {
        Enqueue({Tr(L"Synchronize"), [=](Hooks& h, Progress& q) { return SyncItems(ops, h, q); },
                 [=, this](const OpResult& r) {
                     Finished(Tr(L"Synchronize"), r);
                     after();
                 }});
    });
}

// The selected files and folders of the active panel; a single list of checksums is checked instead.
void MainWindow::Checksums() {
    Panel& p = cur();
    if (ReadOnly(p)) return;
    auto names = p.list().Selected();
    if (names.empty()) return ShowStatus(Tr(L"Nothing is selected."));
    OpenChecksums(FullPaths(p.path(), names), {[this](const std::wstring& path) {
                                                   SetForegroundWindow(hwnd_);
                                                   cur().Go(ParentPath(path), LeafName(path));
                                               },
                                               [this] { for (Panel* q : p_) q->Refresh(); }});
}

// Two marked files in all the panels, or else this file and the one on the other side: that of the same
// name, or the one at the cursor.
void MainWindow::CompareText() {
    auto files = [](Panel& p, bool marked) {
        std::vector<std::wstring> v;
        auto& all = p.list().items();
        for (size_t i = 0; i < all.size(); ++i)
            if (!all[i].isDir() && (marked ? all[i].marked : (int)i == p.list().cursor())) v.push_back(JoinPath(p.path(), all[i].name));
        return v;
    };
    // Selected files decide, the same whichever panel is active: two in all, or one alone on the left.
    const bool onRight = grid_.active & 1;
    std::vector<std::vector<std::wstring>> marked;
    if (!MarkedEverywhere(false, marked)) return;
    auto [count, left, right] = PickTwo(marked);
    if (count == 1 || count == 2) return OpenTextCompare(left, right);
    if (count > 2) {
        Dialog d;
        d.title = Tr(L"Compare text");
        d.text = Tr(L"Select only two files to compare.");
        d.buttons = {{IDOK, Tr(L"OK")}};
        RunDialog(hwnd_, d);
        return;
    }
    // None selected: the file under the cursor, against the same name or the cursor beside it.
    if (ReadOnly(cur())) return;
    std::vector<std::wstring> here = files(cur(), false), there;
    if (here.empty()) return ShowStatus(Tr(L"Select a file to compare."));
    if (!other()) return ShowStatus(Tr(L"There is no panel beside this one."));
    Panel& o = *other();
    if (ReadOnly(o)) return;
    for (auto& e : o.list().items())
        if (!e.isDir() && SamePath(e.name, LeafName(here[0]))) there = {JoinPath(o.path(), e.name)};
    if (!there.empty() && SamePath(there[0], here[0])) there.clear();
    if (there.empty()) there = files(o, false);
    std::wstring second = there.empty() || SamePath(there[0], here[0]) ? L"" : there[0];
    if (onRight && !second.empty()) OpenTextCompare(second, here[0]);
    else OpenTextCompare(here[0], second);  // a file alone goes on the left
}

void MainWindow::Pack() {
    Panel* p = &cur();
    if (ReadOnly(*p)) return;
    auto names = p->list().Selected();
    if (names.empty()) return ShowStatus(Tr(L"Nothing is selected."));
    std::wstring stem = LeafName(p->path());
    if (names.size() == 1) {
        stem = names[0];
        auto& all = p->list().items();
        bool dir = std::any_of(all.begin(), all.end(), [&](auto& e) { return e.name == stem && e.isDir(); });
        size_t dot = stem.find_last_of(L'.');
        if (dot != std::wstring::npos && dot > 0 && !dir) stem.resize(dot);
    }
    while (!stem.empty() && (stem.back() == L':' || stem.back() == L'.')) stem.pop_back();
    std::wstring base = p->path();
    Dialog d;
    d.title = Tr(L"Compress to ZIP");
    d.text = Tr(L"Compress {0} {0:item|items} to this ZIP file:", names.size()) + Listing(names);
    d.hasInput = true;
    d.input = JoinPath(base, stem + L".zip");  // next to what goes into it
    const std::wstring proposed = d.input;
    d.buttons = {{IDOK, Tr(L"Compress")}, {IDCANCEL, Tr(L"Cancel")}};
    d.validate = [=](const std::wstring& s) {
        std::wstring f = NormalizePath(s, base);
        if (s.find_first_not_of(L" \"") == std::wstring::npos || IsRoot(f)) return std::wstring(Tr(L"Enter the path of the new file."));
        return CheckName(LeafName(f));
    };
    if (RunDialog(hwnd_, d) != IDOK) return;
    if (IsRemote(d.input)) return ShowStatus(Tr(L"Choose a folder of this computer. Files are copied to a server with F6."));
    std::wstring zip = d.input == proposed ? proposed : NormalizePath(d.input, base);
    if (!IsZipName(zip)) zip += L".zip";
    auto src = FullPaths(base, names);
    Enqueue({Tr(L"Compress"), [=](Hooks& h, Progress& q) { return PackItems(src, zip, h, q); },
             [=, this](const OpResult& r) {
                 if (!r.skipped && !r.cancelled && SamePath(p->path(), base)) p->list().Unmark();
                 Finished(Tr(L"Compress"), r);
             }});
}

void MainWindow::Unpack() {
    Panel* p = &cur();
    std::vector<std::wstring> zips, names;
    if (ReadOnly(*p) && p->remote()) return;
    if (p->inArchive()) zips.push_back(p->archive());
    else
        for (auto& n : p->list().Selected())
            if (IsArchiveName(n)) zips.push_back(JoinPath(p->path(), n));
    if (zips.empty()) return ShowStatus(Tr(L"Select the archives to extract."));
    for (auto& z : zips) names.push_back(LeafName(z));
    Panel* o = other();
    std::wstring here = ParentPath(zips[0]);
    Dialog d;
    d.title = Tr(L"Extract archives");
    d.text = Tr(L"Extract to this folder:") + Listing(names);
    d.hasInput = true;
    d.input = !o || o->inArchive() || o->remote() || o->place() ? here : o->path();
    const std::wstring proposed = d.input;
    d.check = Tr(L"Into a folder of its own for each archive");
    d.checked = true;
    d.buttons = {{IDOK, Tr(L"Extract")}, {IDCANCEL, Tr(L"Cancel")}};
    d.validate = [](const std::wstring& s) {
        return s.find_first_not_of(L" \"") == std::wstring::npos ? Tr(L"Enter the path of a folder.") : L"";
    };
    if (RunDialog(hwnd_, d) != IDOK) return;
    std::wstring dest = d.input == proposed ? proposed : NormalizePath(d.input, here);
    for (auto& z : zips) {
        std::wstring stem = ArchiveStem(LeafName(z));
        while (!stem.empty() && (stem.back() == L' ' || stem.back() == L'.')) stem.pop_back();
        Extract(z, {L""}, d.checked && !stem.empty() ? JoinPath(dest, stem) : dest, p);
    }
}

void MainWindow::Extract(const std::wstring& zip, const std::vector<std::wstring>& items, const std::wstring& dest, Panel* from) {
    std::wstring base = from->path();
    if (IsPlace(dest)) { Fixed(dest); return; }
    if (IsRemote(dest)) return ShowStatus(Tr(L"Choose a folder of this computer. Files are copied to a server with F6."));
    Enqueue({Tr(L"Extract"), [=](Hooks& h, Progress& q) { return ExtractItems(zip, items, dest, h, q); },
             [=, this](const OpResult& r) {
                 if (!r.skipped && !r.cancelled && SamePath(from->path(), base)) from->list().Unmark();
                 Finished(Tr(L"Extract"), r);
             }});
}

// Deletes an HDir temp folder: two levels, and only plain files in them.
static void RemoveTemp(const std::wstring& dir) {
    for (auto& a : ListDirectory(dir, {true, false}).entries) {
        std::wstring sub = JoinPath(dir, a.name);
        for (auto& b : ListDirectory(sub, {true, false}).entries) {
            std::wstring f = ToApiPath(JoinPath(sub, b.name));
            if (b.isDir()) continue;
            SetFileAttributesW(f.c_str(), FILE_ATTRIBUTE_NORMAL);
            DeleteFileW(f.c_str());
        }
        RemoveDirectoryW(ToApiPath(sub).c_str());
    }
    RemoveDirectoryW(ToApiPath(dir).c_str());
}

std::wstring MainWindow::NewTemp() {
    if (temp_.empty()) {
        wchar_t t[MAX_PATH + 1] = L"";
        GetTempPathW(MAX_PATH, t);
        temp_ = NormalizePath(t) + L"\\HDir_zip_" + std::to_wstring(GetCurrentProcessId());
        for (auto& e : ListDirectory(NormalizePath(t), {true, false}).entries) {  // left behind by earlier runs
            if (!e.isDir() || e.name.rfind(L"HDir_zip_", 0)) continue;
            DWORD pid = wcstoul(e.name.c_str() + 9, nullptr, 10);
            HANDLE other = pid == GetCurrentProcessId() ? nullptr : OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (other) CloseHandle(other);
            else if (pid == GetCurrentProcessId() || GetLastError() == ERROR_INVALID_PARAMETER) RemoveTemp(JoinPath(NormalizePath(t), e.name));
        }
    }
    return JoinPath(temp_, std::to_wstring(++tempCount_));
}

void MainWindow::WithTempCopy(const std::wstring& inner, std::function<void(const std::wstring&)> use) {
    std::wstring zip = cur().archive(), dir = NewTemp();
    ShowStatus(Tr(L"Extracting…"), Say::Passing);
    jobs_.Quick({L"", [=](Hooks& h, Progress& q) { return ExtractItems(zip, {inner}, dir, h, q); },
                 [=](const OpResult& r) {
                     if (r.done) { ShowStatus(L""); use(JoinPath(dir, LeafName(inner))); }
                     else if (r.cancelled) ShowStatus(L"");
                     else ShowError(r.note.empty() ? Tr(L"Could not extract the file.") : r.note);
                 }});
}

// ---- Servers ----

void MainWindow::LoadServers() {
    size_t slash = opt_.config.find_last_of(L"\\/");
    SetKnownHostsFile((slash == std::wstring::npos ? L"" : opt_.config.substr(0, slash + 1)) + L"hdir_known_hosts");
    for (int i = 0; i < std::clamp(set_.GetInt("servers", 0), 0, 500); ++i) {
        std::string k = "server" + std::to_string(i);
        RemoteServer s;
        s.url = NormalizePath(set_.Get(k + ".url"));
        RemoteAddress a;
        if (!ParseRemote(s.url, a)) continue;
        s.name = set_.Get(k + ".name");
        s.keyFile = set_.Get(k + ".key");
        s.certificate = set_.Get(k + ".certificate");
        s.plainOk = set_.GetInt(k + ".plainOk", 0) != 0;
        s.oldNames = set_.GetInt(k + ".oldNames", 0) != 0;
        SetRemoteServer(s);
        g.servers.push_back(std::move(s));
    }
}

void MainWindow::Servers() {
    OpenServers([this](const std::wstring& url) {
        SetForegroundWindow(hwnd_);
        FocusPanel(grid_.active);
        cur().Go(url);
    }, [this] { Save(); });
}

void MainWindow::Disconnect() {
    if (!cur().remote()) return ShowStatus(Tr(L"No folder on a server is open in this panel."));
    std::wstring base = RemoteBase(cur().path());
    RemoteDisconnect(base);
    for (Panel* p : Made()) p->Disconnected(base);
    ShowStatus(Tr(L"Disconnected from {0}.", LeafName(base + L"/")));
}

void MainWindow::RemoteMenu(POINT pt, bool background) {
    Panel& p = cur();
    const bool place = p.place();  // nothing can be changed there
    enum { OPEN = 1, OPEN_TAB };
    HMENU m = CreatePopupMenu();
    auto add = [&](int id, const std::wstring& s) { AppendMenuW(m, MF_STRING, (UINT_PTR)id, s.c_str()); };
    if (!p.parked()) {
        bool any = !background && !p.list().items().empty() && !p.list().items()[p.list().cursor()].isParent(), dir = any && p.list().items()[p.list().cursor()].isDir();
        if (any) {
            add(OPEN, Keyed(Tr(L"Open"), L"Enter"));
            if (dir) add(OPEN_TAB, Keyed(Tr(L"Open in a new tab"), L"Ctrl+Enter"));
            else add(C_VIEW, Keyed(Tr(L"View"), L"F3"));
            if (!place) add(C_COPY, Keyed(std::wstring(Tr(L"Copy to the other panel")) + L"…", L"F6"));
            if (!place) add(C_RENAME, Keyed(Tr(L"Rename"), L"F2"));
            if (!place) add(C_DELETE, Keyed(std::wstring(Tr(L"Delete on the server")) + L"…", L"F8"));
            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
            AddItems(m, GetMenuItemCount(m), ListItems(false));
            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        }
        bool move;
        if (!place) add(C_NEWDIR, Keyed(std::wstring(Tr(L"New folder")) + L"…", L"F7"));
        if (!place && !FilesFromClipboard(move).empty()) add(C_PASTE, Keyed(Tr(L"Paste"), L"Ctrl+V"));
    }
    add(C_REFRESH, Keyed(Tr(L"Refresh"), L"F5"));
    if (background) {
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AddItems(m, GetMenuItemCount(m), ListItems(true));
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    }
    if (!place && !p.parked()) add(C_DISCONNECT, Tr(L"Disconnect from the server"));
    int id = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd_, nullptr);
    DestroyMenu(m);
    if (id == OPEN) p.OpenItem(p.list().cursor());
    else if (id == OPEN_TAB) p.OpenInTab(p.list().cursor(), true);
    else if (id) Command(id);
}

void MainWindow::OpenRemote(const std::wstring& path, bool view) {
    std::wstring dir = NewTemp();
    auto file = std::make_shared<std::wstring>();
    Enqueue({Tr(L"Download"), [=](Hooks& h, Progress& p) { return DownloadTemp(path, dir, *file, h, p); },
             [=, this](const OpResult& r) {
                 Layout();
                 if (closing_ && !jobs_.busy()) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                 else if (file->empty()) ShowStatus(Outcome(Tr(L"Download"), r), How(r));
                 else if (view) OpenViewer({*file}, 0);
                 else {
                     OpenWithShell(*file);
                     ShowStatus(Tr(L"This is a temporary copy. Changes to it are not saved on the server."));
                 }
             }});
}

// A worker thread waits for the answer.
void MainWindow::OnRemoteAsk(RemoteAsk& a) {
    std::wstring server = LeafName(a.base + L"/"), text = a.text.substr(0, 600);
    if (IsIconic(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
    Dialog d;
    d.title = server;
    d.defaultId = IDCANCEL;  // Enter must not accept what was not read
    std::wstring yes;
    switch (a.kind) {
        case RemoteAsk::Password:
        case RemoteAsk::Prompt:
            d.text = a.kind == RemoteAsk::Password ? Tr(L"Enter the password for {0}.", a.base) : Tr(L"{0} asks:", server) + L"\n\n" + text;
            d.hasInput = d.secret = true;
            if (a.wrong) d.problem = Tr(L"That was wrong. Please try again.");
            d.defaultId = IDOK;
            yes = Tr(L"OK");
            break;
        case RemoteAsk::HostKey:
            d.text = Tr(L"This is the first connection to {0}. Its key has this fingerprint:", server) + L"\n\n" + (a.print.empty() ? text : a.print) + L"\n\n" +
                     Tr(L"Compare it with the one you know from the owner of the server. If they differ, another computer may be pretending to be it. HDir remembers the key and will refuse to connect when it changes.");
            yes = Tr(L"Trust this key");
            break;
        case RemoteAsk::Certificate:
            d.text = Tr(L"The certificate of {0} is not valid.", server) + L"\n" + text + L"\n\nSHA-256: " + a.print + L"\n\n" +
                     Tr(L"Another computer may be pretending to be this server. Continue only if you know this fingerprint, as that of a device of your own.");
            yes = Tr(L"Trust this certificate");
            break;
        case RemoteAsk::Plain:
            d.text = Tr(L"FTP is not encrypted: everyone on the way to {0} can read the password and the files. Use SFTP or FTPS if the server offers one of them.", server);
            yes = Tr(L"Connect without encryption");
            break;
    }
    d.buttons = {{IDOK, yes}, {IDCANCEL, Tr(L"Cancel")}};
    a.ok = RunDialog(hwnd_, d) == IDOK;
    if (a.ok) a.answer = d.input;
    if (!d.input.empty()) SecureZeroMemory(d.input.data(), d.input.size() * sizeof(wchar_t));
}

bool MainWindow::PreTranslate(const MSG& m) {
    if (m.message != WM_KEYDOWN && m.message != WM_SYSKEYDOWN) return false;
    if (toolbar_.dragging()) {
        if (m.wParam == VK_ESCAPE) ReleaseCapture();
        return true;
    }
    for (Panel* p : Made())
        if (p->draggingFav()) {
            if (m.wParam == VK_ESCAPE) ReleaseCapture();
            return true;
        }
    if (!IsChild(hwnd_, m.hwnd)) return false;
    wchar_t cls[16];
    GetClassNameW(m.hwnd, cls, 16);
    if (!_wcsicmp(cls, L"Edit")) return false;  // typing in the path bar
    if ((m.hwnd == previews_[0].hwnd || m.hwnd == previews_[1].hwnd) && !(m.wParam == 'Q' && GetKeyState(VK_CONTROL) < 0)) return false;  // it has keys of its own
    struct Key { WPARAM vk; int mod; int cmd; };  // mod: 1 Ctrl, 2 Shift, 4 Alt
    static const Key keys[] = {
        {VK_F1, 0, C_KEYS}, {VK_F10, 0, C_MENU}, {VK_TAB, 0, C_SWITCH}, {VK_TAB, 2, C_SWITCH_BACK}, {'Q', 3, C_QUAD},
        {'1', 1, C_PANEL}, {'2', 1, C_PANEL + 1}, {'3', 1, C_PANEL + 2}, {'4', 1, C_PANEL + 3},
        {VK_TAB, 1, C_TAB_NEXT}, {VK_TAB, 3, C_TAB_PREV},
        {VK_F3, 0, C_VIEW}, {VK_F4, 0, C_EDIT}, {VK_F5, 0, C_REFRESH}, {VK_F6, 0, C_COPY}, {VK_F6, 2, C_MOVE},
        {VK_F7, 0, C_NEWDIR}, {VK_F8, 0, C_DELETE}, {VK_DELETE, 0, C_DELETE}, {VK_F9, 0, C_SIDEBAR},
        {VK_ADD, 0, C_SELECT}, {VK_SUBTRACT, 0, C_DESELECT}, {VK_MULTIPLY, 0, C_INVERT},
        {VK_OEM_PLUS, 1, C_SELECT}, {VK_OEM_MINUS, 1, C_DESELECT}, {'I', 1, C_INVERT},  // for keyboards without a number pad
        {VK_RETURN, 6, C_DIR_SIZES},
        {'N', 1, C_NEWFILE}, {'C', 3, C_COPY_PATH}, {'C', 6, C_COPY_NAME}, {VK_OEM_3, 1, C_TERMINAL}, {VK_DOWN, 4, C_RECENT},
        {VK_F8, 2, C_DELETE_FOREVER}, {VK_DELETE, 2, C_DELETE_FOREVER}, {VK_F2, 0, C_RENAME},
        {'Z', 1, C_UNDO}, {'D', 1, C_FAVS}, {'S', 1, C_FILTER}, {'C', 1, C_CLIP_COPY}, {'X', 1, C_CLIP_CUT}, {'V', 1, C_PASTE},
        {'2', 3, C_THUMBS}, {VK_F1, 4, C_DRIVE_L}, {VK_F2, 4, C_DRIVE_R},
        {VK_LEFT, 4, C_BACK}, {VK_RIGHT, 4, C_FWD}, {VK_UP, 4, C_UP}, {VK_BACK, 0, C_UP},
        {'T', 1, C_TAB_NEW}, {VK_RETURN, 1, C_TAB_OPEN}, {'W', 1, C_TAB_CLOSE}, {'R', 1, C_REFRESH}, {'H', 1, C_HIDDEN}, {'G', 1, C_GIT},
        {'L', 1, C_PATH}, {'U', 1, C_SWAP}, {'U', 3, C_SWAP_ROWS}, {VK_OEM_5, 1, C_ROOT}, {'E', 1, C_FIND}, {'Q', 1, C_QUICK}, {'D', 3, C_USAGE}, {'F', 1, C_SEARCH}, {'F', 3, C_PC_SEARCH}, {'K', 1, C_SERVERS},
        {'M', 1, C_MULTI_RENAME}, {VK_F2, 2, C_COMPARE}, {VK_F2, 1, C_DIFF}, {'K', 3, C_HASH}, {VK_F5, 4, C_PACK}, {VK_F9, 4, C_UNPACK},
        {VK_F3, 1, C_SORT_NAME}, {VK_F4, 1, C_SORT_EXT}, {VK_F5, 1, C_SORT_DATE}, {VK_F6, 1, C_SORT_SIZE},
        // As in Explorer, beside the keys above.
        {VK_RETURN, 4, C_PROPERTIES}, {'N', 3, C_NEWDIR}, {'D', 4, C_PATH}};
    auto down = [](int vk) { return GetKeyState(vk) < 0 ? 1 : 0; };
    int mod = down(VK_CONTROL) | down(VK_SHIFT) << 1 | down(VK_MENU) << 2;
    if (m.wParam == VK_OEM_PLUS && mod == 3) mod = 1;  // most keyboards have the + above another sign
    if (mod == 4 && m.wParam >= '0' && m.wParam <= '9') {  // Alt and a digit of the upper row: a tab of the active panel
        Command(C_TAB_DIGIT + (int)(m.wParam - '0'));
        return true;
    }
    for (auto& k : keys)
        if (k.vk == m.wParam && k.mod == mod) {
            if (k.cmd == C_TAB_CLOSE && m.lParam & 1 << 30) return true;  // held down it would close everything
            Command(k.cmd);
            return true;
        }
    return false;
}

int MainWindow::OnSplitter(POINT p) const {
    RECT all{}, r;
    int right = 0, bottom = PanelRect(grid_.Shows(0) ? 0 : 1).bottom;  // of the left ones and of the upper ones
    for (int i = 0; i < 4; ++i) {
        if (!grid_.Shows(i)) continue;
        r = PanelRect(i);
        UnionRect(&all, &all, &r);
        if (!(i & 1) && !grid_.Wide(i)) right = r.right;
    }
    if (!PtInRect(&all, p)) return 0;
    int x = p.x - right, y = p.y - bottom, near_ = S(14);  // the crossing itself would be hard to hit
    bool col = x >= -S(1) && x <= S(9), row = grid_.quad && y >= -S(1) && y <= S(9);
    if ((col || row) && grid_.quad && x >= -near_ && x <= S(8) + near_ && y >= -near_ && y <= S(8) + near_) return 3;
    return col ? 1 : row ? 2 : 0;
}

LRESULT CALLBACK MainWindow::Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCREATE) {
        auto* self = (MainWindow*)((CREATESTRUCTW*)l)->lpCreateParams;
        self->hwnd_ = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)self);
    }
    auto* self = (MainWindow*)GetWindowLongPtrW(h, GWLP_USERDATA);
    return self ? self->Handle(m, w, l) : DefWindowProcW(h, m, w, l);
}

// ---- The top row as title bar ----

// How far the edges of a window reach beyond the screen while it is maximized; also where its size is changed.
static int FrameWidth(HWND h) {
    UINT dpi = GetDpiForWindow(h);
    return GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
}

RECT MainWindow::CaptionButton(int hit) const {
    RECT c;
    GetClientRect(hwnd_, &c);
    if (Classic()) {  // as in old Windows: minimize and maximize side by side, the close button a little apart, all as big as the tools
        int w = BarSize(32) + S(2), x = c.right - S(10) - w - (hit == HTCLOSE ? 0 : S(4) + w * (hit == HTMAXBUTTON ? 1 : 2));
        return {x, 0, x + w, TopH()};
    }
    int x = c.right - S(46) * (hit == HTCLOSE ? 1 : hit == HTMAXBUTTON ? 2 : 3);
    return {x, 0, x + S(46), TopH()};
}

LRESULT MainWindow::HitTop(POINT p) {
    if (!IsZoomed(hwnd_) && p.y < FrameWidth(hwnd_)) return HTTOP;
    for (int hit : {HTMINBUTTON, HTMAXBUTTON, HTCLOSE}) {
        RECT b = CaptionButton(hit);
        if (PtInRect(&b, p)) return hit;
    }
    if (p.y >= TopH() || !ready_) return HTCLIENT;
    if (btns_.Hit(p)) return HTCLIENT;
    RECT find = btns_.Find(C_FIND)->rc;  // the small gaps between the buttons do not move the window
    return p.x >= S(10) && p.x < find.right && p.y >= find.top && p.y < find.bottom ? HTCLIENT : HTCAPTION;
}

bool MainWindow::Frame(UINT m, WPARAM w, LPARAM l, LRESULT& result) {
    result = 0;
    auto caption = [](WPARAM hit) { return hit == HTMINBUTTON || hit == HTMAXBUTTON || hit == HTCLOSE; };
    auto show = [this](int hot) {
        if (hot == captionHot_) return;
        captionHot_ = hot;
        RECT r = CaptionButton(HTMINBUTTON);
        r.right = CaptionButton(HTCLOSE).right;
        InvalidateRect(hwnd_, &r, FALSE);
    };
    POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    switch (m) {
        case WM_NCCALCSIZE: {  // the usual frame on three sides, and nothing above
            RECT& r = *(RECT*)l;  // also the first one of NCCALCSIZE_PARAMS
            LONG top = r.top;
            result = DefWindowProcW(hwnd_, m, w, l);
            r.top = top;
            if (!IsZoomed(hwnd_)) return true;
            r.top += FrameWidth(hwnd_);
            // A taskbar that hides itself only comes back if the window leaves it a little room.
            MONITORINFO mi{};
            mi.cbSize = sizeof mi;
            GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &mi);
            for (UINT edge : {ABE_LEFT, ABE_TOP, ABE_RIGHT, ABE_BOTTOM}) {
                APPBARDATA a{};
                a.cbSize = sizeof a;
                a.uEdge = edge;
                a.rc = mi.rcMonitor;
                if (!SHAppBarMessage(ABM_GETAUTOHIDEBAREX, &a)) continue;
                if (edge == ABE_LEFT) r.left = std::max(r.left, mi.rcMonitor.left + 2);
                if (edge == ABE_TOP) r.top = std::max(r.top, mi.rcMonitor.top + 2);
                if (edge == ABE_RIGHT) r.right = std::min(r.right, mi.rcMonitor.right - 2);
                if (edge == ABE_BOTTOM) r.bottom = std::min(r.bottom, mi.rcMonitor.bottom - 2);
            }
            return true;
        }
        case WM_NCHITTEST:
            result = DefWindowProcW(hwnd_, m, w, l);
            if (result != HTCLIENT) return true;  // the other edges
            ScreenToClient(hwnd_, &p);
            result = HitTop(p);
            return true;
        case WM_NCACTIVATE:
            lit_ = w != 0;
            InvalidateRect(hwnd_, nullptr, FALSE);
            return false;
        // Windows would draw buttons of its own while one of them is pressed.
        case WM_NCMOUSEMOVE: {
            show(caption(w) ? (int)w : 0);
            TRACKMOUSEEVENT tm{sizeof tm, TME_LEAVE | TME_NONCLIENT, hwnd_, 0};
            TrackMouseEvent(&tm);
            return false;
        }
        case WM_NCMOUSELEAVE: show(0); captionDown_ = 0; return false;
        case WM_NCLBUTTONDOWN:
        case WM_NCLBUTTONDBLCLK:
            captionDown_ = caption(w) ? (int)w : 0;
            return captionDown_ != 0;
        case WM_NCLBUTTONUP: {
            int down = std::exchange(captionDown_, 0);
            if (!caption(w)) return false;
            if ((int)w != down) return true;
            show(0);
            WPARAM command = w == HTCLOSE ? SC_CLOSE : w == HTMINBUTTON ? SC_MINIMIZE : IsZoomed(hwnd_) ? SC_RESTORE : SC_MAXIMIZE;
            PostMessageW(hwnd_, WM_SYSCOMMAND, command, l);
            return true;
        }
        case WM_NCRBUTTONDOWN: return w == HTCAPTION;
        case WM_NCRBUTTONUP:  // the menu of the toolbar, as on its buttons; Alt+Space has that of the window
            if (w != HTCAPTION) return false;
            ScreenToClient(hwnd_, &p);
            toolbar_.Menu(p);
            return true;
    }
    return false;
}

LRESULT MainWindow::Handle(UINT m, WPARAM w, LPARAM l) {
    if (LRESULT result; Frame(m, w, l, result)) return result;
    POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    switch (m) {
        case WM_PAINT: Paint(); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_SIZE: if (ready_ && w != SIZE_MINIMIZED) Layout(); return 0;
        case WM_MENUCHAR: return MenuKey((HMENU)l, (wchar_t)LOWORD(w));
        case WM_GETMINMAXINFO: ((MINMAXINFO*)l)->ptMinTrackSize = {S(640), MinHeight()}; return 0;
        case WM_DPICHANGED: {
            UINT was = g.dpi;
            g.dpi = HIWORD(w);
            UpdateFonts();
            const RECT* r = (RECT*)l;
            SetWindowPos(hwnd_, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            if (ready_) Restyle(was);
            return 0;
        }
        case WM_DEVICECHANGE:
            // A moment later, as a disk with several volumes tells of each.
            if ((w == DBT_DEVICEARRIVAL || w == DBT_DEVICEREMOVECOMPLETE) && ready_ && l && ((DEV_BROADCAST_HDR*)l)->dbch_devicetype == DBT_DEVTYP_VOLUME)
                SetTimer(hwnd_, TIMER_DRIVES, 500, nullptr);
            return TRUE;
        case WM_SETTINGCHANGE:
            if (l && !wcscmp((const wchar_t*)l, L"ImmersiveColorSet") && g.mode == ThemeMode::System && ready_) {
                bool was = g.th.dark;
                UpdateTheme();
                if (was != g.th.dark) Restyle(g.dpi);
            }
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(w) != WA_INACTIVE && ready_ && !HIWORD(w)) {
                SetFocus(cur().list().hwnd());
                for (Panel* p : Made()) p->SyncDrives();
                // Back from another program, which may have changed the folders.
                for (Panel* p : Shown())
                    if (p->list().total() && !p->remote() && !IsNetworkPlace(p->path())) p->Refresh();  // looking for computers takes long
            }
            return 0;
        case WM_APPCOMMAND: {  // mouse back/forward buttons
            int c = GET_APPCOMMAND_LPARAM(l);
            if (c == APPCOMMAND_BROWSER_BACKWARD) { Command(C_BACK); return TRUE; }
            if (c == APPCOMMAND_BROWSER_FORWARD) { Command(C_FWD); return TRUE; }
            break;
        }
        case WM_APP_MESSAGE: {
            std::unique_ptr<std::wstring> s((std::wstring*)l);
            if (messageBad_ && !message_.empty() && (w == (WPARAM)Say::Passing || s->empty())) return 0;
            message_ = *s;
            messageBad_ = w == (WPARAM)Say::Error;
            SetTimer(hwnd_, TIMER_MESSAGE, messageBad_ ? 10000 : 4000, nullptr);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        case WM_THUMB: InvalidateRect(hwnd_, nullptr, FALSE); return 0;
        case WM_APP_ASK: jobs_.OnAsk(l); return 0;
        case WM_APP_REMOTE: OnRemoteAsk(*(RemoteAsk*)l); return 0;
        case WM_APP_JOB_DONE: jobs_.OnDone(l); return 0;
        case WM_TIMER:
            if (w == TIMER_PROGRESS) {
                if (!jobs_.busy()) KillTimer(hwnd_, w);
                RECT r = status_;
                r.bottom += S(2);
                InvalidateRect(hwnd_, &r, FALSE);
                return 0;
            }
            KillTimer(hwnd_, w);
            if (w == TIMER_QUICK) { UpdateQuickView(); return 0; }
            if (w == TIMER_ICONS) { toolbar_.LoadIcons(); return 0; }
            if (w == TIMER_DRIVES) {
                for (Panel* p : Made()) p->SyncDrives();
                for (Panel* p : Shown()) if (p->path() == kThisPc) p->Refresh();
                return 0;
            }
            message_.clear();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;

        case WM_SETCURSOR: {
            if ((HWND)w != hwnd_ || LOWORD(l) != HTCLIENT) break;
            POINT q;
            GetCursorPos(&q);
            ScreenToClient(hwnd_, &q);
            SetCursor(LoadCursorW(nullptr, std::array{IDC_ARROW, IDC_SIZEWE, IDC_SIZENS, IDC_SIZEALL}[OnSplitter(q)]));
            return TRUE;
        }
        case WM_MOUSEMOVE:
            if (sizing_) {
                RECT c;
                GetClientRect(hwnd_, &c);
                if (sizing_ & 1) split_ = std::clamp(MulDiv(pt.x - S(12), 1000, std::max(1, (int)c.right - S(24))), 150, 850);
                if (sizing_ & 2) splitRows_ = std::clamp(MulDiv(pt.y - TopH() - S(4), 1000, std::max(1, (int)c.bottom - TopH() - BottomH() - S(8))), 200, 800);
                Layout();
            } else {
                btns_.MouseMove(pt);
                toolbar_.Move(pt);
            }
            return 0;
        case WM_MOUSELEAVE: btns_.MouseLeave(); toolbar_.Leave(); return 0;
        case WM_LBUTTONUP: if (sizing_) ReleaseCapture(); else toolbar_.Up(pt); return 0;
        case WM_CAPTURECHANGED: sizing_ = 0; toolbar_.Cancel(); return 0;
        case WM_RBUTTONUP:
            if (pt.y < TopH()) {
                const Button* b = btns_.Hit(pt);
                toolbar_.Menu(pt, nullptr, b ? b->id : 0);
            }
            return 0;
        case WM_LBUTTONDBLCLK:
            if (int s = OnSplitter(pt)) {  // the same size on both sides
                if (s & 1) split_ = 500;
                if (s & 2) splitRows_ = 500;
                Layout();
                return 0;
            }
            [[fallthrough]];  // elsewhere, two quick clicks are just two clicks
        case WM_LBUTTONDOWN:
            if (const Button* b = btns_.Hit(pt)) {
                btns_.Press(pt);
                if (b->enabled) Command(b->id);
            } else if (toolbar_.Down(pt)) {
                SetCapture(hwnd_);
            } else if (int s = OnSplitter(pt)) {
                sizing_ = s;
                SetCapture(hwnd_);
            }
            return 0;
        case WM_CLOSE:
            if (CloseMenuFirst(hwnd_)) return 0;
            if (jobs_.busy()) {
                if (closing_) return 0;
                Dialog d;
                d.title = Tr(L"Close HDir");
                d.text = Tr(L"A file operation is still running. Stop it and close HDir?\nFiles that are already finished stay as they are.");
                d.buttons = {{IDOK, Tr(L"Stop and close")}, {IDCANCEL, Tr(L"Keep working")}};
                d.defaultId = IDCANCEL;
                if (RunDialog(hwnd_, d) != IDOK) return 0;
                closing_ = true;
                jobs_.CancelAll();
                if (jobs_.busy()) return 0;  // Finished() closes the window once the worker has stopped
            }
            if (!ToolWindow::MayCloseAll()) { closing_ = false; return 0; }
            Save();
            DestroyWindow(hwnd_);
            return 0;
        case WM_ENDSESSION: if (w) Save(); return 0;
        case WM_DESTROY:
            ready_ = false;
            if (!temp_.empty()) RemoveTemp(temp_);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd_, m, w, l);
}

}  // namespace ui
