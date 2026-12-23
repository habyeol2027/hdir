// Which panel a command goes to with two and with four panels, and what is kept of those that are hidden.
#include <windows.h>

#include <cstdio>
#include <set>
#include <string>

#include "core/panel_grid.h"
#include "core/path_util.h"
#include "core/popup_place.h"
#include "core/settings.h"
#include "core/tab_widths.h"

using namespace core;
static int fails = 0, checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++fails; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static PanelGrid Grid(int active, bool quad = true, int closed = -1) {
    PanelGrid g;
    g.quad = quad;
    g.active = active;
    g.closed = closed;
    return g;
}

using Places = std::vector<std::pair<int, int>>;

// A screen from 0 to 1000, the button somewhere on it.
static void TestPopup() {
    auto at = [](int want, int button, bool up, int top, int height) {
        auto p = PlacePopup(want, button, button + 30, 0, 1000, up);
        return p.top == top && p.height == height;
    };
    CHECK(at(300, 50, false, 80, 300) && at(300, 900, true, 600, 300));       // at the side it asks for
    CHECK(at(300, 800, false, 500, 300) && at(300, 100, true, 130, 300));     // at the other one, where it fits
    CHECK(at(2000, 50, false, 80, 920) && at(2000, 900, true, 0, 900));       // nowhere: to be scrolled
    CHECK(at(2000, 700, false, 0, 700) && at(2000, 200, true, 230, 770));     // and then at the larger side
    CHECK(at(920, 50, false, 80, 920) && at(921, 50, false, 80, 920));
    auto out = PlacePopup(100, -50, -20, 0, 1000, false);                     // the button is beyond the edge
    CHECK(out.top == -20 && out.height == 100 && PlacePopup(0, 5, 10, 0, 1000, true).height == 0);
}

static void TestTwo() {
    for (int a : {0, 1}) {
        auto g = Grid(a, false);
        CHECK(g.Count() == 2 && g.Other() == !a && g.Next(1) == !a && g.Next(-1) == !a);
        CHECK(g.Side(0) == 0 && g.Side(1) == 1 && g.Across(false) == !a && g.Across(true) == -1);
        g.Swap(!a);
        CHECK(g.active == !a);
    }
}

static void TestFour() {
    for (int a = 0; a < 4; ++a) {
        auto g = Grid(a);
        CHECK(g.Other() == (a ^ 1));
        CHECK(g.Side(0) == (a < 2 ? 0 : 2) && g.Side(1) == (a < 2 ? 1 : 3));
        for (int step : {1, -1}) {
            std::set<int> seen;
            for (int i = 0; i < 4; ++i) {
                seen.insert(g.active);
                g.active = g.Next(step);
            }
            CHECK(seen.size() == 4 && g.active == a);
        }
        for (bool rows : {false, true}) {
            int t = g.Across(rows);
            CHECK(t == (rows ? a ^ 2 : a ^ 1));
            CHECK(g.Swap(t) == Places({{a, t}}) && g.active == t && g.Across(rows) == a);
            g.Swap(a);  // and back
            CHECK(g.active == a);
        }
        g.SetQuad(false);
        CHECK(g.active == a % 2 && g.Other() == !(a % 2));
        g.SetQuad(true);
        CHECK(g.active == a % 2 && g.Count() == 4);
    }
    CHECK(Grid(0).Next(1) == 1 && Grid(1).Next(1) == 2 && Grid(0).Next(-1) == 3);
}

static void TestThree() {
    for (int c = 0; c < 4; ++c) {
        int wide = c ^ 1, other = (c & 2) ^ 2;  // other: the left one of the row with two
        CHECK(Grid(wide, true, c).Count() == 3 && Grid(wide, true, c).Wide(wide) && !Grid(wide, true, c).Wide(other) && !Grid(wide, true, c).Shows(c));
        CHECK(Grid(wide, true, c).Side(0) == wide && Grid(wide, true, c).Side(1) == wide && Grid(other, true, c).Side(1) == other + 1);
        for (int a = 0; a < 4; ++a) {
            if (a == c) continue;
            auto g = Grid(a, true, c);
            int o = g.Across(true);
            CHECK(g.Other() == (a == wide ? -1 : a ^ 1));  // nothing is copied up or down
            for (int step : {1, -1}) {
                std::set<int> seen;
                for (int i = 0; i < 3; ++i) {
                    seen.insert(g.active);
                    g.active = g.Next(step);
                }
                CHECK(seen.size() == 3 && !seen.count(c) && g.active == a);
            }
            CHECK(g.Across(false) == g.Other() && o == (a == wide ? other : wide));
            CHECK(g.Swap(o) == Places({{a, o}}) && g.active == o);
        }
    }
}

static unsigned Bits(std::initializer_list<int> v) {
    unsigned b = 0;
    for (int i : v) b |= 1u << i;
    return b;
}

// What must hold whatever is done: the active panel is in sight, and so are the covered ones.
static bool Sound(const PanelGrid& g) {
    if (!g.covered || !g.Shows(g.active) || g.Covers(g.active) || (g.TwoPreviews() && g.Count() != 4)) return false;
    for (int i = 0; i < 4; ++i)
        if (g.Covers(i) && (!g.Shows(i) || !g.Shows(g.Source(i)) || g.Covers(g.Source(i)))) return false;
    return g.Shows(g.Next(1)) && !g.Covers(g.Next(1)) && !g.Covers(g.Next(-1));
}

static PanelGrid Preview(int active, bool rows, bool two, bool quad = true, int closed = -1) {
    auto g = Grid(active, quad, closed);
    g.previewRows = rows;
    g.previewTwo = two;
    g.PlacePreviews();
    return g;
}

static void TestPreview() {
    for (int a = 0; a < 4; ++a) {
        CHECK(Preview(a, false, false).covered == Bits({a ^ 1}) && Preview(a, true, false).covered == Bits({a ^ 2}));
        // It stays where it is, whichever panel becomes the active one, and shows the file of that one.
        for (bool rows : {false, true}) {
            auto g = Preview(a, rows, false);
            unsigned was = g.covered;
            std::set<int> seen;
            for (int i = 0; i < 3; ++i) {
                g.active = g.Next(1);
                seen.insert(g.active);
                CHECK(Sound(g) && g.covered == was && g.Source(rows ? a ^ 2 : a ^ 1) == g.active);
            }
            CHECK(seen.size() == 3);
        }
    }
    // Two: a whole column or a whole row, each for the panel next to it.
    auto g = Preview(0, false, true);
    CHECK(g.covered == Bits({1, 3}) && g.Source(1) == 0 && g.Source(3) == 2 && g.Next(1) == 2 && g.Next(-1) == 2);
    g.active = 2;
    CHECK(g.Source(1) == 0 && g.Source(3) == 2);
    g = Preview(3, false, true);
    CHECK(g.covered == Bits({0, 2}) && g.Source(0) == 1 && g.Source(2) == 3);
    g = Preview(1, true, true);
    CHECK(g.covered == Bits({2, 3}) && g.Source(2) == 0 && g.Source(3) == 1);
    // One panel is closed: the one that is alone in its row is the preview now.
    g = Preview(0, false, true);
    g.active = 2;
    g.Close(2);
    CHECK(g.covered == Bits({3}) && g.active == 0 && g.Source(3) == 0 && Sound(g));
    g = Preview(0, false, true);
    g.Close(2);
    CHECK(g.covered == Bits({3}) && g.active == 0 && Sound(g));
    g = Preview(0, true, true);
    g.Close(1);
    CHECK(g.covered == Bits({0}) && g.active == 2 && Sound(g));
    // Three from the beginning, with either setting.
    CHECK(Preview(0, false, true, true, 2).covered == Bits({3}) && Preview(3, false, true, true, 2).covered == Bits({0}));
    CHECK(Preview(0, false, false, true, 2).covered == Bits({1}) && Preview(0, true, false, true, 2).covered == Bits({3}));
    // The columns change places: the previews go to the left, and both files to the right.
    g = Preview(0, false, true);
    CHECK(g.Swap(1) == Places({{0, 1}, {2, 3}}) && g.active == 1 && g.covered == Bits({0, 2}) && Sound(g));
    CHECK(g.Swap(3) == Places({{1, 3}}) && g.active == 3 && g.covered == Bits({0, 2}));
    g = Preview(0, true, true);
    CHECK(g.Swap(2) == Places({{0, 2}, {1, 3}}) && g.active == 2 && g.covered == Bits({0, 1}) && Sound(g));

    for (int s = 0; s < 4; ++s)
        for (int a = 0; a < 4; ++a) {
            const bool rows = s & 1, two = s & 2;
            if (a < 2) {
                auto t = Preview(a, rows, two, false);
                CHECK(t.covered == Bits({!a}) && Sound(t));
                t.Swap(!a);
                CHECK(t.covered == Bits({a}) && t.active == !a && Sound(t));
                t.SetQuad(true);
                CHECK(Sound(t) && t.TwoPreviews() == two && (two || t.covered == Bits({a})));
                t.SetQuad(false);
                CHECK(Sound(t) && t.Count() == 2);
            }
            for (int now = 0; now < 4; ++now)
                for (int first = 0; first < 4; ++first) {
                    auto t = Preview(a, rows, two);
                    if (t.Covers(now)) continue;
                    t.active = now;
                    unsigned was = t.covered;
                    bool on = t.Covers(first);
                    t.Close(first);
                    CHECK(Sound(t) && t.Count() == 3 && (two ? t.covered == Bits({first ^ 1}) : on || t.covered == was));
                    CHECK(two || on || now == first || t.active == now);
                    for (bool r : {false, true}) {
                        auto u = t;
                        if (int o = u.Across(r); o >= 0) u.Swap(o);
                        CHECK(Sound(u));
                    }
                    auto four = t;
                    four.SetQuad(true);
                    CHECK(Sound(four) && four.active == t.active && four.TwoPreviews() == two && (two || four.covered == t.covered));
                    for (int second = 0; second < 4; ++second) {
                        if (second == first) continue;
                        auto u = t;
                        auto from = u.Close(second);
                        CHECK(Sound(u) && u.Count() == 2);
                        // What was the preview is it still, unless it is the one that was closed.
                        if (!t.Covers(second)) CHECK(t.Covers(from[u.active ^ 1]));
                    }
                }
        }
}

// Ctrl+1 to Ctrl+4: the panels shown, counted in reading order.
static void TestNumbers() {
    auto two = Grid(0, false);
    CHECK(two.Numbered(1) == 0 && two.Numbered(2) == 1 && two.Numbered(3) == -1 && two.Numbered(4) == -1);
    auto four = Grid(0);
    for (int n = 1; n <= 4; ++n) CHECK(four.Numbered(n) == n - 1);
    CHECK(Grid(0, true, 1).Numbered(1) == 0 && Grid(0, true, 1).Numbered(2) == 2 && Grid(0, true, 1).Numbered(3) == 3);  // wide above
    CHECK(Grid(0, true, 0).Numbered(1) == 1 && Grid(0, true, 0).Numbered(2) == 2 && Grid(0, true, 0).Numbered(3) == 3);
    // What is selected goes into a comparison from the left column, the upper panel first.
    using V = std::vector<int>;
    CHECK(two.LeftToRight() == V({0, 1}) && four.LeftToRight() == V({0, 2, 1, 3}));
    CHECK(Grid(0, true, 1).LeftToRight() == V({0, 2, 3}) && Grid(0, true, 2).LeftToRight() == V({0, 1, 3}));
    CHECK(Grid(0, true, 3).Numbered(1) == 0 && Grid(0, true, 3).Numbered(2) == 1 && Grid(0, true, 3).Numbered(3) == 2);  // wide below
    CHECK(Grid(0, true, 2).Numbered(3) == 3);
    for (int c = 0; c < 4; ++c) CHECK(Grid(0, true, c).Numbered(4) == -1 && Grid(0, true, c).Numbered(0) == -1);
}

static void TestClose() {
    using Order = std::array<int, 4>;
    const Order same{0, 1, 2, 3};
    for (int first = 0; first < 4; ++first)
        for (int second = 0; second < 4; ++second)
            for (int a = 0; a < 4; ++a) {
                if (first == second) continue;
                auto g = Grid(a);
                CHECK(g.Close(first) == same && g.Count() == 3 && g.closed == first);
                CHECK(g.active == (a == first ? first ^ 1 : a));
                CHECK(g.Close(first) == same && g.Count() == 3);  // already gone
                int was = g.active;
                Order o = g.Close(second);
                CHECK(g.Count() == 2 && g.closed == -1 && o[0] < o[1] && o[2] < o[3]);
                CHECK(std::set<int>(o.begin(), o.end()).size() == 4 && std::set<int>({o[2], o[3]}) == std::set<int>({first, second}));
                CHECK(g.active < 2 && (was == second || o[g.active] == was));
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

static void TestTabs() {
    using V = std::vector<int>;
    CHECK(TabWidths({80, 170, 120}, 400, 0, 100) == V({80, 170, 120}) && TabWidths({90}, 400, 0, 100) == V({90}));
    CHECK(TabWidths({80, 170, 120}, 300, 0, 100) == V({80, 110, 110}));  // the short one keeps its width
    CHECK(TabWidths({170, 170, 170}, 180, 1, 100) == V({40, 100, 40}));  // the open one stays readable
    CHECK(TabWidths({170, 80, 170}, 180, 1, 100) == V({50, 80, 50}));
    CHECK(TabWidths({170, 170}, 60, 0, 100) == V({60, 0}) && TabWidths({170, 170}, -5, 1, 100) == V({0, 0}));
    for (int room = 0; room < 1000; room += 7)
        for (int open = 0; open < 5; ++open) {
            int sum = 0;
            for (int w : TabWidths({80, 95, 170, 133, 170}, room, open, 100)) sum += w;
            CHECK(sum <= room && (room < 648 || sum == 648));
        }
    // Alt+1 to Alt+9, then Alt+0 for the tenth.
    CHECK(TabOfDigit(1, 3) == 0 && TabOfDigit(3, 3) == 2 && TabOfDigit(4, 3) == -1 && TabOfDigit(0, 3) == -1);
    CHECK(TabOfDigit(9, 10) == 8 && TabOfDigit(0, 10) == 9 && TabOfDigit(0, 12) == 9 && TabOfDigit(1, 0) == -1);
    CHECK(TabOfDigit(-1, 12) == -1 && TabOfDigit(10, 12) == -1);
}

int wmain() {
    TestPopup();
    TestTwo();
    TestFour();
    TestThree();
    TestPreview();
    TestNumbers();
    TestClose();
    TestKept();
    TestTabs();
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
