// What F1 shows: every key of the main window and of the text comparison is there, and nothing that is not a key.
// Reads the key tables in the source, so that a new key without a line in the list is found.
#include <windows.h>

#include <cstdio>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>

#include "core/shortcuts.h"

using namespace core;
static int fails = 0, checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++fails; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static std::string Source(const char* file) {
    std::ifstream f(std::string(HDIR_SRC) + "/" + file, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}
static std::string Utf8(const std::wstring& s) {
    std::string r(s.size() * 3 + 1, '\0');
    r.resize(WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), r.data(), (int)r.size(), nullptr, nullptr));
    return r;
}
static std::wstring Wide(const std::string& s) {
    std::wstring r(s.size() + 1, L'\0');
    r.resize(MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), r.data(), (int)r.size()));
    return r;
}

// The keys of a sheet, each once in a group; twice is a mistake. The path bar has Tab of its own.
static std::set<std::wstring> KeysOf(const ShortcutSheet& s) {
    std::set<std::wstring> all;
    for (auto& grp : s.groups) {
        std::set<std::wstring> mine;
        CHECK(!grp.title.empty() && !grp.lines.empty() && grp.column >= 0 && grp.column < s.columns);
        for (auto& l : grp.lines) {
            CHECK(!l.title.empty() && !l.keys.empty());
            for (auto& k : SplitKeys(l.keys.key))
                if (all.insert(k), !mine.insert(k).second) printf("FAIL twice in a sheet: %s\n", Utf8(k).c_str()), ++fails;
        }
    }
    return all;
}

// As the menus write it: Ctrl, then Alt, then Shift.
static std::wstring Name(const std::string& vk, int mod) {
    static const std::map<std::string, std::wstring> names = {
        {"VK_TAB", L"Tab"}, {"VK_RETURN", L"Enter"}, {"VK_DELETE", L"Del"}, {"VK_BACK", L"Backspace"},
        {"VK_LEFT", L"←"}, {"VK_RIGHT", L"→"}, {"VK_UP", L"↑"}, {"VK_DOWN", L"↓"},
        {"VK_ADD", L"Num +"}, {"VK_SUBTRACT", L"Num -"}, {"VK_MULTIPLY", L"Num *"}, {"VK_OEM_PLUS", L"+"}, {"VK_OEM_MINUS", L"-"}, {"VK_OEM_3", L"`"}, {"VK_OEM_5", L"\\"}};
    std::wstring key;
    if (vk.size() == 3 && vk[0] == '\'') key = std::wstring(1, (wchar_t)vk[1]);
    else if (vk.rfind("VK_F", 0) == 0 && vk.size() <= 6 && isdigit((unsigned char)vk[4])) key = Wide(vk.substr(3));
    else if (names.count(vk)) key = names.at(vk);
    else return L"?" + Wide(vk);
    return std::wstring(mod & 1 ? L"Ctrl+" : L"") + (mod & 4 ? L"Alt+" : L"") + (mod & 2 ? L"Shift+" : L"") + key;
}

static void TestSplit() {
    using V = std::vector<std::wstring>;
    CHECK(SplitKeys(L"F5") == V({L"F5"}) && SplitKeys(L"F8, Del") == V({L"F8", L"Del"}));
    CHECK(SplitKeys(L"Ctrl+1~3, Alt+0") == V({L"Ctrl+1", L"Ctrl+2", L"Ctrl+3", L"Alt+0"}));
    CHECK(SplitKeys(L"+, -, 0") == V({L"+", L"-", L"0"}) && SplitKeys(L"Num +") == V({L"Num +"}) && SplitKeys(L"").empty());
}

// The table in MainWindow::PreTranslate, and Alt with a digit before it.
static void TestMain() {
    std::set<std::wstring> shown = KeysOf(MainShortcuts()), bound;
    std::string src = Source("ui/main_window.cpp");
    size_t a = src.find("static const Key keys[] = {"), b = src.find("};", a);
    CHECK(a != std::string::npos && b != std::string::npos);
    std::string table = src.substr(a, b - a);
    std::regex entry(R"(\{\s*(VK_\w+|'.')\s*,\s*(\d)\s*,\s*C_\w+)");
    for (std::sregex_iterator i(table.begin(), table.end(), entry), end; i != end; ++i) bound.insert(Name((*i)[1], std::stoi((*i)[2])));
    CHECK(bound.size() > 60);  // else the table was not found
    CHECK(src.find("if (mod == 4 && m.wParam >= '0' && m.wParam <= '9')") != std::string::npos);
    for (wchar_t d = L'0'; d <= L'9'; ++d) bound.insert(std::wstring(L"Alt+") + d);
    for (auto& k : bound)
        if (!shown.count(k)) printf("FAIL a key of the main window that F1 does not show: %s\n", Utf8(k).c_str()), ++fails;
    // What the file list does by itself.
    for (auto* k : {L"Insert", L"Space", L"Shift+↑", L"Shift+↓", L"Ctrl+A", L"Esc"}) {
        CHECK(shown.count(k));
        bound.insert(k);
    }
    for (auto& k : shown)
        if (!bound.count(k)) printf("FAIL F1 shows a key the main window does not have: %s\n", Utf8(k).c_str()), ++fails;
    checks += (int)bound.size();
}

// The cases of DiffWindow::Shortcut, which are with Ctrl, and its FunctionKey.
static void TestTextCompare() {
    std::set<std::wstring> shown = KeysOf(TextCompareShortcuts()), bound{L"Ctrl+Z", L"Ctrl+Y", L"Ctrl+Shift+Z", L"Esc", L"Ctrl++", L"Ctrl+-", L"Ctrl+Tab", L"Ctrl+Shift+Tab"};
    std::string src = Source("ui/diff_window.cpp");
    size_t a = src.find("bool Shortcut(WPARAM key) override {"), b = src.find("return false;", a);
    CHECK(a != std::string::npos && b != std::string::npos);
    std::string body = src.substr(a, b - a);
    std::regex entry(R"(case '(.)':)");
    for (std::sregex_iterator i(body.begin(), body.end(), entry), end; i != end; ++i) bound.insert(L"Ctrl+" + Wide((*i)[1]));
    CHECK(bound.size() >= 13);
    CHECK(body.find("case 'W': Command(IDCANCEL);") != std::string::npos);  // closes, as Esc does
    CHECK(body.find("case VK_OEM_PLUS: case VK_ADD:") != std::string::npos && body.find("case VK_OEM_MINUS: case VK_SUBTRACT:") != std::string::npos);
    a = src.find("bool FunctionKey(WPARAM key) override {");
    b = src.find("return true;", a);
    std::string fn = src.substr(a, b - a);
    std::regex fkey(R"(VK_(F\d+))");
    for (std::sregex_iterator i(fn.begin(), fn.end(), fkey), end; i != end; ++i) bound.insert(Wide((*i)[1]));
    CHECK(bound.count(L"F2") && bound.count(L"F5"));
    CHECK(bound == shown);
    for (auto& k : bound) if (!shown.count(k)) printf("FAIL not shown in the text comparison: %s\n", Utf8(k).c_str());
    for (auto& k : shown) if (!bound.count(k)) printf("FAIL shown in the text comparison but not a key: %s\n", Utf8(k).c_str());
}

static void TestOthers() {
    auto folders = KeysOf(FolderCompareShortcuts());
    for (auto* k : {L"Ctrl+R", L"Ctrl+L", L"Ctrl+Shift+R", L"Ctrl+Shift+L", L"Del", L"Enter", L"Ctrl+W", L"Esc", L"Ctrl+Tab", L"Ctrl+Shift+Tab"}) CHECK(folders.count(k));
    CHECK(Source("ui/tool_window.cpp").find("m->wParam == VK_TAB") != std::string::npos);  // of the tabs of both comparisons
    CHECK(Source("ui/compare_window.cpp").find("if (key == 'W') { Command(IDCANCEL);") != std::string::npos);  // closes, as Esc does
    auto search = KeysOf(SearchShortcuts());
    for (auto* k : {L"Enter", L"F3", L"F6", L"Shift+F6", L"F8", L"Del", L"Shift+F8", L"Shift+Del"}) CHECK(search.count(k));
    auto pc = KeysOf(PcSearchShortcuts());
    CHECK(pc.count(L"F5") && pc.count(L"Ctrl+C") && pc.count(L"Ctrl+A") && pc.size() == search.size() + 3);
    auto viewer = KeysOf(ViewerShortcuts());
    for (auto* k : {L"1", L"2", L"3", L"4", L"W", L"E", L"N", L"P", L"F3", L"Ctrl+F", L"Ctrl++", L"Ctrl+-", L"Ctrl+0", L"Esc"}) CHECK(viewer.count(k));
    for (auto* s : {&MainShortcuts(), &TextCompareShortcuts(), &FolderCompareShortcuts(), &SearchShortcuts(), &PcSearchShortcuts(), &ViewerShortcuts()})
        CHECK(s->columns >= 1 && s->columns <= 3 && (s == &MainShortcuts()) == s->title.empty());
}

int wmain() {
    TestSplit();
    TestMain();
    TestTextCompare();
    TestOthers();
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
