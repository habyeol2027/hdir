#pragma once
#include <algorithm>

namespace core {

// The columns of a file list, in 96-DPI pixels: the name, the size, the date and some space after them.
// The name has no width of its own but gets what the others leave, so that it follows the width of the panel.
struct ColumnWidths {
    static constexpr int kMin = 40, kMinName = 120, kMaxWidth = 2000;
    enum Line { None, NameEnd, SizeEnd, DateEnd };

    int size = 76, date = 124;
    int space = 0;  // below 0: the last columns go beyond the edge of the panel by that much

    int Name(int width) const { return width - size - date - space; }

    // What a list of that width shows. Narrow ones drop the date and then the size (0), to keep the name
    // readable; for the same reason the space and then wide columns shrink.
    ColumnWidths Fit(int width) const {
        ColumnWidths c{width > 250 ? std::max(size, kMin) : 0, width > 380 ? std::max(date, kMin) : 0, 0};
        if (c.size) c.space = std::max(space, c.Least());
        int over = kMinName - c.Name(width);
        for (int* w : {&c.space, &c.date, &c.size}) {
            int cut = std::min(over, *w - (w == &c.space ? 0 : kMin));
            if (cut <= 0) continue;
            *w -= cut;
            over -= cut;
        }
        return c;
    }

    // The widths after the line at the end of a column was dragged by dx. Only that column changes; those
    // after it keep their widths and move along. The line itself always stays within the panel.
    ColumnWidths Drag(Line line, int dx, int width) const {
        ColumnWidths now = Fit(width), to = now;
        int room = now.space;  // how far the line can go to the right
        if (!dx || line == None || !now.size || (line == DateEnd && !now.date)) return *this;
        if (line == NameEnd) {
            room -= now.Least();
            dx = std::clamp(dx, std::min(0, kMinName - now.Name(width)), std::max(0, room));
        } else {
            int& w = line == SizeEnd ? to.size : to.date;
            if (line == SizeEnd && now.date) room += now.date - kMin;
            dx = std::clamp(dx, kMin - w, std::max(0, room));
            w += dx;
        }
        to.space -= dx;
        if (!now.date) to.date = date;
        return to;
    }

private:
    int Least() const { return date ? kMin - size - date : 0; }  // of the space: some of the size stays in view
};

}  // namespace core
