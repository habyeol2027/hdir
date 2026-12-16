#include "core/i18n.h"

#include <windows.h>

#include <atomic>
#include <iterator>
#include <map>
#include <mutex>
#include <string_view>
#include <unordered_map>

#include "core/lang/tables.h"

namespace core {

static int OneForm(unsigned long long) { return 0; }
static int OneOrMore(unsigned long long n) { return n != 1; }
static int French(unsigned long long n) { return n > 1; }
static int Russian(unsigned long long n) {
    unsigned long long a = n % 10, b = n % 100;
    return a == 1 && b != 11 ? 0 : a >= 2 && a <= 4 && (b < 12 || b > 14) ? 1 : 2;
}

const std::vector<UiLanguage>& UiLanguages() {
    static const std::vector<UiLanguage> v = {
        {L"ko", L"한국어", 0x0412, 1, OneForm, kKorean, kKoreanCount},
        {L"en", L"English", 0x0409, 2, OneOrMore, nullptr, 0},
        {L"de", L"Deutsch", 0x0407, 2, OneOrMore, kGerman, kGermanCount},
        {L"es", L"Español", 0x0C0A, 2, OneOrMore, kSpanish, kSpanishCount},
        {L"fr", L"Français", 0x040C, 2, French, kFrench, kFrenchCount},
        {L"mn", L"Монгол", 0x0450, 1, OneForm, kMongolian, kMongolianCount},
        {L"ru", L"Русский", 0x0419, 3, Russian, kRussian, kRussianCount},
        {L"ja", L"日本語", 0x0411, 1, OneForm, kJapanese, kJapaneseCount, L"Yu Gothic UI"},
        {L"zh-hans", L"简体中文", 0x0804, 1, OneForm, kChineseSimplified, kChineseSimplifiedCount, L"Microsoft YaHei UI"},
        {L"zh-hant", L"繁體中文", 0x0404, 1, OneForm, kChineseTraditional, kChineseTraditionalCount, L"Microsoft JhengHei UI"},
    };
    return v;
}

static const UiLanguage& English() {
    static const UiLanguage* e = LanguageOf(L"en");
    return *e;
}
bool UiLanguage::ready() const { return table || !wcscmp(code, L"en"); }

const UiLanguage* LanguageOf(const std::wstring& tag) {
    std::wstring t = tag;
    for (auto& c : t) c = c == L'_' ? L'-' : c >= L'A' && c <= L'Z' ? (wchar_t)(c + 32) : c;
    std::wstring base = t.substr(0, t.find(L'-'));
    if (base == L"zh") {
        auto has = [&](const wchar_t* s) { return (t + L"-").find(s) != std::wstring::npos; };
        bool old = has(L"-hant-") || (!has(L"-hans-") && (has(L"-tw-") || has(L"-hk-") || has(L"-mo-")));
        base += old ? L"-hant" : L"-hans";
    }
    for (auto& l : UiLanguages()) if (base == l.code) return &l;
    return nullptr;
}

namespace {
struct Table {
    const UiLanguage* lang;
    std::unordered_map<std::wstring_view, const wchar_t*> text;
};
std::atomic<const Table*> now{nullptr};
}  // namespace

static const Table& Now() {
    if (!now) SetLanguage(L"en");  // a program that never chose, such as the tests
    return *now;
}

static const UiLanguage& WindowsLanguage() {
    ULONG n = 0, size = 0;
    GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &n, nullptr, &size);
    std::wstring list(size, L'\0');
    if (!size || !GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &n, list.data(), &size)) return English();
    const UiLanguage* l = LanguageOf(list.c_str());  // the first one
    return l && l->ready() ? *l : English();
}

void SetLanguage(const std::wstring& code) {
    const UiLanguage* l = LanguageOf(code);
    if (!l || !l->ready()) l = &WindowsLanguage();
    // Kept for good: other threads may still be reading from the one before.
    static std::mutex m;
    static auto& tables = *new std::map<const UiLanguage*, Table>;
    std::lock_guard<std::mutex> g(m);
    Table& t = tables[l];
    if (!t.lang) {
        t.lang = l;
        t.text.reserve(l->count);
        for (size_t i = 0; i < l->count; ++i) t.text.emplace(l->table[i].english, l->table[i].text);
    }
    now = &t;
}

const UiLanguage& CurrentLanguage() { return *Now().lang; }

const wchar_t* Tr(Msg m) {
    const Table& t = Now();
    auto i = t.text.find(m.key);
    return i == t.text.end() ? m.key : i->second;
}

std::wstring TrFormat(Msg m, std::initializer_list<TrArg> args) {
    const Table& t = Now();
    auto i = t.text.find(m.key);
    const wchar_t* s = i == t.text.end() ? m.key : i->second;
    const UiLanguage& l = i == t.text.end() ? English() : *t.lang;  // the English text has the English forms
    std::wstring r;
    for (; *s; ++s) {
        size_t k = (size_t)(s[0] == L'{' ? s[1] - L'0' : 99);
        if (k > 9 || k >= args.size() || (s[2] != L'}' && s[2] != L':')) { r += *s; continue; }
        const TrArg& a = args.begin()[k];
        s += 2;
        if (*s == L'}') { r += a.text; continue; }
        ++s;
        for (int skip = l.form(a.n); skip > 0 && *s && *s != L'}'; ++s) skip -= *s == L'|';
        while (*s && *s != L'|' && *s != L'}') r += *s++;
        while (*s && *s != L'}') ++s;
        if (!*s) break;
    }
    return r;
}

}  // namespace core
