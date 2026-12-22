#include "core/zip.h"

#include <zlib.h>

#include <algorithm>
#include <map>
#include <mutex>
#include <set>

#include "core/archive.h"
#include "core/i18n.h"
#include "core/inflate64.h"
#include "core/path_util.h"
#include "core/zip_crypto.h"

namespace core {
using ull = unsigned long long;
using Bytes = std::vector<unsigned char>;

namespace {

unsigned U2(const unsigned char* p) { return p[0] | p[1] << 8; }
unsigned U4(const unsigned char* p) { return U2(p) | (unsigned)U2(p + 2) << 16; }
ull U8(const unsigned char* p) { return U4(p) | (ull)U4(p + 4) << 32; }

struct File {
    HANDLE h = INVALID_HANDLE_VALUE;
    File() = default;
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    ~File() { Close(); }
    void Close() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); h = INVALID_HANDLE_VALUE; }
    bool ok() const { return h != INVALID_HANDLE_VALUE; }
    DWORD OpenRead(const std::wstring& p) {
        h = CreateFileW(ToApiPath(p).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                        OPEN_EXISTING, 0, nullptr);
        return ok() ? 0 : GetLastError();
    }
    bool Read(ull at, void* b, size_t n) {
        OVERLAPPED o{};
        o.Offset = (DWORD)at;
        o.OffsetHigh = (DWORD)(at >> 32);
        DWORD got = 0;
        return ReadFile(h, b, (DWORD)n, &got, &o) && got == n;
    }
    DWORD Write(const void* b, size_t n) {
        DWORD put = 0;
        if (!WriteFile(h, b, (DWORD)n, &put, nullptr)) return GetLastError();
        return put == n ? 0 : ERROR_DISK_FULL;
    }
};

std::wstring Lower(std::wstring s) {
    CharLowerBuffW(s.data(), (DWORD)s.size());
    return s;
}

std::wstring ToWide(const std::string& s, UINT cp, DWORD flags) {
    int n = MultiByteToWideChar(cp, flags, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(std::max(0, n), L'\0');
    MultiByteToWideChar(cp, flags, s.data(), (int)s.size(), w.data(), n);
    return w;
}

// An archive can name its files anything, including "..\\..\\Windows\\x" or "C:\\x". Only plain
// relative paths come out of here, so extraction cannot leave the chosen folder.
std::wstring SafePath(const std::wstring& raw) {
    std::wstring out, part;
    for (size_t i = 0; i <= raw.size(); ++i) {
        wchar_t c = i < raw.size() ? raw[i] : L'/';
        if (c != L'/' && c != L'\\') { part += c < 32 || wcschr(L":*?\"<>|", c) ? L'_' : c; continue; }
        while (!part.empty() && (part.back() == L'.' || part.back() == L' ')) part.pop_back();  // "." and ".." vanish
        if (!part.empty()) {
            if (!CheckName(part).empty()) part = L"_" + part.substr(0, 200);  // CON, NUL, too long
            out += (out.empty() ? L"" : L"\\") + part;
        }
        part.clear();
    }
    return out;
}

FILETIME FromDos(unsigned date, unsigned time) {
    FILETIME l{}, u{};
    if (DosDateTimeToFileTime((WORD)date, (WORD)time, &l)) {
        SYSTEMTIME a{}, b{};
        FileTimeToSystemTime(&l, &a);
        TzSpecificLocalTimeToSystemTime(nullptr, &a, &b);
        SystemTimeToFileTime(&b, &u);
    }
    return u;
}

// The table of contents byte for byte, so that an archive can be written again without losing anything.
struct Toc {
    struct Record { size_t at, len; ZipEntry e; };
    Bytes raw, comment;
    std::vector<Record> records;  // every one, also those with odd or repeated names
    ull start = 0;                // its place in the file
    bool whole = false;           // all of it was understood, and it is not one part of several
};

DWORD ReadDirectory(const std::wstring& path, ull size, ZipFile& z, Toc* toc = nullptr) {
    File f;
    if (DWORD e = f.OpenRead(path)) return e;
    const DWORD bad = ERROR_FILE_CORRUPT;
    if (size < 22) return bad;
    Bytes tail((size_t)std::min<ull>(size, 65557));
    ull tailAt = size - tail.size();
    if (!f.Read(tailAt, tail.data(), tail.size())) return GetLastError();
    size_t i = tail.size() - 22;
    for (;; --i) {
        if (U4(&tail[i]) == 0x06054b50 && i + 22 + U2(&tail[i + 20]) <= tail.size()) break;
        if (!i) return bad;
    }
    ull end = tailAt + i, count = U2(&tail[i + 10]), len = U4(&tail[i + 12]), at = U4(&tail[i + 16]);
    if (count == 0xFFFF || len == 0xFFFFFFFF || at == 0xFFFFFFFF) {
        unsigned char loc[20], e64[56];
        if (end >= 20 && f.Read(end - 20, loc, 20) && U4(loc) == 0x07064b50) {
            ull p = U8(loc + 8);
            if (size < 56 || p > size - 56 || !f.Read(p, e64, 56) || U4(e64) != 0x06064b50) return bad;
            count = U8(e64 + 32);
            len = U8(e64 + 40);
            at = U8(e64 + 48);
            end = p;
        }
    }
    if (len > end || at > end - len) return bad;
    z.shift = end - len - at;
    if (len > (1ull << 31)) return ERROR_NOT_ENOUGH_MEMORY;
    Bytes d((size_t)len);
    if (len && !f.Read(z.shift + at, d.data(), d.size())) return GetLastError();

    std::map<std::wstring, size_t> seen;
    const unsigned disk = U2(&tail[i + 4]), disk0 = U2(&tail[i + 6]);
    bool parts = (disk && disk != 0xFFFF) || (disk0 && disk0 != 0xFFFF);
    ull read = 0;
    for (size_t p = 0; p + 46 <= d.size() && U4(&d[p]) == 0x02014b50; ++read) {
        const unsigned char* h = &d[p];
        size_t n = U2(h + 28), x = U2(h + 30), c = U2(h + 32);
        if (p + 46 + n + x + c > d.size()) return bad;
        ZipEntry e;
        e.flags = (unsigned short)U2(h + 8);
        e.method = (unsigned short)U2(h + 10);
        e.crc = U4(h + 16);
        e.packed = U4(h + 20);
        e.size = U4(h + 24);
        e.offset = U4(h + 42);
        e.dosTime = U2(h + 12);
        e.mtime = FromDos(U2(h + 14), U2(h + 12));
        std::string name((const char*)h + 46, n);
        std::wstring wide;
        if (e.flags & 0x800) wide = ToWide(name, CP_UTF8, 0);
        else {  // no mark: UTF-8 from some tools, the system code page (CP949) from most others
            wide = ToWide(name, CP_UTF8, MB_ERR_INVALID_CHARS);
            if (wide.empty() && n) wide = ToWide(name, CP_OEMCP, 0);
        }
        for (const unsigned char *q = h + 46 + n, *stop = q + x; q + 4 <= stop;) {
            unsigned id = U2(q), l = U2(q + 2);
            const unsigned char* v = q + 4;
            if (v + l > stop) break;
            if (id == 1) {  // ZIP64: only the fields that did not fit
                const unsigned char *w = v, *we = v + l;
                for (ull* t : {&e.size, &e.packed, &e.offset})
                    if (*t == 0xFFFFFFFF && w + 8 <= we) { *t = U8(w); w += 8; }
            } else if (id == 0x5455 && l >= 5 && (v[0] & 1)) {
                ull t = ((ull)(long long)(int)U4(v + 1) + 11644473600ull) * 10000000;
                e.mtime = {(DWORD)t, (DWORD)(t >> 32)};
            } else if (id == 0x7075 && l > 5 && v[0] == 1) {
                std::wstring u = ToWide(std::string((const char*)v + 5, l - 5), CP_UTF8, MB_ERR_INVALID_CHARS);
                if (!u.empty() && crc32(0, h + 46, (uInt)n) == U4(v + 1)) wide = u;
            }
            else if (id == 0x9901 && l >= 7 && e.method == 99 && v[4] >= 1 && v[4] <= 3) {
                e.aes = v[4];
                e.noCrc = U2(v) == 2;
                e.method = (unsigned short)U2(v + 5);
            }
            q = v + l;
        }
        e.dir = !wide.empty() && (wide.back() == L'/' || wide.back() == L'\\');
        e.path = SafePath(wide);
        if (toc) {
            toc->records.push_back({p, 46 + n + x + c, e});
            parts |= U2(h + 34) != 0 && U2(h + 34) != 0xFFFF;
        }
        p += 46 + n + x + c;
        if (e.path.empty()) continue;
        auto [it, fresh] = seen.try_emplace(Lower(e.path), z.entries.size());
        if (fresh) z.entries.push_back(std::move(e));
        else if (!e.dir && !z.entries[it->second].dir) z.entries[it->second] = std::move(e);  // the later one counts
    }
    if (toc) {
        toc->whole = !parts && (toc->records.size() & 0xFFFF) == (count & 0xFFFF);
        toc->start = z.shift + at;
        toc->comment.assign(&tail[i] + 22, &tail[i] + 22 + U2(&tail[i + 20]));
        toc->raw = std::move(d);
    }
    if (z.entries.empty() && count) return bad;
    z.partial = (read & 0xFFFF) != (count & 0xFFFF);  // old programs write only the lower half of a large number
    return 0;
}

bool KnownMethod(unsigned m) { return m == 0 || m == 8 || m == 9; }  // stored, Deflate, Deflate64

constexpr DWORD E_ENCRYPTED = 0x20000001, E_METHOD = 0x20000002, E_DAMAGED = 0x20000003,
                E_PASSWORD = 0x20000004, E_LINK = 0x20000005;  // ours, not Windows'

// Hands the content of one entry to write(bytes, count) and checks it. An encrypted one needs a password;
// E_PASSWORD: it is wrong. fits: it seems right, but E_DAMAGED can still mean that it is not.
template <class F>
DWORD Unpack(File& f, const ZipFile& z, const ZipEntry& e, F write, Progress& p, const std::string* password = nullptr, bool* fits = nullptr) {
    if (e.encrypted() && (!password || e.flags & 0x40)) return E_ENCRYPTED;
    if (!KnownMethod(e.method)) return E_METHOD;
    unsigned char h[30];
    ull at = z.shift + e.offset;
    if (!f.Read(at, h, 30) || U4(h) != 0x04034b50) return E_DAMAGED;
    at += 30 + U2(h + 26) + U2(h + 28);
    ull left = e.packed, made = 0;
    std::unique_ptr<ZipCipher> cipher;
    if (e.encrypted()) {
        unsigned char lock[32];
        size_t n = e.aes ? AesHeader(e.aes) : kPkHeader;
        if (left < n || !f.Read(at, lock, n)) return E_DAMAGED;
        unsigned char crcByte = (unsigned char)(e.crc >> 24);
        cipher = e.aes ? OpenAesCipher(*password, lock, e.aes)
                       : OpenPkCipher(*password, lock, crcByte, e.flags & 8 ? (unsigned char)(e.dosTime >> 8) : crcByte);
        if (!cipher) return E_PASSWORD;
        if (fits) *fits = true;
        at += n;
        left -= n;
        if (left < cipher->TrailerSize()) return E_DAMAGED;
        left -= cipher->TrailerSize();
    }
    Bytes in(256 * 1024), buf(256 * 1024);
    z_stream s{};
    if (e.method == 8 && inflateInit2(&s, -MAX_WBITS) != Z_OK) return ERROR_NOT_ENOUGH_MEMORY;
    uLong crc = 0;
    DWORD err = 0;
    auto put = [&](const unsigned char* b, size_t n) {
        made += n;
        p.bytes += n;
        if (made > e.size) return (DWORD)E_DAMAGED;  // more than announced: damaged, or a bomb
        crc = crc32(crc, b, (uInt)n);
        return (DWORD)write(b, n);
    };
    size_t n = 0;
    auto next = [&] {  // n bytes into in. false: no more, or err
        if (p.cancel) err = ERROR_CANCELLED;
        if (err || !left) return false;
        n = (size_t)std::min<ull>(left, in.size());
        if (!f.Read(at, in.data(), n)) { err = E_DAMAGED; return false; }
        at += n;
        left -= n;
        if (cipher) cipher->Decrypt(in.data(), n);
        return true;
    };
    if (e.method == 9) {
        bool sound = Inflate64([&](const unsigned char*& b, size_t& count) { bool more = next(); b = in.data(); count = n; return more; },
                               [&](const unsigned char* b, size_t count) {
                                   err = p.cancel ? ERROR_CANCELLED : put(b, count);
                                   return !err;
                               });
        if (!sound && !err) err = E_DAMAGED;
    }
    int state = Z_OK;
    while (e.method != 9 && !err && next()) {
        if (e.method == 0) { err = put(in.data(), n); continue; }
        s.next_in = in.data();
        s.avail_in = (uInt)n;
        do {
            s.next_out = buf.data();
            s.avail_out = (uInt)buf.size();
            state = inflate(&s, Z_NO_FLUSH);
            if (state != Z_OK && state != Z_STREAM_END && state != Z_BUF_ERROR) err = E_DAMAGED;
            else if (size_t got = buf.size() - s.avail_out) err = put(buf.data(), got);
        } while (!err && state == Z_OK && (s.avail_in || !s.avail_out) && !p.cancel);
        if (state == Z_STREAM_END) break;
    }
    if (e.method == 8) inflateEnd(&s);
    if (!err && (made != e.size || (crc != e.crc && !e.noCrc))) err = E_DAMAGED;
    if (!err && cipher && cipher->TrailerSize()) {
        unsigned char sign[16];
        if (left || !f.Read(at, sign, cipher->TrailerSize()) || !cipher->Genuine(sign)) err = E_DAMAGED;
    }
    return err;
}

std::wstring Reason(DWORD e, const std::wstring& name) {
    return e == E_ENCRYPTED  ? Tr(L"This kind of encryption is not supported: {0}", name)
           : e == E_PASSWORD ? Tr(L"Skipped without the password: {0}", name)
           : e == E_LINK     ? Tr(L"Links in an archive are not extracted: {0}", name)
           : e == E_METHOD   ? Tr(L"This kind of compression is not supported: {0}", name)
                             : Tr(L"The file is damaged: {0}", name);
}

// Asks about an existing target. true: go on, with dst and overwrite set accordingly.
struct Asker {
    Hooks& h;
    OpResult& r;
    bool hasAll = false, skipErrors = false;
    Choice all = Choice::Skip;

    bool Target(const std::wstring& src, const FileInfo& from, std::wstring& dst, bool& overwrite) {
        overwrite = false;
        FileInfo to = Stat(dst);
        if (!to.exists()) return true;
        Choice ch = Choose({src, dst, from, to, !from.isDir() && !to.isDir()});
        if (ch == Choice::KeepBoth) dst = UniquePath(dst);
        overwrite = ch == Choice::Overwrite;
        return overwrite || ch == Choice::KeepBoth;
    }
    // Overwrite, KeepBoth, or else leave it out.
    Choice Choose(const Conflict& c) {
        Choice ch;
        if (hasAll && (all != Choice::Overwrite || c.canOverwrite)) ch = all;
        else {
            Answer a = h.conflict ? h.conflict(c) : Answer{};
            ch = a.choice;
            if (a.all) { hasAll = true; all = ch; }
        }
        if (ch == Choice::KeepBoth || (ch == Choice::Overwrite && c.canOverwrite)) return ch;
        if (ch == Choice::Cancel) r.cancelled = true;
        else ++r.skipped;
        return Choice::Skip;
    }
    bool Retry(const std::wstring& path, DWORD err) {
        if (!skipErrors) {
            Answer a = h.error ? h.error(path, err) : Answer{};
            if (a.choice == Choice::Retry) return true;
            if (a.choice == Choice::Cancel) { r.cancelled = true; return false; }
            skipErrors = a.all;
        }
        ++r.skipped;
        return false;
    }
};

// Finds the password for every encrypted entry of one extraction.
class Locksmith {
public:
    Locksmith(Hooks& h, OpResult& r) : h_(h), r_(r) {}

    // As Unpack, into a new file.
    DWORD Unpack(File& f, const ZipFile& z, const ZipEntry& e, File& out, Progress& p) {
        auto write = [&](const unsigned char* b, size_t n) { return out.Write(b, n); };
        if (!e.encrypted() || e.flags & 0x40 || !KnownMethod(e.method)) return core::Unpack(f, z, e, write, p);
        std::vector<std::string> keys = good_;
        {
            std::lock_guard<std::mutex> l(lock_);
            for (auto& w : known_) for (auto& k : PasswordBytes(w)) keys.push_back(k);
        }
        std::wstring typed;
        ull before = p.bytes;
        for (bool wrong = false;; wrong = true) {
            bool damaged = false;
            for (auto& k : keys) {
                p.bytes = before;
                SetFilePointerEx(out.h, {}, nullptr, FILE_BEGIN);
                SetEndOfFile(out.h);
                bool fits = false, proven = std::find(good_.begin(), good_.end(), k) != good_.end();
                DWORD err = core::Unpack(f, z, e, write, p, &k, &fits);
                if (!err) {
                    if (!proven) good_.insert(good_.begin(), k);
                    if (!typed.empty()) Remember(typed);
                    return 0;
                }
                if (err != E_PASSWORD && (err != E_DAMAGED || !fits)) return err;
                // The old method lets one wrong password in 256 pass, so damage may only mean a wrong one.
                if (err == E_DAMAGED && (e.aes || proven)) damaged = true;
            }
            p.bytes = before;
            if (damaged) return E_DAMAGED;
            if (skip_ || !h_.password) return E_PASSWORD;
            Choice c = h_.password(JoinPath(z.path, e.path), wrong, typed);
            if (c == Choice::Cancel) { r_.cancelled = true; return ERROR_CANCELLED; }
            if (c != Choice::Retry) { skip_ = true; return E_PASSWORD; }
            keys = PasswordBytes(typed);
        }
    }

private:
    static void Remember(const std::wstring& w) {
        std::lock_guard<std::mutex> l(lock_);
        std::erase(known_, w);
        known_.insert(known_.begin(), w);
        if (known_.size() > 8) known_.pop_back();
    }
    static inline std::mutex lock_;
    static inline std::vector<std::wstring> known_;  // until the program ends; the latest first

    Hooks& h_;
    OpResult& r_;
    std::vector<std::string> good_;  // opened a file in this archive
    bool skip_ = false;
};

DWORD UnpackForeign(ArchiveReader& a, const ZipEntry& e, File& out, Progress& p) {
    if (e.link) return E_LINK;
    if (e.encrypted()) return E_ENCRYPTED;
    ull made = 0;
    DWORD err = a.Read(e.offset, [&](const unsigned char* b, size_t n) -> DWORD {
        if (p.cancel) return ERROR_CANCELLED;
        made += n;
        p.bytes += n;
        return out.Write(b, n);
    });
    if (!err && made != e.size && !e.unsized) err = E_DAMAGED;
    return err == ERROR_FILE_CORRUPT ? E_DAMAGED : err == ERROR_INVALID_FUNCTION ? E_METHOD : err == ERROR_FILE_ENCRYPTED ? E_ENCRYPTED : err;
}

DWORD ReadForeign(const std::wstring& path, ZipFile& z, const std::atomic<bool>* cancel) {
    z.foreign = true;
    ArchiveReader a;
    DWORD err = a.Open(path, cancel);
    std::map<std::wstring, size_t> seen;
    ArchiveItem i;
    for (ull n = 0; !err && !(err = a.Next(i)); ++n) {
        ZipEntry e;
        e.path = SafePath(i.name);
        if (e.path.empty()) continue;  // "./"
        e.dir = i.dir;
        e.link = i.link;
        e.size = i.dir ? 0 : i.size;
        e.offset = n;
        e.flags = i.encrypted;
        e.unsized = !i.sized;
        e.mtime = i.mtime;
        // A TAR file that was added to holds changed files twice; the last one counts.
        auto [it, fresh] = seen.try_emplace(e.path, z.entries.size());
        if (fresh) z.entries.push_back(std::move(e));
        else z.entries[it->second] = std::move(e);
    }
    return err == ERROR_NO_MORE_FILES ? 0 : err;
}

std::wstring TempName(const std::wstring& dir) {
    static std::atomic<int> n{0};
    return JoinPath(dir, L"~hdir" + std::to_wstring(GetCurrentProcessId()) + L"_z" + std::to_wstring(++n) + L".tmp");
}

DWORD Publish(const std::wstring& tmp, const std::wstring& dst, bool overwrite) {
    std::wstring d = ToApiPath(dst);
    if (overwrite) {
        DWORD a = GetFileAttributesW(d.c_str());
        if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_READONLY)) SetFileAttributesW(d.c_str(), a & ~FILE_ATTRIBUTE_READONLY);
    }
    return MoveFileExW(ToApiPath(tmp).c_str(), d.c_str(), overwrite ? MOVEFILE_REPLACE_EXISTING : 0) ? 0 : GetLastError();
}

}  // namespace

bool IsZipName(const std::wstring& n) { return n.size() > 4 && !_wcsicmp(n.c_str() + n.size() - 4, L".zip"); }

bool IsArchiveName(const std::wstring& n) { return IsZipName(n) || ForeignExt(n); }
std::wstring ArchiveStem(const std::wstring& n) { return n.substr(0, n.size() - (IsZipName(n) ? 4 : ForeignExt(n))); }

bool SplitArchive(const std::wstring& path, std::wstring& zip, std::wstring& inner) {
    if (IsRemote(path)) return false;
    for (std::wstring p = path; !IsRoot(p); p = ParentPath(p)) {
        if (!IsArchiveName(p)) continue;
        DWORD a = GetFileAttributesW(ToApiPath(p).c_str());
        if (a == INVALID_FILE_ATTRIBUTES) continue;
        if (a & FILE_ATTRIBUTE_DIRECTORY) return false;
        zip = p;
        inner = path.size() > p.size() ? path.substr(p.size() + 1) : L"";
        return true;
    }
    return false;
}

std::shared_ptr<const ZipFile> OpenZip(const std::wstring& path, DWORD* err, const std::atomic<bool>* cancel) {
    static std::mutex lock;
    constexpr int kKept = 4;  // one for each panel
    static std::shared_ptr<const ZipFile> last[kKept];
    static FileInfo info[kKept];
    static int turn = 0;
    FileInfo i = Stat(path, err);
    if (!i.exists()) return nullptr;
    {
        std::lock_guard<std::mutex> l(lock);
        for (int k = 0; k < kKept; ++k)
            if (last[k] && SamePath(last[k]->path, path) && info[k].size == i.size && !CompareFileTime(&info[k].mtime, &i.mtime)) {
                *err = 0;
                return last[k];
            }
    }
    auto z = std::make_shared<ZipFile>();
    z->path = path;
    *err = ForeignExt(path) ? ReadForeign(path, *z, cancel) : ReadDirectory(path, i.size, *z);
    if (*err) return nullptr;
    File zone;
    if (!zone.OpenRead(path + L":Zone.Identifier")) {
        char b[4096];
        DWORD n = 0;
        if (ReadFile(zone.h, b, sizeof b, &n, nullptr)) z->zone.assign(b, n);
    }
    // A file written a moment ago could be written again without its size and time telling.
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    long long age = (long long)((ull)now.dwHighDateTime << 32 | now.dwLowDateTime) - (long long)((ull)i.mtime.dwHighDateTime << 32 | i.mtime.dwLowDateTime);
    if (std::abs(age) < 20000000) return z;  // 2 seconds
    std::lock_guard<std::mutex> l(lock);
    last[turn] = z;
    info[turn] = i;
    turn = (turn + 1) % kKept;
    return z;
}

std::wstring ArchiveProblem(DWORD err) {
    switch (err) {
        case ERROR_FILE_CORRUPT: return Tr(L"The file is damaged or not a valid archive.");
        case ERROR_FILE_ENCRYPTED: return Tr(L"This archive is encrypted. Passwords are supported only for ZIP files.");
        case ERROR_NOT_SUPPORTED:
        case ERROR_INVALID_FUNCTION: return Tr(L"This version of Windows cannot read this kind of archive.");
    }
    return L"";
}

DWORD ReadZipFile(const std::wstring& zip, const std::wstring& inner, ull limit, std::string& out) {
    DWORD err = 0;
    auto z = OpenZip(zip, &err);
    if (!z) return err;
    if (z->foreign) return ERROR_NOT_SUPPORTED;
    std::wstring low = Lower(inner);
    for (auto& e : z->entries) {
        if (e.dir || Lower(e.path) != low) continue;
        if (e.size > limit) return ERROR_FILE_TOO_LARGE;
        File f;
        Progress p;
        if ((err = f.OpenRead(zip))) return err;
        return Unpack(f, *z, e, [&](const unsigned char* b, size_t n) { out.append((const char*)b, n); return 0; }, p);
    }
    return ERROR_FILE_NOT_FOUND;
}

ListResult ListZip(const ZipFile& z, const std::wstring& inner, ListOptions opt) {
    ListResult r;
    std::wstring prefix = inner.empty() ? L"" : Lower(inner) + L"\\";
    std::map<std::wstring, size_t> seen;
    bool found = inner.empty();
    for (auto& e : z.entries) {
        std::wstring low = Lower(e.path);
        if (!inner.empty() && e.dir && low.size() + 1 == prefix.size() && prefix.compare(0, low.size(), low) == 0) found = true;
        if (low.size() <= prefix.size() || low.compare(0, prefix.size(), prefix)) continue;
        found = true;
        size_t cut = low.find(L'\\', prefix.size());
        bool dir = e.dir || cut != std::wstring::npos;
        if (opt.dirsOnly && !dir) continue;
        Entry n;
        n.name = e.path.substr(prefix.size(), cut == std::wstring::npos ? cut : cut - prefix.size());
        n.attr = dir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
        n.mtime = e.mtime;
        if (!dir) n.size = e.size;
        auto [it, fresh] = seen.try_emplace(Lower(n.name), r.entries.size());
        if (fresh) {
            n.key = SortKey(n.name);
            r.entries.push_back(std::move(n));
        } else if (dir && CompareFileTime(&n.mtime, &r.entries[it->second].mtime) > 0) {
            r.entries[it->second].mtime = n.mtime;
        }
    }
    if (!found) r.error = ERROR_PATH_NOT_FOUND;
    return r;
}

OpResult ExtractItems(const std::wstring& zip, const std::vector<std::wstring>& items, const std::wstring& dest, Hooks& h, Progress& p) {
    OpResult r;
    Asker ask{h, r};
    Locksmith keys(h, r);
    r.undo.title = Tr(L"Extract: {0}", LeafName(zip));
    DWORD err = 0;
    auto z = OpenZip(zip, &err, &p.cancel);
    File f;
    ArchiveReader reader;
    if (z) err = z->foreign ? reader.Open(zip, &p.cancel) : f.OpenRead(zip);
    if (err == ERROR_CANCELLED) { r.cancelled = true; return r; }
    if (err) {
        r.skipped = 1;
        r.note = ArchiveProblem(err);
        if (r.note.empty()) r.note = Tr(L"The archive cannot be opened.");
        return r;
    }
    struct Work { const ZipEntry* e; std::wstring rel; };
    std::vector<Work> work;
    std::set<const ZipEntry*> taken;
    for (auto& item : items) {
        std::wstring low = Lower(item);
        size_t cut = item.find_last_of(L'\\');
        cut = cut == std::wstring::npos ? 0 : cut + 1;
        for (auto& e : z->entries) {
            std::wstring el = Lower(e.path);
            bool in = low.empty() || (el.compare(0, low.size(), low) == 0 && (el.size() == low.size() || el[low.size()] == L'\\'));
            if (!in || !taken.insert(&e).second) continue;
            work.push_back({&e, e.path.substr(cut)});
            if (!e.dir) { p.totalBytes += e.size; ++p.totalItems; }
        }
    }

    // All in one pass.
    if (z->foreign) std::stable_sort(work.begin(), work.end(), [](auto& a, auto& b) { return a.e->offset < b.e->offset; });

    auto exact = [&](RoomNeeded& n) { for (auto& w : work) if (!w.e->dir) n.AddFile(w.e->size, JoinPath(dest, w.rel)); };
    if (!HasRoom(dest, p.totalBytes, exact, h, p, r)) return r;

    // Folders made here are recorded once, at the top; undo removes them with all they hold.
    std::set<std::wstring> made, refused;
    auto inMade = [&](std::wstring d) {
        for (;; d = ParentPath(d)) {
            if (made.count(Lower(d))) return true;
            if (IsRoot(d)) return false;
        }
    };
    auto ensure = [&](auto& self, const std::wstring& d) -> bool {
        if (refused.count(Lower(d))) return false;
        for (;;) {
            FileInfo i = Stat(d, &err);
            if (i.isDir()) return true;
            if (i.exists()) err = ERROR_DIRECTORY;
            else if (!IsRoot(d)) {
                if (!self(self, ParentPath(d))) return false;
                bool nested = inMade(ParentPath(d));
                if (CreateDirectoryW(ToApiPath(d).c_str(), nullptr)) {
                    if (!nested) r.undo.steps.push_back({UndoStep::CreatedTree, d, L""});
                    made.insert(Lower(d));
                    return true;
                }
                err = GetLastError();
            }
            if (!ask.Retry(d, err)) { refused.insert(Lower(d)); return false; }
        }
    };
    for (auto& w : work) {
        if (p.cancel) r.cancelled = true;
        if (r.cancelled) break;
        std::wstring dst = JoinPath(dest, w.rel);
        p.SetCurrent(LeafName(dst));
        if (w.e->dir) { ensure(ensure, dst); continue; }
        if (!ensure(ensure, ParentPath(dst))) { if (!r.cancelled) ++r.skipped; continue; }
        FileInfo from;
        from.attr = FILE_ATTRIBUTE_NORMAL;
        from.size = w.e->size;
        from.mtime = w.e->mtime;
        bool overwrite;
        ull before = p.bytes;
        while (ask.Target(JoinPath(zip, w.e->path), from, dst, overwrite)) {
            std::wstring tmp = TempName(ParentPath(dst));
            File out;
            out.h = CreateFileW(ToApiPath(tmp).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
            err = !out.ok() ? GetLastError() : z->foreign ? UnpackForeign(reader, *w.e, out, p) : keys.Unpack(f, *z, *w.e, out, p);
            if (!err && (w.e->mtime.dwLowDateTime || w.e->mtime.dwHighDateTime)) SetFileTime(out.h, nullptr, nullptr, &w.e->mtime);
            out.Close();
            if (!err && !z->zone.empty()) {
                File mark;
                mark.h = CreateFileW(ToApiPath(tmp + L":Zone.Identifier").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
                if (mark.ok()) mark.Write(z->zone.data(), z->zone.size());
            }
            if (!err) err = Publish(tmp, dst, overwrite);
            if (!err) {
                if (overwrite) ++r.overwritten;
                else if (!inMade(ParentPath(dst))) r.undo.steps.push_back({UndoStep::CreatedTree, dst, L""});
                ++r.done;
                ++p.items;
                break;
            }
            DeleteFileW(ToApiPath(tmp).c_str());
            p.bytes = before;
            if (p.cancel || r.cancelled) { r.cancelled = true; break; }
            if (err >= E_ENCRYPTED && err <= E_LINK) {
                ++r.skipped;
                if (r.note.empty()) r.note = Reason(err, LeafName(w.e->path));
                break;
            }
            if (err == ERROR_ALREADY_EXISTS || err == ERROR_FILE_EXISTS) continue;  // appeared just now: ask
            if (!ask.Retry(dst, err)) break;
        }
        if (!r.cancelled) p.bytes = before + w.e->size;
    }
    if (!r.done && (r.cancelled || !r.note.empty())) {  // only empty folders would stay, and look like a success
        for (auto d = made.rbegin(); d != made.rend(); ++d) RemoveDirectoryW(ToApiPath(*d).c_str());  // the inner ones first
        std::erase_if(r.undo.steps, [](const UndoStep& u) { return !Stat(u.a).exists(); });
    }
    if (z->partial && r.note.empty()) r.note = Tr(L"The archive is damaged: some of its files are missing from the list.");
    return r;
}

// ---- Packing ----

namespace {

struct Out {
    Bytes b;
    void n2(unsigned v) { b.push_back((unsigned char)v); b.push_back((unsigned char)(v >> 8)); }
    void n4(ull v) { n2((unsigned)(v & 0xFFFF)); n2((unsigned)(v >> 16 & 0xFFFF)); }
    void n8(ull v) { n4(v & 0xFFFFFFFF); n4(v >> 32); }
    void str(const std::string& s) { b.insert(b.end(), s.begin(), s.end()); }
};

struct Packed {
    std::string name;
    ull size = 0, packed = 0, offset = 0;
    unsigned crc = 0, date = 0, time = 0, unix = 0;
    DWORD attr = 0;
    bool dir = false, big = false;
};

std::string Utf8(const std::wstring& w) {
    std::string s(WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), (int)s.size(), nullptr, nullptr);
    return s;
}

Bytes LocalHeader(const Packed& e) {
    Out o;
    o.n4(0x04034b50);
    o.n2(e.big ? 45 : 20);
    o.n2(0x800);
    o.n2(e.dir ? 0 : 8);
    o.n2(e.time);
    o.n2(e.date);
    o.n4(e.crc);
    o.n4(e.big ? 0xFFFFFFFF : e.packed);
    o.n4(e.big ? 0xFFFFFFFF : e.size);
    o.n2((unsigned)e.name.size());
    o.n2(9 + (e.big ? 20 : 0));
    o.str(e.name);
    if (e.big) { o.n2(1); o.n2(16); o.n8(e.size); o.n8(e.packed); }
    o.n2(0x5455);
    o.n2(5);
    o.b.push_back(1);
    o.n4(e.unix);
    return o.b;
}

void Central(Out& o, const Packed& e, ull shift) {
    const ull offset = e.offset - shift;
    bool far_ = offset >= 0xFFFFFFFF;
    unsigned x = (e.big ? 16 : 0) + (far_ ? 8 : 0);
    o.n4(0x02014b50);
    o.n2(x ? 45 : 20);
    o.n2(x ? 45 : 20);
    o.n2(0x800);
    o.n2(e.dir ? 0 : 8);
    o.n2(e.time);
    o.n2(e.date);
    o.n4(e.crc);
    o.n4(e.big ? 0xFFFFFFFF : e.packed);
    o.n4(e.big ? 0xFFFFFFFF : e.size);
    o.n2((unsigned)e.name.size());
    o.n2(9 + (x ? x + 4 : 0));
    o.n2(0);
    o.n2(0);
    o.n2(0);
    o.n4(e.attr & 0x37);
    o.n4(far_ ? 0xFFFFFFFF : offset);
    o.str(e.name);
    if (x) {
        o.n2(1);
        o.n2(x);
        if (e.big) { o.n8(e.size); o.n8(e.packed); }
        if (far_) o.n8(offset);
    }
    o.n2(0x5455);
    o.n2(5);
    o.b.push_back(1);
    o.n4(e.unix);
}

struct Source {
    std::wstring path, rel;  // rel: "folder/file"
    FileInfo i;
    int parent;  // the folder it was found in, -1 for a chosen item
};

// All that is to be packed, every folder before its content. zip itself is left out.
std::vector<Source> Collect(const std::vector<std::wstring>& src, const std::wstring& zip, OpResult& r, Progress& p) {
    std::vector<Source> all;
    auto problem = [&](const std::wstring& why) {
        ++r.skipped;
        if (r.note.empty()) r.note = why;
    };
    auto scan = [&](auto& self, const std::wstring& path, const std::wstring& rel, int parent) -> void {
        if (p.cancel || SamePath(path, zip)) return;
        FileInfo i = Stat(path);
        if (!i.exists()) return problem(Tr(L"Could not read: {0}", LeafName(path)));
        if (i.isDir() && i.link) return problem(Tr(L"Skipped a linked folder: {0}", LeafName(path)));
        int me = (int)all.size();
        all.push_back({path, rel, i, parent});
        if (!i.isDir()) { p.totalBytes += i.size; ++p.totalItems; return; }
        ListResult l = ListDirectory(path, {true, false}, &p.cancel);
        if (l.error) return problem(Tr(L"Could not read the folder: {0}", LeafName(path)));
        SortEntries(l.entries, {});
        for (auto& e : l.entries) self(self, JoinPath(path, e.name), rel + L"/" + e.name, me);
    };
    for (auto& s : src) scan(scan, s, LeafName(s), -1);
    return all;
}

// Writes an archive into a temporary file next to its final place.
class Packer {
public:
    Packer(Asker& ask, OpResult& r, Progress& p) : ask_(ask), r_(r), p_(p) {}
    ~Packer() { Drop(); }

    bool Create(const std::wstring& zip) {
        std::wstring tmp = TempName(ParentPath(zip));
        for (;;) {
            out_.h = CreateFileW(ToApiPath(tmp).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
            if (out_.ok()) { tmp_ = tmp; return true; }
            if (!ask_.Retry(ParentPath(zip), GetLastError())) return false;
        }
    }
    void Drop() {
        out_.Close();
        if (!tmp_.empty()) DeleteFileW(ToApiPath(tmp_).c_str());
        tmp_.clear();
    }
    void Write(const void* b, size_t n) {
        if (!fatal && !(fatal = out_.Write(b, n))) pos += n;
    }

    // false: left out, stopped, or failed. A file that cannot be read leaves no trace.
    bool Add(const std::wstring& path, const std::wstring& name, const FileInfo& i) {
        Packed e;
        e.dir = i.isDir();
        e.name = Utf8(name) + (e.dir ? "/" : "");
        if (e.name.size() > 0xFFFF) { ++r_.skipped; return false; }
        e.offset = pos;
        e.attr = i.attr;
        e.big = !e.dir && i.size >= 0xF0000000ull;
        SYSTEMTIME u, l;
        FILETIME local;
        WORD d = 0x21, t = 0;
        if (FileTimeToSystemTime(&i.mtime, &u) && SystemTimeToTzSpecificLocalTime(nullptr, &u, &l) && SystemTimeToFileTime(&l, &local))
            FileTimeToDosDateTime(&local, &d, &t);
        e.date = d;
        e.time = t;
        e.unix = (unsigned)((((ull)i.mtime.dwHighDateTime << 32 | i.mtime.dwLowDateTime) / 10000000) - 11644473600ull);
        File f;
        if (!e.dir)
            while (DWORD err = f.OpenRead(path))
                if (!ask_.Retry(path, err)) return false;
        Bytes head = LocalHeader(e);
        Write(head.data(), head.size());
        if (!e.dir && !fatal && !Deflate(f, e, i, path)) return false;
        if (fatal) return false;
        done.push_back(std::move(e));
        return true;
    }

    // The table of contents: first the records in front, made elsewhere, then those of the files added here.
    DWORD Finish(const Bytes& front, size_t frontCount, const Bytes& comment) {
        Out o;
        o.b = front;
        for (auto& e : done) Central(o, e, shift);
        ull len = o.b.size(), n = frontCount + done.size(), start = pos - shift;
        bool big = start >= 0xFFFFFFFF || n >= 0xFFFF || len >= 0xFFFFFFFF;
        if (big) {
            ull at = pos + len;
            o.n4(0x06064b50);
            o.n8(44);
            o.n2(45);
            o.n2(45);
            o.n4(0);
            o.n4(0);
            o.n8(n);
            o.n8(n);
            o.n8(len);
            o.n8(start);
            o.n4(0x07064b50);
            o.n4(0);
            o.n8(at);
            o.n4(1);
        }
        o.n4(0x06054b50);
        o.n4(0);
        o.n2(big ? 0xFFFF : (unsigned)n);
        o.n2(big ? 0xFFFF : (unsigned)n);
        o.n4(big ? 0xFFFFFFFF : len);
        o.n4(big ? 0xFFFFFFFF : start);
        o.n2((unsigned)comment.size());
        o.b.insert(o.b.end(), comment.begin(), comment.end());
        for (size_t i = 0; i < o.b.size() && !fatal; i += 1 << 20) Write(&o.b[i], std::min<size_t>(1 << 20, o.b.size() - i));
        if (!fatal && !SetEndOfFile(out_.h)) fatal = GetLastError();  // a skipped file may have left a tail
        return fatal;
    }
    void Flush() { FlushFileBuffers(out_.h); }
    void Close() { out_.Close(); }
    void Published() { tmp_.clear(); }
    const std::wstring& tmp() const { return tmp_; }

    std::vector<Packed> done;
    ull pos = 0, shift = 0;  // shift: data in front of the archive, which its offsets do not count
    DWORD fatal = 0;         // writing failed: nothing can be saved

private:
    DWORD Seek(ull to) {
        LARGE_INTEGER l;
        l.QuadPart = (LONGLONG)to;
        return SetFilePointerEx(out_.h, l, nullptr, FILE_BEGIN) ? 0 : GetLastError();
    }
    bool Deflate(File& f, Packed& e, const FileInfo& i, const std::wstring& path) {
        z_stream s{};
        if (deflateInit2(&s, 6, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) { fatal = ERROR_NOT_ENOUGH_MEMORY; return false; }
        ull before = p_.bytes;
        DWORD n = 0;
        bool bad = false;
        do {
            if (!ReadFile(f.h, in_.data(), (DWORD)in_.size(), &n, nullptr)) { bad = true; break; }
            e.size += n;
            p_.bytes += n;
            e.crc = (unsigned)crc32(e.crc, in_.data(), n);
            s.next_in = in_.data();
            s.avail_in = n;
            do {
                s.next_out = buf_.data();
                s.avail_out = (uInt)buf_.size();
                deflate(&s, n ? Z_NO_FLUSH : Z_FINISH);
                size_t got = buf_.size() - s.avail_out;
                if (got) Write(buf_.data(), got);
                e.packed += got;
            } while (!fatal && !s.avail_out);
        } while (n && !fatal && !p_.cancel);
        deflateEnd(&s);
        if (fatal || p_.cancel) return false;
        if (!e.big && (e.size >= 0xFFFFFFFF || e.packed >= 0xFFFFFFFF)) bad = true;  // grew while being read
        if (bad) {
            ++r_.skipped;
            if (r_.note.empty()) r_.note = Tr(L"Skipped because of a problem while reading: {0}", LeafName(path));
            p_.bytes = before + i.size;
            pos = e.offset;
            fatal = Seek(pos);
            return false;
        }
        Bytes head = LocalHeader(e);  // now with the real sizes and checksum
        if ((fatal = Seek(e.offset)) || (fatal = out_.Write(head.data(), head.size())) || (fatal = Seek(pos))) return false;
        ++r_.done;
        ++p_.items;
        return true;
    }

    Asker& ask_;
    OpResult& r_;
    Progress& p_;
    File out_;
    std::wstring tmp_;
    Bytes in_ = Bytes(256 * 1024), buf_ = Bytes(256 * 1024);
};

}  // namespace

OpResult PackItems(const std::vector<std::wstring>& src, const std::wstring& zipPath, Hooks& h, Progress& p) {
    OpResult r;
    Asker ask{h, r};
    std::wstring zip = zipPath;
    r.undo.title = Tr(L"Compress: {0}", LeafName(zip));
    auto work = Collect(src, zip, r, p);
    FileInfo total;
    total.attr = FILE_ATTRIBUTE_NORMAL;
    total.size = p.totalBytes;
    GetSystemTimeAsFileTime(&total.mtime);
    bool overwrite = false;
    if (work.empty() || p.cancel || !ask.Target(src[0], total, zip, overwrite)) { r.cancelled = r.cancelled || p.cancel; return r; }

    Packer out(ask, r, p);
    if (!out.Create(zip)) return r;
    for (auto& w : work) {
        if (p.cancel || out.fatal || r.cancelled) break;
        p.SetCurrent(LeafName(w.path));
        out.Add(w.path, w.rel, w.i);
    }
    if (p.cancel) r.cancelled = true;
    if (!out.fatal && !r.cancelled && !out.done.empty() && !out.Finish({}, 0, {})) {
        out.Close();
        if (!(out.fatal = Publish(out.tmp(), zip, overwrite))) {
            out.Published();
            if (overwrite) ++r.overwritten;
            else r.undo.steps.push_back({UndoStep::CreatedTree, zip, L""});
            return r;
        }
    }
    r.done = 0;
    if (out.fatal) {
        ++r.skipped;
        r.note = out.fatal == ERROR_DISK_FULL ? Tr(L"There is not enough disk space to compress the files.") : Tr(L"The ZIP file could not be written.");
    } else if (!r.cancelled && r.note.empty()) {
        r.note = Tr(L"There are no files to compress.");
    }
    return r;
}

// ---- Changing an archive ----

namespace {

void Put4(unsigned char* p, ull v) { for (int i = 0; i < 4; ++i) p[i] = (unsigned char)(v >> 8 * i); }

// Points a record of the table of contents to the new place of its file. The place has as many bytes as it had.
bool MoveRecord(unsigned char* h, size_t len, ull offset) {
    if (U4(h + 42) != 0xFFFFFFFF) {
        if (offset >= 0xFFFFFFFF) return false;
        Put4(h + 42, offset);
        return true;
    }
    unsigned char *q = h + 46 + U2(h + 28), *stop = q + U2(h + 30);
    if (stop > h + len) return false;
    for (; q + 4 <= stop; q += 4 + U2(q + 2)) {
        if (U2(q) != 1) continue;
        unsigned char* v = q + 4 + (U4(h + 24) == 0xFFFFFFFF ? 8 : 0) + (U4(h + 20) == 0xFFFFFFFF ? 8 : 0);
        if (v + 8 > q + 4 + U2(q + 2) || v + 8 > stop) return false;
        Put4(v, offset & 0xFFFFFFFF);
        Put4(v + 4, offset >> 32);
        return true;
    }
    return false;
}

bool Within(const std::wstring& path, const std::wstring& folder) {  // or the same; both in small letters
    return path.compare(0, folder.size(), folder) == 0 && (path.size() == folder.size() || path[folder.size()] == L'\\');
}

// Either src (files for the folder inner) or items (paths in the archive to remove) is given.
OpResult EditZip(const std::wstring& zip, const std::vector<std::wstring>& src, const std::wstring& inner,
                 const std::vector<std::wstring>& items, Hooks& h, Progress& p) {
    OpResult r;
    if (ForeignExt(zip)) {
        r.skipped = 1;
        r.note = Tr(L"Only ZIP files can be changed. This archive can only be read.");
        return r;
    }
    Asker ask{h, r};
    auto fail = [&](const std::wstring& why) {
        r.done = r.overwritten = 0;
        ++r.skipped;
        r.note = why + L" " + Tr(L"The ZIP file is unchanged.");
        return r;
    };
    FileInfo was = Stat(zip);
    if (was.exists() && was.link) return fail(Tr(L"A ZIP file behind a link cannot be changed."));
    if (was.exists() && was.attr & FILE_ATTRIBUTE_READONLY) return fail(Tr(L"The ZIP file is read-only."));
    File f;
    for (;;) {  // nobody may write to it while it is being read
        f.h = CreateFileW(ToApiPath(zip).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (f.ok()) break;
        if (!ask.Retry(zip, GetLastError())) return r;
    }
    was = Stat(zip);
    ZipFile z;
    Toc toc;
    DWORD err = ReadDirectory(zip, was.size, z, &toc);
    if (err) return fail(err == ERROR_FILE_CORRUPT ? Tr(L"The file is damaged or not a ZIP file.") : Tr(L"The ZIP file cannot be read."));
    if (!toc.whole) return fail(Tr(L"The ZIP file cannot be changed, as it is split or partly unreadable."));
    auto& recs = toc.records;

    // Where each file begins and ends. All between two beginnings belongs to the first one.
    struct Span { ull from = 0, to = 0; };
    std::vector<Span> span(recs.size());
    std::vector<size_t> order(recs.size());
    for (size_t i = 0; i < recs.size(); ++i) { order[i] = i; span[i].from = recs[i].e.offset + z.shift; }
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return span[a].from < span[b].from; });
    for (size_t k = 0; k < order.size(); ++k) {
        Span& s = span[order[k]];
        s.to = k + 1 < order.size() ? span[order[k + 1]].from : toc.start;
        unsigned char l[30];
        if (s.from > toc.start || s.to - s.from < 30 || !f.Read(s.from, l, 30) || U4(l) != 0x04034b50 ||
            s.to - s.from - 30 < (ull)U2(l + 26) + U2(l + 28) || s.to - s.from - 30 - U2(l + 26) - U2(l + 28) < recs[order[k]].e.packed)
            return fail(Tr(L"The ZIP file cannot be changed, as its structure is damaged."));
    }

    // What goes
    std::vector<char> gone(recs.size());
    std::vector<std::wstring> low(recs.size());
    for (size_t i = 0; i < recs.size(); ++i) low[i] = Lower(recs[i].e.path);
    std::map<std::wstring, bool> wanted;  // and whether it was found
    for (auto& item : items) if (!item.empty()) wanted[Lower(item)] = false;
    auto chosen = [&](std::wstring l) {  // the path itself or a folder around it
        for (;;) {
            auto it = wanted.find(l);
            if (it != wanted.end()) return it->second = true;
            size_t cut = l.rfind(L'\\');
            if (cut == std::wstring::npos) return false;
            l.resize(cut);
        }
    };
    for (size_t i = 0; i < recs.size(); ++i) gone[i] = !wanted.empty() && chosen(low[i]);
    int removed = 0;
    for (auto& [path, found] : wanted) {
        if (found) ++removed;
        else { ++r.skipped; if (r.note.empty()) r.note = Tr(L"Not in the ZIP file: {0}", LeafName(path)); }
    }

    // What comes: every question about names is asked before the work begins
    std::vector<Source> work;
    std::vector<std::wstring> target;             // "" for what is left out
    std::vector<std::wstring> replaces;           // small letters; the old file goes only when the new one is in
    if (!src.empty()) {
        work = Collect(src, zip, r, p);
        struct Known { FileInfo i; bool old; };
        std::map<std::wstring, Known> names;
        for (size_t i = 0; i < recs.size(); ++i) {
            if (low[i].empty()) continue;
            Known k{{}, true};
            k.i.attr = recs[i].e.dir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
            k.i.size = recs[i].e.size;
            k.i.mtime = recs[i].e.mtime;
            names[low[i]] = k;
            k.i = {};
            k.i.attr = FILE_ATTRIBUTE_DIRECTORY;
            for (size_t c = low[i].rfind(L'\\'); c != std::wstring::npos && c; c = low[i].rfind(L'\\', c - 1)) names[low[i].substr(0, c)] = k;
        }
        target.resize(work.size());
        replaces.resize(work.size());
        for (size_t i = 0; i < work.size() && !r.cancelled && !p.cancel; ++i) {
            auto& w = work[i];
            if (w.parent >= 0 && target[w.parent].empty()) { if (!w.i.isDir()) ++r.skipped; continue; }
            std::wstring base = w.parent >= 0 ? target[w.parent] : inner, leaf = LeafName(w.path);
            std::wstring t = base.empty() ? leaf : base + L"\\" + leaf;
            auto it = names.find(Lower(t));
            if (it != names.end() && !(w.i.isDir() && it->second.i.isDir())) {
                Choice c = ask.Choose({w.path, zip + L"\\" + t, w.i, it->second.i, it->second.old && !w.i.isDir() && !it->second.i.isDir()});
                if (c == Choice::Skip) continue;
                if (c == Choice::Overwrite) replaces[i] = Lower(t);
                else {
                    size_t dot = w.i.isDir() ? std::wstring::npos : leaf.rfind(L'.');
                    if (dot == std::wstring::npos || !dot) dot = leaf.size();
                    std::wstring u;
                    for (int n = 2; names.count(Lower(u = t.substr(0, t.size() - leaf.size()) + leaf.substr(0, dot) + L" (" + std::to_wstring(n) + L")" + leaf.substr(dot))); ++n) {}
                    t = u;
                }
            }
            target[i] = t;
            bool there = it != names.end() && w.i.isDir() && it->second.i.isDir();
            if (there) w.parent = -2;  // the folder exists: only its content is added
            else names[Lower(t)] = {w.i, false};
        }
    }
    if (p.cancel) r.cancelled = true;
    if (r.cancelled) return r;
    for (size_t i = 0; i < work.size(); ++i)  // what is left out is not waited for
        if (target[i].empty() && !work[i].i.isDir()) { p.totalBytes -= work[i].i.size; --p.totalItems; }
    bool adds = false;
    for (size_t i = 0; i < work.size(); ++i) adds = adds || (!target[i].empty() && work[i].parent != -2);
    if (!adds && !removed) {
        if (!src.empty() && !r.skipped && r.note.empty()) r.note = Tr(L"There are no files to add.");
        return r;
    }

    Packer out(ask, r, p);
    if (!out.Create(zip)) return r;
    out.shift = z.shift;
    Bytes buf(1 << 20);
    bool unreadable = false;
    auto copy = [&](ull from, ull to) {
        while (from < to && !out.fatal && !p.cancel && !unreadable) {
            size_t n = (size_t)std::min<ull>(buf.size(), to - from);
            if (!f.Read(from, buf.data(), n)) { unreadable = true; break; }
            out.Write(buf.data(), n);
            from += n;
            p.bytes += n;
        }
    };
    std::vector<ull> place(recs.size());
    auto keep = [&](size_t i) { place[i] = out.pos; copy(span[i].from, span[i].to); };
    std::map<std::wstring, std::vector<size_t>> old;  // files that a new one replaces
    for (auto& t : replaces) if (!t.empty()) old[t];
    ull head = order.empty() ? toc.start : span[order[0]].from;
    p.totalBytes += head;
    for (size_t i = 0; i < recs.size(); ++i) if (!gone[i]) p.totalBytes += span[i].to - span[i].from;
    p.SetCurrent(LeafName(zip));
    copy(0, head);  // whatever is in front of the first file
    for (size_t i : order) {
        if (gone[i]) continue;
        auto it = old.find(low[i]);
        if (it != old.end()) it->second.push_back(i);
        else keep(i);
    }
    for (size_t i = 0; i < work.size(); ++i) {
        if (p.cancel || out.fatal || r.cancelled || unreadable) break;
        if (target[i].empty() || work[i].parent == -2) continue;
        p.SetCurrent(LeafName(work[i].path));
        std::wstring name = target[i];
        std::replace(name.begin(), name.end(), L'\\', L'/');
        bool ok = out.Add(work[i].path, name, work[i].i);
        if (replaces[i].empty()) continue;
        for (size_t k : old[replaces[i]]) {
            if (ok) { gone[k] = true; p.bytes += span[k].to - span[k].from; }
            else keep(k);
        }
        r.overwritten += ok;
    }
    // A folder stays when the last file in it goes, as on a disk.
    std::map<std::wstring, std::wstring> around;
    for (auto& item : items)
        if (size_t cut = item.rfind(L'\\'); cut != std::wstring::npos) around[Lower(item.substr(0, cut))] = item.substr(0, cut);
    for (auto& [l, dir] : around) {
        bool there = chosen(l);  // it is to go itself
        for (size_t i = 0; i < recs.size() && !there; ++i) there = !gone[i] && Within(low[i], l);
        if (there || out.fatal) continue;
        std::wstring name = dir;
        std::replace(name.begin(), name.end(), L'\\', L'/');
        FileInfo i;
        i.attr = FILE_ATTRIBUTE_DIRECTORY;
        GetSystemTimeAsFileTime(&i.mtime);
        out.Add(L"", name, i);
    }
    if (p.cancel) r.cancelled = true;
    if (r.cancelled) { r.done = r.overwritten = 0; return r; }
    if (unreadable) return fail(Tr(L"There was a problem while reading the ZIP file."));
    if (!out.fatal && !removed && out.done.empty()) return r;  // nothing could be read; each was reported

    Bytes front;
    size_t count = 0;
    for (size_t i = 0; i < recs.size() && !out.fatal; ++i) {
        if (gone[i]) continue;
        size_t at = front.size();
        front.insert(front.end(), toc.raw.begin() + recs[i].at, toc.raw.begin() + recs[i].at + recs[i].len);
        if (!MoveRecord(&front[at], recs[i].len, place[i] - z.shift)) out.fatal = ERROR_FILE_TOO_LARGE;
        ++count;
    }
    if (!out.fatal) out.Finish(front, count, toc.comment);
    out.Flush();  // on the disk before the old one goes
    out.Close();
    if (!out.fatal) {  // read it back: the old one is given up only for one that is in order
        ZipFile z2;
        Toc t2;
        err = ReadDirectory(out.tmp(), out.pos, z2, &t2);
        if (err || !t2.whole || t2.records.size() != count + out.done.size() || z2.shift != z.shift) out.fatal = ERROR_FILE_CORRUPT;
    }
    if (out.fatal)
        return fail(out.fatal == ERROR_DISK_FULL ? Tr(L"There is not enough disk space.") : Tr(L"The new ZIP file could not be written."));
    f.Close();
    for (;;) {
        FileInfo now = Stat(zip);
        if (!now.exists() || now.size != was.size || CompareFileTime(&now.mtime, &was.mtime))
            return fail(Tr(L"Another program has changed the ZIP file in the meantime."));
        // Keeps what belongs to the old file: permissions, attributes, the "from the Internet" mark.
        std::wstring a = ToApiPath(zip), b = ToApiPath(out.tmp());
        if (ReplaceFileW(a.c_str(), b.c_str(), nullptr, REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr)) break;
        err = GetLastError();
        if (err != ERROR_SHARING_VIOLATION && err != ERROR_ACCESS_DENIED) {  // a file system that cannot do that
            if (!(err = Publish(out.tmp(), zip, true))) break;
        }
        if (!Stat(zip).exists()) {  // never delete the only copy
            std::wstring tmp = out.tmp();
            out.Published();
            r.done = r.overwritten = 0;
            ++r.skipped;
            r.note = Tr(L"Could not give the ZIP file its name back. The content is in this file: {0}", tmp);
            return r;
        }
        if (!ask.Retry(zip, err)) { r.done = r.overwritten = 0; return r; }
    }
    out.Published();
    r.done += removed;
    if (!src.empty() && r.done && r.note.empty() && std::any_of(recs.begin(), recs.end(), [](auto& x) { return x.e.encrypted(); }))
        r.note = Tr(L"This ZIP file contains encrypted files, but those just added are not encrypted.");
    return r;
}

}  // namespace

OpResult AddToZip(const std::vector<std::wstring>& src, const std::wstring& zip, const std::wstring& inner, Hooks& h, Progress& p) {
    return EditZip(zip, src, inner, {}, h, p);
}

OpResult RemoveFromZip(const std::wstring& zip, const std::vector<std::wstring>& items, Hooks& h, Progress& p) {
    return EditZip(zip, {}, L"", items, h, p);
}

}  // namespace core
