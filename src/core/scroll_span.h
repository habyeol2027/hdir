#pragma once
#include <algorithm>

namespace core {

// The arithmetic of a scroll bar: `all` units of which `page` are in view, from `pos` on.
struct ScrollSpan {
    int all = 0, page = 0, pos = 0;

    bool Needed() const { return all > 1 && all > page; }
    int MaxPos() const { return std::max(0, all - std::max(page, 1)); }
    int ThumbSize(int track, int least) const {
        if (!Needed()) return 0;
        return std::min(track, std::max(least, (int)((long long)track * std::max(page, 1) / all)));
    }
    int ThumbAt(int track, int least) const {
        int room = track - ThumbSize(track, least);
        return MaxPos() ? (int)((long long)room * std::clamp(pos, 0, MaxPos()) / MaxPos()) : 0;
    }
    int PosFrom(int thumbAt, int track, int least) const {  // the reverse
        int room = track - ThumbSize(track, least);
        return room > 0 ? (int)(((long long)std::clamp(thumbAt, 0, room) * MaxPos() + room / 2) / room) : 0;
    }
};

}  // namespace core
