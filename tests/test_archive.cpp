// 7z, RAR and TAR files: listing and extracting, on real files in a new folder under %TEMP%.
#include <windows.h>
#include <objbase.h>
#include <zlib.h>

#include <cstdio>
#include <string>
#include <vector>

#include "core/archive.h"
#include "core/disk_usage.h"
#include "core/i18n.h"
#include "core/path_util.h"
#include "core/zip.h"

using namespace core;
using std::string;
using std::wstring;
static int fails = 0, checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++fails; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static wstring root;
static wstring P(const wstring& s) { return root + L"\\" + s; }
static void Put(const wstring& p, const string& text) {
    HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD n = 0;
    WriteFile(h, text.data(), (DWORD)text.size(), &n, nullptr);
    CloseHandle(h);
}
static string Get(const wstring& p) {
    HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return "<none>";
    string b(GetFileSize(h, nullptr), 0);
    DWORD n = 0;
    ReadFile(h, b.data(), (DWORD)b.size(), &n, nullptr);
    CloseHandle(h);
    return b;
}
static void Wipe(const wstring& d) {
    for (auto& e : ListDirectory(d, {true, false}).entries) {
        wstring p = JoinPath(d, e.name);
        if (e.isDir()) Wipe(p);
        else DeleteFileW(p.c_str());
    }
    RemoveDirectoryW(d.c_str());
}
static string Unhex(const char* s) {
    string b;
    for (; s[0] && s[1]; s += 2) b += (char)strtoul(string(s, 2).c_str(), nullptr, 16);
    return b;
}
static string Utf8(const wchar_t* s) {
    string b(WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr), 0);
    WideCharToMultiByte(CP_UTF8, 0, s, -1, b.data(), (int)b.size(), nullptr, nullptr);
    b.pop_back();
    return b;
}
static Hooks Quiet(Choice conflict = Choice::Cancel) {
    Hooks h;
    h.conflict = [=](const Conflict&) { return Answer{conflict, false}; };
    h.error = [](const wstring&, DWORD) { return Answer{Choice::Skip, false}; };
    return h;
}
static OpResult Extract(const wstring& a, const std::vector<wstring>& items, const wstring& to, Progress& p, Choice c = Choice::Cancel) {
    Hooks h = Quiet(c);
    return ExtractItems(a, items, to, h, p);
}
static OpResult Extract(const wstring& a, const std::vector<wstring>& items, const wstring& to, Choice c = Choice::Cancel) {
    Progress p;
    return Extract(a, items, to, p, c);
}
static DWORD Error(const wstring& a) {
    DWORD e = 0;
    auto z = OpenZip(a, &e);
    return z ? 0 : e;
}
static size_t Entries(const wstring& a) {
    DWORD e = 0;
    auto z = OpenZip(a, &e);
    return z ? z->entries.size() : 0;
}

// ---- Archives made here ----

// Made with 7-Zip 26.06 and Python from a.txt ("seven " 50 times), a Korean folder with a short and an empty file
// and an empty folder. The password is abc; k_7zLocked hides the names as well.
static const char k_7z[] =
    "377abcaf271c0004149e9f65a90000000000000022000000000000009fc4d377e0012e00125d0039994b32e93eb50304894bf6b2f873b3e7000000"
    "00813307ae0fcfa42eb80febea9cbf363dfed414380c2740ec88f9ae72589d675d2f0ac8a30e62a0127949b4286f590803a9e261863f4a22bf00b8"
    "683976419c7c366765510bb6c929bcab6a52f784f3610d783ea793a21adf79cc0b3732c088c6ce543e124ffbd747faa8c7559f5151b4c155135b90"
    "39fb5f1d1445d5b5c835381f0a36b69911304b75e840000017061a0109808f00070b01000123030101055d001000000c80d20a0176cd7e410000";
static const char k_7zEncrypted[] =
    "377abcaf271c0004ac23eeed200000000000000062000000000000008023538b3597d16b2b1fd25ec5c38860bce37050240f5f471267f020de1d31"
    "ee44e557040104060001092000070b0100022406f1070112530fb21b0ec970b2c8e37c5064e1d6406c5c2121010001000c16812c00080a01178952"
    "89000005011900110d0061002e007400780074000000140a010000290527849fda0115060100200000000000";
static const char k_7zLocked[] =
    "377abcaf271c000461a17e8d90000000000000002e00000000000000f5f1ea7cf272f7ab0be109e08ed2fd7bfc9f628b997248fdb7ac5c30b005ed"
    "9849c84fef17e45a4807858d98b80e4d8935200a4424e0c79f92939bfa733670153e8d8aa270070db4ef22a9fc490c5231324612c4bdcc7affdd81"
    "96ad36a9200d9ff77314398aa7acf4afe90446341a0569d3f4ef6bab5e08761ca0662aefa84b0aaa233463f45ec803b135e82d5d7c05ca170dc817"
    "062001097000070b0100012406f1070112530fd5240a8f24a334c793231269d73fe4d90c620a0101790c0d0000";
static const char k_tarXz[] =
    "fd377a585a000004e6d6b4460200210116000000742fe5a3e027ff009a5d00308b8a87c40ef297a4f875410352bc0e0aee2c3bac13140f7788097b"
    "0bc5bfee06785e3bcf58b4a099ebee6a13f8ac60a5c12e84add1786219f1345959d2aca0857cc1343d64b70cd618ddaf3b1986c639e2a63aad78a5"
    "1a149dfb1e6abe9fb7851cf3115bef63670073cdd2b8644ae7c7d9bff00d5bccbf0ddfd11c140b660487345d8975ec746d6c9a86c408d9a76359ae"
    "fd7159c60c283400000000e1fec8a41d6c48de0001b601805000008e9543b3b1c467fb020000000004595a";
static const char k_tarBz2[] =
    "425a683931415926535951cb63b40000a57fffcd0000084001ff800002000862011f70400286040020044008004000001a040820009542524f4a7a"
    "10c46468f50c264621b5049527ea653d407a4d1a69a19310d0d1a6551a482640163908445db880462e99e67408905272d45430a8025cfc1c6e9004"
    "7be544998c6941344d1559cbabc8f62d6a532b60a595ecb40e78cc14d258205588156205c0de8059762d1c5a5e482026d23779d3587b667fb487ca"
    "feeb0834103f8bb9229c284828e5b1da00";
static const char k_tarZst[] =
    "28b52ffd0458fd02008403612e74787400303030363636200030303034353420313436313631303037333220303130323134002030757374617200"
    "3020736576656e200d00a7c00fb316044652d40a202048c028a4c39a1cfc066990813563a659410baeb3132802d9e0aab9";

static string Tar(const string& name, const string& text, char type = '0', const string& link = "") {
    string h(512, 0);
    auto put = [&](size_t at, const string& s) { h.replace(at, s.size(), s); };
    auto octal = [&](size_t at, int digits, unsigned long long v) {
        char b[32];
        snprintf(b, sizeof b, "%0*llo", digits, v);
        put(at, b);
    };
    put(0, name);
    octal(100, 7, 0644);
    octal(108, 7, 0);
    octal(116, 7, 0);
    octal(124, 11, text.size());
    octal(136, 11, 1700000000);
    put(148, "        ");
    h[156] = type;
    put(157, link);
    put(257, string("ustar\00000", 8));
    unsigned sum = 0;
    for (char c : h) sum += (unsigned char)c;
    octal(148, 6, sum);
    h[154] = 0;
    return h + text + string((512 - text.size() % 512) % 512, 0);
}
static const string kTarEnd(1024, 0);

static string Number(unsigned long long v, int bytes) {
    string s;
    for (; bytes--; v >>= 8) s += (char)v;
    return s;
}
static string VInt(unsigned long long v) {
    string s;
    for (; v > 127; v >>= 7) s += (char)(v | 128);
    return s + (char)v;
}
static unsigned Crc(const string& s) { return (unsigned)crc32(0, (const Bytef*)s.data(), (uInt)s.size()); }

// RAR files with stored content, as only WinRAR can compress.
static string Rar5Block(const string& body) {
    string b = VInt(body.size()) + body;
    return Number(Crc(b), 4) + b;
}
static string Rar5File(const string& name, const string& text, bool dir = false) {
    return Rar5Block(VInt(2) + VInt(2) + VInt(text.size()) + VInt(dir ? 1 + 2 : 2 + 4) + VInt(text.size()) + VInt(dir ? 16 : 32) +
                     Number(1700000000, 4) + (dir ? "" : Number(Crc(text), 4)) + VInt(0) + VInt(0) + VInt(name.size()) + name) + text;
}
static string Rar5(const string& files) {
    return string("Rar!\x1a\x07\x01\0", 8) + Rar5Block(VInt(1) + VInt(0) + VInt(0)) + files + Rar5Block(VInt(5) + VInt(0) + VInt(0));
}
static string Rar4Block(const string& body) { return Number(Crc(body) & 0xFFFF, 2) + body; }
static string Rar4File(const string& name, const string& text) {
    return Rar4Block(Number(0x74, 1) + Number(0x8000, 2) + Number(32 + name.size(), 2) + Number(text.size(), 4) + Number(text.size(), 4) + Number(2, 1) +
                     Number(Crc(text), 4) + Number(0x58A638C5, 4) + Number(20, 1) + Number(0x30, 1) + Number(name.size(), 2) + Number(32, 4) + name) + text;
}
static string Rar4(const string& files) {
    return string("Rar!\x1a\x07\0", 7) + Rar4Block(Number(0x73, 1) + Number(0, 2) + Number(13, 2) + Number(0, 6)) + files +
           Rar4Block(Number(0x7B, 1) + Number(0x4000, 2) + Number(7, 2));
}
static string Gzip(const string& s) {
    z_stream z{};
    deflateInit2(&z, 6, Z_DEFLATED, 31, 8, Z_DEFAULT_STRATEGY);
    string out(s.size() + 1000, 0);
    z.next_in = (Bytef*)s.data();
    z.avail_in = (uInt)s.size();
    z.next_out = (Bytef*)out.data();
    z.avail_out = (uInt)out.size();
    deflate(&z, Z_FINISH);
    out.resize(z.total_out);
    deflateEnd(&z);
    return out;
}

static string seven;

static void TestNames() {
    for (auto* s : {L"a.7z", L"b.RAR", L"c.tar", L"c.Tar.Gz", L"c.tgz", L"c.tar.bz2", L"c.tar.xz", L"c.txz", L"c.tar.zst", L"d.zip"}) CHECK(IsArchiveName(s));
    for (auto* s : {L"a.gz", L".7z", L"C:\\x\\.rar", L"7z", L"a.7z.txt", L"tar.gz", L""}) CHECK(!IsArchiveName(s));
    CHECK(ArchiveStem(L"a.b.tar.gz") == L"a.b" && ArchiveStem(L"x.7z") == L"x" && ArchiveStem(L"x.zip") == L"x" && ArchiveStem(L"x.txt") == L"x.txt");
    CHECK(!IsZipName(L"a.7z"));
}

static void Test7z() {
    wstring a = P(L"p.7z"), z, in;
    Put(a, Unhex(k_7z));
    CHECK(SplitArchive(a + L"\\폴더\\x", z, in) && z == a && in == L"폴더\\x");
    DWORD e = 1;
    auto f = OpenZip(a, &e);
    CHECK(f && !e && f->foreign && f->entries.size() == 5);
    if (!f) return;
    auto top = ListZip(*f, L"", {});
    CHECK(top.entries.size() == 2 && ListZip(*f, L"폴더", {}).entries.size() == 3 && ListZip(*f, L"없음", {}).error == ERROR_PATH_NOT_FOUND);
    for (auto& i : top.entries) {
        SYSTEMTIME t{};
        FileTimeToSystemTime(&i.mtime, &t);
        if (!i.isDir()) CHECK(i.name == L"a.txt" && i.size == 300 && t.wYear == 2024 && t.wMonth == 5 && t.wHour == 7 && t.wSecond == 10);
    }
    UsageProgress up;
    CHECK(MeasureFolder(a, up).size == 303 && MeasureFolder(a + L"\\폴더", up).files == 2);
    Progress p;
    auto r = Extract(a, {L""}, P(L"7z"), p);
    CHECK(r.done == 3 && !r.skipped && r.undo.steps.size() == 1 && p.bytes == p.totalBytes && p.items == 3);
    CHECK(Get(P(L"7z\\a.txt")) == seven && Get(P(L"7z\\폴더\\é한글.txt")) == "xyz" && Get(P(L"7z\\폴더\\empty")).empty() && Stat(P(L"7z\\폴더\\빈 폴더")).isDir());
    // in any order, and one from the middle
    r = Extract(a, {L"폴더\\é한글.txt", L"a.txt"}, P(L"7zb"));
    CHECK(r.done == 2 && Get(P(L"7zb\\é한글.txt")) == "xyz" && Get(P(L"7zb\\a.txt")) == seven);
    r = Extract(a, {L"a.txt"}, P(L"7zb"), Choice::KeepBoth);
    CHECK(r.done == 1 && Get(P(L"7zb\\a (2).txt")) == seven);
    r = Extract(a, {L"a.txt"}, P(L"7zb"), Choice::Skip);
    CHECK(!r.done && r.skipped == 1);
    // passwords
    Put(P(L"e.7z"), Unhex(k_7zEncrypted));
    CHECK(Entries(P(L"e.7z")) == 1);
    r = Extract(P(L"e.7z"), {L""}, P(L"e"));
    CHECK(!r.done && r.skipped == 1 && r.note.find(L"encryption") != wstring::npos && !Stat(P(L"e")).exists());
    Put(P(L"h.7z"), Unhex(k_7zLocked));
    CHECK(Error(P(L"h.7z")) == ERROR_FILE_ENCRYPTED && ArchiveProblem(ERROR_FILE_ENCRYPTED).find(L"encrypted") != wstring::npos);
    // it cannot be changed
    string before = Get(a);
    Hooks h = Quiet();
    Progress q;
    CHECK(AddToZip({P(L"e.7z")}, a, L"", h, q).skipped == 1 && RemoveFromZip(a, {L"a.txt"}, h, q).skipped == 1 && Get(a) == before);
    string data;
    CHECK(ReadZipFile(a, L"a.txt", 1000, data) == ERROR_NOT_SUPPORTED);
    // the mark of a download is passed on
    Put(a + L":Zone.Identifier", "[ZoneTransfer]\r\nZoneId=3\r\n");
    Put(P(L"w.7z"), Unhex(k_7z));
    Put(P(L"w.7z:Zone.Identifier"), "[ZoneTransfer]\r\nZoneId=3\r\n");
    r = Extract(P(L"w.7z"), {L"a.txt"}, P(L"w"));
    CHECK(Get(P(L"w\\a.txt:Zone.Identifier")).find("ZoneId=3") != string::npos);
}

static void TestTar() {
    const string deep = "./" + Utf8(L"폴더") + "/" + Utf8(L"깊은 한글.txt");
    const string body = Tar("./", "", '5') + Tar("a.txt", seven) + Tar(deep, "deep") + Tar("../../up.txt", "up") + Tar("C:/aux.txt", "aux") +
                        Tar("\xC7\xD1\xB1\xDB.txt", "old") + Tar("soft", "", '2', "a.txt") + Tar("hard", "", '1', "a.txt") + Tar("a.txt", "newer");
    Put(P(L"t.tar"), body + kTarEnd);
    Put(P(L"t.tar.gz"), Gzip(body + kTarEnd));
    for (auto* name : {L"t.tar", L"t.tar.gz"}) {
        wstring a = P(name), to = P(wstring(name) + L" out");
        DWORD e = 0;
        auto f = OpenZip(a, &e);
        CHECK(f && f->entries.size() == 7);
        if (!f) continue;
        auto r = Extract(a, {L""}, to);
        CHECK(r.done == 5 && r.skipped == 2 && r.note.find(L"Links") == 0);
        CHECK(Get(to + L"\\a.txt") == "newer" && Get(to + L"\\폴더\\깊은 한글.txt") == "deep");
        CHECK(Get(to + L"\\up.txt") == "up" && Get(to + L"\\C_\\_aux.txt") == "aux" && !Stat(ParentPath(root) + L"\\up.txt").exists());
        CHECK(!Stat(to + L"\\soft").exists() && !Stat(to + L"\\hard").exists());
        if (GetACP() == 949) CHECK(Get(to + L"\\한글.txt") == "old");
        for (auto& i : ListDirectory(to, {true, false}).entries) CHECK(i.name.rfind(L"~hdir", 0) != 0);
    }
    for (auto& [name, data] : {std::pair{L"x.tar.xz", k_tarXz}, {L"x.tbz2", k_tarBz2}, {L"x.tar.zst", k_tarZst}}) {
        Put(P(name), Unhex(data));
        auto r = Extract(P(name), {L"a.txt"}, P(wstring(name) + L" out"));
        CHECK(r.done == 1 && Get(P(wstring(name) + L" out\\a.txt")) == seven);
    }
    CHECK(Entries(P(L"x.tar.xz")) == 2);

    // cut off: in a header, in the content, in the compressed stream
    string two = Tar("a.txt", seven) + Tar("b.txt", string(5000, 'b'));
    Put(P(L"cut.tar"), two.substr(0, 1300));
    CHECK(Error(P(L"cut.tar")) == ERROR_FILE_CORRUPT);
    Put(P(L"cut2.tar"), two.substr(0, 3000));
    CHECK(Error(P(L"cut2.tar")) == ERROR_FILE_CORRUPT);
    string gz = Gzip(body + kTarEnd);
    Put(P(L"cut.tgz"), gz.substr(0, gz.size() / 2));
    CHECK(Error(P(L"cut.tgz")) == ERROR_FILE_CORRUPT);
    // a wrong name, nothing at all, not there
    Put(P(L"text.tar"), "This is not an archive.");
    Put(P(L"text.7z"), "This is not an archive.");
    Put(P(L"none.rar"), "");
    CHECK(Error(P(L"text.tar")) == ERROR_FILE_CORRUPT && Error(P(L"text.7z")) == ERROR_FILE_CORRUPT && Error(P(L"none.rar")) == ERROR_FILE_CORRUPT);
    CHECK(Error(P(L"gone.7z")) == ERROR_FILE_NOT_FOUND);
    auto r = Extract(P(L"text.7z"), {L""}, P(L"text"));
    CHECK(!r.done && r.skipped == 1 && !r.note.empty() && !Stat(P(L"text")).exists());
    // cancelled
    DWORD e = 0;
    std::atomic<bool> stop{true};
    Put(P(L"stop.tar"), body + kTarEnd);
    CHECK(!OpenZip(P(L"stop.tar"), &e, &stop) && e == ERROR_CANCELLED);
    Progress p;
    p.cancel = true;
    r = Extract(P(L"stop.tar"), {L""}, P(L"stop"), p);
    CHECK(r.cancelled && !r.done && !Stat(P(L"stop")).exists());
}

static void TestRar() {
    string five = Rar5(Rar5File("a.txt", seven) + Rar5File(Utf8(L"폴더"), "", true) + Rar5File(Utf8(L"폴더/한글.txt"), "rar five"));
    Put(P(L"five.rar"), five);
    CHECK(Entries(P(L"five.rar")) == 3);
    auto r = Extract(P(L"five.rar"), {L""}, P(L"five"));
    CHECK(r.done == 2 && Get(P(L"five\\a.txt")) == seven && Get(P(L"five\\폴더\\한글.txt")) == "rar five");
    Put(P(L"four.rar"), Rar4(Rar4File("a.txt", seven) + Rar4File("sub\\b.txt", "rar four")));
    CHECK(Entries(P(L"four.rar")) == 2);
    r = Extract(P(L"four.rar"), {L"sub"}, P(L"four"));
    CHECK(r.done == 1 && Get(P(L"four\\sub\\b.txt")) == "rar four");
    // damaged content leaves no file behind, and the others still arrive
    string bad = Get(P(L"four.rar"));
    bad[bad.find("seven ") + 2] ^= 1;
    Put(P(L"bad4.rar"), bad);
    r = Extract(P(L"bad4.rar"), {L""}, P(L"bad4"));
    CHECK(r.done == 1 && r.skipped == 1 && !Stat(P(L"bad4\\a.txt")).exists() && Get(P(L"bad4\\sub\\b.txt")) == "rar four");
    bad = five;
    bad[bad.find("seven ") + 2] ^= 1;
    Put(P(L"bad.rar"), bad);
    r = Extract(P(L"bad.rar"), {L""}, P(L"bad"));
    CHECK(r.done == 1 && r.skipped == 1 && !r.note.empty() && !Stat(P(L"bad\\a.txt")).exists() && Get(P(L"bad\\폴더\\한글.txt")) == "rar five");
}

static void TestDamage() {  // must never crash or hang
    const std::pair<const wchar_t*, string> all[] = {{L"f.7z", Unhex(k_7z)}, {L"f.tar.xz", Unhex(k_tarXz)},
        {L"f.rar", Rar5(Rar5File("a.txt", seven) + Rar5File("b.txt", "b"))}, {L"g.rar", Rar4(Rar4File("a.txt", seven))}, {L"f.tar", Tar("a.txt", seven) + Tar("b", "b") + kTarEnd}};
    for (auto& [name, good] : all)
        for (size_t i = 0; i < 60; ++i) {
            string s = good;
            s[(i * 37) % s.size()] = (char)(i * 31 + 7);
            s[(i * 101 + 5) % s.size()] ^= (char)0xFF;
            Put(P(name), s);
            Extract(P(name), {L""}, P(L"fuzz"), Choice::Overwrite);
        }
    CHECK(true);
}

int wmain() {
    SetConsoleOutputCP(CP_UTF8);
    SetLanguage(L"en");
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    wchar_t t[MAX_PATH];
    GetTempPathW(MAX_PATH, t);
    root = NormalizePath(t) + L"\\hdir_test_archive_" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(root.c_str(), nullptr);
    for (int i = 0; i < 50; ++i) seven += "seven ";
    TestNames();
    Test7z();
    TestTar();
    TestRar();
    TestDamage();
    Wipe(root);
    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
