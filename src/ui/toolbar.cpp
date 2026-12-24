#include "ui/toolbar.h"

#include <commdlg.h>

#include <algorithm>
#include <climits>
#include <cstring>

#include "core/icon_art.h"
#include "core/move_item.h"
#include "core/path_util.h"
#include "ui/dialog.h"
#include "ui/list_menu.h"
#include "ui/thumbs.h"

namespace ui {
using namespace core;

constexpr int kMore = INT_MAX, kAdd = INT_MAX - 1;
constexpr int kIcon = 20;  // the width of the icons

static std::wstring Escaped(std::wstring s) {  // for menus
    for (size_t i = 0; (i = s.find(L'&', i)) != std::wstring::npos; i += 2) s.insert(i, 1, L'&');
    return s;
}

void Toolbar::Attach(HWND parent) {
    hwnd_ = parent;
    row_.Attach(parent);
}

const Toolbar::Offer* Toolbar::OfferOf(const ToolItem& t) const {
    if (t.kind == ToolItem::Command)
        for (auto& o : offers) if (t.target == o.name) return &o;
    return nullptr;
}

std::wstring Toolbar::NameOf(const ToolItem& t) const {
    if (!t.label.empty()) return t.label;
    if (const Offer* o = OfferOf(t)) return Tr(o->title);
    std::wstring s = LeafName(t.target);
    size_t dot = s.rfind(L'.');
    return t.kind == ToolItem::Program && dot != std::wstring::npos && dot > 0 ? s.substr(0, dot) : s;
}

// ---- Appearance ----

void Toolbar::Dress(Button& b) const {
    const ToolItem& t = items[(size_t)b.id];
    b.tip = NameOf(t);
    const Offer* o = OfferOf(t);
    if (!o) { b.tip += L" — " + t.target; return; }
    const Look k = look(o->id);
    b.enabled = !k.off;
    if (!k.tip.empty() && (t.label.empty() || k.off)) b.tip = k.tip;  // a name given by the user stays
    if (!o->keys.empty() && !k.off) b.tip = Tip(b.tip, Tr(o->keys));
}

void Toolbar::UpdateLooks() {
    for (Button& b : row_.items) if (b.id != kMore && b.id != kAdd) Dress(b);
    row_.UpdateTips();
    Redraw();
}

int Toolbar::Layout(int x, int y, int h, int right) {
    row_.items.clear();
    rects_.assign(items.size(), RECT{});
    hidden_ = items.size();
    area_ = {x, y, x, y + h};
    if (!visible) { row_.UpdateTips(); return x; }

    std::vector<int> w(items.size());
    int total = 0;
    bool apart = true;  // nothing to separate yet: such a line is not shown
    HDC dc = GetDC(hwnd_);
    for (size_t i = 0; i < items.size(); ++i) {
        const ToolItem& t = items[i];
        if (t.kind == ToolItem::Separator) w[i] = apart ? 0 : S(11);
        else if (t.kind != ToolItem::Command || OfferOf(t))
            w[i] = t.showName ? std::min(S(150), S(44) + TextWidth(dc, NameOf(t), g.font)) : h + S(4);
        if (w[i]) apart = t.kind == ToolItem::Separator;
        total += w[i];
    }
    ReleaseDC(hwnd_, dc);
    right -= h + S(4);  // for the button that adds others
    bool more = x + total > right;
    if (more) right -= h + S(4);
    for (size_t i = 0; i < items.size(); ++i) {
        if (more && x + w[i] > right) { hidden_ = i; break; }
        if (!w[i]) continue;
        const ToolItem& t = items[i];
        rects_[i] = {x, y, x + w[i] - (t.kind == ToolItem::Separator ? 0 : S(2)), y + h};
        x += w[i];
        if (t.kind == ToolItem::Separator) continue;
        Button b{(int)i, 0, t.showName ? NameOf(t) : L"", NameOf(t), rects_[i]};
        Dress(b);
        row_.items.push_back(std::move(b));
    }
    if (more) {
        row_.items.push_back({kMore, 0xE712, L"", Tr(L"More tools"), {x, y, x + h + S(2), y + h}});
        x += h + S(4);
    }
    row_.items.push_back({kAdd, 0xE710, L"", Tr(L"Toolbar settings"), {x, y, x + h + S(2), y + h}});
    x += h + S(4);
    area_.right = x;
    row_.UpdateTips();
    return x;
}

void Toolbar::Paint(HDC dc) {
    if (!visible) return;
    std::vector<Entry> entries;
    std::vector<ThumbWish> wishes;
    std::vector<Button*> who;
    entries.reserve(row_.items.size());
    for (Button& b : row_.items) {
        if (b.id == kAdd) b.tint = g.th.dim;  // to stand back behind the tools
        if (b.id == kMore || b.id == kAdd) continue;
        const ToolItem& t = items[(size_t)b.id];
        const Offer* o = OfferOf(t);
        if (o) b.checked = isOn(o->id);
        b.picture = o ? Picture(*o) : Picture(t.kind == ToolItem::Folder ? L"folder" : t.pass ? L"program" : L"document");
        b.size = {BarSize(kIcon), BarSize(kIcon)};
        if (t.kind != ToolItem::Program || !icons_) continue;
        Entry e;
        e.name = LeafName(t.target);
        entries.push_back(e);
        wishes.push_back({t.target, &entries.back()});
        who.push_back(&b);
    }
    if (icons_) {
        auto got = WantThumbs(hwnd_, wishes, BarSize(kIcon));
        for (size_t i = 0; i < got.size(); ++i)
            if (got[i] && got[i]->bmp) {
                who[i]->picture = got[i]->bmp;
                who[i]->size = {got[i]->w, got[i]->h};
            }
    }
    row_.Paint(dc);
    for (size_t i = 0; i < items.size(); ++i) {
        const RECT& r = rects_[i];
        if (items[i].kind != ToolItem::Separator || r.right <= r.left) continue;
        int x = (r.left + r.right) / 2 - S(1);
        Fill(dc, {x, r.top + S(6), x + std::max(1, S(1)), r.bottom - S(6)}, g.th.border);
        if (Classic()) Fill(dc, {x + std::max(1, S(1)), r.top + S(6), x + 2 * std::max(1, S(1)), r.bottom - S(6)}, RGB(255, 255, 255));
    }
    if (marker_) {
        int x = area_.left;
        for (size_t i = 0; i < slot_ && i < rects_.size(); ++i)
            if (rects_[i].right > rects_[i].left) x = rects_[i].right + (items[i].kind == ToolItem::Separator ? 0 : S(2));
        x = std::max((int)area_.left, x - S(2));
        Fill(dc, {x, area_.top + S(3), x + S(2), area_.bottom - S(3)}, g.th.accent);
    }
}

HBITMAP Toolbar::Picture(const std::wstring& name) {
    int px = BarSize(kIcon);
    if (px != pictureSize_) {
        for (auto& p : pictures_) if (p.second) DeleteObject(p.second);
        pictures_.clear();
        pictureSize_ = px;
    }
    auto [it, fresh] = pictures_.emplace(name, nullptr);
    if (!fresh) return it->second;
    auto pixels = DrawIcon(name, px);
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), px, -px, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    void* bits = nullptr;
    if (!pixels.empty()) it->second = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (it->second) memcpy(bits, pixels.data(), pixels.size() * 4);
    return it->second;
}

void Toolbar::LoadIcons() {
    icons_ = true;
    Redraw();
}

void Toolbar::Redraw() { InvalidateRect(hwnd_, nullptr, FALSE); }

// ---- Mouse ----

int Toolbar::ItemAt(POINT p) const {
    for (size_t i = 0; i < rects_.size(); ++i) if (PtInRect(&rects_[i], p)) return (int)i;
    return -1;
}

size_t Toolbar::SlotAt(int x) const {
    size_t slot = 0;
    for (size_t i = 0; i < rects_.size(); ++i)
        if (rects_[i].right > rects_[i].left && x >= (rects_[i].left + rects_[i].right) / 2) slot = i + 1;
    return slot;
}

bool Toolbar::Down(POINT p) {
    const Button* b = row_.Hit(p);
    row_.Press(p);
    if (b && b->id == kMore) { Overflow(); return false; }
    if (b && b->id == kAdd) { const RECT r = b->rc; Menu({}, &r); return false; }
    pressed_ = ItemAt(p);
    start_ = p;
    return pressed_ >= 0;
}

void Toolbar::Move(POINT p) {
    if (pressed_ < 0) return row_.MouseMove(p);
    if (!dragging_ && std::abs(p.x - start_.x) < GetSystemMetricsForDpi(SM_CXDRAG, g.dpi) * 2) return;
    dragging_ = marker_ = true;
    slot_ = SlotAt(p.x);
    Redraw();
}

void Toolbar::Up(POINT p) {
    int i = pressed_;
    bool moved = dragging_;
    size_t slot = slot_;
    ReleaseCapture();  // calls Cancel
    if (i < 0 || (size_t)i >= items.size()) return;
    if (!moved) { if (ItemAt(p) == i) Run((size_t)i); }
    else if (p.y > area_.top - S(40) && p.y < area_.bottom + S(40) && MoveItem(items, (size_t)i, slot)) onEdit();
}

void Toolbar::Cancel() {
    if (dragging_) Redraw();
    pressed_ = -1;
    dragging_ = marker_ = false;
}

RECT Toolbar::RectOf(int id) const {
    for (size_t i = 0; i < items.size() && i < rects_.size(); ++i)
        if (const Offer* o = OfferOf(items[i]); o && o->id == id) return rects_[i];
    return {};
}

void Toolbar::Run(size_t i) {
    const ToolItem t = items[i];  // a copy: what it opens may change the list
    if (const Offer* o = OfferOf(t)) {
        if (!look(o->id).off) onCommand(o->id);
    }
    else if (t.kind == ToolItem::Folder || t.kind == ToolItem::Program) onOpen(t);
}

void Toolbar::Overflow() {
    HMENU m = CreatePopupMenu();
    bool any = false;
    for (size_t i = hidden_; i < items.size(); ++i) {
        const Offer* o = OfferOf(items[i]);
        if (items[i].kind == ToolItem::Command && !o) continue;
        if (items[i].kind == ToolItem::Separator) {
            if (any && i + 1 < items.size()) AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
            continue;
        }
        any = true;
        AppendMenuW(m, MF_STRING | (o && isOn(o->id) ? MF_CHECKED : 0) | (o && look(o->id).off ? MF_GRAYED : 0), i + 1,
                    (o && !o->keys.empty() ? Keyed(Escaped(NameOf(items[i])), Tr(o->keys)) : Escaped(NameOf(items[i]))).c_str());
    }
    int id = ButtonMenu(m, hwnd_, hwnd_, row_.Find(kMore)->rc, TPM_RIGHTALIGN);
    DestroyMenu(m);
    if (id) Run((size_t)id - 1);
}

// ---- Files dropped on it ----

bool Toolbar::DragOver(POINT p) {
    if (!visible || items.size() >= kMaxTools) return false;
    slot_ = SlotAt(p.x);
    marker_ = true;
    Redraw();
    return true;
}

void Toolbar::DragLeave() {
    marker_ = false;
    Redraw();
}

void Toolbar::Drop(const Names& files) {
    size_t at = std::min(slot_, items.size()), n = 0;
    for (auto& f : files) {
        if (items.size() >= kMaxTools) break;
        DWORD a = GetFileAttributesW(ToApiPath(f).c_str());
        items.insert(items.begin() + (ptrdiff_t)(at + n++), ToolFor(f, a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)));
    }
    if (!n) return;
    onEdit();
    ShowStatus(n == 1 ? Tr(L"Added to the toolbar: {0}", NameOf(items[at])) : Tr(L"Added {0} {0:item|items} to the toolbar.", n));
}

// ---- Editing ----

void Toolbar::Insert(size_t at, ToolItem t) {
    if (items.size() >= kMaxTools) return ShowStatus(Tr(L"The toolbar cannot hold more than 100 items."));
    items.insert(items.begin() + (ptrdiff_t)std::min(at, items.size()), std::move(t));
    onEdit();
}

void Toolbar::EditText(size_t i, bool args) {
    Dialog d;
    d.title = args ? Tr(L"Arguments") : Tr(L"Name of the button");
    d.text = args ? Tr(L"Arguments for the program. They may be empty.\n\n{files}  the selected files go here (or else at the end)\n{folder}  the open folder")
                  : Tr(L"Leave it empty for the original name.") + (L"\n" + items[i].target);
    d.hasInput = true;
    d.input = args ? items[i].args : NameOf(items[i]);
    if (args) {
        d.check = Tr(L"Pass the selected files");
        d.checked = items[i].pass;
    }
    d.buttons = {{IDOK, Tr(L"OK")}, {IDCANCEL, Tr(L"Cancel")}};
    if (RunDialog(hwnd_, d) != IDOK) return;
    std::wstring s = d.input;
    s.erase(0, s.find_first_not_of(L' '));
    s.erase(s.find_last_not_of(L' ') + 1);
    ToolItem& t = items[i];
    if (args) {
        t.args = s;
        t.pass = d.checked;
    } else {
        t.label.clear();
        if (s != NameOf(t)) t.label = s;
    }
    onEdit();
}

std::wstring ChooseProgram(HWND owner, const wchar_t* title) {
    std::wstring file(32768, L'\0');
    OPENFILENAMEW o{};
    o.lStructSize = sizeof o;
    o.hwndOwner = owner;
    std::wstring types = FileTypes({{Tr(L"Programs"), L"*.exe;*.com;*.bat;*.cmd;*.lnk"}, {Tr(L"All files"), L"*.*"}});
    o.lpstrFilter = types.c_str();
    o.lpstrFile = file.data();
    o.nMaxFile = (DWORD)file.size();
    o.lpstrTitle = title;
    o.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR | OFN_NODEREFERENCELINKS;
    return GetOpenFileNameW(&o) ? file.c_str() : L"";
}

void Toolbar::PickProgram(size_t at) {
    std::wstring file = ChooseProgram(hwnd_, Tr(L"Choose a program for the toolbar"));
    if (!file.empty()) Insert(at, ToolFor(file, false));
}

void Toolbar::Menu(POINT p, const RECT* button, int fixedId) {
    enum { NAME = 1, SHOWNAME, PASS, ARGS, REMOVE, HIDE, COMMANDS, PROGRAM, SEPARATOR, RESET, VISIBLE };
    row_.MouseLeave();
    int i = visible ? ItemAt(p) : -1;
    size_t at = i < 0 ? items.size() : (size_t)i + 1;  // new ones go after the one clicked
    HMENU m = CreatePopupMenu();
    // Each item has a key, the same in every language. Pressing it chooses the item.
    auto put = [&](int id, wchar_t key, const std::wstring& s, bool on = false) {
        AppendKeyed(m, MF_STRING | (on ? MF_CHECKED : 0), (UINT_PTR)id, s, key);
    };
    if (i >= 0) {
        const ToolItem& t = items[(size_t)i];
        if (t.kind != ToolItem::Separator) {
            put(SHOWNAME, L'N', Tr(L"Show the name beside the icon"), t.showName);
            put(NAME, L'R', std::wstring(Tr(L"Change the name")) + L"…");
        }
        if (t.kind == ToolItem::Program) {
            put(PASS, L'F', Tr(L"Pass the selected files"), t.pass);
            put(ARGS, L'A', std::wstring(Tr(L"Arguments")) + L"…");
        }
        put(REMOVE, L'D', t.kind == ToolItem::Separator ? Tr(L"Remove the separator") : Tr(L"Remove from the toolbar"));
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    }
    const auto own = std::find_if(fixed.begin(), fixed.end(), [&](auto& f) { return f.id == fixedId; });
    if (own != fixed.end()) {
        put(HIDE, L'D', Tr(L"Remove from the toolbar"));
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        at = 0;  // beside it
    }
    if (visible) {
        put(COMMANDS, L'C', std::wstring(Tr(L"Add a command")) + L"…");
        put(PROGRAM, L'P', std::wstring(Tr(L"Add a program")) + L"…");
        put(SEPARATOR, L'S', Tr(L"Add a separator"));
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        put(RESET, L'B', std::wstring(Tr(L"Reset the toolbar")) + L"…");
    }
    put(VISIBLE, L'V', Tr(L"Show the toolbar"), visible);
    if (visible && i < 0 && own == fixed.end() && !items.empty()) {
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendKeyed(m, MF_STRING | MF_GRAYED, 0, Tr(L"To remove a button, right-click it"), 0);
    }
    const POINT here = p;
    ClientToScreen(hwnd_, &p);
    int id = button ? ButtonMenu(m, hwnd_, hwnd_, *button) : TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, hwnd_, nullptr);
    DestroyMenu(m);
    switch (id) {
        case 0: return;
        case NAME: return EditText((size_t)i, false);
        case ARGS: return EditText((size_t)i, true);
        case SHOWNAME: items[(size_t)i].showName ^= true; break;
        case PASS: items[(size_t)i].pass ^= true; break;
        case REMOVE: RemoveTool(items, (size_t)i); break;
        case HIDE: own->shown = false; break;
        case COMMANDS: return ChooseCommands(at, button ? *button : RECT{here.x, here.y, here.x, here.y});
        case PROGRAM: return PickProgram(at);
        case SEPARATOR: return Insert(at, {});
        case RESET: {
            Dialog d;
            d.title = Tr(L"Toolbar");
            d.text = Tr(L"Puts the toolbar back to its first state. Buttons you added and the order you chose are lost.\nThe folders and programs themselves stay as they are.");
            d.buttons = {{IDOK, Tr(L"Reset")}, {IDCANCEL, Tr(L"Cancel")}};
            d.defaultId = IDCANCEL;
            if (RunDialog(hwnd_, d) != IDOK) return;
            items = DefaultTools();
            for (auto& f : fixed) f.shown = f.standard;
            break;
        }
        case VISIBLE: visible = !visible; break;
    }
    onEdit();
}

// All at one level, under the names of their menus. The list stays open, to add and remove several at once.
void Toolbar::ChooseCommands(size_t at, RECT button) {
    const bool add = button.right > button.left;  // it belongs to the +, which moves with each change
    HMENU m = CreatePopupMenu();
    const wchar_t* group = nullptr;
    constexpr int kFixed = 10000;  // the ids of those, after the others
    auto text = [](Msg title, Msg keys) { return keys.empty() ? std::wstring(Tr(title)) : Keyed(Tr(title), Tr(keys)); };
    for (size_t k = 0; k < fixed.size(); ++k) {
        const Fixed& f = fixed[k];
        if (!k) AppendMenuW(m, MF_STRING | MF_GRAYED, 0, Tr(f.group));
        AppendMenuW(m, MF_STRING | (f.shown ? MF_CHECKED : 0), kFixed + k, text(f.title, f.keys).c_str());
    }
    for (size_t k = 0; k < offers.size(); ++k) {
        const Offer& o = offers[k];
        bool on = std::any_of(items.begin(), items.end(), [&](auto& t) { return OfferOf(t) == &o; });
        if (!group || group != o.group.key) {
            if (k || !fixed.empty()) AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
            if (!o.group.empty()) AppendMenuW(m, MF_STRING | MF_GRAYED, 0, Tr(o.group));
            group = o.group.key;
        }
        AppendMenuW(m, MF_STRING | (on ? MF_CHECKED : 0), k + 1, text(o.title, o.keys).c_str());
    }
    ListMenu(m, hwnd_, hwnd_, button, 0, [&](int id) {
        if (id >= kFixed) {
            bool& shown = fixed[(size_t)(id - kFixed)].shown;
            shown = !shown;
            onEdit();
            if (add) button = row_.Find(kAdd)->rc;
            return shown;
        }
        ToolItem t;
        t.kind = ToolItem::Command;
        t.target = offers[(size_t)id - 1].name;
        auto there = [&] { return std::find_if(items.begin(), items.end(), [&](auto& i) { return i.kind == t.kind && i.target == t.target; }); };
        const size_t was = items.size(), where = (size_t)(there() - items.begin());
        if (RemoveCommand(items, t.target)) {
            if (where < at) at -= std::min(at, was - items.size());
            onEdit();
        } else {
            Insert(at, t);
            if (items.size() > was) ++at;  // the next one goes after it
        }
        if (add) button = row_.Find(kAdd)->rc;
        return there() != items.end();
    }, [&](int id) -> ListIcon {
        if (id >= kFixed) return {nullptr, fixed[(size_t)(id - kFixed)].glyph};
        return {Picture(offers[(size_t)id - 1])};
    }, S(800));  // not down to the taskbar
    DestroyMenu(m);
}

}  // namespace ui
