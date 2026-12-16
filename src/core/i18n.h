#pragma once
#include <concepts>
#include <initializer_list>
#include <string>
#include <vector>

namespace core {

// The text of the user interface. The program holds it in English, and the English text is also the key
// to its translations, which are in lang/*.cpp: what is missing there appears in English.
//
//   Tr(L"Cancel")                                        looked up now
//   Tr(L"{0} of {1} {1:file|files} copied", done, all)   with values; {n:...} picks a word by the number n
//   Mark(L"Cancel")                                      for tables: to be given to Tr later
//
// tests/test_i18n.cpp finds these calls in the source, so the text must be written inside of them.
struct Msg {
    const wchar_t* key = L"";
    constexpr Msg() = default;
    constexpr Msg(const wchar_t* k) : key(k) {}
    constexpr bool empty() const { return !*key; }
};
constexpr Msg Mark(const wchar_t* english) { return english; }

struct TrArg {
    std::wstring text;
    unsigned long long n = 0;
    template <std::integral T>
    TrArg(T v) : text(std::to_wstring(v)), n(v < 0 ? 0 - (unsigned long long)v : (unsigned long long)v) {}
    TrArg(const std::wstring& s) : text(s) {}
    TrArg(const wchar_t* s) : text(s) {}
};

const wchar_t* Tr(Msg m);  // valid until the program ends; from any thread
std::wstring TrFormat(Msg m, std::initializer_list<TrArg> args);
template <class... A>
    requires(sizeof...(A) > 0)
std::wstring Tr(Msg m, const A&... a) {
    return TrFormat(m, {TrArg(a)...});
}

struct Translation { const wchar_t *english, *text; };

// To add a language: write lang/<code>.cpp after the model of lang/ko.cpp and name its table in i18n.cpp.
struct UiLanguage {
    const wchar_t *code, *name;          // name: in the language itself
    unsigned short windows;              // LANGID, for the messages of Windows
    int forms;                           // how many words {n:...} offers
    int (*form)(unsigned long long n);   // which of them to take
    const Translation* table;            // null: not translated yet, or English
    size_t count;
    const wchar_t* font = L"Segoe UI";   // has the shapes of the characters that this language wants
    bool ready() const;                  // can be chosen
};
const std::vector<UiLanguage>& UiLanguages();

const UiLanguage* LanguageOf(const std::wstring& tag);  // for one of Windows such as "ko-KR"; null: not among ours
void SetLanguage(const std::wstring& code);             // anything that is not ready: as Windows, or else English
const UiLanguage& CurrentLanguage();

}  // namespace core
