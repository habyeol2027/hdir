#include <windows.h>

#include <cstdio>

#include "core/columns.h"
#include "core/dir_listing.h"
#include "core/path_util.h"
#include "core/settings.h"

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
    auto is = [](W w, int name, int size, int date, int in) { return w.Name(in) == name && w.size == size && w.date == date; };
    W c;
    CHECK(is(c.Fit(600), 400, 76, 124, 600) && is(c.Fit(381), 181, 76, 124, 381) && is(c.Fit(380), 304, 76, 0, 380) && is(c.Fit(250), 250, 0, 0, 250));
    CHECK(is(W{100, 300}.Fit(400), 120, 100, 180, 400) && is(W{900, 900}.Fit(400), 120, 240, 40, 400));  // the name stays readable
    CHECK(is(W{76, 124, 200}.Fit(600), 200, 76, 124, 600) && is(W{76, 124, 200}.Fit(400), 120, 76, 124, 400));  // the space goes first
    CHECK(is(W{76, 124, -100}.Fit(600), 500, 76, 124, 600) && is(W{76, 124, -100}.Fit(300), 224, 76, 0, 300));
    // Only the column before the line changes.
    CHECK(is(c.Drag(W::NameEnd, -50, 600), 350, 76, 124, 600) && is(c.Drag(W::NameEnd, 50, 600), 450, 76, 124, 600));
    CHECK(is(c.Drag(W::SizeEnd, -20, 600), 400, 56, 124, 600) && is(c.Drag(W::SizeEnd, 50, 600), 400, 126, 124, 600));
    CHECK(is(c.Drag(W::DateEnd, -20, 600), 400, 76, 104, 600) && is(c.Drag(W::DateEnd, 20, 600), 400, 76, 124, 600));  // at the edge
    CHECK(is(W{76, 124, 50}.Drag(W::DateEnd, 90, 600), 350, 76, 174, 600));
    CHECK(is(c.Drag(W::NameEnd, -5000, 600), 120, 76, 124, 600) && is(c.Drag(W::NameEnd, 5000, 600), 560, 76, 124, 600));
    CHECK(is(c.Drag(W::SizeEnd, -5000, 600), 400, 40, 124, 600) && is(c.Drag(W::SizeEnd, 5000, 600), 400, 160, 124, 600));
    CHECK(c.Drag(W::NameEnd, -10, 300).date == 124 && is(W{900, 900}.Drag(W::NameEnd, 0, 400), -1400, 900, 900, 400));
    for (int w = 251; w < 900; w += 7)
        for (int space : {-150, 0, 90})
            for (int dx = -900; dx < 900; dx += 13)
                for (auto line : {W::NameEnd, W::SizeEnd, W::DateEnd}) {
                    W a = W{76, 124, space}.Fit(w), d = a.Drag(line, dx, w).Fit(w);
                    bool ok = (line == W::NameEnd || d.Name(w) == a.Name(w)) && (line == W::SizeEnd || d.size == a.size) &&
                              (line == W::DateEnd || d.date == a.date) && d.Name(w) >= W::kMinName && d.Name(w) <= w - W::kMin;
                    if (!ok) { CHECK(!"another column changed, or the name is out of bounds"); return; }
                }
}

int wmain() {
    TestColumns();
    // Paths
    CHECK(NormalizePath(L"c:") == L"C:\\");
    CHECK(NormalizePath(L" \"c:/ws/cpp/\" ") == L"C:\\ws\\cpp");
    CHECK(NormalizePath(L"..\\b", L"C:\\x\\a") == L"C:\\x\\b");
    CHECK(NormalizePath(L"\\top", L"C:\\x\\a") == L"C:\\top");
    CHECK(NormalizePath(L"", L"C:\\x") == L"C:\\x");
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
