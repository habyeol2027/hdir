#include "ui/quick_menu.h"

#include <shlobj.h>

#include <algorithm>
#include <cstring>
#include <map>

#include "core/i18n.h"
#include "core/path_util.h"
#include "ui/app.h"
#include "ui/shell.h"
#include "ui/toolbar.h"
#include "ui/widgets.h"

namespace ui {
using namespace core;

// app: what the Start menu knows it by where it is an app of the store. The file in System32 then only starts that
// one, with an old icon or none, and for some there is no such file.
static const struct { Msg name; const wchar_t *file, *app; } kBuiltIn[] = {
    {Mark(L"Notepad"), L"notepad.exe", L"Microsoft.WindowsNotepad_8wekyb3d8bbwe!App"},
    {Mark(L"Calculator"), L"calc.exe", L"Microsoft.WindowsCalculator_8wekyb3d8bbwe!App"},
    {Mark(L"Paint"), L"mspaint.exe", L"Microsoft.Paint_8wekyb3d8bbwe!App"},
    {Mark(L"Control Panel"), L"control.exe", L""},
    {Mark(L"Device Manager"), L"devmgmt.msc", L""},
    {Mark(L"Task Manager"), L"Taskmgr.exe", L""},
};
constexpr size_t kTools = 3;  // from here on the tools of Windows, below a line

// With its full path, so that a file of that name in the open folder is never run instead.
static std::wstring FileOf(const wchar_t* file) {
    wchar_t dir[MAX_PATH] = L"";
    GetSystemDirectoryW(dir, MAX_PATH);
    std::wstring path = JoinPath(dir, file);
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return path;
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, dir))) return path;
    return JoinPath(dir, std::wstring(L"Microsoft\\WindowsApps\\") + file);
}

static HBITMAP Picture(int icon) {
    int w = 16, h = 16;
    if (!g.icons || icon < 0) return nullptr;
    ImageList_GetIconSize(g.icons, &w, &h);
    HICON ic = ImageList_GetIcon(g.icons, icon, ILD_TRANSPARENT);
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    void* bits = nullptr;
    HBITMAP b = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (b && ic) {
        memset(bits, 0, (size_t)w * h * 4);
        HDC dc = CreateCompatibleDC(nullptr);
        HGDIOBJ old = SelectObject(dc, b);
        DrawIconEx(dc, 0, 0, ic, w, h, 0, nullptr, DI_NORMAL);  // on clear ground this gives premultiplied alpha
        SelectObject(dc, old);
        DeleteDC(dc);
    }
    if (ic) DestroyIcon(ic);
    return b;
}

static int IconOfFile(const std::wstring& path) {
    static std::map<std::wstring, int> known;
    auto [it, fresh] = known.emplace(path, 0);
    if (!fresh) return it->second;
    // Away from this computer, only by the kind of file: asking a server that is gone would take long.
    bool here = path.size() > 2 && path[1] == L':' && GetDriveTypeW((path.substr(0, 2) + L"\\").c_str()) == DRIVE_FIXED;
    SHFILEINFOW fi{};
    if (here && SHGetFileInfoW(path.c_str(), 0, &fi, sizeof fi, SHGFI_SYSICONINDEX | SHGFI_SMALLICON)) return it->second = fi.iIcon;
    Entry e;
    e.name = LeafName(path);
    return it->second = IconFor(e);
}

static int IconOfApp(const std::wstring& app, const std::wstring& path) {
    static std::map<std::wstring, int> known;
    if (app.empty()) return IconOfFile(path);
    auto [it, fresh] = known.emplace(app, -1);
    if (!fresh) return it->second;
    PIDLIST_ABSOLUTE id = nullptr;
    SHFILEINFOW fi{};
    if (SUCCEEDED(SHParseDisplayName((L"shell:AppsFolder\\" + app).c_str(), nullptr, &id, 0, nullptr)) && id) {
        bool ok = SHGetFileInfoW((LPCWSTR)id, 0, &fi, sizeof fi, SHGFI_PIDL | SHGFI_SYSICONINDEX | SHGFI_SMALLICON) != 0;
        CoTaskMemFree(id);
        if (ok) return it->second = fi.iIcon;
    }
    return it->second = IconOfFile(path);
}

static std::wstring NameOf(const ToolItem& t) {
    std::wstring s = LeafName(t.target);
    size_t dot = s.rfind(L'.');
    return dot != std::wstring::npos && dot > 0 ? s.substr(0, dot) : s;
}

static std::wstring Escaped(std::wstring s) {
    for (size_t i = 0; (i = s.find(L'&', i)) != std::wstring::npos; i += 2) s.insert(i, 1, L'&');
    return s;
}

bool QuickMenu(HWND owner, POINT corner, ToolItems& own, const std::function<void(const ToolItem&)>& open) {
    enum { ADD = 1, BUILTIN = 100, OWN = 200, REMOVE = 300 };
    std::vector<HBITMAP> pictures;
    HMENU m = CreatePopupMenu(), away = CreatePopupMenu();
    auto add = [&](HMENU to, size_t id, const std::wstring& s, int icon) {
        MENUITEMINFOW i{};
        i.cbSize = sizeof i;
        i.fMask = MIIM_ID | MIIM_STRING | MIIM_BITMAP;
        i.wID = (UINT)id;
        i.dwTypeData = const_cast<wchar_t*>(s.c_str());
        i.hbmpItem = Picture(icon);
        if (i.hbmpItem) pictures.push_back(i.hbmpItem);
        InsertMenuItemW(to, GetMenuItemCount(to), TRUE, &i);
    };
    for (size_t i = 0; i < std::size(kBuiltIn); ++i) {
        if (i == kTools) AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        add(m, BUILTIN + i, Tr(kBuiltIn[i].name), IconOfApp(kBuiltIn[i].app, FileOf(kBuiltIn[i].file)));
    }
    if (!own.empty()) AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    for (size_t i = 0; i < own.size(); ++i) {
        add(m, OWN + i, Escaped(NameOf(own[i])), IconOfFile(own[i].target));
        add(away, REMOVE + i, Escaped(NameOf(own[i])), IconOfFile(own[i].target));
    }
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (own.size() < kMaxQuick ? 0 : MF_GRAYED), ADD, (std::wstring(Tr(L"Add a program")) + L"…").c_str());
    if (own.empty()) DestroyMenu(away);
    else AppendMenuW(m, MF_POPUP, (UINT_PTR)away, Tr(L"Remove from the quick menu"));
    size_t id = (size_t)TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTALIGN | TPM_BOTTOMALIGN, corner.x, corner.y, 0, owner, nullptr);
    DestroyMenu(m);
    for (HBITMAP b : pictures) DeleteObject(b);

    if (id >= REMOVE) {
        auto at = own.begin() + (ptrdiff_t)(id - REMOVE);
        ShowStatus(Tr(L"Removed from the quick menu: {0}", NameOf(*at)));
        own.erase(at);
        return true;
    }
    ToolItem t;
    t.kind = ToolItem::Program;
    if (id >= OWN) {
        open(own[id - OWN]);
    } else if (id >= BUILTIN) {
        t.target = FileOf(kBuiltIn[id - BUILTIN].file);
        open(t);
    } else if (id == ADD) {
        t.target = ChooseProgram(owner, Tr(L"Choose a program for the quick menu"));
        if (t.target.empty()) return false;
        ShowStatus(Tr(L"Added to the quick menu: {0}", NameOf(t)));
        if (std::any_of(own.begin(), own.end(), [&](auto& o) { return SamePath(o.target, t.target); })) return false;
        own.push_back(std::move(t));
        return true;
    }
    return false;
}

}  // namespace ui
