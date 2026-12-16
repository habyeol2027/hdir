#pragma once
#include <atomic>
#include <string>
#include <unordered_map>

namespace core {

struct GitInfo {
    std::wstring root;    // empty: not in a repository
    std::wstring branch;  // or the short commit id of a detached HEAD
    std::wstring note;    // why there are no file marks, if so
    int ahead = 0, behind = 0, changed = 0;  // changed: in the whole repository
    // Marks for the names in the folder, in lower case: M changed, A added, ? new, ! conflict,
    // and * for a folder with changes inside.
    std::unordered_map<std::wstring, wchar_t> marks;
    bool allNew = false;  // the folder itself is new to Git
};

// Blocking: runs git.exe. Never lets a repository start programs of its own choosing.
GitInfo ReadGit(const std::wstring& dir, const std::atomic<bool>& cancel);

// Parses "git status --porcelain=v1 -z --branch". rel: the folder below the root, "" for the root.
void ParseGitStatus(const std::string& out, const std::wstring& rel, GitInfo& g);

}  // namespace core
