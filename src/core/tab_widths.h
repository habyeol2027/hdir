#pragma once
#include <algorithm>
#include <vector>

namespace core {

// The widths of tabs in a row. wish: what each would like. When the room is short, the widest ones give way first,
// but the open one keeps at least `least`, or its wish if that is less.
inline std::vector<int> TabWidths(std::vector<int> wish, int room, int open, int least) {
    auto fit = [](std::vector<int>& v, int room) {
        std::vector<int> s = v;
        std::sort(s.begin(), s.end());
        int cap = s.empty() ? 0 : s.back(), left = std::max(0, room);
        for (size_t i = 0; i < s.size(); left -= s[i++])
            if (int each = left / (int)(s.size() - i); s[i] > each) { cap = each; break; }
        for (int& w : v) w = std::min(w, cap);
    };
    std::vector<int> v = wish;
    int own = std::min({wish[open], least, std::max(0, room)});
    fit(v, room);
    if (v[open] >= own) return v;
    wish.erase(wish.begin() + open);
    fit(wish, room - own);
    wish.insert(wish.begin() + open, own);
    return wish;
}

// The tab that Alt and a digit opens: Alt+1 the first, Alt+9 the ninth, Alt+0 the tenth. -1: there is no such tab.
inline int TabOfDigit(int digit, int count) {
    int i = digit == 0 ? 9 : digit - 1;
    return digit >= 0 && digit <= 9 && i < count ? i : -1;
}

}  // namespace core
