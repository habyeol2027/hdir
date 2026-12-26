#include "core/path_util.h"

#include <windows.h>

#include <algorithm>
#include <cwchar>

#include "core/i18n.h"

namespace core {

static bool IsUnc(const std::wstring& p) { return p.size() > 2 && p[0] == L'\\' && p[1] == L'\\'; }
static bool HasDrive(const std::wstring& p) { return p.size() >= 2 && iswalpha(p[0]) && p[1] == L':'; }

bool IsNetworkPlace(const std::wstring& p) {
    return p == kNetwork || (IsUnc(p) && p[2] != L'?' && p[2] != L'.' && p.find(L'\\', 2) == std::wstring::npos);
}

bool IsOwnPlace(const std::wstring& p) { return p == kThisPc || p == kFavorites; }

static const struct { const wchar_t* scheme; const wchar_t* port; } kRemote[] = {{L"sftp://", L":22"}, {L"ftps://", L":21"}, {L"ftp://", L":21"}};

static size_t SchemeLen(const std::wstring& p) {
    for (auto& r : kRemote) if (!_wcsnicmp(p.c_str(), r.scheme, wcslen(r.scheme))) return wcslen(r.scheme);
    return 0;
}
bool IsRemote(const std::wstring& p) { return SchemeLen(p) != 0; }
static size_t RemoteSplit(const std::wstring& p) { return std::min(p.find(L'/', SchemeLen(p)), p.size()); }
std::wstring RemoteBase(const std::wstring& p) { return p.substr(0, RemoteSplit(p)); }
std::wstring RemotePart(const std::wstring& p) { return p.substr(RemoteSplit(p)); }

static std::wstring NormalizeRemote(const std::wstring& s) {
    size_t n = SchemeLen(s);
    std::wstring scheme = s.substr(0, n), host = RemoteBase(s).substr(n), part = RemotePart(s), user;
    for (auto& c : scheme) c = (wchar_t)towlower(c);
    if (size_t at = host.rfind(L'@'); at != std::wstring::npos) {  // a user name may be a mail address
        user = host.substr(0, at);
        host = host.substr(at + 1);
        user = user.substr(0, user.find(L':'));  // a password must not get into a list of folders
        if (!user.empty()) user += L'@';
    }
    for (auto& c : host) c = (wchar_t)towlower(c);
    for (auto& r : kRemote) {
        size_t k = wcslen(r.port);
        if (scheme == r.scheme && host.size() > k && !host.compare(host.size() - k, k, r.port) && host[host.size() - k - 1] != L':') host.resize(host.size() - k);
    }
    std::vector<std::wstring> parts;
    for (size_t i = 0; i < part.size();) {
        size_t e = std::min(part.find(L'/', i), part.size());
        std::wstring name = part.substr(i, e - i);
        if (name == L"..") { if (!parts.empty()) parts.pop_back(); }
        else if (!name.empty() && name != L".") parts.push_back(name);
        i = e + 1;
    }
    std::wstring r = scheme + user + host;
    for (auto& x : parts) r += L'/' + x;
    return parts.empty() && !part.empty() ? r + L'/' : r;
}

std::wstring NormalizePath(std::wstring s, const std::wstring& base) {
    s.erase(std::remove(s.begin(), s.end(), L'"'), s.end());
    size_t b = s.find_first_not_of(L" \t\r\n"), e = s.find_last_not_of(L" \t\r\n");
    if (b == std::wstring::npos) return base;
    s = s.substr(b, e - b + 1);
    if (IsOwnPlace(s)) return s;
    if (IsOwnPlace(base)) return NormalizePath(s, L"C:\\");  // names there are whole paths
    if (IsRemote(s)) return NormalizeRemote(s);
    if (IsRemote(base) && !HasDrive(s) && !IsUnc(s) && s[0] != L'%') return NormalizeRemote(s[0] == L'/' ? RemoteBase(base) + s : JoinPath(base, s));

    DWORD n = ExpandEnvironmentStringsW(s.c_str(), nullptr, 0);
    if (n) {
        std::wstring x(n, L'\0');
        n = ExpandEnvironmentStringsW(s.c_str(), x.data(), n);
        if (n) { x.resize(n - 1); s = x; }
    }
    std::replace(s.begin(), s.end(), L'/', L'\\');
    if (s == kNetwork) return s;
    if (s.rfind(L"\\\\?\\UNC\\", 0) == 0) s = L"\\\\" + s.substr(8);
    else if (s.rfind(L"\\\\?\\", 0) == 0) s = s.substr(4);

    if (HasDrive(s)) {
        // "C:" and "C:foo" would otherwise depend on the process directory.
        if (s.size() == 2 || s[2] != L'\\') s.insert(2, L"\\");
    } else if (!IsUnc(s) && !base.empty()) {
        if (s[0] == L'\\') {
            std::wstring root = base;
            while (!IsRoot(root)) root = ParentPath(root);
            s = JoinPath(root, s.substr(1));
        } else {
            s = JoinPath(base, s);
        }
    }

    n = GetFullPathNameW(s.c_str(), 0, nullptr, nullptr);
    if (n) {
        std::wstring x(n, L'\0');
        n = GetFullPathNameW(s.c_str(), n, x.data(), nullptr);
        x.resize(n);
        s = x;
    }
    while (s.size() > 3 && s.back() == L'\\') s.pop_back();
    if (HasDrive(s)) s[0] = (wchar_t)towupper(s[0]);
    return s;
}

std::wstring KnownPath(const std::wstring& p, const std::wstring& base) {
    bool drive = HasDrive(p) && p.size() > 2 && p[2] == L'\\' && iswupper(p[0]);
    bool full = !IsRemote(p) && (drive || (IsUnc(p) && p[2] != L'?' && p[2] != L'.')) && p.find_first_of(L"/\"") == std::wstring::npos &&
                (p.back() != L'\\' || (drive && p.size() == 3));
    for (size_t a = 2; full && a < p.size();) {  // no "." and no ".." in it
        size_t e = std::min(p.find(L'\\', a), p.size());
        full = p.compare(a, e - a, L".") && p.compare(a, e - a, L"..");
        a = e + 1;
    }
    return full ? p : NormalizePath(p, base);
}

bool IsRoot(const std::wstring& p) {
    if (IsRemote(p)) return RemotePart(p).size() <= 1;
    if (HasDrive(p)) return p.size() <= 3;
    if (IsUnc(p)) {
        size_t a = p.find(L'\\', 2);
        return a == std::wstring::npos || p.find(L'\\', a + 1) == std::wstring::npos;
    }
    return true;
}

std::wstring ParentPath(const std::wstring& p) {
    if (IsRoot(p)) return p;
    if (IsRemote(p)) return p.substr(0, std::max(p.rfind(L'/'), RemoteSplit(p) + 1));
    size_t i = p.find_last_of(L'\\');
    return (HasDrive(p) && i == 2) ? p.substr(0, 3) : p.substr(0, i);
}

std::wstring UpPath(const std::wstring& p) {
    if (!IsRoot(p)) return ParentPath(p);
    if (IsNetworkPlace(p)) return p == kNetwork ? L"" : kNetwork;
    return IsUnc(p) && p[2] != L'?' && p[2] != L'.' ? p.substr(0, p.find(L'\\', 2)) : L"";
}

std::wstring LeafName(const std::wstring& p) {
    if (p == kNetwork) return Tr(L"Network");
    if (p == kThisPc) return Tr(L"This PC");
    if (p == kFavorites) return Tr(L"Favorites");
    if (IsRemote(p)) return IsRoot(p) ? RemoteBase(p).substr(SchemeLen(p)) : p.substr(p.rfind(L'/') + 1);
    if (IsRoot(p)) return HasDrive(p) ? p.substr(0, 2) : p;
    return p.substr(p.find_last_of(L'\\') + 1);
}

std::wstring JoinPath(const std::wstring& d, const std::wstring& n) {
    if (d.empty() || IsOwnPlace(d)) return n;
    if (IsRemote(d)) return d.back() == L'/' ? d + n : d + L"/" + n;
    return d.back() == L'\\' ? d + n : d + L"\\" + n;
}

std::wstring ToApiPath(const std::wstring& p) {
    if (p.rfind(L"\\\\?\\", 0) == 0) return p;
    if (IsUnc(p)) return L"\\\\?\\UNC\\" + p.substr(2);
    if (HasDrive(p)) return L"\\\\?\\" + p;
    return p;
}

bool SamePath(const std::wstring& a, const std::wstring& b) {
    if (IsRemote(a) || IsRemote(b)) return a == b;
    return CompareStringOrdinal(a.c_str(), (int)a.size(), b.c_str(), (int)b.size(), TRUE) == CSTR_EQUAL;
}

static std::wstring Lowered(std::wstring s) {
    CharLowerBuffW(s.data(), (DWORD)s.size());
    return s;
}
void PathSet::Add(const std::wstring& p) { low_.insert(Lowered(p)); }
bool PathSet::Has(const std::wstring& p) const { return low_.count(Lowered(p)) != 0; }
bool PathSet::HasAbove(const std::wstring& path) const {
    for (std::wstring p = Lowered(path); !IsRoot(p);) {
        p = ParentPath(p);
        if (low_.count(p)) return true;
    }
    return false;
}
bool IsWithin(const std::wstring& path, const std::wstring& folder) {
    const size_t n = folder.size();
    auto slash = [](wchar_t c) { return c == L'\\' || c == L'/'; };
    return n && path.size() >= n && SamePath(path.substr(0, n), folder) && (path.size() == n || slash(folder.back()) || slash(path[n]));
}

std::vector<std::wstring> WithoutNested(const std::vector<std::wstring>& paths) {
    PathSet all, taken;
    for (auto& p : paths) all.Add(p);
    std::vector<std::wstring> v;
    for (auto& p : paths) {
        if (all.HasAbove(p) || taken.Has(p)) continue;
        taken.Add(p);
        v.push_back(p);
    }
    return v;
}

void PushRecent(std::vector<std::wstring>& v, const std::wstring& path, size_t max) {
    if (path.empty()) return;
    std::wstring p = path;  // it may be one of the list itself
    v.erase(std::remove_if(v.begin(), v.end(), [&](auto& x) { return SamePath(x, p); }), v.end());
    v.insert(v.begin(), p);
    if (v.size() > max) v.resize(max);
}

std::vector<Crumb> Breadcrumbs(const std::wstring& path) {
    std::vector<Crumb> v;
    if (path.empty()) return v;
    for (std::wstring p = path;; p = UpPath(p)) {
        bool network = IsUnc(p) && IsRoot(p);  // the parts of "\\server\share" stand side by side
        v.push_back({network ? p.substr(p.rfind(L'\\') + 1) : LeafName(p), p});
        if (UpPath(p).empty()) break;
    }
    std::reverse(v.begin(), v.end());
    return v;
}

std::wstring FormatSize(unsigned long long b) {
    wchar_t s[32];
    if (b < 1024) { swprintf(s, 32, L"%llu B", b); return s; }
    const wchar_t* u[] = {L"KB", L"MB", L"GB", L"TB", L"PB", L"EB"};
    double d = (double)b / 1024;
    int i = 0;
    while (d >= 999.5 && i < 5) { d /= 1024; ++i; }
    swprintf(s, 32, (d < 9.95 && i > 0) ? L"%.1f %ls" : L"%.0f %ls", d, u[i]);
    return s;
}

}  // namespace core
