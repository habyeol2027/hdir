#pragma once
#include <functional>
#include <string>
#include <vector>

#include "core/file_ops.h"

namespace core {

enum class Diff {
    Same, LeftOnly, RightOnly, LeftNewer, RightNewer,
    Differ,   // not the same, but the dates do not tell which one is newer
    Blocked   // a file against a folder, or an unreadable folder: never touched
};
enum class SyncAction { None, ToRight, ToLeft, DeleteLeft, DeleteRight };

struct CompareRow {
    std::wstring rel;  // path below both folders
    FileInfo left, right;
    Diff diff = Diff::Same;
    SyncAction action = SyncAction::None;
    bool isDir() const { return left.isDir() || right.isDir(); }
};
struct CompareOptions {
    bool subfolders = true;
    bool content = false;  // read files of equal size instead of trusting their dates
};
struct CompareResult {
    DWORD error = 0;       // one of the two folders could not be read at all
    std::vector<CompareRow> rows;  // a folder comes right before what is in it; equal folders are left out
};
CompareResult CompareFolders(const std::wstring& left, const std::wstring& right, const CompareOptions& o,
                             const std::atomic<bool>& cancel, const std::function<void(const std::wstring&)>& visiting = nullptr);

enum class SyncMode { Both, UpdateRight, UpdateLeft, MirrorRight, MirrorLeft };
SyncAction DefaultAction(Diff d, SyncMode m);
SyncAction NextAction(const CompareRow& r);  // what a click on the action changes it to

std::vector<SyncOp> PlanSync(const std::vector<CompareRow>& rows, const std::wstring& left, const std::wstring& right);

}  // namespace core
