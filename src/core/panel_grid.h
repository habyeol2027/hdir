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

    // The previews. Each covers a panel, and stays on it until it is turned off or the panels themselves change.
    // The active panel is never covered.
    unsigned covered = 0;      // a bit for each covered panel; 0: no preview
    bool previewRows = false;  // with four panels: above or below the active one, not beside it
    bool previewTwo = false;   // with four panels: two, each for the panel next to it

    bool Covers(int i) const { return covered >> i & 1; }
    bool TwoPreviews() const { return (covered & (covered - 1)) != 0; }
    // The panel whose file the preview on panel i shows.
    int Source(int i) const { return !TwoPreviews() ? active : previewRows ? i ^ 2 : i ^ 1; }
    // Chooses anew what is covered, going by the active panel.
    void PlacePreviews() {
        if (Count() == 4) {
            int i = previewRows ? active ^ 2 : active ^ 1;
            covered = 1u << i;
            if (previewTwo) covered |= 1u << (previewRows ? i ^ 1 : i ^ 2);
        } else if (quad) {
            int wide = closed ^ 1, across = Shows(active ^ 2) ? active ^ 2 : active ^ 3;
            covered = 1u << (previewTwo && active != wide ? wide : previewRows ? across : Beside(active));
        } else {
            covered = 1u << (active ^ 1);
        }
    }

    bool Shows(int i) const { return quad ? i != closed : i < 2; }
    int Count() const { return quad ? (closed < 0 ? 4 : 3) : 2; }
    bool Wide(int i) const { return quad && closed == (i ^ 1); }
    // The other one of the row, or else the left one of the other row.
    int Beside(int i) const { return Shows(i ^ 1) ? i ^ 1 : (i & 2) ^ 2; }
    // Where copies, moves and comparisons go. -1: nowhere, as the active panel has a row of its own.
    int Other() const { return Shows(active ^ 1) ? active ^ 1 : -1; }
    int Next(int step) const {  // step: 1 or -1. Not to a covered one
        int n = quad ? 4 : 2, i = active;
        do i = (i + step + n) % n; while (!Shows(i) || Covers(i));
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
        if (covered && (!on || previewTwo)) PlacePreviews();
    }
    // The panel that the active one changes places with: the other one of its row or, if rows, the one above or
    // below it. A wide one is above or below both, and goes with the left one. -1: there is none.
    int Across(bool rows) const {
        if (!rows) return Other();
        if (!quad) return -1;
        if (Wide(active)) return Beside(active);
        return Shows(active ^ 2) ? active ^ 2 : active ^ 3;
    }
    // The active panel and panel t change places, and the active one stays so. A preview on t goes to the other place;
    // with two previews, both rows or both columns change. Returns the places to exchange.
    std::vector<std::pair<int, int>> Swap(int t) {
        int a = active, line = a ^ t ^ 3;
        std::vector<std::pair<int, int>> v{{a, t}};
        active = t;
        if (!Covers(t)) return v;
        if (TwoPreviews()) v.push_back({a ^ line, t ^ line});
        for (auto [x, y] : v) covered ^= 1u << x | 1u << y;
        return v;
    }
    // One panel less, down to two, which are then side by side. Returns which panel comes to each place.
    // Of two previews one is left: on the panel that has a row of its own now.
    std::array<int, 4> Close(int i) {
        std::array<int, 4> from{0, 1, 2, 3};
        if (!quad || !Shows(i)) return from;
        const bool preview = covered != 0;
        if (closed < 0 && TwoPreviews()) {
            covered = 1u << (i ^ 1);
            if ((active ^ i) < 2) active ^= 2;
        } else if (active == i) {
            active = Beside(i);
            for (int k = 0; k < 4 && Covers(active); ++k)
                if (k != i && Shows(k) && !Covers(k)) active = k;
        }
        if (closed < 0) {
            closed = i;
            if (Covers(i)) PlacePreviews();
            return from;
        }
        int left = 0, gone = 2;
        for (int k = 0; k < 4; ++k) from[k == i || k == closed ? gone++ : left++] = k;
        active = from[0] == active ? 0 : 1;
        quad = false;
        closed = -1;
        if (preview) PlacePreviews();
        return from;
    }
};

}  // namespace core
