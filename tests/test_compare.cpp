// Text comparison, on files in a new folder under %TEMP%.
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <string>

#include "core/path_util.h"
#include "core/text_diff.h"

using namespace core;
using std::wstring;
using Lines = std::vector<wstring>;
static int fails = 0, checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++fails; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static std::atomic<bool> stop{false};
static wstring root;
static wstring P(const wchar_t* s) { return root + L"\\" + s; }
static void Put(const wstring& p, const std::string& t) {
    HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD n = 0;
    WriteFile(h, t.data(), (DWORD)t.size(), &n, nullptr);
    CloseHandle(h);
}
static Lines Each(const wchar_t* s) { Lines v; for (; *s; ++s) v.push_back(wstring(1, *s)); return v; }
// "a" both, "-a" left, "+a" right, "~ab" changed
static wstring Show(const Lines& a, const Lines& b, DiffOptions o = {}) {
    wstring r;
    for (auto& d : DiffLines(a, b, o, stop)) {
        if (d.same) r += a[d.left];
        else if (d.left < 0) r += L"+" + b[d.right];
        else if (d.right < 0) r += L"-" + a[d.left];
        else r += L"~" + a[d.left] + b[d.right];
    }
    return r;
}
// Every line once and in order, and equal where it says so. Returns the number of equal ones.
static int Valid(const Lines& a, const Lines& b) {
    int i = 0, j = 0, same = 0;
    for (auto& d : DiffLines(a, b, {}, stop)) {
        if (d.left >= 0 && d.left != i++) return -1;
        if (d.right >= 0 && d.right != j++) return -1;
        if (d.left < 0 && d.right < 0) return -1;
        if (d.same) {
            if (d.left < 0 || d.right < 0 || a[d.left] != b[d.right]) return -1;
            ++same;
        }
    }
    return i == (int)a.size() && j == (int)b.size() ? same : -1;
}

static void TestLines() {
    CHECK(Show(Each(L"abc"), Each(L"abc")) == L"abc");
    CHECK(Show({}, {}).empty() && Show({}, Each(L"ab")) == L"+a+b" && Show(Each(L"ab"), {}) == L"-a-b");
    CHECK(Show(Each(L"abcd"), Each(L"abxcd")) == L"ab+xcd");
    CHECK(Show(Each(L"abcd"), Each(L"acd")) == L"a-bcd");
    CHECK(Show(Each(L"abcd"), Each(L"abxd")) == L"ab~cxd");
    // The line that looks alike is put beside, not the first one.
    CHECK(Show({L"s", L"int count = 1;", L"e"}, {L"s", L"// new", L"int count = 2;", L"e"}) == L"s+// new~int count = 1;int count = 2;e");
    const Lines p{L"A  b"}, q{L"a b"};
    CHECK(Show(p, q) == L"~A  ba b" && Show(p, q, {true, false}) == L"~A  ba b" && Show(p, q, {true, true}) == L"A  b");

    bool ok = true;  // against the plain table method, on random lines
    for (int seed = 0; seed < 4000; ++seed) {
        srand(seed);
        Lines a, b;
        int n = rand() % 14, m = rand() % 14, letters = 2 + rand() % 5;
        for (int i = 0; i < n; ++i) a.push_back(wstring(1, (wchar_t)(L'a' + rand() % letters)));
        for (int i = 0; i < m; ++i) b.push_back(wstring(1, (wchar_t)(L'a' + rand() % letters)));
        int t[16][16] = {};
        for (int i = n; i-- > 0;)
            for (int j = m; j-- > 0;) t[i][j] = a[i] == b[j] ? t[i + 1][j + 1] + 1 : std::max(t[i + 1][j], t[i][j + 1]);
        ok = ok && Valid(a, b) == t[0][0];
    }
    CHECK(ok);

    srand(7);  // past the limit of the exact method, and lopsided
    Lines a, b;
    for (int i = 0; i < 60000; ++i) { a.push_back(std::to_wstring(rand() % 50)); b.push_back(std::to_wstring(rand() % 50)); }
    ULONGLONG t = GetTickCount64();
    CHECK(Valid(a, b) > 5000);
    CHECK(Valid({L"7"}, b) == 1 && Valid(b, {L"7"}) == 1);
    Lines c;
    for (int i = 0; i < 300000; ++i) c.push_back(L"line " + std::to_wstring(i));
    Lines d = c;
    for (int i = 0; i < 300000; i += 100) d[i] += L"x";
    d.erase(d.begin() + 1000, d.begin() + 2000);
    CHECK(Valid(c, d) == 300000 - 3000 - 990);
    t = GetTickCount64() - t;
    printf("large comparisons: %d ms\n", (int)t);
    CHECK(t < 20000);
    stop = true;
    CHECK(DiffLines(c, d, {}, stop).empty());
    stop = false;
}

static void TestWords() {
    auto cut = [](const wstring& s, const std::vector<Span>& v) {
        wstring r;
        for (auto& p : v) r += L"[" + s.substr(p.from, p.to - p.from) + L"]";
        return r;
    };
    auto is = [&](const wstring& a, const wstring& b, const wstring& x, const wstring& y, DiffOptions o = {}) {
        std::vector<Span> l, r;
        DiffWords(a, b, o, l, r);
        return cut(a, l) == x && cut(b, r) == y;
    };
    CHECK(is(L"int count = 1;", L"int total = 1;", L"[count]", L"[total]"));
    CHECK(is(L"f(a)", L"f(a, b)", L"", L"[, b]"));
    CHECK(is(L"파일을 지운다", L"파일을 옮긴다", L"[지운다]", L"[옮긴다]"));
    CHECK(is(L"a  B", L"a b", L"", L"", {true, true}));
    CHECK(is(L"", L"x", L"", L"[x]"));
}

static void TestFiles() {
    Put(P(L"u.txt"), "\xEF\xBB\xBF\xEA\xB0\x80\r\nb\r\n");  // the syllable "ga" in UTF-8 with a mark
    Put(P(L"k.txt"), "\xB0\xA1\nb");                        // the same in CP949
    Put(P(L"n.bin"), std::string("ab\0\0cd", 6));
    Put(P(L"m.bin"), std::string("ab\0\0cX", 6));
    Put(P(L"e.txt"), "");
    auto c = CompareTexts(P(L"u.txt"), P(L"k.txt"), {}, stop);
    CHECK(c.compared && c.bytes == 0 && c.rows.size() == 2 && c.rows[0].same && c.rows[1].same);
    CHECK(c.left.enc == Encoding::Utf8 && c.right.enc == Encoding::Cp949 && c.left.lines[0] == L"가");
    c = CompareTexts(P(L"n.bin"), P(L"m.bin"), {}, stop);
    CHECK(!c.compared && c.bytes == 0 && c.at == 5 && !c.left.problem.empty());
    CHECK(CompareTexts(P(L"n.bin"), P(L"n.bin"), {}, stop).bytes == 1);
    c = CompareTexts(P(L"none"), P(L"u.txt"), {}, stop);
    CHECK(!c.compared && c.bytes == -1 && !c.left.problem.empty() && c.right.problem.empty());
    c = CompareTexts(P(L"e.txt"), P(L"k.txt"), {}, stop);
    CHECK(c.compared && c.rows.size() == 2 && c.rows[0].left == -1);
}

int wmain() {
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    root = NormalizePath(tmp) + L"\\hdir_compare_" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(root.c_str(), nullptr);
    TestLines();
    TestWords();
    TestFiles();
    for (auto* s : {L"u.txt", L"k.txt", L"n.bin", L"m.bin", L"e.txt"})
        DeleteFileW(P(s).c_str());
    CHECK(RemoveDirectoryW(root.c_str()));
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
