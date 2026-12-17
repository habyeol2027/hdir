// Which panel a command goes to with two and with four panels, and what is kept of those that are hidden.
#include <windows.h>

#include <cstdio>
#include <set>
#include <string>

#include "core/panel_grid.h"
#include "core/path_util.h"
#include "core/settings.h"

using namespace core;
static int fails = 0, checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++fails; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static PanelGrid Grid(bool quad, int active, int pinned = -1) {
    PanelGrid g;
    g.quad = quad;
    g.active = active;
    g.pinned = pinned;
    return g;
}

static void TestTwo() {
    for (int pin = -1; pin < 4; ++pin)  // one pinned earlier, among four, has no effect
        for (int a : {0, 1}) {
            auto g = Grid(false, a, pin);
            CHECK(g.Count() == 2 && g.Target() == !a && g.Preview() == !a && g.Next(1) == !a && g.Next(-1) == !a);
            CHECK(g.Side(0) == 0 && g.Side(1) == 1 && g.Heading() == (a ? 180 : 0));
            CHECK(g.Across(false) == !a && g.Across(true) == -1);
            g.Swap(!a);
            CHECK(g.active == !a && g.pinned == pin);
        }
}

static void TestTarget() {
    const int beside[] = {1, 0, 3, 2};
    for (int a = 0; a < 4; ++a)
        for (int pin = -1; pin < 4; ++pin) {
            auto g = Grid(true, a, pin);
            CHECK(g.Target() == (pin < 0 || pin == a ? beside[a] : pin));
            CHECK(g.Target() != a && g.Preview() != a && g.Preview() != g.Target());
            CHECK(g.Side(0) == (a < 2 ? 0 : 2) && g.Side(1) == (a < 2 ? 1 : 3));
        }
    CHECK(Grid(true, 0).Preview() == 2 && Grid(true, 3).Preview() == 1 && Grid(true, 0, 2).Preview() == 1);

    auto g = Grid(true, 0);
    g.Pin(3);
    CHECK(g.pinned == 3 && g.Target() == 3);
    g.Pin(2);
    CHECK(g.pinned == 2);
    g.Pin(2);
    CHECK(g.pinned == -1 && g.Target() == 1);
}

static void TestHeading() {
    CHECK(Grid(true, 0).Heading() == 0 && Grid(true, 3).Heading() == 180);
    CHECK(Grid(true, 0, 2).Heading() == 90 && Grid(true, 3, 1).Heading() == 270);
    CHECK(Grid(true, 0, 3).Heading() == 45 && Grid(true, 1, 2).Heading() == 135);
    CHECK(Grid(true, 3, 0).Heading() == 225 && Grid(true, 2, 1).Heading() == 315);
}

static void TestOrder() {
    for (int step : {1, -1}) {
        auto g = Grid(true, 0);
        std::set<int> seen;
        for (int i = 0; i < 4; ++i) {
            seen.insert(g.active);
            g.active = g.Next(step);
        }
        CHECK(seen.size() == 4 && g.active == 0);
    }
    CHECK(Grid(true, 0).Next(1) == 1 && Grid(true, 1).Next(1) == 2 && Grid(true, 0).Next(-1) == 3);
    // Left is left, from whichever side the comparison is started.
    CHECK(Grid(true, 0).Before(0, 1) && !Grid(true, 0).Before(1, 0) && Grid(true, 0).Before(2, 1) && !Grid(true, 0).Before(3, 0));
    CHECK(Grid(true, 0).Before(0, 2) && !Grid(true, 0).Before(3, 1));
}

static void TestSwap() {
    for (int a = 0; a < 4; ++a)
        for (int pin = -1; pin < 4; ++pin) {
            auto g = Grid(true, a, pin);
            for (bool rows : {false, true}) {
                int t = g.Across(rows);
                CHECK(t == (rows ? a ^ 2 : a ^ 1));
                CHECK(g.Swap(t) == std::pair(a, t) && g.active == t && g.Across(rows) == a);
                CHECK(g.pinned == (pin == a ? t : pin == t ? a : pin));  // it goes with its panel
                g.Swap(a);  // and back
                CHECK(g.active == a && g.pinned == pin);
            }
        }
}

static void TestSwitch() {
    for (int a = 0; a < 4; ++a) {
        auto g = Grid(true, a, 2);
        g.SetQuad(false);
        CHECK(g.active == a % 2 && g.Target() == !(a % 2) && g.pinned == 2);
        g.SetQuad(true);
        CHECK(g.active == a % 2 && g.Target() == 2);
    }
}

static PanelGrid Three(int closed, int active, int pinned = -1) {
    auto g = Grid(true, active, pinned);
    g.closed = closed;
    return g;
}

static void TestThree() {
    for (int c = 0; c < 4; ++c) {
        int wide = c ^ 1, other = (c & 2) ^ 2;  // other: the left one of the row with two
        CHECK(Three(c, wide).Count() == 3 && Three(c, wide).Wide(wide) && !Three(c, wide).Wide(other) && !Three(c, wide).Shows(c));
        CHECK(Three(c, wide).Target() == other && Three(c, other).Target() == other + 1 && Three(c, other + 1).Target() == other);
        CHECK(Three(c, wide).Side(0) == wide && Three(c, wide).Side(1) == wide && Three(c, other).Side(1) == other + 1);
        CHECK(Three(c, wide).Heading() == (c < 2 ? 135 : 225) && Three(c, other, wide).Heading() == (c < 2 ? 270 : 90));
        CHECK(Three(c, wide).Before(0, 2) && !Three(c, wide).Before(other, wide) == (c < 2));
        for (int a = 0; a < 4; ++a)
            for (int pin = -1; pin < 4; ++pin) {
                if (a == c) continue;
                auto g = Three(c, a, pin);
                int t = g.Target(), v = g.Preview();
                CHECK(t != a && t != c && v != a && v != c && v != t);
                if (pin >= 0 && pin != c && pin != a) CHECK(t == pin);
                for (int step : {1, -1}) {
                    std::set<int> seen;
                    for (int i = 0; i < 3; ++i) {
                        seen.insert(g.active);
                        g.active = g.Next(step);
                    }
                    CHECK(seen.size() == 3 && !seen.count(c) && g.active == a);
                }
                CHECK(g.Across(false) == (a == wide ? -1 : a ^ 1));
                int o = g.Across(true);
                CHECK(o == (a == wide ? other : wide));
                CHECK(g.Swap(o) == std::pair(a, o) && g.active == o && g.Shows(g.Target()));
            }
    }
}

static void TestClose() {
    using Order = std::array<int, 4>;
    const Order same{0, 1, 2, 3};
    for (int first = 0; first < 4; ++first)
        for (int second = 0; second < 4; ++second)
            for (int a = 0; a < 4; ++a)
                for (int pin = -1; pin < 4; ++pin) {
                    if (first == second) continue;
                    auto g = Grid(true, a, pin);
                    CHECK(g.Close(first) == same && g.Count() == 3 && g.closed == first);
                    CHECK(g.active == (a == first ? first ^ 1 : a) && g.pinned == (pin == first ? -1 : pin));
                    CHECK(g.Close(first) == same && g.Count() == 3);  // already gone
                    int was = g.active, held = g.pinned;
                    Order o = g.Close(second);
                    CHECK(g.Count() == 2 && g.closed == -1 && o[0] < o[1] && o[2] < o[3]);
                    CHECK(std::set<int>(o.begin(), o.end()).size() == 4 && std::set<int>({o[2], o[3]}) == std::set<int>({first, second}));
                    CHECK(g.active < 2 && (was == second || o[g.active] == was));
                    CHECK(held < 0 || held == second ? g.pinned == -1 : o[g.pinned] == held);
                    CHECK(g.Close(0) == same && g.Count() == 2);  // never less than two
                    g.SetQuad(true);
                    CHECK(g.Count() == 4);
                }
}

// The lower panels are not even made while there are two, and yet what was saved of them must stay.
static void TestKept() {
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    std::wstring file = NormalizePath(tmp) + L"\\hdir_panels_" + std::to_wstring(GetCurrentProcessId()) + L".ini";
    Settings old, next, read;
    old.SetInt("panel3.tabs", 2);
    old.Set("panel3.tab0", L"C:\\한글=폴더");
    old.Set("panel3.tab1", L"D:\\b");
    old.Set("panel4.tab0", L"D:\\c");
    old.Set("left.tab0", L"C:\\old");
    next.Set("left.tab0", L"C:\\new");
    next.CopyFrom(old, "panel3.");
    CHECK(next.Save(file) && read.Load(file));
    CHECK(read.GetInt("panel3.tabs", 0) == 2 && read.Get("panel3.tab0") == L"C:\\한글=폴더" && read.Get("panel3.tab1") == L"D:\\b");
    CHECK(read.Get("panel4.tab0").empty() && read.Get("left.tab0") == L"C:\\new");
    CHECK(read.Has("panel3.tabs") && !read.Has("panel4.tabs"));
    CHECK(DeleteFileW(file.c_str()));
}

int wmain() {
    TestTwo();
    TestTarget();
    TestHeading();
    TestOrder();
    TestSwap();
    TestSwitch();
    TestThree();
    TestClose();
    TestKept();
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
