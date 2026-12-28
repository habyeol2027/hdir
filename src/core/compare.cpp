#include "core/compare.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <tuple>

#include "core/dir_listing.h"
#include "core/path_util.h"

namespace core {

static std::wstring Lower(std::wstring s) {
    CharLowerBuffW(s.data(), (DWORD)s.size());
    return s;
}
static long long Ticks(const FILETIME& f) { return ((long long)f.dwHighDateTime << 32) | f.dwLowDateTime; }

// 1 same, 0 different, -1 unreadable
static int SameContent(const std::wstring& a, const std::wstring& b, const std::atomic<bool>& cancel) {
    HANDLE f[2];
    int i = 0;
    for (auto* p : {&a, &b})
        f[i++] = CreateFileW(ToApiPath(*p).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                             OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    int r = f[0] == INVALID_HANDLE_VALUE || f[1] == INVALID_HANDLE_VALUE ? -1 : 1;
    std::vector<char> x(r > 0 ? 1 << 20 : 0), y(x.size());
    while (r > 0) {
        DWORD n = 0, m = 0;
        if (cancel || !ReadFile(f[0], x.data(), (DWORD)x.size(), &n, nullptr) || !ReadFile(f[1], y.data(), (DWORD)y.size(), &m, nullptr)) r = -1;
        else if (n != m || memcmp(x.data(), y.data(), n)) r = 0;
        else if (!n) break;
    }
    for (HANDLE h : f) if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    return r;
}

static Diff FileDiff(const FileInfo& l, const FileInfo& r, const std::wstring& a, const std::wstring& b, bool content, const std::atomic<bool>& cancel) {
    long long d = Ticks(l.mtime) - Ticks(r.mtime);
    bool sameTime = std::abs(d) <= 20000000;  // FAT drives store dates in steps of two seconds
    bool same = l.size == r.size && sameTime;
    if (content && l.size == r.size) {
        // Reading a file that is only online would download it.
        const DWORD online = FILE_ATTRIBUTE_OFFLINE | 0x00040000 | 0x00400000;  // RECALL_ON_OPEN, RECALL_ON_DATA_ACCESS
        int c = (l.attr | r.attr) & online ? -1 : SameContent(a, b, cancel);
        if (c < 0) return Diff::Blocked;
        same = c != 0;
    }
    return same ? Diff::Same : sameTime ? Diff::Differ : d > 0 ? Diff::LeftNewer : Diff::RightNewer;
}

void CheckAgain(CompareRow& r, const std::wstring& left, const std::wstring& right, bool content, const std::atomic<bool>& cancel) {
    if (r.diff == Diff::Blocked) return;
    const std::wstring a = JoinPath(left, r.rel), b = JoinPath(right, r.rel);
    r.left = Stat(a);
    r.right = Stat(b);
    const bool l = r.left.exists(), g = r.right.exists(), was = r.diff == Diff::Same;
    if (l && g && r.left.isDir() != r.right.isDir()) r.diff = Diff::Blocked;
    else if (l && g && !r.isDir()) r.diff = FileDiff(r.left, r.right, a, b, content, cancel);
    else r.diff = l == g ? Diff::Same : l ? Diff::LeftOnly : Diff::RightOnly;
    r.done = r.diff == Diff::Same && (r.done || !was);
    if (r.diff == Diff::Same || r.diff == Diff::Blocked) r.action = SyncAction::None;
}

namespace {
struct Walker {
    std::wstring left, right;
    CompareOptions o;
    const std::atomic<bool>& cancel;
    const std::function<void(const std::wstring&)>& visiting;
    CompareResult r;

    static FileInfo Info(const Entry& e, const std::wstring& path) {
        if (e.attr & FILE_ATTRIBUTE_REPARSE_POINT) return Stat(path);
        FileInfo i;
        i.attr = e.attr;
        i.size = e.size;
        i.mtime = e.mtime;
        return i;
    }

    void Dir(const std::wstring& rel, bool inLeft, bool inRight) {
        if (cancel) return;
        if (visiting) visiting(rel);
        struct Pair { std::wstring name; std::string key; FileInfo l, r; };
        std::map<std::wstring, Pair> all;
        for (int side = 0; side < 2; ++side) {
            if (!(side ? inRight : inLeft)) continue;
            std::wstring dir = side ? right : left;
            if (!rel.empty()) dir = JoinPath(dir, rel);
            ListResult l = ListDirectory(dir, {true, false}, &cancel);
            if (l.error) {
                // Half a listing would make files look missing, and a mirror would then delete them.
                if (rel.empty()) r.error = l.error;
                else Block(rel);
                return;
            }
            for (auto& e : l.entries) {
                Pair& p = all[Lower(e.name)];
                if (p.name.empty()) { p.name = e.name; p.key = e.key; }
                (side ? p.r : p.l) = Info(e, JoinPath(dir, e.name));
            }
        }
        std::vector<Pair*> order;
        for (auto& [k, p] : all) order.push_back(&p);
        std::sort(order.begin(), order.end(), [](Pair* a, Pair* b) {
            bool x = a->l.isDir() || a->r.isDir(), y = b->l.isDir() || b->r.isDir();
            if (x != y) return x;  // folders first, as in the panels; each is followed by all that is in it
            int c = a->key.compare(b->key);
            return c ? c < 0 : a->name < b->name;
        });
        for (Pair* p : order) {
            if (cancel) return;
            CompareRow row;
            row.rel = rel.empty() ? p->name : rel + L"\\" + p->name;
            row.left = p->l;
            row.right = p->r;
            if ((p->l.isDir() && p->l.link) || (p->r.isDir() && p->r.link)) {
                row.diff = Diff::Blocked;
                r.rows.push_back(std::move(row));
                continue;
            }
            if (row.isDir()) {
                bool both = p->l.isDir() && p->r.isDir();
                if (!both && p->l.exists() && p->r.exists()) {
                    row.diff = Diff::Blocked;
                    r.rows.push_back(std::move(row));
                    continue;
                }
                std::wstring sub = row.rel;
                bool l = p->l.exists(), rr = p->r.exists();
                if (!both) {
                    row.diff = l ? Diff::LeftOnly : Diff::RightOnly;
                    r.rows.push_back(std::move(row));
                }
                Dir(sub, l, rr);
                continue;
            }
            if (!p->r.exists()) row.diff = Diff::LeftOnly;
            else if (!p->l.exists()) row.diff = Diff::RightOnly;
            else row.diff = FileDiff(p->l, p->r, JoinPath(left, row.rel), JoinPath(right, row.rel), o.content, cancel);
            r.rows.push_back(std::move(row));
        }
    }
    void Block(const std::wstring& rel) {
        for (auto& x : r.rows) if (x.rel == rel) { x.diff = Diff::Blocked; return; }
        CompareRow row;
        row.rel = rel;
        row.left = Stat(JoinPath(left, rel));
        row.right = Stat(JoinPath(right, rel));
        row.diff = Diff::Blocked;
        r.rows.push_back(std::move(row));
    }
};
}  // namespace

CompareResult CompareFolders(const std::wstring& left, const std::wstring& right, const CompareOptions& o,
                             const std::atomic<bool>& cancel, const std::function<void(const std::wstring&)>& visiting) {
    Walker w{left, right, o, cancel, visiting, {}};
    w.Dir(L"", true, true);
    if (cancel) w.r.error = ERROR_CANCELLED;
    if (w.r.error) w.r.rows.clear();
    return std::move(w.r);
}

SyncAction DefaultAction(Diff d, SyncMode m) {
    bool r = m == SyncMode::Both || m == SyncMode::UpdateRight, l = m == SyncMode::Both || m == SyncMode::UpdateLeft;
    if (d == Diff::Same || d == Diff::Blocked) return SyncAction::None;
    if (m == SyncMode::MirrorRight) return d == Diff::RightOnly ? SyncAction::DeleteRight : SyncAction::ToRight;
    if (m == SyncMode::MirrorLeft) return d == Diff::LeftOnly ? SyncAction::DeleteLeft : SyncAction::ToLeft;
    if (r && (d == Diff::LeftOnly || d == Diff::LeftNewer)) return SyncAction::ToRight;
    if (l && (d == Diff::RightOnly || d == Diff::RightNewer)) return SyncAction::ToLeft;
    return SyncAction::None;
}

SyncAction NextAction(const CompareRow& r) {
    using A = SyncAction;
    switch (r.diff) {
        case Diff::Same:
        case Diff::Blocked: return A::None;
        case Diff::LeftOnly: return r.action == A::None ? A::ToRight : r.action == A::ToRight ? A::DeleteLeft : A::None;
        case Diff::RightOnly: return r.action == A::None ? A::ToLeft : r.action == A::ToLeft ? A::DeleteRight : A::None;
        default: return r.action == A::None ? A::ToRight : r.action == A::ToRight ? A::ToLeft : A::None;
    }
}

static bool Within(const std::wstring& rel, const std::wstring& folder) {
    return rel.size() > folder.size() && rel[folder.size()] == L'\\' && rel.compare(0, folder.size(), folder) == 0;
}
static bool Settled(const CompareRow& r) { return r.diff == Diff::Same || r.diff == Diff::Blocked; }

std::vector<CompareLine> CompareLines(const std::vector<CompareRow>& rows, bool same, const std::set<std::wstring>& turned, bool unfolded) {
    std::vector<CompareLine> v;
    struct Level { std::wstring rel; int line; bool hides; };  // line: -1 when it is not shown itself
    std::vector<Level> levels;
    auto leave = [&](int row) {
        if (levels.back().line >= 0) v[levels.back().line].to = row;
        levels.pop_back();
    };
    auto add = [&](const std::wstring& rel, int row, int from, bool isFolder) {
        int at = -1;
        const bool open = !isFolder || unfolded == !turned.count(rel), hidden = !levels.empty() && levels.back().hides;
        if (!hidden) {
            at = (int)v.size();
            CompareLine l;
            l.rel = rel;
            l.row = row;
            l.depth = (int)levels.size();
            l.open = open;
            l.from = l.to = from;
            v.push_back(std::move(l));
        }
        if (isFolder) levels.push_back({rel, at, hidden || !open});
    };
    for (int i = 0; i < (int)rows.size(); ++i) {
        const CompareRow& r = rows[i];
        while (!levels.empty() && !Within(r.rel, levels.back().rel)) leave(i);
        if (r.diff == Diff::Same && !same && !r.done) continue;
        for (size_t p = levels.empty() ? 0 : levels.back().rel.size() + 1; (p = r.rel.find(L'\\', p)) != std::wstring::npos; ++p)
            add(r.rel.substr(0, p), -1, i, true);
        for (auto& l : levels)
            if (l.line >= 0) { v[l.line].folder = true; ++v[l.line].inside; }
        add(r.rel, i, i + 1, r.isDir());
    }
    while (!levels.empty()) leave((int)rows.size());
    MarkLines(rows, v);
    return v;
}

void SortLines(const std::vector<CompareRow>& rows, std::vector<CompareLine>& lines, const LineSort& s) {
    if (s.by == LineSort::Name && !s.desc) return;  // as they are
    auto folder = [&](int i) { return lines[i].row < 0 || rows[lines[i].row].isDir(); };
    auto before = [&](int a, int b) {
        if (folder(a) != folder(b)) return folder(a);
        if (s.by == LineSort::Name) return a > b;
        if (folder(a)) return a < b;
        const FileInfo &x = s.right ? rows[lines[a].row].right : rows[lines[a].row].left, &y = s.right ? rows[lines[b].row].right : rows[lines[b].row].left;
        if (x.exists() != y.exists()) return x.exists();
        const int c = !x.exists() ? 0 : s.by == LineSort::Date ? (int)CompareFileTime(&x.mtime, &y.mtime) : x.size < y.size ? -1 : x.size > y.size;
        return c ? s.desc ? c > 0 : c < 0 : a < b;
    };
    std::vector<std::vector<int>> in(lines.size() + 1);  // what is right in each line; the last one: at the top
    std::vector<int> path;
    for (int i = 0; i < (int)lines.size(); ++i) {
        path.resize(lines[i].depth);
        in[path.empty() ? lines.size() : path.back()].push_back(i);
        path.push_back(i);
    }
    std::vector<CompareLine> v;
    v.reserve(lines.size());
    std::function<void(size_t)> put = [&](size_t at) {
        std::sort(in[at].begin(), in[at].end(), before);
        for (int i : in[at]) {
            v.push_back(lines[i]);
            put(i);
        }
    };
    put(lines.size());
    lines = std::move(v);
}

void MarkLines(const std::vector<CompareRow>& rows, std::vector<CompareLine>& lines) {
    for (auto& l : lines) {
        l.mixed = false;
        l.idle = l.row < 0 || Settled(rows[l.row]);
        l.action = l.row < 0 ? SyncAction::None : rows[l.row].action;
        for (int i = l.from; i < l.to && !l.mixed; ++i) {
            if (Settled(rows[i])) continue;
            if (l.idle) l.action = rows[i].action;
            else l.mixed = l.action != rows[i].action;
            l.idle = false;
        }
    }
}

void CycleAction(std::vector<CompareRow>& rows, const CompareLine& line, SyncMode mode) {
    if (line.row >= 0 && !(rows[line.row].isDir() && rows[line.row].diff == Diff::Same)) {  // not a folder that has been made since
        const SyncAction a = rows[line.row].action = NextAction(rows[line.row]);
        for (int i = line.from; i < line.to; ++i) if (!Settled(rows[i])) rows[i].action = a;
        return;
    }
    auto want = [&](const CompareRow& r, int step) {
        if (Settled(r) || step == 3) return SyncAction::None;
        if (!step) return DefaultAction(r.diff, mode);
        return step == 1 ? r.left.exists() ? SyncAction::ToRight : SyncAction::None : r.right.exists() ? SyncAction::ToLeft : SyncAction::None;
    };
    auto is = [&](int step) {
        for (int i = line.from; i < line.to; ++i) if (rows[i].action != want(rows[i], step)) return false;
        return true;
    };
    int now = 0;
    while (now < 4 && !is(now)) ++now;
    int next = now == 4 ? 0 : (now + 1) % 4;  // a choice made file by file goes back to what the mode says
    for (int n = 0; n < 3 && is(next); ++n) next = (next + 1) % 4;
    for (int i = line.from; i < line.to; ++i) rows[i].action = want(rows[i], next);
}

std::vector<CompareRow> RowsOf(const std::vector<CompareRow>& rows, const CompareLine& line) {
    std::vector<CompareRow> v;
    if (line.row >= 0) v.push_back(rows[line.row]);
    v.insert(v.end(), rows.begin() + line.from, rows.begin() + line.to);
    return v;
}

std::vector<int> RowsTouched(const std::vector<CompareRow>& rows, const CompareLine& line) {
    std::vector<int> v;
    const int first = line.row >= 0 ? line.row : line.from;
    for (int i = 0; i < first; ++i) if (rows[i].isDir() && Within(line.rel, rows[i].rel)) v.push_back(i);
    for (int i = first; i < std::max(first + (line.row >= 0), line.to); ++i) v.push_back(i);
    return v;
}

std::vector<CompareRow> PickRows(const std::vector<CompareRow>& rows, const std::vector<CompareLine>& lines, SyncAction action,
                                 const std::wstring& left, const std::wstring& right) {
    const bool del = action == SyncAction::DeleteLeft || action == SyncAction::DeleteRight;
    const bool onLeft = action == SyncAction::ToRight || action == SyncAction::DeleteLeft;
    auto has = [&](const CompareRow& r) { return (onLeft ? r.left : r.right).exists(); };
    // In the order of the rows; a folder of both sides, which has none, right before what is in it, the outer one first.
    struct Pick { int at, kind, depth, line; };  // kind 0: a folder of both sides, 1: a row
    std::vector<Pick> picks;
    for (int k = 0; k < (int)lines.size(); ++k) {
        const CompareLine& l = lines[k];
        if (l.row >= 0) {
            const CompareRow& r = rows[l.row];
            if (!has(r) || r.diff == Diff::Blocked) continue;
            picks.push_back({l.row, 1, 0, -1});
        } else if (del) picks.push_back({l.from, 0, l.depth, k});
        for (int i = l.from; i < l.to; ++i) picks.push_back({i, 1, 0, -1});
    }
    std::sort(picks.begin(), picks.end(), [](const Pick& a, const Pick& b) { return std::tie(a.at, a.kind, a.depth) < std::tie(b.at, b.kind, b.depth); });
    picks.erase(std::unique(picks.begin(), picks.end(), [](const Pick& a, const Pick& b) { return a.at == b.at && a.kind == b.kind && a.depth == b.depth; }), picks.end());
    std::vector<CompareRow> v;
    for (const Pick& p : picks) {
        if (p.kind == 0) {
            CompareRow r;
            r.rel = lines[p.line].rel;
            r.left = Stat(JoinPath(left, r.rel));
            r.right = Stat(JoinPath(right, r.rel));
            r.action = action;
            v.push_back(std::move(r));
            continue;
        }
        CompareRow r = rows[p.at];
        const bool ok = r.diff != Diff::Blocked && (del || (has(r) && r.diff != Diff::Same));
        r.action = ok ? action : SyncAction::None;
        v.push_back(std::move(r));
    }
    return v;
}

std::vector<SyncOp> PlanSync(const std::vector<CompareRow>& rows, const std::wstring& left, const std::wstring& right) {
    std::vector<SyncOp> ops;
    auto deletes = [](SyncAction a) { return a == SyncAction::DeleteLeft || a == SyncAction::DeleteRight; };
    for (size_t i = 0; i < rows.size(); ++i) {
        const CompareRow& r = rows[i];
        if (r.action == SyncAction::None || r.diff == Diff::Blocked || (r.diff == Diff::Same && !deletes(r.action))) continue;
        std::wstring l = JoinPath(left, r.rel), g = JoinPath(right, r.rel);
        if (deletes(r.action)) {
            bool onLeft = r.action == SyncAction::DeleteLeft;
            auto there = [&](const CompareRow& x) { return (onLeft ? x.left : x.right).exists(); };
            if (!there(r)) continue;
            size_t end = i + 1;
            if ((onLeft ? r.left : r.right).isDir()) {
                // The folder goes as a whole only if everything in it goes; what is on the other side only does not matter.
                std::wstring prefix = r.rel + L"\\";
                bool all = true;
                for (; end < rows.size() && rows[end].rel.rfind(prefix, 0) == 0; ++end) all = all && (rows[end].action == r.action || !there(rows[end]));
                if (!all) continue;
            }
            ops.push_back({L"", onLeft ? l : g, onLeft ? r.left : r.right, true});
            i = end - 1;
        } else {
            bool toRight = r.action == SyncAction::ToRight;
            ops.push_back({toRight ? l : g, toRight ? g : l, toRight ? r.right : r.left, false});
        }
    }
    return ops;
}

PickedTwo PickTwo(const std::vector<std::vector<std::wstring>>& panels) {
    std::vector<std::wstring> all;
    for (auto& v : panels) all.insert(all.end(), v.begin(), v.end());
    PickedTwo p;
    p.count = all.size();
    if (p.count == 1 || p.count == 2) p.left = all[0];
    if (p.count == 2) p.right = all[1];
    return p;
}

}  // namespace core
