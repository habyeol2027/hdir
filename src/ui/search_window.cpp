#include <algorithm>
#include <memory>
#include <mutex>
#include <thread>

#include "core/path_util.h"
#include "core/search.h"
#include "ui/tool_window.h"
#include "ui/tools.h"
#include "ui/viewer.h"

namespace ui {
using namespace core;

namespace {

constexpr UINT WM_HITS = WM_APP + 1, WM_FINISHED = WM_APP + 2;
enum { S_NAME = 100, S_FOLDER, S_TEXT, S_SUB, S_HIDDEN, S_SIZE, S_DATE, S_GO };

struct Row : SearchHit { bool marked = false; };
struct Batch { unsigned run; std::vector<SearchHit> hits; };
struct End { unsigned run; SearchStats st; };
struct Live {
    std::atomic<bool> cancel{false};
    std::mutex m;
    std::wstring dir;
};

const std::vector<Msg> kSizes{Mark(L"Any size"), Mark(L"1 MB or more"), Mark(L"10 MB or more"), Mark(L"100 MB or more"), Mark(L"1 GB or more"), Mark(L"10 KB or less"), Mark(L"Empty files")};
const std::vector<Msg> kDates{Mark(L"Any date"), Mark(L"Last day"), Mark(L"Last 7 days"), Mark(L"Last 30 days"), Mark(L"Last year")};
constexpr const wchar_t* kDrop = L"  ▾";

class SearchWindow;
SearchWindow* open_ = nullptr;

class SearchWindow : public ToolWindow {
public:
    SearchWindow(const std::wstring& folder, SearchHost host) : start_(folder), host_(std::move(host)) {
        open_ = this;
        Create(900, 600);
    }
    ~SearchWindow() override {
        Stop();
        open_ = nullptr;
    }
    void Start(const std::wstring& name) {
        if (running_) return;
        SetWindowTextW(name_, name.c_str());
        SetWindowTextW(text_, L"");
        Go();
    }
    void Folder(const std::wstring& f) {
        if (!running_) SetWindowTextW(folder_, f.c_str());
        Front();
        SetFocus(name_);
    }

private:
    std::wstring Title() const override { return Tr(L"Search for files"); }
    const ShortcutSheet* Shortcuts() const override { return &SearchShortcuts(); }
    void Relabel() override {
        if (!running_ && !busy_) Status(Hint());
    }
    std::wstring Hint() const {
        return Tr(L"Enter: search   ·   In the results, Enter: go to the folder, F3 view, F6 copy, Shift+F6 move, F8 delete");
    }
    void Build() override {
        l1_ = Label(Mark(L"Name"));
        name_ = Edit(S_NAME, L"", Mark(L"Part of the name, or *.txt. Empty: all files"));
        l2_ = Label(Mark(L"Look in"));
        folder_ = Edit(S_FOLDER, start_);
        l3_ = Label(Mark(L"Containing"));
        text_ = Edit(S_TEXT, L"", Mark(L"Text inside the files, HWP documents too (optional)"));
        sub_ = AddCheck(S_SUB, Mark(L"Include subfolders"), true);
        hidden_ = AddCheck(S_HIDDEN, Mark(L"Include hidden files"), g.showHidden);
        sizeB_ = Button(S_SIZE, {});
        SetLabel(sizeB_, kSizes[0], kDrop);
        dateB_ = Button(S_DATE, {});
        SetLabel(dateB_, kDates[0], kDrop);
        go_ = Button(S_GO, Mark(L"Search"), true);
        grid_.columns = {{Mark(L"Name"), 0, DT_LEFT}, {Mark(L"Folder"), 0, DT_LEFT}, {Mark(L"Size"), 80, DT_RIGHT}, {Mark(L"Date modified"), 130, DT_LEFT}};
        grid_.text = [this](int r, int c) -> std::wstring {
            const SearchHit& h = hits_[r];
            return c == 0 ? h.e.name : c == 1 ? h.dir : c == 2 ? (h.e.isDir() ? L"" : FormatSize(h.e.size)) : Date(h.e.mtime);
        };
        grid_.icon = [this](int r) { return IconFor(hits_[r].e); };
        grid_.onOpen = [this](int r) { host_.reveal(PathOf(hits_[r])); };
        grid_.marked = [this](int r) { return hits_[r].marked; };
        grid_.mark = [this](int r, bool on) { hits_[r].marked = on; };
        grid_.onMarks = [this] { if (!running_) Status(Summary()); };
        grid_.onMenu = [this](POINT p) { Menu(p); };
        grid_.onHead = [this](int c) {
            desc_ = sort_ == c ? !desc_ : c >= 2;
            sort_ = c;
            Sort();
        };
        grid_.onKey = [this](int r, WPARAM k) {
            bool shift = GetKeyState(VK_SHIFT) < 0;
            switch (k) {
                case VK_F3: View(r); return true;
                case VK_F6: Run(shift ? FoundAction::Move : FoundAction::Copy); return true;
                case VK_F8:
                case VK_DELETE: Run(shift ? FoundAction::Erase : FoundAction::Recycle); return true;
            }
            return false;
        };
        grid_.Create(hwnd_);
        Status(Hint());
    }

    void Layout(int w, int h) override {
        int x = S(14), y = S(12), lab = std::max({LabelW(l1_, 40), LabelW(l2_, 40), LabelW(l3_, 40)}), row = S(34), right = w - S(14);
        int bw = ButtonWidth(go_, 90, {Mark(L"Search"), Mark(L"Stop")});
        Place(l1_, x, y, lab, S(26));
        Place(name_, x + lab, y, right - bw - S(10) - x - lab, S(26));
        Place(go_, right - bw, y - 1, bw, S(28));
        y += row;
        Place(l2_, x, y, lab, S(26));
        Place(folder_, x + lab, y, right - x - lab, S(26));
        y += row;
        Place(l3_, x, y, lab, S(26));
        Place(text_, x + lab, y, right - x - lab, S(26));
        y += row;
        int cx = PlaceCheck(sub_, x + lab, y);
        cx = PlaceCheck(hidden_, cx, y);
        int sw = ButtonWidth(sizeB_, 130, kSizes, kDrop), dw = ButtonWidth(dateB_, 130, kDates, kDrop);
        cx += S(6);
        if (cx + sw + S(6) + dw > right) { cx = x + lab; y += S(32); }  // a line of their own
        Place(sizeB_, cx, y, sw, S(27));
        Place(dateB_, cx + sw + S(6), y, dw, S(27));
        y += row + S(4);
        Place(grid_.hwnd(), x, y, right - x, h - y - S(40));
    }

    void Command(int id) override {
        switch (id) {
            case IDCANCEL:
                if (!running_ && GetFocus() == grid_.hwnd() && grid_.AnyMarked()) { grid_.MarkRange(0, -1); break; }
                running_ ? Stop() : (void)PostMessageW(hwnd_, WM_CLOSE, 0, 0); break;
            case S_GO: running_ ? Stop() : Go(); break;
            case S_SIZE: {
                int i = PopupUnder(sizeB_, kSizes, size_);
                if (i >= 0) { size_ = i; SetLabel(sizeB_, kSizes[i], kDrop); }
                break;
            }
            case S_DATE: {
                int i = PopupUnder(dateB_, kDates, date_);
                if (i >= 0) { date_ = i; SetLabel(dateB_, kDates[i], kDrop); }
                break;
            }
        }
    }

    static std::wstring PathOf(const SearchHit& h) { return JoinPath(h.dir, h.e.name); }

    void View(int r) {
        if (hits_[r].e.isDir()) return;
        std::vector<std::wstring> files;
        size_t at = 0;
        for (size_t i = 0; i < hits_.size(); ++i) {
            if (hits_[i].e.isDir()) continue;
            if ((int)i == r) at = files.size();
            files.push_back(PathOf(hits_[i]));
        }
        OpenViewer(std::move(files), at);
    }

    void Menu(POINT p) {
        int r = grid_.cursor();
        HMENU m = CreatePopupMenu();
        AppendMenuW(m, MF_STRING, 1, Keyed(Tr(L"Go to the folder"), L"Enter").c_str());
        if (!hits_[r].e.isDir()) AppendMenuW(m, MF_STRING, 2, Keyed(Tr(L"View"), L"F3").c_str());
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, 3, Keyed(std::wstring(Tr(L"Copy")) + L"…", L"F6").c_str());
        AppendMenuW(m, MF_STRING, 4, Keyed(std::wstring(Tr(L"Move")) + L"…", L"Shift+F6").c_str());
        AppendMenuW(m, MF_STRING, 5, Keyed(std::wstring(Tr(L"Delete")) + L"…", L"F8").c_str());
        AppendMenuW(m, MF_STRING, 6, Keyed(std::wstring(Tr(L"Delete permanently")) + L"…", L"Shift+F8").c_str());
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, 7, Keyed(Tr(L"Select all"), L"Ctrl+A").c_str());
        int id = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, hwnd_, nullptr);
        DestroyMenu(m);
        if (r >= (int)hits_.size()) return;
        switch (id) {
            case 1: host_.reveal(PathOf(hits_[r])); break;
            case 2: View(r); break;
            case 3: Run(FoundAction::Copy); break;
            case 4: Run(FoundAction::Move); break;
            case 5: Run(FoundAction::Recycle); break;
            case 6: Run(FoundAction::Erase); break;
            case 7: grid_.MarkRange(0, (int)hits_.size() - 1); break;
        }
    }

    void Run(FoundAction a) {
        if (busy_) return Status(Tr(L"Please wait until the operation before this one has finished."));
        std::vector<std::wstring> paths;
        for (int r : grid_.Selected()) paths.push_back(PathOf(hits_[r]));
        if (paths.empty()) return;
        busy_ = true;
        bool started = host_.run(hwnd_, a, paths, [this, alive = std::weak_ptr<bool>(alive_)](const std::wstring& said, bool all, const std::vector<std::wstring>& gone) {
            if (alive.expired()) return;  // the window was closed in the meantime
            busy_ = false;
            if (all) grid_.MarkRange(0, -1);
            if (!gone.empty()) {
                PathSet set;
                for (auto& p : gone) set.Add(p);
                std::erase_if(hits_, [&](const Row& h) { std::wstring p = PathOf(h); return set.Has(p) || set.HasAbove(p); });
                grid_.empty = Mark(L"Nothing is left.");
                grid_.SetRows((int)hits_.size(), true);
            }
            if (!running_) Status(said + L"   ·   " + Tr(L"{0} {0:result|results}", hits_.size()));
        });
        if (!started) busy_ = false;
        else if (!running_) Status(Tr(L"Working… (the main window shows the progress)"));
    }

    std::wstring Summary() const {
        unsigned long long size = 0;
        int n = 0;
        for (auto& h : hits_) if (h.marked) { ++n; if (!h.e.isDir()) size += h.e.size; }
        if (!n) return found_;
        return Tr(L"{0} selected, {1}", n, FormatSize(size)) + L"   ·   " + Tr(L"F6 copy, Shift+F6 move, F8 delete");
    }

    void Go() {
        SearchOptions o;
        o.folder = NormalizePath(TextOf(folder_), start_);
        DWORD a = GetFileAttributesW(ToApiPath(o.folder).c_str());
        if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY)) return Status(Tr(L"The folder was not found: {0}", o.folder), true);
        o.name = TextOf(name_);
        o.text = TextOf(text_);
        o.subfolders = IsOn(sub_);
        o.hidden = IsOn(hidden_);
        const unsigned long long MB = 1 << 20, mins[] = {0, MB, 10 * MB, 100 * MB, 1024 * MB, 0, 0}, none = ~0ull,
                                 maxs[] = {none, none, none, none, none, 10240, 0};
        o.minSize = mins[size_];
        o.maxSize = maxs[size_];
        const int days[] = {0, 1, 7, 30, 365};
        o.days = days[date_];

        hits_.clear();
        grid_.empty = Mark(L"Searching…");
        grid_.SetRows(0, false);
        sort_ = -1;
        ++run_;
        running_ = true;
        SetLabel(go_, Mark(L"Stop"));
        SetTimer(hwnd_, 1, 150, nullptr);
        live_ = std::make_shared<Live>();
        std::thread([o, live = live_, run = run_, h = hwnd_] {
            auto b = std::make_unique<Batch>(Batch{run, {}});
            ULONGLONG sent = GetTickCount64();
            auto flush = [&] {
                if (b->hits.empty()) return;
                Batch* p = b.release();
                if (!PostMessageW(h, WM_HITS, 0, (LPARAM)p)) delete p;
                b = std::make_unique<Batch>(Batch{run, {}});
                sent = GetTickCount64();
            };
            auto st = Search(o, live->cancel, [&](SearchHit&& x) {
                b->hits.push_back(std::move(x));
                if (b->hits.size() >= 2000 || GetTickCount64() - sent > 100) flush();
            }, [&](const std::wstring& d) {
                { std::lock_guard<std::mutex> l(live->m); live->dir = d; }
                if (GetTickCount64() - sent > 100) flush();
            });
            flush();
            auto* e = new End{run, st};
            if (!PostMessageW(h, WM_FINISHED, 0, (LPARAM)e)) delete e;
        }).detach();
    }

    void Stop() { if (live_) live_->cancel = true; }

    void Sort() {
        if (sort_ < 0) return;
        auto less = [this](const SearchHit& a, const SearchHit& b) {
            int c = sort_ == 1 ? _wcsicmp(a.dir.c_str(), b.dir.c_str())
                  : sort_ == 2 ? (a.e.size < b.e.size ? -1 : a.e.size > b.e.size)
                  : sort_ == 3 ? CompareFileTime(&a.e.mtime, &b.e.mtime) : 0;
            return c ? c < 0 : a.e.key < b.e.key;
        };
        std::sort(hits_.begin(), hits_.end(), [&](auto& a, auto& b) { return desc_ ? less(b, a) : less(a, b); });
        grid_.SetRows((int)hits_.size(), true);
    }

    void Message(UINT m, WPARAM, LPARAM l) override {
        if (m == WM_HITS) {
            std::unique_ptr<Batch> b((Batch*)l);
            if (b->run != run_) return;
            for (auto& h : b->hits) hits_.push_back({std::move(h)});
            grid_.SetRows((int)hits_.size(), true);
        } else if (m == WM_FINISHED) {
            std::unique_ptr<End> e((End*)l);
            if (e->run != run_) return;
            running_ = false;
            KillTimer(hwnd_, 1);
            SetLabel(go_, Mark(L"Search"));
            grid_.empty = Mark(L"Nothing was found.");
            Sort();
            grid_.Redraw();
            std::wstring s = Tr(L"{0} found (of {1})", hits_.size(), e->st.scanned);
            if (live_->cancel) s = Tr(L"Stopped") + (L" — " + s);
            if (e->st.unreadable) s += L"   ·   " + Tr(L"{0} could not be read", e->st.unreadable);
            if (e->st.onlineOnly) s += L"   ·   " + Tr(L"not searched inside {0} online-only {0:file|files}", e->st.onlineOnly);
            found_ = s;
            Status(grid_.AnyMarked() ? Summary() : s);
            if (!hits_.empty() && GetFocus() && GetFocus() == name_) SetFocus(grid_.hwnd());
        } else if (m == WM_TIMER && running_) {
            std::lock_guard<std::mutex> g(live_->m);
            Status(Tr(L"{0} found", hits_.size()) + L"   ·   " + live_->dir);
        }
    }

    std::wstring start_;
    SearchHost host_;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
    std::wstring found_;  // how the last search ended
    HWND l1_, l2_, l3_, name_, folder_, text_, sizeB_, dateB_, go_;
    Check sub_, hidden_;
    int size_ = 0, date_ = 0, sort_ = -1;
    bool desc_ = false, running_ = false, busy_ = false;
    unsigned run_ = 0;
    std::vector<Row> hits_;
    std::shared_ptr<Live> live_;
};

}  // namespace

void OpenSearch(const std::wstring& folder, SearchHost host, const std::wstring& name) {
    if (open_) open_->Folder(folder);
    else new SearchWindow(folder, std::move(host));
    if (!name.empty()) open_->Start(name);
}

}  // namespace ui
