#include "core/zip.h"

#include <zlib.h>

#include <algorithm>
#include <map>
#include <mutex>
#include <set>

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

DWORD ReadDirectory(const std::wstring& path, ull size, ZipFile& z) {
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
    for (size_t p = 0; p + 46 <= d.size() && U4(&d[p]) == 0x02014b50;) {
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
        p += 46 + n + x + c;
        if (e.path.empty()) continue;
        auto [it, fresh] = seen.try_emplace(Lower(e.path), z.entries.size());
        if (fresh) z.entries.push_back(std::move(e));
        else if (!e.dir && !z.entries[it->second].dir) z.entries[it->second] = std::move(e);  // the later one counts
    }
    if (z.entries.empty() && count) return bad;
    return 0;
}

bool KnownMethod(unsigned m) { return m == 0 || m == 8 || m == 9; }  // stored, Deflate, Deflate64

constexpr DWORD E_ENCRYPTED = 0x20000001, E_METHOD = 0x20000002, E_DAMAGED = 0x20000003,
                E_PASSWORD = 0x20000004;  // ours, not Windows'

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

std::wstring Reason(DWORD e) {
    return e == E_ENCRYPTED ? L"지원하지 않는 암호 방식입니다: "
           : e == E_PASSWORD ? L"암호를 몰라 건너뛰었습니다: "
           : e == E_METHOD  ? L"지원하지 않는 압축 방식입니다: "
                            : L"손상된 파일입니다: ";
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
        Conflict c{src, dst, from, to, !from.isDir() && !to.isDir()};
        Choice ch;
        if (hasAll && (all != Choice::Overwrite || c.canOverwrite)) ch = all;
        else {
            Answer a = h.conflict ? h.conflict(c) : Answer{};
            ch = a.choice;
            if (a.all) { hasAll = true; all = ch; }
        }
        if (ch == Choice::KeepBoth) { dst = UniquePath(dst); return true; }
        if (ch == Choice::Overwrite && c.canOverwrite) return overwrite = true;
        if (ch == Choice::Cancel) r.cancelled = true;
        else ++r.skipped;
        return false;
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

bool SplitArchive(const std::wstring& path, std::wstring& zip, std::wstring& inner) {
    for (std::wstring p = path; !IsRoot(p); p = ParentPath(p)) {
        if (!IsZipName(p)) continue;
        DWORD a = GetFileAttributesW(ToApiPath(p).c_str());
        if (a == INVALID_FILE_ATTRIBUTES) continue;
        if (a & FILE_ATTRIBUTE_DIRECTORY) return false;
        zip = p;
        inner = path.size() > p.size() ? path.substr(p.size() + 1) : L"";
        return true;
    }
    return false;
}

std::shared_ptr<const ZipFile> OpenZip(const std::wstring& path, DWORD* err) {
    static std::mutex lock;
    static std::shared_ptr<const ZipFile> last[2];  // one for each panel
    static FileInfo info[2];
    static int turn = 0;
    FileInfo i = Stat(path, err);
    if (!i.exists()) return nullptr;
    {
        std::lock_guard<std::mutex> l(lock);
        for (int k = 0; k < 2; ++k)
            if (last[k] && SamePath(last[k]->path, path) && info[k].size == i.size && !CompareFileTime(&info[k].mtime, &i.mtime)) {
                *err = 0;
                return last[k];
            }
    }
    auto z = std::make_shared<ZipFile>();
    z->path = path;
    *err = ReadDirectory(path, i.size, *z);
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
    turn ^= 1;
    return z;
}

DWORD ReadZipFile(const std::wstring& zip, const std::wstring& inner, ull limit, std::string& out) {
    DWORD err = 0;
    auto z = OpenZip(zip, &err);
    if (!z) return err;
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
    r.undo.title = L"압축 풀기: " + LeafName(zip);
    DWORD err = 0;
    auto z = OpenZip(zip, &err);
    File f;
    if (z) err = f.OpenRead(zip);
    if (err) {
        r.skipped = 1;
        r.note = err == ERROR_FILE_CORRUPT ? L"ZIP 파일이 손상되었거나 ZIP 형식이 아닙니다." : L"ZIP 파일을 열 수 없습니다.";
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
            err = out.ok() ? keys.Unpack(f, *z, *w.e, out, p) : GetLastError();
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
            if (err >= E_ENCRYPTED && err <= E_PASSWORD) {
                ++r.skipped;
                if (r.note.empty()) r.note = Reason(err) + LeafName(w.e->path);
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

void Central(Out& o, const Packed& e) {
    bool far_ = e.offset >= 0xFFFFFFFF;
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
    o.n4(far_ ? 0xFFFFFFFF : e.offset);
    o.str(e.name);
    if (x) {
        o.n2(1);
        o.n2(x);
        if (e.big) { o.n8(e.size); o.n8(e.packed); }
        if (far_) o.n8(e.offset);
    }
    o.n2(0x5455);
    o.n2(5);
    o.b.push_back(1);
    o.n4(e.unix);
}

}  // namespace

OpResult PackItems(const std::vector<std::wstring>& src, const std::wstring& zipPath, Hooks& h, Progress& p) {
    OpResult r;
    Asker ask{h, r};
    std::wstring zip = zipPath;
    r.undo.title = L"압축: " + LeafName(zip);
    struct Work { std::wstring path, rel; FileInfo i; };
    std::vector<Work> work;
    FileInfo total;
    total.attr = FILE_ATTRIBUTE_NORMAL;
    GetSystemTimeAsFileTime(&total.mtime);
    auto scan = [&](auto& self, const std::wstring& path, const std::wstring& rel) -> void {
        if (p.cancel || SamePath(path, zip)) return;
        FileInfo i = Stat(path);
        if (!i.exists()) { ++r.skipped; if (r.note.empty()) r.note = L"읽을 수 없습니다: " + LeafName(path); return; }
        if (i.isDir() && i.link) { ++r.skipped; if (r.note.empty()) r.note = L"링크 폴더는 건너뛰었습니다: " + LeafName(path); return; }
        work.push_back({path, rel, i});
        if (!i.isDir()) { p.totalBytes += i.size; total.size += i.size; ++p.totalItems; return; }
        ListResult l = ListDirectory(path, {true, false}, &p.cancel);
        if (l.error) { ++r.skipped; if (r.note.empty()) r.note = L"폴더를 읽을 수 없습니다: " + LeafName(path); return; }
        SortEntries(l.entries, {});
        for (auto& e : l.entries) self(self, JoinPath(path, e.name), rel + L"/" + e.name);
    };
    for (auto& s : src) scan(scan, s, LeafName(s));
    bool overwrite = false;
    if (work.empty() || p.cancel || !ask.Target(src[0], total, zip, overwrite)) { r.cancelled = r.cancelled || p.cancel; return r; }

    std::wstring tmp = TempName(ParentPath(zip));
    File out;
    for (;;) {
        out.h = CreateFileW(ToApiPath(tmp).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
        if (out.ok()) break;
        if (!ask.Retry(ParentPath(zip), GetLastError())) return r;
    }
    std::vector<Packed> done;
    ull pos = 0;
    DWORD fatal = 0;  // writing failed: nothing can be saved
    auto seek = [&](ull to) {
        LARGE_INTEGER l;
        l.QuadPart = (LONGLONG)to;
        return SetFilePointerEx(out.h, l, nullptr, FILE_BEGIN) ? 0 : GetLastError();
    };
    Bytes in(256 * 1024), buf(256 * 1024);
    for (auto& w : work) {
        if (p.cancel || fatal || r.cancelled) break;
        p.SetCurrent(LeafName(w.path));
        Packed e;
        e.dir = w.i.isDir();
        e.name = Utf8(w.rel) + (e.dir ? "/" : "");
        if (e.name.size() > 0xFFFF) { ++r.skipped; continue; }
        e.offset = pos;
        e.attr = w.i.attr;
        e.big = !e.dir && w.i.size >= 0xF0000000ull;
        SYSTEMTIME u, l;
        FILETIME local;
        WORD d = 0x21, t = 0;
        if (FileTimeToSystemTime(&w.i.mtime, &u) && SystemTimeToTzSpecificLocalTime(nullptr, &u, &l) && SystemTimeToFileTime(&l, &local))
            FileTimeToDosDateTime(&local, &d, &t);
        e.date = d;
        e.time = t;
        e.unix = (unsigned)((((ull)w.i.mtime.dwHighDateTime << 32 | w.i.mtime.dwLowDateTime) / 10000000) - 11644473600ull);
        File f;
        if (!e.dir) {
            DWORD err;
            bool again;
            do {
                err = f.OpenRead(w.path);
                again = err && ask.Retry(w.path, err);
            } while (again);
            if (err) continue;
        }
        Bytes head = LocalHeader(e);
        if ((fatal = out.Write(head.data(), head.size()))) break;
        pos += head.size();
        bool bad = false;
        if (!e.dir) {
            z_stream s{};
            if (deflateInit2(&s, 6, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) { fatal = ERROR_NOT_ENOUGH_MEMORY; break; }
            ull before = p.bytes;
            DWORD n = 0;
            do {
                if (!ReadFile(f.h, in.data(), (DWORD)in.size(), &n, nullptr)) { bad = true; break; }
                e.size += n;
                p.bytes += n;
                e.crc = (unsigned)crc32(e.crc, in.data(), n);
                s.next_in = in.data();
                s.avail_in = n;
                do {
                    s.next_out = buf.data();
                    s.avail_out = (uInt)buf.size();
                    deflate(&s, n ? Z_NO_FLUSH : Z_FINISH);
                    size_t got = buf.size() - s.avail_out;
                    if (got && !(fatal = out.Write(buf.data(), got))) e.packed += got;
                } while (!fatal && !s.avail_out);
            } while (n && !fatal && !p.cancel);
            deflateEnd(&s);
            if (fatal || p.cancel) break;
            if (!e.big && (e.size >= 0xFFFFFFFF || e.packed >= 0xFFFFFFFF)) bad = true;  // grew while being read
            if (bad) {
                ++r.skipped;
                if (r.note.empty()) r.note = L"읽는 중 문제가 생겨 건너뛰었습니다: " + LeafName(w.path);
                p.bytes = before + w.i.size;
                pos = e.offset;
                if ((fatal = seek(pos))) break;
                continue;
            }
            pos += e.packed;
            head = LocalHeader(e);  // now with the real sizes and checksum
            if ((fatal = seek(e.offset)) || (fatal = out.Write(head.data(), head.size())) || (fatal = seek(pos))) break;
            ++r.done;
            ++p.items;
        }
        done.push_back(std::move(e));
    }
    if (p.cancel) r.cancelled = true;
    if (!fatal && !r.cancelled && !done.empty()) {
        Out o;
        for (auto& e : done) Central(o, e);
        ull len = o.b.size();
        bool big = pos >= 0xFFFFFFFF || done.size() >= 0xFFFF || len >= 0xFFFFFFFF;
        if (big) {
            ull at = pos + len;
            o.n4(0x06064b50);
            o.n8(44);
            o.n2(45);
            o.n2(45);
            o.n4(0);
            o.n4(0);
            o.n8(done.size());
            o.n8(done.size());
            o.n8(len);
            o.n8(pos);
            o.n4(0x07064b50);
            o.n4(0);
            o.n8(at);
            o.n4(1);
        }
        o.n4(0x06054b50);
        o.n4(0);
        o.n2(big ? 0xFFFF : (unsigned)done.size());
        o.n2(big ? 0xFFFF : (unsigned)done.size());
        o.n4(big ? 0xFFFFFFFF : len);
        o.n4(big ? 0xFFFFFFFF : pos);
        o.n2(0);
        fatal = out.Write(o.b.data(), o.b.size());
        if (!fatal && !SetEndOfFile(out.h)) fatal = GetLastError();  // a skipped file may have left a tail
        out.Close();
        if (!fatal) fatal = Publish(tmp, zip, overwrite);
        if (!fatal) {
            if (overwrite) ++r.overwritten;
            else r.undo.steps.push_back({UndoStep::CreatedTree, zip, L""});
            return r;
        }
    }
    out.Close();
    DeleteFileW(ToApiPath(tmp).c_str());
    r.done = 0;
    if (fatal) {
        ++r.skipped;
        r.note = fatal == ERROR_DISK_FULL ? L"디스크 공간이 부족해 압축하지 못했습니다." : L"ZIP 파일을 쓰지 못했습니다.";
    } else if (!r.cancelled && r.note.empty()) {
        r.note = L"압축할 파일이 없습니다.";
    }
    return r;
}

}  // namespace core
