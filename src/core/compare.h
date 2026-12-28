#pragma once
#include <functional>
#include <set>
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
    bool done = false;  // was different, and has been made the same since: stays in sight
    bool isDir() const { return left.isDir() || right.isDir(); }
};
struct CompareOptions {
    bool content = false;  // read files of equal size instead of trusting their dates
};
struct CompareResult {
    DWORD error = 0;       // one of the two folders could not be read at all
    std::vector<CompareRow> rows;  // a folder comes right before what is in it; equal folders are left out
};
CompareResult CompareFolders(const std::wstring& left, const std::wstring& right, const CompareOptions& o,
                             const std::atomic<bool>& cancel, const std::function<void(const std::wstring&)>& visiting = nullptr);

// Looks at the two items of a row again, after a copy.
void CheckAgain(CompareRow& r, const std::wstring& left, const std::wstring& right, bool content, const std::atomic<bool>& cancel);

enum class SyncMode { Both, UpdateRight, UpdateLeft, MirrorRight, MirrorLeft };
SyncAction DefaultAction(Diff d, SyncMode m);
SyncAction NextAction(const CompareRow& r);  // what a click on the action changes it to

// The rows as a tree to show: each folder is a line of its own, also one that both sides have, with what is in it below.
struct CompareLine {
    std::wstring rel;
    int row = -1;             // -1: a folder that both sides have, for which there is no row
    int depth = 0;
    bool folder = false;      // with something to show in it, so that it can be closed
    bool open = true;
    int from = 0, to = 0;     // of a folder: the rows of what is in it
    int inside = 0;           // and how many of them are shown when it and all in it are open
    bool mixed = false, idle = false;        // their actions are not all the same; there is nothing to do for any of them
    SyncAction action = SyncAction::None;    // what all of them have, or that of the file
};
// Whether folders are open, and in turned the rel of those that are the other way. The content of a closed one is left out.
std::vector<CompareLine> CompareLines(const std::vector<CompareRow>& rows, bool same, const std::set<std::wstring>& turned, bool open = true);
// Another order within each folder: folders first as ever, and what is in one stays below it. By size and by date, of the
// left or the right side, folders keep their order, and files that the side does not have come last. Lines as from CompareLines.
struct LineSort { enum By { Name, Size, Date } by = Name; bool right = false, desc = false; };
void SortLines(const std::vector<CompareRow>& rows, std::vector<CompareLine>& lines, const LineSort& s);
void MarkLines(const std::vector<CompareRow>& rows, std::vector<CompareLine>& lines);  // after actions have changed
// What a click on the action of a line does. A folder decides for all that is in it. One that both sides have goes from
// the actions of the mode to copying to the right, to the left, and to nothing; by that nothing is ever deleted.
void CycleAction(std::vector<CompareRow>& rows, const CompareLine& line, SyncMode mode);

std::vector<CompareRow> RowsOf(const std::vector<CompareRow>& rows, const CompareLine& line);  // it and all that is in it
std::vector<int> RowsTouched(const std::vector<CompareRow>& rows, const CompareLine& line);     // these, and the folders it is in

// What is selected, chosen by hand on one side, to copy or delete at once. action: ToRight or DeleteLeft for what is on
// the left, ToLeft or DeleteRight for what is on the right. Copying leaves out what is equal; deleting takes a folder that
// both sides have as a whole, with a row of its own. What the side does not have, or is left out, is never touched.
std::vector<CompareRow> PickRows(const std::vector<CompareRow>& rows, const std::vector<CompareLine>& lines, SyncAction action,
                                 const std::wstring& left, const std::wstring& right);

// Deleting may take equal files too, as PickRows gives them; what the side does not have is not deleted there.
std::vector<SyncOp> PlanSync(const std::vector<CompareRow>& rows, const std::wstring& left, const std::wstring& right);

// The two files or folders to compare, from what is selected in the panels, given from left to right: two in all,
// or one alone, which goes on the left. count: how many there are in all.
struct PickedTwo { size_t count = 0; std::wstring left, right; };
PickedTwo PickTwo(const std::vector<std::vector<std::wstring>>& panels);

}  // namespace core
