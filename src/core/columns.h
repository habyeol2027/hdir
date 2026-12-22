#pragma once
#include <algorithm>

namespace core {

// The columns of a file list, in 96-DPI pixels. Together they may be wider than the list, which scrolls then.
// The name is always shown; the others can be turned on and off.
struct ColumnWidths {
    enum Col { Name, Type, Size, Date, Created, Attr, kCols };
    static constexpr int kMin = 40, kMinName = 60, kMaxWidth = 2000;
    static constexpr int kReadable = 180;  // what a name that fills the list gets at least
    static constexpr int kUsual[kCols] = {0, 130, 76, 124, 124, 60};
    static constexpr unsigned kUsualShown = 1u << Name | 1u << Size | 1u << Date;

    int w[kCols] = {0, 130, 76, 124, 124, 60};  // name 0: as much as the others leave
    unsigned shown = kUsualShown;

    bool Shows(int c) const { return c == Name || (c > Name && c < kCols && (shown >> c & 1)); }
    void Show(int c, bool on) {
        if (c <= Name || c >= kCols) return;
        shown = on ? shown | 1u << c : shown & ~(1u << c);
    }
    int Others() const {
        int n = 0;
        for (int c = Name + 1; c < kCols; ++c) if (Shows(c)) n += w[c];
        return n;
    }
    ColumnWidths In(int width) const {
        ColumnWidths c = *this;
        if (!w[Name]) c.w[Name] = std::max(kReadable, width - Others());
        return c;
    }
    int Total() const { return w[Name] + Others(); }
    // The usual widths, with the same columns shown.
    ColumnWidths Usual() const {
        ColumnWidths u;
        u.shown = shown;
        return u;
    }

    // The widths after the line at the end of a column was dragged by dx, in a list of that width. Only that
    // column changes; those after it keep their widths and move along.
    ColumnWidths Drag(int col, int dx, int width) const {
        if (!dx || !Shows(col)) return *this;
        ColumnWidths to = In(width);
        to.w[col] = std::clamp(to.w[col] + dx, col == Name ? kMinName : kMin, kMaxWidth);
        return to;
    }
    // After a double click on the line at the end of a column, as in the Explorer: that column as wide as what it
    // shows needs, or its usual width when it shows nothing. The others stay. wanted: 0 for nothing.
    ColumnWidths Fit(int col, int wanted) const {
        if (!Shows(col)) return *this;
        ColumnWidths to = *this;
        to.w[col] = wanted <= 0 ? kUsual[col] : std::clamp(wanted, col == Name ? kMinName : kMin, kMaxWidth);
        return to;
    }
};

}  // namespace core
