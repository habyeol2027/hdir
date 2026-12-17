// The rules of dropping files, without a window or a mouse.
#include <windows.h>
#include <shlobj.h>

#include <cstdio>

#include "core/path_util.h"
#include "ui/shell.h"

static int fails = 0, checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++fails; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

int wmain() {
    if (FAILED(OleInitialize(nullptr))) return 1;
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    std::wstring dir = core::NormalizePath(tmp) + L"\\hdir_drop_" + std::to_wstring(GetCurrentProcessId());
    std::wstring file = dir + L"\\한글 a.txt", sub = dir + L"\\sub";
    CreateDirectoryW(dir.c_str(), nullptr);
    CreateDirectoryW(sub.c_str(), nullptr);
    CloseHandle(CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr));

    auto data = [](const std::wstring& path) {
        IShellItem* i = nullptr;
        IDataObject* d = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, __uuidof(IShellItem), (void**)&i))) {
            i->BindToHandler(nullptr, BHID_DataObject, IID_IDataObject, (void**)&d);
            i->Release();
        }
        return d;
    };
    ui::DropTarget t;
    std::wstring dest, got;
    int drops = 0;
    bool moved = false;
    t.where = [&](POINT) { return dest; };
    t.drop = [&](const ui::Names& f, const std::wstring& d, bool m) { ++drops; got = f[0] + L">" + d; moved = m; };
    const DWORD all = DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK;
    auto hover = [&](const std::wstring& src, const std::wstring& to, DWORD keys, DWORD allowed) {
        IDataObject* d = data(src);
        CHECK(d);
        dest = to;
        DWORD e = allowed;
        t.DragEnter(d, keys, {0, 0}, &e);
        t.DragLeave();
        d->Release();
        return e;
    };
    std::wstring other = file[0] == L'Z' ? L"Y:\\x" : L"Z:\\x";
    CHECK(hover(file, sub, 0, all) == DROPEFFECT_MOVE);
    CHECK(hover(file, sub, MK_CONTROL, all) == DROPEFFECT_COPY);
    CHECK(hover(file, other, 0, all) == DROPEFFECT_COPY);
    CHECK(hover(file, L"\\\\server\\share", 0, all) == DROPEFFECT_COPY);
    CHECK(hover(file, other, MK_SHIFT, all) == DROPEFFECT_MOVE);
    CHECK(hover(file, dir, 0, all) == DROPEFFECT_NONE);             // already there
    CHECK(hover(file, dir, MK_CONTROL, all) == DROPEFFECT_COPY);    // a duplicate
    CHECK(hover(sub, sub, 0, all) == DROPEFFECT_NONE);              // on itself
    CHECK(hover(file, L"", 0, all) == DROPEFFECT_NONE);             // no folder under the mouse
    CHECK(hover(file, sub, 0, DROPEFFECT_COPY) == DROPEFFECT_COPY); // the source allows copying only
    CHECK(hover(file, sub, 0, DROPEFFECT_LINK) == DROPEFFECT_NONE);
    std::wstring zip = dir + L"\\z.zip";  // files are only copied into an archive, never moved
    CloseHandle(CreateFileW(zip.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr));
    CHECK(hover(file, zip, 0, all) == DROPEFFECT_COPY && hover(file, zip + L"\\in", MK_SHIFT, all) == DROPEFFECT_COPY);
    CHECK(hover(file, zip, 0, DROPEFFECT_MOVE) == DROPEFFECT_NONE && hover(zip, zip, 0, all) == DROPEFFECT_NONE);
    DeleteFileW(zip.c_str());
    // Nothing is moved to a server.
    CHECK(hover(file, L"ftp://me@host/in", MK_SHIFT, all) == DROPEFFECT_COPY && hover(file, L"sftp://me@host/in", 0, all) == DROPEFFECT_COPY);
    CHECK(drops == 0);

    IDataObject* d = data(file);
    dest = sub;
    DWORD e = all;
    t.Drop(d, 0, {0, 0}, &e);
    CHECK(drops == 1 && moved && got == file + L">" + sub && e == DROPEFFECT_NONE);  // the source must delete nothing
    e = all;
    t.Drop(d, MK_CONTROL, {0, 0}, &e);
    CHECK(drops == 2 && !moved && e == DROPEFFECT_COPY);
    // The toolbar: files are registered there, and the place can be refused.
    ui::DropTarget bar;
    bool room = true;
    int added = 0;
    bar.link = [&](POINT) { return room; };
    bar.drop = [&](const ui::Names& f, const std::wstring& to, bool m) { ++added; CHECK(f.size() == 1 && f[0] == file && to.empty() && !m); };
    auto link = [&](DWORD allowed) { DWORD x = allowed; bar.DragEnter(d, 0, {0, 0}, &x); bar.DragLeave(); return x; };
    CHECK(link(all) == DROPEFFECT_LINK && link(DROPEFFECT_COPY | DROPEFFECT_MOVE) == DROPEFFECT_COPY && link(DROPEFFECT_MOVE) == DROPEFFECT_NONE);
    e = all;
    bar.Drop(d, 0, {0, 0}, &e);
    CHECK(added == 1 && e == DROPEFFECT_NONE);
    room = false;
    e = all;
    bar.Drop(d, 0, {0, 0}, &e);
    CHECK(added == 1 && e == DROPEFFECT_NONE && link(all) == DROPEFFECT_NONE);
    d->Release();

    DeleteFileW(file.c_str());
    RemoveDirectoryW(sub.c_str());
    CHECK(RemoveDirectoryW(dir.c_str()));
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
