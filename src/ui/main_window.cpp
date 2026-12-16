#include "ui/main_window.h"

#include <commdlg.h>
#include <psapi.h>
#include <shlobj.h>
#include <windowsx.h>

#include <algorithm>
#include <memory>

#include "core/zip.h"
#include "ui/dialog.h"
#include "ui/palette.h"
#include "ui/thumbs.h"
#include "ui/tool_window.h"
#include "ui/tools.h"
#include "ui/viewer.h"

namespace ui {
using namespace core;

enum Cmd {
    C_BACK = 100, C_FWD, C_REFRESH, C_SETTINGS, C_SEARCH,
    C_VIEW, C_EDIT, C_COPY, C_MOVE, C_NEWDIR, C_DELETE,
    C_SWITCH, C_UP, C_ROOT, C_PATH, C_SIDEBAR, C_SWAP, C_HIDDEN, C_COMPACT,
    C_TAB_NEW, C_TAB_CLOSE, C_TAB_NEXT, C_TAB_PREV, C_DRIVE_L, C_DRIVE_R,
    C_SORT_NAME, C_SORT_EXT, C_SORT_DATE, C_SORT_SIZE,
    C_THEME_SYS, C_THEME_LAST = C_THEME_SYS + kThemes - 1,  // in the order of ThemeMode
    C_RENAME, C_DELETE_FOREVER, C_UNDO, C_CANCEL_JOBS,
    C_FAVS, C_FILTER, C_CLIP_COPY, C_CLIP_CUT, C_PASTE, C_EDITOR,
    C_MULTI_RENAME, C_COMPARE, C_PACK, C_UNPACK,
    C_PALETTE, C_USAGE, C_SPACES, C_SPACE_SAVE, C_QUICK, C_GIT,
    C_SELECT, C_DESELECT, C_INVERT, C_DIR_SIZES, C_NEWFILE, C_COPY_PATH, C_COPY_NAME, C_TERMINAL, C_RECENT,
    C_DIFF, C_HASH, C_THUMBS, C_TOOLBAR
};
enum { TIMER_MESSAGE = 1, TIMER_PROGRESS, TIMER_QUICK, TIMER_ICONS };

// What the command palette offers. find: further words people may look for.
static const struct { int id; const wchar_t *title, *keys, *find; } kCommands[] = {
    {C_SEARCH, L"파일 검색", L"Alt+F7", L"찾기 find search"},
    {C_QUICK, L"빠른 보기: 반대쪽 패널에 미리보기", L"Ctrl+Q", L"quick view preview"},
    {C_MULTI_RENAME, L"여러 파일 이름 바꾸기", L"Ctrl+M", L"일괄 rename"},
    {C_COMPARE, L"좌우 폴더 비교와 동기화", L"Shift+F2", L"compare sync"},
    {C_DIFF, L"두 파일의 글 비교", L"Ctrl+F2", L"텍스트 비교 diff compare text 차이"},
    {C_HASH, L"체크섬 계산과 확인", L"Ctrl+Shift+K", L"checksum hash sha256 md5 crc 해시 무결성"},
    {C_USAGE, L"디스크 사용량", L"Ctrl+Shift+D", L"용량 크기 폴더 size disk"},
    {C_PACK, L"ZIP으로 압축", L"Alt+F5", L"zip pack"},
    {C_UNPACK, L"ZIP 압축 풀기", L"Alt+F9", L"unzip 해제"},
    {C_SPACES, L"작업 공간 열기", L"Ctrl+Shift+W", L"workspace"},
    {C_SPACE_SAVE, L"현재 탭들을 작업 공간으로 저장", L"", L"workspace"},
    {C_VIEW, L"보기", L"F3", L"view"},
    {C_EDIT, L"편집", L"F4", L"edit"},
    {C_COPY, L"반대쪽으로 복사", L"F5", L"copy"},
    {C_MOVE, L"반대쪽으로 이동", L"F6", L"move"},
    {C_NEWDIR, L"새 폴더 만들기", L"F7", L"new folder"},
    {C_NEWFILE, L"새 파일 만들기", L"Shift+F4", L"new file"},
    {C_SELECT, L"패턴으로 선택", L"숫자패드 +", L"select mask"},
    {C_DESELECT, L"패턴으로 선택 해제", L"숫자패드 -", L"deselect mask"},
    {C_INVERT, L"선택 반전", L"숫자패드 *", L"invert selection"},
    {C_DIR_SIZES, L"모든 폴더의 크기 계산", L"Alt+Shift+Enter", L"용량 size"},
    {C_COPY_PATH, L"전체 경로 복사", L"Ctrl+Shift+C", L"copy path 클립보드"},
    {C_COPY_NAME, L"이름만 복사", L"Alt+Shift+C", L"copy name 클립보드"},
    {C_TERMINAL, L"여기서 터미널 열기", L"Ctrl+`", L"terminal powershell cmd 명령 프롬프트"},
    {C_RECENT, L"최근 폴더", L"Alt+↓", L"recent history 기록"},
    {C_RENAME, L"이름 변경", L"F2", L"rename"},
    {C_DELETE, L"삭제 (휴지통으로)", L"F8", L"delete"},
    {C_DELETE_FOREVER, L"완전히 삭제", L"Shift+F8", L"delete"},
    {C_UNDO, L"실행 취소", L"Ctrl+Z", L"undo 되돌리기"},
    {C_CLIP_COPY, L"클립보드에 복사", L"Ctrl+C", L"copy"},
    {C_CLIP_CUT, L"잘라내기", L"Ctrl+X", L"cut"},
    {C_PASTE, L"붙여넣기", L"Ctrl+V", L"paste"},
    {C_FAVS, L"즐겨찾기", L"Ctrl+D", L"favourites"},
    {C_FILTER, L"빠른 필터", L"Ctrl+S", L"filter"},
    {C_PATH, L"경로 입력", L"Ctrl+L", L"path"},
    {C_SIDEBAR, L"사이드바 켜기/끄기", L"F9", L"폴더 트리 tree"},
    {C_TAB_NEW, L"새 탭", L"Ctrl+T", L"tab"},
    {C_TAB_CLOSE, L"탭 닫기", L"Ctrl+W", L"tab"},
    {C_SWAP, L"좌우 패널 바꾸기", L"Ctrl+U", L"swap"},
    {C_REFRESH, L"새로 고침", L"Ctrl+R", L"refresh"},
    {C_SORT_NAME, L"이름순 정렬", L"Ctrl+F3", L"sort"},
    {C_SORT_EXT, L"확장자순 정렬", L"Ctrl+F4", L"sort"},
    {C_SORT_DATE, L"날짜순 정렬", L"Ctrl+F5", L"sort"},
    {C_SORT_SIZE, L"크기순 정렬", L"Ctrl+F6", L"sort"},
    {C_THUMBS, L"썸네일뷰 켜기/끄기", L"Ctrl+Shift+F1", L"미리보기 사진 이미지 아이콘 thumbnail grid"},
    {C_HIDDEN, L"숨김 파일 표시/숨기기", L"Ctrl+H", L"hidden"},
    {C_GIT, L"Git 상태 표시/숨기기", L"", L"git"},
    {C_COMPACT, L"목록 촘촘하게/넓게", L"", L"compact"},
    {C_THEME_SYS, L"Windows 테마 따르기", L"", L"theme"},
    {C_THEME_SYS + 1, L"밝은 테마", L"", L"theme light"},
    {C_THEME_SYS + 2, L"어두운 테마", L"", L"theme dark 다크"},
    {C_THEME_SYS + 3, L"딥 블루 테마", L"", L"theme dark blue 파랑 남색 색"},
    {C_THEME_SYS + 4, L"노르드 테마", L"", L"theme dark nord 청회색 색"},
    {C_THEME_SYS + 5, L"포레스트 테마", L"", L"theme dark forest green 초록 녹색 색"},
    {C_THEME_SYS + 6, L"퍼플 나이트 테마", L"", L"theme dark purple 보라 색"},
    {C_THEME_SYS + 7, L"세피아 테마", L"", L"theme light sepia 베이지 갈색 색"},
    {C_THEME_SYS + 8, L"스카이 테마", L"", L"theme light sky blue 하늘 색"},
    {C_TOOLBAR, L"툴바 표시/숨기기", L"", L"toolbar 도구 모음"},
    {C_EDITOR, L"F4 편집기 선택", L"", L"editor"},
};
// Those that can be put on the toolbar. The names are in the users' settings, so they must never change.
// core/icon_art.cpp has an icon for each.
// Left out: what is always on screen, at the left of it or in the bar at the bottom.
static const struct { int id; const wchar_t* name; } kTools[] = {
    {C_SEARCH, L"search"}, {C_QUICK, L"quickview"}, {C_MULTI_RENAME, L"multirename"},
    {C_COMPARE, L"compare"}, {C_DIFF, L"difftext"}, {C_HASH, L"checksum"},
    {C_USAGE, L"diskusage"}, {C_PACK, L"pack"}, {C_UNPACK, L"unpack"},
    {C_SPACES, L"workspaces"}, {C_TERMINAL, L"terminal"}, {C_NEWFILE, L"newfile"},
    {C_SELECT, L"select"}, {C_DESELECT, L"deselect"}, {C_INVERT, L"invert"},
    {C_DIR_SIZES, L"foldersizes"}, {C_COPY_PATH, L"copypath"}, {C_COPY_NAME, L"copyname"},
    {C_CLIP_COPY, L"clipcopy"}, {C_CLIP_CUT, L"clipcut"}, {C_PASTE, L"paste"},
    {C_UNDO, L"undo"}, {C_RECENT, L"recent"}, {C_FAVS, L"favourites"},
    {C_FILTER, L"filter"}, {C_SIDEBAR, L"sidebar"}, {C_THUMBS, L"thumbnails"},
    {C_TAB_NEW, L"newtab"}, {C_SWAP, L"swap"}, {C_HIDDEN, L"hidden"},
    {C_GIT, L"git"},
};
static int TopH() { return S(48); }
static int BottomH() { return S(44); }

bool MainWindow::Create(const StartOptions& o, int show) {
    opt_ = o;
    set_.Load(o.config);
    g.mode = (ThemeMode)std::clamp(set_.GetInt("theme", 0), 0, kThemes - 1);
    g.showHidden = set_.GetInt("showHidden", 0) != 0;
    g.compact = set_.GetInt("compact", 0) != 0;
    g.thumb = std::clamp(set_.GetInt("thumb", 128), 32, 256);
    split_ = std::clamp(set_.GetInt("split", 500), 150, 850);
    editor_ = set_.Get("editor");
    g.git = set_.GetInt("git", 1) != 0;
    space_ = set_.Get("space");
    toolbar_.visible = set_.GetInt("toolbar", 1) != 0;
    toolbar_.items = LoadTools(set_);
    for (int i = 0, n = std::clamp(set_.GetInt("spaces", 0), 0, 100); i < n; ++i) {
        std::string k = "space" + std::to_string(i) + ".";
        Space w{set_.Get(k + "name"), {}};
        w.s.CopyFrom(set_, k, "");
        if (!w.name.empty()) spaces_.push_back(std::move(w));
    }
    int favs = set_.GetInt("favs", -1);
    for (int i = 0; i < std::min(favs, 200); ++i) {
        std::string k = "fav" + std::to_string(i);
        std::wstring path = set_.Get(k);
        if (!path.empty()) g.favs.push_back({set_.Get(k + ".label", LeafName(path)), path});
    }
    for (int i = std::clamp(set_.GetInt("recents", 0), 0, 30); i-- > 0;) PushRecent(g.recent, set_.Get("recent" + std::to_string(i)), 30);
    if (favs < 0) {  // first start
        const struct { const KNOWNFOLDERID* id; const wchar_t* label; } known[] = {
            {&FOLDERID_Desktop, L"바탕 화면"}, {&FOLDERID_Downloads, L"다운로드"}, {&FOLDERID_Documents, L"문서"}};
        for (auto& k : known) {
            PWSTR p = nullptr;
            if (SUCCEEDED(SHGetKnownFolderPath(*k.id, 0, nullptr, &p))) g.favs.push_back({k.label, p});
            CoTaskMemFree(p);
        }
    }
    InitDarkMode();
    UpdateTheme();

    WNDCLASSW wc{};
    wc.lpfnWndProc = Proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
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
    btns_.Attach(hwnd_);
    btns_.items = {
        {C_BACK, 0xE72B, L"", L"뒤로 (Alt+←)"},          {C_FWD, 0xE72A, L"", L"앞으로 (Alt+→)"},
        {C_REFRESH, 0xE72C, L"", L"새로 고침 (Ctrl+R)"}, {C_SETTINGS, 0xE713, L"", L"설정"},
        {C_VIEW, 0xE890, L"F3", L"보기 (F3)"},           {C_EDIT, 0xE70F, L"F4", L"편집 (F4)"},
        {C_COPY, 0xE8C8, L"F5", L"복사 (F5)"},           {C_MOVE, 0xE72A, L"F6", L"이동 (F6)"},
        {C_NEWDIR, 0xE8F4, L"F7", L"새 폴더 (F7)"},      {C_DELETE, 0xE74D, L"F8", L"삭제 (F8)"},
        {C_CANCEL_JOBS, 0xE711, L"", L"작업 취소"}};
    InitToolbar();

    for (Panel& panel : panels_) {
        Panel* p = &panel;
        p->Create(hwnd_);
        p->onFocus = [this, p] { Activate(p == p_[1]); };
        p->list().onRename = [this, p](const std::wstring& a, const std::wstring& b) { StartRename(*p, a, b); };
        p->list().onMenu = [this](POINT pt, bool bg) { ItemMenu(pt, bg); };
        p->onArchiveFile = [this](const std::wstring& inner) {
            WithTempCopy(inner, [](const std::wstring& f) {
                OpenWithShell(f);
                ShowStatus(L"임시 복사본을 열었습니다. 고쳐도 ZIP 파일에는 저장되지 않습니다.");
            });
        };
        p->list().onDrag = [this, p] {
            if (ReadOnly(*p)) return;
            dragging_ = true;
            DragFiles(p->list().hwnd(), p->path(), p->list().Selected());
            dragging_ = false;
        };
        p->onDrop = [this](const Names& f, const std::wstring& d, bool m) { Dropped(f, d, m); };
        p->onFavourites = [this] { for (Panel* q : p_) q->FavouritesChanged(); };
        p->onChange = [this, p] {
            if (p == &cur()) {
                UpdateButtons();
                if (quick_) SetTimer(hwnd_, TIMER_QUICK, 120, nullptr);  // not for every row while a key is held
            }
            CheckMeasure();
        };
    }
    p_[0]->LoadSettings(set_, "left.", o.left);
    p_[1]->LoadSettings(set_, "right.", o.right);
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
    Activate(set_.GetInt("activePanel", 0) == 1);
    SetFocus(cur().list().hwnd());
    UpdateWindow(hwnd_);
    SetTimer(hwnd_, TIMER_ICONS, 300, nullptr);
    return true;
}

void MainWindow::Save() {
    if (!opt_.measure.empty()) return;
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
    s.SetInt("showHidden", g.showHidden);
    s.SetInt("compact", g.compact);
    s.SetInt("thumb", g.thumb);
    s.SetInt("split", split_);
    s.SetInt("activePanel", active_);
    s.SetInt("git", g.git);
    s.SetInt("toolbar", toolbar_.visible);
    SaveTools(s, toolbar_.items);
    s.Set("space", space_);
    s.SetInt("spaces", (int)spaces_.size());
    for (size_t i = 0; i < spaces_.size(); ++i) {
        std::string k = "space" + std::to_string(i) + ".";
        s.CopyFrom(spaces_[i].s, "", k);
        s.Set(k + "name", spaces_[i].name);
    }
    if (!editor_.empty()) s.Set("editor", editor_);
    s.SetInt("favs", (int)g.favs.size());
    for (size_t i = 0; i < g.favs.size(); ++i) {
        std::string k = "fav" + std::to_string(i);
        s.Set(k, g.favs[i].path);
        s.Set(k + ".label", g.favs[i].label);
    }
    s.SetInt("recents", (int)g.recent.size());
    for (size_t i = 0; i < g.recent.size(); ++i) s.Set("recent" + std::to_string(i), g.recent[i]);
    p_[0]->SaveSettings(s, "left.");
    p_[1]->SaveSettings(s, "right.");
    s.Save(opt_.config);
}

// Time from process creation until both folders are on screen.
void MainWindow::CheckMeasure() {
    if (opt_.measure.empty() || !ready_ || p_[0]->list().items().empty() || p_[1]->list().items().empty()) return;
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
    active_ = i;
    p_[0]->SetActive(i == 0);
    p_[1]->SetActive(i == 1);
    if (quick_) Layout();
    UpdateButtons();
}

void MainWindow::UpdateButtons() {
    if (cur().path().empty()) return;
    btns_.Find(C_BACK)->enabled = cur().CanBack();
    btns_.Find(C_FWD)->enabled = cur().CanForward();
    Button* m = btns_.Find(C_MOVE);
    m->glyph = active_ ? 0xE72B : 0xE72A;
    m->bar = active_ ? -1 : 1;
    std::wstring dir = active_ ? L"왼쪽으로 " : L"오른쪽으로 ";
    std::wstring tip = dir + L"이동 (F6)";
    if (m->tip != tip) {
        m->tip = tip;
        btns_.Find(C_COPY)->tip = dir + L"복사 (F5)";
        btns_.UpdateTips();
    }
    std::wstring title = LeafName(cur().path()) + L" - HDir";
    wchar_t old[512];
    GetWindowTextW(hwnd_, old, 512);
    if (title != old) SetWindowTextW(hwnd_, title.c_str());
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
        if (i.changed) git += L", 변경 " + std::to_wstring(i.changed) + L"개";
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
    if (marked) return git + std::to_wstring(marked) + L"개 선택, " + FormatSize(size) +
                       (counting ? L" (폴더 크기 계산 중…)" : unknown ? L" (폴더 " + std::to_wstring(unknown) + L"개는 빼고)" : L"");
    return git + L"폴더 " + std::to_wstring(dirs) + L"개, 파일 " + std::to_wstring(files) + L"개";
}

void MainWindow::Layout() {
    RECT c;
    GetClientRect(hwnd_, &c);
    int CW = c.right, CH = c.bottom;
    int y = S(8), h = S(32), x = S(10);
    for (int id : {C_BACK, C_FWD, C_REFRESH}) {
        btns_.Find(id)->rc = {x, y, x + S(34), y + h};
        x += S(36);
    }
    btns_.Find(C_SETTINGS)->rc = {CW - S(44), y, CW - S(10), y + h};
    int end = toolbar_.visible ? toolbar_.Layout(x + S(9), y, h, CW - S(54) - S(188)) : toolbar_.Layout(x, y, h, x);
    search_ = {end + S(8), y, CW - S(54), y + h};

    int by = CH - BottomH() + S(6);
    x = S(10);
    for (int id : {C_VIEW, C_EDIT, C_COPY, C_MOVE, C_NEWDIR, C_DELETE}) {
        if (id == C_COPY || id == C_DELETE) x += S(13);  // room for a separator
        btns_.Find(id)->rc = {x, by, x + S(56), by + h};
        x += S(58);
    }
    status_ = {x + S(12), by, CW - S(14), by + h};
    btns_.Find(C_CANCEL_JOBS)->rc = {};
    if (jobs_.busy()) {
        btns_.Find(C_CANCEL_JOBS)->rc = {CW - S(42), by, CW - S(10), by + h};
        status_.right = CW - S(48);
    }
    btns_.UpdateTips();

    int m = S(8), gap = S(8), W = CW - 2 * m - gap, H = CH - TopH() - BottomH();
    int lw = MulDiv(W, split_, 1000);
    HDWP d = BeginDeferWindowPos(2);
    d = DeferWindowPos(d, p_[0]->hwnd(), nullptr, m, TopH(), lw, H, SWP_NOZORDER | SWP_NOACTIVATE);
    d = DeferWindowPos(d, p_[1]->hwnd(), nullptr, m + lw + gap, TopH(), W - lw, H, SWP_NOZORDER | SWP_NOACTIVATE);
    EndDeferWindowPos(d);
    for (int i = 0; i < 2; ++i) {
        bool covered = quick_ && i != active_;
        if (covered) MoveWindow(quick_, i ? m + lw + gap : m, TopH(), i ? W - lw : lw, H, TRUE);
        ShowWindow(p_[i]->hwnd(), covered ? SW_HIDE : SW_SHOWNA);
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::Paint() {
    Painter p(hwnd_);
    const Theme& t = g.th;
    Fill(p.dc, p.rc, t.window);
    Round(p.dc, search_, t.surface, t.border);
    RECT r = search_;
    r.left += S(10);
    Text(p.dc, L"\xE721", r, t.dim, g.glyph);
    r.left += S(26);
    Text(p.dc, L"명령, 파일, 폴더 찾기 (Ctrl+Shift+P)", r, t.dim, g.font);
    btns_.Paint(p.dc);
    toolbar_.Paint(p.dc);
    if (toolbar_.visible) {
        RECT b = btns_.Find(C_REFRESH)->rc;
        int x = b.right + S(5);
        Fill(p.dc, {x, b.top + S(6), x + std::max(1, S(1)), b.bottom - S(6)}, t.border);
    }
    for (int id : {C_COPY, C_DELETE}) {
        RECT b = btns_.Find(id)->rc;
        int x = b.left - S(8);
        Fill(p.dc, {x, b.top + S(6), x + std::max(1, S(1)), b.bottom - S(6)}, t.border);
    }
    if (jobs_.busy()) {
        RECT bar{status_.left, status_.bottom - S(2), status_.right, status_.bottom + S(1)};
        Fill(p.dc, bar, t.border);
        bar.right = bar.left + (int)((bar.right - bar.left) * jobs_.Fraction());
        Fill(p.dc, bar, t.accent);
    }
    Text(p.dc, StatusText(), status_, message_.empty() ? t.dim : t.text, g.font, DT_RIGHT);
}

void MainWindow::Restyle(UINT oldDpi) {
    ApplyTitleBar(hwnd_);
    p_[0]->Restyle();
    p_[1]->Restyle();
    ToolWindow::RestyleAll(oldDpi);
    RestyleViewers(oldDpi);
    if (quick_) { QuickView(); QuickView(); }  // made anew in the new colours
    Layout();
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_FRAME);
}

void MainWindow::SettingsMenu() {
    HMENU m = CreatePopupMenu();
    auto add = [&](int id, const wchar_t* s, bool on) { AppendMenuW(m, MF_STRING | (on ? MF_CHECKED : 0), id, s); };
    add(C_PALETTE, L"명령 팔레트…\tCtrl+Shift+P", false);
    add(C_QUICK, L"빠른 보기 (반대쪽 패널)\tCtrl+Q", quick_ != nullptr);
    add(C_SPACES, L"작업 공간…\tCtrl+Shift+W", false);
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    add(C_RECENT, L"최근 폴더…\tAlt+↓", false);
    add(C_TERMINAL, L"여기서 터미널 열기\tCtrl+`", false);
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    add(C_SEARCH, L"파일 검색…\tAlt+F7", false);
    add(C_MULTI_RENAME, L"여러 파일 이름 바꾸기…\tCtrl+M", false);
    add(C_COMPARE, L"좌우 폴더 비교와 동기화…\tShift+F2", false);
    add(C_DIFF, L"두 파일의 글 비교…\tCtrl+F2", false);
    add(C_HASH, L"체크섬 계산과 확인…\tCtrl+Shift+K", false);
    add(C_USAGE, L"디스크 사용량…\tCtrl+Shift+D", false);
    add(C_PACK, L"ZIP으로 압축…\tAlt+F5", false);
    add(C_UNPACK, L"ZIP 압축 풀기…\tAlt+F9", false);
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    HMENU themes = CreatePopupMenu();
    for (auto& c : kCommands) {
        if (c.id < C_THEME_SYS || c.id > C_THEME_LAST) continue;
        if (c.id == C_THEME_SYS + (int)ThemeMode::DeepBlue) AppendMenuW(themes, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(themes, MF_STRING | (c.id == C_THEME_SYS + (int)g.mode ? MF_CHECKED : 0), (UINT_PTR)c.id, c.title);
    }
    AppendMenuW(m, MF_POPUP, (UINT_PTR)themes, L"테마");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    add(C_THUMBS, L"썸네일뷰\tCtrl+Shift+F1", cur().thumbs());
    add(C_HIDDEN, L"숨김 파일 표시\tCtrl+H", g.showHidden);
    add(C_GIT, L"Git 상태 표시", g.git);
    add(C_COMPACT, L"목록 촘촘하게", g.compact);
    add(C_TOOLBAR, L"툴바 표시", toolbar_.visible);
    add(C_EDITOR, L"편집기 선택 (F4)…", false);
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    add(C_SWAP, L"좌우 패널 바꾸기\tCtrl+U", false);
    if (!undo_.empty()) {
        std::wstring s = undo_.back().title;
        if (s.size() > 50) s = s.substr(0, 50) + L"…";
        for (size_t i = 0; (i = s.find(L'&', i)) != std::wstring::npos; i += 2) s.insert(i, 1, L'&');
        add(C_UNDO, (L"실행 취소 (" + s + L")\tCtrl+Z").c_str(), false);
    }
    RECT r = btns_.Find(C_SETTINGS)->rc;
    POINT p{r.right, r.bottom + S(2)};
    ClientToScreen(hwnd_, &p);
    int id = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTALIGN, p.x, p.y, 0, hwnd_, nullptr);
    DestroyMenu(m);
    if (id) Command(id);
}

void MainWindow::Command(int id) {
    Panel& p = cur();
    if (quick_ && id == (active_ ? C_DRIVE_L : C_DRIVE_R)) QuickView();  // that panel is covered
    if (id >= C_THEME_SYS && id <= C_THEME_LAST) {
        g.mode = (ThemeMode)(id - C_THEME_SYS);
        UpdateTheme();
        return Restyle(g.dpi);
    }
    switch (id) {
        case C_BACK: p.Back(); break;
        case C_FWD: p.Forward(); break;
        case C_REFRESH: RetryThumbs(); p.Refresh(); break;
        case C_THUMBS: p.ToggleThumbs(); break;
        case C_UP: p.GoUp(); break;
        case C_ROOT: p.GoRoot(); break;
        case C_PATH: p.EditPath(); break;
        case C_SIDEBAR: p.ToggleSidebar(); break;
        case C_SWITCH: if (quick_) SetFocus(quick_); else SetFocus(p_[!active_]->list().hwnd()); break;
        case C_TAB_NEW: p.NewTab(); break;
        case C_TAB_CLOSE: p.CloseTab(p.activeTab()); break;
        case C_TAB_NEXT: p.NextTab(1); break;
        case C_TAB_PREV: p.NextTab(-1); break;
        case C_DRIVE_L: p_[0]->DriveMenu(); break;
        case C_DRIVE_R: p_[1]->DriveMenu(); break;
        case C_SORT_NAME: p.SortByColumn(SortBy::Name); break;
        case C_SORT_EXT: p.SortByColumn(SortBy::Ext); break;
        case C_SORT_DATE: p.SortByColumn(SortBy::Date); break;
        case C_SORT_SIZE: p.SortByColumn(SortBy::Size); break;
        case C_SETTINGS: SettingsMenu(); break;
        case C_SWAP:
            std::swap(p_[0], p_[1]);
            Layout();
            Activate(!active_);  // the focused panel moved to the other side
            break;
        case C_HIDDEN:
            g.showHidden = !g.showHidden;
            p_[0]->Refresh();
            p_[1]->Refresh();
            break;
        case C_COMPACT:
            g.compact = !g.compact;
            Restyle(g.dpi);
            break;
        case C_TOOLBAR:
            toolbar_.visible = !toolbar_.visible;
            toolbar_.onEdit();
            break;
        case C_SEARCH: Search(); break;
        case C_PALETTE: CommandPalette(); break;
        case C_USAGE: Usage(); break;
        case C_SPACES: SpacesMenu(); break;
        case C_SPACE_SAVE: SaveSpace(); break;
        case C_QUICK: QuickView(); break;
        case C_GIT:
            g.git = !g.git;
            for (Panel* q : p_) q->StartGit();
            UpdateButtons();
            ShowStatus(g.git ? L"Git 상태를 표시합니다." : L"Git 상태를 표시하지 않습니다.");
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
            if (!OpenTerminal(hwnd_, p.inArchive() ? ParentPath(p.archive()) : p.path())) ShowStatus(L"터미널을 열지 못했습니다.");
            break;
        case C_NEWFILE: StartNewFile(); break;
        case C_CLIP_COPY:
        case C_CLIP_CUT: {
            if (ReadOnly(p)) break;
            auto names = p.list().Selected();
            if (names.empty()) break;
            bool cut = id == C_CLIP_CUT;
            if (CopyToClipboard(hwnd_, p.path(), names, cut))
                ShowStatus(std::to_wstring(names.size()) + (cut ? L"개 항목을 잘라냈습니다. 붙여넣으면 이동합니다." : L"개 항목을 클립보드에 복사했습니다."));
            else ShowStatus(L"클립보드에 복사하지 못했습니다.");
            break;
        }
        case C_PASTE: Paste(); break;
        case C_COPY: StartTransfer(false); break;
        case C_MOVE: StartTransfer(true); break;
        case C_NEWDIR: StartNewFolder(); break;
        case C_RENAME: if (!ReadOnly(p)) p.list().BeginRename(); break;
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
    for (auto& t : kTools)
        for (auto& c : kCommands)
            if (c.id == t.id) toolbar_.offers.push_back({t.name, t.id, c.title, c.keys});
    toolbar_.Attach(hwnd_);
    toolbar_.onCommand = [this](int id) { Command(id); };
    toolbar_.isOn = [this](int id) { return IsOn(id); };
    toolbar_.onOpen = [this](const ToolItem& t) { OpenTool(t); };
    toolbar_.onEdit = [this] { Layout(); Save(); };
    toolbar_.folder = [this] { return cur().path(); };
    toolDrop_.link = [this](POINT p) {
        ScreenToClient(hwnd_, &p);
        bool over = p.y >= 0 && p.y < TopH() && p.x > btns_.Find(C_REFRESH)->rc.right && p.x < search_.right && toolbar_.DragOver(p);
        if (!over) toolbar_.DragLeave();
        return over;
    };
    toolDrop_.leave = [this] { toolbar_.DragLeave(); };
    toolDrop_.drop = [this](const Names& f, const std::wstring&, bool) { toolbar_.Drop(f); };
    toolDrop_.Register(hwnd_);
}

bool MainWindow::IsOn(int id) {
    switch (id) {
        case C_QUICK: return quick_ != nullptr;
        case C_SIDEBAR: return cur().sidebar();
        case C_THUMBS: return cur().thumbs();
        case C_HIDDEN: return g.showHidden;
        case C_GIT: return g.git;
    }
    return false;
}

void MainWindow::OpenTool(const ToolItem& t) {
    Panel& p = cur();
    if (t.kind == ToolItem::Folder) return p.Go(t.target);
    std::wstring dir = p.inArchive() ? ParentPath(p.archive()) : p.path();
    std::vector<std::wstring> files;
    if (t.pass && !p.inArchive()) {
        // A folder only if it was marked: most programs cannot open the one the cursor happens to be on.
        auto& v = p.list().items();
        bool marked = std::any_of(v.begin(), v.end(), [](auto& e) { return e.marked; });
        if (marked || (!v.empty() && !v[p.list().cursor()].isDir())) files = FullPaths(dir, p.list().Selected());
    }
    std::wstring args = ToolArguments(t, dir, files);
    if (args.size() > 30000) return ShowStatus(L"선택한 파일이 너무 많아 프로그램에 넘길 수 없습니다.");
    if ((INT_PTR)ShellExecuteW(hwnd_, nullptr, t.target.c_str(), args.c_str(), dir.c_str(), SW_SHOWNORMAL) <= 32)
        ShowStatus(L"실행하지 못했습니다: " + t.target);
    else if (t.pass && p.inArchive()) ShowStatus(L"ZIP 안의 파일은 넘기지 않고 실행했습니다.");
}

// ---- File operations ----

static std::wstring Listing(const std::vector<std::wstring>& names) {
    std::wstring s;
    for (size_t i = 0; i < names.size() && i < 5; ++i) s += L"\n  " + names[i];
    if (names.size() > 5) s += L"\n  … 외 " + std::to_wstring(names.size() - 5) + L"개";
    return s;
}
void MainWindow::Enqueue(Job j) {
    jobs_.Add(std::move(j));
    SetTimer(hwnd_, TIMER_PROGRESS, 100, nullptr);
    Layout();
}

static std::wstring Outcome(const std::wstring& verb, const OpResult& r) {
    std::wstring s = verb + (r.cancelled ? L" 취소됨" : L" 완료");
    if (r.done) s += L": " + std::to_wstring(r.done) + L"개";
    if (r.skipped) s += L", 건너뜀 " + std::to_wstring(r.skipped) + L"개";
    if (r.overwritten) s += L", 덮어씀 " + std::to_wstring(r.overwritten) + L"개 (되돌릴 수 없음)";
    if (!r.note.empty()) s = r.done ? s + L" — " + r.note : r.note;
    return s;
}

void MainWindow::Finished(const std::wstring& verb, const OpResult& r, Panel* fp, const std::wstring& focus) {
    if (!r.undo.steps.empty()) {
        undo_.push_back(r.undo);
        if (undo_.size() > 50) undo_.erase(undo_.begin());
    }
    ShowStatus(Outcome(verb, r));
    std::vector<std::wstring> dirs{p_[0]->path(), p_[1]->path()};
    for (auto& s2 : r.undo.steps) {  // places outside the two panels, such as a typed destination
        std::wstring d = ParentPath(s2.a);
        if (dirs.size() < 20 && !SamePath(dirs.back(), d)) dirs.push_back(d);
    }
    for (Panel* p : p_) {
        p->Refresh(p == fp ? focus : L"");
        p->RefreshTree(dirs);
    }
    Layout();
    if (closing_ && !jobs_.busy()) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
}

// dest: in: where a relative path starts, out: the folder.
bool MainWindow::AskFolder(HWND owner, const std::wstring& verb, const std::wstring& does, const std::vector<std::wstring>& names, std::wstring& dest) {
    Panel* other = p_[!active_];
    Dialog d;
    d.title = verb;
    d.text = std::to_wstring(names.size()) + L"개 항목을 다음 폴더로 " + does + Listing(names);
    d.hasInput = true;
    d.input = other->inArchive() ? ParentPath(other->archive()) : other->path();
    d.buttons = {{IDOK, verb}, {IDCANCEL, L"취소"}};
    d.validate = [](const std::wstring& s) {
        return s.find_first_not_of(L" \"") == std::wstring::npos ? L"폴더 경로를 입력하세요." : L"";
    };
    if (RunDialog(owner, d) != IDOK) return false;
    dest = NormalizePath(d.input, dest);
    return true;
}

static bool AskDelete(HWND owner, bool permanent, const std::vector<std::wstring>& names) {
    Dialog d;
    d.title = permanent ? L"완전히 삭제" : L"삭제";
    d.text = std::to_wstring(names.size()) +
             (permanent ? L"개 항목을 완전히 삭제합니다. 되돌릴 수 없습니다." : L"개 항목을 휴지통으로 보냅니다.") + Listing(names);
    d.buttons = {{IDOK, d.title}, {IDCANCEL, L"취소"}};
    d.defaultId = permanent ? IDCANCEL : IDOK;
    return RunDialog(owner, d) == IDOK;
}

void MainWindow::StartTransfer(bool move) {
    Panel* from = &cur();
    auto names = from->list().Selected();
    if (names.empty()) return ShowStatus(L"선택한 항목이 없습니다.");
    bool unpack = from->inArchive();
    if (unpack && move) { ReadOnly(*from); return; }
    if (!unpack && p_[!active_]->inArchive()) {
        if (move) return ShowStatus(L"ZIP 안으로는 이동할 수 없습니다. F5로 추가하세요.");
        return AddTo(p_[!active_]->path(), FullPaths(from->path(), names), from);
    }
    std::wstring verb = unpack ? L"압축 풀기" : move ? L"이동" : L"복사", base = from->path();
    std::wstring dest = unpack ? ParentPath(from->archive()) : base;
    if (!AskFolder(hwnd_, verb, unpack ? L"꺼냅니다." : verb + L"합니다.", names, dest)) return;
    if (unpack) {
        for (auto& n : names) n = from->Inner(n);
        return Extract(from->archive(), names, dest, from);
    }
    RunTransfer(FullPaths(base, names), dest, move, from);
}

void MainWindow::AddTo(const std::wstring& place, const Names& src, Panel* from) {
    std::wstring zip, inner;
    if (!SplitArchive(place, zip, inner)) return ShowStatus(L"ZIP 파일을 찾을 수 없습니다.");
    Names names;
    for (auto& s : src) names.push_back(LeafName(s));
    Dialog d;
    d.title = L"ZIP에 추가";
    d.text = std::to_wstring(src.size()) + L"개 항목을 다음 ZIP 파일에 추가합니다.\n" + LeafName(zip) + (inner.empty() ? L"" : L"\\" + inner) +
             L"\n" + Listing(names);
    d.buttons = {{IDOK, L"추가"}, {IDCANCEL, L"취소"}};
    if (RunDialog(hwnd_, d) == IDOK) RunTransfer(src, place, false, from);
}

// dest may be a place in a ZIP file. Files are only ever copied there.
void MainWindow::RunTransfer(const std::vector<std::wstring>& src, const std::wstring& dest, bool move, Panel* from,
                             std::shared_ptr<bool> finished) {
    std::wstring zip, inner;
    if (SplitArchive(dest, zip, inner)) {
        std::wstring base = from ? from->path() : L"";
        return Enqueue({L"ZIP에 추가", [=](Hooks& h, Progress& p) {
                            OpResult r = AddToZip(src, zip, inner, h, p);
                            if (move && r.done && r.note.empty()) r.note = L"원본은 그대로 두었습니다.";
                            return r;
                        },
                        [=, this](const OpResult& r) {
                            if (from && !r.skipped && !r.cancelled && SamePath(from->path(), base)) from->list().Unmark();
                            if (finished) *finished = true;
                            Finished(L"ZIP에 추가", r);
                        }});
    }
    std::wstring verb = move ? L"이동" : L"복사", base = from ? from->path() : L"";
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
    bool move = false;
    Names files = FilesFromClipboard(move);
    if (files.empty()) return ShowStatus(L"클립보드에 붙여넣을 파일이 없습니다.");
    if (move && !cur().inArchive()) OleSetClipboard(nullptr);  // cut files can be pasted only once
    RunTransfer(files, cur().path(), move);
}

void MainWindow::ItemMenu(POINT pt, bool background) {
    Panel& p = cur();
    HWND h = p.list().hwnd();
    if (p.inArchive()) {
        HMENU m = CreatePopupMenu();
        if (!background) {
            AppendMenuW(m, MF_STRING, 1, L"열기\tEnter");
            if (!p.list().items()[p.list().cursor()].isDir()) AppendMenuW(m, MF_STRING, C_VIEW, L"보기\tF3");
            AppendMenuW(m, MF_STRING, C_COPY, L"선택한 항목 꺼내기…\tF5");
            AppendMenuW(m, MF_STRING, C_DELETE, L"ZIP에서 삭제…\tF8");
            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        }
        bool move;
        AppendMenuW(m, MF_STRING | (FilesFromClipboard(move).empty() ? MF_GRAYED : 0), C_PASTE, L"붙여넣어 추가\tCtrl+V");
        AppendMenuW(m, MF_STRING, C_UNPACK, L"모두 풀기…\tAlt+F9");
        int id = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd_, nullptr);
        DestroyMenu(m);
        if (id == 1) p.OpenItem(p.list().cursor());
        else if (id) Command(id);
        return;
    }
    MenuResult r = background ? ShowFolderMenu(h, p.path(), pt) : ShowItemMenu(h, p.path(), p.list().Selected(), pt);
    switch (r) {
        case MenuResult::None: break;
        case MenuResult::Open: p.OpenItem(p.list().cursor()); break;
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
    if (list.items().empty() || list.items()[list.cursor()].isDir()) return ShowStatus(L"볼 파일을 선택하세요.");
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
    if (list.items().empty() || list.items()[list.cursor()].isDir()) return ShowStatus(L"편집할 파일을 선택하세요.");
    RunEditor(JoinPath(cur().path(), list.items()[list.cursor()].name));
}

void MainWindow::RunEditor(const std::wstring& path) {
    std::wstring file = L"\"" + path + L"\"";
    std::wstring editor = editor_.empty() ? L"notepad.exe" : editor_, dir = ParentPath(path);
    if ((INT_PTR)ShellExecuteW(hwnd_, nullptr, editor.c_str(), file.c_str(), dir.c_str(), SW_SHOWNORMAL) <= 32)
        ShowStatus(L"편집기를 실행하지 못했습니다: " + editor);
}

void MainWindow::ChooseEditor() {
    wchar_t file[MAX_PATH] = L"";
    if (editor_.size() < MAX_PATH) wcscpy(file, editor_.c_str());
    OPENFILENAMEW o{};
    o.lStructSize = sizeof o;
    o.hwndOwner = hwnd_;
    o.lpstrFilter = L"프로그램 (*.exe)\0*.exe\0";
    o.lpstrFile = file;
    o.nMaxFile = MAX_PATH;
    o.lpstrTitle = L"F4로 사용할 편집기 선택";
    o.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&o)) return;
    editor_ = file;
    ShowStatus(L"편집기: " + LeafName(editor_));
}

void MainWindow::StartDelete(bool permanent) {
    auto names = cur().list().Selected();
    if (names.empty()) return ShowStatus(L"선택한 항목이 없습니다.");
    if (cur().inArchive()) {
        std::wstring zip = cur().archive();
        Dialog d;
        d.title = L"ZIP에서 삭제";
        d.text = std::to_wstring(names.size()) + L"개 항목을 " + LeafName(zip) + L" 파일에서 삭제합니다. 되돌릴 수 없습니다." + Listing(names);
        d.buttons = {{IDOK, L"삭제"}, {IDCANCEL, L"취소"}};
        d.defaultId = IDCANCEL;
        if (RunDialog(hwnd_, d) != IDOK) return;
        for (auto& n : names) n = cur().Inner(n);
        return Enqueue({L"ZIP에서 삭제", [=](Hooks& h, Progress& p) { return RemoveFromZip(zip, names, h, p); },
                        [this](const OpResult& r) { Finished(L"ZIP에서 삭제", r); }});
    }
    if (!AskDelete(hwnd_, permanent, names)) return;
    auto src = FullPaths(cur().path(), names);
    Enqueue({L"삭제", [=](Hooks& h, Progress& p) { return DeleteItems(src, permanent, h, p); },
             [this](const OpResult& r) { Finished(L"삭제", r); }});
}

void MainWindow::StartNewFolder() {
    if (ReadOnly(cur())) return;
    Panel* p = &cur();
    std::wstring dir = p->path();
    Dialog d;
    d.title = L"새 폴더";
    d.text = L"만들 폴더의 이름을 입력하세요.";
    d.hasInput = true;
    d.input = L"새 폴더";
    d.buttons = {{IDOK, L"만들기"}, {IDCANCEL, L"취소"}};
    d.validate = CheckName;
    if (RunDialog(hwnd_, d) != IDOK) return;
    std::wstring name = d.input;
    jobs_.Quick({L"새 폴더", [=](Hooks& h, Progress&) { return MakeFolder(dir, name, h); },
                 [=, this](const OpResult& r) { Finished(L"새 폴더", r, SamePath(p->path(), dir) ? p : nullptr, name); }});
}

void MainWindow::StartNewFile() {
    if (ReadOnly(cur())) return;
    Panel* p = &cur();
    std::wstring dir = p->path();
    Dialog d;
    d.title = L"새 파일";
    d.text = L"만들 파일의 이름을 확장자까지 입력하세요.";
    d.hasInput = true;
    d.input = L"새 파일.txt";
    d.check = L"만든 뒤 편집기로 열기";
    d.checked = true;
    d.buttons = {{IDOK, L"만들기"}, {IDCANCEL, L"취소"}};
    d.validate = CheckName;
    if (RunDialog(hwnd_, d) != IDOK) return;
    std::wstring name = d.input;
    jobs_.Quick({L"새 파일", [=](Hooks& h, Progress&) { return MakeFile(dir, name, h); },
                 [=, this, edit = d.checked](const OpResult& r) {
                     Finished(L"새 파일", r, SamePath(p->path(), dir) ? p : nullptr, name);
                     if (edit && r.done) RunEditor(JoinPath(dir, name));
                 }});
}

void MainWindow::SelectPattern(bool mark) {
    Dialog d;
    d.title = mark ? L"패턴으로 선택" : L"패턴으로 선택 해제";
    d.text = L"이름 일부나 *와 ?를 쓴 패턴을 입력하세요.\n"
             L"여러 개는 ;로 나누고, 뺄 것은 | 뒤에 적습니다.\n\n"
             L"예: *.jpg;*.png     예: *.* | *.bak";
    d.hasInput = true;
    d.input = pattern_;
    d.check = L"폴더도 포함";
    d.checked = patternDirs_;
    d.buttons = {{IDOK, mark ? L"선택" : L"선택 해제"}, {IDCANCEL, L"취소"}};
    d.validate = [](const std::wstring& s) { return NamePattern(s).empty() ? L"패턴을 입력하세요." : L""; };
    if (RunDialog(hwnd_, d) != IDOK) return;
    pattern_ = d.input;
    patternDirs_ = d.checked;
    if (!cur().list().MarkMatching(NamePattern(pattern_), mark, patternDirs_))
        ShowStatus(mark ? L"패턴에 맞는 항목이 없습니다: " + pattern_ : L"패턴에 맞는 선택 항목이 없습니다: " + pattern_);
}

// One per line. On ".." it is the open folder itself.
void MainWindow::CopyNames(bool paths) {
    Panel& p = cur();
    auto names = p.list().Selected();
    std::wstring s;
    for (auto& n : names) s += (s.empty() ? L"" : L"\r\n") + (paths ? JoinPath(p.path(), n) : n);
    if (names.empty()) s = paths ? p.path() : LeafName(p.path());
    if (!CopyText(hwnd_, s)) return ShowStatus(L"클립보드에 복사하지 못했습니다.");
    ShowStatus((paths ? L"경로를 복사했습니다: " : L"이름을 복사했습니다: ") + (names.size() > 1 ? std::to_wstring(names.size()) + L"개" : s));
}

void MainWindow::StartRename(Panel& panel, const std::wstring& from, const std::wstring& to) {
    Panel* p = &panel;
    std::wstring dir = p->path(), path = JoinPath(dir, from);
    jobs_.Quick({L"이름 변경", [=](Hooks& h, Progress&) { return RenameItem(path, to, h); },
                 [=, this](const OpResult& r) {
                     Finished(L"이름 변경", r, SamePath(p->path(), dir) ? p : nullptr, r.done ? to : from);
                 }});
}

void MainWindow::StartUndo() {
    if (jobs_.busy()) return ShowStatus(L"진행 중인 작업이 끝난 뒤에 되돌릴 수 있습니다.");
    if (undo_.empty()) return ShowStatus(L"되돌릴 작업이 없습니다.");
    UndoRecord rec = undo_.back();
    bool bins = std::any_of(rec.steps.begin(), rec.steps.end(), [](auto& s) { return s.kind == UndoStep::CreatedTree; });
    if (bins) {
        Dialog d;
        d.title = L"실행 취소";
        d.text = rec.title + L"\n\n이 작업으로 만들어진 파일을 휴지통으로 보냅니다.";
        d.buttons = {{IDOK, L"되돌리기"}, {IDCANCEL, L"취소"}};
        if (RunDialog(hwnd_, d) != IDOK) return;
    }
    undo_.pop_back();
    Enqueue({L"실행 취소", [=](Hooks& h, Progress& p) { return Undo(rec, h, p); },
             [this](const OpResult& r) { Finished(L"실행 취소", r); }});
}

// ---- Tools ----

bool MainWindow::ReadOnly(const Panel& p) {
    if (p.inArchive()) ShowStatus(L"ZIP 안에서는 할 수 없는 작업입니다. F5로 꺼낸 뒤 작업하세요.");
    return p.inArchive();
}

void MainWindow::Search(const std::wstring& name) {
    Panel& p = cur();
    SearchHost host;
    host.reveal = [this](const std::wstring& path) {
        SetForegroundWindow(hwnd_);
        cur().Go(ParentPath(path), LeafName(path));
    };
    host.run = [this](HWND owner, FoundAction a, const std::vector<std::wstring>& paths, SearchHost::Done done) {
        return RunFound(owner, a, paths, std::move(done));
    };
    OpenSearch(p.inArchive() ? ParentPath(p.archive()) : p.path(), std::move(host), name);
}

bool MainWindow::RunFound(HWND owner, FoundAction a, const std::vector<std::wstring>& found, SearchHost::Done done) {
    auto src = WithoutNested(found);  // what is inside a chosen folder goes along with it
    bool move = a == FoundAction::Move, transfer = move || a == FoundAction::Copy;
    std::wstring verb = !transfer ? L"삭제" : move ? L"이동" : L"복사";
    std::wstring dest = cur().inArchive() ? ParentPath(cur().archive()) : cur().path();
    std::vector<std::wstring> names;  // the same name can be there twice, so each with its folder
    for (auto& s : src) names.push_back(LeafName(s) + L"  (" + LeafName(ParentPath(s)) + L")");
    if (transfer ? !AskFolder(owner, verb, verb + L"합니다.", names, dest) : !AskDelete(owner, a == FoundAction::Erase, names)) return false;
    auto gone = std::make_shared<std::vector<std::wstring>>();
    Enqueue({verb, [=](Hooks& h, Progress& p) {
                 std::vector<std::wstring> there;  // the list can be older than the disk
                 for (auto& s : src) if (Stat(s).exists()) there.push_back(s);
                 OpResult r;
                 if (!there.empty())
                     r = !transfer ? DeleteItems(there, a == FoundAction::Erase, h, p) : move ? MoveItems(there, dest, h, p) : CopyItems(there, dest, h, p);
                 if (there.size() < src.size()) {
                     r.skipped += (int)(src.size() - there.size());
                     if (r.note.empty()) r.note = L"이미 없어진 항목이 있습니다.";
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
    OpenUsage(p.inArchive() ? ParentPath(p.archive()) : p.path(), [this](const std::wstring& path) {
        SetForegroundWindow(hwnd_);
        if (IsRoot(path)) cur().Go(path);
        else cur().Go(ParentPath(path), LeafName(path));
    });
}

void MainWindow::CommandPalette() {
    std::vector<PaletteItem> v;
    for (size_t i = 0; i < spaces_.size(); ++i)
        v.push_back({L"작업 공간", spaces_[i].name, L"", [this, i] { OpenSpace(i); }});
    for (auto& f : g.favs) v.push_back({L"즐겨찾기", f.label, f.path, [this, p = f.path] { cur().Go(p); }});
    for (auto& f : g.recent)
        if (!SamePath(f, cur().path())) v.push_back({L"최근 폴더", LeafName(f), f, [this, f] { cur().Go(f); }, true});
    for (auto& c : kCommands) v.push_back({L"명령", c.title, c.keys, [this, id = c.id] { Command(id); }, false, c.find});
    for (auto& t : toolbar_.items)
        if (t.kind == ToolItem::Program) v.push_back({L"도구", toolbar_.NameOf(t), t.target, [this, t] { OpenTool(t); }});
    std::wstring here = cur().path();
    for (auto& e : cur().list().items()) {
        if (e.isParent()) continue;
        std::wstring name = e.name;
        v.push_back({e.isDir() ? L"폴더" : L"파일", name, L"", [=, this] {
                         if (!SamePath(cur().path(), here)) return;
                         auto& now = cur().list().items();
                         for (size_t i = 0; i < now.size(); ++i)
                             if (now[i].name == name) { if (now[i].isDir()) cur().OpenItem((int)i); else cur().Refresh(name); return; }
                     }, true});
    }
    RECT a = search_;
    a.left = std::min(a.left, a.right - S(420));  // the toolbar may leave little of it
    MapWindowPoints(hwnd_, nullptr, (POINT*)&a, 2);
    OpenPalette(a, std::move(v), [this, here](const std::wstring& q) {
        std::vector<PaletteItem> r;
        if (q.find_first_of(L":\\/%") != std::wstring::npos) {
            std::wstring p = NormalizePath(q, here);
            r.push_back({L"이동", p, L"", [this, p] { cur().Go(p); }, true});
        }
        r.push_back({L"검색", L"'" + q + L"' 이름을 하위 폴더까지 찾기", L"", [this, q] { Search(q); }});
        return r;
    });
}

// ---- Workspaces ----

void MainWindow::SpacesMenu() {
    HMENU m = CreatePopupMenu(), del = CreatePopupMenu();
    auto text = [](std::wstring s) {
        for (size_t i = 0; (i = s.find(L'&', i)) != std::wstring::npos; i += 2) s.insert(i, 1, L'&');
        return s;
    };
    for (size_t i = 0; i < spaces_.size(); ++i) {
        std::wstring key = i < 9 ? L"&" + std::to_wstring(i + 1) + L"  " : L"";
        AppendMenuW(m, MF_STRING | (spaces_[i].name == space_ ? MF_CHECKED : 0), 100 + i, (key + text(spaces_[i].name)).c_str());
        AppendMenuW(del, MF_STRING, 300 + i, text(spaces_[i].name).c_str());
    }
    if (spaces_.empty()) AppendMenuW(m, MF_STRING | MF_GRAYED, 0, L"저장된 작업 공간이 없습니다");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, 1, L"현재 탭들을 작업 공간으로 저장(&S)…");
    if (!spaces_.empty()) AppendMenuW(m, MF_POPUP, (UINT_PTR)del, L"삭제(&D)");
    else DestroyMenu(del);
    POINT p{search_.left, search_.bottom + S(2)};
    toolbar_.Below(C_SPACES, p);
    ClientToScreen(hwnd_, &p);
    int id = TrackPopupMenu(m, TPM_RETURNCMD, p.x, p.y, 0, hwnd_, nullptr);
    DestroyMenu(m);
    if (id == 1) SaveSpace();
    else if (id >= 300) DeleteSpace((size_t)id - 300);
    else if (id >= 100) OpenSpace((size_t)id - 100);
}

void MainWindow::SaveSpace() {
    Dialog d;
    d.title = L"작업 공간 저장";
    d.text = L"양쪽 패널의 탭과 정렬, 사이드바 상태를 이름을 붙여 저장합니다.\n같은 이름이 있으면 바꿉니다.";
    d.hasInput = true;
    d.input = space_.empty() ? LeafName(cur().path()) : space_;
    d.buttons = {{IDOK, L"저장"}, {IDCANCEL, L"취소"}};
    d.validate = [](const std::wstring& s) { return s.find_first_not_of(L" ") == std::wstring::npos ? L"이름을 입력하세요." : L""; };
    if (RunDialog(hwnd_, d) != IDOK) return;
    Space w{d.input, {}};
    w.name.erase(0, w.name.find_first_not_of(L' '));
    w.name.erase(w.name.find_last_not_of(L' ') + 1);
    p_[0]->SaveSettings(w.s, "left.");
    p_[1]->SaveSettings(w.s, "right.");
    w.s.SetInt("active", active_);
    w.s.SetInt("split", split_);
    space_ = w.name;
    auto i = std::find_if(spaces_.begin(), spaces_.end(), [&](auto& x) { return x.name == w.name; });
    if (i != spaces_.end()) *i = std::move(w);
    else if (spaces_.size() < 100) spaces_.push_back(std::move(w));
    else return ShowStatus(L"작업 공간은 100개까지 저장할 수 있습니다.");
    Save();
    ShowStatus(L"작업 공간을 저장했습니다: " + space_);
}

void MainWindow::OpenSpace(size_t i) {
    if (i >= spaces_.size()) return;
    if (quick_) QuickView();
    const Space w = spaces_[i];
    space_ = w.name;
    split_ = std::clamp(w.s.GetInt("split", split_), 150, 850);
    p_[0]->LoadSettings(w.s, "left.", L"");
    p_[1]->LoadSettings(w.s, "right.", L"");
    Layout();
    Activate(w.s.GetInt("active", 0) == 1);
    SetFocus(cur().list().hwnd());
    ShowStatus(L"작업 공간: " + space_);
}

void MainWindow::DeleteSpace(size_t i) {
    if (i >= spaces_.size()) return;
    Dialog d;
    d.title = L"작업 공간 삭제";
    d.text = L"'" + spaces_[i].name + L"' 작업 공간을 목록에서 지웁니다.\n폴더와 파일은 그대로 남습니다.";
    d.buttons = {{IDOK, L"삭제"}, {IDCANCEL, L"취소"}};
    if (RunDialog(hwnd_, d) != IDOK) return;
    if (space_ == spaces_[i].name) space_.clear();
    spaces_.erase(spaces_.begin() + (ptrdiff_t)i);
    Save();
}

// ---- Quick view ----

void MainWindow::QuickView() {
    if (quick_) {
        HWND h = quick_;
        quick_ = nullptr;
        KillTimer(hwnd_, TIMER_QUICK);
        if (GetFocus() == h) SetFocus(cur().list().hwnd());
        DestroyWindow(h);
        Layout();
        return;
    }
    quick_ = CreatePreview(hwnd_, [this] { SetFocus(cur().list().hwnd()); });
    quickPath_.clear();
    Layout();
    UpdateQuickView();
}

void MainWindow::UpdateQuickView() {
    if (!quick_) return;
    auto& list = cur().list();
    std::wstring path, note;
    if (list.items().empty() || list.items()[list.cursor()].isParent()) note = L"파일을 선택하면 여기에 미리 보여 줍니다.";
    else {
        const Entry& e = list.items()[list.cursor()];
        path = JoinPath(cur().path(), e.name);
        if (e.isDir()) note = L"폴더입니다: " + e.name;
        else if (cur().inArchive()) note = L"ZIP 안의 파일은 F3으로 볼 수 있습니다.";
        else if (e.attr & (FILE_ATTRIBUTE_OFFLINE | 0x00400000 /* RECALL_ON_DATA_ACCESS */)) note = L"온라인 전용 파일입니다. 열면 내려받으므로 미리 보지 않습니다.";
        FILETIME t = e.mtime;
        path += L"|" + std::to_wstring(e.size) + L"|" + std::to_wstring(((ULONGLONG)t.dwHighDateTime << 32) | t.dwLowDateTime);
    }
    if (path + note == quickPath_ && !quickPath_.empty()) return;  // nothing new, after a mere refresh
    quickPath_ = path + note;
    ShowPreview(quick_, path.substr(0, path.find(L'|')), note);
}

void MainWindow::MultiRename() {
    Panel& p = cur();
    if (ReadOnly(p)) return;
    auto& all = p.list().items();
    bool marked = std::any_of(all.begin(), all.end(), [](auto& e) { return e.marked; });
    std::vector<RenameItemIn> items;
    for (auto& e : all)
        if (!e.isParent() && (marked ? e.marked : !e.isDir())) items.push_back({e.name, e.isDir(), e.mtime});
    if (items.empty()) return ShowStatus(L"이름을 바꿀 파일이 없습니다.");
    // Hidden files take part in the check for clashes, so the folder is read once more.
    std::wstring dir = p.path();
    auto present = std::make_shared<std::vector<std::wstring>>();
    jobs_.Quick({L"", [=](Hooks&, Progress&) {
                     for (auto& e : ListDirectory(dir, {true, false}).entries) present->push_back(e.name);
                     return OpResult{};
                 },
                 [=, this](const OpResult&) {
                     OpenMultiRename(dir, items, *present, [this](const std::wstring& d, const RenameList& v) {
                         Enqueue({L"이름 변경", [=](Hooks& h, Progress& q) { return RenameMany(d, v, h, q); },
                                  [this](const OpResult& r) { Finished(L"이름 변경", r); }});
                     });
                 }});
}

void MainWindow::Compare() {
    for (Panel* p : p_) if (ReadOnly(*p)) return;
    OpenCompare(p_[0]->path(), p_[1]->path(), [this](const std::vector<SyncOp>& ops, std::function<void()> after) {
        Enqueue({L"동기화", [=](Hooks& h, Progress& q) { return SyncItems(ops, h, q); },
                 [=, this](const OpResult& r) {
                     Finished(L"동기화", r);
                     after();
                 }});
    });
}

// Two marked files of this panel, or else this file and the one on the other side: that of the same
// name, unless something is marked there, or the one at the cursor.
void MainWindow::CompareText() {
    for (Panel* p : p_) if (ReadOnly(*p)) return;
    auto files = [](Panel& p, bool marked) {
        std::vector<std::wstring> v;
        auto& all = p.list().items();
        for (size_t i = 0; i < all.size(); ++i)
            if (!all[i].isDir() && (marked ? all[i].marked : (int)i == p.list().cursor())) v.push_back(JoinPath(p.path(), all[i].name));
        return v;
    };
    auto here = files(cur(), true);
    if (here.size() == 2) return OpenTextCompare(here[0], here[1]);
    if (here.size() > 2) return ShowStatus(L"비교할 파일을 두 개만 선택하세요.");
    if (here.empty()) here = files(cur(), false);
    if (here.empty()) return ShowStatus(L"비교할 파일을 선택하세요.");
    Panel& o = *p_[!active_];
    auto there = files(o, true);
    if (there.size() > 1) return ShowStatus(L"반대쪽에서 비교할 파일을 하나만 선택하세요.");
    if (there.empty()) {
        for (auto& e : o.list().items())
            if (!e.isDir() && SamePath(e.name, LeafName(here[0]))) there = {JoinPath(o.path(), e.name)};
        if (!there.empty() && SamePath(there[0], here[0])) there.clear();
    }
    if (there.empty()) there = files(o, false);
    std::wstring other = there.empty() || SamePath(there[0], here[0]) ? L"" : there[0];
    if (active_) OpenTextCompare(other, here[0]);
    else OpenTextCompare(here[0], other);
}

void MainWindow::Checksums() {
    Panel& p = cur();
    if (ReadOnly(p)) return;
    auto names = p.list().Selected();
    if (names.empty()) return ShowStatus(L"선택한 항목이 없습니다.");
    OpenChecksums(FullPaths(p.path(), names), {[this](const std::wstring& path) {
                                                   SetForegroundWindow(hwnd_);
                                                   cur().Go(ParentPath(path), LeafName(path));
                                               },
                                               [this] { for (Panel* q : p_) q->Refresh(); }});
}

void MainWindow::Pack() {
    Panel* p = &cur();
    if (ReadOnly(*p)) return;
    auto names = p->list().Selected();
    if (names.empty()) return ShowStatus(L"선택한 항목이 없습니다.");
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
    d.title = L"ZIP으로 압축";
    d.text = std::to_wstring(names.size()) + L"개 항목을 다음 ZIP 파일로 압축합니다." + Listing(names);
    d.hasInput = true;
    d.input = JoinPath(base, stem + L".zip");  // next to what goes into it
    d.buttons = {{IDOK, L"압축"}, {IDCANCEL, L"취소"}};
    d.validate = [=](const std::wstring& s) {
        std::wstring f = NormalizePath(s, base);
        if (s.find_first_not_of(L" \"") == std::wstring::npos || IsRoot(f)) return std::wstring(L"만들 파일의 경로를 입력하세요.");
        return CheckName(LeafName(f));
    };
    if (RunDialog(hwnd_, d) != IDOK) return;
    std::wstring zip = NormalizePath(d.input, base);
    if (!IsZipName(zip)) zip += L".zip";
    auto src = FullPaths(base, names);
    Enqueue({L"압축", [=](Hooks& h, Progress& q) { return PackItems(src, zip, h, q); },
             [=, this](const OpResult& r) {
                 if (!r.skipped && !r.cancelled && SamePath(p->path(), base)) p->list().Unmark();
                 Finished(L"압축", r);
             }});
}

void MainWindow::Unpack() {
    Panel* p = &cur();
    std::vector<std::wstring> zips, names;
    if (p->inArchive()) zips.push_back(p->archive());
    else
        for (auto& n : p->list().Selected())
            if (IsZipName(n)) zips.push_back(JoinPath(p->path(), n));
    if (zips.empty()) return ShowStatus(L"풀 ZIP 파일을 선택하세요.");
    for (auto& z : zips) names.push_back(LeafName(z));
    Panel* o = p_[!active_];
    std::wstring here = ParentPath(zips[0]);
    Dialog d;
    d.title = L"ZIP 압축 풀기";
    d.text = L"다음 폴더에 압축을 풉니다." + Listing(names);
    d.hasInput = true;
    d.input = o->inArchive() ? here : o->path();
    d.check = L"ZIP마다 같은 이름의 폴더를 만들어 풀기";
    d.checked = true;
    d.buttons = {{IDOK, L"풀기"}, {IDCANCEL, L"취소"}};
    d.validate = [](const std::wstring& s) {
        return s.find_first_not_of(L" \"") == std::wstring::npos ? L"폴더 경로를 입력하세요." : L"";
    };
    if (RunDialog(hwnd_, d) != IDOK) return;
    std::wstring dest = NormalizePath(d.input, here);
    for (auto& z : zips) {
        std::wstring stem = LeafName(z);
        stem.resize(stem.size() - 4);
        while (!stem.empty() && (stem.back() == L' ' || stem.back() == L'.')) stem.pop_back();
        Extract(z, {L""}, d.checked && !stem.empty() ? JoinPath(dest, stem) : dest, p);
    }
}

void MainWindow::Extract(const std::wstring& zip, const std::vector<std::wstring>& items, const std::wstring& dest, Panel* from) {
    std::wstring base = from->path();
    Enqueue({L"압축 풀기", [=](Hooks& h, Progress& q) { return ExtractItems(zip, items, dest, h, q); },
             [=, this](const OpResult& r) {
                 if (!r.skipped && !r.cancelled && SamePath(from->path(), base)) from->list().Unmark();
                 Finished(L"압축 풀기", r);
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

void MainWindow::WithTempCopy(const std::wstring& inner, std::function<void(const std::wstring&)> use) {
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
    std::wstring zip = cur().archive(), dir = JoinPath(temp_, std::to_wstring(++tempCount_));
    ShowStatus(L"압축을 푸는 중…");
    jobs_.Quick({L"", [=](Hooks& h, Progress& q) { return ExtractItems(zip, {inner}, dir, h, q); },
                 [=](const OpResult& r) {
                     if (r.done) { ShowStatus(L""); use(JoinPath(dir, LeafName(inner))); }
                     else ShowStatus(r.cancelled ? L"" : r.note.empty() ? L"파일을 꺼내지 못했습니다." : r.note);
                 }});
}

bool MainWindow::PreTranslate(const MSG& m) {
    if (m.message != WM_KEYDOWN && m.message != WM_SYSKEYDOWN) return false;
    if (toolbar_.dragging()) {
        if (m.wParam == VK_ESCAPE) ReleaseCapture();
        return true;
    }
    if (!IsChild(hwnd_, m.hwnd)) return false;
    wchar_t cls[16];
    GetClassNameW(m.hwnd, cls, 16);
    if (!_wcsicmp(cls, L"Edit")) return false;  // typing in the path bar
    if (m.hwnd == quick_ && !(m.wParam == 'Q' && GetKeyState(VK_CONTROL) < 0)) return false;  // it has keys of its own
    struct Key { WPARAM vk; int mod; int cmd; };  // mod: 1 Ctrl, 2 Shift, 4 Alt
    static const Key keys[] = {
        {VK_TAB, 0, C_SWITCH}, {VK_TAB, 1, C_TAB_NEXT}, {VK_TAB, 3, C_TAB_PREV},
        {VK_F3, 0, C_VIEW}, {VK_F4, 0, C_EDIT}, {VK_F5, 0, C_COPY}, {VK_F6, 0, C_MOVE},
        {VK_F7, 0, C_NEWDIR}, {VK_F8, 0, C_DELETE}, {VK_DELETE, 0, C_DELETE}, {VK_F9, 0, C_SIDEBAR},
        {VK_ADD, 0, C_SELECT}, {VK_SUBTRACT, 0, C_DESELECT}, {VK_MULTIPLY, 0, C_INVERT}, {VK_RETURN, 6, C_DIR_SIZES},
        {VK_F4, 2, C_NEWFILE}, {'C', 3, C_COPY_PATH}, {'C', 6, C_COPY_NAME}, {VK_OEM_3, 1, C_TERMINAL}, {VK_DOWN, 4, C_RECENT},
        {VK_F8, 2, C_DELETE_FOREVER}, {VK_DELETE, 2, C_DELETE_FOREVER}, {VK_F2, 0, C_RENAME}, {VK_F6, 2, C_RENAME},
        {'Z', 1, C_UNDO}, {'D', 1, C_FAVS}, {'S', 1, C_FILTER}, {'C', 1, C_CLIP_COPY}, {'X', 1, C_CLIP_CUT}, {'V', 1, C_PASTE},
        {VK_F1, 3, C_THUMBS}, {VK_F1, 4, C_DRIVE_L}, {VK_F2, 4, C_DRIVE_R},
        {VK_LEFT, 4, C_BACK}, {VK_RIGHT, 4, C_FWD}, {VK_UP, 4, C_UP}, {VK_BACK, 0, C_UP}, {VK_PRIOR, 1, C_UP},
        {'T', 1, C_TAB_NEW}, {'W', 1, C_TAB_CLOSE}, {'R', 1, C_REFRESH}, {'H', 1, C_HIDDEN},
        {'L', 1, C_PATH}, {'U', 1, C_SWAP}, {VK_OEM_5, 1, C_ROOT}, {'P', 3, C_PALETTE}, {'Q', 1, C_QUICK}, {'W', 3, C_SPACES}, {'D', 3, C_USAGE}, {'F', 1, C_SEARCH}, {VK_F7, 4, C_SEARCH},
        {'M', 1, C_MULTI_RENAME}, {VK_F2, 2, C_COMPARE}, {VK_F2, 1, C_DIFF}, {'K', 3, C_HASH}, {VK_F5, 4, C_PACK}, {VK_F9, 4, C_UNPACK},
        {VK_F3, 1, C_SORT_NAME}, {VK_F4, 1, C_SORT_EXT}, {VK_F5, 1, C_SORT_DATE}, {VK_F6, 1, C_SORT_SIZE}};
    auto down = [](int vk) { return GetKeyState(vk) < 0 ? 1 : 0; };
    int mod = down(VK_CONTROL) | down(VK_SHIFT) << 1 | down(VK_MENU) << 2;
    for (auto& k : keys)
        if (k.vk == m.wParam && k.mod == mod) {
            Command(k.cmd);
            return true;
        }
    return false;
}

bool MainWindow::OnSplitter(POINT p) const {
    RECT r;
    GetWindowRect(p_[0]->hwnd(), &r);
    MapWindowPoints(nullptr, hwnd_, (POINT*)&r, 2);
    return p.y >= r.top && p.y < r.bottom && p.x >= r.right - S(1) && p.x <= r.right + S(9);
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

LRESULT MainWindow::Handle(UINT m, WPARAM w, LPARAM l) {
    POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    switch (m) {
        case WM_PAINT: Paint(); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_SIZE: if (ready_ && w != SIZE_MINIMIZED) Layout(); return 0;
        case WM_GETMINMAXINFO: ((MINMAXINFO*)l)->ptMinTrackSize = {S(640), S(400)}; return 0;
        case WM_DPICHANGED: {
            UINT was = g.dpi;
            g.dpi = HIWORD(w);
            UpdateFonts();
            const RECT* r = (RECT*)l;
            SetWindowPos(hwnd_, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            if (ready_) Restyle(was);
            return 0;
        }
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
                // Back from another program, which may have changed the folders.
                for (Panel* p : p_)
                    if (p->list().total()) p->Refresh();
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
            message_ = *s;
            SetTimer(hwnd_, TIMER_MESSAGE, 4000, nullptr);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        case WM_THUMB: InvalidateRect(hwnd_, nullptr, FALSE); return 0;
        case WM_APP_ASK: jobs_.OnAsk(l); return 0;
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
            message_.clear();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;

        case WM_SETCURSOR: {
            if ((HWND)w != hwnd_ || LOWORD(l) != HTCLIENT) break;
            POINT q;
            GetCursorPos(&q);
            ScreenToClient(hwnd_, &q);
            SetCursor(LoadCursorW(nullptr, OnSplitter(q) ? IDC_SIZEWE : IDC_ARROW));
            return TRUE;
        }
        case WM_MOUSEMOVE:
            if (sizing_) {
                RECT c;
                GetClientRect(hwnd_, &c);
                split_ = std::clamp(MulDiv(pt.x - S(12), 1000, std::max(1, (int)c.right - S(24))), 150, 850);
                Layout();
            } else {
                btns_.MouseMove(pt);
                toolbar_.Move(pt);
            }
            return 0;
        case WM_MOUSELEAVE: btns_.MouseLeave(); toolbar_.Leave(); return 0;
        case WM_LBUTTONUP: if (sizing_) ReleaseCapture(); else toolbar_.Up(pt); return 0;
        case WM_CAPTURECHANGED: sizing_ = false; toolbar_.Cancel(); return 0;
        case WM_RBUTTONUP: if (pt.y < TopH()) toolbar_.Menu(pt); return 0;
        case WM_LBUTTONDOWN:
            if (const Button* b = btns_.Hit(pt)) {
                if (b->enabled) Command(b->id);
            } else if (toolbar_.Down(pt)) {
                SetCapture(hwnd_);
            } else if (PtInRect(&search_, pt)) {
                Command(C_PALETTE);
            } else if (OnSplitter(pt)) {
                sizing_ = true;
                SetCapture(hwnd_);
            }
            return 0;
        case WM_CLOSE:
            if (jobs_.busy()) {
                if (closing_) return 0;
                Dialog d;
                d.title = L"HDir 종료";
                d.text = L"파일 작업이 진행 중입니다. 작업을 중단하고 종료할까요?\n이미 끝난 파일은 그대로 남습니다.";
                d.buttons = {{IDOK, L"중단하고 종료"}, {IDCANCEL, L"계속 작업"}};
                d.defaultId = IDCANCEL;
                if (RunDialog(hwnd_, d) != IDOK) return 0;
                closing_ = true;
                jobs_.CancelAll();
                if (jobs_.busy()) return 0;  // Finished() closes the window once the worker has stopped
            }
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
