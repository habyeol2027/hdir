#include "core/git_status.h"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <vector>

#include "core/i18n.h"
#include "core/path_util.h"

namespace core {
namespace {

std::wstring Wide(const std::string& s) {
    std::wstring w(MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0), 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), (int)w.size());
    return w;
}
std::wstring Lower(std::wstring s) {
    CharLowerBuffW(s.data(), (DWORD)s.size());
    return s;
}

bool ReadSmall(const std::wstring& path, std::string& out, size_t limit = 1 << 20) {
    out.clear();
    HANDLE h = CreateFileW(ToApiPath(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    char b[4096];
    DWORD n;
    while (out.size() < limit && ReadFile(h, b, sizeof b, &n, nullptr) && n) out.append(b, n);
    CloseHandle(h);
    return true;
}
std::string FirstLine(const std::string& s) {
    std::string l = s.substr(0, s.find_first_of("\r\n"));
    while (!l.empty() && l.back() == ' ') l.pop_back();
    return l;
}

// Absolute folders of PATH only: the usual search would begin in the current folder, where
// a downloaded git.exe could be waiting.
std::wstring FindGit() {
    static const std::wstring found = [] {
        std::wstring path(32767, 0);
        path.resize(GetEnvironmentVariableW(L"PATH", path.data(), (DWORD)path.size()));
        for (size_t at = 0; at < path.size();) {
            size_t end = std::min(path.find(L';', at), path.size());
            std::wstring d = path.substr(at, end - at);
            at = end + 1;
            d.erase(std::remove(d.begin(), d.end(), L'"'), d.end());
            if (d.size() < 3 || d[1] != L':') continue;
            std::wstring f = JoinPath(d, L"git.exe");
            DWORD a = GetFileAttributesW(f.c_str());
            if (a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY)) return f;
        }
        for (HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) {
            wchar_t dir[MAX_PATH];
            DWORD n = sizeof dir;
            if (RegGetValueW(root, L"SOFTWARE\\GitForWindows", L"InstallPath", RRF_RT_REG_SZ, nullptr, dir, &n)) continue;
            std::wstring f = JoinPath(dir, L"cmd\\git.exe");
            if (GetFileAttributesW(f.c_str()) != INVALID_FILE_ATTRIBUTES) return f;
        }
        return std::wstring();
    }();
    return found;
}

// The user's environment without GIT_ variables, plus ours.
std::wstring Environment() {
    std::wstring r;
    wchar_t* e = GetEnvironmentStringsW();
    for (wchar_t* p = e; *p; p += wcslen(p) + 1)
        if (_wcsnicmp(p, L"GIT_", 4)) r.append(p).push_back(0);
    FreeEnvironmentStringsW(e);
    for (const wchar_t* v : {L"GIT_OPTIONAL_LOCKS=0", L"GIT_NO_LAZY_FETCH=1", L"GIT_TERMINAL_PROMPT=0", L"GIT_ALLOW_PROTOCOL=none"})
        r.append(v).push_back(0);
    r.push_back(0);
    return r;
}

bool Run(const std::wstring& exe, const std::wstring& args, const std::wstring& dir, std::string& out, const std::atomic<bool>& cancel) {
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE rd, wr;
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    if (!CreatePipe(&rd, &wr, &sa, 1 << 16)) { CloseHandle(nul); return false; }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = nul;
    si.StartupInfo.hStdOutput = wr;
    si.StartupInfo.hStdError = nul;
    SIZE_T n = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &n);
    std::vector<char> mem(n);
    si.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)mem.data();
    InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &n);
    HANDLE pass[] = {nul, wr};
    UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, pass, sizeof pass, nullptr, nullptr);
    std::wstring cmd = L"\"" + exe + L"\" " + args, env = Environment();
    PROCESS_INFORMATION pi{};
    bool ok = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT, env.data(), dir.c_str(),
                             &si.StartupInfo, &pi) != 0;
    DeleteProcThreadAttributeList(si.lpAttributeList);
    CloseHandle(wr);
    CloseHandle(nul);
    if (ok) {
        std::vector<char> b(65536);
        ULONGLONG start = GetTickCount64();
        for (;;) {
            DWORD have = 0, got = 0;
            if (!PeekNamedPipe(rd, nullptr, 0, nullptr, &have, nullptr)) break;  // git has closed its end
            if (have) {
                if (!ReadFile(rd, b.data(), (DWORD)b.size(), &got, nullptr) || !got) break;
                out.append(b.data(), got);
            } else {
                Sleep(3);
            }
            if (cancel || out.size() > (64u << 20) || GetTickCount64() - start > 20000) {
                TerminateProcess(pi.hProcess, 1);
                ok = false;
                break;
            }
        }
        DWORD code = 1;
        WaitForSingleObject(pi.hProcess, 2000);
        GetExitCodeProcess(pi.hProcess, &code);
        ok = ok && code == 0;
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    CloseHandle(rd);
    return ok;
}

bool Slashes(const std::string& s) { return s.size() > 1 && (s[0] == '/' || s[0] == '\\') && (s[1] == '/' || s[1] == '\\'); }

// What a ".git" or "commondir" file names. Empty for a place on the network: merely opening a downloaded
// folder must not sign in to a server that someone else has chosen. Variables are not expanded.
std::wstring Named(const std::string& text, const std::wstring& base) {
    if (Slashes(text)) return L"";
    std::wstring s = Wide(text);
    std::replace(s.begin(), s.end(), L'/', L'\\');
    if (s.empty()) return L"";
    if (s[0] == L'\\') {
        std::wstring root = base;
        while (!IsRoot(root)) root = ParentPath(root);
        s = JoinPath(root, s.substr(1));
    } else if (s.size() < 2 || s[1] != L':') {
        s = JoinPath(base, s);
    }
    std::wstring r(GetFullPathNameW(s.c_str(), 0, nullptr, nullptr), L'\0');
    r.resize(GetFullPathNameW(s.c_str(), (DWORD)r.size(), r.data(), nullptr));
    while (r.size() > 3 && r.back() == L'\\') r.pop_back();
    return r;
}

// A setting that makes git itself go to the network, such as core.worktree. The address of a remote does not.
bool NamesNetwork(std::string s) {
    for (const char* k : {"\\\r\n", "\\\n"})  // a line that goes on in the next one
        for (size_t i; (i = s.find(k)) != std::string::npos;) s.erase(i, strlen(k));
    for (size_t at = 0; at < s.size();) {
        size_t end = std::min(s.find('\n', at), s.size()), eq = s.find('=', at);
        if (eq < end) {
            size_t v = s.find_first_not_of(" \t\"", eq + 1), k = s.find_last_not_of(" \t", eq ? eq - 1 : 0);
            bool url = k != std::string::npos && k >= at + 2 && s.compare(k - 2, 3, "url") == 0;
            if (v < end && !url && Slashes(s.substr(v, 2))) return true;
        }
        at = end + 1;
    }
    return false;
}

// Filters and included files in a repository's own settings can name programs that "git status"
// would start. Merely opening a downloaded folder must not do that.
bool MayRunPrograms(const std::wstring& gitDir, const std::wstring& common) {
    for (auto& f : {JoinPath(gitDir, L"config"), JoinPath(common, L"config"), JoinPath(gitDir, L"config.worktree")}) {
        std::string s;
        if (!ReadSmall(f, s)) continue;
        for (char& c : s) if (c >= 'A' && c <= 'Z') c += 32;
        if (s.size() >= (1 << 20) || s.find("[filter") != std::string::npos || s.find("[include") != std::string::npos || NamesNetwork(s)) return true;
    }
    std::string s;  // other places with objects, one in each line
    if (ReadSmall(JoinPath(common, L"objects\\info\\alternates"), s))
        for (size_t at = 0; at < s.size(); at = std::min(s.find('\n', at), s.size()) + 1)
            if (Slashes(s.substr(at + (s[at] == '"'), 2))) return true;
    return false;
}

}  // namespace

void ParseGitStatus(const std::string& out, const std::wstring& rel, GitInfo& g) {
    std::wstring prefix = rel.empty() ? L"" : Lower(rel) + L"\\";
    for (size_t at = 0; at < out.size();) {
        size_t end = std::min(out.find('\0', at), out.size());
        std::string line = out.substr(at, end - at);
        at = end + 1;
        if (line.size() < 4) continue;
        if (line.compare(0, 3, "## ") == 0) {
            std::string s = line.substr(3);
            if (s.rfind("HEAD (", 0) == 0) continue;  // detached: the commit id was read before
            if (s.back() == ']') {
                size_t open = s.rfind(" [");
                if (open != std::string::npos) {
                    auto number = [&](const char* k) {
                        size_t i = s.find(k, open);
                        return i == std::string::npos ? 0 : atoi(s.c_str() + i + strlen(k));
                    };
                    g.ahead = number("ahead ");
                    g.behind = number("behind ");
                    s.resize(open);
                }
            }
            for (const char* p : {"No commits yet on ", "Initial commit on "})
                if (s.rfind(p, 0) == 0) s = s.substr(strlen(p));
            g.branch = Wide(s.substr(0, s.find("...")));  // a branch name cannot contain ".."
            continue;
        }
        char x = line[0], y = line[1];
        if (x == 'R' || x == 'C') at = std::min(out.find('\0', at), out.size()) + 1;  // the old name follows
        ++g.changed;
        wchar_t mark = x == '?'                                                                    ? L'?'
                       : x == 'U' || y == 'U' || (x == 'A' && y == 'A') || (x == 'D' && y == 'D') ? L'!'
                       : x == 'A' || x == 'R' || x == 'C'                                         ? L'A'
                                                                                                  : L'M';
        std::wstring p = Lower(Wide(line.substr(3)));
        std::replace(p.begin(), p.end(), L'/', L'\\');
        if (mark == L'?' && p.back() == L'\\' && prefix.compare(0, p.size(), p) == 0) { g.allNew = true; continue; }
        if (p.size() <= prefix.size() || p.compare(0, prefix.size(), prefix)) continue;
        p.erase(0, prefix.size());
        size_t cut = p.find(L'\\');
        if (cut != std::wstring::npos) {
            bool whole = mark == L'?' && cut + 1 == p.size();  // all of the folder is new
            p.resize(cut);
            if (!whole && mark != L'!') mark = L'*';
        }
        wchar_t& m = g.marks[p];
        if (m != L'!') m = mark;
    }
}

GitInfo ReadGit(const std::wstring& dir, const std::atomic<bool>& cancel) {
    GitInfo g;
    std::wstring root = dir, git;
    std::string s;
    for (;; root = ParentPath(root)) {
        git = JoinPath(root, L".git");
        DWORD a = GetFileAttributesW(ToApiPath(git).c_str());
        if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)) break;
        if (a != INVALID_FILE_ATTRIBUTES && ReadSmall(git, s) && s.rfind("gitdir: ", 0) == 0) {  // a worktree or submodule
            git = Named(FirstLine(s).substr(8), root);
            if (git.empty()) return g;
            break;
        }
        if (IsRoot(root) || cancel) return g;
    }
    if (!ReadSmall(JoinPath(git, L"HEAD"), s)) return g;
    g.root = root;
    s = FirstLine(s);
    g.branch = Wide(s.rfind("ref: refs/heads/", 0) == 0 ? s.substr(16) : s.substr(0, 7));
    std::wstring common = git;
    if (ReadSmall(JoinPath(git, L"commondir"), s)) common = Named(FirstLine(s), git);
    if (common.empty()) return {};

    if (dir.size() >= git.size() && SamePath(dir.substr(0, git.size()), git)) return g;  // inside .git itself
    std::wstring exe = FindGit();
    if (exe.empty()) { g.note = Tr(L"no file status, as Git is not installed"); return g; }
    if (MayRunPrograms(git, common)) { g.note = Tr(L"no file status, as the settings of the repository name external programs"); return g; }
    std::string out;
    if (!Run(exe, L"-c core.fsmonitor=false -c core.hooksPath=NUL -c core.quotePath=false status --porcelain=v1 -z --branch "
                  L"--no-renames --ignore-submodules=all --untracked-files=normal",
             root, out, cancel)) {
        g.note = Tr(L"Git does not report the file status");
        return g;
    }
    std::wstring rel = dir.size() > root.size() ? dir.substr(root.size() + (root.back() != L'\\')) : L"";
    ParseGitStatus(out, rel, g);
    return g;
}

}  // namespace core
