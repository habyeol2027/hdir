#pragma once
#include <algorithm>

namespace core {

// Where things are in a list that runs in lines of cols items. One column: an ordinary list.
struct Grid {
    int cols = 1, count = 0;

    int Lines() const { return (count + cols - 1) / cols; }
    int LineOf(int i) const { return i / cols; }
    // dx: one by one, over the end of a line; dy: up and down. Up in the first line and down in the last one
    // stay where they are; down onto a shorter last line goes to its end.
    int Move(int i, int dx, int dy) const {
        if (!count) return 0;
        if (dx) return std::clamp(i + dx, 0, count - 1);
        if (cols == 1) return std::clamp(i + dy, 0, count - 1);
        int line = std::clamp(LineOf(i) + dy, 0, Lines() - 1);
        return std::min(line * cols + i % cols, count - 1);
    }
    // x, y: in cells from the corner of line top. -1: nothing there.
    int At(int x, int y, int top) const {
        if (x < 0 || x >= cols || y < 0) return -1;
        long long i = (long long)(top + y) * cols + x;
        return i < count ? (int)i : -1;
    }
    // Whether a rectangle touches item i. In pixels from the corner of the first item, for items of w by h.
    bool Touches(int i, int w, int h, int left, int top, int right, int bottom) const {
        int x = i % cols * w, y = LineOf(i) * h;
        return (cols == 1 || (left < x + w && right >= x)) && top < y + h && bottom >= y;
    }
    // The line to begin with, so that the same items stay in view when the number of columns changes.
    static int Retop(int top, int oldCols, int newCols) { return (int)((long long)top * oldCols / newCols); }
};

}  // namespace core
