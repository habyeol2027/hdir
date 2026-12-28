#pragma once
#include <windows.h>
#include <ole2.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ui {

using Names = std::vector<std::wstring>;

struct OwnItem {
    int id = 0;
    std::wstring text;
    bool checked = false;         // one of several
    std::vector<OwnItem> sub{};  // not empty: opens a menu
};
void AddItems(HMENU menu, int at, const std::vector<OwnItem>& items, int firstId = 0);  // firstId is added to each id

// Explorer's own context menu. The commands HDir handles itself, for the sake of undo and
// its own progress display, are returned instead of being run.
// Own: one of the items that were passed in, whose id is in chosen.
enum class MenuResult { None, Own, Open, OpenTab, Delete, Rename, Paste, NewFolder, NewFile, Refresh };
MenuResult ShowItemMenu(HWND hwnd, const std::wstring& dir, const Names& names, POINT screen, const std::vector<OwnItem>& own, int& chosen);
MenuResult ShowFolderMenu(HWND hwnd, const std::wstring& dir, POINT screen, const std::vector<OwnItem>& own, int& chosen);

bool CopyToClipboard(HWND hwnd, const std::wstring& dir, const Names& names, bool cut);
bool CopyFiles(HWND hwnd, const Names& paths);  // the same for files of different folders
bool ShowProperties(HWND hwnd, const std::wstring& dir, const Names& names);  // in the window of Windows; no names: of the folder itself
bool CopyText(HWND hwnd, const std::wstring& text);
bool ClipboardHasFiles();
Names FilesFromClipboard(bool& move);

// Asks for name and password in the window of Windows, which alone gets to see them, unless it knows them already.
// For "\\server" or a shared folder. Blocking: call it from a worker thread. Returns a Windows error code.
DWORD SignIn(HWND owner, const std::wstring& place);

bool OpenTerminal(HWND hwnd, const std::wstring& dir);  // Windows Terminal, or else PowerShell

// Runs until the mouse button is released.
void DragFiles(HWND hwnd, const std::wstring& dir, const Names& names);

// Accepts files dragged from HDir or from other programs. Attachments of a mail are no files yet: the mail program
// hands over their contents, which are put into a temporary folder and copied from there.
class DropTarget : public IDropTarget {
public:
    std::function<std::wstring(POINT screen)> where;  // the folder under the mouse, "" for none
    std::function<bool(POINT screen)> link;  // instead of where: files are registered here, neither copied nor moved
    std::function<void()> leave;
    // keep: when set, the files are in a temporary folder that is deleted once nobody holds it any more.
    std::function<void(const Names& files, const std::wstring& dest, bool move, std::shared_ptr<void> keep)> drop;

    void Register(HWND h) { RegisterDragDrop(h, this); }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** v) override;
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }  // a member of its window's object
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject*, DWORD, POINTL, DWORD*) override;
    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL, DWORD*) override;
    HRESULT STDMETHODCALLTYPE DragLeave() override;
    HRESULT STDMETHODCALLTYPE Drop(IDataObject*, DWORD, POINTL, DWORD*) override;
    virtual ~DropTarget() = default;

private:
    DWORD Effect(DWORD keys, POINTL p, DWORD allowed, std::wstring& dest);
    Names files_;
    bool contents_ = false;  // no files, but contents that can become some
};

}  // namespace ui
