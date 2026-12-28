// Search, multi-rename, folder comparison and ZIP, on real files in a new folder under %TEMP%.
#include <windows.h>
#include <objbase.h>

#include <algorithm>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <thread>

#include "core/compare.h"
#include "core/i18n.h"
#include "core/multi_rename.h"
#include "core/path_util.h"
#include "core/search.h"
#include "core/disk_usage.h"
#include "core/inflate64.h"
#include "core/zip.h"

using namespace core;
extern unsigned long long testFreeSpace;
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
    // folders first, as in the panels, each with all that is in it right after it
    CHECK(Diffs(c) == L"both\\a=1 both\\b=2 clash=6 extra=2 extra\\e=2 only=1 only\\in=1 only\\in\\f=1 newer=3 odd=5 older=4 same=0 sneaky=0 touched=3 ");
    o.content = true;
    auto c2 = CompareFolders(P(L"l"), P(L"g"), o, no);
    CHECK(Diffs(c2).find(L"sneaky=5 touched=0") != wstring::npos);
    CHECK(CompareFolders(P(L"l"), P(L"missing"), {}, no).error != 0);

    // what is only online is not read
    o.content = true;
    SetFileAttributesW(P(L"l\\sneaky").c_str(), FILE_ATTRIBUTE_OFFLINE);
    CHECK(Diffs(CompareFolders(P(L"l"), P(L"g"), o, no)).find(L"sneaky=6 ") != wstring::npos);
    SetFileAttributesW(P(L"l\\sneaky").c_str(), FILE_ATTRIBUTE_NORMAL);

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
    auto plan = PlanSync(c.rows, P(L"l"), P(L"g"));
    CHECK(removals() == 1 && std::any_of(plan.begin(), plan.end(), [](const SyncOp& x) { return x.remove && x.dst == P(L"g\\trash\\2"); }));
    // Too little room: nothing happens
    Put(P(L"fits"), "12345");
    testFreeSpace = 4;
    Hooks tight = Quiet();
    unsigned long long need = 0;
    tight.space = [&](const wstring&, unsigned long long n, unsigned long long) { need = n; return Choice::Cancel; };
    Progress g5;
    res = SyncItems({{P(L"fits"), P(L"fits2"), {}, false}}, tight, g5);
    CHECK(res.cancelled && need == 5 && !Stat(P(L"fits2")).exists());
    testFreeSpace = ~0ull;

    // Cancel stops the deletions too
    Dir(P(L"many"));
    std::vector<SyncOp> many;
    for (int i = 0; i < 400; ++i) {
        wstring f = P(L"many") + L"\\" + std::to_wstring(i);
        Put(f, "x");
        many.push_back({L"", f, Stat(f), true});
    }
    Progress stopped;
    std::thread stopper([&] { for (int n = 0; stopped.items < 5 && n < 30000; ++n) Sleep(1); stopped.cancel = true; });
    res = SyncItems(many, h, stopped);
    stopper.join();
    int left = 0;
    for (auto& x : many) left += Stat(x.dst).exists();
    CHECK(res.cancelled && left > 0 && res.done == 400 - left && res.skipped == 0);
    Progress rest;
    many.erase(std::remove_if(many.begin(), many.end(), [](auto& x) { return !Stat(x.dst).exists(); }), many.end());
    CHECK(SyncItems(many, h, rest).done == left);

    // an unreadable folder must never look like an empty one
    CompareRow blocked;
    blocked.diff = Diff::Blocked;
    CHECK(DefaultAction(Diff::Blocked, SyncMode::MirrorRight) == SyncAction::None && NextAction(blocked) == SyncAction::None);
}

// One line copied at a time, with the list staying as it is
// Chosen by hand on one side: copy or delete only that
static void TestPickRows() {
    for (auto d : {L"pl", L"pg", L"pl\\d", L"pg\\d", L"pl\\only"}) Dir(P(d));
    Put(P(L"pl\\d\\x"), "x"); Put(P(L"pl\\d\\y"), "y"); Put(P(L"pg\\d\\y"), "y"); Put(P(L"pg\\d\\z"), "z");
    Put(P(L"pl\\f"), "new"); Put(P(L"pg\\f"), "old!"); Put(P(L"pl\\lo"), "l"); Put(P(L"pg\\ro"), "r"); Put(P(L"pl\\only\\in"), "i");
    Touch(P(L"pl\\d\\y"), 50); Touch(P(L"pg\\d\\y"), 50);
    const wstring l = P(L"pl"), g = P(L"pg");
    auto rows = CompareFolders(l, g, {true}, no).rows;
    auto lines = CompareLines(rows, true, {});
    auto line = [&](const wchar_t* rel) { for (auto& x : lines) if (x.rel == rel) return x; return CompareLine{}; };
    auto plan = [&](std::vector<CompareLine> sel, SyncAction a) {
        wstring s;
        for (auto& o : PlanSync(PickRows(rows, sel, a, l, g), l, g)) s += (o.remove ? L"-" + o.dst.substr(l.size() - 2) : o.src.substr(l.size() - 2) + L">" + o.dst.substr(l.size() - 2)) + L" ";
        return s;
    };
    // a folder both sides have: what differs goes over, the equal file and what the other side has alone stay
    CHECK(plan({line(L"d")}, SyncAction::ToRight) == L"pl\\d\\x>pg\\d\\x ");
    CHECK(plan({line(L"d")}, SyncAction::ToLeft) == L"pg\\d\\z>pl\\d\\z ");
    // deleting it takes it as a whole, on that side only
    CHECK(plan({line(L"d")}, SyncAction::DeleteLeft) == L"-pl\\d ");
    CHECK(plan({line(L"d"), line(L"d\\x")}, SyncAction::DeleteLeft) == L"-pl\\d ");  // once
    // an equal file can be deleted on one side
    CHECK(plan({line(L"d\\y")}, SyncAction::DeleteRight) == L"-pg\\d\\y ");
    // what the side does not have is not there to copy or delete
    CHECK(plan({line(L"ro")}, SyncAction::ToRight).empty() && plan({line(L"ro")}, SyncAction::DeleteLeft).empty());
    CHECK(plan({line(L"lo"), line(L"ro")}, SyncAction::DeleteRight) == L"-pg\\ro ");
    // a folder on one side only, copied with what is in it, and several lines at once
    CHECK(plan({line(L"only"), line(L"f")}, SyncAction::ToRight) == L"pl\\only>pg\\only pl\\only\\in>pg\\only\\in pl\\f>pg\\f ");
    CHECK(plan({line(L"only")}, SyncAction::DeleteLeft) == L"-pl\\only ");
    // nothing selected, nothing done
    CHECK(PickRows(rows, {}, SyncAction::ToRight, l, g).empty());
}

static void TestCheckAgain() {
    for (auto d : {L"cl", L"cg", L"cl\\new", L"cl\\new\\sub"}) Dir(P(d));
    Put(P(L"cl\\a"), "a"); Put(P(L"cl\\new\\n"), "n"); Put(P(L"cl\\new\\sub\\m"), "m");
    Put(P(L"cl\\c"), "1"); Put(P(L"cg\\c"), "2");
    Touch(P(L"cl\\c"), 50); Touch(P(L"cg\\c"), 50);
    const wstring l = P(L"cl"), g = P(L"cg");
    auto rows = CompareFolders(l, g, {true}, no).rows;
    for (auto& r : rows) r.action = DefaultAction(r.diff, SyncMode::Both);
    auto line = [&](const wchar_t* rel) { for (auto& x : CompareLines(rows, false, {})) if (x.rel == rel) return x; return CompareLine{}; };
    auto copy = [&](const wchar_t* rel) {
        const CompareLine x = line(rel);
        Hooks h = Quiet();
        Progress p;
        SyncItems(PlanSync(RowsOf(rows, x), l, g), h, p);
        for (int i : RowsTouched(rows, x)) CheckAgain(rows[i], l, g, true, no);
    };
    auto state = [&] { wstring s; for (auto& r : rows) s += r.rel + L"=" + L"0123456"[(int)r.diff] + (r.done ? L"! " : L" "); return s; };
    CHECK(state() == L"new=1 new\\sub=1 new\\sub\\m=1 new\\n=1 a=1 c=5 ");
    copy(L"new\\n");  // makes its folder too, and nothing else
    CHECK(state() == L"new=0! new\\sub=1 new\\sub\\m=1 new\\n=0! a=1 c=5 " && Get(P(L"cg\\new\\n")) == "n" && !Stat(P(L"cg\\a")).exists());
    // what is left in that folder is still reached through it
    CHECK(line(L"new").folder && line(L"new").action == SyncAction::ToRight && line(L"new\\n").idle);
    CycleAction(rows, line(L"new"), SyncMode::Both);
    CHECK(line(L"new").action == SyncAction::None && !line(L"new").idle);
    for (int i = 0; i < 3 && line(L"new").action != SyncAction::ToRight; ++i) CycleAction(rows, line(L"new"), SyncMode::Both);
    copy(L"new");
    CHECK(state() == L"new=0! new\\sub=0! new\\sub\\m=0! new\\n=0! a=1 c=5 " && Get(P(L"cg\\new\\sub\\m")) == "m");
    // Same size and date: only the content tells whether it has been copied.
    CompareRow &a = rows[4], &cc = rows[5];
    CheckAgain(cc, l, g, true, no);
    CHECK(cc.diff == Diff::Differ && !cc.done);
    cc.action = SyncAction::ToLeft;
    copy(L"c");
    CHECK(cc.diff == Diff::Same && cc.done && cc.action == SyncAction::None && Get(P(L"cl\\c")) == "2");
    DeleteFileW(P(L"cl\\a").c_str());  // gone meanwhile
    CheckAgain(a, l, g, true, no);
    CHECK(a.diff == Diff::Same && PlanSync(rows, l, g).empty());
    CHECK(CompareLines(rows, false, {}).size() == 6);  // all still in sight
}

static void TestCompareLines() {
    using A = SyncAction;
    std::vector<CompareRow> rows;
    auto add = [&](const wchar_t* rel, Diff d, bool dir = false) {
        CompareRow r;
        r.rel = rel;
        r.diff = d;
        const DWORD attr = dir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
        if (d != Diff::RightOnly) r.left.attr = attr;
        if (d != Diff::LeftOnly) r.right.attr = attr;
        r.action = DefaultAction(d, SyncMode::Both);
        rows.push_back(r);
    };
    add(L"a", Diff::LeftOnly); add(L"s", Diff::Same);
    add(L"docs\\1", Diff::LeftNewer); add(L"docs\\2", Diff::RightOnly); add(L"docs\\3", Diff::Same);
    add(L"docs\\deep\\er\\x", Diff::Differ);
    add(L"docs2\\y", Diff::Same);
    add(L"empty", Diff::LeftOnly, true);
    add(L"new", Diff::LeftOnly, true); add(L"new\\n", Diff::LeftOnly); add(L"new\\sub", Diff::LeftOnly, true); add(L"new\\sub\\m", Diff::LeftOnly);
    add(L"odd", Diff::Blocked, true);
    auto show = [&](bool same, const std::set<wstring>& turned, bool open = true) {
        wstring s;
        for (auto& l : CompareLines(rows, same, turned, open))
            s += std::to_wstring(l.depth) + l.rel + (l.row < 0 ? L"*" : L"") + (l.folder ? (l.open ? L"-" : L"+") + std::to_wstring(l.inside) : L"") + L" ";
        return s;
    };
    const wstring tail = L"0empty 0new-3 1new\\n 1new\\sub-1 2new\\sub\\m 0odd ";
    CHECK(show(false, {}) == L"0a 0docs*-3 1docs\\1 1docs\\2 1docs\\deep*-1 2docs\\deep\\er*-1 3docs\\deep\\er\\x " + tail);
    CHECK(show(true, {}) == L"0a 0s 0docs*-4 1docs\\1 1docs\\2 1docs\\3 1docs\\deep*-1 2docs\\deep\\er*-1 3docs\\deep\\er\\x 0docs2*-1 1docs2\\y " + tail);
    CHECK(show(false, {L"docs", L"docs\\deep", L"new\\sub"}) == L"0a 0docs*+3 0empty 0new-3 1new\\n 1new\\sub+1 0odd ");
    // All closed, and one of them opened.
    CHECK(show(false, {}, false) == L"0a 0docs*+3 0empty 0new+3 0odd ");
    CHECK(show(false, {L"docs"}, false) == L"0a 0docs*-3 1docs\\1 1docs\\2 1docs\\deep*+1 0empty 0new+3 0odd ");
    CHECK(CompareLines({}, true, {}).empty());

    {  // sorted: only within each folder, folders first
        std::vector<CompareRow> r;
        auto file = [&](const wchar_t* rel, int l, int g) {  // sizes, and dates the other way round; 0: not there
            CompareRow x;
            x.rel = rel;
            for (auto [f, n] : {std::pair{&x.left, l}, {&x.right, g}}) if (n) { f->attr = FILE_ATTRIBUTE_NORMAL; f->size = n; f->mtime.dwLowDateTime = 100 - n; }
            r.push_back(x);
        };
        file(L"d\\1", 5, 1); file(L"d\\2", 9, 2); file(L"e\\3", 1, 1); file(L"a", 3, 7); file(L"b", 0, 4); file(L"c", 8, 5);
        auto order = [&](LineSort s, const std::set<wstring>& closed = {}) {
            auto v = CompareLines(r, true, closed);
            SortLines(r, v, s);
            wstring t;
            for (auto& l : v) t += l.rel + L" ";
            return t;
        };
        using S = LineSort;
        CHECK(order({}) == L"d d\\1 d\\2 e e\\3 a b c ");
        CHECK(order({S::Name, false, true}) == L"e e\\3 d d\\2 d\\1 c b a ");
        CHECK(order({S::Size, false, false}) == L"d d\\1 d\\2 e e\\3 a c b ");
        CHECK(order({S::Size, false, true}) == L"d d\\2 d\\1 e e\\3 c a b ");
        CHECK(order({S::Size, true, false}) == L"d d\\1 d\\2 e e\\3 b c a ");
        CHECK(order({S::Date, false, true}) == L"d d\\1 d\\2 e e\\3 a c b ");
        CHECK(order({S::Date, true, true}, {L"d"}) == L"d e e\\3 b c a ");
    }

    auto line = [&](const wchar_t* rel) {
        for (auto& l : CompareLines(rows, true, {})) if (l.rel == rel) return l;
        return CompareLine{};
    };
    auto acts = [&](int from, int to) { wstring s; for (int i = from; i < to; ++i) s += L"-><LR"[(int)rows[i].action]; return s; };
    CHECK(line(L"docs").mixed && line(L"docs").from == 2 && line(L"docs").to == 6);
    CHECK(line(L"docs2").idle && line(L"odd").idle && !line(L"new").mixed && line(L"new").action == A::ToRight);
    // a folder on both sides: to the right, to the left, nothing, and back; what is missing on a side is never deleted
    const wstring others = acts(0, 2) + acts(6, (int)rows.size());
    for (auto* s : {L">--> ", L"<<-< ", L"---- ", L"><-- "}) {
        CycleAction(rows, line(L"docs"), SyncMode::Both);
        CHECK(acts(2, 6) + L" " == s);
    }
    CHECK(others == acts(0, 2) + acts(6, (int)rows.size()));
    rows[2].action = A::ToLeft;  // a choice of one's own: first back to the mode
    CycleAction(rows, line(L"docs"), SyncMode::Both);
    CHECK(acts(2, 6) == L"><--");
    CycleAction(rows, line(L"docs\\deep"), SyncMode::Both);  // where the mode does nothing already
    CHECK(acts(2, 6) == L"><->" && line(L"docs\\deep").action == A::ToRight);
    // a folder on one side, as its own row
    CycleAction(rows, line(L"new"), SyncMode::Both);
    CHECK(acts(8, 12) == L"LLLL" && line(L"new").action == A::DeleteLeft);
    CycleAction(rows, line(L"new\\n"), SyncMode::Both);
    CHECK(acts(8, 12) == L"L-LL" && line(L"new").mixed && !line(L"new\\sub").mixed);
    CycleAction(rows, line(L"docs2"), SyncMode::MirrorRight);
    CycleAction(rows, line(L"odd"), SyncMode::MirrorRight);
    CHECK(rows[6].action == A::None && rows[12].action == A::None);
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

    // Too little room: not even the folder is made
    testFreeSpace = 199999;
    Hooks tight = Quiet();
    unsigned long long need = 0;
    tight.space = [&](const wstring&, unsigned long long n, unsigned long long) { need = n; return Choice::Cancel; };
    Progress p1;
    r = ExtractItems(zip, {L"폴더"}, P(L"outTight"), tight, p1);
    testFreeSpace = ~0ull;
    CHECK(r.cancelled && need == 200000 && !Has(P(L"outTight")));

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
    CHECK(!OpenZip(P(L"bad3.zip"), &e)->partial);
    bad = raw;
    bad[bad.rfind("PK\x01\x02")] = 'x';  // the last record of the list
    Put(P(L"bad6.zip"), bad);
    f = OpenZip(P(L"bad6.zip"), &e);
    CHECK(f && f->partial);
    Dir(P(L"outPartial"));
    Progress p6;
    CHECK(!ExtractItems(P(L"bad6.zip"), {L""}, P(L"outPartial"), h, p6).note.empty());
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
            if (kind) bad[i + 10] = 12;  // BZip2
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

static const char k_deflate64[] =
    "504b03041500000009005394905d2c9dee788d040000d3b0010005000000612e62696e001701e8fec67e816b4bfbe2fb54f6bddf7c1ce18701bf31de"
    "56720f4767668759aa883c59ea56137bd285a1d83c54552f37ae655bda027998cce31a768e5fd9998f1f3f36ee43784d0dfabea6dae4868edc296d4e"
    "ff56e17020fb8fb1580590c509dc53cdaa3b489952d3529d069feab5c206139849b2011eac3288319c52469571368f57f6391d16fa8874f5987c175c"
    "41bb6d718e0f7059c7011b2f333d91c01da50d0dab338d7e5e8f3ee66874a63ab1c39311a864c7dbcae060e1f3bf090067a2e325a0213187d562c5a8"
    "4f7e2e096b949fb06da99e5a0b467080b6cf470ca6a52ad8acfba0ebb779247223924880c5a6a785b7d78c90e4ab63445266e39c3325f95eaaba7360"
    "5d4b717ebea98c571971c3ca5ee52a33ac88514a5b585d9a9e322bf37d7e98d302d9c0a34cdf774f724d1cf100a0110f463c0068c483110f463c18f1"
    "00a0110f463c18f160c483110f463c18f100401e1c080000000000f9bf16825eafd7ebf57abd5eafd7ebf57ac88303010000000020ffd742d0ebf57a"
    "bd5eafd7ebf57abd5eafd7ebf57abd5eafd7ebf57abd1ef2e0400000000000c8ffb510f47abd5eafd7ebf57abd5eafd7ebf57abd5eafd7ebf57abd5e"
    "afd7ebf57abd5eafd7ebf57abd5eafd7ebf57abd5eafd7ebf57a3de4c181000000000090ff6b21e8f57abd5eafd7ebf57abd5eafd7ebf57abd5eafd7"
    "ebf57abd5eafd7ebf57abd5eafd7ebf57abd5eafd7ebf57abd5eafd7ebf57abd5eafd7ebf57abd5eafd7ebf57abd5eafd7ebf57abd5eafd7ebf57abd"
    "5eafd7ebf57abd5eafd7ebf57abd5eafd7ebf57abd5e4fb9f7d213020000705c36b64633b3318f3c8603079636e63d6f665849c923ad276b518969b5"
    "9643ea904ad8caa2b2955e33d968d39469696bccc64cd290e2908d83c9d4814fe1c0effffb227f3e3e3e3e3e3e3e3e3e3e3e3e3e3e3e3e3e3e3e3e3e"
    "3e3e3e3e3e3e3e3e3e3e3e3e3e3ebebfdc93dcf329bbc73e8e458c3c7c9f3367a020a023e45d64c6941dc94905d18d85eba28723a765bfc8afe95d17"
    "7160f9aadb8987fbc667953f1d9c75b6f8d89b8a92791b577edd726e4fd0687b5ddfd085e2fe25a97b7f470ea4cd1f2b693938a1b42bb07fffb3c6b5"
    "3b2bc25f865f9f58357ceff1c469e5bbee06cc6d5e51185219befd6afaca92a891d5c1d3470b337f94e7cc38b2a92d35bd784a5a7477c0ece5a1eb2f"
    "3d0aae0d0a6a0abd981b53b2e1f3f1ccba352d9d97a7d62774bfedf9103bf0bd23705cf2cdc1c5d50b420a5ec575d5c7c5f3783c1e8fc7e3f1783c1e"
    "8fc7e3f1783c1e8fc7e3f1783c1e8fc7e3f1783c1e8fc7e3f1783c1e8fc7e3f1783c1e8fc7e3f1783c1e8fc7e3f1783c1e8fc7e3f1783c1e8fc7e3f1"
    "783c1e8fc7e3f1783c1e8fc7e3f1783c1e8fc7e3f1783c1e8fc7e3f1783c1e8fc7e3f1783c1e8fc7e3f1783c1e8fc7e3f1783c1e8fc7e3f1783c1e8f"
    "c7e3f178bc7fc0fff241b72f775960ca95aa3ba90d370e4dda9e9677fff98ec975b54b7b9bc7aabfb4662dca5858b633afabee567eebeba2d2a1a6f8"
    "ade1498395a18b7fc5343e381d7b74777a6e7b4351d4ccf4ce9e984f4b439b0bc3926ab2cf24275c3bf1ed54e4e6eae0b0aef13fdbcab6259e4cf803"
    "504b01023f001500000009005394905d2c9dee788d040000d3b00100050024000000000000002000000000000000612e62696e0a0020000000000001"
    "0018006068f1aa408ddd0100000000000000000000000000000000504b0506000000000100010057000000b00400000000";
static const char k_deflate64_aes[] =
    "504b03043300010063005394905d00000000a9040000d3b0010005000b00612e62696e0199070002004145030900576214b15470b53284190bf2e87d"
    "ec83218fd8ad75ffe1a21a51081a31a7095899d2cda397bd31e057d60e0f3f9059d47f793bae945a10ed6e9144aef2ad60b62e0f77dcf7a445bbb785"
    "8d4978687bd97dea9019ea541c6b043cf76685d5725ea7d69fd723f8366b70d8b15902d1ae920b2cb3c496620b777b36c019043b06e3ded44173a22b"
    "fc88a8dead369dafef3cb940ff09fa1c9d3341bd78270f67188f9b44041447d4c5cf92ddb38f364030941f9159836378063d09c5d560c028d3591262"
    "30767511cfc0c2abed17682bffe05c28184d8aca965a2ad1d010329638d105d91ea2b48fa8e76f03fb44aaa1be943f91ed127b41563610c277260ea1"
    "c31e17b6f03fb168ae2450cffbd2b4678c93b0d471c7393404493601a872e814b491f53622a4194d575c586d7dcdd571ed18f76cfeaed61426bd2a92"
    "c52f28b8d10c7ab545d828089c42cc37aec473cccae8ae2b5add7186a6911dc231cff45d6f17dcce78a03387995d8c0e8a02251c3f2c795d712023ec"
    "831fe2b4a54a2eafb153a98d448742b7db0a2791998eae7f584f722977be9d9ed0af44d1b63509b8bfc807bb839f87e385a5b572b1b54be8dc61c0ae"
    "14c717a5cfd8dfcb80f7c90a18be6a6d13f65687214cf2f4d689df39f865b8835ad113b1b04e8a266e101e2dd9b72b69c5a52cab2ed3e8fc1e757e44"
    "a3dced2b274810256a2ea4a57da1ba803c0d35f02228e41b70d5e575cc1037cf2e0a51b1c984fe5ac4a6050001b1a25a97b6b75a366dd748191d2962"
    "da4062e9d3f4a4feaef4608cfbb14bcd6d5ba7d258014bce066ec6c101a9c6badcd8ae49b33021df5b3d6b3c59738b6d08d1c72619673ec141ffd0d8"
    "216ae080e78eab391503ba7c22141237911b3af40eee19c543510c2de4d24a47d05a52ead0b4bdc296cce1ff2f7faaa172190aabadbc6e71f1966cd1"
    "c65bd087ae4017a1e121fab1d89e86e3720e70df1ca29adc755c7b5ea72cd70b42217d445ca2f9475ad62052ffb2c05b11ceb71a5164d3e438ec8965"
    "835c08d3e065beef74c311a68578496f9d2ae36695822edcd4f576fd06b297a4ecc4877223ab9c57d92598f0797501a42baa5e5e8e66964093c6f423"
    "2fda692ff0a08f10d4f643ca8088e58abea2e3867fb76a261452bcf5a2a49b850c014c513139cf284e86addedcd5bd28fa4cf6d71ff9e60ae0017ac0"
    "bbf36032a65c30ba6416f5a0dd1dcec02646069fe75e87bf7568144db5a252b6709f263783654e81c53bee24272bffc66e6050c9706f6dfabadac1c6"
    "20d3d9e08eb0c52ee2dcfcc026716b0ee498948661d0e50380178573a2badf0678ee7d80e6d8a87f0c465eb02a45254cacf26657e9cdfe15a6b503d3"
    "b2186d44315f0f5572d2913f00e23827890d0f221928f1a5f3ae4af1c228e248b12ddc0897de9f8c8f2c59cfa89fe67ee777cadb42f5473049cb4479"
    "3a2e4225cca1692671610ea573e83693a83a1ed4916dee12430cfdbb9892ccb4022312a857a1a5174b0b4b268a53900596643c0f59be7372c06611c7"
    "14027a165bee4ceb62f4c66fa67c6511ba9a53ade3c75141381976136a7ae81f004703bb06f5fec014e2363bae92ec14b0fabd2791c2b1b900e5e23a"
    "a9de7a6d6d296f817b3367824c6afd92a9e3928e2d233ef9aabbb6fbff11a0a6febc0fae8590b3504b01023f003300010063005394905d00000000a9"
    "040000d3b0010005002f000000000000002000000000000000612e62696e0a00200000000000010018006068f1aa408ddd0100000000000000000000"
    "0000000000000199070002004145030900504b0506000000000100010062000000d70400000000";
// Both made with 7-Zip 26.06. The file has repeats that are longer and further apart than Deflate can tell.
static void TestDeflate64() {
    std::string noise, text;
    for (unsigned i = 0, x = 1; i < 300; ++i) { x = (x * 1103515245u + 12345u) & 0x7FFFFFFF; noise += (char)(x >> 16); }
    text = noise + std::string(70000, 'a') + noise.substr(0, 200);
    for (int i = 0; i < 20000; ++i) text += "bc";
    text += noise + "end";
    Hooks h = Quiet(Choice::KeepBoth);
    h.password = [](const wstring&, bool wrong, wstring& pw) { pw = L"pass 1"; return wrong ? Choice::Cancel : Choice::Retry; };
    int dir = 0;
    wstring to;
    auto run = [&](const std::string& zip) {
        to = P(L"d64_") + std::to_wstring(++dir);
        Put(to + L".zip", zip);
        Progress p;
        return ExtractItems(to + L".zip", {L""}, to, h, p);
    };
    for (auto* k : {k_deflate64, k_deflate64_aes}) {
        auto r = run(Unhex(k));
        CHECK(r.done == 1 && !r.skipped && Get(to + L"\\a.bin") == text);
    }
    // Any damage is noticed and leaves nothing behind.
    const std::string raw = Unhex(k_deflate64);
    const size_t data = 30 + (unsigned char)raw[26], packed = (unsigned char)raw[18] + 256 * (unsigned char)raw[19];
    for (size_t i = 0; i < packed; i += 7) {
        std::string bad = raw;
        bad[data + i] ^= 1 << i % 8;
        auto r = run(bad);
        if (r.done && Get(to + L"\\a.bin") == text) continue;  // unused bits at the end
        CHECK(!r.done && r.skipped == 1 && r.note.find(L"손상된") == 0 && !Has(to + L"\\a.bin"));
    }
    // The decoder by itself: pieces of one byte, a cut-off end, and noise.
    auto unpack = [](const std::string& in, size_t piece, std::string& out) {
        size_t at = 0;
        out.clear();
        return Inflate64([&](const unsigned char*& d, size_t& n) {
                             d = (const unsigned char*)in.data() + at;
                             at += n = std::min(piece, in.size() - at);
                             return n > 0;
                         },
                         [&](const unsigned char* d, size_t n) { out.append((const char*)d, n); return out.size() < 10000000; });
    };
    std::string out;
    const std::string body = raw.substr(data, packed);
    CHECK(unpack(body, 1, out) && out == text);
    for (size_t n = 0; n + 1 < packed; n += 5) CHECK(!unpack(body.substr(0, n), 1000, out));
    for (int i = 0; i < 20000; ++i) {
        srand(i);
        std::string junk;
        for (int k = rand() % 200; k-- > 0;) junk += (char)rand();
        unpack(junk, 64, out);
    }
}

// Everything in an archive, as path -> content; a folder ends with '\'.
static std::map<wstring, std::string> All(const wstring& zip) {
    std::map<wstring, std::string> m;
    DWORD e = 0;
    auto z = OpenZip(zip, &e);
    if (!z) { m[L"error"] = std::to_string(e); return m; }
    for (auto& x : z->entries) {
        if (x.dir) { m[x.path + L"\\"]; continue; }
        std::string s;
        DWORD err = ReadZipFile(zip, x.path, 1 << 30, s);
        m[x.path] = err ? "error " + std::to_string(err) : s;
    }
    return m;
}

static void TestZipEdit() {
    Dir(P(L"e")); Dir(P(L"e\\d")); Dir(P(L"e\\d\\sub")); Dir(P(L"e2")); Dir(P(L"e2\\d"));
    Put(P(L"e\\a.txt"), "old a");
    Put(P(L"e\\d\\b.txt"), "old b");
    Put(P(L"e\\d\\sub\\c.txt"), std::string(300000, 'c'));
    Put(P(L"e2\\a.txt"), "new a, longer");
    Put(P(L"e2\\한글.txt"), "한글 내용");
    Put(P(L"e2\\d\\B.TXT"), "new b");
    Put(P(L"e2\\d\\n.txt"), "n");
    const wstring zip = P(L"edit.zip");
    Hooks skip = Quiet(Choice::Skip), over = Quiet(Choice::Overwrite), both = Quiet(Choice::KeepBoth), stop = Quiet(Choice::Cancel);
    Progress p0;
    PackItems({P(L"e\\a.txt"), P(L"e\\d")}, zip, skip, p0);
    const std::string first = Get(zip), c = std::string(300000, 'c');
    const std::map<wstring, std::string> start{{L"a.txt", "old a"}, {L"d\\", ""}, {L"d\\b.txt", "old b"}, {L"d\\sub\\", ""}, {L"d\\sub\\c.txt", c}};
    CHECK(All(zip) == start);

    // adding; a folder that exists is filled, not replaced
    Progress p;
    auto r = AddToZip({P(L"e2\\한글.txt")}, zip, L"", skip, p);
    CHECK(r.done == 1 && !r.skipped && r.undo.steps.empty() && p.bytes == p.totalBytes && p.items == p.totalItems);
    auto want = start;
    want[L"한글.txt"] = "한글 내용";
    CHECK(All(zip) == want);
    r = AddToZip({P(L"e2\\한글.txt"), P(L"e2\\d")}, zip, L"d\\sub", skip, p);
    want[L"d\\sub\\한글.txt"] = "한글 내용";
    want[L"d\\sub\\d\\"];
    want[L"d\\sub\\d\\B.TXT"] = "new b";
    want[L"d\\sub\\d\\n.txt"] = "n";
    CHECK(r.done == 3 && All(zip) == want);

    // the same name
    Put(zip, first);
    Progress q1;
    r = AddToZip({P(L"e2\\a.txt"), P(L"e2\\d")}, zip, L"", skip, q1);
    want = start;
    want[L"d\\n.txt"] = "n";
    CHECK(r.done == 1 && r.skipped == 2 && All(zip) == want && q1.bytes == q1.totalBytes);
    Put(zip, first);
    Progress q2;
    r = AddToZip({P(L"e2\\a.txt"), P(L"e2\\d")}, zip, L"", over, q2);
    want[L"a.txt"] = "new a, longer";
    want.erase(L"d\\b.txt");
    want[L"d\\B.TXT"] = "new b";
    CHECK(r.done == 3 && r.overwritten == 2 && All(zip) == want && q2.bytes == q2.totalBytes);
    CHECK(Get(zip).find("old a") == std::string::npos);
    Put(zip, first);
    r = AddToZip({P(L"e2\\a.txt"), P(L"e2\\d")}, zip, L"", both, p);
    want = start;
    want[L"a (2).txt"] = "new a, longer";
    want[L"d\\B (2).TXT"] = "new b";
    want[L"d\\n.txt"] = "n";
    CHECK(r.done == 3 && All(zip) == want);
    Put(zip, first);
    r = AddToZip({P(L"e2\\a.txt")}, zip, L"", stop, p);
    CHECK(r.cancelled && Get(zip) == first);
    // a file against a folder: never replaced
    Dir(P(L"e3")); Dir(P(L"e3\\a.txt"));
    Put(P(L"e3\\a.txt\\x"), "x");
    Put(P(L"e3\\d"), "file d");
    r = AddToZip({P(L"e3\\a.txt"), P(L"e3\\d")}, zip, L"", over, p);
    CHECK(!r.done && r.skipped == 3 && Get(zip) == first);
    r = AddToZip({P(L"e3\\a.txt"), P(L"e3\\d")}, zip, L"", both, p);
    want = start;
    want[L"a.txt (2)\\"];
    want[L"a.txt (2)\\x"] = "x";
    want[L"d (2)"] = "file d";
    CHECK(r.done == 2 && All(zip) == want);
    // the new file cannot be read: the old one stays
    Put(zip, first);
    HANDLE lock = CreateFileW(P(L"e2\\a.txt").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    r = AddToZip({P(L"e2\\a.txt"), P(L"e2\\한글.txt")}, zip, L"", over, p);
    want = start;
    want[L"한글.txt"] = "한글 내용";
    CHECK(r.done == 1 && r.skipped == 1 && !r.overwritten && All(zip) == want);
    Put(zip, first);
    r = AddToZip({P(L"e2\\a.txt")}, zip, L"", over, p);
    CHECK(!r.done && r.skipped == 1 && Get(zip) == first);
    CloseHandle(lock);
    // into itself, and with the folder around it
    r = AddToZip({zip}, zip, L"", over, p);
    CHECK(!r.done && !r.note.empty() && Get(zip) == first);

    // removing
    r = RemoveFromZip(zip, {L"A.TXT"}, skip, p);
    want = start;
    want.erase(L"a.txt");
    CHECK(r.done == 1 && All(zip) == want);
    r = RemoveFromZip(zip, {L"d\\sub"}, skip, p);
    CHECK((r.done == 1 && All(zip) == std::map<wstring, std::string>{{L"d\\", ""}, {L"d\\b.txt", "old b"}}));
    r = RemoveFromZip(zip, {L"d\\b.txt", L"none"}, skip, p);
    CHECK((r.done == 1 && r.skipped == 1 && All(zip) == std::map<wstring, std::string>{{L"d\\", ""}}));
    r = RemoveFromZip(zip, {L"d"}, skip, p);
    CHECK(r.done == 1 && All(zip).empty() && Get(zip).size() == 22);
    r = AddToZip({P(L"e2\\a.txt")}, zip, L"new\\place", skip, p);  // also into an empty one
    CHECK((r.done == 1 && All(zip) == std::map<wstring, std::string>{{L"new\\place\\a.txt", "new a, longer"}}));
    r = RemoveFromZip(zip, {L"new\\place\\a.txt"}, skip, p);  // a folder known only from its file stays
    CHECK((r.done == 1 && All(zip) == std::map<wstring, std::string>{{L"new\\place\\", ""}}));

    // made by others: encrypted, Deflate64, a comment, data in front, old Korean names, the mark of the Internet
    const std::string foreign = Unhex(k_deflate64_aes);
    Put(zip, foreign);
    auto names = All(zip);
    size_t files = names.size();
    r = AddToZip({P(L"e2\\a.txt")}, zip, L"", skip, p);
    CHECK(r.done == 1 && r.note.find(L"암호") != std::wstring::npos);
    auto after = All(zip);
    CHECK(after.size() == files + 1 && after[L"a.txt"] == "new a, longer");
    size_t body = foreign.find("PK\1\2");
    CHECK(Get(zip).compare(0, body, foreign, 0, body) == 0);
    r = RemoveFromZip(zip, {L"a.txt"}, skip, p);
    CHECK(Get(zip) == foreign);  // byte for byte as it was
    std::string odd = first;
    Swap(odd, "b.txt", "\xB0\xA1.xt");  // CP949 without the mark for UTF-8
    for (size_t i = 0; (i = odd.find("PK", i)) != std::string::npos; i += 4)
        if (odd[i + 2] == 1 || odd[i + 2] == 3) odd[i + (odd[i + 2] == 1 ? 9 : 7)] &= ~8;
    odd[odd.size() - 2] = 7;
    odd = "stub" + odd + "comment";
    Put(zip, odd);
    Put(zip + L":Zone.Identifier", "[ZoneTransfer]\r\nZoneId=3\r\n");
    auto before = All(zip);
    if (GetOEMCP() == 949) CHECK(before.count(L"d\\가.xt"));
    r = AddToZip({P(L"e2\\a.txt")}, zip, L"x", skip, p);
    CHECK(r.done == 1 && Get(zip + L":Zone.Identifier").find("ZoneId=3") != std::string::npos);
    r = RemoveFromZip(zip, {L"x"}, skip, p);
    CHECK(r.done == 1 && Get(zip) == odd && All(zip) == before);

    // what must not be touched
    SetFileAttributesW(zip.c_str(), FILE_ATTRIBUTE_READONLY);
    r = RemoveFromZip(zip, {L"a.txt"}, skip, p);
    SetFileAttributesW(zip.c_str(), FILE_ATTRIBUTE_NORMAL);
    CHECK(!r.done && !r.note.empty() && Get(zip) == odd);
    lock = CreateFileW(zip.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);  // cannot be replaced
    r = RemoveFromZip(zip, {L"a.txt"}, skip, p);
    CHECK(!r.done && r.skipped == 1);
    CloseHandle(lock);
    CHECK(Get(zip) == odd);
    Progress halt;
    halt.cancel = true;
    r = RemoveFromZip(zip, {L"a.txt"}, skip, halt);
    CHECK(r.cancelled && !r.done && Get(zip) == odd);
    r = AddToZip({P(L"e2\\a.txt")}, P(L"e2\\a.txt"), L"", skip, p);
    CHECK(!r.done && Get(P(L"e2\\a.txt")) == "new a, longer");

    // damaged archives: refused and left alone, or changed without harm to the other files
    Put(zip, first);
    const size_t cd = first.find("PK\1\2");
    int refused = 0;
    for (int i = 0; i < 200; ++i) {
        srand(i);
        std::string s = first;
        for (int k = 0; k < 1 + i % 3; ++k) s[cd + (rand() * 32768u + rand()) % (s.size() - cd)] = (char)rand();
        if (i % 10 == 0) s.resize(rand() % s.size());
        Put(zip, s);
        before = All(zip);
        r = RemoveFromZip(zip, {L"a.txt"}, skip, p);
        if (!r.done) { ++refused; CHECK(Get(zip) == s); continue; }
        before.erase(L"a.txt");
        CHECK(All(zip) == before);
    }
    CHECK(refused > 15 && refused < 200);
    WIN32_FIND_DATAW fd;
    CHECK(FindFirstFileW(P(L"~hdir*").c_str(), &fd) == INVALID_HANDLE_VALUE);
}

// Which two the compare commands take: from all the panels together, given from left to right.
static void TestPickTwo() {
    using V = std::vector<std::vector<std::wstring>>;
    auto is = [](PickedTwo p, size_t n, const wchar_t* l, const wchar_t* r) { return p.count == n && p.left == l && p.right == r; };
    CHECK(is(PickTwo(V{{}, {}}), 0, L"", L"") && is(PickTwo(V{}), 0, L"", L""));
    CHECK(is(PickTwo(V{{L"a"}, {}}), 1, L"a", L"") && is(PickTwo(V{{}, {}, {L"b"}, {}}), 1, L"b", L""));  // one alone: on the left
    CHECK(is(PickTwo(V{{L"a", L"b"}, {}}), 2, L"a", L"b") && is(PickTwo(V{{}, {L"a", L"b"}}), 2, L"a", L"b"));
    CHECK(is(PickTwo(V{{L"a"}, {L"b"}}), 2, L"a", L"b") && is(PickTwo(V{{L"a"}, {}, {}, {L"d"}}), 2, L"a", L"d"));  // panels 1 and 4
    CHECK(is(PickTwo(V{{L"a"}, {L"c"}, {L"b"}}), 3, L"", L"") && PickTwo(V{{L"a", L"b", L"c"}}).count == 3);
}

int wmain() {
    SetLanguage(L"ko");
    TestPickTwo();  // the notes are looked at below
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    root = NormalizePath(tmp) + L"\\hdir_tools_" + std::to_wstring(GetCurrentProcessId());
    Dir(root);
    TestSearch();
    TestRename();
    TestCompare();
    TestCompareLines();
    TestCheckAgain();
    TestPickRows();
    TestZip();
    TestZipPassword();
    TestDeflate64();  // after it, for this one tells the program a password
    TestZipEdit();
    Wipe(root);
    CHECK(!Has(root));
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
