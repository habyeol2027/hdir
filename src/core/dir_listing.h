#pragma once
#include <windows.h>

#include <atomic>
#include <string>
#include <vector>

namespace core {

struct Entry {
    std::wstring name;
    std::string key;  // locale sort key: case-insensitive, digits compared as numbers
    unsigned long long size = 0;
    FILETIME mtime{};
    FILETIME ctime{};  // when it was created; zero where that is not known, as on a server
    DWORD attr = 0;
    bool marked = false;
    enum Place : unsigned char { Folder, Computer, Share, Own } place = Folder;  // Computer and Share: in the network. Own: see core/places.h
    enum Sizing : unsigned char { Unknown, Counting, Known } sizing = Unknown;  // of a folder: whether size holds
                                                                               // all that is in it

    bool isDir() const { return (attr & FILE_ATTRIBUTE_DIRECTORY) != 0; }
    bool isParent() const { return name == L".."; }
    bool isHidden() const { return (attr & FILE_ATTRIBUTE_HIDDEN) != 0; }
    const wchar_t* ext() const;  // points at ".txt", or at the terminator
};

enum class SortBy { Name, Ext, Size, Date, Type, Created, Attr };  // saved as numbers: add at the end
struct SortSpec { SortBy by = SortBy::Name; bool desc = false; };

struct ListOptions { bool showHidden = false, dirsOnly = false; };
struct ListResult {
    DWORD error = 0;  // ERROR_CANCELLED when cancelled
    std::wstring note;  // of a server: what went wrong, instead of the text of Windows
    std::vector<Entry> entries;
};

// Reads one folder. Blocking: call it from a worker thread.
ListResult ListDirectory(const std::wstring& path, ListOptions opt,
                         const std::atomic<bool>* cancel = nullptr);

std::string SortKey(const std::wstring& name);

// ".." first, then folders, then files.
void SortEntries(std::vector<Entry>& v, SortSpec spec);

// What Windows calls this kind of file, as the Explorer shows it: "Text Document". From any thread.
std::wstring TypeName(const Entry& e);
// The attributes as letters, in a fixed order: R read-only, H hidden, S system, A archive, C compressed,
// E encrypted, L link, O only in the cloud. Empty for none.
std::wstring AttrText(DWORD attr);

}  // namespace core
