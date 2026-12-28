#include "ui/viewer.h"

#include <wincodec.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

#include "core/document.h"
#include "core/highlight.h"
#include "core/i18n.h"
#include "core/path_util.h"
#include "core/text_file.h"
#include "ui/dialog.h"
#include "ui/pdf.h"
#include "ui/scrollbars.h"
#include "ui/shell.h"
#include "ui/tools.h"
#include "ui/widgets.h"

namespace ui {
using namespace core;
using ull = unsigned long long;

constexpr UINT WM_IMAGE = WM_APP + 30, WM_FOUND = WM_APP + 31, WM_DOC = WM_APP + 32, WM_PDF = WM_APP + 33, WM_PAGE = WM_APP + 34;
enum { V_TEXT = 1, V_HEX, V_IMAGE, V_WRAP, V_ENC, V_FIND, V_PREV, V_NEXT, V_DOC, V_PAGES };
constexpr int kHeadH = 42, kStatusH = 28;  // the rows of the buttons and of the status text

namespace {

struct Image {
    unsigned gen = 0;
    HBITMAP bmp = nullptr;
    int w = 0, h = 0;
    ~Image() { if (bmp) DeleteObject(bmp); }
};
struct Found { unsigned gen; ull at; size_t len; };

template <class T>
struct Com {
    T* p = nullptr;
    Com() = default;
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    ~Com() { if (p) p->Release(); }
    T* operator->() const { return p; }
};

// Worker thread. Windows' own decoders; turns photos upright by their EXIF orientation.
std::unique_ptr<Image> LoadImageFile(const std::wstring& path, COLORREF back, IStream* from = nullptr) {
    auto out = std::make_unique<Image>();
    Com<IWICImagingFactory> f;
    Com<IWICBitmapDecoder> dec;
    Com<IWICBitmapFrameDecode> frame;
    Com<IWICMetadataQueryReader> meta;
    Com<IWICBitmapFlipRotator> rot;
    Com<IWICFormatConverter> conv;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IWICImagingFactory), (void**)&f.p)) ||
        FAILED(from ? f->CreateDecoderFromStream(from, nullptr, WICDecodeMetadataCacheOnDemand, &dec.p)
                    : f->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec.p)) ||
        FAILED(dec->GetFrame(0, &frame.p)))
        return out;
    WICBitmapTransformOptions turn = WICBitmapTransformRotate0;
    if (SUCCEEDED(frame->GetMetadataQueryReader(&meta.p))) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(meta->GetMetadataByName(L"/app1/ifd/{ushort=274}", &v)) && v.vt == VT_UI2) {
            static const int t[] = {0, 0, 8, 2, 16, 8 | 1, 1, 8 | 3, 3};  // WIC flags: 1-3 turns clockwise, 8/16 flips
            if (v.uiVal <= 8) turn = (WICBitmapTransformOptions)t[v.uiVal];
        }
        PropVariantClear(&v);
    }
    // Convert before turning: turning a JPEG frame directly decodes it many times over.
    if (FAILED(f->CreateFormatConverter(&conv.p)) ||
        FAILED(conv->Initialize(frame.p, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))
        return out;
    Com<IWICBitmap> mem;
    IWICBitmapSource* src = conv.p;
    if (turn != WICBitmapTransformRotate0) {
        if (FAILED(f->CreateBitmapFromSource(conv.p, WICBitmapCacheOnLoad, &mem.p)) || FAILED(f->CreateBitmapFlipRotator(&rot.p)) ||
            FAILED(rot->Initialize(mem.p, turn)))
            return out;
        src = rot.p;
    }
    UINT w = 0, h = 0;
    src->GetSize(&w, &h);
    if (!w || !h || (ull)w * h > 400000000ull) return out;  // 1.6 GB of pixels
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), (LONG)w, -(LONG)h, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp) return out;
    if (FAILED(src->CopyPixels(nullptr, w * 4, w * h * 4, (BYTE*)bits))) { DeleteObject(bmp); return out; }
    // Lay transparent parts over the background now; GDI's smooth scaling ignores alpha.
    auto* q = (BYTE*)bits;
    const unsigned bg[3] = {GetBValue(back), GetGValue(back), GetRValue(back)};
    for (ull i = 0, n = (ull)w * h; i < n; ++i, q += 4)
        if (unsigned rest = 255 - q[3])
            for (int k = 0; k < 3; ++k) q[k] = (BYTE)std::min(255u, q[k] + (bg[k] * rest + 127) / 255);
    out->bmp = bmp;
    out->w = (int)w;
    out->h = (int)h;
    return out;
}

bool IsImageName(const std::wstring& path) {
    static const std::set<std::wstring> x = {L"jpg", L"jpeg", L"png", L"gif", L"bmp", L"tif", L"tiff", L"ico", L"webp", L"heic", L"jxr"};
    size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    std::wstring e = path.substr(dot + 1);
    CharLowerBuffW(e.data(), (DWORD)e.size());
    return x.count(e) != 0;
}

struct DocReady { unsigned gen; DocumentText d; };
struct PdfReady { unsigned gen; std::wstring error; std::vector<PageSize> pages; };
struct PageReady { unsigned gen; int page, width; std::shared_ptr<Image> image; };

// What the PDF thread should draw next. The newest wish replaces the older ones.
struct PdfWish {
    std::mutex m;
    std::condition_variable changed;
    std::vector<int> pages;
    int width = 0;
    bool quit = false;
};

bool IsPdfName(const std::wstring& p) { return p.size() > 4 && !_wcsicmp(p.c_str() + p.size() - 4, L".pdf"); }

struct Row {
    ull off = 0, next = 0;
    std::wstring text;         // with tabs expanded
    std::vector<unsigned> at;  // byte offset from off for every character, plus the end
};

class Viewer;
std::vector<Viewer*> open;  // those with a window of their own
std::vector<Viewer*> all;   // the previews too

class Viewer {
public:
    Viewer(std::vector<std::wstring> f, size_t i) : files_(std::move(f)), index_(i) {}
    void Create(HWND parent = nullptr, std::function<void()> leave = nullptr);
    void Show(const std::wstring& path, const std::wstring& message);
    HWND hwnd() const { return hwnd_; }
    void Restyle(UINT oldDpi);
    void Relabel();  // the language changed

private:
    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT Handle(UINT, WPARAM, LPARAM);
    void MakeFonts();
    static void ResizeText(int size);
    void TextResized();
    int HexDigits() const { return file_.size() > 0xFFFFFFFFull ? 12 : 8; }  // of the positions at the left
    void SetButtons();
    void Load();
    void StartImage();
    void StartDocument();
    void StartPdf();
    void StopPdf();
    void LayoutPages();
    void ScrollPages(double to);
    void Zoom(double factor, int y);
    void PaintPages(HDC dc, const RECT& r);
    int TintState(ull at);
    bool IsText() const { return mode_ == V_TEXT || mode_ == V_DOC; }
    void SetMode(int m);
    void Command(int id);
    void Key(WPARAM vk);
    void Paint();
    void PaintText(HDC dc, const RECT& r);
    void PaintHex(HDC dc, const RECT& r);
    void PaintImage(HDC dc, const RECT& r);
    void Layout();
    void UpdateScroll();
    void Scroll(int rows);
    void GoTo(ull off);
    void GoEnd();
    // Consolas has no Korean glyphs and GDI would fall back to a tiny bitmap font, so other
    // scripts are drawn in Malgun Gothic. Returns the x position after every character.
    std::vector<int> Measure(HDC dc, const wchar_t* s, size_t n, int drawX = 0, int drawY = -1, const Tint* tint = nullptr);
    std::vector<Row> RowsOf(ull off, bool firstOnly = false);  // visual rows of the line piece that starts at off
    Row RowAt(ull off) { return RowsOf(off, true).front(); }
    ull PrevRow(ull off);
    ull HitByte(POINT p);
    void Find(bool ask);
    void Copy();
    std::wstring Status();
    RECT Body() const;
    int RowH() const { return rowH_; }
    int Visible() const { RECT b = Body(); return std::max(1, (int)(b.bottom - b.top - S(8)) / rowH_); }

    HWND hwnd_ = nullptr;
    std::vector<std::wstring> files_;
    size_t index_;
    TextFile file_;
    ButtonRow btns_;
    HFONT mono_ = nullptr, wide_ = nullptr;
    int rowH_ = 16, charW_ = 8, width_ = 0;
    int mode_ = V_TEXT;
    bool wrap_ = true, actual_ = false, selecting_ = false, searching_ = false;
    ull top_ = 0;
    int left_ = 0, wheel_ = 0, zoomWheel_ = 0;
    ull anchor_ = 0, anchored_ = TextFile::npos;  // see TextResized
    POINT pan_{}, panFrom_{};
    ull selA_ = 0, selB_ = 0;  // bytes; a search result is simply selected
    std::wstring query_, error_, note_;
    std::shared_ptr<Image> image_;
    std::shared_ptr<std::atomic<bool>> stop_ = std::make_shared<std::atomic<bool>>(false);
    unsigned gen_ = 0;

    bool embedded_ = false;        // the quick view inside the main window
    std::function<void()> leave_;  // back to the file list
    std::wstring message_;         // shown instead of a file

    const Language* lang_ = nullptr;
    ull tintAt_ = 0;               // tintState_ is the state at the start of this line
    int tintState_ = -1;

    std::shared_ptr<const std::string> doc_;
    std::wstring docNote_;

    std::shared_ptr<PdfWish> wish_;
    std::vector<PageSize> pages_;
    std::vector<int> pageTop_;     // and the total height at the end
    std::map<int, PageReady> drawn_;
    std::wstring pdfError_;
    double pageY_ = 0, zoom_ = 1, scale_ = 1;
};

void Viewer::MakeFonts() {
    for (HFONT f : {mono_, wide_})
        if (f) DeleteObject(f);
    mono_ = CreateFontW(-S(g.viewText), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
    wide_ = CreateFontW(-S(g.viewText), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Malgun Gothic");
    HDC dc = GetDC(hwnd_);
    HGDIOBJ o = SelectObject(dc, mono_);
    TEXTMETRICW tm;
    GetTextMetricsW(dc, &tm);
    SelectObject(dc, o);
    ReleaseDC(hwnd_, dc);
    rowH_ = tm.tmHeight + S(3);
    charW_ = tm.tmAveCharWidth;
}

// In every viewer and preview that is open.
void Viewer::ResizeText(int size) {
    size = std::clamp(size, kDiffTextMin, kDiffTextMax);
    if (size == g.viewText) return;
    g.viewText = size;
    for (Viewer* v : all) v->TextResized();
}

// What is at the top stays there. Lines wrap elsewhere now, so the row at the top may start a little before it; the
// place itself is kept until the text is scrolled, or it would move up with every step.
void Viewer::TextResized() {
    const int was = charW_;
    MakeFonts();
    left_ = MulDiv(left_, charW_, std::max(1, was));
    width_ = 0;
    if ((IsText() || mode_ == V_HEX) && file_.size()) {
        if (top_ != anchored_) anchor_ = top_;
        GoEnd();  // no further than this, or smaller text would leave the bottom empty
        if (top_ > anchor_) GoTo(anchor_);
        anchored_ = top_;
    }
    UpdateScroll();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void Viewer::Restyle(UINT oldDpi) {
    ApplyTitleBar(hwnd_);
    ApplyThemeTo(hwnd_);
    if (oldDpi != g.dpi) {
        MakeFonts();
        ScaleWindow(hwnd_, oldDpi);
        if (!IsIconic(hwnd_)) Layout();
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void Viewer::SetButtons() {
    btns_.items = {{V_DOC, 0, Tr(L"Document"), Tip(Tr(L"Show the text of the document"), L"4")},
                   {V_PAGES, 0, Tr(L"Pages"), Tip(Tr(L"Show the pages as they look"), L"4")},
                   {V_TEXT, 0, Tr(L"Text"), Tip(Tr(L"Show as text"), L"1")},
                   {V_HEX, 0, Tr(L"Hex"), Tip(Tr(L"Show as hexadecimal"), L"2")},
                   {V_IMAGE, 0, Tr(L"Image"), Tip(Tr(L"Show as an image"), L"3")},
                   {V_WRAP, 0, Tr(L"Wrap"), Tip(Tr(L"Wrap lines at the width of the window"), L"W")},
                   {V_ENC, 0, L"", Tip(Tr(L"Choose the encoding"), L"E")},
                   {V_FIND, 0xE721, L"", Tip(Tr(L"Find"), L"Ctrl+F") + L", " + Tip(Tr(L"Find next"), L"F3")},
                   {V_PREV, 0xE72B, L"", Tip(Tr(L"Previous file"), L"P")},
                   {V_NEXT, 0xE72A, L"", Tip(Tr(L"Next file"), L"N")}};
}

void Viewer::Relabel() {
    SetButtons();
    Layout();
}

void Viewer::Create(HWND parent, std::function<void()> leave) {
    embedded_ = parent != nullptr;
    leave_ = std::move(leave);
    static ATOM cls = [] {
        WNDCLASSW wc{};
        wc.lpfnWndProc = Proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1));  // res/hdir.rc
        wc.lpszClassName = L"HDirViewer";
        return RegisterClassW(&wc);
    }();
    RECT m;
    GetWindowRect(g.main, &m);
    if (embedded_) m.left = m.top = -S(40);
    CreateWindowExW(0, MAKEINTATOM(cls), L"HDir", (embedded_ ? WS_CHILD : WS_OVERLAPPEDWINDOW), m.left + S(40),
                    m.top + S(40), S(960), S(680), parent, nullptr, GetModuleHandleW(nullptr), this);
    AttachBarsInside(hwnd_, kHeadH, kStatusH);
    ApplyThemeTo(hwnd_);
    if (!embedded_) { ApplyTitleBar(hwnd_); open.push_back(this); }
    all.push_back(this);
    MakeFonts();
    btns_.Attach(hwnd_);
    SetButtons();
    Load();
    ShowWindow(hwnd_, embedded_ ? SW_SHOWNA : SW_SHOW);
    if (!embedded_) SetForegroundWindow(hwnd_);
}

void Viewer::Show(const std::wstring& path, const std::wstring& message) {
    message_ = message;
    files_ = {path};
    index_ = 0;
    Load();
}

void Viewer::Load() {
    ++gen_;
    *stop_ = true;
    stop_ = std::make_shared<std::atomic<bool>>(false);
    searching_ = false;
    image_.reset();
    note_.clear();
    left_ = width_ = 0;
    selA_ = selB_ = 0;
    pan_ = {};
    doc_.reset();
    docNote_.clear();
    StopPdf();
    tintState_ = -1;
    zoom_ = 1;
    const std::wstring& path = files_[index_];
    if (path.empty() || !message_.empty()) {
        file_.Close();
        error_ = message_;
        lang_ = nullptr;
        mode_ = V_TEXT;
        top_ = 0;
        Layout();
        return;
    }
    DWORD e = file_.Open(path);
    error_ = e ? ErrorText(e) : L"";
    lang_ = LanguageFor(path);
    top_ = file_.begin();
    SetWindowTextW(hwnd_, (LeafName(path) + L" - HDir").c_str());
    mode_ = V_TEXT;
    SetMode(e ? V_TEXT : IsHwpName(path) ? V_DOC : IsPdfName(path) ? V_PAGES : IsImageName(path) ? V_IMAGE : file_.binary() ? V_HEX : V_TEXT);
}

void Viewer::StartDocument() {
    std::thread([gen = gen_, h = hwnd_, path = files_[index_]] {
        HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        auto* r = new DocReady{gen, ReadHwp(path)};
        if (SUCCEEDED(com)) CoUninitialize();
        if (!PostMessageW(h, WM_DOC, 0, (LPARAM)r)) delete r;
    }).detach();
}

// ---- PDF ----

void Viewer::StopPdf() {
    if (wish_) {
        std::lock_guard<std::mutex> l(wish_->m);
        wish_->quit = true;
        wish_->changed.notify_all();
    }
    wish_.reset();
    pages_.clear();
    pageTop_.clear();
    drawn_.clear();
    pdfError_.clear();
    pageY_ = 0;
}

void Viewer::StartPdf() {
    wish_ = std::make_shared<PdfWish>();
    std::thread([gen = gen_, h = hwnd_, path = files_[index_], wish = wish_] {
        HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        {
            Pdf pdf;
            auto* r = new PdfReady{gen, L"", {}};
            r->error = pdf.Open(path, r->pages);
            bool ok = r->error.empty();
            if (!PostMessageW(h, WM_PDF, 0, (LPARAM)r)) { delete r; ok = false; }
            while (ok) {
                int page, width;
                {
                    std::unique_lock<std::mutex> l(wish->m);
                    wish->changed.wait(l, [&] { return wish->quit || !wish->pages.empty(); });
                    if (wish->quit) break;
                    page = wish->pages.front();
                    wish->pages.erase(wish->pages.begin());
                    width = wish->width;
                }
                auto* p = new PageReady{gen, page, width, std::make_shared<Image>()};
                if (IStream* s = pdf.Render(page, width)) {
                    p->image = LoadImageFile(L"", RGB(255, 255, 255), s);
                    s->Release();
                }
                if (!PostMessageW(h, WM_PAGE, 0, (LPARAM)p)) { delete p; break; }
            }
        }
        if (SUCCEEDED(com)) CoUninitialize();
    }).detach();
}

void Viewer::LayoutPages() {
    pageTop_.clear();
    if (pages_.empty()) return;
    RECT b = Body();
    float widest = 1;
    for (auto& p : pages_) widest = std::max(widest, p.w);
    double natural = g.dpi / 96.0, old = scale_;
    scale_ = std::min((b.right - b.left - S(24)) / (double)widest, natural * 1.5) * zoom_;
    scale_ = std::clamp(scale_, 0.05, 6000.0 / widest);
    int y = S(10);
    for (auto& p : pages_) {
        pageTop_.push_back(y);
        y += (int)(p.h * scale_) + S(10);
    }
    pageTop_.push_back(y);
    if (old > 0) pageY_ *= scale_ / old;
    ScrollPages(pageY_);
}

void Viewer::ScrollPages(double to) {
    RECT b = Body();
    pageY_ = std::clamp(to, 0.0, std::max(0.0, (pageTop_.empty() ? 0.0 : pageTop_.back()) - (b.bottom - b.top)));
    UpdateScroll();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void Viewer::Zoom(double f, int y) {
    double was = zoom_, at = pageY_ + y;
    zoom_ = std::clamp(zoom_ * f, 0.25, 6.0);
    if (zoom_ == was) return;
    LayoutPages();
    ScrollPages(at * zoom_ / was - y);
    UpdateScroll();
}

void Viewer::PaintPages(HDC dc, const RECT& b) {
    if (!pdfError_.empty() || pages_.empty()) {
        Text(dc, pdfError_.empty() ? Tr(L"Reading…") : pdfError_, b, g.th.dim, g.font, DT_CENTER);
        return;
    }
    Fill(dc, b, g.th.window);
    int n = (int)pages_.size(), H = b.bottom - b.top, W = b.right - b.left;
    int first = std::max(0, (int)(std::upper_bound(pageTop_.begin(), pageTop_.end(), (int)pageY_) - pageTop_.begin()) - 1), last = first;
    std::vector<int> want;
    SetStretchBltMode(dc, HALFTONE);
    SetBrushOrgEx(dc, 0, 0, nullptr);
    for (int i = first; i < n && pageTop_[i] - pageY_ < H; ++i) {
        last = i;
        int w = std::max(1, (int)(pages_[i].w * scale_)), h = std::max(1, (int)(pages_[i].h * scale_));
        int x = b.left + (w > W ? -left_ : (W - w) / 2), y = b.top + pageTop_[i] - (int)pageY_;
        RECT r{x, y, x + w, y + h};
        Fill(dc, r, RGB(255, 255, 255));
        auto d = drawn_.find(i);
        if (d != drawn_.end() && d->second.image->bmp) {
            auto& im = *d->second.image;
            HDC m = CreateCompatibleDC(dc);
            HGDIOBJ o = SelectObject(m, im.bmp);
            if (im.w == w) BitBlt(dc, x, y, w, std::min(h, im.h), m, 0, 0, SRCCOPY);
            else StretchBlt(dc, x, y, w, h, m, 0, 0, im.w, im.h, SRCCOPY);
            SelectObject(m, o);
            DeleteDC(m);
        } else if (d != drawn_.end()) {
            Text(dc, Tr(L"This page cannot be shown."), r, RGB(120, 120, 120), g.font, DT_CENTER);
        }
        if (d == drawn_.end() || d->second.width != w) want.push_back(i);
    }
    for (int i : {last + 1, first - 1}) {  // ready for the next key press
        if (i < 0 || i >= n) continue;
        auto d = drawn_.find(i);
        if (d == drawn_.end() || d->second.width != std::max(1, (int)(pages_[i].w * scale_))) want.push_back(i);
    }
    for (auto d = drawn_.begin(); d != drawn_.end();) d = d->first < first - 2 || d->first > last + 2 ? drawn_.erase(d) : std::next(d);
    if (wish_) {  // each page in turn, as pages may differ in width
        std::lock_guard<std::mutex> l(wish_->m);
        wish_->pages.clear();
        if (!want.empty()) {
            wish_->pages.push_back(want[0]);
            wish_->width = std::max(1, (int)(pages_[want[0]].w * scale_));
            wish_->changed.notify_all();
        }
    }
}

void Viewer::StartImage() {
    unsigned gen = gen_;
    HWND h = hwnd_;
    std::thread([gen, h, path = files_[index_], back = g.th.surface] {
        HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        auto img = LoadImageFile(path, back);
        img->gen = gen;
        if (SUCCEEDED(com)) CoUninitialize();
        Image* p = img.release();
        if (!PostMessageW(h, WM_IMAGE, 0, (LPARAM)p)) delete p;
    }).detach();
}

void Viewer::SetMode(int m) {
    if ((m == V_DOC) != (mode_ == V_DOC)) {  // the text of the document, or the bytes of the file
        selA_ = selB_ = 0;
        if (m != V_DOC) { DWORD e = file_.Open(files_[index_]); error_ = e ? ErrorText(e) : L""; }
        else {
            if (!doc_) { StartDocument(); docNote_ = Tr(L"Reading…"); }
            file_.OpenMemory(doc_ ? doc_ : std::make_shared<const std::string>());
        }
        top_ = file_.begin();
    }
    mode_ = m;
    left_ = width_ = 0;
    anchored_ = TextFile::npos;
    if (m == V_HEX) top_ -= top_ % 16;
    if (IsText()) top_ = file_.LineStart(top_);
    if (m == V_PAGES && !wish_) StartPdf();
    if (m == V_IMAGE && !image_) StartImage();
    Layout();
}

RECT Viewer::Body() const { return BarsBody(hwnd_); }

void Viewer::Layout() {
    RECT c;
    GetClientRect(hwnd_, &c);
    int x = S(8), y = S(6), h = S(30);
    const wchar_t* enc[] = {L"UTF-8", L"UTF-16 LE", L"UTF-16 BE", Tr(L"Korean (CP949)")};
    HDC dc = GetDC(hwnd_);
    for (auto& b : btns_.items) {
        const std::wstring& path = files_[index_];
        bool hwp = IsHwpName(path), pdf = IsPdfName(path);
        bool show = b.id == V_WRAP   ? IsText()
                    : b.id == V_ENC  ? mode_ == V_TEXT
                    : b.id == V_FIND ? IsText() || mode_ == V_HEX
                    : b.id == V_DOC  ? hwp
                    : b.id == V_PAGES ? pdf
                    : b.id == V_IMAGE ? !hwp && !pdf
                    : b.id == V_TEXT  ? !hwp && !pdf
                    : b.id == V_PREV || b.id == V_NEXT ? !embedded_ : true;
        if (!message_.empty()) show = false;
        if (b.id == V_ENC) b.text = std::wstring(enc[(int)file_.enc]) + L"  ▾";
        b.checked = b.id == mode_ || (b.id == V_WRAP && wrap_);
        if (b.id == V_PREV || b.id == V_NEXT) b.enabled = files_.size() > 1;
        int w = !show ? 0 : b.text.empty() ? S(34) : TextWidth(dc, b.text, g.font) + S(18);
        if (b.id == V_WRAP || b.id == V_FIND) x += S(10);
        b.rc = {x, y, x + w, y + h};
        if (w) x += w + S(3);
    }
    ReleaseDC(hwnd_, dc);
    btns_.UpdateTips();
    if (mode_ == V_PAGES) LayoutPages();
    UpdateScroll();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

// ---- Text rows ----

std::vector<int> Viewer::Measure(HDC dc, const wchar_t* s, size_t n, int drawX, int drawY, const Tint* tint) {
    std::vector<int> at(n + 1, 0);
    int x = 0;
    for (size_t i = 0; i < n;) {
        bool latin = s[i] < 0x250;
        size_t j = i + 1;
        while (j < n && (s[j] < 0x250) == latin && (!tint || tint[j] == tint[i])) ++j;
        HGDIOBJ o = SelectObject(dc, latin ? mono_ : wide_);
        SIZE z{};
        GetTextExtentExPointW(dc, s + i, (int)(j - i), 0, nullptr, &at[i + 1], &z);
        if (drawY >= 0) {
            static const COLORREF light[] = {0, RGB(0, 66, 190), RGB(163, 21, 21), RGB(70, 120, 60), RGB(9, 120, 100)};
            static const COLORREF dark[] = {0, RGB(86, 156, 214), RGB(206, 145, 120), RGB(106, 153, 85), RGB(181, 206, 168)};
            if (tint) SetTextColor(dc, tint[i] == Tint::None ? g.th.text : (g.th.dark ? dark : light)[(int)tint[i]]);
            TEXTMETRICW a, b;
            GetTextMetricsW(dc, &a);
            SelectObject(dc, mono_);
            GetTextMetricsW(dc, &b);
            SelectObject(dc, latin ? mono_ : wide_);
            TextOutW(dc, drawX + x, drawY + b.tmAscent - a.tmAscent, s + i, (int)(j - i));  // same baseline
        }
        SelectObject(dc, o);
        for (size_t k = i + 1; k <= j; ++k) at[k] += x;
        x = at[j];
        i = j;
    }
    return at;
}

std::vector<Row> Viewer::RowsOf(ull off, bool firstOnly) {
    TextLine l = file_.Line(off);
    std::wstring t;
    std::vector<unsigned> at;
    for (size_t i = 0, col = 0; i < l.text.size(); ++i) {
        wchar_t c = l.text[i];
        size_t n = c == L'\t' ? 8 - col % 8 : 1;
        for (size_t k = 0; k < n; ++k) { t += c == L'\t' ? L' ' : c < 32 ? L'·' : c; at.push_back(l.at[i]); }
        col += n;
    }
    at.push_back(l.at.back());

    std::vector<Row> rows;
    RECT b = Body();
    int width = std::max(S(80), (int)(b.right - b.left) - S(20));
    HDC dc = GetDC(hwnd_);
    size_t i = 0;
    do {
        size_t n = t.size() - i;
        if (wrap_ && n) {
            size_t probe = std::min<size_t>(n, (size_t)(width / std::max(1, charW_ / 2)) + 8);
            auto x = Measure(dc, t.c_str() + i, probe);
            int fit = std::max(1, (int)(std::upper_bound(x.begin(), x.end(), width) - x.begin()) - 1);
            if ((size_t)fit < n) {
                size_t sp = t.find_last_of(L' ', i + fit);
                if (sp != std::wstring::npos && sp > i + fit / 2) fit = (int)(sp + 1 - i);
                // Never split one source character (a tab or a surrogate pair) over two rows.
                while ((size_t)fit < n && at[i + fit] == at[i + fit - 1]) ++fit;
                n = fit;
            }
        }
        Row r;
        r.off = off + at[i];
        r.text = t.substr(i, n);
        for (size_t k = i; k <= i + n; ++k) r.at.push_back(at[k] - at[i]);
        i += n;
        r.next = i < t.size() ? off + at[i] : l.next;
        rows.push_back(std::move(r));
    } while (i < t.size() && !firstOnly);
    ReleaseDC(hwnd_, dc);
    return rows;
}

ull Viewer::PrevRow(ull off) {
    ull s = file_.LineStart(off);
    if (s >= off) s = file_.PrevLine(off);
    if (s >= off) return file_.begin();
    ull best = s;
    while (s < off) {  // a long line consists of several pieces
        auto rows = RowsOf(s);
        for (auto& r : rows) if (r.off < off) best = r.off;
        ull next = rows.back().next;
        if (next <= s) break;
        s = next;
    }
    return best;
}

void Viewer::Scroll(int n) {
    if (mode_ == V_PAGES) { ScrollPages(pageY_ + (double)n * rowH_ * 2); return; }
    ull last = file_.size();
    if (mode_ == V_HEX) {
        ull max = last > (ull)Visible() * 16 ? (last - (ull)Visible() * 16 + 15) / 16 * 16 : 0;
        if (n < 0) top_ = top_ > (ull)-n * 16 ? top_ - (ull)-n * 16 : 0;
        else top_ = std::min(std::max(max, top_), top_ + (ull)n * 16);
    } else if (IsText()) {
        if (n > 0) {
            ull p = top_;  // stop when the last line reaches the bottom
            int ahead = 0;
            while (ahead < Visible() + n) {
                if (p >= last) break;
                p = RowAt(p).next;
                ++ahead;
            }
            for (int k = std::min(n, ahead - Visible()); k > 0; --k) top_ = RowAt(top_).next;
        }
        for (; n < 0 && top_ > file_.begin(); ++n) top_ = PrevRow(top_);
    }
    UpdateScroll();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void Viewer::GoTo(ull off) {
    if (mode_ == V_PAGES) { ScrollPages(0); return; }
    if (mode_ == V_HEX) top_ = off - off % 16;
    else {
        ull s = file_.LineStart(off);
        for (;;) {  // the visual row that holds off
            Row r = RowAt(s);
            if (r.next > off || r.next <= s) break;
            s = r.next;
        }
        top_ = s;
    }
    UpdateScroll();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void Viewer::GoEnd() {
    if (mode_ == V_PAGES) { ScrollPages(1e12); return; }
    ull n = file_.size();
    if (mode_ == V_HEX) { top_ = 0; if (n > (ull)Visible() * 16) top_ = (n - (ull)Visible() * 16 + 15) / 16 * 16; }
    else {
        top_ = n;
        for (int i = 0; i < Visible() && top_ > file_.begin(); ++i) top_ = PrevRow(top_);
    }
    UpdateScroll();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void Viewer::UpdateScroll() {
    SCROLLINFO v{sizeof v, SIF_ALL, 0, 0, 0, 0, 0}, h = v;
    if (mode_ == V_PAGES) {
        RECT b = Body();
        int widest = 0;
        for (auto& p : pages_) widest = std::max(widest, (int)(p.w * scale_));
        if (!pageTop_.empty()) { v.nMax = pageTop_.back(); v.nPage = b.bottom - b.top; v.nPos = (int)pageY_; }
        if (widest > b.right) { h.nMax = widest; h.nPage = b.right; h.nPos = left_ = std::clamp(left_, 0, widest - (int)b.right); }
        else left_ = 0;
    } else if (mode_ != V_IMAGE && file_.size()) {  // position by bytes, in 1/10000
        double n = (double)file_.size();
        ull end = top_;
        if (mode_ == V_HEX) end = std::min(file_.size(), top_ + (ull)Visible() * 16);
        else for (int i = 0; i < Visible() && end < file_.size(); ++i) end = RowAt(end).next;
        if (end < file_.size() || top_ > (mode_ == V_HEX ? 0 : file_.begin())) {  // else all of it is in view
            v.nMax = 10000;
            v.nPage = (UINT)std::clamp((double)(end - top_) / n * 10000, 1.0, 10000.0);
            v.nPos = (int)((double)top_ / n * 10000);
        }
    }
    if (IsText() && !wrap_) {
        RECT b = Body();
        if (int all = std::max(width_, left_ + (int)b.right); all > b.right) {
            h.nMax = all;
            h.nPage = b.right;
            h.nPos = left_;
        }
    } else if (mode_ == V_HEX) {
        RECT b = Body();
        const int all = (HexDigits() + 68) * charW_ + S(20);  // as PaintHex
        left_ = std::clamp(left_, 0, std::max(0, all - (int)b.right));
        if (all > b.right) { h.nMax = all; h.nPage = b.right; h.nPos = left_; }
    }
    SetBar(hwnd_, SB_VERT, v);
    SetBar(hwnd_, SB_HORZ, h);
}

// ---- Painting ----

void Viewer::Paint() {
    Painter p(hwnd_);
    const Theme& t = g.th;
    Fill(p.dc, p.rc, t.window);
    RECT b = Body();
    Fill(p.dc, b, t.surface);
    const int foot = p.rc.bottom - S(kStatusH);  // below the scroll bar at the bottom, if there is one
    Fill(p.dc, {0, b.top - 1, p.rc.right, b.top}, t.border);
    Fill(p.dc, {0, foot, p.rc.right, foot + 1}, t.border);
    btns_.Paint(p.dc);
    Text(p.dc, Status(), {S(12), foot, p.rc.right - S(12), p.rc.bottom}, t.dim, g.font);
    if (!error_.empty()) {
        Text(p.dc, error_, b, t.dim, g.font, DT_CENTER);
        return;
    }
    IntersectClipRect(p.dc, b.left, b.top, b.right, b.bottom);
    if (IsText()) PaintText(p.dc, b);
    else if (mode_ == V_HEX) PaintHex(p.dc, b);
    else if (mode_ == V_PAGES) PaintPages(p.dc, b);
    else PaintImage(p.dc, b);
    SelectClipRgn(p.dc, nullptr);
}

// The colours at a line depend on comments opened before it. Files can be huge, so at most the
// 64 KB in front of the line are read.
int Viewer::TintState(ull at) {
    const ull room = 65536;
    if (tintState_ < 0 || at < tintAt_ || at - tintAt_ > room) {
        tintAt_ = at > file_.begin() + room ? file_.LineStart(at - room) : file_.begin();
        tintState_ = 0;
    }
    while (tintAt_ < at) {
        TextLine l = file_.Line(tintAt_);
        if (l.next <= tintAt_) break;
        Highlight(*lang_, l.text, tintState_);
        tintAt_ = l.next;
    }
    return tintState_;
}

void Viewer::PaintText(HDC dc, const RECT& b) {
    if (mode_ == V_DOC && !file_.size()) {
        Text(dc, docNote_, b, g.th.dim, g.font, DT_CENTER);
        return;
    }
    const bool colour = lang_ && mode_ == V_TEXT;
    HGDIOBJ o = SelectObject(dc, mono_);
    ull p = top_, a = std::min(selA_, selB_), z = std::max(selA_, selB_);
    int y = b.top + S(4), x0 = b.left + S(10) - left_, widest = 0;
    int state = 0;
    if (colour) { p = file_.LineStart(top_); state = TintState(p); }
    while (y < b.bottom && p < file_.size()) {
        auto rows = RowsOf(p);
        std::vector<Tint> tint;
        if (colour) {
            std::wstring all;
            for (auto& r : rows) all += r.text;
            tint = Highlight(*lang_, all, state);
        }
        size_t from = 0;
        for (auto& r : rows) {
            if (y >= b.bottom) break;
            const Tint* k = colour ? tint.data() + from : nullptr;
            from += r.text.size();
            if (r.off < top_ && r.next > p) { p = r.next; continue; }  // wrapped rows above the first one shown
            if (a < z && r.off + r.at.back() > a && r.off < z) {
                size_t i = 0, j;
                while (i < r.text.size() && r.off + r.at[i] < a) ++i;
                for (j = i; j < r.text.size() && r.off + r.at[j] < z; ++j) {}
                auto x = Measure(dc, r.text.c_str(), r.text.size());
                Fill(dc, {x0 + x[i], y, x0 + x[j], y + rowH_}, g.th.accentBg);
            }
            SetTextColor(dc, g.th.text);
            int w = Measure(dc, r.text.c_str(), r.text.size(), x0, y + S(1), k).back();
            if (!wrap_) widest = std::max(widest, w + S(24));
            y += rowH_;
            if (r.next <= p) { p = file_.size(); break; }
            p = r.next;
        }
    }
    SelectObject(dc, o);
    if (widest > width_) { width_ = widest; UpdateScroll(); }
}

void Viewer::PaintHex(HDC dc, const RECT& b) {
    HGDIOBJ o = SelectObject(dc, mono_);
    ull a = std::min(selA_, selB_), z = std::max(selA_, selB_);
    int digits = HexDigits(), x0 = b.left + S(10) - left_;
    int xh = x0 + (digits + 2) * charW_, xa = xh + 50 * charW_, y = b.top + S(4);
    for (ull p = top_; p < file_.size() && y < b.bottom; p += 16, y += rowH_) {
        unsigned char d[16];
        int n = (int)file_.Read(p, d, 16);
        wchar_t s[24];
        swprintf(s, 24, L"%0*llX", digits, p);
        SetTextColor(dc, g.th.dim);
        TextOutW(dc, x0, y + S(1), s, (int)wcslen(s));
        SetTextColor(dc, g.th.text);
        for (int i = 0; i < n; ++i) {
            int x = xh + (i * 3 + (i > 7)) * charW_;
            if (p + i >= a && p + i < z) {
                Fill(dc, {x, y, x + 2 * charW_, y + rowH_}, g.th.accentBg);
                Fill(dc, {xa + i * charW_, y, xa + (i + 1) * charW_, y + rowH_}, g.th.accentBg);
            }
            swprintf(s, 24, L"%02X", d[i]);
            TextOutW(dc, x, y + S(1), s, 2);
            s[0] = d[i] >= 32 && d[i] < 127 ? d[i] : L'·';
            TextOutW(dc, xa + i * charW_, y + S(1), s, 1);
        }
    }
    SelectObject(dc, o);
}

void Viewer::PaintImage(HDC dc, const RECT& b) {
    if (!image_ || !image_->bmp) {
        Text(dc, image_ ? Tr(L"This file cannot be shown as an image.") : Tr(L"Reading…"), b, g.th.dim, g.font, DT_CENTER);
        return;
    }
    int W = b.right - b.left, H = b.bottom - b.top, w = image_->w, h = image_->h;
    if (!actual_ && (w > W || h > H)) {
        double k = std::min((double)W / w, (double)H / h);
        w = std::max(1, (int)(w * k));
        h = std::max(1, (int)(h * k));
    }
    pan_.x = w > W ? std::clamp((int)pan_.x, W - w, 0) : 0;
    pan_.y = h > H ? std::clamp((int)pan_.y, H - h, 0) : 0;
    int x = b.left + (w > W ? (int)pan_.x : (W - w) / 2), y = b.top + (h > H ? (int)pan_.y : (H - h) / 2);
    HDC m = CreateCompatibleDC(dc);
    HGDIOBJ o = SelectObject(m, image_->bmp);
    SetStretchBltMode(dc, HALFTONE);
    SetBrushOrgEx(dc, 0, 0, nullptr);
    if (w == image_->w) BitBlt(dc, x, y, w, h, m, 0, 0, SRCCOPY);
    else StretchBlt(dc, x, y, w, h, m, 0, 0, image_->w, image_->h, SRCCOPY);
    SelectObject(m, o);
    DeleteDC(m);
}

std::wstring Viewer::Status() {
    if (!note_.empty()) return note_;
    if (!error_.empty()) return L"";
    std::wstring s = mode_ == V_DOC ? Tr(L"Only the text of the HWP document") : FormatSize(file_.size());
    if (mode_ == V_DOC && file_.size() && !docNote_.empty()) s = docNote_;
    if (files_.size() > 1) s = std::to_wstring(index_ + 1) + L" / " + std::to_wstring(files_.size()) + L"   ·   " + s;
    if (mode_ == V_PAGES) {
        if (pages_.empty()) return s;
        RECT b = Body();
        int at = (int)pageY_ + (b.bottom - b.top) / 3;
        int i = std::clamp((int)(std::upper_bound(pageTop_.begin(), pageTop_.end(), at) - pageTop_.begin()), 1, (int)pages_.size());
        return s + L"   ·   " + Tr(L"Page {0} of {1}", i, pages_.size()) + L"   ·   " +
               Tr(L"{0}% (zoom: Ctrl+wheel)", (int)(scale_ * 9600 / g.dpi + 0.5));
    }
    if (mode_ == V_IMAGE) {
        if (image_ && image_->bmp)
            s += L"   ·   " + std::to_wstring(image_->w) + L" × " + std::to_wstring(image_->h) + L"   ·   " + (actual_ ? Tr(L"Actual size (click to change)") : Tr(L"Fitted to the window (click to change)"));
    } else if (file_.size()) {
        s += L"   ·   " + std::to_wstring((int)((double)top_ / (double)file_.size() * 100)) + L"%";
        if (selA_ != selB_) s += L"   ·   " + Tr(L"{0} selected", FormatSize(selA_ < selB_ ? selB_ - selA_ : selA_ - selB_));
    }
    return s;
}

// ---- Selection and search ----

ull Viewer::HitByte(POINT pt) {
    RECT b = Body();
    int row = std::max(0, (int)(pt.y - b.top - S(4)) / rowH_);
    if (mode_ == V_HEX) {
        int xh = b.left + S(10) - left_ + (HexDigits() + 2) * charW_, xa = xh + 50 * charW_;
        int col = pt.x >= xa ? (pt.x - xa) / charW_ : (pt.x - xh + charW_) / (3 * charW_);
        return std::min(file_.size(), top_ + (ull)row * 16 + std::clamp(col, 0, 16));
    }
    ull p = top_;
    for (int i = 0; i < row && p < file_.size(); ++i) p = RowAt(p).next;
    if (p >= file_.size()) return file_.size();
    Row r = RowAt(p);
    HDC dc = GetDC(hwnd_);
    int x = std::max(0, (int)pt.x - (int)b.left - S(10) + left_ + charW_ / 2);
    auto xs = Measure(dc, r.text.c_str(), r.text.size());
    size_t fit = std::upper_bound(xs.begin(), xs.end(), x) - xs.begin() - 1;
    ReleaseDC(hwnd_, dc);
    return r.off + r.at[fit];
}

void Viewer::Copy() {
    ull a = std::min(selA_, selB_), z = std::max(selA_, selB_);
    if (a == z) return;
    const ull limit = 64ull << 20;
    if (z - a > limit) { note_ = Tr(L"No more than 64 MB can be copied at once."); InvalidateRect(hwnd_, nullptr, FALSE); return; }
    std::wstring s;
    if (mode_ == V_HEX) {
        if (z - a > (4u << 20)) z = a + (4u << 20);
        wchar_t h[4];
        for (ull p = a; p < z; ++p) {
            unsigned char c = 0;
            file_.Read(p, &c, 1);
            swprintf(h, 4, L"%02X", c);
            s += s.empty() ? h : std::wstring(L" ") + h;
        }
    } else {
        s = file_.Decode(a, z);
    }
    CopyText(hwnd_, s);
}

void Viewer::Find(bool ask) {
    if (mode_ == V_IMAGE || mode_ == V_PAGES || searching_) return;
    if (ask || query_.empty()) {
        Dialog d;
        d.title = Tr(L"Find");
        d.text = Tr(L"Enter the text to find. Upper and lower case are the same.");
        d.hasInput = true;
        d.input = query_;
        d.buttons = {{IDOK, Tr(L"Find")}, {IDCANCEL, Tr(L"Cancel")}};
        d.validate = [](const std::wstring& s) { return s.empty() ? std::wstring(Tr(L"Enter the text to find.")) : std::wstring(); };
        if (RunDialog(hwnd_, d) != IDOK) return;
        query_ = d.input;
    }
    std::string bytes = file_.Encode(query_);
    ull from = selA_ != selB_ ? std::min(selA_, selB_) + 1 : top_;
    searching_ = true;
    note_ = Tr(L"Searching… (Esc to stop)");
    InvalidateRect(hwnd_, nullptr, FALSE);
    unsigned gen = gen_;
    HWND h = hwnd_;
    std::thread([=, path = files_[index_], enc = file_.enc, stop = stop_, text = file_.memory()] {
        TextFile f;
        auto* r = new Found{gen, TextFile::npos, bytes.size()};
        DWORD e = 0;
        if (text) f.OpenMemory(text); else e = f.Open(path);
        if (!e) {
            f.enc = enc;
            r->at = f.Find(bytes, from, *stop);
        }
        if (!PostMessageW(h, WM_FOUND, 0, (LPARAM)r)) delete r;
    }).detach();
}

// ---- Commands ----

void Viewer::Command(int id) {
    note_.clear();
    switch (id) {
        case V_TEXT:
        case V_HEX:
        case V_DOC:
        case V_PAGES:
        case V_IMAGE: if (id != mode_) SetMode(id); break;
        case V_WRAP: wrap_ = !wrap_; left_ = width_ = 0; GoTo(top_); Layout(); break;
        case V_FIND: Find(true); break;
        case V_PREV:
        case V_NEXT:
            if (files_.size() < 2) break;
            index_ = (index_ + (id == V_NEXT ? 1 : files_.size() - 1)) % files_.size();
            Load();
            break;
        case V_ENC: {
            HMENU m = CreatePopupMenu();
            const wchar_t* n[] = {L"UTF-8", L"UTF-16 LE", L"UTF-16 BE", Tr(L"Korean (CP949)")};
            for (int i = 0; i < 4; ++i) AppendMenuW(m, MF_STRING | ((int)file_.enc == i ? MF_CHECKED : 0), i + 1, n[i]);
            int k = ButtonMenu(m, hwnd_, hwnd_, btns_.Find(V_ENC)->rc);
            DestroyMenu(m);
            if (k) { file_.enc = (Encoding)(k - 1); selA_ = selB_ = 0; tintState_ = -1; top_ = file_.LineStart(top_); Layout(); }
            break;
        }
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void Viewer::Key(WPARAM vk) {
    bool ctrl = GetKeyState(VK_CONTROL) < 0;
    if (vk == VK_F1 && !ctrl && GetKeyState(VK_SHIFT) >= 0) return OpenShortcuts(ViewerShortcuts(), hwnd_);
    if (!note_.empty() && !searching_) { note_.clear(); InvalidateRect(hwnd_, nullptr, FALSE); }
    if (!message_.empty() && vk != VK_ESCAPE && vk != VK_TAB) return;
    const std::wstring& path = files_[index_];
    if (vk == '4' && !ctrl) { if (IsHwpName(path)) Command(V_DOC); else if (IsPdfName(path)) Command(V_PAGES); return; }
    if (mode_ == V_PAGES) {
        if (vk == VK_OEM_PLUS || vk == VK_ADD) { Zoom(1.15, 0); return; }
        if (vk == VK_OEM_MINUS || vk == VK_SUBTRACT) { Zoom(1 / 1.15, 0); return; }
        if (vk == '0') { Zoom(1 / zoom_, 0); return; }
        if (vk == VK_NEXT || vk == VK_SPACE || vk == VK_PRIOR) {
            RECT b = Body();
            ScrollPages(pageY_ + (vk == VK_PRIOR ? -0.9 : 0.9) * (b.bottom - b.top));
            return;
        }
        if (ctrl && (vk == 'A' || vk == 'C')) return;
    }
    if (ctrl) {
        if (vk == 'F') Find(true);
        else if (vk == 'C') Copy();
        else if (vk == 'A' && mode_ != V_IMAGE) { selA_ = file_.begin(); selB_ = file_.size(); InvalidateRect(hwnd_, nullptr, FALSE); }
        else if (mode_ != V_IMAGE && (vk == VK_OEM_PLUS || vk == VK_ADD)) ResizeText(g.viewText + 1);
        else if (mode_ != V_IMAGE && (vk == VK_OEM_MINUS || vk == VK_SUBTRACT)) ResizeText(g.viewText - 1);
        else if (mode_ != V_IMAGE && (vk == '0' || vk == VK_NUMPAD0)) ResizeText(kViewText);
        else if (vk == VK_HOME) GoTo(mode_ == V_HEX ? 0 : file_.begin());
        else if (vk == VK_END) GoEnd();
        return;
    }
    bool img = mode_ == V_IMAGE;
    switch (vk) {
        case VK_ESCAPE:
            if (searching_) *stop_ = true;
            else if (leave_) leave_();
            else PostMessageW(hwnd_, WM_CLOSE, 0, 0);
            break;
        case VK_TAB: if (leave_) leave_(); break;
        case VK_F3: Find(false); break;
        case VK_UP: Scroll(-1); break;
        case VK_DOWN: Scroll(1); break;
        case VK_PRIOR: img ? Command(V_PREV) : Scroll(1 - Visible()); break;
        case VK_NEXT: img ? Command(V_NEXT) : Scroll(Visible() - 1); break;
        case VK_SPACE: if (!img) Scroll(Visible() - 1); break;
        case VK_HOME: if (!img) GoTo(mode_ == V_HEX ? 0 : file_.begin()); break;
        case VK_END: if (!img) GoEnd(); break;
        case VK_LEFT: img ? Command(V_PREV) : (void)SendMessageW(hwnd_, WM_HSCROLL, SB_LINELEFT, 0); break;
        case VK_RIGHT: img ? Command(V_NEXT) : (void)SendMessageW(hwnd_, WM_HSCROLL, SB_LINERIGHT, 0); break;
        case '1': if (!IsHwpName(path) && !IsPdfName(path)) Command(V_TEXT); break;
        case '2': Command(V_HEX); break;
        case '3': if (!IsHwpName(path) && !IsPdfName(path)) Command(V_IMAGE); break;
        case 'W': if (IsText()) Command(V_WRAP); break;
        case 'E': if (mode_ == V_TEXT) Command(V_ENC); break;
        case 'N': Command(V_NEXT); break;
        case 'P': Command(V_PREV); break;
    }
}

LRESULT CALLBACK Viewer::Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCREATE) {
        auto* self = (Viewer*)((CREATESTRUCTW*)l)->lpCreateParams;
        self->hwnd_ = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)self);
    }
    auto* self = (Viewer*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (self && m == WM_NCDESTROY) {
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
        *self->stop_ = true;
        self->StopPdf();
        std::erase(open, self);
        std::erase(all, self);
        if (self->mono_) DeleteObject(self->mono_);
        if (self->wide_) DeleteObject(self->wide_);
        delete self;
        return DefWindowProcW(h, m, w, l);
    }
    return self ? self->Handle(m, w, l) : DefWindowProcW(h, m, w, l);
}

LRESULT Viewer::Handle(UINT m, WPARAM w, LPARAM l) {
    POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    switch (m) {
        case WM_PAINT: Paint(); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_SIZE: if (mono_ && w != SIZE_MINIMIZED) Layout(); return 0;
        case WM_GETMINMAXINFO: ((MINMAXINFO*)l)->ptMinTrackSize = {S(560), S(300)}; return 0;
        case WM_KEYDOWN: Key(w); return 0;
        case WM_IMAGE: {
            std::shared_ptr<Image> i((Image*)l);
            if (i->gen == gen_) { image_ = i; InvalidateRect(hwnd_, nullptr, FALSE); }
            return 0;
        }
        case WM_DOC: {
            std::unique_ptr<DocReady> d((DocReady*)l);
            if (d->gen != gen_) return 0;
            doc_ = std::make_shared<const std::string>(d->d.error.empty() ? std::move(d->d.text) : std::string());
            docNote_ = d->d.error.empty() ? d->d.note : d->d.error;
            if (mode_ == V_DOC) { file_.OpenMemory(doc_); top_ = 0; Layout(); }
            return 0;
        }
        case WM_PDF: {
            std::unique_ptr<PdfReady> d((PdfReady*)l);
            if (d->gen != gen_) return 0;
            pdfError_ = d->error;
            pages_ = d->error.empty() ? std::move(d->pages) : std::vector<PageSize>();
            Layout();
            return 0;
        }
        case WM_PAGE: {
            std::unique_ptr<PageReady> d((PageReady*)l);
            if (d->gen != gen_ || pages_.empty()) return 0;
            int i = d->page;
            drawn_[i] = std::move(*d);
            InvalidateRect(hwnd_, nullptr, FALSE);  // also asks for the next page
            return 0;
        }
        case WM_FOUND: {
            std::unique_ptr<Found> f((Found*)l);
            if (f->gen != gen_) return 0;
            searching_ = false;
            bool stopped = *stop_;
            *stop_ = false;
            if (f->at == TextFile::npos) note_ = stopped ? Tr(L"The search was stopped.") : Tr(L"Not found any more: {0}", query_);
            else {
                note_.clear();
                selA_ = f->at;
                selB_ = f->at + f->len;
                GoTo(f->at);
                Scroll(-Visible() / 3);
            }
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        case WM_MOUSEWHEEL: {
            if (mode_ == V_PAGES && (LOWORD(w) & MK_CONTROL)) {
                POINT q = pt;
                ScreenToClient(hwnd_, &q);
                Zoom(GET_WHEEL_DELTA_WPARAM(w) > 0 ? 1.15 : 1 / 1.15, q.y - Body().top);
                return 0;
            }
            if (mode_ != V_IMAGE && (LOWORD(w) & MK_CONTROL)) {
                if (!message_.empty()) return 0;
                zoomWheel_ += GET_WHEEL_DELTA_WPARAM(w);  // touchpads send small steps
                const int n = zoomWheel_ / WHEEL_DELTA;
                zoomWheel_ -= n * WHEEL_DELTA;
                if (n) ResizeText(g.viewText + n);
                return 0;
            }
            if (mode_ == V_IMAGE && embedded_) return 0;
            if (mode_ == V_IMAGE) { Command(GET_WHEEL_DELTA_WPARAM(w) > 0 ? V_PREV : V_NEXT); return 0; }
            wheel_ += GET_WHEEL_DELTA_WPARAM(w) * 3;
            int n = wheel_ / WHEEL_DELTA;
            wheel_ -= n * WHEEL_DELTA;
            if (n) Scroll(-n);
            return 0;
        }
        case WM_VSCROLL:
            switch (LOWORD(w)) {
                case SB_LINEUP: Scroll(-1); break;
                case SB_LINEDOWN: Scroll(1); break;
                case SB_PAGEUP: Scroll(1 - Visible()); break;
                case SB_PAGEDOWN: Scroll(Visible() - 1); break;
                case SB_THUMBTRACK: {
                    SCROLLINFO s{sizeof s, SIF_ALL, 0, 0, 0, 0, 0};
                    GetBar(hwnd_, SB_VERT, s);
                    if (mode_ == V_PAGES) ScrollPages(s.nTrackPos);
                    else if (s.nTrackPos + (int)s.nPage >= 10000) GoEnd();
                    else GoTo(std::max(mode_ == V_HEX ? 0 : file_.begin(), (ull)((double)file_.size() * s.nTrackPos / 10000)));
                    break;
                }
            }
            return 0;
        case WM_HSCROLL: {
            if (mode_ != V_PAGES && mode_ != V_HEX && (!IsText() || wrap_)) return 0;
            SCROLLINFO s{sizeof s, SIF_ALL, 0, 0, 0, 0, 0};
            GetBar(hwnd_, SB_HORZ, s);
            int x = left_;
            switch (LOWORD(w)) {
                case SB_LINELEFT: x -= charW_ * 4; break;
                case SB_LINERIGHT: x += charW_ * 4; break;
                case SB_PAGELEFT: x -= s.nPage / 2; break;
                case SB_PAGERIGHT: x += s.nPage / 2; break;
                case SB_THUMBTRACK: x = s.nTrackPos; break;
            }
            left_ = std::clamp(x, 0, std::max(0, s.nMax - (int)s.nPage));
            UpdateScroll();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        case WM_SETCURSOR: {
            if (LOWORD(l) != HTCLIENT) break;
            POINT q;
            GetCursorPos(&q);
            ScreenToClient(hwnd_, &q);
            RECT b = Body();
            SetCursor(LoadCursorW(nullptr, PtInRect(&b, q) && mode_ != V_IMAGE && mode_ != V_PAGES && message_.empty() ? IDC_IBEAM : IDC_ARROW));
            return TRUE;
        }
        case WM_LBUTTONDOWN: {
            RECT b = Body();
            SetFocus(hwnd_);
            if (const Button* k = btns_.Hit(pt)) { btns_.Press(pt); if (k->enabled) Command(k->id); return 0; }
            if (!PtInRect(&b, pt) || mode_ == V_PAGES || !message_.empty()) return 0;
            SetCapture(hwnd_);
            selecting_ = true;
            if (mode_ == V_IMAGE) { panFrom_ = {pt.x - pan_.x, pt.y - pan_.y}; wheel_ = 0; return 0; }
            ull at = HitByte(pt);
            if (!(w & MK_SHIFT)) selA_ = at;
            selB_ = at;
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (!selecting_) { btns_.MouseMove(pt); return 0; }
            if (mode_ == V_IMAGE) {
                POINT n{pt.x - panFrom_.x, pt.y - panFrom_.y};
                if (std::abs(n.x - pan_.x) + std::abs(n.y - pan_.y) > 2) wheel_ = 1;  // dragged, so not a click
                pan_ = n;
            } else {
                RECT b = Body();
                if (pt.y < b.top) Scroll(-1);
                if (pt.y > b.bottom) Scroll(1);
                pt.y = std::clamp(pt.y, b.top, b.bottom - rowH_);
                selB_ = HitByte(pt);
            }
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        case WM_LBUTTONUP:
            if (!selecting_) return 0;
            selecting_ = false;
            ReleaseCapture();
            if (mode_ == V_IMAGE && !wheel_) { actual_ = !actual_; pan_ = {}; }
            wheel_ = 0;
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        case WM_CAPTURECHANGED: selecting_ = false; return 0;
        case WM_MOUSELEAVE: btns_.MouseLeave(); return 0;
        case WM_CLOSE:
            if (CloseMenuFirst(hwnd_)) return 0;
            SetForegroundWindow(g.main);
            DestroyWindow(hwnd_);
            return 0;
    }
    return DefWindowProcW(hwnd_, m, w, l);
}

}  // namespace

void OpenViewer(std::vector<std::wstring> files, size_t index) {
    if (index < files.size()) (new Viewer(std::move(files), index))->Create();  // deleted with its window
}

void RestyleViewers(UINT oldDpi) {
    for (Viewer* v : open) v->Restyle(oldDpi);
}

void RelabelViewers() {
    for (Viewer* v : open) v->Relabel();
}

HWND CreatePreview(HWND parent, std::function<void()> leave) {
    auto* v = new Viewer({L""}, 0);
    v->Create(parent, std::move(leave));
    return v->hwnd();
}
void ShowPreview(HWND preview, const std::wstring& path, const std::wstring& message) {
    if (auto* v = (Viewer*)GetWindowLongPtrW(preview, GWLP_USERDATA)) v->Show(path, message);
}

}  // namespace ui
