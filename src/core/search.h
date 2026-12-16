#pragma once
#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include "core/dir_listing.h"

namespace core {

struct SearchOptions {
    std::wstring folder;
    std::wstring name;                 // as in NameFilter; empty finds everything
    std::wstring text;                 // inside files; empty for a search by name only
    bool subfolders = true, hidden = false;
    unsigned long long minSize = 0, maxSize = ~0ull;  // either one excludes folders
    int days = 0;                      // changed within this many days; 0: any date
};
struct SearchHit { std::wstring dir; Entry e; };
struct SearchStats {
    unsigned long long scanned = 0;
    int unreadable = 0;   // folders and files that could not be opened
    int onlineOnly = 0;   // cloud files whose content was not searched, as that would download them
};

// Blocking. found may be called many times; folder links are not followed.
SearchStats Search(const SearchOptions& o, const std::atomic<bool>& cancel,
                   const std::function<void(SearchHit&&)>& found,
                   const std::function<void(const std::wstring& dir)>& visiting = nullptr);

}  // namespace core
