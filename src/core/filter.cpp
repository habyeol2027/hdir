#include "core/filter.h"

#include <windows.h>

namespace core {

static std::wstring Lower(std::wstring s) {
    CharLowerBuffW(s.data(), (DWORD)s.size());
    return s;
}

static bool SameChar(wchar_t q, wchar_t c) {
    if (q == c) return true;
    if (c < 0xAC00 || c > 0xD7A3) return false;
    int s = c - 0xAC00;
    if (q >= 0x3131 && q <= 0x314E) {
        static const wchar_t initials[] = L"ㄱㄲㄴㄷㄸㄹㅁㅂㅃㅅㅆㅇㅈㅉㅊㅋㅌㅍㅎ";
        return initials[s / 588] == q;
    }
    // A syllable without a final consonant stands for all that begin with it.
    return q >= 0xAC00 && q <= 0xD7A3 && (q - 0xAC00) % 28 == 0 && (q - 0xAC00) / 28 == s / 28;
}

static bool Contains(const std::wstring& name, const std::wstring& w) {
    for (size_t i = 0; i + w.size() <= name.size(); ++i) {
        size_t k = 0;
        while (k < w.size() && SameChar(w[k], name[i + k])) ++k;
        if (k == w.size()) return true;
    }
    return false;
}

static bool Wild(const std::wstring& n, const std::wstring& p) {
    size_t i = 0, j = 0, star = std::wstring::npos, mark = 0;
    while (i < n.size()) {
        if (j < p.size() && p[j] == L'*') { star = j++; mark = i; }
        else if (j < p.size() && (p[j] == L'?' || SameChar(p[j], n[i]))) { ++i; ++j; }
        else if (star != std::wstring::npos) { j = star + 1; i = ++mark; }
        else return false;
    }
    while (j < p.size() && p[j] == L'*') ++j;
    return j == p.size();
}

NameFilter::NameFilter(const std::wstring& query) {
    std::wstring q = Lower(query), w;
    for (wchar_t c : q + L" ") {
        if (c != L' ') w += c;
        else if (!w.empty()) { words_.push_back(w); w.clear(); }
    }
}

bool NameFilter::Match(const std::wstring& name) const {
    std::wstring n = Lower(name);
    for (auto& w : words_)
        if (w.find_first_of(L"*?") != std::wstring::npos ? !Wild(n, w) : !Contains(n, w)) return false;
    return true;
}

}  // namespace core
