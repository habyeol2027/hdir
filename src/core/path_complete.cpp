#include "core/path_complete.h"

#include <windows.h>

#include <algorithm>

namespace core {

CompletionWord WordAt(const std::wstring& text, size_t caret) {
    caret = std::min(caret, text.size());
    CompletionWord w;
    bool quoted = false;
    for (size_t i = 0; i < caret; ++i) {
        if (text[i] == L'"') quoted = !quoted;
        else if (text[i] == L' ' && !quoted) w.start = i + 1;
    }
    std::wstring word;
    for (size_t i = w.start; i < caret; ++i)
        if (text[i] != L'"') word += text[i];
    size_t cut = word.find_last_of(L"\\/");
    if (cut == std::wstring::npos && word.size() >= 2 && word[1] == L':') cut = 1;  // "C:Win"
    if (cut != std::wstring::npos) {
        w.dir = word.substr(0, cut + 1);
        w.prefix = word.substr(cut + 1);
    } else {
        w.prefix = word;
    }
    return w;
}

std::vector<std::wstring> Matches(std::vector<std::wstring> names, const std::wstring& prefix) {
    std::erase_if(names, [&](const std::wstring& n) {
        return n == L".." || n == L"." || n.size() < prefix.size() ||
               CompareStringOrdinal(n.c_str(), (int)prefix.size(), prefix.c_str(), (int)prefix.size(), TRUE) != CSTR_EQUAL;
    });
    std::sort(names.begin(), names.end(), [](const std::wstring& a, const std::wstring& b) {
        return CompareStringOrdinal(a.c_str(), (int)a.size(), b.c_str(), (int)b.size(), TRUE) == CSTR_LESS_THAN;
    });
    return names;
}

std::wstring CompletedWord(const std::wstring& dir, const std::wstring& name) {
    std::wstring w = dir + name;
    if (w.find_first_of(L" &()[]{}^=;!'+,`~") != std::wstring::npos) return L"\"" + w + L"\"";
    return w;
}

}  // namespace core
