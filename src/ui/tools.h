#pragma once
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "core/compare.h"
#include "core/multi_rename.h"
#include "core/shortcuts.h"

namespace ui {

enum class FoundAction { Copy, Move, Recycle, Erase };
struct SearchHost {
    std::function<void(const std::wstring&)> reveal;  // show this file or folder in the active panel
    // Asks the user and starts the job; false: the user said no. done is called when the job has ended,
    // with a sentence for the user and those of the paths that are no longer there. all: nothing was left out.
    using Done = std::function<void(const std::wstring& said, bool all, const std::vector<std::wstring>& gone)>;
    std::function<bool(HWND owner, FoundAction, const std::vector<std::wstring>& paths, Done done)> run;
};
// name: search for it at once, unless it is empty.
void OpenSearch(const std::wstring& folder, SearchHost host, const std::wstring& name = L"");

// By name, on all drives. indexFolder: where the lists of all files are kept; always the same one.
void OpenPcSearch(const std::wstring& indexFolder, SearchHost host);
unsigned long long PcSearchStored(const std::wstring& indexFolder);  // the size of these lists
bool ClearPcSearch(const std::wstring& indexFolder);                 // deletes them; closes the window

using RenameList = std::vector<std::pair<std::wstring, std::wstring>>;
void OpenMultiRename(const std::wstring& dir, std::vector<core::RenameItemIn> items, std::vector<std::wstring> present,
                     std::function<void(const std::wstring& dir, const RenameList&)> run);

// run starts the job and calls its second argument when it has ended.
void OpenCompare(const std::wstring& left, const std::wstring& right,
                 std::function<void(const std::vector<core::SyncOp>&, std::function<void()>)> run);

// Two files side by side. Either may be empty: the user chooses it in the window.
void OpenTextCompare(const std::wstring& left, const std::wstring& right);

struct ChecksumHost {
    std::function<void(const std::wstring&)> reveal;  // show this file in the active panel
    std::function<void()> saved;                      // a list was written to some folder
};
// Computes the checksums of files and of all files in folders; a single list of checksums is verified instead.
void OpenChecksums(std::vector<std::wstring> paths, ChecksumHost host);

// The servers in g.servers. connect: called with the address to open; changed: the list is to be saved.
void OpenServers(std::function<void(const std::wstring& url)> connect, std::function<void()> changed);

// The keys of the main window or of a tool window, as F1 shows them. owner: the window they belong to; it is shown over it.
void OpenShortcuts(const core::ShortcutSheet& sheet, HWND owner);

void OpenUsage(const std::wstring& folder, std::function<void(const std::wstring&)> reveal);

}  // namespace ui
