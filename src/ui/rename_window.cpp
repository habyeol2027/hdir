#include "core/path_util.h"
#include "ui/tool_window.h"
#include "ui/tools.h"

namespace ui {
using namespace core;

namespace {

enum { R_NAME = 100, R_EXT, R_FIND, R_REPLACE, R_REGEX, R_CASE, R_START, R_STEP, R_DIGITS, R_GO };
const std::vector<std::wstring> kCases{L"대소문자 유지", L"모두 소문자", L"모두 대문자", L"단어 첫 글자만 대문자"};

class RenameWindow : public ToolWindow {
public:
    RenameWindow(const std::wstring& dir, std::vector<RenameItemIn> items, std::vector<std::wstring> present,
                 std::function<void(const std::wstring&, const RenameList&)> run)
        : dir_(dir), items_(std::move(items)), present_(std::move(present)), run_(std::move(run)) {
        Create(L"여러 파일 이름 바꾸기 - HDir", 900, 600);
        Update();
        SendMessageW(name_, EM_SETSEL, 0, -1);
    }

private:
    void Build() override {
        l_[0] = Label(L"이름 형식");
        name_ = Edit(R_NAME, L"[N]");
        l_[1] = Label(L"확장자");
        ext_ = Edit(R_EXT, L"[E]");
        l_[2] = Label(L"찾기");
        find_ = Edit(R_FIND, L"", L"이름에서 찾을 글자");
        l_[3] = Label(L"바꾸기");
        replace_ = Edit(R_REPLACE, L"");
        regex_ = AddCheck(R_REGEX, L"정규식", false);
        caseB_ = Button(R_CASE, kCases[0] + L"  ▾");
        l_[4] = Label(L"번호 시작");
        start_ = Edit(R_START, L"1");
        l_[5] = Label(L"증가");
        step_ = Edit(R_STEP, L"1");
        l_[6] = Label(L"자릿수");
        digits_ = Edit(R_DIGITS, std::to_wstring(std::to_wstring(items_.size()).size()));
        hint_ = Label(L"[N] 원래 이름   [N1-3] 일부   [C] 번호   [D] 날짜   [T] 시간   [P] 폴더 이름   [E] 확장자");
        go_ = Button(R_GO, L"이름 바꾸기", true);
        grid_.columns = {{L"현재 이름", 0, DT_LEFT}, {L"새 이름", 0, DT_LEFT}, {L"상태", 200, DT_LEFT}};
        grid_.text = [this](int r, int c) -> std::wstring {
            if (c == 0) return items_[r].name;
            if ((size_t)r >= view_.items.size()) return L"";
            auto& o = view_.items[r];
            return c == 1 ? o.name : !o.problem.empty() ? o.problem : o.changed ? L"" : L"그대로";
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
        int x = S(14), y = S(12), lab = S(66), row = S(34), right = w - S(14), mid = (x + right) / 2, e = S(26);
        Place(l_[0], x, y, lab, e);
        Place(name_, x + lab, y, mid - x - lab - S(10), e);
        Place(l_[1], mid, y, S(54), e);
        Place(ext_, mid + S(54), y, S(120), e);
        Place(go_, right - S(120), y - 1, S(120), S(28));
        y += row;
        Place(l_[2], x, y, lab, e);
        Place(find_, x + lab, y, mid - x - lab - S(10), e);
        Place(l_[3], mid, y, S(54), e);
        Place(replace_, mid + S(54), y, right - mid - S(54), e);
        y += row;
        int cx = x;
        for (int i = 4; i < 7; ++i) {
            int lw = i == 5 ? S(34) : i == 6 ? S(46) : lab;
            Place(l_[i], cx, y, lw, e);
            Place(i == 4 ? start_ : i == 5 ? step_ : digits_, cx + lw, y, S(52), e);
            cx += lw + S(66);
        }
        cx = PlaceCheck(regex_, std::max(cx, mid), y);
        Place(caseB_, cx, y, S(180), S(27));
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
            SetWindowTextW(caseB_, (kCases[i] + L"  ▾").c_str());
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
        std::wstring s = std::to_wstring(items_.size()) + L"개 중 " + std::to_wstring(view_.changed) + L"개의 이름이 바뀝니다. Ctrl+Z로 되돌릴 수 있습니다.";
        if (view_.bad) s = L"바꿀 수 없는 이름이 " + std::to_wstring(view_.bad) + L"개 있습니다. 형식을 고치면 실행할 수 있습니다.";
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
