// Recycle Bin access through the shell: the only supported way in and out of it.
#include <windows.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <shlobj.h>

#include "core/file_ops.h"
#include "core/path_util.h"

#ifndef FOFX_RECYCLEONDELETE
#define FOFX_RECYCLEONDELETE 0x00080000
#endif

namespace core {
namespace {

template <class T>
struct Com {
    T* p = nullptr;
    ~Com() { if (p) p->Release(); }
    T* operator->() const { return p; }
    void** out() { return (void**)&p; }
};

std::wstring NameOf(IShellItem* i, SIGDN kind) {
    PWSTR s = nullptr;
    std::wstring r;
    if (i && SUCCEEDED(i->GetDisplayName(kind, &s))) r = s;
    CoTaskMemFree(s);
    return r;
}

class Sink : public IFileOperationProgressSink {
public:
    Sink(Progress& p, std::vector<UndoStep>& out) : p_(p), out_(out) {}
    virtual ~Sink() = default;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** v) override {
        if (id == __uuidof(IUnknown) || id == __uuidof(IFileOperationProgressSink)) { *v = this; return S_OK; }
        *v = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }  // lives on the stack of ShellDelete
    ULONG STDMETHODCALLTYPE Release() override { return 1; }

    HRESULT STDMETHODCALLTYPE PreDeleteItem(DWORD, IShellItem* i) override {
        if (p_.cancel) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        std::wstring n = NameOf(i, SIGDN_FILESYSPATH);
        if (!n.empty()) p_.SetCurrent(LeafName(n));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE PostDeleteItem(DWORD, IShellItem* i, HRESULT hr, IShellItem* bin) override {
        if (SUCCEEDED(hr)) {
            ++p_.items;
            // No bin item means it was deleted for good, so there is nothing to undo.
            std::wstring a = NameOf(i, SIGDN_FILESYSPATH), b = NameOf(bin, SIGDN_DESKTOPABSOLUTEPARSING);
            if (!a.empty() && !b.empty()) out_.push_back({UndoStep::Recycled, a, b});
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE StartOperations() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE FinishOperations(HRESULT) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PreRenameItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostRenameItem(DWORD, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PreMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PreCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PreNewItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostNewItem(DWORD, IShellItem*, LPCWSTR, LPCWSTR, DWORD, HRESULT, IShellItem*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE UpdateProgress(UINT, UINT) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE ResetTimer() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PauseTimer() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE ResumeTimer() override { return S_OK; }

private:
    Progress& p_;
    std::vector<UndoStep>& out_;
};

}  // namespace

// The shell drops dots and spaces at the end of a name, and would delete "a" instead of "a.".
static bool ShellKnows(const std::wstring& path) {
    for (size_t i = 1; i <= path.size(); ++i)
        if ((i == path.size() || path[i] == L'\\') && (path[i - 1] == L'.' || path[i - 1] == L' ')) return false;
    return true;
}

HRESULT ShellDelete(const std::vector<std::wstring>& src, bool permanent, HWND owner, Progress& p,
                    std::vector<UndoStep>& recycled) {
    Com<IFileOperation> op;
    HRESULT hr = CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, __uuidof(IFileOperation), op.out());
    if (FAILED(hr)) return hr;
    // WANTNUKEWARNING: the shell still asks when an item cannot go to the Recycle Bin.
    DWORD flags = FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    if (!permanent) flags |= FOF_ALLOWUNDO | FOFX_RECYCLEONDELETE | FOF_WANTNUKEWARNING;
    op->SetOperationFlags(flags);
    if (owner) op->SetOwnerWindow(owner);
    HRESULT first = S_OK;
    int queued = 0;
    for (auto& s : src) {
        Com<IShellItem> i;
        hr = ShellKnows(s) ? SHCreateItemFromParsingName(s.c_str(), nullptr, __uuidof(IShellItem), i.out()) : HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
        if (SUCCEEDED(hr)) hr = op->DeleteItem(i.p, nullptr);
        if (SUCCEEDED(hr)) ++queued;
        else if (SUCCEEDED(first)) first = hr;
    }
    if (!queued) return first;
    Sink sink(p, recycled);
    DWORD cookie = 0;
    op->Advise(&sink, &cookie);
    hr = op->PerformOperations();
    op->Unadvise(cookie);
    return FAILED(first) ? first : hr;
}

HRESULT ShellRestore(const std::wstring& bin, const std::wstring& dest) {
    std::wstring dir = ParentPath(dest);
    if (!Stat(dir).isDir()) SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    Com<IFileOperation> op;
    Com<IShellItem> item, folder;
    HRESULT hr = CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, __uuidof(IFileOperation), op.out());
    if (SUCCEEDED(hr)) hr = SHCreateItemFromParsingName(bin.c_str(), nullptr, __uuidof(IShellItem), item.out());
    if (SUCCEEDED(hr)) hr = SHCreateItemFromParsingName(dir.c_str(), nullptr, __uuidof(IShellItem), folder.out());
    if (SUCCEEDED(hr)) hr = op->SetOperationFlags(FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI | FOF_RENAMEONCOLLISION);
    if (SUCCEEDED(hr)) hr = op->MoveItem(item.p, folder.p, LeafName(dest).c_str(), nullptr);
    if (SUCCEEDED(hr)) hr = op->PerformOperations();
    if (SUCCEEDED(hr) && !Stat(dest).exists()) hr = E_FAIL;
    if (SUCCEEDED(hr) && !Stat(bin).exists()) {
        // The shell leaves "$Ixxxx", the record that belongs to the restored "$Rxxxx".
        std::wstring info = LeafName(bin);
        if (info.rfind(L"$R", 0) == 0) {
            info[1] = L'I';
            DeleteFileW(JoinPath(ParentPath(bin), info).c_str());
        }
    }
    return hr;
}

}  // namespace core
