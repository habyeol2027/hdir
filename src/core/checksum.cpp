#include "core/checksum.h"

#include <bcrypt.h>
#include <zlib.h>

#include <algorithm>
#include <cwctype>

#include "core/dir_listing.h"
#include "core/file_ops.h"
#include "core/path_util.h"
#include "core/text_file.h"

namespace core {

static const struct { const wchar_t *name, *ext; size_t digits; LPCWSTR id; } kKinds[kHashKinds] = {
    {L"SHA-256", L".sha256", 64, BCRYPT_SHA256_ALGORITHM}, {L"SHA-512", L".sha512", 128, BCRYPT_SHA512_ALGORITHM},
    {L"SHA-1", L".sha1", 40, BCRYPT_SHA1_ALGORITHM},       {L"MD5", L".md5", 32, BCRYPT_MD5_ALGORITHM},
    {L"CRC32", L".sfv", 8, nullptr}};

const wchar_t* HashName(HashKind k) { return kKinds[(int)k].name; }
const wchar_t* HashFileExt(HashKind k) { return kKinds[(int)k].ext; }
bool HashKindOf(size_t digits, HashKind& k) {
    for (int i = 0; i < kHashKinds; ++i) if (kKinds[i].digits == digits) { k = (HashKind)i; return true; }
    return false;
}

static bool Hex(wchar_t c) { return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F'); }
static std::wstring Lower(std::wstring s) {
    for (auto& c : s) if (c >= L'A' && c <= L'Z') c += 32;
    return s;
}

DWORD HashFile(const std::wstring& path, HashKind k, std::wstring& out, const std::atomic<bool>& cancel,
               std::atomic<unsigned long long>& bytes) {
    out.clear();
    HANDLE f = CreateFileW(ToApiPath(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE) return GetLastError();
    if (GetFileType(f) != FILE_TYPE_DISK) { CloseHandle(f); return ERROR_NOT_SUPPORTED; }  // a device would not end
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    uLong crc = crc32(0, nullptr, 0);
    const bool own = k == HashKind::Crc32;
    DWORD err = 0;
    if (!own && (BCryptOpenAlgorithmProvider(&alg, kKinds[(int)k].id, nullptr, 0) < 0 || BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0) < 0))
        err = ERROR_NOT_SUPPORTED;
    std::vector<unsigned char> b(1 << 20);
    while (!err) {
        DWORD n = 0;
        if (cancel) err = ERROR_CANCELLED;
        else if (!ReadFile(f, b.data(), (DWORD)b.size(), &n, nullptr)) err = GetLastError();
        if (err || !n) break;
        if (own) crc = crc32(crc, b.data(), n);
        else if (BCryptHashData(h, b.data(), n, 0) < 0) err = ERROR_INVALID_DATA;
        bytes += n;
    }
    if (!err) {
        std::vector<unsigned char> v(kKinds[(int)k].digits / 2);
        if (own) for (int i = 0; i < 4; ++i) v[i] = (unsigned char)(crc >> (24 - 8 * i));
        else if (BCryptFinishHash(h, v.data(), (ULONG)v.size(), 0) < 0) err = ERROR_INVALID_DATA;
        if (!err) for (unsigned char c : v) { out += L"0123456789abcdef"[c >> 4]; out += L"0123456789abcdef"[c & 15]; }
    }
    if (h) BCryptDestroyHash(h);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(f);
    return err;
}

std::wstring FindChecksum(const std::wstring& s, HashKind& k) {
    std::wstring best;
    for (size_t i = 0; i < s.size();) {
        if (!iswalnum(s[i])) { ++i; continue; }
        size_t j = i;
        bool hex = true;
        for (; j < s.size() && iswalnum(s[j]); ++j) hex = hex && Hex(s[j]);
        HashKind q;
        // A date such as 20240131 has eight digits too, so the longest one counts.
        if (hex && j - i > best.size() && HashKindOf(j - i, q)) { best = s.substr(i, j - i); k = q; }
        i = j;
    }
    return Lower(best);
}

bool IsChecksumList(const std::wstring& path) {
    std::wstring n = Lower(LeafName(path));
    for (auto* s : {L"sha256sums", L"sha512sums", L"sha1sums", L"md5sums"}) if (n == s) return true;
    for (auto& k : kKinds) {
        std::wstring e = k.ext;
        if (n.size() > e.size() && !n.compare(n.size() - e.size(), e.size(), e)) return true;
    }
    return false;
}

// One line of a list. false: a note, or something else.
static bool ReadLine(const std::wstring& s, const std::wstring& list, ListedFile& x) {
    if (s.empty() || s[0] == L';' || s[0] == L'#') return false;
    auto allHex = [&](size_t from) { return std::all_of(s.begin() + from, s.end(), Hex); };
    const bool escaped = s[0] == L'\\';
    size_t from = escaped, to = from;
    while (to < s.size() && Hex(s[to])) ++to;
    if (HashKindOf(to - from, x.kind) && (to == s.size() || (iswspace(s[to]) && x.kind != HashKind::Crc32))) {  // sha256sum
        x.sum = s.substr(from, to - from);
        if (to == s.size()) {  // nothing but the checksum: it belongs to the file that the list is named after
            std::wstring n = LeafName(list);
            x.name = n.substr(0, n.rfind(L'.'));
            return true;
        }
        size_t i = to + 1;
        if (i < s.size() && (s[i] == L' ' || s[i] == L'*')) ++i;
        for (; i < s.size(); ++i) {
            wchar_t c = s[i];
            if (escaped && c == L'\\' && i + 1 < s.size()) { c = s[++i]; if (c == L'n') c = L'\n'; }
            x.name += c;
        }
        return !x.name.empty();
    }
    size_t open = s.find(L" ("), close = s.rfind(L") = ");
    if (open != std::wstring::npos && close != std::wstring::npos && close > open + 2) {  // BSD
        x.sum = s.substr(close + 4);
        x.name = s.substr(open + 2, close - open - 2);
        return allHex(close + 4) && HashKindOf(x.sum.size(), x.kind);
    }
    size_t i = s.find_last_of(L" \t");  // SFV
    if (i == std::wstring::npos || s.size() - i != 9 || !allHex(i + 1)) return false;
    x.sum = s.substr(i + 1);
    x.kind = HashKind::Crc32;
    while (i && iswspace(s[i - 1])) --i;
    x.name = s.substr(0, i);
    return !x.name.empty();
}

DWORD ReadChecksumList(const std::wstring& path, std::vector<ListedFile>& out) {
    out.clear();
    TextFile f;
    if (DWORD e = f.Open(path)) return e;
    if (f.size() > (64u << 20)) return ERROR_FILE_TOO_LARGE;
    for (unsigned long long at = f.begin(); at < f.size();) {
        TextLine l = f.Line(at);
        if (l.next <= at) break;
        at = l.next;
        std::wstring s = l.text;
        while (!s.empty() && iswspace(s.back())) s.pop_back();
        ListedFile x;
        if (!ReadLine(s, path, x)) continue;
        x.sum = Lower(x.sum);
        std::wstring n = x.name;
        std::replace(n.begin(), n.end(), L'/', L'\\');
        // A list from a stranger must not make this PC sign in at a server of theirs, nor open a device.
        if (n[0] != L'\\') {
            std::wstring full = n.size() > 2 && n[1] == L':' && n[2] == L'\\' ? n : JoinPath(ParentPath(path), n);
            std::wstring b(32768, L'\0');
            DWORD len = GetFullPathNameW(full.c_str(), (DWORD)b.size(), b.data(), nullptr);
            if (len && len < b.size() && b.rfind(L"\\\\.\\", 0) != 0) x.path = b.substr(0, len);
        }
        out.push_back(std::move(x));
    }
    return out.empty() ? ERROR_INVALID_DATA : 0;
}

DWORD WriteChecksumList(const std::wstring& path, HashKind k, const std::vector<std::pair<std::wstring, std::wstring>>& v) {
    std::wstring dir = ParentPath(path), all;
    if (dir.back() != L'\\') dir += L'\\';
    for (auto& [file, sum] : v) {
        std::wstring n = file;
        if (n.size() > dir.size() && SamePath(n.substr(0, dir.size()), dir)) {
            n = n.substr(dir.size());
            std::replace(n.begin(), n.end(), L'\\', L'/');
        }
        all += k == HashKind::Crc32 ? n + L" " + sum + L"\r\n" : sum + L" *" + n + L"\n";
    }
    std::string u(WideCharToMultiByte(CP_UTF8, 0, all.data(), (int)all.size(), nullptr, 0, nullptr, nullptr), '\0');
    WideCharToMultiByte(CP_UTF8, 0, all.data(), (int)all.size(), u.data(), (int)u.size(), nullptr, nullptr);
    HANDLE f = CreateFileW(ToApiPath(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return GetLastError();
    DWORD n = 0, err = WriteFile(f, u.data(), (DWORD)u.size(), &n, nullptr) ? 0 : GetLastError();
    CloseHandle(f);
    return err;
}

std::vector<FileToHash> FilesBelow(const std::vector<std::wstring>& paths, const std::atomic<bool>& cancel, int& unreadable) {
    std::vector<FileToHash> v;
    unreadable = 0;
    for (auto& p : paths) {
        FileInfo i = Stat(p);
        if (!i.isDir()) { v.push_back({p, i.size}); continue; }
        std::vector<std::wstring> dirs{p};
        while (!dirs.empty() && !cancel) {
            std::wstring d = dirs.back();
            dirs.pop_back();
            ListResult r = ListDirectory(d, {true, false}, &cancel);
            if (r.error) { ++unreadable; continue; }
            SortEntries(r.entries, {});
            std::vector<std::wstring> sub;
            for (auto& e : r.entries) {
                if (e.isParent()) continue;
                std::wstring q = JoinPath(d, e.name);
                if (!e.isDir()) v.push_back({q, e.size});
                else if (!(e.attr & FILE_ATTRIBUTE_REPARSE_POINT) || !Stat(q).link) sub.push_back(q);
            }
            dirs.insert(dirs.end(), sub.rbegin(), sub.rend());
        }
    }
    return v;
}

}  // namespace core
