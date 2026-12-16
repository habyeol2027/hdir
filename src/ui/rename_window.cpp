#include <algorithm>

#include "core/path_util.h"
#include "ui/tool_window.h"
#include "ui/tools.h"

namespace ui {
using namespace core;

namespace {

enum { R_NAME = 100, R_EXT, R_FIND, R_REPLACE, R_REGEX, R_CASE, R_START, R_STEP, R_DIGITS, R_GO };
const std::vector<Msg> kCases{Mark(L"Keep upper and lower case"), Mark(L"All lower case"), Mark(L"All upper case"), Mark(L"Upper case for each word")};
constexpr const wchar_t* kDrop = L"  ▾";

class RenameWindow : public ToolWindow {
public:
    RenameWindow(const std::wstring& dir, std::vector<RenameItemIn> items, std::vector<std::wstring> present,
                 std::function<void(const std::wstring&, const RenameList&)> run)
        : dir_(dir), items_(std::move(items)), present_(std::move(present)), run_(std::move(run)) {
        Create(900, 600);
        Update();
        SendMessageW(name_, EM_SETSEL, 0, -1);
    }

private:
    std::wstring Title() const override { return Tr(L"Rename multiple files"); }
    void Relabel() override { Update(); }
    void Build() override {
        l_[0] = Label(Mark(L"Name pattern"));
        name_ = Edit(R_NAME, L"[N]");
        l_[1] = Label(Mark(L"Extension"));
        ext_ = Edit(R_EXT, L"[E]");
        l_[2] = Label(Mark(L"Find"));
        find_ = Edit(R_FIND, L"", Mark(L"Text to find in the names"));
        l_[3] = Label(Mark(L"Replace by"));
        replace_ = Edit(R_REPLACE, L"");
        regex_ = AddCheck(R_REGEX, Mark(L"Regular expression"), false);
        caseB_ = Button(R_CASE, {});
        SetLabel(caseB_, kCases[0], kDrop);
        l_[4] = Label(Mark(L"Count from"));
        start_ = Edit(R_START, L"1");
        l_[5] = Label(Mark(L"Step"));
        step_ = Edit(R_STEP, L"1");
        l_[6] = Label(Mark(L"Digits"));
        digits_ = Edit(R_DIGITS, std::to_wstring(std::to_wstring(items_.size()).size()));
        hint_ = Label(Mark(L"[N] old name   [N1-3] a part   [C] number   [D] date   [T] time   [P] folder name   [E] extension"));
        go_ = Button(R_GO, Mark(L"Rename files"), true);
        grid_.columns = {{Mark(L"Current name"), 0, DT_LEFT}, {Mark(L"New name"), 0, DT_LEFT}, {Mark(L"Status"), 230, DT_LEFT}};
        grid_.text = [this](int r, int c) -> std::wstring {
            if (c == 0) return items_[r].name;
            if ((size_t)r >= view_.items.size()) return L"";
            auto& o = view_.items[r];
            return c == 1 ? o.name : !o.problem.empty() ? o.problem : o.changed ? L"" : Tr(L"unchanged");
        };
        grid_.color = [this](int r, int c) {
            const RenameItemOut* o = (size_t)r < view_.items.size() ? &view_.items[r] : nullptr;
            if (o && !o->problem.empty() && c) return g.th.dark ? RGB(255, 153, 164) : RGB(196, 43, 28);
            return c == 1 && o && o->changed ? g.th.accent : c == 2 ? g.th.dim : g.th.text;
        };
        grid_.icon = [this](int r) {
            Entry e;
            e.name = items_[r].name;
            e.attr = items_[r].dir ? FILE_ATTRIBUTE_DIRECTORY : 0;
            return IconFor(e);
        };
        grid_.Create(hwnd_);
        grid_.SetRows((int)items_.size(), false);
    }

    void Layout(int w, int h) override {
        int x = S(14), y = S(12), row = S(34), right = w - S(14), mid = (x + right) / 2, e = S(26);
        int lab = std::max({LabelW(l_[0], 66), LabelW(l_[2], 66), LabelW(l_[4], 66)}), lab2 = std::max(LabelW(l_[1], 54), LabelW(l_[3], 54));
        int gw = ButtonWidth(go_, 120);
        Place(l_[0], x, y, lab, e);
        Place(name_, x + lab, y, mid - x - lab - S(10), e);
        Place(l_[1], mid, y, lab2, e);
        Place(ext_, mid + lab2, y, std::min(S(120), right - gw - S(10) - mid - lab2), e);
        Place(go_, right - gw, y - 1, gw, S(28));
        y += row;
        Place(l_[2], x, y, lab, e);
        Place(find_, x + lab, y, mid - x - lab - S(10), e);
        Place(l_[3], mid, y, lab2, e);
        Place(replace_, mid + lab2, y, right - mid - lab2, e);
        y += row;
        int cx = x;
        for (int i = 4; i < 7; ++i) {
            int lw = i == 4 ? lab : LabelW(l_[i], i == 5 ? 34 : 46);
            Place(l_[i], cx, y, lw, e);
            Place(i == 4 ? start_ : i == 5 ? step_ : digits_, cx + lw, y, S(52), e);
            cx += lw + S(66);
        }
        int need = CheckW(regex_) + ButtonWidth(caseB_, 180, kCases, kDrop);
        if (std::max(cx, mid) + need <= right) cx = std::max(cx, mid);
        else if (cx + need > right) { cx = x + lab; y += S(32); }  // a line of their own
        cx = PlaceCheck(regex_, cx, y);
        Place(caseB_, cx, y, need - CheckW(regex_), S(27));
        y += row;
        Place(hint_, x, y - S(4), right - x, S(20));
        y += S(22);
        Place(grid_.hwnd(), x, y, right - x, h - y - S(40));
    }

    void Edited(int) override { Update(); }
    void Command(int id) override {
        if (id == IDCANCEL) { PostMessageW(hwnd_, WM_CLOSE, 0, 0); return; }
        if (id == R_REGEX) Update();
        if (id == R_CASE) {
            int i = PopupUnder(caseB_, kCases, case_);
            if (i < 0) return;
            case_ = i;
            SetLabel(caseB_, kCases[i], kDrop);
            Update();
        }
        if (id == R_GO) {
            if (!IsWindowEnabled(go_)) return;
            RenameList v;
            for (size_t i = 0; i < items_.size(); ++i)
                if (view_.items[i].changed) v.push_back({items_[i].name, view_.items[i].name});
            run_(dir_, v);
            PostMessageW(hwnd_, WM_CLOSE, 0, 0);
        }
    }

    void Update() {
        RenameRule r;
        r.name = TextOf(name_);
        r.ext = TextOf(ext_);
        r.find = TextOf(find_);
        r.replace = TextOf(replace_);
        r.regex = IsOn(regex_);
        r.letters = (RenameRule::Case)case_;
        r.start = NumberOf(start_, 1);
        r.step = NumberOf(step_, 1);
        r.digits = NumberOf(digits_, 1);
        view_ = PreviewRename(items_, r, LeafName(dir_), present_);
        bool bad = view_.bad || !view_.problem.empty();
        EnableWindow(go_, !bad && view_.changed);
        std::wstring s = Tr(L"{0} of {1} {1:name|names} will change. Ctrl+Z undoes it.", view_.changed, items_.size());
        if (view_.bad) s = Tr(L"{0} {0:name is|names are} not possible. Change the pattern to go on.", view_.bad);
        Status(view_.problem.empty() ? s : view_.problem, bad);
        grid_.Redraw();
    }

    std::wstring dir_;
    std::vector<RenameItemIn> items_;
    std::vector<std::wstring> present_;
    std::function<void(const std::wstring&, const RenameList&)> run_;
    RenamePreview view_;
    HWND l_[7], name_, ext_, find_, replace_, caseB_, start_, step_, digits_, hint_, go_;
    Check regex_;
    int case_ = 0;
};

}  // namespace

void OpenMultiRename(const std::wstring& dir, std::vector<RenameItemIn> items, std::vector<std::wstring> present,
                     std::function<void(const std::wstring&, const RenameList&)> run) {
    new RenameWindow(dir, std::move(items), std::move(present), std::move(run));
}

}  // namespace ui
