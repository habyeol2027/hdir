#pragma once
#include <utility>

namespace core {

// Which panel a command works on. Two panels: 0 1. Four: 0 1 above 2 3.
struct PanelGrid {
    bool quad = false;
    int active = 0;
    int pinned = -1;  // always the target while there are four; -1: none. Kept, without effect, while there are two

    int Count() const { return quad ? 4 : 2; }
    // Where copies, moves and comparisons go: the one beside the active panel, unless another one is pinned.
    int Target() const { return quad && pinned >= 0 && pinned != active ? pinned : active ^ 1; }
    // The one that the quick view covers. With four, never the target, which must stay in sight.
    int Preview() const {
        if (!quad) return active ^ 1;
        return (active ^ 2) == Target() ? active ^ 1 : active ^ 2;
    }
    int Next(int step) const { return (active + step + Count()) % Count(); }  // step: 1 or -1
    int Side(int column) const { return (active & 2) | column; }  // in the row of the active panel
    // Whether a counts as the left one of the two: by column, then by row.
    static bool Before(int a, int b) { return (a & 1) != (b & 1) ? (a & 1) < (b & 1) : a < b; }
    // Degrees clockwise from the right, of the arrow from the active panel to the target.
    int Heading() const {
        int t = Target(), dx = (t & 1) - (active & 1), dy = (t >> 1) - (active >> 1);
        if (!dy) return dx < 0 ? 180 : 0;
        if (!dx) return dy > 0 ? 90 : 270;
        return dx > 0 ? (dy > 0 ? 45 : 315) : (dy > 0 ? 135 : 225);
    }

    void SetQuad(bool on) {
        quad = on;
        if (!on) active &= 1;  // the one above it; the lower row goes away
    }
    void Pin(int i) { pinned = pinned == i ? -1 : i; }
    // The active panel and the target have changed places. Both roles go with the panels.
    // Returns the two places.
    std::pair<int, int> Swap() {
        int a = active, t = Target();
        if (quad && pinned == t) pinned = a;
        else if (quad && pinned == a) pinned = t;
        active = t;
        return {a, t};
    }
};

}  // namespace core
