// Search, multi-rename, folder comparison and ZIP, on real files in a new folder under %TEMP%.
#include <windows.h>
#include <objbase.h>

#include <algorithm>
#include <cstdio>
#include <set>
#include <string>

#include "core/compare.h"
#include "core/multi_rename.h"
#include "core/path_util.h"
#include "core/search.h"
#include "core/disk_usage.h"
#include "core/zip.h"

using namespace core;
using std::wstring;
static int fails = 0, checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++fails; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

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
    std::string b(GetFileSize(h, nullptr), 0);
    DWORD n = 0;
    ReadFile(h, b.data(), (DWORD)b.size(), &n, nullptr);
    CloseHandle(h);
    return b;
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


static void Touch(const wstring& p, int secondsAgo) {
    HANDLE h = CreateFileW(ToApiPath(p).c_str(), FILE_WRITE_ATTRIBUTES, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    FILETIME f;
    GetSystemTimeAsFileTime(&f);
    ULONGLONG t = (((ULONGLONG)f.dwHighDateTime << 32) | f.dwLowDateTime) - secondsAgo * 10000000ull;
    f = {(DWORD)t, (DWORD)(t >> 32)};
    SetFileTime(h, nullptr, nullptr, &f);
    CloseHandle(h);
}
static Hooks Quiet(Choice conflict = Choice::Cancel) {
    Hooks h;
    h.conflict = [=](const Conflict&) { return Answer{conflict, false}; };
    h.error = [](const wstring&, DWORD) { return Answer{Choice::Skip, false}; };
    return h;
}
static const std::atomic<bool> no{false};

static std::set<wstring> Found(SearchOptions o, SearchStats* st = nullptr) {
    std::set<wstring> s;
    o.folder = P(L"s");
    auto r = Search(o, no, [&](SearchHit&& h) { s.insert(JoinPath(h.dir, h.e.name).substr(o.folder.size() + 1)); });
    if (st) *st = r;
    return s;
}
static void TestSearch() {
    Dir(P(L"s")); Dir(P(L"s\\하위")); Dir(P(L"s\\하위\\깊은 report"));
    Put(P(L"s\\report.txt"), "Hello World");
    Put(P(L"s\\하위\\보고서.txt"), "\xC7\xD1\xB1\xDB \xB9\xAE\xBC\xAD");        // CP949
    Put(P(L"s\\하위\\깊은 report\\utf8.md"), "내용은 한글 문서 입니다");
    Put(P(L"s\\big.bin"), std::string(5000, '\0') + std::string("h\0e\0l\0l\0o\0", 10));  // UTF-16 in a binary file
    Put(P(L"s\\hidden.txt"), "hello");
    SetFileAttributesW(P(L"s\\hidden.txt").c_str(), FILE_ATTRIBUTE_HIDDEN);
    Touch(P(L"s\\report.txt"), 10 * 86400);
    SearchOptions o;
    SearchStats st;
    CHECK(Found(o, &st).size() == 6 && st.scanned == 6 && !st.unreadable);
    o.name = L"report";
    CHECK((Found(o) == std::set<wstring>{L"report.txt", L"하위\\깊은 report"}));
    o.subfolders = false;
    CHECK(Found(o).size() == 1);
    o = {};
    o.text = L"한글 문서";
    CHECK((Found(o) == std::set<wstring>{L"하위\\보고서.txt", L"하위\\깊은 report\\utf8.md"}));
    o.text = L"HELLO";
    CHECK((Found(o) == std::set<wstring>{L"report.txt", L"big.bin"}));
    o.hidden = true;
    CHECK(Found(o).size() == 3);
    o = {};
    o.minSize = 1000;
    CHECK((Found(o) == std::set<wstring>{L"big.bin"}));
    o = {};
    o.days = 7;
    CHECK(!Found(o).count(L"report.txt") && Found(o).size() == 5);
    if (CreateSymbolicLinkW(P(L"s\\loop").c_str(), P(L"s").c_str(), SYMBOLIC_LINK_FLAG_DIRECTORY | 2)) CHECK(Found({}).size() == 7);
    std::atomic<bool> stop{true};
    o.folder = P(L"s");
    CHECK(Search(o, stop, [](SearchHit&&) {}).scanned == 0);
}

static void TestRename() {
    std::vector<RenameItemIn> in{{L"IMG_001.JPG"}, {L"IMG_002.JPG"}, {L"folder.d", true}};
    auto names = [&](RenameRule r) {
        wstring s;
        for (auto& i : PreviewRename(in, r, L"여행", {}).items) s += i.name + L"|";
        return s;
    };
    RenameRule r;
    CHECK(names(r) == L"IMG_001.JPG|IMG_002.JPG|folder.d|");
    r.name = L"[P]-[C]"; r.digits = 3; r.start = 9;
    CHECK(names(r) == L"여행-009.JPG|여행-010.JPG|여행-011|");
    r.step = -1; r.ext = L"jpeg";
    CHECK(names(r) == L"여행-009.jpeg|여행-008.jpeg|여행-007|");
    r = {};
    r.name = L"[N1-3]x[N5-]y[N2]"; r.letters = RenameRule::Lower;
    CHECK(names(r) == L"imgx001ym.JPG|imgx002ym.JPG|folxer.dyo|");
    r = {};
    r.name = L"[Q][N"; CHECK(names(r) == L"[Q][N.JPG|[Q][N.JPG|[Q][N|");
    r = {};
    r.find = L"img_"; r.replace = L"사진 ";
    CHECK(names(r) == L"사진 001.JPG|사진 002.JPG|folder.d|");
    r.find = L"(\\w+)_(\\d+)"; r.replace = L"$2 $1"; r.regex = true;
    CHECK(names(r) == L"001 IMG.JPG|002 IMG.JPG|folder.d|");
    r.find = L"(";
    CHECK(!PreviewRename(in, r, L"", {}).problem.empty());
    r = {};
    r.name = L"same";
    auto p = PreviewRename(in, r, L"", {});
    CHECK(p.bad == 2 && p.changed == 1);
    r.name = L"a:b";
    CHECK(PreviewRename(in, r, L"", {}).bad == 3);
    r.name = L"new[C]";
    p = PreviewRename(in, r, L"", {L"IMG_001.JPG", L"IMG_002.JPG", L"folder.d", L"NEW2.jpg"});
    CHECK(p.bad == 1 && !p.items[1].problem.empty());

    // a chain, a swap, a change of case only
    Dir(P(L"r"));
    for (auto n : {L"1", L"2", L"3", L"x", L"y", L"case"}) Put(P(L"r\\") + n, std::string(1, (char)n[0]));
    Hooks h = Quiet();
    Progress g;
    auto res = RenameMany(P(L"r"), {{L"1", L"2"}, {L"2", L"3"}, {L"3", L"4"}, {L"x", L"y"}, {L"y", L"x"}, {L"case", L"CASE"}}, h, g);
    CHECK(res.done == 6 && !res.skipped && Count(P(L"r")) == 6);
    CHECK(Get(P(L"r\\2")) == "1" && Get(P(L"r\\3")) == "2" && Get(P(L"r\\4")) == "3" && Get(P(L"r\\x")) == "y" && Get(P(L"r\\y")) == "x");
    Progress g2;
    auto u = Undo(res.undo, h, g2);
    CHECK(!u.skipped && Count(P(L"r")) == 6 && Get(P(L"r\\1")) == "1" && Get(P(L"r\\2")) == "2" && Get(P(L"r\\3")) == "3" &&
          Get(P(L"r\\x")) == "x" && Get(P(L"r\\y")) == "y");
    // one file is locked: the others still get their names and nothing is lost
    HANDLE lock = CreateFileW(P(L"r\\y").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    Progress g3;
    res = RenameMany(P(L"r"), {{L"x", L"y"}, {L"y", L"x"}, {L"1", L"one"}}, h, g3);
    CloseHandle(lock);
    CHECK(Get(P(L"r\\one")) == "1" && Get(P(L"r\\x")) == "x" && Get(P(L"r\\y")) == "y" && Count(P(L"r")) == 6);
}

static wstring Diffs(const CompareResult& c) {
    wstring s;
    for (auto& r : c.rows) s += r.rel + L"=" + L"0123456"[(int)r.diff] + L" ";
    return s;
}
static void TestCompare() {
    for (auto d : {L"l", L"g", L"l\\both", L"g\\both", L"l\\only", L"l\\only\\in", L"g\\extra", L"l\\clash"}) Dir(P(d));
    auto put = [](const wchar_t* p, const char* t, int age) { Put(P(p), t); Touch(P(p), age); };
    put(L"l\\same", "s", 100); put(L"g\\same", "s", 101);
    put(L"l\\newer", "new", 10); put(L"g\\newer", "old!", 500);
    put(L"l\\older", "old", 500); put(L"g\\older", "new!", 10);
    put(L"l\\odd", "aa", 100); put(L"g\\odd", "aaa", 100);
    put(L"l\\both\\a", "a", 50); put(L"g\\both\\b", "b", 50);
    put(L"l\\only\\in\\f", "f", 50); put(L"g\\extra\\e", "e", 50); put(L"g\\clash", "file", 50);
    put(L"l\\touched", "t", 10); put(L"g\\touched", "t", 900);
    put(L"l\\sneaky", "1", 100); put(L"g\\sneaky", "2", 100);
    CompareOptions o;
    auto c = CompareFolders(P(L"l"), P(L"g"), o, no);
    CHECK(Diffs(c) == L"newer=3 odd=5 older=4 same=0 sneaky=0 touched=3 both\\a=1 both\\b=2 clash=6 extra=2 extra\\e=2 only=1 only\\in=1 only\\in\\f=1 ");
    o.content = true;
    auto c2 = CompareFolders(P(L"l"), P(L"g"), o, no);
    CHECK(Diffs(c2).find(L"sneaky=5 touched=0") != wstring::npos);
    o = {false, false};
    CHECK(Diffs(CompareFolders(P(L"l"), P(L"g"), o, no)).find(L"both") == wstring::npos);
    CHECK(CompareFolders(P(L"l"), P(L"missing"), {}, no).error != 0);

    // both ways
    for (auto& r : c.rows) r.action = DefaultAction(r.diff, SyncMode::Both);
    auto ops = PlanSync(c.rows, P(L"l"), P(L"g"));
    Hooks h = Quiet();
    Progress g;
    put(L"g\\newer", "edited meanwhile", 1);
    auto res = SyncItems(ops, h, g);
    CHECK(res.skipped == 1 && Get(P(L"g\\newer")) == "edited meanwhile");
    CHECK(Get(P(L"l\\older")) == "new!" && Get(P(L"g\\only\\in\\f")) == "f" && Get(P(L"l\\extra\\e")) == "e" && Get(P(L"l\\both\\b")) == "b");
    CHECK(Get(P(L"l\\odd")) == "aa" && Stat(P(L"l\\clash")).isDir() && Get(P(L"g\\clash")) == "file");
    put(L"g\\newer", "old!", 500);
    c = CompareFolders(P(L"l"), P(L"g"), {}, no);
    for (auto& r : c.rows) r.action = DefaultAction(r.diff, SyncMode::Both);
    ops = PlanSync(c.rows, P(L"l"), P(L"g"));
    CHECK(ops.size() == 1);

    // mirror: an extra folder goes as a whole, but not when something in it is to stay
    Dir(P(L"g\\trash"));
    put(L"g\\trash\\1", "1", 5);
    put(L"g\\trash\\2", "2", 5);
    c = CompareFolders(P(L"l"), P(L"g"), {}, no);
    for (auto& r : c.rows) r.action = DefaultAction(r.diff, SyncMode::MirrorRight);
    auto removals = [&] { int n = 0; for (auto& x : PlanSync(c.rows, P(L"l"), P(L"g"))) n += x.remove; return n; };
    CHECK(removals() == 1);
    for (auto& r : c.rows) if (r.rel == L"trash\\1") r.action = SyncAction::None;
    CHECK(removals() == 1 && PlanSync(c.rows, P(L"l"), P(L"g")).back().dst == P(L"g\\trash\\2"));
    // an unreadable folder must never look like an empty one
    CompareRow blocked;
    blocked.diff = Diff::Blocked;
    CHECK(DefaultAction(Diff::Blocked, SyncMode::MirrorRight) == SyncAction::None && NextAction(blocked) == SyncAction::None);
}

static void Swap(std::string& s, const std::string& a, const std::string& b) {
    for (size_t i = 0; (i = s.find(a, i)) != std::string::npos; i += b.size()) s.replace(i, a.size(), b);
}
static void TestZip() {
    Dir(P(L"z")); Dir(P(L"z\\폴더")); Dir(P(L"z\\폴더\\빈 폴더")); Dir(P(L"out"));
    std::string big;
    for (int i = 0; i < 200000; ++i) big += (char)(i * 7919 >> 5);
    Put(P(L"z\\폴더\\big.bin"), big);
    Put(P(L"z\\폴더\\empty"), "");
    Put(P(L"z\\evilname.txt"), "evil");
    Touch(P(L"z\\evilname.txt"), 12345);
    wstring zip = P(L"테스트.zip");
    Hooks h = Quiet(Choice::KeepBoth);
    Progress p;
    auto r = PackItems({P(L"z\\폴더"), P(L"z\\evilname.txt")}, zip, h, p);
    CHECK(r.done == 3 && !r.skipped && Has(zip) && r.undo.steps.size() == 1 && p.bytes == p.totalBytes);

    wstring z, in;
    CHECK(SplitArchive(zip + L"\\폴더\\x", z, in) && z == zip && in == L"폴더\\x");
    CHECK(SplitArchive(zip, z, in) && in.empty() && !SplitArchive(P(L"z"), z, in) && !SplitArchive(P(L"none.zip\\a"), z, in));
    DWORD e = 1;
    auto f = OpenZip(zip, &e);
    CHECK(f && !e && f->entries.size() == 5);
    CHECK(f && ListZip(*f, L"", {}).entries.size() == 2 && ListZip(*f, L"폴더", {}).entries.size() == 3);
    CHECK(f && ListZip(*f, L"폴더\\빈 폴더", {}).error == 0 && ListZip(*f, L"없음", {}).error == ERROR_PATH_NOT_FOUND);
    UsageProgress up;
    FolderTotal all = MeasureFolder(zip, up), sub = MeasureFolder(zip + L"\\폴더", up);
    CHECK(!all.error && all.files == 3 && all.size == 200004 && !sub.error && sub.files == 2 && sub.size == 200000);
    CHECK(MeasureFolder(zip + L"\\폴더\\빈 폴더", up).files == 0);

    Progress p2;
    r = ExtractItems(zip, {L"폴더", L"evilname.txt"}, P(L"out"), h, p2);
    CHECK(r.done == 3 && Get(P(L"out\\폴더\\big.bin")) == big && Get(P(L"out\\폴더\\empty")).empty() && Stat(P(L"out\\폴더\\빈 폴더")).isDir());
    CHECK(r.undo.steps.size() == 2 && p2.bytes == p2.totalBytes);
    FileInfo a = Stat(P(L"z\\evilname.txt")), b = Stat(P(L"out\\evilname.txt"));
    CHECK(std::abs((long long)(((ULONGLONG)a.mtime.dwHighDateTime << 32 | a.mtime.dwLowDateTime) - ((ULONGLONG)b.mtime.dwHighDateTime << 32 | b.mtime.dwLowDateTime))) <= 10000000);
    Progress p3;
    r = ExtractItems(zip, {L"폴더\\big.bin"}, P(L"out"), h, p3);
    CHECK(Get(P(L"out\\big.bin")) == big && r.undo.steps.size() == 1);
    r = ExtractItems(zip, {L"evilname.txt"}, P(L"out"), h, p3);
    CHECK(Has(P(L"out\\evilname (2).txt")));

    // names that try to leave the folder
    std::string raw = Get(zip), bad = raw;
    Swap(bad, "evilname.txt", "../../up.txt");
    Put(P(L"bad.zip"), bad);
    f = OpenZip(P(L"bad.zip"), &e);
    CHECK(f && f->entries.back().path == L"up.txt");
    r = ExtractItems(P(L"bad.zip"), {L"up.txt"}, P(L"out"), h, p3);
    CHECK(Has(P(L"out\\up.txt")) && !Has(ParentPath(root) + L"\\up.txt"));
    bad = raw;
    Swap(bad, "evilname.txt", "C:/aux.t:xt?");
    Put(P(L"bad2.zip"), bad);
    f = OpenZip(P(L"bad2.zip"), &e);
    CHECK(f && f->entries.back().path == L"C_\\_aux.t_xt_");

    // damaged data is reported and leaves no file behind
    bad = raw;
    bad[bad.find("evilname.txt") + 12 + 9 + 3] ^= 0x55;
    Put(P(L"bad3.zip"), bad);
    Dir(P(L"out3"));
    r = ExtractItems(P(L"bad3.zip"), {L"evilname.txt", L"폴더\\empty"}, P(L"out3"), h, p3);
    CHECK(r.done == 1 && r.skipped == 1 && !r.note.empty() && Count(P(L"out3")) == 1);
    Put(P(L"bad4.zip"), raw.substr(0, raw.size() / 2));
    CHECK(!OpenZip(P(L"bad4.zip"), &e) && e == ERROR_FILE_CORRUPT);
    Put(P(L"bad5.zip"), "");
    CHECK(!OpenZip(P(L"bad5.zip"), &e) && e == ERROR_FILE_CORRUPT);
    for (size_t i = 0; i < 4000; ++i) {  // random damage must never crash
        std::string s = raw.substr(raw.size() - 700);
        s[(i * 7) % s.size()] = (char)(i * 31 + 7);
        s[(i * 13 + 5) % s.size()] = (char)0xFF;
        if (i % 400 == 0) Put(P(L"fuzz.zip"), raw.substr(0, raw.size() - 700) + s);
        else continue;
        Progress q;
        ExtractItems(P(L"fuzz.zip"), {L"폴더", L"evilname.txt"}, P(L"fuzz"), h, q);
    }
    // data in front, as in a self-extracting archive; the "from the Internet" mark is passed on
    Put(P(L"sfx.zip"), std::string(1000, 'M') + raw);
    Put(P(L"sfx.zip") + L":Zone.Identifier", "[ZoneTransfer]\r\nZoneId=3\r\n");
    Dir(P(L"out4"));
    r = ExtractItems(P(L"sfx.zip"), {L"evilname.txt"}, P(L"out4"), h, p3);
    CHECK(r.done == 1 && Get(P(L"out4\\evilname.txt")) == "evil" && Get(P(L"out4\\evilname.txt:Zone.Identifier")).find("ZoneId=3") != std::string::npos);
    Dir(P(L"out5"));
    r = ExtractItems(zip, {L""}, P(L"out5"), h, p3);
    CHECK(r.done == 3 && Count(P(L"out5")) == 2);
    // encrypted files and unknown methods: nothing can be read, so no empty folders stay to look like a success
    for (int kind = 0; kind < 2; ++kind) {
        bad = raw;
        for (size_t i = 0; (i = bad.find("PK\1\2", i)) != std::string::npos; i += 4) {
            if (kind) bad[i + 10] = 9;  // Deflate64
            else bad[i + 8] |= 1;
        }
        Put(P(L"locked.zip"), bad);
        Dir(P(L"out6"));
        Dir(P(L"out6\\폴더"));
        r = ExtractItems(P(L"locked.zip"), {L""}, P(L"out6\\새\\것"), h, p3);
        CHECK(!r.done && r.skipped == 3 && r.undo.steps.empty() && Count(P(L"out6")) == 1);
        CHECK(r.note.find(kind ? L"지원하지 않는 압축 방식" : L"암호를 몰라") == 0);
        r = ExtractItems(P(L"locked.zip"), {L"폴더"}, P(L"out6"), h, p3);
        CHECK(r.skipped == 2 && Has(P(L"out6\\폴더")) && Count(P(L"out6\\폴더")) == 0);  // what was there before stays
    }
    Dir(P(L"out7"));
    r = ExtractItems(zip, {L"폴더\\빈 폴더"}, P(L"out7"), h, p3);
    CHECK(Has(P(L"out7\\빈 폴더")) && r.undo.steps.size() == 1);
    // cancelled packing leaves nothing
    Progress stop;
    stop.cancel = true;
    r = PackItems({P(L"z\\폴더")}, P(L"cancel.zip"), h, stop);
    CHECK(r.cancelled && !Has(P(L"cancel.zip")));
    WIN32_FIND_DATAW fd;
    CHECK(FindFirstFileW(P(L"~hdir*").c_str(), &fd) == INVALID_HANDLE_VALUE);
}

// Made with 7-Zip 26.06 from a.txt ("secret text " 40 times), d\\b.txt ("x") and the empty d\\empty;
// the Korean ones with a script, as 7-Zip refuses such passwords: CP949 and UTF-8.
static const char k_aes256[] =
    "504b0304330001006300000021000000000039000000e001000005000b00612e7478740199070002004145030800ae1550e6d05e7d1c03ec6656a8d1"
    "66c6a830309b3a069b19ed671d98bf6a8285033687d8abbde049328d1096945de9602abbf87783deec7424504b030414000000000000002100000000"
    "00000000000000000002000000642f504b030433000100630000002100000000001d0000000100000007000b00642f622e7478740199070002004145"
    "030000c74ac86fdd60d3e629c54efc1d2a0299c87b9cc019953a9e4f26d85719504b030433000100630000002100000000001c000000000000000700"
    "0b00642f656d7074790199070002004145030000053aad05fd6cfbbb647173d72ee97899cfdcdf7385d1168c5599c71c504b01023f00330001006300"
    "000021000000000039000000e001000005000b000000000000002000000000000000612e7478740199070002004145030800504b01023f0014000000"
    "000000002100000000000000000000000000020000000000000000001000000067000000642f504b01023f0033000100630000002100000000001d00"
    "00000100000007000b000000000000002000000087000000642f622e7478740199070002004145030000504b01023f00330001006300000021000000"
    "00001c0000000000000007000b0000000000000020000000d4000000642f656d7074790199070002004145030000504b05060000000004000400ee00"
    "0000200100000000";
static const char k_aes128[] =
    "504b03043300010063000000210000000000150000000100000007000b00642f622e7478740199070002004145010000ae8f4d7d00a011462481e25e"
    "0243d5ac6ba62bb8f1504b01023f003300010063000000210000000000150000000100000007000b000000000000002000000000000000642f622e74"
    "78740199070002004145010000504b0506000000000100010040000000450000000000";
static const char k_pk[] =
    "504b03041400010008000000210077cf917729000000e001000005000000612e747874fec64e67d522ad6a09bb7ca97411cefe9e848b4e9cd8de493a"
    "05022b6023eb6d8bfe1c17d2f1717938504b03041400000000000000210000000000000000000000000002000000642f504b03041400010000000000"
    "21008316dc8c0d0000000100000007000000642f622e747874ab54e0e93e2c1c70b64125fca5504b030414000100000000002100000000000c000000"
    "0000000007000000642f656d707479a5a8c504a873839f29f74539504b01023f001400010008000000210077cf917729000000e00100000500000000"
    "00000000002000000000000000612e747874504b01023f00140000000000000021000000000000000000000000000200000000000000000010000000"
    "4c000000642f504b01023f00140001000000000021008316dc8c0d0000000100000007000000000000000000200000006c000000642f622e74787450"
    "4b01023f0014000100000000002100000000000c0000000000000007000000000000000000200000009e000000642f656d707479504b050600000000"
    "04000400cd000000cf0000000000";
static const char k_korean_pk[] =
    "504b03041400010008000060905d77cf91771f000000e001000005000000612e747874acc6d89688df7c05705e22757a2f3e93fafdbd27d23160404b"
    "54cf68a096da504b010214001400010008000060905d77cf91771f000000e0010000050000000000000000000000000000000000612e747874504b05"
    "06000000000100010033000000420000000000";
static const char k_korean_utf8[] =
    "504b03041400010008000060905d77cf91771f000000e001000005000000612e747874d0a3aa7b2978b7e24755e998c99bba8d87c49bb88385961eff"
    "8ba33378d46d504b010214001400010008000060905d77cf91771f000000e0010000050000000000000000000000000000000000612e747874504b05"
    "06000000000100010033000000420000000000";
static std::string Unhex(const char* h) {
    std::string s;
    for (; *h; h += 2) s += (char)strtol(std::string(h, 2).c_str(), nullptr, 16);
    return s;
}
static void TestZipPassword() {
    std::string text;
    for (int i = 0; i < 40; ++i) text += "secret text ";
    int asked = 0, wrongs = 0;
    std::vector<wstring> answers;  // L"" skips, none left: cancels
    Hooks h = Quiet(Choice::KeepBoth);
    h.password = [&](const wstring&, bool wrong, wstring& pw) {
        wrongs += wrong;
        if ((size_t)asked >= answers.size()) return ++asked, Choice::Cancel;
        pw = answers[asked++];
        return pw.empty() ? Choice::Skip : Choice::Retry;
    };
    int dir = 0;
    auto folder = [&] { return P(L"pw") + std::to_wstring(dir); };
    auto run = [&](const std::string& zip, std::vector<wstring> a) {
        answers = std::move(a);
        asked = wrongs = 0;
        ++dir;
        Put(folder() + L".zip", zip);
        Progress p;
        auto r = ExtractItems(folder() + L".zip", {L""}, folder(), h, p);
        if (!r.cancelled) CHECK(p.bytes == p.totalBytes);
        return r;
    };
    auto out = [&](const wchar_t* n) { return folder() + L"\\" + n; };

    // Passwords that worked are remembered, so what must fail comes first.
    for (auto* k : {k_aes256, k_pk}) {
        auto r = run(Unhex(k), {});
        CHECK(r.cancelled && asked == 1 && !r.done && r.undo.steps.empty() && !Has(folder()));
        r = run(Unhex(k), {L"wrong", L""});
        CHECK(!r.cancelled && asked == 2 && wrongs == 1 && !r.done && r.skipped == 3);
        CHECK(!Has(folder()) && r.note.find(L"암호를 몰라") == 0);
    }
    // the old method: a wrong password that its check byte lets pass must not give a wrong file
    std::vector<wstring> many;
    for (int i = 0; i < 1500; ++i) many.push_back(L"w" + std::to_wstring(i));
    many.push_back(L"");
    auto r = run(Unhex(k_korean_pk), many);
    CHECK(asked == 1501 && !r.done && r.skipped == 1);

    r = run(Unhex(k_korean_pk), {L"암호"});
    CHECK(asked == 1 && r.done == 1 && Get(out(L"a.txt")) == text);
    r = run(Unhex(k_korean_utf8), {L"암호"});
    CHECK(asked <= 1 && r.done == 1 && Get(out(L"a.txt")) == text);
    r = run(Unhex(k_aes256), {L"no", L"pass 1"});
    CHECK(asked == 2 && wrongs == 1 && r.done == 3 && !r.skipped);
    CHECK(Get(out(L"a.txt")) == text && Get(out(L"d\\b.txt")) == "x" && Has(out(L"d\\empty")) && r.undo.steps.size() == 1);
    for (auto* k : {k_pk, k_aes128, k_aes256}) {
        r = run(Unhex(k), {});
        CHECK(!asked && !r.skipped && Get(out(L"d\\b.txt")) == "x" && (k == k_aes128 || Get(out(L"a.txt")) == text));
    }
    // damaged data, the signature included, is told from a wrong password
    std::string raw = Unhex(k_aes256);
    size_t data = 30 + (unsigned char)raw[26] + (unsigned char)raw[28] + 18, packed = (unsigned char)raw[18];
    for (size_t at : {data + 2, data - 18 + packed - 1}) {
        std::string bad = raw;
        bad[at] ^= 1;
        r = run(bad, {});
        CHECK(!asked && r.skipped == 1 && r.note.find(L"손상된") == 0 && !Has(out(L"a.txt")));
    }
    // no hook, no question
    h.password = nullptr;
    raw = Unhex(k_pk);
    auto u = raw.find("PK\1\2");
    raw[u + 8] |= 0x40;  // PKWARE's strong encryption
    r = run(raw, {});
    CHECK(r.skipped == 1 && r.note.find(L"지원하지 않는 암호") == 0);
}

int wmain() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    root = NormalizePath(tmp) + L"\\hdir_tools_" + std::to_wstring(GetCurrentProcessId());
    Dir(root);
    TestSearch();
    TestRename();
    TestCompare();
    TestZip();
    TestZipPassword();
    Wipe(root);
    CHECK(!Has(root));
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
