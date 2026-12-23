#include <algorithm>
#include <iterator>
#include <map>
#include <memory>
#include <set>

#include "core/path_util.h"
#include "core/pc_index.h"
#include "ui/shell.h"
#include "ui/tool_window.h"
#include "ui/tools.h"
#include "ui/viewer.h"
#include "ui/widgets.h"

namespace ui {
using namespace core;

namespace {

constexpr UINT WM_TOLD = WM_APP + 1;  // wParam: there is another result
enum { P_NAME = 100, P_KIND, P_KIND_LAST = P_KIND + 4, P_DRIVE, P_AGAIN };  // the kinds in the order of FileKind
constexpr UINT_PTR kFreshTimer = 1, kNoteTimer = 2, kTakeTimer = 3;
constexpr const wchar_t* kDrop = L"  ▾";
constexpr Msg kKinds[] = {Mark(L"All"), Mark(L"Folders"), Mark(L"Documents"), Mark(L"Pictures"), Mark(L"Videos")};

// Lives until the program ends, which happens without waiting for its threads.
PcIndex& Index(const std::wstring& folder = L"") {
    static PcIndex& index = *new PcIndex(folder);
    return index;
}

TrArg Grouped(unsigned long long n) {  // 1,234,567, and still a number for the word forms
    static const std::wstring mark = [] {
        wchar_t b[8] = L"";
        GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_STHOUSAND, b, 8);
        return std::wstring(b);
    }();
    std::wstring s = std::to_wstring(n);
    for (size_t i = s.size(); i > 3;) s.insert(i -= 3, mark);
    TrArg a(s);
    a.n = n;
    return a;
}

class PcSearchWindow;
PcSearchWindow* open_ = nullptr;

class PcSearchWindow : public ToolWindow {
public:
    explicit PcSearchWindow(SearchHost host) : host_(std::move(host)) {
        open_ = this;
        Create(1040, 640);
    }
    ~PcSearchWindow() override {
        Index().Close();
        open_ = nullptr;
    }
    void Again() {
        Front();
        SetFocus(name_);
        SendMessageW(name_, EM_SETSEL, 0, -1);
    }

private:
    std::wstring Title() const override { return Tr(L"Find on this PC"); }
    const ShortcutSheet* Shortcuts() const override { return &PcSearchShortcuts(); }
    void Relabel() override { Tell(); }

    void Build() override {
        name_ = Edit(P_NAME, L"", Mark(L"Part of the name, or *.txt"));
        SetWindowSubclass(name_, EditProc, 1, (DWORD_PTR)this);
        for (int i = 0; i < (int)std::size(kKinds); ++i) {
            kinds_[i] = Button(P_KIND + i, kKinds[i]);
            // Stays down while it is chosen. BM_SETSTYLE would leave out BS_PUSHLIKE.
            SetWindowLongPtrW(kinds_[i], GWL_STYLE, GetWindowLongPtrW(kinds_[i], GWL_STYLE) | BS_CHECKBOX | BS_PUSHLIKE);
        }
        SendMessageW(kinds_[0], BM_SETCHECK, BST_CHECKED, 0);
        driveB_ = Button(P_DRIVE, {});
        SetLabel(driveB_, Mark(L"All drives"), kDrop);
        again_ = Button(P_AGAIN, Mark(L"Refresh"));
        grid_.columns = {{Mark(L"Name"), 0, DT_LEFT}, {Mark(L"Folder"), 0, DT_LEFT}, {Mark(L"Size"), 80, DT_RIGHT}, {Mark(L"Date modified"), 130, DT_LEFT}, {Mark(L"Date created"), 130, DT_LEFT, false, !g.pcCreated, true}};  // in the order of PcSort
        grid_.sizable = true;
        grid_.widths = g.pcWidths;
        grid_.onWidths = [this] {
            g.pcWidths = grid_.widths;
            g.pcWidths.resize(grid_.columns.size());
            g.pcCreated = !grid_.columns[(int)PcSort::Created].off;
            if (g.pcCreated || sort_ != (int)PcSort::Created) return;
            sort_ = (int)PcSort::Name;  // not by something that is not to be seen
            desc_ = false;
            Ask();
        };
        grid_.text = [this](int r, int c) -> std::wstring {
            Look(r);
            return c == 1 ? dir_ : CellText(row_, c);
        };
        grid_.icon = [this](int r) { Look(r); return IconFor(row_); };
        grid_.onOpen = [this](int r) { host_.reveal(result_->Path(r)); };
        grid_.drag = true;
        grid_.marked = [this](int r) { return marked_[r] != 0; };
        grid_.mark = [this](int r, bool on) { marked_[r] = on; };
        grid_.onMarks = [this] { if (!busy_) note_.clear(); Tell(); };
        grid_.onMenu = [this](POINT p) { Menu(p); };
        grid_.onHead = [this](int c) {
            desc_ = sort_ == c ? !desc_ : c >= 2;
            sort_ = c;
            Ask();
        };
        grid_.onKey = [this](int r, WPARAM k) {
            bool shift = GetKeyState(VK_SHIFT) < 0;
            switch (k) {
                case VK_UP: if (r || shift) return false; SetFocus(name_); return true;
                case VK_F3: View(r); return true;
                case 'C':
                    if (GetKeyState(VK_CONTROL) >= 0 || shift || GetKeyState(VK_MENU) < 0) return false;
                    CopyChosen(Chosen());
                    return true;
                case VK_F6: Run(shift ? FoundAction::Move : FoundAction::Copy); return true;
                case VK_F8:
                case VK_DELETE: Run(shift ? FoundAction::Erase : FoundAction::Recycle); return true;
            }
            return false;
        };
        grid_.Create(hwnd_);
        Follow();
        Ask();  // everything, until something is typed
        Tell();
    }

    void Follow() {
        Index().Open(g.pcNetwork, [h = hwnd_](bool result) { PostMessageW(h, WM_TOLD, result, 0); });
    }

    void Layout(int w, int h) override {
        int x = S(14), y = S(12), right = w - S(14);
        Place(name_, x, y, right - x, S(28));
        y += S(38);
        int at = x;
        for (HWND k : kinds_) {
            int bw = ButtonWidth(k, 56);
            Place(k, at, y, bw, S(27));
            at += bw + S(6);
        }
        int aw = ButtonWidth(again_, 80), dw = ButtonWidth(driveB_, 110, {Mark(L"All drives")}, kDrop);
        if (at + dw + S(6) + aw > right) y += S(33);  // a line of their own
        Place(again_, right - aw, y, aw, S(27));
        Place(driveB_, right - aw - S(6) - dw, y, dw, S(27));
        y += S(38);
        Place(grid_.hwnd(), x, y, right - x, h - y - S(40));
    }

    void Command(int id) override {
        if (id >= P_KIND && id <= P_KIND_LAST) {
            for (int i = 0; i < (int)std::size(kKinds); ++i) SendMessageW(kinds_[i], BM_SETCHECK, P_KIND + i == id ? BST_CHECKED : BST_UNCHECKED, 0);
            kind_ = (FileKind)(id - P_KIND);
            Ask();
            return;
        }
        switch (id) {
            case IDCANCEL:
                if (GetFocus() == grid_.hwnd() && grid_.AnyMarked()) { grid_.MarkRange(0, -1); break; }
                PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                break;
            case P_DRIVE: ChooseDrive(); break;
            case P_AGAIN: Index().Again(); break;
        }
    }
    bool FunctionKey(WPARAM key) override {
        if (key != VK_F5) return false;
        Index().Again();
        return true;
    }
    void Edited(int id) override { if (id == P_NAME) Ask(); }

    static LRESULT CALLBACK EditProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR d) {
        auto* self = (PcSearchWindow*)d;
        if (m == WM_KEYDOWN && (w == VK_DOWN || w == VK_NEXT) && self->grid_.cursor() >= 0) {
            SetFocus(self->grid_.hwnd());
            return 0;
        }
        if (m == WM_NCDESTROY) RemoveWindowSubclass(h, EditProc, 1);
        return DefSubclassProc(h, m, w, l);
    }

    void ChooseDrive() {
        // Only the letters, as asking a drive for its name can take long.
        static std::map<wchar_t, std::wstring> names;  // SetLabel keeps the pointer
        std::vector<wchar_t> letters;
        HMENU m = CreatePopupMenu();
        AppendMenuW(m, MF_STRING | (drive_.empty() ? MF_CHECKED : 0), 1, Tr(L"All drives"));
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        for (DWORD i = 0, mask = GetLogicalDrives(); i < 26; ++i) {
            wchar_t root[] = {(wchar_t)(L'A' + i), L':', L'\\', 0};
            UINT type = mask >> i & 1 ? GetDriveTypeW(root) : DRIVE_NO_ROOT_DIR;
            if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE && !(type == DRIVE_REMOTE && g.pcNetwork)) continue;
            letters.push_back(root[0]);
            names.emplace(root[0], std::wstring(root, 2));
            AppendMenuW(m, MF_STRING | (drive_ == root ? MF_CHECKED : 0), 10 + i, names[root[0]].c_str());
        }
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING | (g.pcNetwork ? MF_CHECKED : 0), 2, Tr(L"Include network drives"));
        RECT r;
        GetClientRect(driveB_, &r);
        int id = ButtonMenu(m, hwnd_, driveB_, r);
        DestroyMenu(m);
        if (id == 1) {
            drive_.clear();
            SetLabel(driveB_, Mark(L"All drives"), kDrop);
        } else if (id == 2) {
            g.pcNetwork = !g.pcNetwork;
            if (!g.pcNetwork && !drive_.empty() && GetDriveTypeW(drive_.c_str()) == DRIVE_REMOTE) {
                drive_.clear();
                SetLabel(driveB_, Mark(L"All drives"), kDrop);
            }
            Follow();
        } else if (id >= 10) {
            wchar_t letter = (wchar_t)(L'A' + id - 10);
            drive_ = std::wstring(1, letter) + L":\\";
            SetLabel(driveB_, names[letter].c_str(), kDrop);
        } else return;
        Ask();
    }

    // ---- What was found ----

    void Ask() {
        PcQuery q;
        q.name = TextOf(name_);
        q.kind = kind_;
        q.drive = drive_;
        q.sort = (PcSort)sort_;
        q.desc = desc_;
        run_ = Index().Ask(q);
    }
    bool Old() const { return result_->run != run_; }  // the rows are still those of the question before

    static std::wstring CellText(const Entry& e, int c) {
        return c == 0 ? e.name : c == 2 ? (e.isDir() ? L"" : FormatSize(e.size)) : Date(c == 3 ? e.mtime : e.ctime);
    }

    void Look(int r) {
        if (seen_ != r) {
            seen_ = r;
            row_ = result_->Get(r);
            dir_ = result_->Dir(r);
        }
        if (fresh_[r] || row_.isDir()) return;
        fresh_[r] = 1;  // what is on the screen is compared with the disk, as only names are followed
        look_.push_back((uint32_t)r);
        if (look_.size() == 1) SetTimer(hwnd_, kFreshTimer, 120, nullptr);
    }

    void Take() {
        if (grid_.dragging()) { SetTimer(hwnd_, kTakeTimer, 200, nullptr); return; }  // the rows stay under the pointer
        auto now = Index().Result();
        if (now->run != run_ || now == result_) return;
        bool same = result_->run == now->run;  // the same question, after a change on the disk
        std::vector<char> marks(now->hits.size());
        int cursor = -1, anchor = -1;
        if (same) {
            // The rows that are marked, and the one at the cursor, wherever they are now.
            std::set<std::pair<const FileIndex*, uint32_t>> ids;
            PathSet paths;
            for (size_t i = 0; i < marked_.size(); ++i) {
                if (!marked_[i]) continue;
                ids.insert({result_->drives[result_->hits[i].drive].get(), result_->hits[i].id});
                paths.Add(result_->Path(i));
            }
            const int at = grid_.cursor();
            const FileIndex* drive = at < 0 ? nullptr : result_->drives[result_->hits[at].drive].get();
            const uint32_t id = at < 0 ? 0 : result_->hits[at].id;
            const std::wstring path = at < 0 ? L"" : result_->Path(at);
            const int from = grid_.anchor();
            const FileIndex* fromDrive = from < 0 ? nullptr : result_->drives[result_->hits[from].drive].get();
            const uint32_t fromId = from < 0 ? 0 : result_->hits[from].id;
            const std::wstring fromPath = from < 0 ? L"" : result_->Path(from);
            std::vector<char> known;  // whether the list of this drive is still the same one
            for (auto& d : now->drives) known.push_back(std::find(result_->drives.begin(), result_->drives.end(), d) != result_->drives.end());
            for (size_t i = 0; i < now->hits.size(); ++i) {
                auto& h = now->hits[i];
                const FileIndex* d = now->drives[h.drive].get();
                if (known[h.drive]) {
                    marks[i] = !ids.empty() && ids.count({d, h.id});
                    if (d == drive && h.id == id) cursor = (int)i;
                    if (d == fromDrive && h.id == fromId) anchor = (int)i;
                } else if (!ids.empty() || cursor < 0 || anchor < 0) {
                    std::wstring p = now->Path(i);
                    marks[i] = !ids.empty() && paths.Has(p);
                    if (cursor < 0 && p == path) cursor = (int)i;
                    if (anchor < 0 && p == fromPath) anchor = (int)i;
                }
            }
        }
        result_ = now;
        marked_ = std::move(marks);
        fresh_.assign(now->hits.size(), 0);
        look_.clear();
        seen_ = -1;
        grid_.SetRows((int)now->hits.size(), same);
        // Not while the text is being typed: the first rows are to stay in sight then.
        if (cursor >= 0 && GetFocus() == grid_.hwnd() && cursor != grid_.cursor()) grid_.Select(cursor);
        if (anchor >= 0) grid_.SetAnchor(anchor);
        Tell();
    }

    void Tell() {
        if (!note_.empty()) {
            if (busy_ || (noteRun_ == run_ && GetTickCount64() < noteEnd_)) return Status(note_);
            note_.clear();
        }
        PcState s = Index().State();
        grid_.empty = s.phase == PcState::Reading ? Mark(L"Making the list of all files…") : Mark(L"Nothing was found.");
        std::wstring t;
        unsigned long long size = 0;
        size_t n = 0;
        for (size_t i = 0; i < marked_.size(); ++i) {
            if (!marked_[i]) continue;
            ++n;
            Entry e = result_->Get(i);
            if (!e.isDir()) size += e.size;
        }
        const wchar_t* dot = L"   ·   ";
        if (n) t = Tr(L"{0} selected, {1}", n, FormatSize(size)) + dot + Tr(L"F6 copy, Shift+F6 move, F8 delete");
        else if (result_->total > result_->hits.size()) t = Tr(L"{0} found, the first {1} are shown", Grouped(result_->total), Grouped(result_->hits.size()));
        else t = Tr(L"{0} found", Grouped(result_->total));
        if (s.phase == PcState::Reading) t += dot + std::wstring(Tr(L"Making the list of all files…")) + L" " + s.dir;
        else if (s.phase == PcState::Checking) t += dot + std::wstring(Tr(L"Checking for changes…"));
        else if (!n) t += dot + std::wstring(Tr(L"Enter: go to the folder, F3 view, F6 copy, Shift+F6 move, F8 delete"));
        Status(t);
    }

    void Message(UINT m, WPARAM w, LPARAM) override {
        if (m == WM_TOLD) {
            if (w) return Take();
            seen_ = -1;  // sizes may have changed
            grid_.Redraw();
            Tell();
        } else if (m == WM_TIMER && w == kFreshTimer) {
            KillTimer(hwnd_, kFreshTimer);
            std::vector<char> far_;  // a network drive could keep everything waiting
            for (auto& d : result_->drives) far_.push_back(GetDriveTypeW(d->root().c_str()) == DRIVE_REMOTE);
            std::erase_if(look_, [&](uint32_t r) { return r >= result_->hits.size() || far_[result_->hits[r].drive]; });
            if (!look_.empty()) Index().Freshen(result_, std::move(look_));
            look_.clear();
        } else if (m == WM_TIMER) {
            KillTimer(hwnd_, w);
            if (w == kTakeTimer) Take();
            else Tell();
        }
    }

    // ---- What can be done with it ----

    void View(int r) {
        if (result_->Get(r).isDir()) return;
        // Those around it can be reached from there. Not all, as there can be very many.
        std::vector<std::wstring> files;
        size_t at = 0;
        for (int i = std::max(0, r - 500); i < std::min((int)result_->hits.size(), r + 500); ++i) {
            if (result_->Get(i).isDir()) continue;
            if (i == r) at = files.size();
            files.push_back(result_->Path(i));
        }
        OpenViewer(std::move(files), at);
    }

    void Menu(POINT p) {
        int r = grid_.cursor();
        if (r < 0) return;
        const std::wstring path = result_->Path(r);  // the rows can change while the menu is open
        const bool dir = result_->Get(r).isDir();
        std::vector<std::wstring> chosen = Chosen();
        HMENU m = CreatePopupMenu();
        AppendMenuW(m, MF_STRING, 1, Keyed(Tr(L"Go to the folder"), L"Enter").c_str());
        if (!dir) AppendMenuW(m, MF_STRING, 2, Keyed(Tr(L"View"), L"F3").c_str());
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, 8, Keyed(Tr(L"Copy"), L"Ctrl+C").c_str());
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, 3, Keyed(std::wstring(Tr(L"Copy")) + L"…", L"F6").c_str());
        AppendMenuW(m, MF_STRING, 4, Keyed(std::wstring(Tr(L"Move")) + L"…", L"Shift+F6").c_str());
        AppendMenuW(m, MF_STRING, 5, Keyed(std::wstring(Tr(L"Delete")) + L"…", L"F8").c_str());
        AppendMenuW(m, MF_STRING, 6, Keyed(std::wstring(Tr(L"Delete permanently")) + L"…", L"Shift+F8").c_str());
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, 7, Keyed(Tr(L"Select all"), L"Ctrl+A").c_str());
        int id = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, hwnd_, nullptr);
        DestroyMenu(m);
        switch (id) {
            case 1: host_.reveal(path); break;
            case 2: OpenViewer({path}, 0); break;
            case 3: Run(FoundAction::Copy, chosen); break;
            case 4: Run(FoundAction::Move, chosen); break;
            case 5: Run(FoundAction::Recycle, chosen); break;
            case 6: Run(FoundAction::Erase, chosen); break;
            case 8: CopyChosen(chosen); break;
            case 7: grid_.MarkRange(0, (int)result_->hits.size() - 1); break;
        }
    }

    std::vector<std::wstring> Chosen() const {
        std::vector<std::wstring> v;
        for (int r : grid_.Selected()) v.push_back(result_->Path(r));
        return v;
    }
    void CopyChosen(const std::vector<std::wstring>& paths) {
        if (paths.empty()) return;
        Note(CopyFiles(hwnd_, paths) ? Tr(L"{0} {0:item|items} copied to the clipboard.", paths.size()) : Tr(L"Could not copy to the clipboard."));
    }
    void Run(FoundAction a) { Run(a, Chosen()); }
    void Run(FoundAction a, const std::vector<std::wstring>& paths) {
        if (busy_) return Note(Tr(L"Please wait until the operation before this one has finished."));
        if (paths.empty() || Old()) return;
        busy_ = true;
        bool started = host_.run(hwnd_, a, paths, [this, paths, alive = std::weak_ptr<bool>(alive_)](const std::wstring& said, bool all, const std::vector<std::wstring>& gone) {
            if (alive.expired()) return;  // the window was closed in the meantime
            busy_ = false;
            if (all) grid_.MarkRange(0, -1);
            std::vector<std::wstring> dirs;
            for (auto& p : gone) dirs.push_back(ParentPath(p));
            Index().Changed(dirs);  // on a drive whose changes are not followed it would stay in the list
            Note(said);
        });
        if (!started) busy_ = false;
        else if (busy_) Note(Tr(L"Working… (the main window shows the progress)"));
    }
    void Note(const std::wstring& s) {  // until the next question, or for some seconds
        note_ = s;
        noteRun_ = run_;
        noteEnd_ = GetTickCount64() + 8000;
        Status(s);
        SetTimer(hwnd_, kNoteTimer, 8100, nullptr);
    }

    SearchHost host_;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
    HWND name_ = nullptr, kinds_[std::size(kKinds)]{}, driveB_ = nullptr, again_ = nullptr;
    FileKind kind_ = FileKind::All;
    std::wstring drive_, note_;  // note_: shown instead of the usual status while it is set
    int sort_ = 0;
    bool desc_ = false, busy_ = false;
    unsigned run_ = 0, noteRun_ = 0;
    ULONGLONG noteEnd_ = 0;
    std::shared_ptr<const PcResult> result_ = std::make_shared<PcResult>();
    std::vector<char> marked_, fresh_;  // of each row; fresh_: compared with the disk
    std::vector<uint32_t> look_;        // rows to be compared
    int seen_ = -1;                     // the row that row_ and dir_ are of
    Entry row_;
    std::wstring dir_;
};

}  // namespace

void OpenPcSearch(const std::wstring& indexFolder, SearchHost host) {
    Index(indexFolder);
    if (open_) open_->Again();
    else new PcSearchWindow(std::move(host));
}

unsigned long long PcSearchStored(const std::wstring& indexFolder) { return Index(indexFolder).Stored(); }

bool ClearPcSearch(const std::wstring& indexFolder) {
    if (open_) DestroyWindow(open_->hwnd());
    return Index(indexFolder).Clear();
}

}  // namespace ui
