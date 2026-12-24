// The toolbar's list, how it is saved, and the command lines of its programs.
#include <windows.h>
#include <shellapi.h>

#include <cstdio>
#include <set>

#include "core/command_line.h"
#include "core/icon_art.h"
#include "core/move_item.h"
#include "core/path_util.h"
#include "core/terminal.h"
#include "core/toolbar.h"

using namespace core;
static int fails = 0, checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++fails; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static ToolItem Cmd(const wchar_t* n) {
    ToolItem t;
    t.kind = ToolItem::Command;
    t.target = n;
    return t;
}
static std::wstring Order(const ToolItems& v) {
    std::wstring s;
    for (auto& t : v) s += t.kind == ToolItem::Separator ? L"|" : t.target;
    return s;
}

static void TestSettings() {
    Settings none;
    CHECK(LoadTools(none) == DefaultTools() && DefaultTools().size() == 16);

    ToolItems v = DefaultTools();
    v.push_back(ToolFor(L"C:\\한글=폴더", true));
    v.back().label = L"내 : 사진 ";
    v.back().showName = true;
    v.push_back(ToolFor(L"C:\\a b\\편집기.EXE", false));
    v.back().args = L"-x \"{folder}\" {files}";
    v.push_back(Cmd(L"from-a-newer-version"));  // must survive
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    std::wstring file = NormalizePath(tmp) + L"\\hdir_toolbar_" + std::to_wstring(GetCurrentProcessId()) + L".ini";
    Settings s, t;
    SaveTools(s, v);
    CHECK(s.Save(file) && t.Load(file) && LoadTools(t) == v);
    CHECK(DeleteFileW(file.c_str()));

    Settings empty;  // emptied by the user: not the default ones again
    SaveTools(empty, {});
    CHECK(LoadTools(empty).empty());

    // Saved by a version without the buttons for four panels and for swapping them.
    Settings old;
    old.SetInt("tools", 3);
    old.Set("tool0", L"command:quickview");
    old.Set("tool1", L"separator");
    old.Set("tool2", L"command:compare");
    CHECK(Order(LoadTools(old)) == L"recentquickviewquadswapswaprows|comparefindpc");
    old.Set("tool0", L"command:search");
    CHECK(Order(LoadTools(old)) == L"recentsearchfindpc|comparequadswapswaprows");
    old.Set("tool0", L"command:quad");
    CHECK(Order(LoadTools(old)) == L"recentquadswapswaprows|comparefindpc");
    old.SetInt("toolsVersion", 1);
    old.Set("tool0", L"command:quickview");  // the one for four panels was removed
    CHECK(Order(LoadTools(old)) == L"recentquickview|compareswapswaprowsfindpc");
    old.Set("tool0", L"command:swap");
    CHECK(Order(LoadTools(old)) == L"recentswapswaprows|comparefindpc");
    old.SetInt("tools", 0);
    CHECK(LoadTools(old).empty());
    Settings removed;  // taken away by the user: not added again
    SaveTools(removed, {Cmd(L"quickview")});
    CHECK(Order(LoadTools(removed)) == L"quickview");

    // The recent folders come first in a toolbar saved earlier, unless they are there already.
    Settings recent;
    SaveTools(recent, {Cmd(L"search"), Cmd(L"recent")});
    recent.SetInt("toolsVersion", 3);
    CHECK(Order(LoadTools(recent)) == L"searchfindpcrecent");
    SaveTools(recent, {ToolFor(L"C:\\a", true), Cmd(L"search")});
    CHECK(Order(LoadTools(recent)) == L"C:\\asearch");
    recent.SetInt("toolsVersion", 3);
    CHECK(Order(LoadTools(recent)) == L"recentC:\\asearchfindpc");

    // The buttons for renaming multiple files and for ZIP are taken away once, and stay if added again.
    Settings rename;
    SaveTools(rename, {Cmd(L"search"), ToolItem{}, Cmd(L"multirename"), Cmd(L"compare")});
    CHECK(Order(LoadTools(rename)) == L"search|multirenamecompare");
    rename.SetInt("toolsVersion", 2);
    CHECK(Order(LoadTools(rename)) == L"recentsearchfindpc|compare");
    SaveTools(rename, {Cmd(L"search"), ToolItem{}, Cmd(L"multirename")});
    rename.SetInt("toolsVersion", 2);
    CHECK(Order(LoadTools(rename)) == L"recentsearchfindpc");
    SaveTools(rename, {Cmd(L"compare"), Cmd(L"pack"), Cmd(L"unpack"), ToolItem{}, Cmd(L"terminal")});
    CHECK(Order(LoadTools(rename)) == L"comparepackunpack|terminal");
    rename.SetInt("toolsVersion", 2);
    CHECK(Order(LoadTools(rename)) == L"recentcompare|terminalfindpc");

    // The search of the whole computer comes after the other one, once.
    Settings pc;
    SaveTools(pc, {Cmd(L"search"), Cmd(L"terminal")});
    CHECK(Order(LoadTools(pc)) == L"searchterminal");
    pc.SetInt("toolsVersion", 4);
    CHECK(Order(LoadTools(pc)) == L"searchfindpcterminal");

    // A saved toolbar stays as it is when the default one changes.
    CHECK(Order(DefaultTools()) == L"recentfavouritessearchfindpc|quadswapswaprowsquickview|newfoldernewfiledifftextcompare|terminal");
    Settings kept;
    SaveTools(kept, {Cmd(L"terminal"), Cmd(L"compare")});
    CHECK(Order(LoadTools(kept)) == L"terminalcompare");

    Settings bad;
    bad.SetInt("toolsVersion", 2);
    bad.SetInt("tools", 1000000);
    bad.Set("tool0", L"nonsense:x");
    bad.Set("tool1", L"folder:");
    bad.Set("tool2", L"folder");
    bad.Set("tool3", L"command:search");
    bad.Set("tool4", L"command:workspaces");  // no longer there
    bad.Set("tool5", L"command:workspaces");
    bad.Set("tool6", L"command:copyname");
    bad.Set("tool7", L"command:sidebar");
    bad.Set("tool8", L"command:newtab");
    CHECK(Order(LoadTools(bad)) == L"recentsearchfindpc");

    // What every panel has a button for goes from a saved toolbar of any version, and the rest stays in its order.
    Settings panel;
    SaveTools(panel, {Cmd(L"search"), Cmd(L"filter"), Cmd(L"hidden"), Cmd(L"thumbnails"), Cmd(L"terminal")});
    CHECK(Order(LoadTools(panel)) == L"searchhiddenterminal");
}

static void TestQuick() {
    Settings s;
    CHECK(LoadQuick(s).empty());
    ToolItem a, b;
    a.kind = b.kind = ToolItem::Program;
    a.target = L"C:\\한글 폴더\\a=b.exe";
    b.target = L"D:\\x.lnk";
    SaveQuick(s, {a, b});
    CHECK(LoadQuick(s) == ToolItems({a, b}) && !LoadQuick(s)[0].pass);
    s.Set("quickItem0", L"");
    s.SetInt("quickItems", 1000000);
    CHECK(LoadQuick(s) == ToolItems({b}));
    s.SetInt("quickItems", -1);
    CHECK(LoadQuick(s).empty());
}

static void TestKinds() {
    CHECK(ToolFor(L"C:\\x.exe", true).kind == ToolItem::Folder);  // a folder of that name
    CHECK(ToolFor(L"C:\\x.zip", false).kind == ToolItem::Folder);
    CHECK(ToolFor(L"C:\\x.lnk", false).pass && ToolFor(L"C:\\X.Cmd", false).pass);
    CHECK(!ToolFor(L"C:\\x.txt", false).pass && !ToolFor(L"C:\\a.exe\\x", false).pass);
    CHECK(ToolFor(L"C:\\x.txt", false).kind == ToolItem::Program);
}

static void TestMove() {
    const ToolItems abc{Cmd(L"a"), Cmd(L"b"), Cmd(L"c")};
    auto moved = [&](size_t from, size_t slot) {
        ToolItems v = abc;
        bool did = MoveItem(v, from, slot);
        CHECK(did == (v != abc));
        return Order(v);
    };
    CHECK(moved(0, 3) == L"bca" && moved(2, 0) == L"cab" && moved(0, 2) == L"bac" && moved(2, 1) == L"acb");
    CHECK(moved(1, 1) == L"abc" && moved(1, 2) == L"abc" && moved(5, 0) == L"abc" && moved(0, 9) == L"abc");

    // The favorites of the sidebar, from every place to every gap: the others keep their order.
    for (size_t from = 0; from < 4; ++from)
        for (size_t slot = 0; slot <= 4; ++slot) {
            std::vector<std::wstring> v{L"0", L"1", L"2", L"3"}, want = v;
            want.insert(want.begin() + (ptrdiff_t)slot, L"x" + v[from]);
            want.erase(want.begin() + (ptrdiff_t)(from + (slot <= from)));
            for (auto& s : want) if (s[0] == L'x') s.erase(0, 1);
            const bool did = MoveItem(v, from, slot);
            CHECK(v == want && did == (slot != from && slot != from + 1));
        }
    std::vector<int> none;
    CHECK(!MoveItem(none, 0, 0));

    ToolItem sep;
    auto removed = [](ToolItems v, size_t at) { RemoveTool(v, at); return Order(v); };
    CHECK(removed({Cmd(L"a"), sep, Cmd(L"b"), sep, Cmd(L"c")}, 2) == L"a|c");
    CHECK(removed({Cmd(L"a"), sep, Cmd(L"b")}, 0) == L"b" && removed({Cmd(L"a"), sep, Cmd(L"b")}, 2) == L"a");
    CHECK(removed({Cmd(L"a"), sep, Cmd(L"b")}, 1) == L"ab" && removed({Cmd(L"a"), Cmd(L"b"), sep, Cmd(L"c")}, 1) == L"a|c");
    CHECK(removed({Cmd(L"a")}, 0).empty() && removed({Cmd(L"a")}, 3) == L"a");

    auto without = [](ToolItems v, const wchar_t* name, bool there) { CHECK(RemoveCommand(v, name) == there); return Order(v); };
    CHECK(without({Cmd(L"a"), Cmd(L"b"), Cmd(L"c")}, L"b", true) == L"ac" && without({Cmd(L"a"), Cmd(L"b")}, L"x", false) == L"ab");
    CHECK(without({Cmd(L"a"), sep, Cmd(L"b"), sep, Cmd(L"a")}, L"a", true) == L"b" && without({}, L"a", false).empty());
    ToolItem program = ToolFor(L"C:\\p.exe", false);
    CHECK(without({program, Cmd(L"a")}, L"C:\\p.exe", false).size() == Order({program, Cmd(L"a")}).size());  // only commands
}

static void TestArguments() {
    ToolItem t = ToolFor(L"C:\\p.exe", false);
    const std::vector<std::wstring> one{L"C:\\a b.txt"}, two{L"C:\\a b.txt", L"D:\\"};
    auto args = [&](const wchar_t* a, const std::vector<std::wstring>& f) { t.args = a; return ToolArguments(t, L"C:\\", f); };
    CHECK(args(L"", {}).empty() && args(L"-n", {}) == L"-n" && args(L"{files}", {}).empty());
    CHECK(args(L"", one) == L"\"C:\\a b.txt\"" && args(L"", two) == L"\"C:\\a b.txt\" \"D:\\\\\"");
    CHECK(args(L"-n", one) == L"-n \"C:\\a b.txt\"" && args(L"{files} -n", one) == L"\"C:\\a b.txt\" -n");
    CHECK(args(L"\"{files}\"", one) == L"\"C:\\a b.txt\"" && args(L"\"{files}\"", {}) == L"\"\"");
    CHECK(args(L"-d {folder}", {}) == L"-d \"C:\\\\\"" && args(L"-d \"{folder}\"", {}) == L"-d \"C:\\\\\"");
    CHECK(args(L"%TEMP% {other}", {}) == L"%TEMP% {other}");
    t.pass = false;
    CHECK(args(L"-n", one) == L"-n" && args(L"a {files} b", one) == L"a  b");
    // As a program sees it.
    t.pass = true;
    std::wstring line = L"p " + args(L"-d {folder}", two);
    int n = 0;
    LPWSTR* v = CommandLineToArgvW(line.c_str(), &n);
    CHECK(n == 5 && std::wstring(v[2]) == L"C:\\" && v[3] == two[0] && v[4] == two[1]);
    LocalFree(v);
}

static void TestIcons() {
    for (auto& t : DefaultTools()) if (t.kind == ToolItem::Command) CHECK(!DrawIcon(t.target, 20).empty());
    std::set<std::vector<uint32_t>> all;
    const wchar_t* names[] = {L"folder", L"program", L"document", L"search", L"findpc", L"quickview", L"multirename", L"compare", L"difftext",
        L"diskusage", L"pack", L"unpack", L"terminal", L"newfile", L"select", L"deselect", L"invert", L"foldersizes", L"copypath",
        L"clipcopy", L"clipcut", L"paste", L"delete", L"undo", L"recent", L"favourites", L"swap",
        L"hidden", L"git", L"quad", L"server", L"swaprows", L"newfolder", L"view", L"edit", L"copy", L"move", L"copy-left", L"move-left",
        L"up", L"down", L"save", L"onlydiff", L"space", L"case", L"blanks", L"subtree", L"same"};
    for (auto* n : names)
        for (int px : {20, 25, 30, 40, 60}) {
            auto v = DrawIcon(n, px);
            CHECK(v.size() == (size_t)px * px);
            bool ok = true, solid = false, clear = false;
            for (uint32_t c : v) {
                uint32_t a = c >> 24;
                ok = ok && (c >> 16 & 255) <= a && (c >> 8 & 255) <= a && (c & 255) <= a;  // or AlphaBlend garbles it
                solid = solid || a == 255;
                clear = clear || a == 0;
            }
            CHECK(ok && solid && clear);
            if (px == 20) CHECK(all.insert(v).second);  // no two alike
        }
    for (auto* side : {L"copy", L"move"}) {  // the mirror image, whatever the size
        auto r = DrawIcon(side, 25), l = DrawIcon(std::wstring(side) + L"-left", 25);
        bool same = r.size() == l.size();
        for (size_t y = 0; y < 25 && same; ++y) for (size_t x = 0; x < 25; ++x) same = same && r[y * 25 + x] == l[y * 25 + 24 - x];
        CHECK(same);
    }
    CHECK(DrawIcon(L"delete-left", 20).empty() && DrawIcon(L"copy-left", 0).empty());
    CHECK(DrawIcon(L"from-a-newer-version", 20).empty() && DrawIcon(L"search", 0).empty());
}

static void TestTerminal() {
    const std::wstring plain = L"-d .", there = L"Set-Location -LiteralPath ([Environment]::CurrentDirectory)";
    const std::string ps = "{\"defaultProfile\": \"{61c54bbd-c2c6-5271-96e7-009a87ff44bf}\"}", cmd = "{\"defaultProfile\": \"{0caa0dad-35be-5f56-a8ff-afceeeaa6101}\"}";
    CHECK(TerminalArguments(L"C:\\with space", ps) == plain && PowerShellArguments(L"C:\\with space").empty());
    for (auto& s : {ps, std::string(), std::string("{\"defaultProfile\""), std::string("{\"defaultProfile\": \"Windows PowerShell\"}")}) {
        std::wstring a = TerminalArguments(L"C:\\a; b [on] c", s);
        CHECK(a.rfind(L"-d . powershell.exe ", 0) == 0 && a.find(there) != std::wstring::npos);
        CHECK(a.find(L';') == std::wstring::npos);  // it would start a second command
    }
    CHECK(TerminalArguments(L"C:\\a [on] b", cmd) == plain);  // other shells have no trouble with it
    CHECK(PowerShellArguments(L"C:\\a[b").find(there) != std::wstring::npos);
}

static void TestCommands() {
    wchar_t tmp[MAX_PATH], sys[MAX_PATH], path[4096];
    GetTempPathW(MAX_PATH, tmp);
    GetSystemDirectoryW(sys, MAX_PATH);
    GetEnvironmentVariableW(L"PATH", path, 4096);
    const std::wstring root = NormalizePath(tmp) + L"\\hdir_command_" + std::to_wstring(GetCurrentProcessId()), here = root + L"\\열린 폴더 [1]", bin = root + L"\\my bin";
    for (auto& d : {root, here, bin, here + L"\\dir.exe"}) CreateDirectoryW(d.c_str(), nullptr);
    const std::vector<std::wstring> files{here + L"\\notepad.exe", here + L"\\own tool.exe", here + L"\\글.txt", here + L"\\dot.cmd", bin + L"\\zz.cmd", bin + L"\\zz.txt", bin + L"\\v3.11.exe", root + L"\\my.exe"};
    for (auto& f : files) CloseHandle(CreateFileW(f.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr));
    SetEnvironmentVariableW(L"PATH", (L".;;" + std::wstring(sys) + L";\"" + bin + L"\"").c_str());
    auto run = [&](const std::wstring& typed, const std::wstring& folder) {
        CommandLine c;
        return FindCommand(typed, folder, c) ? c.program + L"|" + c.args : std::wstring(L"-");
    };
    auto same = [](const std::wstring& a, const std::wstring& b) { return !_wcsicmp(a.c_str(), b.c_str()); };
    const std::wstring s = std::wstring(sys) + L"\\";
    // The one of Windows, though there is a file of that name in the folder.
    CHECK(same(run(L"notepad", here), s + L"notepad.exe|") && same(run(L" NOTEPAD.exe ", here), s + L"notepad.exe|"));
    CHECK(same(run(L"cmd", here), s + L"cmd.exe|") && same(run(L"cmd", L""), s + L"cmd.exe|"));
    CHECK(same(run(L"cmd  /k \"echo a\" b", here), s + L"cmd.exe|/k \"echo a\" b"));
    CHECK(same(run(L"%SystemRoot%\\System32\\cmd.exe /k", here), s + L"cmd.exe|/k"));
    CHECK(same(run(L"zz 1 2", here), bin + L"\\zz.cmd|1 2") && same(run(L"v3.11", here), bin + L"\\v3.11.exe|") && run(L"zz.txt", here) == L"-");
    // In the folder itself, also with a space in the name and without quotes.
    CHECK(same(run(L"own tool -x", here), here + L"\\own tool.exe|-x") && same(run(L"글.txt", here), here + L"\\글.txt|"));
    CHECK(same(run(L".\\notepad", here), here + L"\\notepad.exe|") && same(run(L"..\\my bin\\zz.cmd a", here), bin + L"\\zz.cmd|a"));
    CHECK(run(L"dot", L"") == L"-" && run(L".\\dot.cmd", L"") == L"-");
    CHECK(same(run(L"\"" + bin + L"\\zz\" -a", L""), bin + L"\\zz.cmd|-a") && same(run(bin + L"\\zz.cmd -a", L""), bin + L"\\zz.cmd|-a"));
    for (auto* none : {L"", L"  ", L"\"", L"\"notepad", L"..", L".", L"no-such-program", L"no-such-program x", L"*", L"dir", L"C:\\no such\\cmd"}) CHECK(run(none, here) == L"-");
    CHECK(run(root + L"\\my folder", here) == L"-");  // a typing error, not my.exe
    SetEnvironmentVariableW(L"PATH", path);
    for (auto& f : files) CHECK(DeleteFileW(f.c_str()));
    for (auto& d : {here + L"\\dir.exe", bin, here, root}) CHECK(RemoveDirectoryW(d.c_str()));
}

int wmain() {
    TestCommands();
    TestSettings();
    TestQuick();
    TestKinds();
    TestMove();
    TestArguments();
    TestIcons();
    TestTerminal();
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
