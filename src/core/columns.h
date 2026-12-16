#pragma once
#include <algorithm>

namespace core {

// The columns of a file list, in 96-DPI pixels. The name gets what the size and the date leave.
struct ColumnWidths {
    static constexpr int kMin = 40, kMinName = 120, kMaxWidth = 2000;
    enum Line { None, NameSize, SizeDate };

    int size = 76, date = 124;

    // What a list of that width shows. Narrow ones drop the date and then the size (0), to keep the name
    // readable; wide columns shrink as far as the name needs it.
    ColumnWidths Fit(int width) const {
        ColumnWidths c{width > 250 ? std::max(size, kMin) : 0, width > 380 ? std::max(date, kMin) : 0};
        int over = c.size + c.date + kMinName - width;
        for (int* w : {&c.date, &c.size}) {
            if (over <= 0 || !*w) continue;
            int cut = std::min(over, *w - kMin);
            *w -= cut;
            over -= cut;
        }
        return c;
    }

    // The widths after a line between two headings was dragged by dx. Each line moves on its own, until the
    // size is as narrow as it gets: then the line before it is pushed along.
    ColumnWidths Drag(Line line, int dx, int width) const {
        if (!dx) return *this;
        ColumnWidths now = Fit(width), to = *this;
        if (line == NameSize && now.size) {
            to.size = std::clamp(now.size - dx, kMin, std::max(kMin, width - kMinName - now.date));
            if (now.date) to.date = now.date;
        } else if (line == SizeDate && now.date) {
            to.date = std::clamp(now.date - dx, kMin, std::max(kMin, width - kMinName - kMin));
            to.size = std::max(kMin, now.size + now.date - to.date);
        }
        return to;
    }
};

}  // namespace core
