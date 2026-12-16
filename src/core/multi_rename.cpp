#include "core/multi_rename.h"

#include <algorithm>
#include <map>
#include <regex>
#include <set>

#include "core/file_ops.h"
#include "core/i18n.h"

namespace core {

static std::wstring Lower(std::wstring s) {
    CharLowerBuffW(s.data(), (DWORD)s.size());
    return s;
}

static std::wstring Expand(const std::wstring& mask, const std::wstring& stem, const std::wstring& ext, const std::wstring& folder,
                           const FILETIME& time, long long count, int digits) {
    std::wstring out;
    for (size_t i = 0; i < mask.size(); ++i) {
        size_t close = mask[i] == L'[' ? mask.find(L']', i) : std::wstring::npos;
        if (close == std::wstring::npos) { out += mask[i]; continue; }
        std::wstring tag = mask.substr(i + 1, close - i - 1), v;
        wchar_t k = tag.empty() ? 0 : (wchar_t)towupper(tag[0]);
        bool ok = tag.size() == 1;
        if (k == L'N' || k == L'E') {
            const std::wstring& s = k == L'N' ? stem : ext;
            int a = 1, b = 0, used = 0;
            if (ok) v = s;
            else if (swscanf(tag.c_str() + 1, L"%d-%d%n", &a, &b, &used) == 2 && used == (int)tag.size() - 1 && a > 0) {
                ok = true;
                if (b >= a && (size_t)a <= s.size()) v = s.substr(a - 1, b - a + 1);
            } else if (used = 0, swscanf(tag.c_str() + 1, L"%d%n", &a, &used) == 1 && a > 0) {
                std::wstring rest = tag.substr(1 + used);
                ok = rest.empty() || rest == L"-";  // [N3] one character, [N3-] from the third on
                if (ok && (size_t)a <= s.size()) v = rest.empty() ? s.substr(a - 1, 1) : s.substr(a - 1);
            }
        } else if (k == L'P') {
            v = folder;
        } else if (k == L'C' && ok) {
            wchar_t b[32];
            swprintf(b, 32, L"%0*lld", std::clamp(digits, 1, 20), count);
            v = b;
        } else if ((k == L'D' || k == L'T') && ok) {
            SYSTEMTIME u{}, t{};
            FileTimeToSystemTime(&time, &u);
            SystemTimeToTzSpecificLocalTime(nullptr, &u, &t);
            wchar_t b[32];
            if (k == L'D') swprintf(b, 32, L"%04d-%02d-%02d", t.wYear, t.wMonth, t.wDay);
            else swprintf(b, 32, L"%02d-%02d-%02d", t.wHour, t.wMinute, t.wSecond);
            v = b;
        } else {
            ok = false;
        }
        if (!ok) { out += mask[i]; continue; }  // an unknown tag is ordinary text
        out += v;
        i = close;
    }
    return out;
}

static void ReplaceAll(std::wstring& s, const std::wstring& find, const std::wstring& with) {
    std::wstring low = Lower(s), f = Lower(find), out;
    size_t from = 0;
    for (size_t i; (i = low.find(f, from)) != std::wstring::npos; from = i + f.size()) out += s.substr(from, i - from) + with;
    s = out + s.substr(from);
}

RenamePreview PreviewRename(const std::vector<RenameItemIn>& items, const RenameRule& r, const std::wstring& folder,
                            const std::vector<std::wstring>& present) {
    RenamePreview p;
    std::wregex re;
    if (r.regex && !r.find.empty()) {
        try {
            re.assign(r.find, std::regex::ECMAScript | std::regex::icase);
        } catch (const std::regex_error&) {
            p.problem = Tr(L"The regular expression is not valid.");
        }
    }
    long long count = r.start;
    for (auto& i : items) {
        RenameItemOut o;
        size_t dot = i.dir ? std::wstring::npos : i.name.find_last_of(L'.');
        if (dot == 0) dot = std::wstring::npos;  // ".gitignore" is all name
        std::wstring stem = i.name.substr(0, dot), ext = dot == std::wstring::npos ? L"" : i.name.substr(dot + 1);
        std::wstring n = Expand(r.name, stem, ext, folder, i.mtime, count, r.digits);
        std::wstring x = i.dir ? L"" : Expand(r.ext, stem, ext, folder, i.mtime, count, r.digits);
        count += r.step;
        if (!r.find.empty() && p.problem.empty()) {
            if (!r.regex) ReplaceAll(n, r.find, r.replace);
            else {
                try {
                    n = std::regex_replace(n, re, r.replace);
                } catch (const std::regex_error&) {
                    p.problem = Tr(L"The regular expression is too complex.");
                }
            }
        }
        if (r.letters == RenameRule::Lower) n = Lower(n);
        if (r.letters == RenameRule::Upper) CharUpperBuffW(n.data(), (DWORD)n.size());
        if (r.letters == RenameRule::Title) {
            n = Lower(n);
            bool start = true;
            for (wchar_t& c : n) {
                if (start) CharUpperBuffW(&c, 1);
                start = !IsCharAlphaNumericW(c) && c != L'\'';
            }
        }
        o.name = x.empty() ? n : n + L"." + x;
        o.changed = o.name != i.name;
        if (o.changed) o.problem = n.empty() ? Tr(L"The name is empty.") : CheckName(o.name);
        p.items.push_back(std::move(o));
    }

    // Clashes: with each other, and with files that keep their names.
    std::map<std::wstring, int> target;
    std::set<std::wstring> leaving;
    for (size_t k = 0; k < items.size(); ++k) {
        ++target[Lower(p.items[k].name)];
        if (p.items[k].changed) leaving.insert(Lower(items[k].name));
    }
    std::set<std::wstring> staying;
    for (auto& n : present) {
        std::wstring l = Lower(n);
        if (!leaving.count(l)) staying.insert(l);
    }
    for (auto& o : p.items) {
        if (!o.changed) continue;
        std::wstring l = Lower(o.name);
        if (o.problem.empty() && target[l] > 1) o.problem = Tr(L"Several files would get this name.");
        if (o.problem.empty() && staying.count(l)) o.problem = Tr(L"This name already exists.");
        ++(o.problem.empty() ? p.changed : p.bad);
    }
    return p;
}

}  // namespace core
