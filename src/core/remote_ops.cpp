#include "core/remote_ops.h"

#include <bcrypt.h>

#include <algorithm>
#include <map>

#include "core/i18n.h"
#include "core/path_util.h"
#include "core/remote.h"

namespace core {

std::wstring CheckRemoteName(const std::wstring& n) {
    if (n.empty() || n == L"." || n == L"..") return Tr(L"Enter a name.");
    if (n.find(L'/') != std::wstring::npos) return Tr(L"A name on a server cannot contain /");
    for (wchar_t c : n) if (c < 32) return Tr(L"The name contains a character that is not allowed.");
    if (ToUtf8(n).size() > 255) return Tr(L"The name is too long.");
    return L"";
}

std::wstring LocalName(const std::wstring& name) {
    std::wstring n = name;
    for (auto& c : n) if (c < 32 || wcschr(L"\\/:*?\"<>|", c)) c = L'_';
    if (n.size() > 200) {  // the end tells the type
        size_t dot = n.find_last_of(L'.');
        std::wstring ext = dot != std::wstring::npos && n.size() - dot < 20 ? n.substr(dot) : L"";
        n = n.substr(0, 200 - ext.size()) + ext;
    }
    for (size_t i = n.size(); i-- > 0 && (n[i] == L' ' || n[i] == L'.');) n[i] = L'_';
    if (n.empty() || !CheckName(n).empty()) n = L"_" + n;
    return n;
}

namespace {

using ull = unsigned long long;

std::wstring Random() {
    unsigned char r[6]{};
    BCryptGenRandom(nullptr, r, sizeof r, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    std::wstring s = L"~hdir";
    for (unsigned char c : r) { s += L"0123456789abcdef"[c >> 4]; s += L"0123456789abcdef"[c & 15]; }
    return s + L".tmp";
}

struct Node {
    RemoteEntry e;
    std::vector<Node> kids;
};

FileInfo Info(const RemoteEntry& e) {
    FileInfo i;
    i.attr = e.isDir() ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    i.size = e.size;
    i.mtime = e.mtime;
    i.link = e.link;
    return i;
}

struct File {
    HANDLE h = INVALID_HANDLE_VALUE;
    ~File() { Close(); }
    void Close() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); h = INVALID_HANDLE_VALUE; }
};

class Runner {
public:
    Runner(const std::wstring& base, Hooks& h, Progress& p) : base_(base), h_(h), p_(p), lease_(base, &p.cancel) {}
    OpResult r;

    bool stopped() {
        if (p_.cancel) r.cancelled = true;
        return r.cancelled;
    }
    void Note(const std::wstring& s) { if (r.note.empty()) r.note = s; }
    void Done() { ++r.done; ++p_.items; }

    // true: try again. false: leave this item out, or the whole operation was cancelled.
    bool Retry(const std::wstring& path, const Status& st) {
        if (st.code == ERROR_CANCELLED) r.cancelled = true;  // also a password that the user did not want to give
        if (stopped()) return false;
        if (!skipErrors_) {
            h_.why = st.text;
            Answer a = h_.error ? h_.error(path, st.code) : Answer{};
            h_.why.clear();
            if (a.choice == Choice::Retry) return true;
            if (a.choice == Choice::Cancel) { r.cancelled = true; return false; }
            skipErrors_ = a.all;
        }
        ++r.skipped;
        return false;
    }
    // Does something on the server until it works or the user gives up.
    template <class F>
    bool Try(const std::wstring& path, F f) {
        for (;;) {
            if (stopped()) return false;
            Status st = lease_.Open();
            if (!st) st = f(lease_.fs(), lease_.fs().Encode(RemotePart(path)));
            if (!st) return true;
            if (!Retry(path, st)) return false;
        }
    }

    // ---- Lists ----

    // That of a folder on the server, read once and kept up to date here.
    std::vector<RemoteEntry>* Folder(const std::wstring& dir) {
        if (auto i = folders_.find(dir); i != folders_.end()) return &i->second;
        std::vector<RemoteEntry> v;
        if (!Try(dir, [&](RemoteFs& f, const std::string& d) { v.clear(); return f.List(d, v); })) return nullptr;
        return &(folders_[dir] = std::move(v));
    }
    static RemoteEntry* Find(std::vector<RemoteEntry>& v, const std::wstring& name) {
        for (auto& e : v) if (e.name == name) return &e;
        return nullptr;
    }

    // The entries with those names in the panel, with all that is in them.
    bool Collect(const std::vector<std::wstring>& src, std::vector<std::pair<std::wstring, Node>>& out) {
        for (auto& s : src) {
            if (stopped()) return false;
            p_.SetCurrent(LeafName(s));
            auto* v = Folder(ParentPath(s));
            if (!v) return false;
            RemoteEntry* e = Find(*v, LeafName(s));
            if (!e) {
                if (!Retry(s, {ERROR_FILE_NOT_FOUND, L""}) && r.cancelled) return false;
                continue;
            }
            Node n{*e, {}};
            if (!Scan(s, n, 0)) return false;
            out.push_back({s, std::move(n)});
        }
        return true;
    }
    bool Scan(const std::wstring& path, Node& n, int depth) {
        if (stopped()) return false;
        if (!n.e.isDir() || n.e.link) {
            ++p_.totalItems;
            if (!n.e.isDir()) p_.totalBytes += n.e.size;
            return true;
        }
        ++p_.totalItems;
        if (depth > 200) { ++r.skipped; return true; }  // a server that makes folders up
        std::vector<RemoteEntry> v;
        p_.SetCurrent(LeafName(path));
        if (!Try(path, [&](RemoteFs& f, const std::string& d) { v.clear(); return f.List(d, v); })) {
            n.kids.clear();
            unread_.push_back(path);
            return !r.cancelled;
        }
        for (auto& e : v) {
            n.kids.push_back({std::move(e), {}});
            if (!Scan(JoinPath(path, n.kids.back().e.name), n.kids.back(), depth + 1)) return false;
        }
        return true;
    }

    // ---- Down ----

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
            if (!Retry(dir, {e, L""})) return false;
        }
    }
    void Record(UndoStep::Kind k, const std::wstring& a) { r.undo.steps.push_back({k, a, L""}); }

    // What to do with a name that is taken. false: nothing.
    bool Ask(Conflict c, bool& overwrite, bool& both) {
        Choice ch;
        if (hasAll_ && (all_ != Choice::Overwrite || c.canOverwrite)) ch = all_;
        else {
            Answer a = h_.conflict ? h_.conflict(c) : Answer{};
            ch = a.choice;
            if (a.all) { hasAll_ = true; all_ = ch; }
        }
        if (ch == Choice::Cancel) { r.cancelled = true; return false; }
        if (ch == Choice::KeepBoth) both = true;
        else if (ch == Choice::Overwrite && c.canOverwrite) overwrite = true;
        else { ++r.skipped; return false; }
        return true;
    }

    // record: false inside a folder that is recorded as a whole.
    void Down(const std::wstring& src, const Node& n, const std::wstring& dir, bool record) {
        if (stopped()) return;
        p_.SetCurrent(n.e.name);
        if (n.e.isDir() && n.e.link) {  // it may lead to a folder that it is in itself
            ++r.skipped;
            Note(Tr(L"Skipped a linked folder: {0}", n.e.name));
            return;
        }
        std::wstring dst = JoinPath(dir, LocalName(n.e.name));
        bool overwrite = false, both = false, merge = false;
        if (FileInfo d = Stat(dst); d.exists()) {
            merge = n.e.isDir() && d.isDir() && !d.link;
            if (!merge && !Ask({src, dst, Info(n.e), d, !n.e.isDir() && !d.isDir()}, overwrite, both)) { p_.bytes += n.e.isDir() ? 0 : n.e.size; return; }
            if (both) dst = UniquePath(dst);
        }
        if (!n.e.isDir()) return DownFile(src, n.e, dst, overwrite, record);
        while (!merge && !CreateDirectoryW(ToApiPath(dst).c_str(), nullptr)) {
            DWORD e = GetLastError();
            if (e == ERROR_ALREADY_EXISTS) return Down(src, n, dir, record);
            if (!Retry(dst, {e, L""})) return;
        }
        if (!merge && record) Record(UndoStep::CreatedTree, dst);
        for (auto& k : n.kids) Down(JoinPath(src, k.e.name), k, dst, record && merge);
        if (!stopped() && std::find(unread_.begin(), unread_.end(), src) == unread_.end()) Done();
    }

    void DownFile(const std::wstring& src, const RemoteEntry& e, std::wstring dst, bool overwrite, bool record) {
        ull base = p_.bytes;
        std::wstring tmp = JoinPath(ParentPath(dst), Random());
        bool ok = Try(src, [&](RemoteFs& f, const std::string& path) -> Status {
            File out;
            out.h = CreateFileW(ToApiPath(tmp).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (out.h == INVALID_HANDLE_VALUE) return {GetLastError(), L""};
            p_.bytes = base;
            ull got = 0;
            Status st = f.Get(path, [&](const char* b, size_t n) -> DWORD {
                if (p_.cancel) return ERROR_CANCELLED;
                DWORD k = 0;
                if (!WriteFile(out.h, b, (DWORD)n, &k, nullptr) || k != n) { DWORD x = GetLastError(); return x ? x : ERROR_WRITE_FAULT; }
                got += n;
                p_.bytes += n;
                return 0;
            });
            // A connection that ends early can look like the end of the file. A file that has grown is complete.
            if (!st && e.sized && got < e.size) st = {ERR_REMOTE, Tr(L"The file arrived incomplete.")};
            if (!st && (e.mtime.dwLowDateTime || e.mtime.dwHighDateTime)) SetFileTime(out.h, nullptr, nullptr, &e.mtime);
            out.Close();
            if (!st && !Publish(tmp, dst, overwrite)) {
                DWORD x = GetLastError();
                st = {x, L""};
                if (!overwrite && (x == ERROR_ALREADY_EXISTS || x == ERROR_FILE_EXISTS)) {  // appeared just now
                    dst = UniquePath(dst);
                    if (Publish(tmp, dst, false)) st = {};
                }
            }
            if (st) DeleteFileW(ToApiPath(tmp).c_str());
            return st;
        });
        p_.bytes = base + std::max<ull>(e.size, ok ? p_.bytes - base : 0);
        if (!ok) return;
        r.overwritten += overwrite;
        if (record && !overwrite) Record(UndoStep::CreatedTree, dst);
        last = dst;
        Done();
    }
    static bool Publish(const std::wstring& tmp, const std::wstring& dst, bool overwrite) {
        std::wstring d = ToApiPath(dst);
        DWORD old = overwrite ? GetFileAttributesW(d.c_str()) : INVALID_FILE_ATTRIBUTES;
        bool ro = old != INVALID_FILE_ATTRIBUTES && (old & FILE_ATTRIBUTE_READONLY);
        if (ro) SetFileAttributesW(d.c_str(), old & ~FILE_ATTRIBUTE_READONLY);
        if (MoveFileExW(ToApiPath(tmp).c_str(), d.c_str(), overwrite ? MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH : 0)) return true;
        DWORD e = GetLastError();
        if (ro) SetFileAttributesW(d.c_str(), old);
        SetLastError(e);
        return false;
    }

    // ---- Up ----

    void Count(const std::wstring& path) {
        FileInfo i = Stat(path);
        if (p_.cancel || !i.exists()) return;
        ++p_.totalItems;
        if (!i.isDir()) p_.totalBytes += i.size;
        else if (!i.link) for (auto& e : ListDirectory(path, {true, false}, &p_.cancel).entries) Count(JoinPath(path, e.name));
    }

    void Up(const std::wstring& src, const std::wstring& dir) {
        std::wstring name = LeafName(src);
        for (;;) {
            if (stopped()) return;
            p_.SetCurrent(name);
            DWORD err = 0;
            FileInfo s = Stat(src, &err);
            if (!s.exists()) { if (Retry(src, {err, L""})) continue; return; }
            if (s.isDir() && s.link) {
                ++r.skipped;
                return Note(Tr(L"Skipped a linked folder: {0}", name));
            }
            auto* there = Folder(dir);
            if (!there) return;
            RemoteEntry* d = Find(*there, name);
            if (!d)  // on a server that runs Windows, another spelling is the same file
                for (auto& e : *there) {
                    if (CompareStringOrdinal(e.name.c_str(), -1, name.c_str(), -1, TRUE) != CSTR_EQUAL) continue;
                    bool yes = false;
                    if (!Try(JoinPath(dir, name), [&](RemoteFs& f, const std::string& p) { return f.Exists(p, yes); })) return;
                    if (yes) d = &e;
                    break;
                }
            bool overwrite = false, both = false;
            int mode = -1;
            if (d && !(s.isDir() && d->isDir())) {
                // A link is not replaced: that would cut it off from what it leads to.
                if (!Ask({src, JoinPath(dir, d->name), s, Info(*d), !s.isDir() && !d->isDir() && !d->link}, overwrite, both)) { p_.bytes += s.isDir() ? 0 : s.size; return; }
                if (both) { name = Unique(*there, name, s.isDir()); d = nullptr; }
                else { mode = d->mode; name = d->name; }
            }
            std::wstring dst = JoinPath(dir, name);
            if (!s.isDir()) return UpFile(src, s, dir, name, overwrite, mode);
            if (d) dst = JoinPath(dir, d->name);
            else {
                if (!Try(dst, [](RemoteFs& f, const std::string& p) { return f.MakeDir(p); })) return;
                RemoteEntry e;
                e.name = name;
                e.attr = FILE_ATTRIBUTE_DIRECTORY;
                there->push_back(e);
                folders_[dst];  // empty, as it is new
            }
            ListResult in = ListDirectory(src, {true, false}, &p_.cancel);
            if (in.error && !stopped()) { if (Retry(src, {in.error, L""})) continue; return; }
            for (auto& e : in.entries) Up(JoinPath(src, e.name), dst);
            if (!stopped()) Done();
            return;
        }
    }
    static std::wstring Unique(std::vector<RemoteEntry>& v, std::wstring name, bool dir) {
        size_t dot = dir ? std::wstring::npos : name.find_last_of(L'.');
        std::wstring ext = dot != std::wstring::npos && dot > 0 ? name.substr(dot) : L"";
        name.resize(name.size() - ext.size());
        for (int i = 2;; ++i) {
            std::wstring n = name + L" (" + std::to_wstring(i) + L")" + ext;
            if (std::none_of(v.begin(), v.end(), [&](auto& e) { return CompareStringOrdinal(e.name.c_str(), -1, n.c_str(), -1, TRUE) == CSTR_EQUAL; })) return n;
        }
    }

    void UpFile(const std::wstring& src, const FileInfo& s, const std::wstring& dir, const std::wstring& name, bool overwrite, int mode) {
        ull base = p_.bytes;
        std::wstring dst = JoinPath(dir, name);
        bool ok = Try(dst, [&](RemoteFs& f, const std::string& path) -> Status {
            File in;
            in.h = CreateFileW(ToApiPath(src).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
            if (in.h == INVALID_HANDLE_VALUE) { DWORD e = GetLastError(); return {e, LeafName(src) + L": " + SystemText(e)}; }
            p_.bytes = base;
            std::wstring tmp = JoinPath(dir, Random());
            std::string t = f.Encode(RemotePart(tmp));
            Status st = f.Put(t, [&](char* b, size_t n, size_t& got) -> DWORD {
                DWORD k = 0;
                got = 0;
                if (p_.cancel) return ERROR_CANCELLED;
                if (!ReadFile(in.h, b, (DWORD)n, &k, nullptr)) return GetLastError();
                got = k;
                p_.bytes += k;
                return 0;
            });
            if (!st) f.SetMeta(t, &s.mtime, mode);
            bool there = false;
            if (!st && !overwrite) {  // long after the folder was read: do not replace what came meanwhile
                st = f.Exists(path, there);
                if (!st && there) st = {ERROR_FILE_EXISTS, Tr(L"A file with this name has appeared on the server meanwhile.")};
            }
            if (!st) st = overwrite ? Replace(f, t, path, dir) : f.Rename(t, path, false);
            if (st) RemoveTemp(tmp, st);
            return st;
        });
        p_.bytes = base + s.size;
        if (!ok) return;
        r.overwritten += overwrite;
        if (auto* v = Folder(dir)) {
            RemoteEntry* e = Find(*v, name);
            if (!e) { v->push_back({}); e = &v->back(); e->name = name; }
            e->size = s.size;
            e->mtime = s.mtime;
            e->attr = FILE_ATTRIBUTE_NORMAL;
        }
        Done();
    }

    static std::wstring SystemText(DWORD err) {
        wchar_t b[512];
        DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, err, CurrentLanguage().windows, b, 512, nullptr);
        if (!n) n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, err, 0, b, 512, nullptr);
        std::wstring s(b, n);
        return s.substr(0, s.find_first_of(L"\r\n"));
    }

    // Most servers let a new name take the place of an old file. Where not, the old file steps aside first, and comes
    // back when that does not work: at every moment, one of the two is there complete.
    Status Replace(RemoteFs& f, const std::string& tmp, const std::string& dst, const std::wstring& dir) {
        Status st = f.Rename(tmp, dst, true);
        if (!st || f.broken) return st;
        std::wstring aside = JoinPath(dir, Random());
        std::string a = f.Encode(RemotePart(aside));
        if (f.Rename(dst, a, false)) return st;
        st = f.Rename(tmp, dst, false);
        if (st) {
            if (f.broken || f.Rename(a, dst, false)) st.text += (st.text.empty() ? L"" : L"\n") + Tr(L"The old file is on the server as {0}.", LeafName(aside));
            return st;
        }
        if (f.RemoveFile(a)) Note(Tr(L"The old file is on the server as {0}.", LeafName(aside)));
        return {};
    }

    // Also after a cancel and over a new connection, so that nothing unfinished is left behind.
    void RemoveTemp(const std::wstring& tmp, const Status& st) {
        if (st.code == ERR_REMOTE_TRUST) return;
        std::atomic<bool> stop{false};
        Status gone;
        if (!lease_.fs().broken) {
            lease_.fs().cancel = &stop;
            gone = lease_.fs().RemoveFile(lease_.fs().Encode(RemotePart(tmp)));
            lease_.fs().cancel = &p_.cancel;
        }
        if (lease_.fs().broken) {
            RemoteLease again(base_, &stop);
            if (!(gone = again.Open())) gone = again.fs().RemoveFile(again.fs().Encode(RemotePart(tmp)));
        }
        if (gone.code && gone.code != ERROR_FILE_NOT_FOUND && gone.code != ERR_REMOTE) Note(Tr(L"An unfinished file is left on the server: {0}", LeafName(tmp)));
    }

    // ---- Others ----

    bool Remove(const std::wstring& path, const Node& n) {
        if (stopped()) return false;
        p_.SetCurrent(n.e.name);
        bool dir = n.e.isDir() && !n.e.link, all = std::find(unread_.begin(), unread_.end(), path) == unread_.end();
        for (auto& k : n.kids) all &= Remove(JoinPath(path, k.e.name), k);
        if (!all || stopped()) return false;  // what is in it was left out, so it stays as well
        if (!Try(path, [&](RemoteFs& f, const std::string& s) { return dir ? f.RemoveDir(s) : f.RemoveFile(s); })) return false;
        Done();
        return true;
    }

    std::wstring last;  // the latest file that was downloaded

private:
    std::wstring base_;
    Hooks& h_;
    Progress& p_;
    RemoteLease lease_;
    std::map<std::wstring, std::vector<RemoteEntry>> folders_;
    std::vector<std::wstring> unread_;
    bool hasAll_ = false, skipErrors_ = false;
    Choice all_ = Choice::Skip;
};

std::wstring Short(const std::vector<std::wstring>& v) {
    if (v.empty()) return L"";
    return v.size() > 1 ? Tr(L"{0} and {1} more", LeafName(v[0]), v.size() - 1) : LeafName(v[0]);
}

}  // namespace

static void Measure(const Node& n, const std::wstring& dir, RoomNeeded& room) {
    std::wstring dst = JoinPath(dir, LocalName(n.e.name));
    if (!n.e.isDir()) return room.AddFile(n.e.size, dst);
    for (auto& k : n.kids) Measure(k, dst, room);
}

OpResult Download(const std::vector<std::wstring>& src, const std::wstring& dest, Hooks& h, Progress& p) {
    if (src.empty()) return {};
    Runner x(RemoteBase(src[0]), h, p);
    x.r.undo.title = Tr(L"Download: {0}", Short(src));
    std::vector<std::pair<std::wstring, Node>> v;
    if (!x.Collect(src, v) || v.empty()) return std::move(x.r);
    auto exact = [&](RoomNeeded& n) { for (auto& [path, node] : v) Measure(node, dest, n); };
    if (HasRoom(dest, p.totalBytes, exact, h, p, x.r) && x.EnsureDir(dest))
        for (auto& [path, n] : v) x.Down(path, n, dest, true);
    return std::move(x.r);
}

OpResult Upload(const std::vector<std::wstring>& src, const std::wstring& dest, Hooks& h, Progress& p) {
    Runner x(RemoteBase(dest), h, p);
    for (auto& s : src) x.Count(s);
    for (auto& s : src) {
        if (x.stopped()) break;
        x.Up(s, dest);
    }
    return std::move(x.r);
}

OpResult RemoteDelete(const std::vector<std::wstring>& src, Hooks& h, Progress& p) {
    if (src.empty()) return {};
    Runner x(RemoteBase(src[0]), h, p);
    std::vector<std::pair<std::wstring, Node>> v;
    if (x.Collect(src, v)) {
        p.totalBytes = 0;  // the progress is that of the number
        for (auto& [path, n] : v) x.Remove(path, n);
    }
    return std::move(x.r);
}

OpResult RemoteRename(const std::wstring& path, const std::wstring& name, Hooks& h, Progress& p) {
    Runner x(RemoteBase(path), h, p);
    std::wstring to = JoinPath(ParentPath(path), name);
    if (to == path) return {};
    bool there = false;
    if (x.Try(path, [&](RemoteFs& f, const std::string& from) {
            std::string t = f.Encode(RemotePart(to));
            if (CompareStringOrdinal(to.c_str(), -1, path.c_str(), -1, TRUE) != CSTR_EQUAL) {
                if (Status st = f.Exists(t, there)) return st;
            } else {
                // Only upper and lower case differ. A server that runs Windows would find the file itself, so
                // the list tells whether there is another one of exactly that name.
                std::vector<RemoteEntry> v;
                if (Status st = f.List(f.Encode(RemotePart(ParentPath(path))), v)) return st;
                there = Runner::Find(v, LeafName(to)) != nullptr;
            }
            return there ? Status{} : f.Rename(from, t, false);
        })) {
        if (there) { ++x.r.skipped; x.Note(Tr(L"This name already exists: {0}", name)); }
        else x.Done();
    }
    return std::move(x.r);
}

OpResult RemoteMakeFolder(const std::wstring& dir, const std::wstring& name, Hooks& h, Progress& p) {
    Runner x(RemoteBase(dir), h, p);
    if (x.Try(JoinPath(dir, name), [](RemoteFs& f, const std::string& s) { return f.MakeDir(s); })) x.Done();
    return std::move(x.r);
}

OpResult DownloadTemp(const std::wstring& src, const std::wstring& dir, std::wstring& file, Hooks& h, Progress& p) {
    Runner x(RemoteBase(src), h, p);
    std::vector<std::pair<std::wstring, Node>> v;
    if (!x.Collect({src}, v) || v.empty() || v[0].second.e.isDir() || !x.EnsureDir(dir)) return std::move(x.r);
    x.Down(src, v[0].second, dir, false);
    file = x.last;
    if (!file.empty()) {
        HANDLE z = CreateFileW((ToApiPath(file) + L":Zone.Identifier").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        DWORD k;
        if (z != INVALID_HANDLE_VALUE) {
            WriteFile(z, "[ZoneTransfer]\r\nZoneId=3\r\n", 26, &k, nullptr);
            CloseHandle(z);
        }
    }
    return std::move(x.r);
}

}  // namespace core
