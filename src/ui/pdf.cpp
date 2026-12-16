#include "ui/pdf.h"

#include <shlwapi.h>

#include "core/i18n.h"
#include "core/path_util.h"

// MinGW has no header for Windows.Data.Pdf, so the few interfaces needed are declared here.
// Their ids and the order of their methods come from the metadata in Windows itself.
// They must not be in an unnamed namespace: GCC would then see that nothing in the program implements
// them, and replace the calls by calls of a missing function.
namespace winpdf {

struct Inspectable : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetIids(ULONG*, IID**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetRuntimeClassName(void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetTrustLevel(int*) = 0;
};
struct AsyncInfo : Inspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Id(UINT32*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Status(int*) = 0;  // 0 started, 1 completed, 2 cancelled, 3 error
    virtual HRESULT STDMETHODCALLTYPE get_ErrorCode(HRESULT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE Cancel() = 0;
    virtual HRESULT STDMETHODCALLTYPE Close() = 0;
};
struct Async : Inspectable {  // IAsyncAction, and IAsyncOperation<T> with its result
    virtual HRESULT STDMETHODCALLTYPE put_Completed(void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Completed(void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResults(void**) = 0;
};
struct Options : Inspectable {
    struct Rect { float x, y, w, h; };
    virtual HRESULT STDMETHODCALLTYPE get_SourceRect(Rect*) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_SourceRect(Rect) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_DestinationWidth(UINT32*) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_DestinationWidth(UINT32) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_DestinationHeight(UINT32*) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_DestinationHeight(UINT32) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_BackgroundColor(UINT32*) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_BackgroundColor(UINT32) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsIgnoringHighContrast(BYTE*) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_IsIgnoringHighContrast(BYTE) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_BitmapEncoderId(GUID*) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_BitmapEncoderId(GUID) = 0;
};
struct Page : Inspectable {
    virtual HRESULT STDMETHODCALLTYPE RenderToStreamAsync(IUnknown*, Async**) = 0;
    virtual HRESULT STDMETHODCALLTYPE RenderWithOptionsToStreamAsync(IUnknown*, Options*, Async**) = 0;
    virtual HRESULT STDMETHODCALLTYPE PreparePageAsync(Async**) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Index(UINT32*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Size(ui::PageSize*) = 0;
};
struct Document : Inspectable {
    virtual HRESULT STDMETHODCALLTYPE GetPage(UINT32, Page**) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_PageCount(UINT32*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsPasswordProtected(BYTE*) = 0;
};
struct Statics : Inspectable {
    virtual HRESULT STDMETHODCALLTYPE LoadFromFileAsync(void*, Async**) = 0;
    virtual HRESULT STDMETHODCALLTYPE LoadFromFileWithPasswordAsync(void*, void*, Async**) = 0;
    virtual HRESULT STDMETHODCALLTYPE LoadFromStreamAsync(IUnknown*, Async**) = 0;
};

}  // namespace winpdf

namespace {
using namespace winpdf;

const GUID kAsyncInfo{0x00000036, 0, 0, {0xC0, 0, 0, 0, 0, 0, 0, 0x46}};
const GUID kStatics{0x433a0b5f, 0xc007, 0x4788, {0x90, 0xf2, 0x08, 0x14, 0x3d, 0x92, 0x25, 0x99}};
const GUID kOptions{0x3c98056f, 0xb7cf, 0x4c29, {0x9a, 0x04, 0x52, 0xd9, 0x02, 0x67, 0xf4, 0x25}};
const GUID kRandomStream{0x905a0fe1, 0xbc53, 0x11df, {0x8c, 0x49, 0x00, 0x1e, 0x4f, 0xc6, 0x86, 0xda}};
const GUID kBmpEncoder{0x69be8bb4, 0xd66d, 0x47c8, {0x86, 0x5a, 0xed, 0x15, 0x89, 0x43, 0x37, 0x82}};

template <class T>
struct Ref {
    T* p = nullptr;
    Ref() = default;
    Ref(const Ref&) = delete;
    Ref& operator=(const Ref&) = delete;
    ~Ref() { Reset(); }
    void Reset() { if (p) p->Release(); p = nullptr; }
    T* operator->() const { return p; }
};

HRESULT Wait(Async* a) {
    Ref<AsyncInfo> i;
    HRESULT hr = a->QueryInterface(kAsyncInfo, (void**)&i.p);
    if (FAILED(hr)) return hr;
    int s = 0;
    while (SUCCEEDED(hr = i->get_Status(&s)) && s == 0) Sleep(1);
    if (FAILED(hr) || s == 1) return hr;
    HRESULT e = E_FAIL;
    i->get_ErrorCode(&e);
    return FAILED(e) ? e : E_FAIL;
}

struct Api {
    HRESULT (WINAPI *createString)(PCWSTR, UINT32, void**) = nullptr;
    HRESULT (WINAPI *deleteString)(void*) = nullptr;
    HRESULT (WINAPI *getFactory)(void*, REFIID, void**) = nullptr;
    HRESULT (WINAPI *activate)(void*, Inspectable**) = nullptr;
    HRESULT (WINAPI *overStream)(IStream*, int, REFIID, void**) = nullptr;
    bool ok = false;
    Api() {
        HMODULE c = LoadLibraryExW(L"combase.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32), s = LoadLibraryExW(L"shcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!c || !s) return;
        createString = (decltype(createString))(void*)GetProcAddress(c, "WindowsCreateString");
        deleteString = (decltype(deleteString))(void*)GetProcAddress(c, "WindowsDeleteString");
        getFactory = (decltype(getFactory))(void*)GetProcAddress(c, "RoGetActivationFactory");
        activate = (decltype(activate))(void*)GetProcAddress(c, "RoActivateInstance");
        overStream = (decltype(overStream))(void*)GetProcAddress(s, "CreateRandomAccessStreamOverStream");
        ok = createString && deleteString && getFactory && activate && overStream;
    }
};
const Api& api() {
    static const Api a;
    return a;
}

struct HString {
    void* h = nullptr;
    explicit HString(const wchar_t* s) { api().createString(s, (UINT32)wcslen(s), &h); }
    ~HString() { api().deleteString(h); }
};

// The whole file in memory: the renderer would otherwise keep it open and locked.
IStream* ReadAll(const std::wstring& path, DWORD& err) {
    HANDLE f = CreateFileW(core::ToApiPath(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) { err = GetLastError(); return nullptr; }
    LARGE_INTEGER n{};
    GetFileSizeEx(f, &n);
    IStream* s = nullptr;
    HGLOBAL m = n.QuadPart <= 0x7FFFFFFF ? GlobalAlloc(GMEM_MOVEABLE, (SIZE_T)n.QuadPart) : nullptr;
    err = m ? 0 : ERROR_NOT_ENOUGH_MEMORY;
    if (m) {
        char* p = (char*)GlobalLock(m);
        DWORD got = 0;
        if (!ReadFile(f, p, (DWORD)n.QuadPart, &got, nullptr)) err = GetLastError();
        GlobalUnlock(m);
        if (err || FAILED(CreateStreamOnHGlobal(m, TRUE, &s))) GlobalFree(m);
        else s->SetSize({.QuadPart = (ULONGLONG)got});
    }
    CloseHandle(f);
    return s;
}

}  // namespace

namespace ui {

using core::Tr;

struct Pdf::Impl {
    Ref<Document> doc;
};

Pdf::Pdf() : d_(new Impl) {}
Pdf::~Pdf() = default;

std::wstring Pdf::Open(const std::wstring& path, std::vector<PageSize>& pages) {
    const std::wstring none = Tr(L"This version of Windows cannot show PDF files.");
    if (!api().ok) return none;
    HString cls(L"Windows.Data.Pdf.PdfDocument");
    Ref<Statics> st;
    if (FAILED(api().getFactory(cls.h, kStatics, (void**)&st.p))) return none;
    DWORD err = 0;
    Ref<IStream> file;
    file.p = ReadAll(path, err);
    if (!file.p) return err == ERROR_NOT_ENOUGH_MEMORY ? Tr(L"The file is too large for a preview.") : Tr(L"The file cannot be opened.");
    Ref<IUnknown> in;
    Ref<Async> op;
    HRESULT hr = api().overStream(file.p, 0, kRandomStream, (void**)&in.p);
    if (SUCCEEDED(hr)) hr = st->LoadFromStreamAsync(in.p, &op.p);
    if (SUCCEEDED(hr)) hr = Wait(op.p);
    if (SUCCEEDED(hr)) hr = op->GetResults((void**)&d_->doc.p);
    // The second is what the renderer really returns on Windows 11.
    if (hr == HRESULT_FROM_WIN32(ERROR_WRONG_PASSWORD) || hr == (HRESULT)0x80048040) return Tr(L"PDF files with a password cannot be shown.");
    if (FAILED(hr) || !d_->doc.p) return Tr(L"The file is damaged or not a PDF file.");
    UINT32 n = 0;
    d_->doc->get_PageCount(&n);
    for (UINT32 i = 0; i < n; ++i) {
        Ref<Page> p;
        PageSize z{794, 1123};  // A4, should a page be damaged
        if (SUCCEEDED(d_->doc->GetPage(i, &p.p))) p->get_Size(&z);
        if (!(z.w > 0 && z.h > 0)) z = {794, 1123};
        pages.push_back(z);
    }
    return n ? L"" : Tr(L"The PDF file has no pages.");
}

IStream* Pdf::Render(int page, int width) {
    Ref<Page> p;
    Ref<Inspectable> any;
    Ref<Options> o;
    Ref<IStream> mem;
    Ref<IUnknown> out;
    Ref<Async> op;
    HString cls(L"Windows.Data.Pdf.PdfPageRenderOptions");
    if (!d_->doc.p || FAILED(d_->doc->GetPage((UINT32)page, &p.p)) || FAILED(api().activate(cls.h, &any.p)) ||
        FAILED(any->QueryInterface(kOptions, (void**)&o.p)) || FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &mem.p)) ||
        FAILED(api().overStream(mem.p, 0, kRandomStream, (void**)&out.p)))
        return nullptr;
    o->put_DestinationWidth((UINT32)width);
    o->put_BitmapEncoderId(kBmpEncoder);
    o->put_IsIgnoringHighContrast(1);
    if (FAILED(p->RenderWithOptionsToStreamAsync(out.p, o.p, &op.p)) || FAILED(Wait(op.p))) return nullptr;
    mem->Seek({}, STREAM_SEEK_SET, nullptr);
    IStream* s = mem.p;
    mem.p = nullptr;
    return s;
}

}  // namespace ui
