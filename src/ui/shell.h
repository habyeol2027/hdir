#pragma once
#include <windows.h>
#include <ole2.h>

#include <functional>
#include <string>
#include <vector>

namespace ui {

using Names = std::vector<std::wstring>;

// Explorer's own context menu. The commands HDir handles itself, for the sake of undo and
// its own progress display, are returned instead of being run.
enum class MenuResult { None, Open, OpenTab, Delete, Rename, Paste, NewFolder, NewFile, Refresh };
MenuResult ShowItemMenu(HWND hwnd, const std::wstring& dir, const Names& names, POINT screen);
MenuResult ShowFolderMenu(HWND hwnd, const std::wstring& dir, POINT screen);

bool CopyToClipboard(HWND hwnd, const std::wstring& dir, const Names& names, bool cut);
bool CopyText(HWND hwnd, const std::wstring& text);
bool ClipboardHasFiles();
Names FilesFromClipboard(bool& move);

bool OpenTerminal(HWND hwnd, const std::wstring& dir);  // Windows Terminal, or else PowerShell

// Runs until the mouse button is released.
void DragFiles(HWND hwnd, const std::wstring& dir, const Names& names);

// Accepts files dragged from HDir or from other programs.
class DropTarget : public IDropTarget {
public:
    std::function<std::wstring(POINT screen)> where;  // the folder under the mouse, "" for none
    std::function<bool(POINT screen)> link;  // instead of where: files are registered here, neither copied nor moved
    std::function<void()> leave;
    std::function<void(const Names& files, const std::wstring& dest, bool move)> drop;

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
};

}  // namespace ui
