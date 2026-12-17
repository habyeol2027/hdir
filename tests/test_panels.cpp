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
            g.Swap();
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
    CHECK(PanelGrid::Before(0, 1) && !PanelGrid::Before(1, 0) && PanelGrid::Before(2, 1) && !PanelGrid::Before(3, 0));
    CHECK(PanelGrid::Before(0, 2) && !PanelGrid::Before(3, 1));
}

static void TestSwap() {
    for (int a = 0; a < 4; ++a)
        for (int pin = -1; pin < 4; ++pin) {
            auto g = Grid(true, a, pin);
            int t = g.Target();
            CHECK(g.Swap() == std::pair(a, t) && g.active == t && g.Target() == a);
            g.Swap();  // and back
            CHECK(g.active == a && g.pinned == pin && g.Target() == t);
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
    TestKept();
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
