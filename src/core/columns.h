#pragma once
#include <algorithm>

namespace core {

// The columns of a file list, in 96-DPI pixels. Together they may be wider than the list, which scrolls then.
struct ColumnWidths {
    static constexpr int kMin = 40, kMinName = 60, kMaxWidth = 2000;
    static constexpr int kReadable = 180;  // what a name that fills the list gets at least
    enum Line { None, NameEnd, SizeEnd, DateEnd };

    int size = 76, date = 124;
    int name = 0;  // 0: as much as the others leave

    ColumnWidths In(int width) const {
        ColumnWidths c = *this;
        if (!name) c.name = std::max(kReadable, width - size - date);
        return c;
    }
    int Total() const { return name + size + date; }

    // The widths after the line at the end of a column was dragged by dx, in a list of that width. Only that
    // column changes; those after it keep their widths and move along.
    ColumnWidths Drag(Line line, int dx, int width) const {
        if (!dx || line == None) return *this;
        ColumnWidths to = In(width);
        int& w = line == NameEnd ? to.name : line == SizeEnd ? to.size : to.date;
        w = std::clamp(w + dx, line == NameEnd ? kMinName : kMin, kMaxWidth);
        return to;
    }

    // After a double click on the line at the end of a column, as in the Explorer: that column as wide as what it
    // shows needs, or its usual width when it shows nothing. The others stay. wanted: 0 for nothing.
    ColumnWidths Fit(Line line, int wanted) const {
        if (line == None) return *this;
        ColumnWidths to = *this;
        const ColumnWidths usual;
        int& w = line == NameEnd ? to.name : line == SizeEnd ? to.size : to.date;
        if (wanted <= 0) w = line == NameEnd ? usual.name : line == SizeEnd ? usual.size : usual.date;
        else w = std::clamp(wanted, line == NameEnd ? kMinName : kMin, kMaxWidth);
        return to;
    }
};

}  // namespace core
