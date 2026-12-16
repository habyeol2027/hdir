#pragma once
#include <string>
#include <vector>

namespace core {

// Absolute, normalised path without a trailing backslash, except for "C:\".
// Expands %VARS%, strips quotes, and resolves relative input against `base`.
std::wstring NormalizePath(std::wstring input, const std::wstring& base = L"");

bool IsRoot(const std::wstring& path);                 // "C:\" or "\\server\share"
std::wstring ParentPath(const std::wstring& path);     // a root is its own parent
std::wstring LeafName(const std::wstring& path);       // "C:" for "C:\"
std::wstring JoinPath(const std::wstring& dir, const std::wstring& name);
std::wstring ToApiPath(const std::wstring& path);      // adds \\?\ for long paths
bool SamePath(const std::wstring& a, const std::wstring& b);

// Puts a folder at the front of a list of recent ones, where each appears once.
void PushRecent(std::vector<std::wstring>& list, const std::wstring& path, size_t max);

struct Crumb { std::wstring label, path; };
std::vector<Crumb> Breadcrumbs(const std::wstring& path);

std::wstring FormatSize(unsigned long long bytes);

}  // namespace core
