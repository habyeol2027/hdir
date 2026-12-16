#include <windows.h>

#include <cstdio>

#include "core/filter.h"
#include "core/path_util.h"
#include "core/text_file.h"

using namespace core;
static int fails = 0, checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++fails; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static std::wstring file;
static void Put(const std::string& s) {
    HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD n;
    WriteFile(h, s.data(), (DWORD)s.size(), &n, nullptr);
    CloseHandle(h);
}
static bool P(const wchar_t* q, const wchar_t* n) { return NamePattern(q).Match(n); }
static void TestPattern() {
    CHECK(P(L"*.jpg;*.PNG", L"a.JPG") && P(L"*.jpg; *.png", L"b.png") && !P(L"*.jpg;*.png", L"c.gif"));
    CHECK(P(L"*.*", L"Makefile") && P(L"*", L"x") && P(L"a?c", L"abc") && !P(L"a?c", L"abbc"));
    CHECK(P(L"보고서", L"2026 보고서 최종.hwp") && P(L"my file", L"my file.txt") && !P(L"my file", L"my big file.txt"));
    CHECK(P(L"*.* | *.bak", L"a.txt") && !P(L"*.* | *.bak", L"a.bak") && P(L"| tmp", L"a.txt") && !P(L"| tmp", L"a.tmp"));
    // Letters count as they are: neither initials nor open syllables, unlike in the quick filter.
    CHECK(!P(L"ㅎㄱ", L"한글") && !P(L"가*", L"강.txt") && P(L"가*", L"가.txt"));
    CHECK(!P(L"", L"a") && !P(L" ; | ", L"a") && NamePattern(L" ;").empty());
}
static bool M(const wchar_t* q, const wchar_t* n) { return NameFilter(q).Match(n); }

// Walks to the end and back: both directions must give the same lines.
static std::vector<std::wstring> Walk(TextFile& f) {
    std::vector<std::wstring> v;
    std::vector<unsigned long long> starts;
    for (auto p = f.begin(); p < f.size();) {
        auto l = f.Line(p);
        CHECK(l.next > p && l.at.size() == l.text.size() + 1);
        if (l.next <= p) break;
        starts.push_back(p);
        v.push_back(l.text);
        p = l.next;
    }
    auto p = f.size();
    if (!v.empty() && f.LineStart(p) == p) p = f.PrevLine(p); else p = f.LineStart(p);
    for (size_t i = starts.size(); i-- > 0;) {
        CHECK(p == starts[i]);
        p = f.PrevLine(p);
    }
    return v;
}

int wmain() {
    TestPattern();
    CHECK(M(L"", L"a") && M(L"REP", L"my report.docx") && !M(L"x", L"abc"));
    CHECK(M(L"doc my", L"my report.docx") && !M(L"doc you", L"my report.docx"));
    CHECK(M(L"*.txt", L"A.TXT") && !M(L"*.txt", L"a.txt.bak") && M(L"a?c*", L"abcd") && !M(L"?", L"ab"));
    CHECK(M(L"ㅎㄱ", L"새 한글.hwp") && M(L"하", L"한글") && M(L"한그", L"한글") && !M(L"한", L"하늘") && !M(L"ㄱㅎ", L"한글"));
    CHECK(M(L"ㅂㄱ*.hwp", L"보고서.hwp"));

    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    file = NormalizePath(tmp) + L"\\hdir_text_" + std::to_wstring(GetCurrentProcessId()) + L".txt";
    std::atomic<bool> no{false};
    {
        TextFile f;
        CHECK(f.Open(file) == ERROR_FILE_NOT_FOUND);
        Put("");
        CHECK(f.Open(file) == 0 && f.size() == 0 && f.Line(0).text.empty() && f.LineStart(0) == 0 && f.PrevLine(0) == 0);

        Put(std::string("\xEF\xBB\xBF") + "one\r\n\r\n한글 세 줄\rmac\nlast");
        CHECK(f.Open(file) == 0 && f.enc == Encoding::Utf8 && f.begin() == 3 && !f.binary());
        auto v = Walk(f);
        CHECK(v.size() == 5 && v[0] == L"one" && v[1].empty() && v[2] == L"한글 세 줄" && v[3] == L"mac" && v[4] == L"last");
        auto at = f.Find(f.Encode(L"글 세"), 0, no);
        CHECK(at != f.npos && f.Decode(at, at + 7) == L"글 세" && f.Find("LAST", 0, no) == f.size() - 4 && f.Find("zzz", 0, no) == f.npos);

        Put("\xC7\xD1\xB1\xDB\n\xC7\xD1");  // "hangeul" / "han" in Korean, as CP949
        CHECK(f.Open(file) == 0 && f.enc == Encoding::Cp949);
        v = Walk(f);
        CHECK(v.size() == 2 && v[0] == L"한글" && v[1] == L"한");
        CHECK(f.Encode(L"한글") == "\xC7\xD1\xB1\xDB");

        for (bool be : {false, true}) {
            TextFile e;
            e.enc = be ? Encoding::Utf16BE : Encoding::Utf16LE;
            Put((be ? std::string("\xFE\xFF") : std::string("\xFF\xFE")) + e.Encode(L"가나\r\nab\r\n😀"));
            CHECK(f.Open(file) == 0 && f.enc == e.enc && f.begin() == 2);
            v = Walk(f);
            CHECK(v.size() == 3 && v[0] == L"가나" && v[1] == L"ab" && v[2] == L"😀");
            CHECK(f.Find(f.Encode(L"AB"), 0, no) == 10);
        }
        TextFile e;
        e.enc = Encoding::Utf16LE;
        Put(e.Encode(L"plain text without a mark\r\nsecond"));
        CHECK(f.Open(file) == 0 && f.enc == Encoding::Utf16LE && !f.binary());

        Put(std::string("MZ\0\0\1\2\0\0\0\xFF\xFE\0", 12));
        CHECK(f.Open(file) == 0 && f.binary());

        // One line far longer than a piece, cut between whole characters
        std::string big;
        for (int i = 0; i < 20000; ++i) big += "가나다";
        Put(big + "\nend");
        CHECK(f.Open(file) == 0 && f.enc == Encoding::Utf8);
        std::wstring joined;
        unsigned long long p = 0;
        while (p < big.size()) { auto l = f.Line(p); joined += l.text; if (l.next <= p) break; p = l.next; }
        CHECK(joined.size() == 60000 && joined.find(L'\xFFFD') == std::wstring::npos && f.Line(p).text == L"end");
        auto back = f.PrevLine(f.PrevLine(f.size()));
        CHECK(back < f.size() && f.Line(back).text.find(L'\xFFFD') == std::wstring::npos);

        // A match across the 1 MB search blocks
        Put(std::string((1 << 20) - 2, 'x') + "needle" + std::string(5000, 'y'));
        CHECK(f.Open(file) == 0 && f.Find("Needle", 5, no) == (1 << 20) - 2);
    }
    CHECK(DeleteFileW(file.c_str()));
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
