#include "core/dir_listing.h"

#include <algorithm>
#include <cwchar>
#include <map>
#include <mutex>

#include <objbase.h>
#include <shellapi.h>

#include "core/network.h"
#include "core/path_util.h"

namespace core {

const wchar_t* Entry::ext() const {
    const wchar_t* dot = wcsrchr(name.c_str(), L'.');
    return (!dot || dot == name.c_str()) ? name.c_str() + name.size() : dot;
}

std::string SortKey(const std::wstring& s) {
    const DWORD flags = LCMAP_SORTKEY | NORM_IGNORECASE | SORT_DIGITSASNUMBERS;
    char buf[512];
    int n = LCMapStringEx(LOCALE_NAME_USER_DEFAULT, flags, s.c_str(), (int)s.size(),
                          (LPWSTR)buf, sizeof buf, nullptr, nullptr, 0);
    if (n > 0) return std::string(buf, n);
    n = LCMapStringEx(LOCALE_NAME_USER_DEFAULT, flags, s.c_str(), (int)s.size(), nullptr, 0,
                      nullptr, nullptr, 0);
    std::string k(n > 0 ? n : 0, '\0');
    if (n > 0)
        LCMapStringEx(LOCALE_NAME_USER_DEFAULT, flags, s.c_str(), (int)s.size(),
                      (LPWSTR)k.data(), n, nullptr, nullptr, 0);
    return k;
}

ListResult ListDirectory(const std::wstring& path, ListOptions opt, const std::atomic<bool>* cancel) {
    if (IsNetworkPlace(path)) return ListNetwork(path, opt, cancel);
    ListResult r;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW(JoinPath(ToApiPath(path), L"*").c_str(), FindExInfoBasic, &fd,
                                FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) {
        r.error = GetLastError();
        if (r.error == ERROR_FILE_NOT_FOUND && IsRoot(path)) r.error = 0;  // empty drive
        return r;
    }
    do {
        if (cancel && *cancel) { r.error = ERROR_CANCELLED; break; }
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        if (!opt.showHidden && (fd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN)) continue;
        if (opt.dirsOnly && !(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        Entry e;
        e.name = fd.cFileName;
        e.key = SortKey(e.name);
        e.size = ((unsigned long long)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        e.mtime = fd.ftLastWriteTime;
        e.ctime = fd.ftCreationTime;
        e.attr = fd.dwFileAttributes;
        r.entries.push_back(std::move(e));
    } while (FindNextFileW(h, &fd));
    if (!r.error) {
        DWORD err = GetLastError();
        if (err != ERROR_NO_MORE_FILES) r.error = err;  // never show a partial folder as complete
    }
    FindClose(h);
    if (r.error) r.entries.clear();
    return r;
}

std::wstring AttrText(DWORD a) {
    static const struct { DWORD bit; wchar_t letter; } kLetters[] = {
        {FILE_ATTRIBUTE_READONLY, L'R'}, {FILE_ATTRIBUTE_HIDDEN, L'H'}, {FILE_ATTRIBUTE_SYSTEM, L'S'}, {FILE_ATTRIBUTE_ARCHIVE, L'A'},
        {FILE_ATTRIBUTE_COMPRESSED, L'C'}, {FILE_ATTRIBUTE_ENCRYPTED, L'E'}, {FILE_ATTRIBUTE_REPARSE_POINT, L'L'},
        {FILE_ATTRIBUTE_OFFLINE | 0x00040000 /* RECALL_ON_OPEN */ | 0x00400000 /* RECALL_ON_DATA_ACCESS */, L'O'}};
    std::wstring s;
    for (auto& l : kLetters) if (a & l.bit) s += l.letter;
    return s;
}

// Asked of the shell once for each extension: sorting by type asks for every file.
std::wstring TypeName(const Entry& e) {
    static std::mutex lock;
    static std::map<std::wstring, std::wstring> known;
    std::wstring key = e.isDir() ? L"\\" : e.ext();  // a folder has no extension of its own
    CharLowerBuffW(key.data(), (DWORD)key.size());
    {
        std::lock_guard<std::mutex> l(lock);
        if (auto f = known.find(key); f != known.end()) return f->second;
    }
    HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);  // the shell wants it; a worker thread may not have it
    SHFILEINFOW i{};
    std::wstring name = e.isDir() ? L"folder" : L"file" + key;
    DWORD attr = e.isDir() ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    std::wstring type = SHGetFileInfoW(name.c_str(), attr, &i, sizeof i, SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES) ? i.szTypeName : L"";
    if (SUCCEEDED(com)) CoUninitialize();
    std::lock_guard<std::mutex> l(lock);
    return known[key] = type;
}

void SortEntries(std::vector<Entry>& v, SortSpec spec) {
    auto byName = [](const Entry& a, const Entry& b) {
        int c = a.key.compare(b.key);
        return c ? c : a.name.compare(b.name);
    };
    std::sort(v.begin(), v.end(), [&](const Entry& a, const Entry& b) {
        if (a.isParent() != b.isParent()) return a.isParent();
        if (a.isDir() != b.isDir()) return a.isDir();
        int c = 0;
        bool desc = spec.desc;
        switch (spec.by) {
            case SortBy::Name: break;
            case SortBy::Ext:
                if (a.isDir()) desc = false; else c = _wcsicmp(a.ext(), b.ext());
                break;
            case SortBy::Size:
                if (a.isDir()) desc = false; else c = a.size < b.size ? -1 : a.size > b.size;
                break;
            case SortBy::Date: c = CompareFileTime(&a.mtime, &b.mtime); break;
            case SortBy::Created: c = CompareFileTime(&a.ctime, &b.ctime); break;
            case SortBy::Type:
                if (a.isDir()) desc = false; else c = CompareStringOrdinal(TypeName(a).c_str(), -1, TypeName(b).c_str(), -1, TRUE) - CSTR_EQUAL;
                break;
            case SortBy::Attr: c = AttrText(a.attr).compare(AttrText(b.attr)); break;
        }
        if (!c) {
            c = byName(a, b);
            if (spec.by != SortBy::Name) desc = false;  // ties always read A to Z
        }
        return desc ? c > 0 : c < 0;
    });
}

}  // namespace core
