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

}  // namespace core
