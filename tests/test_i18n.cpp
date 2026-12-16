// The translations: every text in the source has one, and they fit the text they stand for.
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#include "core/i18n.h"

using namespace core;
static int fails = 0, checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++fails; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static std::string Utf8(const std::wstring& s) {
    std::string r(s.size() * 3 + 1, '\0');
    r.resize(WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), r.data(), (int)r.size(), nullptr, nullptr));
    return r;
}
static void Problem(const std::string& what, const std::wstring& text) {
    ++fails;
    printf("FAIL %s: \"%s\"\n", what.c_str(), Utf8(text).c_str());
}

struct Literal { std::wstring text; std::string where; bool keyed; };  // keyed: within Tr(...) or Mark(...)

// The wide string literals of a C++ file, with those that follow each other put together.
static void Read(const std::filesystem::path& file, std::vector<Literal>& out) {
    std::ifstream f(file, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    std::string u = ss.str();
    std::wstring s(u.size(), L'\0');
    s.resize(MultiByteToWideChar(CP_UTF8, 0, u.data(), (int)u.size(), s.data(), (int)s.size()));
    s += L"   ";
    auto word = [](wchar_t c) { return iswalnum(c) || c == L'_'; };
    int line = 1, depth = 0, keyed = -1;  // keyed: the depth of the brackets of Tr, while in its first argument
    bool joins = false;
    std::wstring last;  // the word just before
    for (size_t i = 0; i + 3 < s.size();) {
        wchar_t c = s[i];
        if (c == L'\n') { ++line; ++i; continue; }
        if (iswspace(c)) { ++i; continue; }
        if (c == L'/' && s[i + 1] == L'/') { while (i < s.size() && s[i] != L'\n') ++i; continue; }
        if (c == L'/' && s[i + 1] == L'*') {
            for (i += 2; i + 1 < s.size() && !(s[i] == L'*' && s[i + 1] == L'/'); ++i) line += s[i] == L'\n';
            i += 2;
            continue;
        }
        bool wide = c == L'L' && s[i + 1] == L'"', chr = c == L'\'' || (c == L'L' && s[i + 1] == L'\'');
        if (wide || c == L'"' || chr) {
            i += c == L'L' ? 2 : 1;
            std::wstring t;
            for (; i < s.size() && s[i] != (chr ? L'\'' : L'"'); ++i) {
                if (s[i] != L'\\') { t += s[i]; continue; }
                wchar_t e = s[++i];
                if (e == L'x') {
                    unsigned v = 0;
                    while (iswxdigit(s[i + 1])) v = v * 16 + (unsigned)wcstoul(std::wstring(1, s[++i]).c_str(), nullptr, 16);
                    t += (wchar_t)v;
                } else t += e == L'n' ? L'\n' : e == L't' ? L'\t' : e == L'r' ? L'\r' : e == L'0' ? L'\0' : e;
            }
            ++i;
            if (wide && joins) out.back().text += t;
            else if (wide) out.push_back({t, file.filename().string() + ":" + std::to_string(line), keyed >= 0});
            joins = wide;
            last.clear();
            continue;
        }
        joins = false;
        if (word(c)) {
            size_t a = i;
            while (word(s[i]) || (s[i] == L'\'' && iswdigit(s[i - 1]) && word(s[i + 1]))) ++i;
            last = s.substr(a, i - a);
            continue;
        }
        if (c == L'(' || c == L'{' || c == L'[') {
            ++depth;
            if (c == L'(' && keyed < 0 && (last == L"Tr" || last == L"Mark")) keyed = depth;
        } else if (c == L')' || c == L'}' || c == L']') {
            if (keyed == depth) keyed = -1;
            --depth;
        } else if (c == L',' && keyed == depth) keyed = -1;
        last.clear();
        ++i;
    }
}

// "{0} of {1} {1:file|files}": which values it uses, and with how many words each time.
struct Holes { std::set<int> used; std::vector<int> forms; };
static Holes HolesOf(const std::wstring& s) {
    Holes h;
    for (size_t i = 0; i + 2 < s.size(); ++i) {
        if (s[i] != L'{' || !iswdigit(s[i + 1]) || (s[i + 2] != L'}' && s[i + 2] != L':')) continue;
        h.used.insert(s[i + 1] - L'0');
        if (s[i + 2] == L':') {
            size_t e = s.find(L'}', i);
            h.forms.push_back(e == std::wstring::npos ? -1 : 1 + (int)std::count(s.begin() + i, s.begin() + e, L'|'));
        }
    }
    return h;
}

static bool Hangul(const std::wstring& s) {
    return std::any_of(s.begin(), s.end(), [](wchar_t c) { return (c >= 0xAC00 && c <= 0xD7A3) || (c >= 0x3131 && c <= 0x318E); });
}

// A sentence, or the beginning of one: "Cannot open", but not "Segoe UI" or "SELECT".
static bool Prose(const std::wstring& s) {
    size_t sp = s.find(L' ');
    return !s.empty() && iswupper(s[0]) && sp != std::wstring::npos && sp > 0 && sp + 2 < s.size() && iswlower(s[sp + 1]) && iswlower(s[sp + 2]);
}

static void TestSource() {
    namespace fs = std::filesystem;
    std::vector<Literal> all;
    for (auto& e : fs::recursive_directory_iterator(HDIR_SRC)) {
        auto ext = e.path().extension();
        if ((ext != ".cpp" && ext != ".h") || e.path().parent_path().filename() == "lang") continue;
        Read(e.path(), all);
    }
    std::map<std::wstring, std::string> keys;
    for (auto& l : all) {
        bool names = l.where.rfind("i18n.cpp", 0) == 0, jamo = l.where.rfind("filter.cpp", 0) == 0;
        if (l.keyed && !l.text.empty()) keys.emplace(l.text, l.where);
        if (Hangul(l.text) && !names && !jamo) Problem(l.where + " Korean outside of lang/ko.cpp", l.text);
        if (!l.keyed && Prose(l.text)) Problem(l.where + " a text without Tr", l.text);
    }
    CHECK(keys.size() > 400);  // else the search itself is broken

    for (auto& [k, where] : keys)
        for (int n : HolesOf(k).forms) if (n != 2) Problem(where + " English has two forms", k);

    for (auto& lang : UiLanguages()) {
        if (!lang.table) continue;
        std::string name = Utf8(lang.code);
        std::set<std::wstring> have;
        for (size_t i = 0; i < lang.count; ++i) {
            std::wstring en = lang.table[i].english, text = lang.table[i].text;
            if (!have.insert(en).second) Problem(name + " twice in the table", en);
            if (!keys.count(en)) Problem(name + " not used any more", en);
            if (text.empty()) Problem(name + " empty", en);
            Holes a = HolesOf(en), b = HolesOf(text);
            if (a.used != b.used) Problem(name + " other values than in English", en);
            for (int n : b.forms) if (n != lang.forms) Problem(name + " wrong number of word forms", text);
            if ((en.find(L'\n') == std::wstring::npos) != (text.find(L'\n') == std::wstring::npos)) Problem(name + " line breaks differ", en);
            if ((en.back() == L'…') != (text.back() == L'…')) Problem(name + " the dots at the end differ", en);
        }
        for (auto& [k, where] : keys) if (!have.count(k)) Problem(name + " missing, " + where, k);
    }
    checks += (int)keys.size();
}

static void TestLanguages() {
    auto code = [](const wchar_t* tag) { auto* l = LanguageOf(tag); return std::wstring(l ? l->code : L"-"); };
    CHECK(code(L"ko-KR") == L"ko" && code(L"en-GB") == L"en" && code(L"de_AT") == L"de" && code(L"ES-mx") == L"es");
    CHECK(code(L"zh-CN") == L"zh-hans" && code(L"zh-SG") == L"zh-hans" && code(L"zh-Hans-HK") == L"zh-hans" && code(L"zh") == L"zh-hans");
    CHECK(code(L"zh-TW") == L"zh-hant" && code(L"zh-HK") == L"zh-hant" && code(L"zh-Hant") == L"zh-hant" && code(L"zh-Hant-TW") == L"zh-hant");
    CHECK(code(L"pt-BR") == L"-" && code(L"") == L"-" && code(L"kok-IN") == L"-");
    std::set<std::wstring> codes;
    for (auto& l : UiLanguages()) {
        codes.insert(l.code);
        CHECK(LanguageOf(l.code) == &l && *l.name && l.windows);
        for (unsigned long long n : {0ull, 1ull, 2ull, 5ull, 11ull, 21ull, 1000000ull}) CHECK(l.form(n) >= 0 && l.form(n) < l.forms);
    }
    CHECK(codes.size() == 10);
    auto ru = LanguageOf(L"ru")->form;
    CHECK(ru(1) == 0 && ru(21) == 0 && ru(3) == 1 && ru(5) == 2 && ru(11) == 2 && ru(12) == 2 && ru(112) == 2 && ru(0) == 2);
}

static void TestTexts() {
    SetLanguage(L"en");
    CHECK(CurrentLanguage().code == std::wstring(L"en"));
    const wchar_t* cancel = Tr(L"Cancel");
    CHECK(cancel == std::wstring(L"Cancel"));
    CHECK(Tr(L"{0} {0:file|files}", 1) == L"1 file" && Tr(L"{0} {0:file|files}", 0) == L"0 files" && Tr(L"{0} {0:file|files}", 2u) == L"2 files");
    CHECK(Tr(L"{1} of {0}, {files} {9} {", L"a{1}", std::wstring(L"b")) == L"b of a{1}, {files} {9} {");
    CHECK(Tr(L"{0:one", 1) == L"one");  // must not run past the end

    SetLanguage(L"ko");
    CHECK(CurrentLanguage().code == std::wstring(L"ko"));
    const wchar_t* korean = Tr(L"Cancel");
    CHECK(korean == std::wstring(L"취소"));
    CHECK(Tr(L"No such text {0} {0:file|files}", 1) == L"No such text 1 file");  // English, with the English forms

    SetLanguage(L"en");
    CHECK(korean == std::wstring(L"취소"));  // stays valid
    for (auto& l : UiLanguages()) {
        SetLanguage(l.code);
        CHECK(l.ready() ? &CurrentLanguage() == &l : CurrentLanguage().ready());
    }
    SetLanguage(L"ru");
    CHECK(Tr(L"{0} {0:file|files}", 1) == L"1 файл" && Tr(L"{0} {0:file|files}", 23) == L"23 файла" && Tr(L"{0} {0:file|files}", 11) == L"11 файлов");
    SetLanguage(L"fr");
    CHECK(Tr(L"{0} {0:file|files}", 0) == L"0 fichier" && Tr(L"{0} {0:file|files}", 2) == L"2 fichiers");
    SetLanguage(L"");  // as Windows
    std::wstring windows = CurrentLanguage().code;
    SetLanguage(L"nonsense");
    CHECK(windows == CurrentLanguage().code);
}

int wmain() {
    SetConsoleOutputCP(CP_UTF8);
    TestSource();
    TestLanguages();
    TestTexts();
    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
