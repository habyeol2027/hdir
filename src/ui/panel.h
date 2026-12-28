#pragma once
#include <algorithm>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/command_line.h"
#include "core/disk_usage.h"
#include "core/git_status.h"
#include "core/settle.h"
#include "core/path_util.h"
#include "core/settings.h"
#include "core/zip.h"
#include "ui/file_list.h"
#include "ui/shell.h"
#include "ui/widgets.h"

namespace ui {

void OpenWithShell(const std::wstring& path);  // as a double click in Explorer does

// One side of the window: tabs, path bar, optional folder tree, file list.
class Panel {
public:
    std::function<void()> onFocus, onChange;
    std::function<void(const std::wstring& inner)> onArchiveFile;  // Enter on a file inside an archive
    std::function<void(const std::wstring& path)> onRemoteFile;    // Enter on a file on a server
    std::function<void(const core::CommandLine&)> onRun;            // a command typed into the path bar
    std::function<void()> onServers, onDisconnect;  // chosen in the menu of the drives
    std::function<void()> onClose;  // of the panel itself
    std::function<void()> onFavourites;  // g.favs changed
    std::function<void(const Names& files, const std::wstring& dest, bool move, std::shared_ptr<void> keep)> onDrop;

    void Create(HWND parent);
    HWND hwnd() const { return hwnd_; }
    FileList& list() { return list_; }

    void LoadSettings(const core::Settings& s, const std::string& prefix, const std::wstring& startPath);
    void SaveSettings(core::Settings& s, const std::string& prefix) const;

    enum class Hist { Push, Back, Forward, None };
    void Go(const std::wstring& path, const std::wstring& focusName = L"", Hist h = Hist::Push);
    void GoUp();
    void GoRoot();
    void Back();
    void Forward();
    void Refresh(const std::wstring& focusName = L"", bool made = false);  // keeps marks and position; made: focusName is new, see FileList::SetItems
    void Reload();  // as the user asked for it: connects again as well
    // A folder on a server is read only when the user opens it, never by itself at the start of the program.
    bool remote() const { return core::IsRemote(path()); }
    bool place() const { return core::IsPlace(path()); }  // a list of computers, shared folders, drives or favorites: nothing can be changed
    bool parked() const { return tab().parked; }  // it was not read, or the connection is gone
    void Disconnected(const std::wstring& base);  // the user wants no more connection to that server
    bool CanBack() const { return !tab().back.empty(); }
    bool CanForward() const { return !tab().fwd.empty(); }
    bool CanUp() const;
    const std::wstring& path() const { return tab().path; }
    // Inside an archive, path() continues into it: "C:\\a.zip\\folder".
    bool inArchive() const { return !archive_.empty(); }
    const std::wstring& archive() const { return archive_; }
    bool fixedArchive() const { return inArchive() && !core::IsZipName(archive_); }  // one that can only be read
    std::wstring Inner(const std::wstring& name) const { return core::JoinPath(inner_, name); }

    const core::GitInfo& git() const { return git_; }
    void StartGit();  // also after g.git changes

    void NewTab();
    void CloseTab(int i);
    void CloseOtherTabs(int i);
    void OpenInTab(int item, bool show);  // a folder or an archive of the list
    void AddTab(const std::wstring& path, bool show, const std::wstring* fav = nullptr);  // fav: null for that of the open tab
    void GoFavourite(const std::wstring& path);
    void SyncTree();  // also after g.favTree changes
    void NextTab(int step);
    void ShowTab(int i) { if (i >= 0 && i < (int)tabs_.size()) SwitchTab(i); }
    int activeTab() const { return tab_; }
    int tabCount() const { return (int)tabs_.size(); }

    void ToggleSidebar();
    void RefreshTree(const std::vector<std::wstring>& changedDirs);
    void SyncDrives();  // the sidebar shows the drives there are now; does nothing if they are the same
    void EditPath();
    void DriveMenu();
    void FavouritesMenu(const RECT* button = nullptr);  // of the main window, to open below; else at the top of the panel
    void RecentMenu(const RECT* button = nullptr);
    void MeasureFolders(const std::vector<std::wstring>& names);  // sizes appear in the list as they are found
    void MeasureAllFolders();
    void ToggleFavourite(const std::wstring& path);
    void FavouritesChanged();
    void OpenFilter();
    void CloseFilter();
    void OpenItem(int i);
    void SortByColumn(core::SortBy by);
    void ToggleThumbs();  // of the open tab
    bool thumbs() const { return tab().thumb != 0; }
    void SetActive(bool a);
    void SetQuad(bool on);  // one of three or four: it has a button to close it
    void SetShown(bool on);  // hidden, it does not follow the changes on the disk; shown again, it catches up
    void LanguageChanged();  // the window is drawn anew afterwards
    void Restyle();  // theme, fonts, density, or DPI changed

    bool draggingFav() const { return dragFav_ >= 0; }

    int Edge() const { return quad_ || Classic() ? std::max(2, S(2)) : 1; }  // width of the border

private:
    struct Visit {
        std::wstring path;
        FileList::View view;
    };
    struct Tab {
        std::wstring path, focus;
        std::vector<Visit> back, fwd;
        core::SortSpec sort;
        int thumb = 0;  // size of the thumbnails, 0: a list
        int icon = -1;
        std::wstring iconOf;  // the path that the icon was asked for
        bool parked = false;
        std::wstring fav;  // the favorite it was opened from. The sidebar stays on that while the tab is in it.
    };
    struct Node {
        unsigned id;
        std::wstring path;
        bool loaded = false, loading = false;
    };
    struct Loaded;
    struct TreeLoaded;
    struct GitDone;
    struct Measured;
    struct TabIcon;

    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK TreeProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    static LRESULT CALLBACK FilterProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    static LRESULT CALLBACK EditProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    LRESULT Handle(UINT, WPARAM, LPARAM);
    LRESULT Notify(NMHDR* n);
    void Paint();
    void Layout();
    void LayoutCrumbs();
    void StartLoad(const std::wstring& path, const std::wstring& focus, Hist h, bool refresh);
    void OnLoaded(std::unique_ptr<Loaded> r);
    void NoComputers();       // says why the list of computers is empty
    void OpenTab();           // reads the folder of the tab that has become the open one
    void Park(const std::wstring& why);
    void Restore(const std::wstring& why);
    void CancelLoad();        // of a folder on a server
    static bool Watched(const std::wstring& path);  // a folder of this computer that can be asked about without delay
    void SwitchTab(int i);
    void LayoutTabs(int width);
    void PaintTabs(HDC dc, int width);
    int TabAt(POINT p) const;  // -1: none
    RECT CloseRect(int i) const;  // empty when the tab has no room for it
    void DragTab(int x);
    void TabMenu(int i);
    void AskTabIcons();
    void AskIcons(Names paths);
    void ZoomThumbs(int step);
    void SetThumbs(int size);
    void Tips();
    void Leave();  // another tab is being opened: its path must never meet the old list
    void EndEdit(bool go);
    void GoOrRun(const std::wstring& typed);
    void Complete(bool back);  // Tab in the path bar
    void MeasureNext();
    void StopMeasuring();
    Tab& tab() { return tabs_[tab_]; }
    const Tab& tab() const { return tabs_[tab_]; }
    int TabsH() const { return Margin(5, 2) + BarSize(28); }
    int Pad() const { return Margin(5, 3, 2); }  // above and below the buttons under the tabs
    int HeadH() const { return TabsH() + Pad() + BarSize(28) + Pad(); }

    void FillTree();
    void FillFavourites(HTREEITEM fav);
    void TreeMenu();
    void StartFavDrag(HTREEITEM h);  // a favorite is dragged to another place among them
    void MoveFavDrag(POINT p);
    void DropFav(POINT p);
    void EndFavDrag();
    void Watch();
    HTREEITEM NetworkNode() const;
    HTREEITEM AddNode(HTREEITEM parent, const std::wstring& label, const std::wstring& path, int icon, bool kids,
                      HTREEITEM after = TVI_LAST);
    Node* NodeOf(HTREEITEM h);
    void LoadNode(HTREEITEM h, bool expand);
    void OnTreeLoaded(std::unique_ptr<TreeLoaded> r);
    void MergeNode(HTREEITEM h, const core::ListResult& r);

    HWND hwnd_ = nullptr, tree_ = nullptr, edit_ = nullptr, filter_ = nullptr;
    struct Completing {  // the names that Tab goes through, while the text is the one it left
        std::wstring head, dir, tail, text;
        std::vector<std::wstring> names;
        size_t at = 0;
        DWORD caret = 0;
    } completing_;
    int dragFav_ = -1, dragSlot_ = -1;  // the favorite being dragged, and the gap it would go into; -1: none
    UINT treeDpi_ = 0;  // the one that the font and the indent of the tree are for
    DropTarget listDrop_, treeDrop_;
    ULONG watch_ = 0;
    std::wstring wanted_;   // where the cursor goes once the folder has been read again
    bool made_ = false;     // that is new
    core::Settle settle_;  // when to read the folder again after changes
    std::wstring archive_, inner_;
    RECT filterRc_{};
    FileList list_;
    ButtonRow btns_;
    std::vector<Tab> tabs_ = std::vector<Tab>(1);
    int tab_ = 0;
    bool quad_ = false, shown_ = true;
    bool active_ = false, sidebar_ = false, sizing_ = false, syncing_ = false, navigating_ = false, remoteLoad_ = false;
    int sideW_ = 200;  // in 96-DPI pixels
    std::vector<std::pair<core::Crumb, RECT>> crumbs_;
    std::vector<RECT> tabRects_;
    int hotTab_ = -1;
    bool hotClose_ = false, dragTab_ = false;
    bool elided_ = false;

    std::shared_ptr<std::atomic<bool>> cancel_, gitCancel_;
    core::GitInfo git_;
    unsigned gitGen_ = 0;
    std::vector<std::wstring> toMeasure_;  // the first one is being counted
    std::shared_ptr<core::UsageProgress> measuring_;
    unsigned measureGen_ = 0;
    unsigned gen_ = 0, nextNode_ = 0;
    std::unordered_map<unsigned, HTREEITEM> nodes_;
    std::map<std::wstring, int> ownIcons_;  // by path
};

}  // namespace ui
