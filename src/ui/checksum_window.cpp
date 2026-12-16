#include <windows.h>
#include <commdlg.h>

#include <algorithm>
#include <memory>
#include <mutex>
#include <thread>

#include "core/checksum.h"
#include "core/file_ops.h"
#include "core/path_util.h"
#include "ui/shell.h"
#include "ui/tool_window.h"
#include "ui/tools.h"

namespace ui {
using namespace core;

namespace {

constexpr UINT WM_HASHED = WM_APP + 1;
enum { H_KIND = 100, H_WANT, H_GO, H_COPY, H_SAVE };

struct Row {
    std::wstring path, name;
    unsigned long long size = 0;
    HashKind kind = HashKind::Sha256;
    std::wstring sum, want;  // want: from a list
    DWORD err = 0;
    bool done = false, marked = false;
};
// Filled by the worker, emptied by the window's timer.
struct Live {
    std::atomic<bool> cancel{false};
    std::atomic<unsigned long long> bytes{0}, total{0};
    std::mutex m;
    std::vector<Row> found;                      // all rows, once
    std::vector<std::pair<size_t, Row>> ready;   // sum and err of one row each
    std::wstring problem;
    int unreadable = 0;
};

class ChecksumWindow : public ToolWindow {
public:
    ChecksumWindow(std::vector<std::wstring> paths, ChecksumHost host) : paths_(std::move(paths)), host_(std::move(host)) {
        list_ = paths_.size() == 1 && IsChecksumList(paths_[0]);
        Create((list_ ? L"체크섬 확인: " + LeafName(paths_[0]) : std::wstring(L"체크섬")) + L" - HDir", 1000, 520);
        if (list_) SetFocus(grid_.hwnd());
        Go();
    }
    ~ChecksumWindow() override { if (live_) live_->cancel = true; }

private:
    void Build() override {
        kindB_ = Button(H_KIND, KindText());
        wantL_ = Label(L"비교할 값");
        want_ = Edit(H_WANT, L"", L"웹 페이지 등에서 복사한 체크섬을 붙여 넣으면 같은지 알려 줍니다");
        go_ = Button(H_GO, L"다시 계산", true);
        copy_ = Button(H_COPY, L"값 복사");
        save_ = Button(H_SAVE, L"파일로 저장…");
        if (list_) for (HWND h : {kindB_, wantL_, want_, save_}) ShowWindow(h, SW_HIDE);
        grid_.columns = {{L"이름", 0, DT_LEFT}, {L"크기", 80, DT_RIGHT}, {L"체크섬", 480, DT_LEFT}, {L"결과", 110, DT_LEFT}};
        grid_.text = [this](int r, int c) -> std::wstring {
            const Row& x = rows_[r];
            switch (c) {
                case 0: return x.name;
                case 1: return x.size || !x.want.size() ? FormatSize(x.size) : L"";
                case 2: return x.sum;
            }
            return Verdict(x);
        };
        grid_.color = [this](int r, int c) {
            const Row& x = rows_[r];
            if (c == 3) return Failed(x) ? (g.th.dark ? RGB(255, 153, 164) : RGB(196, 43, 28)) : Good(x) ? (g.th.dark ? RGB(110, 210, 140) : RGB(16, 124, 16)) : g.th.dim;
            return c == 1 ? g.th.dim : x.marked ? g.th.accent : g.th.text;
        };
        grid_.icon = [this](int r) { Entry e; e.name = LeafName(rows_[r].name); return IconFor(e); };
        grid_.marked = [this](int r) { return rows_[r].marked; };
        grid_.mark = [this](int r, bool on) { rows_[r].marked = on; };
        grid_.onOpen = [this](int r) { if (!rows_[r].path.empty()) host_.reveal(rows_[r].path); };
        grid_.onKey = [this](int, WPARAM k) {
            if (k != 'C' || GetKeyState(VK_CONTROL) >= 0) return false;
            Copy();
            return true;
        };
        grid_.onMenu = [this](POINT p) {
            HMENU m = CreatePopupMenu();
            AppendMenuW(m, MF_STRING, 1, L"값 복사\tCtrl+C");
            AppendMenuW(m, MF_STRING, 2, L"해당 폴더로 이동\tEnter");
            int id = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, hwnd_, nullptr);
            DestroyMenu(m);
            int r = grid_.cursor();
            if (id == 1) Copy();
            if (id == 2 && r >= 0) grid_.onOpen(r);
        };
        grid_.Create(hwnd_);
    }

    void Layout(int w, int h) override {
        int x = S(14), y = S(12), right = w - S(14), b = right;
        for (auto [k, bw] : {std::pair{go_, 90}, {save_, 104}, {copy_, 80}}) {
            if (k == save_ && list_) continue;
            Place(k, b - S(bw), y - 1, S(bw), S(28));
            b -= S(bw + 6);
        }
        if (!list_) {
            Place(kindB_, x, y - 1, S(110), S(28));
            Place(wantL_, x + S(124), y, S(62), S(26));
            Place(want_, x + S(188), y, b - S(8) - x - S(188), S(26));
        }
        y += S(38);
        Place(grid_.hwnd(), x, y, right - x, h - y - S(40));
    }

    void Command(int id) override {
        switch (id) {
            case IDCANCEL: running_ ? (void)(live_->cancel = true) : (void)PostMessageW(hwnd_, WM_CLOSE, 0, 0); break;
            case H_GO: running_ ? (void)(live_->cancel = true) : Go(); break;
            case H_COPY: Copy(); break;
            case H_SAVE: Save(); break;
            case H_KIND: {
                std::vector<std::wstring> v;
                for (int i = 0; i < kHashKinds; ++i) v.push_back(HashName((HashKind)i));
                int i = PopupUnder(kindB_, v, (int)kind_);
                if (i < 0 || i == (int)kind_) break;
                SetKind((HashKind)i);
                Go();
                break;
            }
        }
    }

    void Edited(int id) override {
        if (id != H_WANT) return;
        HashKind k = kind_;
        std::wstring s = TextOf(want_);
        target_ = FindChecksum(s, k);
        odd_ = target_.empty() && s.find_first_not_of(L" \t") != std::wstring::npos;
        if (!target_.empty() && k != kind_) {  // the length tells which one it is
            SetKind(k);
            return Go();
        }
        grid_.Redraw();
        Summary();
    }

    std::wstring KindText() const { return std::wstring(HashName(kind_)) + L"  ▾"; }
    void SetKind(HashKind k) {
        kind_ = k;
        SetWindowTextW(kindB_, KindText().c_str());
    }

    bool Good(const Row& x) const { return !x.sum.empty() && x.sum == (list_ ? x.want : target_); }
    bool Failed(const Row& x) const {
        if (!x.done) return false;
        return x.err || x.sum.empty() || (list_ ? !Good(x) : !target_.empty() && !Good(x) && rows_.size() == 1);
    }
    std::wstring Verdict(const Row& x) const {
        if (!x.done) return running_ ? L"…" : L"";
        if (list_ && x.path.empty()) return L"확인 안 함";
        if (x.err == ERROR_FILE_NOT_FOUND || x.err == ERROR_PATH_NOT_FOUND) return L"파일 없음";
        if (x.err) return L"읽을 수 없음";
        if (Good(x)) return L"일치";
        return list_ || !target_.empty() ? L"불일치" : L"";
    }

    void Go() {
        if (live_) live_->cancel = true;
        rows_.clear();
        ready_ = 0;
        running_ = true;
        grid_.empty = L"파일 목록을 만드는 중…";
        grid_.SetRows(0, false);
        SetWindowTextW(go_, L"중지");
        SetTimer(hwnd_, 1, 100, nullptr);
        live_ = std::make_shared<Live>();
        std::thread([live = live_, paths = paths_, list = list_, kind = kind_, run = ++run_, h = hwnd_] {
            std::vector<Row> v;
            if (list) {
                std::vector<ListedFile> l;
                DWORD e = ReadChecksumList(paths[0], l);
                if (e) {
                    std::lock_guard<std::mutex> g(live->m);
                    live->problem = e == ERROR_INVALID_DATA ? L"이 파일에서 체크섬 목록을 찾지 못했습니다." : ErrorText(e);
                }
                for (auto& f : l) {
                    Row r;
                    r.path = f.path;
                    r.name = f.name;
                    r.kind = f.kind;
                    r.want = f.sum;
                    if (!f.path.empty()) r.size = Stat(f.path).size;
                    v.push_back(std::move(r));
                }
            } else {
                int bad = 0;
                const std::wstring base = ParentPath(paths[0]), cut = base.back() == L'\\' ? base : base + L"\\";
                for (auto& f : FilesBelow(paths, live->cancel, bad)) {
                    Row r;
                    r.path = f.path;
                    r.name = f.path.size() > cut.size() && SamePath(f.path.substr(0, cut.size()), cut) ? f.path.substr(cut.size()) : f.path;
                    r.size = f.size;
                    r.kind = kind;
                    v.push_back(std::move(r));
                }
                live->unreadable = bad;
            }
            for (auto& r : v) live->total += r.size;
            {
                std::lock_guard<std::mutex> g(live->m);
                live->found = v;
            }
            for (size_t i = 0; i < v.size() && !live->cancel; ++i) {
                Row r;
                if (v[i].path.empty()) r.err = ERROR_BAD_NETPATH;
                else r.err = HashFile(v[i].path, v[i].kind, r.sum, live->cancel, live->bytes);
                if (r.err == ERROR_CANCELLED) break;
                std::lock_guard<std::mutex> g(live->m);
                live->ready.push_back({i, std::move(r)});
            }
            PostMessageW(h, WM_HASHED, run, 0);
        }).detach();
    }

    void Take() {
        std::lock_guard<std::mutex> g(live_->m);
        if (!live_->found.empty()) {
            rows_ = std::move(live_->found);
            live_->found.clear();
            grid_.SetRows((int)rows_.size(), false);
        }
        for (auto& [i, r] : live_->ready) {
            rows_[i].sum = r.sum;
            rows_[i].err = r.err;
            rows_[i].done = true;
            ++ready_;
        }
        if (!live_->ready.empty()) grid_.Redraw();
        live_->ready.clear();
    }

    void Message(UINT m, WPARAM w, LPARAM) override {
        if (m == WM_TIMER && running_) {
            Take();
            Status(L"계산하는 중…   " + std::to_wstring(ready_) + L" / " + std::to_wstring(rows_.size()) + L"개   ·   " + FormatSize(live_->bytes) + L" / " +
                   FormatSize(live_->total));
        } else if (m == WM_HASHED && w == run_) {
            Take();
            running_ = false;
            KillTimer(hwnd_, 1);
            SetWindowTextW(go_, L"다시 계산");
            if (list_) {  // what is wrong comes first
                std::stable_sort(rows_.begin(), rows_.end(), [&](const Row& a, const Row& b) { return Failed(a) > Failed(b); });
                grid_.SetRows((int)rows_.size(), false);
            }
            grid_.empty = live_->problem.empty() ? L"파일이 없습니다." : live_->problem;
            grid_.Redraw();
            Summary();
        }
    }

    void Summary() {
        if (running_) return;
        int good = 0, gone = 0, bad = 0, unread = 0, left = 0, skipped = 0;
        unsigned long long size = 0;
        for (auto& x : rows_) {
            size += x.size;
            if (!x.done) ++left;
            else if (x.path.empty()) ++skipped;
            else if (x.err == ERROR_FILE_NOT_FOUND || x.err == ERROR_PATH_NOT_FOUND) ++gone;
            else if (x.err) ++unread;
            else if (Good(x)) ++good;
            else ++bad;
        }
        auto n = [](int v) { return std::to_wstring(v) + L"개"; };
        EnableWindow(copy_, (int)rows_.size() > left + gone + unread + skipped);
        EnableWindow(save_, !list_ && (int)rows_.size() > left + gone + unread);
        if (!live_->problem.empty()) return Status(live_->problem, true);
        std::wstring s;
        bool problem = false;
        if (list_) {
            problem = bad || gone || unread || skipped;
            s = !problem && !left ? L"모두 일치합니다: " + n(good) : L"일치 " + n(good);
            if (bad) s += L", 불일치 " + n(bad);
            if (gone) s += L", 파일 없음 " + n(gone);
            if (skipped) s += L", 네트워크 주소라서 확인 안 함 " + n(skipped);
        } else if (odd_) {
            return Status(L"붙여 넣은 글에서 체크섬을 찾지 못했습니다. 전체 값을 복사했는지 확인하세요.", true);
        } else if (!target_.empty() && !left) {
            problem = !good;
            s = good ? L"일치합니다." : rows_.size() == 1 ? L"일치하지 않습니다. 파일이 손상되었거나 다른 파일입니다." : L"일치하는 파일이 없습니다.";
            if (good && rows_.size() > 1) s = L"일치하는 파일: " + n(good);
        } else {
            s = L"파일 " + n((int)rows_.size()) + L", " + FormatSize(size);
            if (gone) s += L"   ·   파일 없음 " + n(gone);
        }
        if (unread) s += L"   ·   읽을 수 없는 파일 " + n(unread);
        if (live_->unreadable) s += L"   ·   읽을 수 없는 폴더 " + n(live_->unreadable) + L"는 빠짐";
        if (left) s = L"중지됨(" + n(left) + L"는 계산하지 않음)   ·   " + s;
        Status(s, problem || unread || live_->unreadable);
    }

    void Copy() {
        std::vector<const Row*> v;
        for (int r : grid_.Selected()) if (!rows_[r].sum.empty()) v.push_back(&rows_[r]);
        if (v.empty()) return;
        std::wstring s;
        if (v.size() == 1) s = v[0]->sum;
        else for (auto* r : v) s += r->sum + L" *" + r->name + L"\r\n";
        if (CopyText(hwnd_, s)) Status(v.size() == 1 ? L"값을 복사했습니다." : std::to_wstring(v.size()) + L"개의 값을 복사했습니다.");
    }

    void Save() {
        std::vector<std::pair<std::wstring, std::wstring>> v;
        for (auto& r : rows_) if (!r.sum.empty()) v.push_back({r.path, r.sum});
        if (running_ || v.empty()) return;
        std::wstring dir = ParentPath(paths_[0]), ext = HashFileExt(kind_), file = (paths_.size() == 1 ? LeafName(paths_[0]) : L"checksums") + ext;
        std::wstring filter = std::wstring(HashName(kind_)) + L" (*" + ext + L")" + L'\0' + L"*" + ext + L'\0' + L'\0';
        file.resize(32768);
        OPENFILENAMEW o{};
        o.lStructSize = sizeof o;
        o.hwndOwner = hwnd_;
        o.lpstrFilter = filter.c_str();
        o.lpstrFile = file.data();
        o.nMaxFile = (DWORD)file.size();
        o.lpstrInitialDir = dir.c_str();
        o.lpstrDefExt = ext.c_str() + 1;
        o.lpstrTitle = L"체크섬 저장";
        o.Flags = OFN_OVERWRITEPROMPT | OFN_HIDEREADONLY | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (!GetSaveFileNameW(&o)) return;
        std::wstring to = file.c_str();
        for (auto& f : v) if (SamePath(f.first, to)) return Status(L"체크섬을 계산한 파일 위에는 저장할 수 없습니다.", true);
        DWORD e = WriteChecksumList(to, kind_, v);
        Status(e ? L"저장하지 못했습니다: " + ErrorText(e) : L"저장했습니다: " + to, e != 0);
        if (!e) host_.saved();
    }

    std::vector<std::wstring> paths_;
    ChecksumHost host_;
    HWND kindB_, wantL_, want_, go_, copy_, save_;
    HashKind kind_ = HashKind::Sha256;
    std::wstring target_;
    bool list_ = false, running_ = false, odd_ = false;
    unsigned run_ = 0;
    size_t ready_ = 0;
    std::vector<Row> rows_;
    std::shared_ptr<Live> live_;
};

}  // namespace

void OpenChecksums(std::vector<std::wstring> paths, ChecksumHost host) { new ChecksumWindow(std::move(paths), std::move(host)); }

}  // namespace ui
