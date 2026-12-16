#include "core/inflate64.h"

#include <cstdint>
#include <cstring>
#include <vector>

namespace core {

namespace {

constexpr int kMaxBits = 15, kFast = 10;
constexpr size_t kWindow = 65536;

// A Huffman code: a table for the short ones, a search by length for the others.
struct Code {
    uint16_t fast[1 << kFast];  // symbol << 4 | length; 0: longer, or not in use
    uint16_t count[kMaxBits + 1], symbol[288];

    bool Build(const unsigned char* lengths, int n) {  // false: more codes than fit
        memset(count, 0, sizeof count);
        memset(fast, 0, sizeof fast);
        for (int i = 0; i < n; ++i) ++count[lengths[i]];
        count[0] = 0;
        int left = 1, at[kMaxBits + 2] = {}, next[kMaxBits + 2] = {};
        for (int l = 1; l <= kMaxBits; ++l) {
            left = left * 2 - count[l];
            if (left < 0) return false;
            at[l + 1] = at[l] + count[l];
            next[l + 1] = (next[l] + count[l]) << 1;
        }
        for (int i = 0; i < n; ++i) {
            int l = lengths[i];
            if (!l) continue;
            symbol[at[l]++] = (uint16_t)i;
            unsigned c = next[l]++, r = 0;
            if (l > kFast) continue;
            for (int b = 0; b < l; ++b) r |= (c >> b & 1) << (l - 1 - b);  // the first bit of a code comes lowest
            for (; r < 1u << kFast; r += 1u << l) fast[r] = (uint16_t)(i << 4 | l);
        }
        return true;
    }
};

// Throws nothing: after an error every read gives 0 and ok is false.
class Reader {
public:
    explicit Reader(const std::function<bool(const unsigned char*&, size_t&)>& source) : source_(source) {}
    bool ok = true;

    unsigned Bits(int n) {
        if (have_ < n) Fill();
        if (have_ < n) { ok = false; return 0; }
        unsigned v = (unsigned)(bits_ & ((1u << n) - 1));
        Drop(n);
        return v;
    }
    int Symbol(const Code& c) {
        if (have_ < kMaxBits) Fill();
        if (unsigned e = c.fast[bits_ & ((1 << kFast) - 1)]) {
            int l = e & 15;
            if (l > have_) { ok = false; return -1; }
            Drop(l);
            return e >> 4;
        }
        int code = 0, first = 0, index = 0;
        for (int l = 1; l <= kMaxBits && l <= have_; ++l) {
            code |= (int)(bits_ >> (l - 1) & 1);
            int n = c.count[l];
            if (code - n < first) { Drop(l); return c.symbol[index + code - first]; }
            index += n;
            first = (first + n) << 1;
            code <<= 1;
        }
        ok = false;
        return -1;
    }
    void ToByte() { Drop(have_ & 7); }

private:
    void Drop(int n) { bits_ >>= n; have_ -= n; }
    void Fill() {
        while (have_ <= 56) {
            if (!size_ && (end_ || !source_(data_, size_) || !size_)) { end_ = true; size_ = 0; return; }
            bits_ |= (uint64_t)*data_++ << have_;
            --size_;
            have_ += 8;
        }
    }

    const std::function<bool(const unsigned char*&, size_t&)>& source_;
    const unsigned char* data_ = nullptr;
    size_t size_ = 0;
    uint64_t bits_ = 0;
    int have_ = 0;
    bool end_ = false;
};

}  // namespace

bool Inflate64(const std::function<bool(const unsigned char*&, size_t&)>& source, const std::function<bool(const unsigned char*, size_t)>& sink) {
    // Where it differs from Deflate: the last length reaches to 65538, and two more distances to 65536.
    static const uint16_t lenBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 3};
    static const uint8_t lenBits[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 16};
    static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    struct Work { Code lit, dist; unsigned char window[kWindow]; };
    std::vector<Work> hold(1);
    Work& w = hold[0];
    Reader in(source);
    size_t pos = 0;
    bool full = false;  // the window has been filled once, so every distance is valid
    auto put = [&](unsigned char c) {
        w.window[pos++] = c;
        if (pos < kWindow) return true;
        pos = 0;
        full = true;
        return sink(w.window, kWindow);
    };
    for (bool last = false; !last;) {
        last = in.Bits(1);
        unsigned type = in.Bits(2);
        if (!in.ok || type == 3) return false;
        if (type == 0) {
            in.ToByte();
            unsigned n = in.Bits(16), check = in.Bits(16);
            if (!in.ok || n != (check ^ 0xFFFF)) return false;
            while (n--) {
                unsigned char c = (unsigned char)in.Bits(8);
                if (!in.ok || !put(c)) return false;
            }
            continue;
        }
        unsigned char l[288 + 32] = {};
        int nl = 288, nd = 32;
        if (type == 1) {
            for (int i = 0; i < 288; ++i) l[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
            memset(l + 288, 5, 32);
        } else {
            nl = (int)in.Bits(5) + 257;
            nd = (int)in.Bits(5) + 1;
            int nc = (int)in.Bits(4) + 4;
            unsigned char c[19] = {};
            for (int i = 0; i < nc; ++i) c[order[i]] = (unsigned char)in.Bits(3);
            if (!in.ok || nl > 286 || !w.lit.Build(c, 19)) return false;
            for (int i = 0; i < nl + nd;) {
                int s = in.Symbol(w.lit);
                if (!in.ok) return false;
                if (s < 16) { l[i++] = (unsigned char)s; continue; }
                if (s == 16 && !i) return false;
                unsigned char v = s == 16 ? l[i - 1] : 0;
                int n = s == 16 ? 3 + (int)in.Bits(2) : s == 17 ? 3 + (int)in.Bits(3) : 11 + (int)in.Bits(7);
                if (!in.ok || i + n > nl + nd) return false;
                while (n--) l[i++] = v;
            }
            if (!l[256]) return false;  // such a block would not end
        }
        if (!w.lit.Build(l, nl) || !w.dist.Build(l + nl, nd)) return false;
        for (;;) {
            int s = in.Symbol(w.lit);
            if (!in.ok) return false;
            if (s < 256) {
                if (!put((unsigned char)s)) return false;
                continue;
            }
            if (s == 256) break;
            if (s > 285) return false;
            unsigned n = lenBase[s - 257] + in.Bits(lenBits[s - 257]);
            int d = in.Symbol(w.dist);
            if (!in.ok) return false;
            int extra = d < 4 ? 0 : d / 2 - 1;
            size_t back = d < 4 ? d + 1 : ((size_t)(2 + (d & 1)) << extra) + 1 + in.Bits(extra);
            if (!in.ok || (!full && back > pos)) return false;
            while (n--) if (!put(w.window[(pos - back) & (kWindow - 1)])) return false;
        }
    }
    return !pos || sink(w.window, pos);
}

}  // namespace core
