#include "core/archive.h"

#include <zlib.h>

#include <algorithm>
#include <cstring>
#include <vector>

#include "core/path_util.h"

namespace core {
namespace {

using i64 = long long;
enum { R_EOF = 1, R_OK = 0, R_WARN = -20, R_FATAL = -30 };
enum { FMT_MASK = 0xFF0000, FMT_TAR = 0x30000, FMT_PAX = 0x30002, FMT_PAX_RESTRICTED = 0x30003, FMT_RAR = 0xD0000 };
enum { T_MASK = 0170000, T_DIR = 0040000, T_FILE = 0100000 };

// The functions of libarchive, with void* for its handles.
struct Api {
    HMODULE dll = nullptr;
    void* (*create)() = nullptr;
    int (*destroy)(void*) = nullptr;
    int (*tar)(void*) = nullptr;
    int (*sevenZip)(void*) = nullptr;
    int (*rar)(void*) = nullptr;
    int (*rar5)(void*) = nullptr;
    int (*filters)(void*) = nullptr;
    int (*setRead)(void*, i64 (*)(void*, void*, const void**)) = nullptr;
    int (*setSkip)(void*, i64 (*)(void*, void*, i64)) = nullptr;
    int (*setSeek)(void*, i64 (*)(void*, void*, i64, int)) = nullptr;
    int (*setData)(void*, void*) = nullptr;
    int (*open)(void*) = nullptr;
    int (*next)(void*, void**) = nullptr;
    i64 (*data)(void*, void*, size_t) = nullptr;
    int (*encryptedEntries)(void*) = nullptr;
    int (*format)(void*) = nullptr;
    const char* (*error)(void*) = nullptr;
    const char* (*name)(void*) = nullptr;
    const wchar_t* (*nameW)(void*) = nullptr;
    const char* (*hardlink)(void*) = nullptr;
    const wchar_t* (*hardlinkW)(void*) = nullptr;
    unsigned short (*type)(void*) = nullptr;
    i64 (*size)(void*) = nullptr;
    int (*sized)(void*) = nullptr;
    i64 (*mtime)(void*) = nullptr;
    int (*timed)(void*) = nullptr;
    int (*encrypted)(void*) = nullptr;
    bool ready = false;

    Api() {
        dll = LoadLibraryExW(L"archiveint.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dll) return;
        bool all = true;
        auto get = [&](auto& f, const char* what) {
            FARPROC p = GetProcAddress(dll, what);
            static_assert(sizeof f == sizeof p);
            memcpy(&f, &p, sizeof p);
            return p != nullptr;
        };
        all &= get(create, "archive_read_new");
        all &= get(destroy, "archive_read_free");
        all &= get(tar, "archive_read_support_format_tar");
        all &= get(filters, "archive_read_support_filter_all");
        all &= get(setRead, "archive_read_set_read_callback");
        all &= get(setSkip, "archive_read_set_skip_callback");
        all &= get(setSeek, "archive_read_set_seek_callback");
        all &= get(setData, "archive_read_set_callback_data");
        all &= get(open, "archive_read_open1");
        all &= get(next, "archive_read_next_header");
        all &= get(data, "archive_read_data");
        all &= get(format, "archive_format");
        all &= get(error, "archive_error_string");
        all &= get(name, "archive_entry_pathname");
        all &= get(nameW, "archive_entry_pathname_w");
        all &= get(hardlink, "archive_entry_hardlink");
        all &= get(hardlinkW, "archive_entry_hardlink_w");
        all &= get(type, "archive_entry_filetype");
        all &= get(size, "archive_entry_size");
        all &= get(sized, "archive_entry_size_is_set");
        all &= get(mtime, "archive_entry_mtime");
        all &= get(timed, "archive_entry_mtime_is_set");
        ready = all;
        // Not in every version.
        get(sevenZip, "archive_read_support_format_7zip");
        get(rar, "archive_read_support_format_rar");
        get(rar5, "archive_read_support_format_rar5");
        get(encrypted, "archive_entry_is_data_encrypted");
        get(encryptedEntries, "archive_read_has_encrypted_entries");
    }
};
const Api& Lib() {
    static const Api a;
    return a;
}

std::wstring Widen(const char* s, UINT cp, DWORD flags) {
    int n = MultiByteToWideChar(cp, flags, s, -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(cp, flags, s, -1, w.data(), n);
    return w;
}

// Names that an archive has in Unicode come as such. Others, as in most TAR files, are mere bytes: these arrive
// unchanged as narrow text, and as a useless wide one with one letter for each byte.
std::wstring NameOf(const Api& api, void* a, void* e) {
    const char* raw = api.name(e);
    const wchar_t* wide = api.nameW(e);
    if (raw && std::any_of(raw, raw + strlen(raw), [](char c) { return (unsigned char)c > 127; })) {
        int f = api.format(a);
        bool bytes = (f & FMT_MASK) == FMT_TAR || f == FMT_RAR;
        std::wstring w = bytes ? Widen(raw, CP_UTF8, MB_ERR_INVALID_CHARS) : L"";
        if (!w.empty()) return w;
        if (bytes && f != FMT_PAX && f != FMT_PAX_RESTRICTED) return Widen(raw, CP_ACP, 0);
    }
    return wide ? wide : raw ? Widen(raw, CP_ACP, 0) : L"";
}

// libarchive does not check the content of RAR files that is stored without compression, so the checksums are
// read here. One for each file and folder, in the order of the archive.
struct RarSum { bool known = false; unsigned crc = 0; unsigned long long size = 0; };

std::vector<RarSum> ReadRarSums(HANDLE f) {
    std::vector<RarSum> out;
    std::vector<unsigned char> b;
    auto read = [&](unsigned long long at, size_t n) {
        OVERLAPPED o{};
        o.Offset = (DWORD)at;
        o.OffsetHigh = (DWORD)(at >> 32);
        DWORD got = 0;
        b.resize(n);
        if (!ReadFile(f, b.data(), (DWORD)n, &got, &o)) got = 0;
        b.resize(got);
        return got;
    };
    auto num = [&](size_t at, int n) {  // past the end: 0
        unsigned long long v = 0;
        for (int i = n; i-- > 0;) v = v << 8 | (at + (size_t)i < b.size() ? b[at + (size_t)i] : 0);
        return v;
    };
    static const unsigned char sign[] = {'R', 'a', 'r', '!', 26, 7};
    if (read(0, 8) < 8 || memcmp(b.data(), sign, 6)) return out;
    unsigned long long at;
    if (!b[6]) {  // RAR 4 and older
        for (at = 7; read(at, 40) >= 7;) {
            unsigned type = b[2], flags = (unsigned)num(3, 2), head = (unsigned)num(5, 2);
            unsigned long long more = flags & 0x8000 || type == 0x74 ? num(7, 4) : 0;
            if (head < 7 || type == 0x7B || (type == 0x73 && flags & 0x80)) break;  // the end, or encrypted from here on
            if ((type == 0x74 || type == 0x7A) && flags & 0x100) more |= num(32, 4) << 32;
            if (type == 0x74) {
                unsigned long long size = num(11, 4) | (flags & 0x100 ? num(36, 4) << 32 : 0);
                out.push_back({!(flags & 3) && (flags & 0xE0) != 0xE0, (unsigned)num(16, 4), size});
            }
            if (more > 1ull << 62) break;
            at += head + more;
        }
        return out;
    }
    for (at = 8; read(at, 128) >= 7;) {
        size_t p = 4;
        auto vint = [&] {
            unsigned long long v = 0;
            for (int s = 0; p < b.size() && s < 63; s += 7) {
                unsigned char c = b[p++];
                v |= (unsigned long long)(c & 127) << s;
                if (c < 128) break;
            }
            return v;
        };
        unsigned long long head = vint(), start = p, type = vint(), flags = vint(), data = 0;
        if (flags & 1) vint();
        if (flags & 2) data = vint();
        if (!head || head > 4 << 20 || data > 1ull << 62 || type == 4 || type == 5) break;
        if (type == 2) {
            unsigned long long what = vint(), size = vint();
            vint();  // attributes
            if (what & 2) p += 4;
            out.push_back({(what & 5) == 4 && !(flags & 0x18), (unsigned)num(p, 4), size});
        }
        at += start + head + data;
    }
    return out;
}

}  // namespace

size_t ForeignExt(const std::wstring& n) {
    for (const wchar_t* x : {L".7z", L".rar", L".tar", L".tar.gz", L".tgz", L".tar.bz2", L".tbz2", L".tbz", L".tar.xz", L".txz", L".tar.zst", L".tzst"}) {
        size_t len = wcslen(x);
        if (n.size() > len && n[n.size() - len - 1] != L'\\' && !_wcsicmp(n.c_str() + n.size() - len, x)) return len;
    }
    return 0;
}

struct ArchiveReader::State {
    std::wstring path;
    const std::atomic<bool>* cancel = nullptr;
    HANDLE file = INVALID_HANDLE_VALUE;
    i64 length = 0;
    void* a = nullptr;
    unsigned long long at = 0;  // how many items were passed
    DWORD ioError = 0;
    int restarts = 0;  // after damage
    std::vector<unsigned char> in, out;
    std::vector<RarSum> sums;
    bool summed = false;

    void Close() {
        if (a) Lib().destroy(a);
        a = nullptr;
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
        file = INVALID_HANDLE_VALUE;
        at = 0;
    }
    i64 Where() const {
        LARGE_INTEGER p{};
        return SetFilePointerEx(file, {}, &p, FILE_CURRENT) ? p.QuadPart : -1;
    }
    i64 MoveTo(i64 to) {
        LARGE_INTEGER p;
        p.QuadPart = to;
        if (to >= 0 && SetFilePointerEx(file, p, nullptr, FILE_BEGIN)) return to;
        ioError = to < 0 ? 0 : GetLastError();
        return R_FATAL;
    }

    static i64 OnRead(void*, void* self, const void** b) {
        auto* s = (State*)self;
        DWORD n = 0;
        if (s->cancel && *s->cancel) s->ioError = ERROR_CANCELLED;
        else if (!ReadFile(s->file, s->in.data(), (DWORD)s->in.size(), &n, nullptr)) s->ioError = GetLastError();
        *b = s->in.data();
        return s->ioError ? -1 : (i64)n;
    }
    static i64 OnSkip(void*, void* self, i64 n) {  // never past the end, or a truncated file would look complete
        auto* s = (State*)self;
        i64 p = s->Where(), by = std::min(n, s->length - p);
        return p < 0 || by <= 0 || s->MoveTo(p + by) < 0 ? 0 : by;
    }
    static i64 OnSeek(void*, void* self, i64 n, int from) {
        auto* s = (State*)self;
        return s->MoveTo(n + (from == SEEK_CUR ? s->Where() : from == SEEK_END ? s->length : 0));
    }

    DWORD Start() {
        Close();
        ioError = 0;
        const Api& api = Lib();
        if (!api.ready) return ERROR_NOT_SUPPORTED;
        size_t ext = ForeignExt(path);
        std::wstring x = path.substr(path.size() - ext);
        if ((!_wcsicmp(x.c_str(), L".7z") && !api.sevenZip) || (!_wcsicmp(x.c_str(), L".rar") && !api.rar && !api.rar5)) return ERROR_NOT_SUPPORTED;
        file = CreateFileW(ToApiPath(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        LARGE_INTEGER size{};
        if (file == INVALID_HANDLE_VALUE || !GetFileSizeEx(file, &size)) return GetLastError();
        length = size.QuadPart;
        if (!(a = api.create())) return ERROR_NOT_ENOUGH_MEMORY;
        // Only these formats: libarchive knows more, but each is one more way in for a malicious file.
        api.tar(a);
        if (api.sevenZip) api.sevenZip(a);
        if (api.rar) api.rar(a);
        if (api.rar5) api.rar5(a);
        api.filters(a);
        api.setRead(a, OnRead);
        api.setSkip(a, OnSkip);
        api.setSeek(a, OnSeek);
        api.setData(a, this);
        in.resize(128 << 10);
        return api.open(a) < R_WARN ? Failure() : 0;
    }
    DWORD Failure() const {
        if (ioError) return ioError;
        const char* why = a ? Lib().error(a) : nullptr;
        if (why && strstr(why, "ncrypt")) return ERROR_FILE_ENCRYPTED;
        if (why && strstr(why, "upported")) return ERROR_INVALID_FUNCTION;
        return ERROR_FILE_CORRUPT;
    }
    DWORD Header(void*& e) {
        if (cancel && *cancel) return ERROR_CANCELLED;
        int r = Lib().next(a, &e);
        if (r == R_EOF) return ERROR_NO_MORE_FILES;
        if (r < R_WARN) return Failure();
        ++at;
        return 0;
    }
    DWORD Content(const std::function<DWORD(const unsigned char*, size_t)>& sink) {
        out.resize(128 << 10);
        for (;;) {
            if (cancel && *cancel) return ERROR_CANCELLED;
            i64 n = Lib().data(a, out.data(), out.size());
            if (!n) return 0;
            if (n < 0) return Failure();
            if (DWORD e = sink(out.data(), (size_t)n)) return e;
        }
    }
};

ArchiveReader::ArchiveReader() : s_(std::make_unique<State>()) {}
ArchiveReader::~ArchiveReader() { s_->Close(); }

DWORD ArchiveReader::Open(const std::wstring& path, const std::atomic<bool>* cancel) {
    s_->path = path;
    s_->cancel = cancel;
    s_->restarts = 0;
    s_->summed = false;
    s_->sums.clear();
    return s_->Start();
}

DWORD ArchiveReader::Next(ArchiveItem& item) {
    const Api& api = Lib();
    void* e = nullptr;
    if (!s_->a) return ERROR_FILE_CORRUPT;
    if (DWORD err = s_->Header(e)) return err;
    item = {};
    item.name = NameOf(api, s_->a, e);
    int type = api.type(e) & T_MASK;
    item.dir = type == T_DIR;
    item.link = (type && type != T_DIR && type != T_FILE) || api.hardlink(e) || api.hardlinkW(e);  // devices too
    item.encrypted = api.encrypted && api.encrypted(e);
    item.sized = api.sized(e) != 0;
    i64 size = item.sized ? api.size(e) : 0;
    item.size = size > 0 ? (unsigned long long)size : 0;
    if (api.timed(e)) {
        i64 t = api.mtime(e);
        if (t > -11644473600LL && t < 900000000000LL) {
            t = (t + 11644473600LL) * 10000000;
            item.mtime = {(DWORD)t, (DWORD)(t >> 32)};
        }
    }
    return 0;
}

DWORD ArchiveReader::Read(unsigned long long index, const std::function<DWORD(const unsigned char*, size_t)>& sink) {
    State& s = *s_;
    if (!s.a || s.at > index) {
        // After damage the rest may still be readable from a new start, but when the beginning has to be unpacked
        // each time, trying that for every file could take hours.
        if (s.restarts > 3) return ERROR_FILE_CORRUPT;
        if (DWORD e = s.Start()) return e;
    }
    DWORD err = 0;
    void* e = nullptr;
    while (!err && s.at <= index) err = s.Header(e);
    if (err == ERROR_NO_MORE_FILES) err = ERROR_FILE_CORRUPT;
    DWORD own = 0;
    if (!err) {
        if (!s.summed) {
            i64 p = s.Where();
            if (!_wcsicmp(s.path.c_str() + s.path.size() - ForeignExt(s.path), L".rar")) s.sums = ReadRarSums(s.file);
            s.MoveTo(p);
            s.summed = true;
        }
        unsigned crc = 0;
        unsigned long long made = 0;
        err = s.Content([&](const unsigned char* b, size_t n) {
            if (!s.sums.empty()) crc = (unsigned)crc32(crc, b, (uInt)n);
            made += n;
            return own = sink(b, n);
        });
        if (own) return own;  // the archive is fine
        if (!err && index < s.sums.size() && s.sums[index].known && s.sums[index].size == made && s.sums[index].crc != crc)
            return ERROR_FILE_CORRUPT;  // only this file
    }
    if (err && err != ERROR_CANCELLED) {
        ++s.restarts;
        s.Close();
    }
    return err;
}

}  // namespace core
