#pragma once
#include <windows.h>

#include <atomic>
#include <mutex>
#include <string>
#include <vector>

namespace core {

struct UsageDir {
    std::wstring name;                       // the full path for the first one
    int parent = -1, child = -1, next = -1;  // child: the first subfolder; next: the next one beside it
    unsigned long long size = 0, files = 0, dirs = 0;  // with everything below
    FILETIME mtime{};
    bool unreadable = false;
};
struct Usage {
    std::vector<UsageDir> dirs;  // parents come before their children
    int unreadable = 0;
    std::wstring Path(int i) const;
};
struct UsageProgress {
    std::atomic<bool> cancel{false};
    std::atomic<unsigned long long> files{0}, bytes{0};
    std::mutex m;
    std::wstring dir;  // guarded by m
};

// Adds up the files below a folder, with several threads. Folder links are not followed.
Usage MeasureUsage(const std::wstring& folder, UsageProgress& p);

struct FolderTotal {
    DWORD error = 0;  // ERROR_CANCELLED when cancelled
    unsigned long long size = 0, files = 0;
    int unreadable = 0;  // folders below that are missing from the sum
};
// The size of one folder, which may also be inside an archive. Blocking.
FolderTotal MeasureFolder(const std::wstring& path, UsageProgress& p);

}  // namespace core
