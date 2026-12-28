#pragma once
#include <string>
#include <vector>

#include "ui/app.h"

namespace ui {

class ToolWindow;

// The window that all comparisons share. Each is a child window of it that fills it; with two or more, there are tabs
// above them, which work as those of a panel. It is there as long as there is a comparison.
class ToolTabs {
public:
    static ToolTabs& Get(int w, int h);          // made when there is none, that large and not yet shown
    static ToolTabs* Now() { return one_; }      // null: there is none
    HWND hwnd() const { return hwnd_; }
    void Add(ToolWindow* p);                     // to the front, unless a question of another one is waiting
    void Raise(ToolWindow* p, bool force);       // force: also while a question is waiting
    void Close(ToolWindow* p);                   // asks about what has not been saved
    void Changed(ToolWindow* p);                 // its title
    void Step(int by);                           // to the next tab, or the one before
    void Restyle(UINT oldDpi);
    void Arrange();

private:
    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT Handle(UINT, WPARAM, LPARAM);
    int Find(const ToolWindow* p) const;         // -1: it is gone
    void Show(int i);
    void CloseOthers(ToolWindow* p);
    bool MayClose();
    void Menu(int i);
    void Paint();
    void Tips();
    void Drag(int x);
    int TabAt(POINT p) const;
    RECT CloseRect(int i) const;
    int StripH() const;                          // 0 with a single comparison
    ToolWindow* Open() const { return open_ >= 0 && open_ < (int)pages_.size() ? pages_[open_] : nullptr; }

    static inline ToolTabs* one_ = nullptr;
    HWND hwnd_ = nullptr, tips_ = nullptr;
    size_t tipped_ = 0;                          // how many tabs have a tip
    std::vector<ToolWindow*> pages_;
    std::vector<RECT> rects_;
    int open_ = -1, hot_ = -1;
    bool hotClose_ = false, drag_ = false;
};

}  // namespace ui
