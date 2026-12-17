#pragma once
#include <array>
#include <utility>

namespace core {

// Which panel a command works on. Two panels: 0 1. Four: 0 1 above 2 3. Three: as four, with one of them
// closed and the other one of its row as wide as both.
struct PanelGrid {
    bool quad = false;  // three or four
    int active = 0;
    int pinned = -1;  // always the target while there are more than two; -1: none. Kept, without effect, while there are two
    int closed = -1;  // -1: none. Only while quad

    bool Shows(int i) const { return quad ? i != closed : i < 2; }
    int Count() const { return quad ? (closed < 0 ? 4 : 3) : 2; }
    bool Wide(int i) const { return quad && closed == (i ^ 1); }
    // The other one of the row, or else the left one of the other row.
    int Beside(int i) const { return Shows(i ^ 1) ? i ^ 1 : (i & 2) ^ 2; }
    // Where copies, moves and comparisons go: the one beside the active panel, unless another one is pinned.
    int Target() const { return quad && pinned >= 0 && pinned != active && Shows(pinned) ? pinned : Beside(active); }
    // The one that the quick view covers. With more than two, never the target, which must stay in sight.
    int Preview() const {
        for (int i : {active ^ 2, active ^ 1, active ^ 3}) if (Shows(i) && i != Target()) return i;
        return Target();
    }
    int Next(int step) const {  // step: 1 or -1
        int n = quad ? 4 : 2, i = active;
        do i = (i + step + n) % n; while (!Shows(i));
        return i;
    }
    int Side(int column) const {  // in the row of the active panel
        int i = (active & 2) | column;
        return Shows(i) ? i : i ^ 1;
    }
    // Whether a counts as the left one of the two: by column, then by row. A wide one is in no column.
    bool Before(int a, int b) const { return (a & 1) != (b & 1) && !Wide(a) && !Wide(b) ? (a & 1) < (b & 1) : a < b; }
    // Degrees clockwise from the right, of the arrow from the active panel to the target.
    int Heading() const {
        int t = Target(), dx = Wide(t) ? 0 : Wide(active) ? (t & 1 ? 1 : -1) : (t & 1) - (active & 1), dy = (t >> 1) - (active >> 1);
        if (!dy) return dx < 0 ? 180 : 0;
        if (!dx) return dy > 0 ? 90 : 270;
        return dx > 0 ? (dy > 0 ? 45 : 315) : (dy > 0 ? 135 : 225);
    }

    void SetQuad(bool on) {  // four or two
        quad = on;
        closed = -1;
        if (!on) active &= 1;  // the one above it; the lower row goes away
    }
    void Pin(int i) { pinned = pinned == i ? -1 : i; }
    // The panel that the active one changes places with: the other one of its row or, if rows, the one above or
    // below it. A wide one is above or below both, and goes with the left one. -1: there is none.
    int Across(bool rows) const {
        if (!rows) return Shows(active ^ 1) ? active ^ 1 : -1;
        if (!quad) return -1;
        if (Wide(active)) return Beside(active);
        return Shows(active ^ 2) ? active ^ 2 : active ^ 3;
    }
    // The active panel and panel t have changed places. Being active and being pinned go with the panels.
    // Returns the two places.
    std::pair<int, int> Swap(int t) {
        int a = active;
        if (quad && pinned == t) pinned = a;
        else if (quad && pinned == a) pinned = t;
        active = t;
        return {a, t};
    }
    // One panel less, down to two, which are then side by side. Returns which panel comes to each place.
    std::array<int, 4> Close(int i) {
        std::array<int, 4> from{0, 1, 2, 3};
        if (!quad || !Shows(i)) return from;
        if (active == i) active = Beside(i);
        if (pinned == i) pinned = -1;
        if (closed < 0) {
            closed = i;
            return from;
        }
        int left = 0, gone = 2;
        for (int k = 0; k < 4; ++k) from[k == i || k == closed ? gone++ : left++] = k;
        int a = active, p = pinned;
        for (int k = 0; k < 4; ++k) {
            if (from[k] == a) active = k;
            if (from[k] == p) pinned = k;
        }
        quad = false;
        closed = -1;
        return from;
    }
};

}  // namespace core
