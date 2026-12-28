#include <shobjidl.h>

#include <algorithm>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

#include "core/dir_listing.h"
#include "core/path_util.h"
#include "ui/dialog.h"
#include "ui/path_list.h"
#include "ui/shell.h"
#include "ui/tool_window.h"
#include "ui/tools.h"
#include "ui/viewer.h"
#include "ui/widgets.h"

namespace ui {
using namespace core;

namespace {

constexpr UINT WM_COMPARED = WM_APP + 1, WM_CHECKED = WM_APP + 2;
enum { M_LEFT = 100, M_RIGHT, M_PICK_L, M_PICK_R, M_UNFOLD, M_CONTENT, M_SAME, M_COMPARE, M_COPY, M_DELETE, M_PAIR };
constexpr int kAction = 3;  // the column between the two sides: where the newer file goes, if one is newer
constexpr SyncMode kShown = SyncMode::Both;  // what that column shows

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
    // The same two folders once more: this window, compared again.
    static bool Again(const std::wstring& l, const std::wstring& r) {
        for (CompareWindow* w : all_) {
            if (!SamePath(w->left_, l) || !SamePath(w->right_, r)) continue;
            w->Raise();
            if (!w->running_ && !w->busy_) {
                SetWindowTextW(w->leftE_, l.c_str());
                SetWindowTextW(w->rightE_, r.c_str());
                w->Compare();
            }
            return true;
        }
        return false;
    }
    void Synced() {
        if (!touched_.empty()) return Verify();
        busy_ = false;
        Compare();
    }

private:
    std::wstring Title() const override { return Tr(L"Compare folders"); }
    const wchar_t* TabArt() const override { return L"compare"; }
    std::wstring TabText() const override {
        if (left_.empty() && right_.empty()) return Title();
        return LeafName(left_) + (right_.empty() ? L"" : L" ↔ " + LeafName(right_));
    }
    std::wstring TabTip() const override { return left_.empty() && right_.empty() ? Title() : left_ + L"\n" + right_; }
    const ShortcutSheet* Shortcuts() const override { return &FolderCompareShortcuts(); }
    void Relabel() override { Summary(); }
    void Build() override {
        leftE_ = Edit(M_LEFT, left_, Mark(L"Left folder"));
        pickL_ = Button(M_PICK_L, L"…");
        arrow_ = Label(L"↔");
        rightE_ = Edit(M_RIGHT, right_, Mark(L"Right folder"));
        pickR_ = Button(M_PICK_R, L"…");
        for (HWND e : {leftE_, rightE_}) {
            SelectOnClick(e);
            AttachPathList(e, false);
        }
        compareB_ = Button(M_COMPARE, Mark(L"Compare"), true);
        unfold_ = Tile(M_UNFOLD, Mark(L"Expand"), L"subtree", true);
        content_ = Tile(M_CONTENT, Mark(L"Content"), L"search", true);
        same_ = Tile(M_SAME, Mark(L"Equal files"), L"same", true);
        for (HWND t : {unfold_, content_, same_}) SetTileOn(t, true);
        SetTip(unfold_, Mark(L"Expand or collapse all folders"));  // the tiles are short
        SetTip(content_, Mark(L"Compare the content"));
        SetTip(same_, Mark(L"Show equal files too"));
        pairB_ = Tile(M_PAIR, Mark(L"Compare two"), L"difftext");
        SetTip(pairB_, Mark(L"Compare the two selected files or folders"));
        EnableWindow(pairB_, FALSE);
        copyB_ = Tile(M_COPY, Mark(L"Copy"), L"copy");
        deleteB_ = Tile(M_DELETE, Mark(L"Delete"), L"delete");
        Side(0);
        grid_.columns = {{Mark(L"Name"), 0, DT_LEFT}, {Mark(L"Size"), 76, DT_RIGHT}, {Mark(L"Date modified"), 122, DT_LEFT}, {core::Msg{}, 34, DT_CENTER, true},  // where the newer file goes; a click there copies it
                         {Mark(L"Name"), 0, DT_LEFT, true}, {Mark(L"Size"), 76, DT_RIGHT}, {Mark(L"Date modified"), 122, DT_LEFT}};
        grid_.sizable = true;
        grid_.halves = kAction + 1;
        grid_.widths = g.compareWidths;
        grid_.onWidths = [this] {
            g.compareWidths = grid_.widths;
            g.compareWidths.resize(grid_.columns.size());
        };
        grid_.sorted = 0;
        grid_.onHead = [this](int c) {
            if (c == kAction) return;
            const auto by = (LineSort::By)(c % (kAction + 1));
            const bool right = c > kAction;
            // Largest and newest first, as in the panels.
            sort_ = {by, right, sort_.by == by && sort_.right == right ? !sort_.desc : by != LineSort::Name};
            grid_.sorted = c;
            grid_.sortedDown = sort_.desc;
            Show(true, true);
            grid_.SetAnchor(grid_.cursor());
            grid_.Redraw();
        };
        grid_.sign = [this](int i, int c) {  // drawn thick, to tell them apart at a glance
            const CompareLine& l = lines_[i];
            if (c != kAction || l.idle || l.mixed || (l.row >= 0 && rows_[l.row].diff == Diff::Blocked)) return 0;
            switch (l.action) {
                case SyncAction::ToRight: return 1 + (int)Sign::Right;
                case SyncAction::ToLeft: return 1 + (int)Sign::Left;
                case SyncAction::DeleteLeft: return 1 + (int)Sign::DeleteLeft;
                case SyncAction::DeleteRight: return 1 + (int)Sign::DeleteRight;
                default: return 1 + (int)Sign::NotEqual;
            }
        };
        grid_.text = [this](int i, int c) { return c == kAction ? ActionText(lines_[i]) : Cell(lines_[i], c > kAction, c % (kAction + 1)); };
        grid_.color = [this](int i, int c) {
            const CompareLine& l = lines_[i];
            if (c == kAction) {
                if (l.idle || l.mixed) return g.th.dim;
                if (l.action == SyncAction::None) return SideTone(true, false);  // ≠: different, and left alone
                // To the right in blue, to the left in red: the two ways tell apart at a glance, as do deletions in red.
                return l.action == SyncAction::ToRight ? g.th.accent : SideTone(true, false);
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
            const int s = c > kAction;
            return c != kAction && (AnyMarks() ? marked_[s][i] : s == side_ && i == grid_.cursor()) ? Mix(b, g.th.accent, Classic() ? 40 : 30) : b;
        };
        grid_.marked = [this](int i) { return i < (int)marked_[side_].size() && marked_[side_][i]; };
        grid_.mark = [this](int i, bool on) {
            SetMark(side_, i, on);
        };
        // Each side has marks of its own. A click on the other side lets go what is selected on this one; with Ctrl, it
        // stays, so that a file here and another one there can be picked.
        grid_.onPress = [this](int i, int c, WPARAM keys, bool right) {
            const int from = side_, to = c == kAction ? side_ : c > kAction;
            const bool had = picked_, ctrl = (keys & MK_CONTROL) && !(keys & MK_SHIFT) && i >= 0;
            picked_ = true;
            if (right && i >= 0 && marked_[to][i]) ;  // the menu for all that is marked
            else if (!ctrl) ClearMarks(1 - from), ClearMarks(from == to ? 1 - from : from);
            else if (from != to && had && !AnyMarks() && Has(from, grid_.cursor())) SetMark(from, grid_.cursor(), true);
            if (i >= 0) Side(to);
            return from != to || !had || marks_[1 - to] > 0;
        };
        grid_.onMarks = [this] { PairButton(); grid_.Redraw(); };
        grid_.drag = true;
        grid_.onBlank = [this](int c) { if (c != kAction) Side(c > kAction); };  // a drag from there selects on that side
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
            if (c != kAction && grid_.onFold()) Fold(i, !lines_[i].open);  // each click on the arrow, a quick second one too
        };
        grid_.onMenu = [this](POINT p) { Menu(p); };
        grid_.onRelease = [this](int i, int c) { if (c == kAction) Arrow(i); };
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
            if (k != VK_CONTROL && k != VK_SHIFT) picked_ = true;
            const CompareLine l = lines_[i];
            if (Pair p; k == VK_RETURN && PickedPair(p)) ComparePair(p);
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
        if (l.row >= 0 && rows_[l.row].diff == Diff::Blocked) return L"–";  // never touched
        if (l.idle) return L"=";
        if (l.mixed) return L"⋯";
        switch (l.action) {
            case SyncAction::ToRight: return L"→";
            case SyncAction::ToLeft: return L"←";
            case SyncAction::DeleteLeft:
            case SyncAction::DeleteRight: return L"×";  // drawn on the side it is done to
            default: return L"≠";
        }
    }

    int Margin() const override { return S(8); }  // of the buttons and the text below; the list goes from edge to edge
    void Layout(int w, int h) override {
        int x = Margin(), y = S(12), right = w - Margin();
        int bw = ButtonWidth(compareB_, 90, {Mark(L"Compare"), Mark(L"Stop")}), each = (right - x - bw - S(40)) / 2, e = S(26), dots = S(30);
        const int cw = TileWidth(copyB_), dw = TileWidth(deleteB_), pw = TileWidth(pairB_), th = TileHeight();
        Place(leftE_, x, y, each - dots - S(4), e);
        Place(pickL_, x + each - dots, y, dots, e);
        Place(arrow_, x + each + S(8), y, S(16), e);
        Place(rightE_, x + each + S(30), y, each - dots - S(4), e);
        Place(pickR_, x + each + S(30) + each - dots, y, dots, e);
        Place(compareB_, right - bw, y - 1, bw, S(28));
        y += S(36);
        int cx = x;
        for (HWND t : {unfold_, content_, same_}) {
            const int tw = TileWidth(t);
            Place(t, cx, y, tw, th);
            cx += tw + S(2);
        }
        Place(copyB_, right - dw - S(2) - cw, y, cw, th);  // the tiles for what is selected
        Place(pairB_, right - dw - cw - pw - S(4), y, pw, th);
        Place(deleteB_, right - dw, y, dw, th);
        y += th + S(8);
        for (int c : {2, kAction + 3}) grid_.columns[c].off = w < S(790);  // in a narrow window, the names matter more than the dates
        grid_.Redraw();
        Place(grid_.hwnd(), 0, y, w, h - y - S(40));
    }

    void Command(int id) override {
        switch (id) {
            case IDCANCEL: running_ ? (void)(live_->cancel = true) : (void)PostMessageW(hwnd_, WM_CLOSE, 0, 0); break;
            case M_COMPARE: running_ ? (void)(live_->cancel = true) : Compare(); break;
            case M_UNFOLD: FoldAll(); break;
            case M_CONTENT: Compare(); break;
            case M_SAME: Show(true, true); break;
            case M_PICK_L: Pick(leftE_); break;
            case M_PICK_R: Pick(rightE_); break;
            case M_PAIR: if (Pair p; PickedPair(p)) ComparePair(p); break;
            case M_COPY: Manual(side_ ? SyncAction::ToLeft : SyncAction::ToRight); break;
            case M_DELETE: Manual(side_ ? SyncAction::DeleteRight : SyncAction::DeleteLeft); break;
        }
    }

    void Pick(HWND edit) {
        IFileOpenDialog* d = nullptr;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return;
        DWORD o = 0;
        d->GetOptions(&o);
        d->SetOptions(o | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR);
        d->SetTitle(Tr(L"Choose a folder to compare"));
        std::wstring now = TextOf(edit);
        if (now.empty()) now = TextOf(edit == leftE_ ? rightE_ : leftE_);
        IShellItem* at = nullptr;
        if (!now.empty() && SUCCEEDED(SHCreateItemFromParsingName(now.c_str(), nullptr, IID_PPV_ARGS(&at)))) {
            d->SetFolder(at);
            at->Release();
        }
        IShellItem* picked = nullptr;
        if (SUCCEEDED(d->Show(GetAncestor(hwnd_, GA_ROOT))) && SUCCEEDED(d->GetResult(&picked))) {
            wchar_t* path = nullptr;
            if (SUCCEEDED(picked->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                SetWindowTextW(edit, path);
                CoTaskMemFree(path);
            }
            picked->Release();
        }
        d->Release();
        if (!TextOf(leftE_).empty() && !TextOf(rightE_).empty()) Compare();
    }

    void Compare() {
        if (busy_) return;
        if (live_) live_->cancel = true;
        waiting_.clear();
        if (TextOf(leftE_).empty() || TextOf(rightE_).empty()) {  // one folder alone: the other is still to be chosen
            rows_.clear();
            grid_.empty = {};
            Show(false);
            return Status(Tr(L"Choose the two folders, then press 'Compare'."));
        }
        std::wstring l = NormalizePath(TextOf(leftE_), left_), r = NormalizePath(TextOf(rightE_), right_);
        if (!SamePath(l, left_) || !SamePath(r, right_)) { turned_.clear(); keep_ = false; }
        if (!keep_) {  // after deleting by hand, the list stays where it was until the new one is there
            rows_.clear();
            grid_.empty = {};
            Show(false);
        }
        left_ = l;
        right_ = r;
        UpdateTitle();
        auto inside = [](const std::wstring& a, const std::wstring& b) {
            std::wstring p = b.back() == L'\\' ? b : b + L"\\";
            return SamePath(a, b) || (a.size() > p.size() && SamePath(a.substr(0, p.size()), p));
        };
        overlap_ = inside(l, r) || inside(r, l);  // compared all the same, but nothing is copied or deleted
        running_ = true;
        ++gen_;
        grid_.empty = Mark(L"Comparing…");
        grid_.Redraw();
        SetLabel(compareB_, Mark(L"Stop"));
        SetTimer(hwnd_, 1, 150, nullptr);
        live_ = std::make_shared<Live>();
        CompareOptions o{TileOn(content_)};
        std::thread([=, live = live_, run = gen_, h = hwnd_] {
            auto* d = new Done{run, CompareFolders(l, r, o, live->cancel, [&](const std::wstring& s) {
                                   std::lock_guard<std::mutex> g(live->m);
                                   live->dir = s;
                               })};
            if (!PostMessageW(h, WM_COMPARED, 0, (LPARAM)d)) delete d;
        }).detach();
    }

    // marks: what is marked stays so, as far as it is still in sight.
    void Show(bool keep, bool marks = false) {
        std::set<std::wstring> were[2];
        for (int s = 0; s < 2 && marks; ++s)
            for (size_t i = 0; i < lines_.size(); ++i) if (marked_[s][i]) were[s].insert(lines_[i].rel);
        const int at = grid_.cursor();
        const std::wstring rel = keep && at >= 0 && at < (int)lines_.size() ? lines_[at].rel : L"";
        lines_ = CompareLines(rows_, TileOn(same_), turned_, TileOn(unfold_));
        SortLines(rows_, lines_, sort_);
        for (int s = 0; s < 2; ++s) {
            marked_[s].assign(lines_.size(), 0);
            marks_[s] = 0;
            for (size_t i = 0; i < lines_.size() && !were[s].empty(); ++i) if (were[s].count(lines_[i].rel)) SetMark(s, (int)i, true);
        }
        if (!keep) picked_ = false;
        PairButton();
        grid_.SetRows((int)lines_.size(), keep);
        for (size_t i = 0; i < lines_.size() && !rel.empty(); ++i)  // the cursor stays on its file, wherever that is now
            if (lines_[i].rel == rel) { if ((int)i != grid_.cursor()) grid_.Select((int)i); break; }
        Summary();
    }

    void Fold(int i, bool open) {
        if (!lines_[i].folder || lines_[i].open == open) return;
        if (open == TileOn(unfold_)) turned_.erase(lines_[i].rel);
        else turned_.insert(lines_[i].rel);
        Show(true, true);
    }
    // As the switch says now. The cursor stays on its file, or goes to the folder that hides it.
    void FoldAll() {
        const int c = grid_.cursor();
        std::wstring rel = c < 0 ? L"" : lines_[c].rel;
        turned_.clear();
        Show(true, true);
        for (; !rel.empty(); rel.resize(rel.find(L'\\') == std::wstring::npos ? 0 : rel.rfind(L'\\')))
            for (size_t i = 0; i < lines_.size(); ++i) if (lines_[i].rel == rel) return grid_.Select((int)i);
    }

    static bool Points(const CompareLine& l) {
        return !l.idle && !l.mixed && (l.action == SyncAction::ToRight || l.action == SyncAction::ToLeft);
    }
    // A click on an arrow copies that file or folder the way it points, after asking. While another copy is under way,
    // it waits for its turn.
    void Arrow(int i) {
        const CompareLine& l = lines_[i];
        if (running_ || !Points(l)) return;
        if (std::find(waiting_.begin(), waiting_.end(), l.rel) == waiting_.end()) waiting_.push_back(l.rel);
        if (!busy_) Next();
    }
    void Next() {
        while (!waiting_.empty()) {
            const std::wstring rel = waiting_.front();
            waiting_.erase(waiting_.begin());
            const auto all = CompareLines(rows_, true, {});  // its folder may be closed by now
            const auto l = std::find_if(all.begin(), all.end(), [&](auto& x) { return x.rel == rel; });
            if (l == all.end() || !Points(*l)) continue;  // copied meanwhile
            touched_ = RowsTouched(rows_, *l);
            if (Start(RowsOf(rows_, *l), true, Mark(L"Copy"))) return;  // a click is easily made by mistake
            touched_.clear();
        }
    }

    void Verify() {
        auto* c = new Checked{std::move(touched_), {}};
        touched_.clear();
        for (int i : c->at) c->rows.push_back(rows_[i]);
        std::thread([c, live = live_, l = left_, r = right_, content = TileOn(content_), h = hwnd_] {
            for (auto& x : c->rows) if (!live->cancel) CheckAgain(x, l, r, content, live->cancel);
            if (!PostMessageW(h, WM_CHECKED, 0, (LPARAM)c)) delete c;
        }).detach();
    }

    // The side the selection is on, which the arrow of the copy button shows.
    void Side(int s) {
        if (side_ == s && shownSide_ == s) return;
        side_ = shownSide_ = s;
        SetTileArt(copyB_, s ? L"copy-left" : L"copy");
        grid_.Redraw();
    }
    void SetMark(int side, int i, bool on) {
        if (i < 0 || i >= (int)marked_[side].size() || (bool)marked_[side][i] == on) return;
        marked_[side][i] = on;
        marks_[side] += on ? 1 : -1;
    }
    void ClearMarks(int side) {
        std::fill(marked_[side].begin(), marked_[side].end(), 0);
        marks_[side] = 0;
        PairButton();
        grid_.Redraw();
    }
    // On while two files or two folders are picked; its picture shows which.
    void PairButton() {
        Pair p;
        const bool can = PickedPair(p) && p.dirs != 1;
        if (can && pairDirs_ != (p.dirs == 2)) SetTileArt(pairB_, (pairDirs_ = p.dirs == 2) ? L"compare" : L"difftext");
        if (can != (bool)IsWindowEnabled(pairB_)) EnableWindow(pairB_, can);
    }
    bool AnyMarks() const { return marks_[0] || marks_[1]; }
    const FileInfo* InfoOf(int side, int i) const {  // null: a folder that both sides have
        return lines_[i].row < 0 ? nullptr : side ? &rows_[lines_[i].row].right : &rows_[lines_[i].row].left;
    }
    bool Has(int side, int i) const {
        if (i < 0 || i >= (int)lines_.size()) return false;
        const FileInfo* f = InfoOf(side, i);
        return !f || f->exists();
    }
    // What a copy or a delete is for: with something marked on both sides, that of the side it works on.
    std::vector<CompareLine> Chosen(SyncAction a) const {
        const int from = a == SyncAction::ToLeft || a == SyncAction::DeleteRight;
        const bool del = a == SyncAction::DeleteLeft || a == SyncAction::DeleteRight;
        std::vector<CompareLine> v;
        if (!AnyMarks()) { if (const int c = grid_.cursor(); c >= 0) v.push_back(lines_[c]); }
        else for (size_t i = 0; i < lines_.size(); ++i) if (marked_[del || marks_[from] ? from : 1 - from][i]) v.push_back(lines_[i]);
        return v;
    }
    // Two files or two folders, picked on either side: the one of the left side first, or else the upper one.
    struct Pair { std::wstring left, right; int dirs = 0; };  // dirs: how many of them are folders
    bool PickedPair(Pair& p) const {
        if (marks_[0] + marks_[1] < 2) return false;
        int n = 0;
        for (int s = 0; s < 2; ++s)
            for (int i = 0; i < (int)lines_.size(); ++i) {
                if (!marked_[s][i] || !Has(s, i)) continue;
                if (++n > 2) return false;
                const FileInfo* f = InfoOf(s, i);
                p.dirs += !f || f->isDir();
                (n == 1 ? p.left : p.right) = JoinPath(s ? right_ : left_, lines_[i].rel);
            }
        return n == 2;
    }
    void ComparePair(const Pair& p) {
        if (p.dirs == 2) OpenCompare(p.left, p.right, run_);
        else if (!p.dirs) OpenTextCompare(p.left, p.right);
        else Status(Tr(L"A file and a folder cannot be compared."), true);
    }
    // For what is selected, on the side it is selected on.
    void Menu(POINT p) {
        const int at = grid_.cursor();
        if (at < 0 || at >= (int)lines_.size()) return;
        const CompareLine l = lines_[at];
        const CompareRow* r = l.row < 0 ? nullptr : &rows_[l.row];
        const bool here = !r || (side_ ? r->right : r->left).exists(), file = !l.folder && r && !r->isDir();
        const std::wstring path = JoinPath(side_ ? right_ : left_, l.rel);
        const bool ready = !busy_ && !running_ && !overlap_;
        auto can = [&](SyncAction a) { return ready && !PlanSync(PickRows(rows_, Chosen(a), a, left_, right_), left_, right_).empty(); };
        Pair pair;
        const bool two = PickedPair(pair);
        const bool dirs = !file && Has(0, at) && Has(1, at) && (!r || (r->left.isDir() && r->right.isDir()));
        auto newer = [&](bool toRight) { return ready && !PlanSync(Newer(toRight), left_, right_).empty(); };
        enum { TEXT = 1, PAIR, DIRS, FOLD, VIEW, RIGHT, LEFT, REMOVE, ALL_RIGHT, ALL_LEFT, PATH };
        HMENU m = CreatePopupMenu();
        auto add = [&](int id, const std::wstring& text, const wchar_t* keys, bool on) {
            AppendMenuW(m, MF_STRING | (on ? 0 : MF_GRAYED), (UINT_PTR)id, keys ? Keyed(text, keys).c_str() : text.c_str());
        };
        auto line = [&] { AppendMenuW(m, MF_SEPARATOR, 0, nullptr); };
        const std::wstring asks = L"…";
        if (two) {
            if (pair.dirs == 1) add(PAIR, Tr(L"A file and a folder cannot be compared."), nullptr, false);
            else add(PAIR, pair.dirs ? Tr(L"Compare the two selected folders") : Tr(L"Compare the two selected files"), L"Enter", true);
            line();
        } else if (dirs) add(DIRS, Tr(L"Compare folders"), nullptr, true);
        if (l.folder) add(FOLD, l.open ? Tr(L"Close the folder") : Tr(L"Open the folder"), l.open ? L"←" : L"→", true);
        if (file) {
            if (!two) add(TEXT, Tr(L"Compare the text of two files"), L"Enter", r->left.exists() && r->right.exists());
            add(VIEW, Tr(L"View"), nullptr, here);
        }
        if (l.folder || file || (dirs && !two)) line();
        add(RIGHT, Tr(L"Copy to the right") + asks, L"Ctrl+R", can(SyncAction::ToRight));
        add(LEFT, Tr(L"Copy to the left") + asks, L"Ctrl+L", can(SyncAction::ToLeft));
        add(REMOVE, Tr(L"Delete") + asks, L"Del", can(side_ ? SyncAction::DeleteRight : SyncAction::DeleteLeft));
        line();
        add(ALL_RIGHT, Tr(L"Copy all that is newer to the right") + asks, L"Ctrl+Shift+R", newer(true));
        add(ALL_LEFT, Tr(L"Copy all that is newer to the left") + asks, L"Ctrl+Shift+L", newer(false));
        line();
        add(PATH, Tr(L"Copy the full path"), nullptr, here);
        const int id = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, hwnd_, nullptr);
        DestroyMenu(m);
        switch (id) {  // the list may be another one by now
            case TEXT: OpenTextCompare(JoinPath(left_, l.rel), JoinPath(right_, l.rel)); break;
            case PAIR: ComparePair(pair); break;
            case DIRS: OpenCompare(JoinPath(left_, l.rel), JoinPath(right_, l.rel), run_); break;
            case FOLD: if (at < (int)lines_.size() && lines_[at].rel == l.rel) Fold(at, !l.open); break;
            case VIEW: OpenViewer({path}, 0); break;
            case RIGHT: Manual(SyncAction::ToRight); break;
            case LEFT: Manual(SyncAction::ToLeft); break;
            case REMOVE: Manual(side_ ? SyncAction::DeleteRight : SyncAction::DeleteLeft); break;
            case ALL_RIGHT: ShiftShortcut('R'); break;
            case ALL_LEFT: ShiftShortcut('L'); break;
            case PATH: CopyText(hwnd_, path); break;
        }
    }
    std::vector<CompareRow> Newer(bool toRight) const {
        auto all = rows_;
        for (auto& r : all) r.action = DefaultAction(r.diff, toRight ? SyncMode::UpdateRight : SyncMode::UpdateLeft);
        return all;
    }
    // Copy or delete what is selected, at once: the lines marked, or else the one at the cursor.
    void Manual(SyncAction a) {
        if (busy_ || running_ || lines_.empty()) return;
        const bool del = a == SyncAction::DeleteLeft || a == SyncAction::DeleteRight;
        const std::vector<CompareLine> sel = Chosen(a);
        auto rows = PickRows(rows_, sel, a, left_, right_);
        if (PlanSync(rows, left_, right_).empty()) return Status(del ? Tr(L"There is nothing selected on this side to delete.") : Tr(L"There is nothing selected on this side to copy."));
        if (del) keep_ = true;  // compared again as a whole: a folder of both sides may be gone on one
        else {
            std::set<int> at;
            for (auto& l : sel) for (int i : RowsTouched(rows_, l)) at.insert(i);
            touched_.assign(at.begin(), at.end());
        }
        if (!Start(rows, true, del ? Mark(L"Delete") : Mark(L"Copy"))) {  // always asked, as for an arrow
            touched_.clear();
            keep_ = false;
        }
    }

    // Ctrl+R and Ctrl+L copy what is selected, as in the text comparison; with Shift, all that is newer.
    bool Shortcut(WPARAM key) override {
        if (key == 'W') { Command(IDCANCEL); return true; }  // as Esc
        if (key != 'R' && key != 'L') return false;
        Manual(key == 'R' ? SyncAction::ToRight : SyncAction::ToLeft);
        return true;
    }
    bool ShiftShortcut(WPARAM key) override {
        if (key != 'R' && key != 'L') return false;
        if (busy_ || running_) return true;
        const auto all = Newer(key == 'R');
        if (PlanSync(all, left_, right_).empty()) Status(key == 'R' ? Tr(L"There is nothing newer on the left to copy.") : Tr(L"There is nothing newer on the right to copy."));
        else Start(all, true, Mark(L"Copy"));
        return true;
    }

    struct Count { int right = 0, left = 0, remove = 0, over = 0, same = 0, differ = 0, blocked = 0; unsigned long long bytes = 0; };
    static Count Total(const std::vector<CompareRow>& rows) {
        Count c;
        for (auto& r : rows) {
            c.same += r.diff == Diff::Same;
            c.blocked += r.diff == Diff::Blocked;
            if (r.isDir()) continue;
            if (r.action == SyncAction::ToRight) { ++c.right; c.bytes += r.left.size; c.over += r.right.exists(); }
            if (r.action == SyncAction::ToLeft) { ++c.left; c.bytes += r.right.size; c.over += r.left.exists(); }
            if (r.action == SyncAction::DeleteLeft || r.action == SyncAction::DeleteRight) ++c.remove;
            c.differ += r.action == SyncAction::None && r.diff != Diff::Same && r.diff != Diff::Blocked;
        }
        return c;
    }
    void Summary() {
        Count c = Total(rows_);
        if (running_ || busy_) return;
        if (left_.empty() || right_.empty()) return Status(Tr(L"Choose the two folders, then press 'Compare'."));
        Status((overlap_ ? std::wstring(Tr(L"The folders are the same, or one is inside the other: nothing is copied or deleted here.")) + L"   ·   " : std::wstring()) +
               Tr(L"→ {0}   ← {1}   ≠ {2}   ·   same {3}", c.right, c.left, c.differ, c.same) +
               (c.blocked ? L"   ·   " + Tr(L"left out {0} (unreadable, online-only, a link, or a file and a folder of the same name)", c.blocked) : L"") +
               L"   ·   " + Tr(L"Click an arrow: copy, Enter: compare the text, Ctrl+R / Ctrl+L: copy the selection to the right / left, Del: delete it, Ctrl+Shift+R / Ctrl+Shift+L: copy all that is newer"));
    }

    // false: there was nothing to do, or the user did not want it.
    // button: what the question calls going ahead.
    bool Start(const std::vector<CompareRow>& rows, bool ask, Msg button) {
        auto ops = PlanSync(rows, left_, right_);
        if (overlap_ && !ops.empty()) {  // a copy would go into what it comes from, a delete take both sides
            Status(Tr(L"The folders are the same, or one is inside the other: nothing is copied or deleted here."), true);
            return false;
        }
        if (ops.empty() || busy_ || running_ || (ask && !Agreed(rows, ops, button))) return false;
        busy_ = true;
        Status(Tr(L"Synchronizing… The HDir window shows the progress at the bottom."));
        run_(ops, [self = this] {  // this window may be closed by then
            for (CompareWindow* w : all_) if (w == self) { w->Synced(); return; }
        });
        return true;
    }
    bool Agreed(const std::vector<CompareRow>& rows, const std::vector<SyncOp>& ops, Msg button) {
        Front();  // the question may come from a tab that is not open, after a copy
        Count c = Total(rows);
        const auto dirs = std::count_if(ops.begin(), ops.end(), [](auto& o) { return o.remove && o.expect.isDir(); });
        Dialog d;
        d.title = Tr(L"Compare folders");
        d.text = Tr(L"Left: {0}", left_) + L"\n" + Tr(L"Right: {0}", right_) + L"\n";
        if (c.right) d.text += L"\n" + Tr(L"Copy to the right: {0} {0:file|files}", c.right);
        if (c.left) d.text += L"\n" + Tr(L"Copy to the left: {0} {0:file|files}", c.left);
        if (c.remove) d.text += L"\n" + Tr(L"Delete (to the Recycle Bin): {0} {0:file|files}", c.remove);
        if (dirs) d.text += L"\n" + Tr(L"Delete with all that is in them (to the Recycle Bin): {0} {0:folder|folders}", dirs);
        if (c.over) d.text += L"\n\n" + Tr(L"{0} of these {0:overwrites|overwrite} an existing file. Overwritten files cannot be restored.", c.over);
        d.buttons = {{IDOK, Tr(button)}, {IDCANCEL, Tr(L"Cancel")}};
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
            for (auto& r : rows_) r.action = DefaultAction(r.diff, kShown);
            grid_.empty = Mark(L"The two folders have the same content.");
            if (d->r.error) grid_.empty = d->r.error == ERROR_CANCELLED ? Mark(L"The comparison was stopped.") : Mark(L"The comparison failed.");
            Show(keep_);
            keep_ = false;
            if (d->r.error) Status(d->r.error == ERROR_CANCELLED ? Tr(L"Stopped") : ErrorText(d->r.error), d->r.error != ERROR_CANCELLED);
        } else if (m == WM_CHECKED) {
            std::unique_ptr<Checked> c((Checked*)l);
            for (size_t i = 0; i < c->at.size(); ++i) {
                CompareRow &now = rows_[c->at[i]], &x = c->rows[i];
                x.action = x.diff == Diff::Same || x.diff == Diff::Blocked ? SyncAction::None : x.diff == now.diff ? now.action : DefaultAction(x.diff, kShown);
                now = std::move(x);
            }
            busy_ = false;
            Show(true);
            Next();
        } else if (m == WM_TIMER && running_) {
            std::lock_guard<std::mutex> g(live_->m);
            Status(std::wstring(Tr(L"Comparing…")) + L"   " + live_->dir);
        }
    }

    std::wstring left_, right_;
    std::function<void(const std::vector<SyncOp>&, std::function<void()>)> run_;
    bool overlap_ = false;  // the same folder, or one inside the other
    HWND leftE_, rightE_, pickL_, pickR_, arrow_, compareB_, copyB_, deleteB_, pairB_;
    bool pairDirs_ = false;  // the picture of that button is the one for folders
    HWND unfold_, content_, same_;
    bool running_ = false, busy_ = false;
    unsigned gen_ = 0;
    std::vector<CompareRow> rows_;
    std::vector<CompareLine> lines_;    // of the grid
    LineSort sort_;
    std::set<std::wstring> turned_;     // folders that are not open or closed as the switch says
    std::vector<std::wstring> waiting_; // lines whose arrow was clicked, to copy one after another
    std::vector<int> touched_;          // rows to look at again after that
    int clicked_ = -1;                  // the column
    int side_ = 0, shownSide_ = -1;     // of the selection: 0 left, 1 right
    std::vector<char> marked_[2];       // of the lines, on the left and on the right
    int marks_[2] = {0, 0};             // how many are marked there
    bool picked_ = false;               // the user has put the cursor where it is
    bool keep_ = false;                 // the next comparison keeps the place in the list
    std::shared_ptr<Live> live_;
};

}  // namespace

void OpenCompare(const std::wstring& left, const std::wstring& right,
                 std::function<void(const std::vector<SyncOp>&, std::function<void()>)> run) {
    if (!CompareWindow::Again(left, right)) new CompareWindow(left, right, std::move(run));
}

}  // namespace ui
