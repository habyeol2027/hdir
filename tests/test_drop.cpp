// The rules of dropping files, without a window or a mouse.
#include <windows.h>
#include <shlobj.h>

#include <cstdio>

#include "core/path_util.h"
#include "ui/shell.h"

static int fails = 0, checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++fails; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

// As a mail program: contents without files.
struct Mail : IDataObject, IDataObjectAsyncCapability {
    struct Item { std::wstring name; std::string body; DWORD medium; bool folder = false; };
    std::vector<Item> items;
    DWORD zone = 0;
    bool async = false, started = false, ended = false, broken = false;
    std::wstring late;  // a browser: this file, only once it was started

    static CLIPFORMAT F(const wchar_t* n) { return (CLIPFORMAT)RegisterClipboardFormatW(n); }
    static HGLOBAL Mem(const void* p, size_t n) {
        HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, n ? n : 1);
        memcpy(GlobalLock(h), p, n);
        GlobalUnlock(h);
        return h;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** v) override {
        *v = nullptr;
        if (id == IID_IUnknown || id == IID_IDataObject) *v = static_cast<IDataObject*>(this);
        else if (async && id == __uuidof(IDataObjectAsyncCapability)) *v = static_cast<IDataObjectAsyncCapability*>(this);
        return *v ? S_OK : E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE GetData(FORMATETC* f, STGMEDIUM* s) override {
        *s = {};
        s->tymed = TYMED_HGLOBAL;
        if (!late.empty()) {
            if (f->cfFormat != CF_HDROP || !started) return DV_E_FORMATETC;
            DROPFILES d{};
            d.pFiles = sizeof d;
            d.fWide = TRUE;
            std::string b((char*)&d, sizeof d);
            b.append((const char*)late.c_str(), (late.size() + 1) * 2).append(2, 0);
            s->hGlobal = Mem(b.data(), b.size());
            return S_OK;
        }
        if (f->cfFormat == F(CFSTR_FILEDESCRIPTORW)) {
            UINT n = (UINT)items.size();
            std::string b((char*)&n, sizeof n);
            for (auto& i : items) {
                FILEDESCRIPTORW d{};
                d.dwFlags = FD_FILESIZE | FD_ATTRIBUTES;
                d.dwFileAttributes = i.folder ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
                d.nFileSizeLow = (DWORD)i.body.size();
                wcsncpy(d.cFileName, i.name.c_str(), MAX_PATH - 1);
                b.append((char*)&d, sizeof d);
            }
            s->hGlobal = Mem(b.data(), b.size());
            return S_OK;
        }
        if (zone && f->cfFormat == F(L"ZoneIdentifier")) { s->hGlobal = Mem(&zone, sizeof zone); return S_OK; }
        if (f->cfFormat != F(CFSTR_FILECONTENTS) || f->lindex < 0 || f->lindex >= (LONG)items.size() || broken) return DV_E_FORMATETC;
        auto& i = items[f->lindex];
        if (!(f->tymed & i.medium)) return DV_E_TYMED;
        s->tymed = i.medium;
        if (i.medium == TYMED_HGLOBAL) s->hGlobal = Mem(i.body.data(), i.body.size());
        else if (i.medium == TYMED_ISTREAM) {  // left at its end, as some programs do
            CreateStreamOnHGlobal(nullptr, TRUE, &s->pstm);
            s->pstm->Write(i.body.data(), (ULONG)i.body.size(), nullptr);
        } else {
            ILockBytes* b = nullptr;
            CreateILockBytesOnHGlobal(nullptr, TRUE, &b);
            StgCreateDocfileOnILockBytes(b, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, &s->pstg);
            b->Release();
            IStream* st = nullptr;
            s->pstg->CreateStream(L"body", STGM_CREATE | STGM_WRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &st);
            st->Write(i.body.data(), (ULONG)i.body.size(), nullptr);
            st->Release();
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* f) override {
        return f->cfFormat == (late.empty() ? F(CFSTR_FILEDESCRIPTORW) : CF_HDROP) && (!late.empty() || !items.empty()) ? S_OK : DV_E_FORMATETC;
    }
    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC*, FORMATETC*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetData(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD way, IEnumFORMATETC** e) override {
        *e = nullptr;
        if (way != DATADIR_GET) return E_NOTIMPL;
        FORMATETC f[] = {{late.empty() ? F(CFSTR_FILEDESCRIPTORW) : (CLIPFORMAT)CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL},
                         {F(CFSTR_FILECONTENTS), nullptr, DVASPECT_CONTENT, -1, TYMED_ISTREAM | TYMED_HGLOBAL | TYMED_ISTORAGE}};
        return SHCreateStdEnumFmtEtc(late.empty() ? 2 : 1, f, e);
    }
    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetAsyncMode(BOOL) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE GetAsyncMode(BOOL* b) override { *b = async; return S_OK; }
    HRESULT STDMETHODCALLTYPE StartOperation(IBindCtx*) override { started = true; return S_OK; }
    HRESULT STDMETHODCALLTYPE InOperation(BOOL* b) override { *b = started && !ended; return S_OK; }
    HRESULT STDMETHODCALLTYPE EndOperation(HRESULT, IBindCtx*, DWORD) override { ended = true; return S_OK; }
};

static std::string Text(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return "?";
    std::string s(1 << 20, 0);
    DWORD n = 0;
    ReadFile(h, s.data(), (DWORD)s.size(), &n, nullptr);
    CloseHandle(h);
    s.resize(n);
    return s;
}

static void Attachments(const std::wstring& dir, const std::wstring& file) {
    const DWORD all = DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK;
    ui::DropTarget t;
    std::wstring dest = dir;
    ui::Names got;
    std::shared_ptr<void> held;
    int drops = 0;
    t.where = [&](POINT) { return dest; };
    t.drop = [&](const ui::Names& f, const std::wstring& to, bool m, std::shared_ptr<void> keep) { ++drops; got = f; held = keep; CHECK(to == dir && !m); };
    auto hover = [&](Mail& m, DWORD keys, DWORD allowed) { DWORD e = allowed; t.DragEnter(&m, keys, {0, 0}, &e); t.DragLeave(); return e; };
    auto drop = [&](Mail& m) { DWORD e = all; t.DragEnter(&m, 0, {0, 0}, &e); e = all; t.Drop(&m, 0, {0, 0}, &e); return e; };

    Mail m;
    CHECK(hover(m, 0, all) == DROPEFFECT_NONE);  // text or the like
    const std::string big(700000, 'x');
    m.items = {{L"견적서.pdf", "abc", TYMED_ISTREAM}, {L"image.png", big, TYMED_ISTREAM}, {L"image.png", "2", TYMED_HGLOBAL},
               {L"empty", "", TYMED_HGLOBAL}, {L"mail.msg", "body", TYMED_ISTORAGE}, {L"..\\..\\up.txt", "u", TYMED_HGLOBAL},
               {L"C:\\a:b?.txt", "c", TYMED_HGLOBAL}, {L"nul.txt", "n", TYMED_HGLOBAL}, {L"d", "", TYMED_HGLOBAL, true}, {L"d\\in.txt", "i", TYMED_ISTREAM}};
    m.zone = 3;
    CHECK(hover(m, 0, all) == DROPEFFECT_COPY && hover(m, MK_SHIFT, all) == DROPEFFECT_COPY);
    CHECK(hover(m, 0, DROPEFFECT_MOVE) == DROPEFFECT_NONE);  // it would delete the attachment
    dest = L"";
    CHECK(hover(m, 0, all) == DROPEFFECT_NONE);
    dest = dir;
    CHECK(drops == 0 && drop(m) == DROPEFFECT_COPY && drops == 1 && held && got.size() == 9);
    if (got.size() == 9) {
        std::wstring in = core::ParentPath(got[0]);
        const wchar_t* names[] = {L"견적서.pdf", L"image.png", L"image (2).png", L"empty", L"mail.msg", L"up.txt", L"C_", L"_nul.txt", L"d"};
        for (int i = 0; i < 9; ++i) CHECK(got[i] == in + L"\\" + names[i]);
        CHECK(Text(got[0]) == "abc" && Text(got[1]) == big && Text(got[2]) == "2" && Text(got[3]).empty() && Text(got[5]) == "u");
        CHECK(Text(got[4]).substr(0, 4) == "\xD0\xCF\x11\xE0" && Text(got[6] + L"\\a_b_.txt") == "c" && Text(got[7]) == "n" && Text(got[8] + L"\\in.txt") == "i");
        CHECK(Text(got[0] + L":Zone.Identifier") == "[ZoneTransfer]\r\nZoneId=3\r\n");
        held.reset();
        CHECK(GetFileAttributesW(in.c_str()) == INVALID_FILE_ATTRIBUTES);
    }
    m.broken = true;  // nothing arrives, and nothing is left behind
    CHECK(drop(m) == DROPEFFECT_NONE && drops == 1 && !held);

    Mail b;  // a browser
    b.late = file;
    b.async = true;
    CHECK(hover(b, 0, all) == DROPEFFECT_COPY && !b.started);
    CHECK(drop(b) == DROPEFFECT_COPY && drops == 2 && got == ui::Names{file} && !held && b.ended);

    ui::DropTarget bar;  // the toolbar keeps paths, which these have not
    bar.link = [](POINT) { return true; };
    bar.drop = [&](const ui::Names&, const std::wstring&, bool, std::shared_ptr<void>) { ++drops; };
    m.broken = false;
    DWORD e = all;
    bar.DragEnter(&m, 0, {0, 0}, &e);
    CHECK(e == DROPEFFECT_NONE);
    e = all;
    bar.Drop(&m, 0, {0, 0}, &e);
    CHECK(e == DROPEFFECT_NONE && drops == 2);
}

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
    t.drop = [&](const ui::Names& f, const std::wstring& d, bool m, std::shared_ptr<void>) { ++drops; got = f[0] + L">" + d; moved = m; };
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
    bar.drop = [&](const ui::Names& f, const std::wstring& to, bool m, std::shared_ptr<void>) { ++added; CHECK(f.size() == 1 && f[0] == file && to.empty() && !m); };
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
    Attachments(dir, file);

    DeleteFileW(file.c_str());
    RemoveDirectoryW(sub.c_str());
    CHECK(RemoveDirectoryW(dir.c_str()));
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
