#include "ui/file_list.h"

#include <commoncontrols.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <unordered_set>
#include <utility>

#include "core/filter.h"
#include "core/i18n.h"
#include "core/path_util.h"
#include "ui/scrollbars.h"
#include "ui/thumbs.h"
#include "ui/widgets.h"

namespace ui {

using core::Tr;
using core::SortBy;
constexpr UINT WM_END_RENAME = WM_APP + 20;
constexpr UINT_PTR TIMER_RENAME = 1, TIMER_BAND = 2, TIMER_HOLD = 3;
// Holding the right button opens the menu after kHoldMs; the row starts to fill only after kHoldQuiet, so that a plain
// click does not flicker.
constexpr ULONGLONG kHoldMs = 700, kHoldQuiet = 150;

void FileList::Create(HWND parent) {
    static ATOM cls = [] {
        WNDCLASSW wc{};
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = Proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"HDirList";
        return RegisterClassW(&wc);
    }();
    CreateWindowExW(0, MAKEINTATOM(cls), L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, 0, 0, 0, 0, parent, nullptr,
                    GetModuleHandleW(nullptr), this);
    AttachBars(hwnd_);
    ApplyThemeTo(hwnd_);
}

void FileList::SetItems(std::vector<core::Entry> v, const std::wstring& focusName, bool keep, bool show, bool alone) {
    EndBand(true);
    EndRight(false);  // its rows are gone
    if (keep) {
        std::unordered_set<std::wstring> marks;
        for (auto& e : items_) if (e.marked) marks.insert(e.name);
        if (!marks.empty()) for (auto& e : v) e.marked = marks.count(e.name) != 0;
        // Folder sizes stay as well, unless the folder itself has changed. A change further down
        // does not show here; Space counts again.
        std::unordered_map<std::wstring, const core::Entry*> sized;
        for (auto* old : {&items_, &hidden_})
            for (auto& e : *old) if (e.sizing != core::Entry::Unknown) sized[e.name] = &e;
        if (!sized.empty())
            for (auto& e : v) {
                auto i = sized.find(e.name);
                if (i == sized.end() || !e.isDir()) continue;
                const auto& o = *i->second;
                if (o.sizing == core::Entry::Known && CompareFileTime(&o.mtime, &e.mtime)) continue;
                e.sizing = o.sizing;
                e.size = o.size;
            }
    }
    EndRename(false);
    CancelSlowClick();
    int oldCursor = cursor_, oldTop = top_;
    items_ = std::move(v);
    hidden_.clear();
    ApplyFilter();
    pressed_ = clearOnUp_ = false;
    cursor_ = keep ? oldCursor : 0;
    bool found = false;
    if (!focusName.empty())
        for (size_t i = 0; i < items_.size() && !found; ++i)
            if (core::SamePath(items_[i].name, focusName)) { cursor_ = (int)i; found = true; }
    if (found && alone) ClearMarks();
    cursor_ = std::clamp(cursor_, 0, std::max(0, (int)items_.size() - 1));
    anchor_ = cursor_;
    clicked_ = false;
    hot_ = -1;
    top_ = keep ? oldTop : 0;
    if (!keep) left_ = 0;
    if (int line = Cells().LineOf(cursor_); line >= top_ + Visible() || (found && show && line < top_)) top_ = line - Visible() / 2;
    UpdateScroll();
    Changed();
}

FileList::View FileList::GetView() const {
    View v{CursorName(), {}, top_};
    for (auto& e : items_) if (e.marked) v.marks.push_back(e.name);
    return v;
}

void FileList::SetView(const View& v) {
    if (items_.empty()) return;
    const std::unordered_set<std::wstring> marks(v.marks.begin(), v.marks.end());
    for (auto& e : items_) e.marked = !e.isParent() && marks.count(e.name);
    // The same rows as before, as long as the cursor is among them: the folder or the window may have changed.
    if (int line = Cells().LineOf(cursor_); line >= v.top && line < v.top + Visible()) top_ = v.top;
    UpdateScroll();
    Changed();
}

const std::wstring& FileList::Label(const core::Entry& e) const {
    if (looks.empty()) return e.name;
    auto l = looks.find(e.name);
    return l == looks.end() ? e.name : l->second.label;
}
int FileList::IconOf(const core::Entry& e) const {
    if (!looks.empty())
        if (auto l = looks.find(e.name); l != looks.end()) return l->second.icon;
    return IconFor(e);
}

void FileList::ApplyFilter() {
    if (filter_.empty()) return;
    core::NameFilter f(filter_);
    auto mid = std::stable_partition(items_.begin(), items_.end(), [&](auto& e) { return !e.isParent() && f.Match(Label(e)); });
    for (auto i = mid; i != items_.end(); ++i) i->marked = false;
    hidden_.assign(std::make_move_iterator(mid), std::make_move_iterator(items_.end()));
    items_.erase(mid, items_.end());
}

void FileList::SetFilter(const std::wstring& q) {
    EndBand(true);
    std::wstring name = CursorName();
    EndRename(false);
    filter_ = core::NameFilter(q).empty() ? L"" : q;
    items_.insert(items_.end(), std::make_move_iterator(hidden_.begin()), std::make_move_iterator(hidden_.end()));
    hidden_.clear();
    core::SortEntries(items_, sort);
    ApplyFilter();
    cursor_ = 0;
    for (size_t i = 0; i < items_.size(); ++i) if (items_[i].name == name) cursor_ = (int)i;
    anchor_ = cursor_;
    hot_ = -1;
    top_ = std::max(0, Cells().LineOf(cursor_) - Visible() / 2);
    UpdateScroll();
    Changed();
}

int FileList::RowAtScreen(POINT p) const {
    RECT r;
    GetClientRect(hwnd_, &r);
    ScreenToClient(hwnd_, &p);
    return PtInRect(&r, p) ? HitRow(p.x, p.y) : -1;
}

void FileList::ShowDrop(int row) {
    if (row == drop_) return;
    drop_ = row;
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void FileList::Sort(core::SortSpec s) {
    EndBand(true);
    sort = s;
    std::wstring name = CursorName();
    core::SortEntries(items_, s);
    for (size_t i = 0; i < items_.size(); ++i) if (items_[i].name == name) cursor_ = (int)i;
    MoveCursor(cursor_, false);
}

void FileList::SetMarks(std::unordered_map<std::wstring, wchar_t> m, bool allNew) {
    if (m == git_ && allNew == allNew_) return;
    git_ = std::move(m);
    allNew_ = allNew;
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void FileList::SetActive(bool a) { active_ = a; InvalidateRect(hwnd_, nullptr, FALSE); }
void FileList::MetricsChanged() { UpdateScroll(); InvalidateRect(hwnd_, nullptr, FALSE); }
void FileList::Changed() { InvalidateRect(hwnd_, nullptr, FALSE); if (onChange) onChange(); }

int FileList::Visible() const {
    RECT r;
    GetClientRect(hwnd_, &r);
    return std::max(1, ((int)r.bottom - HeadH()) / RowH());
}
int FileList::Cols() const {
    if (!thumb_) return 1;
    RECT r;
    GetClientRect(hwnd_, &r);
    return std::max(1, ((int)r.right - S(4)) / CellW());
}
RECT FileList::CellRect(int i) const {  // relative to the window, also when scrolled out of it
    RECT r;
    GetClientRect(hwnd_, &r);
    if (!thumb_) return {S(4), HeadH() + (i - top_) * RowH(), r.right - S(4), HeadH() + (i - top_ + 1) * RowH()};
    int n = Cols(), w = CellW(), x = S(2) + i % n * w, y = HeadH() + (i / n - top_) * RowH();
    return {x, y, x + w, y + RowH()};
}
int FileList::HitRow(int x, int y) const {
    if (y < HeadH()) return -1;
    int line = (y - HeadH()) / RowH();
    if (!thumb_) return Cells().At(0, line, top_);
    RECT c = CellRect(0);
    return x < c.left ? -1 : Cells().At((x - c.left) / (int)(c.right - c.left), line, top_);
}
bool FileList::OnName(int i, POINT p) const {
    const auto& e = items_[i];
    HDC dc = GetDC(hwnd_);
    int w = TextWidth(dc, Label(e), e.marked ? g.bold : g.font);
    ReleaseDC(hwnd_, dc);
    RECT c = CellRect(i);
    if (thumb_) {
        int half = std::min<int>(w, c.right - c.left) / 2 + S(2), mid = (c.left + c.right) / 2;
        return p.y >= c.top + S(thumb_) + S(6) && p.x >= mid - half && p.x <= mid + half;
    }
    int x = S(10) + S(16) + S(8) - left_;
    return p.x >= x - S(2) && p.x <= std::min<int>(x + w + S(2), Columns(c.right + S(4)).right[core::ColumnWidths::Name] - S(6));
}
bool FileList::OnItem(int i, POINT p) const {
    if (OnName(i, p)) return true;
    RECT c = CellRect(i);
    if (!thumb_) return p.x >= S(8) - left_ && p.x < S(10) + S(16) + S(8) - left_;
    int mid = (c.left + c.right) / 2, half = S(thumb_) / 2;
    return p.x >= mid - half && p.x < mid + half && p.y < c.top + S(4) + S(thumb_);
}

POINT FileList::ToContent(POINT p) const {
    return {p.x - (thumb_ ? S(2) : -left_), p.y - HeadH() + top_ * RowH()};
}

void FileList::DragBand(POINT p) {
    RECT r;
    GetClientRect(hwnd_, &r);
    if (band_ == BandReady) {
        if (std::abs(p.x - press_.x) <= GetSystemMetrics(SM_CXDRAG) && std::abs(p.y - press_.y) <= GetSystemMetrics(SM_CYDRAG)) return;
        band_ = Banding;
        pressed_ = clearOnUp_ = renameOnUp_ = clicked_ = false;
        hot_ = -1;
        SetTimer(hwnd_, TIMER_BAND, 50, nullptr);  // scrolls while the mouse is above or below the list
    }
    p.x = std::clamp(p.x, 0L, r.right - 1);
    p.y = std::clamp(p.y, (LONG)HeadH(), std::max((LONG)HeadH(), r.bottom - 1));
    bandTo_ = ToContent(p);
    int left = std::min(bandFrom_.x, bandTo_.x), right = std::max(bandFrom_.x, bandTo_.x);
    int top = std::min(bandFrom_.y, bandTo_.y), bottom = std::max(bandFrom_.y, bandTo_.y);
    core::Grid cells = Cells();
    bool changed = false;
    for (int i = 0; i < cells.count; ++i) {
        bool in = cells.Touches(i, CellW(), RowH(), left, top, right, bottom), was = bandWas_[(size_t)i];
        bool mark = !items_[i].isParent() && (bandFlips_ ? in != was : in || (bandAdds_ && was));
        if (mark != items_[i].marked) { items_[i].marked = mark; changed = true; }
    }
    if (int i = HitRow(p.x, p.y); i >= 0 && i != cursor_) { cursor_ = i; changed = true; }
    if (changed) Changed();
    else InvalidateRect(hwnd_, nullptr, FALSE);
}

void FileList::EndBand(bool keep) {
    if (band_ == NoBand) return;
    bool drawn = band_ == Banding;
    band_ = NoBand;  // first, as giving up the mouse comes back here
    KillTimer(hwnd_, TIMER_BAND);
    if (GetCapture() == hwnd_) ReleaseCapture();
    if (!drawn) return;
    if (!keep) for (size_t i = 0; i < items_.size(); ++i) items_[i].marked = bandWas_[i];
    anchor_ = cursor_;
    Changed();
}

void FileList::PaintBand(HDC dc, const RECT& rc) const {
    if (band_ != Banding) return;
    POINT zero = ToContent({0, 0});
    RECT r{std::min(bandFrom_.x, bandTo_.x) - zero.x, std::min(bandFrom_.y, bandTo_.y) - zero.y,
           std::max(bandFrom_.x, bandTo_.x) - zero.x + 1, std::max(bandFrom_.y, bandTo_.y) - zero.y + 1};
    // No need to draw far out of the window; the edges there must stay out of it, though.
    r.top = std::max(r.top, -10L);
    r.bottom = std::min(r.bottom, rc.bottom + 10);
    int saved = SaveDC(dc);
    IntersectClipRect(dc, 0, HeadH(), rc.right, rc.bottom);
    DrawBand(dc, r);
    RestoreDC(dc, saved);
}

void FileList::CancelSlowClick() {
    renameOnUp_ = false;
    KillTimer(hwnd_, TIMER_RENAME);
}
void FileList::SetThumbs(int size) {
    if (size == thumb_) return;
    EndBand(true);
    EndRename(false);
    thumb_ = size;
    cols_ = Cols();
    hot_ = -1;
    top_ = std::max(0, Cells().LineOf(cursor_) - Visible() / 2);
    if (!size) WantThumbs(hwnd_, {}, 0);
    UpdateScroll();
    InvalidateRect(hwnd_, nullptr, FALSE);
}
void FileList::UpdateScroll() {
    if (int n = Cols(); n != cols_) { top_ = core::Grid::Retop(top_, cols_, n); cols_ = n; }
    int lines = Cells().Lines();
    top_ = std::clamp(top_, 0, std::max(0, lines - Visible()));
    SCROLLINFO si{sizeof si, SIF_RANGE | SIF_PAGE | SIF_POS, 0, std::max(0, lines - 1), (UINT)Visible(), top_, 0};
    SetBar(hwnd_, SB_VERT, si);
    // After it, as that bar takes some of the width. This one may bring that one, which calls this again.
    RECT r;
    GetClientRect(hwnd_, &r);
    int all = thumb_ ? 0 : Columns(r.right).end + left_;
    left_ = std::clamp(left_, 0, std::max(0, all - (int)r.right));
    SCROLLINFO h{sizeof h, SIF_RANGE | SIF_PAGE | SIF_POS, 0, std::max(0, all - 1), (UINT)std::max(1L, r.right), left_, 0};
    SetBar(hwnd_, SB_HORZ, h);
}
void FileList::ScrollSide(int x) {
    EndRename(false);
    CancelSlowClick();
    left_ = x;
    UpdateScroll();
    InvalidateRect(hwnd_, nullptr, FALSE);
}
void FileList::ScrollTo(int t) {
    EndRename(false);
    CancelSlowClick();
    top_ = t;
    UpdateScroll();
    InvalidateRect(hwnd_, nullptr, FALSE);
}
void FileList::ClearMarks() { for (auto& e : items_) e.marked = false; }
void FileList::Toggle(int i) { if (!items_[i].isParent()) items_[i].marked = !items_[i].marked; }

double FileList::HoldPart() const {
    if (right_.from < 0 || right_.dragging) return 0;
    ULONGLONG t = GetTickCount64() - right_.since;
    return t <= kHoldQuiet ? 0 : std::min(1.0, double(t - kHoldQuiet) / double(kHoldMs - kHoldQuiet));
}

void FileList::DrawHold(HDC dc, int i, RECT r, COLORREF bg) {
    double part = i == right_.from ? HoldPart() : 0;
    if (part <= 0) return;
    InflateRect(&r, -S(1), -S(1));
    r.right = r.left + int((r.right - r.left) * part);
    Fill(dc, r, Mix(bg, Classic() ? g.th.dim : g.th.accent, 30));
}

// The right button is let go, or held long enough for the menu (apply false), or the press is lost.
void FileList::EndRight(bool apply) {
    RightPress r = right_;
    right_ = {};
    KillTimer(hwnd_, TIMER_HOLD);
    if (GetCapture() == hwnd_) ReleaseCapture();
    if (r.from < 0 || r.from >= (int)items_.size()) return;
    if (apply && !r.dragging) {
        Toggle(r.from);
        Changed();
    }
}
void FileList::MarkRange(int a, int b) {
    ClearMarks();
    for (int i = std::min(a, b); i <= std::max(a, b); ++i) items_[i].marked = !items_[i].isParent();
}
void FileList::MoveCursor(int i, bool extend) {
    if (items_.empty()) return;
    CancelSlowClick();
    cursor_ = std::clamp(i, 0, (int)items_.size() - 1);
    if (extend) MarkRange(anchor_, cursor_); else anchor_ = cursor_;
    clicked_ = false;
    int line = Cells().LineOf(cursor_);
    if (line < top_) top_ = line;
    if (line >= top_ + Visible()) top_ = line - Visible() + 1;
    UpdateScroll();
    Changed();
}

// Typing jumps to the next name that starts with the typed letters.
void FileList::Find(wchar_t c) {
    DWORD now = GetTickCount();
    if (now - typedAt_ > 1000) typed_.clear();
    typedAt_ = now;
    typed_ += c;
    int n = (int)items_.size(), start = cursor_ + (typed_.size() == 1);
    for (int k = 0; k < n; ++k) {
        int i = (start + k) % n;
        const auto& s = Label(items_[i]);
        if (s.size() >= typed_.size() && core::SamePath(s.substr(0, typed_.size()), typed_)) {
            MoveCursor(i, false);
            return;
        }
    }
}

FileList::Edges FileList::Columns(int w) const {
    using W = core::ColumnWidths;
    const W& c = columns;
    int others = 0;
    for (int k = W::Name + 1; k < W::kCols; ++k) if (c.Shows(k)) others += S(c.w[k]);
    Edges e{};
    int x = -left_;
    for (int k = 0; k < W::kCols; ++k) {
        e.left[k] = e.right[k] = x;
        if (!c.Shows(k)) continue;
        x += k == W::Name ? (c.w[k] ? S(c.w[k]) : std::max(S(W::kReadable), w - others)) : S(c.w[k]);
        e.right[k] = x;
    }
    e.end = x;
    return e;
}
int FileList::HeadLine(int x, int y) const {
    using W = core::ColumnWidths;
    if (y < 0 || y >= HeadH()) return -1;
    RECT r;
    GetClientRect(hwnd_, &r);
    Edges e = Columns(r.right);
    for (int k = W::kCols - 1; k >= 0; --k)  // the last first: a column made very narrow leaves its end reachable
        if (columns.Shows(k) && std::abs(x - (e.right[k] - HeadGap())) <= S(4)) return k;
    return -1;
}

std::vector<std::wstring> FileList::Selected() const {
    std::vector<std::wstring> v;
    for (auto& e : items_) if (e.marked) v.push_back(e.name);
    if (v.empty() && !items_.empty() && !items_[cursor_].isParent()) v.push_back(items_[cursor_].name);
    return v;
}

int FileList::MarkMatching(const core::NamePattern& p, bool mark, bool folders) {
    int n = 0;
    for (auto& e : items_) {
        if (e.isParent() || (e.isDir() && !folders) || e.marked == mark || !p.Match(Label(e))) continue;
        e.marked = mark;
        ++n;
    }
    Changed();
    return n;
}

void FileList::InvertMarks() {
    for (int i = 0; i < (int)items_.size(); ++i) Toggle(i);
    Changed();
}

void FileList::SetSizing(const std::wstring& folder, core::Entry::Sizing s, unsigned long long size) {
    for (auto* v : {&items_, &hidden_})
        for (auto& e : *v)
            if (e.isDir() && e.name == folder) { e.sizing = s; e.size = size; }
    Changed();
}

void FileList::BeginRename() {
    if (edit_ || items_.empty() || items_[cursor_].isParent()) return;
    if (items_[cursor_].place != core::Entry::Folder) return;  // a slow second click comes here without asking the window
    MoveCursor(cursor_, false);  // scroll it into view
    if (left_) ScrollSide(0);
    const auto& e = items_[cursor_];
    RECT r;
    GetClientRect(hwnd_, &r);
    int text = 0, y = HeadH() + (cursor_ - top_) * RowH(), h = std::min(S(23), RowH()), x = S(10) + S(16) + S(4);
    editing_ = e.name;
    RECT at{x, y + (RowH() - h) / 2, std::min<int>(Columns(r.right).right[core::ColumnWidths::Name] - S(6), r.right - S(4)), 0};
    if (thumb_) {
        // Just over the name, with as many lines as that has; a longer one scrolls.
        HDC dc = GetDC(hwnd_);
        HGDIOBJ f = SelectObject(dc, g.font);
        TEXTMETRICW tm{};
        GetTextMetricsW(dc, &tm);
        SelectObject(dc, f);
        ReleaseDC(hwnd_, dc);
        at = CellRect(cursor_);
        at.top += S(thumb_) + S(5);
        text = (thumb_ < 96 ? 3 : 2) * tm.tmHeight;
        h = text + 2;
    }
    edit_ = CreateWindowExW(0, L"EDIT", e.name.c_str(),
                            WS_CHILD | WS_VISIBLE | WS_BORDER | (thumb_ ? ES_MULTILINE | ES_CENTER | ES_AUTOVSCROLL : ES_AUTOHSCROLL),
                            at.left, at.top, at.right - at.left, h, hwnd_, nullptr, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(edit_, WM_SETFONT, (WPARAM)g.font, 0);
    if (thumb_) {
        // The control keeps some of its height for itself, and shows only lines that fit in full.
        RECT in;
        for (int i = 0; i < 2; ++i) {
            GetClientRect(edit_, &in);
            InflateRect(&in, -1 - S(1), -1);
            SendMessageW(edit_, EM_SETRECT, 0, (LPARAM)&in);
            SendMessageW(edit_, EM_GETRECT, 0, (LPARAM)&in);
            int lacks = text - (int)(in.bottom - in.top);
            if (lacks <= 0) break;
            SetWindowPos(edit_, nullptr, 0, 0, at.right - at.left, h += lacks, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
    SetWindowSubclass(edit_, EditProc, 1, (DWORD_PTR)this);
    int stem = e.isDir() ? (int)e.name.size() : (int)(e.ext() - e.name.c_str());
    SendMessageW(edit_, EM_SETSEL, 0, stem);
    SetFocus(edit_);
}

static std::wstring TypedName(HWND edit) {
    std::wstring s(GetWindowTextLengthW(edit), L'\0');
    GetWindowTextW(edit, s.data(), (int)s.size() + 1);
    std::erase_if(s, [](wchar_t c) { return c == L'\r' || c == L'\n' || c == L'\t'; });  // pasted into the box of several lines
    return s;
}

// A name that cannot be had stays in the box, with the reason beside it. Who has seen the reason and clicks elsewhere
// gives up; otherwise only Esc would lead out of the box.
void FileList::TryRename(bool leaving) {
    const std::wstring s = TypedName(edit_);
    const std::wstring why = s != editing_ && renameProblem ? renameProblem(editing_, s) : L"";
    if (why.empty()) return EndRename(true);
    if (leaving && problem_) return EndRename(false);
    ShowProblem(why);
    if (GetFocus() != edit_) SetFocus(edit_);
}

void FileList::ShowProblem(const std::wstring& why) {
    HideProblem();
    RECT box, all;
    GetWindowRect(edit_, &box);
    MapWindowPoints(nullptr, hwnd_, (POINT*)&box, 2);
    GetClientRect(hwnd_, &all);
    const int pad = S(6), room = std::max(S(60), (int)all.right - S(8) - 2 * pad);
    RECT text{0, 0, room, 0};
    HDC dc = GetDC(hwnd_);
    HGDIOBJ f = SelectObject(dc, g.font);
    DrawTextW(dc, why.c_str(), -1, &text, DT_CALCRECT | DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX);
    SelectObject(dc, f);
    ReleaseDC(hwnd_, dc);
    const int w = std::min((int)text.right, room) + 2 * pad, h = text.bottom + 2 * S(4);
    const int x = std::clamp((int)box.left, 0, std::max(0, (int)all.right - w));
    const int y = box.bottom + S(2) + h <= all.bottom ? box.bottom + S(2) : std::max(0, (int)box.top - S(2) - h);
    problem_ = CreateWindowExW(0, L"STATIC", why.c_str(), WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | SS_OWNERDRAW, x, y, w, h, hwnd_, nullptr,
                               GetModuleHandleW(nullptr), nullptr);
    SetWindowPos(problem_, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void FileList::HideProblem() {
    if (problem_) DestroyWindow(std::exchange(problem_, nullptr));
}

void FileList::EndRename(bool commit) {
    if (!edit_) return;
    HideProblem();
    HWND e = edit_;
    edit_ = nullptr;
    const std::wstring s = TypedName(e);
    bool focused = GetFocus() == e;
    DestroyWindow(e);
    if (focused) SetFocus(hwnd_);
    if (commit && s != editing_ && onRename) onRename(editing_, s);
}

LRESULT CALLBACK FileList::EditProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR d) {
    auto* self = (FileList*)d;
    if (m == WM_KEYDOWN && (w == VK_RETURN || w == VK_ESCAPE)) {
        PostMessageW(self->hwnd_, WM_END_RENAME, w == VK_RETURN, (LPARAM)h);
        return 0;
    }
    if (m == WM_CHAR && (w == L'\r' || w == L'\n' || w == L'\t' || w == 27)) return 0;
    // Clicking elsewhere in HDir accepts the name, as in Explorer; switching programs does not.
    if (m == WM_KILLFOCUS) PostMessageW(self->hwnd_, WM_END_RENAME, w && GetAncestor((HWND)w, GA_ROOT) == g.main ? 2 : 0, (LPARAM)h);
    if (m == WM_NCDESTROY) RemoveWindowSubclass(h, EditProc, 1);
    return DefSubclassProc(h, m, w, l);
}

static std::wstring DateText(const FILETIME& ft) {
    FILETIME l;
    SYSTEMTIME s;
    if (!FileTimeToLocalFileTime(&ft, &l) || !FileTimeToSystemTime(&l, &s)) return L"";
    wchar_t b[32];
    swprintf(b, 32, L"%04d-%02d-%02d %02d:%02d", s.wYear, s.wMonth, s.wDay, s.wHour, s.wMinute);
    return b;
}

// As Paint lays them out: the name after the icon, with room for the mark of Git; the size to the right; the others
// to the left. A column is never narrower than its heading.
int FileList::Wanted(int col) const {
    using W = core::ColumnWidths;
    HDC dc = GetDC(hwnd_);
    HGDIOBJ old = SelectObject(dc, g.font);
    auto width = [&](const std::wstring& s) {
        SIZE z{};
        GetTextExtentPoint32W(dc, s.c_str(), (int)s.size(), &z);
        return (int)z.cx;
    };
    int most = 0;
    bool any = false;
    for (auto& e : items_) {
        std::wstring s = col == W::Name ? Label(e) : CellText(e, col);
        if (s.empty()) continue;
        any = true;
        most = std::max(most, width(s));
    }
    const int heading = width(HeadText(col) + (sort.by == SortOf(col) ? L"" : L" \u2191"));  // with room for the arrow
    SelectObject(dc, old);
    ReleaseDC(hwnd_, dc);
    if (!any) return 0;
    const int pad = S(10);
    int need = 0;
    if (col == W::Name) {
        int iw = 16, ih = 16;
        if (g.icons) ImageList_GetIconSize(g.icons, &iw, &ih);
        need = std::max(pad + iw + S(8) + most + S(6) + ((allNew_ || !git_.empty()) ? S(18) : 0), pad + heading + pad);
    } else {
        need = std::max(most, heading) + pad + S(8);
    }
    return MulDiv(need, 96, (int)g.dpi) + 1;
}

std::wstring FileList::CellText(const core::Entry& e, int col) const {
    using W = core::ColumnWidths;
    if (e.isParent()) return L"";
    switch (col) {
        case W::Size:
            if (e.sizing == core::Entry::Counting) return L"\u2026";
            return !e.isDir() || e.sizing == core::Entry::Known ? core::FormatSize(e.size) : L"";
        case W::Date: return e.place == core::Entry::Folder ? DateText(e.mtime) : L"";
        case W::Created: return e.place == core::Entry::Folder && (e.ctime.dwLowDateTime || e.ctime.dwHighDateTime) ? DateText(e.ctime) : L"";
        case W::Type: return e.place == core::Entry::Folder ? core::TypeName(e) : L"";
        case W::Attr: return e.place == core::Entry::Folder ? core::AttrText(e.attr) : L"";
    }
    return L"";
}

core::SortBy FileList::SortOf(int col) const {
    using W = core::ColumnWidths;
    switch (col) {
        case W::Type: return SortBy::Type;
        case W::Size: return SortBy::Size;
        case W::Date: return SortBy::Date;
        case W::Created: return SortBy::Created;
        case W::Attr: return SortBy::Attr;
    }
    return sort.by == SortBy::Ext ? SortBy::Ext : SortBy::Name;
}

std::wstring FileList::HeadText(int col) const {
    using W = core::ColumnWidths;
    static const core::Msg kTitles[W::kCols] = {core::Mark(L"Name"), core::Mark(L"Type"), core::Mark(L"Size"), core::Mark(L"Date modified"),
                                                 core::Mark(L"Date created"), core::Mark(L"Attributes")};
    std::wstring s = col == W::Name && sort.by == SortBy::Ext ? Tr(L"Name (by extension)") : Tr(kTitles[col]);
    if (sort.by == SortOf(col)) s += sort.desc ? L" \u2193" : L" \u2191";
    return s;
}

// The columns to show, as in the Explorer, and the usual widths.
void FileList::HeadMenu(POINT screen) {
    using W = core::ColumnWidths;
    const std::pair<int, core::Msg> kChoices[] = {{W::Type, core::Mark(L"Type")}, {W::Size, core::Mark(L"Size")}, {W::Date, core::Mark(L"Date modified")},
                                                  {W::Created, core::Mark(L"Date created")}, {W::Attr, core::Mark(L"Attributes")}};
    enum { USUAL = 100 };
    HMENU m = CreatePopupMenu();
    for (auto& [col, title] : kChoices) AppendMenuW(m, MF_STRING | (columns.Shows(col) ? MF_CHECKED : 0), 1 + col, Tr(title));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, USUAL, Tr(L"Usual column widths"));
    int id = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, screen.x, screen.y, 0, hwnd_, nullptr);
    DestroyMenu(m);
    if (id == USUAL) columns = columns.Usual();
    else if (id > 1 && id <= W::kCols) columns.Show(id - 1, !columns.Shows(id - 1));
    else return;
    MetricsChanged();
}

wchar_t FileList::GitMark(const core::Entry& e, COLORREF& c) const {
    const Theme& t = g.th;
    if (e.isParent()) return 0;
    wchar_t mark = allNew_ ? L'?' : 0;
    if (!allNew_ && !git_.empty()) {
        std::wstring low = e.name;
        CharLowerBuffW(low.data(), (DWORD)low.size());
        if (auto f = git_.find(low); f != git_.end()) mark = f->second;
    }
    c = mark == L'!' ? (t.dark ? RGB(255, 120, 110) : RGB(196, 43, 28))
        : mark == L'?' || mark == L'A' ? (t.dark ? RGB(115, 201, 145) : RGB(30, 132, 73))
                                       : (t.dark ? RGB(226, 192, 141) : RGB(176, 96, 0));
    return mark == L'*' ? L'●' : mark == L'?' ? L'N' : mark;
}

void FileList::PaintThumbs(HDC dc, const RECT& rc) {
    const Theme& t = g.th;
    auto icons = [](int size) {  // the same numbers as in g.icons
        IImageList* l = nullptr;
        SHGetImageList(size, __uuidof(IImageList), (void**)&l);
        return l;
    };
    static IImageList *large = icons(SHIL_LARGE), *extra = icons(SHIL_EXTRALARGE);  // 32 and 48
    IImageList* big = thumb_ < 48 ? large : extra;
    const int side = S(thumb_), n = (int)items_.size(), first = std::min(n, top_ * Cols());
    const int last = std::min(n, first + (((int)rc.bottom - HeadH()) / RowH() + 1) * Cols());
    std::vector<ThumbWish> wishes;
    std::vector<int> at(last - first, -1);
    if (!folder.empty())
        for (int i = first; i < last; ++i)
            if (!items_[i].isDir()) { at[i - first] = (int)wishes.size(); wishes.push_back({core::JoinPath(folder, items_[i].name), &items_[i]}); }
    auto thumbs = WantThumbs(hwnd_, wishes, side);

    HDC mem = CreateCompatibleDC(dc);
    for (int i = first; i < last; ++i) {
        const auto& e = items_[i];
        RECT c = CellRect(i);
        InflateRect(&c, -S(1), -S(1));
        COLORREF bg = i == drop_ ? t.accentBg : e.marked ? SelBack(active_) : i == cursor_ ? CursorBack(active_, i == hot_) : i == hot_ ? t.hover : t.surface;
        bool white = e.marked && i != drop_ && Classic() && active_;
        if (Classic() && i == cursor_) {
            Fill(dc, c, bg);
            if (active_) DrawFocusRect(dc, &c);
            else Round(dc, c, bg, t.border);
        } else if (i == cursor_) Round(dc, c, bg, active_ ? t.accent : t.border, 3);
        else if (bg != t.surface) Fill(dc, c, bg);
        DrawHold(dc, i, c, bg);
        if (e.marked && i != drop_) SelBar(dc, c, active_);

        int mid = (c.left + c.right) / 2, y = c.top + S(3);
        const Thumb* th = at[i - first] < 0 ? nullptr : thumbs[at[i - first]];
        if (th && th->bmp) {
            int w = th->w, h = th->h;
            if (w > side || h > side) {
                double k = std::min((double)side / w, (double)side / h);
                w = std::max(1, (int)(w * k));
                h = std::max(1, (int)(h * k));
            }
            HGDIOBJ old = SelectObject(mem, th->bmp);
            BLENDFUNCTION bf{AC_SRC_OVER, 0, (BYTE)(e.isHidden() ? 128 : 255), AC_SRC_ALPHA};
            AlphaBlend(dc, mid - w / 2, y + (side - h) / 2, w, h, mem, 0, 0, th->w, th->h, bf);
            SelectObject(mem, old);
        } else if (big) {
            int w = 0, h = 0;
            big->GetIconSize(&w, &h);
            ImageList_DrawEx((HIMAGELIST)big, IconOf(e), dc, mid - w / 2, y + (side - h) / 2, 0, 0, CLR_NONE, bg,
                             ILD_TRANSPARENT | (e.isHidden() ? ILD_BLEND50 : 0));
        }
        COLORREF k;
        if (wchar_t mark = GitMark(e, k)) {
            RECT m{c.right - S(20), c.top + S(2), c.right - S(2), c.top + S(20)};
            Round(dc, m, t.surface, t.surface, 3);
            Text(dc, std::wstring(1, mark), m, k, mark == L'●' ? g.font : g.bold, DT_CENTER);
        }
        RECT r{c.left + S(2), y + side + S(2), c.right - S(2), c.bottom};
        HGDIOBJ f = SelectObject(dc, g.font);
        SetTextColor(dc, white ? RGB(255, 255, 255) : e.isHidden() ? t.dim : t.text);
        DrawTextW(dc, Label(e).c_str(), (int)Label(e).size(), &r, DT_CENTER | DT_WORDBREAK | DT_EDITCONTROL | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(dc, f);
    }
    DeleteDC(mem);
}

void FileList::Paint() {
    Painter p(hwnd_);
    const Theme& t = g.th;
    int w = p.rc.right, rh = RowH(), hh = HeadH();
    using W = core::ColumnWidths;
    const Edges ed = Columns(w);
    const int xSize = ed.right[W::Name], xEnd = ed.end;
    Fill(p.dc, p.rc, drop_ == DropAll ? t.hover : t.surface);

    if (Classic()) {  // a raised button for each heading
        int from = 0;
        auto button = [&](int to) {
            RECT b{from, 0, to, HeadH()};
            if (b.right > b.left) { Fill(p.dc, b, t.window); Bevel(p.dc, b, true, true); }
            from = to;
        };
        for (int k = 0; k < W::kCols; ++k) if (columns.Shows(k)) button(ed.right[k] - HeadGap());
        button(std::max(w, (int)xEnd - HeadGap() + 1));
    }
    const int pad = S(10), x0 = pad - left_;
    auto align = [](int k) -> UINT { return k == W::Size ? DT_RIGHT : DT_LEFT; };
    for (int k = 0; k < W::kCols; ++k) {
        if (!columns.Shows(k)) continue;
        RECT r{k == W::Name ? x0 : ed.left[k], 0, ed.right[k] - pad, hh};
        Text(p.dc, HeadText(k), r, sort.by == SortOf(k) ? t.text : t.dim, g.font, align(k));
    }
    if (!Classic()) {
        Fill(p.dc, {0, hh - 1, w, hh}, t.border);
        auto line = [&](int x) { Fill(p.dc, {x - HeadGap(), S(5), x - HeadGap() + std::max(1, S(1)), hh - S(5)}, t.border); };
        for (int k = 0; k < W::kCols; ++k) if (columns.Shows(k)) line(ed.right[k]);
    }

    if (items_.empty()) {
        if (blank && !loading && note.empty()) return;
        if (!note.empty()) {
            RECT r{pad, hh + S(8), w - pad, p.rc.bottom};
            SetTextColor(p.dc, t.dim);
            SetBkMode(p.dc, TRANSPARENT);
            HGDIOBJ old = SelectObject(p.dc, g.font);
            DrawTextW(p.dc, note.c_str(), -1, &r, DT_WORDBREAK | DT_NOPREFIX);
            SelectObject(p.dc, old);
            return;
        }
        Text(p.dc, loading ? Tr(L"Reading…") : filtered() ? Tr(L"Nothing matches the filter.") : Tr(L"This folder is empty."), {pad, hh + S(8), w - pad, hh + S(8) + rh}, t.dim, g.font);
        return;
    }
    if (thumb_) { PaintThumbs(p.dc, p.rc); return PaintBand(p.dc, p.rc); }
    int iw = 16, ih = 16;
    for (int i = top_, y = hh; i < (int)items_.size() && y < p.rc.bottom; ++i, y += rh) {
        const auto& e = items_[i];
        RECT row{S(4), y, w - S(4), y + rh};
        COLORREF bg = e.marked ? SelBack(active_) : i == cursor_ ? CursorBack(active_, i == hot_) : i == hot_ ? t.hover : t.surface;
        if (i == drop_) bg = t.accentBg;
        bool white = e.marked && i != drop_ && Classic() && active_;  // on dark blue
        if (Classic() && i == cursor_) {  // the dotted frame of old Windows where the focus is
            Fill(p.dc, row, bg);
            if (active_) DrawFocusRect(p.dc, &row);
            else Round(p.dc, row, bg, t.border);
        } else if (i == cursor_) Round(p.dc, row, bg, active_ ? t.accent : t.border, 3);
        else if (bg != t.surface) Fill(p.dc, row, bg);
        DrawHold(p.dc, i, row, bg);
        if (e.marked && i != drop_) SelBar(p.dc, row, active_);

        int icon = IconOf(e);
        if (g.icons) {
            ImageList_GetIconSize(g.icons, &iw, &ih);
            ImageList_DrawEx(g.icons, icon, p.dc, x0, y + (rh - ih) / 2, 0, 0, CLR_NONE, bg,
                             ILD_TRANSPARENT | (e.isHidden() ? ILD_BLEND50 : 0));  // faded towards the row colour
        }
        COLORREF c = white ? RGB(255, 255, 255) : e.isHidden() ? t.dim : t.text;
        const COLORREF dim = white ? RGB(255, 255, 255) : t.dim;
        int nameEnd = e.place == core::Entry::Own ? std::max<int>(xSize, row.right) - S(6) : xSize - S(6);  // there the other columns are empty
        if ((allNew_ || !git_.empty()) && !e.isParent()) {
            nameEnd -= S(18);
            COLORREF k;
            if (wchar_t mark = GitMark(e, k))
                Text(p.dc, std::wstring(1, mark), {nameEnd, y, nameEnd + S(16), y + rh}, k, mark == L'●' ? g.font : g.bold, DT_CENTER);
        }
        Text(p.dc, Label(e), {x0 + iw + S(8), y, nameEnd, y + rh}, c, g.font);  // the colours say enough
        if (e.isParent()) continue;
        for (int k = W::Name + 1; k < W::kCols; ++k) {
            if (!columns.Shows(k) || ed.right[k] <= 0 || ed.left[k] >= w) continue;  // out of view when scrolled
            std::wstring s = CellText(e, k);
            if (!s.empty()) Text(p.dc, s, {ed.left[k], y, ed.right[k] - pad, y + rh}, dim, g.font, align(k));
        }
    }
    PaintBand(p.dc, p.rc);
}

LRESULT CALLBACK FileList::Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCREATE) {
        auto* self = (FileList*)((CREATESTRUCTW*)l)->lpCreateParams;
        self->hwnd_ = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)self);
    }
    auto* self = (FileList*)GetWindowLongPtrW(h, GWLP_USERDATA);
    return self ? self->Handle(m, w, l) : DefWindowProcW(h, m, w, l);
}

LRESULT FileList::Handle(UINT m, WPARAM w, LPARAM l) {
    switch (m) {
        case WM_PAINT: Paint(); return 0;
        case WM_THUMB: if (thumb_) InvalidateRect(hwnd_, nullptr, FALSE); return 0;
        case WM_DESTROY: WantThumbs(hwnd_, {}, 0); break;
        case WM_ERASEBKGND: return 1;
        case WM_SIZE: UpdateScroll(); InvalidateRect(hwnd_, nullptr, FALSE); return 0;
        case WM_GETDLGCODE: return DLGC_WANTARROWS | DLGC_WANTCHARS;
        case WM_SETFOCUS: if (onFocus) onFocus(); return 0;
        case WM_END_RENAME:  // 0: give up, 1: Enter, 2: the focus went elsewhere in the window
            if (!edit_ || (HWND)l != edit_ || (w == 2 && GetFocus() == edit_)) return 0;
            if (w) TryRename(w == 2);
            else EndRename(false);
            return 0;
        case WM_COMMAND: if (edit_ && (HWND)l == edit_ && HIWORD(w) == EN_CHANGE) HideProblem(); return 0;
        case WM_DRAWITEM: {
            auto* d = (DRAWITEMSTRUCT*)l;
            if (d->hwndItem != problem_) break;
            RECT r = d->rcItem;
            Fill(d->hDC, r, g.th.accent);
            InflateRect(&r, -std::max(1, S(1)), -std::max(1, S(1)));
            Fill(d->hDC, r, g.th.surface);
            r = d->rcItem;
            InflateRect(&r, -S(6), -S(4));
            const std::wstring why = TypedName(problem_);
            SetBkMode(d->hDC, TRANSPARENT);
            SetTextColor(d->hDC, g.th.text);
            HGDIOBJ f = SelectObject(d->hDC, g.font);
            DrawTextW(d->hDC, why.c_str(), -1, &r, DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX);
            SelectObject(d->hDC, f);
            return TRUE;
        }
        case WM_CTLCOLOREDIT:
            SetTextColor((HDC)w, g.th.text);
            SetBkColor((HDC)w, g.th.surface);
            SetDCBrushColor((HDC)w, g.th.surface);
            return (LRESULT)GetStockObject(DC_BRUSH);

        case WM_VSCROLL: {
            SCROLLINFO si{sizeof si, SIF_ALL, 0, 0, 0, 0, 0};
            GetBar(hwnd_, SB_VERT, si);
            int t = top_;
            switch (LOWORD(w)) {
                case SB_LINEUP: --t; break;
                case SB_LINEDOWN: ++t; break;
                case SB_PAGEUP: t -= Visible(); break;
                case SB_PAGEDOWN: t += Visible(); break;
                case SB_THUMBTRACK: t = si.nTrackPos; break;  // 32-bit, unlike HIWORD(w)
                case SB_TOP: t = 0; break;
                case SB_BOTTOM: t = Cells().Lines(); break;
            }
            ScrollTo(t);
            return 0;
        }
        case WM_HSCROLL: {
            SCROLLINFO si{sizeof si, SIF_ALL, 0, 0, 0, 0, 0};
            GetBar(hwnd_, SB_HORZ, si);
            switch (LOWORD(w)) {
                case SB_LINELEFT: ScrollSide(left_ - S(40)); break;
                case SB_LINERIGHT: ScrollSide(left_ + S(40)); break;
                case SB_PAGELEFT: ScrollSide(left_ - (int)si.nPage); break;
                case SB_PAGERIGHT: ScrollSide(left_ + (int)si.nPage); break;
                case SB_THUMBTRACK: ScrollSide(si.nTrackPos); break;
            }
            return 0;
        }
        case WM_MOUSEHWHEEL: ScrollSide(left_ + MulDiv(GET_WHEEL_DELTA_WPARAM(w), S(80), WHEEL_DELTA)); return 0;
        case WM_MOUSEWHEEL: {
            if (!thumb_ && (w & MK_SHIFT)) { ScrollSide(left_ - MulDiv(GET_WHEEL_DELTA_WPARAM(w), S(80), WHEEL_DELTA)); return 0; }
            UINT lines = 3;
            SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
            if (thumb_ && (w & MK_CONTROL)) {
                zoom_ += GET_WHEEL_DELTA_WPARAM(w);
                int n = zoom_ / WHEEL_DELTA;
                zoom_ -= n * WHEEL_DELTA;
                if (n && onZoom) onZoom(n);
                return 0;
            }
            int per = lines == WHEEL_PAGESCROLL ? Visible() : thumb_ ? 1 : (int)lines;
            wheel_ += GET_WHEEL_DELTA_WPARAM(w) * per;
            int n = wheel_ / WHEEL_DELTA;
            wheel_ -= n * WHEEL_DELTA;
            if (n) ScrollTo(top_ - n);
            return 0;
        }
        case WM_CONTEXTMENU: {
            POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            int i = cursor_;
            if (l == -1) {  // from the keyboard: at the cursor row
                if (!items_.empty()) MoveCursor(cursor_, false);
                RECT c = CellRect(cursor_);
                p = {c.left + S(36), thumb_ ? (c.top + c.bottom) / 2 : c.bottom};
                ClientToScreen(hwnd_, &p);
            } else {
                POINT c = p;
                ScreenToClient(hwnd_, &c);
                if (c.y >= 0 && c.y < HeadH()) { HeadMenu(p); return 0; }
                i = HitRow(c.x, c.y);
            }
            bool background = i < 0 || i >= (int)items_.size() || items_[i].isParent();
            if (onMenu) onMenu(p, background);
            return 0;
        }
        case WM_SETCURSOR: {
            POINT c;
            GetCursorPos(&c);
            ScreenToClient(hwnd_, &c);
            if (LOWORD(l) != HTCLIENT || HeadLine(c.x, c.y) < 0) break;
            SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
            return TRUE;
        }
        case WM_CAPTURECHANGED: sizing_ = -1; EndBand(true); if (right_.from >= 0) EndRight(false); return 0;
        case WM_RBUTTONUP:
            if (right_.from < 0) break;  // the menu, from Windows
            EndRight(true);
            return 0;
        case WM_LBUTTONUP:
            if (sizing_ >= 0) { ReleaseCapture(); return 0; }
            pressed_ = false;
            EndBand(true);
            if (clearOnUp_) { clearOnUp_ = false; ClearMarks(); Changed(); }
            if (renameOnUp_) SetTimer(hwnd_, TIMER_RENAME, GetDoubleClickTime() + 50, nullptr);
            renameOnUp_ = false;
            return 0;
        case WM_TIMER:
            if (w == TIMER_BAND) {
                POINT p;
                RECT r;
                GetCursorPos(&p);
                ScreenToClient(hwnd_, &p);
                GetClientRect(hwnd_, &r);
                int out = p.y < HeadH() ? p.y - HeadH() : p.y >= r.bottom ? p.y - (int)r.bottom + 1 : 0;
                if (!out || band_ != Banding) return 0;
                ScrollTo(top_ + (out < 0 ? -1 : 1) * std::min(thumb_ ? 1 : 5, 1 + std::abs(out) / S(20)));  // faster further away
                DragBand(p);
                return 0;
            }
            if (w == TIMER_HOLD) {  // held long enough: the menu after all, for the row that was pressed
                if (right_.from < 0 || right_.dragging) { KillTimer(hwnd_, TIMER_HOLD); return 0; }
                if (GetTickCount64() - right_.since < kHoldMs) { InvalidateRect(hwnd_, nullptr, FALSE); return 0; }  // fills on
                // With other rows marked, the menu is for all of them; the row held is one of them as well.
                if (int i = right_.from; i < (int)items_.size() && !items_[i].marked &&
                                         std::any_of(items_.begin(), items_.end(), [](auto& e) { return e.marked; })) {
                    items_[i].marked = true;
                    Changed();
                }
                EndRight(false);
                InvalidateRect(hwnd_, nullptr, FALSE);
                POINT p;
                GetCursorPos(&p);
                if (onMenu) onMenu(p, false);
                return 0;
            }
            if (w != TIMER_RENAME) break;
            KillTimer(hwnd_, TIMER_RENAME);
            if (GetFocus() == hwnd_) BeginRename();
            return 0;
        case WM_KILLFOCUS: CancelSlowClick(); return 0;
        case WM_MOUSEACTIVATE:  // the click that brings HDir to the front only does that
            activating_ = GetActiveWindow() != GetAncestor(hwnd_, GA_ROOT);
            break;
        case WM_MOUSEMOVE: {
            if (sizing_ >= 0) {
                columns = sizedFrom_.Drag(sizing_, MulDiv(GET_X_LPARAM(l) - press_.x, 96, (int)g.dpi), sizedIn_);
                MetricsChanged();
                return 0;
            }
            if (band_) { DragBand({GET_X_LPARAM(l), GET_Y_LPARAM(l)}); return 0; }
            if (right_.from >= 0 && (w & MK_RBUTTON)) {  // dragged over other rows: they all take the new state of the first
                int i = std::clamp(HitRow(GET_X_LPARAM(l), GET_Y_LPARAM(l)), -1, (int)items_.size() - 1);
                if (i < 0 || i == right_.last) return 0;
                if (!right_.dragging) {
                    right_.dragging = true;
                    KillTimer(hwnd_, TIMER_HOLD);
                    right_.to = !items_[right_.from].marked;
                }
                for (int k = std::min(i, right_.last); k <= std::max(i, right_.last); ++k)
                    if (!items_[k].isParent()) items_[k].marked = right_.to;
                right_.last = cursor_ = i;
                Changed();
                return 0;
            }
            if (pressed_ && (w & MK_LBUTTON) &&
                (std::abs(GET_X_LPARAM(l) - press_.x) > GetSystemMetrics(SM_CXDRAG) || std::abs(GET_Y_LPARAM(l) - press_.y) > GetSystemMetrics(SM_CYDRAG))) {
                pressed_ = clearOnUp_ = renameOnUp_ = false;
                if (onDrag && !Selected().empty()) onDrag();
                return 0;
            }
            int i = HitRow(GET_X_LPARAM(l), GET_Y_LPARAM(l));
            if (i != hot_) { hot_ = i; InvalidateRect(hwnd_, nullptr, FALSE); }
            TRACKMOUSEEVENT tm{sizeof tm, TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&tm);
            return 0;
        }
        case WM_MOUSELEAVE: hot_ = -1; InvalidateRect(hwnd_, nullptr, FALSE); return 0;

        case WM_RBUTTONDBLCLK:  // a quick second right click, as a click of its own
            if (!g.rightSelects) break;
            m = WM_RBUTTONDOWN;
            [[fallthrough]];
        case WM_XBUTTONDOWN:
        case WM_RBUTTONDOWN:
        case WM_LBUTTONDOWN: {
            bool ready = GetFocus() == hwnd_ && !activating_;
            activating_ = false;
            CancelSlowClick();
            SetFocus(hwnd_);
            int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
            if (m == WM_XBUTTONDOWN) break;
            if (m == WM_RBUTTONDOWN && g.rightSelects && y >= HeadH()) {
                int i = HitRow(x, y);
                if (i >= 0 && !items_[i].isParent()) {  // marks it once let go; held, it opens the menu
                    EndBand(true);
                    right_ = {i, i, false, false, GetTickCount64()};
                    cursor_ = anchor_ = i;
                    SetCapture(hwnd_);
                    SetTimer(hwnd_, TIMER_HOLD, 16, nullptr);
                    Changed();
                    return 0;
                }
            }
            if (y < HeadH()) {
                if (m != WM_LBUTTONDOWN || !onSort) return 0;
                RECT r;
                GetClientRect(hwnd_, &r);
                if (int line = HeadLine(x, y); line >= 0) {
                    sizing_ = line;
                    sizedFrom_ = columns;
                    press_ = {x, y};
                    sizedIn_ = MulDiv(r.right, 96, (int)g.dpi);
                    SetCapture(hwnd_);
                    return 0;
                }
                Edges e = Columns(r.right);
                x += HeadGap();
                for (int k = 0; k < core::ColumnWidths::kCols; ++k)
                    if (columns.Shows(k) && x >= e.left[k] && x < e.right[k]) { onSort(k == core::ColumnWidths::Name ? SortBy::Name : SortOf(k)); break; }
                return 0;
            }
            int i = HitRow(x, y);
            bool ctrl = w & MK_CONTROL, shift = w & MK_SHIFT;
            EndBand(true);
            // As in Explorer: what is marked already, or pressed on its name, is dragged itself.
            if (m == WM_LBUTTONDOWN && !items_.empty() && (i < 0 || items_[i].isParent() || (!items_[i].marked && !OnItem(i, {x, y})))) {
                band_ = BandReady;
                press_ = {x, y};
                bandFrom_ = ToContent(press_);
                bandAdds_ = shift;
                bandFlips_ = ctrl && !shift;
                bandWas_.resize(items_.size());
                for (size_t k = 0; k < items_.size(); ++k) bandWas_[k] = items_[k].marked;
                SetCapture(hwnd_);
            }
            if (i < 0) { if (m == WM_LBUTTONDOWN && !ctrl && !shift) { ClearMarks(); Changed(); } return 0; }
            pressed_ = m == WM_LBUTTONDOWN;
            press_ = {x, y};
            clearOnUp_ = false;
            if (shift) {
                cursor_ = i;
                MarkRange(anchor_, i);
            } else if (ctrl) {
                // Click, then Ctrl+click: both end up marked, as in Explorer.
                bool any = std::any_of(items_.begin(), items_.end(), [](auto& e) { return e.marked; });
                if (!any && clicked_ && cursor_ != i) Toggle(cursor_);
                Toggle(i);
                cursor_ = anchor_ = i;
            } else {
                if (ready && m == WM_LBUTTONDOWN && i == cursor_ && !folder.empty() && !items_[i].isParent() && OnName(i, {x, y}))
                    renameOnUp_ = std::none_of(items_.begin(), items_.end(), [&](auto& e) { return e.marked && &e != &items_[i]; });
                // Pressing on a marked row may start a drag of all marked ones; a plain click clears them.
                if (!items_[i].marked) ClearMarks();
                else clearOnUp_ = m == WM_LBUTTONDOWN;
                cursor_ = anchor_ = i;
                clicked_ = true;
            }
            Changed();
            return 0;
        }
        case WM_MBUTTONDOWN:
            if (int i = HitRow(GET_X_LPARAM(l), GET_Y_LPARAM(l)); i >= 0 && onOpenTab) onOpenTab(i);
            return 0;
        case WM_LBUTTONDBLCLK: {
            if (int line = HeadLine(GET_X_LPARAM(l), GET_Y_LPARAM(l)); line >= 0) {  // that column fitted to what it shows
                columns = columns.Fit(line, Wanted(line));
                MetricsChanged();
                return 0;
            }
            if (GET_Y_LPARAM(l) < HeadH()) return Handle(WM_LBUTTONDOWN, w, l);
            int i = HitRow(GET_X_LPARAM(l), GET_Y_LPARAM(l));
            pressed_ = false;
            CancelSlowClick();
            if (i >= 0 && onOpen) onOpen(i);
            return 0;
        }

        case WM_CHAR:
            if (w > L' ' && !items_.empty()) Find((wchar_t)w);
            return 0;
        case WM_KEYDOWN: {
            CancelSlowClick();
            if (band_ == Banding) { if (w == VK_ESCAPE) EndBand(false); return 0; }
            if (w == VK_ESCAPE) {
                bool any = std::any_of(items_.begin(), items_.end(), [](auto& e) { return e.marked; });
                ClearMarks();
                Changed();
                if (!any && onEscape) onEscape();
                return 0;
            }
            if (items_.empty()) break;
            bool shift = GetKeyState(VK_SHIFT) < 0, ctrl = GetKeyState(VK_CONTROL) < 0;
            switch (w) {
                case VK_LEFT: case VK_RIGHT:
                    if (!thumb_) { ScrollSide(left_ + (w == VK_LEFT ? -S(40) : S(40))); return 0; }
                    MoveCursor(Cells().Move(cursor_, w == VK_LEFT ? -1 : 1, 0), shift);
                    return 0;
                case VK_UP: MoveCursor(Cells().Move(cursor_, 0, -1), shift); return 0;
                case VK_DOWN: MoveCursor(Cells().Move(cursor_, 0, 1), shift); return 0;
                case VK_PRIOR: MoveCursor(Cells().Move(cursor_, 0, -Visible()), shift); return 0;
                case VK_NEXT: MoveCursor(Cells().Move(cursor_, 0, Visible()), shift); return 0;
                case VK_HOME: MoveCursor(0, shift); return 0;
                case VK_END: MoveCursor((int)items_.size() - 1, shift); return 0;
                case VK_INSERT: Toggle(cursor_); MoveCursor(cursor_ + 1, false); return 0;
                case VK_SPACE: {
                    Toggle(cursor_);
                    Changed();
                    const auto& e = items_[cursor_];
                    if (e.marked && e.isDir() && onMeasure) onMeasure({e.name});
                    return 0;
                }
                case VK_RETURN: if (onOpen) onOpen(cursor_); return 0;
                case 'A':
                    if (!ctrl) break;
                    for (auto& e : items_) e.marked = !e.isParent();
                    Changed();
                    return 0;
            }
            break;
        }
    }
    return DefWindowProcW(hwnd_, m, w, l);
}

}  // namespace ui
