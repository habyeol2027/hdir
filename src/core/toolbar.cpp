#include "core/toolbar.h"

#include <algorithm>

#include "core/path_util.h"
#include "core/zip.h"

namespace core {

static const wchar_t* const kKinds[] = {L"command", L"separator", L"folder", L"program"};
static const wchar_t* const kRetired[] = {L"checksum", L"workspaces", L"copyname", L"sidebar", L"newtab", L"filter", L"thumbnails"};

ToolItems DefaultTools() {
    ToolItems v;
    for (auto* name : {L"recent", L"favourites", L"quad", L"swap", L"swaprows", L"quickview", L"",
                       L"newfolder", L"newfile", L"difftext", L"compare", L"pack", L"",
                       L"server", L"copypath", L"search", L"", L"terminal"}) {
        ToolItem t;
        if (*name) t.kind = ToolItem::Command;
        t.target = name;
        v.push_back(t);
    }
    return v;
}

ToolItems LoadTools(const Settings& s) {
    int n = s.GetInt("tools", -1);
    if (n < 0) return DefaultTools();
    ToolItems v;
    for (int i = 0; i < std::min(n, (int)kMaxTools); ++i) {
        std::string k = "tool" + std::to_string(i);
        std::wstring all = s.Get(k), kind = all.substr(0, all.find(L':'));
        for (int j = 0; j < 4; ++j) {
            if (kind != kKinds[j]) continue;
            ToolItem t;
            t.kind = (ToolItem::Kind)j;
            if (kind.size() < all.size()) t.target = all.substr(kind.size() + 1);
            if (t.kind != ToolItem::Separator && t.target.empty()) continue;
            auto old = [&](const wchar_t* name) { return t.target == name; };  // a command of earlier versions
            if (t.kind == ToolItem::Command && std::any_of(std::begin(kRetired), std::end(kRetired), old)) continue;
            t.label = s.Get(k + ".label");
            t.args = s.Get(k + ".args");
            t.pass = s.GetInt(k + ".pass", 0) != 0;
            t.showName = s.GetInt(k + ".name", 0) != 0;
            v.push_back(std::move(t));
        }
    }
    // Little used, and so no longer there from the start. Taken away once; they stay if the user adds them again.
    if (s.GetInt("toolsVersion", 0) < 3)
        for (size_t i = v.size(); i-- > 0;)
            if (v[i].kind == ToolItem::Command && (v[i].target == L"multirename" || v[i].target == L"pack" || v[i].target == L"unpack")) RemoveTool(v, i);
    // Buttons that came later are added once, and stay away if the user removes them.
    static const struct { int version; const wchar_t *name, *after; } kLater[] = {
        {1, L"quad", L"quickview"}, {2, L"swap", L"quad"}, {2, L"swaprows", L"swap"}, {4, L"recent", nullptr}};  // null: at the very front
    for (auto& n : kLater) {
        if (s.GetInt("toolsVersion", 0) >= n.version || v.empty() || v.size() >= kMaxTools) continue;
        auto find = [&](const wchar_t* name) {
            return std::find_if(v.begin(), v.end(), [=](const ToolItem& t) { return t.kind == ToolItem::Command && t.target == name; });
        };
        if (find(n.name) != v.end()) continue;
        auto at = n.after ? find(n.after) : v.begin();
        ToolItem t;
        t.kind = ToolItem::Command;
        t.target = n.name;
        v.insert(at == v.end() || !n.after ? at : at + 1, t);
    }
    return v;
}

void SaveTools(Settings& s, const ToolItems& items) {
    s.SetInt("tools", (int)items.size());
    s.SetInt("toolsVersion", 4);
    for (size_t i = 0; i < items.size(); ++i) {
        const ToolItem& t = items[i];
        std::string k = "tool" + std::to_string(i);
        s.Set(k, t.kind == ToolItem::Separator ? kKinds[t.kind] : std::wstring(kKinds[t.kind]) + L":" + t.target);
        if (!t.label.empty()) s.Set(k + ".label", t.label);
        if (!t.args.empty()) s.Set(k + ".args", t.args);
        if (t.pass) s.SetInt(k + ".pass", 1);
        if (t.showName) s.SetInt(k + ".name", 1);
    }
}

ToolItems LoadQuick(const Settings& s) {
    ToolItems v;
    for (int i = 0, n = std::min(s.GetInt("quickItems", 0), (int)kMaxQuick); i < n; ++i) {
        ToolItem t;
        t.kind = ToolItem::Program;
        t.target = s.Get("quickItem" + std::to_string(i));
        if (!t.target.empty()) v.push_back(std::move(t));
    }
    return v;
}

void SaveQuick(Settings& s, const ToolItems& items) {
    s.SetInt("quickItems", (int)items.size());
    for (size_t i = 0; i < items.size(); ++i) s.Set("quickItem" + std::to_string(i), items[i].target);
}

ToolItem ToolFor(const std::wstring& path, bool folder) {
    ToolItem t;
    t.target = path;
    t.kind = folder || IsArchiveName(path) ? ToolItem::Folder : ToolItem::Program;
    if (t.kind == ToolItem::Program) {
        std::wstring name = LeafName(path);
        size_t dot = name.rfind(L'.');
        for (auto* x : {L".exe", L".com", L".bat", L".cmd", L".lnk"})
            if (dot != std::wstring::npos && !_wcsicmp(name.c_str() + dot, x)) t.pass = true;
    }
    return t;
}

bool MoveTool(ToolItems& items, size_t from, size_t slot) {
    if (from >= items.size() || slot > items.size() || slot == from || slot == from + 1) return false;
    auto b = items.begin();
    if (slot < from) std::rotate(b + slot, b + from, b + from + 1);
    else std::rotate(b + from, b + from + 1, b + slot);
    return true;
}

bool RemoveCommand(ToolItems& items, const std::wstring& name) {
    bool any = false;
    for (size_t i = 0; i < items.size();) {
        if (items[i].kind != ToolItem::Command || items[i].target != name) { ++i; continue; }
        RemoveTool(items, i);
        any = true;
        i = 0;  // separators may have gone along
    }
    return any;
}

void RemoveTool(ToolItems& items, size_t at) {
    if (at >= items.size()) return;
    items.erase(items.begin() + at);
    auto sep = [&](size_t i) { return i < items.size() && items[i].kind == ToolItem::Separator; };
    bool before = at == 0 || sep(at - 1);
    if (before && sep(at)) items.erase(items.begin() + at);
    else if (at == items.size() && at > 0 && sep(at - 1)) items.pop_back();
}

// A \ before the closing quote would escape it, as in "C:\".
static std::wstring Inside(std::wstring path) {
    size_t n = path.size() - (path.find_last_not_of(L'\\') + 1);
    return path.append(n, L'\\');
}

std::wstring ToolArguments(const ToolItem& t, const std::wstring& folder, const std::vector<std::wstring>& files) {
    std::wstring list, out;
    if (t.pass)
        for (auto& f : files) list += (list.empty() ? L"\"" : L" \"") + Inside(f) + L"\"";
    bool placed = false;
    for (size_t i = 0; i < t.args.size();) {
        bool quoted = i && t.args[i - 1] == L'"';  // the user wrote the quotes
        if (!t.args.compare(i, 7, L"{files}")) {
            placed = true;
            out += quoted && list.size() > 1 ? list.substr(1, list.size() - 2) : list;
            i += 7;
        } else if (!t.args.compare(i, 8, L"{folder}")) {
            out += quoted ? Inside(folder) : L"\"" + Inside(folder) + L"\"";
            i += 8;
        } else {
            out += t.args[i++];
        }
    }
    if (!placed && !list.empty()) out += (out.empty() ? L"" : L" ") + list;
    return out;
}

}  // namespace core
