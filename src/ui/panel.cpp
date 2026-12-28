#include "ui/panel.h"

#include <shellapi.h>
#include <shlobj.h>
#include <windowsx.h>

#include <algorithm>
#include <thread>
#include <utility>

#include "core/command_line.h"
#include "core/i18n.h"
#include "core/move_item.h"
#include "core/network.h"
#include "core/path_complete.h"
#include "core/places.h"
#include "core/tab_widths.h"
#include "core/zip.h"
#include "ui/dialog.h"
#include "ui/scrollbars.h"

namespace ui {
using namespace core;

constexpr UINT WM_LOADED = WM_APP + 10, WM_TREE_LOADED = WM_APP + 11, WM_END_EDIT = WM_APP + 12, WM_CHANGED = WM_APP + 13, WM_GIT = WM_APP + 14,
               WM_MEASURED = WM_APP + 15, WM_TAB_ICON = WM_APP + 16;
enum { ID_SIDE = 1, ID_DRIVE, ID_STAR, ID_FILTER, ID_VIEW, ID_NEWTAB, ID_CLOSE };
enum { TIMER_LOADING = 1, TIMER_CHANGED };
constexpr UINT_PTR TIMER_FAV_DRAG = 0x4844;  // of the tree, which has timers of its own

constexpr int kThumbSizes[] = {32, 48, 64, 96, 128, 192, 256}, kThumbLast = 6;

struct Panel::Loaded {
    unsigned gen;
    std::wstring path, focus;
    Hist hist;
    bool refresh;
    ListResult r;
    std::wstring zip, inner;
    core::Labels labels;
    std::wstring Why() const { return r.note.empty() ? ErrorText(r.error) : r.note; }
};
struct Panel::GitDone { unsigned gen; GitInfo info; };
struct Panel::Measured { unsigned gen; FolderTotal t; };
struct Panel::TabIcon { std::wstring path; int icon; };
struct Panel::TreeLoaded {
    unsigned node;
    bool expand, merge;
    ListResult r;
};

// Disk access never runs on the UI thread, so a slow network drive cannot freeze the window.
template <class T, class F>
static void RunAsync(HWND target, UINT msg, F work) {
    std::thread([=] {
        auto* p = new T(work());
        if (!PostMessageW(target, msg, 0, (LPARAM)p)) delete p;
    }).detach();
}

static bool OnLocalDisk(const std::wstring& path);
static int PlainIcon(const std::wstring& path);

void Panel::Create(HWND parent) {
    static ATOM cls = [] {
        WNDCLASSW wc{};
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = Proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"HDirPanel";
        return RegisterClassW(&wc);
    }();
    CreateWindowExW(0, MAKEINTATOM(cls), L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, 0, 0, 0, 0, parent, nullptr,
                    GetModuleHandleW(nullptr), this);
    btns_.Attach(hwnd_);
    btns_.items = {{ID_SIDE, 0xE90C, L"", L""}, {ID_DRIVE, 0, L"C:", L""},
                   {ID_VIEW, 0xE8A9, L"", L""}, {ID_FILTER, 0xE71C, L"", L""}, {ID_STAR, 0xE734, L"", L""},
                   {ID_NEWTAB, 0xE710, L"", L""}, {ID_CLOSE, 0xE711, L"", L""}};
    Tips();
    list_.onOpen = [this](int i) { OpenItem(i); };
    list_.onOpenTab = [this](int i) { OpenInTab(i, false); };
    list_.onFocus = [this] { if (onFocus) onFocus(); };
    list_.onChange = [this] { if (onChange) onChange(); };
    list_.onSort = [this](SortBy b) { SortByColumn(b); };
    list_.onEscape = [this] {
        if (navigating_ && remoteLoad_) CancelLoad();
        else CloseFilter();
    };
    list_.onZoom = [this](int step) { ZoomThumbs(step); };
    list_.onMeasure = [this](const Names& n) { MeasureFolders(n); };
    list_.Create(hwnd_);
    listDrop_.where = [this](POINT p) {
        int i = list_.RowAtScreen(p);
        bool folder = i >= 0 && list_.items()[i].isDir();
        list_.ShowDrop(folder ? i : FileList::DropAll);
        if (!folder) return path();
        return list_.items()[i].isParent() ? UpPath(path()) : JoinPath(path(), list_.items()[i].name);
    };
    listDrop_.leave = [this] { list_.ShowDrop(FileList::DropNone); };
    listDrop_.drop = [this](const Names& f, const std::wstring& d, bool m, std::shared_ptr<void> keep) { if (onDrop) onDrop(f, d, m, keep); };
    listDrop_.Register(list_.hwnd());
}

void Panel::Tips() {  // that of the star depends on the folder: see Layout
    btns_.Find(ID_SIDE)->tip = Tip(Tr(L"Sidebar"), L"F9");
    btns_.Find(ID_DRIVE)->tip = Tr(L"Choose a drive");
    btns_.Find(ID_VIEW)->tip = Tip(Tr(L"Thumbnails"), L"Ctrl+Shift+2");
    btns_.Find(ID_FILTER)->tip = Tip(Tr(L"Quick filter"), L"Ctrl+S");
    btns_.Find(ID_NEWTAB)->tip = Tip(Tr(L"New tab"), L"Ctrl+T");
    btns_.Find(ID_CLOSE)->tip = Tr(L"Close this panel");
}

static void SetFilterCue(HWND filter) { SendMessageW(filter, EM_SETCUEBANNER, TRUE, (LPARAM)Tr(L"Part of the name, *.txt")); }

void Panel::LanguageChanged() {
    Tips();
    if (filter_) SetFilterCue(filter_);
    if (tree_) {
        HTREEITEM fav = TreeView_GetRoot(tree_), pc = fav ? TreeView_GetNextSibling(tree_, fav) : nullptr;
        for (auto& [item, text] : {std::pair{fav, Tr(L"Favorites")}, {pc, Tr(L"This PC")}, {NetworkNode(), Tr(L"Network")}}) {
            TVITEMW t{};
            t.mask = TVIF_TEXT;
            t.hItem = item;
            t.pszText = const_cast<wchar_t*>(text);
            if (item) TreeView_SetItem(tree_, &t);
        }
    }
    FavouritesChanged();
    StartGit();  // its note
}

// In the order of core::ColumnWidths::Col.
static const char* const kWidthKeys[core::ColumnWidths::kCols] = {"nameWidth", "typeWidth", "sizeWidth", "dateWidth", "createdWidth", "attrWidth"};

void Panel::LoadSettings(const Settings& s, const std::string& p, const std::wstring& start) {
    Leave();
    int n = std::clamp(s.GetInt(p + "tabs", 1), 1, 50);
    tabs_.assign(n, {});
    for (int i = 0; i < n; ++i) {
        std::string k = p + "tab" + std::to_string(i);
        tabs_[i].path = KnownPath(s.Get(k), L"C:\\");
        tabs_[i].fav = s.Get(k + ".fav");
        tabs_[i].parked = IsRemote(tabs_[i].path);
        tabs_[i].sort.by = (SortBy)std::clamp(s.GetInt(k + ".sort", 0), 0, (int)SortBy::Attr);
        tabs_[i].sort.desc = s.GetInt(k + ".desc", 0) != 0;
        if (int v = s.GetInt(k + ".thumb", 0); v > 0) tabs_[i].thumb = std::clamp(v, kThumbSizes[0], kThumbSizes[kThumbLast]);
    }
    tab_ = std::clamp(s.GetInt(p + "active", 0), 0, n - 1);
    sideW_ = std::clamp(s.GetInt(p + "sideWidth", 200), 100, 800);
    using W = core::ColumnWidths;
    W c;
    for (int k = W::Name + 1; k < W::kCols; ++k) c.w[k] = std::clamp(s.GetInt(p + kWidthKeys[k], c.w[k]), W::kMin, W::kMaxWidth);
    if (int w = s.GetInt(p + "nameWidth", 0); w > 0) c.w[W::Name] = std::clamp(w, W::kMinName, W::kMaxWidth);
    c.shown = (unsigned)s.GetInt(p + "columns", (int)W::kUsualShown) | 1u << W::Name;
    list_.columns = c;
    if (!start.empty()) { tab().path = NormalizePath(start); tab().parked = false; }
    list_.sort = tab().sort;
    OpenTab();
    if ((s.GetInt(p + "sidebar", 0) != 0) != sidebar_) ToggleSidebar();
    Layout();
}

void Panel::SaveSettings(Settings& s, const std::string& p) const {
    s.SetInt(p + "tabs", (int)tabs_.size());
    for (size_t i = 0; i < tabs_.size(); ++i) {
        std::string k = p + "tab" + std::to_string(i);
        s.Set(k, tabs_[i].path);
        s.Set(k + ".fav", tabs_[i].fav);
        s.SetInt(k + ".sort", (int)tabs_[i].sort.by);
        s.SetInt(k + ".desc", tabs_[i].sort.desc);
        s.SetInt(k + ".thumb", tabs_[i].thumb);
    }
    s.SetInt(p + "active", tab_);
    s.SetInt(p + "sidebar", sidebar_);
    s.SetInt(p + "sideWidth", sideW_);
    for (int k = 0; k < core::ColumnWidths::kCols; ++k) s.SetInt(p + kWidthKeys[k], list_.columns.w[k]);
    s.SetInt(p + "columns", (int)list_.columns.shown);
}

// ---- Navigation ----

void Panel::StartLoad(const std::wstring& path, const std::wstring& focus, Hist h, bool refresh) {
    if (cancel_) *cancel_ = true;
    cancel_ = std::make_shared<std::atomic<bool>>(false);
    auto cancel = cancel_;
    SortSpec sort = tab().sort;
    unsigned gen = ++gen_;
    bool hidden = g.showHidden;
    navigating_ = !refresh;
    if (!refresh) { wanted_.clear(); made_ = false; }
    remoteLoad_ = IsRemote(path);
    if (!refresh) {
        list_.note.clear();
        SetTimer(hwnd_, TIMER_LOADING, 250, nullptr);
    }
    std::vector<NamedPlace> favs;
    if (path == kFavorites) for (auto& f : g.favs) favs.push_back({f.label, f.path});
    RunAsync<Loaded>(hwnd_, WM_LOADED, [=] {
        Loaded o{gen, path, focus, h, refresh, {}, L"", L"", {}};
        if (IsOwnPlace(path)) {
            o.r = ListPlaces(path == kThisPc ? Drives() : favs, o.labels);
        } else if (IsRemote(path)) {
            o.r = ListRemote(path, {hidden, false}, cancel.get(), o.path);
        } else if (SplitArchive(path, o.zip, o.inner)) {
            if (auto z = OpenZip(o.zip, &o.r.error, cancel.get())) {
                o.r = ListZip(*z, o.inner, {hidden, false});
                if (z->partial) o.r.note = Tr(L"The archive is damaged: some of its files are missing from the list.");
            }
        } else {
            o.r = ListDirectory(path, {hidden, false}, cancel.get());
            // Only where the user goes: at the start of the program nobody expects to be asked for a password.
            if (h != Hist::None && IsRoot(path) && path.rfind(L"\\", 0) == 0 && NeedsSignIn(o.r.error) && !*cancel) {
                DWORD e = SignIn(g.main, path);
                if (e) o.r.error = e;
                else o.r = ListDirectory(path, {hidden, false}, cancel.get());
            }
        }
        if (o.zip.empty() && !IsRemote(path) && o.r.error && o.r.error != ERROR_CANCELLED && !refresh && !IsRoot(path)) {
            // A typed file path opens its folder with the file under the cursor.
            DWORD a = GetFileAttributesW(ToApiPath(path).c_str());
            if (a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY)) {
                o.path = ParentPath(path);
                o.focus = LeafName(path);
                o.r = ListDirectory(o.path, {hidden, false}, cancel.get());
            }
        }
        if (!o.r.error) {
            if (!UpPath(o.path).empty()) {
                Entry up;
                up.name = L"..";
                up.attr = FILE_ATTRIBUTE_DIRECTORY;
                o.r.entries.push_back(std::move(up));
            }
            SortEntries(o.r.entries, sort);
        }
        return o;
    });
}

void Panel::OnLoaded(std::unique_ptr<Loaded> r) {
    if (r->gen != gen_) return;  // the user has already moved on
    KillTimer(hwnd_, TIMER_LOADING);
    if (list_.loading && (remoteLoad_ || IsNetworkPlace(r->path)) && !r->r.error) ShowStatus(L"");
    list_.loading = list_.blank = false;
    navigating_ = false;
    wanted_.clear();
    const bool made = std::exchange(made_, false);
    Tab& t = tab();
    if (r->refresh && !IsRoot(r->path) && (r->r.error == ERROR_PATH_NOT_FOUND || r->r.error == ERROR_FILE_NOT_FOUND)) {
        // The open folder was deleted or renamed: show the nearest one that is left.
        std::wstring p = r->path;
        if (IsRemote(p)) return StartLoad(ParentPath(p), L"", Hist::None, false);
        while (!IsRoot(p) && GetFileAttributesW(ToApiPath(p).c_str()) == INVALID_FILE_ATTRIBUTES) p = ParentPath(p);
        StartLoad(p, L"", Hist::None, false);
        return;
    }
    if (r->r.error) {
        InvalidateRect(list_.hwnd(), nullptr, FALSE);
        if (std::wstring why = r->zip.empty() ? L"" : ArchiveProblem(r->r.error); !why.empty()) ShowError(LeafName(r->zip) + L" — " + why);
        else ShowStatus(r->path + L" — " + r->Why(), r->r.error == ERROR_CANCELLED ? Say::Info : Say::Error);
        if (IsRemote(r->path)) {  // the reason stays on the screen: a server has many of them
            bool same = SamePath(r->path, t.path);
            if (!list_.total()) Restore(same && r->r.error != ERROR_CANCELLED ? r->Why() : L"");
            if (!same && !r->refresh && r->r.error != ERROR_CANCELLED) {
                if (onChange) onChange();
                Dialog d;
                d.title = Tr(L"This folder could not be opened");
                d.text = r->path + L"\n\n" + r->Why();
                d.buttons = {{IDOK, Tr(L"Try again")}, {IDCANCEL, Tr(L"Close")}};
                d.defaultId = IDCANCEL;
                unsigned gen = gen_;
                if (RunDialog(g.main, d) == IDOK && gen == gen_) StartLoad(r->path, r->focus, r->hist, false);
                return;
            }
            if (onChange) onChange();
            return;
        }
        if (onChange) onChange();
        if (!list_.total() && remote()) return Restore(L"");
        if (path() == kNetwork && !SamePath(r->path, kNetwork)) { if (!list_.total()) NoComputers(); return; }
        // A saved folder that no longer exists must not leave the panel empty.
        wchar_t win[MAX_PATH] = L"C:";
        GetWindowsDirectoryW(win, MAX_PATH);
        std::wstring safe = std::wstring(win, 2) + L"\\";
        if (!list_.total() && !SamePath(r->path, safe)) StartLoad(safe, L"", Hist::None, false);
        return;
    }
    bool same = SamePath(t.path, r->path);
    const Visit left{t.path, list_.GetView()};  // before the filter is closed, so with what the user sees
    FileList::View view;
    const bool again = (r->hist == Hist::Back && !t.back.empty()) || (r->hist == Hist::Forward && !t.fwd.empty());
    if (again) {
        auto &from = r->hist == Hist::Back ? t.back : t.fwd, &to = r->hist == Hist::Back ? t.fwd : t.back;
        view = std::move(from.back().view);
        from.pop_back();
        to.push_back(left);
    } else if (r->hist == Hist::Push && !same) {
        t.back.push_back(left);
        t.fwd.clear();
    }
    t.path = r->path;
    t.parked = false;
    list_.note.clear();
    archive_ = r->zip;
    inner_ = r->inner;
    if (!r->refresh) { CloseFilter(); Watch(); StopMeasuring(); if (!IsOwnPlace(r->path)) PushRecent(g.recent, r->path, 30); }
    if (!r->refresh) Layout();  // first, so the list knows its height when it places the cursor
    list_.sort = t.sort;
    if (t.path == kNetwork && r->r.entries.empty()) NoComputers();
    if (t.path == kFavorites && r->r.entries.empty()) list_.note = Tr(L"There are no favorites yet.\n\nThe star at the end of the path bar adds the open folder.");
    list_.looks.clear();
    Names icons;
    for (auto& [p, label] : r->labels) {
        auto known = ownIcons_.find(p);
        const bool local = OnLocalDisk(p);
        list_.looks[p] = {label, known != ownIcons_.end() ? known->second : PlainIcon(p)};
        if (known == ownIcons_.end() && local) icons.push_back(p);
    }
    AskIcons(icons);
    list_.folder = inArchive() || remote() || place() ? L"" : t.path;
    list_.SetThumbs(t.thumb);
    if (t.path == kNetwork && tree_)  // the sidebar shows the same computers
        if (Node* n = NodeOf(NetworkNode()); n && n->loaded) MergeNode(NetworkNode(), r->r);
    list_.SetItems(std::move(r->r.entries), r->refresh && r->focus.empty() ? list_.CursorName() : r->focus, r->refresh, !r->focus.empty(), made);
    if (again) list_.SetView(view);
    if (!r->refresh) SyncTree();
    if (!same) { git_ = {}; list_.SetMarks({}, false); }
    StartGit();
    if (!r->refresh && inArchive() && !r->r.note.empty()) ShowError(LeafName(archive_) + L" — " + r->r.note);
}

void Panel::NoComputers() {
    list_.note = Tr(L"No computers were found.\n\nWindows finds them only while network discovery is turned on. A computer that you know can be opened by its name in the path bar, for example \\\\name");
    InvalidateRect(list_.hwnd(), nullptr, FALSE);
}

void Panel::OpenTab() {
    if (tab().parked) Park(Tr(L"Not connected. F5 connects to the server."));
    else StartLoad(tab().path, tab().focus, Hist::None, false);
}

void Panel::Park(const std::wstring& why) {
    if (cancel_) *cancel_ = true;
    ++gen_;
    KillTimer(hwnd_, TIMER_LOADING);
    navigating_ = list_.loading = false;
    tab().parked = true;
    archive_.clear();
    inner_.clear();
    list_.note = why;
    list_.SetItems({}, L"", false);
    Watch();
    StartGit();
    InvalidateRect(list_.hwnd(), nullptr, FALSE);
    if (onChange) onChange();
}

// After another folder could not be opened, for a tab that has nothing to show.
void Panel::Restore(const std::wstring& why) {
    if (remote()) Park((why.empty() ? L"" : why + L"\n\n") + Tr(L"Not connected. F5 connects to the server."));
    else OpenTab();
}

void Panel::CancelLoad() {
    ShowStatus(Tr(L"Cancelled."));
    if (!list_.total()) return Restore(L"");
    *cancel_ = true;
    ++gen_;
    KillTimer(hwnd_, TIMER_LOADING);
    navigating_ = list_.loading = false;
}

void Panel::Reload() {
    if (!parked()) return Refresh();
    tab().parked = false;
    list_.note.clear();
    OpenTab();
}

void Panel::Disconnected(const std::wstring& base) {
    for (auto& t : tabs_) if (RemoteBase(t.path) == base) t.parked = true;
    if (parked()) OpenTab();
}

bool Panel::Watched(const std::wstring& p) {
    return !IsRemote(p) && !IsPlace(p) && p.rfind(L"\\\\", 0) != 0 && GetDriveTypeW((p.substr(0, 2) + L"\\").c_str()) != DRIVE_REMOTE;
}

void Panel::StartGit() {
    if (gitCancel_) *gitCancel_ = true;
    unsigned gen = ++gitGen_;
    if (!g.git || inArchive() || remote() || place() || path().rfind(L"\\\\", 0) == 0) {
        git_ = {};
        list_.SetMarks({}, false);
        return;
    }
    gitCancel_ = std::make_shared<std::atomic<bool>>(false);
    RunAsync<GitDone>(hwnd_, WM_GIT, [gen, dir = path(), cancel = gitCancel_] { return GitDone{gen, ReadGit(dir, *cancel)}; });
}

// ---- Folder sizes ----

void Panel::MeasureFolders(const std::vector<std::wstring>& names) {
    if (IsOwnPlace(path())) return ShowStatus(Tr(L"This is only a list of places. Open a folder first."));
    if (remote() || place()) return ShowStatus(Tr(L"The sizes of folders on a server cannot be calculated."));
    bool idle = toMeasure_.empty();
    for (auto& n : names) {
        if (std::find(toMeasure_.begin(), toMeasure_.end(), n) != toMeasure_.end()) continue;
        toMeasure_.push_back(n);
        list_.SetSizing(n, Entry::Counting);
    }
    if (idle) MeasureNext();
}

void Panel::MeasureAllFolders() {
    std::vector<std::wstring> v;
    for (auto& e : list_.items()) if (e.isDir() && !e.isParent()) v.push_back(e.name);
    if (v.empty()) ShowStatus(Tr(L"There are no folders to measure."));
    else MeasureFolders(v);
}

// One folder after another, as each one already keeps several threads busy.
void Panel::MeasureNext() {
    if (toMeasure_.empty()) return;
    measuring_ = std::make_shared<UsageProgress>();
    RunAsync<Measured>(hwnd_, WM_MEASURED, [gen = ++measureGen_, p = measuring_, dir = JoinPath(path(), toMeasure_[0])] {
        return Measured{gen, MeasureFolder(dir, *p)};
    });
}

void Panel::StopMeasuring() {
    if (measuring_) measuring_->cancel = true;
    measuring_.reset();
    ++measureGen_;
    toMeasure_.clear();
}

void Panel::Leave() {
    EndEdit(false);
    StopMeasuring();
    CloseFilter();
    list_.blank = true;
    list_.note.clear();
    git_ = {};
    list_.SetMarks({}, false);
    list_.SetItems({}, L"", false);
}

// The shell reports changes made by any program. HDir itself keeps no handle on the folder,
// which would stop others from renaming or deleting it. Network folders are skipped: building
// their item list can block. They are still refreshed when HDir comes to the front.
void Panel::Watch() {
    if (watch_) SHChangeNotifyDeregister(watch_);
    watch_ = 0;
    if (!shown_ || inArchive() || !Watched(path())) return;
    PIDLIST_ABSOLUTE id = nullptr;
    if (FAILED(SHParseDisplayName(path().c_str(), nullptr, &id, 0, nullptr))) return;
    SHChangeNotifyEntry e{id, FALSE};
    watch_ = SHChangeNotifyRegister(hwnd_, SHCNRF_ShellLevel | SHCNRF_InterruptLevel | SHCNRF_NewDelivery,
                                    SHCNE_DISKEVENTS | SHCNE_UPDATEDIR, WM_CHANGED, 1, &e);
    CoTaskMemFree(id);
}

void Panel::Go(const std::wstring& p, const std::wstring& focus, Hist h) {
    if (!p.empty()) StartLoad(KnownPath(p, path()), focus, h, false);
}
bool Panel::CanUp() const { return !UpPath(path()).empty(); }
void Panel::GoUp() {
    std::wstring up = UpPath(path());
    if (!up.empty()) Go(up, Breadcrumbs(path()).back().label);
}
void Panel::GoRoot() {
    std::wstring r = path();
    while (!IsRoot(r)) r = ParentPath(r);
    Go(r);
}
void Panel::Back() {
    if (CanBack()) Go(tab().back.back().path, tab().back.back().view.cursor, Hist::Back);
}
void Panel::Forward() {
    if (CanForward()) Go(tab().fwd.back().path, tab().fwd.back().view.cursor, Hist::Forward);
}
void Panel::Refresh(const std::wstring& f, bool made) {
    if (navigating_ || parked()) return;  // a folder being opened is fresh anyway
    if (!f.empty()) { wanted_ = f; made_ = made; }
    StartLoad(path(), wanted_, Hist::None, true);  // still wanted when a change in the folder makes it read once more
}

void OpenWithShell(const std::wstring& full) {
    std::wstring dir = ParentPath(full);
    SHELLEXECUTEINFOW x{};
    x.cbSize = sizeof x;
    x.fMask = SEE_MASK_FLAG_NO_UI;
    x.hwnd = g.main;
    x.lpFile = full.c_str();
    x.lpDirectory = dir.c_str();
    x.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&x)) return;
    DWORD err = GetLastError();
    if (err == ERROR_NO_ASSOCIATION) {  // let the user choose a program
        OPENASINFO oi{full.c_str(), nullptr, (OPEN_AS_INFO_FLAGS)(OAIF_EXEC | OAIF_ALLOW_REGISTRATION)};
        SHOpenWithDialog(g.main, &oi);
    } else if (err != ERROR_CANCELLED) {
        ShowError(LeafName(full) + L" — " + ErrorText(err));
    }
}

void Panel::OpenItem(int i) {
    const Entry& e = list_.items()[i];
    if (e.isParent()) return GoUp();
    std::wstring full = JoinPath(path(), e.name);
    if (path() == kFavorites) return GoFavourite(full);
    if (e.isDir()) return Go(full);
    if (inArchive()) { if (onArchiveFile) onArchiveFile(Inner(e.name)); return; }
    if (remote()) { if (onRemoteFile) onRemoteFile(full); return; }
    if (IsArchiveName(e.name)) return Go(full);
    OpenWithShell(full);
}

void Panel::SortByColumn(SortBy by) {
    SortSpec& s = tab().sort;
    if (s.by == by) s.desc = !s.desc;
    else s = {by, by == SortBy::Size || by == SortBy::Date || by == SortBy::Created};  // largest and newest first
    list_.Sort(s);
}

void Panel::ToggleThumbs() { SetThumbs(tab().thumb ? 0 : g.thumb); }

void Panel::ZoomThumbs(int step) {
    int i = 0;
    while (i < kThumbLast && kThumbSizes[i] < tab().thumb) ++i;
    SetThumbs(g.thumb = kThumbSizes[std::clamp(i + step, 0, kThumbLast)]);
}

void Panel::SetThumbs(int size) {
    tab().thumb = size;
    list_.SetThumbs(size);
    Layout();  // the button
    if (onChange) onChange();
}

// ---- Tabs ----

void Panel::NewTab() {
    tab().focus = list_.CursorName();
    AddTab(path(), true);
}

// Beside the open tab, and sorted like it.
void Panel::AddTab(const std::wstring& p, bool show, const std::wstring* fav) {
    if (tabs_.size() >= 50) return;
    Tab t = tab();
    if (!SamePath(p, t.path)) t.focus.clear();
    t.path = p;
    if (fav) t.fav = *fav;
    t.parked = false;
    t.back.clear();
    t.fwd.clear();
    tabs_.insert(tabs_.begin() + tab_ + 1, t);
    if (show) SwitchTab(tab_ + 1);
    else Layout();
}

void Panel::OpenInTab(int i, bool show) {
    if (i < 0 || i >= (int)list_.items().size()) return;
    const Entry& e = list_.items()[i];
    if (e.isParent()) AddTab(UpPath(path()), show);
    else if (e.isDir() || (!inArchive() && !remote() && IsArchiveName(e.name))) AddTab(JoinPath(path(), e.name), show, path() == kFavorites ? &e.name : nullptr);
}

void Panel::CloseOtherTabs(int i) {
    bool other = i != tab_;
    tabs_ = {Tab(tabs_[i])};
    tab_ = 0;
    if (other) Leave();
    Layout();
    if (other) OpenTab();
}

void Panel::CloseTab(int i) {
    if (tabs_.size() < 2) return;
    tabs_.erase(tabs_.begin() + i);
    if (i != tab_) {
        if (i < tab_) --tab_;
        Layout();
        return;
    }
    tab_ = std::min(tab_, (int)tabs_.size() - 1);
    Leave();
    Layout();
    OpenTab();
}

void Panel::NextTab(int step) {
    int n = (int)tabs_.size();
    if (n > 1) SwitchTab((tab_ + step + n) % n);
}

void Panel::SwitchTab(int i) {
    if (i == tab_) return;
    tab().focus = list_.CursorName();
    tab_ = i;
    Leave();
    Layout();
    OpenTab();
}

void Panel::LayoutTabs(int width) {
    int keep = 0;  // at the right
    Button* close = btns_.Find(ID_CLOSE);
    close->rc = {};
    if (quad_) {
        close->rc = {width - S(33), S(5), width - S(6), S(30)};
        keep = S(30);
    }
    // As wide as the name, within limits. The rest is the icon and, with more than one tab, the cross: see PaintTabs.
    int iw = 16, ih = 16, x = S(6), n = (int)tabs_.size();
    if (g.icons) ImageList_GetIconSize(g.icons, &iw, &ih);
    std::vector<int> wish;
    HDC dc = GetDC(hwnd_);
    for (auto& t : tabs_) wish.push_back(std::clamp(S(9) + iw + S(6) + TextWidth(dc, LeafName(t.path), g.font) + S(4) + (n > 1 ? S(25) : S(6)), S(80), S(170)));
    ReleaseDC(hwnd_, dc);
    tabRects_.clear();
    for (int w : core::TabWidths(wish, width - S(6) - S(36) - keep, tab_, S(100))) {
        tabRects_.push_back({x, Margin(5, 2), x + w, TabsH()});  // as high as the buttons below
        x += w;
    }
    btns_.Find(ID_NEWTAB)->rc = {x + S(4), Margin(5, 2), x + S(4) + BarSize(26), Margin(5, 2) + BarSize(24)};
    hotTab_ = -1;
    AskTabIcons();
}

int Panel::TabAt(POINT p) const {
    for (size_t i = 0; i < tabRects_.size(); ++i) if (PtInRect(&tabRects_[i], p)) return (int)i;
    return -1;
}

RECT Panel::CloseRect(int i) const {
    const RECT& r = tabRects_[i];
    if (tabs_.size() < 2 || (i != tab_ && r.right - r.left < S(80))) return {};
    int s = BarSize(20), y = (r.top + r.bottom - s) / 2;
    return {r.right - S(5) - s, y, r.right - S(5), y + s};
}

void Panel::PaintTabs(HDC dc, int width) {
    const Theme& t = g.th;
    Fill(dc, {Edge(), Edge(), width - Edge(), TabsH()}, t.window);
    for (int i = 0; i < (int)tabRects_.size(); ++i) {
        RECT r = tabRects_[i], x = CloseRect(i);
        bool on = i == tab_, hot = i == hotTab_;
        if (Classic()) {  // raised tabs; the open one comes forward, in the colours of a title bar where the focus is
            RECT q{r.left, r.top + (on ? 0 : S(2)), r.right, r.bottom + (on ? Edge() : 0)};
            Fill(dc, q, on ? (active_ ? t.accent : t.border) : t.window);
            Bevel(dc, {q.left, q.top, q.right, q.bottom + S(4)}, true);
        } else if (g.style == Style::Lines) {  // boxes side by side, the open one with a line of the accent on top
            Round(dc, {r.left, r.top, r.right + 1, r.bottom + (on ? 1 : 0)}, on ? t.surface : hot ? t.hover : t.window, t.border);
            if (on) Fill(dc, {r.left, r.top, r.right + 1, r.top + S(2)}, active_ ? t.accent : t.dim);
        } else if (on) Round(dc, {r.left, r.top, r.right, r.bottom + S(8)}, t.surface, t.border, 6);  // its lower end is painted over
        else if (hot) Round(dc, {r.left + S(2), r.top + S(2), r.right - S(2), r.bottom - S(3)}, t.hover, t.hover);
        else if (i + 1 != tab_ && i + 1 != hotTab_) Fill(dc, {r.right - 1, r.top + S(8), r.right, r.bottom - S(8)}, t.border);
        int left = r.left + S(9), iw = 16, ih = 16, end = x.right ? (int)x.left : (int)r.right - S(6);
        if (g.icons && tabs_[i].icon >= 0) {
            ImageList_GetIconSize(g.icons, &iw, &ih);
            if (left + iw <= r.right) ImageList_Draw(g.icons, tabs_[i].icon, dc, left, (r.top + r.bottom - ih) / 2, ILD_TRANSPARENT);
        }
        left += iw + S(6);
        COLORREF ink = Classic() && on ? (active_ ? RGB(255, 255, 255) : t.window) : on ? t.text : t.dim;
        if (left + S(8) < end) Text(dc, LeafName(tabs_[i].path), {left, r.top, end, r.bottom}, ink, Classic() && on ? g.bold : g.font);
        if (!x.right) continue;
        if (hot && hotClose_) Round(dc, x, t.inactiveBg, t.inactiveBg);
        Text(dc, L"×", x, Classic() && on ? ink : hot && hotClose_ ? t.text : t.dim, g.font, DT_CENTER);
    }
    Fill(dc, {Edge(), TabsH(), width - Edge(), HeadH()}, Classic() ? t.window : t.surface);
    if (Classic()) {  // the top of the page below the tabs, but where the open one goes on into it
        RECT on = tab_ < (int)tabRects_.size() ? tabRects_[tab_] : RECT{};
        int w = std::max(1, S(1));
        Fill(dc, {0, TabsH(), on.right > on.left ? (int)on.left : width, TabsH() + w}, RGB(255, 255, 255));
        if (on.right > on.left) Fill(dc, {(int)on.right, TabsH(), width, TabsH() + w}, RGB(255, 255, 255));
    }
    if (g.style == Style::Lines) {  // under the tabs, but the open one
        RECT on = tab_ < (int)tabRects_.size() ? tabRects_[tab_] : RECT{};
        Fill(dc, {Edge(), TabsH(), on.right > on.left ? (int)on.left : width - Edge(), TabsH() + 1}, t.border);
        if (on.right > on.left) Fill(dc, {(int)on.right + 1, TabsH(), width - Edge(), TabsH() + 1}, t.border);
    }
}

// The open tab follows the mouse past the middle of its neighbours.
void Panel::DragTab(int x) {
    for (int step : {-1, 1})
        for (int to; (to = tab_ + step) >= 0 && to < (int)tabs_.size(); Layout()) {
            int mid = (tabRects_[to].left + tabRects_[to].right) / 2;
            if (step < 0 ? x >= mid : x <= mid) break;
            std::swap(tabs_[tab_], tabs_[to]);
            tab_ = to;
        }
}

void Panel::TabMenu(int i) {
    enum { NEW = 1, CLOSE, OTHERS };
    UINT more = tabs_.size() > 1 && i >= 0 ? 0 : MF_GRAYED;
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, NEW, Keyed(Tr(L"New tab"), L"Ctrl+T").c_str());
    AppendMenuW(m, MF_STRING | more, CLOSE, Keyed(Tr(L"Close the tab"), L"Ctrl+W").c_str());
    AppendMenuW(m, MF_STRING | more, OTHERS, Tr(L"Close the other tabs"));
    POINT p;
    GetCursorPos(&p);
    int id = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, hwnd_, nullptr);
    DestroyMenu(m);
    if (id == NEW) {
        if (i >= 0) SwitchTab(i);
        NewTab();
    } else if (id == CLOSE) CloseTab(i);
    else if (id == OTHERS) CloseOtherTabs(i);
}

// As in Explorer, where some folders and drives have an icon of their own, as that of the downloads. -1: unknown.
static int OwnIcon(const std::wstring& path) {
    std::wstring file = path, zip, inner;
    if (SplitArchive(path, zip, inner)) file = zip;
    SHFILEINFOW fi{};
    return SHGetFileInfoW(file.c_str(), 0, &fi, sizeof fi, SHGFI_SYSICONINDEX | SHGFI_SMALLICON) ? fi.iIcon : -1;
}
// Only what is on a local disk is asked for its icon: others can block while offline.
static bool OnLocalDisk(const std::wstring& path) {
    return !IsRemote(path) && path.rfind(L"\\\\", 0) != 0 && GetDriveTypeW((path.substr(0, 2) + L"\\").c_str()) == DRIVE_FIXED;
}

static int PlainDriveIcon(UINT type) {
    return StockIcon(type == DRIVE_REMOTE ? SIID_DRIVENET : type == DRIVE_REMOVABLE ? SIID_DRIVEREMOVE : type == DRIVE_CDROM ? SIID_DRIVECD : SIID_DRIVEFIXED);
}
// Of a drive or a folder, until its own is known.
static int PlainIcon(const std::wstring& path) {
    Entry folder;
    folder.attr = FILE_ATTRIBUTE_DIRECTORY;
    return path.size() == 3 && path[1] == L':' ? PlainDriveIcon(GetDriveTypeW(path.c_str())) : IconFor(folder);
}

// The first icon takes Windows a tenth of a second, so they follow later, for a fast start of the program.
void Panel::AskIcons(Names paths) {
    if (paths.empty()) return;
    std::thread([h = hwnd_, paths = std::move(paths)] {
        bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
        for (auto& path : paths) {
            auto* p = new TabIcon{path, OwnIcon(path)};
            if (!PostMessageW(h, WM_TAB_ICON, 0, (LPARAM)p)) delete p;
        }
        if (com) CoUninitialize();
    }).detach();
}

void Panel::AskTabIcons() {
    static const int folder = [] { Entry e; e.attr = FILE_ATTRIBUTE_DIRECTORY; return IconFor(e); }();
    for (auto& t : tabs_) {
        if (t.iconOf == t.path || t.path.empty()) continue;
        t.iconOf = t.path;
        t.icon = folder;
        if (!OnLocalDisk(t.path)) {
            if (t.path == kThisPc) t.icon = StockIcon(SIID_DESKTOPPC);
            else if (IsOwnPlace(t.path)) continue;
            else if (IsNetworkPlace(t.path)) t.icon = StockIcon(t.path == kNetwork ? SIID_MYNETWORK : SIID_DESKTOPPC);
            else if (IsRemote(t.path) || IsRoot(t.path)) t.icon = StockIcon(SIID_DRIVENET);
            continue;
        }
        AskIcons({t.path});
    }
}

// ---- Path bar ----

void Panel::EditPath() {
    if (edit_) return;
    completing_ = {};
    RECT c;
    GetClientRect(hwnd_, &c);
    int x = (int)btns_.Find(ID_DRIVE)->rc.right + S(8), y = TabsH() + Pad() + (BarSize(28) - S(19)) / 2;
    c.right = btns_.Find(ID_VIEW)->rc.left;
    edit_ = CreateWindowExW(0, L"EDIT", IsOwnPlace(path()) ? L"" : path().c_str(), WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, x, y,
                            (int)c.right - x - S(8), S(19), hwnd_, nullptr, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(edit_, WM_SETFONT, (WPARAM)g.font, 0);
    SetWindowSubclass(edit_, EditProc, 1, (DWORD_PTR)this);
    SendMessageW(edit_, EM_SETSEL, 0, -1);
    SetFocus(edit_);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void Panel::EndEdit(bool go) {
    if (!edit_) return;
    HWND e = edit_;
    edit_ = nullptr;
    std::wstring s(GetWindowTextLengthW(e), L'\0');
    GetWindowTextW(e, s.data(), (int)s.size() + 1);
    bool focused = GetFocus() == e;
    DestroyWindow(e);
    if (focused) SetFocus(list_.hwnd());
    if (go) GoOrRun(s);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

// As in the Explorer, a name that is no folder can be that of a program.
void Panel::GoOrRun(const std::wstring& typed) {
    if (typed == path()) return Go(typed);
    if (IsOwnPlace(path()) && typed.find_first_not_of(L' ') == std::wstring::npos) return;  // the field starts empty there
    const std::wstring to = NormalizePath(typed, path());
    if (IsPlace(to)) return Go(to);
    const bool local = !remote() && !inArchive();
    core::CommandLine c;
    if (IsRemote(to) || !local) {  // only what the list shows is known to be a folder there
        auto& v = list_.items();
        bool plain = typed.find_first_of(L"\\/:") == std::wstring::npos;
        if (!plain || std::any_of(v.begin(), v.end(), [&](auto& e) { return e.isDir() && SamePath(e.name, LeafName(to)); })) return Go(to);
    } else {
        DWORD a = GetFileAttributesW(ToApiPath(to).c_str());
        if (a != INVALID_FILE_ATTRIBUTES && ((a & FILE_ATTRIBUTE_DIRECTORY) || IsArchiveName(to))) return Go(to);
    }
    if (onRun && FindCommand(typed, local && !place() ? path() : L"", c)) return onRun(c);
    Go(to);
}

// As in cmd. A word with a folder in it looks in that folder; a server or an archive is only known as far as
// the list shows it, as asking it again would make Tab wait.
void Panel::Complete(bool back) {
    HWND e = edit_;
    std::wstring text(GetWindowTextLengthW(e), L'\0');
    GetWindowTextW(e, text.data(), (int)text.size() + 1);
    DWORD from = 0, caret = 0;
    SendMessageW(e, EM_GETSEL, (WPARAM)&from, (LPARAM)&caret);
    auto& c = completing_;
    if (!c.names.empty() && text == c.text && caret == c.caret) {
        size_t n = c.names.size();
        c.at = (c.at + (back ? n - 1 : 1)) % n;
    } else {
        core::CompletionWord w = core::WordAt(text, caret);
        std::vector<std::wstring> names;
        const bool local = !remote() && !inArchive();
        if (w.dir.empty() && !local) {
            for (auto& i : list_.items()) names.push_back(i.name);
        } else if (local) {
            for (auto& i : core::ListDirectory(NormalizePath(w.dir, path()), {g.showHidden}).entries) names.push_back(i.name);
        }
        c.names = core::Matches(std::move(names), w.prefix);
        if (c.names.empty()) return;
        c.head = text.substr(0, w.start);
        c.dir = w.dir;
        c.tail = text.substr(std::min<size_t>(caret, text.size()));
        c.at = back ? c.names.size() - 1 : 0;
    }
    std::wstring left = c.head + core::CompletedWord(c.dir, c.names[c.at]);
    c.text = left + c.tail;
    c.caret = (DWORD)left.size();
    SetWindowTextW(e, c.text.c_str());
    SendMessageW(e, EM_SETSEL, c.caret, c.caret);
}

LRESULT CALLBACK Panel::EditProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR d) {
    auto* self = (Panel*)d;
    if (m == WM_KEYDOWN && w == VK_TAB && GetKeyState(VK_CONTROL) >= 0 && GetKeyState(VK_MENU) >= 0) {
        self->Complete(GetKeyState(VK_SHIFT) < 0);
        return 0;
    }
    if (m == WM_CHAR && w == L'\t') return 0;
    if (m == WM_KEYDOWN && (w == VK_RETURN || w == VK_ESCAPE)) {
        PostMessageW(self->hwnd_, WM_END_EDIT, w == VK_RETURN, 0);  // not from inside its own message
        return 0;
    }
    if (m == WM_CHAR && (w == L'\r' || w == 27)) return 0;
    if (m == WM_KILLFOCUS) PostMessageW(self->hwnd_, WM_END_EDIT, 0, 0);
    if (m == WM_NCDESTROY) RemoveWindowSubclass(h, EditProc, 1);
    return DefSubclassProc(h, m, w, l);
}

// ---- Quick filter ----

void Panel::OpenFilter() {
    if (!filter_) {
        filter_ = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd_, nullptr,
                                  GetModuleHandleW(nullptr), nullptr);
        SendMessageW(filter_, WM_SETFONT, (WPARAM)g.font, 0);
        SetFilterCue(filter_);
        SetWindowSubclass(filter_, FilterProc, 1, (DWORD_PTR)this);
        Layout();
    }
    SetFocus(filter_);
    SendMessageW(filter_, EM_SETSEL, 0, -1);
}

void Panel::CloseFilter() {
    if (!filter_) return;
    HWND f = filter_;
    filter_ = nullptr;
    bool focused = GetFocus() == f;
    DestroyWindow(f);
    if (focused) SetFocus(list_.hwnd());
    if (list_.filtered()) list_.SetFilter(L"");
    Layout();
}

LRESULT CALLBACK Panel::FilterProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR d) {
    auto* self = (Panel*)d;
    if (m == WM_KEYDOWN) {
        if (w == VK_ESCAPE) { PostMessageW(self->hwnd_, WM_END_EDIT, 2, 0); return 0; }
        if (w == VK_RETURN || w == VK_DOWN || w == VK_UP || w == VK_TAB) { SetFocus(self->list_.hwnd()); return 0; }
    }
    if (m == WM_CHAR && (w == L'\r' || w == 27 || w == L'\t')) return 0;
    if (m == WM_SETFOCUS && self->onFocus) self->onFocus();
    if (m == WM_NCDESTROY) RemoveWindowSubclass(h, FilterProc, 1);
    return DefSubclassProc(h, m, w, l);
}

// A deep folder shifts the tree sideways. Scrolling up to shallow rows shifts it back, or
// their names would be cut off on the left.
LRESULT CALLBACK Panel::TreeProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR ref) {
    auto* self = (Panel*)ref;
    if (self->draggingFav()) switch (m) {
        case WM_TIMER: {
            if (w != TIMER_FAV_DRAG) break;
            POINT p;
            GetCursorPos(&p);
            ScreenToClient(h, &p);
            RECT rc;
            GetClientRect(h, &rc);
            if (p.y < 0 || p.y >= rc.bottom) self->MoveFavDrag(p);  // else the moves of the mouse are enough
            return 0;
        }
        case WM_MOUSEMOVE: self->MoveFavDrag({GET_X_LPARAM(l), GET_Y_LPARAM(l)}); return 0;
        case WM_LBUTTONUP: self->DropFav({GET_X_LPARAM(l), GET_Y_LPARAM(l)}); return 0;
        case WM_CAPTURECHANGED: self->EndFavDrag(); return 0;
    }
    // SetWindowTheme takes the scroll bars off and puts them back, in six changes of the style. The tree would
    // measure the text of all its rows after each, which takes seconds with thousands of folders.
    if (m == WM_STYLECHANGED && w == (WPARAM)GWL_STYLE) {
        auto* s = (const STYLESTRUCT*)l;
        if (!((s->styleOld ^ s->styleNew) & ~(DWORD)(WS_HSCROLL | WS_VSCROLL))) return 0;
    }
    LRESULT r = DefSubclassProc(h, m, w, l);
    if (m == WM_VSCROLL || m == WM_MOUSEWHEEL) {
        RECT rc;
        HTREEITEM top = TreeView_GetFirstVisible(h);
        if (top && TreeView_GetItemRect(h, top, &rc, TRUE) && rc.left < S(20)) SendMessageW(h, WM_HSCROLL, SB_LEFT, 0);
    }
    return r;
}

// ---- Favourites ----

void Panel::ToggleFavourite(const std::wstring& p) {
    if (IsOwnPlace(p)) return;
    auto i = std::find_if(g.favs.begin(), g.favs.end(), [&](auto& f) { return SamePath(f.path, p); });
    if (i != g.favs.end()) {
        ShowStatus(Tr(L"Removed from the favorites: {0}", i->label));
        g.favs.erase(i);
    } else {
        g.favs.push_back({LeafName(p), p});
        ShowStatus(Tr(L"Added to the favorites: {0}", LeafName(p)));
    }
    if (onFavourites) onFavourites();
}

void Panel::FavouritesChanged() {
    if (tree_) {
        if (draggingFav()) ReleaseCapture();
        HTREEITEM fav = TreeView_GetRoot(tree_);
        while (HTREEITEM c = TreeView_GetChild(tree_, fav)) TreeView_DeleteItem(tree_, c);
        FillFavourites(fav);
        SyncTree();
    }
    Layout();
    if (IsOwnPlace(path())) Refresh();  // the list shows them as well
}

static std::wstring MenuText(std::wstring s) {
    for (size_t i = 0; (i = s.find(L'&', i)) != std::wstring::npos; i += 2) s.insert(i, 1, L'&');
    return s;
}

// C:\Users\...\parent\folder: the ends of a path tell more than its middle.
static std::wstring ShortPath(const std::wstring& p) {
    if (p.size() <= 48) return p;
    size_t cut = p.find_first_of(L"\\/", p.size() - 36);
    return p.substr(0, 10) + L"…" + p.substr(cut == std::wstring::npos ? p.size() - 36 : cut);
}

void Panel::GoFavourite(const std::wstring& p) {
    tab().fav = p;
    Go(p);
}

void Panel::FavouritesMenu(const RECT* button) {
    HMENU m = CreatePopupMenu();
    for (size_t i = 0; i < g.favs.size(); ++i)
        AppendMenuW(m, MF_STRING, i + 1, ((i < 9 ? L"&" + std::to_wstring(i + 1) + L"  " : L"    ") + MenuText(g.favs[i].label) + L"\t" + MenuText(ShortPath(g.favs[i].path))).c_str());
    if (!g.favs.empty()) AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    bool fav = std::any_of(g.favs.begin(), g.favs.end(), [&](auto& f) { return SamePath(f.path, path()); });
    AppendMenuW(m, MF_STRING | (IsOwnPlace(path()) ? MF_GRAYED : 0), 1000, fav ? Tr(L"&Remove the open folder from the favorites") : Tr(L"&Add the open folder to the favorites"));
    const RECT head{S(5), HeadH() - S(2), S(5), HeadH() - S(2)};
    int id = button ? ButtonMenu(m, hwnd_, g.main, *button) : ButtonMenu(m, hwnd_, hwnd_, head);
    DestroyMenu(m);
    SetFocus(list_.hwnd());
    if (id == 1000) ToggleFavourite(path());
    else if (id) GoFavourite(std::wstring(g.favs[id - 1].path));
}

void Panel::RecentMenu(const RECT* button) {
    HMENU m = CreatePopupMenu();
    int n = 0;
    for (size_t i = 0; i < g.recent.size(); ++i) {
        if (SamePath(g.recent[i], path())) continue;
        ++n;
        AppendMenuW(m, MF_STRING, i + 1, ((n <= 9 ? L"&" + std::to_wstring(n) + L"  " : L"    ") + MenuText(LeafName(g.recent[i])) + L"\t" + MenuText(ShortPath(g.recent[i]))).c_str());
    }
    if (!n) AppendMenuW(m, MF_STRING | MF_GRAYED, 0, Tr(L"No other folders opened lately"));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, 1000, Tr(L"&Clear the recent folders"));
    const RECT head{S(5), HeadH() - S(2), S(5), HeadH() - S(2)};
    int id = button ? ButtonMenu(m, hwnd_, g.main, *button) : ButtonMenu(m, hwnd_, hwnd_, head);
    DestroyMenu(m);
    SetFocus(list_.hwnd());
    if (id == 1000) {
        g.recent.clear();
        ShowStatus(Tr(L"The recent folders were cleared."));
    } else if (id) Go(std::wstring(g.recent[id - 1]));
}

// Right-click in the sidebar.
void Panel::TreeMenu() {
    TVHITTESTINFO ht{};
    POINT p;
    GetCursorPos(&p);
    ht.pt = p;
    ScreenToClient(tree_, &ht.pt);
    HTREEITEM h = TreeView_HitTest(tree_, &ht);
    Node* n = NodeOf(h);
    if (!n || n->path.empty() || !(ht.flags & (TVHT_ONITEM | TVHT_ONITEMRIGHT))) return;
    std::wstring target = n->path;
    const std::wstring fav = TreeView_GetParent(tree_, h) == TreeView_GetRoot(tree_) ? target : L"";
    int at = -1;
    if (TreeView_GetParent(tree_, h) == TreeView_GetRoot(tree_))
        for (size_t i = 0; i < g.favs.size(); ++i) if (SamePath(g.favs[i].path, target)) at = (int)i;
    enum { OPEN = 1, TAB, ADD, RENAME, UP, DOWN, REMOVE };
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, OPEN, Tr(L"Open"));
    AppendMenuW(m, MF_STRING, TAB, Tr(L"Open in a new tab"));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    if (at < 0) {
        bool fav = std::any_of(g.favs.begin(), g.favs.end(), [&](auto& f) { return SamePath(f.path, target); });
        AppendMenuW(m, MF_STRING, ADD, fav ? Tr(L"Remove from the favorites") : Tr(L"Add to the favorites"));
    } else {
        AppendMenuW(m, MF_STRING, RENAME, Tr(L"Change the name shown"));
        AppendMenuW(m, MF_STRING | (at ? 0 : MF_GRAYED), UP, Tr(L"Move up"));
        AppendMenuW(m, MF_STRING | (at + 1 < (int)g.favs.size() ? 0 : MF_GRAYED), DOWN, Tr(L"Move down"));
        AppendMenuW(m, MF_STRING, REMOVE, Tr(L"Remove from the favorites"));
    }
    int id = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, hwnd_, nullptr);
    DestroyMenu(m);
    switch (id) {
        case OPEN: tab().fav = fav; Go(target); break;
        case TAB: AddTab(target, true, &fav); break;
        case ADD:
        case REMOVE: ToggleFavourite(target); break;
        case UP: std::swap(g.favs[at], g.favs[at - 1]); break;
        case DOWN: std::swap(g.favs[at], g.favs[at + 1]); break;
        case RENAME: {
            Dialog d;
            d.title = Tr(L"Favorites");
            d.text = Tr(L"The name shown in the sidebar. The folder itself keeps its name.");
            d.hasInput = true;
            d.input = g.favs[at].label;
            d.buttons = {{IDOK, Tr(L"OK")}, {IDCANCEL, Tr(L"Cancel")}};
            d.validate = [](const std::wstring& s) { return s.find_first_not_of(L' ') == std::wstring::npos ? std::wstring(Tr(L"Enter a name.")) : std::wstring(); };
            if (RunDialog(g.main, d) != IDOK) return;
            g.favs[at].label = d.input;
            break;
        }
    }
    if ((id == UP || id == DOWN || id == RENAME) && onFavourites) onFavourites();
}

void Panel::StartFavDrag(HTREEITEM h) {
    if (!h || g.favs.size() < 2 || TreeView_GetParent(tree_, h) != TreeView_GetRoot(tree_)) return;
    int at = 0;
    for (HTREEITEM i = h; (i = TreeView_GetPrevSibling(tree_, i));) ++at;
    SetCapture(tree_);
    dragFav_ = at;
    TreeView_SelectDropTarget(tree_, h);
    TreeView_SetInsertMarkColor(tree_, g.th.accent);
    SetTimer(tree_, TIMER_FAV_DRAG, 100, nullptr);  // scrolls while the pointer rests above or below the tree
}

void Panel::MoveFavDrag(POINT p) {
    TVHITTESTINFO ht{};
    ht.pt = p;
    RECT rc;
    GetClientRect(tree_, &rc);
    RECT below;  // the row after the favorites: once it is in sight there is no need to go on
    if (ht.pt.y < 0) SendMessageW(tree_, WM_VSCROLL, SB_LINEUP, 0);
    else if (ht.pt.y >= rc.bottom && !TreeView_GetItemRect(tree_, TreeView_GetNextSibling(tree_, TreeView_GetRoot(tree_)), &below, FALSE))
        SendMessageW(tree_, WM_VSCROLL, SB_LINEDOWN, 0);
    // The first and the last row stand for what is beyond them.
    ht.pt.y = std::clamp(ht.pt.y, 0L, std::max(0L, rc.bottom - 1));
    const bool inside = ht.pt.x >= 0 && ht.pt.x < rc.right;
    HTREEITEM h = inside ? TreeView_HitTest(tree_, &ht) : nullptr, fav = TreeView_GetRoot(tree_), mark = nullptr;
    const int count = (int)g.favs.size();
    int slot = -1;
    bool after = false;
    if (h && h == fav) {
        slot = 0;
        mark = TreeView_GetChild(tree_, fav);
    } else if (h && TreeView_GetParent(tree_, h) == fav) {
        slot = 0;
        for (HTREEITEM i = h; (i = TreeView_GetPrevSibling(tree_, i));) ++slot;
        RECT r;
        after = TreeView_GetItemRect(tree_, h, &r, FALSE) && ht.pt.y >= (r.top + r.bottom) / 2;
        slot += after;
        mark = h;
    } else if (h && h == TreeView_GetNextSibling(tree_, fav)) {  // the row below the last favorite
        slot = count;
        after = true;
        for (HTREEITEM i = TreeView_GetChild(tree_, fav); i; i = TreeView_GetNextSibling(tree_, i)) mark = i;
    }
    SetCursor(LoadCursorW(nullptr, slot < 0 ? IDC_NO : IDC_ARROW));
    if (slot == dragSlot_) return;
    dragSlot_ = slot;
    const bool stays = slot == dragFav_ || slot == dragFav_ + 1;
    TreeView_SetInsertMark(tree_, stays ? nullptr : mark, after);
}

void Panel::DropFav(POINT p) {
    MoveFavDrag(p);
    const int from = dragFav_, slot = dragSlot_;
    ReleaseCapture();  // calls EndFavDrag
    if (slot < 0 || !MoveItem(g.favs, (size_t)from, (size_t)slot)) return;
    int top = 0;  // the favorites stay in sight: the tree does not go to the open folder
    for (HTREEITEM i = TreeView_GetFirstVisible(tree_); i && (i = TreeView_GetPrevVisible(tree_, i));) ++top;
    if (onFavourites) onFavourites();
    HTREEITEM first = TreeView_GetRoot(tree_);
    while (top-- > 0 && first) first = TreeView_GetNextVisible(tree_, first);
    if (first) TreeView_SelectSetFirstVisible(tree_, first);
    SendMessageW(tree_, WM_HSCROLL, SB_LEFT, 0);
}

void Panel::EndFavDrag() {
    dragFav_ = dragSlot_ = -1;
    KillTimer(tree_, TIMER_FAV_DRAG);
    TreeView_SetInsertMark(tree_, nullptr, FALSE);
    TreeView_SelectDropTarget(tree_, nullptr);
}

static std::wstring DriveRoot(int i) { return std::wstring(1, (wchar_t)(L'A' + i)) + L":\\"; }

void Panel::DriveMenu() {
    std::vector<HBITMAP> pictures;
    HMENU menu = CreatePopupMenu();
    DWORD mask = GetLogicalDrives();
    enum { CONNECT = 100, DISCONNECT, NETWORK, SERVER };
    auto add = [&](size_t id, const std::wstring& text, int icon, bool checked = false, const wchar_t* art = nullptr) {
        AppendMenuW(menu, MF_STRING | (checked ? MF_CHECKED : 0), id, text.c_str());
        if (checked) SetMenuDefaultItem(menu, (UINT)id, FALSE);  // in bold, as the picture takes the place of the check mark
        MENUITEMINFOW i{};
        i.cbSize = sizeof i;
        i.fMask = MIIM_BITMAP;
        i.hbmpItem = art ? MenuPicture(art) : MenuPicture(icon);
        if (!i.hbmpItem) return;
        pictures.push_back(i.hbmpItem);
        SetMenuItemInfoW(menu, (UINT)id, FALSE, &i);
    };
    for (int i = 0; i < 26; ++i) {
        if (!(mask & (1u << i))) continue;
        std::wstring root = DriveRoot(i), label = L"&" + root.substr(0, 2);
        const UINT type = GetDriveTypeW(root.c_str());
        if (std::wstring name = DriveName(root); !name.empty()) label += L"  " + name;
        // Only local disks are asked: others can block while offline.
        if (ULARGE_INTEGER avail{}; type == DRIVE_FIXED && GetDiskFreeSpaceExW(root.c_str(), &avail, nullptr, nullptr))
            label += L"\t" + Tr(L"{0} free", FormatSize(avail.QuadPart));
        bool cur = !path().empty() && !remote() && path()[0] == root[0];
        int icon = type == DRIVE_FIXED ? OwnIcon(root) : -1;
        add((size_t)i + 1, label, icon < 0 ? PlainDriveIcon(type) : icon, cur);
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    add(NETWORK, Tr(L"Network"), StockIcon(SIID_MYNETWORK), path().rfind(kNetwork, 0) == 0);
    for (size_t i = 0; i < g.servers.size(); ++i) {
        auto& s = g.servers[i];
        add(SERVER + i, MenuText(s.name.empty() ? LeafName(RemoteBase(s.url) + L"/") : s.name) + L"\t" + MenuText(ShortPath(s.url)),
            StockIcon(SIID_DRIVENET), remote() && RemoteBase(s.url) == RemoteBase(path()));
    }
    add(CONNECT, Keyed(std::wstring(Tr(L"Connect to a server")) + L"…", L"Ctrl+K"), -1, false, L"server");  // as on the toolbar
    if (remote() && !parked()) AppendMenuW(menu, MF_STRING, DISCONNECT, Tr(L"Disconnect from the server"));
    int id = ButtonMenu(menu, hwnd_, hwnd_, btns_.Find(ID_DRIVE)->rc);
    DestroyMenu(menu);
    for (HBITMAP b : pictures) DeleteObject(b);
    SetFocus(list_.hwnd());
    if (id >= SERVER) Go(std::wstring(g.servers[(size_t)(id - SERVER)].url));
    else if (id == NETWORK) Go(kNetwork);
    else if (id == CONNECT) { if (onServers) onServers(); }
    else if (id == DISCONNECT) { if (onDisconnect) onDisconnect(); }
    else if (id) Go(DriveRoot(id - 1));
}

void Panel::LayoutCrumbs() {
    crumbs_.clear();
    RECT c;
    GetClientRect(hwnd_, &c);
    int x0 = (int)btns_.Find(ID_DRIVE)->rc.right + S(6), right = (int)btns_.Find(ID_VIEW)->rc.left - S(6), y = TabsH() + Pad(), h = BarSize(28);
    HDC dc = GetDC(hwnd_);
    auto v = Breadcrumbs(path());
    std::vector<int> w;
    int total = 0;
    for (size_t i = 0; i < v.size(); ++i) {
        w.push_back(TextWidth(dc, v[i].label, i + 1 == v.size() ? g.bold : g.font) + S(14));
        total += w.back() + S(12);
    }
    ReleaseDC(hwnd_, dc);
    size_t first = 0;  // drop leading folders until the current one fits
    while (first + 1 < v.size() && total > right - x0 - (first ? S(18) : 0)) {
        total -= w[first] + S(12);
        ++first;
    }
    elided_ = first > 0;
    int x = x0 + (elided_ ? S(18) : 0);
    for (size_t i = first; i < v.size(); ++i) {
        crumbs_.push_back({v[i], RECT{x, y, std::min(x + w[i], right), y + h}});
        x += w[i] + S(12);
    }
}

void Panel::Layout() {
    RECT c;
    GetClientRect(hwnd_, &c);
    int W = c.right, H = c.bottom, top = TabsH();
    Button *side = btns_.Find(ID_SIDE), *drive = btns_.Find(ID_DRIVE);
    const int bw = BarSize(28) + S(2), y0 = top + Pad(), y1 = y0 + BarSize(28);  // the size of the buttons
    side->rc = {S(5), y0, S(5) + bw, y1};
    side->checked = sidebar_;
    bool unc = path().rfind(L"\\\\", 0) == 0;
    std::wstring scheme = path().substr(0, path().find(L':'));
    CharUpperW(scheme.data());
    drive->text = (IsOwnPlace(path()) ? std::wstring(L"PC") : remote() ? scheme : unc ? std::wstring(L"UNC") : path().substr(0, 2)) + L"  ▾";
    drive->rc = {side->rc.right + S(4), y0, side->rc.right + S(4) + BarSize(52), y1};
    Button *star = btns_.Find(ID_STAR), *filter = btns_.Find(ID_FILTER);
    star->rc = {W - S(5) - bw, y0, W - S(5), y1};
    filter->rc = {star->rc.left - S(2) - bw, y0, star->rc.left - S(2), y1};
    filter->checked = filter_ != nullptr;
    Button* view = btns_.Find(ID_VIEW);
    view->rc = {filter->rc.left - S(2) - bw, y0, filter->rc.left - S(2), y1};
    view->checked = thumbs();
    bool fav = std::any_of(g.favs.begin(), g.favs.end(), [&](auto& f) { return SamePath(f.path, path()); });
    star->enabled = !IsOwnPlace(path());
    star->glyph = fav ? 0xE735 : 0xE734;
    star->tint = !fav ? CLR_INVALID : g.th.dark ? RGB(255, 200, 61) : RGB(242, 169, 0);  // yellow, a deeper one on light ground
    star->tip = fav ? Tr(L"Remove from the favorites") : Tr(L"Add to the favorites");
    LayoutTabs(W);
    btns_.UpdateTips();
    LayoutCrumbs();

    int y = HeadH(), m = Edge(), x = m, h = std::max(0, H - y - m);
    if (sidebar_ && tree_) {
        int w = std::clamp(S(sideW_), S(80), std::max(S(80), W - S(160)));
        MoveWindow(tree_, m, y, w, h, TRUE);
        x = m + w + S(4);
    }
    filterRc_ = {};
    if (filter_) {
        int fh = S(34);
        h = std::max(0, h - fh);
        filterRc_ = {x, y + h, W - m, y + h + fh};
        MoveWindow(filter_, x + S(34), y + h + S(9), std::max(0, W - m - x - S(130)), S(19), TRUE);
    }
    MoveWindow(list_.hwnd(), x, y, std::max(0, W - x - m), h, TRUE);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void Panel::Paint() {
    Painter p(hwnd_);
    const Theme& t = g.th;
    int m = Edge(), W = p.rc.right, H = p.rc.bottom;
    if (Classic()) {  // grey, with the list sunken in it
        Fill(p.dc, p.rc, t.window);
        Bevel(p.dc, {0, HeadH() - m, W, H}, false);
    } else {
        Fill(p.dc, p.rc, active_ ? t.accent : t.border);
        Fill(p.dc, {m, m, W - m, H - m}, t.surface);
    }
    PaintTabs(p.dc, p.rc.right);
    btns_.Paint(p.dc);
    // A field of its own for the path, as in the Explorer. While it is edited, it looks like one to type in.
    RECT field{btns_.Find(ID_DRIVE)->rc.right + S(2), TabsH() + Pad(), btns_.Find(ID_VIEW)->rc.left - S(4), TabsH() + Pad() + BarSize(28)};
    if (field.right <= field.left + S(16)) {
    } else if (Classic()) {
        Fill(p.dc, field, t.surface);
        Bevel(p.dc, field, false);
    } else Round(p.dc, field, edit_ ? t.surface : t.inactiveBg, edit_ ? t.accent : t.border);
    if (!edit_) {
        int y = TabsH() + Pad(), h = BarSize(28);
        if (elided_) {
            int x = (int)btns_.Find(ID_DRIVE)->rc.right + S(6);
            Text(p.dc, L"…", {x, y, x + S(18), y + h}, t.dim, g.font, DT_CENTER);
        }
        for (size_t i = 0; i < crumbs_.size(); ++i) {
            RECT r = crumbs_[i].second;
            bool last = i + 1 == crumbs_.size();
            Text(p.dc, crumbs_[i].first.label, r, last ? t.text : t.dim, last ? g.bold : g.font, DT_CENTER);
            if (!last) Text(p.dc, L"›", {r.right, r.top, r.right + S(12), r.bottom}, t.dim, g.font, DT_CENTER);
        }
    }
    if (!Classic()) Fill(p.dc, {m, HeadH() - 1, W - m, HeadH()}, t.border);
    if (sidebar_ && tree_ && !Classic()) {  // in the middle of the gap that is dragged; there the grey gap itself shows
        RECT l;
        GetWindowRect(list_.hwnd(), &l);
        MapWindowPoints(nullptr, hwnd_, (POINT*)&l, 2);
        Fill(p.dc, {l.left - S(2), HeadH(), l.left - S(2) + std::max(1, S(1)), H - m}, Mix(t.surface, t.border, 50));  // cannot be thinner, so it is fainter
    }
    if (filter_) {
        RECT r = filterRc_;
        Fill(p.dc, {r.left, r.top, r.right, r.top + 1}, t.border);
        Text(p.dc, L"\xE71C", {r.left + S(10), r.top, r.left + S(34), r.bottom}, t.accent, g.glyph);
        auto up = [](auto& v) { return !v.empty() && v[0].isParent(); };  // ".." is not counted
        std::wstring n = std::to_wstring(list_.items().size() - up(list_.items())) + L" / " +
                         std::to_wstring(list_.total() - !UpPath(path()).empty());
        Text(p.dc, n, {r.right - S(96), r.top, r.right - S(28), r.bottom}, t.dim, g.font, DT_RIGHT);
        Text(p.dc, L"×", {r.right - S(26), r.top, r.right - S(4), r.bottom}, t.dim, g.font, DT_CENTER);
    }
}

// ---- Sidebar ----

void Panel::ToggleSidebar() {
    sidebar_ = !sidebar_;
    if (sidebar_ && !tree_) {  // created on first use, so a hidden sidebar costs nothing at startup
        tree_ = CreateWindowExW(0, WC_TREEVIEWW, L"", WS_CHILD | TVS_HASBUTTONS | TVS_SHOWSELALWAYS | TVS_FULLROWSELECT,
                                0, 0, 0, 0, hwnd_, nullptr, GetModuleHandleW(nullptr), nullptr);
        TreeView_SetExtendedStyle(tree_, TVS_EX_DOUBLEBUFFER, TVS_EX_DOUBLEBUFFER);
        Restyle();
        FillTree();
        treeDrop_.where = [this](POINT p) {
            TVHITTESTINFO ht{};
            ht.pt = p;
            ScreenToClient(tree_, &ht.pt);
            HTREEITEM h = TreeView_HitTest(tree_, &ht);
            Node* n = ht.flags & (TVHT_ONITEM | TVHT_ONITEMRIGHT) ? NodeOf(h) : nullptr;
            TreeView_SelectDropTarget(tree_, n && !n->path.empty() ? h : nullptr);
            return n ? n->path : std::wstring();
        };
        treeDrop_.leave = [this] { TreeView_SelectDropTarget(tree_, nullptr); };
        treeDrop_.drop = listDrop_.drop;
        treeDrop_.Register(tree_);
        SetWindowSubclass(tree_, TreeProc, 1, (DWORD_PTR)this);
        CoverBars(tree_);
    }
    if (!sidebar_ && GetFocus() == tree_) SetFocus(list_.hwnd());
    ShowWindow(tree_, sidebar_ ? SW_SHOW : SW_HIDE);
    Layout();
    if (sidebar_) SyncTree();
    if (onChange) onChange();
}

HTREEITEM Panel::AddNode(HTREEITEM parent, const std::wstring& label, const std::wstring& path, int icon, bool kids,
                         HTREEITEM after) {
    auto* n = new Node{++nextNode_, path};
    TVINSERTSTRUCTW is{};
    is.hParent = parent;
    is.hInsertAfter = after;
    is.item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_IMAGE | TVIF_SELECTEDIMAGE | TVIF_CHILDREN;
    is.item.pszText = const_cast<wchar_t*>(label.c_str());
    is.item.lParam = (LPARAM)n;
    is.item.iImage = is.item.iSelectedImage = icon;
    is.item.cChildren = kids;
    HTREEITEM h = TreeView_InsertItem(tree_, &is);
    nodes_[n->id] = h;
    return h;
}

void Panel::FillTree() {
    Entry folder;
    folder.attr = FILE_ATTRIBUTE_DIRECTORY;
    int fi = IconFor(folder);
    TreeView_SetImageList(tree_, g.icons, TVSIL_NORMAL);
    HTREEITEM fav = AddNode(TVI_ROOT, Tr(L"Favorites"), L"", fi, true);
    FillFavourites(fav);
    HTREEITEM pc = AddNode(TVI_ROOT, Tr(L"This PC"), L"", StockIcon(SIID_DESKTOPPC), true);
    DWORD mask = GetLogicalDrives();
    Names own;
    for (int i = 0; i < 26; ++i) {
        if (!(mask & (1u << i))) continue;
        std::wstring root = DriveRoot(i);
        UINT type = GetDriveTypeW(root.c_str());
        if (type == DRIVE_FIXED) own.push_back(root);
        AddNode(pc, root.substr(0, 2), root, PlainDriveIcon(type), true);
    }
    AskIcons(own);
    TreeView_Expand(tree_, pc, TVE_EXPAND);
    AddNode(TVI_ROOT, Tr(L"Network"), kNetwork, StockIcon(SIID_MYNETWORK), true);  // looks for computers once it is opened
}

HTREEITEM Panel::NetworkNode() const {  // the last of the three at the top
    HTREEITEM fav = tree_ ? TreeView_GetRoot(tree_) : nullptr, pc = fav ? TreeView_GetNextSibling(tree_, fav) : nullptr;
    return pc ? TreeView_GetNextSibling(tree_, pc) : nullptr;
}

void Panel::FillFavourites(HTREEITEM fav) {
    Entry folder;
    folder.attr = FILE_ATTRIBUTE_DIRECTORY;
    Names own;
    for (auto& f : g.favs) {
        auto known = ownIcons_.find(f.path);  // from before the list changed, so that they do not flicker
        AddNode(fav, f.label, f.path, known == ownIcons_.end() ? IconFor(folder) : known->second, false);
        if (known == ownIcons_.end() && OnLocalDisk(f.path)) own.push_back(f.path);
    }
    AskIcons(own);
    TVITEMW ti{};
    ti.mask = TVIF_CHILDREN;
    ti.hItem = fav;
    ti.cChildren = !g.favs.empty();
    TreeView_SetItem(tree_, &ti);
    TreeView_Expand(tree_, fav, TVE_EXPAND);
}

Panel::Node* Panel::NodeOf(HTREEITEM h) {
    TVITEMW it{};
    it.mask = TVIF_PARAM;
    it.hItem = h;
    return h && TreeView_GetItem(tree_, &it) ? (Node*)it.lParam : nullptr;
}

void Panel::LoadNode(HTREEITEM h, bool expand) {
    Node* n = NodeOf(h);
    if (!n || n->loading || n->loaded || n->path.empty()) return;
    n->loading = true;
    unsigned id = n->id;
    std::wstring path = n->path;
    bool hidden = g.showHidden;
    RunAsync<TreeLoaded>(hwnd_, WM_TREE_LOADED, [=] {
        TreeLoaded o{id, expand, false, ListDirectory(path, {hidden, true})};
        SortEntries(o.r.entries, {});
        return o;
    });
}

void Panel::OnTreeLoaded(std::unique_ptr<TreeLoaded> r) {
    auto it = nodes_.find(r->node);
    if (it == nodes_.end()) return;
    HTREEITEM h = it->second;
    if (r->merge) {
        if (!r->r.error) MergeNode(h, r->r);
        return;
    }
    Node* n = NodeOf(h);
    n->loading = false;
    n->loaded = !r->r.error;
    if (r->r.error && syncing_ && IsNetworkPlace(n->path)) {  // nobody asked for this list: stay on the computer
        syncing_ = false;
        TreeView_SelectItem(tree_, h);
        return;
    }
    if (r->r.error) ShowError(n->path + L" — " + ErrorText(r->r.error));
    SendMessageW(tree_, WM_SETREDRAW, FALSE, 0);
    for (auto& e : r->r.entries) AddNode(h, e.name, JoinPath(n->path, e.name), IconFor(e), true);
    if (r->r.entries.empty()) {
        TVITEMW ti{};
        ti.mask = TVIF_CHILDREN;
        ti.hItem = h;
        ti.cChildren = r->r.error ? 1 : 0;  // keep the arrow after an error, to allow a retry
        TreeView_SetItem(tree_, &ti);
    } else if (r->expand) {
        TreeView_Expand(tree_, h, TVE_EXPAND);
    }
    SendMessageW(tree_, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(tree_, nullptr, TRUE);
    if (!r->r.error && syncing_) SyncTree();
}

// After a file operation: reads the changed folders again, where the tree shows them.
void Panel::RefreshTree(const std::vector<std::wstring>& dirs) {
    if (!tree_) return;
    for (auto& [id, h] : nodes_) {
        Node* n = NodeOf(h);
        if (!n || !n->loaded || IsNetworkPlace(n->path) || std::none_of(dirs.begin(), dirs.end(), [&](auto& d) { return SamePath(d, n->path); })) continue;
        RunAsync<TreeLoaded>(hwnd_, WM_TREE_LOADED, [id = id, path = n->path, hidden = g.showHidden] {
            TreeLoaded o{id, false, true, ListDirectory(path, {hidden, true})};
            SortEntries(o.r.entries, {});
            return o;
        });
    }
}

// A drive that stays keeps its node, with the folders opened in it.
void Panel::SyncDrives() {
    if (!tree_) return;
    HTREEITEM pc = TreeView_GetNextSibling(tree_, TreeView_GetRoot(tree_)), prev = TVI_FIRST, at = TreeView_GetChild(tree_, pc);
    const DWORD mask = GetLogicalDrives();
    Names own;
    bool changed = false;
    for (int i = 0; i < 26; ++i) {  // both are in the order of the letters
        const std::wstring root = DriveRoot(i);
        const bool shown = at && NodeOf(at)->path == root, there = mask >> i & 1;
        HTREEITEM next = shown ? TreeView_GetNextSibling(tree_, at) : at;
        if (shown && there) prev = at;
        else if (shown) {
            TreeView_DeleteItem(tree_, at);
            ownIcons_.erase(root);  // the next drive with this letter can be another one
            changed = true;
        } else if (there) {
            const UINT type = GetDriveTypeW(root.c_str());
            if (type == DRIVE_FIXED) own.push_back(root);
            prev = AddNode(pc, root.substr(0, 2), root, PlainDriveIcon(type), true, prev);
            changed = true;
        }
        at = next;
    }
    if (!changed) return;
    AskIcons(own);
    SyncTree();
}

// Adds and removes only what changed, so that expanded folders stay expanded.
void Panel::MergeNode(HTREEITEM h, const ListResult& r) {
    std::wstring base = NodeOf(h)->path;
    std::unordered_map<std::wstring, HTREEITEM> old;
    for (HTREEITEM c = TreeView_GetChild(tree_, h); c; c = TreeView_GetNextSibling(tree_, c)) old[NodeOf(c)->path] = c;
    HTREEITEM prev = TVI_FIRST;
    for (auto& e : r.entries) {
        auto it = old.find(JoinPath(base, e.name));
        if (it != old.end()) {
            prev = it->second;
            old.erase(it);
        } else {
            prev = AddNode(h, e.name, JoinPath(base, e.name), IconFor(e), true, prev);
        }
    }
    for (auto& [name, item] : old) TreeView_DeleteItem(tree_, item);
    TVITEMW ti{};
    ti.mask = TVIF_CHILDREN;
    ti.hItem = h;
    ti.cChildren = !r.entries.empty();
    TreeView_SetItem(tree_, &ti);
    SyncTree();
}

// Selects the current folder, loading one level at a time. Continues from OnTreeLoaded.
void Panel::SyncTree() {
    syncing_ = false;
    if (!sidebar_ || !tree_) return;
    HTREEITEM pc = TreeView_GetNextSibling(tree_, TreeView_GetRoot(tree_));
    const HTREEITEM net = NetworkNode();
    if (IsOwnPlace(path())) {
        TreeView_SelectItem(tree_, path() == kThisPc ? pc : TreeView_GetRoot(tree_));
        TreeView_EnsureVisible(tree_, TreeView_GetSelection(tree_));
        return;
    }
    if (!g.favTree && IsWithin(path(), tab().fav))  // as in the Explorer: the tree below stays as it is
        for (HTREEITEM h = TreeView_GetChild(tree_, TreeView_GetRoot(tree_)); h; h = TreeView_GetNextSibling(tree_, h))
            if (SamePath(NodeOf(h)->path, tab().fav)) {
                TreeView_SelectItem(tree_, h);
                TreeView_EnsureVisible(tree_, h);
                return;
            }
    HTREEITEM cur = path().rfind(kNetwork, 0) == 0 ? net : nullptr;
    for (HTREEITEM h = TreeView_GetChild(tree_, pc); h; h = TreeView_GetNextSibling(tree_, h))
        if (Node* n = NodeOf(h); n && SamePath(n->path.substr(0, 2), path().substr(0, 2))) cur = h;
    while (cur && !SamePath(NodeOf(cur)->path, path())) {
        if (!NodeOf(cur)->loaded) {
            syncing_ = true;
            LoadNode(cur, true);
            return;
        }
        HTREEITEM next = nullptr;
        for (HTREEITEM h = TreeView_GetChild(tree_, cur); h && !next; h = TreeView_GetNextSibling(tree_, h)) {
            const std::wstring& q = NodeOf(h)->path;
            if (path().size() >= q.size() && SamePath(path().substr(0, q.size()), q) &&
                (path().size() == q.size() || path()[q.size()] == L'\\'))
                next = h;
        }
        if (!next && cur == net) {  // a computer that Windows has not found, but that the user knows
            std::wstring server = path().substr(0, path().find(L'\\', 2));
            next = AddNode(net, server.substr(2), server, StockIcon(SIID_DESKTOPPC), true);
            TVITEMW ti{};
            ti.mask = TVIF_CHILDREN;
            ti.hItem = net;
            ti.cChildren = 1;
            TreeView_SetItem(tree_, &ti);
        }
        if (!next) break;  // a hidden folder: stay on its nearest visible parent
        cur = next;
    }
    TreeView_SelectItem(tree_, cur);
    if (!cur) return;
    TreeView_EnsureVisible(tree_, cur);
    RECT r;  // of the name. Coming from a folder far down, the icon before it would stay out of sight at the left.
    if (TreeView_GetItemRect(tree_, cur, &r, TRUE) && r.left < S(36)) {
        SendMessageW(tree_, WM_HSCROLL, SB_LEFT, 0);
        TreeView_EnsureVisible(tree_, cur);
    }
}

LRESULT Panel::Notify(NMHDR* n) {
    if (!tree_ || n->hwndFrom != tree_) return 0;
    if (n->code == NM_CUSTOMDRAW) {  // the rows in the colours of the theme, as Windows has only gray ones
        auto* d = (NMTVCUSTOMDRAW*)n;
        if (d->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
        if (d->nmcd.dwDrawStage != CDDS_ITEMPREPAINT) return CDRF_DODEFAULT;
        UINT& s = d->nmcd.uItemState;
        bool drop = TreeView_GetItemState(tree_, (HTREEITEM)d->nmcd.dwItemSpec, TVIS_DROPHILITED) & TVIS_DROPHILITED;
        const bool focused = GetFocus() == tree_;
        d->clrText = s & CDIS_SELECTED && !drop ? SelInk(focused, g.th.text) : g.th.text;
        d->clrTextBk = drop ? g.th.accentBg : s & CDIS_SELECTED ? SelBack(focused)
                     : s & CDIS_HOT ? g.th.hover : g.th.surface;
        Fill(d->nmcd.hdc, d->nmcd.rc, d->clrTextBk);
        s &= ~(CDIS_SELECTED | CDIS_HOT | CDIS_FOCUS | CDIS_DROPHILITED);
        return CDRF_DODEFAULT;
    }
    switch (n->code) {
        case TVN_ITEMEXPANDINGW: {
            auto* tv = (NMTREEVIEWW*)n;
            Node* d = (Node*)tv->itemNew.lParam;
            if (tv->action == TVE_EXPAND && d && !d->path.empty() && !d->loaded) {
                LoadNode(tv->itemNew.hItem, true);
                return TRUE;  // expands once the folders arrive
            }
            return 0;
        }
        case TVN_DELETEITEMW: {
            auto* d = (Node*)((NMTREEVIEWW*)n)->itemOld.lParam;
            if (d) nodes_.erase(d->id);
            delete d;
            return 0;
        }
        case NM_CLICK:
        case NM_RETURN: {
            HTREEITEM h = TreeView_GetSelection(tree_);
            if (n->code == NM_CLICK) {
                TVHITTESTINFO ht{};
                GetCursorPos(&ht.pt);
                ScreenToClient(tree_, &ht.pt);
                h = TreeView_HitTest(tree_, &ht);
                if (!(ht.flags & (TVHT_ONITEM | TVHT_ONITEMRIGHT))) return 0;
            }
            Node* d = NodeOf(h);
            if (h) tab().fav = d && TreeView_GetParent(tree_, h) == TreeView_GetRoot(tree_) ? d->path : L"";
            if (d && !d->path.empty()) Go(d->path);
            else if (h && h == TreeView_GetRoot(tree_)) Go(kFavorites);
            else if (h && h == TreeView_GetNextSibling(tree_, TreeView_GetRoot(tree_))) Go(kThisPc);
            return n->code == NM_RETURN;
        }
        case TVN_BEGINDRAGW: StartFavDrag(((NMTREEVIEWW*)n)->itemNew.hItem); return 0;
        case NM_RCLICK: TreeMenu(); return 1;
        case NM_SETFOCUS:
            if (onFocus) onFocus();
            return 0;
    }
    return 0;
}

// ---- Window ----

void Panel::SetActive(bool a) {
    active_ = a;
    list_.SetActive(a);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void Panel::SetQuad(bool on) {
    if (on == quad_) return;
    quad_ = on;
    if (!path().empty()) Layout();
}

void Panel::SetShown(bool on) {
    if (on == shown_) return;
    shown_ = on;
    Watch();
    if (!on) return;
    Refresh();
    RefreshTree({path()});
}

void Panel::Restyle() {
    ApplyThemeTo(list_.hwnd());
    for (HWND e : {edit_, filter_})
        if (e) SendMessageW(e, WM_SETFONT, (WPARAM)g.font, TRUE);
    if (tree_) {
        ApplyThemeTo(tree_);
        TreeView_SetBkColor(tree_, g.th.surface);
        TreeView_SetTextColor(tree_, g.th.text);
        // Only when they change, as they make the tree measure all its rows.
        if (treeDpi_ != g.dpi || (HFONT)SendMessageW(tree_, WM_GETFONT, 0, 0) != g.font) {
            treeDpi_ = g.dpi;
            SendMessageW(tree_, WM_SETFONT, (WPARAM)g.font, TRUE);
            TreeView_SetIndent(tree_, S(14));
        }
        TreeView_SetItemHeight(tree_, RowHeight(25));
    }
    list_.MetricsChanged();
    if (!path().empty()) Layout();
}

LRESULT CALLBACK Panel::Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCREATE) {
        auto* self = (Panel*)((CREATESTRUCTW*)l)->lpCreateParams;
        self->hwnd_ = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)self);
    }
    auto* self = (Panel*)GetWindowLongPtrW(h, GWLP_USERDATA);
    return self ? self->Handle(m, w, l) : DefWindowProcW(h, m, w, l);
}

LRESULT Panel::Handle(UINT m, WPARAM w, LPARAM l) {
    POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    switch (m) {
        case WM_PAINT: Paint(); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_SIZE: if (!path().empty()) Layout(); return 0;
        case WM_NOTIFY: return Notify((NMHDR*)l);
        case WM_LOADED: OnLoaded(std::unique_ptr<Loaded>((Loaded*)l)); return 0;
        case WM_TREE_LOADED: OnTreeLoaded(std::unique_ptr<TreeLoaded>((TreeLoaded*)l)); return 0;
        case WM_END_EDIT:
            if (w == 2) CloseFilter();
            else EndEdit(w != 0);
            return 0;
        case WM_COMMAND:
            if (filter_ && (HWND)l == filter_ && HIWORD(w) == EN_CHANGE) {
                std::wstring s(GetWindowTextLengthW(filter_), L'\0');
                GetWindowTextW(filter_, s.data(), (int)s.size() + 1);
                list_.SetFilter(s);
                InvalidateRect(hwnd_, &filterRc_, FALSE);
            }
            return 0;
        case WM_CHANGED: {
            PIDLIST_ABSOLUTE* ids = nullptr;
            LONG event = 0;
            if (HANDLE k = SHChangeNotification_Lock((HANDLE)w, (DWORD)l, &ids, &event)) SHChangeNotification_Unlock(k);
            SetTimer(hwnd_, TIMER_CHANGED, settle_.Changed(GetTickCount64()), nullptr);  // many changes at once: one refresh
            return 0;
        }
        case WM_GIT: {
            std::unique_ptr<GitDone> d((GitDone*)l);
            if (d->gen != gitGen_) return 0;
            bool fresh = git_.root != d->info.root || git_.note != d->info.note;
            git_ = std::move(d->info);
            if (fresh && !git_.note.empty()) ShowStatus(L"Git: " + git_.note);
            list_.SetMarks(git_.marks, git_.allNew);
            if (onChange) onChange();
            return 0;
        }
        case WM_MEASURED: {
            std::unique_ptr<Measured> d((Measured*)l);
            if (d->gen != measureGen_ || toMeasure_.empty()) return 0;
            std::wstring name = toMeasure_[0];
            toMeasure_.erase(toMeasure_.begin());
            list_.SetSizing(name, d->t.error ? Entry::Unknown : Entry::Known, d->t.size);
            if (d->t.error) ShowError(name + L" — " + Tr(L"The size of the folder could not be calculated."));
            else if (d->t.unreadable) ShowStatus(name + L" — " + Tr(L"The size is without {0} {0:folder|folders} that could not be read.", d->t.unreadable));
            MeasureNext();
            return 0;
        }
        case WM_DESTROY: if (watch_) SHChangeNotifyDeregister(watch_); watch_ = 0; return 0;
        case WM_TIMER:
            if (w == TIMER_CHANGED) {
                if (list_.editing() || GetCapture()) return 0;  // not under the user's hands: try again later
                KillTimer(hwnd_, w);
                settle_.Done();
                Refresh();
                RefreshTree({path()});
                return 0;
            }
            if (remoteLoad_) SetTimer(hwnd_, w, 3000, nullptr);  // said again for as long as it takes
            else KillTimer(hwnd_, w);
            list_.loading = true;
            ShowStatus(remoteLoad_ ? Tr(L"Waiting for the server… Esc cancels.") : Tr(L"Reading…"), Say::Passing);
            InvalidateRect(list_.hwnd(), nullptr, FALSE);
            return 0;
        case WM_CTLCOLOREDIT:
            SetTextColor((HDC)w, g.th.text);
            SetBkColor((HDC)w, g.th.surface);
            SetDCBrushColor((HDC)w, g.th.surface);
            return (LRESULT)GetStockObject(DC_BRUSH);

        case WM_SETCURSOR: {
            if ((HWND)w != hwnd_ || LOWORD(l) != HTCLIENT) break;
            POINT c;
            GetCursorPos(&c);
            ScreenToClient(hwnd_, &c);
            SetCursor(LoadCursorW(nullptr, c.y >= HeadH() && sidebar_ && !PtInRect(&filterRc_, c) ? IDC_SIZEWE : IDC_ARROW));
            return TRUE;
        }
        case WM_MOUSEMOVE:
            if (sizing_) {
                sideW_ = std::clamp(MulDiv(pt.x, 96, (int)g.dpi), 100, 800);
                Layout();
            } else if (dragTab_) {
                DragTab(pt.x);
            } else {
                btns_.MouseMove(pt);
                int i = TabAt(pt);
                RECT x = i < 0 ? RECT{} : CloseRect(i);
                bool close = PtInRect(&x, pt);
                if (i != hotTab_ || close != hotClose_) {
                    hotTab_ = i;
                    hotClose_ = close;
                    InvalidateRect(hwnd_, nullptr, FALSE);
                }
            }
            return 0;
        case WM_MOUSELEAVE:
            btns_.MouseLeave();
            if (hotTab_ >= 0) { hotTab_ = -1; InvalidateRect(hwnd_, nullptr, FALSE); }
            return 0;
        case WM_LBUTTONUP: if (sizing_ || dragTab_) ReleaseCapture(); return 0;
        case WM_CAPTURECHANGED: sizing_ = dragTab_ = false; return 0;
        case WM_MBUTTONDOWN:
            if (int i = TabAt(pt); i >= 0) CloseTab(i);
            return 0;
        case WM_RBUTTONUP:
            if (pt.y >= TabsH()) break;
            SetFocus(list_.hwnd());
            TabMenu(TabAt(pt));
            return 0;
        case WM_TAB_ICON: {
            std::unique_ptr<TabIcon> d((TabIcon*)l);
            if (d->icon < 0) return 0;
            for (auto& t : tabs_) if (t.path == d->path) t.icon = d->icon;
            ownIcons_[d->path] = d->icon;
            if (auto look = list_.looks.find(d->path); look != list_.looks.end()) {
                look->second.icon = d->icon;
                InvalidateRect(list_.hwnd(), nullptr, FALSE);
            }
            HTREEITEM fav = tree_ ? TreeView_GetRoot(tree_) : nullptr, pc = fav ? TreeView_GetNextSibling(tree_, fav) : nullptr;
            for (HTREEITEM top : {fav, pc})
                for (HTREEITEM i = top ? TreeView_GetChild(tree_, top) : nullptr; i; i = TreeView_GetNextSibling(tree_, i)) {
                    if (NodeOf(i)->path != d->path) continue;
                    TVITEMW ti{};
                    ti.mask = TVIF_IMAGE | TVIF_SELECTEDIMAGE;
                    ti.hItem = i;
                    ti.iImage = ti.iSelectedImage = d->icon;
                    TreeView_SetItem(tree_, &ti);
                }
            RECT r{0, 0, MAXLONG, TabsH()};
            InvalidateRect(hwnd_, &r, FALSE);
            return 0;
        }
        case WM_LBUTTONDBLCLK:
        case WM_LBUTTONDOWN: {
            btns_.Press(pt);
            if (const Button* b = btns_.Hit(pt); b && b->id == ID_CLOSE) {  // the panel does not become the active one
                if (onClose) onClose();
                return 0;
            }
            SetFocus(list_.hwnd());
            if (filter_ && PtInRect(&filterRc_, pt)) {
                if (pt.x > filterRc_.right - S(28)) CloseFilter();
                else SetFocus(filter_);
                return 0;
            }
            if (pt.y >= HeadH()) {
                if (sidebar_) { sizing_ = true; SetCapture(hwnd_); }
                return 0;
            }
            if (int i = TabAt(pt); i >= 0) {
                if (RECT x = CloseRect(i); PtInRect(&x, pt)) CloseTab(i);
                else {
                    SwitchTab(i);
                    dragTab_ = true;
                    SetCapture(hwnd_);
                }
                return 0;
            }
            if (pt.y < TabsH()) {
                const Button* b = btns_.Hit(pt);
                if (b || m == WM_LBUTTONDBLCLK) NewTab();
                return 0;
            }
            if (const Button* b = btns_.Hit(pt)) {
                if (b->id == ID_SIDE) ToggleSidebar();
                else if (b->id == ID_STAR) ToggleFavourite(path());
                else if (b->id == ID_VIEW) ToggleThumbs();
                else if (b->id == ID_FILTER) filter_ ? CloseFilter() : OpenFilter();
                else DriveMenu();
                return 0;
            }
            for (auto& [c, r] : crumbs_)
                if (PtInRect(&r, pt) && !SamePath(c.path, path())) { Go(c.path); return 0; }
            EditPath();  // the current folder, or the empty part of the bar
            return 0;
        }
    }
    return DefWindowProcW(hwnd_, m, w, l);
}

}  // namespace ui
