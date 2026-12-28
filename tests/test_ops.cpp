// Runs every file operation on real files in a new folder under %TEMP%, which it removes at the end.
#include <windows.h>
#include <objbase.h>

#include <cstdio>
#include <string>
#include <thread>

#include "core/file_ops.h"
#include "core/path_util.h"

using namespace core;
using std::wstring;
static int fails = 0, checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++fails; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

extern bool testForceCrossVolume;
extern unsigned long long testFreeSpace;
static wstring root;
static wstring P(const wchar_t* s) { return root + L"\\" + s; }
static bool Has(const wstring& p) { return Stat(p).exists(); }
static void Put(const wstring& p, const std::string& text) {
    SetFileAttributesW(ToApiPath(p).c_str(), FILE_ATTRIBUTE_NORMAL);
    HANDLE h = CreateFileW(ToApiPath(p).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD n = 0;
    WriteFile(h, text.data(), (DWORD)text.size(), &n, nullptr);
    CloseHandle(h);
}
static std::string Get(const wstring& p) {
    HANDLE h = CreateFileW(ToApiPath(p).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return "<none>";
    char b[256];
    DWORD n = 0;
    ReadFile(h, b, sizeof b, &n, nullptr);
    CloseHandle(h);
    return std::string(b, n);
}
static void Dir(const wstring& p) { CreateDirectoryW(ToApiPath(p).c_str(), nullptr); }
static int Count(const wstring& d) {
    WIN32_FIND_DATAW f;
    int n = 0;
    HANDLE h = FindFirstFileW(ToApiPath(d + L"\\*").c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return -1;
    do ++n; while (FindNextFileW(h, &f));
    FindClose(h);
    return n - 2;
}
static void Wipe(const wstring& d) {  // never follows links
    WIN32_FIND_DATAW f;
    HANDLE h = FindFirstFileW(ToApiPath(d + L"\\*").c_str(), &f);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(f.cFileName, L".") || !wcscmp(f.cFileName, L"..")) continue;
            wstring p = d + L"\\" + f.cFileName;
            SetFileAttributesW(ToApiPath(p).c_str(), FILE_ATTRIBUTE_NORMAL);
            if (!(f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW(ToApiPath(p).c_str());
            else if (f.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) RemoveDirectoryW(ToApiPath(p).c_str());
            else Wipe(p);
        } while (FindNextFileW(h, &f));
        FindClose(h);
    }
    RemoveDirectoryW(ToApiPath(d).c_str());
}

// Undoing a copy sends files to the real Recycle Bin. Remove only those that came from a test folder.
static wstring binDir;
static int CleanBin() {
    WIN32_FIND_DATAW f;
    int left = 0;
    HANDLE h = FindFirstFileW((binDir + L"\\$I*").c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        wstring info = binDir + L"\\" + f.cFileName, data = info;
        data[binDir.size() + 2] = L'R';
        HANDLE i = CreateFileW(info.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (i == INVALID_HANDLE_VALUE) continue;
        wchar_t b[1024] = {};
        DWORD n = 0;
        ReadFile(i, b, sizeof b - 2, &n, nullptr);
        CloseHandle(i);
        // Version 2 record: 28 bytes of header, then the original path.
        if (n < 30 || !wcsstr(b + 14, L"\\hdir_ops_")) continue;
        SetFileAttributesW(data.c_str(), FILE_ATTRIBUTE_NORMAL);
        if (!DeleteFileW(data.c_str())) Wipe(data);
        DeleteFileW(info.c_str());
        left += Has(data) || Has(info);
    } while (FindNextFileW(h, &f));
    FindClose(h);
    return left;
}

static int conflicts, errors;
static Hooks Answering(Choice c, bool all = false, Choice onError = Choice::Skip) {
    conflicts = errors = 0;
    Hooks h;
    h.conflict = [=](const Conflict&) { ++conflicts; return Answer{c, all}; };
    h.error = [=](const wstring&, DWORD) { ++errors; return Answer{onError, false}; };
    return h;
}
static OpResult Undone(const UndoRecord& r, Hooks h) { Progress p; return Undo(r, h, p); }

static void MakeTree(const wstring& t) {
    Dir(t);
    Put(t + L"\\a.txt", "aaa");
    Dir(t + L"\\하위 폴더");
    Put(t + L"\\하위 폴더\\한글.txt", "한글");
    Dir(t + L"\\empty");
    Put(t + L"\\ro.txt", "ro");
    SetFileAttributesW((t + L"\\ro.txt").c_str(), FILE_ATTRIBUTE_READONLY);
}
static bool TreeOk(const wstring& t) {
    return Count(t) == 4 && Get(t + L"\\a.txt") == "aaa" && Get(t + L"\\하위 폴더\\한글.txt") == "한글" &&
           Stat(t + L"\\empty").isDir() && (Stat(t + L"\\ro.txt").attr & FILE_ATTRIBUTE_READONLY);
}
static bool NoTemps(const wstring& d) {
    WIN32_FIND_DATAW f;
    HANDLE h = FindFirstFileW((d + L"\\~hdir*").c_str(), &f);
    if (h != INVALID_HANDLE_VALUE) FindClose(h);
    return h == INVALID_HANDLE_VALUE;
}

static void TestCopy() {
    Hooks h = Answering(Choice::Skip);
    MakeTree(P(L"t"));
    Progress p;
    auto r = CopyItems({P(L"t")}, P(L"new\\out"), h, p);
    CHECK(TreeOk(P(L"new\\out\\t")) && TreeOk(P(L"t")));
    CHECK(r.done == 3 && r.skipped == 0 && p.items == p.totalItems && p.bytes == p.totalBytes);
    CHECK(Stat(P(L"t\\a.txt")).mtime.dwLowDateTime == Stat(P(L"new\\out\\t\\a.txt")).mtime.dwLowDateTime);
    auto u = Undone(r.undo, h);
    CHECK(u.skipped == 0 && !Has(P(L"new")) && TreeOk(P(L"t")));

    // Conflicts
    Dir(P(L"d"));
    Put(P(L"f.txt"), "new");
    Put(P(L"d\\f.txt"), "old");
    SetFileAttributesW(P(L"d\\f.txt").c_str(), FILE_ATTRIBUTE_READONLY);
    { Hooks s = Answering(Choice::Skip); Progress q; r = CopyItems({P(L"f.txt")}, P(L"d"), s, q); }
    CHECK(conflicts == 1 && r.skipped == 1 && Get(P(L"d\\f.txt")) == "old" && r.undo.steps.empty());
    { Hooks s = Answering(Choice::KeepBoth); Progress q; r = CopyItems({P(L"f.txt")}, P(L"d"), s, q); }
    CHECK(Get(P(L"d\\f.txt")) == "old" && Get(P(L"d\\f (2).txt")) == "new");
    { Hooks s = Answering(Choice::Overwrite); Progress q; r = CopyItems({P(L"f.txt")}, P(L"d"), s, q); }
    CHECK(r.overwritten == 1 && Get(P(L"d\\f.txt")) == "new" && r.undo.steps.empty() && NoTemps(P(L"d")));
    { Hooks s = Answering(Choice::Cancel); Progress q; r = CopyItems({P(L"f.txt"), P(L"t")}, P(L"d"), s, q); }
    CHECK(r.cancelled && !Has(P(L"d\\t")));

    // Into the same folder, and into itself
    { Progress q; r = CopyItems({P(L"f.txt"), P(L"t")}, root, h, q); }
    CHECK(Get(P(L"f (2).txt")) == "new" && TreeOk(P(L"t (2)")));
    CHECK(Undone(r.undo, h).skipped == 0 && !Has(P(L"f (2).txt")) && !Has(P(L"t (2)")));
    { Progress q; r = CopyItems({P(L"t")}, P(L"t\\empty\\x"), h, q); }
    CHECK(r.done == 0 && !r.note.empty() && TreeOk(P(L"t")) && Count(P(L"t\\empty")) == 0);

    // Merge: only new files are recorded, existing ones are asked about
    MakeTree(P(L"d\\t"));
    Put(P(L"d\\t\\a.txt"), "keep");
    Put(P(L"d\\t\\mine.txt"), "mine");
    Put(P(L"t\\extra.txt"), "extra");
    { Hooks s = Answering(Choice::Skip, true); Progress q; r = CopyItems({P(L"t")}, P(L"d"), s, q); }
    CHECK(conflicts == 1 && Get(P(L"d\\t\\a.txt")) == "keep" && Get(P(L"d\\t\\extra.txt")) == "extra");
    CHECK(Undone(r.undo, h).skipped == 0 && !Has(P(L"d\\t\\extra.txt")) && Get(P(L"d\\t\\mine.txt")) == "mine");
    DeleteFileW(P(L"t\\extra.txt").c_str());

    // A failed overwrite leaves the old file alone
    Put(P(L"d\\busy.txt"), "old");
    Put(P(L"busy.txt"), "new");
    HANDLE lock = CreateFileW(P(L"d\\busy.txt").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    { Hooks s = Answering(Choice::Overwrite); Progress q; r = CopyItems({P(L"busy.txt")}, P(L"d"), s, q); }
    CloseHandle(lock);
    CHECK(errors == 1 && r.skipped == 1 && Get(P(L"d\\busy.txt")) == "old" && NoTemps(P(L"d")));

    // Cancel in the middle of a file
    HANDLE big = CreateFileW(P(L"big.bin").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    std::string mb(1 << 20, 'x');
    DWORD n;
    for (int i = 0; i < 512; ++i) WriteFile(big, mb.data(), (DWORD)mb.size(), &n, nullptr);
    CloseHandle(big);
    for (bool over : {false, true}) {
        if (over) Put(P(L"d\\big.bin"), "old");
        Hooks s = Answering(Choice::Overwrite);
        Progress q;
        std::thread stopper([&] { while (q.bytes == 0) Sleep(0); q.cancel = true; });
        r = CopyItems({P(L"big.bin")}, P(L"d"), s, q);
        stopper.join();
        CHECK(r.cancelled && r.done == 0 && Has(P(L"big.bin")) && NoTemps(P(L"d")));
        CHECK(Get(P(L"d\\big.bin")) == (over ? "old" : "<none>"));
    }
}

static void TestMove(bool cross) {
    testForceCrossVolume = cross;
    Hooks h = Answering(Choice::Skip);
    Dir(P(L"m"));
    MakeTree(P(L"s"));
    Progress p;
    auto r = MoveItems({P(L"s")}, P(L"m"), h, p);
    CHECK(!Has(P(L"s")) && TreeOk(P(L"m\\s")) && r.skipped == 0);
    auto u = Undone(r.undo, h);
    CHECK(u.skipped == 0 && TreeOk(P(L"s")) && Count(P(L"m")) == 0);

    // Merge with one conflict skipped: the skipped file and its folder stay in the source
    MakeTree(P(L"m\\s"));
    Put(P(L"m\\s\\a.txt"), "target");
    Put(P(L"s\\only.txt"), "only");
    { Hooks s = Answering(Choice::Skip, true); Progress q; r = MoveItems({P(L"s")}, P(L"m"), s, q); }
    CHECK(Get(P(L"s\\a.txt")) == "aaa" && Get(P(L"m\\s\\a.txt")) == "target");
    CHECK(Get(P(L"m\\s\\only.txt")) == "only" && !Has(P(L"s\\only.txt")));
    CHECK(Undone(r.undo, h).skipped == 0 && Get(P(L"s\\only.txt")) == "only" && !Has(P(L"m\\s\\only.txt")));

    // Overwrite, onto itself, into itself
    { Hooks s = Answering(Choice::Overwrite, true); Progress q; r = MoveItems({P(L"s\\a.txt")}, P(L"m\\s"), s, q); }
    CHECK(r.overwritten == 1 && Get(P(L"m\\s\\a.txt")) == "aaa" && !Has(P(L"s\\a.txt")) && NoTemps(P(L"m\\s")));
    { Hooks s = Answering(Choice::Overwrite, true); Progress q; r = MoveItems({P(L"s\\only.txt")}, P(L"s"), s, q); }
    CHECK(Get(P(L"s\\only.txt")) == "only" && conflicts == 0);
    { Progress q; r = MoveItems({P(L"s")}, P(L"s\\empty"), h, q); }
    CHECK(r.done == 0 && Has(P(L"s\\only.txt")));

    // The same file through another path must survive an "overwrite"
    if (DefineDosDeviceW(0, L"B:", root.c_str())) {
        { Hooks s = Answering(Choice::Overwrite, true); Progress q; r = MoveItems({P(L"s\\only.txt")}, L"B:\\s", s, q); }
        CHECK(Get(P(L"s\\only.txt")) == "only" && r.skipped == 1);
        { Progress q; r = CopyItems({P(L"s")}, L"B:\\s\\empty", h, q); }
        CHECK(r.done == 0 && Count(P(L"s\\empty")) == 0);
        DefineDosDeviceW(DDD_REMOVE_DEFINITION | DDD_EXACT_MATCH_ON_REMOVE, L"B:", root.c_str());
    }

    // A source in use is not lost
    HANDLE lock = CreateFileW(P(L"s\\only.txt").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    { Hooks s = Answering(Choice::Skip); Progress q; r = MoveItems({P(L"s\\only.txt")}, P(L"m"), s, q); }
    CloseHandle(lock);
    CHECK(errors == 1 && Get(P(L"s\\only.txt")) == "only");

    testForceCrossVolume = false;
    Wipe(P(L"m"));
    Wipe(P(L"s"));
}

static void TestRoom() {
    Dir(P(L"room"));
    Dir(P(L"room\\sub"));
    Put(P(L"room\\a"), std::string(600, 'a'));
    Put(P(L"room\\sub\\b"), std::string(400, 'b'));
    int asked = 0;
    unsigned long long need = 0;
    Choice say = Choice::Cancel;
    Hooks h = Answering(Choice::Overwrite, true);
    h.space = [&](const wstring&, unsigned long long n, unsigned long long f) {
        CHECK(f < n);
        need = n;
        if (++asked > 1) testFreeSpace = 5000;  // the user made room
        return say;
    };
    auto copy = [&](const wchar_t* to, bool move = false) {
        Progress p;
        asked = 0;
        return move ? MoveItems({P(L"room")}, P(to), h, p) : CopyItems({P(L"room")}, P(to), h, p);
    };
    testFreeSpace = 999;
    auto r = copy(L"tight\\deep");
    CHECK(r.cancelled && asked == 1 && need == 1000 && r.undo.steps.empty() && !Has(P(L"tight")));
    say = Choice::Retry;
    r = copy(L"tight");
    CHECK(!r.cancelled && asked == 2 && r.done == 2 && Has(P(L"tight\\room\\sub\\b")));

    // What is there already makes room, but only after the new file is complete
    say = Choice::Cancel;
    testFreeSpace = 600;
    r = copy(L"tight");
    CHECK(!asked && r.overwritten == 2);
    testFreeSpace = 599;
    r = copy(L"tight");
    CHECK(r.cancelled && asked == 1 && need == 600);
    // a copy beside the original replaces nothing
    { Progress p; asked = 0; r = CopyItems({P(L"room")}, root, h, p); }
    CHECK(r.cancelled && need == 1000);

    say = Choice::Skip;
    testFreeSpace = 0;
    r = copy(L"tight");
    CHECK(asked == 1 && !r.cancelled && r.overwritten == 2);
    // A move on the same drive needs no room, one to another drive does
    r = copy(L"tight2", true);
    CHECK(!asked && Has(P(L"tight2\\room\\a")) && !Has(P(L"room")));
    { Progress p; MoveItems({P(L"tight2\\room")}, root, h, p); }
    say = Choice::Cancel;
    testForceCrossVolume = true;
    r = copy(L"tight3", true);
    testForceCrossVolume = false;
    CHECK(r.cancelled && asked == 1 && Has(P(L"room\\a")) && !Has(P(L"tight3")));
    // Without anyone to ask, it goes on
    h.space = nullptr;
    CHECK(copy(L"tight").overwritten == 2);
    testFreeSpace = ~0ull;
    bool any = false;
    h.space = [&](auto&, auto, auto) { return any = true, Choice::Cancel; };
    CHECK(copy(L"tight").overwritten == 2 && !any);
}

static void TestLinks() {
    // Junctions are never followed
    Dir(P(L"outside"));
    Put(P(L"outside\\precious.txt"), "precious");
    Dir(P(L"lk"));
    Put(P(L"lk\\x.txt"), "x");
    _wsystem((L"mklink /J \"" + P(L"lk\\j") + L"\" \"" + P(L"outside") + L"\" >nul").c_str());
    CHECK(Stat(P(L"lk\\j")).link);
    Hooks h = Answering(Choice::Skip);
    Progress p;
    auto r = CopyItems({P(L"lk")}, P(L"d"), h, p);
    CHECK(Get(P(L"d\\lk\\x.txt")) == "x" && !Has(P(L"d\\lk\\j")) && r.skipped == 1);
    Progress q;
    r = DeleteItems({P(L"lk")}, true, h, q);
    CHECK(!Has(P(L"lk")) && Get(P(L"outside\\precious.txt")) == "precious");
}

static void TestDelete() {
    Hooks h = Answering(Choice::Skip);
    MakeTree(P(L"del"));
    Put(P(L"del.txt"), "del");
    Progress p;
    auto r = DeleteItems({P(L"del"), P(L"del.txt")}, false, h, p);
    CHECK(r.done == 2 && r.skipped == 0 && !Has(P(L"del")) && !Has(P(L"del.txt")));
    CHECK(r.undo.steps.size() == 2);
    auto info = r.undo.steps.empty() ? L"" : r.undo.steps[0].b;
    auto u = Undone(r.undo, h);
    CHECK(u.skipped == 0 && TreeOk(P(L"del")) && Get(P(L"del.txt")) == "del");
    binDir = ParentPath(info);
    size_t i = info.rfind(L"\\$R");
    CHECK(i != wstring::npos);
    if (i != wstring::npos) { info[i + 2] = L'I'; CHECK(!Has(info)); }  // no orphan left in the bin

    // Restoring does not replace a newer file of the same name
    Progress q;
    r = DeleteItems({P(L"del.txt")}, false, h, q);
    Put(P(L"del.txt"), "newer");
    Undone(r.undo, h);
    CHECK(Get(P(L"del.txt")) == "newer" && Get(P(L"del (2).txt")) == "del");

    Progress s;
    r = DeleteItems({P(L"del"), P(L"del.txt"), P(L"del (2).txt")}, true, h, s);
    CHECK(r.done == 3 && r.undo.steps.empty() && !Has(P(L"del")));

    // The shell knows no names that end with a dot: the neighbour must not go instead
    Put(P(L"dot"), "neighbour");
    Put(ToApiPath(P(L"dot.")), "dotted");
    Progress t, u2;
    r = DeleteItems({P(L"dot.")}, true, h, t);
    CHECK(r.done == 0 && r.skipped == 1 && !r.note.empty() && Get(P(L"dot")) == "neighbour");
    DeleteFileW(ToApiPath(P(L"dot.")).c_str());
    DeleteFileW(ToApiPath(P(L"dot")).c_str());
    // What cannot be looked at is not "deleted"
    r = DeleteItems({P(L"no<name")}, true, h, u2);
    CHECK(r.done == 0 && r.skipped == 1);
}

static void TestNames() {
    Hooks h = Answering(Choice::Skip);
    Put(P(L"Name.txt"), "n");
    Put(P(L"other.txt"), "o");
    auto r = RenameItem(P(L"Name.txt"), L"other.txt", h);
    CHECK(r.done == 0 && !r.note.empty() && Get(P(L"other.txt")) == "o");
    CHECK(!CheckRename(P(L"Name.txt"), L"other.txt").empty() && !CheckRename(P(L"Name.txt"), L"OTHER.TXT").empty());
    CHECK(!CheckRename(P(L"Name.txt"), L"a:b").empty() && CheckRename(P(L"Name.txt"), L"NAME.txt").empty() && CheckRename(P(L"Name.txt"), L"free.txt").empty());
    r = RenameItem(P(L"Name.txt"), L"name.txt", h);  // only the case changes
    CHECK(r.done == 1);
    r = RenameItem(P(L"name.txt"), L"새 이름.txt", h);
    CHECK(r.done == 1 && Get(P(L"새 이름.txt")) == "n");
    CHECK(Undone(r.undo, h).done == 1 && Get(P(L"name.txt")) == "n");
    for (auto bad : {L"", L"a/b", L"a\\b", L"..", L"con", L"LPT1.txt", L"end.", L"end ", L"a:b", L"q?"}) CHECK(!CheckName(bad).empty());
    for (auto good : {L"a", L".gitignore", L"한글 이름.txt", L"console", L"a.b.c"}) CHECK(CheckName(good).empty());

    r = MakeFolder(root, L"새 폴더", h);
    CHECK(r.done == 1 && Stat(P(L"새 폴더")).isDir());
    auto made = r.undo;
    CHECK(MakeFolder(root, L"새 폴더", h).done == 0);
    Put(P(L"새 폴더\\x"), "x");
    CHECK(Undone(made, h).skipped == 1 && Has(P(L"새 폴더\\x")));
    DeleteFileW(P(L"새 폴더\\x").c_str());
    CHECK(Undone(made, h).done == 1 && !Has(P(L"새 폴더")));

    r = MakeFile(root, L"새 파일.txt", h);
    CHECK(r.done == 1 && Has(P(L"새 파일.txt")) && Stat(P(L"새 파일.txt")).size == 0);
    made = r.undo;
    Put(P(L"새 파일.txt"), "keep");
    CHECK(MakeFile(root, L"새 파일.txt", h).skipped == 1 && Stat(P(L"새 파일.txt")).size == 4);
    Dir(P(L"이름"));
    CHECK(MakeFile(root, L"이름", h).skipped == 1 && Stat(P(L"이름")).isDir());
    CHECK(MakeFile(root, L"a?b", h).skipped == 1 && MakeFile(root, L"NUL.txt", h).skipped == 1);
    CHECK(Undone(made, h).done == 1 && !Has(P(L"새 파일.txt")));  // into the Recycle Bin, with its text
}

int wmain() {
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    root = NormalizePath(tmp) + L"\\hdir_ops_" + std::to_wstring(GetCurrentProcessId());
    Dir(root);
    TestCopy();
    TestMove(false);
    TestMove(true);
    TestRoom();
    TestLinks();
    TestDelete();
    TestNames();
    Wipe(root);
    CHECK(!Has(root));
    CHECK(!binDir.empty() && CleanBin() == 0);
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
