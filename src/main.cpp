// hdir.exe [left folder] [right folder] [--config file] [--measure file]
#include <windows.h>
#include <ole2.h>
#include <shlobj.h>

#include <string>
#include <vector>

#include "core/path_util.h"
#include "core/remote.h"
#include "ui/main_window.h"
#include "ui/tool_window.h"

// Portable mode: an hdir.ini next to the program wins over the one in AppData.
static std::wstring ConfigPath() {
    static wchar_t exe[32768];
    GetModuleFileNameW(nullptr, exe, 32768);
    std::wstring local = core::JoinPath(core::ParentPath(exe), L"hdir.ini");
    if (GetFileAttributesW(local.c_str()) != INVALID_FILE_ATTRIBUTES) return local;
    PWSTR p = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p))) dir = core::JoinPath(p, L"HDir");
    CoTaskMemFree(p);
    if (dir.empty()) return local;
    CreateDirectoryW(dir.c_str(), nullptr);
    return core::JoinPath(dir, L"hdir.ini");
}

// Not CommandLineToArgvW: it reads the \" in "C:\" as an escaped quote and swallows what follows.
static std::vector<std::wstring> SplitArgs(const wchar_t* p) {
    std::vector<std::wstring> v;
    while (*p) {
        while (*p == L' ' || *p == L'\t') ++p;
        if (!*p) break;
        std::wstring s;
        for (bool q = false; *p && (q || (*p != L' ' && *p != L'\t')); ++p) {
            if (*p == L'"') q = !q;
            else s += *p;
        }
        v.push_back(s);
    }
    return v;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int show) {
    if (int code; core::AnswerSsh(code)) return code;  // started by ssh.exe, to ask for a password
    SetErrorMode(SEM_FAILCRITICALERRORS);  // no "insert a disk" boxes
    if (FAILED(OleInitialize(nullptr))) return 1;
    INITCOMMONCONTROLSEX ic{sizeof ic, ICC_TREEVIEW_CLASSES | ICC_BAR_CLASSES};
    InitCommonControlsEx(&ic);

    ui::StartOptions o;
    auto args = SplitArgs(GetCommandLineW());
    for (size_t i = 1; i < args.size(); ++i) {
        const std::wstring& a = args[i];
        if (a == L"--config" && i + 1 < args.size()) o.config = args[++i];
        else if (a == L"--measure" && i + 1 < args.size()) o.measure = args[++i];
        else if (o.left.empty()) o.left = a;
        else if (o.right.empty()) o.right = a;
    }
    if (o.config.empty()) o.config = ConfigPath();

    static ui::MainWindow w;
    if (!w.Create(o, show)) return 1;
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (w.PreTranslate(m) || ui::ToolWindow::Translate(&m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    OleFlushClipboard();  // copied files can still be pasted elsewhere
    // Everything is saved by now. End without waiting, as a folder read may be stuck on a dead network
    // drive, and without the DLLs cleaning up: the PDF renderer of Windows crashes in the display
    // driver when it does so after its threads are gone.
    TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}
