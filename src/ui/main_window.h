#pragma once
#include <span>
#include <string>

#include "core/panel_grid.h"
#include "ui/jobs.h"
#include "ui/panel.h"
#include "ui/toolbar.h"
#include "ui/tools.h"

namespace ui {

struct StartOptions {
    std::wstring left, right;  // folders to open instead of the saved ones
    std::wstring config;       // settings file
    std::wstring measure;      // write startup figures here, then exit without saving
};

class MainWindow {
public:
    bool Create(const StartOptions& o, int show);
    bool PreTranslate(const MSG& m);  // true: the key was a shortcut

private:
    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT Handle(UINT, WPARAM, LPARAM);
    void Command(int id);
    void Paint();
    bool Frame(UINT m, WPARAM w, LPARAM l, LRESULT& result);  // the top row stands in for the title bar; true: handled
    LRESULT HitTop(POINT p);             // what a point of the top row is to Windows
    RECT CaptionButton(int hit) const;   // HTMINBUTTON, HTMAXBUTTON or HTCLOSE
    void Layout();
    void UpdateButtons();
    void Activate(int i);
    void FocusPanel(int i);
    void SetUp(Panel* p);       // makes its window
    void SetUpLower();          // the third and the fourth one, when they are first needed
    void SetQuad(bool on);      // four panels, or two
    void ClosePanel(int i);     // only its place on the screen: it is kept for the next time there are four
    void ShowPanels();          // after their number has changed
    void FitQuad();             // makes a window that is too low for four panels higher
    int MinHeight() const;
    RECT PanelRect(int i) const;
    void MainMenu();
    void About();
    void Restyle(UINT oldDpi);  // after the theme or g.dpi changed
    void Tips();                // of the buttons, in the current language
    void ChangeLanguage(const std::wstring& code);
    void Save();
    void SaveLists(core::Settings& s);
    void ResetSettings();
    void ExportSettings();
    void ImportSettings();
    bool Restart();  // a new HDir with the settings file; false: it could not be started
    void CheckMeasure();
    void StartTransfer(bool move);
    void StartDelete(bool permanent);
    void StartNewFolder();
    void StartRename(Panel& p, const std::wstring& from, const std::wstring& to);
    void StartUndo();
    void AddTo(const std::wstring& place, const Names& src, Panel* from);  // place: inside a ZIP file
    void RunTransfer(const std::vector<std::wstring>& src, const std::wstring& dest, bool move, Panel* from = nullptr,
                     std::shared_ptr<bool> finished = nullptr);
    void Dropped(const Names& files, const std::wstring& dest, bool move, std::shared_ptr<void> keep);
    void ItemMenu(POINT screen, bool background);
    std::vector<OwnItem> ListItems(bool background);
    void Paste();
    void View();
    void EditFile();
    void InitToolbar();
    bool IsOn(int id);
    void OpenTool(const core::ToolItem& t);
    void RunEditor(const std::wstring& path);
    void StartNewFile();
    void SelectPattern(bool mark);
    void CopyNames(bool paths);
    void ChooseEditor();
    void Run(const core::CommandLine& c);
    std::wstring WorkFolder();  // where programs start: the open folder, or a place near it
    void Search();
    SearchHost FoundHost();
    std::wstring IndexFolder() const;
    void ClearIndex();
    bool RunFound(HWND owner, FoundAction a, const std::vector<std::wstring>& found, SearchHost::Done done);
    bool AskFolder(HWND owner, const std::wstring& verb, const std::wstring& question, const std::vector<std::wstring>& names, std::wstring& dest);
    void Usage();
    void QuickView();        // on or off
    struct Preview {
        HWND hwnd = nullptr;
        int panel = -1;      // that it covers
        std::wstring shown;  // the file, with its size and date, or a note
    };
    void FitPreviews();
    void RemakePreviews();
    void UpdateQuickView();
    void UpdatePreview(Preview& q, Panel& p);
    void MultiRename();
    void Compare();
    void CompareText();
    void Checksums();
    bool MarkedEverywhere(bool folders, std::vector<std::vector<std::wstring>>& out);
    void Pack();
    void Unpack();
    void Extract(const std::wstring& zip, const std::vector<std::wstring>& items, const std::wstring& dest, Panel* from);
    void WithTempCopy(const std::wstring& inner, std::function<void(const std::wstring&)> use);
    std::wstring NewTemp();  // a folder of its own for one temporary copy; not made yet
    bool ReadOnly(const Panel& p, bool worksOnServer = false);  // true, with a message, inside an archive, or on a server
    void OnRemoteAsk(core::RemoteAsk& a);
    void Servers();
    void LoadServers();
    void Disconnect();
    void RemoteMenu(POINT screen, bool background);
    void OpenRemote(const std::wstring& path, bool view);  // a temporary copy of a file on a server
    bool Fixed(const std::wstring& place);  // true, with a message, inside an archive that can only be read
    void Enqueue(Job j);
    void Finished(const std::wstring& verb, const core::OpResult& r, Panel* focusPanel = nullptr, const std::wstring& focus = L"",
                  const std::wstring& server = L"", bool made = false);  // where something has changed as well
    int OnSplitter(POINT p) const;  // 1: between left and right, 2: between above and below, 3: where they cross
    std::wstring StatusText();
    Panel& cur() { return *p_[grid_.active]; }
    Panel* other() { return grid_.Other() < 0 ? nullptr : p_[grid_.Other()]; }  // the one beside it, if any
    std::vector<Panel*> Shown() {
        std::vector<Panel*> v;
        for (int i = 0; i < 4; ++i) if (grid_.Shows(i)) v.push_back(p_[i]);
        return v;
    }
    std::span<Panel*> Made() { return {p_, p_[2]->hwnd() ? 4u : 2u}; }  // also those that are hidden

    HWND hwnd_ = nullptr;
    Panel panels_[4];
    Panel* p_[4] = {&panels_[0], &panels_[1], &panels_[2], &panels_[3]};  // left, right, and those below them
    core::PanelGrid grid_;
    int split_ = 500, splitRows_ = 500;  // the share of the left ones and of the upper ones, in 1/1000
    int sizing_ = 0;  // what OnSplitter said
    bool ready_ = false;
    ULONGLONG closedAt_ = 0;
    ButtonRow btns_;
    Toolbar toolbar_;
    int barLeft_ = 0;   // where the buttons before the toolbar end
    int barRight_ = 0;  // where the last button at the top ends
    core::ToolItems quickItems_;  // the user's own in the quick menu
    DropTarget toolDrop_;
    RECT status_{};
    int target_ = -2;  // what the copy and move buttons show: 0 to the right, 1 to the left, -1 no panel there
    int captionHot_ = 0, captionDown_ = 0;  // the one of the caption buttons under the mouse, and the one pressed
    bool lit_ = true;                       // the window is the active one
    std::wstring message_, pattern_ = L"*.*";
    bool messageBad_ = false;  // message_ tells of an error
    bool patternDirs_ = false;
    StartOptions opt_;
    core::Settings set_;
    JobQueue jobs_;
    std::vector<core::UndoRecord> undo_;
    Preview previews_[2];         // see PanelGrid::covered
    bool closing_ = false, dragging_ = false;
    bool reset_ = false;          // the settings file belongs to the program started anew
    std::wstring language_;       // the code chosen in the menu; empty: as Windows
    std::wstring editor_, temp_;  // temp_: copies of files opened from inside archives
    int tempCount_ = 0;
};

}  // namespace ui
