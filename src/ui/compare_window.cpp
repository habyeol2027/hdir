#include <algorithm>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

#include "core/dir_listing.h"
#include "core/path_util.h"
#include "ui/dialog.h"
#include "ui/tool_window.h"
#include "ui/tools.h"
#include "ui/widgets.h"

namespace ui {
using namespace core;

namespace {

constexpr UINT WM_COMPARED = WM_APP + 1, WM_CHECKED = WM_APP + 2;
enum { M_LEFT = 100, M_RIGHT, M_SUB, M_CONTENT, M_SAME, M_MODE, M_COMPARE, M_SYNC, M_COPY, M_DELETE };
const std::vector<Msg> kModes{Mark(L"Both ways: the newer files win"), Mark(L"Left → right: copy newer files only"), Mark(L"Left ← right: copy newer files only"),
                              Mark(L"Make the right like the left (deletes too)"), Mark(L"Make the left like the right (deletes too)")};
constexpr int kAction = 3;  // the column between the two sides
constexpr const wchar_t* kDrop = L"  ▾";

std::wstring Leaf(const std::wstring& rel) { return rel.substr(rel.rfind(L'\\') + 1); }  // LeafName is for whole paths

struct Live {
    std::atomic<bool> cancel{false};
    std::mutex m;
    std::wstring dir;
};
struct Done { unsigned run; CompareResult r; };
struct Checked { std::vector<int> at; std::vector<CompareRow> rows; };

class CompareWindow;
std::vector<CompareWindow*> all_;

class CompareWindow : public ToolWindow {
public:
    CompareWindow(const std::wstring& l, const std::wstring& r,
                  std::function<void(const std::vector<SyncOp>&, std::function<void()>)> run)
        : left_(l), right_(r), run_(std::move(run)) {
        all_.push_back(this);
        Create(1160, 680);
        Compare();
    }
    ~CompareWindow() override {
        if (live_) live_->cancel = true;
        std::erase(all_, this);
    }
    void Synced() {
        if (!touched_.empty()) return Verify();
        busy_ = false;
        Compare();
    }

private:
    std::wstring Title() const override { return Tr(L"Compare and synchronize folders"); }
    void Relabel() override { Summary(); }
    void Build() override {
        leftE_ = Edit(M_LEFT, left_);
        arrow_ = Label(L"↔");
        rightE_ = Edit(M_RIGHT, right_);
        compareB_ = Button(M_COMPARE, Mark(L"Compare"), true);
        modeB_ = Button(M_MODE, {});
        SetLabel(modeB_, kModes[0], kDrop);
        sub_ = AddCheck(M_SUB, Mark(L"Include subfolders"), true);
        content_ = AddCheck(M_CONTENT, Mark(L"Compare the content"), true);
        same_ = AddCheck(M_SAME, Mark(L"Show equal files too"), true);
        syncB_ = Button(M_SYNC, Mark(L"Synchronize"));
        EnableWindow(syncB_, FALSE);
        copyB_ = Button(M_COPY, {});
        deleteB_ = Button(M_DELETE, Mark(L"Delete"));
        ButtonIcon(deleteB_, L"delete");
        Side(0);
        grid_.columns = {{Mark(L"Name"), 0, DT_LEFT}, {Mark(L"Size"), 76, DT_RIGHT}, {Mark(L"Date modified"), 122, DT_LEFT}, {Mark(L"Action"), 80, DT_CENTER, true},
                         {Mark(L"Name"), 0, DT_LEFT, true}, {Mark(L"Size"), 76, DT_RIGHT}, {Mark(L"Date modified"), 122, DT_LEFT}};
        grid_.font = [this](int i, int c) -> HFONT {  // the arrows big enough to tell apart at a glance
            const CompareLine& l = lines_[i];
            const bool arrow = c == kAction && !l.idle && !l.mixed && (l.action == SyncAction::ToRight || l.action == SyncAction::ToLeft) &&
                               (l.row < 0 || rows_[l.row].diff != Diff::Blocked);
            return arrow ? g.arrow : nullptr;
        };
        grid_.text = [this](int i, int c) { return c == kAction ? ActionText(lines_[i]) : Cell(lines_[i], c > kAction, c % (kAction + 1)); };
        grid_.color = [this](int i, int c) {
            const CompareLine& l = lines_[i];
            if (c == kAction) {
                if (l.idle || l.mixed) return g.th.dim;
                return l.action == SyncAction::DeleteLeft || l.action == SyncAction::DeleteRight ? SideTone(true, false) : g.th.accent;
            }
            if (l.row < 0) return c % (kAction + 1) ? g.th.dim : g.th.text;
            const CompareRow& r = rows_[l.row];
            if (r.diff == Diff::Same) return g.th.dim;
            if ((c == 2 && r.diff == Diff::LeftNewer) || (c == 6 && r.diff == Diff::RightNewer)) return g.th.accent;
            return c % (kAction + 1) ? g.th.dim : g.th.text;
        };
        grid_.back = [this](int i, int c) {
            const CompareLine& l = lines_[i];
            if (c == kAction || l.row < 0) return g.th.surface;
            const CompareRow& r = rows_[l.row];
            if (!(c > kAction ? r.right : r.left).exists()) return g.th.window;
            return r.diff == Diff::Same || r.diff == Diff::Blocked ? g.th.surface : SideBack(SideTone(r.left.exists(), r.right.exists()));
        };
        // What is selected shows on its side only: the copy and delete buttons work on that side.
        grid_.back = [this, plain = grid_.back](int i, int c) {
            const COLORREF b = plain(i, c);
            const bool mine = side_ ? c > kAction : c < kAction;
            return mine && (marks_ ? marked_[i] : i == grid_.cursor()) ? Mix(b, g.th.accent, Classic() ? 40 : 30) : b;
        };
        grid_.marked = [this](int i) { return i < (int)marked_.size() && marked_[i]; };
        grid_.mark = [this](int i, bool on) {
            if (i >= (int)marked_.size() || (bool)marked_[i] == on) return;
            marked_[i] = on;
            marks_ += on ? 1 : -1;
        };
        grid_.onMarks = [this] { grid_.Redraw(); };
        grid_.lead = [this](int i, int c) {
            const CompareLine& l = lines_[i];
            Grid::Lead a{l.depth, -1, !l.folder ? 0 : l.open ? 1 : -1};
            if (c % (kAction + 1)) return a;
            const FileInfo* f = l.row < 0 ? nullptr : c ? &rows_[l.row].right : &rows_[l.row].left;
            if (f && !f->exists()) return a;
            Entry e;
            e.name = Leaf(l.rel);
            e.attr = !f || f->isDir() ? FILE_ATTRIBUTE_DIRECTORY : 0;
            a.icon = IconFor(e);
            return a;
        };
        // A folder opens or closes by a click on its arrow, or by a double click elsewhere; a click on the name only selects it.
        grid_.onClick = [this](int i, int c) {
            clicked_ = c;
            if (c != kAction && (c > kAction) != (side_ == 1)) {  // the other side: what was selected on this one is let go
                grid_.MarkRange(0, -1);
                Side(c > kAction);
            }
            if (c == kAction) { if (!grid_.twice()) Act(i); }  // a double click does not go on to what the first one has brought
            else if (grid_.onFold()) Fold(i, !lines_[i].open);  // each click on the arrow, a quick second one too
        };
        grid_.onRight = [this](int i, int c) { if (c == kAction) Cycle(i); };
        grid_.onOpen = [this](int i) {
            const CompareLine l = lines_[i];
            if (clicked_ == kAction || grid_.onFold()) return;
            if (l.folder) return Fold(i, !l.open);
            if (l.row < 0) return;
            const CompareRow& r = rows_[l.row];
            if (!r.left.exists() || !r.right.exists() || r.isDir()) return;
            OpenTextCompare(JoinPath(left_, r.rel), JoinPath(right_, r.rel));
        };
        grid_.onKey = [this](int i, WPARAM k) {
            clicked_ = -1;
            const CompareLine l = lines_[i];
            if (k == VK_SPACE) Cycle(i);
            else if (k == VK_DELETE) Manual(side_ ? SyncAction::DeleteRight : SyncAction::DeleteLeft);
            else if (k == VK_RIGHT) { if (l.folder) Fold(i, true); }
            else if (k == VK_LEFT) {  // closes it, or goes to the folder it is in
                if (l.folder && l.open) Fold(i, false);
                else for (int p = i; l.depth && p-- > 0;) if (lines_[p].depth < l.depth) { grid_.Select(p); break; }
            } else return false;
            return true;
        };
        grid_.Create(hwnd_);
    }

    std::wstring Cell(const CompareLine& l, bool right, int c) {
        const FileInfo* f = l.row < 0 ? nullptr : right ? &rows_[l.row].right : &rows_[l.row].left;
        if (f && !f->exists()) return L"";
        if (c == 1) return !f || f->isDir() ? Tr(L"Folder") : FormatSize(f->size);
        if (c == 2) return f ? Date(f->mtime) : L"";
        return Leaf(l.rel) + (l.folder && !l.open ? L"  (" + std::to_wstring(l.inside) + L")" : L"");
    }
    std::wstring ActionText(const CompareLine& l) {
        if (l.row >= 0 && rows_[l.row].diff == Diff::Blocked) return Tr(L"left out");
        if (l.idle) return L"=";
        if (l.mixed) return L"⋯";
        switch (l.action) {
            case SyncAction::ToRight: return L"\u27A1";  // ➡ and ⬅, in g.arrow
            case SyncAction::ToLeft: return L"\u2B05";
            case SyncAction::DeleteLeft: return L"× " + std::wstring(Tr(L"left"));
            case SyncAction::DeleteRight: return std::wstring(Tr(L"right")) + L" ×";
            default: return L"–";
        }
    }

    void Layout(int w, int h) override {
        int x = S(14), y = S(12), right = w - S(14);
        int bw = std::max(ButtonWidth(compareB_, 90, {Mark(L"Compare"), Mark(L"Stop")}), ButtonWidth(syncB_, 90)), each = (right - x - bw - S(40)) / 2, e = S(26);
        const int cw = std::max(ButtonWidth(copyB_, 90), ButtonWidth(copyB_, 90, {Mark(L"Copy to the right"), Mark(L"Copy to the left")})), dw = ButtonWidth(deleteB_, 70);
        Place(leftE_, x, y, each, e);
        Place(arrow_, x + each + S(8), y, S(16), e);
        Place(rightE_, x + each + S(30), y, each, e);
        Place(compareB_, right - bw, y - 1, bw, S(28));
        y += S(36);
        int mw = ButtonWidth(modeB_, 250, kModes, kDrop);
        Place(modeB_, x, y, mw, S(27));
        Place(syncB_, right - bw, y - 1, bw, S(28));
        const int by = y;
        int cx = x + mw + S(12), hand = right - bw - S(16) - dw - S(6) - cw;  // the buttons for what is selected
        if (cx + CheckW(sub_) + CheckW(content_) + CheckW(same_) > hand - S(8)) { cx = x; y += S(32); }  // a line of their own
        Place(copyB_, hand, by - 1, cw, S(28));
        Place(deleteB_, hand + cw + S(6), by - 1, dw, S(28));
        cx = PlaceCheck(sub_, cx, y);
        cx = PlaceCheck(content_, cx, y);
        PlaceCheck(same_, cx, y);
        y += S(38);
        for (int c : {2, kAction + 3}) grid_.columns[c].off = right - x < S(790);  // in a narrow window, the names matter more than the dates
        grid_.Redraw();
        Place(grid_.hwnd(), x, y, right - x, h - y - S(40));
    }

    void Command(int id) override {
        switch (id) {
            case IDCANCEL: running_ ? (void)(live_->cancel = true) : (void)PostMessageW(hwnd_, WM_CLOSE, 0, 0); break;
            case M_COMPARE: running_ ? (void)(live_->cancel = true) : Compare(); break;
            case M_SUB:
            case M_CONTENT: Compare(); break;
            case M_SAME: Show(true); break;
            case M_MODE: {
                int i = PopupUnder(modeB_, kModes, mode_);
                if (i < 0) break;
                mode_ = i;
                SetLabel(modeB_, kModes[i], kDrop);
                for (auto& r : rows_) r.action = DefaultAction(r.diff, (SyncMode)mode_);
                Show(true);
                break;
            }
            case M_SYNC: Start(rows_, true); break;
            case M_COPY: Manual(side_ ? SyncAction::ToLeft : SyncAction::ToRight); break;
            case M_DELETE: Manual(side_ ? SyncAction::DeleteRight : SyncAction::DeleteLeft); break;
        }
    }

    void Compare() {
        if (busy_) return;
        if (live_) live_->cancel = true;
        std::wstring l = NormalizePath(TextOf(leftE_), left_), r = NormalizePath(TextOf(rightE_), right_);
        if (!SamePath(l, left_) || !SamePath(r, right_)) { closed_.clear(); keep_ = false; }
        waiting_.clear();
        if (!keep_) {  // after deleting by hand, the list stays where it was until the new one is there
            rows_.clear();
            grid_.empty = {};
            Show(false);
        }
        left_ = l;
        right_ = r;
        auto inside = [](const std::wstring& a, const std::wstring& b) {
            std::wstring p = b.back() == L'\\' ? b : b + L"\\";
            return SamePath(a, b) || (a.size() > p.size() && SamePath(a.substr(0, p.size()), p));
        };
        if (inside(l, r) || inside(r, l)) {
            Status(Tr(L"The folders are the same, or one is inside the other. Please choose two different folders."), true);
            return;
        }
        running_ = true;
        ++gen_;
        grid_.empty = Mark(L"Comparing…");
        grid_.Redraw();
        SetLabel(compareB_, Mark(L"Stop"));
        SetTimer(hwnd_, 1, 150, nullptr);
        live_ = std::make_shared<Live>();
        CompareOptions o{IsOn(sub_), IsOn(content_)};
        std::thread([=, live = live_, run = gen_, h = hwnd_] {
            auto* d = new Done{run, CompareFolders(l, r, o, live->cancel, [&](const std::wstring& s) {
                                   std::lock_guard<std::mutex> g(live->m);
                                   live->dir = s;
                               })};
            if (!PostMessageW(h, WM_COMPARED, 0, (LPARAM)d)) delete d;
        }).detach();
    }

    void Show(bool keep) {
        lines_ = CompareLines(rows_, IsOn(same_), closed_);
        marked_.assign(lines_.size(), 0);
        marks_ = 0;
        grid_.SetRows((int)lines_.size(), keep);
        Summary();
    }

    void Fold(int i, bool open) {
        if (!lines_[i].folder || lines_[i].open == open) return;
        if (open) closed_.erase(lines_[i].rel);
        else closed_.insert(lines_[i].rel);
        Show(true);
    }

    void Cycle(int i) {
        CycleAction(rows_, lines_[i], (SyncMode)mode_);
        MarkLines(rows_, lines_);
        grid_.Redraw();
        Summary();
    }

    // An arrow copies at once. The rest is changed, as by Space, until there is an arrow.
    void Act(int i) {
        const CompareLine& l = lines_[i];
        if (l.idle || running_) return;
        if (l.mixed || (l.action != SyncAction::ToRight && l.action != SyncAction::ToLeft)) return Cycle(i);
        if (std::find(waiting_.begin(), waiting_.end(), l.rel) == waiting_.end()) waiting_.push_back(l.rel);
        if (!busy_) Next();
    }
    void Next() {
        while (!waiting_.empty()) {
            const std::wstring rel = waiting_.front();
            auto all = CompareLines(rows_, true, {});  // its folder may be closed by now
            auto l = std::find_if(all.begin(), all.end(), [&](auto& x) { return x.rel == rel; });
            if (l != all.end() && !l->idle && !l->mixed && (l->action == SyncAction::ToRight || l->action == SyncAction::ToLeft)) {
                const auto part = RowsOf(rows_, *l);
                const bool newer = std::any_of(part.begin(), part.end(), [](auto& r) {
                    return (r.diff == Diff::RightNewer && r.action == SyncAction::ToRight) || (r.diff == Diff::LeftNewer && r.action == SyncAction::ToLeft);
                });
                touched_ = RowsTouched(rows_, *l);
                if (Start(part, newer)) return;
                touched_.clear();
            }
            if (!waiting_.empty()) waiting_.erase(waiting_.begin());
        }
    }
    void Verify() {
        auto* c = new Checked{std::move(touched_), {}};
        touched_.clear();
        for (int i : c->at) c->rows.push_back(rows_[i]);
        std::thread([c, live = live_, l = left_, r = right_, content = IsOn(content_), h = hwnd_] {
            for (auto& x : c->rows) if (!live->cancel) CheckAgain(x, l, r, content, live->cancel);
            if (!PostMessageW(h, WM_CHECKED, 0, (LPARAM)c)) delete c;
        }).detach();
    }

    // The side the selection is on, which the copy button names.
    void Side(int s) {
        if (side_ == s && shownSide_ == s) return;
        side_ = shownSide_ = s;
        SetLabel(copyB_, s ? Mark(L"Copy to the left") : Mark(L"Copy to the right"));
        ButtonIcon(copyB_, s ? L"copy-left" : L"copy");
        grid_.Redraw();
    }
    // Copy or delete what is selected, at once: the lines marked, or else the one at the cursor.
    void Manual(SyncAction a) {
        if (busy_ || running_ || lines_.empty()) return;
        const bool del = a == SyncAction::DeleteLeft || a == SyncAction::DeleteRight;
        std::vector<CompareLine> sel;
        for (int i : grid_.Selected()) sel.push_back(lines_[i]);
        auto rows = PickRows(rows_, sel, a, left_, right_);
        if (PlanSync(rows, left_, right_).empty()) return Status(del ? Tr(L"There is nothing selected on this side to delete.") : Tr(L"There is nothing selected on this side to copy."));
        const bool newer = std::any_of(rows.begin(), rows.end(), [](auto& r) {
            return (r.diff == Diff::RightNewer && r.action == SyncAction::ToRight) || (r.diff == Diff::LeftNewer && r.action == SyncAction::ToLeft);
        });
        if (del) keep_ = true;  // compared again as a whole: a folder of both sides may be gone on one
        else {
            std::set<int> at;
            for (auto& l : sel) for (int i : RowsTouched(rows_, l)) at.insert(i);
            touched_.assign(at.begin(), at.end());
        }
        if (!Start(rows, del || newer, del)) {
            touched_.clear();
            keep_ = false;
        }
    }

    // Ctrl+R and Ctrl+L copy what is selected, as in the text comparison; with Shift, all that is newer.
    bool Shortcut(WPARAM key) override {
        if (key != 'R' && key != 'L') return false;
        Manual(key == 'R' ? SyncAction::ToRight : SyncAction::ToLeft);
        return true;
    }
    bool ShiftShortcut(WPARAM key) override {
        if (key != 'R' && key != 'L') return false;
        if (busy_ || running_) return true;
        auto all = rows_;
        for (auto& r : all) r.action = DefaultAction(r.diff, key == 'R' ? SyncMode::UpdateRight : SyncMode::UpdateLeft);
        if (PlanSync(all, left_, right_).empty()) Status(key == 'R' ? Tr(L"There is nothing newer on the left to copy.") : Tr(L"There is nothing newer on the right to copy."));
        else Start(all, true);
        return true;
    }

    struct Count { int right = 0, left = 0, remove = 0, over = 0, same = 0, blocked = 0; unsigned long long bytes = 0; };
    static Count Total(const std::vector<CompareRow>& rows) {
        Count c;
        for (auto& r : rows) {
            c.same += r.diff == Diff::Same;
            c.blocked += r.diff == Diff::Blocked;
            if (r.isDir()) continue;
            if (r.action == SyncAction::ToRight) { ++c.right; c.bytes += r.left.size; c.over += r.right.exists(); }
            if (r.action == SyncAction::ToLeft) { ++c.left; c.bytes += r.right.size; c.over += r.left.exists(); }
            if (r.action == SyncAction::DeleteLeft || r.action == SyncAction::DeleteRight) ++c.remove;
        }
        return c;
    }
    void Summary() {
        Count c = Total(rows_);
        EnableWindow(syncB_, !running_ && !busy_ && !PlanSync(rows_, left_, right_).empty());
        if (running_ || busy_) return;
        Status(Tr(L"→ {0}   ← {1}   delete {2}   ·   copy {3}   ·   same {4}", c.right, c.left, c.remove, FormatSize(c.bytes), c.same) +
               (c.blocked ? L"   ·   " + Tr(L"left out {0} (unreadable, online-only, a link, or a file and a folder of the same name)", c.blocked) : L"") +
               L"   ·   " + Tr(L"Click an arrow: copy now, Space or right click: change the action, Enter: compare the text, Ctrl+R / Ctrl+L: copy the selection to the right / left, Del: delete it, Ctrl+Shift+R / Ctrl+Shift+L: copy all that is newer"));
    }

    // false: there was nothing to do, or the user did not want it.
    bool Start(const std::vector<CompareRow>& rows, bool ask, bool deleting = false) {
        auto ops = PlanSync(rows, left_, right_);
        if (ops.empty() || busy_ || running_ || (ask && !Agreed(rows, ops, deleting))) return false;
        busy_ = true;
        EnableWindow(syncB_, FALSE);
        Status(Tr(L"Synchronizing… The HDir window shows the progress at the bottom."));
        run_(ops, [self = this] {  // this window may be closed by then
            for (CompareWindow* w : all_) if (w == self) { w->Synced(); return; }
        });
        return true;
    }
    bool Agreed(const std::vector<CompareRow>& rows, const std::vector<SyncOp>& ops, bool deleting) {
        Count c = Total(rows);
        const auto dirs = std::count_if(ops.begin(), ops.end(), [](auto& o) { return o.remove && o.expect.isDir(); });
        Dialog d;
        d.title = Tr(L"Synchronize folders");
        d.text = Tr(L"Left: {0}", left_) + L"\n" + Tr(L"Right: {0}", right_) + L"\n";
        if (c.right) d.text += L"\n" + Tr(L"Copy to the right: {0} {0:file|files}", c.right);
        if (c.left) d.text += L"\n" + Tr(L"Copy to the left: {0} {0:file|files}", c.left);
        if (c.remove) d.text += L"\n" + Tr(L"Delete (to the Recycle Bin): {0} {0:file|files}", c.remove);
        if (dirs) d.text += L"\n" + Tr(L"Delete with all that is in them (to the Recycle Bin): {0} {0:folder|folders}", dirs);
        if (c.over) d.text += L"\n\n" + Tr(L"{0} of these {0:overwrites|overwrite} an existing file. Overwritten files cannot be restored.", c.over);
        d.buttons = {{IDOK, deleting ? Tr(L"Delete") : Tr(L"Synchronize")}, {IDCANCEL, Tr(L"Cancel")}};
        d.defaultId = c.remove || dirs || c.over ? IDCANCEL : IDOK;
        return RunDialog(hwnd_, d) == IDOK;
    }

    void Message(UINT m, WPARAM, LPARAM l) override {
        if (m == WM_COMPARED) {
            std::unique_ptr<Done> d((Done*)l);
            if (d->run != gen_) return;
            running_ = false;
            KillTimer(hwnd_, 1);
            SetLabel(compareB_, Mark(L"Compare"));
            rows_ = std::move(d->r.rows);
            for (auto& r : rows_) r.action = DefaultAction(r.diff, (SyncMode)mode_);
            grid_.empty = Mark(L"The two folders have the same content.");
            if (d->r.error) grid_.empty = d->r.error == ERROR_CANCELLED ? Mark(L"The comparison was stopped.") : Mark(L"The comparison failed.");
            Show(keep_);
            keep_ = false;
            if (d->r.error) Status(d->r.error == ERROR_CANCELLED ? Tr(L"Stopped") : ErrorText(d->r.error), d->r.error != ERROR_CANCELLED);
        } else if (m == WM_CHECKED) {
            std::unique_ptr<Checked> c((Checked*)l);
            for (size_t i = 0; i < c->at.size(); ++i) {
                CompareRow &now = rows_[c->at[i]], &x = c->rows[i];
                x.action = x.diff == Diff::Same || x.diff == Diff::Blocked ? SyncAction::None : x.diff == now.diff ? now.action : DefaultAction(x.diff, (SyncMode)mode_);
                now = std::move(x);
            }
            busy_ = false;
            if (!waiting_.empty()) waiting_.erase(waiting_.begin());
            Show(true);
            Next();
        } else if (m == WM_TIMER && running_) {
            std::lock_guard<std::mutex> g(live_->m);
            Status(std::wstring(Tr(L"Comparing…")) + L"   " + live_->dir);
        }
    }

    std::wstring left_, right_;
    std::function<void(const std::vector<SyncOp>&, std::function<void()>)> run_;
    HWND leftE_, rightE_, arrow_, compareB_, modeB_, syncB_, copyB_, deleteB_;
    Check sub_, content_, same_;
    int mode_ = 0;
    bool running_ = false, busy_ = false;
    unsigned gen_ = 0;
    std::vector<CompareRow> rows_;
    std::vector<CompareLine> lines_;    // of the grid
    std::set<std::wstring> closed_;     // folders
    std::vector<std::wstring> waiting_; // lines to copy one after another; the first is under way
    std::vector<int> touched_;          // rows to look at again after that
    int clicked_ = -1;                  // the column
    int side_ = 0, shownSide_ = -1;     // of the selection: 0 left, 1 right
    std::vector<char> marked_;          // of the lines
    int marks_ = 0;                     // how many are marked
    bool keep_ = false;                 // the next comparison keeps the place in the list
    std::shared_ptr<Live> live_;
};

}  // namespace

void OpenCompare(const std::wstring& left, const std::wstring& right,
                 std::function<void(const std::vector<SyncOp>&, std::function<void()>)> run) {
    new CompareWindow(left, right, std::move(run));
}

}  // namespace ui
