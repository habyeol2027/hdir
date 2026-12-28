#pragma once
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace core {

// One reversible step. A record is undone from its last step to its first.
struct UndoStep {
    enum Kind {
        CreatedTree,  // a: a copy. Undo sends it to the Recycle Bin
        CreatedDir,   // a: a folder made on the way. Undo removes it only if it is empty
        RemovedDir,   // a: an emptied source folder. Undo creates it again
        Moved,        // a -> b. Undo moves b back to a
        Recycled      // a: original path, b: path inside the Recycle Bin
    } kind;
    std::wstring a, b;
};
struct UndoRecord {
    std::wstring title;
    std::vector<UndoStep> steps;
};

struct Progress {
    std::atomic<unsigned long long> bytes{0}, totalBytes{0};
    std::atomic<int> items{0}, totalItems{0};
    std::atomic<bool> cancel{false};
    void SetCurrent(const std::wstring& s) { std::lock_guard<std::mutex> l(m_); current_ = s; }
    std::wstring Current() { std::lock_guard<std::mutex> l(m_); return current_; }

private:
    std::mutex m_;
    std::wstring current_;
};

struct FileInfo {
    DWORD attr = INVALID_FILE_ATTRIBUTES;
    unsigned long long size = 0;
    FILETIME mtime{};
    bool link = false;  // junction or symbolic link; cloud placeholders are not links
    bool exists() const { return attr != INVALID_FILE_ATTRIBUTES; }
    bool isDir() const { return exists() && (attr & FILE_ATTRIBUTE_DIRECTORY); }
};
FileInfo Stat(const std::wstring& path, DWORD* err = nullptr);

struct Conflict {
    std::wstring src, dst;
    FileInfo from, to;
    bool canOverwrite;  // false for a file against a folder
};
enum class Choice { Overwrite, KeepBoth, Skip, Retry, Cancel };
struct Answer {
    Choice choice = Choice::Cancel;
    bool all = false;  // also use it for the rest of this operation
};
// Called on the worker thread; the operation waits for the answer.
struct Hooks {
    std::function<Answer(const Conflict&)> conflict;
    std::function<Answer(const std::wstring& path, DWORD err)> error;
    // For an encrypted file in an archive. wrong: the last answer did not fit. Retry: use password;
    // Skip: leave out every file whose password is unknown.
    std::function<Choice(const std::wstring& path, bool wrong, std::wstring& password)> password;
    // There is too little room in dest. Retry: look again; Skip: go on all the same. Not asked when empty.
    std::function<Choice(const std::wstring& dest, unsigned long long need, unsigned long long free)> space;
    std::wstring why;      // what error is about, when the text of Windows would not tell; set for the time of the call
    HWND owner = nullptr;  // for the shell's own "delete permanently?" question
};

struct OpResult {
    int done = 0, skipped = 0, overwritten = 0;
    bool cancelled = false;
    std::wstring note;  // first problem worth telling the user
    UndoRecord undo;
};

// The room that writing files one after another takes. A file that is replaced goes only after the new one is
// complete, so the most that is needed on the way counts.
struct RoomNeeded {
    long long now = 0, peak = 0;
    void Add(unsigned long long size, unsigned long long replaced = 0) {
        peak = std::max(peak, now + (long long)size);
        now += (long long)size - (long long)replaced;
    }
    // A file that is to become dst. One that has the name already counts as replaced.
    void AddFile(unsigned long long size, const std::wstring& dst) {
        FileInfo d = Stat(dst);
        Add(size, d.exists() && !d.isDir() ? d.size : 0);
    }
};
// Before writing to the folder dest, which need not exist yet. total: the size of all files. exact, which may take
// longer, is called only when that does not fit. false: the user cancelled.
bool HasRoom(const std::wstring& dest, unsigned long long total, const std::function<void(RoomNeeded&)>& exact,
             Hooks& h, Progress& p, OpResult& r);

// Blocking: call these from a worker thread with COM initialised (STA).
OpResult CopyItems(const std::vector<std::wstring>& src, const std::wstring& destDir, Hooks& h, Progress& p);
OpResult MoveItems(const std::vector<std::wstring>& src, const std::wstring& destDir, Hooks& h, Progress& p);
OpResult DeleteItems(const std::vector<std::wstring>& src, bool permanent, Hooks& h, Progress& p);
OpResult RenameItem(const std::wstring& path, const std::wstring& newName, Hooks& h);
// Renames inside one folder. Names may swap places or move along a chain.
OpResult RenameMany(const std::wstring& dir, const std::vector<std::pair<std::wstring, std::wstring>>& names, Hooks& h, Progress& p);

// One step of a folder synchronisation. expect: what dst looked like when the user agreed;
// if it has changed since, it is left alone.
struct SyncOp {
    std::wstring src, dst;
    FileInfo expect;
    bool remove = false;  // dst goes to the Recycle Bin
};
OpResult SyncItems(const std::vector<SyncOp>& ops, Hooks& h, Progress& p);
OpResult MakeFolder(const std::wstring& dir, const std::wstring& name, Hooks& h);
OpResult MakeFile(const std::wstring& dir, const std::wstring& name, Hooks& h);  // an empty one
OpResult Undo(const UndoRecord& r, Hooks& h, Progress& p);

// Empty when the name is valid, otherwise the reason, for the user.
std::wstring CheckName(const std::wstring& name);
// The same for giving the item at path that name: whether another one has it already as well.
std::wstring CheckRename(const std::wstring& path, const std::wstring& name);
std::wstring UniquePath(const std::wstring& path);  // "a.txt" -> "a (2).txt"

// recycle.cpp
HRESULT ShellDelete(const std::vector<std::wstring>& src, bool permanent, HWND owner, Progress& p,
                    std::vector<UndoStep>& recycled);
HRESULT ShellRestore(const std::wstring& binPath, const std::wstring& destPath);

}  // namespace core
