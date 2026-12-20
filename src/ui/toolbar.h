#pragma once
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "core/i18n.h"
#include "core/toolbar.h"
#include "ui/shell.h"
#include "ui/widgets.h"

namespace ui {

std::wstring ChooseProgram(HWND owner, const wchar_t* title);  // asks for a file; empty: cancelled

// The user's buttons in the top row of the main window, which owns and draws it. Buttons are moved by
// dragging, and changed with the right mouse button; the + at the end shows that there is such a menu.
class Toolbar {
public:
    struct Offer {  // a command that can be put on the bar
        const wchar_t* name;
        int id;
        core::Msg title, keys;
        core::Msg group;  // the heading it is offered under; empty: none, after the others
    };
    std::vector<Offer> offers;
    struct Fixed {  // a button of the main window before the bar, which can only be shown or hidden
        int id;
        core::Msg title, keys, group;
        bool standard = true, shown = true;  // standard: at the first start
        wchar_t glyph = 0;
    };
    std::vector<Fixed> fixed;
    core::ToolItems items;
    bool visible = true;
    std::function<void(int id)> onCommand;
    std::function<bool(int id)> isOn;                      // commands that are switched on
    struct Look {
        std::wstring tip;                  // empty: the name of the command
        bool left = false, off = false;    // left: the icon points there; off: cannot be used now
    };
    std::function<Look(int id)> look;                      // of commands that depend on the active panel
    std::function<void(const core::ToolItem&)> onOpen;     // a folder or a program
    std::function<void()> onEdit;                          // to be laid out again and saved

    void Attach(HWND parent);
    int Layout(int x, int y, int h, int right);  // returns where it ends
    void Paint(HDC dc);
    void UpdateLooks();  // after what look returns has changed
    void LoadIcons();  // of the programs, in the background; until then they have a plain one

    bool Down(POINT p);  // true: wants the mouse until Up or Cancel
    void Move(POINT p);
    void Up(POINT p);
    void Cancel();
    void Leave() { row_.MouseLeave(); }
    bool dragging() const { return dragging_; }

    bool DragOver(POINT p);  // files from outside: shows where they would go
    void DragLeave();
    void Drop(const Names& files);

    void Menu(POINT p, const RECT* button = nullptr, int fixedId = 0);  // button: the one it belongs to, instead of a point
    std::wstring NameOf(const core::ToolItem& t) const;
    RECT RectOf(int id) const;  // of the button of a command; empty: it is not shown

private:
    const Offer* OfferOf(const core::ToolItem& t) const;
    size_t SlotAt(int x) const;
    int ItemAt(POINT p) const;
    void Run(size_t i);
    void Dress(Button& b) const;
    void Overflow();
    void Insert(size_t at, core::ToolItem t);
    void EditText(size_t i, bool args);
    void PickProgram(size_t at);
    void ChooseCommands(size_t at, RECT button);
    void Redraw();
    HBITMAP Picture(const std::wstring& name);
    HBITMAP Picture(const Offer& o) { return Picture(o.name + std::wstring(look(o.id).left ? L"-left" : L"")); }

    HWND hwnd_ = nullptr;
    ButtonRow row_;             // the ids are indexes into items, or kMore or kAdd
    std::vector<RECT> rects_;   // of each item, empty when it is not shown
    size_t hidden_ = 0;         // the first item without room
    RECT area_{};
    int pressed_ = -1;
    POINT start_{};
    size_t slot_ = 0;
    std::map<std::wstring, HBITMAP> pictures_;  // drawn by HDir itself, pictureSize_ pixels wide
    int pictureSize_ = 0;
    bool dragging_ = false, marker_ = false, icons_ = false;
};

}  // namespace ui
