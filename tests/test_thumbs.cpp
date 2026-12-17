// The grid of the thumbnail view, the arithmetic of scroll bars, and reading thumbnails of files in a new folder under %TEMP%.
#include <windows.h>
#include <objbase.h>

#include <cstdio>
#include <string>

#include "core/grid.h"
#include "core/path_util.h"
#include "core/scroll_span.h"
#include "ui/thumbs.h"

using namespace core;
using namespace ui;
static int fails = 0, checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++fails; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static void TestGrid() {
    Grid one{1, 10};
    CHECK(one.Lines() == 10 && one.Move(0, 0, -1) == 0 && one.Move(8, 0, 5) == 9 && one.Move(3, 0, 4) == 7 && one.At(0, 3, 2) == 5);
    Grid g{4, 10};  // 0-3, 4-7, 8-9
    CHECK(g.Lines() == 3 && g.LineOf(7) == 1 && Grid({4, 8}).Lines() == 2 && Grid({4, 0}).Lines() == 0);
    CHECK(g.Move(3, 1, 0) == 4 && g.Move(4, -1, 0) == 3 && g.Move(0, -1, 0) == 0 && g.Move(9, 1, 0) == 9);
    CHECK(g.Move(1, 0, 1) == 5 && g.Move(2, 0, -1) == 2 && g.Move(8, 0, 1) == 8 && g.Move(6, 0, 1) == 9 && g.Move(1, 0, 50) == 9);
    CHECK(Grid({4, 0}).Move(0, 1, 0) == 0 && Grid({4, 0}).Move(0, 0, 1) == 0);
    CHECK(g.At(0, 0, 0) == 0 && g.At(3, 1, 0) == 7 && g.At(1, 1, 1) == 9 && g.At(2, 1, 1) == -1 && g.At(4, 0, 0) == -1 && g.At(-1, 0, 0) == -1);
    CHECK(Grid::Retop(6, 4, 3) == 8 && Grid::Retop(8, 3, 4) == 6 && Grid::Retop(0, 1, 9) == 0);

    auto touched = [](const Grid& k, int l, int t, int r, int b) {
        std::string s;
        for (int i = 0; i < k.count; ++i) if (k.Touches(i, 10, 20, l, t, r, b)) s += (char)('0' + i);
        return s;
    };
    CHECK(touched(one, 500, 25, 900, 45) == "12");  // a list: anywhere beside the rows will do
    CHECK(touched(one, 0, 20, 5, 39) == "1" && touched(one, 0, -50, 5, -1).empty() && touched(one, 0, 200, 5, 900).empty());
    CHECK(touched(one, 0, 180, 5, 9000) == "9" && touched(one, 3, 5, 3, 5) == "0");
    CHECK(touched(g, 10, 0, 29, 20) == "1256" && touched(g, 35, 30, 35, 59) == "7" && touched(g, 40, 0, 90, 90).empty());
    CHECK(touched(g, -5, -5, 90, 90) == "0123456789");
}

static void TestScroll() {
    ScrollSpan half{100, 50, 0};
    CHECK(half.Needed() && half.MaxPos() == 50 && half.ThumbSize(200, 20) == 100 && half.ThumbAt(200, 20) == 0);
    half.pos = 50;
    CHECK(half.ThumbAt(200, 20) == 100);  // the end of the list is the end of the track
    half.pos = 99;
    CHECK(half.ThumbAt(200, 20) == 100);
    CHECK(!ScrollSpan({50, 50, 0}).Needed() && !ScrollSpan({1, 0, 0}).Needed() && ScrollSpan({50, 50, 0}).ThumbSize(200, 20) == 0);
    CHECK(ScrollSpan({50, 80, 0}).PosFrom(10, 200, 20) == 0);
    ScrollSpan big{2000000000, 30, 1999999970};  // no overflow, and a thumb that can still be taken
    CHECK(big.ThumbSize(500, 28) == 28 && big.ThumbAt(500, 28) == 472 && big.PosFrom(472, 500, 28) == big.MaxPos());
    CHECK(big.PosFrom(-9, 500, 28) == 0 && big.PosFrom(9999, 500, 28) == big.MaxPos());
    CHECK(big.ThumbSize(10, 28) == 10 && big.ThumbAt(10, 28) == 0 && big.PosFrom(5, 10, 28) == 0);  // a track shorter than it
    for (int i = 0; i <= 50; ++i) {
        ScrollSpan s{100, 50, i};
        CHECK(s.PosFrom(s.ThumbAt(400, 20), 400, 20) == i);
    }
}

static void Put(const std::wstring& p, const std::string& s) {
    HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD n = 0;
    WriteFile(h, s.data(), (DWORD)s.size(), &n, nullptr);
    CloseHandle(h);
}
static std::string Bmp(int w, int h, unsigned top, unsigned bottom) {  // two colours, 0xRRGGBB
    BITMAPFILEHEADER f{};
    BITMAPINFOHEADER b{sizeof b, w, h, 1, 24, BI_RGB, 0, 0, 0, 0, 0};
    int line = (w * 3 + 3) & ~3;
    f.bfType = 0x4D42;
    f.bfOffBits = sizeof f + sizeof b;
    f.bfSize = f.bfOffBits + line * h;
    std::string s((char*)&f, sizeof f);
    s.append((char*)&b, sizeof b);
    for (int y = 0; y < h; ++y) {
        unsigned c = y < h / 2 ? bottom : top;
        std::string l(line, '\0');
        for (int x = 0; x < w; ++x) for (int k = 0; k < 3; ++k) l[x * 3 + k] = (char)(c >> 8 * k);
        s += l;
    }
    return s;
}
static unsigned Pixel(const Thumb& t, int x, int y) {
    DIBSECTION d{};
    GetObjectW(t.bmp, sizeof d, &d);
    return ((unsigned*)d.dsBm.bmBits)[y * t.w + x];
}
static bool Near(unsigned a, unsigned b) {
    for (int k = 0; k < 32; k += 8) if (std::abs((int)(a >> k & 255) - (int)(b >> k & 255)) > 12) return false;
    return true;
}
static Entry Of(const std::wstring& path) {
    WIN32_FIND_DATAW f{};
    FindClose(FindFirstFileW(path.c_str(), &f));
    Entry e;
    e.name = LeafName(path);
    e.size = f.nFileSizeLow;
    e.mtime = f.ftLastWriteTime;
    e.attr = f.dwFileAttributes;
    return e;
}

static void TestThumbs() {
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    const std::wstring dir = NormalizePath(tmp) + L"\\hdir_thumbs_" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(dir.c_str(), nullptr);
    const std::wstring wide = dir + L"\\넓은 그림.bmp", bad = dir + L"\\bad.bmp", none = dir + L"\\x.hdirtest";
    Put(wide, Bmp(800, 400, 0xFF0000, 0x0000FF));
    Put(bad, "this is no picture");
    Put(none, "data");
    HWND w = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    auto get = [&](const std::wstring& path, int px) -> const Thumb* {
        Entry e = Of(path);
        for (DWORD t0 = GetTickCount(); GetTickCount() - t0 < 20000;) {
            if (auto* t = WantThumbs(w, {{path, &e}}, px)[0]) return t;
            MSG m;
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 500, QS_ALLINPUT);
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
        }
        return nullptr;
    };
    const Thumb* t = get(wide, 128);
    CHECK(t && t->bmp && t->w == 128 && t->h == 64);
    if (t && t->bmp) CHECK(Near(Pixel(*t, 60, 8), 0xFFFF0000) && Near(Pixel(*t, 60, 55), 0xFF0000FF));  // not upside down
    t = get(wide, 256);
    CHECK(t && t->bmp && t->w == 256 && t->h == 128);
    t = get(bad, 128);
    CHECK(t && !t->bmp);
    t = get(none, 128);
    CHECK(t && !t->bmp);
    t = get(dir + L"\\gone.jpg", 128);
    CHECK(t && !t->bmp);
    // a changed file gets a new one; a file without one is tried again on request
    Put(wide, Bmp(400, 400, 0x00FF00, 0x00FF00));
    t = get(wide, 128);
    CHECK(t && t->bmp && t->w == 128 && t->h == 128 && Near(Pixel(*t, 60, 60), 0xFF00FF00));
    Entry e = Of(bad);
    CHECK(WantThumbs(w, {{bad, &e}}, 128)[0]);
    RetryThumbs();
    CHECK(!WantThumbs(w, {{bad, &e}}, 128)[0]);
    get(bad, 128);

    // memory stays within its limit, and what is shown is never thrown away
    std::vector<Entry> many(600, Of(wide));
    for (size_t i = 0; i < many.size(); ++i) many[i].mtime.dwLowDateTime += (DWORD)i + 1;
    for (int at = 0; at < 600; at += 50) {
        std::vector<ThumbWish> v;
        for (int i = at; i < at + 50; ++i) v.push_back({wide, &many[i]});
        bool all = false;
        for (DWORD t0 = GetTickCount(); !all && GetTickCount() - t0 < 20000; Sleep(10)) {
            all = true;
            for (auto* x : WantThumbs(w, v, 256)) all = all && x && x->bmp;
        }
        CHECK(all);
    }
    WantThumbs(w, {}, 256);
    CHECK(ThumbBytes() <= 96u << 20 && ThumbBytes() > 48u << 20);
    DestroyWindow(w);
    for (auto& f : {wide, bad, none}) DeleteFileW(f.c_str());
    CHECK(RemoveDirectoryW(dir.c_str()));
}

int wmain() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    TestGrid();
    TestScroll();
    TestThumbs();
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
