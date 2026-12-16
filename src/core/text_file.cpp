#include "core/text_file.h"

#include <algorithm>
#include <cstring>

#include "core/path_util.h"

namespace core {
using ull = unsigned long long;

DWORD TextFile::Open(const std::wstring& path) {
    Close();
    h_ = CreateFileW(ToApiPath(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                     OPEN_EXISTING, 0, nullptr);
    if (h_ == INVALID_HANDLE_VALUE) return GetLastError();
    LARGE_INTEGER s;
    if (!GetFileSizeEx(h_, &s)) return GetLastError();
    size_ = s.QuadPart;
    Detect();
    return 0;
}

void TextFile::OpenMemory(std::shared_ptr<const std::string> t) {
    Close();
    mem_ = std::move(t);
    size_ = mem_->size();
    enc = detected_ = Encoding::Utf8;
    bom_ = 0;
    binary_ = false;
}

void TextFile::Close() {
    mem_.reset();
    if (h_ != INVALID_HANDLE_VALUE) CloseHandle(h_);
    h_ = INVALID_HANDLE_VALUE;
    size_ = 0;
    cache_.clear();
}

size_t TextFile::Read(ull off, void* buf, size_t n) {
    if (off >= size_) return 0;
    n = (size_t)std::min<ull>(n, size_ - off);
    if (mem_) { memcpy(buf, mem_->data() + off, n); return n; }
    if (cache_.empty() || off < cacheAt_ || off + n > cacheAt_ + cache_.size()) {
        const size_t block = 256 * 1024;
        cacheAt_ = off > block / 4 ? off - block / 4 : 0;  // some room for scrolling back
        cache_.resize((size_t)std::min<ull>(std::max(block, n + block / 4), size_ - cacheAt_));
        OVERLAPPED o{};
        o.Offset = (DWORD)cacheAt_;
        o.OffsetHigh = (DWORD)(cacheAt_ >> 32);
        DWORD got = 0;
        if (!ReadFile(h_, cache_.data(), (DWORD)cache_.size(), &got, &o)) got = 0;
        cache_.resize(got);
    }
    if (off >= cacheAt_ + cache_.size()) return 0;
    n = std::min<size_t>(n, (size_t)(cacheAt_ + cache_.size() - off));
    memcpy(buf, cache_.data() + (off - cacheAt_), n);
    return n;
}

void TextFile::Detect() {
    std::vector<unsigned char> b(65536);
    b.resize(Read(0, b.data(), b.size()));
    size_t n = b.size();
    bom_ = 0;
    binary_ = false;
    enc = Encoding::Utf8;
    if (n >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) bom_ = 3;
    else if (n >= 2 && b[0] == 0xFF && b[1] == 0xFE) { enc = Encoding::Utf16LE; bom_ = 2; }
    else if (n >= 2 && b[0] == 0xFE && b[1] == 0xFF) { enc = Encoding::Utf16BE; bom_ = 2; }
    else {
        size_t zero[2] = {0, 0};
        for (size_t i = 0; i < n; ++i) if (!b[i]) ++zero[i & 1];
        if (zero[0] + zero[1]) {
            // UTF-16 text has its zero bytes nearly all on one side.
            if (zero[1] > n / 8 && zero[0] < zero[1] / 20 + 1) enc = Encoding::Utf16LE;
            else if (zero[0] > n / 8 && zero[1] < zero[0] / 20 + 1) enc = Encoding::Utf16BE;
            else binary_ = true;
        }
        if (enc == Encoding::Utf8) {
            for (size_t i = 0; i < n;) {
                int len = b[i] < 0x80 ? 1 : b[i] >= 0xC2 && b[i] < 0xE0 ? 2 : (b[i] & 0xF0) == 0xE0 ? 3 : b[i] >= 0xF0 && b[i] < 0xF5 ? 4 : 0;
                bool ok = len > 0;
                for (int k = 1; ok && k < len && i + k < n; ++k) ok = (b[i + k] & 0xC0) == 0x80;
                if (!ok) { enc = Encoding::Cp949; break; }
                i += len;
            }
        }
    }
    detected_ = enc;
}

unsigned TextFile::Unit(const unsigned char* p) const {
    return enc == Encoding::Utf16LE ? p[0] | p[1] << 8 : enc == Encoding::Utf16BE ? p[0] << 8 | p[1] : p[0];
}

int TextFile::DecodeOne(const unsigned char* p, size_t n, bool last, wchar_t out[2], int& outLen) const {
    outLen = 1;
    if (unit() == 2) {
        if (n < 2) { out[0] = 0xFFFD; return last ? (int)n : 0; }
        out[0] = (wchar_t)Unit(p);
        return 2;
    }
    if (p[0] < 0x80) { out[0] = p[0]; return 1; }
    if (enc == Encoding::Cp949) {
        if (n < 2) { out[0] = 0xFFFD; return last ? 1 : 0; }
        if (MultiByteToWideChar(949, MB_ERR_INVALID_CHARS, (LPCCH)p, 2, out, 2) == 1) return 2;
        out[0] = 0xFFFD;
        return 1;
    }
    int len = p[0] >= 0xC2 && p[0] < 0xE0 ? 2 : (p[0] & 0xF0) == 0xE0 ? 3 : p[0] >= 0xF0 && p[0] < 0xF5 ? 4 : 1;
    if (len > 1 && n < (size_t)len && !last) return 0;
    unsigned c = p[0] & (0xFF >> (len + 1));
    bool ok = len > 1 && n >= (size_t)len;
    for (int k = 1; ok && k < len; ++k) {
        ok = (p[k] & 0xC0) == 0x80;
        c = c << 6 | (p[k] & 0x3F);
    }
    if (!ok || (c >= 0xD800 && c < 0xE000) || c > 0x10FFFF) { out[0] = 0xFFFD; return 1; }
    if (c < 0x10000) out[0] = (wchar_t)c;
    else {
        c -= 0x10000;
        out[0] = (wchar_t)(0xD800 + (c >> 10));
        out[1] = (wchar_t)(0xDC00 + (c & 0x3FF));
        outLen = 2;
    }
    return len;
}

TextLine TextFile::Line(ull off) {
    TextLine l;
    l.start = off;
    unsigned char b[kMaxLine + 4];
    size_t n = Read(off, b, sizeof b), i = 0;
    bool atEnd = off + n >= size_;
    while (i < n && i < kMaxLine) {
        if (n - i >= (size_t)unit()) {
            unsigned u = Unit(b + i);
            if (u == '\n' || u == '\r') {
                l.at.push_back((unsigned)i);
                i += unit();
                if (u == '\r' && n - i >= (size_t)unit() && Unit(b + i) == '\n') i += unit();
                l.next = off + i;
                return l;
            }
        }
        wchar_t c[2];
        int len, used = DecodeOne(b + i, n - i, atEnd, c, len);
        if (!used) break;
        for (int k = 0; k < len; ++k) {
            l.text += c[k];
            l.at.push_back((unsigned)i);
        }
        i += used;
    }
    l.at.push_back((unsigned)i);
    l.next = off + i;
    return l;
}

ull TextFile::LineStart(ull off) {
    off = std::min(off, size_);
    ull lo = begin();
    if (off <= lo) return lo;
    int u = unit();
    off -= (off - lo) % u;
    ull from = off - lo > kMaxLine ? off - kMaxLine : lo;
    unsigned char b[kMaxLine + 2];
    size_t n = Read(from, b, (size_t)(off - from) + u), len = std::min<size_t>(n, (size_t)(off - from));
    for (size_t i = len; i >= (size_t)u; i -= u) {
        unsigned c = Unit(b + i - u);
        // A break between CR and LF belongs to the same line end.
        if (c == '\n' || (c == '\r' && !(i + u <= n && Unit(b + i) == '\n'))) return from + i;
    }
    if (from > lo && enc == Encoding::Utf8)
        for (size_t i = 0; i < len && (b[i] & 0xC0) == 0x80; ++i) ++from;
    return from;
}

ull TextFile::PrevLine(ull start) {
    ull lo = begin();
    int u = unit();
    if (start <= lo) return lo;
    unsigned char b[4];
    auto before = [&](ull p) { return p >= lo + u && Read(p - u, b, u) == (size_t)u ? Unit(b) : 0; };
    ull e = start;
    unsigned c = before(e);
    if (c == '\n') { e -= u; if (before(e) == '\r') e -= u; }
    else if (c == '\r') e -= u;
    return LineStart(e);
}

std::wstring TextFile::Decode(ull from, ull to) {
    to = std::min(to, size_);
    std::wstring s;
    std::vector<unsigned char> b(65536);
    while (from < to) {
        size_t n = Read(from, b.data(), (size_t)std::min<ull>(b.size(), to - from)), i = 0;
        if (!n) break;
        bool last = from + n >= to;
        while (i < n) {
            wchar_t c[2];
            int len, used = DecodeOne(b.data() + i, n - i, last, c, len);
            if (!used) break;
            s.append(c, len);
            i += used;
        }
        from += i;
    }
    return s;
}

std::string TextFile::Encode(const std::wstring& s) const {
    std::string r;
    if (unit() == 2) {
        for (wchar_t c : s) {
            char lo = (char)(c & 0xFF), hi = (char)(c >> 8);
            r += enc == Encoding::Utf16LE ? lo : hi;
            r += enc == Encoding::Utf16LE ? hi : lo;
        }
        return r;
    }
    UINT cp = enc == Encoding::Cp949 ? 949 : CP_UTF8;
    r.resize(WideCharToMultiByte(cp, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr));
    BOOL lost = FALSE;
    WideCharToMultiByte(cp, 0, s.c_str(), (int)s.size(), r.data(), (int)r.size(), nullptr, cp == 949 ? &lost : nullptr);
    if (lost) r.clear();  // such text cannot occur in the file; "?" would match by mistake
    return r;
}

ull TextFile::Find(const std::string& bytes, ull from, const std::atomic<bool>& cancel) {
    if (bytes.empty()) return npos;
    auto low = [](unsigned char c) { return (unsigned char)(c >= 'A' && c <= 'Z' ? c + 32 : c); };
    std::string q = bytes;
    for (auto& c : q) c = (char)low((unsigned char)c);
    // Horspool: skips ahead by up to the length of the query.
    size_t skip[256];
    for (auto& s : skip) s = q.size();
    for (size_t i = 0; i + 1 < q.size(); ++i) skip[(unsigned char)q[i]] = q.size() - 1 - i;
    std::vector<unsigned char> b((size_t)std::min<ull>(1 << 20, size_ > from ? size_ - from : 0));
    while (from + q.size() <= size_ && !cancel) {
        OVERLAPPED o{};
        o.Offset = (DWORD)from;
        o.OffsetHigh = (DWORD)(from >> 32);
        DWORD n = 0;
        if (mem_) n = (DWORD)Read(from, b.data(), b.size());
        else if (!ReadFile(h_, b.data(), (DWORD)b.size(), &n, &o)) n = 0;
        if (n < q.size()) break;
        for (DWORD i = 0; i < n; ++i) b[i] = low(b[i]);
        size_t i = 0;
        while (i + q.size() <= n) {
            if (!memcmp(b.data() + i, q.data(), q.size()) && (unit() == 1 || (from + i - begin()) % 2 == 0)) return from + i;
            i += std::max<size_t>(1, skip[b[i + q.size() - 1]]);
        }
        from += n - (q.size() - 1);
    }
    return npos;
}

}  // namespace core
