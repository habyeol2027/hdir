#include "core/network.h"

#include <windows.h>
#include <lm.h>
#include <shlobj.h>
#include <shlwapi.h>

#include "core/path_util.h"

namespace core {

static void Add(ListResult& r, std::wstring name, Entry::Place place, DWORD attr = 0) {
    Entry e;
    e.key = SortKey(name);
    e.name = std::move(name);
    e.attr = FILE_ATTRIBUTE_DIRECTORY | attr;
    e.place = place;
    r.entries.push_back(std::move(e));
}

// Those that Windows has found, as in Explorer. Its list also has routers and media players, which have no folders.
static void Computers(ListResult& r, const std::atomic<bool>* cancel) {
    HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    PIDLIST_ABSOLUTE id = nullptr;
    IShellFolder* folder = nullptr;
    IEnumIDList* list = nullptr;
    HRESULT hr = SHGetKnownFolderIDList(FOLDERID_NetworkFolder, 0, nullptr, &id);
    if (SUCCEEDED(hr)) hr = SHBindToObject(nullptr, id, nullptr, IID_PPV_ARGS(&folder));
    if (SUCCEEDED(hr)) hr = folder->EnumObjects(nullptr, SHCONTF_FOLDERS | SHCONTF_NONFOLDERS, &list);
    if (FAILED(hr)) r.error = HRESULT_FACILITY(hr) == FACILITY_WIN32 ? HRESULT_CODE(hr) : ERROR_NO_NETWORK;
    PITEMID_CHILD item = nullptr;
    while (list && list->Next(1, &item, nullptr) == S_OK) {
        STRRET ret;
        wchar_t* path = nullptr;
        if (SUCCEEDED(folder->GetDisplayNameOf(item, SHGDN_FORPARSING, &ret)) && SUCCEEDED(StrRetToStrW(&ret, item, &path))) {
            if (std::wstring p = path; p != kNetwork && IsNetworkPlace(p)) Add(r, p.substr(2), Entry::Computer);
            CoTaskMemFree(path);
        }
        CoTaskMemFree(item);
        if (cancel && *cancel) { r.error = ERROR_CANCELLED; break; }
    }
    if (list) list->Release();
    if (folder) folder->Release();
    CoTaskMemFree(id);
    if (SUCCEEDED(com)) CoUninitialize();
}

static void Shares(const std::wstring& server, bool hidden, ListResult& r, const std::atomic<bool>* cancel) {
    // Loaded with the first use, so that the program starts as fast as before.
    static const HMODULE dll = LoadLibraryExW(L"netapi32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    static const auto shareEnum = dll ? (decltype(&::NetShareEnum))(void*)GetProcAddress(dll, "NetShareEnum") : nullptr;
    static const auto bufferFree = dll ? (decltype(&::NetApiBufferFree))(void*)GetProcAddress(dll, "NetApiBufferFree") : nullptr;
    if (!shareEnum || !bufferFree) { r.error = ERROR_NO_NETWORK; return; }
    std::wstring name = server;
    DWORD resume = 0, e;
    do {
        BYTE* data = nullptr;
        DWORD n = 0, total = 0;
        e = shareEnum(name.data(), 1, &data, MAX_PREFERRED_LENGTH, &n, &total, &resume);
        auto* s = (SHARE_INFO_1*)data;
        for (DWORD i = 0; s && i < n; ++i) {
            if ((s[i].shi1_type & 0xFF) != STYPE_DISKTREE) continue;  // printers and the like
            std::wstring share = s[i].shi1_netname;
            bool own = (s[i].shi1_type & STYPE_SPECIAL) || (!share.empty() && share.back() == L'$');
            if (!own || hidden) Add(r, share, Entry::Share, own ? FILE_ATTRIBUTE_HIDDEN : 0);
        }
        if (data) bufferFree(data);
        if (cancel && *cancel) { r.error = ERROR_CANCELLED; return; }
        if (e == ERROR_MORE_DATA && !n) break;  // it would never end
    } while (e == ERROR_MORE_DATA);
    r.error = e;
}

ListResult ListNetwork(const std::wstring& place, ListOptions opt, const std::atomic<bool>* cancel) {
    ListResult r;
    if (place == kNetwork) Computers(r, cancel);
    else Shares(place, opt.showHidden, r, cancel);
    if (r.error) r.entries.clear();
    return r;
}

bool NeedsSignIn(DWORD e) {
    switch (e) {
        case ERROR_ACCESS_DENIED:
        case ERROR_NETWORK_ACCESS_DENIED:
        case ERROR_INVALID_PASSWORD:
        case ERROR_LOGON_FAILURE:
        case ERROR_NO_SUCH_USER:
        case ERROR_ACCOUNT_RESTRICTION:
        case ERROR_LOGON_TYPE_NOT_GRANTED:
        case ERROR_NO_SUCH_LOGON_SESSION: return true;
    }
    return false;
}

}  // namespace core
