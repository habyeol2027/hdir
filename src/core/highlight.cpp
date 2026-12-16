#include "core/highlight.h"

#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <set>

namespace core {

static std::set<std::wstring> Words(const wchar_t* s) {
    std::set<std::wstring> r;
    for (const wchar_t* p = s; *p;) {
        const wchar_t* e = p;
        while (*e && *e != L' ') ++e;
        r.emplace(p, e);
        p = *e ? e + 1 : e;
    }
    return r;
}

struct Language {
    std::set<std::wstring> names;    // file extensions or whole names
    std::vector<std::wstring> line;  // comments to the end of the line
    std::wstring open, close;        // block comments
    const wchar_t* quotes;
    enum { Triple = 1, IgnoreCase = 2, Markup = 4, Keys = 8 };
    int flags;  // Python's """; keywords in any case; tags are the keywords; the word before ":" or "=" is one
    std::set<std::wstring> words;
};

static const std::vector<Language>& All() {
    using L = Language;
    static const std::vector<Language> v = {
        {Words(L"c h cpp cc cxx hpp hh hxx ino cs java js jsx mjs cjs ts tsx go rs kt kts swift php scala dart m mm proto gradle"),
         {L"//"}, L"/*", L"*/", L"\"'`", 0,
         Words(L"abstract as asm async auto await bool boolean break byte case catch char class const constexpr const_cast continue data "
               L"default defer delete do double dynamic_cast else enum explicit export extends extern false final finally float fn for "
               L"foreach func function go goto if impl implements import in include inline instanceof int interface internal is let long "
               L"match mod mut mutable namespace new noexcept null nullptr object of operator out override package private protected pub "
               L"public readonly register reinterpret_cast ref return sealed self short signed size_t sizeof static static_assert "
               L"static_cast std string struct super switch synchronized template this thread_local throw throws trait true try type "
               L"typedef typename typeof uint8_t uint16_t uint32_t uint64_t int8_t int16_t int32_t int64_t undefined union unsigned use "
               L"using val var virtual void volatile wchar_t when where while yield define ifdef ifndef endif pragma elif undef")},
        {Words(L"css scss less"), {}, L"/*", L"*/", L"\"'", L::Keys, Words(L"important media import keyframes font supports")},
        {Words(L"py pyw pyi spec"), {L"#"}, L"", L"", L"\"'", L::Triple,
         Words(L"False None True and as assert async await break case class continue def del elif else except finally for from global if "
               L"import in is lambda match nonlocal not or pass raise return self try while with yield")},
        {Words(L"sh bash zsh mk makefile dockerfile cmake cmakelists.txt rb pl r"), {L"#"}, L"", L"", L"\"'`", 0,
         Words(L"if then else elif fi for while do done case esac function return in local export set unset echo exit cd test source "
               L"endif endforeach foreach endfunction macro project add_executable add_library target_link_libraries include "
               L"target_include_directories def end begin module class require unless FROM RUN CMD COPY ADD ENV WORKDIR EXPOSE ENTRYPOINT")},
        {Words(L"ps1 psm1 psd1"), {L"#"}, L"<#", L"#>", L"\"'", L::IgnoreCase,
         Words(L"begin break catch class continue data do dynamicparam else elseif end enum exit filter finally for foreach function if in "
               L"param process return switch throw trap try until using while")},
        {Words(L"bat cmd"), {L"rem ", L"::", L"@rem "}, L"", L"", L"\"", L::IgnoreCase,
         Words(L"call cd copy del do echo else endlocal exist exit for goto if in mkdir move not nul off on pause popd pushd set setlocal shift start")},
        {Words(L"sql"), {L"--"}, L"/*", L"*/", L"'\"", L::IgnoreCase,
         Words(L"add all alter and as asc begin between by case column commit constraint create cross database default delete desc distinct "
               L"drop else end exists foreign from full group having if in index inner insert int integer into is join key left like limit "
               L"not null on or order outer primary references right rollback select set table then union unique update values varchar view when where with")},
        {Words(L"lua"), {L"--"}, L"--[[", L"]]", L"\"'", 0,
         Words(L"and break do else elseif end false for function goto if in local nil not or repeat return then true until while")},
        {Words(L"json json5 jsonc"), {L"//"}, L"/*", L"*/", L"\"", 0, Words(L"true false null")},
        {Words(L"yaml yml toml ini cfg conf properties env editorconfig gitconfig inf reg"), {L"#", L";"}, L"", L"", L"\"'", L::IgnoreCase | L::Keys,
         Words(L"true false yes no null on off")},
        {Words(L"xml html htm xhtml svg xaml vue csproj vcxproj props targets manifest plist xsd xsl resx"), {}, L"<!--", L"-->", L"\"'", L::Markup, {}},
    };
    return v;
}

const Language* LanguageFor(const std::wstring& file) {
    std::wstring name = file.substr(file.find_last_of(L'\\') + 1);
    for (auto& c : name) c = (wchar_t)towlower(c);
    size_t dot = name.find_last_of(L'.');
    std::wstring ext = dot == std::wstring::npos ? L"" : name.substr(dot + 1);
    for (auto& l : All())
        if (l.names.count(name) || l.names.count(ext)) return &l;
    return nullptr;
}

static bool WordChar(wchar_t c) { return iswalnum(c) || c == L'_'; }
static bool At(const std::wstring& s, size_t i, const std::wstring& what, bool ignoreCase = false) {
    if (what.empty() || i > s.size() || s.size() - i < what.size()) return false;
    return ignoreCase ? !_wcsnicmp(s.c_str() + i, what.c_str(), what.size()) : !s.compare(i, what.size(), what);
}

// state: 0 nothing open, 1 a block comment, 2 and 3 a triple " and ', 4 a `...` string, 5 inside a tag
std::vector<Tint> Highlight(const Language& l, const std::wstring& s, int& state) {
    const bool anyCase = l.flags & Language::IgnoreCase, markup = l.flags & Language::Markup;
    std::vector<Tint> t(s.size(), Tint::None);
    size_t n = s.size(), i = 0, first = s.find_first_not_of(L" \t");
    auto paint = [&](size_t a, size_t b, Tint k) { for (; a < b && a < n; ++a) t[a] = k; };
    // Runs to the end of something that was opened, which may be on a later line.
    auto until = [&](size_t from, const std::wstring& end, int open) {
        size_t e = s.find(end, from);
        state = e == std::wstring::npos ? open : 0;
        return e == std::wstring::npos ? n : e + end.size();
    };
    if (!state && (l.flags & Language::Keys) && first != std::wstring::npos) {
        size_t e = s.find_first_of(L":=", first), section = s.find(L']', first);
        if (s[first] == L'[') paint(first, section == std::wstring::npos ? n : section + 1, Tint::Keyword);
        else if (e != std::wstring::npos && s.find_first_of(L"\"'{#;", first) >= e) paint(first, e, Tint::Keyword);
    }
    while (i < n) {
        const size_t b = i;
        const wchar_t c = s[i];
        if (state == 1 || (state != 5 && At(s, i, l.open))) {
            i = until(state == 1 ? i : i + l.open.size(), l.close, 1);
            paint(b, i, Tint::Comment);
            continue;
        }
        if (state == 2 || state == 3) { i = until(i, std::wstring(3, state == 2 ? L'"' : L'\''), state); paint(b, i, Tint::String); continue; }
        if (state == 4) { i = until(i, L"`", 4); paint(b, i, Tint::String); continue; }

        bool comment = false;
        for (auto& k : l.line) {
            if (!At(s, i, k, anyCase)) continue;
            if (k == L"//" || k == L"--") comment = true;
            else if (k.size() == 1) comment = !i || iswspace(s[i - 1]);  // not the # within a word
            else comment = i == first;                                   // REM stands at the start of a line
        }
        if (comment) { paint(i, n, Tint::Comment); break; }
        if (markup) {
            if (c == L'<' && state != 5) {
                state = 5;
                ++i;
                while (i < n && (WordChar(s[i]) || wcschr(L"/?!:-.", s[i]))) ++i;
                paint(b, i, Tint::Keyword);
                continue;
            }
            if (state != 5) { ++i; continue; }
            if (c == L'>') { paint(b && (s[b - 1] == L'/' || s[b - 1] == L'?') ? b - 1 : b, ++i, Tint::Keyword); state = 0; continue; }
        }
        if (c && wcschr(l.quotes, c)) {
            if ((l.flags & Language::Triple) && At(s, i, std::wstring(3, c))) {
                i = until(i + 3, std::wstring(3, c), c == L'"' ? 2 : 3);
                paint(b, i, Tint::String);
                continue;
            }
            if (c == L'`') { i = until(i + 1, L"`", 4); paint(b, i, Tint::String); continue; }
            size_t e = i + 1;
            while (e < n && s[e] != c) e += s[e] == L'\\' && !markup && !anyCase ? 2 : 1;
            // An apostrophe in a word, or one that is never closed, as in Rust, is not a string.
            if (c == L'\'' && (e >= n || (i && WordChar(s[i - 1])))) { ++i; continue; }
            i = std::min(e + 1, n);
            paint(b, i, Tint::String);
            continue;
        }
        if (WordChar(c)) {
            bool digit = c >= L'0' && c <= L'9';
            while (i < n && (WordChar(s[i]) || (digit && s[i] == L'.'))) ++i;
            std::wstring w = s.substr(b, i - b);
            if (anyCase) for (auto& ch : w) ch = (wchar_t)towlower(ch);
            if (t[b] != Tint::None) continue;  // a key that was coloured above
            if (digit) paint(b, i, Tint::Number);
            else if (l.words.count(w)) paint(b, i, Tint::Keyword);
            continue;
        }
        ++i;
    }
    return t;
}

}  // namespace core
