#include <algorithm>
#include <memory>
#include <thread>

#include "core/disk_usage.h"
#include "core/path_util.h"
#include "ui/tool_window.h"
#include "ui/tools.h"

namespace ui {
using namespace core;

namespace {

constexpr UINT WM_MEASURED = WM_APP + 1, WM_FILES = WM_APP + 2;
enum { U_FOLDER = 100, U_DRIVE, U_GO, U_UP, U_SHOW };

struct Measured { unsigned run; Usage u; };
struct Files { unsigned view; std::vector<Entry> v; };

class UsageWindow : public ToolWindow {
public:
    UsageWindow(const std::wstring& folder, std::function<void(const std::wstring&)> reveal) : start_(folder), reveal_(std::move(reveal)) {
        Create(900, 620);
        Go();
    }
    ~UsageWindow() override { if (live_) live_->cancel = true; }

private:
    struct Row { std::wstring name; unsigned long long size, files; FILETIME mtime; int dir; bool unreadable; };  // dir: -1 for a file, -2 for ".."

    std::wstring Title() const override { return Tr(L"Disk usage"); }
    void Relabel() override {
        if (!running_ && !u_.dirs.empty()) Summary();
    }
    void Build() override {
        folder_ = Edit(U_FOLDER, start_);
        drive_ = Button(U_DRIVE, {});
        SetLabel(drive_, Mark(L"Drive"), L"  ▾");
        go_ = Button(U_GO, Mark(L"Calculate"), true);
        up_ = Button(U_UP, Mark(L"Up"));
        show_ = Button(U_SHOW, Mark(L"Show in the panel"));
        where_ = Label(L"");
        grid_.columns = {{Mark(L"Name"), 0, DT_LEFT}, {Mark(L"Share"), 170, DT_LEFT}, {Mark(L"Size"), 90, DT_RIGHT}, {Mark(L"Files"), 80, DT_RIGHT}, {Mark(L"Date modified"), 130, DT_LEFT}};
        grid_.text = [this](int r, int c) -> std::wstring {
            const Row& x = rows_[r];
            if (c == 0) return x.name;
            if (x.dir == -2 || c == 1) return L"";
            if (c == 2) return x.unreadable ? Tr(L"unreadable") : FormatSize(x.size);
            return c == 3 ? (x.dir >= 0 ? std::to_wstring(x.files) : L"") : Date(x.mtime);
        };
        grid_.bar = [this](int r) {
            unsigned long long all = u_.dirs[at_].size;
            return rows_[r].dir == -2 || !all ? -1 : (double)rows_[r].size / (double)all;
        };
        grid_.icon = [this](int r) {
            Entry e;
            e.name = rows_[r].name;
            e.attr = rows_[r].dir == -1 ? 0 : FILE_ATTRIBUTE_DIRECTORY;
            return IconFor(e);
        };
        grid_.onOpen = [this](int r) {
            if (rows_[r].dir >= 0) View(rows_[r].dir);
            else if (rows_[r].dir == -2) Up();
            else reveal_(JoinPath(u_.Path(at_), rows_[r].name));
        };
        grid_.onKey = [this](int, WPARAM k) {
            if (k != VK_BACK) return false;
            Up();
            return true;
        };
        grid_.Create(hwnd_);
    }

    void Layout(int w, int h) override {
        int x = S(14), y = S(12), right = w - S(14);
        int gw = ButtonWidth(go_, 90, {Mark(L"Calculate"), Mark(L"Stop")}), dw = ButtonWidth(drive_, 106), uw = ButtonWidth(up_, 70), sw = ButtonWidth(show_, 120);
        Place(go_, right - gw, y - 1, gw, S(28));
        Place(drive_, right - gw - S(10) - dw, y - 1, dw, S(28));
        Place(folder_, x, y, right - gw - dw - S(20) - x, S(26));
        y += S(36);
        Place(up_, x, y, uw, S(27));
        Place(show_, right - sw, y, sw, S(27));
        Place(where_, x + uw + S(12), y, right - sw - S(24) - x - uw, S(27));
        y += S(36);
        Place(grid_.hwnd(), x, y, right - x, h - y - S(40));
    }

    void Command(int id) override {
        switch (id) {
            case IDCANCEL: running_ ? (void)(live_->cancel = true) : (void)PostMessageW(hwnd_, WM_CLOSE, 0, 0); break;
            case U_GO: running_ ? (void)(live_->cancel = true) : Go(); break;
            case U_UP: Up(); break;
            case U_SHOW: {
                int r = grid_.cursor();
                if (u_.dirs.empty()) break;
                std::wstring d = u_.Path(at_);
                reveal_(r >= 0 && rows_[r].dir != -2 ? JoinPath(d, rows_[r].name) : d);
                break;
            }
            case U_DRIVE: {
                std::vector<std::wstring> v, names;
                DWORD mask = GetLogicalDrives();
                for (int i = 0; i < 26; ++i) {
                    if (!(mask >> i & 1)) continue;
                    std::wstring p = std::wstring(1, (wchar_t)(L'A' + i)) + L":\\";
                    UINT type = GetDriveTypeW(p.c_str());
                    ULARGE_INTEGER free, all;
                    if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE) continue;
                    v.push_back(p);
                    names.push_back(p.substr(0, 2) + (GetDiskFreeSpaceExW(p.c_str(), &free, &all, nullptr)
                                                          ? L"   " + Tr(L"{0} free of {1}", FormatSize(free.QuadPart), FormatSize(all.QuadPart)) : L""));
                }
                int i = PopupUnder(drive_, names, -1);
                if (i < 0) break;
                SetWindowTextW(folder_, v[i].c_str());
                Go();
                break;
            }
        }
    }

    void Go() {
        std::wstring f = NormalizePath(TextOf(folder_), start_);
        DWORD a = GetFileAttributesW(ToApiPath(f).c_str());
        if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY)) return Status(Tr(L"The folder was not found: {0}", f), true);
        if (live_) live_->cancel = true;
        rows_.clear();
        u_ = {};
        at_ = 0;
        ++run_;
        ++view_;
        running_ = true;
        grid_.empty = Mark(L"Calculating…");
        grid_.SetRows(0, false);
        SetLabel(go_, Mark(L"Stop"));
        SetWindowTextW(where_, f.c_str());
        SetTimer(hwnd_, 1, 100, nullptr);
        live_ = std::make_shared<UsageProgress>();
        std::thread([=, live = live_, run = run_, h = hwnd_] {
            auto* m = new Measured{run, MeasureUsage(f, *live)};
            if (!PostMessageW(h, WM_MEASURED, 0, (LPARAM)m)) delete m;
        }).detach();
    }

    void Up() {
        if (u_.dirs.empty() || u_.dirs[at_].parent < 0) return;
        std::wstring from = u_.dirs[at_].name;
        View(u_.dirs[at_].parent);
        for (size_t i = 0; i < rows_.size(); ++i) if (rows_[i].name == from) grid_.Select((int)i);
    }

    void View(int i) {
        at_ = i;
        ++view_;
        rows_.clear();
        if (u_.dirs[i].parent >= 0) rows_.push_back({L"..", 0, 0, {}, -2, false});
        for (int k = u_.dirs[i].child; k >= 0; k = u_.dirs[k].next) {
            auto& d = u_.dirs[k];
            rows_.push_back({d.name, d.size, d.files, d.mtime, k, d.unreadable});
        }
        Sort();
        grid_.empty = Mark(L"This folder is empty.");
        grid_.SetRows((int)rows_.size(), false);
        std::wstring path = u_.Path(i);
        SetWindowTextW(where_, path.c_str());
        EnableWindow(up_, u_.dirs[i].parent >= 0);
        Summary();
        std::thread([path, view = view_, h = hwnd_] {
            auto* f = new Files{view, {}};
            for (auto& e : ListDirectory(path, {true, false}).entries) if (!e.isDir()) f->v.push_back(std::move(e));
            if (!PostMessageW(h, WM_FILES, 0, (LPARAM)f)) delete f;
        }).detach();
    }

    void Sort() {
        std::stable_sort(rows_.begin(), rows_.end(), [](const Row& a, const Row& b) {
            return (a.dir == -2) != (b.dir == -2) ? a.dir == -2 : a.size > b.size;
        });
    }

    void Summary() {
        auto& d = u_.dirs[at_];
        std::wstring s = FormatSize(d.size) + L"   ·   " + Tr(L"{0} {0:file|files}, {1} {1:folder|folders}", d.files, d.dirs);
        if (stopped_) s = std::wstring(Tr(L"Stopped (calculated in part)")) + L"   ·   " + s;
        if (u_.unreadable) s += L"   ·   " + Tr(L"without {0} unreadable {0:folder|folders}", u_.unreadable);
        Status(s);
    }

    void Message(UINT m, WPARAM, LPARAM l) override {
        if (m == WM_MEASURED) {
            std::unique_ptr<Measured> r((Measured*)l);
            if (r->run != run_) return;
            running_ = false;
            stopped_ = live_->cancel;
            KillTimer(hwnd_, 1);
            SetLabel(go_, Mark(L"Calculate"));
            u_ = std::move(r->u);
            View(0);
            SetFocus(grid_.hwnd());
        } else if (m == WM_FILES) {
            std::unique_ptr<Files> f((Files*)l);
            if (f->view != view_) return;
            int r = grid_.cursor();
            std::wstring name = r > 0 ? rows_[r].name : L"";
            for (auto& e : f->v) rows_.push_back({e.name, e.size, 1, e.mtime, -1, false});
            Sort();
            grid_.SetRows((int)rows_.size(), true);
            if (!name.empty()) for (size_t i = 0; i < rows_.size(); ++i) if (rows_[i].name == name) { grid_.Select((int)i); break; }
        } else if (m == WM_TIMER && running_) {
            std::lock_guard<std::mutex> g(live_->m);
            Status(FormatSize(live_->bytes) + L"   ·   " + Tr(L"{0} {0:file|files}", live_->files.load()) + L"   ·   " + live_->dir);
        }
    }

    std::wstring start_;
    std::function<void(const std::wstring&)> reveal_;
    HWND folder_, drive_, go_, up_, show_, where_;
    bool running_ = false, stopped_ = false;
    unsigned run_ = 0, view_ = 0;
    std::shared_ptr<UsageProgress> live_;
    Usage u_;
    int at_ = 0;
    std::vector<Row> rows_;
};

}  // namespace

void OpenUsage(const std::wstring& folder, std::function<void(const std::wstring&)> reveal) { new UsageWindow(folder, std::move(reveal)); }

}  // namespace ui
