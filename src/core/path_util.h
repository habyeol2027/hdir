#pragma once
#include <set>
#include <string>
#include <vector>

namespace core {

// Absolute, normalised path without a trailing backslash, except for "C:\".
// Expands %VARS%, strips quotes, and resolves relative input against `base`.
std::wstring NormalizePath(std::wstring input, const std::wstring& base = L"");
// For paths that come from a listing, the shell or the settings. A full one stays as it is: NormalizePath
// would turn the folders "a." and "%TEMP%" into others. Anything else is normalized.
std::wstring KnownPath(const std::wstring& path, const std::wstring& base = L"");

// Places on a server are written "sftp://user@host:port/folder/file", without any escaping; upper and lower case
// differ there. Without the slash after the host it is the folder that the server opens after the login.
// NormalizePath brings them into one form and drops a password. The functions below know both kinds.
bool IsRemote(const std::wstring& path);
std::wstring RemoteBase(const std::wstring& path);     // "sftp://user@host:port"
std::wstring RemotePart(const std::wstring& path);     // "/folder/file"; "" for the folder after the login

// Above the shared folders: kNetwork has the computers and "\\server" its shared folders. Both can only be looked at.
inline constexpr wchar_t kNetwork[] = L"\\\\";
bool IsNetworkPlace(const std::wstring& path);
// Lists that HDir makes itself: the drives, and the favorites. No file can have such a name.
inline constexpr wchar_t kThisPc[] = L"::pc", kFavorites[] = L"::favorites";
bool IsOwnPlace(const std::wstring& path);
inline bool IsPlace(const std::wstring& path) { return IsOwnPlace(path) || IsNetworkPlace(path); }  // nothing can be changed there

bool IsRoot(const std::wstring& path);                 // "C:\" or "\\server\share"
std::wstring ParentPath(const std::wstring& path);     // a root is its own parent
std::wstring UpPath(const std::wstring& path);         // as ParentPath, and from a shared folder on to kNetwork; "" at the top
std::wstring LeafName(const std::wstring& path);       // "C:" for "C:\"
std::wstring JoinPath(const std::wstring& dir, const std::wstring& name);
std::wstring ToApiPath(const std::wstring& path);      // adds \\?\ for long paths
bool SamePath(const std::wstring& a, const std::wstring& b);

// Puts a folder at the front of a list of recent ones, where each appears once.
void PushRecent(std::vector<std::wstring>& list, const std::wstring& path, size_t max);

// Paths without regard to case.
class PathSet {
public:
    void Add(const std::wstring& path);
    bool Has(const std::wstring& path) const;
    bool HasAbove(const std::wstring& path) const;  // a folder that path is in, at any depth

private:
    std::set<std::wstring> low_;
};
// Leaves out repeated paths and those inside a folder that is in the list itself.
bool IsWithin(const std::wstring& path, const std::wstring& folder);  // by the names alone; also for the folder itself
std::vector<std::wstring> WithoutNested(const std::vector<std::wstring>& paths);

struct Crumb { std::wstring label, path; };
std::vector<Crumb> Breadcrumbs(const std::wstring& path);

std::wstring FormatSize(unsigned long long bytes);

}  // namespace core
