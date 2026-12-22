// Text comparison and checksums, on files in a new folder under %TEMP%.
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <string>

#include "core/checksum.h"
#include "core/path_util.h"
#include "core/text_diff.h"
#include "core/text_edit.h"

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
    CHECK(Show(Each(L"abcd"), Each(L"abxd")) == L"ab-c+xd");  // not alike: apart, so that each can be copied on its own
    CHECK(Show({L"a", L"printf(\"x\");", L"7", L"8", L"b"}, {L"a", L"printf(\"y\");", L"e", L"f", L"b"}) == L"a~printf(\"x\");printf(\"y\");-7-8+e+fb");
    CHECK(Show({L"    return a;"}, {L"    delete p;"}) == L"-    return a;+    delete p;");  // the same indent is not enough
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
    c = CompareTexts(P(L"u.txt"), L"", {}, stop);
    CHECK(c.compared && c.rows.size() == 2 && c.rows[0].same && c.rows[1].left == 1 && c.rows[1].right == -1 && c.right.lines.empty());
    c = CompareTexts(P(L"none"), L"", {}, stop);
    CHECK(!c.compared && !c.left.problem.empty());
    c = CompareTexts(P(L"e.txt"), P(L"k.txt"), {}, stop);
    CHECK(c.compared && c.rows.size() == 2 && c.rows[0].left == -1);
}

static std::string Get(const wstring& p) {
    HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    std::string s(1 << 20, 0);
    DWORD n = 0;
    ReadFile(h, s.data(), (DWORD)s.size(), &n, nullptr);
    CloseHandle(h);
    s.resize(n);
    return s;
}
static std::string Bytes(const TextSide& s) { int lost; auto r = TextBytes(s, lost); return lost < 0 ? r : "lost " + std::to_string(lost); }
static TextComparison Load2(const std::string& l, const std::string& r, DiffOptions o = {}) {
    Put(P(L"1.txt"), l);
    Put(P(L"2.txt"), r);
    return CompareTexts(P(L"1.txt"), P(L"2.txt"), o, stop);
}
static std::string Wide(const wstring& s, bool big) {
    std::string r;
    for (wchar_t c : s) { char a = (char)(c & 255), b = (char)(c >> 8); r += big ? b : a; r += big ? a : b; }
    return r;
}
// Every line of both sides once and in order, and the equal ones marked as such.
static bool Sound(const TextComparison& c, DiffOptions o = {}) {
    int l = 0, r = 0;
    if (c.left.lines.size() != c.left.source.size() || c.right.lines.size() != c.right.source.size()) return false;
    for (auto& d : c.rows) {
        if (d.left < 0 && d.right < 0) return false;
        if (d.left >= 0 && d.left != l++) return false;
        if (d.right >= 0 && d.right != r++) return false;
        if (d.same && (d.left < 0 || d.right < 0 || !DiffLines({c.left.lines[d.left]}, {c.right.lines[d.right]}, o, stop)[0].same)) return false;
    }
    return l == (int)c.left.lines.size() && r == (int)c.right.lines.size();
}

static void TestEdits() {
    using Pos = TextEdits::Pos;
    // As long as nothing is changed, the very same bytes
    const std::string odd[] = {"", "a", "a\n", "a\r\nb\rc\n\n", "\xEF\xBB\xBFx\r\n", "ok\n\xFF\xC3(\nend", "\xB0\xA1\r\nb", std::string(40000, 'x') + "\nz",
                               "\xFF\xFE" + Wide(L"a\r\n\xAC00\nb\r", false), "\xFE\xFF" + Wide(L"a\r\n\xAC00", true)};
    for (auto& x : odd) {
        auto c = Load2(x, "q\r\n");
        CHECK(c.compared && Bytes(c.left) == x && Sound(c));
    }
    int side = -1;
    Pos at;
    {   // lines go over one by one, in the encoding and with the line ends of the file they go to
        auto c = Load2("same\n\xEA\xB0\x80 1\nonly\nend\n", "same\r\n\xB0\xA1 2\r\nend\r\nmore");
        TextEdits e(c);
        e.Reset({});
        CHECK(c.right.enc == Encoding::Cp949 && c.rows.size() == 5 && !e.Changed(0) && !e.Changed(1));
        CHECK(!e.CopyRows(0, 1, true));  // equal already
        CHECK(e.CopyRows(1, 2, true) && e.Changed(1) && !e.Changed(0) && Sound(c));
        CHECK(Bytes(c.right) == "same\r\n\xB0\xA1 1\r\nend\r\nmore");
        CHECK(c.rows[2].left == 2 && c.rows[2].right == -1 && e.CopyRows(2, 3, true));
        CHECK(Bytes(c.right) == "same\r\n\xB0\xA1 1\r\nonly\r\nend\r\nmore");
        CHECK(e.CopyRows(4, 5, true) && Bytes(c.right) == "same\r\n\xB0\xA1 1\r\nonly\r\nend\r\n");  // what is not on the left goes
        for (auto& d : c.rows) CHECK(d.same);
        CHECK(Bytes(c.left) == "same\n\xEA\xB0\x80 1\nonly\nend\n");
        e.Saved(1);
        CHECK(!e.Changed(1) && e.Undo(side, at) && side == 1 && e.Changed(1) && e.Redo(side, at) && !e.Changed(1) && !e.Redo(side, at));
        while (e.Undo(side, at)) CHECK(Sound(c));
        CHECK(Bytes(c.right) == "same\r\n\xB0\xA1 2\r\nend\r\nmore" && c.rows.size() == 5);
        CHECK(e.CopyRows(0, 5, false) && Bytes(c.left) == "same\n\xEA\xB0\x80 2\nend\nmore");  // all at once, to the left
        CHECK(e.Undo(side, at) && !e.Undo(side, at) && Bytes(c.left) == "same\n\xEA\xB0\x80 1\nonly\nend\n");
        // Lines taken away from one side, an equal one as well; the other side keeps them
        CHECK(!e.RemoveRows(4, 5, 0) && e.RemoveRows(0, 2, 0) && Bytes(c.left) == "only\nend\n" && Sound(c));
        CHECK(Bytes(c.right) == "same\r\n\xB0\xA1 2\r\nend\r\nmore");
        CHECK(e.Undo(side, at) && side == 0 && Bytes(c.left) == "same\n\xEA\xB0\x80 1\nonly\nend\n" && Sound(c));
        // A character that Korean Windows encoding does not have
        e.Replace(1, {0, 4}, {0, 4}, L"\x00E9");
        int lost = -1;
        TextBytes(c.right, lost);
        CHECK(lost == 0 && SaveText(P(L"2.txt"), c.right, false).lost == 0 && Get(P(L"2.txt")).size() == 21);
        c.right.enc = Encoding::Utf8;
        CHECK(Bytes(c.right) == "same\xC3\xA9\r\n\xEA\xB0\x80 2\r\nend\r\nmore");
    }
    {   // typing
        auto c = Load2("a\nb", "a\nb");
        TextEdits e(c);
        e.Reset({});
        Pos p = e.Replace(0, {1, 1}, {1, 1}, L"x");
        p = e.Replace(0, p, p, L"y");
        CHECK(p == (Pos{1, 3}) && c.left.lines[1] == L"bxy" && !c.rows[1].same);
        p = e.Replace(0, p, p, L"\r\n");
        CHECK(p == (Pos{2, 0}) && Bytes(c.left) == "a\nbxy\n" + std::string() && c.rows.size() == 4);
        p = e.Replace(0, {0, 1}, {2, 0}, L"1\n2\r3");
        CHECK(p == (Pos{2, 1}) && Bytes(c.left) == "a1\n2\n3" && Sound(c));
        CHECK(e.Undo(side, at) && at == (Pos{2, 0}) && e.Undo(side, at) && e.Undo(side, at) && Bytes(c.left) == "a\nb" && !e.Undo(side, at));  // x and y at once
        p = e.Replace(0, {0, 0}, {1, 1}, L"");
        CHECK(c.left.lines.size() == 1 && c.left.lines[0].empty() && Sound(c));
        c = Load2("", "a\r\nb\r\n");  // an empty file
        e.Reset({});
        CHECK(e.Replace(0, {}, {}, L"a\nb") == (Pos{1, 1}) && Bytes(c.left) == "a\r\nb" && c.rows.size() == 2 && c.rows[1].same);
        CHECK(e.Undo(side, at) && c.left.lines.empty() && Sound(c) && e.CopyRows(0, 2, true) && c.right.lines.empty() && c.rows.empty());
        CHECK(e.Undo(side, at) && e.CopyRows(0, 2, false) && Bytes(c.left) == "a\r\nb\r\n");
        DiffOptions o{true, false};
        c = Load2("a b\nc", "ab\nd");
        e.Reset({});
        e.Replace(0, {1, 0}, {1, 1}, L"d");
        e.SetOptions(o);
        CHECK(c.rows[0].same && c.rows[1].same && !e.CopyRows(0, 2, true));
    }
    {   // saving
        auto c = Load2("a\nb\n", "a\nc\n");
        TextEdits e(c);
        e.Reset({});
        e.CopyRows(1, 3, true);
        CHECK(SaveText(P(L"2.txt"), c.right, false).ok() && Get(P(L"2.txt")) == "a\nb\n");
        e.Saved(1);
        e.Undo(side, at);
        CHECK(SaveText(P(L"2.txt"), c.right, false).ok() && Get(P(L"2.txt")) == "a\nc\n");  // also what came before the first time
        Put(P(L"2.txt"), "someone else");
        CHECK(SaveText(P(L"2.txt"), c.right, false).changed && Get(P(L"2.txt")) == "someone else");
        CHECK(SaveText(P(L"2.txt"), c.right, true).ok() && Get(P(L"2.txt")) == "a\nc\n");
        SetFileAttributesW(P(L"2.txt").c_str(), FILE_ATTRIBUTE_READONLY);
        CHECK(SaveText(P(L"2.txt"), c.right, false).error == ERROR_ACCESS_DENIED);
        SetFileAttributesW(P(L"2.txt").c_str(), FILE_ATTRIBUTE_NORMAL);
        HANDLE h = CreateFileW(P(L"2.txt").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        CHECK(SaveText(P(L"2.txt"), c.right, false).error != 0);  // in use: stays as it is, and nothing is left lying around
        CloseHandle(h);
        CHECK(Get(P(L"2.txt")) == "a\nc\n");
        DeleteFileW(P(L"2.txt").c_str());
        CHECK(SaveText(P(L"2.txt"), c.right, false).changed && SaveText(P(L"2.txt"), c.right, true).ok() && Get(P(L"2.txt")) == "a\nc\n");
    }
    // Anything at all, and back again
    unsigned seed = 7;
    auto rnd = [&](int n) { seed = seed * 1103515245 + 12345; return (int)((seed >> 16) % (unsigned)n); };
    for (int round = 0; round < 60; ++round) {
        auto some = [&] { std::string s; for (int i = rnd(12); i-- > 0;) { s += (char)('a' + rnd(4)); s += rnd(3) ? "\n" : rnd(2) ? "\r\n" : "q"; } return s; };
        const std::string l = some(), r = some();
        auto c = Load2(l, r);
        TextEdits e(c);
        e.Reset({});
        bool sound = Sound(c);
        for (int i = 0; i < 40; ++i) {
            const int k = rnd(5), s = rnd(2);
            auto& v = (s ? c.right : c.left).lines;
            auto pos = [&] { Pos p; if (!v.empty()) { p.line = rnd((int)v.size()); p.col = rnd((int)v[p.line].size() + 1); } return p; };
            if (k == 0) { if (!c.rows.empty()) { int a = rnd((int)c.rows.size()); e.CopyRows(a, a + 1 + rnd(4), s); } }
            else if (k == 1) e.Undo(side, at);
            else if (k == 2) e.Redo(side, at);
            else { const wchar_t* t[] = {L"a", L"", L"b\nc", L"\r\n", L"d"}; Pos a = pos(), b = rnd(2) ? a : pos(); e.Replace(s, a, b, t[rnd(5)]); }
            sound = sound && Sound(c);
        }
        CHECK(sound);
        while (e.Undo(side, at)) {}
        CHECK(Bytes(c.left) == l && Bytes(c.right) == r && !e.Changed(0) && !e.Changed(1));
        while (e.Redo(side, at)) {}
        CHECK(Sound(c));
    }
}

static void TestHashes() {
    std::atomic<unsigned long long> n{0};
    wstring s;
    Put(P(L"abc"), "abc");
    Put(P(L"empty"), "");
    auto is = [&](HashKind k, const wchar_t* want) { return !HashFile(P(L"abc"), k, s, stop, n) && s == want; };
    // The published examples (FIPS 180, RFC 1321).
    CHECK(is(HashKind::Sha256, L"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    CHECK(is(HashKind::Sha1, L"a9993e364706816aba3e25717850c26c9cd0d89d"));
    CHECK(is(HashKind::Md5, L"900150983cd24fb0d6963f7d28e17f72"));
    CHECK(is(HashKind::Crc32, L"352441c2"));
    CHECK(is(HashKind::Sha512, L"ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
                               L"2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f"));
    CHECK(n == 15);
    CHECK(!HashFile(P(L"empty"), HashKind::Sha256, s, stop, n) && s.rfind(L"e3b0c44298fc1c14", 0) == 0);
    CHECK(HashFile(P(L"none"), HashKind::Md5, s, stop, n) == ERROR_FILE_NOT_FOUND && s.empty());
    stop = true;
    CHECK(HashFile(P(L"abc"), HashKind::Md5, s, stop, n) == ERROR_CANCELLED);
    stop = false;

    HashKind k;
    CHECK(FindChecksum(L"  SHA-1: A9993E364706816ABA3E25717850C26C9CD0D89D  (2024)", k) == L"a9993e364706816aba3e25717850c26c9cd0d89d" && k == HashKind::Sha1);
    CHECK(FindChecksum(L"20240131 900150983cd24fb0d6963f7d28e17f72 *a.zip", k).size() == 32 && k == HashKind::Md5);
    CHECK(FindChecksum(L"hello 123", k).empty() && FindChecksum(L"", k).empty());
    CHECK(IsChecksumList(L"C:\\a.SHA256") && IsChecksumList(L"C:\\SHA256SUMS") && IsChecksumList(L"b.sfv"));
    CHECK(!IsChecksumList(L"a.txt") && !IsChecksumList(L".md5"));
}

static void TestLists() {
    CreateDirectoryW(P(L"d").c_str(), nullptr);
    CreateDirectoryW(P(L"d\\e").c_str(), nullptr);
    Put(P(L"d\\한 글 %TEMP%.txt"), "1");
    Put(P(L"d\\e\\2"), "22");
    int bad = 0;
    auto f = FilesBelow({P(L"d"), P(L"abc")}, stop, bad);
    CHECK(f.size() == 3 && !bad && f[0].path == P(L"d\\한 글 %TEMP%.txt") && f[1].path == P(L"d\\e\\2") && f[1].size == 2 && f[2].path == P(L"abc"));
    std::atomic<unsigned long long> n{0};
    for (HashKind k : {HashKind::Sha256, HashKind::Crc32}) {  // written, then read again
        std::vector<std::pair<wstring, wstring>> v;
        for (auto& x : f) { wstring s; HashFile(x.path, k, s, stop, n); v.push_back({x.path, s}); }
        wstring list = P(L"all") + HashFileExt(k);
        CHECK(!WriteChecksumList(list, k, v));
        std::vector<ListedFile> r;
        CHECK(!ReadChecksumList(list, r) && r.size() == 3 && r[1].name == L"d/e/2");
        for (size_t i = 0; i < r.size() && i < 3; ++i) CHECK(SamePath(r[i].path, f[i].path) && r[i].sum == v[i].second && r[i].kind == k);
    }
    const std::string md5 = "900150983CD24FB0D6963F7D28E17F72";
    Put(P(L"odd.md5"), "; note\r\n# note\r\n\r\n" + md5 + "  a b.txt\r\nMD5 (c (1).txt) = " + md5 + "\r\n" + md5 + "\r\n\\" + md5 + " *x\\\\y\r\n" + md5 +
                           " *//evil/share/z\r\n" + md5 + " *..\\up\r\nnonsense\r\n" + md5 + " *C:\\w\r\n" + md5 + " *\\\\evil\\s\r\n");
    std::vector<ListedFile> r;
    CHECK(!ReadChecksumList(P(L"odd.md5"), r) && r.size() == 8);
    if (r.size() == 8) {
        CHECK(r[0].name == L"a b.txt" && r[0].sum == L"900150983cd24fb0d6963f7d28e17f72" && r[0].path == P(L"a b.txt"));
        CHECK(r[1].name == L"c (1).txt" && r[2].name == L"odd" && r[3].name == L"x\\y");
        CHECK(r[4].path.empty() && r[7].path.empty());  // no network address is followed
        CHECK(SamePath(r[5].path, ParentPath(root) + L"\\up") && r[6].path == L"C:\\w");
    }
    Put(P(L"no.md5"), "hello\n");
    CHECK(ReadChecksumList(P(L"no.md5"), r) == ERROR_INVALID_DATA);
}

int wmain() {
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    root = NormalizePath(tmp) + L"\\hdir_compare_" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(root.c_str(), nullptr);
    TestLines();
    TestWords();
    TestFiles();
    TestEdits();
    TestHashes();
    TestLists();
    for (auto* s : {L"d\\e\\2", L"d\\한 글 %TEMP%.txt", L"u.txt", L"k.txt", L"n.bin", L"m.bin", L"e.txt", L"1.txt", L"2.txt", L"abc", L"empty", L"all.sha256", L"all.sfv", L"odd.md5", L"no.md5"})
        DeleteFileW(P(s).c_str());
    RemoveDirectoryW(P(L"d\\e").c_str());
    RemoveDirectoryW(P(L"d").c_str());
    CHECK(RemoveDirectoryW(root.c_str()));
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
