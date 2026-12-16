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
const std::vector<std::wstring> kModes{L"양방향: 새 파일로 맞추기", L"왼쪽 → 오른쪽: 새 파일만 복사", L"왼쪽 ← 오른쪽: 새 파일만 복사",
                                       L"오른쪽을 왼쪽과 똑같이 (삭제 포함)", L"왼쪽을 오른쪽과 똑같이 (삭제 포함)"};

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
        Create(L"폴더 비교와 동기화 - HDir", 1060, 640);
        Compare();
    }
    ~CompareWindow() override {
        if (live_) live_->cancel = true;
        std::erase(all_, this);
    }
    void Synced() { busy_ = false; Compare(); }

private:
    void Build() override {
        leftE_ = Edit(M_LEFT, left_);
        arrow_ = Label(L"↔");
        rightE_ = Edit(M_RIGHT, right_);
        compareB_ = Button(M_COMPARE, L"비교", true);
        modeB_ = Button(M_MODE, kModes[0] + L"  ▾");
        sub_ = AddCheck(M_SUB, L"하위 폴더 포함", true);
        content_ = AddCheck(M_CONTENT, L"내용까지 비교", false);
        same_ = AddCheck(M_SAME, L"같은 파일도 표시", false);
        syncB_ = Button(M_SYNC, L"동기화");
        EnableWindow(syncB_, FALSE);
        grid_.columns = {{L"이름", 0, DT_LEFT},       {L"왼쪽 크기", 80, DT_RIGHT}, {L"왼쪽 날짜", 125, DT_LEFT},
                         {L"동작", 76, DT_CENTER},    {L"오른쪽 크기", 84, DT_RIGHT}, {L"오른쪽 날짜", 125, DT_LEFT}};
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
            case 1: return !r.left.exists() ? L"" : r.left.isDir() ? L"폴더" : FormatSize(r.left.size);
            case 2: return r.left.exists() ? Date(r.left.mtime) : L"";
            case 4: return !r.right.exists() ? L"" : r.right.isDir() ? L"폴더" : FormatSize(r.right.size);
            case 5: return r.right.exists() ? Date(r.right.mtime) : L"";
        }
        if (r.diff == Diff::Same) return L"=";
        if (r.diff == Diff::Blocked) return L"제외";
        switch (r.action) {
            case SyncAction::ToRight: return L"→";
            case SyncAction::ToLeft: return L"←";
            case SyncAction::DeleteLeft: return L"× 왼쪽";
            case SyncAction::DeleteRight: return L"오른쪽 ×";
            default: return L"–";
        }
    }

    void Layout(int w, int h) override {
        int x = S(14), y = S(12), right = w - S(14), bw = S(90), each = (right - x - bw - S(40)) / 2, e = S(26);
        Place(leftE_, x, y, each, e);
        Place(arrow_, x + each + S(8), y, S(16), e);
        Place(rightE_, x + each + S(30), y, each, e);
        Place(compareB_, right - bw, y - 1, bw, S(28));
        y += S(36);
        Place(modeB_, x, y, S(250), S(27));
        int cx = PlaceCheck(sub_, x + S(262), y);
        cx = PlaceCheck(content_, cx, y);
        PlaceCheck(same_, cx, y);
        Place(syncB_, right - bw, y - 1, bw, S(28));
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
                SetWindowTextW(modeB_, (kModes[i] + L"  ▾").c_str());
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
        grid_.empty.clear();
        Show(false);
        left_ = l;
        right_ = r;
        auto inside = [](const std::wstring& a, const std::wstring& b) {
            std::wstring p = b.back() == L'\\' ? b : b + L"\\";
            return SamePath(a, b) || (a.size() > p.size() && SamePath(a.substr(0, p.size()), p));
        };
        if (inside(l, r) || inside(r, l)) {
            Status(L"같은 폴더이거나 한쪽이 다른 쪽 안에 있습니다. 서로 다른 두 폴더를 지정하세요.", true);
            return;
        }
        running_ = true;
        ++gen_;
        grid_.empty = L"비교하는 중…";
        grid_.Redraw();
        SetWindowTextW(compareB_, L"중지");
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
        Status(L"→ " + std::to_wstring(c.right) + L"개   ← " + std::to_wstring(c.left) + L"개   삭제 " + std::to_wstring(c.remove) +
               L"개   ·   복사 " + FormatSize(c.bytes) + L"   ·   같음 " + std::to_wstring(c.same) + L"개" +
               (c.blocked ? L"   ·   제외 " + std::to_wstring(c.blocked) + L"개 (읽을 수 없거나 링크, 또는 파일과 폴더가 같은 이름)" : L"") +
               L"   ·   동작을 클릭하면 바뀝니다, Enter: 두 파일의 글 비교");
    }

    void Sync() {
        auto ops = PlanSync(rows_, left_, right_);
        if (ops.empty() || busy_ || running_) return;
        Count c = Total();
        Dialog d;
        d.title = L"폴더 동기화";
        d.text = L"왼쪽:   " + left_ + L"\n오른쪽: " + right_ + L"\n";
        if (c.right) d.text += L"\n오른쪽으로 복사: " + std::to_wstring(c.right) + L"개";
        if (c.left) d.text += L"\n왼쪽으로 복사: " + std::to_wstring(c.left) + L"개";
        if (c.remove) d.text += L"\n삭제 (휴지통으로): " + std::to_wstring(c.remove) + L"개";
        if (c.over) d.text += L"\n\n이 중 " + std::to_wstring(c.over) + L"개는 기존 파일을 덮어쓰며, 덮어쓴 파일은 되돌릴 수 없습니다.";
        d.buttons = {{IDOK, L"동기화"}, {IDCANCEL, L"취소"}};
        d.defaultId = c.remove || c.over ? IDCANCEL : IDOK;
        if (RunDialog(hwnd_, d) != IDOK) return;
        busy_ = true;
        EnableWindow(syncB_, FALSE);
        Status(L"동기화하는 중… 진행 상황은 HDir 창 아래에 표시됩니다.");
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
            SetWindowTextW(compareB_, L"비교");
            rows_ = std::move(d->r.rows);
            for (auto& r : rows_) r.action = DefaultAction(r.diff, (SyncMode)mode_);
            grid_.empty = L"두 폴더의 내용이 같습니다.";
            if (d->r.error) grid_.empty = d->r.error == ERROR_CANCELLED ? L"비교를 중지했습니다." : L"비교하지 못했습니다.";
            Show(false);
            if (d->r.error) Status(d->r.error == ERROR_CANCELLED ? L"중지됨" : ErrorText(d->r.error), d->r.error != ERROR_CANCELLED);
        } else if (m == WM_TIMER && running_) {
            std::lock_guard<std::mutex> g(live_->m);
            Status(L"비교하는 중…   " + live_->dir);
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
