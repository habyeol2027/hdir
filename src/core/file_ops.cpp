#include "core/file_ops.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <set>

#include "core/i18n.h"
#include "core/path_util.h"

namespace core {

FileInfo Stat(const std::wstring& path, DWORD* err) {
    FileInfo i;
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExW(ToApiPath(path).c_str(), GetFileExInfoStandard, &d)) {
        if (err) *err = GetLastError();
        return i;
    }
    if (err) *err = 0;
    i.attr = d.dwFileAttributes;
    i.size = ((unsigned long long)d.nFileSizeHigh << 32) | d.nFileSizeLow;
    i.mtime = d.ftLastWriteTime;
    if (i.attr & FILE_ATTRIBUTE_REPARSE_POINT) {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(ToApiPath(path).c_str(), &fd);
        // When in doubt it is a link: following one could copy or delete a foreign tree.
        i.link = h == INVALID_HANDLE_VALUE || IsReparseTagNameSurrogate(fd.dwReserved0);
        if (h != INVALID_HANDLE_VALUE) FindClose(h);
    }
    return i;
}

// Not every failure to look at a file means that it is gone: the network may be, or the right to see it.
static bool Gone(const std::wstring& path) {
    DWORD err = 0;
    if (Stat(path, &err).exists() || (err != ERROR_FILE_NOT_FOUND && err != ERROR_PATH_NOT_FOUND)) return false;
    return path.size() < 3 || path[1] != L':' || Stat(path.substr(0, 3)).exists();  // a drive that was pulled out
}

static HANDLE OpenMeta(const std::wstring& p) {
    return CreateFileW(ToApiPath(p).c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                       OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
}

// The same file can have two paths (subst drives, links, mapped shares).
static bool SameFile(const std::wstring& a, const std::wstring& b) {
    if (SamePath(a, b)) return true;
    HANDLE x = OpenMeta(a), y = OpenMeta(b);
    bool same = false;
    if (x != INVALID_HANDLE_VALUE && y != INVALID_HANDLE_VALUE) {
        BY_HANDLE_FILE_INFORMATION i, j;
        same = GetFileInformationByHandle(x, &i) && GetFileInformationByHandle(y, &j) &&
               i.dwVolumeSerialNumber == j.dwVolumeSerialNumber && i.nFileIndexHigh == j.nFileIndexHigh &&
               i.nFileIndexLow == j.nFileIndexLow;
    }
    if (x != INVALID_HANDLE_VALUE) CloseHandle(x);
    if (y != INVALID_HANDLE_VALUE) CloseHandle(y);
    return same;
}

static DWORD VolumeSerial(const std::wstring& p) {
    DWORD s = 0;
    HANDLE h = OpenMeta(p);
    if (h == INVALID_HANDLE_VALUE) return 0;
    BY_HANDLE_FILE_INFORMATION i;
    if (GetFileInformationByHandle(h, &i)) s = i.dwVolumeSerialNumber;
    CloseHandle(h);
    return s;
}

// True path with links and subst drives resolved. The last parts may not exist yet.
static std::wstring FinalPath(const std::wstring& path) {
    std::wstring p = path, rest;
    for (;;) {
        HANDLE h = OpenMeta(p);
        if (h != INVALID_HANDLE_VALUE) {
            std::wstring s(32768, L'\0');
            DWORD n = GetFinalPathNameByHandleW(h, s.data(), (DWORD)s.size(), 0);
            CloseHandle(h);
            if (n && n < s.size()) {
                s.resize(n);
                while (!s.empty() && s.back() == L'\\') s.pop_back();
                return s + rest;
            }
            return p + rest;
        }
        if (IsRoot(p)) return path;
        rest = L"\\" + LeafName(p) + rest;
        p = ParentPath(p);
    }
}
static bool IsInside(const std::wstring& inner, const std::wstring& outer) {
    return SamePath(inner, outer) ||
           (inner.size() > outer.size() && inner[outer.size()] == L'\\' && SamePath(inner.substr(0, outer.size()), outer));
}

std::wstring UniquePath(const std::wstring& path) {
    if (!Stat(path).exists()) return path;
    std::wstring dir = ParentPath(path), name = LeafName(path), ext;
    size_t dot = name.find_last_of(L'.');
    if (dot != std::wstring::npos && dot > 0 && !Stat(path).isDir()) {
        ext = name.substr(dot);
        name.resize(dot);
    }
    for (int i = 2;; ++i) {
        std::wstring p = JoinPath(dir, name + L" (" + std::to_wstring(i) + L")" + ext);
        if (!Stat(p).exists()) return p;
    }
}

std::wstring CheckName(const std::wstring& n) {
    if (n.empty() || n == L"." || n == L"..") return Tr(L"Enter a name.");
    if (n.find_first_of(L"\\/:*?\"<>|") != std::wstring::npos) return Tr(L"A name cannot contain \\ / : * ? \" < > |");
    for (wchar_t c : n) if (c < 32) return Tr(L"The name contains a character that is not allowed.");
    if (n.back() == L' ' || n.back() == L'.') return Tr(L"A name cannot end with a space or a period.");
    if (n.size() > 255) return Tr(L"The name is too long.");
    std::wstring stem = n.substr(0, n.find(L'.'));
    for (auto r : {L"CON", L"PRN", L"AUX", L"NUL"}) if (!_wcsicmp(stem.c_str(), r)) return Tr(L"Windows reserves this name.");
    if (stem.size() == 4 && (!_wcsnicmp(stem.c_str(), L"COM", 3) || !_wcsnicmp(stem.c_str(), L"LPT", 3)) &&
        stem[3] >= L'1' && stem[3] <= L'9')
        return Tr(L"Windows reserves this name.");
    return L"";
}

}  // namespace core
bool testForceCrossVolume = false;  // set by tests/test_ops.cpp only
unsigned long long testFreeSpace = ~0ull;  // set by tests only; ~0: the real one
namespace core {

static std::wstring ExistingFolder(std::wstring dir) {
    while (!IsRoot(dir) && !Stat(dir).isDir()) dir = ParentPath(dir);
    return dir;
}

bool HasRoom(const std::wstring& dest, unsigned long long total, const std::function<void(RoomNeeded&)>& exact,
             Hooks& h, Progress& p, OpResult& r) {
    if (!h.space) return true;
    std::wstring dir = ToApiPath(ExistingFolder(dest));
    if (dir.back() != L'\\') dir += L'\\';
    for (bool known = false;;) {
        if (p.cancel) { r.cancelled = true; return false; }
        ULARGE_INTEGER free{};
        if (testFreeSpace != ~0ull) free.QuadPart = testFreeSpace;
        else if (!GetDiskFreeSpaceExW(dir.c_str(), &free, nullptr, nullptr)) return true;  // some servers do not tell
        if (total <= free.QuadPart) return true;
        if (!known) {
            RoomNeeded n;
            exact(n);
            total = (unsigned long long)n.peak;
            known = true;
            continue;
        }
        Choice c = h.space(dest, total, free.QuadPart);
        if (c == Choice::Skip) return true;
        if (c != Choice::Retry) { r.cancelled = true; return false; }
    }
}

namespace {

class Runner {
public:
    Runner(Hooks& h, Progress& p) : h_(h), p_(p) {}
    OpResult r;

    bool stopped() {
        if (p_.cancel) r.cancelled = true;
        return r.cancelled;
    }
    void Note(const std::wstring& s) { if (r.note.empty()) r.note = s; }
    void Record(UndoStep::Kind k, const std::wstring& a, const std::wstring& b = L"") { r.undo.steps.push_back({k, a, b}); }

    // true: try again. false: skip this item, or the whole operation was cancelled.
    bool Retry(const std::wstring& path, DWORD err) {
        if (stopped()) return false;
        if (!skipErrors_) {
            Answer a = h_.error ? h_.error(path, err) : Answer{};
            if (a.choice == Choice::Retry) return true;
            if (a.choice == Choice::Cancel) { r.cancelled = true; return false; }
            skipErrors_ = a.all;
        }
        ++r.skipped;
        return false;
    }

    void Scan(const std::wstring& path, const FileInfo& i) {
        if (p_.cancel) return;
        if (!i.isDir() || i.link) {
            ++p_.totalItems;
            if (!i.isDir()) p_.totalBytes += i.size;
            return;
        }
        ForEach(path, [&](const std::wstring& c, const FileInfo& ci) { Scan(c, ci); return !p_.cancel; });
    }

    // As Scan, with the files that are in the way. fresh: there are none.
    void Measure(const std::wstring& src, const std::wstring& dst, bool fresh, RoomNeeded& n, const FileInfo* known = nullptr) {
        if (p_.cancel) return;
        FileInfo i = known ? *known : Stat(src);
        if (!i.isDir()) return fresh ? n.Add(i.size) : n.AddFile(i.size, dst);
        if (i.link) return;
        fresh = fresh || !Stat(dst).isDir();
        ForEach(src, [&](const std::wstring& c, const FileInfo& ci) { Measure(c, JoinPath(dst, LeafName(c)), fresh, n, &ci); return !p_.cancel; });
    }

    template <class F>
    static DWORD ForEach(const std::wstring& dir, F f) {
        // Names first: the loop body may move entries out of the folder being read. What the listing says of each
        // comes along, so that a tree of many files is not asked about every one of them again.
        std::vector<std::pair<std::wstring, FileInfo>> names;
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileExW(JoinPath(ToApiPath(dir), L"*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch,
                                    nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (h == INVALID_HANDLE_VALUE) return GetLastError();
        do {
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
            FileInfo i;
            i.attr = fd.dwFileAttributes;
            i.size = ((unsigned long long)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
            i.mtime = fd.ftLastWriteTime;
            i.link = (i.attr & FILE_ATTRIBUTE_REPARSE_POINT) && IsReparseTagNameSurrogate(fd.dwReserved0);  // as Stat
            names.push_back({fd.cFileName, i});
        } while (FindNextFileW(h, &fd));
        DWORD err = GetLastError();
        FindClose(h);
        if (err != ERROR_NO_MORE_FILES) return err;
        for (auto& [n, i] : names) if (!f(JoinPath(dir, n), i)) break;
        return 0;
    }

    static DWORD CALLBACK OnBytes(LARGE_INTEGER, LARGE_INTEGER done, LARGE_INTEGER, LARGE_INTEGER, DWORD, DWORD, HANDLE,
                                  HANDLE, LPVOID self) {
        auto* me = (Runner*)self;
        me->p_.bytes = me->base_ + done.QuadPart;
        return me->p_.cancel ? PROGRESS_CANCEL : PROGRESS_CONTINUE;
    }

    // An existing file is replaced only after its successor is complete on disk.
    DWORD CopyFileTo(const std::wstring& src, const std::wstring& dst, bool overwrite) {
        std::wstring s = ToApiPath(src), d = ToApiPath(dst), target = d;
        if (overwrite) {
            target = ToApiPath(JoinPath(ParentPath(dst), L"~hdir" + std::to_wstring(GetCurrentProcessId()) + L"_" +
                                                             std::to_wstring(++temp_) + L".tmp"));
        }
        base_ = p_.bytes;
        BOOL stop = FALSE;
        if (!CopyFileExW(s.c_str(), target.c_str(), OnBytes, this, &stop, COPY_FILE_FAIL_IF_EXISTS | COPY_FILE_COPY_SYMLINK)) {
            DWORD e = GetLastError();
            p_.bytes = base_;
            return e ? e : ERROR_GEN_FAILURE;
        }
        if (!overwrite) return 0;
        return Replace(target, d);
    }
    static DWORD Replace(const std::wstring& tmp, const std::wstring& d) {
        DWORD old = GetFileAttributesW(d.c_str());
        bool ro = old != INVALID_FILE_ATTRIBUTES && (old & FILE_ATTRIBUTE_READONLY);
        if (ro) SetFileAttributesW(d.c_str(), old & ~FILE_ATTRIBUTE_READONLY);
        if (MoveFileExW(tmp.c_str(), d.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return 0;
        DWORD e = GetLastError();
        if (ro) SetFileAttributesW(d.c_str(), old);
        SetFileAttributesW(tmp.c_str(), FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(tmp.c_str());
        return e;
    }

    // Copies or moves one entry to the full path dst. record: false inside a tree that is
    // already recorded as one copy. Returns true when all of it arrived. known: src as the folder listing just
    // showed it. fresh: dst is in a folder made just now, so nothing is there yet. Both count for the first try
    // only: anything that goes wrong looks again.
    bool Entry(const std::wstring& src, std::wstring dst, bool move, bool record, const FileInfo* known = nullptr, bool fresh = false) {
        for (bool first = true;; first = false) {
            if (stopped()) return false;
            p_.SetCurrent(LeafName(src));
            DWORD err = 0;
            FileInfo s = first && known ? *known : Stat(src, &err);
            if (!s.exists()) { if (Retry(src, err)) continue; return false; }

            FileInfo d;
            if (first && fresh) err = ERROR_FILE_NOT_FOUND;
            else d = Stat(dst, &err);
            if (!d.exists() && err != ERROR_FILE_NOT_FOUND && err != ERROR_PATH_NOT_FOUND) {
                if (Retry(dst, err)) continue;
                return false;
            }
            bool overwrite = false, merge = false;
            if (d.exists()) {
                if (SameFile(src, dst)) {
                    // Overwriting or "moving" a file onto itself would destroy it.
                    if (move && !(SamePath(src, dst) && src != dst)) { ++r.skipped; Note(Tr(L"Source and destination are the same.")); return false; }
                    if (!move) dst = UniquePath(dst);
                } else if (s.isDir() && d.isDir() && !s.link && !d.link) {
                    merge = true;
                } else {
                    Conflict c{src, dst, s, d, !s.isDir() && !d.isDir()};
                    Choice ch;
                    if (hasAll_ && (all_ != Choice::Overwrite || c.canOverwrite)) ch = all_;
                    else {
                        Answer a = h_.conflict ? h_.conflict(c) : Answer{};
                        ch = a.choice;
                        if (a.all) { hasAll_ = true; all_ = ch; }
                    }
                    if (ch == Choice::Cancel) { r.cancelled = true; return false; }
                    if (ch == Choice::KeepBoth) dst = UniquePath(dst);
                    else if (ch == Choice::Overwrite && c.canOverwrite) overwrite = true;
                    else { ++r.skipped; p_.bytes += s.isDir() ? 0 : s.size; return false; }
                }
            }

            if (move && !merge) {
                DWORD e = testForceCrossVolume ? ERROR_NOT_SAME_DEVICE
                        : overwrite ? Replace2(src, dst)
                        : MoveFileExW(ToApiPath(src).c_str(), ToApiPath(dst).c_str(), 0) ? 0 : GetLastError();
                if (!e) {
                    Record(UndoStep::Moved, src, dst);
                    r.overwritten += overwrite;
                    Done();
                    return true;
                }
                if (e == ERROR_ALREADY_EXISTS || e == ERROR_FILE_EXISTS) continue;  // appeared just now: ask
                if (e != ERROR_NOT_SAME_DEVICE) { if (Retry(src, e)) continue; return false; }
            }
            if (s.isDir() && s.link) {
                ++r.skipped;
                Note(Tr(L"Skipped a linked folder: {0}", LeafName(src)));
                return false;
            }
            return s.isDir() ? Dir(src, dst, move, record, merge) : File(src, dst, s, move, record, overwrite);
        }
    }

    // Same-volume move over an existing file: a single atomic rename.
    static DWORD Replace2(const std::wstring& src, const std::wstring& dst) {
        std::wstring d = ToApiPath(dst);
        DWORD old = GetFileAttributesW(d.c_str());
        bool ro = old != INVALID_FILE_ATTRIBUTES && (old & FILE_ATTRIBUTE_READONLY);
        if (ro) SetFileAttributesW(d.c_str(), old & ~FILE_ATTRIBUTE_READONLY);
        if (MoveFileExW(ToApiPath(src).c_str(), d.c_str(), MOVEFILE_REPLACE_EXISTING)) return 0;
        DWORD e = GetLastError();
        if (ro) SetFileAttributesW(d.c_str(), old);
        return e;
    }

    bool File(const std::wstring& src, const std::wstring& dst, const FileInfo& s, bool move, bool record, bool overwrite) {
        for (;;) {
            DWORD e = CopyFileTo(src, dst, overwrite);
            if (!e) break;
            if (stopped()) return false;
            if (e == ERROR_FILE_EXISTS && !overwrite) return Entry(src, dst, move, record);  // appeared just now
            if (!Retry(src, e)) { p_.bytes = base_ + s.size; return false; }
        }
        r.overwritten += overwrite;
        if (!move) {
            if (record && !overwrite) Record(UndoStep::CreatedTree, dst);
            Done();
            return true;
        }
        for (;;) {  // the copy is complete, so the source can go
            std::wstring a = ToApiPath(src);
            if (s.attr & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(a.c_str(), s.attr & ~FILE_ATTRIBUTE_READONLY);
            if (DeleteFileW(a.c_str())) break;
            DWORD e = GetLastError();
            if (s.attr & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(a.c_str(), s.attr);
            if (Retry(src, e)) continue;
            if (!overwrite) Record(UndoStep::CreatedTree, dst);
            Note(Tr(L"Copied, but the original could not be deleted: {0}", LeafName(src)));
            return false;
        }
        Record(UndoStep::Moved, src, dst);
        Done();
        return true;
    }

    bool Dir(const std::wstring& src, const std::wstring& dst, bool move, bool record, bool merge) {
        if (!merge) {
            while (!CreateDirectoryW(ToApiPath(dst).c_str(), nullptr)) {
                DWORD e = GetLastError();
                if (e == ERROR_ALREADY_EXISTS) return Entry(src, dst, move, record);
                if (!Retry(dst, e)) return false;
            }
            if (move) Record(UndoStep::CreatedDir, dst);
            else if (record) Record(UndoStep::CreatedTree, dst);
        }
        bool all = true, childRecord = move || (record && merge);
        for (;;) {
            DWORD e = ForEach(src, [&](const std::wstring& c, const FileInfo& ci) {
                if (!Entry(c, JoinPath(dst, LeafName(c)), move, childRecord, &ci, !merge)) all = false;
                return !stopped();
            });
            if (!e) break;
            if (!Retry(src, e)) { all = false; break; }
        }
        if (!merge) CopyDirMeta(src, dst);
        if (move && all && !stopped()) {
            std::wstring a = ToApiPath(src);
            DWORD attr = GetFileAttributesW(a.c_str());
            if (attr & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(a.c_str(), attr & ~FILE_ATTRIBUTE_READONLY);
            while (!RemoveDirectoryW(a.c_str()))
                if (!Retry(src, GetLastError())) return false;
            Record(UndoStep::RemovedDir, src);
        }
        return all && !r.cancelled;
    }

    static void CopyDirMeta(const std::wstring& src, const std::wstring& dst) {
        WIN32_FILE_ATTRIBUTE_DATA d;
        if (!GetFileAttributesExW(ToApiPath(src).c_str(), GetFileExInfoStandard, &d)) return;
        HANDLE h = CreateFileW(ToApiPath(dst).c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                               OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            SetFileTime(h, &d.ftCreationTime, nullptr, &d.ftLastWriteTime);
            CloseHandle(h);
        }
        DWORD keep = d.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_READONLY);
        if (keep) SetFileAttributesW(ToApiPath(dst).c_str(), keep);
    }

    void Done() { ++r.done; ++p_.items; }

    bool EnsureDir(const std::wstring& dir) {
        for (;;) {
            DWORD e = 0;
            FileInfo i = Stat(dir, &e);
            if (i.isDir()) return true;
            if (i.exists()) e = ERROR_DIRECTORY;
            else if (!IsRoot(dir) && (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND)) {
                if (!EnsureDir(ParentPath(dir))) return false;
                if (CreateDirectoryW(ToApiPath(dir).c_str(), nullptr)) { Record(UndoStep::CreatedDir, dir); return true; }
                e = GetLastError();
            }
            if (!Retry(dir, e)) return false;
        }
    }

    OpResult Transfer(const std::vector<std::wstring>& src, const std::wstring& dest, bool move) {
        std::wstring destFinal = FinalPath(dest);
        std::vector<std::wstring> ok;
        for (auto& s : src) {
            FileInfo i = Stat(s);
            if (i.isDir() && !i.link && IsInside(destFinal, FinalPath(s))) {
                ++r.skipped;
                Note(move ? Tr(L"A folder cannot be moved into itself: {0}", LeafName(s)) : Tr(L"A folder cannot be copied into itself: {0}", LeafName(s)));
            } else {
                ok.push_back(s);
            }
        }
        if (ok.empty()) return Finish();
        if (move && !testForceCrossVolume && VolumeSerial(ParentPath(ok[0])) == VolumeSerial(ExistingFolder(dest))) {
            p_.totalItems = (int)ok.size();
        } else {
            for (auto& s : ok) Scan(s, Stat(s));
            // A copy in its own folder gets another name and replaces nothing.
            auto exact = [&](RoomNeeded& n) {
                for (auto& s : ok) Measure(s, JoinPath(dest, LeafName(s)), SamePath(FinalPath(ParentPath(s)), destFinal), n);
            };
            if (!HasRoom(dest, p_.totalBytes, exact, h_, p_, r)) return Finish();
        }
        if (!EnsureDir(dest)) return Finish();
        for (auto& s : ok) {
            if (stopped()) break;
            Entry(s, JoinPath(dest, LeafName(s)), move, true);
        }
        return Finish();
    }
    OpResult Finish() { return std::move(r); }

private:
    Hooks& h_;
    Progress& p_;
    bool hasAll_ = false, skipErrors_ = false;
    Choice all_ = Choice::Skip;
    unsigned long long base_ = 0;
    int temp_ = 0;
};

std::wstring Short(const std::vector<std::wstring>& v) {
    if (v.empty()) return L"";
    return v.size() > 1 ? Tr(L"{0} and {1} more", LeafName(v[0]), v.size() - 1) : LeafName(v[0]);
}

}  // namespace

OpResult CopyItems(const std::vector<std::wstring>& src, const std::wstring& dest, Hooks& h, Progress& p) {
    Runner x(h, p);
    x.r.undo.title = Tr(L"Copy: {0}", Short(src));
    return x.Transfer(src, dest, false);
}
OpResult MoveItems(const std::vector<std::wstring>& src, const std::wstring& dest, Hooks& h, Progress& p) {
    Runner x(h, p);
    x.r.undo.title = Tr(L"Move: {0}", Short(src));
    return x.Transfer(src, dest, true);
}

OpResult DeleteItems(const std::vector<std::wstring>& src, bool permanent, Hooks& h, Progress& p) {
    OpResult r;
    r.undo.title = Tr(L"Delete: {0}", Short(src));
    p.totalItems = (int)src.size();
    HRESULT hr = ShellDelete(src, permanent, h.owner, p, r.undo.steps);
    for (auto& s : src) ++(Gone(s) ? r.done : r.skipped);  // trust the disk, not the return code
    r.cancelled = p.cancel;
    if (r.skipped && !r.cancelled)
        r.note = Tr(L"Some items could not be deleted. They may be in use, or you may lack permission.") +
                 (FAILED(hr) ? L" (0x" + [&] { wchar_t b[16]; swprintf(b, 16, L"%08lX", (unsigned long)hr); return std::wstring(b); }() + L")" : L"");
    return r;
}

std::wstring CheckRename(const std::wstring& path, const std::wstring& name) {
    if (std::wstring why = CheckName(name); !why.empty()) return why;
    const std::wstring dst = JoinPath(ParentPath(path), name);
    return !SamePath(path, dst) && Stat(dst).exists() ? Tr(L"This name already exists: {0}", name) : L"";
}

OpResult RenameItem(const std::wstring& path, const std::wstring& name, Hooks& h) {
    Progress p;
    Runner x(h, p);
    x.r.undo.title = Tr(L"Rename: {0}", LeafName(path));
    std::wstring dst = JoinPath(ParentPath(path), name);
    if (dst == path) return x.Finish();
    x.r.note = CheckRename(path, name);
    if (!x.r.note.empty()) { x.r.skipped = 1; return x.Finish(); }
    while (!MoveFileExW(ToApiPath(path).c_str(), ToApiPath(dst).c_str(), 0))
        if (!x.Retry(path, GetLastError())) return x.Finish();
    x.Record(UndoStep::Moved, path, dst);
    x.r.done = 1;
    return x.Finish();
}

OpResult RenameMany(const std::wstring& dir, const std::vector<std::pair<std::wstring, std::wstring>>& names, Hooks& h, Progress& p) {
    Runner x(h, p);
    x.r.undo.title = Tr(L"Rename {0} {0:file|files}", names.size());
    p.totalItems = (int)names.size();
    auto lower = [](std::wstring s) { CharLowerBuffW(s.data(), (DWORD)s.size()); return s; };
    auto move = [](const std::wstring& a, const std::wstring& b) {
        return MoveFileExW(ToApiPath(a).c_str(), ToApiPath(b).c_str(), 0) ? 0 : GetLastError();
    };
    std::set<std::wstring> wanted;
    for (auto& n : names) wanted.insert(lower(n.second));
    // A file that holds the new name of another one steps aside first.
    std::vector<std::wstring> now;
    for (size_t i = 0; i < names.size(); ++i) {
        std::wstring a = JoinPath(dir, names[i].first);
        now.push_back(a);
        if (x.stopped() || lower(names[i].first) == lower(names[i].second) || !wanted.count(lower(names[i].first))) continue;
        std::wstring tmp = UniquePath(JoinPath(dir, L"~hdir" + std::to_wstring(GetCurrentProcessId()) + L"_r" + std::to_wstring(i) + L".tmp"));
        DWORD e;
        while ((e = move(a, tmp)) && x.Retry(a, e)) {}
        if (e) { now[i].clear(); continue; }
        x.Record(UndoStep::Moved, a, tmp);
        now[i] = tmp;
    }
    std::vector<size_t> stuck;
    for (size_t i = 0; i < names.size(); ++i) {
        if (now[i].empty()) continue;
        std::wstring a = JoinPath(dir, names[i].first), b = JoinPath(dir, names[i].second);
        p.SetCurrent(names[i].second);
        DWORD e = x.stopped() ? ERROR_CANCELLED : 0;
        if (!e) while ((e = move(now[i], b)) && x.Retry(a, e)) {}
        if (!e) {
            x.Record(UndoStep::Moved, now[i], b);
            ++x.r.done;
            ++p.items;
        } else if (now[i] != a) {
            stuck.push_back(i);
        }
    }
    for (size_t i : stuck) {  // back to the old name, or close to it if another file has that name now
        std::wstring b = UniquePath(JoinPath(dir, names[i].first));
        if (!move(now[i], b)) x.Record(UndoStep::Moved, now[i], b);
        else x.Note(Tr(L"A file was left with a temporary name: {0}", LeafName(now[i])));
    }
    return x.Finish();
}

OpResult SyncItems(const std::vector<SyncOp>& ops, Hooks& h, Progress& p) {
    Runner x(h, p);
    x.r.undo.title = Tr(L"Synchronize folders");
    auto unchanged = [&](const SyncOp& o) {
        FileInfo n = Stat(o.dst);
        bool same = n.exists() == o.expect.exists() && (!n.exists() || (n.isDir() == o.expect.isDir() && n.link == o.expect.link &&
                    (n.isDir() || (n.size == o.expect.size && !CompareFileTime(&n.mtime, &o.expect.mtime)))));
        if (!same) { ++x.r.skipped; x.Note(Tr(L"Skipped an item that changed after the comparison: {0}", LeafName(o.dst))); }
        return same;
    };
    std::vector<std::wstring> gone;
    for (auto& o : ops)
        if (o.remove) { if (unchanged(o)) gone.push_back(o.dst); }
        else { FileInfo i = Stat(o.src); ++p.totalItems; if (!i.isDir()) p.totalBytes += i.size; }
    p.totalItems += (int)gone.size();
    std::map<std::wstring, RoomNeeded> room;  // the two folders can be on different drives
    for (auto& o : ops) {
        if (o.remove) continue;
        std::wstring root = o.dst;
        while (!IsRoot(root)) root = ParentPath(root);
        FileInfo i = Stat(o.src);
        if (i.exists() && !i.isDir()) room[root].Add(i.size, o.expect.exists() && !o.expect.isDir() ? o.expect.size : 0);
    }
    for (auto& [root, n] : room)
        if (!HasRoom(root, (unsigned long long)n.peak, [&, &n = n](RoomNeeded& x) { x = n; }, h, p, x.r)) return x.Finish();
    for (auto& o : ops) {
        if (x.stopped()) break;
        if (o.remove) continue;
        p.SetCurrent(LeafName(o.src));
        DWORD err = 0;
        FileInfo s;
        while (s = Stat(o.src, &err), !s.exists() && x.Retry(o.src, err)) {}
        if (!s.exists()) continue;
        if (s.isDir()) { if (x.EnsureDir(o.dst)) x.Done(); continue; }
        if (!unchanged(o)) continue;
        if (!x.EnsureDir(ParentPath(o.dst))) continue;
        x.File(o.src, o.dst, s, false, true, o.expect.exists());
    }
    if (!gone.empty() && !x.stopped()) {
        int items = p.items;
        std::vector<UndoStep> bin;
        ShellDelete(gone, false, h.owner, p, bin);
        p.items = items;  // the shell counted on its own
        for (auto& s : bin) x.r.undo.steps.push_back(s);
        for (auto& g : gone) {
            if (Gone(g)) x.Done();
            else if (!x.stopped()) { ++x.r.skipped; x.Note(Tr(L"Could not delete: {0}", LeafName(g))); }
        }
    }
    return x.Finish();
}

OpResult MakeFolder(const std::wstring& dir, const std::wstring& name, Hooks& h) {
    Progress p;
    Runner x(h, p);
    x.r.undo.title = Tr(L"New folder: {0}", name);
    x.r.note = CheckName(name);
    std::wstring path = JoinPath(dir, name);
    if (x.r.note.empty() && Stat(path).exists()) x.r.note = Tr(L"This name already exists: {0}", name);
    if (!x.r.note.empty()) { x.r.skipped = 1; return x.Finish(); }
    while (!CreateDirectoryW(ToApiPath(path).c_str(), nullptr))
        if (!x.Retry(path, GetLastError())) return x.Finish();
    x.Record(UndoStep::CreatedDir, path);
    x.r.done = 1;
    return x.Finish();
}

OpResult MakeFile(const std::wstring& dir, const std::wstring& name, Hooks& h) {
    Progress p;
    Runner x(h, p);
    x.r.undo.title = Tr(L"New file: {0}", name);
    x.r.note = CheckName(name);
    if (!x.r.note.empty()) { x.r.skipped = 1; return x.Finish(); }
    std::wstring path = JoinPath(dir, name);
    for (;;) {
        // CREATE_NEW: a file that is already there is never emptied.
        HANDLE f = CreateFileW(ToApiPath(path).c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) { CloseHandle(f); break; }
        DWORD e = GetLastError();
        if (e == ERROR_FILE_EXISTS || Stat(path).exists()) {
            x.r.skipped = 1;
            x.r.note = Tr(L"This name already exists: {0}", name);
            return x.Finish();
        }
        if (!x.Retry(path, e)) return x.Finish();
    }
    x.Record(UndoStep::CreatedTree, path);
    x.r.done = 1;
    return x.Finish();
}

OpResult Undo(const UndoRecord& rec, Hooks& h, Progress& p) {
    Runner x(h, p);
    p.totalItems = (int)rec.steps.size();
    auto& v = rec.steps;
    size_t i = v.size();
    while (i > 0 && !x.stopped()) {
        --i;
        const UndoStep& s = v[i];
        p.SetCurrent(LeafName(s.a));
        switch (s.kind) {
            case UndoStep::CreatedTree: {
                std::vector<std::wstring> run;  // neighbours together: one shell call is much faster
                for (;; --i) {
                    if (Stat(v[i].a).exists()) run.push_back(v[i].a);
                    if (i == 0 || v[i - 1].kind != UndoStep::CreatedTree) break;
                }
                if (run.empty()) break;
                std::vector<UndoStep> gone;
                ShellDelete(run, false, h.owner, p, gone);
                for (auto& f : run) {
                    if (!Gone(f)) { ++x.r.skipped; x.Note(Tr(L"Could not undo: {0}", LeafName(f))); }
                    else ++x.r.done;
                }
                break;
            }
            case UndoStep::CreatedDir:
                SetFileAttributesW(ToApiPath(s.a).c_str(), FILE_ATTRIBUTE_NORMAL);
                if (RemoveDirectoryW(ToApiPath(s.a).c_str()) || !Stat(s.a).exists()) ++x.r.done;
                else { ++x.r.skipped; x.Note(Tr(L"Kept a folder that is not empty: {0}", LeafName(s.a))); }
                break;
            case UndoStep::RemovedDir:
                if (Stat(s.a).isDir() || CreateDirectoryW(ToApiPath(s.a).c_str(), nullptr)) ++x.r.done;
                else { ++x.r.skipped; x.Note(Tr(L"Could not create the folder again: {0}", LeafName(s.a))); }
                break;
            case UndoStep::Moved: x.Entry(s.b, s.a, true, true); break;
            case UndoStep::Recycled: {
                HRESULT hr = ShellRestore(s.b, UniquePath(s.a));
                if (SUCCEEDED(hr)) ++x.r.done;
                else { ++x.r.skipped; x.Note(Tr(L"Could not restore from the Recycle Bin: {0}", LeafName(s.a))); }
                break;
            }
        }
        p.items = (int)(v.size() - i);
    }
    OpResult r = x.Finish();
    r.undo = {};  // an undo is not itself undoable
    if (r.cancelled) {  // what is left can be undone later
        if (i < v.size() && v[i].kind == UndoStep::Moved && Stat(v[i].b).exists()) ++i;
        r.undo = {rec.title, {v.begin(), v.begin() + i}};
    }
    return r;
}

}  // namespace core
