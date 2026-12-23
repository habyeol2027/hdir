// The list of all files: reading, finding, following changes and keeping it in a file. On real files in a new folder under %TEMP%.
//   hdir_test_index --measure C:\   reads a whole drive instead, and tells the time and the memory it took
#include <windows.h>
#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
#include <string>
#include <tuple>

#include "core/path_util.h"
#include "core/pc_index.h"

using namespace core;
namespace fs = std::filesystem;
using std::wstring;
static int fails = 0, checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++fails; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static wstring base, root;
static wstring P(const wstring& s) { return root + L"\\" + s; }
static void Wipe(const wstring& d) {  // not remove_all, which does not end with half a pair in a name; never follows links
    WIN32_FIND_DATAW f;
    HANDLE h = FindFirstFileW(ToApiPath(d + L"\\*").c_str(), &f);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(f.cFileName, L".") || !wcscmp(f.cFileName, L"..")) continue;
            wstring p = d + L"\\" + f.cFileName;
            if (!(f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW(ToApiPath(p).c_str());
            else if (f.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) RemoveDirectoryW(ToApiPath(p).c_str());
            else Wipe(p);
        } while (FindNextFileW(h, &f));
        FindClose(h);
    }
    RemoveDirectoryW(ToApiPath(d).c_str());
}
static void Put(const wstring& p, size_t size = 1) {
    fs::create_directories(fs::path(ToApiPath(p)).parent_path());
    HANDLE h = CreateFileW(ToApiPath(p).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    std::string s(size, 'x');
    DWORD n;
    WriteFile(h, s.data(), (DWORD)size, &n, nullptr);
    CloseHandle(h);
}
static std::set<wstring> Found(const FileIndex& x, const wchar_t* name, FileKind k = FileKind::All) {
    std::vector<uint32_t> ids;
    std::atomic<bool> no{false};
    unsigned long long total = 0;
    x.Find(NameFilter(name), k, no, 1000000, ids, total);
    CHECK(total == ids.size());
    std::set<wstring> s;
    for (uint32_t id : ids) s.insert(x.Path(id).substr(x.root().size() + 1));
    return s;
}
using Set = std::set<wstring>;
static std::vector<uint32_t> Refresh(FileIndex& x, std::vector<wstring> dirs) {
    std::atomic<bool> no{false};
    std::vector<uint32_t> changed;
    x.Refresh(dirs, no, changed);
    return changed;
}
// The same as a list that is made anew.
static bool Right(const FileIndex& x) {
    FileIndex y(root);
    IndexProgress p;
    y.Build(p, 2);
    return Found(x, L"", FileKind::All) == Found(y, L"", FileKind::All) && x.Count() == y.Count();
}

static void TestIndex() {
    Put(P(L"Report 2026.xlsx"), 1234);
    Put(P(L"docs\\보고서 양식.hwp"));
    Put(P(L"docs\\deep\\er\\보고서.xlsx"));
    Put(P(L"docs\\deep\\ÄRGER.txt"));
    Put(P(L"pics\\a.JPG"));
    Put(P(L"pics\\film.mp4"));
    Put(P(L"pics\\.txt"));
    Put(P(L"pics\\\U0001F600 smile.png"));
    const wchar_t half[] = {L'h', 0xD83D, L'x', 0};  // half of a pair, which Windows allows
    Put(P(L"pics\\" + wstring(half)));
    wstring deep = L"long";
    for (int i = 0; i < 8; ++i) deep += L"\\" + wstring(60, L'n');
    Put(P(deep + L"\\bottom.txt"));

    FileIndex x(root);
    IndexProgress p;
    CHECK(x.Build(p, 4) && p.items == x.Count());
    CHECK(Found(x, L"report") == Set{L"Report 2026.xlsx"});
    CHECK((Found(x, L"보고서") == Set{L"docs\\보고서 양식.hwp", L"docs\\deep\\er\\보고서.xlsx"}));
    CHECK((Found(x, L"ㅂㄱㅅ .xlsx") == Set{L"docs\\deep\\er\\보고서.xlsx"}));
    CHECK((Found(x, L"*.xlsx") == Set{L"Report 2026.xlsx", L"docs\\deep\\er\\보고서.xlsx"}));
    CHECK(Found(x, L"ärger") == Set{L"docs\\deep\\ÄRGER.txt"});
    CHECK((Found(x, L"", FileKind::Folders).size() == 13));
    CHECK((Found(x, L"", FileKind::Documents) == Set{L"Report 2026.xlsx", L"docs\\보고서 양식.hwp", L"docs\\deep\\er\\보고서.xlsx", L"docs\\deep\\ÄRGER.txt", deep + L"\\bottom.txt"}));
    CHECK((Found(x, L"", FileKind::Pictures) == Set{L"pics\\a.JPG", L"pics\\\U0001F600 smile.png"}));
    CHECK(Found(x, L"", FileKind::Videos) == Set{L"pics\\film.mp4"});
    CHECK(Found(x, L"smile") == Set{L"pics\\\U0001F600 smile.png"} && Found(x, half) == Set{L"pics\\" + wstring(half)});
    CHECK(Found(x, L"bottom") == Set{deep + L"\\bottom.txt"} && Found(x, L"nothing like it").empty());

    std::vector<uint32_t> ids;
    std::atomic<bool> no{false};
    unsigned long long total = 0;
    x.Find(NameFilter(L"report"), FileKind::All, no, 10, ids, total);
    Entry e = x.Get(ids[0]);
    WIN32_FILE_ATTRIBUTE_DATA d;
    GetFileAttributesExW(P(L"Report 2026.xlsx").c_str(), GetFileExInfoStandard, &d);
    auto ticks = [](FILETIME f) { return (unsigned long long)f.dwHighDateTime << 32 | f.dwLowDateTime; };
    CHECK(e.name == L"Report 2026.xlsx" && e.size == 1234 && !e.isDir() && ticks(d.ftLastWriteTime) - ticks(e.mtime) < 10000000 &&
          ticks(d.ftCreationTime) - ticks(e.ctime) < 10000000);
    CHECK(x.Dir(ids[0]) == root);
    bool gone = true;
    CHECK(!x.Freshen(ids[0], gone) && !gone);
    Put(P(L"Report 2026.xlsx"), 99);
    CHECK(x.Freshen(ids[0], gone) && !gone && x.Get(ids[0]).size == 99);

    // Only so many, but all of them counted.
    ids.clear();
    total = 0;
    x.Find(NameFilter(L""), FileKind::Documents, no, 2, ids, total);
    CHECK(ids.size() == 2 && total == 5);

    // Changes.
    CHECK(Refresh(x, {root, P(L"docs")}).empty());
    Put(P(L"docs\\new.txt"));
    fs::remove(P(L"pics\\film.mp4"));
    auto changed = Refresh(x, {P(L"docs"), P(L"PICS")});  // in any case
    CHECK(changed.size() == 2 && Right(x));
    CHECK(Found(x, L"new.txt").size() == 1 && Found(x, L"film").empty());
    CHECK(x.Matches(changed[0], NameFilter(L""), FileKind::All));
    // A folder with all that is in it: renamed, moved in, deleted.
    fs::rename(P(L"docs"), P(L"papers"));
    Refresh(x, {root});
    CHECK(Right(x) && Found(x, L"보고서.xlsx") == Set{L"papers\\deep\\er\\보고서.xlsx"});
    Put(P(L"n1\\n2\\n3\\f.txt"));
    Refresh(x, {P(L"n1\\n2\\n3")});  // the folders above are not known either
    CHECK(Right(x) && Found(x, L"f.txt") == Set{L"n1\\n2\\n3\\f.txt"});
    Refresh(x, {P(L"n1"), P(L"n1\\n2"), P(L"n1\\n2\\n3"), root});
    CHECK(Right(x));
    fs::remove_all(P(L"papers"));
    fs::remove_all(P(L"n1"));
    Put(P(L"n1"));  // now a file
    Refresh(x, {P(L"papers\\deep"), root});
    CHECK(Right(x) && Found(x, L"n1", FileKind::Folders).empty() && Found(x, L"n1") == Set{L"n1"});
    for (int i = 0; i < 1500; ++i) fs::create_directory(P(L"many" + std::to_wstring(i)));  // the table of the folders grows
    Refresh(x, {root});
    Put(P(L"many1234\\inside.txt"));
    Refresh(x, {P(L"many1234")});
    CHECK(Right(x) && Found(x, L"inside") == Set{L"many1234\\inside.txt"});

    // A link is there, but what it leads to is not read twice.
    if (CreateSymbolicLinkW(P(L"link").c_str(), P(L"pics").c_str(), SYMBOLIC_LINK_FLAG_DIRECTORY | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)) {
        Refresh(x, {root, P(L"link")});
        CHECK(Right(x) && Found(x, L"link") == Set{L"link"} && Found(x, L"smile").size() == 1);
    }

    // The file.
    wstring file = base + L"\\one.idx";
    unsigned long long stamp = 0;
    CHECK(!FileIndex::Load(file, root, stamp));
    CHECK(x.Save(file, 77));
    auto y = FileIndex::Load(file, root, stamp);
    auto created = [&](const FileIndex& of) {  // by the name, as saving gives the items new numbers
        std::vector<uint32_t> at;
        unsigned long long n = 0;
        of.Find(NameFilter(L"report 2026"), FileKind::All, no, 10, at, n);
        return at.size() == 1 ? ticks(of.Get(at[0]).ctime) : 0;
    };
    CHECK(y && created(x) && created(*y) == created(x));
    CHECK(y && stamp == 77 && y->Count() == x.Count() && Found(*y, L"") == Found(x, L"") && Right(*y));
    Put(P(L"after.txt"));
    Refresh(*y, {root});
    CHECK(Right(*y) && Found(*y, L"after").size() == 1);
    // Damaged at any place: not taken, and no crash.
    std::ifstream in(fs::path(file), std::ios::binary);
    std::string all((std::istreambuf_iterator<char>(in)), {});
    in.close();
    for (size_t at = 0; at < all.size(); at += all.size() / 97 + 1) {
        std::string bad = all;
        bad[at] ^= 0x55;
        std::ofstream(fs::path(file), std::ios::binary) << bad;
        auto z = FileIndex::Load(file, root, stamp);
        CHECK(!z || (at >= 16 && at < 24) || (at >= 28 && at < 32));  // the stamp and the unused field have no check
    }
    std::ofstream(fs::path(file), std::ios::binary) << all.substr(0, all.size() / 2);
    CHECK(!FileIndex::Load(file, root, stamp));

    FileIndex none(base + L"\\not there");
    IndexProgress q;
    CHECK(!none.Build(q, 2));
    IndexProgress c;
    c.cancel = true;
    FileIndex cut(root);
    CHECK(!cut.Build(c, 2));
}

static bool Until(const std::function<bool()>& f, int ms = 15000) {
    for (ULONGLONG end = GetTickCount64() + ms; GetTickCount64() < end; Sleep(20)) if (f()) return true;
    return f();
}

static void TestService(bool watch) {
    Wipe(root);
    fs::create_directories(root);
    for (int i = 0; i < 50; ++i) Put(P(L"d" + std::to_wstring(i % 7) + L"\\file " + std::to_wstring(i) + L".txt"), 10 + i);
    const wstring folder = base + L"\\index";
    bool present = true;
    auto drives = [&](bool) {
        PcDrive d;
        d.root = root;
        d.serial = 1;
        d.watch = watch;
        return present ? std::vector<PcDrive>{d} : std::vector<PcDrive>{};
    };
    auto count = [](PcIndex& x) { return x.Result()->total; };
    auto ready = [](PcIndex& x) { return Until([&] { return x.State().phase == PcState::Ready; }); };
    PcQuery q;
    q.name = L"file";
    {
        PcIndex x(folder, drives);
        CHECK(x.Stored() == 0 && x.Clear());  // before the first use
        std::atomic<int> told{0};
        x.Open(false, [&](bool r) { told += r; });
        unsigned run = x.Ask(q);
        CHECK(Until([&] { return count(x) == 50; }) && x.Result()->run == run && told > 0);
        CHECK(ready(x) && x.State().items == 57 && x.State().memory > 0);
        CHECK(x.Result()->Get(0).name == L"file 0.txt" && x.Result()->Get(2).name == L"file 2.txt" && x.Result()->Get(10).name == L"file 10.txt");
        CHECK(Until([&] { return x.Stored() > 0; }));

        q.sort = PcSort::Size;
        q.desc = true;
        run = x.Ask(q);
        CHECK(Until([&] { return x.Result()->run == run; }) && x.Result()->Get(0).size == 59 && x.Result()->Get(49).size == 10);
        q.sort = PcSort::Folder;
        q.desc = false;
        run = x.Ask(q);
        CHECK(Until([&] { return x.Result()->run == run; }) && x.Result()->Dir(0) == P(L"d0") && x.Result()->Dir(49) == P(L"d6"));
        CHECK(x.Result()->Get(0).name == L"file 0.txt" && x.Result()->Get(1).name == L"file 7.txt");
        q.sort = PcSort::Name;

        // As it happens, or when it is told.
        Put(P(L"d1\\sub\\file new.txt"));
        fs::remove(P(L"d2\\file 2.txt"));
        fs::remove(P(L"d3\\file 3.txt"));
        if (!watch) x.Changed({P(L"d1"), P(L"d2"), P(L"d3")});
        CHECK(Until([&] { return count(x) == 49; }, 5000));

        // A size that changed is seen once the row is looked at; one that is gone goes away.
        q.name = L"file?4.txt";
        run = x.Ask(q);
        CHECK(Until([&] { return x.Result()->run == run; }) && count(x) == 1);
        Put(P(L"d4\\file 4.txt"), 5000);
        x.Freshen(x.Result(), {0, 99});
        CHECK(Until([&] { return x.Result()->Get(0).size == 5000; }, 3000));
        fs::remove(P(L"d4\\file 4.txt"));
        x.Freshen(x.Result(), {0});
        CHECK(Until([&] { return count(x) == 0; }, 5000));

        CHECK(!x.Clear());  // still open
        x.Close();
        CHECK(Until([&] { return x.State().memory == 0; }, 5000));

        // Changes while the window is closed.
        Put(P(L"d5\\file later.txt"));
        Sleep(300);
        x.Open(false, nullptr);
        q.name = L"file";
        x.Ask(q);
        CHECK(Until([&] { return count(x) == 49; }) && ready(x));
        present = false;  // the drive is pulled out, and comes back
        CHECK(Until([&] { return count(x) == 0 && x.Result()->drives.empty(); }));
        present = true;
        CHECK(Until([&] { return count(x) == 49; }) && ready(x));
        Put(P(L"file again.txt"));
        x.Again();
        CHECK(Until([&] { return count(x) == 50; }) && ready(x));
    }
    fs::remove(P(L"file again.txt"));
    Put(P(L"file between.txt"));
    Put(P(L"file between 2.txt"));
    {
        PcIndex x(folder, drives);  // the program starts again
        x.Open(false, nullptr);
        x.Ask(q);
        CHECK(Until([&] { return count(x) >= 49; }));  // at once, from the file
        CHECK(Until([&] { return count(x) == 51; }) && ready(x));  // and then what happened in the meantime
        x.Close();
        CHECK(Until([&] { return x.State().memory == 0; }, 5000));
        CHECK(x.Clear() && x.Stored() == 0);
        x.Open(false, nullptr);
        x.Ask(q);
        CHECK(Until([&] { return count(x) == 51; }) && ready(x));
        // More at once than is remembered: it is read again after a while.
        if (watch) {
            ULONGLONG t = GetTickCount64();
            for (int i = 0; i < 4500; ++i) Put(P(L"flood\\" + std::to_wstring(i) + L"\\file x.txt"));
            CHECK(Until([&] { return count(x) == 4551; }, 40000));
            printf("flood: %.1f s, %llu found\n", (double)(GetTickCount64() - t) / 1000, count(x));
        }
    }
    // Of more than are shown it is the first ones in the order that is wanted; without a name it is everything.
    for (size_t most : {5, 20}) {
        PcIndex all(folder, drives), few(folder, drives, most);
        for (PcIndex* x : {&all, &few}) {
            x->Open(false, nullptr);
            x->Ask({});
            CHECK(Until([&] { return x->State().phase == PcState::Ready && count(*x) > 50 && count(*x) == x->State().items; }));
        }
        for (PcSort sort : {PcSort::Name, PcSort::Folder, PcSort::Size, PcSort::Date, PcSort::Created})
            for (bool desc : {false, true}) {
                PcQuery w;
                w.sort = sort;
                w.desc = desc;
                unsigned a = all.Ask(w), b = few.Ask(w);
                CHECK(Until([&] { return all.Result()->run == a && few.Result()->run == b; }));
                auto r = all.Result(), s = few.Result();
                CHECK(s->hits.size() == most && s->total == r->total && r->hits.size() == r->total);
                bool same = true;
                // Not the paths: which of two with the same name and value comes first is open.
                auto value = [&](const PcResult& x, size_t i) {
                    Entry e = x.Get(i);
                    FILETIME f = sort == PcSort::Date ? e.mtime : sort == PcSort::Created ? e.ctime : FILETIME{};
                    return std::tuple(e.name, sort == PcSort::Folder ? x.Dir(i) : L"", sort == PcSort::Size && !e.isDir() ? e.size : 0, f.dwHighDateTime, f.dwLowDateTime);
                };
                for (size_t i = 0; i < most; ++i) same = same && value(*r, i) == value(*s, i);
                CHECK(same);
            }
    }

    // Ended while it reads, and without having been opened.
    for (int i = 0; i < 5; ++i) { PcIndex x(folder, drives); x.Open(false, nullptr); x.Ask(q); Sleep(i * 3); }
    { PcIndex x(folder, drives); }
}

static int Measure(const wstring& drive) {
    auto memory = [] {
        PROCESS_MEMORY_COUNTERS_EX m{};
        m.cb = sizeof m;
        GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&m, sizeof m);
        return std::pair<double, double>(m.PrivateUsage / 1048576.0, m.PeakPagefileUsage / 1048576.0);
    };
    auto since = [](ULONGLONG t) { return (double)(GetTickCount64() - t) / 1000; };
    printf("before: %.1f MB\n", memory().first);
    ULONGLONG t = GetTickCount64();
    auto x = std::make_shared<FileIndex>(drive);
    IndexProgress p;
    bool ok = x->Build(p, 4);
    printf("read: %s, %zu items in %.1f s, list %.1f MB, process %.1f MB (peak %.1f)\n", ok ? "ok" : "failed", x->Count(), since(t), x->Memory() / 1048576.0, memory().first, memory().second);
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    wstring file = wstring(temp) + L"hdir-measure.idx";
    t = GetTickCount64();
    x->Save(file, 1);
    printf("saved: %.2f s, %.1f MB\n", since(t), fs::file_size(file) / 1048576.0);
    x = nullptr;
    printf("let go: process %.1f MB\n", memory().first);
    unsigned long long stamp;
    t = GetTickCount64();
    x = FileIndex::Load(file, drive, stamp);
    printf("loaded: %.2f s\n", since(t));
    fs::remove(file);
    for (auto* q : {L"e", L"report", L"*.dll", L"ㅂㄱㅅ", L"no such name at all"}) {
        std::vector<uint32_t> ids;
        std::atomic<bool> no{false};
        unsigned long long total = 0;
        LARGE_INTEGER f, a, b;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&a);
        x->Find(NameFilter(q), FileKind::All, no, kPcMax, ids, total);
        QueryPerformanceCounter(&b);
        printf("find: %.0f ms, %llu found\n", (b.QuadPart - a.QuadPart) * 1000.0 / f.QuadPart, total);
    }

    // Everything, in every order, from the list that has just been made.
    const wstring folder = wstring(temp) + L"hdir-measure-" + std::to_wstring(GetCurrentProcessId());
    fs::create_directories(folder);
    PcDrive d;
    d.root = drive;
    d.serial = 1;
    wchar_t name[32];
    swprintf(name, 32, L"%c-%08X.idx", drive[0], 1u);
    x->Save(folder + L"\\" + name, 1);
    x = nullptr;
    {
        PcIndex all(folder, [&](bool) { return std::vector<PcDrive>{d}; });
        all.Open(false, nullptr);
        all.Ask({});
        Until([&] { return all.Result()->total > 0; });
        for (int round = 0; round < 2; ++round)
            for (PcSort sort : {PcSort::Name, PcSort::Folder, PcSort::Size, PcSort::Date, PcSort::Created}) {
                PcQuery q;
                q.sort = sort;
                q.desc = sort >= PcSort::Size;
                t = GetTickCount64();
                unsigned run = all.Ask(q);
                Until([&] { return all.Result()->run == run; });
                printf("everything, order %d: %.2f s, %llu found, process %.1f MB (peak %.1f)\n", (int)sort, since(t), all.Result()->total, memory().first, memory().second);
            }
    }
    Wipe(folder);
    return 0;
}

int wmain(int argc, wchar_t** argv) {
    if (argc == 3 && !wcscmp(argv[1], L"--measure")) return Measure(argv[2]);
    // One part only, so that they can run at the same time: list, watched or unwatched.
    const wstring part = argc == 2 ? argv[1] : L"";
    setvbuf(stdout, nullptr, _IONBF, 0);  // what was found is not lost when it hangs
    wchar_t temp[MAX_PATH], full[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    GetLongPathNameW(temp, full, MAX_PATH);
    base = wstring(full) + L"hdir-index-test-" + std::to_wstring(GetCurrentProcessId());
    root = base + L"\\files";
    fs::create_directories(root);
    if (part.empty() || part == L"list") TestIndex();
    if (part.empty() || part == L"watched") TestService(true);
    if (part.empty() || part == L"unwatched") TestService(false);
    // The program answers for real drives as well; nothing is read here.
    auto all = PcDrives(false);
    CHECK(!all.empty() && all[0].root.size() == 3 && std::none_of(all.begin(), all.end(), [](auto& d) { return d.network; }));
    for (auto& d : all) printf("drive %ls watch %d\n", d.root.c_str(), d.watch);
    Wipe(base);
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
