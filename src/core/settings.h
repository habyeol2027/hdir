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

    // Copies every "from..." key of another file as "to...".
    void CopyFrom(const Settings& s, const std::string& from, const std::string& to) {
        for (auto i = s.map_.lower_bound(from); i != s.map_.end() && i->first.compare(0, from.size(), from) == 0; ++i)
            map_[to + i->first.substr(from.size())] = i->second;
    }

private:
    std::map<std::string, std::wstring> map_;
};

}  // namespace core
