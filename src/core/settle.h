#pragma once
#include <algorithm>

namespace core {

// When to read a folder again that keeps changing: a quiet moment after the last change, but never later than
// a while after the first one, so a folder that is written to for minutes is still seen to grow.
struct Settle {
    static constexpr unsigned long long kQuiet = 500, kAtMost = 2000;  // milliseconds
    unsigned long long first = 0;  // 0: nothing waits

    // A change at now; the milliseconds to wait from now on.
    unsigned Changed(unsigned long long now) {
        if (!first) first = now;
        unsigned long long due = std::min(now + kQuiet, first + kAtMost);
        return (unsigned)(due > now ? due - now : 1);
    }
    void Done() { first = 0; }
};

}  // namespace core
