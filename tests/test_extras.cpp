// Git status, Hangul documents, disk usage and code colours, on real files in a new folder under
// %TEMP%. With file names as arguments: prints how much text each document gives, not the text.
#include <windows.h>
#include <objbase.h>
#include <ole2.h>
#include <zlib.h>

#include <algorithm>
#include <cstdio>
#include <set>
#include <string>

#include "core/disk_usage.h"
#include "core/document.h"
#include "core/git_status.h"
#include "core/highlight.h"
#include "core/path_util.h"
#include "core/search.h"
#include "core/text_file.h"
#include "core/zip.h"

using namespace core;
using std::wstring;
static int fails = 0, checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++fails; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static wstring root;
static wstring P(const wchar_t* s) { return root + L"\\" + s; }
static void Put(const wstring& p, const std::string& text) {
    HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD n = 0;
    WriteFile(h, text.data(), (DWORD)text.size(), &n, nullptr);
    CloseHandle(h);
}
static void Dir(const wstring& p) { CreateDirectoryW(p.c_str(), nullptr); }
static bool Has(const wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
static void Wipe(const wstring& d) {  // never follows links
    WIN32_FIND_DATAW f;
    HANDLE h = FindFirstFileW((d + L"\\*").c_str(), &f);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(f.cFileName, L".") || !wcscmp(f.cFileName, L"..")) continue;
            wstring p = d + L"\\" + f.cFileName;
            SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
            if (!(f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW(p.c_str());
            else if (f.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) RemoveDirectoryW(p.c_str());
            else Wipe(p);
        } while (FindNextFileW(h, &f));
        FindClose(h);
    }
    RemoveDirectoryW(d.c_str());
}
static std::string U8(const wstring& w) {
    std::string s(WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr), 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), (int)s.size(), nullptr, nullptr);
    return s;
}

// ---- Git ----

static wchar_t Mark(const GitInfo& g, const wchar_t* name) {
    auto i = g.marks.find(name);
    return i == g.marks.end() ? L'-' : i->second;
}
static void TestGit() {
    auto Z = [](std::string s) { std::replace(s.begin(), s.end(), '|', '\0'); return s; };
    GitInfo g;
    ParseGitStatus(Z("## main...origin/main [ahead 2, behind 13]| M src/a.cpp|?? new/|?? x.txt|A  src/deep/b.cpp|UU src/c.cpp| D gone.txt|"), L"", g);
    CHECK(g.branch == L"main" && g.ahead == 2 && g.behind == 13 && g.changed == 6 && !g.allNew);
    CHECK(Mark(g, L"src") == L'!' && Mark(g, L"new") == L'?' && Mark(g, L"x.txt") == L'?' && Mark(g, L"gone.txt") == L'M');
    g = {};
    ParseGitStatus(Z("## No commits yet on dev| M src/a.cpp|A  src/deep/b.cpp|M  srcs/z|"), L"Src", g);
    CHECK(g.branch == L"dev" && Mark(g, L"a.cpp") == L'M' && Mark(g, L"deep") == L'*' && g.marks.size() == 2);
    g = {};
    ParseGitStatus(Z("## feature/x-1...up/x [gone]|?? build/|"), L"build\\out", g);
    CHECK(g.branch == L"feature/x-1" && g.allNew && g.marks.empty());

    std::atomic<bool> stop{false};
    wstring r = P(L"저장소");
    Dir(r);
    CHECK(ReadGit(r, stop).root.empty());
    // Nothing on the network is looked at because a file says so. This server does not exist; a try would take seconds.
    ULONGLONG start = GetTickCount64();
    for (auto at : {"//hdir.invalid/a", "\\\\hdir.invalid\\a", "/\\hdir.invalid/a"}) {
        Put(r + L"\\.git", std::string("gitdir: ") + at + "\n");
        CHECK(ReadGit(r, stop).root.empty());
    }
    Dir(r + L"\\%TEMP%");
    Put(r + L"\\%TEMP%\\HEAD", "ref: refs/heads/odd\n");
    Put(r + L"\\.git", "gitdir: %TEMP%\n");
    CHECK(ReadGit(r, stop).branch == L"odd");
    Put(r + L"\\%TEMP%\\commondir", "//hdir.invalid/a\n");
    CHECK(ReadGit(r, stop).branch.empty() && GetTickCount64() - start < 2000);
    for (auto x : {L"\\%TEMP%\\HEAD", L"\\%TEMP%\\commondir", L"\\.git"}) DeleteFileW((r + x).c_str());
    RemoveDirectoryW((r + L"\\%TEMP%").c_str());
    wstring git = L"git -C \"" + r + L"\" -c user.name=t -c user.email=t@example.invalid ";
    if (_wsystem((git + L"init -q -b main").c_str())) { printf("git is missing: those checks were skipped\n"); return; }
    Dir(r + L"\\sub");
    Put(r + L"\\하나.txt", "1");
    Put(r + L"\\sub\\two.txt", "2");
    Put(r + L"\\same.txt", "3");
    CHECK(!_wsystem((git + L"add .").c_str()) && !_wsystem((git + L"commit -q -m one").c_str()));
    g = ReadGit(r, stop);
    CHECK(g.branch == L"main" && g.note.empty() && !g.changed && g.marks.empty());
    _wsystem((git + L"config remote.x.url //hdir.invalid/a").c_str());
    CHECK(ReadGit(r, stop).note.empty());  // the address of a remote does no harm
    _wsystem((git + L"config core.excludesFile //hdir.invalid/a").c_str());
    CHECK(!ReadGit(r, stop).note.empty());
    _wsystem((git + L"config --unset core.excludesFile").c_str());
    Put(r + L"\\.git\\objects\\info\\alternates", "//hdir.invalid/a\n");
    CHECK(!ReadGit(r, stop).note.empty());
    DeleteFileW((r + L"\\.git\\objects\\info\\alternates").c_str());
    Put(r + L"\\하나.txt", "changed");
    Put(r + L"\\sub\\two.txt", "changed");
    Put(r + L"\\fresh.txt", "");
    g = ReadGit(r, stop);
    CHECK(g.changed == 3 && Mark(g, L"하나.txt") == L'M' && Mark(g, L"sub") == L'*' && Mark(g, L"fresh.txt") == L'?' && Mark(g, L"same.txt") == L'-');
    g = ReadGit(r + L"\\sub", stop);
    CHECK(SamePath(g.root, r) && Mark(g, L"two.txt") == L'M');

    // A repository must not be able to start a program by being looked at.
    wstring bait = r + L"\\started.txt";
    _wsystem((git + L"config core.fsmonitor \"sh -c 'echo x > started.txt'\"").c_str());
    g = ReadGit(r, stop);
    CHECK(!Has(bait) && g.changed == 3);
    _wsystem((git + L"config filter.f.clean \"sh -c 'echo x > started.txt; cat'\"").c_str());
    Put(r + L"\\.gitattributes", "* filter=f\n");
    Put(r + L"\\same.txt", "4");
    g = ReadGit(r, stop);
    CHECK(!Has(bait) && g.branch == L"main" && !g.note.empty() && g.marks.empty());
    _wsystem((git + L"-c core.fsmonitor=false status > NUL").c_str());
    CHECK(Has(bait));  // the bait does work when git is run carelessly
}

// ---- Hangul documents ----

static std::string U16(const wstring& w) { return std::string((const char*)w.data(), w.size() * 2); }
static std::string Rec(unsigned tag, unsigned level, const std::string& d) {
    unsigned h = tag | level << 10 | (unsigned)std::min<size_t>(d.size(), 0xFFF) << 20, n = (unsigned)d.size();
    std::string s((char*)&h, 4);
    if (n >= 0xFFF) s.append((char*)&n, 4);
    return s + d;
}
static std::string Cell(unsigned short col, unsigned short row) {
    unsigned short v[8] = {1, 0, 0, 0, col, row, 1, 1};
    return std::string((char*)v, 16);
}
static std::string Deflate(const std::string& in) {
    z_stream s{};
    deflateInit2(&s, 6, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
    std::string out(in.size() + 1000, 0);
    s.next_in = (Bytef*)in.data();
    s.avail_in = (uInt)in.size();
    s.next_out = (Bytef*)out.data();
    s.avail_out = (uInt)out.size();
    deflate(&s, Z_FINISH);
    out.resize(s.total_out);
    deflateEnd(&s);
    return out;
}
static void MakeHwp(const wstring& path, unsigned flags, const std::string& section) {
    IStorage *st = nullptr, *body = nullptr;
    StgCreateStorageEx(path.c_str(), STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, STGFMT_STORAGE, 0, nullptr, nullptr, __uuidof(IStorage), (void**)&st);
    auto stream = [](IStorage* s, const wchar_t* n, const std::string& d) {
        IStream* m = nullptr;
        s->CreateStream(n, STGM_CREATE | STGM_WRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &m);
        m->Write(d.data(), (ULONG)d.size(), nullptr);
        m->Release();
    };
    std::string head(256, 0);
    memcpy(head.data(), "HWP Document File", 17);
    memcpy(head.data() + 36, &flags, 4);
    stream(st, L"FileHeader", head);
    stream(st, L"PrvText", U16(L"미리보기 글자"));
    st->CreateStorage(L"BodyText", STGM_CREATE | STGM_WRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &body);
    stream(body, L"Section0", flags & 1 ? Deflate(section) : section);
    body->Release();
    st->Release();
}
static void TestHwp() {
    wstring ctl(8, L'\0');
    ctl[0] = ctl[7] = 11;
    wstring tab(8, L'\0');
    tab[0] = tab[7] = 9;
    wstring longText(5000, L'가');
    std::string s;
    s += Rec(66, 0, std::string(22, 0)) + Rec(67, 1, U16(L"첫째 줄" + tab + L"탭 뒤\r"));
    s += Rec(66, 0, std::string(22, 0)) + Rec(67, 1, U16(ctl + L"\r"));
    s += Rec(71, 1, " lbt" + std::string(40, 0)) + Rec(77, 2, std::string(20, 0));
    const wchar_t* cells[] = {L"가1", L"나1", L"가2", L"나2"};
    for (int i = 0; i < 4; ++i) {
        s += Rec(72, 2, Cell(i % 2, i / 2)) + Rec(66, 2, std::string(22, 0)) + Rec(67, 3, U16(wstring(cells[i]) + L"\r"));
        if (!i) s += Rec(66, 2, std::string(22, 0)) + Rec(67, 3, U16(L"둘째 문단\r"));
    }
    s += Rec(66, 0, std::string(22, 0));
    s += Rec(66, 0, std::string(22, 0)) + Rec(67, 1, U16(longText + L"끝\r"));
    const std::string want = U8(L"첫째 줄\t탭 뒤\n가1 둘째 문단 | 나1\n가2 | 나2\n\n" + longText + L"끝");
    for (unsigned f : {0u, 1u}) {
        MakeHwp(P(L"문서.hwp"), f, s);
        DocumentText d = ReadHwp(P(L"문서.hwp"));
        CHECK(d.error.empty() && d.text == want);
    }
    {   // open in another program
        HANDLE h = CreateFileW(P(L"문서.hwp").c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        CHECK(ReadHwp(P(L"문서.hwp")).text == want);
        CloseHandle(h);
    }
    MakeHwp(P(L"암호.hwp"), 3, s);
    CHECK(ReadHwp(P(L"암호.hwp")).text.empty() && !ReadHwp(P(L"암호.hwp")).error.empty());
    MakeHwp(P(L"배포.hwp"), 5, s);
    CHECK(ReadHwp(P(L"배포.hwp")).text == U8(L"미리보기 글자") && !ReadHwp(P(L"배포.hwp")).note.empty());
    MakeHwp(P(L"잘림.hwp"), 0, s.substr(0, s.size() / 3));
    CHECK(ReadHwp(P(L"잘림.hwp")).text.find(U8(L"첫째 줄")) == 0);
    Put(P(L"가짜.hwp"), "not a document");
    CHECK(!ReadHwp(P(L"가짜.hwp")).error.empty() && !ReadHwp(P(L"없음.hwp")).error.empty());

    Dir(P(L"x"));
    Dir(P(L"x\\Contents"));
    Put(P(L"x\\Contents\\section0.xml"),
        U8(L"<?xml version=\"1.0\"?><hs:sec xmlns:hp=\"a>b\"><hp:p id=\"1\"><hp:run><hp:t>하나 &amp; &#54620;<hp:tab width=\"1\"/>둘</hp:t></hp:run></hp:p>"
           L"<hp:p><hp:run><hp:tbl><hp:tr><hp:tc><hp:subList><hp:p><hp:run><hp:t>A</hp:t></hp:run></hp:p></hp:subList></hp:tc>"
           L"<hp:tc><hp:subList><hp:p><hp:run><hp:t>B</hp:t></hp:run></hp:p></hp:subList></hp:tc></hp:tr>"
           L"<hp:tr><hp:tc><hp:subList><hp:p><hp:run><hp:t>C</hp:t></hp:run></hp:p></hp:subList></hp:tc></hp:tr></hp:tbl><hp:t/></hp:run></hp:p>"
           L"<hp:p><hp:run><hp:t>끝</hp:t></hp:run></hp:p></hs:sec>"));
    Hooks h;
    Progress p;
    PackItems({P(L"x\\Contents")}, P(L"문서.hwpx"), h, p);
    DocumentText d = ReadHwp(P(L"문서.hwpx"));
    CHECK(d.error.empty() && d.text == U8(L"하나 & 한\t둘\nA | B\nC\n끝"));
    std::string part;
    CHECK(ReadZipFile(P(L"문서.hwpx"), L"contents\\SECTION0.xml", 10, part) == ERROR_FILE_TOO_LARGE && part.empty());

    SearchOptions o;
    o.folder = root;
    o.text = L"둘째 문단";
    std::set<wstring> hits;
    std::atomic<bool> stop{false};
    Search(o, stop, [&](SearchHit&& x) { hits.insert(x.e.name); });
    CHECK(hits == std::set<wstring>({L"문서.hwp", L"잘림.hwp"}));

    TextFile f;
    f.OpenMemory(std::make_shared<const std::string>(want));
    CHECK(f.Line(0).text == L"첫째 줄\t탭 뒤" && !f.binary());
    auto at = f.Find(U8(L"가2 |"), 0, stop);
    CHECK(at != TextFile::npos && f.Line(f.LineStart(at)).text == L"가2 | 나2");
}

// ---- Disk usage and colours ----

static void TestUsage() {
    wstring d = P(L"use");
    Dir(d);
    Dir(d + L"\\a");
    Dir(d + L"\\a\\b");
    Dir(d + L"\\empty");
    Put(d + L"\\1", std::string(100, 'x'));
    Put(d + L"\\a\\2", std::string(1000, 'x'));
    Put(d + L"\\a\\b\\3", std::string(5000, 'x'));
    _wsystem((L"mklink /J \"" + d + L"\\link\" \"" + d + L"\\a\" > NUL").c_str());
    UsageProgress p;
    Usage u = MeasureUsage(d, p);
    CHECK(u.dirs.size() == 4 && u.dirs[0].size == 6100 && u.dirs[0].files == 3 && u.dirs[0].dirs == 3 && !u.unreadable);
    CHECK(p.files == 3 && p.bytes == 6100);
    int kids = 0;
    for (int i = u.dirs[0].child; i >= 0; i = u.dirs[i].next) {
        ++kids;
        if (u.dirs[i].name == L"a") CHECK(u.dirs[i].size == 6000 && u.Path(u.dirs[i].child) == d + L"\\a\\b");
        else CHECK(u.dirs[i].name == L"empty" && !u.dirs[i].size);
    }
    CHECK(kids == 2);
    UsageProgress q;
    q.cancel = true;
    MeasureUsage(d, q);
    UsageProgress z;
    CHECK(MeasureUsage(d + L"\\none", z).unreadable == 1);

    UsageProgress f;
    FolderTotal t = MeasureFolder(d + L"\\a", f);
    CHECK(!t.error && t.size == 6000 && t.files == 2 && !t.unreadable);
    CHECK(MeasureFolder(d + L"\\none", f).error != 0 && MeasureFolder(d, q).error == ERROR_CANCELLED);
}

static std::string Tints(const wchar_t* file, const wstring& line, int& state) {
    std::string s;
    for (Tint t : Highlight(*LanguageFor(file), line, state)) s += ".ksc#"[(int)t];
    return s;
}
static void TestColours() {
    int st = 0;
    CHECK(!LanguageFor(L"a.txt") && !LanguageFor(L"noext") && LanguageFor(L"C:\\x\\CMakeLists.txt") && LanguageFor(L"A.CPP"));
    CHECK(Tints(L"a.cpp", L"int x = 12; // if", st) == "kkk.....##..ccccc");
    CHECK(Tints(L"a.cpp", L"f(\"a\\\"b\") /* go", st) == "..ssssss..ccccc" && st == 1);
    CHECK(Tints(L"a.cpp", L"on */ return", st) == "ccccc.kkkkkk" && st == 0);
    CHECK(Tints(L"a.rs", L"fn f<'a>()", st) == "kk........");
    CHECK(Tints(L"a.py", L"x = \"\"\"doc", st) == "....ssssss" && st == 2);
    CHECK(Tints(L"a.py", L"end\"\"\" # c", st) == "ssssss.ccc" && st == 0);
    CHECK(Tints(L"a.html", L"<a href=\"x\">if</a>", st) == "kk......sssk..kkkk");
    CHECK(st == 0);
    CHECK(Tints(L"a.yaml", L"key: true # no", st) == "kkk..kkkk.cccc");
    CHECK(Tints(L"a.ini", L"[sec]", st) == "kkkkk");
    CHECK(Tints(L"a.sql", L"SELECT 'x'", st) == "kkkkkk.sss");
    CHECK(Tints(L"a.bat", L"rem hi", st) == "cccccc");
    for (auto* f : {L"a.cpp", L"a.py", L"a.html", L"a.yaml", L"a.ps1", L"a.lua", L"a.bat", L"a.css"})  // must end on anything
        for (int seed = 1; seed < 300; ++seed) {
            srand(seed);
            wstring s;
            for (int i = 0; i < 40; ++i) s += L"\"'`/*<>#-\\[] a1:="[rand() % 17];
            int state = seed % 6;
            if (Highlight(*LanguageFor(f), s, state).size() != s.size()) CHECK(false);
        }
}

int wmain(int argc, wchar_t** argv) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (argc > 1) {
        for (int i = 1; i < argc; ++i) {
            DWORD t = GetTickCount();
            DocumentText d = ReadHwp(argv[i]);
            wstring w(MultiByteToWideChar(CP_UTF8, 0, d.text.data(), (int)d.text.size(), nullptr, 0), 0);
            MultiByteToWideChar(CP_UTF8, 0, d.text.data(), (int)d.text.size(), w.data(), (int)w.size());
            int hangul = 0, odd = 0;
            for (wchar_t c : w) { hangul += c >= 0xAC00 && c <= 0xD7A3; odd += (c < 32 && c != 9 && c != 10) || c == 0xFFFD; }
            printf("file %d: %s, %d characters, %d Korean, %d odd, %d lines, %d cell marks, %lu ms\n", i, d.error.empty() ? "ok" : "ERROR", (int)w.size(), hangul, odd,
                   (int)std::count(w.begin(), w.end(), L'\n'), (int)std::count(w.begin(), w.end(), L'|'), GetTickCount() - t);
        }
        return 0;
    }
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    root = NormalizePath(tmp) + L"\\hdir_extras_" + std::to_wstring(GetCurrentProcessId());
    Dir(root);
    TestHwp();
    TestGit();
    TestUsage();
    TestColours();
    Wipe(root);
    CHECK(!Has(root));
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
