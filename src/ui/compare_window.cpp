#include <algorithm>
#include <memory>
#include <mutex>
#include <thread>

#include "core/dir_listing.h"
#include "core/path_util.h"
#include "ui/dialog.h"
#include "ui/tool_window.h"
#include "ui/tools.h"

namespace ui {
using namespace core;

namespace {

constexpr UINT WM_COMPARED = WM_APP + 1;
enum { M_LEFT = 100, M_RIGHT, M_SUB, M_CONTENT, M_SAME, M_MODE, M_COMPARE, M_SYNC };
const std::vector<Msg> kModes{Mark(L"Both ways: the newer files win"), Mark(L"Left → right: copy newer files only"), Mark(L"Left ← right: copy newer files only"),
                              Mark(L"Make the right like the left (deletes too)"), Mark(L"Make the left like the right (deletes too)")};
constexpr const wchar_t* kDrop = L"  ▾";

struct Live {
    std::atomic<bool> cancel{false};
    std::mutex m;
    std::wstring dir;
};
struct Done { unsigned run; CompareResult r; };

class CompareWindow;
std::vector<CompareWindow*> all_;

class CompareWindow : public ToolWindow {
public:
    CompareWindow(const std::wstring& l, const std::wstring& r,
                  std::function<void(const std::vector<SyncOp>&, std::function<void()>)> run)
        : left_(l), right_(r), run_(std::move(run)) {
        all_.push_back(this);
        Create(1060, 640);
        Compare();
    }
    ~CompareWindow() override {
        if (live_) live_->cancel = true;
        std::erase(all_, this);
    }
    void Synced() { busy_ = false; Compare(); }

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
        content_ = AddCheck(M_CONTENT, Mark(L"Compare the content"), false);
        same_ = AddCheck(M_SAME, Mark(L"Show equal files too"), false);
        syncB_ = Button(M_SYNC, Mark(L"Synchronize"));
        EnableWindow(syncB_, FALSE);
        grid_.columns = {{Mark(L"Name"), 0, DT_LEFT},       {Mark(L"Size left"), 80, DT_RIGHT}, {Mark(L"Date left"), 125, DT_LEFT},
                         {Mark(L"Action"), 76, DT_CENTER},    {Mark(L"Size right"), 84, DT_RIGHT}, {Mark(L"Date right"), 125, DT_LEFT}};
        grid_.text = [this](int i, int c) { return Cell(rows_[shown_[i]], c); };
        grid_.color = [this](int i, int c) {
            const CompareRow& r = rows_[shown_[i]];
            const COLORREF red = g.th.dark ? RGB(255, 153, 164) : RGB(196, 43, 28);
            if (c == 3) return r.action == SyncAction::DeleteLeft || r.action == SyncAction::DeleteRight ? red : g.th.accent;
            if (r.diff == Diff::Same) return g.th.dim;
            if ((c == 2 && r.diff == Diff::LeftNewer) || (c == 5 && r.diff == Diff::RightNewer)) return g.th.accent;
            return c ? g.th.dim : g.th.text;
        };
        grid_.icon = [this](int i) {
            const CompareRow& r = rows_[shown_[i]];
            Entry e;
            e.name = LeafName(r.rel);
            e.attr = r.isDir() ? FILE_ATTRIBUTE_DIRECTORY : 0;
            return IconFor(e);
        };
        grid_.onClick = [this](int i, int c) { if (c == 3) Cycle(i); };
        grid_.onOpen = [this](int i) {
            const CompareRow& r = rows_[shown_[i]];
            if (!r.left.exists() || !r.right.exists() || r.isDir()) return;
            OpenTextCompare(JoinPath(left_, r.rel), JoinPath(right_, r.rel));
        };
        grid_.onKey = [this](int i, WPARAM k) { if (k == VK_SPACE) Cycle(i); return k == VK_SPACE; };
        grid_.Create(hwnd_);
    }

    std::wstring Cell(const CompareRow& r, int c) {
        switch (c) {
            case 0: return r.rel;
            case 1: return !r.left.exists() ? L"" : r.left.isDir() ? Tr(L"Folder") : FormatSize(r.left.size);
            case 2: return r.left.exists() ? Date(r.left.mtime) : L"";
            case 4: return !r.right.exists() ? L"" : r.right.isDir() ? Tr(L"Folder") : FormatSize(r.right.size);
            case 5: return r.right.exists() ? Date(r.right.mtime) : L"";
        }
        if (r.diff == Diff::Same) return L"=";
        if (r.diff == Diff::Blocked) return Tr(L"left out");
        switch (r.action) {
            case SyncAction::ToRight: return L"→";
            case SyncAction::ToLeft: return L"←";
            case SyncAction::DeleteLeft: return L"× " + std::wstring(Tr(L"left"));
            case SyncAction::DeleteRight: return std::wstring(Tr(L"right")) + L" ×";
            default: return L"–";
        }
    }

    void Layout(int w, int h) override {
        int x = S(14), y = S(12), right = w - S(14);
        int bw = std::max(ButtonWidth(compareB_, 90, {Mark(L"Compare"), Mark(L"Stop")}), ButtonWidth(syncB_, 90)), each = (right - x - bw - S(40)) / 2, e = S(26);
        Place(leftE_, x, y, each, e);
        Place(arrow_, x + each + S(8), y, S(16), e);
        Place(rightE_, x + each + S(30), y, each, e);
        Place(compareB_, right - bw, y - 1, bw, S(28));
        y += S(36);
        int mw = ButtonWidth(modeB_, 250, kModes, kDrop);
        Place(modeB_, x, y, mw, S(27));
        Place(syncB_, right - bw, y - 1, bw, S(28));
        int cx = x + mw + S(12);
        if (cx + CheckW(sub_) + CheckW(content_) + CheckW(same_) > right - bw) { cx = x; y += S(32); }  // a line of their own
        cx = PlaceCheck(sub_, cx, y);
        cx = PlaceCheck(content_, cx, y);
        PlaceCheck(same_, cx, y);
        y += S(38);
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
            case M_SYNC: Sync(); break;
        }
    }

    void Compare() {
        if (busy_) return;
        if (live_) live_->cancel = true;
        std::wstring l = NormalizePath(TextOf(leftE_), left_), r = NormalizePath(TextOf(rightE_), right_);
        rows_.clear();
        grid_.empty = {};
        Show(false);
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
        bool same = IsOn(same_);
        shown_.clear();
        for (size_t i = 0; i < rows_.size(); ++i) if (same || rows_[i].diff != Diff::Same) shown_.push_back(i);
        grid_.SetRows((int)shown_.size(), keep);
        Summary();
    }

    void Cycle(int i) {
        size_t k = shown_[i];
        SyncAction a = rows_[k].action = NextAction(rows_[k]);
        if (rows_[k].isDir()) {  // a folder decides for all that is in it
            std::wstring prefix = rows_[k].rel + L"\\";
            for (size_t j = k + 1; j < rows_.size() && rows_[j].rel.rfind(prefix, 0) == 0; ++j)
                if (rows_[j].diff != Diff::Blocked) rows_[j].action = a;
        }
        grid_.Redraw();
        Summary();
    }

    struct Count { int right = 0, left = 0, remove = 0, over = 0, same = 0, blocked = 0; unsigned long long bytes = 0; };
    Count Total() const {
        Count c;
        for (auto& r : rows_) {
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
        Count c = Total();
        EnableWindow(syncB_, !running_ && !busy_ && !PlanSync(rows_, left_, right_).empty());
        if (running_ || busy_) return;
        Status(Tr(L"→ {0}   ← {1}   delete {2}   ·   copy {3}   ·   same {4}", c.right, c.left, c.remove, FormatSize(c.bytes), c.same) +
               (c.blocked ? L"   ·   " + Tr(L"left out {0} (unreadable, online-only, a link, or a file and a folder of the same name)", c.blocked) : L"") +
               L"   ·   " + Tr(L"Click an action to change it, Enter: compare the text of two files"));
    }

    void Sync() {
        auto ops = PlanSync(rows_, left_, right_);
        if (ops.empty() || busy_ || running_) return;
        Count c = Total();
        const auto dirs = std::count_if(ops.begin(), ops.end(), [](auto& o) { return o.remove && o.expect.isDir(); });
        Dialog d;
        d.title = Tr(L"Synchronize folders");
        d.text = Tr(L"Left: {0}", left_) + L"\n" + Tr(L"Right: {0}", right_) + L"\n";
        if (c.right) d.text += L"\n" + Tr(L"Copy to the right: {0} {0:file|files}", c.right);
        if (c.left) d.text += L"\n" + Tr(L"Copy to the left: {0} {0:file|files}", c.left);
        if (c.remove) d.text += L"\n" + Tr(L"Delete (to the Recycle Bin): {0} {0:file|files}", c.remove);
        if (dirs) d.text += L"\n" + Tr(L"Delete with all that is in them (to the Recycle Bin): {0} {0:folder|folders}", dirs);
        if (c.over) d.text += L"\n\n" + Tr(L"{0} of these {0:overwrites|overwrite} an existing file. Overwritten files cannot be restored.", c.over);
        d.buttons = {{IDOK, Tr(L"Synchronize")}, {IDCANCEL, Tr(L"Cancel")}};
        d.defaultId = c.remove || dirs || c.over ? IDCANCEL : IDOK;
        if (RunDialog(hwnd_, d) != IDOK) return;
        busy_ = true;
        EnableWindow(syncB_, FALSE);
        Status(Tr(L"Synchronizing… The HDir window shows the progress at the bottom."));
        run_(ops, [self = this] {  // this window may be closed by then
            for (CompareWindow* w : all_) if (w == self) { w->Synced(); return; }
        });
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
            Show(false);
            if (d->r.error) Status(d->r.error == ERROR_CANCELLED ? Tr(L"Stopped") : ErrorText(d->r.error), d->r.error != ERROR_CANCELLED);
        } else if (m == WM_TIMER && running_) {
            std::lock_guard<std::mutex> g(live_->m);
            Status(std::wstring(Tr(L"Comparing…")) + L"   " + live_->dir);
        }
    }

    std::wstring left_, right_;
    std::function<void(const std::vector<SyncOp>&, std::function<void()>)> run_;
    HWND leftE_, rightE_, arrow_, compareB_, modeB_, syncB_;
    Check sub_, content_, same_;
    int mode_ = 0;
    bool running_ = false, busy_ = false;
    unsigned gen_ = 0;
    std::vector<CompareRow> rows_;
    std::vector<size_t> shown_;
    std::shared_ptr<Live> live_;
};

}  // namespace

void OpenCompare(const std::wstring& left, const std::wstring& right,
                 std::function<void(const std::vector<SyncOp>&, std::function<void()>)> run) {
    new CompareWindow(left, right, std::move(run));
}

}  // namespace ui
