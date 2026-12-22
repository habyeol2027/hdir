#pragma once
#include <map>
#include <string>

namespace core {

// Flat key=value file in UTF-8.
class Settings {
public:
    bool Load(const std::wstring& file);
    bool Save(const std::wstring& file) const;  // replaces the old file only once fully written

    std::wstring Get(const std::string& key, const std::wstring& def = L"") const;
    int GetInt(const std::string& key, int def) const;
    void Set(const std::string& key, const std::wstring& v) { map_[key] = v; }
    void SetInt(const std::string& key, int v) { map_[key] = std::to_wstring(v); }
    bool Has(const std::string& key) const { return map_.count(key) != 0; }
    void CopyFrom(const Settings& s, const std::string& prefix);  // the keys that begin with it
    // Whether a file that was read holds settings of HDir, and not some other file of the same form.
    bool IsHDir() const { return Has("left.tabs") || Has("theme") || Has("width"); }

private:
    std::map<std::string, std::wstring> map_;
};

}  // namespace core
