#include "core/settings.h"

#include <windows.h>

#include <sstream>

namespace core {

static std::string ToUtf8(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}
static std::wstring FromUtf8(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
    return w;
}

bool Settings::Load(const std::wstring& file) {
    HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    std::string data;
    char buf[4096];
    DWORD n;
    while (ReadFile(h, buf, sizeof buf, &n, nullptr) && n) data.append(buf, n);
    CloseHandle(h);
    if (data.rfind("\xEF\xBB\xBF", 0) == 0) data.erase(0, 3);  // a mark that Notepad and PowerShell may put first
    std::istringstream in(data);
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t eq = line.find('=');
        if (eq != std::string::npos) map_[line.substr(0, eq)] = FromUtf8(line.substr(eq + 1));
    }
    return true;
}

bool Settings::Save(const std::wstring& file) const {
    std::string data;
    for (auto& [k, v] : map_) data += k + "=" + ToUtf8(v) + "\r\n";
    std::wstring tmp = file + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    bool ok = WriteFile(h, data.data(), (DWORD)data.size(), &n, nullptr) && n == data.size();
    CloseHandle(h);
    if (ok) ok = MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
    if (!ok) DeleteFileW(tmp.c_str());
    return ok;
}

std::wstring Settings::Get(const std::string& key, const std::wstring& def) const {
    auto it = map_.find(key);
    return it == map_.end() ? def : it->second;
}
int Settings::GetInt(const std::string& key, int def) const {
    auto it = map_.find(key);
    if (it == map_.end()) return def;
    wchar_t* end;
    long v = wcstol(it->second.c_str(), &end, 10);
    return end == it->second.c_str() ? def : (int)v;
}

void Settings::CopyFrom(const Settings& s, const std::string& prefix) {
    for (auto& [k, v] : s.map_) if (k.rfind(prefix, 0) == 0) map_[k] = v;
}

}  // namespace core
