#include "core/text_diff.h"

#include <algorithm>
#include <cwctype>
#include <unordered_map>

#include "core/document.h"
#include "core/i18n.h"
#include "core/path_util.h"

namespace core {

namespace {

using Flags = std::vector<char>;

// Myers' algorithm, dividing at the middle of the shortest way through. Where the two sides have
// little in common it settles for a good division, so that the time stays in proportion to the size.
class Matcher {
public:
    Matcher(const std::vector<int>& a, const std::vector<int>& b, Flags& ka, Flags& kb, const std::atomic<bool>& cancel)
        : a_(a), b_(b), ka_(ka), kb_(kb), cancel_(cancel), f_(2 * kLimit + 5), r_(2 * kLimit + 5) {}

    bool Run() {
        boxes_.push_back({0, (int)a_.size(), 0, (int)b_.size()});
        while (!boxes_.empty()) {
            if (cancel_) return false;
            Box x = boxes_.back();
            boxes_.pop_back();
            while (x.a0 < x.a1 && x.b0 < x.b1 && a_[x.a0] == b_[x.b0]) Keep(x.a0++, x.b0++);
            while (x.a0 < x.a1 && x.b0 < x.b1 && a_[x.a1 - 1] == b_[x.b1 - 1]) Keep(--x.a1, --x.b1);
            if (x.a0 < x.a1 && x.b0 < x.b1) Divide(x);
        }
        return true;
    }

private:
    static constexpr int kLimit = 1024;
    struct Box { int a0, a1, b0, b1; };

    void Keep(int i, int j) { ka_[i] = kb_[j] = 1; }

    // Extends the ways on diagonal k by one edit. v: how far each has got in a, -1: not at all.
    template <class Same>
    static int Extend(std::vector<int>& v, int k, int n, int m, Same same, int& from) {
        const int o = kLimit + 2;
        int x = -1;
        if (int p = v[o + k - 1]; p >= 0 && p < n) x = p + 1;
        if (int p = v[o + k + 1]; p >= 0 && p - k <= m) x = std::max(x, p);
        from = x;
        if (x >= 0) while (x < n && x - k < m && same(x, x - k)) ++x;
        return v[o + k] = x;
    }

    void Divide(const Box& q) {
        const int n = q.a1 - q.a0, m = q.b1 - q.b0, delta = n - m, o = kLimit + 2;
        auto ahead = [&](int x, int y) { return a_[q.a0 + x] == b_[q.b0 + y]; };
        auto back = [&](int x, int y) { return a_[q.a1 - 1 - x] == b_[q.b1 - 1 - y]; };
        auto split = [&](int x0, int x1, int k) {  // the matching run between x0 and x1 on diagonal k
            for (int x = x0; x < x1; ++x) Keep(q.a0 + x, q.b0 + x - k);
            boxes_.push_back({q.a0, q.a0 + x0, q.b0, q.b0 + x0 - k});
            boxes_.push_back({q.a0 + x1, q.a1, q.b0 + x1 - k, q.b1});
        };
        f_[o] = r_[o] = 0;  // the first elements differ, and so do the last ones
        f_[o - 1] = f_[o + 1] = r_[o - 1] = r_[o + 1] = -1;
        for (int d = 1;; ++d) {
            f_[o - d - 1] = f_[o + d + 1] = r_[o - d - 1] = r_[o + d + 1] = -1;
            int lo = -d, hi = d, from;
            if (lo < -m) lo = -m + ((d - m) & 1);
            if (hi > n) hi = n - ((d - n) & 1);
            for (int k = lo; k <= hi; k += 2) {
                int x = Extend(f_, k, n, m, ahead, from), c = delta - k;
                if (x >= 0 && (delta & 1) && std::abs(c) < d && r_[o + c] >= 0 && x + r_[o + c] >= n) return split(from, x, k);
            }
            for (int k = lo; k <= hi; k += 2) {
                int x = Extend(r_, k, n, m, back, from), c = delta - k;
                if (x >= 0 && !(delta & 1) && std::abs(c) <= d && f_[o + c] >= 0 && x + f_[o + c] >= n) return split(n - x, n - from, c);
            }
            if (d < kLimit) continue;
            int best = -1, at = 0;
            for (int k = lo; k <= hi; k += 2)
                if (f_[o + k] >= 0 && 2 * f_[o + k] - k > best) { best = 2 * f_[o + k] - k; at = k; }
            return split(f_[o + at], f_[o + at], at);
        }
    }

    const std::vector<int>&a_, &b_;
    Flags &ka_, &kb_;
    const std::atomic<bool>& cancel_;
    std::vector<int> f_, r_;
    std::vector<Box> boxes_;
};

// Marks what the two sides have in common. What occurs on one side only is left out beforehand.
bool Match(const std::vector<int>& a, const std::vector<int>& b, int ids, Flags& ka, Flags& kb, const std::atomic<bool>& cancel) {
    ka.assign(a.size(), 0);
    kb.assign(b.size(), 0);
    Flags in(ids, 0);
    for (int i : a) in[i] |= 1;
    for (int i : b) in[i] |= 2;
    std::vector<int> a2, b2, ia, ib;
    for (size_t i = 0; i < a.size(); ++i) if (in[a[i]] == 3) { a2.push_back(a[i]); ia.push_back((int)i); }
    for (size_t i = 0; i < b.size(); ++i) if (in[b[i]] == 3) { b2.push_back(b[i]); ib.push_back((int)i); }
    Flags k1(a2.size(), 0), k2(b2.size(), 0);
    if (!Matcher(a2, b2, k1, k2, cancel).Run()) return false;
    for (size_t i = 0; i < k1.size(); ++i) ka[ia[i]] = k1[i];
    for (size_t i = 0; i < k2.size(); ++i) kb[ib[i]] = k2[i];
    return true;
}

std::wstring Plain(const std::wstring& s, DiffOptions o) {
    if (!o.ignoreSpace && !o.ignoreCase) return s;
    std::wstring r;
    for (wchar_t c : s) if (!o.ignoreSpace || !iswspace(c)) r += c;
    if (o.ignoreCase && !r.empty()) CharLowerBuffW(r.data(), (DWORD)r.size());
    return r;
}

struct Ids {
    std::unordered_map<std::wstring, int> map;
    int Of(std::wstring s) { return map.emplace(std::move(s), (int)map.size()).first->second; }
};

// 0..1: how much of the two lines is the same at both ends.
double Likeness(const std::wstring& a, const std::wstring& b) {
    size_t n = std::min(a.size(), b.size()), i = 0, j = 0, all = std::max(a.size(), b.size());
    if (!n) return 0;
    while (i < n && a[i] == b[i]) ++i;
    while (j < n - i && a[a.size() - 1 - j] == b[b.size() - 1 - j]) ++j;
    return (double)(i + j) / (double)all;
}

// Lines that were changed, not matched: puts those that look alike side by side, to show what changed in them. The
// others stand apart, first those of the left and then those of the right, so that each can be copied on its own.
void Pair(const std::vector<std::wstring>& a, const std::vector<std::wstring>& b, int a0, int a1, int b0, int b1, std::vector<DiffRow>& out) {
    auto inOrder = [&](int i, int i1, int j, int j1) {
        for (; i < i1; ++i) out.push_back({i, -1, false});
        for (; j < j1; ++j) out.push_back({-1, j, false});
    };
    auto trim = [](const std::wstring& s) -> std::wstring {
        size_t i = s.find_first_not_of(L" \t"), j = s.find_last_not_of(L" \t");
        return i == std::wstring::npos ? L"" : s.substr(i, std::min<size_t>(j - i + 1, 500));
    };
    const int n = a1 - a0, m = b1 - b0;
    if (n && m && (long long)n * m > 10000) {  // too many to weigh each against each: alike ones in order
        int i = a0, j = b0;
        for (; i < a1 && j < b1; ++i, ++j) {
            if (Likeness(trim(a[i]), trim(b[j])) >= 0.5) out.push_back({i, j, false});
            else inOrder(i, i + 1, j, j + 1);
        }
        a0 = i;
        b0 = j;
    } else if (n && m) {
        std::vector<std::wstring> x, y;
        for (int i = a0; i < a1; ++i) x.push_back(trim(a[i]));
        for (int j = b0; j < b1; ++j) y.push_back(trim(b[j]));
        std::vector<double> best((n + 1) * (m + 1), 0), like(n * m);
        auto at = [&](int i, int j) -> double& { return best[i * (m + 1) + j]; };
        for (int i = n; i-- > 0;)
            for (int j = m; j-- > 0;) {
                double l = Likeness(x[i], y[j]);
                like[i * m + j] = l = l >= 0.5 ? l : 0;
                at(i, j) = std::max({at(i + 1, j), at(i, j + 1), l > 0 ? l + at(i + 1, j + 1) : 0});
            }
        int i = 0, j = 0, pi = 0, pj = 0;
        while (i < n && j < m) {
            double l = like[i * m + j];
            if (l > 0 && at(i, j) == l + at(i + 1, j + 1)) {
                inOrder(a0 + pi, a0 + i, b0 + pj, b0 + j);
                out.push_back({a0 + i, b0 + j, false});
                pi = ++i;
                pj = ++j;
            } else if (at(i, j) == at(i + 1, j)) ++i;
            else ++j;
        }
        a0 += pi;
        b0 += pj;
    }
    inOrder(a0, a1, b0, b1);
}

std::vector<Span> Words(const std::wstring& s) {
    auto word = [](wchar_t c) { return iswalnum(c) || c == L'_' || (c >= 0xD800 && c < 0xE000); };  // keeps surrogates together
    std::vector<Span> v;
    for (int i = 0, n = (int)s.size(); i < n;) {
        int j = i + 1;
        if (word(s[i])) while (j < n && word(s[j])) ++j;
        v.push_back({i, j});
        i = j;
    }
    return v;
}

void Load(const std::wstring& path, TextSide& s, const std::atomic<bool>& cancel) {
    s.stamp = Stat(path);
    TextFile f;
    if (DWORD e = f.Open(path)) {
        s.problem = e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND ? Tr(L"The file was not found.") : Tr(L"The file cannot be read.");
        return;
    }
    s.size = f.size();
    s.hwp = IsHwpName(path);
    if (s.hwp) {
        DocumentText d = ReadHwp(path);
        if (!d.error.empty()) { s.problem = d.error; return; }
        f.OpenMemory(std::make_shared<const std::string>(std::move(d.text)));
    } else if (f.binary()) {
        s.problem = Tr(L"This is not a text file.");
        return;
    }
    if (f.size() > kMaxDiffSize) { s.problem = Tr(L"Files above 64 MB are not compared line by line."); return; }
    s.enc = s.readAs = f.enc;
    s.bom = (unsigned)f.begin();
    if (!s.hwp) {
        s.raw.resize((size_t)f.size());
        for (size_t at = 0; at < s.raw.size() && !cancel;) {
            size_t n = f.Read(at, s.raw.data() + at, std::min<size_t>(s.raw.size() - at, 1 << 16));
            if (!n) { s.problem = Tr(L"The file cannot be read."); return; }
            at += n;
        }
    }
    const unsigned unit = f.enc == Encoding::Utf16LE || f.enc == Encoding::Utf16BE ? 2 : 1;
    for (unsigned long long at = f.begin(); at < f.size() && !cancel;) {
        TextLine l = f.Line(at);
        if (l.next <= at) break;
        if (!s.hwp) {
            LineSource q{(unsigned)at, l.at.back(), LineEnd::None};
            const unsigned gap = (unsigned)(l.next - at) - q.size;
            if (!gap) q.end = l.next < f.size() ? LineEnd::Piece : LineEnd::None;
            else q.end = gap > unit ? LineEnd::CrLf : s.raw[(size_t)at + q.size] == '\n' || s.raw[(size_t)l.next - 1] == '\n' ? LineEnd::Lf : LineEnd::Cr;
            if (gap && s.eol == LineEnd::None) s.eol = q.end;
            s.source.push_back(q);
        }
        s.lines.push_back(std::move(l.text));
        at = l.next;
    }
}

int SameBytes(const std::wstring& a, const std::wstring& b, unsigned long long& at, const std::atomic<bool>& cancel) {
    TextFile f, h;
    if (f.Open(a) || h.Open(b)) return -1;
    std::vector<char> x(1 << 18), y(1 << 18);
    const unsigned long long n = std::min(f.size(), h.size());
    for (at = 0; at < n;) {
        size_t want = (size_t)std::min<unsigned long long>(x.size(), n - at);
        if (cancel || f.Read(at, x.data(), want) != want || h.Read(at, y.data(), want) != want) return -1;
        size_t i = std::mismatch(x.begin(), x.begin() + want, y.begin()).first - x.begin();
        at += i;
        if (i < want) return 0;
    }
    return f.size() == h.size();
}

}  // namespace

std::vector<DiffRow> DiffLines(const std::vector<std::wstring>& a, const std::vector<std::wstring>& b, DiffOptions o,
                               const std::atomic<bool>& cancel) {
    Ids ids;
    std::vector<int> x, y;
    for (auto& s : a) x.push_back(ids.Of(Plain(s, o)));
    for (auto& s : b) y.push_back(ids.Of(Plain(s, o)));
    Flags ka, kb;
    std::vector<DiffRow> out;
    if (!Match(x, y, (int)ids.map.size(), ka, kb, cancel)) return out;
    const int n = (int)a.size(), m = (int)b.size();
    for (int i = 0, j = 0; i < n || j < m;) {
        int i0 = i, j0 = j;
        while (i < n && !ka[i]) ++i;
        while (j < m && !kb[j]) ++j;
        if (i > i0 || j > j0) Pair(a, b, i0, i, j0, j, out);
        if (i < n && j < m) out.push_back({i++, j++, true});
    }
    return out;
}

void DiffWords(const std::wstring& a, const std::wstring& b, DiffOptions o, std::vector<Span>& left, std::vector<Span>& right) {
    left.clear();
    right.clear();
    Ids ids;
    auto wa = Words(a), wb = Words(b);
    std::vector<int> x, y;
    for (auto& w : wa) x.push_back(ids.Of(Plain(a.substr(w.from, w.to - w.from), o)));
    for (auto& w : wb) y.push_back(ids.Of(Plain(b.substr(w.from, w.to - w.from), o)));
    Flags ka, kb;
    const std::atomic<bool> never{false};
    Match(x, y, (int)ids.map.size(), ka, kb, never);
    auto spans = [&](const std::wstring& s, const std::vector<Span>& w, const Flags& kept, std::vector<Span>& out) {
        for (size_t i = 0; i < w.size(); ++i) {
            if (kept[i] || (o.ignoreSpace && iswspace(s[w[i].from]))) continue;
            if (!out.empty() && out.back().to == w[i].from) out.back().to = w[i].to;
            else out.push_back(w[i]);
        }
    };
    spans(a, wa, ka, left);
    spans(b, wb, kb, right);
}

TextComparison CompareTexts(const std::wstring& left, const std::wstring& right, DiffOptions o, const std::atomic<bool>& cancel) {
    TextComparison c;
    if (right.empty()) {  // one file alone: its lines, with nothing beside them
        Load(left, c.left, cancel);
        if (!c.left.problem.empty() || cancel) return c;
        for (int i = 0; i < (int)c.left.lines.size(); ++i) c.rows.push_back({i, -1, true});
        if (c.left.eol == LineEnd::None) c.left.eol = LineEnd::CrLf;
        c.compared = true;
        return c;
    }
    Load(left, c.left, cancel);
    Load(right, c.right, cancel);
    c.bytes = SameBytes(left, right, c.at, cancel);
    if (c.left.problem.empty() && c.right.problem.empty() && !cancel) {
        c.rows = DiffLines(c.left.lines, c.right.lines, o, cancel);
        c.compared = !cancel;
        // A file without line ends takes over those of the other one.
        if (c.left.eol == LineEnd::None) c.left.eol = c.right.eol == LineEnd::None ? LineEnd::CrLf : c.right.eol;
        if (c.right.eol == LineEnd::None) c.right.eol = c.left.eol;
    }
    return c;
}

}  // namespace core
