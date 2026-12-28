#include "ui/shell.h"

#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>

#include "core/i18n.h"
#include "core/file_ops.h"
#include "core/path_util.h"
#include "core/terminal.h"
#include "core/zip.h"
#include "ui/app.h"

namespace ui {
using namespace core;

namespace {

template <class T>
struct Com {
    T* p = nullptr;
    Com() = default;
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    ~Com() { if (p) p->Release(); }
    T* operator->() const { return p; }
    void** out() { return (void**)&p; }
};

HRESULT BindFolder(const std::wstring& dir, IShellFolder** f) {
    PIDLIST_ABSOLUTE id = nullptr;
    HRESULT hr = SHParseDisplayName(dir.c_str(), nullptr, &id, 0, nullptr);
    if (SUCCEEDED(hr)) hr = SHBindToObject(nullptr, id, nullptr, IID_IShellFolder, (void**)f);
    CoTaskMemFree(id);
    return hr;
}

HRESULT GetItems(HWND hwnd, const std::wstring& dir, const Names& names, REFIID iid, void** out) {
    Com<IShellFolder> f;
    HRESULT hr = BindFolder(dir, &f.p);
    std::vector<PIDLIST_RELATIVE> ids;
    for (size_t i = 0; SUCCEEDED(hr) && i < names.size(); ++i) {
        PIDLIST_RELATIVE id = nullptr;
        hr = f->ParseDisplayName(hwnd, nullptr, const_cast<PWSTR>(names[i].c_str()), nullptr, &id, nullptr);
        if (SUCCEEDED(hr)) ids.push_back(id);
    }
    if (SUCCEEDED(hr)) hr = f->GetUIObjectOf(hwnd, (UINT)ids.size(), (PCUITEMID_CHILD_ARRAY)ids.data(), iid, nullptr, out);
    for (auto id : ids) CoTaskMemFree(id);
    return hr;
}

constexpr ULONG_PTR OUR_MENU = 0x48446972;

// Shell extensions draw and fill their submenus through these messages.
LRESULT CALLBACK MenuProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
    auto* cm = (IContextMenu*)data;
    MENUINFO i{};
    i.cbSize = sizeof i;
    i.fMask = MIM_MENUDATA;
    if (m == WM_INITMENUPOPUP && GetMenuInfo((HMENU)w, &i) && i.dwMenuData == OUR_MENU)
        return 0;  // an extension might take it for its own and fill it
    if (m == WM_INITMENUPOPUP || m == WM_DRAWITEM || m == WM_MEASUREITEM || m == WM_MENUCHAR) {
        Com<IContextMenu3> c3;
        Com<IContextMenu2> c2;
        LRESULT r = 0;
        if (SUCCEEDED(cm->QueryInterface(IID_IContextMenu3, c3.out()))) {
            if (SUCCEEDED(c3->HandleMenuMsg2(m, w, l, &r))) return r;
        } else if (m != WM_MENUCHAR && SUCCEEDED(cm->QueryInterface(IID_IContextMenu2, c2.out()))) {
            if (SUCCEEDED(c2->HandleMenuMsg(m, w, l))) return m == WM_INITMENUPOPUP ? 0 : TRUE;
        }
    }
    return DefSubclassProc(h, m, w, l);
}

std::wstring VerbOf(IContextMenu* cm, UINT id) {
    wchar_t v[128] = L"";
    if (FAILED(cm->GetCommandString(id, GCS_VERBW, nullptr, (LPSTR)v, 128))) return L"";
    return v;
}

constexpr UINT FIRST = 1, LAST = 0x6FFF, OWN_PASTE = 0x7001, OWN_NEW = 0x7002, OWN_REFRESH = 0x7003, OWN_FILE = 0x7004, OWN_TAB = 0x7005, OWN_ITEMS = 0x7100;

UINT Track(HWND hwnd, IContextMenu* cm, HMENU menu, POINT p) {
    SetWindowSubclass(hwnd, MenuProc, 77, (DWORD_PTR)cm);
    UINT id = (UINT)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, hwnd, nullptr);
    RemoveWindowSubclass(hwnd, MenuProc, 77);
    return id;
}

void Invoke(HWND hwnd, IContextMenu* cm, UINT id, const std::wstring& dir, POINT p) {
    CMINVOKECOMMANDINFOEX c{};
    c.cbSize = sizeof c;
    c.fMask = CMIC_MASK_UNICODE | CMIC_MASK_PTINVOKE | (GetKeyState(VK_CONTROL) < 0 ? CMIC_MASK_CONTROL_DOWN : 0) |
              (GetKeyState(VK_SHIFT) < 0 ? CMIC_MASK_SHIFT_DOWN : 0);
    c.hwnd = GetAncestor(hwnd, GA_ROOT);
    c.lpVerb = MAKEINTRESOURCEA(id);
    c.lpVerbW = MAKEINTRESOURCEW(id);
    c.lpDirectoryW = dir.c_str();
    c.nShow = SW_SHOWNORMAL;
    c.ptInvoke = p;
    HRESULT hr = cm->InvokeCommand((CMINVOKECOMMANDINFO*)&c);
    if (FAILED(hr) && hr != HRESULT_FROM_WIN32(ERROR_CANCELLED)) ShowError(Tr(L"The command could not be run."));
}

CLIPFORMAT PreferredEffect() {
    static CLIPFORMAT f = (CLIPFORMAT)RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
    return f;
}

Names FilesOf(IDataObject* d) {
    Names v;
    FORMATETC f{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM s{};
    if (!d || FAILED(d->GetData(&f, &s))) return v;
    HDROP h = (HDROP)s.hGlobal;
    UINT n = DragQueryFileW(h, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < n; ++i) {
        std::wstring p(DragQueryFileW(h, i, nullptr, 0), L'\0');
        DragQueryFileW(h, i, p.data(), (UINT)p.size() + 1);
        if (!p.empty()) v.push_back(KnownPath(p));
    }
    ReleaseStgMedium(&s);
    return v;
}

// ---- Files that are not on a disk yet, such as the attachments of a mail ----

FORMATETC Format(const wchar_t* name, LONG index = -1, DWORD medium = TYMED_HGLOBAL) {
    return {(CLIPFORMAT)RegisterClipboardFormatW(name), nullptr, DVASPECT_CONTENT, index, medium};
}

// Browsers name files (CF_HDROP) that they only fetch once they are dropped.
bool HasContents(IDataObject* d) {
    FORMATETC list = Format(CFSTR_FILEDESCRIPTORW), files{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    return d && (d->QueryGetData(&list) == S_OK || d->QueryGetData(&files) == S_OK);
}

// The other program chooses the names, so nothing in them may lead out of the folder or to a stream or a device.
std::wstring SafeName(std::wstring n) {
    for (wchar_t& c : n) if (c < 32 || wcschr(L"\\/:*?\"<>|", c)) c = L'_';
    if (n.size() > 200) {
        size_t dot = n.rfind(L'.');
        std::wstring ext = dot != std::wstring::npos && n.size() - dot <= 20 ? n.substr(dot) : L"";
        n = n.substr(0, 200 - ext.size()) + ext;
    }
    while (!n.empty() && (n.back() == L' ' || n.back() == L'.')) n.pop_back();
    return CheckName(n).empty() ? n : L"_" + n;
}

bool WriteAll(HANDLE f, const void* p, size_t n) {
    for (DWORD w = 0; n; p = (const char*)p + w, n -= w)
        if (!WriteFile(f, p, (DWORD)std::min<size_t>(n, 1 << 20), &w, nullptr) || !w) return false;
    return true;
}

bool SaveContents(IDataObject* d, LONG index, const FILEDESCRIPTORW& fd, const std::wstring& path) {
    STGMEDIUM s{};
    FORMATETC any = Format(CFSTR_FILECONTENTS, index, TYMED_ISTREAM | TYMED_HGLOBAL | TYMED_ISTORAGE);
    HRESULT hr = d->GetData(&any, &s);
    for (DWORD medium : {TYMED_ISTREAM, TYMED_HGLOBAL, TYMED_ISTORAGE}) {  // some programs want to be asked for one
        if (SUCCEEDED(hr)) break;
        FORMATETC one = Format(CFSTR_FILECONTENTS, index, medium);
        hr = d->GetData(&one, &s);
    }
    if (FAILED(hr)) return false;
    bool ok = false;
    if (s.tymed == TYMED_ISTORAGE && s.pstg) {  // a whole mail
        Com<IStorage> to;
        ok = SUCCEEDED(StgCreateDocfile(path.c_str(), STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, &to.p)) &&
             SUCCEEDED(s.pstg->CopyTo(0, nullptr, nullptr, to.p)) && SUCCEEDED(to->Commit(STGC_DEFAULT));
    } else {
        HANDLE f = CreateFileW(ToApiPath(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            if (s.tymed == TYMED_ISTREAM && s.pstm) {
                s.pstm->Seek({}, STREAM_SEEK_SET, nullptr);
                std::vector<char> b(256 << 10);
                for (;;) {
                    ULONG n = 0;
                    hr = s.pstm->Read(b.data(), (ULONG)b.size(), &n);
                    if (FAILED(hr) || !n) { ok = SUCCEEDED(hr); break; }
                    if (!WriteAll(f, b.data(), n)) break;
                }
            } else if (s.tymed == TYMED_HGLOBAL && s.hGlobal) {
                size_t n = GlobalSize(s.hGlobal);  // may be rounded up
                if (fd.dwFlags & FD_FILESIZE) n = std::min<unsigned long long>(n, (unsigned long long)fd.nFileSizeHigh << 32 | fd.nFileSizeLow);
                const void* p = GlobalLock(s.hGlobal);
                ok = (p || !n) && WriteAll(f, p, n);
                if (p) GlobalUnlock(s.hGlobal);
            }
            if (ok && (fd.dwFlags & FD_WRITESTIME)) SetFileTime(f, nullptr, nullptr, &fd.ftLastWriteTime);
            CloseHandle(f);
        }
    }
    ReleaseStgMedium(&s);
    return ok;
}

void RemoveFolder(const std::wstring& dir) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(ToApiPath(dir + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::wstring n = fd.cFileName, p = dir + L"\\" + n;
            if (n == L"." || n == L"..") continue;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) RemoveFolder(p);
            else DeleteFileW(ToApiPath(p).c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(ToApiPath(dir).c_str());
}

// In the folder of MainWindow::NewTemp, so that what a crash leaves behind is removed as well.
bool MakeFolderForDrop(std::wstring& dir, std::shared_ptr<void>& keep) {
    static int count = 0;
    wchar_t t[MAX_PATH + 1] = L"";
    GetTempPathW(MAX_PATH, t);
    const std::wstring base = NormalizePath(t) + L"\\HDir_zip_" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(base.c_str(), nullptr);
    dir = base + L"\\drop" + std::to_wstring(++count);
    if (!CreateDirectoryW(dir.c_str(), nullptr)) return false;
    keep = std::shared_ptr<std::wstring>(new std::wstring(dir), [base](std::wstring* dir) {
        RemoveFolder(*dir);
        delete dir;
        RemoveDirectoryW(base.c_str());  // stays while something else is in it
    });
    return true;
}

// All of them or none; failed is the name of the one that could not be had.
Names SaveAll(IDataObject* d, std::shared_ptr<void>& keep, std::wstring& failed) {
    Names top;
    STGMEDIUM s{};
    FORMATETC f = Format(CFSTR_FILEDESCRIPTORW);
    if (FAILED(d->GetData(&f, &s))) return top;
    std::vector<FILEDESCRIPTORW> list;
    if (auto* g = (FILEGROUPDESCRIPTORW*)GlobalLock(s.hGlobal)) {
        size_t size = GlobalSize(s.hGlobal), head = offsetof(FILEGROUPDESCRIPTORW, fgd);
        if (size >= head) list.assign(g->fgd, g->fgd + std::min<size_t>(g->cItems, (size - head) / sizeof(FILEDESCRIPTORW)));
        GlobalUnlock(s.hGlobal);
    }
    ReleaseStgMedium(&s);
    DWORD zone = 0;  // whether the files came from the internet, if the other program tells
    f = Format(L"ZoneIdentifier");
    if (SUCCEEDED(d->GetData(&f, &s))) {
        if (auto* z = (DWORD*)GlobalLock(s.hGlobal)) {
            if (GlobalSize(s.hGlobal) >= sizeof *z) zone = *z;
            GlobalUnlock(s.hGlobal);
        }
        ReleaseStgMedium(&s);
    }
    std::wstring dir;
    if (list.empty() || !MakeFolderForDrop(dir, keep)) return top;
    for (size_t i = 0; i < list.size(); ++i) {
        FILEDESCRIPTORW& fd = list[i];
        std::wstring name(fd.cFileName, wcsnlen(fd.cFileName, MAX_PATH)), path = dir, part;
        Names parts;  // a folder comes with paths below it
        for (wchar_t c : name + L"\\") {
            if (c != L'\\' && c != L'/') { part += c; continue; }
            if (!part.empty() && part != L"." && part != L"..") parts.push_back(SafeName(part));
            part.clear();
        }
        if (parts.empty()) parts.push_back(L"_");
        const bool folder = (fd.dwFlags & FD_ATTRIBUTES) && (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
        for (size_t k = 0; k + !folder < parts.size(); ++k) CreateDirectoryW(ToApiPath(path += L"\\" + parts[k]).c_str(), nullptr);
        if (!folder) {
            const std::wstring& n = parts.back();
            const size_t dot = std::min(n.rfind(L'.'), n.size());
            std::wstring to = path + L"\\" + n;  // a mail can hold several files of one name
            for (int k = 2; GetFileAttributesW(ToApiPath(to).c_str()) != INVALID_FILE_ATTRIBUTES; ++k)
                to = path + L"\\" + n.substr(0, dot) + L" (" + std::to_wstring(k) + L")" + n.substr(dot);
            if (!SaveContents(d, (LONG)i, fd, to)) { failed = name; return {}; }
            if (zone >= 3 && zone <= 4) {
                HANDLE z = CreateFileW((ToApiPath(to) + L":Zone.Identifier").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
                if (z != INVALID_HANDLE_VALUE) {
                    std::string text = "[ZoneTransfer]\r\nZoneId=" + std::to_string(zone) + "\r\n";
                    WriteAll(z, text.data(), text.size());
                    CloseHandle(z);
                }
            }
            path = to;
        }
        std::wstring first = path.substr(0, path.find(L'\\', dir.size() + 1));
        if (std::none_of(top.begin(), top.end(), [&](auto& t) { return SamePath(t, first); })) top.push_back(first);
    }
    return top;
}

}  // namespace

void AddItems(HMENU menu, int at, const std::vector<OwnItem>& items, int firstId) {
    for (auto& i : items) {
        if (i.sub.empty()) {
            InsertMenuW(menu, at, MF_BYPOSITION | MF_STRING, (UINT_PTR)(firstId + i.id), i.text.c_str());
            if (i.checked) CheckMenuRadioItem(menu, at, at, at, MF_BYPOSITION);
        } else {
            HMENU sub = CreatePopupMenu();
            MENUINFO mi{};
            mi.cbSize = sizeof mi;
            mi.fMask = MIM_MENUDATA;
            mi.dwMenuData = OUR_MENU;
            SetMenuInfo(sub, &mi);
            AddItems(sub, 0, i.sub, firstId);
            InsertMenuW(menu, at, MF_BYPOSITION | MF_POPUP, (UINT_PTR)sub, i.text.c_str());
        }
        ++at;
    }
}

MenuResult ShowItemMenu(HWND hwnd, const std::wstring& dir, const Names& names, POINT p, const std::vector<OwnItem>& own, int& chosen) {
    Com<IContextMenu> cm;
    if (FAILED(GetItems(hwnd, dir, names, IID_IContextMenu, cm.out()))) {
        ShowError(Tr(L"The menu cannot be opened."));
        return MenuResult::None;
    }
    HMENU menu = CreatePopupMenu();
    UINT flags = CMF_NORMAL | CMF_CANRENAME | CMF_EXPLORE | (GetKeyState(VK_SHIFT) < 0 ? CMF_EXTENDEDVERBS : 0);
    MenuResult r = MenuResult::None;
    if (SUCCEEDED(cm->QueryContextMenu(menu, 0, FIRST, LAST, flags))) {
        DWORD attr = names.size() == 1 ? GetFileAttributesW(JoinPath(dir, names[0]).c_str()) : INVALID_FILE_ATTRIBUTES;
        bool folder = attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
        // Windows has such a command only for its own windows.
        if (folder) InsertMenuW(menu, 1, MF_BYPOSITION | MF_STRING, OWN_TAB, Keyed(Tr(L"Open in a new tab"), L"Ctrl+Enter").c_str());
        // Ours go below the shell's "Copy", which is near the end.
        int at = GetMenuItemCount(menu);
        for (int i = at - 1; i >= 0; --i) {
            UINT m = GetMenuItemID(menu, i);
            if (m >= FIRST && m <= LAST && !_wcsicmp(VerbOf(cm.p, m - FIRST).c_str(), L"copy")) { at = i + 1; break; }
        }
        AddItems(menu, at, own, OWN_ITEMS);
        UINT id = Track(hwnd, cm.p, menu, p);
        if (id >= OWN_ITEMS) { r = MenuResult::Own; chosen = (int)(id - OWN_ITEMS); }
        else if (id == OWN_TAB) r = MenuResult::OpenTab;
        else if (id) {
            std::wstring v = VerbOf(cm.p, id - FIRST);
            if (!_wcsicmp(v.c_str(), L"delete")) r = MenuResult::Delete;
            else if (!_wcsicmp(v.c_str(), L"rename")) r = MenuResult::Rename;
            else if (!_wcsicmp(v.c_str(), L"open") && folder) r = MenuResult::Open;
            else Invoke(hwnd, cm.p, id - FIRST, dir, p);
        }
    }
    DestroyMenu(menu);
    return r;
}

MenuResult ShowFolderMenu(HWND hwnd, const std::wstring& dir, POINT p, const std::vector<OwnItem>& own, int& chosen) {
    Com<IShellFolder> f;
    Com<IContextMenu> cm;
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | (ClipboardHasFiles() ? 0 : MF_GRAYED), OWN_PASTE, Keyed(Tr(L"Paste"), L"Ctrl+V").c_str());
    AppendMenuW(menu, MF_STRING, OWN_NEW, Keyed(Tr(L"New folder"), L"F7").c_str());
    AppendMenuW(menu, MF_STRING, OWN_FILE, Keyed(Tr(L"New file"), L"Ctrl+N").c_str());
    AppendMenuW(menu, MF_STRING, OWN_REFRESH, Keyed(Tr(L"Refresh"), L"F5").c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AddItems(menu, GetMenuItemCount(menu), own, OWN_ITEMS);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    const int ours = GetMenuItemCount(menu);
    UINT id = 0;
    if (SUCCEEDED(BindFolder(dir, &f.p)) && SUCCEEDED(f->CreateViewObject(hwnd, IID_IContextMenu, cm.out())) &&
        SUCCEEDED(cm->QueryContextMenu(menu, ours, FIRST, LAST, CMF_NORMAL))) {
        // Ours replaces the shell's paste, which would bypass undo.
        for (int i = GetMenuItemCount(menu) - 1; i >= ours; --i) {
            UINT m = GetMenuItemID(menu, i);
            if (m < FIRST || m > LAST) continue;
            std::wstring v = VerbOf(cm.p, m - FIRST);
            if (!_wcsicmp(v.c_str(), L"paste") || !_wcsicmp(v.c_str(), L"pastelink") || !_wcsicmp(v.c_str(), L"undo") ||
                !_wcsicmp(v.c_str(), L"redo"))
                DeleteMenu(menu, i, MF_BYPOSITION);
        }
        id = Track(hwnd, cm.p, menu, p);
        if (id >= FIRST && id <= LAST) Invoke(hwnd, cm.p, id - FIRST, dir, p);
    } else {
        id = (UINT)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, hwnd, nullptr);
    }
    DestroyMenu(menu);
    if (id >= OWN_ITEMS) { chosen = (int)(id - OWN_ITEMS); return MenuResult::Own; }
    return id == OWN_PASTE ? MenuResult::Paste : id == OWN_NEW ? MenuResult::NewFolder : id == OWN_FILE ? MenuResult::NewFile
           : id == OWN_REFRESH ? MenuResult::Refresh : MenuResult::None;
}

static bool RunVerb(HWND hwnd, const std::wstring& dir, const Names& names, const char* verb) {
    Com<IContextMenu> cm;
    if (FAILED(GetItems(hwnd, dir, names, IID_IContextMenu, cm.out()))) return false;
    HMENU menu = CreatePopupMenu();  // some handlers only work after QueryContextMenu
    cm->QueryContextMenu(menu, 0, FIRST, LAST, CMF_NORMAL);
    CMINVOKECOMMANDINFO c{};
    c.cbSize = sizeof c;
    c.hwnd = hwnd;
    c.lpVerb = verb;
    c.nShow = SW_SHOWNORMAL;
    HRESULT hr = cm->InvokeCommand(&c);
    DestroyMenu(menu);
    return SUCCEEDED(hr);
}

bool CopyToClipboard(HWND hwnd, const std::wstring& dir, const Names& names, bool cut) { return RunVerb(hwnd, dir, names, cut ? "cut" : "copy"); }

bool CopyFiles(HWND hwnd, const Names& paths) {
    if (paths.empty() || !OpenClipboard(hwnd)) return false;
    auto put = [](UINT format, const void* head, size_t headSize, const void* body, size_t bodySize) {
        HGLOBAL m = GlobalAlloc(GMEM_MOVEABLE, headSize + bodySize);
        if (!m) return false;
        char* p = (char*)GlobalLock(m);
        memcpy(p, head, headSize);
        if (bodySize) memcpy(p + headSize, body, bodySize);
        GlobalUnlock(m);
        if (SetClipboardData(format, m)) return true;
        GlobalFree(m);
        return false;
    };
    std::wstring list;
    for (auto& p : paths) (list += p) += L'\0';
    list += L'\0';
    DROPFILES d{};
    d.pFiles = sizeof d;
    d.fWide = TRUE;
    const DWORD effect = DROPEFFECT_COPY;
    EmptyClipboard();
    bool ok = put(CF_HDROP, &d, sizeof d, list.data(), list.size() * sizeof(wchar_t));
    put(PreferredEffect(), &effect, sizeof effect, nullptr, 0);
    CloseClipboard();
    return ok;
}

bool ShowProperties(HWND hwnd, const std::wstring& dir, const Names& names) {
    return names.empty() ? SHObjectProperties(hwnd, SHOP_FILEPATH, dir.c_str(), nullptr) : RunVerb(hwnd, dir, names, "properties");
}

bool CopyText(HWND hwnd, const std::wstring& s) {
    if (!OpenClipboard(hwnd)) return false;
    EmptyClipboard();
    bool ok = false;
    if (HGLOBAL m = GlobalAlloc(GMEM_MOVEABLE, (s.size() + 1) * sizeof(wchar_t))) {
        memcpy(GlobalLock(m), s.c_str(), (s.size() + 1) * sizeof(wchar_t));
        GlobalUnlock(m);
        ok = SetClipboardData(CF_UNICODETEXT, m) != nullptr;
        if (!ok) GlobalFree(m);
    }
    CloseClipboard();
    return ok;
}

static std::string TerminalSettings(const std::wstring& local) {
    HANDLE h = CreateFileW((local + L"\\Packages\\Microsoft.WindowsTerminal_8wekyb3d8bbwe\\LocalState\\settings.json").c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return "";
    std::string s;
    char b[4096];
    DWORD n;
    while (s.size() < (1 << 20) && ReadFile(h, b, sizeof b, &n, nullptr) && n) s.append(b, n);
    CloseHandle(h);
    return s;
}

// Full paths to the programs: a bare name could start one that lies in the folder. The folder is
// passed as the current one, see core/terminal.h.
DWORD SignIn(HWND owner, const std::wstring& place) {
    static const HMODULE dll = LoadLibraryExW(L"mpr.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    static const auto connect = dll ? (decltype(&::WNetAddConnection3W))(void*)GetProcAddress(dll, "WNetAddConnection3W") : nullptr;
    if (!connect) return ERROR_NO_NETWORK;
    std::wstring name = IsNetworkPlace(place) ? place + L"\\IPC$" : place;
    NETRESOURCEW r{};
    r.dwType = RESOURCETYPE_ANY;
    r.lpRemoteName = name.data();
    return connect(owner, &r, nullptr, nullptr, CONNECT_INTERACTIVE);
}

bool OpenTerminal(HWND hwnd, const std::wstring& dir) {
    auto run = [&](const std::wstring& exe, const std::wstring& args) {
        if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
        SHELLEXECUTEINFOW x{};
        x.cbSize = sizeof x;
        x.fMask = SEE_MASK_FLAG_NO_UI;
        x.hwnd = hwnd;
        x.lpFile = exe.c_str();
        x.lpParameters = args.c_str();
        x.lpDirectory = dir.c_str();
        x.nShow = SW_SHOWNORMAL;
        return ShellExecuteExW(&x) != 0;
    };
    wchar_t local[MAX_PATH], sys[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, local)) &&
        run(std::wstring(local) + L"\\Microsoft\\WindowsApps\\wt.exe", TerminalArguments(dir, TerminalSettings(local))))
        return true;
    return GetSystemDirectoryW(sys, MAX_PATH) && run(std::wstring(sys) + L"\\WindowsPowerShell\\v1.0\\powershell.exe", PowerShellArguments(dir));
}

bool ClipboardHasFiles() { return IsClipboardFormatAvailable(CF_HDROP) != 0; }

Names FilesFromClipboard(bool& move) {
    move = false;
    Com<IDataObject> d;
    if (FAILED(OleGetClipboard(&d.p))) return {};
    FORMATETC f{PreferredEffect(), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM s{};
    if (SUCCEEDED(d->GetData(&f, &s))) {
        if (auto* e = (DWORD*)GlobalLock(s.hGlobal)) {
            move = (*e & DROPEFFECT_MOVE) && !(*e & DROPEFFECT_COPY);
            GlobalUnlock(s.hGlobal);
        }
        ReleaseStgMedium(&s);
    }
    return FilesOf(d.p);
}

void DragFiles(HWND hwnd, const std::wstring& dir, const Names& names) {
    Com<IDataObject> d;
    if (FAILED(GetItems(hwnd, dir, names, IID_IDataObject, d.out()))) return;
    DWORD effect = 0;
    SHDoDragDrop(hwnd, d.p, nullptr, DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK, &effect);
}

// ---- Drop target ----

HRESULT DropTarget::QueryInterface(REFIID id, void** v) {
    if (id == IID_IUnknown || id == IID_IDropTarget) { *v = static_cast<IDropTarget*>(this); return S_OK; }
    *v = nullptr;
    return E_NOINTERFACE;
}

// Explorer's rule: move within a drive, copy between drives; Ctrl copies, Shift moves.
DWORD DropTarget::Effect(DWORD keys, POINTL p, DWORD allowed, std::wstring& dest) {
    if (link) {
        if (files_.empty() || !link({p.x, p.y})) return DROPEFFECT_NONE;
        return allowed & DROPEFFECT_LINK ? DROPEFFECT_LINK : allowed & DROPEFFECT_COPY;
    }
    dest = (files_.empty() && !contents_) || !where ? L"" : where({p.x, p.y});
    if (dest.empty()) return DROPEFFECT_NONE;
    if (contents_) {  // there is nothing to move
        std::wstring zip, inner;
        return SplitArchive(dest, zip, inner) && !IsZipName(zip) ? DROPEFFECT_NONE : allowed & DROPEFFECT_COPY;
    }
    bool ctrl = keys & MK_CONTROL, shift = keys & MK_SHIFT;
    const std::wstring& a = files_[0];
    bool sameDrive = a[0] == L'\\' ? a.substr(0, a.find(L'\\', 2)) == dest.substr(0, dest.find(L'\\', 2))
                                   : towupper(a[0]) == towupper(dest[0]) && dest[0] != L'\\';
    bool move = shift || (!ctrl && sameDrive);
    if (move && !(allowed & DROPEFFECT_MOVE)) move = false;
    if (IsRemote(dest)) move = false;  // the originals are never deleted after an upload
    std::wstring zip, inner;
    if (SplitArchive(dest, zip, inner)) {
        if (!IsZipName(zip)) return DROPEFFECT_NONE;
        move = false;  // a ZIP file only takes copies
    }
    // Dropping something where it already is, or on itself, does nothing.
    for (auto& f : files_)
        if ((move && SamePath(ParentPath(f), dest)) || SamePath(f, dest)) return DROPEFFECT_NONE;
    if (move) return DROPEFFECT_MOVE;
    return allowed & DROPEFFECT_COPY ? DROPEFFECT_COPY : DROPEFFECT_NONE;
}

HRESULT DropTarget::DragEnter(IDataObject* d, DWORD keys, POINTL p, DWORD* e) {
    files_ = FilesOf(d);
    contents_ = files_.empty() && HasContents(d);
    return DragOver(keys, p, e);
}
HRESULT DropTarget::DragOver(DWORD keys, POINTL p, DWORD* e) {
    std::wstring dest;
    *e = Effect(keys, p, *e, dest);
    return S_OK;
}
HRESULT DropTarget::DragLeave() {
    files_.clear();
    contents_ = false;
    if (leave) leave();
    return S_OK;
}
HRESULT DropTarget::Drop(IDataObject* d, DWORD keys, POINTL p, DWORD* e) {
    // Once dropped, a browser fetches the file as soon as it is asked for it; so only below, if it is wanted at all.
    if (!contents_) files_ = FilesOf(d);
    contents_ = contents_ || (files_.empty() && HasContents(d));
    std::wstring dest;
    DWORD effect = Effect(keys, p, *e, dest);
    Names files = std::move(files_);
    const bool contents = contents_;
    files_.clear();
    contents_ = false;
    if (leave) leave();
    if (contents) {
        *e = DROPEFFECT_NONE;
        if (effect == DROPEFFECT_NONE || !drop) return S_OK;
        HCURSOR was = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
        Com<IDataObjectAsyncCapability> async;  // some programs hand nothing over before they are told that it starts
        BOOL on = FALSE;
        d->QueryInterface(__uuidof(IDataObjectAsyncCapability), async.out());
        on = async.p && SUCCEEDED(async->GetAsyncMode(&on)) && on && SUCCEEDED(async->StartOperation(nullptr));
        std::shared_ptr<void> keep;
        std::wstring failed;
        files = SaveAll(d, keep, failed);
        if (files.empty() && failed.empty()) files = FilesOf(d);
        SetCursor(was);
        if (!files.empty()) {
            *e = DROPEFFECT_COPY;
            drop(files, dest, false, keep);
        } else {
            ShowError(Tr(L"The other program did not hand over the file.") + (failed.empty() ? std::wstring() : L" " + failed));
        }
        if (on) async->EndOperation(files.empty() ? E_FAIL : S_OK, nullptr, *e);
        return S_OK;
    }
    // "Move" is never reported back: HDir moves the files itself, and a source that is told
    // of a move would delete its originals while ours is still running.
    *e = effect == DROPEFFECT_COPY ? DROPEFFECT_COPY : DROPEFFECT_NONE;
    if (effect != DROPEFFECT_NONE && drop) drop(files, dest, effect == DROPEFFECT_MOVE, nullptr);
    return S_OK;
}

}  // namespace ui
