#include <windows.h>

#include <cstdio>

#include "core/columns.h"
#include "core/dir_listing.h"
#include "core/network.h"
#include "core/path_complete.h"
#include "core/path_util.h"
#include "core/places.h"
#include "core/settings.h"
#include "core/settle.h"

using namespace core;
static int fails = 0, checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++fails; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static void Touch(const std::wstring& p, int bytes) {
    HANDLE h = CreateFileW(ToApiPath(p).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    CHECK(h != INVALID_HANDLE_VALUE);
    DWORD n;
    for (int i = 0; i < bytes; ++i) WriteFile(h, "x", 1, &n, nullptr);
    CloseHandle(h);
}

static void TestColumns() {
    using W = ColumnWidths;
    auto is = [](W w, int name, int size, int date) { return w.w[W::Name] == name && w.w[W::Size] == size && w.w[W::Date] == date; };
    auto make = [](int size, int date, int name) { W w; w.w[W::Size] = size; w.w[W::Date] = date; w.w[W::Name] = name; return w; };
    W c;
    CHECK(is(c.In(600), 400, 76, 124) && c.In(600).Total() == 600);  // fills the list
    CHECK(is(c.In(200), 180, 76, 124) && c.In(200).Total() == 380);  // a narrow one scrolls
    W f = make(76, 124, 300);
    CHECK(is(f.In(200), 300, 76, 124) && is(f.In(900), 300, 76, 124));
    // Only the column before the line changes.
    CHECK(is(c.Drag(W::Name, -50, 600), 350, 76, 124) && is(c.Drag(W::Name, 50, 600), 450, 76, 124));
    CHECK(is(c.Drag(W::Size, 20, 600), 400, 96, 124) && is(c.Drag(W::Date, 20, 600), 400, 76, 144));
    CHECK(is(f.Drag(W::Size, -20, 200), 300, 56, 124) && is(f.Drag(W::Date, -20, 200), 300, 76, 104));
    CHECK(is(f.Drag(W::Name, -9000, 600), 60, 76, 124) && is(f.Drag(W::Name, 9000, 600), 2000, 76, 124));
    CHECK(is(f.Drag(W::Size, -9000, 600), 300, 40, 124) && is(f.Drag(W::Date, -9000, 600), 300, 76, 40));
    CHECK(is(c.Drag(W::Name, 0, 600), 0, 76, 124) && is(c.Drag(W::Type, 50, 600), 0, 76, 124));  // a column not shown
    // A double click on a line: that column fitted to what it shows, or its usual width when it shows nothing.
    CHECK(is(c.Fit(W::Name, 250), 250, 76, 124) && is(c.Fit(W::Size, 55), 0, 55, 124) && is(c.Fit(W::Date, 110), 0, 76, 110));
    CHECK(is(f.Fit(W::Size, 0), 300, 76, 124) && is(make(90, 150, 300).Fit(W::Date, 0), 300, 90, 124) && is(f.Fit(W::Name, 0), 0, 76, 124));
    CHECK(is(c.Fit(W::Name, 10), 60, 76, 124) && is(c.Fit(W::Size, 5), 0, 40, 124) && is(c.Fit(W::Date, 9000), 0, 76, 2000));
    CHECK(f.Fit(W::Created, 50).w[W::Created] == 124);  // not shown: nothing changes
    // Columns turned on and off. The name stays; what is shown takes room from the name that fills the list.
    W m = c;
    m.Show(W::Type, true);
    m.Show(W::Attr, true);
    m.Show(W::Name, false);
    CHECK(m.Shows(W::Name) && m.Shows(W::Type) && m.Shows(W::Attr) && !m.Shows(W::Created) && m.In(600).w[W::Name] == 600 - 130 - 76 - 124 - 60);
    m.Show(W::Size, false);
    CHECK(!m.Shows(W::Size) && m.In(600).Total() == 600 && m.Fit(W::Type, 90).w[W::Type] == 90);
    m.w[W::Type] = 90;
    W u = m.Usual();
    CHECK(u.shown == m.shown && u.w[W::Type] == 130 && !c.Shows(W::Type) && c.shown == W::kUsualShown);
}

// The columns after the name: attributes as letters, the names Windows gives to kinds of files, and their orders.
static void TestColumnTexts() {
    CHECK(AttrText(0).empty() && AttrText(FILE_ATTRIBUTE_NORMAL).empty());
    CHECK(AttrText(FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_READONLY) == L"RHA");
    CHECK(AttrText(FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | 0x00400000) == L"LO");
    Entry txt, TXT, dir, none;
    txt.name = L"a.txt";
    TXT.name = L"B.TXT";
    none.name = L"README";
    dir.name = L"d";
    dir.attr = FILE_ATTRIBUTE_DIRECTORY;
    CHECK(!TypeName(txt).empty() && TypeName(txt) == TypeName(TXT) && !TypeName(dir).empty() && TypeName(dir) != TypeName(txt));
    CHECK(!TypeName(none).empty());
    // Sorted by type, the same kinds stay together, by name; by creation, oldest first.
    Entry zip = txt;
    zip.name = L"c.zip";
    std::vector<Entry> v{zip, TXT, dir, txt};
    SortEntries(v, {SortBy::Type, false});
    CHECK(v[0].name == L"d" && (v[1].name == L"a.txt") == (v[2].name == L"B.TXT"));
    for (int i = 0; i < 4; ++i) v[i].ctime.dwLowDateTime = 10 - i;
    SortEntries(v, {SortBy::Created, false});
    CHECK(v[0].name == L"d" && v[1].ctime.dwLowDateTime < v[2].ctime.dwLowDateTime && v[2].ctime.dwLowDateTime < v[3].ctime.dwLowDateTime);
    SortEntries(v, {SortBy::Created, true});
    CHECK(v[0].name == L"d" && v[1].ctime.dwLowDateTime > v[3].ctime.dwLowDateTime);
}

// Tab in the path bar, as in cmd.
static void TestComplete() {
    auto w = WordAt(L"a", 1);
    CHECK(w.start == 0 && w.dir.empty() && w.prefix == L"a");
    w = WordAt(L"notepad 2024\\ab", 15);
    CHECK(w.start == 8 && w.dir == L"2024\\" && w.prefix == L"ab");
    w = WordAt(L"\"C:\\Program Files\\Com", 21);  // a space inside quotes does not end the word
    CHECK(w.start == 0 && w.dir == L"C:\\Program Files\\" && w.prefix == L"Com");
    w = WordAt(L"copy a b.txt", 6);  // only what is before the caret
    CHECK(w.start == 5 && w.prefix == L"a");
    CHECK(WordAt(L"C:Win", 5).dir == L"C:" && WordAt(L"C:Win", 5).prefix == L"Win" && WordAt(L"x ", 2).prefix.empty());
    std::vector<std::wstring> names{L"..", L"a.txt", L"B", L"a (2).txt", L"A2", L"b.txt", L"2024"};
    CHECK(Matches(names, L"a") == std::vector<std::wstring>({L"a (2).txt", L"a.txt", L"A2"}));
    CHECK(Matches(names, L"B") == std::vector<std::wstring>({L"B", L"b.txt"}) && Matches(names, L"zz").empty());
    CHECK(Matches(names, L"").size() == 6 && Matches(names, L"")[0] == L"2024");
    CHECK(CompletedWord(L"", L"a.txt") == L"a.txt" && CompletedWord(L"", L"a (2).txt") == L"\"a (2).txt\"");
    CHECK(CompletedWord(L"C:\\Program Files\\", L"x") == L"\"C:\\Program Files\\x\"" && CompletedWord(L"d\\", L"a&b") == L"\"d\\a&b\"");
}

// The list below the paths of the comparison windows.
static void TestTypedPath() {
    auto is = [](const wchar_t* text, const wchar_t* dir, const wchar_t* prefix) {
        const TypedPath t = SplitTypedPath(text);
        return t.dir == dir && t.prefix == prefix;
    };
    CHECK(is(L"c:\\temp\\a", L"c:\\temp\\", L"a") && is(L"c:\\temp\\", L"c:\\temp\\", L"") && is(L"c:\\t", L"c:\\", L"t"));
    CHECK(is(L"c:/temp/a b", L"c:/temp/", L"a b") && is(L" \"C:\\Program Files\\Com", L"C:\\Program Files\\", L"Com"));
    CHECK(is(L"\\\\pc\\share\\x", L"\\\\pc\\share\\", L"x"));
    for (auto t : {L"", L" ", L"c", L"c:", L"temp", L"temp\\a", L"\\a", L"\\\\", L"\\\\pc", L"\\\\pc\\", L"\\\\pc\\sh", L"sftp://u@h/a"}) CHECK(is(t, L"", L""));
    std::vector<Entry> v;
    for (auto n : {L"..", L"ab.txt", L"123.txt", L"abc", L"a.txt", L"bbb", L"Aaa"}) {
        Entry e;
        e.name = n;
        e.key = SortKey(e.name);
        if (!wcschr(n, L'.') || e.isParent()) e.attr = FILE_ATTRIBUTE_DIRECTORY;
        v.push_back(e);
    }
    SortEntries(v, {});
    auto names = [&](const wchar_t* prefix) { std::wstring s; for (auto& e : StartingWith(v, prefix)) s += e.name + L" "; return s; };
    CHECK(names(L"a") == L"Aaa abc a.txt ab.txt ");  // folders first
    CHECK(names(L"AB") == L"abc ab.txt " && names(L"zz").empty() && names(L"") == L"Aaa abc bbb 123.txt a.txt ab.txt ");
}

static void TestSettle() {
    Settle s;
    CHECK(s.Changed(1000) == 500);                       // a quiet half second
    CHECK(s.Changed(1300) == 500 && s.Changed(2600) == 400);  // goes on changing: still read by 3000
    CHECK(s.Changed(2999) == 1 && s.Changed(5000) == 1);
    s.Done();
    CHECK(s.Changed(9000) == 500);
}

// An exported settings file is told from another file of the same form.
static void TestSettingsFile() {
    Settings s;
    CHECK(!s.IsHDir());
    s.Set("color", L"red");
    CHECK(!s.IsHDir());
    s.SetInt("theme", 2);
    CHECK(s.IsHDir());
    Settings t;
    t.Set("left.tabs", L"1");
    CHECK(t.IsHDir());
    // Edited with a program that marks UTF-8 at the start: the first setting is still read.
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    std::wstring f = std::wstring(tmp) + L"hdir_bom_" + std::to_wstring(GetCurrentProcessId()) + L".ini";
    HANDLE h = CreateFileW(f.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD n;
    const char text[] = "\xEF\xBB\xBF" "activePanel=1\r\ntheme=2\r\n";
    WriteFile(h, text, sizeof text - 1, &n, nullptr);
    CloseHandle(h);
    Settings b;
    CHECK(b.Load(f) && b.GetInt("activePanel", 0) == 1 && b.GetInt("theme", 0) == 2 && b.IsHDir());
    DeleteFileW(f.c_str());
}

int wmain() {
    TestSettingsFile();
    TestColumns();
    TestColumnTexts();
    TestSettle();
    TestComplete();
    TestTypedPath();
    // Paths
    CHECK(NormalizePath(L"c:") == L"C:\\");
    CHECK(NormalizePath(L" \"c:/ws/cpp/\" ") == L"C:\\ws\\cpp");
    CHECK(NormalizePath(L"..\\b", L"C:\\x\\a") == L"C:\\x\\b");
    CHECK(NormalizePath(L"\\top", L"C:\\x\\a") == L"C:\\top");
    CHECK(NormalizePath(L"", L"C:\\x") == L"C:\\x");
    for (auto p : {L"C:\\x\\%TEMP%", L"C:\\x\\a.", L"C:\\x\\a \\b", L"C:\\", L"\\\\s\\h\\a.", L"C:\\x\\..a"}) CHECK(KnownPath(p) == p);
    CHECK(KnownPath(L"c:/x/") == L"C:\\x" && KnownPath(L"C:\\x\\..\\y") == L"C:\\y" && KnownPath(L"C:\\x\\") == L"C:\\x" && KnownPath(L"b", L"C:\\x") == L"C:\\x\\b");
    CHECK(KnownPath(L"", L"C:\\") == L"C:\\" && KnownPath(L"\\\\?\\C:\\x") == L"C:\\x" && KnownPath(L"%WINDIR%") != L"%WINDIR%");
    CHECK(ParentPath(L"C:\\ws") == L"C:\\");
    CHECK(ParentPath(L"C:\\") == L"C:\\");
    CHECK(ParentPath(L"\\\\srv\\share\\a") == L"\\\\srv\\share");
    CHECK(IsRoot(L"\\\\srv\\share"));
    CHECK(!IsRoot(L"\\\\srv\\share\\a"));
    CHECK(LeafName(L"C:\\") == L"C:");
    CHECK(ToApiPath(L"\\\\srv\\share") == L"\\\\?\\UNC\\srv\\share");
    CHECK(SamePath(L"C:\\WS", L"c:\\ws"));
    auto c = Breadcrumbs(L"C:\\a\\b");
    CHECK(c.size() == 3 && c[0].path == L"C:\\" && c[2].label == L"b");
    // The network: above the shared folders there are the computers and then the list of them.
    CHECK(NormalizePath(L"\\\\", L"C:\\x") == kNetwork && NormalizePath(L"//") == kNetwork && KnownPath(kNetwork) == kNetwork);
    CHECK(NormalizePath(L"\\\\srv\\", L"C:\\x") == L"\\\\srv" && KnownPath(L"\\\\srv") == L"\\\\srv" && JoinPath(kNetwork, L"srv") == L"\\\\srv");
    CHECK(IsNetworkPlace(kNetwork) && IsNetworkPlace(L"\\\\srv"));
    for (auto p : {L"", L"\\", L"C:\\", L"C:\\a", L"\\\\srv\\share", L"\\\\srv\\share\\a", L"\\\\?", L"\\\\.", L"\\\\?\\C:\\a", L"ftp://h/"}) CHECK(!IsNetworkPlace(p));
    CHECK(IsRoot(kNetwork) && IsRoot(L"\\\\srv") && ParentPath(L"\\\\srv\\share") == L"\\\\srv\\share");  // file operations stop there
    CHECK(UpPath(L"\\\\srv\\share\\a") == L"\\\\srv\\share" && UpPath(L"\\\\srv\\share") == L"\\\\srv" && UpPath(L"\\\\srv") == kNetwork && UpPath(kNetwork).empty());
    CHECK(UpPath(L"C:\\").empty() && UpPath(L"C:\\a") == L"C:\\" && UpPath(L"ftp://h/").empty() && UpPath(L"ftp://h/a") == L"ftp://h/");
    c = Breadcrumbs(L"\\\\srv\\share\\a");
    CHECK(c.size() == 4 && c[0].path == kNetwork && c[0].label == L"Network" && c[1].path == L"\\\\srv" && c[1].label == L"srv");
    CHECK(c.size() == 4 && c[2].path == L"\\\\srv\\share" && c[2].label == L"share" && c[3].label == L"a");
    CHECK(Breadcrumbs(kNetwork).size() == 1);
    for (const std::wstring p : {kThisPc, kFavorites}) {  // the lists that HDir makes itself
        CHECK(IsOwnPlace(p) && IsPlace(p) && !IsNetworkPlace(p) && !IsRemote(p) && IsRoot(p) && ParentPath(p) == p && UpPath(p).empty());
        CHECK(KnownPath(p) == p && NormalizePath(p, L"C:\\x") == p && Breadcrumbs(p).size() == 1);
        CHECK(JoinPath(p, L"D:\\") == L"D:\\" && JoinPath(p, L"ftp://h/a") == L"ftp://h/a" && NormalizePath(L"a", p) == L"C:\\a");
    }
    CHECK(IsWithin(L"C:\\a", L"c:\\A") && IsWithin(L"C:\\a\\b", L"C:\\a") && IsWithin(L"D:\\x", L"D:\\") && IsWithin(L"ftp://h/a/b", L"ftp://h/a"));
    CHECK(!IsWithin(L"C:\\ab", L"C:\\a") && !IsWithin(L"C:\\", L"C:\\a") && !IsWithin(L"C:\\a", L"") && !IsWithin(L"", L""));
    CHECK(LeafName(kThisPc) == L"This PC" && LeafName(kFavorites) == L"Favorites" && IsPlace(kNetwork) && !IsPlace(L"C:\\") && !IsOwnPlace(L""));
    {
        Labels labels;
        auto r = ListPlaces({{L"b", L"C:\\z"}, {L"a", L"ftp://h/"}, {L"b", L"C:\\y"}}, labels);  // in the order given, not by name
        SortEntries(r.entries, {});
        CHECK(r.entries.size() == 3 && r.entries[0].name == L"C:\\z" && r.entries[1].name == L"ftp://h/" && r.entries[2].name == L"C:\\y");
        CHECK(labels[L"C:\\y"] == L"b" && r.entries[0].isDir() && r.entries[0].place == Entry::Own && ListPlaces({}, labels).entries.empty());
        wchar_t win[MAX_PATH] = L"";
        GetWindowsDirectoryW(win, MAX_PATH);
        bool found = false;
        for (auto& d : Drives()) found |= d.path == std::wstring(win, 3) && d.label.rfind(std::wstring(win, 2) + L"  ", 0) == 0;
        CHECK(found);
    }
    {
        // This computer itself. Whether it shares anything, or lets us ask, depends on the machine.
        auto all = ListDirectory(L"\\\\127.0.0.1", {true, false}), seen = ListDirectory(L"\\\\127.0.0.1", {false, false});
        CHECK(all.error == seen.error && all.entries.size() >= seen.entries.size());
        for (auto& e : all.entries) CHECK(e.isDir() && e.place == Entry::Share && !e.name.empty());
        for (auto& e : seen.entries) CHECK(!e.isHidden() && e.name.back() != L'$');
        CHECK(NeedsSignIn(ERROR_ACCESS_DENIED) && NeedsSignIn(ERROR_LOGON_FAILURE) && !NeedsSignIn(0) && !NeedsSignIn(ERROR_BAD_NETPATH));
    }
    CHECK(FormatSize(1023) == L"1023 B");
    CHECK(FormatSize(1536 * 1024) == L"1.5 MB");

    {
        std::vector<std::wstring> in{L"C:\\a\\x.txt", L"C:\\A", L"C:\\ab\\y", L"C:\\a\\b\\c", L"c:\\AB\\Y", L"C:\\z"};
        CHECK(WithoutNested(in) == (std::vector<std::wstring>{L"C:\\A", L"C:\\ab\\y", L"C:\\z"}));
        CHECK(WithoutNested({}).empty() && WithoutNested({L"C:\\", L"C:\\q"}).size() == 1);
        CHECK(WithoutNested({L"\\\\srv\\share\\d\\f", L"\\\\SRV\\share\\D"}).size() == 1);
        PathSet set;
        set.Add(L"C:\\한글\\Dir");
        CHECK(set.Has(L"c:\\한글\\DIR") && !set.HasAbove(L"C:\\한글\\dir") && set.HasAbove(L"C:\\한글\\dir\\a\\b") && !set.HasAbove(L"C:\\한글\\dir2"));
    }
    std::vector<std::wstring> v;
    for (auto p : {L"C:\\a", L"C:\\b", L"c:\\A", L"C:\\c", L"C:\\d"}) PushRecent(v, p, 3);
    CHECK((v == std::vector<std::wstring>{L"C:\\d", L"C:\\c", L"c:\\A"}));
    PushRecent(v, v[2], 3);  // an element of the list itself
    CHECK(v.size() == 3 && v[0] == L"c:\\A" && v[1] == L"C:\\d");
    PushRecent(v, L"", 3);
    CHECK(v.size() == 3 && v[0] == L"c:\\A");

    // A real folder, with Korean names and a path over 260 characters
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    std::wstring root = NormalizePath(tmp) + L"\\hdir_test_" + std::to_wstring(GetCurrentProcessId());
    CHECK(CreateDirectoryW(root.c_str(), nullptr));
    Touch(root + L"\\file10.txt", 1);
    Touch(root + L"\\File2.txt", 5);
    Touch(root + L"\\한글 파일.hwp", 3);
    Touch(root + L"\\hidden.txt", 0);
    SetFileAttributesW((root + L"\\hidden.txt").c_str(), FILE_ATTRIBUTE_HIDDEN);
    CreateDirectoryW((root + L"\\zdir").c_str(), nullptr);

    auto r = ListDirectory(root, {});
    CHECK(r.error == 0 && r.entries.size() == 4);
    SortEntries(r.entries, {});
    CHECK(r.entries[0].name == L"zdir");
    CHECK(r.entries[0].ctime.dwHighDateTime && CompareFileTime(&r.entries[1].ctime, &r.entries[1].mtime) <= 0);  // when it was made, from the listing
    CHECK(r.entries[1].name == L"File2.txt" && r.entries[2].name == L"file10.txt");
    CHECK(r.entries[3].name == L"한글 파일.hwp");
    SortEntries(r.entries, {SortBy::Size, true});
    CHECK(r.entries[0].isDir() && r.entries[1].size == 5 && r.entries[3].size == 1);
    CHECK(ListDirectory(root, {true, false}).entries.size() == 5);
    CHECK(ListDirectory(root, {false, true}).entries.size() == 1);
    CHECK(ListDirectory(root + L"\\none", {}).error != 0);
    std::atomic<bool> stop{true};
    CHECK(ListDirectory(root, {}, &stop).error == ERROR_CANCELLED);

    std::vector<std::wstring> made;
    std::wstring deep = root;
    for (int i = 0; i < 8; ++i) {
        deep += L"\\" + std::wstring(50, (wchar_t)(L'a' + i));
        CHECK(CreateDirectoryW(ToApiPath(deep).c_str(), nullptr));
        made.push_back(deep);
    }
    Touch(deep + L"\\x.txt", 1);
    CHECK(deep.size() > 400 && ListDirectory(deep, {}).entries.size() == 1);

    // Settings
    std::wstring ini = root + L"\\s.ini";
    Settings s;
    s.Set("path", L"C:\\한글=폴더");
    s.SetInt("n", -7);
    CHECK(s.Save(ini) && s.Save(ini));
    Settings t;
    CHECK(t.Load(ini) && t.Get("path") == L"C:\\한글=폴더" && t.GetInt("n", 0) == -7);
    CHECK(t.GetInt("missing", 3) == 3 && t.GetInt("path", 4) == 4);

    // Cleanup: only the items created above
    DeleteFileW(ToApiPath(deep + L"\\x.txt").c_str());
    for (auto it = made.rbegin(); it != made.rend(); ++it) RemoveDirectoryW(ToApiPath(*it).c_str());
    for (auto n : {L"file10.txt", L"File2.txt", L"한글 파일.hwp", L"hidden.txt", L"s.ini"})
        DeleteFileW((root + L"\\" + n).c_str());
    RemoveDirectoryW((root + L"\\zdir").c_str());
    CHECK(RemoveDirectoryW(root.c_str()));

    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
