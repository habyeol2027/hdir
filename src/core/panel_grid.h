#pragma once
#include <array>
#include <utility>
#include <vector>

namespace core {

// Which panel a command works on. Two panels: 0 1. Four: 0 1 above 2 3. Three: as four, with one of them
// closed and the other one of its row as wide as both.
struct PanelGrid {
    bool quad = false;  // three or four
    int active = 0;
    int closed = -1;  // -1: none. Only while quad

    bool Shows(int i) const { return quad ? i != closed : i < 2; }
    int Count() const { return quad ? (closed < 0 ? 4 : 3) : 2; }
    bool Wide(int i) const { return quad && closed == (i ^ 1); }
    // The other one of the row, or else the left one of the other row.
    int Beside(int i) const { return Shows(i ^ 1) ? i ^ 1 : (i & 2) ^ 2; }
    // Where copies, moves and comparisons go. -1: nowhere, as the active panel has a row of its own.
    int Other() const { return Shows(active ^ 1) ? active ^ 1 : -1; }
    // The one that the quick view covers. With more than two, the one above or below, so that the other one stays in sight.
    int Preview() const { return !quad ? active ^ 1 : Shows(active ^ 2) ? active ^ 2 : active ^ 3; }
    int Next(int step) const {  // step: 1 or -1
        int n = quad ? 4 : 2, i = active;
        do i = (i + step + n) % n; while (!Shows(i));
        return i;
    }
    // The panel that Ctrl+n goes to: the n-th one shown (from 1), in reading order. -1: there are fewer.
    int Numbered(int n) const {
        for (int i = 0; i < 4; ++i)
            if (Shows(i) && --n == 0) return i;
        return -1;
    }
    // The panels shown, the left column first and in it the upper one: the order in which what is selected in them
    // goes into a comparison, from left to right.
    std::vector<int> LeftToRight() const {
        std::vector<int> v;
        for (int i : {0, 2, 1, 3})
            if (Shows(i)) v.push_back(i);
        return v;
    }
    int Side(int column) const {  // in the row of the active panel
        int i = (active & 2) | column;
        return Shows(i) ? i : i ^ 1;
    }
    void SetQuad(bool on) {  // four or two
        quad = on;
        closed = -1;
        if (!on) active &= 1;  // the one above it; the lower row goes away
    }
    // The panel that the active one changes places with: the other one of its row or, if rows, the one above or
    // below it. A wide one is above or below both, and goes with the left one. -1: there is none.
    int Across(bool rows) const {
        if (!rows) return Other();
        if (!quad) return -1;
        if (Wide(active)) return Beside(active);
        return Shows(active ^ 2) ? active ^ 2 : active ^ 3;
    }
    // The active panel and panel t have changed places, and the active one stays so. Returns the two places.
    std::pair<int, int> Swap(int t) {
        int a = active;
        active = t;
        return {a, t};
    }
    // One panel less, down to two, which are then side by side. Returns which panel comes to each place.
    std::array<int, 4> Close(int i) {
        std::array<int, 4> from{0, 1, 2, 3};
        if (!quad || !Shows(i)) return from;
        if (active == i) active = Beside(i);
        if (closed < 0) {
            closed = i;
            return from;
        }
        int left = 0, gone = 2;
        for (int k = 0; k < 4; ++k) from[k == i || k == closed ? gone++ : left++] = k;
        active = from[0] == active ? 0 : 1;
        quad = false;
        closed = -1;
        return from;
    }
};

}  // namespace core
