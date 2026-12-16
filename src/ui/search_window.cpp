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

struct Batch { unsigned run; std::vector<SearchHit> hits; };
struct End { unsigned run; SearchStats st; };
struct Live {
    std::atomic<bool> cancel{false};
    std::mutex m;
    std::wstring dir;
};

const std::vector<std::wstring> kSizes{L"크기 제한 없음", L"1 MB 이상", L"10 MB 이상", L"100 MB 이상", L"1 GB 이상", L"10 KB 이하", L"빈 파일"};
const std::vector<std::wstring> kDates{L"날짜 제한 없음", L"최근 1일", L"최근 7일", L"최근 30일", L"최근 1년"};

class SearchWindow;
SearchWindow* open_ = nullptr;

class SearchWindow : public ToolWindow {
public:
    SearchWindow(const std::wstring& folder, std::function<void(const std::wstring&)> reveal)
        : start_(folder), reveal_(std::move(reveal)) {
        open_ = this;
        Create(L"파일 검색 - HDir", 900, 600);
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
    void Build() override {
        l1_ = Label(L"이름");
        name_ = Edit(S_NAME, L"", L"이름 일부, *.txt, 초성(ㅎㄱ). 비우면 모든 파일");
        l2_ = Label(L"위치");
        folder_ = Edit(S_FOLDER, start_);
        l3_ = Label(L"내용");
        text_ = Edit(S_TEXT, L"", L"파일 안에 있는 글자, HWP 문서 포함 (선택)");
        sub_ = AddCheck(S_SUB, L"하위 폴더 포함", true);
        hidden_ = AddCheck(S_HIDDEN, L"숨김 파일 포함", g.showHidden);
        sizeB_ = Button(S_SIZE, kSizes[0] + L"  ▾");
        dateB_ = Button(S_DATE, kDates[0] + L"  ▾");
        go_ = Button(S_GO, L"검색", true);
        grid_.columns = {{L"이름", 0, DT_LEFT}, {L"폴더", 0, DT_LEFT}, {L"크기", 80, DT_RIGHT}, {L"수정한 날짜", 130, DT_LEFT}};
        grid_.text = [this](int r, int c) -> std::wstring {
            const SearchHit& h = hits_[r];
            return c == 0 ? h.e.name : c == 1 ? h.dir : c == 2 ? (h.e.isDir() ? L"" : FormatSize(h.e.size)) : Date(h.e.mtime);
        };
        grid_.icon = [this](int r) { return IconFor(hits_[r].e); };
        grid_.onOpen = [this](int r) { reveal_(JoinPath(hits_[r].dir, hits_[r].e.name)); };
        grid_.onHead = [this](int c) {
            desc_ = sort_ == c ? !desc_ : c >= 2;
            sort_ = c;
            Sort();
        };
        grid_.onKey = [this](int r, WPARAM k) {
            if (k != VK_F3 || hits_[r].e.isDir()) return false;
            std::vector<std::wstring> files;
            size_t at = 0;
            for (size_t i = 0; i < hits_.size(); ++i) {
                if (hits_[i].e.isDir()) continue;
                if ((int)i == r) at = files.size();
                files.push_back(JoinPath(hits_[i].dir, hits_[i].e.name));
            }
            OpenViewer(std::move(files), at);
            return true;
        };
        grid_.Create(hwnd_);
        Status(L"Enter: 검색   ·   결과에서 Enter: 해당 폴더로 이동, F3: 보기");
    }

    void Layout(int w, int h) override {
        int x = S(14), y = S(12), lab = S(40), row = S(34), right = w - S(14), bw = S(90);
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
        Place(sizeB_, cx + S(6), y, S(130), S(27));
        Place(dateB_, cx + S(142), y, S(130), S(27));
        y += row + S(4);
        Place(grid_.hwnd(), x, y, right - x, h - y - S(40));
    }

    void Command(int id) override {
        switch (id) {
            case IDCANCEL: running_ ? Stop() : (void)PostMessageW(hwnd_, WM_CLOSE, 0, 0); break;
            case S_GO: running_ ? Stop() : Go(); break;
            case S_SIZE: {
                int i = PopupUnder(sizeB_, kSizes, size_);
                if (i >= 0) { size_ = i; SetWindowTextW(sizeB_, (kSizes[i] + L"  ▾").c_str()); }
                break;
            }
            case S_DATE: {
                int i = PopupUnder(dateB_, kDates, date_);
                if (i >= 0) { date_ = i; SetWindowTextW(dateB_, (kDates[i] + L"  ▾").c_str()); }
                break;
            }
        }
    }

    void Go() {
        SearchOptions o;
        o.folder = NormalizePath(TextOf(folder_), start_);
        DWORD a = GetFileAttributesW(ToApiPath(o.folder).c_str());
        if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY)) return Status(L"폴더를 찾을 수 없습니다: " + o.folder, true);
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
        grid_.empty = L"검색하는 중…";
        grid_.SetRows(0, false);
        sort_ = -1;
        ++run_;
        running_ = true;
        SetWindowTextW(go_, L"중지");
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
            hits_.insert(hits_.end(), std::make_move_iterator(b->hits.begin()), std::make_move_iterator(b->hits.end()));
            grid_.SetRows((int)hits_.size(), true);
        } else if (m == WM_FINISHED) {
            std::unique_ptr<End> e((End*)l);
            if (e->run != run_) return;
            running_ = false;
            KillTimer(hwnd_, 1);
            SetWindowTextW(go_, L"검색");
            grid_.empty = L"찾은 항목이 없습니다.";
            Sort();
            grid_.Redraw();
            std::wstring s = std::to_wstring(hits_.size()) + L"개 찾음 (" + std::to_wstring(e->st.scanned) + L"개 중)";
            if (live_->cancel) s = L"중지됨 — " + s;
            if (e->st.unreadable) s += L"   ·   읽을 수 없음 " + std::to_wstring(e->st.unreadable) + L"개";
            if (e->st.onlineOnly) s += L"   ·   온라인 전용 파일 " + std::to_wstring(e->st.onlineOnly) + L"개는 내용을 찾지 않음";
            Status(s);
            if (!hits_.empty() && GetFocus() && GetFocus() == name_) SetFocus(grid_.hwnd());
        } else if (m == WM_TIMER && running_) {
            std::lock_guard<std::mutex> g(live_->m);
            Status(std::to_wstring(hits_.size()) + L"개 찾음   ·   " + live_->dir);
        }
    }

    std::wstring start_;
    std::function<void(const std::wstring&)> reveal_;
    HWND l1_, l2_, l3_, name_, folder_, text_, sizeB_, dateB_, go_;
    Check sub_, hidden_;
    int size_ = 0, date_ = 0, sort_ = -1;
    bool desc_ = false, running_ = false;
    unsigned run_ = 0;
    std::vector<SearchHit> hits_;
    std::shared_ptr<Live> live_;
};

}  // namespace

void OpenSearch(const std::wstring& folder, std::function<void(const std::wstring&)> reveal, const std::wstring& name) {
    if (open_) open_->Folder(folder);
    else new SearchWindow(folder, std::move(reveal));
    if (!name.empty()) open_->Start(name);
}

}  // namespace ui
