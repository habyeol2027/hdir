#include "core/command_line.h"

#include <windows.h>

#include <algorithm>
#include <vector>

#include "core/path_util.h"

namespace core {
namespace {

std::wstring Variable(const wchar_t* name) {
    std::wstring s(GetEnvironmentVariableW(name, nullptr, 0), L'\0');
    if (!s.empty()) s.resize(GetEnvironmentVariableW(name, s.data(), (DWORD)s.size()));
    return s;
}

std::wstring Expanded(const std::wstring& s) {
    std::wstring x(ExpandEnvironmentStringsW(s.c_str(), nullptr, 0), L'\0');
    if (x.empty()) return s;
    ExpandEnvironmentStringsW(s.c_str(), x.data(), (DWORD)x.size());
    x.pop_back();
    return x;
}

std::vector<std::wstring> Split(const std::wstring& s) {
    std::vector<std::wstring> v;
    for (size_t i = 0; i <= s.size();) {
        size_t e = std::min(s.find(L';', i), s.size());
        if (e > i) v.push_back(s.substr(i, e - i));
        i = e + 1;
    }
    return v;
}

bool IsFile(const std::wstring& path) {
    DWORD a = GetFileAttributesW(ToApiPath(path).c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

const std::vector<std::wstring>& Endings() {
    static const std::vector<std::wstring> v = [] {
        auto e = Split(Variable(L"PATHEXT"));
        return e.empty() ? std::vector<std::wstring>{L".COM", L".EXE", L".BAT", L".CMD"} : e;
    }();
    return v;
}

bool IsProgram(const std::wstring& name) {
    for (auto& e : Endings())
        if (name.size() > e.size() && !_wcsicmp(name.c_str() + name.size() - e.size(), e.c_str())) return true;
    return false;
}

// path as it is or with one of the endings of programs; empty if there is neither.
std::wstring Program(const std::wstring& path) {
    if (IsProgram(path) && IsFile(path)) return path;
    for (auto& e : Endings()) if (IsFile(path + e)) return path + e;
    return L"";
}

// "Run" finds Excel and the browsers by this list, as they are in no folder of the PATH.
std::wstring FromAppPaths(std::wstring name) {
    if (!IsProgram(name)) name += L".exe";
    std::wstring key = L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\" + name;
    for (HKEY root : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
        wchar_t v[1024];
        DWORD n = sizeof v;
        if (RegGetValueW(root, key.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, v, &n)) continue;
        std::wstring path = v;
        std::erase(path, L'"');
        if (IsFile(path)) return path;
    }
    return L"";
}

std::wstring Find(const std::wstring& name, const std::wstring& folder, bool quoted) {
    if (name.find_first_of(L"\\/:") != std::wstring::npos) {
        bool full = name.size() > 2 && (name[1] == L':' || (name[0] == L'\\' && name[1] == L'\\'));
        if (!full && folder.empty()) return L"";
        std::wstring path = NormalizePath(name, folder);
        if (IsFile(path)) return path;
        // "C:\My tools" is rather a folder with a typing error than C:\My.exe with an argument.
        return quoted ? Program(path) : L"";
    }
    for (auto& dir : Split(Variable(L"PATH"))) {
        std::wstring d = dir;
        std::erase(d, L'"');
        if (d.size() < 3 || (d[1] != L':' && d[1] != L'\\')) continue;  // "." would be just any folder
        if (std::wstring p = Program(JoinPath(d, name)); !p.empty()) return p;
    }
    if (std::wstring p = FromAppPaths(name); !p.empty()) return p;
    if (folder.empty()) return L"";
    std::wstring path = JoinPath(folder, name);
    return IsFile(path) ? path : Program(path);
}

}  // namespace

bool FindCommand(const std::wstring& typed, const std::wstring& folder, CommandLine& out) {
    std::wstring s = Expanded(typed);
    size_t b = s.find_first_not_of(L" \t\r\n"), e = s.find_last_not_of(L" \t\r\n");
    if (b == std::wstring::npos) return false;
    s = s.substr(b, e - b + 1);
    auto take = [&](const std::wstring& name, size_t rest, bool sure) {
        if (name.empty() || name.find_first_of(L"\"<>|*?") != std::wstring::npos || name == L"." || name == L"..") return false;
        out.program = Find(name, folder, sure);
        rest = std::min(s.find_first_not_of(L" \t", rest), s.size());
        out.args = s.substr(rest);
        return !out.program.empty();
    };
    if (s[0] == L'"') {
        size_t q = s.find(L'"', 1);
        return q != std::wstring::npos && take(s.substr(1, q - 1), q + 1, true);
    }
    // Without quotes a name may go on after a space, so the longest one that exists counts.
    for (size_t end = s.size(); end != std::wstring::npos && end; end = s.find_last_of(L" \t", end - 1))
        if (s[end - 1] != L' ' && s[end - 1] != L'\t' && take(s.substr(0, end), end, end == s.size())) return true;
    return false;
}

}  // namespace core
